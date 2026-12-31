// input.c: the handheld's pad (and any USB/Bluetooth pad or keyboard) from evdev, read, never grabbed: bananad reads
// the same devices for the lid, power and volume keys. Mapped as RetroArch's autoconfig profile for the built-in pad
// (retrogame_joypad.cfg) maps it, so a game plays the same: Nintendo layout (A east, B south), L3/R3 the thumb
// buttons, F (BTN_MODE) the hotkey button: while F is held the other buttons go to the hotkeys, not the game.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "bf.h"
#include "input.h"
#ifdef BF_FLIP
#include "audio.h"  // (the volume keys)
#include "flipsys.h"
#endif

#define MAXDEV 16
typedef struct {
    int fd;
    char name[128];
    struct input_absinfo ax[ABS_CNT > 0x40 ? 0x40 : ABS_CNT];
    bool has_abs[0x40];
    int port;  // the player: the handheld's own pad (and keyboards) 0, other pads 1-3 in the order they were found
    bool keyboard;  // a typing keyboard (letters, space, Return): its keys go to a computer core's keyboard too
    bool onscreen;  // BananaLinux's on-screen keyboard (BF_ONSCREEN_KEYBOARD): only to the core's keyboard
} dev_t_;
static dev_t_ devs[MAXDEV];
static int ndevs;

#define NPORT 4
static uint32_t pbuttons[NPORT];   // RETRO_DEVICE_ID_JOYPAD_* bits per player, as the pads have them
static uint32_t game_buttons[NPORT];  // what the game sees (player 1 minus what F and the jobs hold back)
static int16_t paxes[NPORT][4];    // left x/y, right x/y (-32768..32767)
#define buttons pbuttons[0]
static int cur_port;               // (the device whose events are being read)
static int hat_x, hat_y;
static bool hotkey_down, hotkey_used;
static bf_input_hotkey_fn on_hotkey;
static uint32_t job_mask;
// the menu's mode: every key (and the hat as d-pad keys) queued raw instead of going to the game and the hotkeys
static bool raw_mode;
static struct { int code, value; } rawq[64];
static int raw_head, raw_n;
static void raw_push(int code, int value)
{
    if (raw_n == 64) { raw_head = (raw_head + 1) % 64; raw_n--; }
    rawq[(raw_head + raw_n++) % 64].code = code;
    rawq[(raw_head + raw_n - 1) % 64].value = value;
}
static void kb_release_all(void);
void bf_input_raw(bool on)
{
    if (on) kb_release_all();  // (a key held as the menu opened: its release goes to the menu, the game kept it down)
    raw_mode = on;
    raw_n = 0;
    if (!on) { memset(pbuttons, 0, sizeof pbuttons); hotkey_down = false; }  // (what was held in the menu doesn't carry into the game)
}
bool bf_input_raw_take(int* code, int* value)
{
    if (!raw_n) return false;
    *code = rawq[raw_head].code;
    *value = rawq[raw_head].value;
    raw_head = (raw_head + 1) % 64;
    raw_n--;
    return true;
}

void bf_input_set_job_mask(uint32_t mask) { job_mask = mask; }
static bool pad_swap_ab, pad_swap_xy, pad_stick_dpad;
void bf_input_set_pad(bool swap_ab, bool swap_xy, bool stick_dpad) { pad_swap_ab = swap_ab; pad_swap_xy = swap_xy; pad_stick_dpad = stick_dpad; }

#define BIT(a, i) (((a)[(i) / (8 * sizeof(long))] >> ((i) % (8 * sizeof(long)))) & 1)

// ---- a computer's keyboard (VICE, Fuse): the keys held as RETROK_*, for the core's callback and RETRO_DEVICE_KEYBOARD
static retro_keyboard_event_t kb_cb;
static bool kb_held[RETROK_LAST];
static bool kb_caps;  // (Caps Lock's toggle)
void bf_input_set_keyboard(retro_keyboard_event_t fn) { kb_cb = fn; }

// the Linux key code as libretro's key (0: none)
static unsigned retrok(int code)
{
    static const char letters[] = "qwertyuiop" "asdfghjkl" "zxcvbnm";
    static const unsigned short row_q[] = { KEY_Q, KEY_W, KEY_E, KEY_R, KEY_T, KEY_Y, KEY_U, KEY_I, KEY_O, KEY_P,
                                            KEY_A, KEY_S, KEY_D, KEY_F, KEY_G, KEY_H, KEY_J, KEY_K, KEY_L,
                                            KEY_Z, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M };
    for (unsigned i = 0; i < sizeof row_q / sizeof row_q[0]; i++) if (code == row_q[i]) return (unsigned char)letters[i];
    if (code >= KEY_1 && code <= KEY_9) return RETROK_1 + (unsigned)(code - KEY_1);
    if (code >= KEY_F1 && code <= KEY_F10) return RETROK_F1 + (unsigned)(code - KEY_F1);
    switch (code) {
    case KEY_0: return RETROK_0;
    case KEY_F11: return RETROK_F11;
    case KEY_F12: return RETROK_F12;
    case KEY_ENTER: return RETROK_RETURN;
    case KEY_ESC: return RETROK_ESCAPE;
    case KEY_BACKSPACE: return RETROK_BACKSPACE;
    case KEY_TAB: return RETROK_TAB;
    case KEY_SPACE: return RETROK_SPACE;
    case KEY_MINUS: return RETROK_MINUS;
    case KEY_EQUAL: return RETROK_EQUALS;
    case KEY_LEFTBRACE: return RETROK_LEFTBRACKET;
    case KEY_RIGHTBRACE: return RETROK_RIGHTBRACKET;
    case KEY_BACKSLASH: return RETROK_BACKSLASH;
    case KEY_SEMICOLON: return RETROK_SEMICOLON;
    case KEY_APOSTROPHE: return RETROK_QUOTE;
    case KEY_GRAVE: return RETROK_BACKQUOTE;
    case KEY_COMMA: return RETROK_COMMA;
    case KEY_DOT: return RETROK_PERIOD;
    case KEY_SLASH: return RETROK_SLASH;
    case KEY_102ND: return RETROK_OEM_102;
    case KEY_CAPSLOCK: return RETROK_CAPSLOCK;
    case KEY_LEFTSHIFT: return RETROK_LSHIFT;
    case KEY_RIGHTSHIFT: return RETROK_RSHIFT;
    case KEY_LEFTCTRL: return RETROK_LCTRL;
    case KEY_RIGHTCTRL: return RETROK_RCTRL;
    case KEY_LEFTALT: return RETROK_LALT;
    case KEY_RIGHTALT: return RETROK_RALT;
    case KEY_LEFTMETA: return RETROK_LMETA;
    case KEY_RIGHTMETA: return RETROK_RMETA;
    case KEY_UP: return RETROK_UP;
    case KEY_DOWN: return RETROK_DOWN;
    case KEY_LEFT: return RETROK_LEFT;
    case KEY_RIGHT: return RETROK_RIGHT;
    case KEY_INSERT: return RETROK_INSERT;
    case KEY_DELETE: return RETROK_DELETE;
    case KEY_HOME: return RETROK_HOME;
    case KEY_END: return RETROK_END;
    case KEY_PAGEUP: return RETROK_PAGEUP;
    case KEY_PAGEDOWN: return RETROK_PAGEDOWN;
    case KEY_NUMLOCK: return RETROK_NUMLOCK;
    case KEY_SCROLLLOCK: return RETROK_SCROLLOCK;
    case KEY_SYSRQ: return RETROK_PRINT;
    case KEY_PAUSE: return RETROK_PAUSE;
    case KEY_KP0: return RETROK_KP0;
    case KEY_KP1: return RETROK_KP1;
    case KEY_KP2: return RETROK_KP2;
    case KEY_KP3: return RETROK_KP3;
    case KEY_KP4: return RETROK_KP4;
    case KEY_KP5: return RETROK_KP5;
    case KEY_KP6: return RETROK_KP6;
    case KEY_KP7: return RETROK_KP7;
    case KEY_KP8: return RETROK_KP8;
    case KEY_KP9: return RETROK_KP9;
    case KEY_KPDOT: return RETROK_KP_PERIOD;
    case KEY_KPSLASH: return RETROK_KP_DIVIDE;
    case KEY_KPASTERISK: return RETROK_KP_MULTIPLY;
    case KEY_KPMINUS: return RETROK_KP_MINUS;
    case KEY_KPPLUS: return RETROK_KP_PLUS;
    case KEY_KPENTER: return RETROK_KP_ENTER;
    case KEY_KPEQUAL: return RETROK_KP_EQUALS;
    default: return 0;
    }
}

static uint16_t kb_mods(void)
{
    uint16_t m = 0;
    if (kb_held[RETROK_LSHIFT] || kb_held[RETROK_RSHIFT]) m |= RETROKMOD_SHIFT;
    if (kb_held[RETROK_LCTRL] || kb_held[RETROK_RCTRL]) m |= RETROKMOD_CTRL;
    if (kb_held[RETROK_LALT] || kb_held[RETROK_RALT]) m |= RETROKMOD_ALT;
    if (kb_held[RETROK_LMETA] || kb_held[RETROK_RMETA]) m |= RETROKMOD_META;
    if (kb_caps) m |= RETROKMOD_CAPSLOCK;
    return m;
}

// the character a pressed key types (a US layout, as banana-ui's keyboard is laid out); 0 for none
static uint32_t kb_char(unsigned k, uint16_t mods)
{
    if (mods & (RETROKMOD_CTRL | RETROKMOD_ALT | RETROKMOD_META)) return 0;
    const bool shift = mods & RETROKMOD_SHIFT;
    if (k >= RETROK_a && k <= RETROK_z) return shift != !!(mods & RETROKMOD_CAPSLOCK) ? k - 32 : k;
    static const char plain[] = "1234567890-=[]\\;'`,./", shifted[] = "!@#$%^&*()_+{}|:\"~<>?";
    const char* p = k && k < 128 ? strchr(plain, (int)k) : NULL;
    if (p) return shift ? (unsigned char)shifted[p - plain] : k;
    switch (k) {
    case RETROK_SPACE: case RETROK_RETURN: case RETROK_TAB: case RETROK_BACKSPACE: case RETROK_ESCAPE: return k;
    default: return 0;
    }
}

static void kb_key(int code, bool down)
{
    const unsigned k = retrok(code);
    if (!k || kb_held[k] == down) return;  // (the same key on two keyboards: one press)
    kb_held[k] = down;
    if (k == RETROK_CAPSLOCK && down) kb_caps = !kb_caps;
    const uint16_t m = kb_mods();
    if (kb_cb) kb_cb(down, k, down ? kb_char(k, m) : 0, m);
}

static void kb_release_all(void)
{
    for (int code = 0; code < KEY_MAX; code++) {
        const unsigned k = retrok(code);
        if (k && kb_held[k]) kb_key(code, false);
    }
}

static int map_key(int code)
{
#ifdef BF_FLIP
    // the Miyoo Mini Flip's gpio-keys send keyboard codes (BananaLinux research/miyoo-mini-flip/BUTTONS.md; the
    // kernel's pin labels for A/Y and the shoulders are wrong, the codes are right)
    switch (code) {
    case KEY_SPACE: return RETRO_DEVICE_ID_JOYPAD_A;
    case KEY_LEFTCTRL: return RETRO_DEVICE_ID_JOYPAD_B;
    case KEY_LEFTSHIFT: return RETRO_DEVICE_ID_JOYPAD_X;
    case KEY_LEFTALT: return RETRO_DEVICE_ID_JOYPAD_Y;
    case KEY_E: return RETRO_DEVICE_ID_JOYPAD_L;
    case KEY_T: return RETRO_DEVICE_ID_JOYPAD_R;
    case KEY_TAB: return RETRO_DEVICE_ID_JOYPAD_L2;
    case KEY_BACKSPACE: return RETRO_DEVICE_ID_JOYPAD_R2;
    case KEY_RIGHTCTRL: return RETRO_DEVICE_ID_JOYPAD_SELECT;
    default: break;  // (START, the d-pad: the same codes as below)
    }
#endif
    switch (code) {
    case BTN_EAST: case KEY_X: return RETRO_DEVICE_ID_JOYPAD_A;
    case BTN_SOUTH: case KEY_Z: return RETRO_DEVICE_ID_JOYPAD_B;
    case BTN_NORTH: case KEY_S: return RETRO_DEVICE_ID_JOYPAD_X;
    case BTN_WEST: case KEY_A: return RETRO_DEVICE_ID_JOYPAD_Y;
    case BTN_TL: case KEY_Q: return RETRO_DEVICE_ID_JOYPAD_L;
    case BTN_TR: case KEY_W: return RETRO_DEVICE_ID_JOYPAD_R;
    case BTN_TL2: return RETRO_DEVICE_ID_JOYPAD_L2;
    case BTN_TR2: return RETRO_DEVICE_ID_JOYPAD_R2;
    case BTN_THUMBL: return RETRO_DEVICE_ID_JOYPAD_L3;
    case BTN_THUMBR: return RETRO_DEVICE_ID_JOYPAD_R3;
    case BTN_START: case KEY_ENTER: return RETRO_DEVICE_ID_JOYPAD_START;
    case BTN_SELECT: case KEY_RIGHTSHIFT: return RETRO_DEVICE_ID_JOYPAD_SELECT;
    case BTN_DPAD_UP: case KEY_UP: return RETRO_DEVICE_ID_JOYPAD_UP;
    case BTN_DPAD_DOWN: case KEY_DOWN: return RETRO_DEVICE_ID_JOYPAD_DOWN;
    case BTN_DPAD_LEFT: case KEY_LEFT: return RETRO_DEVICE_ID_JOYPAD_LEFT;
    case BTN_DPAD_RIGHT: case KEY_RIGHT: return RETRO_DEVICE_ID_JOYPAD_RIGHT;
    default: return -1;
    }
}
#ifdef BF_FLIP
static bool is_hotkey(int code) { return code == KEY_ESC; }  // (the Flip's MENU button)
#else
static bool is_hotkey(int code) { return code == BTN_MODE || code == KEY_F1; }
#endif

// a device opened (fd, its name and key/axis bits): kept as a pad or keyboard, else closed (tests: a pipe for its fd)
static void add_dev(int fd, const char* name, const unsigned long* keys, const unsigned long* abs)
{
    // a touchscreen is the panel's (banana-ui reads the game panel's own); a pad or keyboard has these
    const bool touch = BIT(abs, ABS_MT_POSITION_X) || BIT(keys, BTN_TOUCH);
    const bool keyboard = BIT(keys, KEY_A) && BIT(keys, KEY_Z) && BIT(keys, KEY_SPACE) && BIT(keys, KEY_ENTER);
    const bool pad = BIT(keys, BTN_SOUTH) || BIT(keys, BTN_DPAD_UP) || BIT(abs, ABS_HAT0X) || BIT(keys, KEY_UP) ||
                     BIT(keys, KEY_VOLUMEUP) || keyboard;
    if (touch || !pad || ndevs >= MAXDEV) { close(fd); return; }
    dev_t_* d = &devs[ndevs++];
    memset(d, 0, sizeof *d);
    d->fd = fd;
    snprintf(d->name, sizeof d->name, "%s", name);
    d->keyboard = keyboard;
    d->onscreen = keyboard && !strcmp(d->name, BF_ONSCREEN_KEYBOARD);
    // players: the built-in pad first; another pad (USB, Bluetooth) the next free player; keyboards, the volume keys:
    // player 1
    const bool joypad = BIT(keys, BTN_SOUTH) || BIT(keys, BTN_DPAD_UP) || BIT(abs, ABS_HAT0X);
    d->port = 0;
    if (joypad && !strstr(d->name, "retrogame")) {
        bool used[NPORT] = { false };
        for (int i = 0; i < ndevs - 1; i++) used[devs[i].port] = true;
        bool builtin = false;
        for (int i = 0; i < ndevs - 1; i++) if (strstr(devs[i].name, "retrogame")) builtin = true;
        // (with no built-in pad found yet, e.g. on a PC, the first pad is player 1)
        for (int p = builtin || used[0] ? 1 : 0; p < NPORT; p++) if (!used[p] || p == NPORT - 1) { d->port = p; break; }
    }
    for (int a = 0; a < 0x40; a++)
        if (BIT(abs, a) && ioctl(fd, EVIOCGABS(a), &d->ax[a]) == 0) d->has_abs[a] = true;
}

static void open_dev(const char* path)
{
    if (ndevs >= MAXDEV) return;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return;
    unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1] = { 0 }, abs[ABS_MAX / (8 * sizeof(long)) + 1] = { 0 };
    char name[128] = "";
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
    ioctl(fd, EVIOCGNAME(sizeof name), name);
    const int before = ndevs;
    add_dev(fd, name, keys, abs);
    if (ndevs > before)
        bf_log("input: %s (%s)%s", name, path, devs[ndevs - 1].onscreen ? ": the on-screen keyboard, typing for the game"
                                              : devs[ndevs - 1].keyboard ? ": a keyboard" : "");
}

// pads that come and go (USB, Bluetooth) while a game runs: /dev/input watched with inotify; a new event node is
// opened on the next read (its permissions settle a moment after it appears, so it's retried a few times)
static int ino = -1;
static char pending_dev[4][64];
static int npending, pending_tries;

void bf_input_open(bf_input_hotkey_fn fn)
{
    on_hotkey = fn;
    if (!getenv("BANANAFRONT_INPUT")) {
        ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (ino >= 0 && inotify_add_watch(ino, "/dev/input", IN_CREATE) < 0) { close(ino); ino = -1; }
    }
    const char* only = getenv("BANANAFRONT_INPUT");  // (tests: one device)
    if (only) { open_dev(only); return; }
    DIR* dir = opendir("/dev/input");
    if (!dir) return;
    struct dirent* e;
    char names[64][32];
    int n = 0;
    while ((e = readdir(dir)) && n < 64)
        if (!strncmp(e->d_name, "event", 5)) snprintf(names[n++], 32, "%s", e->d_name);
    closedir(dir);
    for (int i = 0; i < n; i++) {
        char p[64];
        snprintf(p, sizeof p, "/dev/input/%s", names[i]);
        open_dev(p);
    }
}

int bf_input_fds(int* fds, int max)
{
    int n = 0;
    if (ino >= 0 && n < max) fds[n++] = ino;
    for (int i = 0; i < ndevs && n < max; i++) fds[n++] = devs[i].fd;
    return n;
}

static int16_t scale_axis(const struct input_absinfo* a, int v)
{
    const int lo = a->minimum, hi = a->maximum;
    if (hi <= lo) return 0;
    const double c = (lo + hi) / 2.0, h = (hi - lo) / 2.0;
    double x = (v - c) / h;
    const double dz = a->flat > 0 ? a->flat / h : 0.0;
    if (x > -dz && x < dz) x = 0;
    if (x > 1) x = 1;
    if (x < -1) x = -1;
    return (int16_t)(x * 32767);
}

static void set_button(int id, bool down)
{
    if (id < 0) return;
    if (down) pbuttons[cur_port] |= 1u << id;
    else pbuttons[cur_port] &= ~(1u << id);
}

static void key_event(const dev_t_* d, int code, int value)
{
#ifdef BF_FLIP
    // the Flip's volume keys alone set the volume, in the game and in the menu (audio.h: no system service can), and
    // repeat while held; with MENU held they go on as hotkeys
    if ((code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) && !hotkey_down && !d->onscreen) {
        static double vol_at;  // (the driver repeats every ~33 ms: a step at most every 120 ms, 0-100 in about 2.4 s)
        const double now = bf_now_ms();
        if (value == 1 || (value == 2 && now - vol_at >= 120)) {
            vol_at = now;
            bf_audio_volume_set(bf_audio_volume() + (code == KEY_VOLUMEUP ? 5 : -5));
            bf_flip_osd("volume", bf_audio_volume());  // (the bar: flipsys.h)
        }
        return;
    }
#endif
    if (value == 2) return;  // (autorepeat)
    // the on-screen keyboard types for the game: its F1 is the C64's F1, not the menu, its Return no START and its
    // letters no pad buttons (X, A, Q... are on a keyboard's pad keys); with the menu open, nothing
    if (d->onscreen) { if (!raw_mode) kb_key(code, value != 0); return; }
    if (raw_mode) { raw_push(code, value); return; }
    const bool down = value != 0;
    // another keyboard (USB, Bluetooth) types for a computer's core too, as in RetroArch, and keeps its pad keys and
    // F1, BananaFront's menu
    if (d->keyboard && !is_hotkey(code)) kb_key(code, down);
    if (is_hotkey(code)) {
        // F alone opens the menu only as a TAP: pressed and let go here, in the game, with no other button held or
        // pressed in between. A release whose press wasn't seen in the game is ignored: the menu closes on F's press
        // (raw mode takes it), and that F's release used to reach the game and open the menu again - QA, 0.5.1: "shows
        // on release, hides on button down, so you cannot turn off the menu".
        const bool was = hotkey_down;
        hotkey_down = down;
        if (down) {
            hotkey_used = false;
            for (int p = 0; p < NPORT; p++) if (pbuttons[p]) hotkey_used = true;  // (a button already held: not a tap)
        } else if (was && !hotkey_used && on_hotkey) on_hotkey(BF_HK_ALONE, true, true);
        return;
    }
    if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) {
        if (hotkey_down && down && on_hotkey) { hotkey_used = true; on_hotkey(code == KEY_VOLUMEUP ? BF_HK_VOLUP : BF_HK_VOLDOWN, true, true); }
        return;
    }
    const int id = map_key(code);
    if (id < 0) return;
    set_button(id, down);
    if (!on_hotkey || cur_port) return;  // (the hotkeys and jobs are player 1's)
    if (hotkey_down && down) {
        hotkey_used = true;
        on_hotkey(id, true, true);
    } else if (down && (job_mask >> id & 1)) on_hotkey(id, true, false);
    else if (!down) on_hotkey(id, false, hotkey_down);
}

static void hotplug_read(void)
{
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    ssize_t r;
    while ((r = read(ino, buf, sizeof buf)) > 0)
        for (char* p = buf; p < buf + r;) {
            struct inotify_event* e = (struct inotify_event*)p;
            if (e->len && !strncmp(e->name, "event", 5) && npending < 4) {
                snprintf(pending_dev[npending++], sizeof pending_dev[0], "/dev/input/%s", e->name);
                pending_tries = 0;
            }
            p += sizeof *e + e->len;
        }
}

// (called between frames by main: a new pad is opened once it can be)
void bf_input_hotplug_tick(void)
{
    if (!npending) return;
    for (int i = 0; i < npending;) {
        const int before = ndevs;
        int fd = open(pending_dev[i], O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            close(fd);
            open_dev(pending_dev[i]);
            if (ndevs > before) bf_log("input: connected while playing");
            memmove(pending_dev[i], pending_dev[i + 1], sizeof pending_dev[0] * (size_t)(npending - i - 1));
            npending--;
        } else i++;
    }
    if (npending && ++pending_tries > 300) npending = 0;  // (~5 s of tries: not a device we may read)
}

void bf_input_read(int fd)
{
    if (fd == ino) { hotplug_read(); return; }
    for (int i = 0; i < ndevs; i++) {
        if (devs[i].fd != fd) continue;
        dev_t_* d = &devs[i];
        cur_port = d->port;
        struct input_event ev[64];
        ssize_t r;
        while ((r = read(fd, ev, sizeof ev)) > 0) {
            for (size_t k = 0; k < (size_t)r / sizeof *ev; k++) {
                const struct input_event* e = &ev[k];
                if (e->type == EV_KEY) key_event(d, e->code, e->value);
                else if (e->type == EV_ABS && e->code < 0x40 && d->has_abs[e->code]) {
                    if (raw_mode && (e->code == ABS_HAT0X || e->code == ABS_HAT0Y)) {
                        int* h = e->code == ABS_HAT0X ? &hat_x : &hat_y;
                        const int neg = e->code == ABS_HAT0X ? BTN_DPAD_LEFT : BTN_DPAD_UP, pos = e->code == ABS_HAT0X ? BTN_DPAD_RIGHT : BTN_DPAD_DOWN;
                        if (*h < 0) raw_push(neg, 0);
                        if (*h > 0) raw_push(pos, 0);
                        if (e->value < 0) raw_push(neg, 1);
                        if (e->value > 0) raw_push(pos, 1);
                        *h = e->value;
                    } else if (e->code == ABS_HAT0X || e->code == ABS_HAT0Y) {
                        int* h = e->code == ABS_HAT0X ? &hat_x : &hat_y;
                        const int neg = e->code == ABS_HAT0X ? RETRO_DEVICE_ID_JOYPAD_LEFT : RETRO_DEVICE_ID_JOYPAD_UP;
                        const int pos = e->code == ABS_HAT0X ? RETRO_DEVICE_ID_JOYPAD_RIGHT : RETRO_DEVICE_ID_JOYPAD_DOWN;
                        *h = e->value;
                        set_button(neg, e->value < 0);
                        set_button(pos, e->value > 0);
                        if (hotkey_down && e->value && on_hotkey) { hotkey_used = true; on_hotkey(e->value < 0 ? neg : pos, true, true); }
                    } else {
                        const int slot = e->code == ABS_X ? 0 : e->code == ABS_Y ? 1 : e->code == ABS_RX ? 2 : e->code == ABS_RY ? 3 : -1;
                        if (slot >= 0) paxes[d->port][slot] = scale_axis(&d->ax[e->code], e->value);
                    }
                }
            }
        }
        if (r < 0 && errno == ENODEV) {  // unplugged
            close(fd);
            if (d->keyboard) kb_release_all();  // (no key left held down in the game)
            devs[i] = devs[--ndevs];
        }
        return;
    }
}

void bf_input_poll(void)
{
    // while F is held, the game sees no buttons (F + B must not also press B in the game)
    uint32_t b = pbuttons[0];
    if (pad_stick_dpad) b |= bf_stick_dpad(paxes[0][0], paxes[0][1]);
    b = bf_swap_pad(b, pad_swap_ab, pad_swap_xy);
    game_buttons[0] = hotkey_down ? 0 : b & ~job_mask;
    for (int p = 1; p < NPORT; p++) game_buttons[p] = pbuttons[p];
}

int16_t bf_input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    if (port >= NPORT) return 0;
    switch (device & RETRO_DEVICE_MASK) {
    case RETRO_DEVICE_JOYPAD:
        if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return (int16_t)game_buttons[port];
        return id < 16 ? (game_buttons[port] >> id) & 1 : 0;
    case RETRO_DEVICE_ANALOG:
        if (hotkey_down && port == 0) return 0;
        if (index == RETRO_DEVICE_INDEX_ANALOG_LEFT && id < 2) return paxes[port][id];
        if (index == RETRO_DEVICE_INDEX_ANALOG_RIGHT && id < 2) return paxes[port][2 + id];
        return 0;
    case RETRO_DEVICE_KEYBOARD:  // (any port: VICE reads 0, Fuse its "Sinclair Keyboard" port, 2)
        return id < RETROK_LAST && kb_held[id];
    default: return 0;
    }
}

uint32_t bf_input_buttons(void) { return buttons; }
bool bf_input_hotkey_held(void) { return hotkey_down; }

void bf_input_close(void)
{
    if (ino >= 0) { close(ino); ino = -1; }
    for (int i = 0; i < ndevs; i++) close(devs[i].fd);
    ndevs = 0;
}
