// The host's audio output (audio.h): one logical SDL3 playback device on the default output, shared by every stream
// bound to it (SDL mixes them): one PCM16 stream per guest audio out (audout.c, which queues the game's PCM here and gives
// buffers back as the device pulls them) and one float stream per audio renderer (audio_mixer.c, which the device pulls
// its mix from); and the PLUCKOMP_AUDIO_DUMP WAV writer, fed from the shared device's postmix, so a windowed dump holds
// every stream as played. Only windowed runs open a device: with --null-gfx, or PLUCKOMP_AUDIO=0, the open calls return
// NULL, audout.c releases buffers on the host clock and the renderer mixes nothing, so headless runs stay silent and
// deterministic.
#include "audio.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

#define PULL_CHANNELS_MAX 8

struct AudioDev {
    SDL_AudioStream *stream;
    unsigned frame_bytes;
    int bound;                          // audio_dev_pause: a paused stream is unbound, the others play on
    uint64_t put;                       // bytes queued to the stream since open (the caller's lock)
    volatile int32_t want;              // 1 while the guest has buffers queued: a device request that finds the stream
                                        // short then is an underrun
    volatile int64_t underrun_bytes, underruns;
    AudioPullFn pull;                   // pull streams (audio_dev_open_pull): fills the device's request
    void *pull_ud;
};

static volatile int32_t g_sdl_audio;   // 1 initialised, -1 failed
// The shared logical device, opened by the first stream and closed with the last. g_lock is a spin lock: opening and
// closing are rare and short.
static volatile int32_t g_lock;
static SDL_AudioDeviceID g_device;
static int g_users;

static int audio_wanted(void) {
    return !rt_config()->null_gfx && cfg_bool("PLUCKOMP_AUDIO");
}

static void lock(void) { while (plat_cas32(&g_lock, 1, 0) != 0) plat_yield(); }   // 0 -> 1
static void unlock(void) { plat_xchg32(&g_lock, 0); }

// The device thread asks the stream for more than it holds: count the bytes of silence it plays instead.
static void SDLCALL on_get(void *ud, SDL_AudioStream *s, int additional, int total) {
    (void)s, (void)total;
    AudioDev *d = ud;
    if (additional <= 0 || !plat_cas32(&d->want, 0, 0)) return;
    __atomic_add_fetch(&d->underrun_bytes, additional, __ATOMIC_RELAXED);
    __atomic_add_fetch(&d->underruns, 1, __ATOMIC_RELAXED);
}

// A pull stream: the device thread takes `additional` bytes, which the owner's callback fills at once.
static void SDLCALL on_pull(void *ud, SDL_AudioStream *s, int additional, int total) {
    (void)total;
    AudioDev *d = ud;
    float tmp[PULL_CHANNELS_MAX * 1024];
    const unsigned chunk = (unsigned)(sizeof tmp / d->frame_bytes);
    while (additional > 0) {
        unsigned frames = (unsigned)additional / d->frame_bytes;
        if (!frames) break;
        if (frames > chunk) frames = chunk;
        d->pull(d->pull_ud, tmp, frames);
        if (!SDL_PutAudioStreamData(s, tmp, (int)(frames * d->frame_bytes))) break;
        additional -= (int)(frames * d->frame_bytes);
    }
}

// The device's final mix, as played (underruns included): PLUCKOMP_AUDIO_DUMP in a windowed run.
static void SDLCALL on_postmix(void *ud, const SDL_AudioSpec *spec, float *buffer, int bytes) {
    (void)ud;
    audio_dump_write(buffer, (uint32_t)bytes, AUDIO_DUMP_F32, (unsigned)spec->channels, (unsigned)spec->freq);
}

// The shared device, opened on first use; 0 when there is none. Takes a user reference on success.
static SDL_AudioDeviceID device_get(void) {
    lock();
    int32_t st = __atomic_load_n(&g_sdl_audio, __ATOMIC_ACQUIRE);
    if (!st) {
        st = SDL_InitSubSystem(SDL_INIT_AUDIO) ? 1 : -1;
        if (st < 0) rt_log("audio: no output, SDL audio init failed: %s", SDL_GetError());
        else rt_log("audio: SDL driver %s", SDL_GetCurrentAudioDriver());
        __atomic_store_n(&g_sdl_audio, st, __ATOMIC_RELEASE);
    }
    if (st > 0 && !g_device) {
        g_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, NULL);   // SDL follows the default
        if (!g_device) rt_log("audio: no output, cannot open the default playback device: %s", SDL_GetError());
        else {
            SDL_AudioSpec dev;
            int period = 0;
            if (SDL_GetAudioDeviceFormat(g_device, &dev, &period))
                rt_log("audio: output %s, %d Hz x%d, period %d frames; SDL converts and mixes every stream into it",
                       SDL_GetAudioDeviceName(g_device) ? SDL_GetAudioDeviceName(g_device) : "default", dev.freq,
                       dev.channels, period);
            if (audio_dump_on()) SDL_SetAudioPostmixCallback(g_device, on_postmix, NULL);
        }
    }
    SDL_AudioDeviceID id = st > 0 ? g_device : 0;
    if (id) g_users++;
    unlock();
    return id;
}

static void device_put(void) {
    lock();
    if (g_device && !--g_users) {
        if (audio_dump_on()) SDL_SetAudioPostmixCallback(g_device, NULL, NULL);
        SDL_CloseAudioDevice(g_device);
        g_device = 0;
    }
    unlock();
}

static AudioDev *stream_new(SDL_AudioFormat format, unsigned channels, unsigned rate) {
    if (!audio_wanted()) return NULL;
    if (!device_get()) return NULL;
    AudioDev *d = calloc(1, sizeof *d);
    if (!d) rt_fatal("audio: allocation");
    SDL_AudioSpec spec = {format, (int)channels, (int)rate};
    d->frame_bytes = (unsigned)SDL_AUDIO_BYTESIZE(format) * channels;
    d->stream = SDL_CreateAudioStream(&spec, NULL);
    if (!d->stream) {
        rt_log("audio: no output, cannot create a stream: %s", SDL_GetError());
        free(d);
        device_put();
        return NULL;
    }
    return d;
}

static int stream_bind(AudioDev *d) {
    if (!SDL_BindAudioStream(g_device, d->stream)) {
        rt_log("audio: cannot bind a stream to the output: %s", SDL_GetError());
        return 0;
    }
    d->bound = 1;
    return 1;
}

AudioDev *audio_dev_open(unsigned channels) {
    AudioDev *d = stream_new(SDL_AUDIO_S16LE, channels, AUDIO_RATE);
    if (!d) return NULL;
    SDL_SetAudioStreamGetCallback(d->stream, on_get, d);
    stream_bind(d);
    return d;
}

AudioDev *audio_dev_open_pull(unsigned channels, unsigned rate, AudioPullFn pull, void *ud) {
    if (!channels || channels > PULL_CHANNELS_MAX) return NULL;
    AudioDev *d = stream_new(SDL_AUDIO_F32, channels, rate);
    if (!d) return NULL;
    d->pull = pull;
    d->pull_ud = ud;
    SDL_SetAudioStreamGetCallback(d->stream, on_pull, d);
    if (!stream_bind(d)) {
        audio_dev_close(d);
        return NULL;
    }
    return d;
}

int audio_dev_period(AudioDev *d, unsigned *rate) {
    SDL_AudioSpec dev = {0};
    int period = 0;
    SDL_GetAudioDeviceFormat(g_device, &dev, &period);
    (void)d;
    if (rate) *rate = dev.freq > 0 ? (unsigned)dev.freq : AUDIO_RATE;
    return period;
}

void audio_dev_put(AudioDev *d, const void *pcm, uint32_t bytes) {
    if (bytes && SDL_PutAudioStreamData(d->stream, pcm, (int)bytes)) d->put += bytes;
}

uint64_t audio_dev_consumed(AudioDev *d) {
    int q = SDL_GetAudioStreamQueued(d->stream);
    if (q < 0) q = 0;
    return (uint64_t)q > d->put ? 0 : d->put - (uint64_t)q;
}

void audio_dev_clear(AudioDev *d) { SDL_ClearAudioStream(d->stream); }

void audio_dev_want(AudioDev *d, int want) { plat_xchg32(&d->want, want ? 1 : 0); }

// Pausing one stream must not pause the others on the shared device: a paused stream is unbound, and keeps what it has
// queued until it is bound again.
void audio_dev_pause(AudioDev *d, int paused) {
    if (paused && d->bound) {
        SDL_UnbindAudioStream(d->stream);
        d->bound = 0;
    } else if (!paused && !d->bound)
        stream_bind(d);
}

void audio_dev_gain(AudioDev *d, float gain) { SDL_SetAudioStreamGain(d->stream, gain); }

void audio_dev_underruns(AudioDev *d, uint64_t *count, uint64_t *bytes) {
    *count = (uint64_t)__atomic_load_n(&d->underruns, __ATOMIC_RELAXED);
    *bytes = (uint64_t)__atomic_load_n(&d->underrun_bytes, __ATOMIC_RELAXED);
}

void audio_dev_close(AudioDev *d) {
    if (!d) return;
    SDL_DestroyAudioStream(d->stream);   // unbinds it; returns once a running callback of it has finished
    free(d);
    device_put();
}

// ---- PLUCKOMP_AUDIO_DUMP: a WAV of the output. The header is rewritten every half second of samples, so a run that
// ends without audio_dump_finish (a crash, a kill) leaves a readable file short of at most that much.
static struct {
    PlatMutex lock;
    volatile int32_t state;   // 0 not looked at, 1 open, -1 off
    FILE *f;
    int format;
    unsigned channels, rate;
    uint64_t data, since_header;
} D;

int audio_dump_on(void) {
    int32_t s = __atomic_load_n(&D.state, __ATOMIC_ACQUIRE);
    if (s) return s > 0;
    static volatile int32_t once;
    if (!plat_xchg32(&once, 1)) {
        plat_mutex_init(&D.lock);
        const char *path = cfg_get("PLUCKOMP_AUDIO_DUMP");
        if (path) {
            D.f = fopen(path, "wb");
            if (!D.f) rt_log("audio: cannot write the dump %s", path);
            else rt_log("audio: dumping the output to %s", path);
        }
        __atomic_store_n(&D.state, D.f ? 1 : -1, __ATOMIC_RELEASE);
    } else
        while (!__atomic_load_n(&D.state, __ATOMIC_ACQUIRE)) plat_yield();
    return __atomic_load_n(&D.state, __ATOMIC_ACQUIRE) > 0;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }

static void write_header(void) {
    uint8_t h[44];
    unsigned bytes = D.format == AUDIO_DUMP_F32 ? 4 : 2;
    uint32_t data = D.data > 0xffffffd0u ? 0xffffffd0u : (uint32_t)D.data;
    memcpy(h, "RIFF", 4), put32(h + 4, 36 + data), memcpy(h + 8, "WAVEfmt ", 8), put32(h + 16, 16);
    put16(h + 20, D.format == AUDIO_DUMP_F32 ? 3 : 1), put16(h + 22, (uint16_t)D.channels), put32(h + 24, D.rate);
    put32(h + 28, D.rate * D.channels * bytes), put16(h + 32, (uint16_t)(D.channels * bytes)), put16(h + 34, (uint16_t)(bytes * 8));
    memcpy(h + 36, "data", 4), put32(h + 40, data);
    long at = ftell(D.f);
    fseek(D.f, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, D.f);
    fseek(D.f, at < (long)sizeof h ? (long)sizeof h : at, SEEK_SET);
    fflush(D.f);
}

void audio_dump_write(const void *samples, uint32_t bytes, int format, unsigned channels, unsigned rate) {
    if (!audio_dump_on() || !bytes) return;
    plat_mutex_lock(&D.lock);
    if (D.f && !D.rate) {   // the first writer sets the format
        D.format = format, D.channels = channels, D.rate = rate;
        write_header();
    }
    if (D.f && D.format == format && D.channels == channels && D.rate == rate) {
        fwrite(samples, 1, bytes, D.f);
        D.data += bytes;
        D.since_header += bytes;
        if (D.since_header >= (uint64_t)D.rate * D.channels * (format == AUDIO_DUMP_F32 ? 4 : 2) / 2) {
            D.since_header = 0;
            write_header();
        }
    }
    plat_mutex_unlock(&D.lock);
}

void audio_dump_finish(void) {
    if (__atomic_load_n(&D.state, __ATOMIC_ACQUIRE) <= 0) return;
    plat_mutex_lock(&D.lock);
    if (D.f && D.rate) write_header();
    plat_mutex_unlock(&D.lock);
}
