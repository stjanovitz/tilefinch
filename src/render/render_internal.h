/* The renderer: the tile cache, the software rasterizer and the frame
   it composes (tilefinch/render.h).

   src/render.c                the decoded, held and scaled image caches,
                               tiles and slots, frame composition, frame
                               and idle work, layout sync and the cache's
                               lifetime; includes frame_damage.inc
                               (library display builds)
   src/render/
     render_raster.c           pixel primitives, glyphs
                               (glyph_raster.inc), images, gradients,
                               shadows, strokes, render_rasterize_command()
                               and render_rasterize_tile()
     render_overlays.c         overflow clips and their cache, overflow,
                               fixed and sticky layers, focus outlines and
                               the find highlight
     render_canvas.c           canvas fast frames and the overlay they
                               retain; includes canvas_setup_validation.inc

   Private to these files: nothing outside the owner includes this
   header. */
#ifndef TILEFINCH_RENDER_INTERNAL_H
#define TILEFINCH_RENDER_INTERNAL_H

#include "tilefinch/render.h"
#include "clip_shape.h"
#include "sdk_turn.h"
#include "tilefinch/integer_math.h"
#include "tilefinch/pixel_math.h"
#include "tilefinch/platform.h"
#include "tilefinch/view_limits.h"
#include "tilefinch/work_vector.h"
#include "tilefinch_test_faults.h"
#include "diagnostic_trace.h"
#include "image_decode_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#if defined(__PSP__)
#include "tilefinch/psp_display.h"
#endif
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
#include <pspkernel.h>
#endif

#ifdef TILEFINCH_LIBRARY_DISPLAY
#include "frame_damage.h"
#endif

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_RENDER, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_RENDER, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_RENDER, (p), (s))
#define budget_alloc_array(b, n, s) budget_alloc_array_category((b), BUDGET_CATEGORY_RENDER, (n), (s))
#define budget_realloc_array(b, p, n, s) budget_realloc_array_category((b), BUDGET_CATEGORY_RENDER, (p), (n), (s))

/* A frame-local hint for the allocation-free overflow path. It never
   outlives the immutable composition pass or substitutes partial answers. */
enum { OVERFLOW_FALLBACK_ORIGINS = 16, OVERFLOW_FALLBACK_CLIPS = 64 };
typedef struct {
    LayoutPositionedClipIndex positioned;
    struct { const LayoutNodeBox *box; int x, y; } origins[OVERFLOW_FALLBACK_ORIGINS];
    /* Reuse the same storage for a bitmap prefix when the index fills. */
    uint32_t clips[OVERFLOW_FALLBACK_CLIPS];
    size_t clip_count;
    size_t origin_count, origin_next;
    bool clips_complete;
    bool prepared;
} OverflowFallback;
_Static_assert(sizeof(OverflowFallback) <= 1024u,
               "overflow fallback hints must stay small and stack bounded");
#if defined(__PSP__)
_Static_assert(sizeof(OverflowFallback) <= 768u,
               "overflow fallback hints must fit the PSP stack allowance");
#endif

typedef struct {
    int x;
    int y;
    int width;
    int height;
    int radius;
    /* The outline `radius` names, if it names one. */
    const ClipShapePolygon *polygon;
} RoundedClip;

#define MAXIMUM_ROUNDED_CLIPS 16

typedef struct {
    uint16_t *pixels;
    uint8_t *alpha;
    size_t stride;
    int origin_x;
    int origin_y;
    int width;
    int height;
    int left;
    int top;
    int right;
    int bottom;
    const RoundedClip *rounded_clips;
    size_t rounded_clip_count;
    /* Which stretch of a row the first clip with several shows, from 1; 0
       shows their hull. */
    uint16_t clip_run;
    uint8_t blend_mode;
    /* The command's `filter`, or NULL. */
    const struct RasterColorFilter *color_filter;
    uint8_t forced_dark_role;
    bool forced_dark;
    /* The masks among the clips are seen to outside. */
    bool unmasked;
    bool resolved_color_valid;
    uint32_t resolved_color_source;
    uint32_t resolved_color_value;
} RasterTarget;

typedef struct {
    uint32_t box_index;
    int visual_x;
    int visual_y;
    int rounded_ordinal;
} OverflowClipBox;

/* The geometry of a run of consecutive overflow-flagged commands
   [command_index, command_end) that the same clip boxes apply to, so it is
   the same for each of them at every scroll offset. */
typedef struct {
    uint32_t command_index;
    uint32_t command_end;
    int dx;
    int dy;
    int clip_left;
    int clip_top;
    int clip_right;
    int clip_bottom;
    uint64_t rounded_mask;
    bool found;
} OverflowGeometry;

struct RenderOverflowCache {
    uint64_t layout_generation;
    uint32_t *parent_indices;
    int *scroll_values;
    OverflowClipBox *clip_boxes;
    size_t clip_count;
    OverflowGeometry *geometry;
    size_t geometry_count;
    uint32_t rounded_clip_indices[64];
    size_t rounded_count;
    /* Positioned boxes of this layout, for clip-escape checks made while a
       frame is painted (stuck sticky commands). */
    LayoutPositionedClipIndex positioned;
    bool prepared;
    /* The scroll state scroll_values were last checked against, when it has
       a name: tiles call prepare once each, and an unchanged generation
       spares them the walk over every box. */
    const LayoutDocument *checked_layout;
    uint32_t checked_generation;
};

#define RENDER_OVERFLOW_SIGNATURE_EMPTY UINT64_C(14695981039346656037)

/* Render yields to the frontend at two cadences, both outside frame
   composition (which overwrites the incumbent buffer and cannot yield).
   render_rasterize_tile yields after a tile once 8 ms of tile raster has
   accumulated since its last yield, which keeps a long first frame (the
   load preview's is ~0.1 s on the PSP) responsive without a clock read per
   command. render_prepare_checkpoint yields every 128 command visits,
   inside a tile's command loop and in render_build_fixed_cache, so one expensive
   tile or fixed-layer pass cannot run unbroken until the tile ends.
   Neither aborts the frame: a cancel request persists to the caller's next
   checkpoint. */
#define RENDER_COOPERATE_PHASE "render-prepare"

typedef struct {
    int value;
    int quotient;
    int remainder;
    int denominator;
    int error;
} ScaleStepper;

#ifdef TILEFINCH_LIBRARY_DISPLAY
/* Consecutive frame rows written over the same columns, marked as one
   rectangle. */
typedef struct {
    int left, right, top, bottom;
} DamageSpanRun;
#endif

/* src/render.c: image caches, tiles, frame composition and layout sync */
bool render_layout_has_css_backdrop_filter(const LayoutDocument *layout);
bool tile_cache_stage_layout(TileCache *cache,
                             const LayoutDocument *layout,
                             LayoutDocument *visual);
void tile_cache_commit_layout(TileCache *cache,
                              const LayoutDocument *layout,
                              LayoutDocument *visual, bool retain_fixed);
/* Whether a picture that keeps its ratio is stretched over a box of another
   shape, and so lies in its middle. */
bool render_image_letterboxed(const DrawCommand *command, int box_width,
                              int box_height);
const unsigned char *render_image_pixels_for_command(
    TileCache *cache, const ImageResource *image, const DrawCommand *command,
    int *pixel_width, int *pixel_height,
    unsigned char **temporary_decoded, bool *grayscale, bool *rgb565);
#ifdef TILEFINCH_LIBRARY_DISPLAY
void render_damage_ink(const TileCache *cache, int64_t left, int64_t top,
                       int64_t right, int64_t bottom);
void render_damage_ink_command(const TileCache *cache, const DrawCommand *command,
                               int left, int top, int right, int bottom,
                               int origin_y);
void render_damage_span_flush(const TileCache *cache, DamageSpanRun *run);
void render_damage_span(const TileCache *cache, DamageSpanRun *run, int left,
                        int right, int y);
void render_damage_fixed_blit(const TileCache *cache);
bool render_damage_parked_at(const TileCache *cache, int screen_x, int screen_y);
void render_damage_fixed_changed(TileCache *cache);
void render_damage_rastered(const TileCache *cache, const RenderTile *tile);
void render_damage_compose_begin(TileCache *cache, const uint16_t *frame,
                                 int scroll_y, int viewport_width,
                                 int viewport_height, TfComposeKind kind,
                                 bool fixed_blit);
void render_damage_compose_end(TileCache *cache, const uint16_t *frame,
                               bool ok, TfComposeKind kind);
void render_damage_untracked_write(TileCache *cache);
#endif

/* src/render/render_raster.c: the rasterizer */
void render_rasterize_tile(TileCache *cache, RenderTile *tile);
bool render_raster_target_span(const RasterTarget *target, int y, int x0,
                               int x1, int *span_x0, int *span_x1,
                               size_t *row_index, bool *rounded);
void render_glyph_cache_clear(TileCache *cache, bool count_evictions);
void render_image_linear_pixel(const unsigned char *pixels, int width,
                               int height, int fx, int fy, unsigned char output[4]);
void render_rasterize_command(TileCache *cache, RasterTarget *target,
                              const DrawCommand *command);

/* src/render/render_overlays.c: overflow clips and overlay layers */
void render_sticky_cache_clear(TileCache *cache);
void render_paint_overflow_command(TileCache *cache, uint16_t *frame,
                                   size_t index, int scroll_y,
                                   int viewport_width, int viewport_height,
                                   OverflowFallback *fallback);
void render_paint_overlay_command(TileCache *cache, uint16_t *frame,
                                  const DrawCommand *command,
                                  int scroll_y, int viewport_width,
                                  int viewport_height);
void render_overlay_index_release(TileCache *cache);
bool render_fixed_cache_composition_order(const LayoutDocument *layout,
                                          bool *bounded_first);
bool render_fixed_cache_image_witness(TileCache *cache,
                                      const LayoutDocument *layout, bool store);
bool render_build_fixed_cache(TileCache *cache, int viewport_width,
                              int viewport_height);
bool render_fixed_cache_patch(TileCache *cache, int left, int top,
                              int right, int bottom);
void render_paint_cached_fixed_overlays(TileCache *cache, uint16_t *frame,
                                        int viewport_width,
                                        int viewport_height);
void render_paint_sticky_overlays(TileCache *cache, uint16_t *frame,
                                  int scroll_y, int viewport_width,
                                  int viewport_height, size_t first_order);
void render_paint_layers(TileCache *cache, uint16_t *frame, int scroll_y,
                         int viewport_width, int viewport_height,
                         bool fixed_cached);
bool render_overflow_command_geometry_moved(const LayoutDocument *layout,
                                            size_t index, int *dx, int *dy,
                                            int *clip_left, int *clip_top,
                                            int *clip_right, int *clip_bottom,
                                            OverflowFallback *fallback,
                                            const StickyMove *sticky);
size_t render_overflow_rounded_clips_moved(const LayoutDocument *layout,
                                           size_t index, RoundedClip *clips,
                                           size_t capacity, OverflowFallback *fallback,
                                           const StickyMove *sticky);
void render_overflow_cache_destroy(TileCache *cache);
bool render_overflow_cache_prepare(TileCache *cache);
size_t render_overflow_cached_rounded_clips(const TileCache *cache,
                                            size_t command_index,
                                            RoundedClip *clips,
                                            size_t capacity);

/* src/render/render_canvas.c: canvas fast frames */
void render_canvas_overlay_cache_clear(TileCache *cache);

static inline int render_saturating_add_int(int left, int right)
{
    int64_t sum = (int64_t) left + right;
    return sum > INT_MAX ? INT_MAX : (sum < INT_MIN ? INT_MIN : (int) sum);
}

static inline int render_saturating_subtract_int(int left, int right)
{
    int64_t difference = (int64_t) left - right;
    return difference > INT_MAX ? INT_MAX
        : (difference < INT_MIN ? INT_MIN : (int) difference);
}

static inline uint64_t render_now_us(void)
{
    return tilefinch_platform_monotonic_time_us();
}

static inline uint16_t rgb565(uint32_t color)
{
    return tilefinch_rgb565_pack_u8(
        (color >> 16) & 0xffu, (color >> 8) & 0xffu, color & 0xffu);
}

static inline bool intersects(const DrawCommand *command, int left, int top,
                       int right, int bottom)
{
    int shadow_blur = draw_command_text_shadow_blur(command);
    int64_t command_left = (int64_t) command->x - shadow_blur;
    int64_t command_right = (int64_t) command->x + command->width
                            + shadow_blur;
    int64_t command_top = (int64_t) command->y - shadow_blur;
    int64_t command_bottom = (int64_t) command->y + command->height
                             + shadow_blur;
    if (command->type == DRAW_TEXT
        && (command->image_fit & LAYOUT_TEXT_DECORATION_UNDERLINE) != 0
        && draw_command_text_underline_offset(command, NULL)) {
        /* Explicit underlines are ink overflow.  Exact indexing uses the
           selected font metrics in layout.c; this font-independent cull is
           intentionally conservative for fixed/overflow copies. */
        int extent = command->font_size;
        if (extent < 0) extent = 0;
        if (extent > TILEFINCH_FONT_RASTER_PIXEL_LIMIT) {
            extent = TILEFINCH_FONT_RASTER_PIXEL_LIMIT;
        }
        extent += 17;
        command_top -= extent;
        command_bottom += extent;
    }
    return command_left < right
           && command_right > left
           && command_top < bottom
           && command_bottom > top;
}

static inline bool command_in_overflow(const LayoutDocument *layout, size_t index)
{
    for (size_t i = 0; i < layout->node_box_count; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        if ((box->clips_x || box->clips_y)
            && index >= box->scroll_command_start
            && index < box->scroll_command_end) return true;
    }
    return false;
}

/* The command box clamped to the target. command->x and command->width are
   retained-layout coordinates with no bound of their own, so the far edge
   is widened before comparison and narrowed only once it is known to sit
   inside the int-bounded target. An empty result has x1 <= x0 or y1 <= y0. */
static inline void raster_command_bounds(const RasterTarget *target,
                                         const DrawCommand *command,
                                         int *x0, int *y0, int *x1, int *y1)
{
    int64_t right = (int64_t) command->x + command->width;
    int64_t bottom = (int64_t) command->y + command->height;
    *x0 = command->x > target->left ? command->x : target->left;
    *y0 = command->y > target->top ? command->y : target->top;
    *x1 = right < target->right ? (int) right : target->right;
    *y1 = bottom < target->bottom ? (int) bottom : target->bottom;
}

static inline bool render_platform_cooperate(TileCache *cache, const char *phase,
                                      size_t work, unsigned boundary)
{
    /* A frontend may present the incumbent here, but must not reenter the
       render/scroll API against the shell whose accelerator is being built. */
    bool previous = cache->preparation_polling;
    cache->preparation_polling = true;
    bool continued = tilefinch_platform_cooperate_at(
        phase, work, boundary | TILEFINCH_COOPERATE_RENDER_SHELL_BORROWED);
    cache->preparation_polling = previous;
    return continued;
}

static inline void render_prepare_checkpoint(TileCache *cache)
{
    if (cache->frame_composing) return;
    if ((++cache->preparation_visits & 127u) != 0) return;
    (void) render_platform_cooperate(cache, RENDER_COOPERATE_PHASE,
                                     cache->preparation_visits, 0u);
}

static inline size_t overflow_geometry_lower_bound(
    const struct RenderOverflowCache *overflow, size_t command_index)
{
    size_t low = 0, high = overflow->geometry_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        if (overflow->geometry[middle].command_index < command_index) {
            low = middle + 1u;
        } else {
            high = middle;
        }
    }
    return low;
}

static inline const OverflowGeometry *overflow_cached_geometry(
    const TileCache *cache, size_t command_index)
{
    const struct RenderOverflowCache *overflow = cache->overflow_cache;
    if (overflow == NULL || !overflow->prepared) return NULL;
    size_t at = overflow_geometry_lower_bound(overflow, command_index);
    if (at < overflow->geometry_count
        && overflow->geometry[at].command_index == command_index)
        return &overflow->geometry[at];
    /* Inside the run before: every command of a run is flagged. */
    if (at == 0 || overflow->geometry[at - 1u].command_end <= command_index)
        return NULL;
    return &overflow->geometry[at - 1u];
}

/* The per-frame stream (overflow-clipped content, and late-positioned
   commands that must paint after it) is static while no overflow box is
   scrolled: it then paints identically into tiles, after their ordinary
   content, and the composed frame no longer re-rasterizes it. Any scrolled
   box returns the whole stream to the per-frame path. */
static inline bool overflow_stream_static(const TileCache *cache)
{
    return cache->overflow_static_active && cache->overflow_cache != NULL
        && cache->overflow_cache->prepared
        && cache->layout->command_flags != NULL
        && cache->layout->spatial_band_offsets != NULL
        && cache->overflow_scroll_signature == RENDER_OVERFLOW_SIGNATURE_EMPTY;
}

static inline uint32_t blend_rgb888(uint16_t destination, uint32_t foreground,
                             unsigned alpha)
{
    unsigned dr = tilefinch_rgb5_to_u8(
        tilefinch_rgb565_red_code(destination));
    unsigned dg = tilefinch_rgb6_to_u8(
        tilefinch_rgb565_green_code(destination));
    unsigned db = tilefinch_rgb5_to_u8(
        tilefinch_rgb565_blue_code(destination));
    unsigned sr = (foreground >> 16) & 0xffu;
    unsigned sg = (foreground >> 8) & 0xffu;
    unsigned sb = foreground & 0xffu;
    unsigned inverse = 255u - alpha;
    return (tilefinch_div255_u16(sr * alpha + dr * inverse + 127u) << 16)
        | (tilefinch_div255_u16(sg * alpha + dg * inverse + 127u) << 8)
        | tilefinch_div255_u16(sb * alpha + db * inverse + 127u);
}

static inline uint16_t blend_rgb565(uint16_t destination, uint32_t foreground,
                             unsigned alpha)
{
    uint32_t result = blend_rgb888(destination, foreground, alpha);
    return tilefinch_rgb565_round_u8(
        result >> 16, (result >> 8) & 0xffu, result & 0xffu);
}

static inline ScaleStepper scale_stepper(int position, int numerator,
                                  int denominator)
{
    int product = 0;
#if defined(__GNUC__) || defined(__clang__)
    if (!__builtin_mul_overflow(position, numerator, &product)) {
        return (ScaleStepper) {
            .value = product / denominator,
            .quotient = numerator / denominator,
            .remainder = numerator % denominator,
            .denominator = denominator,
            .error = product % denominator
        };
    }
#endif
    int64_t wide_product = (int64_t) position * numerator;
    ScaleStepper stepper = {
        .value = (int) (wide_product / denominator),
        .quotient = numerator / denominator,
        .remainder = numerator % denominator,
        .denominator = denominator,
        .error = (int) (wide_product % denominator)
    };
    return stepper;
}

static inline void scale_stepper_advance(ScaleStepper *stepper)
{
    stepper->value += stepper->quotient;
    stepper->error += stepper->remainder;
    if (stepper->error >= stepper->denominator) {
        stepper->error -= stepper->denominator;
        stepper->value++;
    }
}

/* Only immutable shared bodies have a lifetime identity. Raw buffers keep
   their existing within-layout cache, but are evicted at replacement. */
static inline uint64_t image_cache_serial(const TileCache *cache,
                                   const ImageResource *image)
{
    const BrowserSharedBody *body = image->pixels != NULL
        ? image->pixel_body : image->encoded_body;
    return !image->is_canvas && body != NULL && body->budget == cache->budget
        ? body->serial : 0;
}

/* Frees the held decode unless a command paints from it; returns the bytes
   the Budget got back. Every paint decision that could decode, or that
   reads how much Budget is free, calls this first, so the pass decides
   exactly as one that never held a decode. */
static inline size_t held_image_release(TileCache *cache)
{
    HeldImageDecode *held = &cache->held_image;
    if (!held->valid || held->borrowed) return 0;
    size_t before = cache->budget->current;
    image_resource_free_decoded(cache->budget, held->pixels);
    memset(held, 0, sizeof(*held));
    return before - cache->budget->current;
}

/* A command has finished painting `pixels`: its temporary decode is freed
   and the held decode may be released again. */
static inline void image_command_done(TileCache *cache, const unsigned char *pixels,
                               unsigned char *temporary)
{
    image_resource_free_decoded(cache->budget, temporary);
    if (cache->held_image.valid && pixels == cache->held_image.pixels)
        cache->held_image.borrowed = false;
}

/* Pixel-center mapping, stepped without a division in the pixel loop. */
static inline ScaleStepper image_linear_stepper(int position, int source, int target)
{
    ScaleStepper step = scale_stepper(position * 2 + 1, source * 128, target);
    step.value -= 128;
    step.quotient = source * 256 / target;
    step.remainder = source * 256 % target;
    return step;
}

static inline bool overflow_command_geometry(const LayoutDocument *layout,
                                      size_t index, int *dx, int *dy,
                                      int *clip_left, int *clip_top,
                                      int *clip_right, int *clip_bottom,
                                      OverflowFallback *fallback)
{
    return render_overflow_command_geometry_moved(layout, index, dx, dy,
        clip_left, clip_top, clip_right, clip_bottom, fallback, NULL);
}

static inline size_t overflow_rounded_clips(const LayoutDocument *layout,
                                     size_t index, RoundedClip *clips,
                                     size_t capacity, OverflowFallback *fallback)
{
    return render_overflow_rounded_clips_moved(layout, index, clips, capacity,
                                       fallback, NULL);
}

static inline void paint_scroll_indicator(const TileCache *cache, uint16_t *frame,
                                   int scroll_y, int viewport_width,
                                   int viewport_height)
{
    if (scroll_y <= 0 || cache->layout->height <= viewport_height
        || viewport_width < 8 || viewport_height < 20) return;
    int thumb_height = viewport_height * viewport_height
                       / cache->layout->height;
    if (thumb_height < 20) thumb_height = 20;
    if (thumb_height > viewport_height) thumb_height = viewport_height;
    int maximum_scroll = cache->layout->height - viewport_height;
    int max_thumb_y = viewport_height - thumb_height;
    int64_t thumb_y64 = (int64_t) scroll_y * (int64_t) max_thumb_y
                        / (int64_t) maximum_scroll;
    if (thumb_y64 < 0) thumb_y64 = 0;
    if (thumb_y64 > max_thumb_y) thumb_y64 = max_thumb_y;
    int thumb_y = (int) thumb_y64;
    int thumb_x = viewport_width - 8;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_ink(cache, thumb_x, thumb_y, thumb_x + 7,
               (int64_t) thumb_y + thumb_height);
#endif
    uint16_t color = rgb565(0x888888);
    for (int y = 0; y < thumb_height; y++) {
        for (int x = 0; x < 7; x++) {
            if ((y == 0 || y == thumb_height - 1) && (x < 2 || x > 4)) {
                continue;
            }
            frame[(size_t) (thumb_y + y) * viewport_width
                  + thumb_x + x] = color;
        }
    }
}

#endif
