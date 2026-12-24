/* The software rasterizer: RGB565 pixel primitives, rounded coverage,
   blending and spans; glyphs (glyph_raster.inc); images, gradients,
   shadows, strokes and render_rasterize_command(); and
   render_rasterize_tile(), which rasterizes one tile.
   Part of the renderer (src/render/render_internal.h). */

#include "render/render_internal.h"
#include "tilefinch_compiler.h"

enum { RENDER_GRADIENT_CACHE_ENTRIES = 2 };

typedef struct {
    int x, y, width, height;
} RenderGradientBox;

typedef struct {
    size_t slot;
    RenderGradientBox box;
    uint64_t last_used;
    bool valid;
    bool long_color_runs;
    int32_t step_x;
    int32_t step_y;
    int64_t origin;
    /* A radial ramp's center, and what makes a pixel's distance from it a
       table position: per axis, and what is taken off. */
    float center_x, center_y;
    float scale_x, scale_y;
    float inner;
    uint32_t lut[256];
} RenderGradientCacheEntry;

struct RenderGradientCache {
    uint64_t clock;
    RenderGradientCacheEntry entries[RENDER_GRADIENT_CACHE_ENTRIES];
};

static const uint8_t font5x7[91][7] = {
    [' ']={0,0,0,0,0,0,0}, ['!']={4,4,4,4,4,0,4},
    ['#']={10,31,10,10,31,10,0}, ['-']={0,0,0,31,0,0,0},
    ['.']={0,0,0,0,0,6,6}, [',']={0,0,0,0,6,6,4},
    [':']={0,6,6,0,6,6,0}, ['/']={1,2,4,8,16,0,0},
    ['(']={2,4,8,8,8,4,2}, [')']={8,4,2,2,2,4,8},
    ['0']={14,17,19,21,25,17,14}, ['1']={4,12,4,4,4,4,14},
    ['2']={14,17,1,2,4,8,31}, ['3']={30,1,1,14,1,1,30},
    ['4']={2,6,10,18,31,2,2}, ['5']={31,16,16,30,1,1,30},
    ['6']={14,16,16,30,17,17,14}, ['7']={31,1,2,4,8,8,8},
    ['8']={14,17,17,14,17,17,14}, ['9']={14,17,17,15,1,1,14},
    ['?']={14,17,1,2,4,0,4}, ['=']={0,31,0,31,0,0,0},
    ['A']={14,17,17,31,17,17,17}, ['B']={30,17,17,30,17,17,30},
    ['C']={14,17,16,16,16,17,14}, ['D']={30,17,17,17,17,17,30},
    ['E']={31,16,16,30,16,16,31}, ['F']={31,16,16,30,16,16,16},
    ['G']={14,17,16,23,17,17,15}, ['H']={17,17,17,31,17,17,17},
    ['I']={14,4,4,4,4,4,14}, ['J']={7,2,2,2,2,18,12},
    ['K']={17,18,20,24,20,18,17}, ['L']={16,16,16,16,16,16,31},
    ['M']={17,27,21,21,17,17,17}, ['N']={17,25,21,19,17,17,17},
    ['O']={14,17,17,17,17,17,14}, ['P']={30,17,17,30,16,16,16},
    ['Q']={14,17,17,17,21,18,13}, ['R']={30,17,17,30,20,18,17},
    ['S']={15,16,16,14,1,1,30}, ['T']={31,4,4,4,4,4,4},
    ['U']={17,17,17,17,17,17,14}, ['V']={17,17,17,17,17,10,4},
    ['W']={17,17,17,21,21,21,10}, ['X']={17,17,10,4,10,17,17},
    ['Y']={17,17,10,4,4,4,4}, ['Z']={31,1,2,4,8,16,31}
};
/* The widest channel spread rgb565_surface() still treats as a tint. */
#define RGB565_TINT_SPREAD 32u

/* A pale or dark tint, packed so that the channels err together: a slightly
   lighter or darker surface is hard to see, a blue-gray turned pink is not.
   Of the codes on either side of each channel, the least error with the
   differences between channels weighing seven times their common part. */
static uint16_t rgb565_tint(unsigned red, unsigned green, unsigned blue)
{
    unsigned r = red * 31u / 255u, g = green * 63u / 255u;
    unsigned b = blue * 31u / 255u;
    uint16_t best = 0;
    int least = INT_MAX;
    for (unsigned i = 0; i < 8u; i++) {
        unsigned rc = r + (i & 1u), gc = g + ((i >> 1) & 1u);
        unsigned bc = b + (i >> 2);
        if (rc > 31u || gc > 63u || bc > 31u) continue;
        int dr = (int) ((rc << 3) | (rc >> 2)) - (int) red;
        int dg = (int) ((gc << 2) | (gc >> 4)) - (int) green;
        int db = (int) ((bc << 3) | (bc >> 2)) - (int) blue;
        int sum = dr + dg + db;
        int error = 7 * (dr * dr + dg * dg + db * db) - 2 * sum * sum;
        if (error >= least) continue;
        least = error;
        best = tilefinch_rgb565_pack_codes(rc, gc, bc);
    }
    return best;
}

static uint16_t rgb565_surface(uint32_t color)
{
    unsigned red = (color >> 16) & 0xffu;
    unsigned green = (color >> 8) & 0xffu;
    unsigned blue = color & 0xffu;
    uint16_t packed = tilefinch_rgb565_round_u8(red, green, blue);
    unsigned red_code = tilefinch_rgb565_red_code(packed);
    unsigned green_code = tilefinch_rgb565_green_code(packed);
    unsigned blue_code = tilefinch_rgb565_blue_code(packed);

    /* Independent 5/6/5 rounding can still give a large, almost gray CSS
       surface a visible magenta or green cast.  Apply coordination only to
       flat page, rectangle and border fills: text and alpha blending only
       round, and decoded images and opaque gradients keep the truncation
       their rows, canvas copies and dither share.  For an authored
       near-neutral whose decoded channel spread would exceed two levels,
       select the closest 5-bit neutral and coordinate green to the same
       decoded intensity.  This is still a pure color mapping with no extra
       storage or order dependence. */
    unsigned source_min = red < green ? red : green;
    if (blue < source_min) source_min = blue;
    unsigned source_max = red > green ? red : green;
    if (blue > source_max) source_max = blue;
    if (source_max - source_min > 2u)
        return source_max - source_min > RGB565_TINT_SPREAD ? packed
            : rgb565_tint(red, green, blue);

    unsigned decoded_red = (red_code << 3) | (red_code >> 2);
    unsigned decoded_green = (green_code << 2) | (green_code >> 4);
    unsigned decoded_blue = (blue_code << 3) | (blue_code >> 2);
    unsigned decoded_min = decoded_red < decoded_green
        ? decoded_red : decoded_green;
    if (decoded_blue < decoded_min) decoded_min = decoded_blue;
    unsigned decoded_max = decoded_red > decoded_green
        ? decoded_red : decoded_green;
    if (decoded_blue > decoded_max) decoded_max = decoded_blue;
    if (decoded_max - decoded_min <= 2u) return packed;

    unsigned target = (red + green + blue + 1u) / 3u;
    unsigned neutral_5 = (target * 31u + 127u) / 255u;
    unsigned neutral = (neutral_5 << 3) | (neutral_5 >> 2);
    unsigned neutral_6 = (neutral * 63u + 127u) / 255u;
    return tilefinch_rgb565_pack_codes(neutral_5, neutral_6, neutral_5);
}

/* Ordered (Bayer) dithering for the 24-bit -> RGB565 quantisation step.
   Truncating to 5/6/5 bits banks up to a full quantisation step of error
   into every pixel; across a smooth ramp that error is spatially correlated,
   which is what makes banding visible.  Nudging each pixel by a threshold
   that varies over a 4x4 cell decorrelates it, trading per-pixel accuracy
   for a smoother surface.

   Ordered, NOT error diffusion.  Floyd-Steinberg pushes residual error into
   not-yet-written neighbours, so a pixel's value depends on the order pixels
   are visited.  That would break the span blits below (a span could no
   longer be a straight run), the tile cache (a tile's contents would depend
   on which tiles rasterised first), and the M3 host/device frame-hash
   determinism discipline that all PSP validation rests on.  A Bayer
   threshold is a pure function of (x, y, colour): same pixel, same answer,
   in any order, on any host.

   APPLIED ONLY TO THE RAMPS THE ENGINE SYNTHESISES: gradient fills and
   box-shadow falloffs.  Two wider scopes were tried first and both were
   clearly worse on the frames, not merely on the metrics.

   Dithering every fill: banding is a property of a ramp, and a web page is
   overwhelmingly flat fills, where there is no band to break up and the
   threshold only converts a uniform colour into visible two-tone stipple.
   On a compact news fixture it turned a flat body and masthead into a
   checkerboard, took RGB565 pixel mismatch from 25.6% to 85.7% and
   broke two floors.

   Dithering decoded images as well: a photograph arrives already carrying
   its own sensor and JPEG noise, which dithers it for free.  Adding an
   ordered threshold on top laid a regular crosshatch over an acceptance
   photo -- the row this feature was aimed at -- and moved every
   one of its metrics the wrong way (mae 7.77 -> 8.15, mismatch 39.8% ->
   40.7%, ssim 0.8570 -> 0.8518).

   What is left is exactly the case with no noise of its own: a ramp this
   renderer computed analytically, where consecutive pixels differ by less
   than one quantisation step and truncation therefore produces visible
   bands.  fixtures/banding-probe.html is the shape that motivates it.

   The 4x4 matrix is an exact fit for RGB565 rather than an arbitrary pick:
   its sixteen levels shift down to the eight thresholds a 5-bit channel
   needs (step 8) and the four a 6-bit channel needs (step 4), so every
   threshold a channel can use appears, evenly distributed.

   Coordinates are WORLD (page) coordinates: a tile always covers the same
   world pixels, so the pattern is stable in the tile cache and does not
   crawl across a surface when the page scrolls. */
static const uint8_t bayer_4x4[16] = {
     0,  8,  2, 10,
    12,  4, 14,  6,
     3, 11,  1,  9,
    15,  7, 13,  5
};

/* Applied to the SOURCE colour rather than at the quantisation point, which
   is equivalent for an opaque pixel -- rgb565(color + threshold) is exactly
   the thresholded quantisation -- and scales the dither down with alpha for
   a translucent one, so a faint overlay is not made noisy.  Keeping it here
   also leaves the blend and span machinery below completely untouched. */
static inline __attribute__((always_inline)) uint32_t rgb565_dither_source_inline(
    uint32_t color, int x, int y)
{
    unsigned threshold = bayer_4x4[((unsigned) y & 3u) * 4u
                                   + ((unsigned) x & 3u)];
    unsigned r = ((color >> 16) & 0xffu) + (threshold >> 1);
    unsigned g = ((color >> 8) & 0xffu) + (threshold >> 2);
    unsigned b = (color & 0xffu) + (threshold >> 1);
    /* Clamping keeps the top of each channel exact: 0xff is already the
       maximum code and must never wrap. */
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    return (color & 0xff000000u) | (r << 16) | (g << 8) | b;
}

static inline uint32_t rgb565_dither_source(uint32_t color, int x, int y)
{
    return rgb565_dither_source_inline(color, x, y);
}

static size_t utf8_advance(const char *text, size_t remaining,
                           unsigned char *glyph)
{
    unsigned char first = (unsigned char) text[0];
    if (first < 0x80u) {
        *glyph = first;
        return 1;
    }
    size_t width = 1;
    if ((first & 0xe0u) == 0xc0u) width = 2;
    else if ((first & 0xf0u) == 0xe0u) width = 3;
    else if ((first & 0xf8u) == 0xf0u) width = 4;
    if (width > remaining) width = 1;
    for (size_t i = 1; i < width; i++) {
        if (((unsigned char) text[i] & 0xc0u) != 0x80u) { width = 1; break; }
    }
    *glyph = '?';
    return width;
}
static bool rounded_distance_outside(int64_t dx, int64_t dy, int radius)
{
    if (radius <= 0) return false;
    uint64_t limit = (uint64_t) radius;
    uint64_t absolute_x = dx < 0 ? (uint64_t) (-dx) : (uint64_t) dx;
    uint64_t absolute_y = dy < 0 ? (uint64_t) (-dy) : (uint64_t) dy;
    if (absolute_x >= limit || absolute_y >= limit) return true;
    uint64_t x_squared = absolute_x * absolute_x;
    uint64_t radius_squared = limit * limit;
    /* Subtraction avoids overflowing the sum even for hostile retained
       coordinates near the signed-int limit. */
    return absolute_y * absolute_y >= radius_squared - x_squared;
}

static bool point_inside_rounded_rect_radii(
    int x, int y, int rect_x, int rect_y,
    int width, int height, const int radii[4])
{
    int64_t left = rect_x;
    int64_t top = rect_y;
    int64_t right = left + width;
    int64_t bottom = top + height;
    int64_t px = x;
    int64_t py = y;
    unsigned corner;
    int radius;
    int64_t cx, cy;
    if (px < left + radii[0] && py < top + radii[0]) {
        corner = 0;
        radius = radii[corner];
        cx = left + radius - 1;
        cy = top + radius - 1;
    } else if (px >= right - radii[1] && py < top + radii[1]) {
        corner = 1;
        radius = radii[corner];
        cx = right - radius;
        cy = top + radius - 1;
    } else if (px >= right - radii[2] && py >= bottom - radii[2]) {
        corner = 2;
        radius = radii[corner];
        cx = right - radius;
        cy = bottom - radius;
    } else if (px < left + radii[3] && py >= bottom - radii[3]) {
        corner = 3;
        radius = radii[corner];
        cx = left + radius - 1;
        cy = bottom - radius;
    } else {
        return true;
    }
    return radius <= 0
        || !rounded_distance_outside(px - cx, py - cy, radius);
}

/* Four fixed subpixel samples give rounded fills a stable 0/25/50/75/100%
   edge without floats, square roots, or a full supersampled tile. The caller
   already bounds x/y to the authored rectangle, so only corner pixels enter
   the circle test. Coordinates are in quarter-pixel units. */
static unsigned rounded_rect_coverage_quarters(
    int x, int y, int rect_x, int rect_y,
    int width, int height, const int radii[4])
{
    int64_t left = rect_x;
    int64_t top = rect_y;
    int64_t right = left + width;
    int64_t bottom = top + height;
    unsigned corner;
    int radius;
    int64_t center_x, center_y;
    if ((int64_t) x < left + radii[0]
        && (int64_t) y < top + radii[0]) {
        corner = 0;
        radius = radii[corner];
        center_x = (left + radius) * 4;
        center_y = (top + radius) * 4;
    } else if ((int64_t) x >= right - radii[1]
               && (int64_t) y < top + radii[1]) {
        corner = 1;
        radius = radii[corner];
        center_x = (right - radius) * 4;
        center_y = (top + radius) * 4;
    } else if ((int64_t) x >= right - radii[2]
               && (int64_t) y >= bottom - radii[2]) {
        corner = 2;
        radius = radii[corner];
        center_x = (right - radius) * 4;
        center_y = (bottom - radius) * 4;
    } else if ((int64_t) x < left + radii[3]
               && (int64_t) y >= bottom - radii[3]) {
        corner = 3;
        radius = radii[corner];
        center_x = (left + radius) * 4;
        center_y = (bottom - radius) * 4;
    } else {
        return 4u;
    }
    if (radius <= 0) return 4u;
    /*
     * Squaring is the only unbounded step here, and both operands come from
     * retained coordinates a hostile page can push near INT_MAX.
     * style_border_radius_resolve_corners caps a non-packed radius at
     * min(width, height)/2, which for an INT_MAX-wide box is about 2^30; at
     * quarter-pixel scale that is 2^32, and its square does not fit in the
     * 64-bit product. The sample offsets are worse: |dx| is bounded only by
     * the rectangle, so dx * dx can overflow the *signed* multiply, which is
     * undefined rather than merely wrong.
     *
     * Both are handled the way rounded_distance_outside() has always handled
     * its own: refuse the multiply instead of widening it.
     *
     * A radius past the bound falls back to that exact binary predicate,
     * which is overflow-free and answers the same question at whole-pixel
     * resolution -- subpixel coverage on a 67-million-pixel corner arc
     * cannot differ from it anyway. Below the bound we reject entire
     * pixels outside the radius on either axis before squaring.
     */
    static const int64_t COVERAGE_SCALED_RADIUS_LIMIT = INT64_C(1) << 30;
    int64_t radius_scaled = (int64_t) radius * 4;
    if (radius_scaled > COVERAGE_SCALED_RADIUS_LIMIT) {
        return point_inside_rounded_rect_radii(
                   x, y, rect_x, rect_y, width, height, radii) ? 4u : 0u;
    }
    /* The pixel centre is 2 mod 4 relative to each circle axis. If its
       distance exceeds the scaled radius (a multiple of 4), even the
       nearer sample is outside. Otherwise 2 <= distance <= 2^30 - 2.
       The farther sample adds (d+1)^2 - (d-1)^2 = 4d to the square. */
    int64_t dx = (int64_t) x * 4 + 2 - center_x;
    int64_t dy = (int64_t) y * 4 + 2 - center_y;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    if (dx > radius_scaled || dy > radius_scaled) return 0;
    uint64_t nearest = (uint64_t) (dx - 1) * (dx - 1)
                     + (uint64_t) (dy - 1) * (dy - 1);
    uint64_t limit = (uint64_t) radius_scaled * radius_scaled;
    if (nearest > limit) return 0;
    uint64_t margin = limit - nearest;
    uint64_t step_x = (uint64_t) dx * 4, step_y = (uint64_t) dy * 4;
    return 1u + (step_x <= margin) + (step_y <= margin)
              + (step_x + step_y <= margin);
}

/* A rounded stroke is the annulus between two rounded rectangles, so its
   coverage is the outer rectangle's minus the inner one's, measured at the
   same four fixed subpixel samples the fill path uses. Straight-edge pixels
   are unaffected: the inner box edges are whole pixels, so a pixel is either
   entirely inside or entirely outside that box, and both rectangles report
   4/4 away from their corners. Only corner pixels can land between.

   For any authored border the inner rectangle is contained in the outer one
   and the difference cannot go negative. A radius the corner resolver had to
   clamp differently on each rectangle is the exception, and there the inner
   count is taken as covering the whole pixel rather than allowed to wrap. */
typedef struct {
    int x;
    int y;
    int width;
    int height;
    const int *radii;
    bool has_inner;
    int inner_x;
    int inner_y;
    int inner_right;
    int inner_bottom;
    int inner_width;
    int inner_height;
    bool has_inner_radius;
    const int *inner_radii;
} RoundedStrokeGeometry;

static unsigned rounded_stroke_coverage_quarters(
    int x, int y, const RoundedStrokeGeometry *stroke)
{
    unsigned outer = rounded_rect_coverage_quarters(
        x, y, stroke->x, stroke->y, stroke->width, stroke->height,
        stroke->radii);
    if (outer == 0 || !stroke->has_inner
        || x < stroke->inner_x || x >= stroke->inner_right
        || y < stroke->inner_y || y >= stroke->inner_bottom) {
        return outer;
    }
    unsigned inner = stroke->has_inner_radius
        ? rounded_rect_coverage_quarters(
              x, y, stroke->inner_x, stroke->inner_y,
              stroke->inner_width, stroke->inner_height, stroke->inner_radii)
        : 4u;
    return inner >= outer ? 0u : outer - inner;
}

static bool point_inside_rounded_rect(int x, int y, int rect_x, int rect_y,
                                      int width, int height, int radius_code)
{
    if (style_border_radius_maximum(radius_code) <= 0) return true;
    int radii[4];
    style_border_radius_resolve_corners(
        radius_code, width, height, radii);
    return point_inside_rounded_rect_radii(
        x, y, rect_x, rect_y, width, height, radii);
}

/* Intersect one horizontal half-open span with the exact pixel coverage of a
   rounded rectangle. A rounded rectangle has one contiguous interval on each
   row, so two bounded binary searches replace a corner test for every pixel.
   The predicate deliberately remains point_inside_rounded_rect(), keeping the
   established integer edge convention byte-for-byte. */
static bool rounded_rect_clip_row_span(int rect_x, int rect_y,
                                       int width, int height, int radius_code,
                                       int y, int *x0, int *x1)
{
    if (x0 == NULL || x1 == NULL || *x0 >= *x1
        || width <= 0 || height <= 0) return false;
    int radii[4];
    style_border_radius_resolve_corners(
        radius_code, width, height, radii);
    int64_t left = rect_x;
    int64_t top = rect_y;
    int64_t right = left + width;
    int64_t bottom = top + height;
    if ((int64_t) y < top || (int64_t) y >= bottom
        || (int64_t) *x1 <= left || (int64_t) *x0 >= right) {
        return false;
    }
    int64_t clipped_left = *x0 > left ? *x0 : left;
    int64_t clipped_right = *x1 < right ? *x1 : right;
    if (clipped_left >= clipped_right) return false;
    int span_left = (int) clipped_left;
    int span_right = (int) clipped_right;
    /* Use the fitted corner on each side of this row. An oversized raw
       radius (e.g. 100%) can span both halves of the image; the predicate
       is then false/true/false instead of monotone within a tile. */
    int left_radius = (int64_t) y < top + radii[0] ? radii[0]
        : (int64_t) y >= bottom - radii[3] ? radii[3] : 0;
    int right_radius = (int64_t) y < top + radii[1] ? radii[1]
        : (int64_t) y >= bottom - radii[2] ? radii[2] : 0;
    if (left_radius > 0 || right_radius > 0) {
        int64_t left_corner_end = left + left_radius;
        if ((int64_t) span_left < left_corner_end) {
            int low = span_left;
            int high = span_right < left_corner_end
                ? span_right : (int) left_corner_end;
            while (low < high) {
                int middle = low + (high - low) / 2;
                if (point_inside_rounded_rect_radii(
                        middle, y, rect_x, rect_y,
                        width, height, radii)) {
                    high = middle;
                } else {
                    low = middle + 1;
                }
            }
            span_left = low;
        }
        int64_t right_corner_start = right - right_radius;
        if ((int64_t) span_right > right_corner_start) {
            int low = span_left > right_corner_start
                ? span_left : (int) right_corner_start;
            int high = span_right;
            while (low < high) {
                int middle = low + (high - low) / 2;
                if (point_inside_rounded_rect_radii(
                        middle, y, rect_x, rect_y,
                        width, height, radii)) {
                    low = middle + 1;
                } else {
                    high = middle;
                }
            }
            span_right = low;
        }
    }
    if (span_left >= span_right) return false;
    *x0 = span_left;
    *x1 = span_right;
    return true;
}
/* Cap multi-run polygon passes so nested concave clips never explode work
   and clip_pass_run stays in lockstep with render_rasterize_command. */
#define RENDER_POLYGON_RUN_LIMIT 64u

/* The stretch of a row this pass over a command draws in `clip`: 0, its only
   one (or its hull once the nested run budget is full). `run` holds one
   choice for each clip that fits within `budget`. */
static unsigned clip_pass_run(const RoundedClip *clip, unsigned *run,
                              unsigned *budget)
{
    unsigned runs = *run == 0 ? 1u
        : clip_shape_polygon_runs(clip->polygon, clip->radius);
    if (runs == 1u || *budget * runs > RENDER_POLYGON_RUN_LIMIT) return 0;
    *budget *= runs;
    unsigned shown = (*run - 1u) % runs + 1u;
    *run = (*run - 1u) / runs + 1u;
    return shown;
}

static bool point_in_rounded_clips(const RasterTarget *target, int x, int y)
{
    unsigned run = target->clip_run, budget = 1u;
    for (size_t i = 0; i < target->rounded_clip_count; i++) {
        const RoundedClip *clip = &target->rounded_clips[i];
        if (clip->polygon != NULL) {
            int x0 = x - clip->x, x1 = x0 + 1;
            if (!clip_shape_polygon_span(clip->polygon, clip->radius,
                    clip->width, clip->height, y - clip->y,
                    clip_pass_run(clip, &run, &budget), &x0, &x1))
                return false;
            continue;
        }
        if (clip_shape_code_kind(clip->radius) != CLIP_SHAPE_CODE_NONE) {
            if (!clip_shape_contains(clip->radius, clip->width, clip->height,
                                     x - clip->x, y - clip->y)) return false;
            continue;
        }
        if (!point_inside_rounded_rect(
                x, y, clip->x, clip->y, clip->width, clip->height,
                clip->radius)) return false;
    }
    return true;
}
typedef enum {
    FORCED_DARK_NONE = 0,
    FORCED_DARK_SURFACE,
    FORCED_DARK_INK,
    FORCED_DARK_BORDER
} ForcedDarkRole;
static bool raster_target_index(const RasterTarget *target, int x, int y,
                                size_t *index)
{
    if (target == NULL || target->pixels == NULL
        || x < target->left || y < target->top
        || x >= target->right || y >= target->bottom
        || (target->rounded_clip_count != 0
            && !point_in_rounded_clips(target, x, y))) {
        return false;
    }
    int local_x = x - target->origin_x;
    int local_y = y - target->origin_y;
    if (local_x < 0 || local_y < 0
        || local_x >= target->width || local_y >= target->height) return false;
    *index = (size_t) local_y * target->stride + local_x;
    return true;
}

static RasterTarget tile_raster_target(RenderTile *tile, int left, int top,
                                       int right, int bottom)
{
    return (RasterTarget) {
        .pixels = tile->pixels,
        .stride = TILEFINCH_TILE_SIZE,
        .origin_x = left,
        .origin_y = top,
        .width = TILEFINCH_TILE_SIZE,
        .height = TILEFINCH_TILE_SIZE,
        .left = left,
        .top = top,
        .right = right,
        .bottom = bottom
    };
}
static inline unsigned rgb_luminance(uint32_t color)
{
    unsigned red = (color >> 16) & 255u;
    unsigned green = (color >> 8) & 255u;
    unsigned blue = color & 255u;
    return (red * 77u + green * 150u + blue * 29u) >> 8;
}

static inline uint32_t forced_dark_color(
    uint32_t color, ForcedDarkRole role)
{
    if (role == FORCED_DARK_NONE) return color;
    unsigned red = (color >> 16) & 255u;
    unsigned green = (color >> 8) & 255u;
    unsigned blue = color & 255u;
    unsigned luminance = rgb_luminance(color);
    unsigned target = luminance;

    if (role == FORCED_DARK_SURFACE) {
        /*
         * Preserve surfaces which are already dark. Light surfaces are
         * compressed into a #121212-ish through #404040 range, retaining
         * hue through proportional channel scaling instead of inversion.
         */
        if (luminance <= 72u) return color;
        target = 18u + (255u - luminance) * 46u / 183u;
        red = red * target / luminance;
        green = green * target / luminance;
        blue = blue * target / luminance;
    } else {
        /*
         * Dark ink must become readable on the remapped surface. Existing
         * light ink remains authored-light; dark borders receive a quieter
         * lift than text so they do not dominate the page.
         */
        unsigned cutoff = role == FORCED_DARK_INK ? 176u : 144u;
        if (luminance >= cutoff) return color;
        target = role == FORCED_DARK_INK
            ? 232u - luminance * 32u / cutoff
            : 112u + luminance * 48u / cutoff;
        unsigned lift = target - luminance;
        red = red + lift > 255u ? 255u : red + lift;
        green = green + lift > 255u ? 255u : green + lift;
        blue = blue + lift > 255u ? 255u : blue + lift;
    }
    return (red << 16) | (green << 8) | blue;
}

/* A filter list as color matrices, in the order they apply. Channels are
   clamped between them, as CSS asks; steps no color can leave the range of
   are folded into the next. */
typedef struct RasterColorFilter {
    unsigned count;
    struct {
        int32_t weight[3][3]; /* Q12 */
        int32_t offset[3];    /* Q12, of 0..255 */
    } step[STYLE_FILTER_OP_LIMIT];
} RasterColorFilter;

typedef struct {
    float weight[3][3];
    float offset[3];
} RasterColorMatrix;

static bool raster_color_matrix_stays_in_range(const RasterColorMatrix *matrix)
{
    for (unsigned row = 0; row < 3; row++) {
        float low = matrix->offset[row], high = low;
        for (unsigned column = 0; column < 3; column++) {
            float reach = matrix->weight[row][column] * 255.0f;
            if (reach < 0.0f) low += reach;
            else high += reach;
        }
        if (low < -0.5f || high > 255.5f) return false;
    }
    return true;
}

/* The matrices of Filter Effects 1, section 12.1. */
static void raster_color_matrix_for_op(uint16_t op, RasterColorMatrix *matrix)
{
    static const float luma[3] = {0.2126f, 0.7152f, 0.0722f};
    static const float sepia[3][3] = {
        {0.393f, 0.769f, 0.189f}, {0.349f, 0.686f, 0.168f},
        {0.272f, 0.534f, 0.131f}
    };
    static const float hue[3][3] = {
        {-0.213f, -0.715f, 0.928f}, {0.143f, 0.140f, -0.283f},
        {-0.787f, 0.715f, 0.072f}
    };
    unsigned kind = style_filter_op_kind(op);
    float amount = (float) style_filter_op_amount(op)
        / (float) STYLE_FILTER_OP_ONE;
    float own = amount, gray = 0.0f, warm = 0.0f, turn = 0.0f, offset = 0.0f;
    if (kind == STYLE_FILTER_GRAYSCALE) {
        own = 1.0f - amount;
        gray = amount;
    } else if (kind == STYLE_FILTER_SATURATE) {
        gray = 1.0f - amount;
    } else if (kind == STYLE_FILTER_SEPIA) {
        own = 1.0f - amount;
        warm = amount;
    } else if (kind == STYLE_FILTER_INVERT) {
        own = 1.0f - 2.0f * amount;
        offset = 255.0f * amount;
    } else if (kind == STYLE_FILTER_CONTRAST) {
        offset = 127.5f * (1.0f - amount);
    } else if (kind == STYLE_FILTER_HUE_ROTATE) {
        float angle = (float) style_filter_op_amount(op) * 0.01745329252f;
        own = cosf(angle);
        gray = 1.0f - own;
        turn = sinf(angle);
    }
    for (unsigned row = 0; row < 3; row++) {
        for (unsigned column = 0; column < 3; column++)
            matrix->weight[row][column] = (row == column ? own : 0.0f)
                + gray * luma[column] + warm * sepia[row][column]
                + turn * hue[row][column];
        matrix->offset[row] = offset;
    }
}

static void raster_color_filter_build(
    RasterColorFilter *filter, const uint16_t ops[STYLE_FILTER_OP_LIMIT])
{
    RasterColorMatrix folded = {0};
    filter->count = 0;
    for (unsigned i = 0; i < STYLE_FILTER_OP_LIMIT && ops[i] != 0; i++) {
        RasterColorMatrix next;
        raster_color_matrix_for_op(ops[i], &next);
        if (i != 0 && raster_color_matrix_stays_in_range(&folded)) {
            RasterColorMatrix product;
            for (unsigned row = 0; row < 3; row++) {
                product.offset[row] = next.offset[row];
                for (unsigned column = 0; column < 3; column++) {
                    product.weight[row][column] = 0.0f;
                    for (unsigned k = 0; k < 3; k++)
                        product.weight[row][column] += next.weight[row][k]
                            * folded.weight[k][column];
                    product.offset[row] += next.weight[row][column]
                        * folded.offset[column];
                }
            }
            folded = product;
            filter->count--;
        } else {
            folded = next;
        }
        for (unsigned row = 0; row < 3; row++) {
            for (unsigned column = 0; column < 3; column++)
                filter->step[filter->count].weight[row][column] =
                    (int32_t) (folded.weight[row][column] * 4096.0f);
            filter->step[filter->count].offset[row] =
                (int32_t) (folded.offset[row] * 4096.0f) + 2048;
        }
        filter->count++;
    }
}

static TILEFINCH_OUT_OF_LINE uint32_t raster_color_filter_apply(
    const RasterColorFilter *filter, uint32_t color)
{
    int32_t channel[3] = {(int32_t) ((color >> 16) & 255u),
                          (int32_t) ((color >> 8) & 255u),
                          (int32_t) (color & 255u)};
    for (unsigned i = 0; i < filter->count; i++) {
        int32_t next[3];
        for (unsigned row = 0; row < 3; row++) {
            const int32_t *weight = filter->step[i].weight[row];
            int32_t value = (weight[0] * channel[0] + weight[1] * channel[1]
                + weight[2] * channel[2] + filter->step[i].offset[row]) >> 12;
            next[row] = value < 0 ? 0 : value > 255 ? 255 : value;
        }
        memcpy(channel, next, sizeof(next));
    }
    return (uint32_t) channel[0] << 16 | (uint32_t) channel[1] << 8
        | (uint32_t) channel[2];
}

static inline uint32_t raster_filter_color(
    uint32_t color, const RasterColorFilter *filter, bool forced_dark,
    ForcedDarkRole forced_dark_role)
{
    if (filter != NULL) color = raster_color_filter_apply(filter, color);
    return forced_dark ? forced_dark_color(color, forced_dark_role) : color;
}

static inline uint32_t raster_target_color(
    const RasterTarget *target, uint32_t color)
{
    if (target->resolved_color_valid
        && color == target->resolved_color_source) {
        return target->resolved_color_value;
    }
    return raster_filter_color(
        color, target->color_filter, target->forced_dark,
        (ForcedDarkRole) target->forced_dark_role);
}

static inline uint32_t raster_mix_color(
    uint16_t destination, uint32_t foreground, unsigned mode)
{
    if (mode == LAYOUT_MIX_BLEND_NORMAL) return foreground;
    unsigned dr = tilefinch_rgb5_to_u8(
        tilefinch_rgb565_red_code(destination));
    unsigned dg = tilefinch_rgb6_to_u8(
        tilefinch_rgb565_green_code(destination));
    unsigned db = tilefinch_rgb5_to_u8(
        tilefinch_rgb565_blue_code(destination));
    unsigned fr = (foreground >> 16) & 255u;
    unsigned fg = (foreground >> 8) & 255u;
    unsigned fb = foreground & 255u;
    if (mode == LAYOUT_MIX_BLEND_MULTIPLY) {
        fr = (fr * dr + 127u) / 255u;
        fg = (fg * dg + 127u) / 255u;
        fb = (fb * db + 127u) / 255u;
    } else if (mode == LAYOUT_MIX_BLEND_SCREEN) {
        fr = 255u - ((255u - fr) * (255u - dr) + 127u) / 255u;
        fg = 255u - ((255u - fg) * (255u - dg) + 127u) / 255u;
        fb = 255u - ((255u - fb) * (255u - db) + 127u) / 255u;
    } else if (mode == LAYOUT_MIX_BLEND_DARKEN) {
        if (dr < fr) fr = dr;
        if (dg < fg) fg = dg;
        if (db < fb) fb = db;
    }
    return (fr << 16) | (fg << 8) | fb;
}

/* ceil(2^32 / d): for a dividend below 2^16, (n * R[d]) >> 32 is n / d
   (the error stays below 1/d), so the alpha compositing below divides with
   one multiply instead of a hardware divide. R[1] is never used with a
   nonzero dividend: an output alpha of 1 comes only from a zero source
   alpha over a zero destination. */
static const uint32_t blend_reciprocals[256] = {
    UINT32_C(0x00000000), UINT32_C(0xffffffff), UINT32_C(0x80000000), UINT32_C(0x55555556),
    UINT32_C(0x40000000), UINT32_C(0x33333334), UINT32_C(0x2aaaaaab), UINT32_C(0x24924925),
    UINT32_C(0x20000000), UINT32_C(0x1c71c71d), UINT32_C(0x1999999a), UINT32_C(0x1745d175),
    UINT32_C(0x15555556), UINT32_C(0x13b13b14), UINT32_C(0x12492493), UINT32_C(0x11111112),
    UINT32_C(0x10000000), UINT32_C(0x0f0f0f10), UINT32_C(0x0e38e38f), UINT32_C(0x0d79435f),
    UINT32_C(0x0ccccccd), UINT32_C(0x0c30c30d), UINT32_C(0x0ba2e8bb), UINT32_C(0x0b21642d),
    UINT32_C(0x0aaaaaab), UINT32_C(0x0a3d70a4), UINT32_C(0x09d89d8a), UINT32_C(0x097b425f),
    UINT32_C(0x0924924a), UINT32_C(0x08d3dcb1), UINT32_C(0x08888889), UINT32_C(0x08421085),
    UINT32_C(0x08000000), UINT32_C(0x07c1f07d), UINT32_C(0x07878788), UINT32_C(0x07507508),
    UINT32_C(0x071c71c8), UINT32_C(0x06eb3e46), UINT32_C(0x06bca1b0), UINT32_C(0x06906907),
    UINT32_C(0x06666667), UINT32_C(0x063e7064), UINT32_C(0x06186187), UINT32_C(0x05f417d1),
    UINT32_C(0x05d1745e), UINT32_C(0x05b05b06), UINT32_C(0x0590b217), UINT32_C(0x0572620b),
    UINT32_C(0x05555556), UINT32_C(0x0539782a), UINT32_C(0x051eb852), UINT32_C(0x05050506),
    UINT32_C(0x04ec4ec5), UINT32_C(0x04d4873f), UINT32_C(0x04bda130), UINT32_C(0x04a7904b),
    UINT32_C(0x04924925), UINT32_C(0x047dc120), UINT32_C(0x0469ee59), UINT32_C(0x0456c798),
    UINT32_C(0x04444445), UINT32_C(0x04325c54), UINT32_C(0x04210843), UINT32_C(0x04104105),
    UINT32_C(0x04000000), UINT32_C(0x03f03f04), UINT32_C(0x03e0f83f), UINT32_C(0x03d22636),
    UINT32_C(0x03c3c3c4), UINT32_C(0x03b5cc0f), UINT32_C(0x03a83a84), UINT32_C(0x039b0ad2),
    UINT32_C(0x038e38e4), UINT32_C(0x0381c0e1), UINT32_C(0x03759f23), UINT32_C(0x0369d037),
    UINT32_C(0x035e50d8), UINT32_C(0x03531ded), UINT32_C(0x03483484), UINT32_C(0x033d91d3),
    UINT32_C(0x03333334), UINT32_C(0x03291620), UINT32_C(0x031f3832), UINT32_C(0x03159722),
    UINT32_C(0x030c30c4), UINT32_C(0x03030304), UINT32_C(0x02fa0be9), UINT32_C(0x02f14991),
    UINT32_C(0x02e8ba2f), UINT32_C(0x02e05c0c), UINT32_C(0x02d82d83), UINT32_C(0x02d02d03),
    UINT32_C(0x02c8590c), UINT32_C(0x02c0b02d), UINT32_C(0x02b93106), UINT32_C(0x02b1da47),
    UINT32_C(0x02aaaaab), UINT32_C(0x02a3a0fe), UINT32_C(0x029cbc15), UINT32_C(0x0295fad5),
    UINT32_C(0x028f5c29), UINT32_C(0x0288df0d), UINT32_C(0x02828283), UINT32_C(0x027c4598),
    UINT32_C(0x02762763), UINT32_C(0x02702703), UINT32_C(0x026a43a0), UINT32_C(0x02647c6a),
    UINT32_C(0x025ed098), UINT32_C(0x02593f6a), UINT32_C(0x0253c826), UINT32_C(0x024e6a18),
    UINT32_C(0x02492493), UINT32_C(0x0243f6f1), UINT32_C(0x023ee090), UINT32_C(0x0239e0d6),
    UINT32_C(0x0234f72d), UINT32_C(0x02302303), UINT32_C(0x022b63cc), UINT32_C(0x0226b903),
    UINT32_C(0x02222223), UINT32_C(0x021d9eae), UINT32_C(0x02192e2a), UINT32_C(0x0214d022),
    UINT32_C(0x02108422), UINT32_C(0x020c49bb), UINT32_C(0x02082083), UINT32_C(0x02040811),
    UINT32_C(0x02000000), UINT32_C(0x01fc07f1), UINT32_C(0x01f81f82), UINT32_C(0x01f4465a),
    UINT32_C(0x01f07c20), UINT32_C(0x01ecc07c), UINT32_C(0x01e9131b), UINT32_C(0x01e573ad),
    UINT32_C(0x01e1e1e2), UINT32_C(0x01de5d6f), UINT32_C(0x01dae608), UINT32_C(0x01d77b66),
    UINT32_C(0x01d41d42), UINT32_C(0x01d0cb59), UINT32_C(0x01cd8569), UINT32_C(0x01ca4b31),
    UINT32_C(0x01c71c72), UINT32_C(0x01c3f8f1), UINT32_C(0x01c0e071), UINT32_C(0x01bdd2b9),
    UINT32_C(0x01bacf92), UINT32_C(0x01b7d6c4), UINT32_C(0x01b4e81c), UINT32_C(0x01b20365),
    UINT32_C(0x01af286c), UINT32_C(0x01ac5702), UINT32_C(0x01a98ef7), UINT32_C(0x01a6d01b),
    UINT32_C(0x01a41a42), UINT32_C(0x01a16d40), UINT32_C(0x019ec8ea), UINT32_C(0x019c2d15),
    UINT32_C(0x0199999a), UINT32_C(0x01970e50), UINT32_C(0x01948b10), UINT32_C(0x01920fb5),
    UINT32_C(0x018f9c19), UINT32_C(0x018d3019), UINT32_C(0x018acb91), UINT32_C(0x01886e60),
    UINT32_C(0x01861862), UINT32_C(0x0183c978), UINT32_C(0x01818182), UINT32_C(0x017f4060),
    UINT32_C(0x017d05f5), UINT32_C(0x017ad221), UINT32_C(0x0178a4c9), UINT32_C(0x01767dcf),
    UINT32_C(0x01745d18), UINT32_C(0x01724288), UINT32_C(0x01702e06), UINT32_C(0x016e1f77),
    UINT32_C(0x016c16c2), UINT32_C(0x016a13ce), UINT32_C(0x01681682), UINT32_C(0x01661ec7),
    UINT32_C(0x01642c86), UINT32_C(0x01623fa8), UINT32_C(0x01605817), UINT32_C(0x015e75bc),
    UINT32_C(0x015c9883), UINT32_C(0x015ac057), UINT32_C(0x0158ed24), UINT32_C(0x01571ed4),
    UINT32_C(0x01555556), UINT32_C(0x01539095), UINT32_C(0x0151d07f), UINT32_C(0x01501502),
    UINT32_C(0x014e5e0b), UINT32_C(0x014cab89), UINT32_C(0x014afd6b), UINT32_C(0x0149539f),
    UINT32_C(0x0147ae15), UINT32_C(0x01460cbd), UINT32_C(0x01446f87), UINT32_C(0x0142d663),
    UINT32_C(0x01414142), UINT32_C(0x013fb014), UINT32_C(0x013e22cc), UINT32_C(0x013c995b),
    UINT32_C(0x013b13b2), UINT32_C(0x013991c3), UINT32_C(0x01381382), UINT32_C(0x013698e0),
    UINT32_C(0x013521d0), UINT32_C(0x0133ae46), UINT32_C(0x01323e35), UINT32_C(0x0130d191),
    UINT32_C(0x012f684c), UINT32_C(0x012e025d), UINT32_C(0x012c9fb5), UINT32_C(0x012b404b),
    UINT32_C(0x0129e413), UINT32_C(0x01288b02), UINT32_C(0x0127350c), UINT32_C(0x0125e228),
    UINT32_C(0x0124924a), UINT32_C(0x01234568), UINT32_C(0x0121fb79), UINT32_C(0x0120b471),
    UINT32_C(0x011f7048), UINT32_C(0x011e2ef4), UINT32_C(0x011cf06b), UINT32_C(0x011bb4a5),
    UINT32_C(0x011a7b97), UINT32_C(0x01194539), UINT32_C(0x01181182), UINT32_C(0x0116e069),
    UINT32_C(0x0115b1e6), UINT32_C(0x011485f1), UINT32_C(0x01135c82), UINT32_C(0x0112358f),
    UINT32_C(0x01111112), UINT32_C(0x010fef02), UINT32_C(0x010ecf57), UINT32_C(0x010db20b),
    UINT32_C(0x010c9715), UINT32_C(0x010b7e6f), UINT32_C(0x010a6811), UINT32_C(0x010953f4),
    UINT32_C(0x01084211), UINT32_C(0x01073261), UINT32_C(0x010624de), UINT32_C(0x01051980),
    UINT32_C(0x01041042), UINT32_C(0x0103091c), UINT32_C(0x01020409), UINT32_C(0x01010102),
};

/* Blend one already-resolved pixel.  Shared by the per-pixel path and the
   span loops below so the blend math has a single definition. */
static inline void blend_at_index(RasterTarget *target, size_t index,
                                  uint32_t foreground, unsigned alpha)
{
    foreground = raster_target_color(target, foreground);
    foreground = raster_mix_color(
        target->pixels[index], foreground, target->blend_mode);
    if (target->alpha != NULL) {
        unsigned destination_alpha = target->alpha[index];
        /* Over a transparent pixel the source is stored as it is, with its
           own alpha; an opaque source replaces whatever was there. */
        if (alpha == 255u || destination_alpha == 0u) {
            target->pixels[index] = rgb565(foreground);
            target->alpha[index] = (uint8_t) alpha;
            return;
        }
        uint16_t destination = target->pixels[index];
        /* (255 * (255 - a) + 127) / 255 is 255 - a: an opaque destination
           stays opaque and takes the ordinary blend at the source alpha. */
        if (destination_alpha == 255u) {
            target->pixels[index] = blend_rgb565(
                destination, foreground, alpha);
            return;
        }
        /* The dividend is at most 254 * 255 + 127, inside the exact range
           of the shift form (a -Os build emits a hardware divide for the
           constant on the Allegrex). The output alpha is at least the
           destination's, so never zero here. */
        unsigned output_alpha = alpha + tilefinch_div255_u16(
            destination_alpha * (255u - alpha) + 127u);
        unsigned effective = (unsigned) (((uint64_t) (alpha * 255u)
            * blend_reciprocals[output_alpha]) >> 32);
        target->pixels[index] = blend_rgb565(
            destination, foreground, effective);
        target->alpha[index] = (uint8_t) output_alpha;
        return;
    }
    uint16_t destination = target->pixels[index];
    target->pixels[index] = alpha == 255u
        ? rgb565(foreground)
        : blend_rgb565(destination, foreground, alpha);
}

/* Flat CSS surfaces use the coordinated neutral quantizer regardless of
   whether clipping or rounded corners select the span or per-pixel path. So
   do translucent ones over an opaque pixel: a 5% gray over a pale page is
   as visible a tint. */
static inline void blend_surface_at_index(
    RasterTarget *target, size_t index, uint32_t foreground, unsigned alpha)
{
    /* Over a transparent pixel of a retained layer the color is stored
       whole, whatever its alpha. */
    bool stored = alpha == 255u
        || (target->alpha != NULL && target->alpha[index] == 0u);
    if (!stored && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL
        && (target->alpha == NULL || target->alpha[index] == 255u)) {
        target->pixels[index] = rgb565_surface(blend_rgb888(
            target->pixels[index], raster_target_color(target, foreground),
            alpha));
        return;
    }
    if (!stored || target->blend_mode != LAYOUT_MIX_BLEND_NORMAL) {
        blend_at_index(target, index, foreground, alpha);
        return;
    }
    foreground = raster_target_color(target, foreground);
    target->pixels[index] = rgb565_surface(foreground);
    if (target->alpha != NULL) target->alpha[index] = (uint8_t) alpha;
}

/* The fully covered interior of a fill on one row: count pixels from
   index, all at the same source alpha. An opaque surface is one colour,
   converted once. A translucent fill memoizes the blend,
   which for one command (one colour, filter and blend mode) is a pure
   function of the destination pixel, its alpha and the source alpha: a
   panel background over its own dithered glow meets a handful of
   destinations, repeating every four pixels, so the memo slot is the
   position and almost every pixel replays a stored result instead of
   the divisions. Exact by construction; with memo NULL every pixel takes
   the reference blend. */
enum { BLEND_MEMO_SLOTS = 8 };

typedef struct {
    uint32_t keys[BLEND_MEMO_SLOTS];
    uint16_t pixels[BLEND_MEMO_SLOTS];
    uint8_t alphas[BLEND_MEMO_SLOTS];
} BlendMemo;

static void blend_memo_reset(BlendMemo *memo)
{
    memset(memo->keys, 0xff, sizeof(memo->keys));
}

__attribute__((noinline))
static void fill_interior_span(RasterTarget *target, size_t index, int count,
                               uint32_t color, unsigned alpha,
                               BlendMemo *memo)
{
    uint16_t *pixels = target->pixels + index;
    uint8_t *coverage = target->alpha == NULL ? NULL : target->alpha + index;
    if (alpha == 255u && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL) {
        uint16_t surface = rgb565_surface(raster_target_color(target, color));
        for (int at = 0; at < count; at++) pixels[at] = surface;
        if (coverage != NULL) memset(coverage, 255, (size_t) count);
        return;
    }
    if (memo == NULL || alpha == 255u) {
        for (int at = 0; at < count; at++)
            blend_surface_at_index(target, index + (size_t) at, color, alpha);
        return;
    }
    /* A source alpha below 255 keeps every key below the empty marker. */
    uint32_t source = (uint32_t) alpha << 24;
    for (int at = 0; at < count; at++) {
        uint32_t key = pixels[at] | source | (coverage == NULL ? 0u
            : (uint32_t) coverage[at] << 16);
        unsigned slot = (unsigned) (index + (size_t) at)
            & (BLEND_MEMO_SLOTS - 1u);
        if (memo->keys[slot] == key) {
            pixels[at] = memo->pixels[slot];
            if (coverage != NULL) coverage[at] = memo->alphas[slot];
            continue;
        }
        blend_surface_at_index(target, index + (size_t) at, color, alpha);
        memo->keys[slot] = key;
        memo->pixels[slot] = pixels[at];
        if (coverage != NULL) memo->alphas[slot] = coverage[at];
    }
}

static void blend_pixel(RasterTarget *target, int world_x, int world_y,
                        uint32_t foreground, unsigned alpha)
{
    if (alpha == 0) return;
    size_t destination_index = 0;
    if (!raster_target_index(target, world_x, world_y,
                             &destination_index)) return;
    blend_at_index(target, destination_index, foreground, alpha);
}

/* Clip one horizontal span [x0, x1) on row y against the target's rectangular
   and rounded clips, resolving the exact row interval and base index once
   instead of re-deriving geometry and address per pixel. */
bool render_raster_target_span(const RasterTarget *target, int y, int x0,
                               int x1, int *span_x0, int *span_x1,
                               size_t *row_index, bool *rounded)
{
    if (target == NULL || target->pixels == NULL
        || y < target->top || y >= target->bottom) return false;
    int local_y = y - target->origin_y;
    if (local_y < 0 || local_y >= target->height) return false;
    if (x0 < target->left) x0 = target->left;
    if (x1 > target->right) x1 = target->right;
    if (x0 < target->origin_x) x0 = target->origin_x;
    if (x1 > target->origin_x + target->width) {
        x1 = target->origin_x + target->width;
    }
    unsigned run = target->clip_run, budget = 1u;
    for (size_t i = 0; i < target->rounded_clip_count; i++) {
        const RoundedClip *clip = &target->rounded_clips[i];
        if (clip->polygon != NULL) {
            x0 -= clip->x;
            x1 -= clip->x;
            if (!clip_shape_polygon_span(clip->polygon, clip->radius,
                    clip->width, clip->height, y - clip->y,
                    clip_pass_run(clip, &run, &budget), &x0, &x1))
                return false;
            x0 += clip->x;
            x1 += clip->x;
            continue;
        }
        if (clip_shape_code_kind(clip->radius) != CLIP_SHAPE_CODE_NONE) {
            x0 -= clip->x;
            x1 -= clip->x;
            if (!clip_shape_row_span(clip->radius, clip->width, clip->height,
                                     y - clip->y, &x0, &x1)) return false;
            x0 += clip->x;
            x1 += clip->x;
            continue;
        }
        if (!rounded_rect_clip_row_span(
                clip->x, clip->y, clip->width, clip->height, clip->radius,
                y, &x0, &x1)) return false;
    }
    if (x0 >= x1) return false;
    *span_x0 = x0;
    *span_x1 = x1;
    *row_index = (size_t) local_y * target->stride
                 + (size_t) (x0 - target->origin_x);
    *rounded = false;
    return true;
}
/* Advances a tile coordinate already reduced into [0, period) by a
   non-negative delta, without a division.  Sizes are compared by
   subtraction so neither branch can form a sum outside the int range; the
   reduction of delta is reached only when one output pixel steps across a
   whole tile, which needs an extreme viewport scale. */
static int sprite_tile_wrap(int wrapped, int delta, int period)
{
    if (period <= 0 || delta < 0) return wrapped;
    if (delta >= period) delta %= period;
    int room = period - delta;
    return wrapped >= room ? wrapped - room : wrapped + delta;
}
#include "render/glyph_raster.inc"
static uint32_t image_pixel_color(const ImageResource *image,
                                 const unsigned char *pixel)
{
    if (image->canvas_premultiplied && pixel[3] != 255u && pixel[3] != 0u)
        return (tilefinch_unpremultiply_u8(pixel[0], pixel[3]) << 16)
            | (tilefinch_unpremultiply_u8(pixel[1], pixel[3]) << 8)
            | tilefinch_unpremultiply_u8(pixel[2], pixel[3]);
    return ((uint32_t) pixel[0] << 16) | ((uint32_t) pixel[1] << 8) | pixel[2];
}
typedef struct {
    const StyleGradient *ramp;
    const RenderGradientCacheEntry *setup;
    DrawCommand local;
} ImageMaskGradient;

static void image_mask_gradient_prepare(TileCache *cache,
    const DrawCommand *command, ImageMaskGradient *paint,
    RenderGradientCacheEntry *fallback);
static uint32_t image_mask_gradient_argb(const DrawCommand *command,
    const ImageMaskGradient *paint, int x, int y);

/* A conservative interior: rounded coverage is exactly four here. Keep
   antialiased corners on the original pixel path, including asymmetric radii. */
static void raster_rounded_interior(const DrawCommand *command,
    const int radii[4], int y, int *start, int *end)
{
    int left_inset = 0, right_inset = 0;
    int64_t top = command->y, bottom = top + command->height;
    if ((int64_t) y < top + radii[0]) left_inset = radii[0];
    if ((int64_t) y >= bottom - radii[3] && radii[3] > left_inset)
        left_inset = radii[3];
    if ((int64_t) y < top + radii[1]) right_inset = radii[1];
    if ((int64_t) y >= bottom - radii[2] && radii[2] > right_inset)
        right_inset = radii[2];
    int64_t left = (int64_t) command->x + left_inset;
    int64_t right = (int64_t) command->x + command->width - right_inset;
    int old_start = *start, old_end = *end;
    if (left > *start) *start = left < old_end ? (int) left : old_end;
    if (right < *end) *end = right > old_start ? (int) right : old_start;
}

/* Destination-sized decoded rows need neither scaling nor general color
   resolution. Do not assume opacity from the format: transparent samples
   still use precisely the existing compositing arithmetic. */
static __attribute__((noinline)) void rasterize_image_row(
    RasterTarget *target, size_t index, const unsigned char *pixel, int count)
{
    for (int at = 0; at < count; at++, index++, pixel += 4) {
        if (pixel[3] == 255u) {
            target->pixels[index] = tilefinch_rgb565_pack_u8(
                pixel[0], pixel[1], pixel[2]);
            if (target->alpha != NULL) target->alpha[index] = 255u;
        } else if (pixel[3] != 0u) {
            blend_at_index(target, index, ((uint32_t) pixel[0] << 16)
                | ((uint32_t) pixel[1] << 8) | pixel[2], pixel[3]);
        }
    }
}

static int raster_extent_to_int(int64_t value);

__attribute__((noinline)) void render_image_linear_pixel(
    const unsigned char *pixels, int width, int height, int fx, int fy,
    unsigned char output[4])
{
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    int x = fx / 256, y = fy / 256;
    if (x >= width) x = width - 1;
    if (y >= height) y = height - 1;
    unsigned dx = (unsigned) fx & 255u, dy = (unsigned) fy & 255u;
    const unsigned char *p[4];
    p[0] = pixels + ((size_t) y * width + x) * 4u;
    p[1] = p[0] + (x + 1 < width ? 4 : 0);
    p[2] = p[0] + (y + 1 < height ? (size_t) width * 4u : 0u);
    p[3] = p[2] + (x + 1 < width ? 4 : 0);
    unsigned weights[4] = {(256u-dx)*(256u-dy), dx*(256u-dy),
                           (256u-dx)*dy, dx*dy};
    unsigned alpha = 0;
    for (unsigned i = 0; i < 4; i++) alpha += weights[i] * p[i][3];
    output[3] = (unsigned char) ((alpha + 32768u) >> 16);
    bool opaque = alpha == 255u * 65536u;
    for (unsigned c = 0; c < 3; c++) {
        unsigned sum = 0;
        for (unsigned i = 0; i < 4; i++)
            sum += weights[i] * p[i][c] * (opaque ? 1u : p[i][3]);
        output[c] = (unsigned char) (opaque ? (sum + 32768u) >> 16
            : alpha != 0 ? (sum + alpha / 2u) / alpha : 0u);
    }
}

/* Where a picture of pixel_width by pixel_height lies in its box, and the
   part of it shown there. */
typedef struct {
    int x, y, width, height;
    int source_x, source_y, source_width, source_height;
} ImageFitBox;

static void image_fit_box(const DrawCommand *command, int box_width,
                          int box_height, int pixel_width, int pixel_height,
                          ImageFitBox *fit)
{
    *fit = (ImageFitBox) {
        .width = box_width, .height = box_height,
        .source_width = pixel_width, .source_height = pixel_height
    };
    if (command->image_fit != LAYOUT_IMAGE_FIT_CONTAIN
        && command->image_fit != LAYOUT_IMAGE_FIT_COVER
        && command->image_fit != LAYOUT_IMAGE_FIT_NONE
        && command->image_fit != LAYOUT_IMAGE_FIT_SCALE_DOWN) return;
    uint16_t encoded_x = (uint16_t) draw_command_image_offset_x(command);
    uint16_t encoded_y = (uint16_t) draw_command_image_offset_y(command);
    int position_x = style_object_position_percent(encoded_x);
    int position_y = style_object_position_percent(encoded_y);
    int offset_x = style_object_position_offset(encoded_x);
    int offset_y = style_object_position_offset(encoded_y);
    bool wider = (int64_t) pixel_width * box_height
        > (int64_t) pixel_height * box_width;
    if (command->image_fit == LAYOUT_IMAGE_FIT_COVER) {
        if (wider) {
            fit->source_width = tilefinch_mul_div_int(
                pixel_height, box_width, box_height);
            if (fit->source_width < 1) fit->source_width = 1;
            fit->source_x = render_saturating_subtract_int(
                tilefinch_mul_div_int(
                    pixel_width - fit->source_width, position_x, 100),
                offset_x);
        } else {
            fit->source_height = tilefinch_mul_div_int(
                pixel_width, box_height, box_width);
            if (fit->source_height < 1) fit->source_height = 1;
            fit->source_y = render_saturating_subtract_int(
                tilefinch_mul_div_int(
                    pixel_height - fit->source_height, position_y, 100),
                offset_y);
        }
        return;
    }
    bool contain = command->image_fit == LAYOUT_IMAGE_FIT_CONTAIN
        || (command->image_fit == LAYOUT_IMAGE_FIT_SCALE_DOWN
            && (pixel_width > box_width || pixel_height > box_height));
    if (!contain) {
        fit->width = pixel_width;
        fit->height = pixel_height;
    } else if (wider) {
        fit->height = tilefinch_mul_div_int(
            box_width, pixel_height, pixel_width);
        if (fit->height < 1) fit->height = 1;
    } else {
        fit->width = tilefinch_mul_div_int(
            box_height, pixel_width, pixel_height);
        if (fit->width < 1) fit->width = 1;
    }
    /* A contained picture fills one axis, where its position has no say. */
    if (!contain || !wider)
        fit->x = render_saturating_add_int(
            tilefinch_mul_div_int(box_width - fit->width, position_x, 100),
            offset_x);
    if (!contain || wider)
        fit->y = render_saturating_add_int(
            tilefinch_mul_div_int(box_height - fit->height, position_y, 100),
            offset_y);
}

/* The point of an unturned picture command, `width` by `height`, that a
   turned one shows `x`, `y` from its corner. */
static void image_unturned_point(const DrawCommand *command, int width,
                                 int height, int x, int y, int *at_x,
                                 int *at_y)
{
    unsigned rotation = draw_command_rotation_quadrants(command);
    *at_x = x;
    *at_y = y;
    if (rotation == 1u) {
        *at_x = y;
        *at_y = height - 1 - x;
    } else if (rotation == 2u) {
        *at_x = width - 1 - x;
        *at_y = height - 1 - y;
    } else if (rotation == 3u) {
        *at_x = width - 1 - y;
        *at_y = x;
    }
    if (draw_command_image_mirrored(command)) *at_x = width - 1 - *at_x;
}

/* One axis of an unturned picture: from a box coordinate to its pixels. */
typedef struct {
    int origin, extent, source, source_extent, pixels;
    bool sprite, tile;
    int numerator, denominator;
} TurnedImageAxis;

static int turned_image_source(const TurnedImageAxis *axis, int at)
{
    if (axis->sprite) {
        at = render_saturating_subtract_int(
            tilefinch_mul_div_int(at, axis->denominator, axis->numerator),
            axis->origin);
        if (axis->tile && axis->extent > 0) {
            at %= axis->extent;
            if (at < 0) at += axis->extent;
        }
    } else {
        at = render_saturating_subtract_int(at, axis->origin);
    }
    if (at < 0 || at >= axis->extent) return -1;
    int source = render_saturating_add_int(axis->source,
        tilefinch_mul_div_int(at, axis->source_extent, axis->extent));
    if (source < 0) return 0;
    return source >= axis->pixels ? axis->pixels - 1 : source;
}

/* Paints a picture turned by quarters or mirrored. Works in strips so that
   each column's place in the picture is found once. */
static __attribute__((noinline)) void rasterize_turned_image(
    const TileCache *cache, RasterTarget *target, const DrawCommand *command,
    const ImageMaskGradient *mask_gradient, const unsigned char *pixels,
    int pixel_width, int pixel_height)
{
    enum { STRIP = 64 };
    const ImageResource *image = command->image;
    bool sideways = (draw_command_rotation_quadrants(command) & 1u) != 0;
    int width = sideways ? command->height : command->width;
    int height = sideways ? command->width : command->height;
    TurnedImageAxis across = {.pixels = pixel_width};
    TurnedImageAxis down = {.pixels = pixel_height};
    if (command->image_fit >= LAYOUT_IMAGE_FIT_SPRITE
        && command->image_fit <= LAYOUT_IMAGE_FIT_SPRITE_TILE_XY) {
        const ViewportContext *viewport = &cache->source_layout->viewport;
        across.sprite = down.sprite = true;
        across.tile = command->image_fit == LAYOUT_IMAGE_FIT_SPRITE_TILE_X
            || command->image_fit == LAYOUT_IMAGE_FIT_SPRITE_TILE_XY;
        down.tile = command->image_fit == LAYOUT_IMAGE_FIT_SPRITE_TILE_Y
            || command->image_fit == LAYOUT_IMAGE_FIT_SPRITE_TILE_XY;
        across.origin = draw_command_image_offset_x(command);
        down.origin = draw_command_image_offset_y(command);
        across.extent = draw_command_image_sprite_width(command);
        down.extent = draw_command_image_sprite_height(command);
        if (across.extent <= 0)
            across.extent = image->source_width > 0
                ? image->source_width : pixel_width;
        if (down.extent <= 0)
            down.extent = image->source_height > 0
                ? image->source_height : pixel_height;
        across.source_extent = pixel_width;
        down.source_extent = pixel_height;
        across.numerator = down.numerator = viewport->scale_numerator > 0
            ? viewport->scale_numerator : 1;
        across.denominator = down.denominator =
            viewport->scale_denominator > 0 ? viewport->scale_denominator : 1;
    } else {
        ImageFitBox fit;
        image_fit_box(command, width, height, pixel_width, pixel_height, &fit);
        across.origin = fit.x;
        across.extent = fit.width;
        across.source = fit.source_x;
        across.source_extent = fit.source_width;
        down.origin = fit.y;
        down.extent = fit.height;
        down.source = fit.source_y;
        down.source_extent = fit.source_height;
    }
    int radii[4] = {0, 0, 0, 0};
    int radius = draw_command_image_clip_radius(command);
    bool rounded_corners = style_border_radius_maximum(radius) > 0;
    if (rounded_corners)
        style_border_radius_resolve_corners(radius, command->width,
                                            command->height, radii);
    int x0, y0, x1, y1;
    raster_command_bounds(target, command, &x0, &y0, &x1, &y1);
    for (int strip = x0; strip < x1;) {
        int count = x1 - strip < STRIP ? x1 - strip : STRIP;
        int column[STRIP];
        for (int i = 0; i < count; i++) {
            int at_x, at_y;
            image_unturned_point(command, width, height,
                                 strip + i - command->x, 0, &at_x, &at_y);
            column[i] = sideways ? turned_image_source(&down, at_y)
                                 : turned_image_source(&across, at_x);
        }
        for (int y = y0; y < y1; y++) {
            int at_x, at_y, left = 0, right = 0;
            size_t index = 0;
            bool rounded = false;
            image_unturned_point(command, width, height, 0, y - command->y,
                                 &at_x, &at_y);
            int row = sideways ? turned_image_source(&across, at_x)
                               : turned_image_source(&down, at_y);
            if (row < 0 || !render_raster_target_span(
                    target, y, strip, strip + count, &left, &right, &index,
                    &rounded)) continue;
            for (int x = left; x < right; x++, index++) {
                int other = column[x - strip];
                if (other < 0) continue;
                const unsigned char *pixel = pixels
                    + ((size_t) (sideways ? other : row)
                           * (size_t) pixel_width
                       + (size_t) (sideways ? row : other)) * 4u;
                uint32_t color = image->is_mask
                    ? command->color : image_pixel_color(image, pixel);
                unsigned alpha = (unsigned) pixel[3]
                    * command->opacity_scale / 256u;
                if (mask_gradient != NULL && mask_gradient->setup != NULL) {
                    uint32_t argb = image_mask_gradient_argb(
                        command, mask_gradient, x, y);
                    color = argb & UINT32_C(0xffffff);
                    alpha = alpha * (argb >> 24) / 255u;
                }
                if (rounded_corners) {
                    unsigned coverage = rounded_rect_coverage_quarters(
                        x, y, command->x, command->y,
                        command->width, command->height, radii);
                    alpha = (alpha * coverage + 2u) / 4u;
                }
                if (alpha != 0) blend_at_index(target, index, color, alpha);
            }
        }
        strip += count;
    }
}

static void rasterize_image_pixels(TileCache *cache, RasterTarget *target,
    const DrawCommand *command, const ImageMaskGradient *mask_gradient)
{
    const ImageResource *image = command->image;
    if (!image_resource_available(image) || image->width <= 0
        || image->height <= 0 || command->width <= 0 || command->height <= 0) {
        return;
    }
    int pixel_width = 0, pixel_height = 0;
    unsigned char *temporary_decoded = NULL;
    bool grayscale = false;
    bool rgb565 = false;
    const unsigned char *pixels = render_image_pixels_for_command(
        cache, image, command, &pixel_width, &pixel_height,
        &temporary_decoded, &grayscale, &rgb565);
    if (pixels == NULL) {
        image_command_done(cache, pixels, temporary_decoded);
        return;
    }
    if (grayscale) {
        /* The compact decoder only publishes exact command-sized, opaque
           grayscale samples. Ancestor clipping, filters and blend modes
           still pass through the ordinary target/span and blend helpers. */
        int x0, y0, x1, y1;
        raster_command_bounds(target, command, &x0, &y0, &x1, &y1);
        unsigned alpha = 255u * command->opacity_scale / 256u;
        for (int y = y0; y < y1; y++) {
            int left = 0, end = 0;
            size_t index = 0;
            bool rounded = false;
            if (!render_raster_target_span(target, y, x0, x1, &left, &end, &index,
                                    &rounded))
                continue;
            const unsigned char *row = pixels
                + (size_t) (y - command->y) * pixel_width;
            for (int x = left; x < end; x++, index++) {
                uint32_t value = row[x - command->x];
                blend_at_index(target, index, value * UINT32_C(0x010101),
                               alpha);
            }
        }
        image_command_done(cache, pixels, temporary_decoded);
        return;
    }
    int image_clip_radius = draw_command_image_clip_radius(command);
    bool image_has_clip_radius =
        style_border_radius_maximum(image_clip_radius) > 0;
    int image_clip_radii[4] = {0, 0, 0, 0};
    if (image_has_clip_radius) {
        style_border_radius_resolve_corners(
            image_clip_radius, command->width, command->height,
            image_clip_radii);
    }
    if (draw_command_image_turned(command)) {
        rasterize_turned_image(cache, target, command, mask_gradient,
                               pixels, pixel_width, pixel_height);
        image_command_done(cache, pixels, temporary_decoded);
        return;
    }
    ImageFitBox fit;
    image_fit_box(command, command->width, command->height,
                  pixel_width, pixel_height, &fit);
    int draw_x = render_saturating_add_int(command->x, fit.x);
    int draw_y = render_saturating_add_int(command->y, fit.y);
    int draw_width = fit.width, draw_height = fit.height;
    int source_x_offset = fit.source_x, source_y_offset = fit.source_y;
    int source_width = fit.source_width, source_height = fit.source_height;
    int x0 = draw_x > target->left ? draw_x : target->left;
    int y0 = draw_y > target->top ? draw_y : target->top;
    int64_t draw_right = (int64_t) draw_x + draw_width;
    int64_t draw_bottom = (int64_t) draw_y + draw_height;
    int x1 = draw_right < target->right ? (int) draw_right : target->right;
    int y1 = draw_bottom < target->bottom ? (int) draw_bottom
                                          : target->bottom;
    if (command->image_fit >= LAYOUT_IMAGE_FIT_SPRITE
        && command->image_fit <= LAYOUT_IMAGE_FIT_SPRITE_TILE_XY) {
        bool tile_x = command->image_fit == LAYOUT_IMAGE_FIT_SPRITE_TILE_X
                      || command->image_fit
                         == LAYOUT_IMAGE_FIT_SPRITE_TILE_XY;
        bool tile_y = command->image_fit == LAYOUT_IMAGE_FIT_SPRITE_TILE_Y
                      || command->image_fit
                         == LAYOUT_IMAGE_FIT_SPRITE_TILE_XY;
        /* Sprite crop: sample at the authored background-size (or at the
           natural size when it was omitted); pixels outside a non-repeating
           sheet stay transparent. */
        int offset_x = draw_command_image_offset_x(command);
        int offset_y = draw_command_image_offset_y(command);
        /* Offsets address the image's natural (CSS) pixel grid; the decoded
           copy may have been budget-downsampled, so map through the source
           dimensions.  Under viewport visual scaling the command box is in
           device pixels while the crop is in CSS pixels, so device deltas
           convert back through the scale first. */
        int natural_width = image->source_width > 0 ? image->source_width
                                                    : pixel_width;
        int natural_height = image->source_height > 0 ? image->source_height
                                                      : pixel_height;
        int rendered_width = draw_command_image_sprite_width(command);
        int rendered_height = draw_command_image_sprite_height(command);
        if (rendered_width <= 0) rendered_width = natural_width;
        if (rendered_height <= 0) rendered_height = natural_height;
        const ViewportContext *sprite_viewport =
            &cache->source_layout->viewport;
        int scale_numerator = sprite_viewport->scale_numerator > 0
                              ? sprite_viewport->scale_numerator : 1;
        int scale_denominator = sprite_viewport->scale_denominator > 0
                                ? sprite_viewport->scale_denominator : 1;
        /* The device-to-natural mapping is floor(k * denominator /
           numerator) over a contiguous k, which is exactly what ScaleStepper
           walks with one add per step; the non-tiled blit below already uses
           it.  Both k origins are non-negative because x0/y0 are clamped to
           draw_x/draw_y.  The tile reduction follows the same walk by
           compare-and-subtract, and the natural-to-decoded mapping collapses
           to the identity whenever the decoded copy was not downsampled,
           which is the ordinary background-image case.  What is left is two
           64-bit divisions per row instead of two per pixel. */
        ScaleStepper natural_y_step = scale_stepper(
            y0 - draw_y, scale_denominator, scale_numerator);
        int tiled_y = 0, previous_natural_y = 0;
        bool tiled_y_valid = false;
        for (int y = y0; y < y1;
             y++, scale_stepper_advance(&natural_y_step)) {
            int natural_y = natural_y_step.value - offset_y;
            if (tile_y && rendered_height > 0) {
                if (!tiled_y_valid) {
                    tiled_y = natural_y % rendered_height;
                    if (tiled_y < 0) tiled_y += rendered_height;
                    tiled_y_valid = true;
                } else {
                    tiled_y = sprite_tile_wrap(
                        tiled_y, natural_y - previous_natural_y,
                        rendered_height);
                }
                previous_natural_y = natural_y;
                natural_y = tiled_y;
            }
            if (natural_y < 0 || natural_y >= rendered_height) continue;
            int source_y = pixel_height == rendered_height
                ? natural_y
                : tilefinch_mul_div_int(
                      natural_y, pixel_height, rendered_height);
            if (source_y >= pixel_height) source_y = pixel_height - 1;
            int span_x0 = 0, span_x1 = 0;
            size_t index = 0;
            bool rounded = false;
            if (!render_raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                    &index, &rounded)) continue;
            int unclipped_x0 = span_x0;
            if (style_border_radius_maximum(image_clip_radius) > 0
                && !rounded_rect_clip_row_span(
                    command->x, command->y,
                    command->width, command->height, image_clip_radius,
                    y, &span_x0, &span_x1)) continue;
            index += (size_t) (span_x0 - unclipped_x0);
            ScaleStepper natural_x_step = scale_stepper(
                span_x0 - draw_x, scale_denominator, scale_numerator);
            int tiled_x = 0, previous_natural_x = 0;
            bool tiled_x_valid = false;
            for (int x = span_x0; x < span_x1;
                 x++, index++, scale_stepper_advance(&natural_x_step)) {
                int natural_x = natural_x_step.value - offset_x;
                if (tile_x && rendered_width > 0) {
                    if (!tiled_x_valid) {
                        tiled_x = natural_x % rendered_width;
                        if (tiled_x < 0) tiled_x += rendered_width;
                        tiled_x_valid = true;
                    } else {
                        tiled_x = sprite_tile_wrap(
                            tiled_x, natural_x - previous_natural_x,
                            rendered_width);
                    }
                    previous_natural_x = natural_x;
                    natural_x = tiled_x;
                }
                if (natural_x < 0 || natural_x >= rendered_width) continue;
                int source_x = pixel_width == rendered_width
                    ? natural_x
                    : tilefinch_mul_div_int(
                          natural_x, pixel_width, rendered_width);
                if (source_x >= pixel_width) source_x = pixel_width - 1;
                const unsigned char *pixel = pixels
                    + ((size_t) source_y * (size_t) pixel_width
                       + (size_t) source_x) * 4u;
                uint32_t color = image->is_mask
                                 ? command->color
                                 : image_pixel_color(image, pixel);
                unsigned alpha = (unsigned) pixel[3]
                    * command->opacity_scale / 256u;
                if (mask_gradient != NULL && mask_gradient->setup != NULL) {
                    uint32_t argb = image_mask_gradient_argb(
                        command, mask_gradient, x, y);
                    color = argb & UINT32_C(0xffffff);
                    alpha = alpha * (argb >> 24) / 255u;
                }
                if (image_has_clip_radius) {
                    unsigned coverage = rounded_rect_coverage_quarters(
                        x, y, command->x, command->y,
                        command->width, command->height, image_clip_radii);
                    alpha = (alpha * coverage + 2u) / 4u;
                }
                if (alpha == 0) continue;
                blend_at_index(target, index, color, alpha);
            }
        }
        image_command_done(cache, pixels, temporary_decoded);
        return;
    }
    ScaleStepper source_y_step = scale_stepper(y0 - draw_y, source_height,
                                                draw_height);
    /* Smooth enlarged ordinary photos, not sprite coordinates, masks or
       author canvas pixels. No extra retained surface or paint allocation. */
    bool linear = !rgb565 && !image->is_background && !image->is_mask && !image->is_canvas
        && (source_width < draw_width || source_height < draw_height)
        && source_width <= INT_MAX / 256 && source_height <= INT_MAX / 256
        && draw_width <= INT_MAX / 2 && draw_height <= INT_MAX / 2;
    ScaleStepper linear_y = {0};
    if (linear) linear_y = image_linear_stepper(y0 - draw_y, source_height, draw_height);
    bool row_spans = !linear && source_width == draw_width && !image->is_mask
        && !image->canvas_premultiplied
        && command->opacity_scale == 256u && mask_gradient == NULL
        && target->color_filter == NULL && !target->forced_dark
        && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL;
#ifdef TILEFINCH_TEST_FAULTS
    row_spans = row_spans && !tilefinch_test_faults()->raster_span_reference;
#endif
    for (int y = y0; y < y1; y++) {
        int source_y = render_saturating_add_int(
            source_y_offset, source_y_step.value);
        if (source_y < 0) source_y = 0;
        if (source_y >= pixel_height) source_y = pixel_height - 1;
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!render_raster_target_span(target, y, x0, x1, &span_x0,
                                &span_x1, &index, &rounded)) {
            scale_stepper_advance(&source_y_step);
            if (linear) scale_stepper_advance(&linear_y);
            continue;
        }
        int unclipped_x0 = span_x0;
        if (style_border_radius_maximum(image_clip_radius) > 0
            && !rounded_rect_clip_row_span(
                command->x, command->y,
                command->width, command->height, image_clip_radius,
                y, &span_x0, &span_x1)) {
            scale_stepper_advance(&source_y_step);
            if (linear) scale_stepper_advance(&linear_y);
            continue;
        }
        index += (size_t) (span_x0 - unclipped_x0);
        ScaleStepper source_x_step = scale_stepper(
            span_x0 - draw_x, source_width, draw_width);
        ScaleStepper linear_x = {0};
        if (linear) linear_x = image_linear_stepper(span_x0 - draw_x, source_width, draw_width);
        int interior_start = span_x0, interior_end = span_x1;
        if (image_has_clip_radius)
            raster_rounded_interior(command, image_clip_radii, y,
                                    &interior_start, &interior_end);
        int64_t source_start = (int64_t) source_x_offset
            + interior_start - draw_x;
        if (!row_spans || rounded || source_start < 0
            || source_start > pixel_width
            || interior_end - interior_start > pixel_width - source_start)
            interior_start = interior_end = span_x1;
        for (int x = span_x0; x < span_x1; x++, index++) {
            if (x == interior_start && interior_end > x) {
                int count = interior_end - x;
                if (rgb565) {
                    const uint16_t *src16 = (const uint16_t *) pixels
                        + (size_t) source_y * (size_t) pixel_width
                        + (size_t) source_start;
                    memcpy(target->pixels + index, src16,
                           (size_t) count * sizeof(uint16_t));
                    if (target->alpha != NULL) {
                        memset(target->alpha + index, 255, (size_t) count);
                    }
                } else {
                    rasterize_image_row(target, index, pixels
                        + ((size_t) source_y * (size_t) pixel_width
                           + (size_t) source_start) * 4u, count);
                }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
                cache->image_span_pixels += (unsigned) count;
#endif
                x += count - 1;
                index += (size_t) count - 1u;
                source_x_step.value += count;
                continue;
            }
            int source_x = render_saturating_add_int(
                source_x_offset, source_x_step.value);
            if (source_x < 0) source_x = 0;
            if (source_x >= pixel_width) source_x = pixel_width - 1;
            uint32_t color = 0;
            unsigned alpha = 0;
            if (rgb565) {
                uint16_t px = ((const uint16_t *) pixels)
                    [(size_t) source_y * (size_t) pixel_width
                     + (size_t) source_x];
                color = ((uint32_t) tilefinch_rgb5_to_u8(
                             tilefinch_rgb565_red_code(px)) << 16)
                      | ((uint32_t) tilefinch_rgb6_to_u8(
                             tilefinch_rgb565_green_code(px)) << 8)
                      | (uint32_t) tilefinch_rgb5_to_u8(
                             tilefinch_rgb565_blue_code(px));
                alpha = 255u * command->opacity_scale / 256u;
            } else {
                const unsigned char *pixel = pixels
                    + ((size_t) source_y * (size_t) pixel_width
                       + (size_t) source_x) * 4u;
                unsigned char interpolated[4];
                if (linear) {
                    render_image_linear_pixel(pixels, pixel_width, pixel_height,
                        raster_extent_to_int((int64_t) linear_x.value
                            + (int64_t) source_x_offset * 256),
                        raster_extent_to_int((int64_t) linear_y.value
                            + (int64_t) source_y_offset * 256), interpolated);
                    pixel = interpolated;
                    scale_stepper_advance(&linear_x);
                }
                color = image->is_mask
                        ? command->color
                        : image_pixel_color(image, pixel);
                alpha = (unsigned) pixel[3] * command->opacity_scale
                        / 256u;
            }
            if (mask_gradient != NULL && mask_gradient->setup != NULL) {
                uint32_t argb = image_mask_gradient_argb(
                    command, mask_gradient, x, y);
                color = argb & UINT32_C(0xffffff);
                alpha = alpha * (argb >> 24) / 255u;
            }
            if (image_has_clip_radius) {
                unsigned coverage = rounded_rect_coverage_quarters(
                    x, y, command->x, command->y,
                    command->width, command->height, image_clip_radii);
                alpha = (alpha * coverage + 2u) / 4u;
            }
            if (alpha != 0) blend_at_index(target, index, color, alpha);
            scale_stepper_advance(&source_x_step);
        }
        scale_stepper_advance(&source_y_step);
        if (linear) scale_stepper_advance(&linear_y);
    }
    image_command_done(cache, pixels, temporary_decoded);
}

/* Keep the allocation-refusal LUT fallback off ordinary image stacks. */
static __attribute__((noinline)) void rasterize_gradient_mask_image(
    TileCache *cache, RasterTarget *target, const DrawCommand *command)
{
    ImageMaskGradient gradient = {0};
    RenderGradientCacheEntry fallback;
    image_mask_gradient_prepare(cache, command, &gradient, &fallback);
    rasterize_image_pixels(cache, target, command, &gradient);
}

/* Inverse-map only the visible tile, sampling the canvas directly. Local
   offsets are Q10 and the rotation basis Q14, so u/v are Q24. */
static void rasterize_rotated_image(TileCache *cache, RasterTarget *target,
                                    const DrawCommand *cmd)
{
    const ImageResource *image = cmd->image;
    int w = draw_command_rotated_width(cmd), h = draw_command_rotated_height(cmd);
    if (!image_resource_available(image) || image->width <= 0
        || image->height <= 0 || !w || !h) return;
    const unsigned char *pixels = image->pixels;
    unsigned char *temporary = NULL;
    int pixel_width = image->width, pixel_height = image->height;
    if (!image->is_canvas) {
        /* The upright picture, at the size it is painted before turning; a
           half turn asks for plain RGBA rather than a compact form. */
        DrawCommand upright = *cmd;
        upright.width = w;
        upright.height = h;
        upright.image_fit = LAYOUT_IMAGE_FIT_STRETCH;
        upright.radius = upright.scale = upright.font_size = 0;
        upright.text_length = 0;
        draw_command_set_rotation_quadrants(&upright, 2u);
        bool grayscale = false, rgb565 = false;
        pixels = render_image_pixels_for_command(cache, image, &upright,
            &pixel_width, &pixel_height, &temporary, &grayscale, &rgb565);
        if (grayscale || rgb565) pixels = NULL;
    }
    if (pixels == NULL || pixel_width <= 0 || pixel_height <= 0) {
        image_command_done(cache, pixels, temporary);
        return;
    }
    int c = draw_command_rotated_cosine(cmd), s = draw_command_rotated_sine(cmd);
    unsigned q = draw_command_rotation_quadrants(cmd);
    int64_t sx = ((int64_t) pixel_width << 16) / w;
    int64_t sy = ((int64_t) pixel_height << 16) / h;
    int left, top, right, bottom;
    raster_command_bounds(target, cmd, &left, &top, &right, &bottom);
    for (int y = top; y < bottom; y++) {
        for (int x = left; x < right; x++) {
            int64_t dx = ((int64_t) x - cmd->x) * 1024 + 512;
            int64_t dy = ((int64_t) y - cmd->y) * 1024 + 512;
            int64_t rx = (q & 1u ? dy : dx), ry = (q & 1u ? dx : dy);
            if (q >= 2) rx = (int64_t) (q == 2 ? cmd->width : cmd->height) * 1024 - rx;
            if (q == 1 || q == 2)
                ry = (int64_t) (q == 1 ? cmd->width : cmd->height) * 1024 - ry;
            if (draw_command_image_mirrored(cmd))
                rx = (int64_t) (q & 1u ? cmd->height : cmd->width) * 1024 - rx;
            rx -= cmd->radius;
            ry -= cmd->scale;
            int64_t u = rx * c + ry * s, v = ry * c - rx * s;
            if (u < 0 || v < 0 || u >> 24 >= w || v >> 24 >= h) continue;
            unsigned char pixel[4];
            render_image_linear_pixel(pixels, pixel_width, pixel_height,
                (int) (((u >> 8) * sx) >> 24) - 128,
                (int) (((v >> 8) * sy) >> 24) - 128, pixel);
            size_t index;
            if (pixel[3] && raster_target_index(target, x, y, &index))
                blend_at_index(target, index, image->is_mask ? cmd->color
                                   : image_pixel_color(image, pixel),
                               pixel[3] * cmd->opacity_scale / 256u);
        }
    }
    image_command_done(cache, pixels, temporary);
}

static void rasterize_image(TileCache *cache, RasterTarget *target,
                            const DrawCommand *command)
{
    if (command->image_fit == LAYOUT_IMAGE_FIT_ROTATED)
        rasterize_rotated_image(cache, target, command);
    else if (draw_command_mask_gradient(command, NULL))
        rasterize_gradient_mask_image(cache, target, command);
    else rasterize_image_pixels(cache, target, command, NULL);
}

/* Interpolate two 0xAARRGGBB stops in sRGB, with colour weighted by alpha
   (CSS Images 3.4.2): a stop contributes no colour where it is transparent,
   so a fade to `transparent` keeps its other stop's colour. The rest of this
   rasterizer blends in sRGB as well; introducing a second colour-space
   convention here while gamma-correct text blending is still deferred would
   make the two disagree. */
static uint32_t gradient_mix(uint32_t low, uint32_t high, unsigned fraction)
{
    unsigned low_alpha = low >> 24, high_alpha = high >> 24;
    if (low_alpha != high_alpha) {
        unsigned low_weight = low_alpha * (255u - fraction);
        unsigned high_weight = high_alpha * fraction;
        unsigned weight = low_weight + high_weight;
        if (weight == 0) return fraction == 0 ? low : high;
        uint32_t mixed = (uint32_t) ((weight + 127u) / 255u) << 24;
        for (unsigned shift = 0; shift <= 16; shift += 8) {
            unsigned value = (((low >> shift) & 0xffu) * low_weight
                + ((high >> shift) & 0xffu) * high_weight + weight / 2u)
                / weight;
            mixed |= value << shift;
        }
        return mixed;
    }
    uint32_t mixed = 0;
    for (unsigned shift = 0; shift <= 24; shift += 8) {
        unsigned a = (low >> shift) & 0xffu;
        unsigned b = (high >> shift) & 0xffu;
        unsigned value = a + ((int) (b - a) * (int) fraction + 127) / 255;
        mixed |= (value & 0xffu) << shift;
    }
    return mixed;
}

/* Axial `linear-gradient()` fill.  The ramp is expanded once per command
   into a 256-entry lookup table, then each span walks the gradient line in
   16.16 fixed point: one add per pixel, no per-pixel stop search, and every
   loop bounded by the already-clipped tile rectangle. */
static void gradient_build_lut(const StyleGradient *ramp, uint32_t lut[256])
{
    unsigned count = ramp->stop_count;
    if (count > STYLE_GRADIENT_STOP_LIMIT) count = STYLE_GRADIENT_STOP_LIMIT;
    for (unsigned i = 0; i < 256u; i++) {
        unsigned high = 0;
        while (high < count && ramp->stop_position[high] < (int) i) high++;
        if (high == 0) {
            lut[i] = ramp->stop_argb[0];
        } else if (high >= count) {
            lut[i] = ramp->stop_argb[count - 1];
        } else {
            unsigned low_position = ramp->stop_position[high - 1];
            unsigned high_position = ramp->stop_position[high];
            unsigned span = high_position - low_position;
            unsigned fraction = span == 0 ? 0u
                : (i - low_position) * 255u / span;
            lut[i] = gradient_mix(ramp->stop_argb[high - 1],
                                  ramp->stop_argb[high], fraction);
        }
    }
}

static bool gradient_lut_has_long_runs(const uint32_t *lut)
{
    unsigned equal = 0;
    for (unsigned i = 1; i < 256; i++) equal += lut[i] == lut[i - 1];
    return equal >= 192u;
}

static float gradient_used_length(StyleGradientLength length, float reference)
{
    return (float) length.percent_q6 * reference / 6400.0f
        + (float) length.pixels_q2 / 4.0f;
}

/* The center and radii of a radial ramp over `box`. */
static void gradient_radial_shape(const RenderGradientBox *box,
                                  const StyleGradient *ramp,
                                  float center[2], float radius[2])
{
    bool circle = (ramp->angle & STYLE_GRADIENT_RADIAL_CIRCLE) != 0;
    const float size[2] = {(float) box->width, (float) box->height};
    float near[2], far[2];
    for (unsigned axis = 0; axis < 2u; axis++) {
        center[axis] = gradient_used_length(ramp->center[axis], size[axis]);
        float low = fabsf(center[axis]);
        float high = fabsf(size[axis] - center[axis]);
        near[axis] = low < high ? low : high;
        far[axis] = low < high ? high : low;
        radius[axis] = gradient_used_length(ramp->radius[axis], size[axis]);
    }
    if ((ramp->flags & STYLE_GRADIENT_RADII) == 0) {
        unsigned extent = ramp->flags & STYLE_GRADIENT_EXTENT_MASK;
        const float *side = extent == STYLE_GRADIENT_CLOSEST_SIDE
            || extent == STYLE_GRADIENT_CLOSEST_CORNER ? near : far;
        bool corner = extent == STYLE_GRADIENT_CLOSEST_CORNER
            || extent == STYLE_GRADIENT_FARTHEST_CORNER;
        if (circle && corner) {
            radius[0] = sqrtf(side[0] * side[0] + side[1] * side[1]);
        } else if (circle) {
            bool first = (side[0] < side[1]) == (side == near);
            radius[0] = side[first ? 0 : 1];
        } else {
            /* An ellipse through a corner keeps the ratio of its sides. */
            float grow = corner ? 1.41421356f : 1.0f;
            radius[0] = side[0] * grow;
            radius[1] = side[1] * grow;
        }
        if (circle) radius[1] = radius[0];
    }
    for (unsigned axis = 0; axis < 2u; axis++)
        if (!(radius[axis] >= 0.01f)) radius[axis] = 0.01f;
}

/* The table of a ramp that repeats or places stops by pixels. It covers only
   the part of the line between the first and the last stop, so that a line
   one pixel wide keeps its place in it. */
static void gradient_build_scaled_lut(const StyleGradient *ramp, float line,
                                      uint32_t lut[256], float *start,
                                      float *span)
{
    float at[STYLE_GRADIENT_STOP_LIMIT] = {0.0f};
    unsigned count = ramp->stop_count;
    if (count > STYLE_GRADIENT_STOP_LIMIT) count = STYLE_GRADIENT_STOP_LIMIT;
    float latest = 0.0f;
    for (unsigned i = 0; i < count; i++) {
        if ((ramp->stop_auto >> i & 1u) != 0) continue;
        at[i] = (float) ramp->stop_position[i] / 255.0f
            + (float) ramp->stop_pixels[i] / 4.0f / line;
        if (i != 0 && at[i] < latest) at[i] = latest;
        latest = at[i];
    }
    for (unsigned i = 1; i + 1u < count; i++) {
        if ((ramp->stop_auto >> i & 1u) == 0) continue;
        unsigned next = i + 1u;
        while (next + 1u < count && (ramp->stop_auto >> next & 1u) != 0) next++;
        at[i] = at[i - 1u]
            + (at[next] - at[i - 1u]) / (float) (next - i + 1u);
    }
    bool repeating = (ramp->angle & STYLE_GRADIENT_REPEATING) != 0;
    *start = at[0];
    *span = at[count - 1u] - at[0];
    uint32_t last = ramp->stop_argb[count - 1u];
    if (repeating && *span * line < 0.01f) {
        for (unsigned i = 0; i < 256u; i++) lut[i] = last;
        *start = 0.0f;
        *span = 1.0f;
        return;
    }
    if (!repeating && *span * line < 1.0f) {
        *start = at[count - 1u] - 1.0f / line;
        *span = 1.0f / line;
    }
    unsigned high = 0;
    for (unsigned i = 0; i < 256u; i++) {
        float sample = *start + *span * ((float) i + 0.5f) / 256.0f;
        while (high < count && at[high] <= sample) high++;
        if (high == 0) lut[i] = ramp->stop_argb[0];
        else if (high == count) lut[i] = last;
        else lut[i] = gradient_mix(ramp->stop_argb[high - 1u],
            ramp->stop_argb[high], (unsigned) ((sample - at[high - 1u])
                / (at[high] - at[high - 1u]) * 255.0f));
    }
    if (!repeating) {
        /* The ends of the table also color what lies beyond them. */
        lut[0] = ramp->stop_argb[0];
        lut[255] = last;
    }
}

static void gradient_build_setup(RenderGradientCacheEntry *entry,
                                 const RenderGradientBox *box,
                                 const StyleGradient *ramp)
{
    bool radial = (ramp->angle & STYLE_GRADIENT_RADIAL) != 0;
    float center[2] = {0.0f, 0.0f}, radius[2] = {1.0f, 1.0f};
    float direction_x = 0.0f, direction_y = 0.0f, line;
    if (radial) {
        gradient_radial_shape(box, ramp, center, radius);
        line = radius[0];
    } else {
        float radians = (float) (ramp->angle & STYLE_GRADIENT_ANGLE_MASK)
                        * 0.017453292f;
        direction_x = sinf(radians);
        direction_y = -cosf(radians);
        line = fabsf((float) box->width * direction_x)
               + fabsf((float) box->height * direction_y);
        if (line < 1.0f) line = 1.0f;
    }
    float start = 0.0f, span = 1.0f;
    if ((ramp->flags & STYLE_GRADIENT_PIXEL_STOPS) != 0
        || (ramp->angle & STYLE_GRADIENT_REPEATING) != 0)
        gradient_build_scaled_lut(ramp, line, entry->lut, &start, &span);
    else {
        gradient_build_lut(ramp, entry->lut);
        /* The table's end also colors what lies beyond the line. */
        unsigned last = ramp->stop_count - 1u;
        if (ramp->stop_position[last] <= 255)
            entry->lut[255] = ramp->stop_argb[last];
    }
    entry->long_color_runs = gradient_lut_has_long_runs(entry->lut);
    float scale = 65536.0f / span;
    entry->center_x = (float) box->x + center[0];
    entry->center_y = (float) box->y + center[1];
    entry->scale_x = scale / radius[0];
    entry->scale_y = scale / radius[1];
    entry->inner = start * scale;
    float center_x = (float) box->x + (float) box->width / 2.0f;
    float center_y = (float) box->y + (float) box->height / 2.0f;
    entry->step_x = (int32_t) (direction_x / line * scale);
    entry->step_y = (int32_t) (direction_y / line * scale);
    entry->origin = (int64_t) ((-center_x * direction_x
                                - center_y * direction_y)
                               / line * scale)
        + (int64_t) ((0.5f - start) * scale);
}

static unsigned gradient_lut_index(const StyleGradient *ramp,
                                   int64_t position)
{
    if ((ramp->angle & STYLE_GRADIENT_REPEATING) != 0)
        return (unsigned) (position >> 8) & 255u;
    return position <= 0 ? 0u : position >= 65535 ? 255u
                              : (unsigned) (position >> 8);
}

static int64_t gradient_radial_position(
    const RenderGradientCacheEntry *setup, int x, int y)
{
    float dx = ((float) x + 0.5f - setup->center_x) * setup->scale_x;
    float dy = ((float) y + 0.5f - setup->center_y) * setup->scale_y;
    float position = sqrtf(dx * dx + dy * dy) - setup->inner;
    return position < 1e9f ? (int64_t) position : 1000000000;
}

static const RenderGradientCacheEntry *gradient_cached_setup(
    TileCache *cache, RenderGradientBox box, size_t slot,
    const StyleGradient *ramp, RenderGradientCacheEntry *fallback)
{
    /* Scroll and positioned paint pass a translated stack copy of the
       command. Its address identifies neither the command nor its origin.
       Mask callers already pass their unrotated local box. */
    if (cache->gradient_cache == NULL) {
        cache->gradient_cache = budget_calloc(
            cache->budget, 1, sizeof(*cache->gradient_cache));
    }
    if (cache->gradient_cache == NULL) {
        memset(fallback, 0, sizeof(*fallback));
        gradient_build_setup(fallback, &box, ramp);
        cache->gradient_lut_builds++;
        return fallback;
    }
    RenderGradientCacheEntry *victim = NULL;
    for (size_t i = 0; i < RENDER_GRADIENT_CACHE_ENTRIES; i++) {
        RenderGradientCacheEntry *entry = &cache->gradient_cache->entries[i];
        if (entry->valid && entry->slot == slot
            && memcmp(&entry->box, &box, sizeof(box)) == 0) {
            entry->last_used = ++cache->gradient_cache->clock;
            cache->gradient_lut_hits++;
            return entry;
        }
        if (!entry->valid
            || victim == NULL || entry->last_used < victim->last_used) {
            victim = entry;
        }
    }
    gradient_build_setup(victim, &box, ramp);
    victim->slot = slot;
    victim->box = box;
    victim->valid = true;
    victim->last_used = ++cache->gradient_cache->clock;
    cache->gradient_lut_builds++;
    return victim;
}

/* Fully covered, opaque linear runs retain the same four world-coordinate
   dither phases. Resolve filter/dark-mode color once per phase and run, not
   once per pixel. Short runs and translucent stops retain the exact blend.
   No pixel surface, palette cache or wider color quantization is introduced. */
__attribute__((noinline))
static void rasterize_gradient_span(TileCache *cache, RasterTarget *target,
    const DrawCommand *command, const StyleGradient *ramp,
    const RenderGradientCacheEntry *setup, int x, int end, int y,
    size_t index, int64_t position)
{
    (void) cache; /* Counters are omitted from ordinary PSP builds. */
    bool raw_color = target->color_filter == NULL
        && !target->forced_dark;
    while (x < end) {
        uint32_t argb = setup->lut[gradient_lut_index(ramp, position)];
        int run_end = x + 1;
        int64_t next_position = position + setup->step_x;
        while (run_end < end
               && setup->lut[gradient_lut_index(ramp, next_position)] == argb) {
            run_end++;
            next_position += setup->step_x;
        }
        unsigned alpha = argb >> 24;
        uint32_t color = (command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) != 0
            ? target->resolved_color_value : argb & 0x00ffffffu;
        if (alpha == 255u && raw_color && run_end - x < 4) {
            /* Short exact-color runs dominate ramps with narrow transitions.
               The span is fully covered and normally blended: no destination
               read or general color/alpha resolution is needed here. */
            for (int at = x; at < run_end; at++, index++) {
                uint32_t source = rgb565_dither_source_inline(color, at, y);
                target->pixels[index] = tilefinch_rgb565_pack_u8(
                    (source >> 16) & 255u, (source >> 8) & 255u, source & 255u);
                if (target->alpha != NULL) target->alpha[index] = 255u;
            }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            cache->gradient_direct_pixels += (unsigned) (run_end - x);
#endif
        } else if (alpha == 255u && run_end - x >= 4) {
            uint16_t colors[4];
            for (int lane = 0; lane < 4; lane++) {
                if (raw_color) {
                    uint32_t source = rgb565_dither_source_inline(color, lane, y);
                    colors[lane] = tilefinch_rgb565_pack_u8(
                        (source >> 16) & 255u, (source >> 8) & 255u, source & 255u);
                } else {
                    colors[lane] = rgb565(raster_target_color(target,
                        rgb565_dither_source(color, lane, y)));
                }
            }
            for (int at = x; at < run_end; at++, index++) {
                target->pixels[index] = colors[(unsigned) at & 3u];
                if (target->alpha != NULL) target->alpha[index] = 255u;
            }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            cache->gradient_span_pixels += (unsigned) (run_end - x);
            if (raw_color)
                cache->gradient_direct_pixels += (unsigned) (run_end - x);
#endif
        } else {
            for (int at = x; at < run_end; at++, index++)
                if (alpha != 0)
                    blend_at_index(target, index,
                        rgb565_dither_source(color, at, y), alpha);
        }
        x = run_end;
        position = next_position;
    }
}

/* The table position of a point of the command in the box it falls into. */
static int64_t gradient_tile_position(
    const RenderGradientCacheEntry *setup, const LayoutGradientTile *tile,
    bool radial, int x, int y)
{
    x = (x - tile->x) % tile->width;
    y = (y - tile->y) % tile->height;
    if (x < 0) x += tile->width;
    if (y < 0) y += tile->height;
    return radial ? gradient_radial_position(setup, x, y)
        : setup->origin + (int64_t) setup->step_x * x
          + (int64_t) setup->step_y * y;
}

static TILEFINCH_OUT_OF_LINE void rasterize_gradient_fill(TileCache *cache,
                                    RasterTarget *target,
                                    const DrawCommand *command,
                                    const StyleGradient *ramp,
                                    size_t gradient_slot,
                                    int x0, int y0, int x1, int y1,
                                    int radius, unsigned alpha)
{
    RenderGradientCacheEntry fallback;
    LayoutGradientTile tile = cache->layout->gradient_tiles[gradient_slot];
    bool tiled = tile.width > 0 && tile.height > 0;
    const RenderGradientCacheEntry *setup = gradient_cached_setup(cache,
        tiled ? (RenderGradientBox) {0, 0, tile.width, tile.height}
              : (RenderGradientBox) {command->x, command->y,
                                     command->width, command->height},
        gradient_slot, ramp, &fallback);
    const uint32_t *lut = setup->lut;
    int corner_radii[4];
    style_border_radius_resolve_corners(
        radius, command->width, command->height, corner_radii);
    bool has_radius = style_border_radius_maximum(radius) > 0;
    /* CSS angles: 0deg points to the top of the box and increases
       clockwise, so the direction in screen space (y down) is
       (sin A, -cos A).  The gradient line length is the CSS projection of
       the box onto that direction. */
    /* Single precision throughout: the PSP FPU is single precision, and
       these are per-command, not per-pixel. */
    int32_t step_x = setup->step_x;
    int32_t step_y = setup->step_y;
    int64_t origin = setup->origin;
    bool radial = (ramp->angle & STYLE_GRADIENT_RADIAL) != 0;
    bool spans = !radial && !tiled && setup->long_color_runs && alpha == 255u
        && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL;
#ifdef TILEFINCH_TEST_FAULTS
    spans = spans && !tilefinch_test_faults()->raster_span_reference;
#endif
    for (int y = y0; y < y1; y++) {
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!render_raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                &index, &rounded)) continue;
        int64_t position = origin + (int64_t) step_y * y
                           + (int64_t) step_x * span_x0;
        int interior_start = span_x0, interior_end = span_x1;
        if (has_radius)
            raster_rounded_interior(command, corner_radii, y,
                                    &interior_start, &interior_end);
        if (!spans || rounded) interior_start = interior_end = span_x1;
        /*
         * Square-cornered gradients keep the pre-antialiasing inner loop.
         * Coverage there is 4/4 for every pixel, and (blended * 4 + 2) / 4
         * is blended, so folding the rounded case in would spend a branch
         * and a multiply-divide per pixel to recompute a constant -- on a
         * 333 MHz Allegrex, across every gradient span in the frame. The
         * two bodies are otherwise the same code and must stay so: the
         * output is bit-identical either way.
         */
        if (!has_radius) {
            for (int x = span_x0; x < span_x1; x++, index++,
                                               position += step_x) {
                if (x == interior_start && interior_end > x) {
                    int count = interior_end - x;
                    rasterize_gradient_span(cache, target, command, ramp,
                        setup, x, interior_end, y, index, position);
                    x += count - 1;
                    index += (size_t) count - 1u;
                    position += (int64_t) step_x * (count - 1);
                    continue;
                }
                if (rounded
                    && !point_in_rounded_clips(target, x, y)) continue;
                int64_t sample = tiled
                    ? gradient_tile_position(setup, &tile, radial,
                                             x - command->x, y - command->y)
                    : radial ? gradient_radial_position(setup, x, y) : position;
                uint32_t argb = lut[gradient_lut_index(ramp, sample)];
                unsigned stop_alpha = (argb >> 24) & 0xffu;
                unsigned blended = alpha * stop_alpha / 255u;
                if (blended == 0) continue;
                uint32_t color =
                    (command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) != 0
                    ? target->resolved_color_value
                    : argb & 0x00ffffffu;
                blend_at_index(target, index,
                               rgb565_dither_source(color, x, y), blended);
            }
            continue;
        }
        for (int x = span_x0; x < span_x1; x++, index++,
                                           position += step_x) {
            if (x == interior_start && interior_end > x) {
                int count = interior_end - x;
                rasterize_gradient_span(cache, target, command, ramp,
                    setup, x, interior_end, y, index, position);
                x += count - 1;
                index += (size_t) count - 1u;
                position += (int64_t) step_x * (count - 1);
                continue;
            }
            unsigned coverage = rounded_rect_coverage_quarters(
                x, y, command->x, command->y,
                command->width, command->height, corner_radii);
            if (coverage == 0) continue;
            if (rounded
                && !point_in_rounded_clips(target, x, y)) continue;
            int64_t sample = tiled
                ? gradient_tile_position(setup, &tile, radial,
                                         x - command->x, y - command->y)
                : radial ? gradient_radial_position(setup, x, y) : position;
            uint32_t argb = lut[gradient_lut_index(ramp, sample)];
            unsigned stop_alpha = (argb >> 24) & 0xffu;
            unsigned blended = alpha * stop_alpha / 255u;
            blended = (blended * coverage + 2u) / 4u;
            if (blended == 0) continue;
            uint32_t color =
                (command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) != 0
                ? target->resolved_color_value
                : argb & 0x00ffffffu;
            blend_at_index(target, index,
                           rgb565_dither_source(color, x, y), blended);
        }
    }
}

static void image_mask_gradient_prepare(TileCache *cache,
    const DrawCommand *command, ImageMaskGradient *paint,
    RenderGradientCacheEntry *fallback)
{
    size_t slot;
    if (!draw_command_mask_gradient(command, &slot)
        || slot >= cache->layout->gradient_count) return;
    paint->ramp = &cache->layout->gradients[slot];
    paint->local = *command;
    paint->local.x = paint->local.y = 0;
    if ((draw_command_rotation_quadrants(command) & 1u) != 0) {
        paint->local.width = command->height;
        paint->local.height = command->width;
    }
    paint->setup = gradient_cached_setup(cache,
        (RenderGradientBox) {0, 0, paint->local.width, paint->local.height},
        slot,
                                         paint->ramp, fallback);
}

static uint32_t image_mask_gradient_argb(const DrawCommand *command,
    const ImageMaskGradient *paint, int x, int y)
{
    int local_x = x - command->x, local_y = y - command->y;
    int at_x, at_y;
    image_unturned_point(command, paint->local.width, paint->local.height,
                         local_x, local_y, &at_x, &at_y);
    int64_t position = (paint->ramp->angle & STYLE_GRADIENT_RADIAL) != 0
        ? gradient_radial_position(paint->setup, at_x, at_y)
        : paint->setup->origin + (int64_t) paint->setup->step_x * at_x
          + (int64_t) paint->setup->step_y * at_y;
    return paint->setup->lut[gradient_lut_index(paint->ramp, position)];
}

static unsigned integer_sqrt(uint32_t value)
{
    return tilefinch_isqrt_u32(value);
}

/* Bound on command->scale wherever it sizes raster geometry: border
   thickness and box-shadow blur. Style output never comes close -- border
   widths are device pixels and blur is capped at
   STYLE_BOX_SHADOW_BLUR_LIMIT -- but scale is a retained-layout field a
   hostile or corrupted command array can set to INT_MAX, and the stroke and
   shadow arms below derive dash periods and box deflations from it. 2^20
   keeps the largest derived term, the six-thickness dash period plus a tile
   coordinate, far inside int. */
#define RASTER_COMMAND_SCALE_LIMIT (1 << 20)

/* Saturating narrowing for command-box sums that are only ever compared
   against tile-bounded pixel coordinates. Saturation preserves the order of
   the true value against anything an int can hold, so every such comparison
   answers the same as the unbounded sum would. */
static int raster_extent_to_int(int64_t value)
{
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int) value;
}

/* Exact signed distance from a pixel CENTRE to a rounded rectangle, in
   half-pixel units, negative inside.  Half-pixel units keep the pixel centre
   (x + 0.5) on the integer grid, so the whole field is integer arithmetic --
   there is no float unit on the PSP.  The square root only runs in the four
   corner quadrants, where both axes are outside their straight edge. */
static int rounded_rect_distance_half(int x, int y, int rect_x, int rect_y,
                                      int width, int height, int radius)
{
    if (radius < 0) radius = 0;
    int maximum = width < height ? width / 2 : height / 2;
    if (radius > maximum) radius = maximum;
    /* The pixel-to-origin offsets are the one place a hostile shadow box
       still meets a tile coordinate in int: rect_x is command->x plus the
       blur, so the subtraction has to widen before it happens, not after. */
    int64_t cx = 2 * ((int64_t) x - rect_x) + 1 - width;
    int64_t cy = 2 * ((int64_t) y - rect_y) + 1 - height;
    if (cx < 0) cx = -cx;
    if (cy < 0) cy = -cy;
    cx -= width - 2 * radius;
    cy -= height - 2 * radius;
    int64_t qx = cx > 0 ? cx : 0;
    int64_t qy = cy > 0 ? cy : 0;
    int64_t outside;
    if (qx == 0) outside = qy;
    else if (qy == 0) outside = qx;
    else {
        /* Past 2^16 half-pixels either square alone saturates the sum, so
           clamping first answers identically and keeps the widened offsets
           from overflowing the 64-bit products. */
        if (qx > 65536) qx = 65536;
        if (qy > 65536) qy = 65536;
        uint64_t sum = (uint64_t) (qx * qx) + (uint64_t) (qy * qy);
        if (sum > UINT32_MAX) sum = UINT32_MAX;
        outside = integer_sqrt((uint32_t) sum);
    }
    int64_t inside = cx > cy ? cx : cy;
    if (inside > 0) inside = 0;
    int64_t distance = outside + inside - 2 * radius;
    if (distance > INT32_MAX) return INT32_MAX;
    if (distance < INT32_MIN) return INT32_MIN;
    return (int) distance;
}

/* `box-shadow` layer.  A true Gaussian blur is far too costly on MIPS and a
   multi-pass box blur would need a scratch buffer this renderer refuses to
   allocate, so the falloff is analytic: coverage is a smoothstep over the
   signed distance field above, ramping across the blur diameter centred on
   the shadow edge.  That matches the CSS definition of the blur radius
   closely enough at PSP resolution, costs no memory, and composes with
   border-radius for free because the distance field already is the rounded
   rect. */
/* Kept out of render_rasterize_command: shadows are one command kind among five,
   and inlining this body -- the distance field and its smoothstep -- charges
   every fill, stroke and glyph dispatch the I-cache footprint of the
   rarest arm. The hot-symbol ratchet measures that dispatch. */
/* Shadow coverage of one pixel, already scaled by alpha (0 = nothing). */
static unsigned shadow_pixel_alpha(int x, int y, int shadow_x, int shadow_y,
                                   int shadow_width, int shadow_height,
                                   int radius, int blur, unsigned alpha)
{
    int distance = rounded_rect_distance_half(
        x, y, shadow_x, shadow_y, shadow_width, shadow_height, radius);
    unsigned coverage;
    if (blur == 0) {
        if (distance >= 0) return 0;
        coverage = 256u;
    } else {
        /* CSS defines the blur radius as a Gaussian of standard
           deviation blur/2, whose visible transition spans roughly
           one blur radius either side of the shadow edge.  In
           half-pixel units that is [-2*blur, +2*blur], which is also
           exactly how far the command box was inflated. */
        int reach = 2 * blur;
        if (distance >= reach) return 0;
        if (distance <= -reach) coverage = 256u;
        else {
            int t = (reach - distance) * 256 / (2 * reach);
            if (t < 0) t = 0;
            if (t > 256) t = 256;
            coverage = (unsigned) (t * t * (768 - 2 * t)) / 65536u;
            if (coverage > 256u) coverage = 256u;
        }
    }
    unsigned blended = alpha * coverage / 256u;
    return blended > 255u ? 255u : blended;
}

enum { SHADOW_EDGE_TABLE = 128 };

__attribute__((noinline))
static void rasterize_shadow(RasterTarget *target, const DrawCommand *command,
                             int x0, int y0, int x1, int y1, unsigned alpha)
{
    int blur = command->scale;
    if (blur < 0) blur = 0;
    if (blur > RASTER_COMMAND_SCALE_LIMIT) blur = RASTER_COMMAND_SCALE_LIMIT;
    /* The deflation sums are unbounded retained coordinates, the same shape
       as the span clamp in render_rasterize_command: take them in int64_t. The
       origins can only grow, so they saturate; the sizes can only shrink,
       so a positive result always fits int. */
    int64_t shadow_width64 = (int64_t) command->width - 2 * blur;
    int64_t shadow_height64 = (int64_t) command->height - 2 * blur;
    if (shadow_width64 <= 0 || shadow_height64 <= 0) return;
    int shadow_x = raster_extent_to_int((int64_t) command->x + blur);
    int shadow_y = raster_extent_to_int((int64_t) command->y + blur);
    int shadow_width = (int) shadow_width64;
    int shadow_height = (int) shadow_height64;
    int radius = command->radius;
    /* Separable structure of the distance field. With cx = |2(x -
       shadow_x) + 1 - width| - (width - 2r) (half pixels, likewise cy) and
       T = min(0, 2r - 2*blur), a pixel with cx <= T and cy <= T is fully
       covered (distance <= T - 2r <= -2*blur). Within the rows where
       cy <= T the distance is a function of cx alone, and within the
       columns where cx <= T one of cy alone. So the core is a constant,
       the left and right edges repeat one row of coverage, the top and
       bottom edges one value per row, and only the corners need the
       distance per pixel. Each pixel gets the same blend a per-pixel
       distance evaluation would give it. */
    bool core = blur > 0;
#ifdef TILEFINCH_TEST_FAULTS
    core = core && !tilefinch_test_faults()->shadow_reference_raster;
#endif
    int core_x0 = 0, core_x1 = 0, core_y0 = 0, core_y1 = 0;
    if (core) {
        int64_t r = radius < 0 ? 0 : radius;
        int64_t limit = shadow_width < shadow_height
            ? shadow_width / 2 : shadow_height / 2;
        if (r > limit) r = limit;
        int64_t t = 2 * r - 2 * (int64_t) blur;
        if (t > 0) t = 0;
        /* |2d + 1 - size| <= K, K = T + size - 2r, for d = x - shadow_x:
           d in [ceil((size - 1 - K) / 2), floor((size - 1 + K) / 2)].
           size - 1 - K = 2r - 1 - T >= -1, so (n + 1) / 2 is the ceiling. */
        int64_t kx = t + shadow_width - 2 * r;
        int64_t ky = t + shadow_height - 2 * r;
        int64_t bx = shadow_width - 1 + kx, by = shadow_height - 1 + ky;
        core = kx >= 0 && ky >= 0 && bx >= 0 && by >= 0;
        if (core) {
            core_x0 = raster_extent_to_int(
                shadow_x + (shadow_width - kx) / 2);
            core_x1 = raster_extent_to_int(shadow_x + bx / 2 + 1);
            core_y0 = raster_extent_to_int(
                shadow_y + (shadow_height - ky) / 2);
            core_y1 = raster_extent_to_int(shadow_y + by / 2 + 1);
            core = core_x0 < core_x1 && core_y0 < core_y1;
        }
    }
    /* Left and right edge coverage, filled on first use (any core row). */
    uint8_t edges[2][SHADOW_EDGE_TABLE];
    bool edges_ready = false;
    bool edges_fit = core
        && (int64_t) core_x0 - command->x <= SHADOW_EDGE_TABLE
        && (int64_t) command->x + command->width - core_x1
               <= SHADOW_EDGE_TABLE;
    bool direct = target->alpha != NULL
        && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL;
    /* Clipped to outside the border box (the shadow rect without its spread
       and offset): a pixel keeps
       the share of its shadow the box does not cover, with the box's
       coverage computed exactly as its background fill computes it. Rows
       skip the box's fully covered interior. */
    bool outside_box = command->image_fit == LAYOUT_SHADOW_OUTSIDE_BOX;
    int box_x = 0, box_y = 0, box_width = 0, box_height = 0;
    int box_radius = 0;
    if (outside_box) {
        int64_t spread = command->font_size;
        box_x = raster_extent_to_int((int64_t) shadow_x + spread
            - (int16_t) command->text_length);
        box_y = raster_extent_to_int((int64_t) shadow_y + spread
            - (int16_t) (command->text_length >> 16));
        box_width = raster_extent_to_int(shadow_width - 2 * spread);
        box_height = raster_extent_to_int(shadow_height - 2 * spread);
        if (box_width <= 0 || box_height <= 0) outside_box = false;
        /* A square box casts a square shadow whatever its spread. */
        if (radius > 0 && radius > spread)
            box_radius = raster_extent_to_int(radius - spread);
    }
    bool skip_interior = outside_box;
#ifdef TILEFINCH_TEST_FAULTS
    skip_interior = skip_interior
        && !tilefinch_test_faults()->shadow_reference_raster;
#endif
    int box_radii[4];
    int64_t box_right = (int64_t) box_x + box_width;
    int64_t box_bottom = (int64_t) box_y + box_height;
    if (outside_box)
        style_border_radius_resolve_corners(
            box_radius, box_width, box_height, box_radii);
    uint32_t sources[4];
    uint16_t resolved[4];
    for (int y = y0; y < y1; y++) {
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!render_raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                &index, &rounded)) continue;
        for (unsigned k = 0; k < 4u; k++) {
            sources[k] = rgb565_dither_source(command->color, (int) k, y);
            resolved[k] = rgb565(raster_target_color(target, sources[k]));
        }
        bool core_row = core && y >= core_y0 && y < core_y1;
        unsigned row_value = 0;
        if (core && !core_row)
            row_value = shadow_pixel_alpha(
                core_x0, y, shadow_x, shadow_y, shadow_width,
                shadow_height, radius, blur, alpha);
        if (core_row && edges_fit && !edges_ready) {
            for (int at = 0; at < SHADOW_EDGE_TABLE; at++) {
                edges[0][at] = (uint8_t) shadow_pixel_alpha(
                    command->x + at, core_y0, shadow_x, shadow_y,
                    shadow_width, shadow_height, radius, blur, alpha);
                edges[1][at] = (uint8_t) shadow_pixel_alpha(
                    core_x1 + at, core_y0, shadow_x, shadow_y,
                    shadow_width, shadow_height, radius, blur, alpha);
            }
            edges_ready = true;
        }
        /* The core columns carry one coverage on this row: write them as
           one run, with the same per-pixel choice as the loop below. */
        int interior_x0 = span_x1, interior_x1 = span_x1;
        bool box_row = outside_box && y >= box_y && y < box_bottom;
        if (box_row && skip_interior) {
            int left_inset = 0, right_inset = 0;
            if (y < (int64_t) box_y + box_radii[0])
                left_inset = box_radii[0];
            if (y >= box_bottom - box_radii[3] && box_radii[3] > left_inset)
                left_inset = box_radii[3];
            if (y < (int64_t) box_y + box_radii[1])
                right_inset = box_radii[1];
            if (y >= box_bottom - box_radii[2] && box_radii[2] > right_inset)
                right_inset = box_radii[2];
            int64_t left = (int64_t) box_x + left_inset;
            int64_t right = box_right - right_inset;
            if (left < span_x0) left = span_x0;
            if (right > span_x1) right = span_x1;
            if (left < right) {
                interior_x0 = (int) left;
                interior_x1 = (int) right;
            }
        }
        int run_x0 = span_x1, run_x1 = span_x1;
        unsigned run_value = core_row ? alpha : row_value;
        bool runs = true;
#ifdef TILEFINCH_TEST_FAULTS
        runs = !tilefinch_test_faults()->raster_span_reference;
#endif
        if (core && direct && !rounded && run_value != 0 && runs) {
            run_x0 = core_x0 > span_x0 ? core_x0 : span_x0;
            run_x1 = core_x1 < span_x1 ? core_x1 : span_x1;
            if (run_x1 <= run_x0) run_x0 = run_x1 = span_x1;
            /* A row through the box clips its core columns too. */
            if (box_row) run_x0 = run_x1 = span_x1;
        }
        for (int x = span_x0; x < span_x1; x++, index++) {
            if (x == interior_x0 && interior_x1 > interior_x0) {
                index += (size_t) (interior_x1 - x);
                x = interior_x1;
                x--;
                index--;
                continue;
            }
            if (x == run_x0) {
                for (; x < run_x1; x++, index++) {
                    unsigned phase = (unsigned) x & 3u;
                    if (target->alpha[index] == 0) {
                        target->pixels[index] = resolved[phase];
                        target->alpha[index] = (uint8_t) run_value;
                    } else {
                        blend_at_index(target, index, sources[phase],
                                       run_value);
                    }
                }
                x--;
                index--;
                continue;
            }
            if (rounded
                && !point_in_rounded_clips(target, x, y)) continue;
            unsigned blended;
            bool core_column = core && x >= core_x0 && x < core_x1;
            if (core_row && core_column) blended = alpha;
            else if (core_column) blended = row_value;
            else if (core_row && edges_ready)
                blended = x < core_x0 ? edges[0][x - command->x]
                                      : edges[1][x - core_x1];
            else
                blended = shadow_pixel_alpha(
                    x, y, shadow_x, shadow_y, shadow_width, shadow_height,
                    radius, blur, alpha);
            if (blended == 0) continue;
            if (box_row && x >= box_x && x < box_right) {
                unsigned covered = rounded_rect_coverage_quarters(
                    x, y, box_x, box_y, box_width, box_height,
                    box_radii);
                blended = (blended * (4u - covered) + 2u) / 4u;
                if (blended == 0) continue;
            }
            unsigned phase = (unsigned) x & 3u;
            if (direct && target->alpha[index] == 0) {
                /* What blend_at_index stores over a transparent pixel. */
                target->pixels[index] = resolved[phase];
                target->alpha[index] = (uint8_t) blended;
            } else {
                blend_at_index(target, index, sources[phase], blended);
            }
        }
    }
}

/* One soft `inset` box-shadow layer: the shadow is everything in the padding
   box (the command's bounds) outside a rect moved by the offsets and drawn
   in by the spread, faded across its edge. */
__attribute__((noinline))
static void rasterize_inset_shadow(RasterTarget *target,
                                   const DrawCommand *command,
                                   int x0, int y0, int x1, int y1,
                                   unsigned alpha)
{
    int64_t spread = command->font_size;
    int blur = command->scale < 0 ? 0 : command->scale;
    if (blur > RASTER_COMMAND_SCALE_LIMIT) blur = RASTER_COMMAND_SCALE_LIMIT;
    int hole_x = raster_extent_to_int((int64_t) command->x + spread
        + (int16_t) command->text_length);
    int hole_y = raster_extent_to_int((int64_t) command->y + spread
        + (int16_t) (command->text_length >> 16));
    int hole_width = raster_extent_to_int((int64_t) command->width
                                          - 2 * spread);
    int hole_height = raster_extent_to_int((int64_t) command->height
                                           - 2 * spread);
    bool hole = hole_width > 0 && hole_height > 0;
    int radii[4];
    style_border_radius_resolve_corners(
        command->radius, command->width, command->height, radii);
    int radius = style_border_radius_maximum(command->radius);
    bool corners = radius > 0;
    radius = radius > spread ? raster_extent_to_int(radius - spread) : 0;
    /* Rows and columns this far inside the hole get no shadow. */
    int64_t reach = (int64_t) blur + radius;
    int64_t clear_x0 = hole_x + reach, clear_x1 = (int64_t) hole_x
        + hole_width - reach;
    int64_t clear_y0 = hole_y + reach, clear_y1 = (int64_t) hole_y
        + hole_height - reach;
    for (int y = y0; y < y1; y++) {
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!render_raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                       &index, &rounded)) continue;
        bool clear = hole && y >= clear_y0 && y < clear_y1;
        for (int x = span_x0; x < span_x1; x++, index++) {
            if (clear && x >= clear_x0 && x < clear_x1) {
                int next = clear_x1 < span_x1 ? (int) clear_x1 : span_x1;
                index += (size_t) (next - x) - 1u;
                x = next - 1;
                continue;
            }
            if (rounded
                && !point_in_rounded_clips(target, x, y)) continue;
            unsigned value = alpha;
            if (hole) value -= shadow_pixel_alpha(
                x, y, hole_x, hole_y, hole_width, hole_height, radius, blur,
                alpha);
            if (corners && value != 0)
                value = (value * rounded_rect_coverage_quarters(
                    x, y, command->x, command->y, command->width,
                    command->height, radii) + 2u) / 4u;
            if (value == 0) continue;
            blend_at_index(target, index, rgb565_dither_source(
                command->color, x & 3, y), value);
        }
    }
}

/* Kept out of render_rasterize_command for the same reason rasterize_shadow is:
   the stroke arm derives an inner box, dash phases and the annulus
   coverage of two rounded rectangles, and inlining all of that charges
   every fill, image and glyph dispatch its instruction-cache footprint.
   The hot-symbol ratchet measures that dispatch. */
__attribute__((noinline))
/* Whether a pixel of a border belongs to `side`: neighbors meet on the line
   through the outer and inner corners, where a point is as far into one side
   as into the other for their widths. */
static bool stroke_side_holds(const DrawCommand *command, unsigned side,
                              const int widths[4], int x, int y)
{
    /* Twice the distance of the pixel's center from each outer edge. */
    int64_t depths[4] = {
        2 * ((int64_t) y - command->y) + 1,
        2 * ((int64_t) command->x + command->width - x) - 1,
        2 * ((int64_t) command->y + command->height - y) - 1,
        2 * ((int64_t) x - command->x) + 1
    };
    if (widths[side] <= 0) return false;
    for (unsigned other = 0; other < 4u; other++) {
        if (other == side || widths[other] <= 0) continue;
        int64_t mine = depths[side] * widths[other];
        int64_t theirs = depths[other] * widths[side];
        if (mine > theirs || (mine == theirs && other < side)) return false;
    }
    return true;
}

static TILEFINCH_OUT_OF_LINE void rasterize_stroke_rect(
                                  TileCache *cache, RasterTarget *target,
                                  const DrawCommand *command,
                                  int x0, int y0, int x1, int y1)
{
    int radius = command->radius;
    int corner_radii[4];
    style_border_radius_resolve_corners(
        radius, command->width, command->height, corner_radii);
    bool has_radius = style_border_radius_maximum(radius) > 0;
    /*
     * Everything this arm derives -- the inner box, the row band that
     * decides which edge a dash belongs to, the dash period itself --
     * is a sum of command->scale with the unbounded command box. One
     * bound on the scale plus int64_t box sums saturated once per
     * command makes the whole arm defined: the saturated edges are only
     * ever compared against tile-bounded pixel coordinates, where
     * saturation preserves every answer, and the dash phase is reduced
     * modulo its period from the clamp origin, which x0/y0 never
     * precede. Hoisting the edges also spares the pixel loop the two
     * sums it used to redo per pixel.
     */
    int thickness = command->scale > 0 ? command->scale : 1;
    if (thickness > RASTER_COMMAND_SCALE_LIMIT) {
        thickness = RASTER_COMMAND_SCALE_LIMIT;
    }
    int top = thickness, right = thickness, bottom = thickness, left = thickness;
    if (command->image_fit == LAYOUT_STROKE_SIDES) {
        top = command->text_length & 65535u;
        right = command->text_length >> 16;
        bottom = (uint32_t) command->font_size & 65535u;
        left = (uint32_t) command->font_size >> 16;
        if (top > RASTER_COMMAND_SCALE_LIMIT) top = RASTER_COMMAND_SCALE_LIMIT;
        if (right > RASTER_COMMAND_SCALE_LIMIT) right = RASTER_COMMAND_SCALE_LIMIT;
        if (bottom > RASTER_COMMAND_SCALE_LIMIT) bottom = RASTER_COMMAND_SCALE_LIMIT;
        if (left > RASTER_COMMAND_SCALE_LIMIT) left = RASTER_COMMAND_SCALE_LIMIT;
    }
    const int side_widths[4] = {top, right, bottom, left};
    unsigned only_side = command->image_fit == LAYOUT_STROKE_SIDES
            && command->letter_spacing >= 1 && command->letter_spacing <= 4
        ? (unsigned) command->letter_spacing - 1u : 4u;
    int64_t inner_width64 = (int64_t) command->width - left - right;
    int64_t inner_height64 = (int64_t) command->height - top - bottom;
    bool has_inner = inner_width64 > 0 && inner_height64 > 0;
    int inner_x = 0, inner_y = 0, inner_width = 0, inner_height = 0;
    int inner_right = 0, inner_bottom = 0;
    if (has_inner) {
        /* Both extents are positive here, so every edge can only leave
           the int range upward and the sizes never do at all. */
        int64_t inner_x64 = (int64_t) command->x + left;
        int64_t inner_y64 = (int64_t) command->y + top;
        inner_x = raster_extent_to_int(inner_x64);
        inner_y = raster_extent_to_int(inner_y64);
        inner_width = (int) inner_width64;
        inner_height = (int) inner_height64;
        inner_right = raster_extent_to_int(inner_x64 + inner_width64);
        inner_bottom = raster_extent_to_int(inner_y64 + inner_height64);
    }
    int inner_radius = style_border_radius_adjust(radius, -thickness);
    int inner_corner_radii[4];
    style_border_radius_resolve_corners(
        inner_radius, inner_width, inner_height, inner_corner_radii);
    if (command->image_fit == LAYOUT_STROKE_SIDES) {
        /* Each corner is as round inside as its wider side leaves it. */
        const int corner_sides[4] = {
            left > top ? left : top, right > top ? right : top,
            right > bottom ? right : bottom, left > bottom ? left : bottom};
        int limit = (inner_width < inner_height
                     ? inner_width : inner_height) / 2;
        inner_radius = 0;
        for (size_t corner = 0; corner < 4; corner++) {
            int inner = corner_radii[corner] - corner_sides[corner];
            if (inner > limit) inner = limit;
            inner_corner_radii[corner] = inner > 0 ? inner : 0;
            if (inner > inner_radius) inner_radius = inner;
        }
    }
    bool has_inner_radius =
        style_border_radius_maximum(inner_radius) > 0;
    RoundedStrokeGeometry stroke_geometry = {
        .x = command->x,
        .y = command->y,
        .width = command->width,
        .height = command->height,
        .radii = corner_radii,
        .has_inner = has_inner,
        .inner_x = inner_x,
        .inner_y = inner_y,
        .inner_right = inner_right,
        .inner_bottom = inner_bottom,
        .inner_width = inner_width,
        .inner_height = inner_height,
        .has_inner_radius = has_inner_radius,
        .inner_radii = inner_corner_radii
    };
    unsigned alpha = 255u * command->opacity_scale / 256u;
    if (alpha == 0) return;
    bool dashed = command->image_fit == LAYOUT_STROKE_DASHED
                  || command->image_fit == LAYOUT_STROKE_DOTTED;
    int stroke_top = 0, stroke_bottom = 0;
    int period = 1, painted = 1, dash_x = 0, dash_y = 0;
    if (dashed) {
        stroke_top = raster_extent_to_int(
            (int64_t) command->y + thickness);
        stroke_bottom = raster_extent_to_int(
            (int64_t) command->y + command->height - thickness);
        period = command->image_fit == LAYOUT_STROKE_DOTTED
            ? thickness * 2 : thickness * (thickness >= 3 ? 3 : 5);
        painted = command->image_fit == LAYOUT_STROKE_DOTTED
            ? thickness : thickness * (thickness >= 3 ? 2 : 3);
        /* x0 never precedes command->x and their true distance is
           below 2^32, so the wrapping unsigned subtraction is exact
           and a 32-bit remainder replaces the 64-bit one. */
        dash_x = (int) (((uint32_t) x0 - (uint32_t) command->x)
                        % (uint32_t) period);
        dash_y = (int) (((uint32_t) y0 - (uint32_t) command->y)
                        % (uint32_t) period);
    }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t tested_pixels = 0;
#endif
    int inner_inset = 0;
    for (size_t corner = 0; corner < 4; corner++) {
        if (inner_corner_radii[corner] > inner_inset)
            inner_inset = inner_corner_radii[corner];
    }
    int inner_straight_left = raster_extent_to_int(
        (int64_t) inner_x + inner_inset);
    int inner_straight_right = raster_extent_to_int(
        (int64_t) inner_right - inner_inset);
    /* Rows past every corner band of a rounded box are straight: the outer
       box covers each pixel of the row fully, and the inner box covers its
       whole width fully, so the coverage test can only answer 4 outside
       the inner box and 0 inside it. Corner bands keep the test. */
    bool straight_rows = has_radius && !dashed;
#ifdef TILEFINCH_TEST_FAULTS
    straight_rows = straight_rows
        && !tilefinch_test_faults()->raster_span_reference;
#endif
    int64_t outer_top = command->y;
    int64_t outer_bottom = outer_top + command->height;
    int64_t outer_left = command->x;
    int64_t outer_right = outer_left + command->width;
    for (int y = y0; y < y1; y++) {
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!render_raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                &index, &rounded)) continue;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
        tested_pixels += (unsigned) (span_x1 - span_x0);
#endif
        /* The central strip of the inner rounded box has full 4/4
           coverage, so its stroke coverage is exactly zero. Skip it as a
           span instead of evaluating every transparent interior pixel.
           Corners keep the original quarter-sample antialiasing, and dash
           phases remain anchored to x0 rather than the visited pixels. */
        int skip_left = span_x1, skip_right = span_x1;
        /* [full_left, full_right): columns of this row outside every outer
           corner square, where the outer coverage is 4. */
        int64_t full_left = outer_right, full_right = outer_right;
        bool inner_row = has_inner && y >= inner_y && y < inner_bottom;
        if (straight_rows) {
            int left_inset = 0, right_inset = 0;
            if (y < outer_top + corner_radii[0]) left_inset = corner_radii[0];
            if (y >= outer_bottom - corner_radii[3]
                && corner_radii[3] > left_inset) left_inset = corner_radii[3];
            if (y < outer_top + corner_radii[1]) right_inset = corner_radii[1];
            if (y >= outer_bottom - corner_radii[2]
                && corner_radii[2] > right_inset) right_inset = corner_radii[2];
            full_left = outer_left + left_inset;
            full_right = outer_right - right_inset;
        }
        bool inner_straight = straight_rows && inner_row
            && (!has_inner_radius
                || ((int64_t) y >= (int64_t) inner_y
                        + (inner_corner_radii[0] > inner_corner_radii[1]
                           ? inner_corner_radii[0] : inner_corner_radii[1])
                    && (int64_t) y < (int64_t) inner_bottom
                        - (inner_corner_radii[2] > inner_corner_radii[3]
                           ? inner_corner_radii[2] : inner_corner_radii[3])));
        if (inner_row) {
            int straight_left = inner_straight ? inner_x : inner_straight_left;
            int straight_right = inner_straight
                ? inner_right : inner_straight_right;
            skip_left = straight_left > span_x0
                ? straight_left : span_x0;
            skip_right = straight_right < span_x1
                ? straight_right : span_x1;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            if (skip_right > skip_left)
                tested_pixels -= (unsigned) (skip_right - skip_left);
#endif
        }
        for (int x = span_x0; x < span_x1; x++, index++) {
            if (x == skip_left && skip_right > skip_left) {
                index += (size_t) (skip_right - x);
                x = skip_right;
                if (x >= span_x1) break;
            }
            /* Square corners never leave the annulus partially covered,
               so they keep the plain box test and the untouched alpha
               the arm has always used. */
            unsigned coverage = 4u;
            if (has_radius && x >= full_left && x < full_right
                && !(inner_row && x >= inner_x && x < inner_right)) {
                /* Outer coverage 4, outside the inner box: 4. */
            } else if (has_radius) {
                coverage = rounded_stroke_coverage_quarters(
                    x, y, &stroke_geometry);
                if (coverage == 0) continue;
            } else if (has_inner
                       && x >= inner_x && x < inner_right
                       && y >= inner_y && y < inner_bottom) {
                continue;
            }
            if (only_side < 4u
                && !stroke_side_holds(command, only_side, side_widths, x, y))
                continue;
            if (dashed) {
                /* The phase only matters modulo the period, so
                   anchoring it at the clamp origin instead of the
                   command corner keeps it in range for any box; x0/y0
                   never precede the corner, so the residue is the one
                   the corner would give. */
                bool horizontal = y < stroke_top || y >= stroke_bottom;
                int phase = horizontal ? x - x0 + dash_x
                                       : y - y0 + dash_y;
                if (phase % period >= painted) continue;
            }
            if (rounded
                && !point_in_rounded_clips(target, x, y)) continue;
            blend_surface_at_index(
                target, index, command->color,
                coverage == 4u ? alpha
                               : (alpha * coverage + 2u) / 4u);
        }
    }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    cache->stroke_pixel_tests += tested_pixels;
#else
    (void) cache;
#endif
    return;
}

/* Tile-local separable box blur for translucent fixed/sticky chrome.  The
   command admission below caps the full region, while this helper processes
   at most one 128-pixel strip at a time with seven RGB565 rows (1.75 KiB).
   Ordinary commands never enter it and pay only the radius test. */
__attribute__((noinline))
static TILEFINCH_OUT_OF_LINE void rasterize_small_backdrop_blur(
    RasterTarget *target, const DrawCommand *command,
    int x0, int y0, int x1, int y1, unsigned radius)
{
    if (target == NULL || command == NULL || radius == 0u || radius > 3u
        || x0 >= x1 || y0 >= y1 || command->width <= 0
        || command->height <= 0 || command->height > 96
        || command->width > 24576 / command->height) return;
    uint16_t rows[7][TILEFINCH_TILE_SIZE];
    int corner_radii[4];
    style_border_radius_resolve_corners(
        command->radius, command->width, command->height, corner_radii);
    bool rounded = style_border_radius_maximum(command->radius) > 0;
    for (int chunk_x = x0; chunk_x < x1;
         chunk_x += TILEFINCH_TILE_SIZE) {
        int chunk_right = chunk_x + TILEFINCH_TILE_SIZE;
        if (chunk_right > x1) chunk_right = x1;
        int chunk_width = chunk_right - chunk_x;
        int prepared_through = y0 - 1;
        for (int y = y0; y < y1; y++) {
            int need = y + (int) radius;
            if (need >= y1) need = y1 - 1;
            while (prepared_through < need) {
                prepared_through++;
                uint16_t *output = rows[prepared_through % 7];
                int sample_y = prepared_through - target->origin_y;
                bool valid_y = sample_y >= 0 && sample_y < target->height;
                for (int local_x = 0; local_x < chunk_width; local_x++) {
                    int world_x = chunk_x + local_x;
                    unsigned red = 0, green = 0, blue = 0, samples = 0;
                    if (valid_y) {
                        size_t row_base = (size_t) sample_y * target->stride;
                        for (int dx = -(int) radius;
                             dx <= (int) radius; dx++) {
                            int sample_x = world_x + dx;
                            if (sample_x < chunk_x) sample_x = chunk_x;
                            if (sample_x >= chunk_right) sample_x = chunk_right - 1;
                            int tile_x = sample_x - target->origin_x;
                            if (tile_x < 0 || tile_x >= target->width) continue;
                            uint16_t pixel = target->pixels[row_base + (size_t) tile_x];
                            red += tilefinch_rgb565_red_code(pixel);
                            green += tilefinch_rgb565_green_code(pixel);
                            blue += tilefinch_rgb565_blue_code(pixel);
                            samples++;
                        }
                    }
                    output[local_x] = samples == 0 ? 0
                        : tilefinch_rgb565_pack_codes(
                              (red + samples / 2u) / samples,
                              (green + samples / 2u) / samples,
                              (blue + samples / 2u) / samples);
                }
            }
            for (int local_x = 0; local_x < chunk_width; local_x++) {
                int world_x = chunk_x + local_x;
                if (rounded
                    && rounded_rect_coverage_quarters(
                           world_x, y, command->x, command->y,
                           command->width, command->height,
                           corner_radii) == 0) continue;
                unsigned red = 0, green = 0, blue = 0, samples = 0;
                for (int dy = -(int) radius; dy <= (int) radius; dy++) {
                    int sample_y = y + dy;
                    if (sample_y < y0) sample_y = y0;
                    if (sample_y >= y1) sample_y = y1 - 1;
                    uint16_t pixel = rows[sample_y % 7][local_x];
                    red += tilefinch_rgb565_red_code(pixel);
                    green += tilefinch_rgb565_green_code(pixel);
                    blue += tilefinch_rgb565_blue_code(pixel);
                    samples++;
                }
                size_t index = 0;
                if (samples != 0
                    && raster_target_index(target, world_x, y, &index)) {
                    target->pixels[index] = tilefinch_rgb565_pack_codes(
                        (red + samples / 2u) / samples,
                        (green + samples / 2u) / samples,
                        (blue + samples / 2u) / samples);
                }
            }
        }
    }
}

/* Uncommon solid decorations stay out of the ordinary raster hot path. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static void rasterize_sheared_fill(RasterTarget *target,
                                  const DrawCommand *command)
{
    unsigned alpha = 255u * command->opacity_scale / 256u;
    bool rotated = command->type == DRAW_ROTATED_FILL;
    if (alpha == 0 || (!rotated && (command->font_size <= 0
        || command->text_length > INT_MAX))) return;
    int left, top, right, bottom;
    raster_command_bounds(target, command, &left, &top, &right, &bottom);
    unsigned rotation = draw_command_rotation_quadrants(command);
    int64_t local_width = (int64_t) ((rotation & 1u)
        ? command->height : command->width) * 1024;
    int64_t local_height = rotated
        ? (int64_t) ((rotation & 1u) ? command->width : command->height) * 1024
        : (int64_t) command->font_size * 1024;
    int cosine = draw_command_rotated_cosine(command);
    int sine = draw_command_rotated_sine(command);
    /* The rotated test is u = trunc(pu / 16384) in [0, U * 1024), likewise
       v. Compare the products directly: trunc(p / 16384) >= 0 exactly when
       p > -16384, and for a positive bound it stays below U * 1024 exactly
       when p < U * 16777216. No 64-bit division per sample on the PSP. */
    int64_t u_limit = (int64_t) draw_command_rotated_width(command) * 16777216;
    int64_t v_limit = (int64_t) draw_command_rotated_height(command) * 16777216;
    if (rotated && (u_limit == 0 || v_limit == 0)) return;
    for (int y = top; y < bottom; y++) {
        for (int x = left; x < right; x++) {
            unsigned covered = 0;
            for (unsigned sample = 0; sample < 4; sample++) {
                int64_t dx = ((int64_t) x - command->x) * 1024
                    + (sample & 1u ? 768 : 256);
                int64_t dy = ((int64_t) y - command->y) * 1024
                    + (sample & 2u ? 768 : 256);
                int64_t lx = rotation == 1u ? dy
                    : (rotation == 2u ? local_width - dx
                       : (rotation == 3u ? local_width - dy : dx));
                int64_t ly = rotation == 1u ? local_height - dx
                    : (rotation == 2u ? local_height - dy
                       : (rotation == 3u ? dx : dy));
                if (rotated) {
                    int64_t rx = lx - command->radius;
                    int64_t ry = ly - command->scale;
                    int64_t u = rx * cosine + ry * sine;
                    int64_t v = -rx * sine + ry * cosine;
                    if (u > -16384 && v > -16384
                        && u < u_limit && v < v_limit)
                        covered++;
                } else {
                    /* Truncating division by 1024, as a shift. */
                    int64_t sheared = (int64_t) command->scale * ly;
                    int64_t edge = command->radius + (sheared >= 0
                        ? sheared >> 10 : -((-sheared) >> 10));
                    if (ly >= 0 && ly < local_height && lx >= edge
                        && lx < edge + (int64_t) command->text_length * 1024)
                        covered++;
                }
            }
            size_t index = 0;
            if (covered != 0 && raster_target_index(target, x, y, &index))
                blend_surface_at_index(target, index, command->color,
                                       (alpha * covered + 2u) / 4u);
        }
    }
}

/* CSS triangles are four border wedges meeting at the zero-sized content
   box. Sample only the clipped tile; no temporary surface or row commands. */
__attribute__((noinline))
static TILEFINCH_OUT_OF_LINE void rasterize_border_triangle(RasterTarget *target,
                                      const DrawCommand *command)
{
    unsigned rotation = draw_command_rotation_quadrants(command);
    int w = (rotation & 1u) ? command->height : command->width;
    int h = (rotation & 1u) ? command->width : command->height;
    if (w <= 0 || h <= 0 || w > 65535 || h > 65535
        || command->text_length > (unsigned) w
        || command->font_size < 0 || command->font_size > h
        || command->image_fit > 3) return;
    unsigned alpha = 255u * command->opacity_scale / 256u;
    if (alpha == 0) return;
    int ax = command->image_fit == 1 || command->image_fit == 2 ? w * 4 : 0;
    int ay = command->image_fit >= 2 ? h * 4 : 0;
    int bx = command->image_fit < 2 ? w * 4 : 0;
    int by = command->image_fit == 0 || command->image_fit == 3 ? 0 : h * 4;
    int cx = (int) command->text_length * 4, cy = command->font_size * 4;
    int x0, y0, x1, y1;
    raster_command_bounds(target, command, &x0, &y0, &x1, &y1);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        unsigned coverage = 0;
        for (unsigned sample = 0; sample < 4; sample++) {
            int dx = (int) (((int64_t) x - command->x) * 4)
                + ((sample & 1u) ? 3 : 1);
            int dy = (int) (((int64_t) y - command->y) * 4)
                + ((sample & 2u) ? 3 : 1);
            int px = rotation == 1 ? dy : (rotation == 2 ? w * 4 - dx
                : (rotation == 3 ? w * 4 - dy : dx));
            int py = rotation == 1 ? h * 4 - dx : (rotation == 2 ? h * 4 - dy
                : (rotation == 3 ? dx : dy));
            if ((int64_t) (bx - ax) * (py - ay) - (int64_t) (by - ay) * (px - ax) >= 0
                && (int64_t) (cx - bx) * (py - by) - (int64_t) (cy - by) * (px - bx) >= 0
                && (int64_t) (ax - cx) * (py - cy) - (int64_t) (ay - cy) * (px - cx) >= 0)
                coverage++;
        }
        size_t index;
        if (coverage != 0 && raster_target_index(target, x, y, &index))
            blend_surface_at_index(target, index, command->color,
                                   (alpha * coverage + 2u) / 4u);
    }
}

static void rasterize_command_run(TileCache *cache, RasterTarget *target,
                                  const DrawCommand *command);

static TILEFINCH_OUT_OF_LINE void rasterize_filtered_command(
    TileCache *cache, RasterTarget *target, const DrawCommand *command,
    const uint16_t ops[STYLE_FILTER_OP_LIMIT])
{
    RasterColorFilter filter;
    raster_color_filter_build(&filter, ops);
    target->color_filter = &filter;
    render_rasterize_command(cache, target, command);
    target->color_filter = NULL;
}

/* Paint writes one stretch per row, so a clip whose outline covers several
   takes a pass over the command for each, and nested ones for each
   combination. */
void render_rasterize_command(TileCache *cache, RasterTarget *target,
                              const DrawCommand *command)
{
    unsigned filter_code = draw_command_filter_code(command);
    if (filter_code != 0 && target->color_filter == NULL
        && cache->layout != NULL
        && filter_code <= cache->layout->color_filter_count
        && intersects(command, target->left, target->top, target->right,
                      target->bottom)) {
        rasterize_filtered_command(
            cache, target, command,
            cache->layout->color_filters[filter_code - 1u]);
        return;
    }
    unsigned runs = 1u;
    for (size_t i = 0; i < target->rounded_clip_count; i++) {
        const RoundedClip *clip = &target->rounded_clips[i];
        unsigned own = clip->polygon == NULL ? 1u
            : clip_shape_polygon_runs(clip->polygon, clip->radius);
        if (runs * own <= RENDER_POLYGON_RUN_LIMIT) runs *= own;
    }
    for (unsigned run = 1; run <= runs; run++) {
        target->clip_run = (uint16_t) (runs == 1u ? 0 : run);
        rasterize_command_run(cache, target, command);
    }
    target->clip_run = 0;
}

/* A gradient whose stops all share one color is a flat surface: drawn as a
   plain fill it takes the coordinated conversion and skips the ramp. */
static bool flat_gradient_fill(const TileCache *cache,
                               const DrawCommand *command, DrawCommand *fill)
{
    size_t slot = 0;
    if (!draw_command_fill_gradient(command, &slot) || cache->layout == NULL
        || slot >= cache->layout->gradient_count
        || (command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) != 0)
        return false;
    const StyleGradient *ramp = &cache->layout->gradients[slot];
    if (ramp->stop_count == 0) return false;
    for (unsigned i = 1; i < ramp->stop_count; i++)
        if (ramp->stop_argb[i] != ramp->stop_argb[0]) return false;
    *fill = *command;
    fill->font_size = 0;
    fill->color = ramp->stop_argb[0] & 0x00ffffffu;
    fill->opacity_scale = (uint16_t) ((fill->opacity_scale
        * (ramp->stop_argb[0] >> 24) + 127u) / 255u);
    return true;
}

static void rasterize_command_run(TileCache *cache, RasterTarget *target,
                                  const DrawCommand *command)
{
    DrawCommand fill;
    if (flat_gradient_fill(cache, command, &fill)) command = &fill;
    target->blend_mode = (uint8_t) draw_command_blend_mode(command);
    target->forced_dark = cache->forced_dark;
    target->forced_dark_role = command->type == DRAW_IMAGE
        ? FORCED_DARK_NONE
        : (command->type == DRAW_FILL_RECT
               || command->type == DRAW_SHEARED_FILL
               || command->type == DRAW_ROTATED_FILL
               || command->type == DRAW_SHADOW_RECT
             ? FORCED_DARK_SURFACE
             : (command->type == DRAW_STROKE_RECT
                    ? FORCED_DARK_BORDER : FORCED_DARK_INK));
    target->resolved_color_source = command->color;
    target->resolved_color_value = raster_filter_color(
        command->color, target->color_filter, target->forced_dark,
        (ForcedDarkRole) target->forced_dark_role);
    target->resolved_color_valid = true;
    if (!intersects(command, target->left, target->top,
                    target->right, target->bottom)) return;
    if (command->type == DRAW_BORDER_TRIANGLE) {
        target->forced_dark_role = FORCED_DARK_BORDER;
        target->resolved_color_valid = false;
        rasterize_border_triangle(target, command);
        return;
    }
    if (command->type == DRAW_SHEARED_FILL || command->type == DRAW_ROTATED_FILL) {
        rasterize_sheared_fill(target, command);
        return;
    }
    /*
     * One span clamp for every box-shaped command: the shadow, fill,
     * gradient and stroke arms below all reduce the command box to the tile
     * with these same four values (raster_command_bounds).
     *
     * Keep the work behind the type gate. Images and glyphs clamp spans they
     * derive themselves, and text commands dominate article pages; charging
     * their hot dispatch for two widened sums that they never consume is an
     * avoidable Allegrex cost.
     */
    bool box_command = command->type == DRAW_SHADOW_RECT
        || command->type == DRAW_FILL_RECT
        || command->type == DRAW_STROKE_RECT;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (box_command) raster_command_bounds(target, command, &x0, &y0, &x1, &y1);
    if (command->type == DRAW_SHADOW_RECT) {
        unsigned alpha = 255u * command->opacity_scale / 256u;
        if (alpha == 0) return;
        if (command->image_fit == LAYOUT_SHADOW_INSIDE_BOX)
            rasterize_inset_shadow(target, command, x0, y0, x1, y1, alpha);
        else rasterize_shadow(target, command, x0, y0, x1, y1, alpha);
        return;
    }
    if (command->type == DRAW_FILL_RECT) {
        int radius = command->radius;
        int corner_radii[4];
        style_border_radius_resolve_corners(
            radius, command->width, command->height, corner_radii);
        bool has_radius = style_border_radius_maximum(radius) > 0;
        unsigned alpha = 255u * command->opacity_scale / 256u;
        unsigned backdrop_blur = draw_command_backdrop_blur(command);
        if (backdrop_blur != 0u) {
            rasterize_small_backdrop_blur(
                target, command, x0, y0, x1, y1, backdrop_blur);
        }
        size_t gradient_slot = 0;
        if (draw_command_fill_gradient(command, &gradient_slot)
            && cache->layout != NULL
            && gradient_slot < cache->layout->gradient_count) {
            if (alpha == 0) return;
            rasterize_gradient_fill(cache, target, command,
                                    &cache->layout->gradients[gradient_slot],
                                    gradient_slot,
                                    x0, y0, x1, y1, radius, alpha);
            return;
        }
        if (!has_radius && alpha == 255u
            && target->alpha == NULL && target->rounded_clip_count == 0) {
            uint16_t color = rgb565_surface(
                target->resolved_color_value);
            for (int y = y0; y < y1; y++) {
                size_t index = 0;
                if (!raster_target_index(target, x0, y, &index)) continue;
                uint16_t *row = target->pixels + index;
                for (int x = x0; x < x1; x++) *row++ = color;
            }
            return;
        }
        if (alpha == 0) return;
        BlendMemo memo;
        bool spans = true;
#ifdef TILEFINCH_TEST_FAULTS
        spans = !tilefinch_test_faults()->raster_span_reference;
#endif
        blend_memo_reset(&memo);
        int64_t top = command->y;
        int64_t bottom = top + command->height;
        for (int y = y0; y < y1; y++) {
            int span_x0 = 0, span_x1 = 0;
            size_t index = 0;
            bool rounded = false;
            if (!render_raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                    &index, &rounded)) continue;
            /* Columns outside every corner square this row crosses are
               fully covered: the coverage test can only answer 4 there,
               and (alpha * 4 + 2) / 4 is alpha. Square corners cover the
               whole span. Only the corners pay the per-pixel test. */
            int64_t inner_x0 = span_x0, inner_x1 = span_x1;
            if (has_radius) {
                int left_inset = 0, right_inset = 0;
                if (y < top + corner_radii[0]) left_inset = corner_radii[0];
                if (y >= bottom - corner_radii[3]
                    && corner_radii[3] > left_inset)
                    left_inset = corner_radii[3];
                if (y < top + corner_radii[1]) right_inset = corner_radii[1];
                if (y >= bottom - corner_radii[2]
                    && corner_radii[2] > right_inset)
                    right_inset = corner_radii[2];
                int64_t left = (int64_t) command->x + left_inset;
                int64_t right = (int64_t) command->x + command->width
                    - right_inset;
                if (left > inner_x0) inner_x0 = left;
                if (right < inner_x1) inner_x1 = right;
                if (inner_x1 < inner_x0) inner_x1 = inner_x0;
            }
            if (rounded || !spans) inner_x0 = inner_x1 = span_x1;
            for (int x = span_x0; x < span_x1; x++, index++) {
                if (x == inner_x0 && inner_x1 > inner_x0) {
                    /* The interior span, then the far corner. */
                    int count = (int) (inner_x1 - inner_x0);
                    fill_interior_span(target, index, count, command->color,
                                       alpha, &memo);
                    x += count - 1;
                    index += (size_t) count - 1u;
                    continue;
                }
                unsigned coverage = has_radius
                    ? rounded_rect_coverage_quarters(
                          x, y, command->x, command->y,
                          command->width, command->height, corner_radii)
                    : 4u;
                if (coverage == 0) continue;
                if (rounded
                    && !point_in_rounded_clips(target, x, y)) continue;
                blend_surface_at_index(
                    target, index, command->color,
                    (alpha * coverage + 2u) / 4u);
            }
        }
        return;
    }
    if (command->type == DRAW_STROKE_RECT) {
        rasterize_stroke_rect(cache, target, command, x0, y0, x1, y1);
        return;
    }
    if (command->type == DRAW_IMAGE) {
        rasterize_image(cache, target, command);
        return;
    }
    if (draw_command_face(cache->layout, command) != NULL) {
        if (draw_command_text_shadow_blur(command) != 0) {
            rasterize_blurred_text_shadow(cache, target, command);
        } else {
            rasterize_truetype_text(cache, target, command);
            rasterize_text_underline(cache, target, command);
        }
        return;
    }
    int fallback_scale = draw_command_text_scale(command);
    if (fallback_scale > TILEFINCH_BITMAP_FONT_SCALE_LIMIT) {
        fallback_scale = TILEFINCH_BITMAP_FONT_SCALE_LIMIT;
    }
    if (fallback_scale <= 0) return;
    unsigned fallback_rotation = draw_command_rotation_quadrants(command);
    int fallback_source_width = (fallback_rotation & 1u) != 0
        ? command->height : command->width;
    int fallback_source_height = (fallback_rotation & 1u) != 0
        ? command->width : command->height;
    int pen_x_fixed = draw_command_text_x_fixed(command);
    for (size_t character = 0; character < command->text_length;) {
        unsigned char glyph = '?';
        size_t advance = utf8_advance(command->text + character,
                                      command->text_length - character,
                                      &glyph);
        character += advance;
        glyph = (unsigned char) draw_command_transform_codepoint(
            command, glyph, character == advance);
        if (glyph >= sizeof(font5x7) / sizeof(font5x7[0])) glyph = '?';
        int pen_x = pen_x_fixed >= 0 ? pen_x_fixed / 64
            : (int) (-((-(int64_t) pen_x_fixed + 63) / 64));
        for (int row = 0; row < 7; row++) {
            uint8_t bits = font5x7[glyph][row];
            for (int column = 0; column < 5; column++) {
                if ((bits & (1u << (4 - column))) == 0) continue;
                for (int sy = 0; sy < fallback_scale; sy++) {
                    for (int sx = 0; sx < fallback_scale; sx++) {
                        int italic_shift = draw_command_font_italic(command)
                                           ? (6 - row) * fallback_scale / 5
                                           : 0;
                        unsigned alpha = 255u * command->opacity_scale / 256u;
                        if (alpha != 0) {
                            int source_x = pen_x - command->x
                                + column * fallback_scale + sx
                                + italic_shift;
                            int source_y = row * fallback_scale + sy;
                            int draw_x = source_x, draw_y = source_y;
                            if (fallback_rotation == 1u) {
                                draw_x = fallback_source_height - 1
                                    - source_y;
                                draw_y = source_x;
                            } else if (fallback_rotation == 2u) {
                                draw_x = fallback_source_width - 1
                                    - source_x;
                                draw_y = fallback_source_height - 1
                                    - source_y;
                            } else if (fallback_rotation == 3u) {
                                draw_x = source_y;
                                draw_y = fallback_source_width - 1
                                    - source_x;
                            }
                            blend_pixel(target, command->x + draw_x,
                                        command->y + draw_y,
                                        command->color, alpha);
                        }
                    }
                }
            }
        }
        pen_x_fixed += 6 * fallback_scale * 64;
        if (character < command->text_length) {
            pen_x_fixed += draw_command_text_letter_spacing_fixed(command);
        }
    }
    rasterize_text_underline(cache, target, command);
}
void render_rasterize_tile(TileCache *cache, RenderTile *tile)
{
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_rastered(cache, tile);
#endif
    /* A decoder or font checkpoint reached while painting this tile must
       not reenter the shell, whatever it is called. */
    tilefinch_platform_render_shell_borrow_begin();
    uint64_t started = render_now_us();
#ifdef TILEFINCH_WORK_COUNTS
    uint64_t candidates_before = cache->command_candidates;
#endif
    int left = tile->tile_x * TILEFINCH_TILE_SIZE;
    int top = tile->tile_y * TILEFINCH_TILE_SIZE;
    int right = left + TILEFINCH_TILE_SIZE;
    int bottom = top + TILEFINCH_TILE_SIZE;
    RasterTarget target = tile_raster_target(tile, left, top, right, bottom);
    if (cache->layout->command_flags != NULL) {
        (void) render_overflow_cache_prepare(cache);
    }
    tile->overflow_generation = cache->overflow_tile_generation;
    uint32_t page_background = cache->layout->page_background;
    if (cache->forced_dark) {
        page_background = forced_dark_color(
            page_background, FORCED_DARK_SURFACE);
    }
    uint16_t background = rgb565_surface(page_background);
    for (size_t i = 0; i < TILEFINCH_TILE_SIZE * TILEFINCH_TILE_SIZE; i++) {
        tile->pixels[i] = background;
    }
    /* Below a provisional layout's content the page is still being laid
       out: show the same checkerboard as an unrasterized tile. */
    int limit = cache->layout->content_limit_y;
    if (limit > 0 && limit < bottom) {
        uint16_t light = cache->forced_dark ? 0x3186u : 0xef7du;
        uint16_t dark = cache->forced_dark ? 0x2104u : 0xd69au;
        for (int y = limit > top ? limit : top; y < bottom; y++) {
            uint16_t *row = tile->pixels
                + (size_t) (y - top) * TILEFINCH_TILE_SIZE;
            for (int x = left; x < right; x++)
                row[x - left] = (((x >> 4) ^ (y >> 4)) & 1) ? dark : light;
        }
    }

    if (tile->tile_y >= 0
        && (size_t) tile->tile_y < cache->layout->spatial_band_count
        && cache->layout->spatial_band_offsets != NULL) {
        size_t band = (size_t) tile->tile_y;
        /* Pass 0 paints the tile's ordinary content. While no overflow box
           is scrolled, pass 1 bakes the per-frame stream (overflow-clipped
           and late-positioned commands) on top in paint order, exactly as
           the frame compositor painted it after the tiles, so the result is
           identical and the frame no longer re-rasterizes it. */
        int passes = overflow_stream_static(cache) ? 2 : 1;
        for (int pass = 0; pass < passes; pass++) {
        size_t local = cache->layout->spatial_band_offsets[band];
        size_t local_end = cache->layout->spatial_band_offsets[band + 1];
        size_t global = 0;
        while (local < local_end
               || global < cache->layout->spatial_global_count) {
            render_prepare_checkpoint(cache);
            uint32_t local_order = local < local_end
                ? cache->layout->spatial_band_orders[local] : UINT32_MAX;
            uint32_t global_order = global < cache->layout->spatial_global_count
                ? cache->layout->spatial_global_orders[global] : UINT32_MAX;
            uint32_t order = local_order < global_order
                             ? local_order : global_order;
            if (local_order < global_order) local++;
            else global++;
            size_t index = cache->layout->paint_order[order];
            uint8_t flags = cache->layout->command_flags[index];
            bool stream = (flags & (LAYOUT_COMMAND_OVERFLOW
                                    | LAYOUT_COMMAND_LATE_POSITIONED)) != 0;
            if (stream != (pass == 1)) continue;
            if (stream) {
                cache->command_candidates++;
                cache->overflow_tile_commands++;
                if ((flags & LAYOUT_COMMAND_OVERFLOW) == 0) {
                    render_rasterize_command(cache, &target,
                                      &cache->layout->commands[index]);
                    continue;
                }
                const OverflowGeometry *geometry =
                    overflow_cached_geometry(cache, index);
                if (geometry == NULL || !geometry->found
                    || geometry->clip_right <= geometry->clip_left
                    || geometry->clip_bottom <= geometry->clip_top) continue;
                RasterTarget clipped = target;
                if (geometry->clip_left > clipped.left)
                    clipped.left = geometry->clip_left;
                if (geometry->clip_top > clipped.top)
                    clipped.top = geometry->clip_top;
                if (geometry->clip_right < clipped.right)
                    clipped.right = geometry->clip_right;
                if (geometry->clip_bottom < clipped.bottom)
                    clipped.bottom = geometry->clip_bottom;
                if (clipped.right <= clipped.left
                    || clipped.bottom <= clipped.top) continue;
                RoundedClip rounded_clips[MAXIMUM_ROUNDED_CLIPS];
                clipped.rounded_clips = rounded_clips;
                clipped.rounded_clip_count = render_overflow_cached_rounded_clips(
                    cache, index, rounded_clips, MAXIMUM_ROUNDED_CLIPS);
                render_rasterize_command(cache, &clipped,
                                  &cache->layout->commands[index]);
                continue;
            }
            cache->command_candidates++;
            render_rasterize_command(cache, &target,
                              &cache->layout->commands[index]);
        }
        }
    } else {
        for (size_t order = 0; order < cache->layout->count; order++) {
            render_prepare_checkpoint(cache);
            size_t i = cache->layout->paint_order_count == cache->layout->count
                       ? cache->layout->paint_order[order] : order;
            if (cache->layout->command_flags != NULL
                && cache->layout->command_flags[i] != 0) continue;
            if (cache->layout->command_flags == NULL
                && (command_in_overflow(cache->layout, i))) continue;
            cache->command_candidates++;
            render_rasterize_command(cache, &target, &cache->layout->commands[i]);
        }
    }
    cache->rasterized++;
    TILEFINCH_WORK_ADD(raster_tiles, 1);
    TILEFINCH_WORK_ADD(raster_commands,
                       cache->command_candidates - candidates_before);
    uint64_t finished = render_now_us();
    uint64_t elapsed = finished - started;
    cache->raster_us += elapsed;
    if (elapsed > cache->max_raster_us) cache->max_raster_us = elapsed;
    if (!cache->frame_composing) {
        if (cache->raster_slice_started_us == 0
            || finished < cache->raster_slice_started_us) {
            cache->raster_slice_started_us = started;
        }
        if (finished - cache->raster_slice_started_us >= UINT64_C(8000)) {
            (void) render_platform_cooperate(
                cache, RENDER_COOPERATE_PHASE, cache->rasterized, 0u);
            cache->raster_slice_started_us = render_now_us();
        }
    }
    tilefinch_platform_render_shell_borrow_end();
}

#ifndef __PSP__
size_t render_test_alpha_blend_mismatches(uint16_t destination,
                                          uint32_t foreground)
{
    size_t mismatches = 0;
    for (unsigned destination_alpha = 0; destination_alpha < 256u;
         destination_alpha++) {
        for (unsigned alpha = 0; alpha < 256u; alpha++) {
            uint16_t pixel = destination;
            uint8_t coverage = (uint8_t) destination_alpha;
            RasterTarget target = {
                .pixels = &pixel, .alpha = &coverage, .stride = 1,
                .width = 1, .height = 1, .right = 1, .bottom = 1,
                .blend_mode = LAYOUT_MIX_BLEND_NORMAL
            };
            blend_at_index(&target, 0, foreground, alpha);
            /* The arithmetic before the transparent/opaque shortcuts. */
            uint16_t expected_pixel;
            unsigned expected_alpha;
            if (alpha == 255u) {
                expected_pixel = rgb565(foreground);
                expected_alpha = 255u;
            } else {
                expected_alpha = alpha
                    + (destination_alpha * (255u - alpha) + 127u) / 255u;
                expected_pixel = destination_alpha == 0
                    ? rgb565(foreground)
                    : blend_rgb565(destination, foreground,
                                   expected_alpha == 0 ? 0
                                       : alpha * 255u / expected_alpha);
            }
            if (pixel != expected_pixel || coverage != expected_alpha)
                mismatches++;
        }
    }
    return mismatches;
}
#endif
