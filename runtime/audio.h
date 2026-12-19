// The host's audio output (audio_sdl.c): what audout.c plays the game's mix through and audio_mixer.c plays the audio
// renderer's mix through. Every stream plays on one shared logical device, following the default unless an output is selected.
#pragma once

// Reapply the master, stream and source gains after a focus change or a menu edit.
void audio_apply_volume(void);
#include <stdint.h>

#define AUDIO_RATE 48000   // audout's output rate: the game's PCM goes to the device at this rate

typedef struct AudioDev AudioDev;

// An SDL3 stream of PCM16 at AUDIO_RATE with `channels` channels on the shared playback device, started. NULL when this run plays no audio: --null-gfx, PLUCKOMP_AUDIO=0, or no device.
AudioDev *audio_dev_open(unsigned channels);
void audio_dev_close(AudioDev *d);   // NULL is fine
// Fills `frames` interleaved float frames of the stream's channels; runs on SDL's device thread.
typedef void (*AudioPullFn)(void *ud, float *out, uint32_t frames);
// A float stream at `rate` with `channels` (at most 8) channels that the device pulls through `pull`, started. NULL as
// for audio_dev_open. SDL converts it to the device's rate and channels.
AudioDev *audio_dev_open_pull(unsigned channels, unsigned rate, AudioPullFn pull, void *ud);
// The device's period in its own frames (0 unknown); its rate in *rate.
int audio_dev_period(AudioDev *d, unsigned *rate);
// The calls below are not thread-safe against each other: audout.c makes them under its lock. audio_dev_pause unbinds
// this stream alone; the other streams on the device play on.
void audio_dev_put(AudioDev *d, const void *pcm, uint32_t bytes);
// Bytes of what audio_dev_put queued that the device has taken (or audio_dev_clear dropped).
uint64_t audio_dev_consumed(AudioDev *d);
void audio_dev_clear(AudioDev *d);          // drops what the device has not taken yet
void audio_dev_pause(AudioDev *d, int paused);
void audio_dev_gain(AudioDev *d, float gain);
void audio_dev_want(AudioDev *d, int want);   // 1 while the guest has buffers queued (for the underrun count)
// Device requests the stream could not fill while the guest had buffers queued, and the bytes of silence played.
void audio_dev_underruns(AudioDev *d, uint64_t *count, uint64_t *bytes);

// PLUCKOMP_AUDIO_DUMP=FILE: a WAV of the output. Windowed runs write the device's final mix as played (every stream,
// audout's and the renderer's; float, the device's rate and channels, underruns included); runs without a device write
// audout's PCM as appended (the renderer mixes nothing then).
enum { AUDIO_DUMP_S16, AUDIO_DUMP_F32 };
int audio_dump_on(void);
void audio_dump_write(const void *samples, uint32_t bytes, int format, unsigned channels, unsigned rate);
void audio_dump_finish(void);   // rewrites the header; at exit (perf.c prof_write)
