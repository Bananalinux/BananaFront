// test_menu_battery.c: the in-game menu on one screen (the Flip: no top panel, so no status bar) shows the battery at
// the right end of its header: nothing showed the level in a game before (a tester, 2026-12-30). Draws the Paused page
// at the Flip's 752 x 560 with a made-up battery: lit pixels where the battery goes, red when low, none with no
// battery, and the game's name still there. The pictures go to $OUT (default build/host/test-out).
// Builds src/menu.c into the test. Fonts as test_menu_cjk: $BANANA_RNDS_FONTS, else exits 77 (skipped).
#include "../src/menu.c"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "../src/third_party/stb/stb_image_write.h"

int ra_progress(unsigned* unlocked, unsigned* total) { *unlocked = *total = 0; return 0; }
int ra_recent(ra_recent_t* out, int max) { (void)out; (void)max; return 0; }
int ra_popup_take(char* l1, int n1, char* l2, int n2, char* badge, int nb, uint32_t* accent, int* ms)
{
    (void)l1; (void)n1; (void)l2; (void)n2; (void)badge; (void)nb; (void)accent; (void)ms; return 0;
}

static int fails;
static void check(int ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

static int pct_now = 47, chg_now;
static int fake_battery(void* ctx, int* charging) { (void)ctx; *charging = chg_now; return pct_now; }

enum { W = 752, HT = 560 };
static uint32_t px[W * HT];

// the Paused page drawn with the battery at pct (-1: none); the picture saved as name
static void draw(int pct, const char* name)
{
    pct_now = pct;
    H.battery = pct < 0 ? NULL : fake_battery;
    draw_bottom();
    const char* out = getenv("OUT");
    char p[512];
    snprintf(p, sizeof p, "%s/%s.png", out && *out ? out : "build/host/test-out", name);
    static uint8_t rgb[W * HT * 3];
    for (int i = 0; i < W * HT; i++) { rgb[i * 3] = px[i] >> 16; rgb[i * 3 + 1] = px[i] >> 8; rgb[i * 3 + 2] = px[i]; }
    stbi_write_png(p, W, HT, 3, rgb, W * 3);
}
// pixels in the header's right end (the last 130 of the 640 units, rows 12-40) that are light, and that are red
static void count(int* light, int* red)
{
    const float s = W / 640.0f;
    *light = *red = 0;
    for (int y = (int)(12 * s); y < (int)(40 * s); y++)
        for (int x = W - (int)(130 * s); x < W - (int)(18 * s); x++) {
            uint32_t p = px[y * W + x];
            int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
            if (r > 200 && g > 200 && b > 180) (*light)++;
            if (r > 230 && r - g > 60 && r - b > 50) (*red)++;  // (the menu's light red, C_REDL #ff8a96)
        }
}

int main(void)
{
    static char med[600], reg[600];
    const char* d = getenv("BANANA_RNDS_FONTS");
    if (!d || !*d) { printf("test_menu_battery: no BANANA_RNDS_FONTS: skipped\n"); return 77; }
    snprintf(med, sizeof med, "%s/PixelifySans-Medium.ttf", d);
    snprintf(reg, sizeof reg, "%s/PixelifySans-Regular.ttf", d);
    if (access(med, R_OK)) { printf("test_menu_battery: no %s: skipped\n", med); return 77; }
    setenv("BANANAFRONT_MENU_FONT", med, 1);
    setenv("BANANAFRONT_MENU_FONT_REG", reg, 1);
    if (!fonts_ready()) { printf("FAIL fonts\n"); return 1; }
    single = 1;
    CV[1] = (canvas){ px, W, HT, W / 640.0f };
    snprintf(gtitle, sizeof gtitle, "Golden Sun");
    scr = SC_MAIN;

    int l0, r0, l1, r1, l2, r2;
    draw(-1, "menu-battery-none");
    count(&l0, &r0);
    draw(47, "menu-battery-47");
    count(&l1, &r1);
    draw(9, "menu-battery-low");
    count(&l2, &r2);
    printf("     light/red pixels: none %d/%d, 47%% %d/%d, 9%% %d/%d\n", l0, r0, l1, r1, l2, r2);
    check(l1 > l0 + 100, "47%: the battery and its percent drawn at the header's right end");
    check(r1 == 0, "47%: not red");
    check(r2 > 100, "9%: red");
    // (the game's name moved left of the battery, still drawn: grey pixels left of the battery's place)
    draw(47, "menu-battery-47");
    int grey = 0;
    const float s = W / 640.0f;
    for (int y = (int)(15 * s); y < (int)(38 * s); y++)
        for (int x = W - (int)(260 * s); x < W - (int)(130 * s); x++) {
            uint32_t p = px[y * W + x];
            int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
            grey += r > 110 && r < 200 && abs(r - g) < 25 && abs(g - b) < 25;
        }
    check(grey > 30, "the game's name left of the battery");
    printf("test_menu_battery: %s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
