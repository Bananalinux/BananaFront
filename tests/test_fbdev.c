// test_fbdev.c: fbdev.c's drawing on a PC, under qemu-arm (make flip-test): the Flip's framebuffer in RAM, every
// pixel checked against a reference written separately from fbdev.c's code. The panel is mounted upside down, so the
// reference reads the page as the player sees it: (x, y) on the screen is (W-1-x, H-1-y) in memory.
// - the GBA's 240x160 RGB565 at 3x (NEON), 256x224 RGB565 at 2x and 160x144 XRGB8888 at 3x (C)
// - the menu's canvas
// - a border PNG (argv[1]: 752x560, the game's hole transparent) with the game in its hole: the game's pixels
//   untouched, the border blended over black around it, and a second picture into the same page leaving it alone
// - a half-transparent pop-up over the game: blended over the game's pixels, nothing else changed
// What the player would see is written to <argv[2]>/flip-*.png to look at.
#define _GNU_SOURCE
#include "../src/fbdev.c"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "../src/third_party/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../src/third_party/stb/stb_image_write.h"

#include <stdarg.h>
#include <stdio.h>
#include <time.h>

void bf_log(const char* fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
    fputc('\n', stderr);
}
double bf_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

enum { W = 752, H = 560, STRIDE = 752 };

static uint32_t seen(int pg, int x, int y) { return page(pg)[(size_t)(H - 1 - y) * STRIDE + (W - 1 - x)]; }

static uint32_t ref565(uint16_t c)
{
    const unsigned r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    return 0xFF000000u | (unsigned)(r * 255 / 31.0 + 0.5) << 16 | (unsigned)(g * 255 / 63.0 + 0.5) << 8 |
           (unsigned)(b * 255 / 31.0 + 0.5);
}
// the colour rounding of the bit copies (r << 3 | r >> 2) is within 1 of the exact scale
static bool near(uint32_t a, uint32_t b)
{
    for (int s = 0; s < 32; s += 8) {
        const int d = (int)(a >> s & 255) - (int)(b >> s & 255);
        if (d < -1 || d > 1) return false;
    }
    return true;
}
static uint32_t ref_blend(uint32_t o, uint32_t d)
{
    const double a = (o >> 24) / 255.0;
    uint32_t r = 0xFF000000u;
    for (int s = 0; s < 24; s += 8) r |= (uint32_t)((o >> s & 255) * a + (d >> s & 255) * (1 - a) + 0.5) << s;
    return r;
}

static uint32_t rng = 12345;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }

static void reset(void)
{
    memset(F.map, 0, (size_t)STRIDE * H * NPAGE * 4);
    memset(F.drawn_rect, 0, sizeof F.drawn_rect);
    memset(F.page_gen, 0, sizeof F.page_gen);
    memset(F.fixed, 0, sizeof F.fixed);
    bf_video_overlay_show(false);
}

// a w x h picture of the core into game buffer 0, random
static void picture(unsigned w, unsigned h, int fmt)
{
    int pitch;
    uint8_t* p = bf_video_begin(w, h, fmt, 0, &pitch);
    F.cur = 0;
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++) {
            if (fmt == RETRO_PIXEL_FORMAT_XRGB8888) ((uint32_t*)(p + y * pitch))[x] = rnd() & 0xFFFFFF;
            else ((uint16_t*)(p + y * pitch))[x] = (uint16_t)rnd();
        }
}
static uint32_t src_px(unsigned x, unsigned y)
{
    const uint8_t* r = F.gb[0] + (size_t)y * F.gpitch[0];
    return F.gfmt[0] == RETRO_PIXEL_FORMAT_XRGB8888 ? ((const uint32_t*)r)[x] | 0xFF000000u : ref565(((const uint16_t*)r)[x]);
}

// every pixel of page pg as the player sees it: the picture at (ox, oy) x s, `around` elsewhere (NULL: black),
// the pop-up `pop` (NULL: none) over all of it
static int check_page(const char* what, int pg, int ox, int oy, int s, const uint32_t* around, const uint32_t* pop)
{
    const int gw = (int)F.gw[0] * s, gh = (int)F.gh[0] * s;
    int bad = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const bool in = x >= ox && x < ox + gw && y >= oy && y < oy + gh;
            uint32_t want = in ? src_px((unsigned)(x - ox) / s, (unsigned)(y - oy) / s)
                               : around ? ref_blend(around[y * W + x], 0xFF000000u) : 0xFF000000u;
            if (pop) want = ref_blend(pop[y * W + x], want);
            const uint32_t got = seen(pg, x, y);
            if (!near(got, want)) {
                if (bad < 3) printf("  %s: (%d,%d) %08x, want %08x\n", what, x, y, got, want);
                bad++;
            }
        }
    CHECK(bad == 0, "%s: %d pixels wrong", what, bad);
    return bad;
}

static void write_png(const char* dir, const char* name, int pg)
{
    if (!dir) return;
    uint8_t* rgb = malloc((size_t)W * H * 3);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint32_t p = seen(pg, x, y);
            uint8_t* o = rgb + ((size_t)y * W + x) * 3;
            o[0] = p >> 16; o[1] = p >> 8; o[2] = p;
        }
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (!stbi_write_png(path, W, H, 3, rgb, W * 3)) printf("FAIL: can't write %s\n", path);
    else printf("  wrote %s\n", path);
    free(rgb);
}

int main(int argc, char** argv)
{
    const char* border_png = argc > 1 ? argv[1] : NULL;
    const char* out = argc > 2 ? argv[2] : NULL;
    F.w = W; F.h = H; F.stride = STRIDE; F.fd = 99;  // (no device: the page memory is ours)
    F.map = calloc((size_t)STRIDE * H * NPAGE, 4);

    // the GBA, NEON 3x, centred (no border: centred up and down too)
    reset();
    picture(240, 160, RETRO_PIXEL_FORMAT_RGB565);
    draw_game(0, 1);
    check_page("GBA 240x160 RGB565 3x (NEON)", 1, 16, (H - 480) / 2, 3, NULL, NULL);
    CHECK(seen(1, 0, 0) == 0xFF000000u && near(seen(1, 16, (H - 480) / 2), src_px(0, 0)), "GBA: the game's top-left corner is at (16,40) on screen");

    reset();
    picture(256, 224, RETRO_PIXEL_FORMAT_RGB565);
    draw_game(0, 2);
    check_page("256x224 RGB565 2x (C)", 2, (W - 512) / 2, (H - 448) / 2, 2, NULL, NULL);

    reset();
    picture(160, 144, RETRO_PIXEL_FORMAT_XRGB8888);
    draw_game(0, 0);
    check_page("160x144 XRGB8888 3x (C)", 0, (W - 480) / 2, (H - 432) / 2, 3, NULL, NULL);

    // the menu's canvas
    {
        reset();
        uint32_t* cv; int pitch, cw, ch;
        F.cv_shown = -1;
        const int k = bf_video_canvas(&cv, &pitch, &cw, &ch);
        CHECK(k >= 0 && cw == W && ch == H, "canvas: %dx%d", cw, ch);
        for (int i = 0; i < W * H; i++) cv[i] = rnd() & 0xFFFFFF;  // (the menu's XRGB: no alpha)
        draw_canvas(k, 1);
        int bad = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) bad += seen(1, x, y) != (cv[y * W + x] | 0xFF000000u);
        CHECK(bad == 0, "canvas: %d pixels wrong", bad);
    }

    // the border, with the game in its hole
    uint32_t* border = NULL;
    if (border_png) {
        int bw, bh, n;
        uint8_t* px = stbi_load(border_png, &bw, &bh, &n, 4);
        CHECK(px && bw == W && bh == H, "border %s: %dx%d", border_png, px ? bw : 0, px ? bh : 0);
        if (px && bw == W && bh == H) {
            border = malloc((size_t)W * H * 4);
            int hole_opaque = 0;
            for (int i = 0; i < W * H; i++) {
                const uint8_t* p = px + i * 4;
                border[i] = (uint32_t)p[3] << 24 | p[0] << 16 | p[1] << 8 | p[2];
                const int x = i % W, y = i / W;
                if (x >= 16 && x < 736 && y < 480 && p[3]) hole_opaque++;
            }
            CHECK(hole_opaque == 0, "border: %d pixels in the game's hole aren't transparent", hole_opaque);
        }
        stbi_image_free(px);
    }
    if (border) {
        reset();
        bf_video_fixed_rect(16, 0, 720, 480);
        int pitch, ow;
        uint32_t* ov = bf_video_overlay(H, &pitch, &ow);
        memcpy(ov, border, (size_t)W * H * 4);
        bf_video_overlay_show(true);
        picture(240, 160, RETRO_PIXEL_FORMAT_RGB565);
        draw_game(0, 1);
        check_page("border + GBA", 1, 16, 0, 3, border, NULL);
        write_png(out, "flip-border.png", 1);
        // the next picture into the same page: the border is left as it is (a pixel of it changed by hand stays)
        page(1)[(size_t)(H - 1 - 520) * STRIDE + (W - 1 - 700)] = 0xFF123456u;
        picture(240, 160, RETRO_PIXEL_FORMAT_RGB565);
        draw_game(0, 1);
        CHECK(seen(1, 700, 520) == 0xFF123456u, "border: drawn again into a page that already had it");
        CHECK(F.span && F.span[100][0] >= F.span[100][1], "border: a span over the game though the hole is clear");

        // a pop-up over the game: a half-transparent red card at (100..299, 10..39), with the border under it
        uint32_t* pop = calloc((size_t)W * H, 4);
        for (int y = 10; y < 40; y++)
            for (int x = 100; x < 300; x++) pop[y * W + x] = 0x80E04030u;
        ov = bf_video_overlay(H, &pitch, &ow);
        for (int i = 0; i < W * H; i++) ov[i] = pop[i] >> 24 ? pop[i] : border[i];
        bf_video_overlay_show(true);
        picture(240, 160, RETRO_PIXEL_FORMAT_RGB565);
        draw_game(0, 2);
        check_page("border + GBA + pop-up", 2, 16, 0, 3, border, pop);
        write_png(out, "flip-popup.png", 2);
        // the pop-up gone: the border alone again, the game's pixels where the card was
        ov = bf_video_overlay(H, &pitch, &ow);
        memcpy(ov, border, (size_t)W * H * 4);
        bf_video_overlay_show(true);
        draw_game(0, 2);
        check_page("border + GBA, the pop-up gone", 2, 16, 0, 3, border, NULL);
        free(pop);
    } else
        printf("  (no border PNG given: the border checks skipped)\n");

    printf(fails ? "test_fbdev: %d FAILED\n" : "test_fbdev: all passed\n", fails);
    return fails != 0;
}
