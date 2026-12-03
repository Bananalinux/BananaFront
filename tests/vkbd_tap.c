// vkbd_tap.c: banana-ui's on-screen keyboard for BananaFront's PC tests (BananaLinux ui/src/vkbd.cpp): a virtual
// keyboard on /dev/uinput with the same name and keys, holding each key 50 ms as the panel does.
//   vkbd_tap            makes the keyboard, prints its event node (/dev/input/eventN), then reads lines on stdin:
//                       "<code>" taps that Linux key code, "S<code>" taps it with the left shift held, "q" ends
// exit 77: no /dev/uinput to write (the test is skipped)
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const int KEYS[] = {
    KEY_LEFTSHIFT, KEY_LEFTCTRL, KEY_ENTER, KEY_BACKSPACE, KEY_ESC, KEY_SPACE, KEY_TAB, KEY_CAPSLOCK,
    KEY_HOME, KEY_END, KEY_INSERT, KEY_DELETE, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_PAGEUP, KEY_PAGEDOWN,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
    KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
    KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
    KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
    KEY_MINUS, KEY_EQUAL, KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_SEMICOLON, KEY_APOSTROPHE, KEY_GRAVE,
    KEY_BACKSLASH, KEY_COMMA, KEY_DOT, KEY_SLASH,
};

static int fd;
static void emit(int type, int code, int value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = (unsigned short)type;
    ev.code = (unsigned short)code;
    ev.value = value;
    if (write(fd, &ev, sizeof ev) != (ssize_t)sizeof ev) perror("vkbd_tap: write");
}
static void key(int code, int v) { emit(EV_KEY, code, v); emit(EV_SYN, SYN_REPORT, 0); }

int main(void)
{
    fd = open("/dev/uinput", O_WRONLY | O_CLOEXEC);
    if (fd < 0) { perror("vkbd_tap: /dev/uinput"); return 77; }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    for (size_t i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++) ioctl(fd, UI_SET_KEYBIT, KEYS[i]);
    struct uinput_setup us;
    memset(&us, 0, sizeof us);
    us.id.bustype = BUS_VIRTUAL;
    us.id.vendor = 0x1209;
    us.id.product = 0x0001;
    us.id.version = 1;
    snprintf(us.name, sizeof us.name, "Banana on-screen keyboard");
    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) { perror("vkbd_tap: create"); return 77; }
    char sys[64] = "", path[160];
    if (ioctl(fd, UI_GET_SYSNAME(sizeof sys), sys) < 0) { perror("vkbd_tap: sysname"); return 77; }
    snprintf(path, sizeof path, "/sys/devices/virtual/input/%s", sys);
    usleep(200000);  // (udev makes the node)
    DIR* d = opendir(path);
    const struct dirent* e;
    char node[300] = "";
    while (d && (e = readdir(d)))
        if (!strncmp(e->d_name, "event", 5)) snprintf(node, sizeof node, "/dev/input/%s", e->d_name);
    if (d) closedir(d);
    if (!node[0]) { fprintf(stderr, "vkbd_tap: no event node under %s\n", path); return 77; }
    printf("%s\n", node);
    fflush(stdout);
    char line[64];
    while (fgets(line, sizeof line, stdin)) {
        if (line[0] == 'q') break;
        const int shift = line[0] == 'S';
        const int code = atoi(line + shift);
        if (code <= 0) continue;
        if (shift) key(KEY_LEFTSHIFT, 1);
        key(code, 1);
        usleep(50000);  // (VirtualKeyboard::KEY_HOLD_MS)
        key(code, 0);
        if (shift) key(KEY_LEFTSHIFT, 0);
    }
    ioctl(fd, UI_DEV_DESTROY);
    close(fd);
    return 0;
}
