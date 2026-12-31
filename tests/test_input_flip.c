// test_input_flip.c: the Miyoo Mini Flip's buttons in input.c (BF_FLIP), on the PC: a pipe stands in for the Flip's
// gpio_keys device as in test_input.c. On the device the hold can't be faked: its polled driver reports every button's
// real state each poll, so an injected MENU press is let go at once.
//   MENU tap: the menu (BF_HK_ALONE); MENU held + Volume: BF_HK_VOLUP / VOLDOWN (main.c: the brightness), no menu
//   after; Volume alone: the volume by 5 and the bar, repeats at most every 120 ms
#include "../src/input.c"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// audio_miao.c's and flipsys.c's, recorded
static int vol = 50, osd_n;
static char osd_what[32];
int bf_audio_volume(void) { return vol; }
void bf_audio_volume_set(int v) { vol = v < 0 ? 0 : v > 100 ? 100 : v; }
void bf_flip_osd(const char* what, int pct) { snprintf(osd_what, sizeof osd_what, "%s", what); (void)pct; osd_n++; }

static int hk[16], nhk;
static void on_hk(int id, bool down, bool f) { (void)down; (void)f; if (nhk < 16) hk[nhk++] = id; }

#define NB(n) ((n) / (8 * sizeof(long)) + 1)
static void set_bit(unsigned long* a, int i) { a[i / (8 * sizeof(long))] |= 1ul << (i % (8 * sizeof(long))); }

static int flip_keys(void)
{
    unsigned long keys[NB(KEY_MAX)] = { 0 }, abs[NB(ABS_MAX)] = { 0 };
    static const int K[] = { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_SPACE, KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_LEFTALT,
                             KEY_E, KEY_T, KEY_TAB, KEY_BACKSPACE, KEY_RIGHTCTRL, KEY_ENTER, KEY_ESC, KEY_VOLUMEUP,
                             KEY_VOLUMEDOWN, KEY_POWER };
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) set_bit(keys, K[i]);
    int p[2];
    if (pipe2(p, O_NONBLOCK | O_CLOEXEC)) { perror("pipe"); exit(1); }
    add_dev(p[0], "soc:gpio_keys", keys, abs);
    return p[1];
}
static void send(int w, int code, int value)
{
    struct input_event ev[2];
    memset(ev, 0, sizeof ev);
    ev[0].type = EV_KEY; ev[0].code = (unsigned short)code; ev[0].value = value;
    ev[1].type = EV_SYN; ev[1].code = SYN_REPORT;
    if (write(w, ev, sizeof ev) != (ssize_t)sizeof ev) { perror("write"); exit(1); }
    bf_input_read(devs[ndevs - 1].fd);
}

int main(void)
{
    setenv("BANANAFRONT_INPUT", "/dev/null", 1);
    bf_input_open(on_hk);
    const int w = flip_keys();
    CHECK(ndevs == 1);

    // MENU tapped: the menu
    send(w, KEY_ESC, 1);
    send(w, KEY_ESC, 0);
    CHECK(nhk == 1 && hk[0] == BF_HK_ALONE);

    // Volume + alone: the volume up 5, the bar, no hotkey
    nhk = 0;
    send(w, KEY_VOLUMEUP, 1);
    send(w, KEY_VOLUMEUP, 0);
    CHECK(vol == 55 && osd_n == 1 && !strcmp(osd_what, "volume") && nhk == 0);
    // held: the driver's repeats (value 2) step it at most every 120 ms
    send(w, KEY_VOLUMEDOWN, 1);
    send(w, KEY_VOLUMEDOWN, 2);
    send(w, KEY_VOLUMEDOWN, 2);
    send(w, KEY_VOLUMEDOWN, 0);
    CHECK(vol == 50);

    // MENU held + Volume + twice, Volume - once: the hotkeys (the brightness), the volume untouched, and MENU's release
    // opens no menu
    nhk = 0;
    send(w, KEY_ESC, 1);
    send(w, KEY_VOLUMEUP, 1);
    send(w, KEY_VOLUMEUP, 0);
    send(w, KEY_VOLUMEUP, 1);
    send(w, KEY_VOLUMEUP, 0);
    send(w, KEY_VOLUMEDOWN, 1);
    send(w, KEY_VOLUMEDOWN, 0);
    send(w, KEY_ESC, 0);
    CHECK(vol == 50);
    CHECK(nhk == 3 && hk[0] == BF_HK_VOLUP && hk[1] == BF_HK_VOLUP && hk[2] == BF_HK_VOLDOWN);

    // the game's buttons: A (SPACE) to the pad
    bf_input_poll();
    send(w, KEY_SPACE, 1);
    bf_input_poll();
    CHECK(bf_input_state(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A));
    send(w, KEY_SPACE, 0);

    close(w);
    bf_input_close();
    if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
    printf("flip input tests passed\n");
    return 0;
}
