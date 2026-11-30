// The host's audio output (audio.h): one SDL3 audio stream per guest audio out on the default playback device, and the
// PLUCKOMP_AUDIO_DUMP WAV writer. audout.c queues the game's PCM here and gives buffers back as the device pulls them.
// Only windowed runs open a device: with --null-gfx, or PLUCKOMP_AUDIO=0, audio_dev_open returns NULL and audout.c
// releases buffers on the host clock as before, so headless runs stay silent and deterministic.
#include "audio.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

struct AudioDev {
    SDL_AudioStream *stream;
    SDL_AudioDeviceID device;
    unsigned frame_bytes;
    uint64_t put;                       // bytes queued to the stream since open (the caller's lock)
    volatile int32_t want;              // 1 while the guest has buffers queued: a device request that finds the stream
                                        // short then is an underrun
    volatile int64_t underrun_bytes, underruns;
};

static volatile int32_t g_sdl_audio;   // 1 initialised, -1 failed

static int audio_wanted(void) {
    return !rt_config()->null_gfx && cfg_bool("PLUCKOMP_AUDIO");
}

// The device thread asks the stream for more than it holds: count the bytes of silence it plays instead.
static void SDLCALL on_get(void *ud, SDL_AudioStream *s, int additional, int total) {
    (void)s, (void)total;
    AudioDev *d = ud;
    if (additional <= 0 || !plat_cas32(&d->want, 0, 0)) return;
    __atomic_add_fetch(&d->underrun_bytes, additional, __ATOMIC_RELAXED);
    __atomic_add_fetch(&d->underruns, 1, __ATOMIC_RELAXED);
}

// The device's final mix, as played (underruns included): PLUCKOMP_AUDIO_DUMP in a windowed run.
static void SDLCALL on_postmix(void *ud, const SDL_AudioSpec *spec, float *buffer, int bytes) {
    (void)ud;
    audio_dump_write(buffer, (uint32_t)bytes, AUDIO_DUMP_F32, (unsigned)spec->channels, (unsigned)spec->freq);
}

AudioDev *audio_dev_open(unsigned channels) {
    if (!audio_wanted()) return NULL;
    int32_t st = __atomic_load_n(&g_sdl_audio, __ATOMIC_ACQUIRE);
    if (!st) {
        st = SDL_InitSubSystem(SDL_INIT_AUDIO) ? 1 : -1;
        if (st < 0) rt_log("audio: no output, SDL audio init failed: %s", SDL_GetError());
        else rt_log("audio: SDL driver %s", SDL_GetCurrentAudioDriver());
        __atomic_store_n(&g_sdl_audio, st, __ATOMIC_RELEASE);
    }
    if (st < 0) return NULL;
    AudioDev *d = calloc(1, sizeof *d);
    if (!d) rt_fatal("audio: allocation");
    SDL_AudioSpec spec = {SDL_AUDIO_S16LE, (int)channels, AUDIO_RATE};
    d->frame_bytes = 2 * channels;
    d->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!d->stream) {
        rt_log("audio: no output, cannot open the default playback device: %s", SDL_GetError());
        free(d);
        return NULL;
    }
    d->device = SDL_GetAudioStreamDevice(d->stream);
    SDL_SetAudioStreamGetCallback(d->stream, on_get, d);
    if (audio_dump_on()) SDL_SetAudioPostmixCallback(d->device, on_postmix, NULL);
    SDL_AudioSpec dev;
    int period = 0;
    if (SDL_GetAudioDeviceFormat(d->device, &dev, &period))
        rt_log("audio: output %s, %d Hz x%d, period %d frames; the game's %d Hz x%u is converted by SDL",
               SDL_GetAudioDeviceName(d->device) ? SDL_GetAudioDeviceName(d->device) : "default", dev.freq,
               dev.channels, period, AUDIO_RATE, channels);
    SDL_ResumeAudioStreamDevice(d->stream);
    return d;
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

void audio_dev_pause(AudioDev *d, int paused) {
    if (paused) SDL_PauseAudioStreamDevice(d->stream);
    else SDL_ResumeAudioStreamDevice(d->stream);
}

void audio_dev_gain(AudioDev *d, float gain) { SDL_SetAudioStreamGain(d->stream, gain); }

void audio_dev_underruns(AudioDev *d, uint64_t *count, uint64_t *bytes) {
    *count = (uint64_t)__atomic_load_n(&d->underruns, __ATOMIC_RELAXED);
    *bytes = (uint64_t)__atomic_load_n(&d->underrun_bytes, __ATOMIC_RELAXED);
}

void audio_dev_close(AudioDev *d) {
    if (!d) return;
    if (audio_dump_on()) SDL_SetAudioPostmixCallback(d->device, NULL, NULL);
    SDL_DestroyAudioStream(d->stream);   // closes the logical device SDL_OpenAudioDeviceStream opened
    free(d);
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
