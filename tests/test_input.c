// test_input.c: keyboards in input.c, on the PC with no /dev/input: a pipe stands in for each device's event node
// (add_dev takes its key bits as EVIOCGBIT would give them) and the events are written to it as the kernel does.
// BananaLinux's on-screen keyboard (banana-ui's Keys tile for a C64 / ZX Spectrum game) must reach the core's
// keyboard (VICE's callback, Fuse's RETRO_DEVICE_KEYBOARD on port 2) and nothing else; a USB keyboard keeps its pad keys.
//   make test
#include "../src/input.c"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// what the core's keyboard callback got
static struct { bool down; unsigned code; uint32_t ch; uint16_t mod; } got[64];
static int ngot;
static void cb(bool down, unsigned code, uint32_t ch, uint16_t mod)
{
    if (ngot < 64) { got[ngot].down = down; got[ngot].code = code; got[ngot].ch = ch; got[ngot].mod = mod; ngot++; }
}
static bool got_has(bool down, unsigned code, uint32_t ch, uint16_t mod)
{
    for (int i = 0; i < ngot; i++)
        if (got[i].down == down && got[i].code == code && got[i].ch == ch && got[i].mod == mod) return true;
    return false;
}
static int hotkeys;
static void on_hk(int id, bool down, bool f) { (void)id; (void)down; (void)f; hotkeys++; }

#define NB(n) ((n) / (8 * sizeof(long)) + 1)
static void set_bit(unsigned long* a, int i) { a[i / (8 * sizeof(long))] |= 1ul << (i % (8 * sizeof(long))); }

// a device as banana-ui's VirtualKeyboard makes it (vkbd.cpp's keys) or a USB keyboard; returns the pipe's write end
static int keyboard(const char* name)
{
    unsigned long keys[NB(KEY_MAX)] = { 0 }, abs[NB(ABS_MAX)] = { 0 };
    static const int K[] = { KEY_LEFTSHIFT, KEY_LEFTCTRL, KEY_ENTER, KEY_BACKSPACE, KEY_ESC, KEY_SPACE, KEY_TAB,
                             KEY_CAPSLOCK, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_F1, KEY_F7 };
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) set_bit(keys, K[i]);
    for (int k = KEY_1; k <= KEY_0; k++) set_bit(keys, k);
    for (int k = KEY_Q; k <= KEY_P; k++) set_bit(keys, k);
    for (int k = KEY_A; k <= KEY_L; k++) set_bit(keys, k);
    for (int k = KEY_Z; k <= KEY_M; k++) set_bit(keys, k);
    int p[2];
    if (pipe2(p, O_NONBLOCK | O_CLOEXEC)) { perror("pipe"); exit(1); }
    add_dev(p[0], name, keys, abs);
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
static int16_t key_state(unsigned port, unsigned k) { return bf_input_state(port, RETRO_DEVICE_KEYBOARD, 0, k); }
static uint32_t pad(void) { bf_input_poll(); return (uint16_t)bf_input_state(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK); }

static void test_onscreen(void)
{
    bf_input_open(on_hk);  // (BANANAFRONT_INPUT=/dev/null: no real device)
    bf_input_set_keyboard(cb);
    const int w = keyboard(BF_ONSCREEN_KEYBOARD);
    CHECK(ndevs == 1);
    // L, typed: through the callback (VICE) and held on ports 0 and 2 (Fuse's keyboard port) until let go
    send(w, KEY_L, 1);
    CHECK(got_has(true, RETROK_l, 'l', 0));
    CHECK(key_state(0, RETROK_l) && key_state(2, RETROK_l));
    CHECK(bf_input_state(2, RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_KEYBOARD, 0), 0, RETROK_l));  // (Fuse's device id)
    send(w, KEY_L, 0);
    CHECK(got_has(false, RETROK_l, 0, 0));
    CHECK(!key_state(0, RETROK_l) && !key_state(2, RETROK_l));
    // Shift+2 (the C64's "): the shift, then the key with the shift modifier
    send(w, KEY_LEFTSHIFT, 1);
    send(w, KEY_2, 1);
    CHECK(got_has(true, RETROK_LSHIFT, 0, RETROKMOD_SHIFT));
    CHECK(got_has(true, RETROK_2, '@', RETROKMOD_SHIFT));
    CHECK(key_state(0, RETROK_LSHIFT) && key_state(0, RETROK_2));
    send(w, KEY_2, 0);
    send(w, KEY_LEFTSHIFT, 0);
    // Return, F1, X, A, the up arrow: keys for the game, never pad buttons (START, A, Y, up) or BananaFront's menu
    const int hk = hotkeys;
    const int pads[] = { KEY_ENTER, KEY_F1, KEY_X, KEY_A, KEY_UP, KEY_Z, KEY_Q };
    for (size_t i = 0; i < sizeof pads / sizeof pads[0]; i++) {
        send(w, pads[i], 1);
        CHECK(pad() == 0);
    }
    CHECK(got_has(true, RETROK_RETURN, 13, 0));
    CHECK(got_has(true, RETROK_F1, 0, 0));
    CHECK(got_has(true, RETROK_x, 'x', 0));
    CHECK(key_state(0, RETROK_UP));
    for (size_t i = 0; i < sizeof pads / sizeof pads[0]; i++) send(w, pads[i], 0);
    CHECK(hotkeys == hk);
    CHECK(!key_state(0, RETROK_F1) && !key_state(0, RETROK_UP));
    // the menu opened while a key is held: the game gets its release then; taps while it's open go nowhere
    send(w, KEY_SPACE, 1);
    CHECK(key_state(0, RETROK_SPACE));
    ngot = 0;
    bf_input_raw(true);
    CHECK(!key_state(0, RETROK_SPACE) && got_has(false, RETROK_SPACE, 0, 0));
    send(w, KEY_SPACE, 0);
    send(w, KEY_K, 1);
    int c, v;
    CHECK(!bf_input_raw_take(&c, &v));
    CHECK(!key_state(0, RETROK_k));
    send(w, KEY_K, 0);
    bf_input_raw(false);
    // with no keyboard callback (a core that only reads RETRO_DEVICE_KEYBOARD: Fuse) the state still follows
    bf_input_set_keyboard(NULL);
    send(w, KEY_P, 1);
    CHECK(key_state(2, RETROK_p));
    send(w, KEY_P, 0);
    close(w);
    bf_input_close();
}

static void test_usb_keyboard(void)
{
    bf_input_open(on_hk);
    bf_input_set_keyboard(cb);
    ngot = 0;
    const int w = keyboard("Some USB Keyboard");
    // a keyboard plugged in types for the core too, and keeps its pad keys (X = A) and F1 (the menu) as before
    send(w, KEY_X, 1);
    CHECK(got_has(true, RETROK_x, 'x', 0));
    CHECK(pad() == 1u << RETRO_DEVICE_ID_JOYPAD_A);
    send(w, KEY_X, 0);
    CHECK(pad() == 0);
    const int hk = hotkeys;
    send(w, KEY_F1, 1);
    send(w, KEY_F1, 0);
    CHECK(hotkeys == hk + 1);
    CHECK(!got_has(true, RETROK_F1, 0, 0));
    // with the menu open its keys go to the menu, as before
    bf_input_raw(true);
    send(w, KEY_DOWN, 1);
    int c = 0, v = 0;
    CHECK(bf_input_raw_take(&c, &v) && c == KEY_DOWN && v == 1);
    send(w, KEY_DOWN, 0);
    bf_input_raw(false);
    close(w);
    bf_input_close();
}

int main(void)
{
    setenv("BANANAFRONT_INPUT", "/dev/null", 1);
    test_onscreen();
    test_usb_keyboard();
    if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
    printf("all passed\n");
    return 0;
}
