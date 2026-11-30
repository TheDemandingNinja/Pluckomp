// hwopus: the hardware Opus decoder service (IHardwareOpusDecoderManager, IHardwareOpusDecoder). The SDK's nn::codec
// client runs unchanged; Wwise (CAkOpusDecodingMgr) reaches it through nn::codec::HardwareOpusDecoder. Command ids and
// the packet framing follow the public switchbrew description of hwopus. Each decoder session holds a libopus decoder
// (BSD) at the session's rate and channel count; packets decode to interleaved PCM16 as the hardware's would. A packet
// libopus refuses decodes to silence of the packet's own length instead (the frame count and frame size from the Opus
// TOC byte, RFC 6716, 3.1), so the game's stream still advances as it would with real samples.
#include <opus/opus.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "ipc.h"
#include "platform/platform.h"

#define HWOPUS_WORK_BUFFER_BYTES 0x10000u   // the host keeps no state in it
#define HWOPUS_R_INVALID_ARGUMENT 0x60fu    // codec (module 111): invalid argument
#define HWOPUS_PACKET_HEADER 8              // u32 big-endian payload size, u32 big-endian final range

typedef struct { int32_t sample_rate, channels; } OpusParam;   // HardwareOpusDecoderParameterInternal

static int param_ok(const OpusParam *p) {
    int r = p->sample_rate;
    return (r == 8000 || r == 12000 || r == 16000 || r == 24000 || r == 48000) && (p->channels == 1 || p->channels == 2);
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// Samples per channel at 48 kHz of one Opus packet (RFC 6716 3.1: TOC config gives the frame duration, the code the
// frame count); 0 for a packet too short to say.
static uint32_t packet_samples_48k(const uint8_t *p, uint32_t n) {
    if (!n) return 0;
    unsigned config = p[0] >> 3, code = p[0] & 3, frames;
    static const uint16_t silk[4] = {480, 960, 1920, 2880}, hybrid[2] = {480, 960}, celt[4] = {120, 240, 480, 960};
    uint32_t frame = config < 12 ? silk[config & 3] : config < 16 ? hybrid[config & 1] : celt[config & 3];
    if (code == 0) frames = 1;
    else if (code < 3) frames = 2;
    else if (n >= 2) frames = p[1] & 0x3f;
    else return 0;
    return frame * frames;
}

typedef struct { OpusParam param; OpusDecoder *opus; uint64_t decodes, failed; } Decoder;

// Decode one framed packet from in into out. Returns the bytes consumed and the samples per channel.
static uint32_t decode(Decoder *d, IpcBuffer in, IpcBuffer out, uint32_t *samples) {
    *samples = 0;
    if (in.size < HWOPUS_PACKET_HEADER) return 0;
    const uint8_t *p = ipc_guest(in.addr, in.size);
    uint32_t size = be32(p);
    if (size > in.size - HWOPUS_PACKET_HEADER) return 0;
    uint64_t n = (uint64_t)packet_samples_48k(p + HWOPUS_PACKET_HEADER, size) * (uint64_t)d->param.sample_rate / 48000;
    uint64_t bytes = n * (uint64_t)d->param.channels * 2;
    if (bytes > out.size) {
        rt_log("hwopus: a packet of %llu samples does not fit the %llu-byte output", (unsigned long long)n,
               (unsigned long long)out.size);
        return 0;
    }
    int16_t *pcm = ipc_guest(out.addr, out.size);
    int got = size ? opus_decode(d->opus, p + HWOPUS_PACKET_HEADER, (opus_int32)size, pcm,
                                 (int)(out.size / (2u * (unsigned)d->param.channels)), 0)
                   : 0;
    if (got < 0) {
        if (d->failed++ < 8)
            rt_log("hwopus: libopus refused a %u-byte packet (%s); %llu samples of silence", size, opus_strerror(got),
                   (unsigned long long)n);
        if (bytes) memset(pcm, 0, bytes);
        got = (int)n;
    }
    static volatile int32_t logged;
    if (!d->decodes++ && ((rt_trace & RT_TRACE_AUDIO) || !plat_xchg32(&logged, 1)))
        rt_log("hwopus: first decode of a decoder, %d Hz x%d, %d samples", d->param.sample_rate, d->param.channels, got);
    *samples = (uint32_t)got;
    return HWOPUS_PACKET_HEADER + size;
}

static void decoder_handler(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    Decoder *d = s->state;
    switch (rq->cmd) {
    case 0: case 4: case 6: case 8: {
        // DecodeInterleavedOld, DecodeInterleavedWithPerfOld, DecodeInterleavedWithPerfAndResetOld (A in, B out),
        // DecodeInterleaved (8, firmware 12.0.0 on: bool reset; auto-select buffers, A or X in, B or C out). The reply
        // is the same for all: bytes consumed, samples per channel, and from 4 on the processing time.
        IpcBuffer in = rq->na ? rq->a[0] : (IpcBuffer){0}, out = rq->nb ? rq->b[0] : (IpcBuffer){0};
        int pointer = 0;
        if (rq->cmd == 8) {
            if (!in.size && rq->nx) in = rq->x[0];
            pointer = !out.size && rq->nc && rq->c[0].size;
            if (pointer) out = rq->c[0];
        }
        if ((rq->cmd == 6 || rq->cmd == 8) && IPC_ARG(rq, uint8_t, 0)) opus_decoder_ctl(d->opus, OPUS_RESET_STATE);
        uint32_t samples, consumed = decode(d, in, out, &samples);
        if (!consumed) { rs->result = HWOPUS_R_INVALID_ARGUMENT; return; }
        if (pointer) rs->xout[rs->nxout++] = (IpcBuffer){out.addr, out.size, out.index};
        IPC_OUT(rs, consumed);
        IPC_OUT(rs, samples);
        if (rq->cmd != 0) {
            uint64_t perf = 0;   // processing time in microseconds
            IPC_OUT(rs, perf);
        }
        return;
    }
    case 1: return;   // SetContext: the host decoder keeps its state itself
    default: ipc_unimplemented(s, rq);
    }
}

static void decoder_close(void *p) {
    Decoder *d = p;
    opus_decoder_destroy(d->opus);
    free(d);
}

void hwopus_manager_handler(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    switch (rq->cmd) {
    case 0: {   // OpenHardwareOpusDecoder(param, u32 work size; copy tmem) -> IHardwareOpusDecoder
        OpusParam p = IPC_ARG(rq, OpusParam, 0);
        uint32_t work = IPC_ARG(rq, uint32_t, 8);
        IpcTransferMemory *tm = rq->ncopy ? kern_handle_get(rq->copy[0], KERN_TMEM) : NULL;
        if (!param_ok(&p) || !tm || tm->size < work) {
            rt_log("hwopus: OpenHardwareOpusDecoder refused (%d Hz x%d, work %#x)", p.sample_rate, p.channels, work);
            rs->result = HWOPUS_R_INVALID_ARGUMENT;
            return;
        }
        Decoder *d = calloc(1, sizeof *d);
        if (!d) rt_fatal("hwopus: decoder allocation");
        d->param = p;
        int err;
        d->opus = opus_decoder_create(p.sample_rate, p.channels, &err);
        if (!d->opus) rt_fatal("hwopus: libopus decoder at %d Hz x%d: %s", p.sample_rate, p.channels, opus_strerror(err));
        rs->move[rs->nmove++] = ipc_session_new("IHardwareOpusDecoder", decoder_handler, d, decoder_close);
        return;
    }
    case 1: {   // GetWorkBufferSize(param) -> u32
        OpusParam p = IPC_ARG(rq, OpusParam, 0);
        if (!param_ok(&p)) { rs->result = HWOPUS_R_INVALID_ARGUMENT; return; }
        uint32_t v = HWOPUS_WORK_BUFFER_BYTES;
        IPC_OUT(rs, v);
        return;
    }
    default: ipc_unimplemented(s, rq);
    }
}
