// audout:u: the audio output service (IAudioOutManager, IAudioOut). The SDK's nn::audio::AudioOut client runs
// unchanged; Wwise opens the default output through it (CAkSink::Init). Command ids and the AudioOutBuffer layout follow
// the public switchbrew description of audout. Wwise mixes in software and appends its final mix here as PCM16 at
// 48 kHz, stereo, 1024 frames a buffer; audren:u carries no voices (docs/coverage.md).
//
// In a windowed run the PCM goes to the host's default playback device (audio_sdl.c), and a buffer is given back once
// the device has taken all of it, so the game's feeder runs at the pace of the real device. Two guards keep the game
// at real time whatever the device does: buffers never go back faster than 1.002 times real time (a device that
// drains its queue at once; real device clocks are within 0.01% of the host's), and when the device takes nothing for
// STALL_NS while buffers wait (stuck, or unplugged with no other output), buffers go back on the host clock, counted
// from the device's last progress, until it takes samples again.
// Without a device (--null-gfx, PLUCKOMP_AUDIO=0) the service plays silently on the host clock only: buffers go back
// once their samples would have played at the output rate. Either way the buffer event is signalled.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "host.h"
#include "ipc.h"
#include "platform/platform.h"

#define AUDOUT_RATE AUDIO_RATE
#define AUDOUT_QUEUE 32
#define AUDOUT_R_BUFFER_FULL 0x1099u   // audio (module 153): too many buffers queued
#define AUDOUT_R_INVALID 0x0c99u       // audio: invalid argument
#define STALL_NS 250000000ull          // a device that takes nothing for this long while buffers wait is stuck
#define LIMIT_SLACK_FRAMES 4800        // device-clocked release may run this far ahead of real time (100 ms)
#define STUCK_QUEUE_FRAMES 2048        // while stuck: keep no more than two buffers in the device's queue, so a
                                       // device that comes back plays current samples at once
enum { STATE_STARTED, STATE_STOPPED };
enum { FORMAT_PCM16 = 2 };

static const char device_name[] = "DeviceOut";

typedef struct { uint64_t next, buffer, capacity, data_size, data_offset; } AudioOutBuffer;   // guest layout
_Static_assert(sizeof(AudioOutBuffer) == 0x28, "AudioOutBuffer");

typedef struct {
    PlatMutex lock;
    PlatThread *thread;
    volatile int32_t running;
    uint32_t state, channels, event;               // event: writable handle
    float volume;
    uint64_t queued[AUDOUT_QUEUE], queued_samples[AUDOUT_QUEUE];
    uint64_t queued_end[AUDOUT_QUEUE];             // device byte position (o->put) after the buffer
    unsigned nqueued;
    uint64_t released[AUDOUT_QUEUE];
    unsigned nreleased;
    uint64_t head_end_ns;                          // host clock: when the head buffer has played; 0: not started
    uint64_t played;                               // samples per channel
    // device clock (audio_sdl.c); dev NULL: host clock only
    AudioDev *dev;
    uint64_t put;                                  // bytes given to the device
    uint64_t released_at;                          // device byte position up to which buffers went back
    uint64_t limit;                                // and how far they may go: real time times 1.002 from an anchor
    uint64_t limit_rem;                            // the fraction of a frame of limit, times 1e9
    uint64_t seen, progress_ns, tick_ns;           // the device's last consumed count, when it changed, last tick
    int stuck;
    uint64_t stalls, log_ns;
} AudioOut;

static void release_head(AudioOut *o) {
    if (o->nreleased < AUDOUT_QUEUE) o->released[o->nreleased++] = o->queued[0];
    o->played += o->queued_samples[0];
    o->released_at = o->queued_end[0];
    o->nqueued--;
    memmove(o->queued, o->queued + 1, o->nqueued * sizeof *o->queued);
    memmove(o->queued_samples, o->queued_samples + 1, o->nqueued * sizeof *o->queued_samples);
    memmove(o->queued_end, o->queued_end + 1, o->nqueued * sizeof *o->queued_end);
}

// Host clock: the head buffers go back as their play time passes.
static int release_on_host_clock(AudioOut *o, uint64_t now) {
    int signal = 0;
    while (o->nqueued) {
        if (!o->head_end_ns) o->head_end_ns = now + o->queued_samples[0] * 1000000000ull / AUDOUT_RATE;
        if (now < o->head_end_ns) break;
        release_head(o);
        // the next buffer follows without a gap, unless the queue ran dry
        o->head_end_ns = o->nqueued ? o->head_end_ns + o->queued_samples[0] * 1000000000ull / AUDOUT_RATE : 0;
        signal = 1;
    }
    return signal;
}

// Real time counts from here: the release limit starts at what has gone back.
static void device_anchor(AudioOut *o, uint64_t now) {
    o->limit = o->released_at;
    o->limit_rem = 0;
    o->progress_ns = now;
    o->seen = audio_dev_consumed(o->dev);
}

// Device clock: a buffer goes back once the device has taken all of it.
static int release_on_device(AudioOut *o, uint64_t now) {
    const uint64_t frame_bytes = 2ull * o->channels, dt = now - o->tick_ns;
    o->tick_ns = now;
    if (o->state != STATE_STARTED || !o->nqueued) {
        audio_dev_want(o->dev, 0);
        device_anchor(o, now);
        o->head_end_ns = 0;
        return 0;
    }
    audio_dev_want(o->dev, 1);
    uint64_t c = audio_dev_consumed(o->dev);
    if (o->stuck) {
        if (c == o->seen) {
            if (o->put - c > STUCK_QUEUE_FRAMES * frame_bytes) {
                audio_dev_clear(o->dev);
                o->seen = audio_dev_consumed(o->dev);
            }
            return release_on_host_clock(o, now);
        }
        o->stuck = 0;   // the device takes samples again
        device_anchor(o, now);
        rt_log("audout: the output device plays again");
    }
    if (c != o->seen) {
        o->seen = c;
        o->progress_ns = now;
    } else if (now - o->progress_ns > STALL_NS) {
        o->stuck = 1;
        o->stalls++;
        audio_dev_clear(o->dev);
        o->seen = audio_dev_consumed(o->dev);
        // the host clock takes over from the device's last progress: the buffers due since go back at once
        o->head_end_ns = o->progress_ns + o->queued_samples[0] * 1000000000ull / AUDOUT_RATE;
        rt_log("audout: the output device took nothing for %llu ms; buffers go back on the host clock until it plays",
               STALL_NS / 1000000);
        return release_on_host_clock(o, now);
    }
    uint64_t credit = dt * (AUDOUT_RATE * 1002 / 1000) + o->limit_rem;   // frames times 1e9
    o->limit += credit / 1000000000ull * frame_bytes;
    o->limit_rem = credit % 1000000000ull;
    uint64_t cap = c + LIMIT_SLACK_FRAMES * frame_bytes;
    if (o->limit > cap) o->limit = cap;
    uint64_t at = c < o->limit ? c : o->limit;
    int signal = 0;
    while (o->nqueued && o->queued_end[0] <= at) {
        release_head(o);
        signal = 1;
    }
    return signal;
}

static void trace_device(AudioOut *o, uint64_t now) {
    if (now - o->log_ns < 10000000000ull) return;
    o->log_ns = now;
    uint64_t n, bytes, fb = 2ull * o->channels;
    audio_dev_underruns(o->dev, &n, &bytes);
    rt_log("audout: played %llu samples, %u buffers queued, device %llu ms behind, %llu underruns (%llu ms), "
           "%llu stalls", (unsigned long long)o->played, o->nqueued,
           (unsigned long long)((o->put - audio_dev_consumed(o->dev)) / fb * 1000 / AUDOUT_RATE),
           (unsigned long long)n, (unsigned long long)(bytes / fb * 1000 / AUDOUT_RATE), (unsigned long long)o->stalls);
}

// Gives the head buffers back as they play, while started.
static void play_thread(void *p) {
    AudioOut *o = p;
    while (plat_cas32(&o->running, 0, 0)) {
        int signal = 0;
        uint64_t now = kern_now_ns();
        plat_mutex_lock(&o->lock);
        if (o->dev) {
            signal = release_on_device(o, now);
            if (rt_trace & RT_TRACE_AUDIO) trace_device(o, now);
        } else if (o->state == STATE_STARTED)
            signal = release_on_host_clock(o, now);
        plat_mutex_unlock(&o->lock);
        if (signal) kern_event_signal(o->event);
        plat_sleep_ns(1000000);
    }
}

static IpcBuffer in_buffer(const IpcRequest *rq) {
    return rq->na && rq->a[0].size ? rq->a[0] : rq->nx ? rq->x[0] : (IpcBuffer){0};
}
static IpcBuffer out_buffer(const IpcRequest *rq, int *pointer) {
    *pointer = !(rq->nb && rq->b[0].size) && rq->nc && rq->c[0].size;
    return *pointer ? rq->c[0] : rq->nb ? rq->b[0] : (IpcBuffer){0};
}

static void audio_out_handler(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    AudioOut *o = s->state;
    int pointer;
    switch (rq->cmd) {
    case 0: { uint32_t v = o->state; IPC_OUT(rs, v); return; }   // GetAudioOutState
    case 1: case 2:                                               // StartAudioOut, StopAudioOut
        plat_mutex_lock(&o->lock);
        o->state = rq->cmd == 1 ? STATE_STARTED : STATE_STOPPED;
        o->head_end_ns = 0;
        if (o->dev) {
            audio_dev_pause(o->dev, o->state != STATE_STARTED);
            o->tick_ns = kern_now_ns();
            device_anchor(o, o->tick_ns);
        }
        plat_mutex_unlock(&o->lock);
        return;
    case 3: case 7: {   // AppendAudioOutBuffer(Auto)(u64 tag, AudioOutBuffer)
        uint64_t tag = IPC_ARG(rq, uint64_t, 0);
        IpcBuffer b = in_buffer(rq);
        if (b.size < sizeof(AudioOutBuffer)) { rs->result = AUDOUT_R_INVALID; return; }
        AudioOutBuffer ab;
        memcpy(&ab, ipc_guest(b.addr, sizeof ab), sizeof ab);
        plat_mutex_lock(&o->lock);
        uint32_t r = 0;
        if (o->nqueued == AUDOUT_QUEUE) r = AUDOUT_R_BUFFER_FULL;
        else {
            uint64_t bytes = ab.data_size - ab.data_size % (2ull * o->channels);
            const void *pcm = bytes ? ipc_guest(ab.buffer + ab.data_offset, bytes) : NULL;
            if (o->dev) {
                audio_dev_put(o->dev, pcm, (uint32_t)bytes);
                o->put += bytes;
            } else if (pcm)
                audio_dump_write(pcm, (uint32_t)bytes, AUDIO_DUMP_S16, o->channels, AUDOUT_RATE);
            o->queued[o->nqueued] = tag;
            o->queued_end[o->nqueued] = o->put;
            o->queued_samples[o->nqueued++] = bytes / (2ull * o->channels);
        }
        plat_mutex_unlock(&o->lock);
        rs->result = r;
        return;
    }
    case 4: rs->copy[rs->ncopy++] = kern_event_readable(o->event); return;   // RegisterBufferEvent
    case 5: case 8: {   // GetReleasedAudioOutBuffers(Auto) -> u32 count; tags into the output buffer
        IpcBuffer b = out_buffer(rq, &pointer);
        uint64_t *tags = b.size ? ipc_guest(b.addr, b.size) : NULL;
        unsigned room = (unsigned)(b.size / 8);
        plat_mutex_lock(&o->lock);
        uint32_t n = o->nreleased < room ? o->nreleased : room;
        if (tags) memset(tags, 0, room * 8ull);
        for (uint32_t i = 0; i < n; i++) tags[i] = o->released[i];
        o->nreleased -= n;
        memmove(o->released, o->released + n, o->nreleased * sizeof *o->released);
        plat_mutex_unlock(&o->lock);
        if (pointer) rs->xout[rs->nxout++] = (IpcBuffer){b.addr, b.size, b.index};
        IPC_OUT(rs, n);
        return;
    }
    case 6: {   // ContainsAudioOutBuffer(u64 tag) -> bool
        uint64_t tag = IPC_ARG(rq, uint64_t, 0);
        uint8_t v = 0;
        plat_mutex_lock(&o->lock);
        for (unsigned i = 0; i < o->nqueued; i++) v |= o->queued[i] == tag;
        plat_mutex_unlock(&o->lock);
        IPC_OUT(rs, v);
        return;
    }
    case 9: {   // GetAudioOutBufferCount -> u32
        plat_mutex_lock(&o->lock);
        uint32_t v = o->nqueued;
        plat_mutex_unlock(&o->lock);
        IPC_OUT(rs, v);
        return;
    }
    case 10: {   // GetAudioOutPlayedSampleCount -> u64
        plat_mutex_lock(&o->lock);
        uint64_t v = o->played;
        plat_mutex_unlock(&o->lock);
        IPC_OUT(rs, v);
        return;
    }
    case 11: {   // FlushAudioOutBuffers -> bool: the queued buffers count as played
        plat_mutex_lock(&o->lock);
        uint8_t v = o->nqueued != 0;
        while (o->nqueued) release_head(o);
        o->head_end_ns = 0;
        if (o->dev) {
            audio_dev_clear(o->dev);
            device_anchor(o, kern_now_ns());
        }
        plat_mutex_unlock(&o->lock);
        if (v) kern_event_signal(o->event);
        IPC_OUT(rs, v);
        return;
    }
    case 12:   // SetAudioOutVolume
        plat_mutex_lock(&o->lock);
        o->volume = IPC_ARG(rq, float, 0);
        if (o->dev) audio_dev_gain(o->dev, o->volume > 0 ? o->volume : 0);
        plat_mutex_unlock(&o->lock);
        return;
    case 13: { float v = o->volume; IPC_OUT(rs, v); return; }   // GetAudioOutVolume
    default: ipc_unimplemented(s, rq);
    }
}

static void audio_out_close(void *p) {
    AudioOut *o = p;
    plat_xchg32(&o->running, 0);
    int away = kern_core_away();
    plat_thread_join(o->thread);
    kern_core_back(&away);
    kern_handle_close(o->event);
    if (o->dev) {
        uint64_t n, bytes;
        audio_dev_underruns(o->dev, &n, &bytes);
        rt_log("audout: closed after %llu samples, %llu underruns (%llu samples), %llu stalls",
               (unsigned long long)o->played, (unsigned long long)n,
               (unsigned long long)(bytes / (2ull * o->channels)), (unsigned long long)o->stalls);
        audio_dev_close(o->dev);
    } else
        rt_log("audout: closed after %llu samples", (unsigned long long)o->played);
    free(o);
}

static void put_name(const IpcBuffer *b, IpcResponse *rs, int pointer) {
    if (!b->size) return;
    char *dst = ipc_guest(b->addr, b->size);
    size_t n = b->size < sizeof device_name ? b->size : sizeof device_name;
    memset(dst, 0, b->size);
    memcpy(dst, device_name, n);
    if (pointer) rs->xout[rs->nxout++] = (IpcBuffer){b->addr, b->size, b->index};
}

void audout_manager_handler(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    int pointer;
    switch (rq->cmd) {
    case 0: case 2: {   // ListAudioOuts(Auto) -> u32 count; names into the output buffer
        IpcBuffer b = out_buffer(rq, &pointer);
        uint32_t n = b.size ? 1 : 0;
        put_name(&b, rs, pointer);
        IPC_OUT(rs, n);
        return;
    }
    case 1: case 3: {   // OpenAudioOut(Auto)(AudioOutParameter {u32 rate, u16 channels}, u64 aruid; name in; name out)
        uint32_t rate = IPC_ARG(rq, uint32_t, 0);
        uint16_t channels = IPC_ARG(rq, uint16_t, 4);
        if (rate && rate != AUDOUT_RATE) {
            rt_log("audout: OpenAudioOut at %u Hz refused (the output runs at %d Hz)", rate, AUDOUT_RATE);
            rs->result = AUDOUT_R_INVALID;
            return;
        }
        AudioOut *o = calloc(1, sizeof *o);
        if (!o) rt_fatal("audout: allocation");
        plat_mutex_init(&o->lock);
        o->state = STATE_STOPPED;
        o->channels = channels == 6 ? 6 : 2;
        o->volume = 1.0f;
        o->event = kern_event_new();
        o->dev = audio_dev_open(o->channels);
        if (o->dev) audio_dev_pause(o->dev, 1);   // until StartAudioOut
        o->tick_ns = kern_now_ns();
        o->running = 1;
        o->thread = plat_thread_new(play_thread, o, "audout");
        if (!o->thread) rt_fatal("audout: cannot start the play thread");
        IpcBuffer b = out_buffer(rq, &pointer);
        put_name(&b, rs, pointer);
        uint32_t out[4] = {AUDOUT_RATE, o->channels, FORMAT_PCM16, STATE_STOPPED};
        IPC_OUT(rs, out);
        rt_log("audout: %s open %d Hz x%u (%s)", device_name, AUDOUT_RATE, o->channels,
               o->dev ? "to the host's default output" : "silent");
        rs->move[rs->nmove++] = ipc_session_new("IAudioOut", audio_out_handler, o, audio_out_close);
        return;
    }
    default: ipc_unimplemented(s, rq);
    }
}
