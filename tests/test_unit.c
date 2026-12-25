// PC tests of the logic that decides whether today's files keep working: paths, the state format, the resampler.
//   make test   (BF_RA_STATE=<a RetroArch .state> also loads a real one)
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/bf.h"
#include "../src/memmap.h"
#include "../src/pixels.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define CHECKS(a, b) do { if (strcmp((a), (b))) { fprintf(stderr, "FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); fails++; } } while (0)

static void test_paths(void)
{
    char b[1200];
    bf_game_base("/data/roms/gba/Pokemon Emerald Version.gba", b, sizeof b);
    CHECKS(b, "Pokemon Emerald Version");
    bf_game_base("/data/roms/gb/Tetris (World) (Rev 1).zip", b, sizeof b);
    CHECKS(b, "Tetris (World) (Rev 1)");
    bf_game_base("/data/roms/nes/v1.2.final.nes", b, sizeof b);
    CHECKS(b, "v1.2.final");
    bf_game_base("noext", b, sizeof b);
    CHECKS(b, "noext");

    bf_paths p;
    bf_paths_init(&p, "/data/roms/snes/EarthBound (USA).sfc", "Snes9x", "/data/saves", "/data/states",
                  "/data/screenshots", "/data/bios", NULL);
    bf_path_save(&p, ".srm", b, sizeof b);
    CHECKS(b, "/data/saves/Snes9x/EarthBound (USA).srm");
    bf_path_state(&p, 0, b, sizeof b);
    CHECKS(b, "/data/states/Snes9x/EarthBound (USA).state");
    bf_path_state(&p, 3, b, sizeof b);
    CHECKS(b, "/data/states/Snes9x/EarthBound (USA).state3");
    bf_path_state(&p, -1, b, sizeof b);
    CHECKS(b, "/data/states/Snes9x/EarthBound (USA).state.auto");
    // the GBA's shared save folder (run-retroarch), states still per core
    bf_paths_init(&p, "/data/roms/gba/Aladdin.gba", "gpSP", "/data/saves", "/data/states", "/data/screenshots",
                  "/data/bios", "/data/saves/gba");
    bf_path_save(&p, ".srm", b, sizeof b);
    CHECKS(b, "/data/saves/gba/Aladdin.srm");
    bf_path_state(&p, 0, b, sizeof b);
    CHECKS(b, "/data/states/gpSP/Aladdin.state");
}

static void test_conf(void)
{
    const char* f = "/tmp/bf-test-conf.cfg";
    FILE* o = fopen(f, "w");
    fprintf(o, "# c\nvideo_monitor_index = \"2\"\nstate_slot = \"0\"\n ra_shader=lcd \nstate_slot = \"4\"\n[x]\n");
    fclose(o);
    bf_conf c = { 0 };
    CHECK(bf_conf_load(&c, f));
    CHECKS(bf_conf_get(&c, "video_monitor_index"), "2");
    CHECKS(bf_conf_get(&c, "state_slot"), "4");
    CHECKS(bf_conf_get(&c, "ra_shader"), "lcd");
    CHECK(bf_conf_get(&c, "nope") == NULL);
    char v[64];
    CHECK(bf_conf_file_get(f, "state_slot", v, sizeof v));
    CHECKS(v, "4");
    bf_conf_free(&c);
    remove(f);
}

// Settings > Other systems > Buttons > a system (PR #151): ra_btn_<b>.<system> and ra_swap_ab.<system>, the card's
// settings.conf first, then the image's template; no system (tests, a frontend run by hand): the plain key
static void test_system_setting(void)
{
    const char* d = "/tmp/bf-test-data.conf";
    const char* e = "/tmp/bf-test-etc.conf";
    FILE* o = fopen(d, "w");
    fprintf(o, "ra_btn_r2 = ff\nra_btn_l2.gba = save\nra_swap_ab.snes = on\n");
    fclose(o);
    o = fopen(e, "w");
    fprintf(o, "ra_btn_r2.gba = ff\nra_btn_r2.snes = ff\nra_btn_l2.gba = load\n");
    fclose(o);
    char v[32];
    CHECK(bf_system_setting(d, e, "ra_btn_l2", "gba", v, sizeof v)); CHECKS(v, "save");   // the card's own
    CHECK(bf_system_setting(d, e, "ra_btn_r2", "gba", v, sizeof v)); CHECKS(v, "ff");     // the template's
    CHECK(!bf_system_setting(d, e, "ra_btn_l2", "n64", v, sizeof v));                     // none: the game's own
    // a system with no page of its own (PICO-8) or an old card's plain line: the plain key, after the system's
    CHECK(bf_system_setting(d, e, "ra_btn_r2", "pico-8", v, sizeof v)); CHECKS(v, "ff");
    CHECK(!bf_system_setting(d, e, "ra_btn_l3", "gba", v, sizeof v));
    CHECK(bf_system_setting(d, e, "ra_swap_ab", "snes", v, sizeof v)); CHECKS(v, "on");
    CHECK(!bf_system_setting(d, e, "ra_swap_ab", "gba", v, sizeof v));
    CHECK(bf_system_setting(d, e, "ra_btn_r2", "", v, sizeof v)); CHECKS(v, "ff");        // no system: the plain key
    CHECK(bf_system_setting(d, e, "ra_btn_r2", NULL, v, sizeof v)); CHECKS(v, "ff");
    remove(d);
    remove(e);
}

// Swap A/B and X/Y, and the left stick as the d-pad (#142), as run-retroarch gives RetroArch
// #219: Quick settings > Picture size kept per system, read back at the next start (any game of that system)
static void test_picture_size(void)
{
    char d[] = "/tmp/bf-test-pic.XXXXXX";
    CHECK(mkdtemp(d) != NULL);
    char sub[64];
    snprintf(sub, sizeof sub, "%s/new", d);                       // (a data folder not made yet)
    CHECK(bf_scale_load(sub, "gba") == -1);                       // nothing saved: the launcher's stands
    CHECK(bf_scale_store(sub, "gba", 1));                         // Whole numbers on a GBA game
    CHECK(bf_scale_load(sub, "gba") == 1);                        // the next start, this game or another GBA one
    CHECK(bf_scale_load(sub, "snes") == -1);                      // another system keeps its own
    CHECK(bf_scale_store(sub, "snes", 2));
    CHECK(bf_scale_load(sub, "gba") == 1);                        // (one system's save keeps the other's)
    CHECK(bf_scale_load(sub, "snes") == 2);
    CHECK(bf_scale_store(sub, "gba", 0));                         // back to Keep the shape: kept too
    CHECK(bf_scale_load(sub, "gba") == 0);
    CHECK(bf_scale_store(sub, "", 1));                            // no --system: a key of its own
    CHECK(bf_scale_load(sub, NULL) == 1);
    CHECK(bf_scale_load(sub, "gba") == 0);
    CHECK(!bf_scale_store(sub, "gba", 3));                        // not a picture size
    char p[96], v[32] = "";
    snprintf(p, sizeof p, "%s/picture.conf", sub);
    CHECK(bf_conf_file_get(p, "scale.gba", v, sizeof v)); CHECKS(v, "fit");
    CHECK(bf_conf_file_get(p, "scale.snes", v, sizeof v)); CHECKS(v, "stretch");
    FILE* o = fopen(p, "w");                                      // a hand-edited file with a bad value: ignored
    fprintf(o, "scale.gba = huge\nscale.nes = integer\n");
    fclose(o);
    CHECK(bf_scale_load(sub, "gba") == -1);
    CHECK(bf_scale_load(sub, "nes") == 1);
    unlink(p);
    rmdir(sub);
    rmdir(d);
}

// #359: Quick settings > Shader kept per system, read back at the next start (any game of that system); the same
// picture.conf also holds the picture size
static void test_shader_choice(void)
{
    char d[] = "/tmp/bf-test-shader.XXXXXX";
    CHECK(mkdtemp(d) != NULL);
    char sub[64];
    snprintf(sub, sizeof sub, "%s/new", d);                       // (a data folder not made yet)
    CHECK(bf_shader_load(sub, "gba") == -1);                      // no file: the launcher's --shader stands
    CHECK(bf_shader_store(sub, "gba", 1));                        // Fast LCD on a GBA game
    CHECK(bf_shader_load(sub, "gba") == 1);                       // the next start, this game or another GBA one
    CHECK(bf_shader_load(sub, "snes") == -1);                     // another system keeps the launcher's
    CHECK(bf_scale_store(sub, "gba", 0));                         // picture size and shader share the file
    CHECK(bf_shader_load(sub, "gba") == 1);                       // (the size's save keeps the shader's line)
    CHECK(bf_scale_load(sub, "gba") == 0);
    CHECK(bf_shader_store(sub, "snes", 2));                       // Fast CRT
    CHECK(bf_shader_load(sub, "gba") == 1);                       // (one system's save keeps the other's)
    CHECK(bf_shader_load(sub, "snes") == 2);
    CHECK(bf_shader_store(sub, "gba", 0));                        // Off: kept too, not "none saved"
    CHECK(bf_shader_load(sub, "gba") == 0);
    CHECK(bf_scale_load(sub, "gba") == 0);
    CHECK(bf_shader_store(sub, "", 3));                           // no --system: a key of its own
    CHECK(bf_shader_load(sub, NULL) == 3);
    CHECK(bf_shader_load(sub, "gba") == 0);
    CHECK(!bf_shader_store(sub, "gba", 4));                       // not a shader: the old value kept
    CHECK(!bf_shader_store(sub, "gba", -1));
    CHECK(bf_shader_load(sub, "gba") == 0);
    CHECKS(bf_shader_name(0), "off");
    CHECKS(bf_shader_name(1), "zfast-lcd");
    CHECKS(bf_shader_name(3), "sharp-bilinear");
    CHECK(bf_shader_name(4) == NULL);
    char p[96], v[32] = "";
    snprintf(p, sizeof p, "%s/picture.conf", sub);
    CHECK(bf_conf_file_get(p, "shader.gba", v, sizeof v)); CHECKS(v, "off");
    CHECK(bf_conf_file_get(p, "shader.snes", v, sizeof v)); CHECKS(v, "zfast-crt");
    CHECK(bf_conf_file_get(p, "shader", v, sizeof v)); CHECKS(v, "sharp-bilinear");
    FILE* o = fopen(p, "w");                                      // hand-edited: an unknown shader is none saved
    fprintf(o, "shader.gba = rainbow\nscale.gba = integer\n");
    fclose(o);
    CHECK(bf_shader_load(sub, "gba") == -1);
    CHECK(bf_scale_load(sub, "gba") == 1);                        // (the picture size beside it still reads)
    unlink(p);
    rmdir(sub);
    rmdir(d);
}

// Swap A and B, Swap X and Y (BananaLinux #343: one row for both before): ra_swap_ab.<system>, ra_swap_xy.<system>;
// no ra_swap_xy line (a card from before) is ra_swap_ab's
static void test_pad_swaps(void)
{
    const char* d = "/tmp/bf-test-swap-data.conf";
    const char* e = "/tmp/bf-test-swap-etc.conf";
    FILE* o = fopen(d, "w");
    fprintf(o, "ra_swap_ab.snes = on\nra_swap_xy.snes = off\nra_swap_ab.gba = on\nra_swap_xy.nes = on\n");
    fclose(o);
    o = fopen(e, "w");
    fclose(o);
    bool ab, xy;
    bf_pad_swaps(d, e, "snes", &ab, &xy); CHECK(ab && !xy);    // the request: A/B alone
    bf_pad_swaps(d, e, "gba", &ab, &xy);  CHECK(ab && xy);     // a card from before: both, as it was
    bf_pad_swaps(d, e, "nes", &ab, &xy);  CHECK(!ab && xy);    // X/Y alone
    bf_pad_swaps(d, e, "md", &ab, &xy);   CHECK(!ab && !xy);   // no lines: as printed
    remove(d);
    remove(e);
}

static void test_pad_maps(void)
{
    const uint32_t A = 1u << RETRO_DEVICE_ID_JOYPAD_A, B = 1u << RETRO_DEVICE_ID_JOYPAD_B,
        X = 1u << RETRO_DEVICE_ID_JOYPAD_X, Y = 1u << RETRO_DEVICE_ID_JOYPAD_Y,
        S = 1u << RETRO_DEVICE_ID_JOYPAD_START, R2 = 1u << RETRO_DEVICE_ID_JOYPAD_R2;
    CHECK(bf_swap_pad(A, true, true) == B);
    CHECK(bf_swap_pad(B | Y, true, true) == (A | X));
    CHECK(bf_swap_pad(A | X, true, false) == (B | X));         // A/B alone: X stays X
    CHECK(bf_swap_pad(A | X, false, true) == (A | Y));         // X/Y alone: A stays A
    CHECK(bf_swap_pad(A | B | X | Y, true, true) == (A | B | X | Y));
    CHECK(bf_swap_pad(S | R2 | A, false, false) == (S | R2 | A));
    CHECK(bf_swap_pad(S | R2, true, true) == (S | R2));
    CHECK(bf_stick_dpad(0, 0) == 0);
    CHECK(bf_stick_dpad(10000, -10000) == 0);  // inside half a tilt: nothing
    CHECK(bf_stick_dpad(32767, 0) == 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT);
    CHECK(bf_stick_dpad(-32767, 0) == 1u << RETRO_DEVICE_ID_JOYPAD_LEFT);
    CHECK(bf_stick_dpad(0, -32767) == 1u << RETRO_DEVICE_ID_JOYPAD_UP);
    CHECK(bf_stick_dpad(0, 32767) == 1u << RETRO_DEVICE_ID_JOYPAD_DOWN);
    CHECK(bf_stick_dpad(30000, 30000) == ((1u << RETRO_DEVICE_ID_JOYPAD_RIGHT) | (1u << RETRO_DEVICE_ID_JOYPAD_DOWN)));
}

static void test_state(void)
{
    // round trip, both forms, sizes that need padding and that span several RZIP chunks
    size_t sizes[] = { 1, 13, 4096, 300001 };
    for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
        size_t n = sizes[k];
        unsigned char* d = malloc(n);
        for (size_t i = 0; i < n; i++) d[i] = (unsigned char)(i * 7 + (i >> 9));
        for (int z = 0; z < 2; z++) {
            size_t fs = 0, cs = 0;
            void* f = bf_state_pack(d, n, z, &fs);
            CHECK(f != NULL);
            void* c = bf_state_unpack(f, fs, &cs);
            CHECK(c != NULL && cs == n && !memcmp(c, d, n));
            if (z) CHECK(!memcmp(f, "#RZIPv\1#", 8));
            else CHECK(!memcmp(f, "RASTATE\1", 8) && fs % 8 == 0);
            free(f);
            free(c);
        }
        // a raw state (older RetroArch) is the core's data as is
        size_t cs = 0;
        void* c = bf_state_unpack(d, n, &cs);
        CHECK(c && cs == n && !memcmp(c, d, n));
        free(c);
        free(d);
    }
    // a real RetroArch state, when given
    const char* ra = getenv("BF_RA_STATE");
    if (ra) {
        size_t fs = 0, cs = 0;
        void* f = bf_read_file(ra, &fs);
        CHECK(f != NULL);
        void* c = f ? bf_state_unpack(f, fs, &cs) : NULL;
        CHECK(c != NULL && cs > 1000);
        printf("real state %s: %zu bytes -> core data %zu bytes\n", ra, fs, cs);
        // re-packed the way we write it, then read back the same
        size_t fs2 = 0, cs2 = 0;
        void* f2 = c ? bf_state_pack(c, cs, true, &fs2) : NULL;
        void* c2 = f2 ? bf_state_unpack(f2, fs2, &cs2) : NULL;
        CHECK(c2 && cs2 == cs && !memcmp(c, c2, cs));
        free(f); free(c); free(f2); free(c2);
    }
}

static void test_resample(void)
{
    // a 1 kHz sine at 32768 Hz to 48000: the output has the input's frequency and amplitude, no clicks between calls
    const int in_rate = 32768, out_rate = 48000, secs = 1;
    const size_t in_n = (size_t)in_rate * secs;
    int16_t* in = malloc(in_n * 4);
    for (size_t i = 0; i < in_n; i++) in[i * 2] = in[i * 2 + 1] = (int16_t)lrint(16000 * sin(2 * M_PI * 1000 * i / in_rate));
    int16_t* out = malloc((size_t)out_rate * secs * 4 + 4096 * 4);
    bf_resampler r;
    bf_resampler_reset(&r);
    size_t o = 0;
    const double ratio = (double)out_rate / in_rate;
    for (size_t i = 0; i < in_n; i += 547) {  // odd chunks: the history must carry across calls
        size_t n = in_n - i < 547 ? in_n - i : 547;
        o += bf_resample(&r, in + i * 2, n, out + o * 2, 4096, ratio);
    }
    CHECK(o > (size_t)out_rate * secs - 8 && o < (size_t)out_rate * secs + 8);
    // compare against the ideal sine (delayed by the 3 input samples the history holds)
    double err = 0, peak = 0;
    for (size_t k = 100; k < o - 100; k++) {
        double t = (double)k / ratio - 3.0;  // input sample position (the history holds 3 behind)
        double ideal = 16000 * sin(2 * M_PI * 1000 * t / in_rate);
        double e = fabs(out[k * 2] - ideal);
        if (e > err) err = e;
        if (abs(out[k * 2]) > peak) peak = abs(out[k * 2]);
    }
    printf("resample 32768->48000 1 kHz: %zu frames, max error %.1f / 16000, peak %.0f\n", o, err, peak);
    CHECK(err < 250);  // cubic at ~1/33 of the input rate: well under 2 %
    CHECK(peak > 15800 && peak <= 16001);
    // DRC: half full keeps the ratio, empty raises it by the delta, full lowers it
    CHECK(fabs(bf_drc_ratio(1.5, 0.5, 0.005) - 1.5) < 1e-12);
    CHECK(fabs(bf_drc_ratio(1.0, 0.0, 0.005) - 1.005) < 1e-12);
    CHECK(fabs(bf_drc_ratio(1.0, 1.0, 0.005) - 0.995) < 1e-12);
    free(in);
    free(out);
}

static void test_memmap(void)
{
    // gpSP's two descriptors (select 0, power-of-two lengths): EWRAM at 0x2000000, IWRAM at 0x3000000
    static uint8_t iw[0x8000], ew[0x40000];
    struct retro_memory_descriptor d[2] = {
        { 0, iw, 0, 0x3000000, 0, 0, 0x8000, NULL },
        { 0, ew, 0, 0x2000000, 0, 0, 0x40000, NULL } };
    CHECK(bf_mmap_preprocess(d, 2));
    size_t off = 0;
    const struct retro_memory_descriptor* f = bf_mmap_find(d, 2, 0x2000010, &off);
    CHECK(f == &d[1] && off == 0x10);
    f = bf_mmap_find(d, 2, 0x3007FFF, &off);
    CHECK(f == &d[0] && off == 0x7FFF);
    // no mirror: RetroArch's select from a power-of-two length covers that length only (0x3008004 isn't IWRAM's)
    CHECK(bf_mmap_find(d, 2, 0x3008004, &off) == NULL);
    CHECK(bf_mmap_find(d, 2, 0x4000000, &off) == NULL);
    // a length that isn't a power of two with no select: preprocessing stops (as RetroArch's), still found by range
    struct retro_memory_descriptor e[1] = { { 0, ew, 0, 0x6000, 0, 0, 0x1800, NULL } };
    CHECK(!bf_mmap_preprocess(e, 1));
    f = bf_mmap_find(e, 1, 0x6100, &off);
    CHECK(f == &e[0] && off == 0x100);
}

// a 50 Hz game on a panel: the lines for its rate at the same pixel clock (bf_video_match_rate)
static void test_vtotal_for_rate(void)
{
    // VESA 1024x768@60 (65 MHz, 1344 x 806 = 60.004 Hz): the C64's 50.125 fps -> 965 lines (49.99... ~50.12 Hz)
    const unsigned vt = bf_vtotal_for_rate(65000, 1344, 806, 50.125);
    CHECK(vt == 965);
    CHECK(fabs(65000e3 / (1344.0 * vt) - 50.125) < 0.05);
    CHECK(bf_vtotal_for_rate(65000, 1344, 806, 59.73) == 0);   // a 59.7 Hz game: one frame a refresh already
    CHECK(bf_vtotal_for_rate(65000, 1344, 806, 60.0) == 0);    // the panel's own rate
    CHECK(bf_vtotal_for_rate(65000, 1344, 806, 30.0) == 0);    // too slow a panel: not tried
    CHECK(bf_vtotal_for_rate(0, 1344, 806, 50.0) == 0);        // no mode
}

// SET_ROTATION's quarter turns, counter-clockwise: a 3 x 2 picture (pixels numbered row by row, 1..6)
//   1 2 3      1: 3 6    2: 6 5 4    3: 4 1
//   4 5 6         2 5       3 2 1       5 2
//                 1 4                   6 3
static void test_rotate(void)
{
    const uint16_t src[2][4] = { { 1, 2, 3, 0xdead }, { 4, 5, 6, 0xdead } };  // (a pitch wider than the picture)
    static const uint16_t want[4][6] = { { 1, 2, 3, 4, 5, 6 }, { 3, 6, 2, 5, 1, 4 }, { 6, 5, 4, 3, 2, 1 }, { 4, 1, 5, 2, 6, 3 } };
    for (unsigned r = 0; r < 4; r++) {
        unsigned ow, oh;
        bf_rotate_size(3, 2, r, &ow, &oh);
        CHECK(ow == (r & 1 ? 2u : 3u) && oh == (r & 1 ? 3u : 2u));
        uint16_t d[6] = { 0 };
        bf_rotate_copy(d, (int)(ow * 2), false, src, sizeof src[0], RETRO_PIXEL_FORMAT_RGB565, 3, 2, r);
        CHECK(!memcmp(d, want[r], sizeof d));
    }
    // XRGB8888 in and out, a padded destination row; the rest of the row left alone
    const uint32_t s32[2][3] = { { 0x10, 0x20, 0x30 }, { 0x40, 0x50, 0x60 } };
    uint32_t d32[3][4];
    memset(d32, 0x77, sizeof d32);
    bf_rotate_copy(d32, sizeof d32[0], false, s32, sizeof s32[0], RETRO_PIXEL_FORMAT_XRGB8888, 3, 2, 1);
    CHECK(d32[0][0] == 0xff000030u && d32[0][1] == 0xff000060u && d32[2][0] == 0xff000010u && d32[2][1] == 0xff000040u);
    CHECK(d32[0][2] == 0x77777777u && d32[2][3] == 0x77777777u);
    // 0RGB1555 into RGB565 (green widened, its low bit from its top) and RGB565 into XRGB8888, turned
    const uint16_t s1555[1][2] = { { 0x7fff, 0x001f } };  // white, blue
    uint16_t d565[2];
    bf_rotate_copy(d565, 2, false, s1555, sizeof s1555[0], RETRO_PIXEL_FORMAT_0RGB1555, 2, 1, 3);
    CHECK(d565[0] == 0xffff && d565[1] == 0x001f);
    const uint16_t s565[1][2] = { { 0xf800, 0x07e0 } };  // red, green
    uint32_t dx[2];
    bf_rotate_copy(dx, 4, true, s565, sizeof s565[0], RETRO_PIXEL_FORMAT_RGB565, 2, 1, 1);
    CHECK(dx[0] == 0xff00ff00u && dx[1] == 0xffff0000u);
}

int main(void)
{
    test_memmap();
    test_vtotal_for_rate();
    test_paths();
    test_conf();
    test_system_setting();
    test_picture_size();
    test_shader_choice();
    test_rotate();
    test_pad_maps();
    test_pad_swaps();
    test_state();
    test_resample();
    if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
    printf("all unit tests passed\n");
    return 0;
}
