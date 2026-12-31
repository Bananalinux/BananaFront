// audio_miao.c: the Miyoo Mini Flip's sound, SigmaStar MI AO through the device's stock libraries in /config/lib
// (dlopen: nothing of SigmaStar's is linked or shipped). ALSA there (mi_alsa) plays at about 2/3 speed, so it is
// not used. The declarations are written from SigmaStar's MI AO API reference (v2.121), with the frame layout the
// device's libmi_ao.so actually reads (apVirAddr[16]: u32Len at offset 84, from MI_AO_SendFrame's disassembly).
// - BF_AUDIO_RATE (32 kHz on the Flip: the GBA's 32,768 Hz needs only a small resample), stereo S16, u32ChnCnt 2
//   (with 1 the stereo frames play at half speed).
// - The channel's queue is 64 KB (512 ms): MI AO never says it is full in time to keep latency down, so the queue's
//   fill is read every refresh (MI_AO_QueryChnStat) and kept at the target (32 ms by default: 20-37 ms, no dry-outs
//   at 400 MHz under an 11 ms frame, PHASE1). Dynamic rate control works on that fill as audio.c's does on ALSA's.
// - The queue is fed once per refresh from the main loop (bf_audio_flush), after the core's frames.
// - The volume is here too (bf_audio_volume_set): only the program that opened MI AO can set its level.
// - The device switched on and off quietly: opened at -60 dB and raised to the level over the first frames, faded to
//   -60 dB with what is queued played out before it's switched off. Opened and closed at the level, a game's start and
//   end popped in the speaker (a tester, 2026-12-30; the menu opens and closes it too, sound.cpp).
// - At volume 0 the game is silence: -60 dB, the least MI AO has, could still be heard (a tester).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "audio.h"
#include "bf.h"

typedef int MI_S32;
typedef unsigned MI_U32;
typedef unsigned long long MI_U64;

typedef struct {
    int eSamplerate, eBitwidth, eWorkmode, eSoundmode;
    MI_U32 u32FrmNum, u32PtNumPerFrm, u32CodecChnCnt, u32ChnCnt;
    struct { int eFmt, eMclk, bSyncClock; } i2s;
} mi_attr;
typedef struct { MI_U32 total, free_, busy; } mi_chn_state;  // bytes
typedef struct {
    int eBitwidth, eSoundmode;
    void* apVirAddr[16];
    MI_U64 u64TimeStamp;
    MI_U32 u32Seq, u32Len, au32PoolId[2];
} mi_frame;
// (on the 32-bit device; the PC's test, with 64-bit pointers, lays it out further on and never reaches a real MI AO)
_Static_assert(sizeof(void*) != 4 || offsetof(mi_frame, u32Len) == 84, "the device's libmi_ao.so reads u32Len at 84");

static struct {
    MI_S32 (*SYS_Init)(void);
    MI_S32 (*SetPubAttr)(int, void*);
    MI_S32 (*Enable)(int);
    MI_S32 (*Disable)(int);
    MI_S32 (*EnableChn)(int, int);
    MI_S32 (*DisableChn)(int, int);
    MI_S32 (*SendFrame)(int, int, void*, MI_S32);
    MI_S32 (*QueryChnStat)(int, int, void*);
    MI_S32 (*SetVolume)(int, MI_S32);
} mi;

static bool on;
static size_t target, cap;  // frames: the fill aimed for, and the most let into the queue (twice that)
static bf_resampler rs;
static double base_ratio = 1.0, cur_ratio = 1.0, drc_delta = 0.005;
static bool muted, paused;
static int16_t* acc;  // this refresh's sound, resampled, waiting for bf_audio_flush
static size_t acc_n, acc_cap;
static bf_audio_stats st;
static double audio_ms;
static int set_db = -60;  // the level MI AO has now: under the volume's while it rises after the device is opened

static void* lib(const char* name, int flags)
{
    char p[96];
    snprintf(p, sizeof p, "/config/lib/%s", name);
    void* h = dlopen(p, flags);
    return h ? h : dlopen(name, flags);
}
#define SYM(h, f, n) ((*(void**)&mi.f = dlsym(h, n)) != NULL)

// frames now in the channel's queue
static size_t queued(void)
{
    union { mi_chn_state s; unsigned char pad[64]; } u;  // (zero padding: a newer SDK may have added fields)
    memset(&u, 0, sizeof u);
    if (mi.QueryChnStat(0, 0, &u) != 0) return 0;
    return u.s.busy / 4;
}

static void send(const int16_t* data, size_t frames)
{
    while (frames) {
        const size_t n = frames > 1024 ? 1024 : frames;
        union { mi_frame f; unsigned char pad[256]; } u;
        memset(&u, 0, sizeof u);
        u.f.eBitwidth = 0;   // 16 bit
        u.f.eSoundmode = 1;  // stereo
        u.f.apVirAddr[0] = (void*)data;
        u.f.u32Len = (MI_U32)(n * 4);
        if (mi.SendFrame(0, 0, &u.f, -1) != 0) { st.dropped += frames; return; }
        st.written += n;
        data += n * 2;
        frames -= n;
    }
}

static void send_silence(size_t frames)
{
    static const int16_t z[2 * 256];
    while (frames) {
        const size_t n = frames > 256 ? 256 : frames;
        send(z, n);
        frames -= n;
    }
}

bool bf_audio_open(const char* device, int latency_ms)
{
    (void)device;
    if (on) return true;
    dlopen("/config/lib/libcam_os_wrapper.so", RTLD_NOW | RTLD_GLOBAL);  // (libmi_ao uses it without naming it)
    void* sys = lib("libmi_sys.so", RTLD_NOW | RTLD_GLOBAL);
    void* ao = sys ? lib("libmi_ao.so", RTLD_NOW) : NULL;
    if (!ao) { bf_log("audio: MI AO: %s", dlerror()); return false; }
    if (!SYM(sys, SYS_Init, "MI_SYS_Init") || !SYM(ao, SetPubAttr, "MI_AO_SetPubAttr") || !SYM(ao, Enable, "MI_AO_Enable") ||
        !SYM(ao, Disable, "MI_AO_Disable") || !SYM(ao, EnableChn, "MI_AO_EnableChn") ||
        !SYM(ao, DisableChn, "MI_AO_DisableChn") || !SYM(ao, SendFrame, "MI_AO_SendFrame") ||
        !SYM(ao, QueryChnStat, "MI_AO_QueryChnStat") || !SYM(ao, SetVolume, "MI_AO_SetVolume")) {
        bf_log("audio: MI AO: a function missing from the libraries");
        return false;
    }
    mi.SYS_Init();
    union { mi_attr a; unsigned char pad[256]; } u;
    memset(&u, 0, sizeof u);
    u.a.eSamplerate = BF_AUDIO_RATE;
    u.a.eBitwidth = 0;   // 16 bit
    u.a.eWorkmode = 0;   // I2S master
    u.a.eSoundmode = 1;  // stereo
    u.a.u32PtNumPerFrm = 256;
    u.a.u32ChnCnt = 2;
    MI_S32 e;
    if ((e = mi.SetPubAttr(0, &u.a)) != 0 || (e = mi.Enable(0)) != 0 || (e = mi.EnableChn(0, 0)) != 0) {
        bf_log("audio: MI AO setup failed (0x%x): is another program (audioserver) holding the device?", (unsigned)e);
        mi.Disable(0);
        return false;
    }
    on = true;
    // (at the least, raised to the volume's level by bf_audio_flush over the first frames: no pop as it starts)
    set_db = -60;
    mi.SetVolume(0, set_db);
    if (latency_ms < 32) latency_ms = 32;
    target = (size_t)latency_ms * BF_AUDIO_RATE / 1000;
    cap = target * 2;
    bf_resampler_reset(&rs);
    send_silence(target);
    bf_log("audio: MI AO %d Hz stereo, queue kept at %d ms, volume %d", BF_AUDIO_RATE, latency_ms, bf_audio_volume());
    return true;
}

// The level, 0-100, as BananaOS's other devices have it, in <data>/volume so it carries to the next game. 100 is
// -8 dB (MI AO takes -60 to +30; the Flip's speaker distorts in loud passages at 0 dB and still at -4, heard on the
// device), each step 0.32 dB down to -40 at 1; 0 is -60, the least MI AO has. 75 = -16 dB.
static int vol_db(int level) { return level == 0 ? -60 : -40 + level * 32 / 100; }
static int vol_level = -1;
static void vol_path(char* p, size_t n) { snprintf(p, n, "%s/volume", bf_data_dir()); }
int bf_audio_volume(void)
{
    int v = __atomic_load_n(&vol_level, __ATOMIC_RELAXED);
    if (v >= 0) return v;
    char p[256];
    vol_path(p, sizeof p);
    v = 75;
    FILE* f = fopen(p, "r");
    if (f) {
        if (fscanf(f, "%d", &v) != 1) v = 75;
        fclose(f);
    }
    v = v < 0 ? 0 : v > 100 ? 100 : v;
    __atomic_store_n(&vol_level, v, __ATOMIC_RELAXED);
    return v;
}
// (from the main loop's volume keys and from the menu's worker thread: still rising after the start, the rise goes on
// to the new level)
void bf_audio_volume_set(int level)
{
    level = level < 0 ? 0 : level > 100 ? 100 : level;
    const int old = __atomic_exchange_n(&vol_level, level, __ATOMIC_RELAXED);
    if (on && set_db >= vol_db(old)) { set_db = vol_db(level); mi.SetVolume(0, set_db); }
    if (old == level) return;
    char p[256], b[8];
    vol_path(p, sizeof p);
    const int n = snprintf(b, sizeof b, "%d\n", level);
    bf_write_file(p, b, (size_t)n);
}

void bf_audio_set_rate(double core_rate, double core_fps, double display_hz, bool vsync_locked)
{
    double in = core_rate;
    if (vsync_locked && core_fps > 0 && display_hz > 0) in = core_rate * display_hz / core_fps;
    base_ratio = BF_AUDIO_RATE / in;
    cur_ratio = base_ratio;
}

void bf_audio_mute(bool m) { muted = m; if (m) acc_n = 0; }
double bf_audio_ms_take(void) { const double v = audio_ms; audio_ms = 0; return v; }

size_t bf_audio_batch(const int16_t* data, size_t frames)
{
    if (!on || muted || paused || !frames) return frames;
    const double t = bf_now_ms();
    const size_t want = (size_t)(frames * cur_ratio) + 8;
    if (acc_n + want > acc_cap) { acc_cap = (acc_n + want) * 2; acc = realloc(acc, acc_cap * 4); }
    acc_n += bf_resample(&rs, data, frames, acc + acc_n * 2, want, cur_ratio);
    audio_ms += bf_now_ms() - t;
    return frames;
}

void bf_audio_flush(void)
{
    if (!on || paused || !acc_n) { acc_n = 0; return; }
    const double t0 = bf_now_ms();
    size_t q = queued();
    if (q == 0) {
        // ran dry: back to the target with silence, so DRC doesn't have to climb back from empty
        st.underruns++;
        send_silence(target);
        q = target;
    }
    // the ratio for the next frame's sound, from the fill before this frame's goes in (0.5 = at the target)
    const double fill = (double)q / cap;
    cur_ratio = bf_drc_ratio(base_ratio, fill, drc_delta);
    st.fill_sum += fill;
    st.fill_n++;
    // (rising to the volume after the start: 12 dB a frame, -60 to the level in about 5 frames)
    const int want = vol_db(bf_audio_volume());
    if (set_db < want) { set_db = set_db + 12 < want ? set_db + 12 : want; mi.SetVolume(0, set_db); }
    size_t n = acc_n;
    if (q + n > cap) { st.dropped += q + n - cap; n = q < cap ? cap - q : 0; }
    if (bf_audio_volume() == 0) memset(acc, 0, n * 4);  // (0: silence, not -60 dB)
    send(acc, n);
    acc_n = 0;
    audio_ms += bf_now_ms() - t0;
}

// the menu: the game's sound stops (what's queued plays out: at most 2 x the target)
void bf_audio_pause(bool p)
{
    paused = p;
    acc_n = 0;
    if (on && !p) {
        bf_resampler_reset(&rs);
        const size_t q = queued();
        if (q < target) send_silence(target - q);
    }
}

// stereo frames at BF_AUDIO_RATE straight to the queue (the menu's sounds); past the cap they're dropped
void bf_audio_raw(const int16_t* data, size_t frames)
{
    if (!on || bf_audio_volume() == 0) return;
    const size_t q = queued();
    if (q >= cap) return;
    send(data, frames < cap - q ? frames : cap - q);
}

void bf_audio_get_stats(bf_audio_stats* out, bool reset)
{
    *out = st;
    out->ratio = cur_ratio;
    out->base_ratio = base_ratio;
    out->buffer_ms = on ? cap * 1000.0 / BF_AUDIO_RATE : 0;
    if (reset) memset(&st, 0, sizeof st);
}

double bf_audio_delay_ms(void) { return on ? queued() * 1000.0 / BF_AUDIO_RATE : 0; }

void bf_audio_close(void)
{
    if (!on) return;
    // faded to the least over about 20 ms while the queue plays, then what is left of it played out (at most 150 ms):
    // cut off mid-sound at the level, the speaker popped
    for (int db = set_db - 6; db > -60; db -= 6) { mi.SetVolume(0, db); usleep(2000); }
    mi.SetVolume(0, -60);
    for (int i = 0; i < 75 && queued() > 0; i++) usleep(2000);
    mi.DisableChn(0, 0);
    mi.Disable(0);
    on = false;
    free(acc);
    acc = NULL;
    acc_cap = acc_n = 0;
}
