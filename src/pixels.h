// pixels.h: a core's picture turned as it asked (pixels.c)
#pragma once
#include <stdbool.h>
#include <stddef.h>

// the turned picture's size (rot: quarter turns counter-clockwise, as RETRO_ENVIRONMENT_SET_ROTATION's)
void bf_rotate_size(unsigned w, unsigned h, unsigned rot, unsigned* ow, unsigned* oh);
// src (w x h, the core's format sfmt) turned rot quarter turns counter-clockwise into dst (bf_rotate_size's size):
// XRGB8888 when x8 or the core's picture is, else RGB565
void bf_rotate_copy(void* dst, int dpitch, bool x8, const void* src, size_t spitch, int sfmt, unsigned w, unsigned h,
                    unsigned rot);
