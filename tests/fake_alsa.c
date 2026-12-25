// fake ALSA for src/audio.c's host test: a ring buffer at 48 kHz stereo S16 whose drain the test times by hand
// (the host has no sound device, and BlueALSA's transport is what must not see a writer stop).
#include <string.h>

#include <alsa/asoundlib.h>

struct fake_alsa_pcm {
    snd_pcm_uframes_t buffer, queued, start_threshold;
    bool xrun, open;
};

static struct fake_alsa_pcm g;
static snd_pcm_hw_params_t g_hw;
static uint64_t written, audible, max_write;
static unsigned writes;

int snd_pcm_open(snd_pcm_t** pcm, const char* name, int stream, int mode)
{
    (void)name; (void)stream; (void)mode;
    memset(&g, 0, sizeof g);
    memset(&g_hw, 0, sizeof g_hw);
    g_hw.rate = 48000;
    g.open = true;
    *pcm = &g;
    return 0;
}
int snd_pcm_close(snd_pcm_t* pcm) { (void)pcm; g.open = false; return 0; }
const char* snd_strerror(int err) { (void)err; return "fake"; }

int snd_pcm_hw_params_any(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw)
{
    (void)pcm; (void)hw; return 0;
}
int snd_pcm_hw_params_set_access(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, int access)
{
    (void)pcm; (void)hw; return access == SND_PCM_ACCESS_RW_INTERLEAVED ? 0 : -EINVAL;
}
int snd_pcm_hw_params_set_format(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, int format)
{
    (void)pcm; (void)hw; return format == SND_PCM_FORMAT_S16_LE ? 0 : -EINVAL;
}
int snd_pcm_hw_params_set_channels(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, unsigned channels)
{
    (void)pcm; (void)hw; return channels == 2 ? 0 : -EINVAL;
}
int snd_pcm_hw_params_set_rate_near(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, unsigned* rate, int* dir)
{
    (void)pcm; (void)dir; hw->rate = *rate; return 0;
}
int snd_pcm_hw_params_set_buffer_time_near(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, unsigned* us, int* dir)
{
    (void)pcm; (void)dir; hw->buffer_us = *us; return 0;
}
int snd_pcm_hw_params_set_period_time_near(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw, unsigned* us, int* dir)
{
    (void)pcm; (void)dir; hw->period_us = *us; return 0;
}
int snd_pcm_hw_params(snd_pcm_t* pcm, snd_pcm_hw_params_t* hw)
{
    hw->buffer_size = (snd_pcm_uframes_t)((uint64_t)hw->rate * hw->buffer_us / 1000000);
    hw->period_size = (snd_pcm_uframes_t)((uint64_t)hw->rate * hw->period_us / 1000000);
    g.buffer = hw->buffer_size;
    return g.buffer ? 0 : -EINVAL;
}
int snd_pcm_hw_params_get_buffer_size(const snd_pcm_hw_params_t* hw, snd_pcm_uframes_t* frames)
{
    *frames = hw->buffer_size;
    return 0;
}
int snd_pcm_hw_params_get_period_size(const snd_pcm_hw_params_t* hw, snd_pcm_uframes_t* frames, int* dir)
{
    (void)dir; *frames = hw->period_size;
    return 0;
}

int snd_pcm_sw_params_current(snd_pcm_t* pcm, snd_pcm_sw_params_t* sw)
{
    (void)pcm; (void)sw; return 0;
}
int snd_pcm_sw_params_set_start_threshold(snd_pcm_t* pcm, snd_pcm_sw_params_t* sw, snd_pcm_uframes_t frames)
{
    (void)pcm; sw->start_threshold = frames; return 0;
}
int snd_pcm_sw_params(snd_pcm_t* pcm, snd_pcm_sw_params_t* sw)
{
    (void)pcm; g.start_threshold = sw->start_threshold; return 0;
}

snd_pcm_sframes_t snd_pcm_avail(snd_pcm_t* pcm)
{
    (void)pcm;
    if (g.xrun) return -EPIPE;
    return (snd_pcm_sframes_t)(g.buffer - g.queued);
}
int snd_pcm_recover(snd_pcm_t* pcm, int err, int silent)
{
    (void)pcm; (void)silent;
    if (err == -EPIPE) g.xrun = false;
    return err == -EPIPE ? 0 : err;
}
int snd_pcm_prepare(snd_pcm_t* pcm)
{
    (void)pcm; g.queued = 0; g.xrun = false;
    return 0;
}
snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t* pcm, const void* data, snd_pcm_uframes_t frames)
{
    (void)pcm;
    if (g.xrun) return -EPIPE;
    snd_pcm_uframes_t free = g.buffer - g.queued;
    if (!free) return -EAGAIN;
    if (frames > free) frames = free;
    const int16_t* s = data;
    bool any = false;
    for (size_t i = 0; i < frames * 2; i++)
        if (s[i]) { any = true; break; }
    g.queued += frames;
    written += frames;
    if (any) audible += frames;
    if (frames > max_write) max_write = frames;
    writes++;
    return (snd_pcm_sframes_t)frames;
}
int snd_pcm_drop(snd_pcm_t* pcm) { (void)pcm; g.queued = 0; return 0; }
int snd_pcm_delay(snd_pcm_t* pcm, snd_pcm_sframes_t* delay)
{
    (void)pcm; *delay = (snd_pcm_sframes_t)g.queued;
    return 0;
}

// ---- the test's side ----------------------------------------------------------------------------------------------
void fake_alsa_advance(snd_pcm_uframes_t frames)
{
    g.queued = frames >= g.queued ? 0 : g.queued - frames;
}
void fake_alsa_xrun(void) { g.xrun = true; }
void fake_alsa_reset_stats(void) { written = audible = max_write = 0; writes = 0; }
snd_pcm_uframes_t fake_alsa_buffer(void) { return g.buffer; }
snd_pcm_uframes_t fake_alsa_queued(void) { return g.queued; }
uint64_t fake_alsa_written_frames(void) { return written; }
uint64_t fake_alsa_audible_frames(void) { return audible; }
uint64_t fake_alsa_max_write(void) { return max_write; }
unsigned fake_alsa_writes(void) { return writes; }
