// flipsys.c: the Flip's backlight and the volume / brightness bar (flipsys.h)
//
// The backlight is pwmchip0's pwm0, period 800. Measured on the Flip (research PHASE2, powerfloor.sh): more duty, more
// current (brighter); nothing changes past duty 80 (1.65 W at 80, 1.70 at 800; 1.26 at 0), and duty 2 or less is
// black (the LED off: duty 2 drew what 0 did; seen on the device). So 5-100 % spans duty 4-80 on a square curve (the
// eye sees steps at the bottom more than at the top); 5 %, the floor, is the dimmest the panel still shows. Kept in
// <data>/brightness. The installed system's own level (duty 10, ~35 % here) is left alone until a level is set.
#include "flipsys.h"

#include <stdio.h>

#include "bf.h"

#define PWM "/sys/class/pwm/pwmchip0/pwm0/duty_cycle"
#define DUTY_MIN 4
#define DUTY_MAX 80

void bf_flip_osd(const char* what, int pct)
{
    FILE* f = fopen(BF_OSD_FILE ".new", "w");
    if (!f) return;
    fprintf(f, "%s %d\n", what, pct);
    fclose(f);
    rename(BF_OSD_FILE ".new", BF_OSD_FILE);  // (menu.c reads it whole or not at all)
}

static int clamp(int v) { return v < 5 ? 5 : v > 100 ? 100 : v; }
static int duty_of(int level) { return DUTY_MIN + (DUTY_MAX - DUTY_MIN) * level * level / 10000; }
static int level_of(int duty)
{
    int l = 5;
    while (l < 100 && duty_of(l + 1) <= duty) l++;
    return l;
}

static void path(char* p, size_t n) { snprintf(p, n, "%s/brightness", bf_data_dir()); }

static int read_int(const char* p)
{
    FILE* f = fopen(p, "r");
    int v = -1;
    if (f) {
        if (fscanf(f, "%d", &v) != 1) v = -1;
        fclose(f);
    }
    return v;
}

int bf_flip_brightness(void)
{
    char p[1100];
    path(p, sizeof p);
    int v = read_int(p);
    if (v >= 0) return clamp(v);
    v = read_int(PWM);
    return v >= 0 ? level_of(v) : 50;
}

static void apply(int level)
{
    FILE* f = fopen(PWM, "w");
    if (!f) return;
    fprintf(f, "%d\n", duty_of(level));
    fclose(f);
}

void bf_flip_brightness_set(int level)
{
    level = clamp(level);
    apply(level);
    char p[1100];
    path(p, sizeof p);
    FILE* f = fopen(p, "w");
    if (f) {
        fprintf(f, "%d\n", level);
        fclose(f);
    }
}

void bf_flip_brightness_restore(void)
{
    char p[1100];
    path(p, sizeof p);
    int v = read_int(p);
    if (v < 0) return;
    apply(clamp(v));
    bf_log("brightness %d (duty %d)", clamp(v), duty_of(clamp(v)));
}
