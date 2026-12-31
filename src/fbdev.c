// fbdev.c: the game on the Miyoo Mini Flip's panel (SigmaStar SSD202D, /dev/fb0: 752x560 ARGB8888, no DRM, no GPU).
// - Three pages in the framebuffer (yres_virtual raised to 3 x 560; the mode it had is put back at close). The game's
//   picture is drawn into a page not on the panel, then FBIOPAN_DISPLAY shows it. On this driver the pan itself waits
//   for the vsync that shows the page: calling FBIO_WAITFORVSYNC after it as well halves the rate (29.8 fps, PHASE1).
// - The drawing and the pan run on a thread of their own, pinned to the second core: the main loop's core frame and
//   the scale overlap, and gpSP leaves the second core idle. The thread writes an eventfd after each flip; that is
//   bf_video_fd, the flip event main polls for.
// - The panel is mounted upside down (the framebuffer's first line is the bottom of the screen): every picture is
//   drawn turned 180 degrees (prow).
// - The GBA's 240x160 RGB565 picture goes up 3x (720x480) by NEON at the top of the screen, centred across, the
//   80 rows below left for the border (scale_neon: 2.2 ms at 400 MHz, 0.7 ms at 1.2 GHz, PHASE1). Any other size:
//   the largest whole multiple that fits, plain C, nearest.
// - A repeated picture (dupe) is FBIO_WAITFORVSYNC alone: the pan of the page already shown may not wait.
// - The in-game menu's canvas is a panel-sized buffer in RAM, copied into a page (its alpha set opaque) and shown.
// - The overlay (the screen border, pop-ups) has no plane of its own here: the flip thread blends it into the page.
//   Outside the game's rectangle only when it changed since that page last got it (the game never draws there, so
//   a border costs nothing per frame); over the game only the rows and pixels a pop-up covers (compose_inside).
// - No shader.
#define _GNU_SOURCE
#include <arm_neon.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "bf.h"
#include "libretro.h"
#include "video.h"

#ifndef FBIO_WAITFORVSYNC
#define FBIO_WAITFORVSYNC _IOW('F', 0x20, uint32_t)
#endif

#define NPAGE 3

enum job_kind { JOB_NONE, JOB_GAME, JOB_DUPE, JOB_CANVAS, JOB_QUIT };

static struct {
    int fd, efd;
    struct fb_var_screeninfo var, var0;  // as set, and as found (put back at close)
    uint32_t* map;
    size_t map_len;
    int w, h, stride;  // the panel, and a line in pixels
    int shown;         // the page on the panel
    double refresh;
    enum bf_scale scale;
    // the core's pictures: two buffers, the one being drawn by the core and the one the thread scales
    uint8_t* gb[2];
    size_t gcap[2];
    unsigned gw[2], gh[2];
    int gfmt[2], gpitch[2];
    int cur, last;  // the buffer bf_video_begin hands out; the last one committed (-1 none)
    int drawn_rect[NPAGE][4];  // where each page's picture last went (a change redraws everything around it)
    // the menu's canvas
    uint32_t* cv[2];
    int cv_shown;
    bool in_canvas;
    // the thread
    pthread_t th;
    bool th_up;
    pthread_mutex_t mu;
    pthread_cond_t cond;
    enum job_kind job;
    int job_arg;
    bool pending;          // (main's side) a job posted, its flip event not read yet
    double last_flip;      // written by the thread before it writes efd
    unsigned long flips, dupes;
    double scale_ms;       // the thread's drawing time, summed (the stats line)
    // the overlay (the border, pop-ups): the frontend draws into ov[ov_w] on its own thread, _show publishes it as
    // ov_cur (-1: none). ov_mu guards the swap and the flip thread's reading of ov_cur
    pthread_mutex_t ov_mu;
    uint32_t* ov[2];
    int ov_rows[2], ov_w, ov_cur;
    unsigned ov_gen;              // +1 at each _show: a page whose page_gen differs gets the outside of the game again
    unsigned page_gen[NPAGE];
    int16_t (*span)[2];           // per row: the published overlay's x0, x1 with alpha inside the game (x0 >= x1: none)
    unsigned span_gen;            // the ov_gen the spans are for (0: none)
    int span_rect[4];             // and the game rectangle
    int fixed[4];                 // the border's hole (bf_video_fixed_rect; w 0: none)
} F = { .fd = -1, .efd = -1, .last = -1, .cv_shown = -1, .ov_cur = -1, .ov_gen = 1, .ov_mu = PTHREAD_MUTEX_INITIALIZER };

static inline uint32_t* page(int k) { return F.map + (size_t)k * F.stride * F.h; }

static void clear_page(int k)
{
    uint32_t* p = page(k);
    for (int y = 0; y < F.h; y++)
        for (int x = 0; x < F.w; x++) p[(size_t)y * F.stride + x] = 0xFF000000u;
}

// The panel is mounted upside down: the framebuffer's first line is the bottom of the screen and its first pixel the
// right edge. Everything is drawn turned 180 degrees: the point (x, y) as the player sees it is (W-1-x, H-1-y) here.
static inline uint32_t* prow(int pg, int y) { return page(pg) + (size_t)(F.h - 1 - y) * F.stride; }

static inline uint32x4_t rev4(uint32x4_t p) { return vcombine_u32(vrev64_u32(vget_high_u32(p)), vrev64_u32(vget_low_u32(p))); }

// 240x160 RGB565 -> ARGB8888 3x at (ox, oy) as seen, 8 pixels at a time, turned 180 degrees; each output line is
// stored three times from registers (no reads from the framebuffer, which is uncached)
static void scale3_neon(const uint16_t* src, int spitch_px, int pg, int ox, int oy, int w, int h)
{
    const uint8x8_t alpha = vdup_n_u8(0xFF);
    for (int y = 0; y < h; y++) {
        const uint16_t* s = src + (size_t)y * spitch_px;
        uint32_t* d0 = prow(pg, oy + y * 3);
        uint32_t *d1 = d0 - F.stride, *d2 = d1 - F.stride;  // (the next lines down the screen are earlier in memory)
        for (int x = 0; x < w; x += 8) {
            const uint16x8_t p = vld1q_u16(s + x);
            uint8x8_t r = vshrn_n_u16(p, 8);                   // rrrrrggg
            uint8x8_t g = vshrn_n_u16(vshlq_n_u16(p, 5), 8);   // gggggg00
            uint8x8_t b = vshrn_n_u16(vshlq_n_u16(p, 11), 8);  // bbbbb000
            r = vsri_n_u8(r, r, 5);  // (the top bits copied into the low ones: 31 -> 255)
            g = vsri_n_u8(g, g, 6);
            b = vsri_n_u8(b, b, 5);
            const uint8x8x2_t bg = vzip_u8(b, g), ra = vzip_u8(r, alpha);
            const uint16x8_t lo = vcombine_u16(vreinterpret_u16_u8(bg.val[0]), vreinterpret_u16_u8(bg.val[1]));
            const uint16x8_t hi = vcombine_u16(vreinterpret_u16_u8(ra.val[0]), vreinterpret_u16_u8(ra.val[1]));
            const uint16x8x2_t wd = vzipq_u16(lo, hi);
            // the 8 pixels right to left: the 24 they become start at the column of the last one's third copy
            const uint32x4_t p0 = rev4(vreinterpretq_u32_u16(wd.val[1])), p1 = rev4(vreinterpretq_u32_u16(wd.val[0]));
            const uint32x4x3_t t0 = { { p0, p0, p0 } }, t1 = { { p1, p1, p1 } };
            const int c = F.w - (ox + x * 3 + 24);
            uint32_t* o = d0 + c;
            vst3q_u32(o, t0); vst3q_u32(o + 12, t1);
            o = d1 + c;
            vst3q_u32(o, t0); vst3q_u32(o + 12, t1);
            o = d2 + c;
            vst3q_u32(o, t0); vst3q_u32(o + 12, t1);
        }
    }
}

static inline uint32_t px565(uint16_t c)
{
    const uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return 0xFF000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

// where a w x h picture goes: its whole-number scale, and its top-left corner: in the border's hole when there is
// one (centred in it), else centred on the panel (a system with no border of its own sat at the top with black
// below, 2026-12-31)
static int place(unsigned w, unsigned h, int* ox, int* oy)
{
    // (fit and stretch are whole multiples too, until the 2D engine's filtered scale is in)
    const bool hole = F.fixed[2] > 0 && F.fixed[3] > 0;
    const int aw = hole ? F.fixed[2] : F.w, ah = hole ? F.fixed[3] : F.h;
    const int sx = aw / (int)w, sy = ah / (int)h;
    int s = sx < sy ? sx : sy;
    if (s < 1) s = 1;
    *ox = (hole ? F.fixed[0] : 0) + (aw - (int)w * s) / 2;
    *oy = (hole ? F.fixed[1] : 0) + (ah - (int)h * s) / 2;
    if (*ox < 0) *ox = 0;
    if (*oy < 0) *oy = 0;
    if (*ox + (int)w * s > F.w) *ox = F.w - (int)w * s;
    if (*oy + (int)h * s > F.h) *oy = F.h - (int)h * s;
    return s;
}

// straight-alpha ARGB over an opaque pixel
static inline uint32_t blend(uint32_t o, uint32_t d)
{
    const uint32_t a = o >> 24;
    if (a == 255) return o;
    if (a == 0) return d;
    const uint32_t na = 255 - a;
    const uint32_t rb = ((o & 0xFF00FFu) * a + (d & 0xFF00FFu) * na + 0x800080u) >> 8 & 0xFF00FFu;
    const uint32_t g = ((o & 0xFF00u) * a + (d & 0xFF00u) * na + 0x8000u) >> 8 & 0xFF00u;
    return 0xFF000000u | rb | g;
}

// The overlay outside the game's rectangle (the border, a pop-up's part over it): written into a page only when the
// overlay changed since that page last got it, since the game never draws there. Black where there is no overlay.
static void compose_outside(int pg, const int g[4])
{
    const int b = F.ov_cur;
    const uint32_t* ov = b >= 0 ? F.ov[b] : NULL;
    const int rows = b >= 0 ? F.ov_rows[b] : 0;
    for (int y = 0; y < F.h; y++) {
        uint32_t* d = prow(pg, y) + F.w - 1;
        const uint32_t* o = ov && y < rows ? ov + (size_t)y * F.w : NULL;
        const bool in = y >= g[1] && y < g[1] + g[3];
        for (int x = 0; x < F.w; x++) {
            if (in && x == g[0]) { x += g[2] - 1; continue; }  // (the game's own pixels)
            d[-x] = o ? blend(o[x], 0xFF000000u) : 0xFF000000u;
        }
    }
    F.page_gen[pg] = F.ov_gen;
}

// the published overlay's pixels inside the game's rectangle, per row (computed when the overlay or the rectangle
// changes: a border's hole has none, so it costs nothing per frame)
static void make_spans(const int g[4])
{
    const int b = F.ov_cur;
    if (!F.span && !(F.span = malloc(sizeof *F.span * (size_t)F.h))) return;
    for (int y = 0; y < F.h; y++) {
        F.span[y][0] = 1; F.span[y][1] = 0;
        if (b < 0 || y >= F.ov_rows[b] || y < g[1] || y >= g[1] + g[3]) continue;
        const uint32_t* o = F.ov[b] + (size_t)y * F.w;
        int x0 = g[0], x1 = g[0] + g[2];
        while (x0 < x1 && !(o[x0] >> 24)) x0++;
        while (x1 > x0 && !(o[x1 - 1] >> 24)) x1--;
        F.span[y][0] = (int16_t)x0; F.span[y][1] = (int16_t)x1;
    }
    F.span_gen = F.ov_gen;
    memcpy(F.span_rect, g, sizeof F.span_rect);
}

// the overlay over the game, after its picture went into the page (pop-ups: only their rows, only their pixels)
static void compose_inside(int pg, const int g[4])
{
    if (F.ov_cur < 0) return;
    if (F.span_gen != F.ov_gen || memcmp(F.span_rect, g, sizeof F.span_rect)) make_spans(g);
    if (!F.span) return;
    const uint32_t* ov = F.ov[F.ov_cur];
    for (int y = g[1]; y < g[1] + g[3]; y++) {
        const int x0 = F.span[y][0], x1 = F.span[y][1];
        if (x0 >= x1) continue;
        uint32_t* d = prow(pg, y) + F.w - 1;
        const uint32_t* o = ov + (size_t)y * F.w;
        for (int x = x0; x < x1; x++)
            if (o[x] >> 24) d[-x] = blend(o[x], d[-x]);
    }
}

// the picture's pixels into the page, nothing else
static void draw_picture(int b, int pg, int ox, int oy, int s)
{
    const unsigned w = F.gw[b], h = F.gh[b];
    const uint8_t* src = F.gb[b];
    const int sp = F.gpitch[b];
    if (F.gfmt[b] == RETRO_PIXEL_FORMAT_RGB565 && s == 3 && w % 8 == 0) {
        scale3_neon((const uint16_t*)src, sp / 2, pg, ox, oy, (int)w, (int)h);
        return;
    }
    // (turned 180 degrees: a line's pixels right to left from column W-1-ox, its copies on the lines before it)
    const bool x8 = F.gfmt[b] == RETRO_PIXEL_FORMAT_XRGB8888;
    const int right = F.w - 1 - ox, span = (int)w * s;
    for (unsigned y = 0; y < h; y++) {
        uint32_t* d = prow(pg, oy + (int)y * s) + right;
        if (x8) {
            const uint32_t* r = (const uint32_t*)(src + (size_t)y * sp);
            for (unsigned x = 0; x < w; x++)
                for (int k = 0; k < s; k++) d[-(int)(x * s + k)] = r[x] | 0xFF000000u;
        } else {
            const uint16_t* r = (const uint16_t*)(src + (size_t)y * sp);
            for (unsigned x = 0; x < w; x++) {
                const uint32_t c = px565(r[x]);
                for (int k = 0; k < s; k++) d[-(int)(x * s + k)] = c;
            }
        }
        uint32_t* first = d - (span - 1);
        for (int k = 1; k < s; k++) memcpy(first - (size_t)k * F.stride, first, (size_t)span * 4);
    }
}

// a game picture into a page: the picture, the overlay outside it when that changed (or the rectangle moved), the
// overlay over it
static void draw_game(int b, int pg)
{
    const unsigned w = F.gw[b], h = F.gh[b];
    if (w == 0 || h == 0 || (int)w > F.w || (int)h > F.h) return;
    int ox, oy;
    const int s = place(w, h, &ox, &oy);
    const int g[4] = { ox, oy, (int)w * s, (int)h * s };
    if (memcmp(F.drawn_rect[pg], g, sizeof g)) { memcpy(F.drawn_rect[pg], g, sizeof g); F.page_gen[pg] = 0; }
    draw_picture(b, pg, ox, oy, s);
    pthread_mutex_lock(&F.ov_mu);
    if (F.page_gen[pg] != F.ov_gen) compose_outside(pg, g);
    compose_inside(pg, g);
    pthread_mutex_unlock(&F.ov_mu);
}

static void draw_canvas(int k, int pg)
{
    const uint32_t* s = F.cv[k];
    for (int y = 0; y < F.h; y++) {
        uint32_t* d = prow(pg, y) + F.w - 1;
        const uint32_t* r = s + (size_t)y * F.w;
        for (int x = 0; x < F.w; x++) d[-x] = r[x] | 0xFF000000u;
    }
    memset(F.drawn_rect[pg], 0, sizeof F.drawn_rect[pg]);  // (the game's next picture there: the whole page again)
}

static bool pan(int pg)
{
    struct fb_var_screeninfo v = F.var;
    v.xoffset = 0;
    v.yoffset = (uint32_t)(pg * F.h);
    if (ioctl(F.fd, FBIOPAN_DISPLAY, &v) < 0) { bf_log("video: FBIOPAN_DISPLAY: %s", strerror(errno)); return false; }
    F.shown = pg;
    return true;
}

static void* flip_thread(void* a)
{
    (void)a;
    cpu_set_t cs;
    CPU_ZERO(&cs);
    CPU_SET(1, &cs);
    pthread_setaffinity_np(pthread_self(), sizeof cs, &cs);  // (fails quietly on one core)
    for (;;) {
        pthread_mutex_lock(&F.mu);
        while (F.job == JOB_NONE) pthread_cond_wait(&F.cond, &F.mu);
        const enum job_kind j = F.job;
        const int arg = F.job_arg;
        F.job = JOB_NONE;
        pthread_mutex_unlock(&F.mu);
        if (j == JOB_QUIT) break;
        const double t0 = bf_now_ms();
        if (j == JOB_DUPE) {
            uint32_t z = 0;
            ioctl(F.fd, FBIO_WAITFORVSYNC, &z);
            F.dupes++;
        } else {
            const int pg = (F.shown + 1) % NPAGE;
            if (j == JOB_GAME) draw_game(arg, pg);
            else draw_canvas(arg, pg);
            F.scale_ms += bf_now_ms() - t0;
            pan(pg);
            F.flips++;
        }
        const double tf = bf_now_ms();
        __atomic_store(&F.last_flip, &tf, __ATOMIC_RELEASE);
        const uint64_t one = 1;
        if (write(F.efd, &one, sizeof one) < 0) bf_log("video: eventfd: %s", strerror(errno));
    }
    return NULL;
}

static void post(enum job_kind j, int arg)
{
    pthread_mutex_lock(&F.mu);
    F.job = j;
    F.job_arg = arg;
    pthread_cond_signal(&F.cond);
    pthread_mutex_unlock(&F.mu);
    F.pending = true;
}

// the job in flight done (the menu's calls block, as kms.c's do)
static void wait_idle(void)
{
    while (F.pending) {
        struct pollfd p = { F.efd, POLLIN, 0 };
        if (poll(&p, 1, 1000) <= 0) { bf_log("video: no flip event in a second"); F.pending = false; break; }
        bf_video_events();
    }
}

bool bf_video_open(const bf_video_opts* o)
{
    F.scale = o->scale;
    F.fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (F.fd < 0) { bf_log("video: /dev/fb0: %s", strerror(errno)); return false; }
    struct fb_fix_screeninfo fix;
    if (ioctl(F.fd, FBIOGET_VSCREENINFO, &F.var0) < 0 || ioctl(F.fd, FBIOGET_FSCREENINFO, &fix) < 0) {
        bf_log("video: fb0 info: %s", strerror(errno));
        close(F.fd); F.fd = -1;
        return false;
    }
    F.var = F.var0;
    if (F.var.bits_per_pixel != 32) bf_log("video: fb0 is %u bpp, not 32: the colours will be wrong", F.var.bits_per_pixel);
    F.var.yres_virtual = F.var.yres * NPAGE;
    F.var.yoffset = 0;
    if (ioctl(F.fd, FBIOPUT_VSCREENINFO, &F.var) < 0 || ioctl(F.fd, FBIOGET_VSCREENINFO, &F.var) < 0 ||
        F.var.yres_virtual < F.var.yres * NPAGE || ioctl(F.fd, FBIOGET_FSCREENINFO, &fix) < 0) {
        bf_log("video: fb0 with %d pages: %s", NPAGE, strerror(errno));
        ioctl(F.fd, FBIOPUT_VSCREENINFO, &F.var0);
        close(F.fd); F.fd = -1;
        return false;
    }
    F.w = (int)F.var.xres;
    F.h = (int)F.var.yres;
    F.stride = (int)(fix.line_length / 4);
    F.map_len = (size_t)fix.line_length * F.var.yres_virtual;
    F.map = mmap(NULL, F.map_len, PROT_READ | PROT_WRITE, MAP_SHARED, F.fd, 0);
    if (F.map == MAP_FAILED) {
        bf_log("video: fb0 mmap: %s", strerror(errno));
        F.map = NULL;
        ioctl(F.fd, FBIOPUT_VSCREENINFO, &F.var0);
        close(F.fd); F.fd = -1;
        return false;
    }
    for (int k = 0; k < NPAGE; k++) clear_page(k);
    pan(0);
    // the panel: 59.65 Hz, from the flips themselves (bananafront's vblank stat; PHASE0's interrupt count gave 59.60);
    // BANANAFRONT_HZ for another panel
    const char* hz = getenv("BANANAFRONT_HZ");
    F.refresh = hz && atof(hz) > 30 ? atof(hz) : 59.65;
    F.efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    pthread_mutex_init(&F.mu, NULL);
    pthread_cond_init(&F.cond, NULL);
    if (F.efd < 0 || pthread_create(&F.th, NULL, flip_thread, NULL) != 0) {
        bf_log("video: the flip thread: %s", strerror(errno));
        bf_video_close();
        return false;
    }
    F.th_up = true;
    bf_log("video: fb0 %dx%d, %d pages (line %d px), %.2f Hz, flips on the second core", F.w, F.h, NPAGE, F.stride,
           F.refresh);
    return true;
}

void* bf_video_begin(unsigned w, unsigned h, int fmt, float aspect, int* pitch)
{
    (void)aspect;
    const int b = F.cur;
    const int bpp = fmt == RETRO_PIXEL_FORMAT_XRGB8888 ? 4 : 2;
    const int p = (int)((w * bpp + 15) & ~15u);
    const size_t need = (size_t)p * h;
    if (need > F.gcap[b]) {
        free(F.gb[b]);
        if (posix_memalign((void**)&F.gb[b], 64, need) != 0) { F.gb[b] = NULL; F.gcap[b] = 0; return NULL; }
        F.gcap[b] = need;
    }
    F.gw[b] = w; F.gh[b] = h; F.gfmt[b] = fmt; F.gpitch[b] = p;
    *pitch = p;
    return F.gb[b];
}

bool bf_video_commit(bool dupe)
{
    if (F.fd < 0 || F.pending) return false;
    if (dupe || !F.gb[F.cur]) post(JOB_DUPE, 0);
    else {
        post(JOB_GAME, F.cur);
        F.last = F.cur;
        F.cur ^= 1;
    }
    return true;
}

bool bf_video_flip_pending(void) { return F.pending; }
int bf_video_fd(void) { return F.efd; }
void bf_video_events(void)
{
    uint64_t n;
    if (read(F.efd, &n, sizeof n) == sizeof n) F.pending = false;
}
double bf_video_refresh(void) { return F.refresh; }
bool bf_video_match_rate(double fps) { (void)fps; return false; }
int bf_video_size(int* w, int* h) { *w = F.w; *h = F.h; return 0; }
double bf_video_last_flip_ms(void)
{
    double t;
    __atomic_load(&F.last_flip, &t, __ATOMIC_ACQUIRE);
    return t;
}

uint32_t* bf_video_grab(int* w, int* h)
{
    const int b = F.last;
    if (b < 0 || !F.gb[b]) return NULL;
    const unsigned gw = F.gw[b], gh = F.gh[b];
    uint32_t* out = malloc((size_t)gw * gh * 4);
    if (!out) return NULL;
    for (unsigned y = 0; y < gh; y++) {
        const uint8_t* r = F.gb[b] + (size_t)y * F.gpitch[b];
        for (unsigned x = 0; x < gw; x++)
            out[y * gw + x] = F.gfmt[b] == RETRO_PIXEL_FORMAT_XRGB8888 ? ((const uint32_t*)r)[x] | 0xFF000000u
                                                                       : px565(((const uint16_t*)r)[x]);
    }
    *w = (int)gw;
    *h = (int)gh;
    return out;
}

int bf_video_canvas(uint32_t** px, int* pitch, int* w, int* h)
{
    if (F.fd < 0) return -1;
    wait_idle();
    const int k = F.cv_shown == 0 ? 1 : 0;
    if (!F.cv[k] && !(F.cv[k] = calloc((size_t)F.w * F.h, 4))) return -1;
    *px = F.cv[k];
    *pitch = F.w * 4;
    *w = F.w;
    *h = F.h;
    return k;
}

void bf_video_canvas_show(int k)
{
    if (F.fd < 0 || k < 0 || k > 1 || !F.cv[k]) return;
    wait_idle();
    post(JOB_CANVAS, k);
    wait_idle();
    F.cv_shown = k;
    F.in_canvas = true;
}

void bf_video_canvas_done(void)
{
    if (F.fd < 0 || !F.in_canvas) return;
    F.in_canvas = false;
    F.cv_shown = -1;
    wait_idle();
    if (F.last >= 0) { post(JOB_GAME, F.last); wait_idle(); }
}

bool bf_video_shader(const char* name) { (void)name; return false; }
bool bf_video_wants_xrgb(void) { return false; }
void bf_video_shader_off(void) {}
const char* bf_video_shader_name(void) { return ""; }
void bf_video_set_scale(enum bf_scale s) { F.scale = s; }
enum bf_scale bf_video_get_scale(void) { return F.scale; }
// the overlay to draw in: the panel's width x rows (from the top), ARGB, straight alpha; the one not published
uint32_t* bf_video_overlay(int rows, int* pitch, int* w)
{
    if (F.fd < 0) return NULL;
    if (rows < 1 || rows > F.h) rows = F.h;
    pthread_mutex_lock(&F.ov_mu);
    const int k = F.ov_w;
    pthread_mutex_unlock(&F.ov_mu);
    if (!F.ov[k] && !(F.ov[k] = calloc((size_t)F.w * F.h, 4))) return NULL;
    F.ov_rows[k] = rows;
    *pitch = F.w * 4;
    *w = F.w;
    return F.ov[k];
}

// published (on: what was just drawn goes up with the next picture) or taken down; either way every page gets the
// outside of the game again
void bf_video_overlay_show(bool on)
{
    pthread_mutex_lock(&F.ov_mu);
    if (on && F.ov[F.ov_w]) {
        F.ov_cur = F.ov_w;
        F.ov_w ^= 1;
    } else if (!on)
        F.ov_cur = -1;
    if (++F.ov_gen == 0) F.ov_gen = 1;  // (0 means "never" in page_gen)
    pthread_mutex_unlock(&F.ov_mu);
}

bool bf_video_has_overlay(void) { return F.fd >= 0; }
void bf_video_fixed_rect(int x, int y, int w, int h) { F.fixed[0] = x; F.fixed[1] = y; F.fixed[2] = w; F.fixed[3] = h; }

void bf_video_close(void)
{
    if (F.fd < 0) return;
    if (F.th_up) {
        wait_idle();
        post(JOB_QUIT, 0);
        pthread_join(F.th, NULL);
        F.pending = false;
        F.th_up = false;
    }
    bf_log("video: %lu flips, %lu repeats, drawing %.2f ms a flip", F.flips, F.dupes, F.flips ? F.scale_ms / F.flips : 0);
    // the page shown copied to the first one, so the mode put back keeps the last picture on the panel
    if (F.map && F.shown != 0) memcpy(page(0), page(F.shown), (size_t)F.stride * F.h * 4);
    ioctl(F.fd, FBIOPUT_VSCREENINFO, &F.var0);
    if (F.map) munmap(F.map, F.map_len);
    F.map = NULL;
    close(F.fd);
    F.fd = -1;
    if (F.efd >= 0) close(F.efd);
    F.efd = -1;
    for (int i = 0; i < 2; i++) {
        free(F.gb[i]); F.gb[i] = NULL; F.gcap[i] = 0;
        free(F.cv[i]); F.cv[i] = NULL;
        free(F.ov[i]); F.ov[i] = NULL;
    }
    free(F.span);
    F.span = NULL;
    F.ov_cur = -1;
    F.span_gen = 0;
}
