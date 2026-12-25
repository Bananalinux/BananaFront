// pixels.c: a core's picture turned as it asked (RETRO_ENVIRONMENT_SET_ROTATION), into the panel's format.
#include <stddef.h>
#include <stdint.h>

#include "libretro.h"
#include "pixels.h"

static inline uint32_t to_xrgb(unsigned p, int fmt)
{
    if (fmt == RETRO_PIXEL_FORMAT_XRGB8888) return p | 0xff000000u;
    unsigned r, g, b;
    if (fmt == RETRO_PIXEL_FORMAT_RGB565) { r = p >> 11; g = (p >> 5) & 63; b = p & 31; g = g << 2 | g >> 4; }
    else { r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31; g = g << 3 | g >> 2; }
    return 0xff000000u | (r << 3 | r >> 2) << 16 | g << 8 | (b << 3 | b >> 2);
}
static inline uint16_t to_565(unsigned p, int fmt)
{
    if (fmt == RETRO_PIXEL_FORMAT_0RGB1555) return (uint16_t)(((p & 0x7fe0) << 1) | (p & 0x1f) | ((p >> 4) & 0x20));
    return (uint16_t)p;
}

void bf_rotate_size(unsigned w, unsigned h, unsigned rot, unsigned* ow, unsigned* oh)
{
    *ow = rot & 1 ? h : w;
    *oh = rot & 1 ? w : h;
}

// The rotation is counter-clockwise, in quarter turns (libretro's numbers): 1 turns the picture's top-right corner to
// the top left, as a vertical arcade game drawn on its side needs. dst is bf_rotate_size's w x h; x8: dst is XRGB8888,
// else RGB565 (an XRGB8888 core's picture is always copied into XRGB8888).
void bf_rotate_copy(void* dst, int dpitch, bool x8, const void* src, size_t spitch, int sfmt, unsigned w, unsigned h,
                    unsigned rot)
{
    unsigned ow, oh;
    rot &= 3;
    bf_rotate_size(w, h, rot, &ow, &oh);
    const int sbpp = sfmt == RETRO_PIXEL_FORMAT_XRGB8888 ? 4 : 2;
    if (sfmt == RETRO_PIXEL_FORMAT_XRGB8888) x8 = true;
    for (unsigned oy = 0; oy < oh; oy++) {
        // the source pixel under dst's (0, oy), and how far along the source one step right in dst goes
        unsigned sx, sy;
        ptrdiff_t step;
        switch (rot) {
        case 0:  sx = 0;          sy = oy;         step = sbpp; break;
        case 1:  sx = w - 1 - oy; sy = 0;          step = (ptrdiff_t)spitch; break;
        case 2:  sx = w - 1;      sy = h - 1 - oy; step = -sbpp; break;
        default: sx = oy;         sy = h - 1;      step = -(ptrdiff_t)spitch; break;
        }
        const uint8_t* s = (const uint8_t*)src + (size_t)sy * spitch + (size_t)sx * sbpp;
        uint8_t* d = (uint8_t*)dst + (size_t)oy * dpitch;
        if (x8) {
            uint32_t* d32 = (uint32_t*)d;
            if (sbpp == 4)
                for (unsigned x = 0; x < ow; x++, s += step) d32[x] = *(const uint32_t*)s | 0xff000000u;
            else
                for (unsigned x = 0; x < ow; x++, s += step) d32[x] = to_xrgb(*(const uint16_t*)s, sfmt);
        } else {
            uint16_t* d16 = (uint16_t*)d;
            for (unsigned x = 0; x < ow; x++, s += step) d16[x] = to_565(*(const uint16_t*)s, sfmt);
        }
    }
}
