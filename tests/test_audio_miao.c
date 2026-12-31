// test_audio_miao.c: the Miyoo Mini Flip's sound (audio_miao.c) on the PC, against stand-ins for MI AO (dlopen and
// dlsym are this file's: no SigmaStar library). A tester heard a pop as a game started and ended, and the game at
// volume 0 (MI AO's least, -60 dB). Checks: opened at -60 dB and raised to the level over the first frames, faded to
// -60 dB before the channel stops, and silence sent at volume 0.
#include <dlfcn.h>
static void* fake_dlopen(const char* name, int flags);
static void* fake_dlsym(void* h, const char* name);
#define dlopen fake_dlopen
#define dlsym fake_dlsym
#include "../src/audio_miao.c"
#undef dlopen
#undef dlsym

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// what MI AO was told, in order: a volume (dB), or 1000 + a call (1001 the channel stopped)
static int calls[4096], ncalls;
static unsigned busy_bytes, busy_at_stop = 1;
static int last_first, sent_nonzero;
static void rec(int v) { if (ncalls < 4096) calls[ncalls++] = v; }
enum { DISABLE_CHN = 1001 };

static MI_S32 f_ok(void) { return 0; }
static MI_S32 f_attr(int d, void* a) { (void)d; (void)a; return 0; }
static MI_S32 f_dev(int d) { (void)d; return 0; }
static MI_S32 f_chn(int d, int c) { (void)d; (void)c; return 0; }
static MI_S32 f_disable_chn(int d, int c) { (void)d; (void)c; rec(DISABLE_CHN); busy_at_stop = busy_bytes; busy_bytes = 0; return 0; }
static MI_S32 f_volume(int d, MI_S32 db) { (void)d; rec(db); return 0; }
static MI_S32 f_send(int d, int c, void* fr, MI_S32 ms)
{
    (void)d; (void)c; (void)ms;
    const mi_frame* f = fr;
    const int16_t* s = f->apVirAddr[0];
    for (unsigned i = 0; i < f->u32Len / 2; i++) if (s[i]) sent_nonzero = 1;
    last_first = s[0];
    busy_bytes += f->u32Len;
    return 0;
}
// (the queue plays 4 KB between two looks: closing waits for it to play out)
static MI_S32 f_stat(int d, int c, void* p)
{
    (void)d; (void)c;
    mi_chn_state* s = p;
    s->total = 65536;
    s->busy = busy_bytes;
    s->free_ = 65536 - busy_bytes;
    busy_bytes = busy_bytes > 4096 ? busy_bytes - 4096 : 0;
    return 0;
}

static void* fake_dlopen(const char* name, int flags) { (void)flags; return (void*)name; }
static void* fake_dlsym(void* h, const char* name)
{
    (void)h;
    static const struct { const char* n; void* f; } T[] = {
        { "MI_SYS_Init", (void*)f_ok }, { "MI_AO_SetPubAttr", (void*)f_attr }, { "MI_AO_Enable", (void*)f_dev },
        { "MI_AO_Disable", (void*)f_dev }, { "MI_AO_EnableChn", (void*)f_chn }, { "MI_AO_DisableChn", (void*)f_disable_chn },
        { "MI_AO_SendFrame", (void*)f_send }, { "MI_AO_QueryChnStat", (void*)f_stat }, { "MI_AO_SetVolume", (void*)f_volume } };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) if (!strcmp(T[i].n, name)) return T[i].f;
    return NULL;
}

// a frame of the game's sound, every sample v
static void frame(int16_t v)
{
    static int16_t pcm[2 * 546];
    for (size_t i = 0; i < sizeof pcm / sizeof pcm[0]; i++) pcm[i] = v;
    busy_bytes = 4 * 1024;  // (about the target: nothing dropped)
    bf_audio_batch(pcm, 546);
    bf_audio_flush();
}

int main(void)
{
    char dir[] = "/tmp/bf-miao-XXXXXX";
    if (!mkdtemp(dir)) return 1;
    setenv("BANANAFRONT_DATA", dir, 1);
    bf_audio_volume_set(50);  // (-24 dB)
    bf_audio_set_rate(32768, 59.73, 59.73, false);

    CHECK(bf_audio_open(NULL, 32));
    CHECK(ncalls >= 1 && calls[0] == -60);  // the first level it's given: the least
    for (int i = 0; i < 10; i++) frame(1000);
    CHECK(calls[ncalls - 1] == -24);  // raised to the level
    int steps = 0, rising = 1;
    for (int i = 1; i < ncalls; i++) { if (calls[i] < calls[i - 1]) rising = 0; steps++; }
    CHECK(rising && steps >= 3);  // in steps, never down on the way
    CHECK(sent_nonzero && last_first == 1000);

    // the volume key while it plays: at once
    bf_audio_volume_set(100);
    CHECK(calls[ncalls - 1] == -8);

    // volume 0: silence
    bf_audio_volume_set(0);
    sent_nonzero = 0;
    for (int i = 0; i < 3; i++) frame(1000);
    CHECK(!sent_nonzero);
    bf_audio_volume_set(50);
    for (int i = 0; i < 3; i++) frame(1000);
    CHECK(sent_nonzero);

    // closed: down to -60 dB in steps, then the channel stopped
    const int from = ncalls;
    bf_audio_close();
    int stop_at = -1;
    for (int i = from; i < ncalls; i++) if (calls[i] == DISABLE_CHN) stop_at = i;
    CHECK(stop_at > from + 2);
    CHECK(stop_at > 0 && calls[stop_at - 1] == -60);
    for (int i = from + 1; i < stop_at; i++) CHECK(calls[i] < calls[i - 1]);
    CHECK(busy_at_stop == 0);  // what was queued played out first

    char rm[64];
    snprintf(rm, sizeof rm, "rm -rf '%s'", dir);
    if (system(rm) != 0) {}
    fprintf(stderr, "test_audio_miao: %s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
