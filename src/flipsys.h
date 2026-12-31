// flipsys.h: the Miyoo Mini Flip's system bits BananaFront does itself until the Flip has its own system service
// (bananad's job on the other devices): the backlight and the volume / brightness bar
#pragma once

// the bar's file, as bananad's /run/banana/osd ("volume 75", "brightness 40"; menu.c's overlay shows it for 1.5 s).
// In /tmp: the installed test bench has no /run
#define BF_OSD_FILE "/tmp/bananafront-osd"

void bf_flip_osd(const char* what, int pct);
int bf_flip_brightness(void);            // 5-100
void bf_flip_brightness_set(int level);  // clamped to 5-100, applied and saved
void bf_flip_brightness_restore(void);   // the saved level, at start (nothing saved: left as found)
