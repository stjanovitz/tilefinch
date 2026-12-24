#ifndef TILEFINCH_PIXEL_MATH_H
#define TILEFINCH_PIXEL_MATH_H

#include <stdint.h>

/*
 * A uint16_t pixel is an implementation detail, not a portable RGB565 wire
 * value.  Host fixtures keep the conventional RRRRRGGGGGGBBBBB integer
 * layout used by the fidelity tools.  PSP GU/display 5650 is R5:G6:B5 from
 * the least-significant bit upward, so device builds use BBBBBGGGGGGRRRRR.
 * Packing in the rasterizer avoids a 480x272 channel-swap pass at present.
 */
#if defined(__PSP__) || defined(TILEFINCH_TEST_PSP_PIXEL_ORDER)
#define TILEFINCH_RGB565_RED_SHIFT 0u
#define TILEFINCH_RGB565_BLUE_SHIFT 11u
#else
#define TILEFINCH_RGB565_RED_SHIFT 11u
#define TILEFINCH_RGB565_BLUE_SHIFT 0u
#endif

#define TILEFINCH_RGB565_PACK_CODES_CONST(red, green, blue) \
    ((uint16_t) ((((uint16_t) (red) & 31u) \
                   << TILEFINCH_RGB565_RED_SHIFT) \
                 | (((uint16_t) (green) & 63u) << 5u) \
                 | (((uint16_t) (blue) & 31u) \
                    << TILEFINCH_RGB565_BLUE_SHIFT)))

#if TILEFINCH_RGB565_RED_SHIFT == 0u
_Static_assert(TILEFINCH_RGB565_PACK_CODES_CONST(31u, 0u, 0u) == 0x001fu,
               "PSP 5650 red must occupy the least-significant field");
_Static_assert(TILEFINCH_RGB565_PACK_CODES_CONST(0u, 0u, 31u) == 0xf800u,
               "PSP 5650 blue must occupy the most-significant field");
#else
_Static_assert(TILEFINCH_RGB565_PACK_CODES_CONST(31u, 0u, 0u) == 0xf800u,
               "host RGB565 red must retain the fidelity-tool layout");
#endif

/* These helpers are a handful of instructions each, and the rasterizer calls
   them per pixel and per channel. A -Os build otherwise emits each as an
   out-of-line function, so every channel of every blended pixel paid a
   call and return; always inlining them is no larger than the calls. */
#define TILEFINCH_PIXEL_INLINE static inline __attribute__((always_inline))

/* Clamp arbitrary authored WebGL pixels whose color exceeds their alpha. */
TILEFINCH_PIXEL_INLINE unsigned tilefinch_unpremultiply_u8(
    unsigned color, unsigned alpha)
{
    if (alpha == 0u) return 0u;
    if (color >= alpha) return 255u;
    return (color * 255u + alpha / 2u) / alpha;
}

TILEFINCH_PIXEL_INLINE uint16_t tilefinch_rgb565_pack_codes(
    unsigned red, unsigned green, unsigned blue)
{
    return TILEFINCH_RGB565_PACK_CODES_CONST(red, green, blue);
}

TILEFINCH_PIXEL_INLINE uint16_t tilefinch_rgb565_pack_u8(
    unsigned red, unsigned green, unsigned blue)
{
    return tilefinch_rgb565_pack_codes(red >> 3, green >> 2, blue >> 3);
}

/* The code nearest after expansion, rather than the one below. Truncation
   lands up to a step dark and shifts red and blue apart from green, which
   tints light grays. The factors are 31/255 and 63/255 with the rounding
   that is exact for every 8-bit value; a color expanded from RGB565 packs
   back to itself. */
TILEFINCH_PIXEL_INLINE uint16_t tilefinch_rgb565_round_u8(
    unsigned red, unsigned green, unsigned blue)
{
    return tilefinch_rgb565_pack_codes(
        (red * 249u + 1014u) >> 11, (green * 253u + 505u) >> 10,
        (blue * 249u + 1014u) >> 11);
}

TILEFINCH_PIXEL_INLINE unsigned tilefinch_rgb565_red_code(uint16_t pixel)
{
    return (pixel >> TILEFINCH_RGB565_RED_SHIFT) & 31u;
}

TILEFINCH_PIXEL_INLINE unsigned tilefinch_rgb565_green_code(uint16_t pixel)
{
    return (pixel >> 5) & 63u;
}

TILEFINCH_PIXEL_INLINE unsigned tilefinch_rgb565_blue_code(uint16_t pixel)
{
    return (pixel >> TILEFINCH_RGB565_BLUE_SHIFT) & 31u;
}

/*
 * Exact integer identities used by the RGB565 rasterizer. Allegrex has a
 * long-latency integer divide, so keeping these visibly division-free matters
 * in the per-pixel path. The small multiply/shift forms are exhaustive exact
 * replacements for floor(code*255/max), not the common rounded bit-replication
 * approximation. The reciprocal identity is exact for every input through
 * 65535, covering an 8-bit source-over numerator plus rounding.
 */
TILEFINCH_PIXEL_INLINE unsigned tilefinch_rgb5_to_u8(unsigned code)
{
    return ((code & 31u) * 1053u) >> 7;
}

TILEFINCH_PIXEL_INLINE unsigned tilefinch_rgb6_to_u8(unsigned code)
{
    return ((code & 63u) * 259u + 3u) >> 6;
}

TILEFINCH_PIXEL_INLINE unsigned tilefinch_div255_u16(uint32_t value)
{
    value++;
    return (unsigned) ((value + (value >> 8)) >> 8);
}

#endif
