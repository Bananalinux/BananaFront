// fake ALSA for src/audio.c's host test: the few calls it makes, over a ring buffer the test drains itself.
// (Placed before src on the include path, so <alsa/asoundlib.h> finds this instead of the system's.)
#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define SND_PCM_STREAM_PLAYBACK 0
#define SND_PCM_NONBLOCK 1
#define SND_PCM_ACCESS_RW_INTERLEAVED 3
#define SND_PCM_FORMAT_S16_LE 2

typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;
typedef struct fake_alsa_pcm snd_pcm_t;

typedef struct {
    unsigned rate, buffer_us, period_us;
    snd_pcm_uframes_t buffer_size, period_size;
} snd_pcm_hw_params_t;

typedef struct { snd_pcm_uframes_t start_threshold; } snd_pcm_sw_params_t;

#define snd_pcm_hw_params_alloca(p) do { *(p) = __builtin_alloca(sizeof **p); } while (0)
#define snd_pcm_sw_params_alloca(p) do { *(p) = __builtin_alloca(sizeof **p); } while (0)

int snd_pcm_open(snd_pcm_t** pcm, const char* name, int stream, int mode);
int snd_pcm_close(snd_pcm_t* pcm);
const char* snd_strerror(int err);

int snd_pcm_hw_params_any(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw);
int snd_pcm_hw_params_set_access(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, int access);
int snd_pcm_hw_params_set_format(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, int format);
int snd_pcm_hw_params_set_channels(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, unsigned channels);
int snd_pcm_hw_params_set_rate_near(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, unsigned* rate, int* dir);
int snd_pcm_hw_params_set_buffer_time_near(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, unsigned* us, int* dir);
int snd_pcm_hw_params_set_period_time_near(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, unsigned* us, int* dir);
int snd_pcm_hw_params(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw);
int snd_pcm_hw_params_get_buffer_size(const snd_pcm_hw_params_t* hw, snd_pcm_uframes_t* frames);
int snd_pcm_hw_params_get_period_size(const snd_pcm_hw_params_t* hw, snd_pcm_uframes_t* frames, int* dir);

int snd_pcm_sw_params_current(snd_pcm_t* pcm, snd_pcm_sw_params_t* sw);
int snd_pcm_sw_params_set_start_threshold(snd_pcm_t* pcm, snd_pcm_sw_params_t* sw, snd_pcm_uframes_t frames);
int snd_pcm_sw_params(snd_pcm_t* pcm, snd_pcm_sw_params_t* sw);

snd_pcm_sframes_t snd_pcm_avail(snd_pcm_t* pcm);
int snd_pcm_recover(snd_pcm_t* pcm, int err, int silent);
int snd_pcm_prepare(snd_pcm_t* pcm);
snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t* pcm, const void* data, snd_pcm_uframes_t frames);
int snd_pcm_drop(snd_pcm_t* pcm);
int snd_pcm_delay(snd_pcm_t* pcm, snd_pcm_sframes_t* delay);

// ---- the test's side of the device ------------------------------------------------------------------------------
void fake_alsa_advance(snd_pcm_uframes_t frames);  // what the device took out of the ring
void fake_alsa_xrun(void);                         // the next query sees EPIPE
void fake_alsa_reset_stats(void);
snd_pcm_uframes_t fake_alsa_buffer(void);
snd_pcm_uframes_t fake_alsa_queued(void);
uint64_t fake_alsa_written_frames(void);   // frames accepted by writei, silence and all
uint64_t fake_alsa_audible_frames(void);   // frames with any nonzero sample
uint64_t fake_alsa_max_write(void);        // the largest single writei
unsigned fake_alsa_writes(void);
