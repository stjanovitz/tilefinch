#include "tilefinch/render.h"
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
#if defined(PSP) && defined(TILEFINCH_PSP_VALIDATION_LOG)
#include <pspkernel.h>
#endif

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_RENDER, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_RENDER, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_RENDER, (p), (s))

enum { RENDER_GRADIENT_CACHE_ENTRIES = 2 };

static void canvas_overlay_cache_clear(TileCache *cache);
static void canvas_overlay_blend_unplan(TileCache *cache);

static int render_saturating_add_int(int left, int right)
{
    int64_t sum = (int64_t) left + right;
    return sum > INT_MAX ? INT_MAX : (sum < INT_MIN ? INT_MIN : (int) sum);
}

static int render_saturating_subtract_int(int left, int right)
{
    int64_t difference = (int64_t) left - right;
    return difference > INT_MAX ? INT_MAX
        : (difference < INT_MIN ? INT_MIN : (int) difference);
}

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
    uint32_t lut[256];
} RenderGradientCacheEntry;

struct RenderGradientCache {
    uint64_t clock;
    RenderGradientCacheEntry entries[RENDER_GRADIENT_CACHE_ENTRIES];
};

static void overlay_index_release(TileCache *cache);
#include "render/raster_primitives.inc"
#include "render/glyph_raster.inc"
#include "render/visual_raster.inc"
#ifdef TILEFINCH_LIBRARY_DISPLAY
#include "frame_damage.h"
#include "render/frame_damage.inc"
#endif

/* Rasterizes a moved copy of layout->commands[source]. */
static void rasterize_command_copy(TileCache *cache, RasterTarget *target,
                                   const DrawCommand *copy, size_t source)
{
    cache->raster_copy_source = source + 1u;
    rasterize_command(cache, target, copy);
    cache->raster_copy_source = 0;
}

static void rasterize_tile(TileCache *cache, RenderTile *tile)
{
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_rastered(cache, tile);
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
        (void) overflow_cache_prepare(cache);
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
                    rasterize_command(cache, &target,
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
                clipped.rounded_clip_count = overflow_cached_rounded_clips(
                    cache, index, rounded_clips, MAXIMUM_ROUNDED_CLIPS);
                rasterize_command(cache, &clipped,
                                  &cache->layout->commands[index]);
                continue;
            }
            cache->command_candidates++;
            rasterize_command(cache, &target,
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
            rasterize_command(cache, &target, &cache->layout->commands[i]);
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

/* Slots beyond the base hold speculative paint-ahead; admit one only while
   the page keeps this much budget headroom. */
#define RENDER_TILE_OPTIONAL_RESERVE (2u * 1024u * 1024u)

/* The tile in slot `index`, allocating it when empty. NULL when the slot is
   empty and may not be filled now (allocation or optional-headroom refusal);
   callers then fall back to evicting a resident tile. */
static RenderTile *tile_slot(TileCache *cache, size_t index)
{
    RenderTile *tile = cache->tiles[index];
    if (tile != NULL) return tile;
    /* A held decode yields first, as it would have been freed already. */
    if (index >= RENDER_TILE_BASE_CAPACITY
        && budget_pressure_required(cache->budget, sizeof(*tile),
                                    RENDER_TILE_OPTIONAL_RESERVE)
        && (held_image_release(cache) == 0
            || budget_pressure_required(cache->budget, sizeof(*tile),
                                        RENDER_TILE_OPTIONAL_RESERVE))) {
        return NULL;
    }
    tile = budget_malloc(cache->budget, sizeof(*tile));
    if (tile == NULL) return NULL;
    tile->valid = false;
    cache->tiles[index] = tile;
    cache->tiles_allocated++;
    return tile;
}

static RenderTile *find_tile(TileCache *cache, int tile_x, int tile_y)
{
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile != NULL && tile->valid && tile->tile_x == tile_x
            && tile->tile_y == tile_y
            && tile->overflow_generation == cache->overflow_tile_generation) {
            return tile;
        }
    }
    return NULL;
}

static RenderTile *tile_victim(TileCache *cache)
{
    RenderTile *victim = NULL;
    bool slots_refused = false;
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile == NULL) {
            if (slots_refused) continue;
            tile = tile_slot(cache, i);
            if (tile != NULL) return tile;
            slots_refused = true;
            continue;
        }
        if (!tile->valid) return tile;
        if (victim == NULL || tile->last_used < victim->last_used) victim = tile;
    }
    return victim;
}

static bool tile_frame_ordinal(const RenderTile *tile, int first_tx,
                               int first_ty, size_t columns, size_t rows,
                               size_t *ordinal)
{
    if (tile == NULL || !tile->valid || tile->tile_x < first_tx
        || tile->tile_y < first_ty
        || (size_t) (tile->tile_x - first_tx) >= columns
        || (size_t) (tile->tile_y - first_ty) >= rows) return false;
    *ordinal = (size_t) (tile->tile_y - first_ty) * columns
               + (size_t) (tile->tile_x - first_tx);
    return true;
}

static RenderTile *tile_victim_outside_set(TileCache *cache,
                                           uint64_t desired,
                                           int first_tx, int first_ty,
                                           size_t columns, size_t rows)
{
    RenderTile *victim = NULL;
    bool slots_refused = false;
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile == NULL) {
            if (slots_refused) continue;
            tile = tile_slot(cache, i);
            if (tile != NULL) return tile;
            slots_refused = true;
            continue;
        }
        if (!tile->valid) return tile;
        size_t ordinal = 0;
        bool wanted = tile_frame_ordinal(tile, first_tx, first_ty, columns,
                                         rows, &ordinal)
                      && (desired & (UINT64_C(1) << ordinal)) != 0;
        if (wanted) continue;
        if (victim == NULL || tile->last_used < victim->last_used) victim = tile;
    }
    return victim != NULL ? victim : tile_victim(cache);
}

static RenderTile *render_tile_miss(TileCache *cache, int tile_x, int tile_y,
                                    RenderTile *victim, bool count_miss)
{
    if (count_miss) cache->misses++;
    if (victim == NULL) victim = tile_victim(cache);
    if (victim == NULL) return NULL;
    if (victim->valid) cache->evictions++;
    victim->valid = true;
    victim->tile_x = tile_x;
    victim->tile_y = tile_y;
    victim->last_used = ++cache->clock;
    rasterize_tile(cache, victim);
    return victim;
}

static RenderTile *ensure_tile(TileCache *cache, int tile_x, int tile_y)
{
    RenderTile *tile = find_tile(cache, tile_x, tile_y);
    if (tile != NULL) {
        cache->hits++;
        tile->last_used = ++cache->clock;
        return tile;
    }
    cache->misses++;
    return render_tile_miss(cache, tile_x, tile_y, NULL, false);
}

static bool tile_cache_prepare_layout(TileCache *cache,
                                      const LayoutDocument *layout)
{
    cache->source_layout = layout;
    cache->scroll_synced_layout = NULL;
    cache->overflow_scroll_layout = NULL;
    if (viewport_context_is_scaled(&layout->viewport)) {
        if (!layout_clone_visual(&cache->visual_layout, layout)) return false;
        cache->layout = &cache->visual_layout;
        cache->owns_visual_layout = true;
    } else {
        cache->layout = layout;
        cache->owns_visual_layout = false;
    }
    return true;
}

static void tile_cache_release_visual_layout(TileCache *cache)
{
    if (cache->owns_visual_layout) layout_destroy(&cache->visual_layout);
    cache->owns_visual_layout = false;
    cache->layout = NULL;
    cache->source_layout = NULL;
}

static void tile_cache_sync_visual_scroll(TileCache *cache)
{
    if (cache == NULL || !cache->owns_visual_layout
        || cache->source_layout == NULL) return;
    if (cache->scroll_synced_layout == cache->source_layout
        && cache->scroll_synced_generation
               == cache->source_layout->scroll_generation) return;
    cache->scroll_synced_layout = cache->source_layout;
    cache->scroll_synced_generation = cache->source_layout->scroll_generation;
    size_t count = cache->source_layout->node_box_count;
    if (count > cache->visual_layout.node_box_count) {
        count = cache->visual_layout.node_box_count;
    }
    for (size_t i = 0; i < count; i++) {
        cache->visual_layout.node_boxes[i].scroll_x = viewport_css_to_device(
            &cache->source_layout->viewport,
            cache->source_layout->node_boxes[i].scroll_x);
        cache->visual_layout.node_boxes[i].scroll_y = viewport_css_to_device(
            &cache->source_layout->viewport,
            cache->source_layout->node_boxes[i].scroll_y);
    }
}

bool tile_cache_init(TileCache *cache, Budget *budget,
                     const LayoutDocument *layout, size_t tile_capacity)
{
    if (cache == NULL || budget == NULL || layout == NULL || tile_capacity == 0) {
        return false;
    }
    memset(cache, 0, sizeof(*cache));
    cache->budget = budget;
    cache->retain_layout_rasters =
        tilefinch_lab_getenv("TILEFINCH_DISABLE_LAYOUT_RASTER_RETENTION") == NULL;
    if (!tile_cache_prepare_layout(cache, layout)) {
        memset(cache, 0, sizeof(*cache));
        return false;
    }
    cache->tiles = budget_calloc(budget, tile_capacity, sizeof(*cache->tiles));
    cache->tiles_allocated = 0;
    cache->overflow_scroll_signature = RENDER_OVERFLOW_SIGNATURE_EMPTY;
    if (cache->tiles == NULL) {
        tile_cache_release_visual_layout(cache);
        memset(cache, 0, sizeof(*cache));
        return false;
    }
    cache->tile_capacity = tile_capacity;
    /* The base screen is reserved up front, so a later allocation failure
       can never take away a tile the visible frame depends on. */
    size_t base = tile_capacity < RENDER_TILE_BASE_CAPACITY
        ? tile_capacity : RENDER_TILE_BASE_CAPACITY;
    for (size_t i = 0; i < base; i++) {
        if (tile_slot(cache, i) == NULL) {
            for (size_t j = 0; j < i; j++) budget_free(budget, cache->tiles[j]);
            budget_free(budget, cache->tiles);
            tile_cache_release_visual_layout(cache);
            memset(cache, 0, sizeof(*cache));
            return false;
        }
    }
    cache->idle_glyph_warming_disabled =
        tilefinch_lab_getenv("TILEFINCH_ENABLE_IDLE_GLYPH_WARM") == NULL;
    cache->glyph_cache = budget_calloc(
        budget, TILEFINCH_GLYPH_CACHE_ENTRIES, sizeof(*cache->glyph_cache));
    if (cache->glyph_cache != NULL) {
        cache->glyph_cache_capacity = TILEFINCH_GLYPH_CACHE_ENTRIES;
    }
    return true;
}

void tile_cache_set_fast_text_raster(TileCache *cache, bool enabled)
{
    if (cache == NULL || cache->frames_rendered != 0
        || cache->glyph_cache_count != 0) {
        return;
    }
    cache->fast_text_raster = enabled;
}

void tile_cache_set_forced_dark(TileCache *cache, bool enabled)
{
    if (cache == NULL || cache->forced_dark == enabled) return;
    cache->forced_dark = enabled;
    tile_cache_invalidate_glyphs(cache);
}

void tile_cache_invalidate_glyphs(TileCache *cache)
{
    if (cache == NULL) return;
    glyph_cache_clear(cache, true);
    tile_cache_repaint_glyphs(cache);
}

static void sticky_cache_clear(TileCache *cache)
{
    if (cache == NULL) return;
    if (cache->budget != NULL) {
        budget_free(cache->budget, cache->sticky_row_last);
        budget_free(cache->budget, cache->sticky_row_first);
        budget_free(cache->budget, cache->sticky_alpha);
        budget_free(cache->budget, cache->sticky_pixels);
    }
    cache->sticky_row_last = NULL;
    cache->sticky_row_first = NULL;
    cache->sticky_alpha = NULL;
    cache->sticky_pixels = NULL;
    cache->sticky_ready = false;
    cache->sticky_cached_hash = 0;
    cache->sticky_last_hash = 0;
    cache->sticky_cache_bytes = 0;
}

void tile_cache_repaint_glyphs(TileCache *cache)
{
    if (cache == NULL) return;
    tile_cache_cancel_frame_work(cache);
    tile_cache_cancel_idle_work(cache);
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        if (cache->tiles[i] != NULL) cache->tiles[i]->valid = false;
    }
    cache->prefetch_done = false;
    cache->fixed_ready = false;
    cache->fixed_backdrop = false;
    cache->fixed_backdrop_masked = false;
    sticky_cache_clear(cache);
    canvas_overlay_cache_clear(cache);
    cache->last_frame_scroll_valid = false;
    cache->invalidations++;
}

static void paint_overflow_command(TileCache *cache, uint16_t *frame,
                                   size_t index, int scroll_y,
                                   int viewport_width, int viewport_height,
                                   OverflowFallback *fallback)
{
    int dx = 0, dy = 0, clip_left = 0, clip_top = 0;
    int clip_right = 0, clip_bottom = 0;
    const OverflowGeometry *geometry = overflow_cached_geometry(cache, index);
    if (geometry != NULL) {
        if (!geometry->found
            || geometry->clip_right <= geometry->clip_left
            || geometry->clip_bottom <= geometry->clip_top) return;
        dx = geometry->dx;
        dy = geometry->dy;
        clip_left = geometry->clip_left;
        clip_top = geometry->clip_top;
        clip_right = geometry->clip_right;
        clip_bottom = geometry->clip_bottom;
    } else if (!overflow_command_geometry(
                   cache->layout, index, &dx, &dy, &clip_left, &clip_top,
                   &clip_right, &clip_bottom, fallback)) {
        return;
    }
    DrawCommand command = cache->layout->commands[index];
    command.x += dx;
    command.y += dy;
    int visible_left = clip_left > 0 ? clip_left : 0;
    int visible_right = clip_right < viewport_width
                        ? clip_right : viewport_width;
    int visible_top = clip_top > scroll_y ? clip_top : scroll_y;
    int visible_bottom = clip_bottom < scroll_y + viewport_height
                         ? clip_bottom : scroll_y + viewport_height;
    if (visible_right <= visible_left || visible_bottom <= visible_top
        || !intersects(&command, visible_left, visible_top,
                       visible_right, visible_bottom)) return;
    /* Rounded ancestry is irrelevant when the rectangular clip already
       rejects the command, especially when the bounded cache was refused. */
    RoundedClip rounded_clips[MAXIMUM_ROUNDED_CLIPS];
    size_t rounded_clip_count = geometry != NULL
        ? overflow_cached_rounded_clips(cache, index, rounded_clips,
                                        MAXIMUM_ROUNDED_CLIPS)
        : overflow_rounded_clips(cache->layout, index, rounded_clips,
                                 MAXIMUM_ROUNDED_CLIPS, fallback);
    RasterTarget target = {
        .pixels = frame,
        .stride = (size_t) viewport_width,
        .origin_x = 0,
        .origin_y = scroll_y,
        .width = viewport_width,
        .height = viewport_height,
        .left = visible_left,
        .top = visible_top,
        .right = visible_right,
        .bottom = visible_bottom,
        .rounded_clips = rounded_clips,
        .rounded_clip_count = rounded_clip_count
    };
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_ink_command(cache, &command, visible_left, visible_top,
                       visible_right, visible_bottom, scroll_y);
#endif
    rasterize_command_copy(cache, &target, &command, index);
    cache->overflow_direct_commands++;
}

typedef struct {
    const uint32_t *orders;
    size_t at;
    size_t end;
} PaintOrderCursor;

static bool has_active_vertical_overflow_scroll(TileCache *cache)
{
    const LayoutDocument *source = cache->source_layout;
    if (source != NULL && cache->overflow_scroll_layout == source
        && cache->overflow_scroll_generation == source->scroll_generation)
        return cache->overflow_scroll_active;
    const LayoutDocument *layout = cache->layout;
    bool active = false;
    for (size_t i = 0; i < layout->node_box_count && !active; i++) {
        active = layout->node_boxes[i].clips_y
            && layout->node_boxes[i].scroll_y != 0;
    }
    cache->overflow_scroll_layout = source;
    cache->overflow_scroll_generation =
        source == NULL ? 0 : source->scroll_generation;
    cache->overflow_scroll_active = active;
    return active;
}

static void paint_overlay_command(TileCache *cache, uint16_t *frame,
                                  const DrawCommand *command,
                                  int scroll_y, int viewport_width,
                                  int viewport_height);

static void paint_overflow_commands(TileCache *cache, uint16_t *frame,
                                    int scroll_y, int viewport_width,
                                    int viewport_height)
{
    if (cache->layout->command_flags != NULL) {
        (void) overflow_cache_prepare(cache);
    }
    /* Baked into the tiles this frame copied. */
    if (overflow_stream_static(cache)) return;
    OverflowFallback fallback = {0};
    if (cache->layout->command_flags == NULL
        || cache->layout->spatial_band_offsets == NULL) {
        for (size_t order = 0; order < cache->layout->count; order++) {
            cache->command_candidates++;
            size_t index = cache->layout->paint_order_count
                           == cache->layout->count
                ? cache->layout->paint_order[order] : order;
            if (command_in_overflow(cache->layout, index)) {
                paint_overflow_command(cache, frame, index, scroll_y,
                                       viewport_width, viewport_height, &fallback);
            }
        }
        return;
    }
    PaintOrderCursor cursors[40];
    size_t cursor_count = 0;
    int first_band = scroll_y / TILEFINCH_TILE_SIZE;
    int last_band = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
    if (first_band < 0) first_band = 0;
    if (last_band >= (int) cache->layout->spatial_band_count) {
        last_band = (int) cache->layout->spatial_band_count - 1;
    }
    if (last_band - first_band + 1 > 32) {
        for (size_t order = 0; order < cache->layout->count; order++) {
            size_t index = cache->layout->paint_order[order];
            cache->command_candidates++;
            /* Fixed and sticky content paints in its own pass, never
               here (the banded path below never sees it either). */
            if (cache->layout->command_flags[index]
                & LAYOUT_COMMAND_UNTILED) continue;
            if (cache->layout->command_flags[index]
                & LAYOUT_COMMAND_OVERFLOW) {
                paint_overflow_command(cache, frame, index, scroll_y,
                                       viewport_width, viewport_height, &fallback);
            } else if (cache->layout->command_flags[index]
                       & LAYOUT_COMMAND_LATE_POSITIONED) {
                paint_overlay_command(
                    cache, frame, &cache->layout->commands[index],
                    scroll_y, viewport_width, viewport_height);
            }
        }
        return;
    }
    for (int band = first_band; band <= last_band; band++) {
        size_t start = cache->layout->spatial_band_offsets[band];
        size_t end = cache->layout->spatial_band_offsets[band + 1];
        if (start != end) cursors[cursor_count++] = (PaintOrderCursor) {
            cache->layout->spatial_band_orders, start, end};
    }
    if (cache->layout->spatial_global_count != 0) {
        cursors[cursor_count++] = (PaintOrderCursor) {
            cache->layout->spatial_global_orders, 0,
            cache->layout->spatial_global_count};
    }
    if (cache->layout->overflow_order_count != 0
        && has_active_vertical_overflow_scroll(cache)) {
        cursors[cursor_count++] = (PaintOrderCursor) {
            cache->layout->overflow_orders, 0,
            cache->layout->overflow_order_count};
    }
    /* Late-positioned commands are indexed before they are hoisted into
       the overlay pass. Unlike vertically scrolled overflow, their y/ink
       bounds do not move: the bands/global cursor already include every
       visible command in paint order. Re-merging the full late list makes
       a viewport repaint linear in an arbitrarily large offscreen context. */
    while (true) {
        uint32_t next = UINT32_MAX;
        for (size_t cursor = 0; cursor < cursor_count; cursor++) {
            if (cursors[cursor].at < cursors[cursor].end
                && cursors[cursor].orders[cursors[cursor].at] < next) {
                next = cursors[cursor].orders[cursors[cursor].at];
            }
        }
        if (next == UINT32_MAX) break;
        for (size_t cursor = 0; cursor < cursor_count; cursor++) {
            while (cursors[cursor].at < cursors[cursor].end
                   && cursors[cursor].orders[cursors[cursor].at] == next) {
                cursors[cursor].at++;
            }
        }
        size_t index = cache->layout->paint_order[next];
        cache->command_candidates++;
        if (cache->layout->command_flags[index]
            & LAYOUT_COMMAND_OVERFLOW) {
            paint_overflow_command(cache, frame, index, scroll_y,
                                   viewport_width, viewport_height, &fallback);
        } else if (cache->layout->command_flags[index]
                   & LAYOUT_COMMAND_LATE_POSITIONED) {
            paint_overlay_command(
                cache, frame, &cache->layout->commands[index],
                scroll_y, viewport_width, viewport_height);
        }
    }
}
static void paint_overlay_command(TileCache *cache, uint16_t *frame,
                                  const DrawCommand *command,
                                  int scroll_y, int viewport_width,
                                  int viewport_height)
{
    if (!intersects(command, 0, scroll_y, viewport_width,
                    scroll_y + viewport_height)) return;
    RasterTarget target = {
        .pixels = frame,
        .stride = (size_t) viewport_width,
        .origin_x = 0,
        .origin_y = scroll_y,
        .width = viewport_width,
        .height = viewport_height,
        .left = 0,
        .top = scroll_y,
        .right = viewport_width,
        .bottom = scroll_y + viewport_height
    };
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_ink_command(cache, command, 0, scroll_y, viewport_width,
                       scroll_y + viewport_height, scroll_y);
#endif
    rasterize_command(cache, &target, command);
}

void tile_cache_paint_box(TileCache *cache, const DrawCommand *box)
{
    paint_overlay_command(cache, cache->frame, box, 0,
                          cache->last_frame_viewport_width,
                          cache->last_frame_viewport_height);
}

bool tile_cache_set_frame(TileCache *cache, uint16_t *frame,
                          size_t frame_pixels)
{
    if (cache == NULL || frame == NULL || frame_pixels == 0) return false;
    if (frame != cache->frame) cache->canvas_deferred = false;
    cache->frame = frame;
    cache->frame_pixels = frame_pixels;
    return true;
}

void tile_cache_destroy(TileCache *cache)
{
    if (cache == NULL) return;
    if (cache->budget != NULL) {
        overflow_cache_destroy(cache);
        overlay_index_release(cache);
        budget_free(cache->budget, cache->gradient_cache);
        glyph_cache_clear(cache, false);
        cache->held_image.borrowed = false;
        (void) held_image_release(cache);
        scaled_image_clear(cache);
        decoded_image_clear(cache);
        canvas_overlay_cache_clear(cache);
        sticky_cache_clear(cache);
        budget_free(cache->budget, cache->fixed_row_last);
        budget_free(cache->budget, cache->fixed_row_first);
        budget_free(cache->budget, cache->fixed_alpha);
        budget_free(cache->budget, cache->fixed_pixels);
        budget_free(cache->budget, cache->frame_scratch_tile);
        budget_free(cache->budget, cache->glyph_cache);
        for (size_t i = 0; cache->tiles != NULL && i < cache->tile_capacity;
             i++) {
            budget_free(cache->budget, cache->tiles[i]);
        }
        budget_free(cache->budget, cache->tiles);
        tile_cache_release_visual_layout(cache);
    }
    memset(cache, 0, sizeof(*cache));
}

static bool fixed_screen_command(const TileCache *cache,
                                 const FixedRange *range, size_t index,
                                 int viewport_height, DrawCommand *command)
{
    if (index < range->command_start || index >= range->command_end
        || index >= cache->layout->count) return false;
    *command = cache->layout->commands[index];
    int target_y = range->from_bottom
        ? render_saturating_subtract_int(
              render_saturating_subtract_int(
                  viewport_height, range->inset), range->height)
        : range->inset;
    command->y = render_saturating_add_int(
        command->y,
        render_saturating_subtract_int(target_y, range->origin_y));
    return true;
}

/* The innermost fixed range containing a command (SIZE_MAX for none); of
   equal spans the earlier range owns it. */
static size_t fixed_command_owner(const LayoutDocument *layout,
                                  size_t command_index)
{
    size_t owner = SIZE_MAX, owner_span = SIZE_MAX;
    for (size_t i = 0; layout != NULL && i < layout->fixed_count; i++) {
        const FixedRange *range = &layout->fixed_ranges[i];
        if (command_index < range->command_start
            || command_index >= range->command_end) continue;
        size_t span = range->command_end - range->command_start;
        if (span < owner_span) {
            owner = i;
            owner_span = span;
        }
    }
    return owner;
}

/* Paint-order positions of the commands the fixed and sticky passes can
   paint: those a fixed range owns, and those flagged sticky (or, without
   command flags, inside a sticky range). Built from one walk of the paint
   order the first time a frame needs it, and released with the layout. */
typedef struct {
    uint32_t order;
    uint32_t command;
} OverlayPaintEntry;

/* Entries per list; past it (fixed or sticky content is most of the page)
   the pass walks the display list, which painting dominates anyway. */
#define RENDER_OVERLAY_INDEX_LIMIT 4096u

struct RenderOverlayIndex {
    const LayoutDocument *layout;
    size_t count;
    size_t fixed_count;
    size_t sticky_count;
    const uint32_t *paint_order;
    OverlayPaintEntry *fixed;
    size_t fixed_entries;
    OverlayPaintEntry *sticky;
    size_t sticky_entries;
    bool fixed_indexed;
    bool sticky_indexed;
};

static void overlay_index_release(TileCache *cache)
{
    if (cache == NULL || cache->overlay_index == NULL) return;
    budget_free(cache->budget, cache->overlay_index->fixed);
    budget_free(cache->budget, cache->overlay_index->sticky);
    budget_free(cache->budget, cache->overlay_index);
    cache->overlay_index = NULL;
}

static bool overlay_command_sticky(const LayoutDocument *layout,
                                   size_t command_index, size_t range_count)
{
    if (layout->command_flags != NULL)
        return (layout->command_flags[command_index]
                & LAYOUT_COMMAND_STICKY) != 0;
    for (size_t r = 0; r < range_count; r++) {
        const StickyRange *range = &layout->sticky_ranges[r];
        if (command_index >= range->command_start
            && command_index < range->command_end) return true;
    }
    return false;
}

/* The index for the current layout, or NULL when it cannot be held (the
   passes then walk the display list as before). */
static const struct RenderOverlayIndex *overlay_index_prepare(TileCache *cache)
{
    const LayoutDocument *layout = cache->layout;
    struct RenderOverlayIndex *index = cache->overlay_index;
    if (index != NULL && index->layout == layout
        && index->count == layout->count
        && index->fixed_count == layout->fixed_count
        && index->sticky_count == layout->sticky_count
        && index->paint_order == layout->paint_order) return index;
    overlay_index_release(cache);
    if (layout->count > UINT32_MAX) return NULL;
    size_t sticky_ranges = layout->sticky_count;
    if (sticky_ranges > LAYOUT_STICKY_RANGE_LIMIT)
        sticky_ranges = LAYOUT_STICKY_RANGE_LIMIT;
    /* The commands any fixed or sticky range can hold. */
    size_t low = SIZE_MAX, high = 0;
    for (size_t r = 0; r < layout->fixed_count; r++) {
        const FixedRange *range = &layout->fixed_ranges[r];
        if (range->command_start < low) low = range->command_start;
        if (range->command_end > high) high = range->command_end;
    }
    size_t sticky_low = SIZE_MAX, sticky_high = 0;
    for (size_t r = 0; r < sticky_ranges; r++) {
        const StickyRange *range = &layout->sticky_ranges[r];
        if (range->command_start < sticky_low)
            sticky_low = range->command_start;
        if (range->command_end > sticky_high)
            sticky_high = range->command_end;
    }
    bool flagged = layout->command_flags != NULL;
    bool ordered = layout->paint_order_count == layout->count;
    size_t fixed_entries = 0, sticky_entries = 0;
    for (size_t pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            index = budget_calloc(cache->budget, 1, sizeof(*index));
            if (index == NULL) return NULL;
            index->fixed_indexed = fixed_entries <= RENDER_OVERLAY_INDEX_LIMIT;
            index->sticky_indexed =
                sticky_entries <= RENDER_OVERLAY_INDEX_LIMIT;
            if (!index->fixed_indexed) fixed_entries = 0;
            if (!index->sticky_indexed) sticky_entries = 0;
            index->fixed = fixed_entries == 0 ? NULL : budget_malloc(
                cache->budget, fixed_entries * sizeof(*index->fixed));
            index->sticky = sticky_entries == 0 ? NULL : budget_malloc(
                cache->budget, sticky_entries * sizeof(*index->sticky));
            cache->overlay_index = index;
            if ((fixed_entries != 0 && index->fixed == NULL)
                || (sticky_entries != 0 && index->sticky == NULL)) {
                overlay_index_release(cache);
                return NULL;
            }
        }
        size_t fixed_at = 0, sticky_at = 0;
        for (size_t order = 0; order < layout->count; order++) {
            render_prepare_checkpoint(cache);
            size_t i = ordered ? layout->paint_order[order] : order;
            if ((pass == 0 || index->fixed_indexed)
                && i >= low && i < high
                && fixed_command_owner(layout, i) != SIZE_MAX) {
                if (pass == 1) index->fixed[fixed_at] = (OverlayPaintEntry) {
                    (uint32_t) order, (uint32_t) i };
                fixed_at++;
            }
            if ((pass == 0 || index->sticky_indexed)
                && sticky_ranges != 0
                && (flagged || (i >= sticky_low && i < sticky_high))
                && overlay_command_sticky(layout, i, sticky_ranges)) {
                if (pass == 1) index->sticky[sticky_at] = (OverlayPaintEntry) {
                    (uint32_t) order, (uint32_t) i };
                sticky_at++;
            }
        }
        fixed_entries = fixed_at;
        sticky_entries = sticky_at;
    }
    index->layout = layout;
    index->count = layout->count;
    index->fixed_count = layout->fixed_count;
    index->sticky_count = layout->sticky_count;
    index->paint_order = layout->paint_order;
    index->fixed_entries = fixed_entries;
    index->sticky_entries = sticky_entries;
    cache->overlay_index_builds++;
    return index;
}

typedef struct {
    DrawCommand command;
    int clip_left;
    int clip_top;
    int clip_right;
    int clip_bottom;
    RoundedClip rounded_clips[MAXIMUM_ROUNDED_CLIPS];
    size_t rounded_clip_count;
} FixedScreenCommand;

static bool fixed_screen_command_geometry(
    TileCache *cache, const FixedRange *range, size_t index,
    int viewport_width, int viewport_height, FixedScreenCommand *fixed)
{
    if (fixed == NULL || !fixed_screen_command(
            cache, range, index, viewport_height, &fixed->command)) {
        return false;
    }
    fixed->clip_left = 0;
    fixed->clip_top = 0;
    fixed->clip_right = viewport_width;
    fixed->clip_bottom = viewport_height;
    fixed->rounded_clip_count = 0;
    if (cache->layout->command_flags == NULL
        || !(cache->layout->command_flags[index]
             & LAYOUT_COMMAND_OVERFLOW)) {
        return intersects(&fixed->command, 0, 0,
                          viewport_width, viewport_height);
    }

    int dx = 0, dy = 0, clip_left = 0, clip_top = 0;
    int clip_right = 0, clip_bottom = 0;
    const OverflowGeometry *geometry = overflow_cached_geometry(cache, index);
    if (geometry != NULL) {
        if (!geometry->found
            || geometry->clip_right <= geometry->clip_left
            || geometry->clip_bottom <= geometry->clip_top) return false;
        dx = geometry->dx;
        dy = geometry->dy;
        clip_left = geometry->clip_left;
        clip_top = geometry->clip_top;
        clip_right = geometry->clip_right;
        clip_bottom = geometry->clip_bottom;
        fixed->rounded_clip_count = overflow_cached_rounded_clips(
            cache, index, fixed->rounded_clips, MAXIMUM_ROUNDED_CLIPS);
    } else {
        if (!overflow_command_geometry(
                cache->layout, index, &dx, &dy, &clip_left, &clip_top,
                &clip_right, &clip_bottom, NULL)) return false;
        fixed->rounded_clip_count = overflow_rounded_clips(
            cache->layout, index, fixed->rounded_clips,
            MAXIMUM_ROUNDED_CLIPS, NULL);
    }

    int fixed_target_y = range->from_bottom
        ? render_saturating_subtract_int(
              render_saturating_subtract_int(
                  viewport_height, range->inset), range->height)
        : range->inset;
    int fixed_dy = render_saturating_subtract_int(
        fixed_target_y, range->origin_y);
    fixed->command.x = render_saturating_add_int(fixed->command.x, dx);
    fixed->command.y = render_saturating_add_int(fixed->command.y, dy);
    if (clip_left > fixed->clip_left) fixed->clip_left = clip_left;
    if (clip_right < fixed->clip_right) fixed->clip_right = clip_right;
    clip_top = render_saturating_add_int(clip_top, fixed_dy);
    clip_bottom = render_saturating_add_int(clip_bottom, fixed_dy);
    if (clip_top > fixed->clip_top) fixed->clip_top = clip_top;
    if (clip_bottom < fixed->clip_bottom) fixed->clip_bottom = clip_bottom;
    for (size_t i = 0; i < fixed->rounded_clip_count; i++) {
        fixed->rounded_clips[i].y = render_saturating_add_int(
            fixed->rounded_clips[i].y, fixed_dy);
    }
    return fixed->clip_right > fixed->clip_left
        && fixed->clip_bottom > fixed->clip_top
        && intersects(&fixed->command, fixed->clip_left, fixed->clip_top,
                      fixed->clip_right, fixed->clip_bottom);
}

static bool layout_has_fixed_backdrop(const LayoutDocument *layout,
                                      int viewport_width,
                                      int viewport_height);

static bool layout_has_css_backdrop_filter(const LayoutDocument *layout)
{
    if (layout == NULL) return false;
    for (size_t range_index = 0; range_index < layout->fixed_count;
         range_index++) {
        const FixedRange *range = &layout->fixed_ranges[range_index];
        size_t end = range->command_end < layout->count
            ? range->command_end : layout->count;
        for (size_t i = range->command_start; i < end; i++) {
            if (draw_command_backdrop_blur(&layout->commands[i]) != 0u)
                return true;
        }
    }
    return false;
}

static bool layout_has_unbounded_css_backdrop_filter(
    const LayoutDocument *layout, int viewport_width, int viewport_height)
{
    if (layout == NULL) return false;
    for (size_t range_index = 0; range_index < layout->fixed_count;
         range_index++) {
        const FixedRange *range = &layout->fixed_ranges[range_index];
        if (range->scroll_end != INT_MAX) continue;
        size_t end = range->command_end < layout->count
            ? range->command_end : layout->count;
        int target_y = range->from_bottom
            ? render_saturating_subtract_int(
                  render_saturating_subtract_int(
                      viewport_height, range->inset), range->height)
            : range->inset;
        int delta_y = render_saturating_subtract_int(target_y, range->origin_y);
        for (size_t i = range->command_start; i < end; i++) {
            const DrawCommand *cmd = &layout->commands[i];
            if (draw_command_backdrop_blur(cmd) == 0u) continue;
            if (cmd->opacity_scale == 0 || cmd->width <= 0 || cmd->height <= 0)
                continue;
            int screen_y = render_saturating_add_int(cmd->y, delta_y);
            if (cmd->x >= viewport_width || cmd->x + cmd->width <= 0
                || screen_y >= viewport_height || screen_y + cmd->height <= 0)
                continue;
            return true;
        }
    }
    return false;
}

/* A single retained bitmap can preserve fixed-range stacking only when the
   bounded and unbounded ranges form at most two contiguous groups. More
   complex interleaving remains on the direct path rather than flattening a
   bounded scene above an unbounded overlay which originally followed it. */
static bool fixed_cache_composition_order(const LayoutDocument *layout,
                                          bool *bounded_first)
{
    if (bounded_first != NULL) *bounded_first = false;
    if (layout == NULL || layout->fixed_count == 0u) return true;
    bool first_bounded = layout->fixed_ranges[0].scroll_end != INT_MAX;
    bool previous_bounded = first_bounded;
    size_t transitions = 0u;
    for (size_t i = 1u; i < layout->fixed_count; i++) {
        bool bounded = layout->fixed_ranges[i].scroll_end != INT_MAX;
        if (bounded == previous_bounded) continue;
        transitions++;
        previous_bounded = bounded;
        if (transitions > 1u) return false;
    }
    if (bounded_first != NULL) *bounded_first = first_bounded;
    return true;
}

static bool fixed_cache_image_witness(TileCache *cache,
                                      const LayoutDocument *layout, bool store)
{
    if (!store && !cache->fixed_images_valid) return false;
    size_t count = 0;
    if (store) cache->fixed_images_valid = false;
    for (size_t r = 0; r < layout->fixed_count; r++) {
        const FixedRange *range = &layout->fixed_ranges[r];
        if (range->scroll_end != INT_MAX) continue;
        if (range->command_end > layout->count) return false;
        for (size_t i = range->command_start; i < range->command_end; i++) {
            const DrawCommand *command = &layout->commands[i];
            if (command->type != DRAW_IMAGE) continue;
            const ImageResource *image = command->image;
            if (image == NULL || count == sizeof(cache->fixed_images)
                / sizeof(cache->fixed_images[0])) return false;
            uint64_t serial = image_cache_serial(cache, image);
            if (serial == 0) return false;
            const void *identity = image_resource_backing_identity(image);
            if (store) {
                cache->fixed_images[count].identity = identity;
                cache->fixed_images[count].serial = serial;
                cache->fixed_images[count].width = image->width;
                cache->fixed_images[count].height = image->height;
                cache->fixed_images[count].source_width = image->source_width;
                cache->fixed_images[count].source_height = image->source_height;
                cache->fixed_images[count].mask = image->is_mask;
                cache->fixed_images[count].retarget_flags = image->retarget_flags;
            } else if (count >= cache->fixed_image_count
                || cache->fixed_images[count].identity != identity
                || cache->fixed_images[count].serial != serial
                || cache->fixed_images[count].width != image->width
                || cache->fixed_images[count].height != image->height
                || cache->fixed_images[count].source_width != image->source_width
                || cache->fixed_images[count].source_height != image->source_height
                || cache->fixed_images[count].mask != image->is_mask
                || cache->fixed_images[count].retarget_flags != image->retarget_flags)
                return false;
            count++;
        }
    }
    if (store) {
        cache->fixed_image_count = (uint8_t) count;
        cache->fixed_images_valid = true;
    }
    return store || count == cache->fixed_image_count;
}

static bool fixed_cache_disabled_by_env(void)
{
#ifndef TILEFINCH_NO_TRACE
    return getenv("TILEFINCH_DISABLE_FIXED_CACHE") != NULL;
#else
    return false;
#endif
}

static bool build_fixed_cache(TileCache *cache, int viewport_width,
                              int viewport_height)
{
    if (fixed_cache_disabled_by_env()) return false;
    if (cache->layout->fixed_count == 0) return true;
    /* A backdrop filter samples the already-composited page.  The ordinary
       fixed cache is deliberately page-independent, so route only these rare
       bounded commands through the direct framebuffer path. */
    if (layout_has_unbounded_css_backdrop_filter(
            cache->layout, viewport_width, viewport_height)) return false;
    if (!fixed_cache_composition_order(cache->layout, NULL)) return false;
    if (cache->layout->command_flags != NULL) {
        (void) overflow_cache_prepare(cache);
    }
    if (cache->fixed_ready
        && cache->fixed_viewport_width == viewport_width
        && cache->fixed_viewport_height == viewport_height
        && cache->fixed_font_generation == font_generation()) return true;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_fixed_changed(cache);
#endif

    budget_free(cache->budget, cache->fixed_alpha);
    budget_free(cache->budget, cache->fixed_pixels);
    budget_free(cache->budget, cache->fixed_row_last);
    budget_free(cache->budget, cache->fixed_row_first);
    cache->fixed_alpha = NULL;
    cache->fixed_pixels = NULL;
    cache->fixed_row_first = NULL;
    cache->fixed_row_last = NULL;
    cache->fixed_ready = false;
    cache->fixed_backdrop = false;
    cache->fixed_backdrop_masked = false;
    cache->fixed_cache_bytes = 0;
    int left = viewport_width, top = viewport_height, right = 0, bottom = 0;
    /* Global paint order, not range order: stacking between separate
       fixed elements follows z-index (a z-index:2 drawer above the
       z-index:1 scrim that follows it in the document). */
    for (size_t order = 0; order < cache->layout->count; order++) {
        size_t i = cache->layout->paint_order_count == cache->layout->count
                   ? cache->layout->paint_order[order] : order;
        render_prepare_checkpoint(cache);
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX) continue;
        const FixedRange *range = &cache->layout->fixed_ranges[range_index];
        if (range->scroll_end != INT_MAX) continue;
        {
            FixedScreenCommand fixed;
            if (!fixed_screen_command_geometry(
                    cache, range, i, viewport_width, viewport_height,
                    &fixed)) continue;
            int command_left = fixed.command.x > fixed.clip_left
                               ? fixed.command.x : fixed.clip_left;
            int command_top = fixed.command.y > fixed.clip_top
                              ? fixed.command.y : fixed.clip_top;
            int command_right = fixed.command.x + fixed.command.width;
            int command_bottom = fixed.command.y + fixed.command.height;
            if (command_right > fixed.clip_right) {
                command_right = fixed.clip_right;
            }
            if (command_bottom > fixed.clip_bottom) {
                command_bottom = fixed.clip_bottom;
            }
            if (command_left < left) left = command_left;
            if (command_top < top) top = command_top;
            if (command_right > right) right = command_right;
            if (command_bottom > bottom) bottom = command_bottom;
        }
    }
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > viewport_width) right = viewport_width;
    if (bottom > viewport_height) bottom = viewport_height;
    if (right <= left || bottom <= top) {
        cache->fixed_ready = true;
        cache->fixed_viewport_width = viewport_width;
        cache->fixed_viewport_height = viewport_height;
        cache->fixed_font_generation = font_generation();
        (void) fixed_cache_image_witness(cache, cache->layout, true);
        return true;
    }
    size_t width = (size_t) (right - left);
    size_t height = (size_t) (bottom - top);
    if (width > UINT16_MAX || height > SIZE_MAX / width) return false;
    size_t pixels = width * height;
    if (pixels > 512u * 1024u / 3u) return false;
    cache->fixed_pixels = budget_calloc(cache->budget, pixels,
                                        sizeof(*cache->fixed_pixels));
    cache->fixed_alpha = budget_calloc(cache->budget, pixels,
                                       sizeof(*cache->fixed_alpha));
    cache->fixed_row_first = budget_malloc(
        cache->budget, height * sizeof(*cache->fixed_row_first));
    cache->fixed_row_last = budget_malloc(
        cache->budget, height * sizeof(*cache->fixed_row_last));
    if (cache->fixed_pixels == NULL || cache->fixed_alpha == NULL
        || cache->fixed_row_first == NULL || cache->fixed_row_last == NULL) {
        budget_free(cache->budget, cache->fixed_row_last);
        budget_free(cache->budget, cache->fixed_row_first);
        budget_free(cache->budget, cache->fixed_alpha);
        budget_free(cache->budget, cache->fixed_pixels);
        cache->fixed_alpha = NULL;
        cache->fixed_pixels = NULL;
        cache->fixed_row_first = NULL;
        cache->fixed_row_last = NULL;
        return false;
    }
    cache->fixed_left = left;
    cache->fixed_top = top;
    cache->fixed_width = (int) width;
    cache->fixed_height = (int) height;
    RasterTarget target = {
        .pixels = cache->fixed_pixels,
        .alpha = cache->fixed_alpha,
        .stride = width,
        .origin_x = left,
        .origin_y = top,
        .width = (int) width,
        .height = (int) height,
        .left = left,
        .top = top,
        .right = right,
        .bottom = bottom
    };

    /* Global paint order, not range order: stacking between separate
       fixed elements follows z-index (a z-index:2 drawer above the
       z-index:1 scrim that follows it in the document). */
    for (size_t order = 0; order < cache->layout->count; order++) {
        size_t i = cache->layout->paint_order_count == cache->layout->count
                   ? cache->layout->paint_order[order] : order;
        render_prepare_checkpoint(cache);
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX) continue;
        const FixedRange *range = &cache->layout->fixed_ranges[range_index];
        if (range->scroll_end != INT_MAX) continue;
        {
            FixedScreenCommand fixed;
            if (!fixed_screen_command_geometry(
                    cache, range, i, viewport_width, viewport_height,
                    &fixed)) continue;
            RasterTarget clipped = target;
            if (fixed.clip_left > clipped.left) {
                clipped.left = fixed.clip_left;
            }
            if (fixed.clip_top > clipped.top) clipped.top = fixed.clip_top;
            if (fixed.clip_right < clipped.right) {
                clipped.right = fixed.clip_right;
            }
            if (fixed.clip_bottom < clipped.bottom) {
                clipped.bottom = fixed.clip_bottom;
            }
            clipped.rounded_clips = fixed.rounded_clips;
            clipped.rounded_clip_count = fixed.rounded_clip_count;
            rasterize_command_copy(cache, &clipped, &fixed.command, i);
        }
    }
    for (size_t y = 0; y < height; y++) {
        render_prepare_checkpoint(cache);
        uint16_t first = UINT16_MAX;
        uint16_t last = 0;
        for (size_t x = 0; x < width; x++) {
            if (cache->fixed_alpha[y * width + x] == 0) continue;
            if (first == UINT16_MAX) first = (uint16_t) x;
            last = (uint16_t) x;
        }
        cache->fixed_row_first[y] = first;
        cache->fixed_row_last[y] = last;
    }
    cache->fixed_ready = true;
    cache->fixed_font_generation = font_generation();
    (void) fixed_cache_image_witness(cache, cache->layout, true);
    size_t cacheable_ranges = 0;
    for (size_t i = 0; i < cache->layout->fixed_count; i++) {
        if (cache->layout->fixed_ranges[i].scroll_end == INT_MAX)
            cacheable_ranges++;
    }
    cache->fixed_backdrop = cacheable_ranges == 1
        && layout_has_fixed_backdrop(
               cache->layout, viewport_width, viewport_height);
    cache->fixed_viewport_width = viewport_width;
    cache->fixed_viewport_height = viewport_height;
    cache->fixed_cache_builds++;
    cache->fixed_cache_bytes = pixels * (sizeof(*cache->fixed_pixels)
                                         + sizeof(*cache->fixed_alpha))
                               + height * (sizeof(*cache->fixed_row_first)
                                           + sizeof(*cache->fixed_row_last));
    return true;
}

/* Repaint a paint-only change (focus colours, a focus ring) inside the
   retained fixed layer instead of rebuilding it: a dialog's whole panel
   and glow took ~0.13 s on a PSP for each such focus move. The damage is
   in layout coordinates; each fixed command that meets it maps it by its
   own screen offset (range anchoring plus overflow scroll), and the
   union of those is cleared and repainted in paint order. */
static bool fixed_cache_patch(TileCache *cache, int left, int top,
                              int right, int bottom)
{
    if (!cache->fixed_ready || cache->fixed_backdrop
        || cache->fixed_pixels == NULL || cache->fixed_alpha == NULL)
        return false;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_fixed_changed(cache);
#endif
    enum { FIXED_DAMAGE_MARGIN = 2 };
    left = render_saturating_subtract_int(left, FIXED_DAMAGE_MARGIN);
    top = render_saturating_subtract_int(top, FIXED_DAMAGE_MARGIN);
    right = render_saturating_add_int(right, FIXED_DAMAGE_MARGIN);
    bottom = render_saturating_add_int(bottom, FIXED_DAMAGE_MARGIN);
    int viewport_width = cache->fixed_viewport_width;
    int viewport_height = cache->fixed_viewport_height;
    int screen_left = INT_MAX, screen_top = INT_MAX;
    int screen_right = INT_MIN, screen_bottom = INT_MIN;
    FixedScreenCommand fixed;
    for (size_t i = 0; i < cache->layout->count; i++) {
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX) continue;
        const FixedRange *range = &cache->layout->fixed_ranges[range_index];
        const DrawCommand *raw = &cache->layout->commands[i];
        if (range->scroll_end != INT_MAX
            || !intersects(raw, left, top, right, bottom)
            || !fixed_screen_command_geometry(
                   cache, range, i, viewport_width, viewport_height,
                   &fixed)) continue;
        int dx = render_saturating_subtract_int(fixed.command.x, raw->x);
        int dy = render_saturating_subtract_int(fixed.command.y, raw->y);
        int l = render_saturating_add_int(left, dx);
        int t = render_saturating_add_int(top, dy);
        int r = render_saturating_add_int(right, dx);
        int b = render_saturating_add_int(bottom, dy);
        if (l < screen_left) screen_left = l;
        if (t < screen_top) screen_top = t;
        if (r > screen_right) screen_right = r;
        if (b > screen_bottom) screen_bottom = b;
    }
    if (screen_left < cache->fixed_left) screen_left = cache->fixed_left;
    if (screen_top < cache->fixed_top) screen_top = cache->fixed_top;
    int fixed_right = cache->fixed_left + cache->fixed_width;
    int fixed_bottom = cache->fixed_top + cache->fixed_height;
    if (screen_right > fixed_right) screen_right = fixed_right;
    if (screen_bottom > fixed_bottom) screen_bottom = fixed_bottom;
    if (screen_right <= screen_left || screen_bottom <= screen_top)
        return true;
    size_t width = (size_t) cache->fixed_width;
    size_t span = (size_t) (screen_right - screen_left);
    for (int y = screen_top; y < screen_bottom; y++) {
        size_t at = (size_t) (y - cache->fixed_top) * width
            + (size_t) (screen_left - cache->fixed_left);
        memset(cache->fixed_pixels + at, 0,
               span * sizeof(*cache->fixed_pixels));
        memset(cache->fixed_alpha + at, 0, span * sizeof(*cache->fixed_alpha));
    }
    RasterTarget target = {
        .pixels = cache->fixed_pixels, .alpha = cache->fixed_alpha,
        .stride = width, .origin_x = cache->fixed_left,
        .origin_y = cache->fixed_top, .width = cache->fixed_width,
        .height = cache->fixed_height, .left = screen_left,
        .top = screen_top, .right = screen_right, .bottom = screen_bottom
    };
    /* The same global paint order and clips as build_fixed_cache. */
    const struct RenderOverlayIndex *index = overlay_index_prepare(cache);
    bool indexed = index != NULL && index->fixed_indexed;
    size_t end = indexed ? index->fixed_entries : cache->layout->count;
    for (size_t at = 0; at < end; at++) {
        cache->overlay_commands_visited++;
        size_t i = indexed ? index->fixed[at].command
            : cache->layout->paint_order_count == cache->layout->count
                ? cache->layout->paint_order[at] : at;
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX) continue;
        const FixedRange *range = &cache->layout->fixed_ranges[range_index];
        if (range->scroll_end != INT_MAX
            || !fixed_screen_command_geometry(
                   cache, range, i, viewport_width, viewport_height,
                   &fixed)) continue;
        RasterTarget clipped = target;
        if (fixed.clip_left > clipped.left) clipped.left = fixed.clip_left;
        if (fixed.clip_top > clipped.top) clipped.top = fixed.clip_top;
        if (fixed.clip_right < clipped.right)
            clipped.right = fixed.clip_right;
        if (fixed.clip_bottom < clipped.bottom)
            clipped.bottom = fixed.clip_bottom;
        if (clipped.right <= clipped.left || clipped.bottom <= clipped.top)
            continue;
        clipped.rounded_clips = fixed.rounded_clips;
        clipped.rounded_clip_count = fixed.rounded_clip_count;
        rasterize_command_copy(cache, &clipped, &fixed.command, i);
    }
    for (int y = screen_top; y < screen_bottom; y++) {
        size_t row = (size_t) (y - cache->fixed_top);
        uint16_t first = UINT16_MAX, last = 0;
        for (size_t x = 0; x < width; x++) {
            if (cache->fixed_alpha[row * width + x] == 0) continue;
            if (first == UINT16_MAX) first = (uint16_t) x;
            last = (uint16_t) x;
        }
        cache->fixed_row_first[row] = first;
        cache->fixed_row_last[row] = last;
    }
    cache->fixed_cache_patches++;
    return true;
}

static void paint_cached_fixed_overlays(TileCache *cache, uint16_t *frame,
                                        int viewport_width,
                                        int viewport_height)
{
    if (!cache->fixed_ready || cache->fixed_pixels == NULL
        || cache->fixed_alpha == NULL) return;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_fixed_blit(cache);
#endif
    /* The root canvas can be covered by an opaque body background (a dark
       hero shell is one example), so LayoutDocument::page_background
       is not necessarily the color visible beneath the staged backdrop.
       The top-left pixel is already the fully rendered immutable page and is
       the most reliable allocation-free canvas sample for this narrow path. */
    uint16_t canvas = frame[0];
    bool mask_backdrop = cache->fixed_backdrop
        && !cache->fixed_backdrop_masked;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    DamageSpanRun fixed_run = {0};
#endif
    for (int y = 0; y < cache->fixed_height; y++) {
        int screen_y = cache->fixed_top + y;
        if (screen_y < 0 || screen_y >= viewport_height) continue;
        uint16_t first = cache->fixed_row_first[y];
        if (first == UINT16_MAX) continue;
        uint16_t last = cache->fixed_row_last[y];
#ifdef TILEFINCH_LIBRARY_DISPLAY
        damage_span(cache, &fixed_run, cache->fixed_left + first,
                    cache->fixed_left + last + 1, screen_y);
#endif
        int content_first = cache->fixed_width;
        int content_last = -1;
        if (mask_backdrop) {
            /* The immutable overlay has no pixels outside [first,last], so
               inspecting the rest of the viewport cannot affect output.
               Discover the content span before touching the alpha plane,
               then fold masking into the normal blit pass below. */
            for (int x = first; x <= last; x++) {
                int screen_x = cache->fixed_left + x;
                if (screen_x < 0 || screen_x >= viewport_width) continue;
                size_t destination =
                    (size_t) screen_y * viewport_width + screen_x;
                if (frame[destination] == canvas) continue;
                if (x < content_first) content_first = x;
                if (x > content_last) content_last = x;
            }
            if (content_last >= content_first) {
                if (content_first > first) content_first--;
                if (content_last < last) content_last++;
            }
        }
        for (int x = first; x <= last; x++) {
            int screen_x = cache->fixed_left + x;
            if (screen_x < 0 || screen_x >= viewport_width) continue;
#ifdef TILEFINCH_LIBRARY_DISPLAY
            if (damage_parked_at(cache, screen_x, screen_y)) continue;
#endif
            size_t source = (size_t) y * cache->fixed_width + x;
            if (x >= content_first && x <= content_last) {
                cache->fixed_alpha[source] = 0;
                continue;
            }
            unsigned alpha = cache->fixed_alpha[source];
            if (alpha == 0) continue;
            size_t destination = (size_t) screen_y * viewport_width + screen_x;
            if (alpha == 255) {
                frame[destination] = cache->fixed_pixels[source];
            } else {
                uint16_t color = cache->fixed_pixels[source];
                uint32_t rgb =
                    (tilefinch_rgb5_to_u8(
                         tilefinch_rgb565_red_code(color)) << 16)
                    | (tilefinch_rgb6_to_u8(
                           tilefinch_rgb565_green_code(color)) << 8)
                    | tilefinch_rgb5_to_u8(
                        tilefinch_rgb565_blue_code(color));
                frame[destination] = blend_rgb565(frame[destination], rgb,
                                                   alpha);
            }
            cache->fixed_cache_pixels++;
        }
    }
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_span_flush(cache, &fixed_run);
    if (mask_backdrop) damage_fixed_changed(cache);
#endif
    if (mask_backdrop) cache->fixed_backdrop_masked = true;
    cache->fixed_cache_blits++;
}

/* Clip geometry for stuck sticky commands, built from the overflow cache.
   A stuck range moves only the clip boxes inside its subtree, so the cached
   geometry of a run (which folds every box that applies to it) cannot be
   used as is. Walking every node box per command instead cost a frame
   ~1.3 ms on a host page of 8,000 boxes. `clips` lists the cached clip
   boxes whose scroll range meets the range's commands, with bit 31 set for
   those that move with it; the last run's moved geometry is kept, since
   every command of a run has the same clip boxes. */
enum { STICKY_CLIP_LIST = 24 };
typedef struct {
    const StickyRange *range;
    size_t count;
    bool complete;
    uint32_t clips[STICKY_CLIP_LIST];
    const OverflowGeometry *run;
    const StickyRange *run_range;
    int run_dy;
    OverflowGeometry geometry;
    RoundedClip rounded[MAXIMUM_ROUNDED_CLIPS];
    size_t rounded_count;
} StickyClipScratch;

#define STICKY_CLIP_MOVES UINT32_C(0x80000000)

static bool sticky_clip_meets_range(const LayoutNodeBox *box,
                                    const StickyRange *range)
{
    return (box->clips_x || box->clips_y)
        && box->scroll_command_start < range->command_end
        && box->scroll_command_end > range->command_start;
}

static void sticky_clip_list_prepare(TileCache *cache,
                                     StickyClipScratch *scratch,
                                     const StickyRange *range)
{
    if (scratch->range == range) return;
    const struct RenderOverflowCache *overflow = cache->overflow_cache;
    const LayoutDocument *layout = cache->layout;
    scratch->range = range;
    scratch->count = 0;
    scratch->complete = true;
    scratch->run = NULL;
    for (size_t c = 0; c < overflow->clip_count; c++) {
        cache->sticky_overflow_box_visits++;
        const LayoutNodeBox *box =
            &layout->node_boxes[overflow->clip_boxes[c].box_index];
        if (!sticky_clip_meets_range(box, range)) continue;
        if (scratch->count == STICKY_CLIP_LIST || c >= STICKY_CLIP_MOVES) {
            scratch->complete = false;
            return;
        }
        uint32_t entry = (uint32_t) c;
        if (sticky_clip_offset(box, range, 1) != 0) entry |= STICKY_CLIP_MOVES;
        scratch->clips[scratch->count++] = entry;
    }
}

/* The cached geometry of `run` with the clip boxes inside `range` moved by
   `sticky_dy`: the same boxes, origins and rounded clips the uncached walk
   (overflow_command_geometry_moved) finds for the run's commands. */
static const OverflowGeometry *sticky_run_geometry(
    TileCache *cache, StickyClipScratch *scratch,
    const OverflowGeometry *run, const StickyRange *range, int sticky_dy)
{
    if (scratch->run == run && scratch->run_range == range
        && scratch->run_dy == sticky_dy) return &scratch->geometry;
    struct RenderOverflowCache *overflow = cache->overflow_cache;
    const LayoutDocument *layout = cache->layout;
    sticky_clip_list_prepare(cache, scratch, range);
    size_t command = run->command_index;
    OverflowGeometry *geometry = &scratch->geometry;
    *geometry = (OverflowGeometry) {
        .command_index = run->command_index,
        .command_end = run->command_end,
        .clip_left = INT_MIN / 2,
        .clip_top = INT_MIN / 2,
        .clip_right = INT_MAX / 2,
        .clip_bottom = INT_MAX / 2
    };
    scratch->rounded_count = 0;
    size_t total = scratch->complete ? scratch->count : overflow->clip_count;
    for (size_t at = 0; at < total; at++) {
        size_t c;
        bool moves;
        if (scratch->complete) {
            c = scratch->clips[at] & ~STICKY_CLIP_MOVES;
            moves = (scratch->clips[at] & STICKY_CLIP_MOVES) != 0;
        } else {
            cache->sticky_overflow_box_visits++;
            c = at;
            if (!sticky_clip_meets_range(
                    &layout->node_boxes[overflow->clip_boxes[c].box_index],
                    range)) continue;
            moves = sticky_clip_offset(
                &layout->node_boxes[overflow->clip_boxes[c].box_index],
                range, 1) != 0;
        }
        const OverflowClipBox *clip = &overflow->clip_boxes[c];
        const LayoutNodeBox *box = &layout->node_boxes[clip->box_index];
        if (command < box->scroll_command_start
            || command >= box->scroll_command_end
            || layout_positioned_command_escapes_clip_indexed(
                   layout, command, box, &overflow->positioned)) continue;
        geometry->found = true;
        geometry->dx -= box->scroll_x;
        geometry->dy -= box->scroll_y;
        int y = render_saturating_add_int(clip->visual_y,
                                          moves ? sticky_dy : 0);
        int left, top, right, bottom;
        layout_node_box_clip_rect(box, clip->visual_x, y,
                                  &left, &top, &right, &bottom);
        if (box->clips_x) {
            if (left > geometry->clip_left) geometry->clip_left = left;
            if (right < geometry->clip_right) geometry->clip_right = right;
        }
        if (box->clips_y) {
            if (top > geometry->clip_top) geometry->clip_top = top;
            if (bottom < geometry->clip_bottom) geometry->clip_bottom = bottom;
        }
        if (box->clips_x && box->clips_y
            && layout_node_box_clip_radius(box) != 0
            && scratch->rounded_count < MAXIMUM_ROUNDED_CLIPS) {
            int radius = overflow_clip_radius(layout, box);
            if (style_border_radius_maximum(radius) > 0) {
                scratch->rounded[scratch->rounded_count++] = (RoundedClip) {
                    left, top, right - left, bottom - top, radius
                };
            }
        }
    }
    scratch->run = run;
    scratch->run_range = range;
    scratch->run_dy = sticky_dy;
    return geometry;
}

/* Paints sticky command `i` moved down by `sticky_dy`, clipped like the
   tile pass would clip it when it sits in an overflow box. */
static void paint_sticky_command(TileCache *cache, uint16_t *frame, size_t i,
                                 const StickyRange *sticky, int sticky_dy, int scroll_y,
                                 int viewport_width, int viewport_height,
                                 StickyClipScratch *scratch)
{
    const DrawCommand *source = &cache->layout->commands[i];
    DrawCommand command = *source;
    command.y = render_saturating_add_int(command.y, sticky_dy);
    if (cache->layout->command_flags == NULL
        || !(cache->layout->command_flags[i]
             & LAYOUT_COMMAND_OVERFLOW)) {
        cache->raster_copy_source = i + 1u;
        paint_overlay_command(cache, frame, &command, scroll_y,
                              viewport_width, viewport_height);
        cache->raster_copy_source = 0;
        return;
    }

    int dx = 0, dy = 0, clip_left = 0, clip_top = 0;
    int clip_right = 0, clip_bottom = 0;
    const OverflowGeometry *geometry = overflow_cached_geometry(cache, i);
    const RoundedClip *moved_rounded = NULL;
    size_t moved_rounded_count = 0;
    if (geometry != NULL && sticky_dy != 0) {
        geometry = sticky_run_geometry(cache, scratch, geometry, sticky,
                                       sticky_dy);
        moved_rounded = scratch->rounded;
        moved_rounded_count = scratch->rounded_count;
    }
    if (geometry != NULL) {
        if (!geometry->found
            || geometry->clip_right <= geometry->clip_left
            || geometry->clip_bottom <= geometry->clip_top) {
            return;
        }
        dx = geometry->dx;
        dy = geometry->dy;
        clip_left = geometry->clip_left;
        clip_top = geometry->clip_top;
        clip_right = geometry->clip_right;
        clip_bottom = geometry->clip_bottom;
    } else {
        cache->sticky_overflow_box_visits += cache->layout->node_box_count;
        if (!overflow_command_geometry_moved(
                cache->layout, i, &dx, &dy, &clip_left, &clip_top,
                &clip_right, &clip_bottom, NULL, sticky, sticky_dy)) return;
    }
    command.x = render_saturating_add_int(command.x, dx);
    command.y = render_saturating_add_int(command.y, dy);
    RoundedClip rounded_clips[MAXIMUM_ROUNDED_CLIPS];
    const RoundedClip *clips = rounded_clips;
    size_t rounded_clip_count;
    if (moved_rounded != NULL) {
        clips = moved_rounded;
        rounded_clip_count = moved_rounded_count;
    } else if (geometry != NULL) {
        rounded_clip_count = overflow_cached_rounded_clips(
            cache, i, rounded_clips, MAXIMUM_ROUNDED_CLIPS);
    } else {
        rounded_clip_count = overflow_rounded_clips_moved(
            cache->layout, i, rounded_clips, MAXIMUM_ROUNDED_CLIPS, NULL,
            sticky, sticky_dy);
    }
    int visible_left = clip_left > 0 ? clip_left : 0;
    int visible_right = clip_right < viewport_width
        ? clip_right : viewport_width;
    int visible_top = clip_top > scroll_y ? clip_top : scroll_y;
    int viewport_bottom = render_saturating_add_int(
        scroll_y, viewport_height);
    int visible_bottom = clip_bottom < viewport_bottom
        ? clip_bottom : viewport_bottom;
    if (visible_right <= visible_left
        || visible_bottom <= visible_top
        || !intersects(&command, visible_left, visible_top,
                       visible_right, visible_bottom)) {
        return;
    }
    RasterTarget target = {
        .pixels = frame,
        .stride = (size_t) viewport_width,
        .origin_x = 0,
        .origin_y = scroll_y,
        .width = viewport_width,
        .height = viewport_height,
        .left = visible_left,
        .top = visible_top,
        .right = visible_right,
        .bottom = visible_bottom,
        .rounded_clips = clips,
        .rounded_clip_count = rounded_clip_count
    };
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_ink_command(cache, &command, visible_left, visible_top,
                       visible_right, visible_bottom, scroll_y);
#endif
    rasterize_command_copy(cache, &target, &command, i);
}

static void paint_cached_sticky_overlays(TileCache *cache, uint16_t *frame,
                                         int viewport_width,
                                         int viewport_height)
{
    if (!cache->sticky_ready || cache->sticky_pixels == NULL
        || cache->sticky_alpha == NULL) return;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    DamageSpanRun sticky_run = {0};
#endif
    for (int y = 0; y < cache->sticky_height; y++) {
        int screen_y = cache->sticky_top + y;
        if (screen_y < 0 || screen_y >= viewport_height) continue;
        uint16_t first = cache->sticky_row_first[y];
        if (first == UINT16_MAX) continue;
        uint16_t last = cache->sticky_row_last[y];
#ifdef TILEFINCH_LIBRARY_DISPLAY
        damage_span(cache, &sticky_run, cache->sticky_left + first,
                    cache->sticky_left + last + 1, screen_y);
#endif
        for (int x = first; x <= last; x++) {
            int screen_x = cache->sticky_left + x;
            if (screen_x < 0 || screen_x >= viewport_width) continue;
#ifdef TILEFINCH_LIBRARY_DISPLAY
            if (damage_parked_at(cache, screen_x, screen_y)) continue;
#endif
            size_t source = (size_t) y * (size_t) cache->sticky_width
                + (size_t) x;
            unsigned alpha = cache->sticky_alpha[source];
            if (alpha == 0) continue;
            size_t destination = (size_t) screen_y * (size_t) viewport_width
                + (size_t) screen_x;
            if (alpha == 255) {
                frame[destination] = cache->sticky_pixels[source];
            } else {
                uint16_t color = cache->sticky_pixels[source];
                uint32_t rgb =
                    (tilefinch_rgb5_to_u8(
                         tilefinch_rgb565_red_code(color)) << 16)
                    | (tilefinch_rgb6_to_u8(
                           tilefinch_rgb565_green_code(color)) << 8)
                    | tilefinch_rgb5_to_u8(
                        tilefinch_rgb565_blue_code(color));
                frame[destination] = blend_rgb565(frame[destination], rgb,
                                                  alpha);
            }
        }
    }
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_span_flush(cache, &sticky_run);
#endif
    cache->sticky_cache_blits++;
}

static void paint_sticky_command_into_target(
    TileCache *cache, RasterTarget *base_target, size_t i,
    const StickyRange *sticky, int sticky_dy, int scroll_y,
    int viewport_width, int viewport_height, StickyClipScratch *scratch)
{
    const DrawCommand *source = &cache->layout->commands[i];
    DrawCommand command = *source;
    command.y = render_saturating_add_int(command.y, sticky_dy);
    if (cache->layout->command_flags == NULL
        || !(cache->layout->command_flags[i] & LAYOUT_COMMAND_OVERFLOW)) {
        if (!intersects(&command, base_target->left, base_target->top,
                        base_target->right, base_target->bottom)) return;
        rasterize_command_copy(cache, base_target, &command, i);
        return;
    }
    int dx = 0, dy = 0, clip_left = 0, clip_top = 0;
    int clip_right = 0, clip_bottom = 0;
    const OverflowGeometry *geometry = overflow_cached_geometry(cache, i);
    const RoundedClip *moved_rounded = NULL;
    size_t moved_rounded_count = 0;
    if (geometry != NULL && sticky_dy != 0) {
        geometry = sticky_run_geometry(cache, scratch, geometry, sticky,
                                       sticky_dy);
        moved_rounded = scratch->rounded;
        moved_rounded_count = scratch->rounded_count;
    }
    if (geometry != NULL) {
        if (!geometry->found
            || geometry->clip_right <= geometry->clip_left
            || geometry->clip_bottom <= geometry->clip_top) return;
        dx = geometry->dx; dy = geometry->dy;
        clip_left = geometry->clip_left; clip_top = geometry->clip_top;
        clip_right = geometry->clip_right; clip_bottom = geometry->clip_bottom;
    } else {
        cache->sticky_overflow_box_visits += cache->layout->node_box_count;
        if (!overflow_command_geometry_moved(
                cache->layout, i, &dx, &dy, &clip_left, &clip_top,
                &clip_right, &clip_bottom, NULL, sticky, sticky_dy)) return;
    }
    command.x = render_saturating_add_int(command.x, dx);
    command.y = render_saturating_add_int(command.y, dy);
    RoundedClip rounded_clips[MAXIMUM_ROUNDED_CLIPS];
    const RoundedClip *clips = rounded_clips;
    size_t rounded_clip_count;
    if (moved_rounded != NULL) {
        clips = moved_rounded;
        rounded_clip_count = moved_rounded_count;
    } else if (geometry != NULL) {
        rounded_clip_count = overflow_cached_rounded_clips(
            cache, i, rounded_clips, MAXIMUM_ROUNDED_CLIPS);
    } else {
        rounded_clip_count = overflow_rounded_clips_moved(
            cache->layout, i, rounded_clips, MAXIMUM_ROUNDED_CLIPS, NULL,
            sticky, sticky_dy);
    }
    int visible_left = clip_left > base_target->left
        ? clip_left : base_target->left;
    int visible_right = clip_right < base_target->right
        ? clip_right : base_target->right;
    int visible_top = clip_top > base_target->top
        ? clip_top : base_target->top;
    int visible_bottom = clip_bottom < base_target->bottom
        ? clip_bottom : base_target->bottom;
    (void) scroll_y; (void) viewport_width; (void) viewport_height;
    if (visible_right <= visible_left || visible_bottom <= visible_top
        || !intersects(&command, visible_left, visible_top,
                       visible_right, visible_bottom)) return;
    RasterTarget target = *base_target;
    target.left = visible_left;
    target.top = visible_top;
    target.right = visible_right;
    target.bottom = visible_bottom;
    target.rounded_clips = clips;
    target.rounded_clip_count = rounded_clip_count;
    rasterize_command_copy(cache, &target, &command, i);
}

static bool build_sticky_cache(TileCache *cache, const int *offsets,
                               size_t range_count, int scroll_y,
                               int viewport_width, int viewport_height,
                               uint64_t state_hash, bool indexed,
                               const OverlayPaintEntry *entries,
                               size_t entry_count, bool ordered)
{
    const LayoutDocument *layout = cache->layout;
    int viewport_bottom = render_saturating_add_int(scroll_y, viewport_height);
    int left = viewport_width, top = viewport_height, right = 0, bottom = 0;
    size_t end = indexed ? entry_count : layout->count;
    for (size_t at = 0; at < end; at++) {
        size_t i = indexed ? entries[at].command
            : ordered ? layout->paint_order[at] : at;
        if ((layout->command_flags[i] & LAYOUT_COMMAND_STICKY) == 0) continue;
        int sticky_dy = 0;
        const StickyRange *owner = NULL;
        for (size_t r = 0; r < range_count; r++) {
            const StickyRange *range = &layout->sticky_ranges[r];
            int dy = offsets[r];
            if (i >= range->command_start && i < range->command_end
                && (owner == NULL || (dy > sticky_dy && dy > 0)
                    || (dy < sticky_dy && sticky_dy <= 0))) {
                owner = range;
                sticky_dy = dy;
            }
        }
        if (owner == NULL) continue;
        const DrawCommand *cmd = &layout->commands[i];
        if (draw_command_backdrop_blur(cmd) != 0u
            || draw_command_blend_mode(cmd) != LAYOUT_MIX_BLEND_NORMAL
            || (cmd->type == DRAW_IMAGE && cmd->image != NULL
                && cmd->image->is_canvas)) {
            return false;
        }
        int doc_y = render_saturating_add_int(cmd->y, sticky_dy);
        int doc_b = render_saturating_add_int(doc_y, cmd->height);
        if (doc_b <= scroll_y || doc_y >= viewport_bottom) continue;
        int screen_l = cmd->x;
        int screen_r = render_saturating_add_int(cmd->x, cmd->width);
        int screen_t = render_saturating_subtract_int(doc_y, scroll_y);
        int screen_b = render_saturating_subtract_int(doc_b, scroll_y);
        if (cmd->type == DRAW_TEXT) {
            screen_l -= 2; screen_t -= 2; screen_r += 2; screen_b += 2;
        }
        if (screen_l < left) left = screen_l;
        if (screen_t < top) top = screen_t;
        if (screen_r > right) right = screen_r;
        if (screen_b > bottom) bottom = screen_b;
    }
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > viewport_width) right = viewport_width;
    if (bottom > viewport_height) bottom = viewport_height;
    sticky_cache_clear(cache);
    if (right <= left || bottom <= top) {
        cache->sticky_ready = true;
        cache->sticky_cached_hash = state_hash;
        cache->sticky_last_hash = state_hash;
        cache->sticky_viewport_width = viewport_width;
        cache->sticky_viewport_height = viewport_height;
        cache->sticky_font_generation = font_generation();
        cache->sticky_overflow_signature = cache->overflow_scroll_signature;
        return true;
    }
    size_t width = (size_t) (right - left);
    size_t height = (size_t) (bottom - top);
    if (width > UINT16_MAX || height > SIZE_MAX / width) return false;
    size_t pixels = width * height;
    if (pixels > 256u * 1024u / 3u) return false;
    cache->sticky_pixels = budget_calloc(cache->budget, pixels,
                                         sizeof(*cache->sticky_pixels));
    cache->sticky_alpha = budget_calloc(cache->budget, pixels,
                                        sizeof(*cache->sticky_alpha));
    cache->sticky_row_first = budget_malloc(
        cache->budget, height * sizeof(*cache->sticky_row_first));
    cache->sticky_row_last = budget_malloc(
        cache->budget, height * sizeof(*cache->sticky_row_last));
    if (cache->sticky_pixels == NULL || cache->sticky_alpha == NULL
        || cache->sticky_row_first == NULL || cache->sticky_row_last == NULL) {
        sticky_cache_clear(cache);
        return false;
    }
    cache->sticky_left = left;
    cache->sticky_top = top;
    cache->sticky_width = (int) width;
    cache->sticky_height = (int) height;
    int origin_y = render_saturating_add_int(scroll_y, top);
    RasterTarget target = {
        .pixels = cache->sticky_pixels,
        .alpha = cache->sticky_alpha,
        .stride = width,
        .origin_x = left,
        .origin_y = origin_y,
        .width = (int) width,
        .height = (int) height,
        .left = left,
        .top = origin_y,
        .right = right,
        .bottom = render_saturating_add_int(scroll_y, bottom)
    };
    StickyClipScratch clip_scratch = { .range = NULL };
    for (size_t at = 0; at < end; at++) {
        cache->overlay_commands_visited++;
        size_t i = indexed ? entries[at].command
            : ordered ? layout->paint_order[at] : at;
        if ((layout->command_flags[i] & LAYOUT_COMMAND_STICKY) == 0) continue;
        int sticky_dy = 0;
        const StickyRange *owner = NULL;
        for (size_t r = 0; r < range_count; r++) {
            const StickyRange *range = &layout->sticky_ranges[r];
            int dy = offsets[r];
            if (i >= range->command_start && i < range->command_end
                && (owner == NULL || (dy > sticky_dy && dy > 0)
                    || (dy < sticky_dy && sticky_dy <= 0))) {
                owner = range;
                sticky_dy = dy;
            }
        }
        if (owner != NULL) {
            paint_sticky_command_into_target(
                cache, &target, i, owner, sticky_dy, scroll_y,
                viewport_width, viewport_height, &clip_scratch);
        }
    }
    for (size_t y = 0; y < height; y++) {
        uint16_t first = UINT16_MAX, last = 0;
        for (size_t x = 0; x < width; x++) {
            if (cache->sticky_alpha[y * width + x] == 0) continue;
            if (first == UINT16_MAX) first = (uint16_t) x;
            last = (uint16_t) x;
        }
        cache->sticky_row_first[y] = first;
        cache->sticky_row_last[y] = last;
    }
    cache->sticky_ready = true;
    cache->sticky_cached_hash = state_hash;
    cache->sticky_last_hash = state_hash;
    cache->sticky_viewport_width = viewport_width;
    cache->sticky_viewport_height = viewport_height;
    cache->sticky_font_generation = font_generation();
    cache->sticky_overflow_signature = cache->overflow_scroll_signature;
    cache->sticky_cache_builds++;
    cache->sticky_cache_bytes = pixels * (sizeof(*cache->sticky_pixels)
                                          + sizeof(*cache->sticky_alpha))
                                + height * (sizeof(*cache->sticky_row_first)
                                            + sizeof(*cache->sticky_row_last));
    return true;
}

/* Sticky ranges paint after the tiles and the overflow stream, in paint
   order from `first_order`. With command flags, sticky commands are kept
   out of the tiles (LAYOUT_COMMAND_STICKY), so each range paints in every
   frame: at its static position until it sticks, offset after. Painting it
   only once stuck, over a tile copy at the static position, showed that
   copy through a stuck bar without its own background (xe.com's header). A
   layout without flags bakes sticky content into the tiles; then only
   stuck ranges paint here. */
static void paint_sticky_overlays(TileCache *cache, uint16_t *frame,
                                  int scroll_y, int viewport_width,
                                  int viewport_height, size_t first_order)
{
    const LayoutDocument *layout = cache->layout;
    bool untiled = layout->command_flags != NULL;
    size_t range_count = layout->sticky_count;
    if (range_count > LAYOUT_STICKY_RANGE_LIMIT) {
        range_count = LAYOUT_STICKY_RANGE_LIMIT;
    }
    int offsets[LAYOUT_STICKY_RANGE_LIMIT];
    StickyClipScratch clip_scratch = { .range = NULL };
    bool painting = false;
    uint64_t state_hash = UINT64_C(14695981039346656037);
    bool any_pinned = false;
    for (size_t range_index = 0; range_index < range_count; range_index++) {
        const StickyRange *range = &layout->sticky_ranges[range_index];
        int dy = layout_sticky_offset(layout, range, scroll_y, viewport_height);
        offsets[range_index] = untiled || dy != 0 ? dy : INT_MIN;
        painting |= untiled || dy != 0;
        int screen_top = render_saturating_subtract_int(
            render_saturating_add_int(range->origin_y, dy), scroll_y);
        int screen_bottom = render_saturating_subtract_int(
            render_saturating_add_int(range->bottom_y, dy), scroll_y);
        if (screen_bottom > -64 && screen_top < viewport_height + 64) {
            if (dy != 0) any_pinned = true;
            uint64_t key = ((uint64_t) (range_index + 1u) << 32)
                | (uint32_t) render_saturating_subtract_int(dy, scroll_y);
            state_hash ^= key;
            state_hash *= UINT64_C(1099511628211);
        }
    }
    if (!painting) return;
    bool ordered = layout->paint_order_count == layout->count;
    const struct RenderOverlayIndex *index = overlay_index_prepare(cache);
    const OverlayPaintEntry *entries = index != NULL && index->sticky_indexed
        ? index->sticky : NULL;
    size_t entry_count = entries == NULL ? 0 : index->sticky_entries;
    /* The first entry at or after first_order. */
    size_t entry_start = 0;
    while (entries != NULL && entry_start < entry_count
           && entries[entry_start].order < first_order) entry_start++;
    bool indexed = index != NULL && index->sticky_indexed;
    if (untiled) {
        bool allow_sticky_cache = first_order == 0 && any_pinned
            && viewport_width > 0 && viewport_height > 0
            && !fixed_cache_disabled_by_env();
        if (allow_sticky_cache) {
            if (cache->sticky_ready
                && cache->sticky_cached_hash == state_hash
                && cache->sticky_viewport_width == viewport_width
                && cache->sticky_viewport_height == viewport_height
                && cache->sticky_font_generation == font_generation()
                && cache->sticky_overflow_signature
                       == cache->overflow_scroll_signature) {
                paint_cached_sticky_overlays(cache, frame, viewport_width,
                                             viewport_height);
                return;
            }
            if (state_hash == cache->sticky_last_hash
                && build_sticky_cache(cache, offsets, range_count, scroll_y,
                                      viewport_width, viewport_height,
                                      state_hash, indexed, entries,
                                      entry_count, ordered)) {
                paint_cached_sticky_overlays(cache, frame, viewport_width,
                                             viewport_height);
                return;
            }
            cache->sticky_last_hash = state_hash;
        } else if (first_order == 0) {
            cache->sticky_last_hash = 0;
        }
        /* One pass in paint order, each command once. A sticky box nested
           in another moves with it and sticks on its own once that takes
           it further: the largest offset of the ranges holding it. */
        size_t end = indexed ? entry_count : layout->count;
        for (size_t at = indexed ? entry_start : first_order; at < end;
             at++) {
            cache->overlay_commands_visited++;
            size_t i = indexed ? entries[at].command
                : ordered ? layout->paint_order[at] : at;
            if ((layout->command_flags[i] & LAYOUT_COMMAND_STICKY) == 0)
                continue;
            int sticky_dy = 0;
            const StickyRange *owner = NULL;
            for (size_t range_index = 0; range_index < range_count;
                 range_index++) {
                const StickyRange *range =
                    &layout->sticky_ranges[range_index];
                int dy = offsets[range_index];
                if (i >= range->command_start && i < range->command_end
                    && (owner == NULL || (dy > sticky_dy && dy > 0)
                        || (dy < sticky_dy && sticky_dy <= 0))) {
                    owner = range;
                    sticky_dy = dy;
                }
            }
            if (owner != NULL) {
                paint_sticky_command(cache, frame, i, owner, sticky_dy, scroll_y,
                                     viewport_width, viewport_height,
                                     &clip_scratch);
            }
        }
        return;
    }
    for (size_t range_index = 0; range_index < range_count; range_index++) {
        const StickyRange *range = &layout->sticky_ranges[range_index];
        if (offsets[range_index] == INT_MIN) continue;
        size_t end = indexed ? entry_count : layout->count;
        for (size_t at = indexed ? entry_start : first_order; at < end;
             at++) {
            cache->overlay_commands_visited++;
            size_t i = indexed ? entries[at].command
                : ordered ? layout->paint_order[at] : at;
            if (i < range->command_start || i >= range->command_end) continue;
            paint_sticky_command(cache, frame, i, range, offsets[range_index],
                                 scroll_y, viewport_width, viewport_height,
                                 &clip_scratch);
        }
    }
}

static void paint_fixed_overlays(TileCache *cache, uint16_t *frame,
                                 int scroll_y, int viewport_width,
                                 int viewport_height, bool bounded_only)
{
    RasterTarget target = {
        .pixels = frame,
        .stride = (size_t) viewport_width,
        .origin_x = 0,
        .origin_y = 0,
        .width = viewport_width,
        .height = viewport_height,
        .left = 0,
        .top = 0,
        .right = viewport_width,
        .bottom = viewport_height
    };
    const struct RenderOverlayIndex *index = overlay_index_prepare(cache);
    bool indexed = index != NULL && index->fixed_indexed;
    if (indexed && bounded_only) {
        /* The cached layer holds every unbounded range. */
        bool bounded = false;
        for (size_t r = 0; !bounded && r < cache->layout->fixed_count; r++)
            bounded = cache->layout->fixed_ranges[r].scroll_end != INT_MAX;
        if (!bounded) return;
    }
    size_t end = indexed ? index->fixed_entries : cache->layout->count;
    for (size_t at = 0; at < end; at++) {
        cache->overlay_commands_visited++;
        size_t i = indexed ? index->fixed[at].command
            : cache->layout->paint_order_count == cache->layout->count
                ? cache->layout->paint_order[at] : at;
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX) continue;
        const FixedRange *range = &cache->layout->fixed_ranges[range_index];
        if (bounded_only && range->scroll_end == INT_MAX) continue;
        if (range->scroll_end != INT_MAX
            && scroll_y >= range->scroll_end) continue;
        {
            FixedScreenCommand fixed;
            if (!fixed_screen_command_geometry(
                    cache, range, i, viewport_width, viewport_height,
                    &fixed)) continue;
            if (range->clip_node != NULL) {
                /* The clip-path ancestor scrolls with the document. */
                const LayoutNodeBox *owner = layout_box_for_node(
                    cache->layout, range->clip_node);
                if (owner == NULL) continue;
                int inset_x = owner->clip_inset_left;
                int inset_y = owner->clip_inset_top;
                int left = render_saturating_add_int(owner->x, inset_x);
                int right = render_saturating_add_int(
                    owner->x, owner->width - inset_x);
                int top = render_saturating_subtract_int(
                    render_saturating_add_int(owner->y, inset_y), scroll_y);
                int bottom = render_saturating_subtract_int(
                    render_saturating_add_int(
                        owner->y, owner->height - inset_y), scroll_y);
                if (left > fixed.clip_left) fixed.clip_left = left;
                if (right < fixed.clip_right) fixed.clip_right = right;
                if (top > fixed.clip_top) fixed.clip_top = top;
                if (bottom < fixed.clip_bottom) fixed.clip_bottom = bottom;
                if (fixed.clip_right <= fixed.clip_left
                    || fixed.clip_bottom <= fixed.clip_top) continue;
            }
            RasterTarget clipped = target;
            clipped.left = fixed.clip_left;
            clipped.top = fixed.clip_top;
            clipped.right = fixed.clip_right;
            clipped.bottom = fixed.clip_bottom;
            clipped.rounded_clips = fixed.rounded_clips;
            clipped.rounded_clip_count = fixed.rounded_clip_count;
#ifdef TILEFINCH_LIBRARY_DISPLAY
            damage_ink_command(cache, &fixed.command, clipped.left,
                               clipped.top, clipped.right, clipped.bottom, 0);
#endif
            rasterize_command_copy(cache, &clipped, &fixed.command, i);
        }
    }
}

static bool layout_has_fixed_backdrop(const LayoutDocument *layout,
                                      int viewport_width,
                                      int viewport_height)
{
    if (layout == NULL) return false;
    for (size_t range_index = 0; range_index < layout->fixed_count;
         range_index++) {
        const FixedRange *range = &layout->fixed_ranges[range_index];
        if (range->scroll_end != INT_MAX) continue;
        size_t end = range->command_end < layout->count
            ? range->command_end : layout->count;
        for (size_t i = range->command_start; i < end; i++) {
            const DrawCommand *command = &layout->commands[i];
            if (command->type == DRAW_IMAGE && command->z_index < 0
                && command->width >= viewport_width
                && command->height >= viewport_height) return true;
        }
    }
    return false;
}

static void paint_scroll_indicator(const TileCache *cache, uint16_t *frame,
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
    damage_ink(cache, thumb_x, thumb_y, thumb_x + 7,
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

bool render_write_frame_ppm(const char *path, const uint16_t *frame,
                            size_t frame_pixels, int width, int height)
{
    if (path == NULL || frame == NULL || width <= 0 || height <= 0
        || (size_t) width > SIZE_MAX / (size_t) height) return false;
    size_t pixels = (size_t) width * (size_t) height;
    if (pixels > frame_pixels) return false;
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    (void) tilefinch_platform_file_printf(file, "P6\n%d %d\n255\n",
                                          width, height);
    /* Convert in bounded chunks and write each with one fwrite; the former
       three fputc calls per pixel dominated capture cost. */
    enum { RENDER_PPM_CHUNK_PIXELS = 1024 };
    unsigned char chunk[RENDER_PPM_CHUNK_PIXELS * 3];
    for (size_t at = 0; at < pixels;) {
        size_t batch = pixels - at < RENDER_PPM_CHUNK_PIXELS
                       ? pixels - at : RENDER_PPM_CHUNK_PIXELS;
        unsigned char *out = chunk;
        for (size_t i = 0; i < batch; i++) {
            uint16_t value = frame[at + i];
            *out++ = (unsigned char) (
                tilefinch_rgb565_red_code(value) * 255u / 31u);
            *out++ = (unsigned char) (
                tilefinch_rgb565_green_code(value) * 255u / 63u);
            *out++ = (unsigned char) (
                tilefinch_rgb565_blue_code(value) * 255u / 31u);
        }
        if (fwrite(chunk, 1, batch * 3, file) != batch * 3) break;
        at += batch;
    }
    bool ok = ferror(file) == 0;
    return fclose(file) == 0 && ok;
}

static void focus_pixel(uint16_t *frame, int viewport_width,
                        int viewport_height, int x, int y, uint16_t color)
{
    if (x >= 0 && y >= 0 && x < viewport_width && y < viewport_height) {
        frame[(size_t) y * viewport_width + x] = color;
    }
}

void render_paint_focus_outline(uint16_t *frame, size_t frame_pixels,
                                int viewport_width, int viewport_height,
                                int x, int y, int width, int height)
{
    if (frame == NULL || viewport_width <= 0 || viewport_height <= 0
        || frame_pixels < (size_t) viewport_width * viewport_height
        || width <= 0 || height <= 0) return;
    int left = x - 2, top = y - 2;
    int right = x + width + 1, bottom = y + height + 1;
    uint16_t white = rgb565(0xffffff);
    uint16_t blue = rgb565(0x0a84ff);
    for (int px = left; px <= right; px++) {
        focus_pixel(frame, viewport_width, viewport_height, px, top, white);
        focus_pixel(frame, viewport_width, viewport_height, px, bottom, white);
        focus_pixel(frame, viewport_width, viewport_height, px, top + 1, blue);
        focus_pixel(frame, viewport_width, viewport_height, px, bottom - 1,
                    blue);
    }
    for (int py = top; py <= bottom; py++) {
        focus_pixel(frame, viewport_width, viewport_height, left, py, white);
        focus_pixel(frame, viewport_width, viewport_height, right, py, white);
        focus_pixel(frame, viewport_width, viewport_height, left + 1, py, blue);
        focus_pixel(frame, viewport_width, viewport_height, right - 1, py,
                    blue);
    }
}

static bool focus_outline_pattern(
    unsigned style, int position, int thickness)
{
    if (style == STYLE_OUTLINE_SOLID) return true;
    int unit = thickness > 0 ? thickness : 1;
    if (style == STYLE_OUTLINE_DASHED) unit *= 3;
    return ((position / unit) & 1) == 0;
}

static void paint_authored_focus_pixel(
    uint16_t *frame, int viewport_width, int viewport_height,
    int x, int y, uint32_t color, unsigned alpha)
{
    if (x < 0 || y < 0 || x >= viewport_width || y >= viewport_height
        || alpha == 0) return;
    size_t index = (size_t) y * (size_t) viewport_width + (size_t) x;
    frame[index] = alpha == 255u
        ? rgb565(color) : blend_rgb565(frame[index], color, alpha);
}

void render_paint_authored_focus_outline(
    uint16_t *frame, size_t frame_pixels,
    int viewport_width, int viewport_height,
    int x, int y, int width, int height,
    int outline_width, int outline_offset, unsigned outline_style,
    uint32_t color, uint8_t alpha)
{
    if (frame == NULL || viewport_width <= 0 || viewport_height <= 0
        || frame_pixels < (size_t) viewport_width * viewport_height
        || width <= 0 || height <= 0 || outline_width <= 0
        || outline_style == STYLE_OUTLINE_NONE || alpha == 0) return;
    if (outline_width > 16) outline_width = 16;
    int outset = outline_offset + outline_width;
    int left = x - outset, top = y - outset;
    int right = x + width + outset - 1;
    int bottom = y + height + outset - 1;
    for (int line = 0; line < outline_width; line++) {
        int line_left = left + line, line_top = top + line;
        int line_right = right - line, line_bottom = bottom - line;
        if (line_left > line_right || line_top > line_bottom) break;
        for (int px = line_left; px <= line_right; px++) {
            int position = px - line_left;
            if (!focus_outline_pattern(
                    outline_style, position, outline_width)) continue;
            paint_authored_focus_pixel(
                frame, viewport_width, viewport_height,
                px, line_top, color, alpha);
            paint_authored_focus_pixel(
                frame, viewport_width, viewport_height,
                px, line_bottom, color, alpha);
        }
        for (int py = line_top + 1; py < line_bottom; py++) {
            int position = py - line_top;
            if (!focus_outline_pattern(
                    outline_style, position, outline_width)) continue;
            paint_authored_focus_pixel(
                frame, viewport_width, viewport_height,
                line_left, py, color, alpha);
            paint_authored_focus_pixel(
                frame, viewport_width, viewport_height,
                line_right, py, color, alpha);
        }
    }
}

void render_paint_find_highlight(
    uint16_t *frame, size_t frame_pixels,
    int viewport_width, int viewport_height,
    int x, int y, int width, int height, bool current)
{
    if (frame == NULL || viewport_width <= 0 || viewport_height <= 0
        || frame_pixels < (size_t) viewport_width * viewport_height
        || width <= 0 || height <= 0) return;
    int left = x < 0 ? 0 : x;
    int top = y < 0 ? 0 : y;
    int64_t right_wide = (int64_t) x + (int64_t) width;
    int64_t bottom_wide = (int64_t) y + (int64_t) height;
    int right = right_wide > viewport_width
        ? viewport_width : (int) right_wide;
    int bottom = bottom_wide > viewport_height
        ? viewport_height : (int) bottom_wide;
    if (left >= right || top >= bottom) return;
    uint32_t fill = current ? UINT32_C(0xff9f0a) : UINT32_C(0xffd60a);
    unsigned alpha = current ? 112u : 72u;
    uint16_t border = rgb565(current ? UINT32_C(0xff7a00)
                                     : UINT32_C(0xd6a900));
    for (int py = top; py < bottom; py++) {
        size_t row = (size_t) py * (size_t) viewport_width;
        for (int px = left; px < right; px++) {
            size_t index = row + (size_t) px;
            frame[index] = blend_rgb565(frame[index], fill, alpha);
        }
    }
    if (!current) return;
    for (int px = left; px < right; px++) {
        frame[(size_t) top * (size_t) viewport_width + (size_t) px] = border;
        frame[(size_t) (bottom - 1) * (size_t) viewport_width
              + (size_t) px] = border;
    }
    for (int py = top; py < bottom; py++) {
        frame[(size_t) py * (size_t) viewport_width + (size_t) left] = border;
        frame[(size_t) py * (size_t) viewport_width
              + (size_t) (right - 1)] = border;
    }
}

#include "render/canvas_frame.inc"

static void copy_tile_to_frame(const RenderTile *tile, uint16_t *frame,
                               int scroll_y, int viewport_width,
                               int viewport_height)
{
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (damage_composing != NULL && frame == damage_composing->frame) {
        damage_copy_tile(damage_composing, tile, frame, scroll_y,
                         viewport_width, viewport_height);
        return;
    }
#endif
    int tile_left = tile->tile_x * TILEFINCH_TILE_SIZE;
    int tile_top = tile->tile_y * TILEFINCH_TILE_SIZE;
    int x0 = tile_left < 0 ? 0 : tile_left;
    int y0 = tile_top < scroll_y ? scroll_y : tile_top;
    int x1 = tile_left + TILEFINCH_TILE_SIZE < viewport_width
             ? tile_left + TILEFINCH_TILE_SIZE : viewport_width;
    int y1 = tile_top + TILEFINCH_TILE_SIZE < scroll_y + viewport_height
             ? tile_top + TILEFINCH_TILE_SIZE : scroll_y + viewport_height;
    for (int world_y = y0; world_y < y1; world_y++) {
        int screen_y = world_y - scroll_y;
        int local_y = world_y - tile_top;
        int local_x = x0 - tile_left;
        memcpy(frame + (size_t) screen_y * viewport_width + x0,
               tile->pixels + (size_t) local_y * TILEFINCH_TILE_SIZE + local_x,
               (size_t) (x1 - x0) * sizeof(*frame));
    }
}

/* The classic "not painted yet" pattern: 16 px checks, light greys (dark
   under forced dark). Scrolling never waits for raster; this marks where
   content is still coming. */
static void checkerboard_tile_to_frame(const TileCache *cache, int tile_x,
                                       int tile_y, uint16_t *frame,
                                       int scroll_y, int viewport_width,
                                       int viewport_height)
{
    uint16_t light = cache->forced_dark ? 0x3186u : 0xef7du;
    uint16_t dark = cache->forced_dark ? 0x2104u : 0xd69au;
    int tile_left = tile_x * TILEFINCH_TILE_SIZE;
    int tile_top = tile_y * TILEFINCH_TILE_SIZE;
    int x0 = tile_left < 0 ? 0 : tile_left;
    int y0 = tile_top < scroll_y ? scroll_y : tile_top;
    int x1 = tile_left + TILEFINCH_TILE_SIZE < viewport_width
             ? tile_left + TILEFINCH_TILE_SIZE : viewport_width;
    int y1 = tile_top + TILEFINCH_TILE_SIZE < scroll_y + viewport_height
             ? tile_top + TILEFINCH_TILE_SIZE : scroll_y + viewport_height;
    for (int world_y = y0; world_y < y1; world_y++) {
        uint16_t *row = frame + (size_t) (world_y - scroll_y) * viewport_width;
        for (int x = x0; x < x1; x++) {
            row[x] = (((x >> 4) ^ (world_y >> 4)) & 1) ? dark : light;
        }
    }
}

void tile_cache_cancel_frame_work(TileCache *cache)
{
    if (cache == NULL) return;
    if (cache->frame_work.pending) cache->frame_jobs_cancelled++;
    memset(&cache->frame_work, 0, sizeof(cache->frame_work));
    cache->canvas_paint_pending = false;
    (void) held_image_release(cache);
}

/* A held decode outlives a call only while a frame's bounded tile work is
   still pending (the page's frame job, whose slices run back to back); a
   pass anything else runs (paint-ahead, a frame already complete) frees it
   before the caller's other work can see less free memory. */
static void held_image_end_call(TileCache *cache)
{
    if (!cache->frame_work.pending) (void) held_image_release(cache);
}

void tile_cache_end_paint_pass(TileCache *cache)
{
    if (cache != NULL) (void) held_image_release(cache);
}

void tile_cache_hold_decodes(TileCache *cache, bool enabled)
{
    if (cache == NULL) return;
    cache->hold_decodes = enabled;
    if (!enabled) (void) held_image_release(cache);
}

bool tile_cache_frame_work_pending(const TileCache *cache)
{
    return cache != NULL && cache->frame_work.pending;
}

bool tile_cache_canvas_frame_work_pending(const TileCache *cache)
{
    return cache != NULL
        && (cache->canvas_paint_pending
            || ((cache->frame_work.pending || cache->frame_work.ready)
                && cache->frame_work.canvas_paint));
}

static bool frame_work_matches(const RenderFrameWork *work, int scroll_y,
                               int viewport_width, int viewport_height)
{
    return work != NULL && (work->pending || work->ready)
        && work->scroll_y == scroll_y
        && work->viewport_width == viewport_width
        && work->viewport_height == viewport_height;
}

static void tile_cache_schedule_frame_work(TileCache *cache, int scroll_y,
                                           int viewport_width,
                                           int viewport_height)
{
    RenderFrameWork *work = &cache->frame_work;
    if (frame_work_matches(work, scroll_y, viewport_width, viewport_height)) {
        return;
    }
    bool canvas_paint = cache->canvas_paint_pending;
    tile_cache_cancel_frame_work(cache);
    tile_cache_sync_visual_scroll(cache);
    int first_tx = 0;
    int last_tx = (viewport_width - 1) / TILEFINCH_TILE_SIZE;
    int first_ty = scroll_y / TILEFINCH_TILE_SIZE;
    int last_ty = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
    size_t columns = (size_t) (last_tx - first_tx + 1);
    size_t rows = (size_t) (last_ty - first_ty + 1);
    size_t required = columns * rows;
    size_t selected = required < cache->tile_capacity
        ? required : cache->tile_capacity;
    size_t first = 0;
    if (required > selected
        && (!cache->last_frame_scroll_valid
            || scroll_y >= cache->last_frame_scroll_y)) {
        first = required - selected;
    }
    *work = (RenderFrameWork) {
        .scroll_y = scroll_y,
        .viewport_width = viewport_width,
        .viewport_height = viewport_height,
        .first_tx = first_tx,
        .first_ty = first_ty,
        .columns = columns,
        .required_tiles = required,
        .next_ordinal = first,
        .end_ordinal = first + selected,
        .pending = selected != 0,
        .ready = selected == 0,
        .canvas_paint = canvas_paint
    };
    cache->canvas_paint_pending = false;
    cache->frame_jobs_scheduled++;
    if (work->ready) cache->frame_jobs_completed++;
}

RenderFrameWorkResult tile_cache_prepare_frame_bounded(
    TileCache *cache, int scroll_y, int viewport_width, int viewport_height,
    uint64_t budget_us, size_t maximum_units)
{
    return tile_cache_prepare_frame_bounded_cancelable(
        cache, scroll_y, viewport_width, viewport_height,
        budget_us, maximum_units, NULL);
}

static RenderFrameWorkResult frame_work_run(
    TileCache *cache, int scroll_y, int viewport_width, int viewport_height,
    uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation);

RenderFrameWorkResult tile_cache_prepare_frame_bounded_cancelable(
    TileCache *cache, int scroll_y, int viewport_width, int viewport_height,
    uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation)
{
    RenderFrameWorkResult result = frame_work_run(
        cache, scroll_y, viewport_width, viewport_height, budget_us,
        maximum_units, cancellation);
    if (cache != NULL) held_image_end_call(cache);
    return result;
}

static RenderFrameWorkResult frame_work_run(
    TileCache *cache, int scroll_y, int viewport_width, int viewport_height,
    uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation)
{
    if (cache != NULL && cache->preparation_polling)
        return RENDER_FRAME_WORK_PENDING;
    if (cache == NULL || cache->tiles == NULL || viewport_width <= 0
        || viewport_height <= 0 || scroll_y < 0) {
        return RENDER_FRAME_WORK_FAILED;
    }
    if (tilefinch_cancellation_requested(cancellation)) {
        tile_cache_cancel_frame_work(cache);
        return RENDER_FRAME_WORK_CANCELLED;
    }
    (void) tile_cache_canvas_materialize(cache);
    scroll_y = viewport_css_to_device(
        &cache->source_layout->viewport, scroll_y);
    int maximum_scroll = cache->layout->height - viewport_height;
    if (maximum_scroll < 0) maximum_scroll = 0;
    if (scroll_y > maximum_scroll) scroll_y = maximum_scroll;
    tile_cache_schedule_frame_work(
        cache, scroll_y, viewport_width, viewport_height);
    RenderFrameWork *work = &cache->frame_work;
    if (work->required_tiles > cache->tile_capacity
        && cache->frame_scratch_tile == NULL) {
        cache->frame_scratch_tile = budget_malloc(
            cache->budget, sizeof(*cache->frame_scratch_tile));
        if (cache->frame_scratch_tile == NULL) {
            tile_cache_cancel_frame_work(cache);
            return RENDER_FRAME_WORK_FAILED;
        }
    }
    if (work->ready) return RENDER_FRAME_WORK_READY;
    if (budget_us == 0) {
        return RENDER_FRAME_WORK_PENDING;
    }

    uint64_t started = render_now_us();
    size_t units = 0;
    size_t visits = 0;
    cache->frame_job_slices++;
    while (work->next_ordinal < work->end_ordinal) {
        /* Tiles are coherent here and the composed frame is untouched. A
           queued controller action gets the next owner turn, without
           cancelling a render or discarding completed tile work. */
        if (!render_platform_cooperate(cache, "render-input-boundary", units,
                                       TILEFINCH_COOPERATE_RENDER_INPUT)) break;
        if (tilefinch_cancellation_requested(cancellation)) {
            tile_cache_cancel_frame_work(cache);
            return RENDER_FRAME_WORK_CANCELLED;
        }
        if (visits != 0 && render_now_us() - started >= budget_us) break;
#ifdef TILEFINCH_LIBRARY
        if (tf_turn && tf_turn->phase == TILEFINCH_PHASE_PAINT &&
            !tf_turn_admit(TILEFINCH_PHASE_PAINT)) break;
#endif
        size_t ordinal = work->next_ordinal;
        int tx = work->first_tx + (int) (ordinal % work->columns);
        int ty = work->first_ty + (int) (ordinal / work->columns);
        RenderTile *resident = find_tile(cache, tx, ty);
        visits++;
        if (resident != NULL) {
            /* A warm viewport must not wait one frame per cached tile.
               Only raster misses consume the expensive-unit allowance;
               resident checks still obey the deadline and bounded range. */
            cache->hits++;
            resident->last_used = ++cache->clock;
            work->next_ordinal++;
            continue;
        }
        if (units == maximum_units) break;
        work->next_ordinal++;
        uint64_t unit_started = render_now_us();
        if (render_tile_miss(cache, tx, ty, NULL, true) == NULL) {
            tile_cache_cancel_frame_work(cache);
            return tilefinch_cancellation_requested(cancellation)
                ? RENDER_FRAME_WORK_CANCELLED
                : RENDER_FRAME_WORK_FAILED;
        }
        uint64_t unit_elapsed = render_now_us() - unit_started;
        if (unit_elapsed > cache->max_frame_job_unit_us) {
            cache->max_frame_job_unit_us = unit_elapsed;
        }
        units++;
        cache->frame_job_units++;
#ifdef TILEFINCH_LIBRARY
        if (tf_turn) ++tf_turn->report->raster_tiles;
#endif
        if (tilefinch_cancellation_requested(cancellation)) {
            tile_cache_cancel_frame_work(cache);
            return RENDER_FRAME_WORK_CANCELLED;
        }
    }
    uint64_t elapsed = render_now_us() - started;
    cache->frame_job_us += elapsed;
    if (elapsed > cache->max_frame_job_slice_us) {
        cache->max_frame_job_slice_us = elapsed;
    }
    if (elapsed > budget_us) cache->frame_job_slice_overruns++;
    if (work->next_ordinal == work->end_ordinal) {
        work->pending = false;
        work->ready = true;
        cache->frame_jobs_completed++;
        return RENDER_FRAME_WORK_READY;
    }
    if (elapsed >= budget_us) cache->frame_job_budget_exhaustions++;
    return RENDER_FRAME_WORK_PENDING;
}

bool tile_cache_compose_resident(TileCache *cache, int scroll_y,
                                 int viewport_width, int viewport_height)
{
    if (cache == NULL || cache->tiles == NULL || cache->frame == NULL
        || cache->frame_composing || cache->preparation_polling
        || viewport_width != cache->last_frame_viewport_width
        || viewport_height != cache->last_frame_viewport_height
        || tile_cache_canvas_deferral(cache) != NULL) return false;
    if (scroll_y > cache->last_frame_maximum_scroll)
        scroll_y = cache->last_frame_maximum_scroll;
    if (scroll_y < 0) scroll_y = 0;
    int last_tx = (viewport_width - 1) / TILEFINCH_TILE_SIZE;
    int first_ty = scroll_y / TILEFINCH_TILE_SIZE;
    int last_ty = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_untracked_write(cache);
#endif
    for (int ty = first_ty; ty <= last_ty; ty++) {
        for (int tx = 0; tx <= last_tx; tx++) {
            const RenderTile *tile = find_tile(cache, tx, ty);
            if (tile != NULL)
                copy_tile_to_frame(tile, cache->frame, scroll_y,
                                   viewport_width, viewport_height);
            else
                checkerboard_tile_to_frame(cache, tx, ty, cache->frame,
                                           scroll_y, viewport_width,
                                           viewport_height);
        }
    }
    cache->last_frame_scroll_valid = false;
    return true;
}

bool tile_cache_render_frame(TileCache *cache, int scroll_y,
                             int viewport_width, int viewport_height,
                             const char *output_path)
{
    if (cache != NULL && cache->preparation_polling) return false;
    if (cache == NULL || cache->tiles == NULL || viewport_width <= 0
        || viewport_height <= 0 || viewport_width > TILEFINCH_MAX_WIDTH
        || viewport_height > TILEFINCH_MAX_HEIGHT
        || scroll_y < 0) return false;
    /* Tile composition may keep unchanged frame rows; give them the
       deferred canvas pixels first (or force a full repaint). */
    (void) tile_cache_canvas_materialize(cache);
    cache->placeholder_tiles = 0;
    if (!cache->placeholder_missing) {
        if (cache->frame_work.pending) tile_cache_cancel_frame_work(cache);
        cache->frame_work.ready = false;
    }
    uint64_t started = render_now_us();
    tile_cache_sync_visual_scroll(cache);
    scroll_y = viewport_css_to_device(&cache->source_layout->viewport,
                                      scroll_y);
    int maximum_scroll = cache->layout->height - viewport_height;
    if (maximum_scroll < 0) maximum_scroll = 0;
    if (scroll_y > maximum_scroll) scroll_y = maximum_scroll;
    size_t pixels = (size_t) viewport_width * (size_t) viewport_height;
    bool temporary_frame = cache->frame == NULL;
    uint16_t *frame = temporary_frame
                      ? budget_malloc(cache->budget, pixels * sizeof(*frame))
                      : cache->frame;
    if (!temporary_frame && cache->frame_pixels < pixels) return false;
    if (frame == NULL) return false;
    /*
     * Prepare overflow geometry before any optional frame scratch allocation.
     * Besides making the cache available for the overlay pass, this keeps an
     * allocation failure in the geometry accelerator local to that optional
     * accelerator: rendering can then take its exact scan fallback while the
     * independent tile admission path remains free to allocate its scratch.
     */
    if (cache->layout->command_flags != NULL) {
        (void) overflow_cache_prepare(cache);
    }
    bool fixed_cached = cache->layout->fixed_count != 0
        && build_fixed_cache(cache, viewport_width, viewport_height);
    /* All expensive reusable preparation precedes the first framebuffer
       write. No cooperative presentation may sample a half-composed frame. */
    (void) render_platform_cooperate(cache, "render-compose", 1u,
                                     TILEFINCH_COOPERATE_RENDER_COMPOSE);
    cache->frame_composing = true;
    tilefinch_platform_render_shell_borrow_begin();
    uint64_t phase_started = render_now_us();
    uint64_t phase_elapsed = phase_started - started;
    cache->frame_setup_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_setup_us) {
        cache->max_frame_setup_us = phase_elapsed;
    }
    bool ok = true;
    int first_tx = 0;
    int last_tx = (viewport_width - 1) / TILEFINCH_TILE_SIZE;
    int first_ty = scroll_y / TILEFINCH_TILE_SIZE;
    int last_ty = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
    size_t columns = (size_t) (last_tx - first_tx + 1);
    size_t rows = (size_t) (last_ty - first_ty + 1);
    size_t required_tiles = columns * rows;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_compose_begin(cache, frame, scroll_y, viewport_width,
                         viewport_height, TF_COMPOSE_TILES,
                         cache->layout->fixed_count != 0 && fixed_cached);
#endif
    if (required_tiles > cache->tile_capacity && required_tiles <= 64u) {
        uint64_t resident = 0;
        size_t ordinal = 0;
        for (int ty = first_ty; ty <= last_ty; ty++) {
            for (int tx = first_tx; tx <= last_tx; tx++, ordinal++) {
                RenderTile *tile = find_tile(cache, tx, ty);
                if (tile == NULL) {
                    cache->misses++;
                    continue;
                }
                resident |= UINT64_C(1) << ordinal;
                cache->hits++;
                cache->frame_preserved_tiles++;
                tile->last_used = ++cache->clock;
                copy_tile_to_frame(tile, frame, scroll_y, viewport_width,
                                   viewport_height);
            }
        }
        if (cache->placeholder_missing) {
            ordinal = 0;
            for (int ty = first_ty; ty <= last_ty; ty++) {
                for (int tx = first_tx; tx <= last_tx; tx++, ordinal++) {
                    if ((resident & (UINT64_C(1) << ordinal)) != 0) continue;
                    checkerboard_tile_to_frame(cache, tx, ty, frame, scroll_y,
                                               viewport_width,
                                               viewport_height);
                    cache->placeholder_tiles++;
                }
            }
        } else {
            if (cache->frame_scratch_tile == NULL) {
                cache->frame_scratch_tile = budget_malloc(
                    cache->budget, sizeof(*cache->frame_scratch_tile));
            }
            if (cache->frame_scratch_tile != NULL) {
                uint64_t required_mask = required_tiles == 64u
                    ? UINT64_MAX : (UINT64_C(1) << required_tiles) - 1u;
                uint64_t desired = 0;
                if (cache->last_frame_scroll_valid
                    && scroll_y == cache->last_frame_scroll_y) {
                    desired = resident;
                    size_t desired_count = 0;
                    for (uint64_t bits = desired; bits != 0; bits &= bits - 1u) {
                        desired_count++;
                    }
                    for (size_t at = required_tiles;
                         at != 0 && desired_count < cache->tile_capacity;) {
                        at--;
                        uint64_t bit = UINT64_C(1) << at;
                        if (desired & bit) continue;
                        desired |= bit;
                        desired_count++;
                    }
                } else if (cache->last_frame_scroll_valid
                           && scroll_y < cache->last_frame_scroll_y) {
                    desired = (UINT64_C(1) << cache->tile_capacity) - 1u;
                } else {
                    size_t first_desired = required_tiles - cache->tile_capacity;
                    desired = required_mask
                        & ~((UINT64_C(1) << first_desired) - 1u);
                }
                uint64_t missing = required_mask & ~resident;
                ordinal = 0;
                for (int ty = first_ty; ty <= last_ty && ok; ty++) {
                    for (int tx = first_tx; tx <= last_tx && ok;
                         tx++, ordinal++) {
                        uint64_t bit = UINT64_C(1) << ordinal;
                        if (!(missing & bit) || (desired & bit)) continue;
                        RenderTile *scratch = cache->frame_scratch_tile;
                        scratch->valid = true;
                        scratch->tile_x = tx;
                        scratch->tile_y = ty;
                        scratch->last_used = ++cache->clock;
                        rasterize_tile(cache, scratch);
                        copy_tile_to_frame(scratch, frame, scroll_y,
                                           viewport_width, viewport_height);
                    }
                }
                ordinal = 0;
                for (int ty = first_ty; ty <= last_ty && ok; ty++) {
                    for (int tx = first_tx; tx <= last_tx && ok;
                         tx++, ordinal++) {
                        uint64_t bit = UINT64_C(1) << ordinal;
                        if (!(missing & bit) || !(desired & bit)) continue;
                        RenderTile *victim = tile_victim_outside_set(
                            cache, desired, first_tx, first_ty, columns, rows);
                        RenderTile *tile = render_tile_miss(
                            cache, tx, ty, victim, false);
                        if (tile == NULL) { ok = false; break; }
                        copy_tile_to_frame(tile, frame, scroll_y, viewport_width,
                                           viewport_height);
                    }
                }
            } else {
                RenderTile *churn = NULL;
                ordinal = 0;
                for (int ty = first_ty; ty <= last_ty && ok; ty++) {
                    for (int tx = first_tx; tx <= last_tx && ok;
                         tx++, ordinal++) {
                        if ((resident & (UINT64_C(1) << ordinal)) != 0) continue;
                        RenderTile *victim = tile_victim(cache);
                        if (victim != NULL && victim->valid) {
                            if (churn == NULL) churn = victim;
                            victim = churn;
                        }
                        RenderTile *tile = render_tile_miss(
                            cache, tx, ty, victim, false);
                        if (tile == NULL) { ok = false; break; }
                        copy_tile_to_frame(tile, frame, scroll_y, viewport_width,
                                           viewport_height);
                    }
                }
            }
        }
    } else {
        for (int ty = first_ty; ty <= last_ty && ok; ty++) {
            for (int tx = first_tx; tx <= last_tx && ok; tx++) {
                if (cache->placeholder_missing) {
                    RenderTile *resident_tile = find_tile(cache, tx, ty);
                    if (resident_tile == NULL) {
                        checkerboard_tile_to_frame(
                            cache, tx, ty, frame, scroll_y, viewport_width,
                            viewport_height);
                        cache->placeholder_tiles++;
                        continue;
                    }
                    cache->hits++;
                    resident_tile->last_used = ++cache->clock;
                    copy_tile_to_frame(resident_tile, frame, scroll_y,
                                       viewport_width, viewport_height);
                    continue;
                }
                RenderTile *tile = ensure_tile(cache, tx, ty);
                if (tile == NULL) { ok = false; break; }
                copy_tile_to_frame(tile, frame, scroll_y, viewport_width,
                                   viewport_height);
            }
        }
    }
    uint64_t phase_finished = render_now_us();
    phase_elapsed = phase_finished - phase_started;
    cache->frame_tile_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_tile_us) {
        cache->max_frame_tile_us = phase_elapsed;
    }
    phase_started = phase_finished;
    if (ok) paint_overflow_commands(cache, frame, scroll_y, viewport_width,
                                    viewport_height);
    phase_finished = render_now_us();
    phase_elapsed = phase_finished - phase_started;
    cache->frame_overflow_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_overflow_us) {
        cache->max_frame_overflow_us = phase_elapsed;
    }
    phase_started = phase_finished;
    if (ok) paint_sticky_overlays(cache, frame, scroll_y, viewport_width,
                                  viewport_height, 0);
    phase_finished = render_now_us();
    phase_elapsed = phase_finished - phase_started;
    cache->frame_sticky_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_sticky_us) {
        cache->max_frame_sticky_us = phase_elapsed;
    }
    phase_started = phase_finished;
    if (ok && cache->layout->fixed_count != 0) {
        if (fixed_cached) {
            bool bounded_first = false;
            (void) fixed_cache_composition_order(
                cache->layout, &bounded_first);
            if (bounded_first) {
                paint_fixed_overlays(cache, frame, scroll_y, viewport_width,
                                     viewport_height, true);
            }
            paint_cached_fixed_overlays(cache, frame, viewport_width,
                                        viewport_height);
            if (!bounded_first) {
                paint_fixed_overlays(cache, frame, scroll_y, viewport_width,
                                     viewport_height, true);
            }
        } else {
            paint_fixed_overlays(cache, frame, scroll_y, viewport_width,
                                 viewport_height, false);
        }
    }
    phase_finished = render_now_us();
    phase_elapsed = phase_finished - phase_started;
    cache->frame_fixed_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_fixed_us) {
        cache->max_frame_fixed_us = phase_elapsed;
    }
    phase_started = phase_finished;
    if (ok) paint_scroll_indicator(cache, frame, scroll_y, viewport_width,
                                   viewport_height);
    phase_finished = render_now_us();
    cache->frame_indicator_us += phase_finished - phase_started;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    damage_compose_end(cache, frame, ok, TF_COMPOSE_TILES);
#endif
    if (ok) {
        cache->last_frame_scroll_y = scroll_y;
        cache->last_frame_maximum_scroll = maximum_scroll;
        cache->last_frame_viewport_width = viewport_width;
        cache->last_frame_viewport_height = viewport_height;
        cache->last_frame_scroll_valid = true;
        cache->presented_scroll_y = scroll_y;
        cache->presented_scroll_valid = true;
    }
    if (ok && output_path != NULL) {
        uint64_t write_started = render_now_us();
        ok = render_write_frame_ppm(
            output_path, frame,
            temporary_frame ? pixels : cache->frame_pixels,
            viewport_width, viewport_height);
        cache->frame_io_us += render_now_us() - write_started;
    }
    if (temporary_frame) budget_free(cache->budget, frame);
    /* The frame's paint pass is over (a placeholder frame, drawn while
       bounded slices still paint its tiles, is not the end of it). */
    if (!cache->frame_work.pending) (void) held_image_release(cache);
    tilefinch_platform_render_shell_borrow_end();
    cache->frame_composing = false;
    (void) render_platform_cooperate(cache, "render-compose", 0u,
                                     TILEFINCH_COOPERATE_RENDER_COMPOSE);
    uint64_t elapsed = render_now_us() - started;
    cache->frame_us += elapsed;
    if (elapsed > cache->max_frame_us) cache->max_frame_us = elapsed;
    cache->frames_rendered++;
    TILEFINCH_WORK_ADD(frames, 1);
    return ok;
}

enum {
    RENDER_IDLE_SCAN_UNIT = 32,
    RENDER_IDLE_MAXIMUM_OVERLAY_CANDIDATES = 512,
    RENDER_IDLE_MAXIMUM_OVERFLOW_CANDIDATES = 512,
    RENDER_IDLE_MAXIMUM_OVERLAY_IMAGE_PREWARMS = 4,
    RENDER_IDLE_MAXIMUM_OVERFLOW_IMAGE_PREWARMS = 4,
    RENDER_IDLE_MAXIMUM_GLYPH_CANDIDATES = 512,
    RENDER_IDLE_MAXIMUM_GLYPH_PREWARMS = 64,
    RENDER_IDLE_MAXIMUM_IMAGE_PIXELS = 8192,
    RENDER_IDLE_MAXIMUM_ENCODED_IMAGE_BYTES = 32 * 1024,
    /* One 60 Hz frame period: how long paint-ahead tiles may hold an idle
       turn (tile_cache_run_idle_work). */
    RENDER_IDLE_TILE_TURN_US = 16667
};

static void tile_cache_idle_begin_glyphs(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    /* Opt-in through the lab-only TILEFINCH_ENABLE_IDLE_GLYPH_WARM, so a
       build without the lab environment never enters the glyph stages. */
    if (!TILEFINCH_LAB_ENVIRONMENT || cache->idle_glyph_warming_disabled
        || cache->glyph_cache_capacity == 0
        || cache->layout->paint_order_count != cache->layout->count) {
        work->stage = RENDER_IDLE_WORK_COMPLETE;
        return;
    }
    int first = work->tile_y;
    int rows = (cache->layout->viewport.device_height
                + TILEFINCH_TILE_SIZE - 1) / TILEFINCH_TILE_SIZE;
    if (rows < 1) rows = 1;
    if (cache->layout->spatial_band_offsets != NULL && first >= 0
        && (size_t) first < cache->layout->spatial_band_count) {
        size_t last = (size_t) first + (size_t) rows - 1u;
        if (last >= cache->layout->spatial_band_count) {
            last = cache->layout->spatial_band_count - 1u;
        }
        work->glyph_band = (size_t) first;
        work->glyph_last_band = last;
        work->glyph_at = cache->layout->spatial_band_offsets[first];
        work->glyph_end = cache->layout->spatial_band_offsets[first + 1];
        work->stage = RENDER_IDLE_WORK_GLYPH_BAND;
    } else {
        work->glyph_fallback_order = 0;
        work->stage = RENDER_IDLE_WORK_GLYPH_FALLBACK;
    }
}

static bool idle_image_admitted(TileCache *cache,
                                const ImageResource *image,
                                const DrawCommand *command)
{
    if (cache == NULL || image == NULL || command == NULL
        || image->width <= 0 || image->height <= 0
        || command->width <= 0 || command->height <= 0
        || (size_t) image->width > SIZE_MAX / (size_t) image->height
        || (size_t) command->width > SIZE_MAX / (size_t) command->height) {
        return false;
    }
    size_t source_pixels = (size_t) image->width * (size_t) image->height;
    size_t target_pixels = (size_t) command->width * (size_t) command->height;
    bool admitted = source_pixels <= RENDER_IDLE_MAXIMUM_IMAGE_PIXELS
        && target_pixels <= RENDER_IDLE_MAXIMUM_IMAGE_PIXELS
        && (image->pixels != NULL
            || image->encoded_length
                   <= RENDER_IDLE_MAXIMUM_ENCODED_IMAGE_BYTES);
    if (cache->idle_work.allow_large_images) admitted = true;
    if (!admitted) cache->idle_image_admission_skips++;
    return admitted;
}

static bool prefetch_command_image(TileCache *cache,
                                   const DrawCommand *command,
                                   bool overflow)
{
    if (cache == NULL || command == NULL || command->type != DRAW_IMAGE || command->image == NULL
        || !image_resource_available(command->image)
        || !idle_image_admitted(cache, command->image, command)) return false;
    size_t builds_before = cache->decoded_image_builds
        + cache->scaled_image_builds;
    int pixel_width = 0, pixel_height = 0;
    unsigned char *temporary = NULL;
    bool grayscale = false;
    bool rgb565 = false;
    const unsigned char *pixels = image_pixels_for_command(
        cache, command->image, command, &pixel_width, &pixel_height,
        &temporary, &grayscale, &rgb565);
    image_command_done(cache, pixels, temporary);
    if (cache->decoded_image_builds + cache->scaled_image_builds
        > builds_before) {
        if (overflow) cache->overflow_images_prewarmed++;
        else cache->overlay_images_prewarmed++;
    }
    return true;
}

static bool prefetch_overflow_image(
    TileCache *cache, size_t order, int band_top, int band_bottom,
    size_t *warmed)
{
    if (cache == NULL || warmed == NULL
        || order >= cache->layout->paint_order_count) return false;
    size_t index = cache->layout->paint_order[order];
    if (index >= cache->layout->count
        || !(cache->layout->command_flags[index]
             & LAYOUT_COMMAND_OVERFLOW)) return false;
    const DrawCommand *command = &cache->layout->commands[index];
    int64_t command_bottom = (int64_t) command->y + command->height;
    if (command->type != DRAW_IMAGE || command->image == NULL
        || command->y >= band_bottom
        || command_bottom <= band_top
        || !image_resource_available(command->image)) return false;
    (void) prefetch_command_image(cache, command, true);
    (*warmed)++;
    return true;
}

void tile_cache_cancel_idle_work(TileCache *cache)
{
    if (cache == NULL) return;
    held_image_end_call(cache);
    if (!cache->idle_work.pending) return;
    cache->idle_jobs_cancelled++;
    memset(&cache->idle_work, 0, sizeof(cache->idle_work));
}

bool tile_cache_idle_work_pending(const TileCache *cache)
{
    return cache != NULL && cache->idle_work.pending;
}

static void tile_cache_complete_idle_work(TileCache *cache)
{
    cache->idle_jobs_completed++;
    cache->prefetch_rows++;
    memset(&cache->idle_work, 0, sizeof(cache->idle_work));
}

static void tile_cache_idle_begin_overflow(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    if (cache->layout->command_flags == NULL
        || cache->layout->paint_order_count != cache->layout->count) {
        tile_cache_idle_begin_glyphs(cache);
        return;
    }
    if (cache->layout->spatial_band_offsets != NULL
        && work->tile_y >= 0
        && (size_t) work->tile_y < cache->layout->spatial_band_count) {
        work->band_at =
            cache->layout->spatial_band_offsets[work->tile_y];
        work->band_end =
            cache->layout->spatial_band_offsets[work->tile_y + 1];
        work->stage = RENDER_IDLE_WORK_OVERFLOW_BAND;
    } else {
        work->fallback_order = 0;
        work->stage = RENDER_IDLE_WORK_OVERFLOW_FALLBACK;
    }
}

static void tile_cache_idle_advance_overlay_range(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    while (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY
           && work->range_index < cache->layout->sticky_count) {
        const StickyRange *range =
            &cache->layout->sticky_ranges[work->range_index];
        if (work->command_index < range->command_start) {
            work->command_index = range->command_start;
        }
        if (work->command_index < range->command_end
            && work->command_index < cache->layout->count) return;
        work->range_index++;
        work->command_index = 0;
    }
    if (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY) {
        work->stage = RENDER_IDLE_WORK_OVERLAY_FIXED;
        work->range_index = 0;
        work->command_index = 0;
    }
    while (work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED
           && work->range_index < cache->layout->fixed_count) {
        const FixedRange *range =
            &cache->layout->fixed_ranges[work->range_index];
        if (work->command_index < range->command_start) {
            work->command_index = range->command_start;
        }
        if (work->command_index < range->command_end
            && work->command_index < cache->layout->count) return;
        work->range_index++;
        work->command_index = 0;
    }
    if (work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED) {
        cache->overlay_images_prewarm_complete = true;
        tile_cache_idle_begin_overflow(cache);
    }
}

void tile_cache_schedule_prefetch_row(TileCache *cache, int world_y,
                                      int viewport_width)
{
    if (cache == NULL || cache->layout == NULL
        || cache->source_layout == NULL || world_y < 0
        || viewport_width <= 0) return;
    world_y = viewport_css_to_device(&cache->source_layout->viewport,
                                     world_y);
    int tile_y = world_y / TILEFINCH_TILE_SIZE;
    if (cache->idle_work.pending
        && cache->idle_work.tile_y == tile_y
        && cache->idle_work.viewport_width == viewport_width) return;
    /* tile_cache_prefetch_tile never evicts a viewport-resident tile. A
       cache that cannot hold one presented screen plus one speculative row
       (the PSP's eight tiles against twelve to sixteen on screen) has no
       victim to offer, so the row stage would only walk the tiles and
       count misses. Skip straight to the overlay/glyph stages instead. */
    int last_tile_x = (viewport_width - 1) / TILEFINCH_TILE_SIZE;
    int next_tile_x = 0;
    size_t extra_rows = 0;
    int row_step = 1;
    if (cache->last_frame_scroll_valid) {
        int first_y = cache->last_frame_scroll_y / TILEFINCH_TILE_SIZE;
        int last_y = (int) (((int64_t) cache->last_frame_scroll_y
                             + cache->last_frame_viewport_height - 1)
                            / TILEFINCH_TILE_SIZE);
        int columns = (cache->last_frame_viewport_width - 1)
                      / TILEFINCH_TILE_SIZE + 1;
        size_t resident = (size_t) (last_y - first_y + 1) * (size_t) columns;
        if (cache->tile_capacity <= resident) {
            next_tile_x = last_tile_x + 1;
        } else {
            /* Paint ahead as far as spare slots allow, up to two rows: one
               Page Down moves most of a screen (about two tile rows). */
            size_t rows_ahead = (cache->tile_capacity - resident)
                                / (size_t) columns;
            if (rows_ahead > 2u) rows_ahead = 2u;
            extra_rows = rows_ahead > 1u ? rows_ahead - 1u : 0u;
            if (tile_y < first_y) row_step = -1;
        }
    }
    tile_cache_cancel_idle_work(cache);
    uint64_t generation = cache->idle_work.generation + 1u;
    cache->idle_work = (RenderIdleWork) {
        .stage = RENDER_IDLE_WORK_TILES,
        .tile_y = tile_y,
        .viewport_width = viewport_width,
        .next_tile_x = next_tile_x,
        .last_tile_x = last_tile_x,
        .generation = generation,
        .extra_rows = extra_rows,
        .row_step = row_step,
        .prefetch_scroll_y = cache->last_frame_scroll_y,
        .pending = true
    };
    cache->idle_jobs_scheduled++;
}

static void tile_cache_run_overlay_unit(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    size_t scanned = 0;
    while (work->pending && scanned < RENDER_IDLE_SCAN_UNIT
           && work->overlay_candidates
                  < RENDER_IDLE_MAXIMUM_OVERLAY_CANDIDATES
           && work->overlay_images_warmed
                  < RENDER_IDLE_MAXIMUM_OVERLAY_IMAGE_PREWARMS
           && (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY
               || work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED)) {
        tile_cache_idle_advance_overlay_range(cache);
        if (work->stage != RENDER_IDLE_WORK_OVERLAY_STICKY
            && work->stage != RENDER_IDLE_WORK_OVERLAY_FIXED) break;
        const DrawCommand *command =
            &cache->layout->commands[work->command_index++];
        work->overlay_candidates++;
        scanned++;
        if (prefetch_command_image(cache, command, false)) {
            work->overlay_images_warmed++;
            break;
        }
    }
    if (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY
        || work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED) {
        if (work->overlay_candidates
                >= RENDER_IDLE_MAXIMUM_OVERLAY_CANDIDATES
            || work->overlay_images_warmed
                >= RENDER_IDLE_MAXIMUM_OVERLAY_IMAGE_PREWARMS) {
            cache->overlay_images_prewarm_complete = true;
            tile_cache_idle_begin_overflow(cache);
        } else {
            tile_cache_idle_advance_overlay_range(cache);
        }
    }
}

static void tile_cache_run_overflow_unit(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    int band_top = work->tile_y * TILEFINCH_TILE_SIZE;
    int band_bottom = band_top + TILEFINCH_TILE_SIZE;
    size_t scanned = 0;
    while (work->pending && scanned < RENDER_IDLE_SCAN_UNIT
           && work->overflow_candidates
                  < RENDER_IDLE_MAXIMUM_OVERFLOW_CANDIDATES
           && work->overflow_images_warmed
                  < RENDER_IDLE_MAXIMUM_OVERFLOW_IMAGE_PREWARMS) {
        size_t order = SIZE_MAX;
        if (work->stage == RENDER_IDLE_WORK_OVERFLOW_BAND) {
            if (work->band_at < work->band_end) {
                order = cache->layout->spatial_band_orders[work->band_at++];
            } else {
                work->stage = RENDER_IDLE_WORK_OVERFLOW_GLOBAL;
                continue;
            }
        } else if (work->stage == RENDER_IDLE_WORK_OVERFLOW_GLOBAL) {
            if (work->global_at < cache->layout->spatial_global_count) {
                order = cache->layout->spatial_global_orders[
                    work->global_at++];
            } else {
                tile_cache_idle_begin_glyphs(cache);
                break;
            }
        } else if (work->stage == RENDER_IDLE_WORK_OVERFLOW_FALLBACK) {
            if (work->fallback_order < cache->layout->count) {
                order = work->fallback_order++;
            } else {
                tile_cache_idle_begin_glyphs(cache);
                break;
            }
        } else {
            break;
        }
        work->overflow_candidates++;
        scanned++;
        if (order != SIZE_MAX && prefetch_overflow_image(
                cache, order, band_top, band_bottom,
                &work->overflow_images_warmed)) break;
    }
    if (work->overflow_candidates
            >= RENDER_IDLE_MAXIMUM_OVERFLOW_CANDIDATES
        || work->overflow_images_warmed
            >= RENDER_IDLE_MAXIMUM_OVERFLOW_IMAGE_PREWARMS) {
        tile_cache_idle_begin_glyphs(cache);
    }
}

static bool tile_cache_prewarm_text_glyph(TileCache *cache,
                                          const DrawCommand *command,
                                          size_t *text_offset)
{
    if (cache == NULL || command == NULL || text_offset == NULL
        || command->type != DRAW_TEXT || command->text == NULL
        || *text_offset >= command->text_length) return false;
    GlyphTextFace state;
    if (!glyph_text_face(cache->layout, command, &state)) return false;
    unsigned codepoint = 0;
    const LayoutBidiCommand *bidi = NULL;
    uintptr_t command_address = (uintptr_t) command;
    uintptr_t commands_address = (uintptr_t) cache->layout->commands;
    size_t commands_bytes = cache->layout->count * sizeof(DrawCommand);
    if (commands_address <= UINTPTR_MAX - commands_bytes
        && command_address >= commands_address
        && command_address < commands_address + commands_bytes
        && (command_address - commands_address) % sizeof(DrawCommand) == 0) {
        bidi = layout_bidi_command_for_index(
            cache->layout,
            (command_address - commands_address) / sizeof(DrawCommand));
    }
    if (bidi != NULL) {
        size_t glyph_index = *text_offset;
        if (glyph_index >= bidi->glyph_count) return false;
        codepoint = cache->layout->bidi_glyphs[
            bidi->glyph_start + glyph_index].codepoint;
        glyph_index++;
        *text_offset = glyph_index >= bidi->glyph_count
            ? command->text_length : glyph_index;
    } else {
        size_t used = font_utf8_next(command->text + *text_offset,
                                     command->text_length - *text_offset,
                                     &codepoint);
        if (used == 0) return false;
        codepoint = draw_command_transform_codepoint(
            command, codepoint, *text_offset == 0);
        *text_offset += used;
    }
    int pixel_height_fixed = draw_command_text_font_size_fixed(command);
    if (pixel_height_fixed > TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64) {
        pixel_height_fixed = TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64;
    }
    if (pixel_height_fixed <= 0) return false;
    size_t misses_before = cache->glyph_cache_misses;
    FontGlyph temporary = {0};
    bool smoothed = false;
    const FontGlyph *glyph = glyph_cache_acquire(
        cache, state.text.face, codepoint, pixel_height_fixed,
        state.text.synthetic_bold, state.humanist_profile, 0,
        &temporary, &smoothed);
    (void) smoothed;
    font_glyph_destroy(state.text.face, &temporary);
    if (glyph == NULL) return false;
    cache->idle_glyphs_prewarmed++;
    cache->idle_glyph_cache_misses +=
        cache->glyph_cache_misses - misses_before;
    return true;
}

static bool tile_cache_idle_next_glyph_order(TileCache *cache,
                                             size_t *order)
{
    RenderIdleWork *work = &cache->idle_work;
    for (;;) {
        if (work->stage == RENDER_IDLE_WORK_GLYPH_BAND) {
            if (work->glyph_at < work->glyph_end) {
                *order = cache->layout->spatial_band_orders[
                    work->glyph_at++];
                return true;
            }
            if (work->glyph_band < work->glyph_last_band) {
                work->glyph_band++;
                work->glyph_at = cache->layout->spatial_band_offsets[
                    work->glyph_band];
                work->glyph_end = cache->layout->spatial_band_offsets[
                    work->glyph_band + 1u];
                continue;
            }
            work->stage = RENDER_IDLE_WORK_GLYPH_GLOBAL;
            continue;
        }
        if (work->stage == RENDER_IDLE_WORK_GLYPH_GLOBAL) {
            if (work->glyph_global_at
                < cache->layout->spatial_global_count) {
                *order = cache->layout->spatial_global_orders[
                    work->glyph_global_at++];
                return true;
            }
            work->stage = RENDER_IDLE_WORK_COMPLETE;
            return false;
        }
        if (work->stage == RENDER_IDLE_WORK_GLYPH_FALLBACK) {
            if (work->glyph_fallback_order < cache->layout->count) {
                *order = work->glyph_fallback_order++;
                return true;
            }
            work->stage = RENDER_IDLE_WORK_COMPLETE;
            return false;
        }
        return false;
    }
}

static void tile_cache_run_glyph_unit(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    int band_top = work->tile_y * TILEFINCH_TILE_SIZE;
    int band_bottom = band_top + cache->layout->viewport.device_height;
    size_t scanned = 0;
    while (!work->glyph_have_command && scanned < RENDER_IDLE_SCAN_UNIT
           && work->glyph_candidates
                  < RENDER_IDLE_MAXIMUM_GLYPH_CANDIDATES) {
        size_t order = SIZE_MAX;
        if (!tile_cache_idle_next_glyph_order(cache, &order)) break;
        work->glyph_candidates++;
        scanned++;
        if (order >= cache->layout->paint_order_count) continue;
        size_t index = cache->layout->paint_order[order];
        if (index >= cache->layout->count) continue;
        const DrawCommand *command = &cache->layout->commands[index];
        int64_t bottom = (int64_t) command->y + command->height;
        if (command->type != DRAW_TEXT || command->text_length == 0
            || command->y >= band_bottom || bottom <= band_top) continue;
        work->glyph_command_order = order;
        work->glyph_text_offset = 0;
        work->glyph_have_command = true;
    }
    if (work->glyph_have_command) {
        size_t index = cache->layout->paint_order[work->glyph_command_order];
        const DrawCommand *command = &cache->layout->commands[index];
        size_t offset_before = work->glyph_text_offset;
        if (tile_cache_prewarm_text_glyph(
                cache, command, &work->glyph_text_offset)) {
            work->glyphs_warmed++;
        }
        if (work->glyph_text_offset >= command->text_length
            || work->glyph_text_offset == offset_before) {
            work->glyph_have_command = false;
        }
    }
    if (work->glyph_candidates >= RENDER_IDLE_MAXIMUM_GLYPH_CANDIDATES
        || work->glyphs_warmed >= RENDER_IDLE_MAXIMUM_GLYPH_PREWARMS) {
        work->stage = RENDER_IDLE_WORK_COMPLETE;
        work->glyph_have_command = false;
    }
}

static void tile_cache_prefetch_tile(TileCache *cache, int tx, int ty)
{
    /* Speculation may use free/stale/offscreen slots, never evict a tile
       retained for the presented viewport. A small cache cannot hold even
       one screen: prefetching into it just repeats that work next frame. */
    if (!cache->last_frame_scroll_valid) {
        (void) ensure_tile(cache, tx, ty);
        return;
    }
    if (find_tile(cache, tx, ty) != NULL) {
        cache->hits++;
        return;
    }
    int first_y = cache->last_frame_scroll_y / TILEFINCH_TILE_SIZE;
    int last_y = (int) (((int64_t) cache->last_frame_scroll_y
                         + cache->last_frame_viewport_height - 1)
                        / TILEFINCH_TILE_SIZE);
    int last_x = (cache->last_frame_viewport_width - 1) / TILEFINCH_TILE_SIZE;
    RenderTile *victim = NULL;
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile == NULL) {
            tile = tile_slot(cache, i);
            if (tile == NULL) continue;
        }
        if (!tile->valid) { victim = tile; break; }
        if (tile->tile_x >= 0 && tile->tile_x <= last_x
            && tile->tile_y >= first_y && tile->tile_y <= last_y) continue;
        if (victim == NULL || tile->last_used < victim->last_used) victim = tile;
    }
    if (victim != NULL) (void) render_tile_miss(cache, tx, ty, victim, true);
}

static void tile_cache_run_idle_unit(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    if (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY
        || work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED) {
        tile_cache_run_overlay_unit(cache);
    } else if (work->stage == RENDER_IDLE_WORK_OVERFLOW_BAND
               || work->stage == RENDER_IDLE_WORK_OVERFLOW_GLOBAL
               || work->stage == RENDER_IDLE_WORK_OVERFLOW_FALLBACK) {
        tile_cache_run_overflow_unit(cache);
    } else if (TILEFINCH_LAB_ENVIRONMENT
               && (work->stage == RENDER_IDLE_WORK_GLYPH_BAND
                   || work->stage == RENDER_IDLE_WORK_GLYPH_GLOBAL
                   || work->stage == RENDER_IDLE_WORK_GLYPH_FALLBACK)) {
        tile_cache_run_glyph_unit(cache);
    } else if (work->stage == RENDER_IDLE_WORK_TILES) {
        if (work->next_tile_x <= work->last_tile_x) {
            tile_cache_prefetch_tile(cache, work->next_tile_x++, work->tile_y);
        }
        if (work->next_tile_x > work->last_tile_x && work->extra_rows != 0) {
            int next_y = work->tile_y + work->row_step;
            int64_t height = cache->layout == NULL ? 0 : cache->layout->height;
            if (next_y >= 0
                && (int64_t) next_y * TILEFINCH_TILE_SIZE < height) {
                work->tile_y = next_y;
                work->next_tile_x = 0;
            }
            work->extra_rows--;
        }
        if (work->next_tile_x > work->last_tile_x && work->extra_rows == 0) {
            cache->prefetch_done = true;
            cache->prefetch_done_scroll_y = work->prefetch_scroll_y;
        }
        if (work->next_tile_x > work->last_tile_x) {
            if (!cache->overlay_images_prewarm_complete) {
                work->stage = RENDER_IDLE_WORK_OVERLAY_STICKY;
                work->range_index = 0;
                work->command_index = 0;
                tile_cache_idle_advance_overlay_range(cache);
            } else {
                tile_cache_idle_begin_overflow(cache);
            }
        }
    } else if (work->stage == RENDER_IDLE_WORK_COMPLETE) {
        tile_cache_complete_idle_work(cache);
    } else {
        work->stage = RENDER_IDLE_WORK_COMPLETE;
    }
}

static bool idle_work_run(TileCache *cache, uint64_t budget_us,
                          size_t maximum_units);

bool tile_cache_run_idle_work(TileCache *cache, uint64_t budget_us,
                              size_t maximum_units)
{
    bool pending = idle_work_run(cache, budget_us, maximum_units);
    if (cache != NULL) held_image_end_call(cache);
    return pending;
}

static bool idle_work_run(TileCache *cache, uint64_t budget_us,
                          size_t maximum_units)
{
    if (cache == NULL || !cache->idle_work.pending || budget_us == 0
        || maximum_units == 0) return false;
    uint64_t started = render_now_us();
    bool startup = cache->idle_work.startup;
    size_t units = 0;
    while (cache->idle_work.pending && units < maximum_units) {
#ifdef TILEFINCH_LIBRARY
        if (!startup && tf_turn && tf_turn->phase == TILEFINCH_PHASE_IDLE &&
            !tf_turn_admit(TILEFINCH_PHASE_IDLE)) break;
#endif
        /* A tile itself is unbreakable. Input queued during it must defer
           the next unit, without reentering this borrowed render shell. */
        if (!startup && !render_platform_cooperate(
                cache, "render-idle-input", units,
                TILEFINCH_COOPERATE_RENDER_INPUT)) break;
        uint64_t unit_started = render_now_us();
        tile_cache_run_idle_unit(cache);
#ifdef TILEFINCH_LIBRARY
        if (tf_turn) ++tf_turn->report->idle_units;
#endif
        uint64_t unit_elapsed = render_now_us() - unit_started;
        if (startup) {
            if (unit_elapsed > cache->max_startup_visual_unit_us) {
                cache->max_startup_visual_unit_us = unit_elapsed;
            }
        } else if (unit_elapsed > cache->max_idle_unit_us) {
            cache->max_idle_unit_us = unit_elapsed;
        }
        units++;
        /* A paint-ahead tile is one unbreakable unit, longer than the idle
           budget on the PSP, so that budget alone admits one tile per
           vblank-paced turn: a settled page's next screen took four turns
           and a press two turns after settling found it half drawn. Tiles
           keep a quiet turn up to one frame period; the boundary above
           yields to queued presses. Later stages keep the caller's budget. */
        uint64_t turn_us = budget_us;
        if (!startup && cache->idle_work.stage == RENDER_IDLE_WORK_TILES
            && turn_us < RENDER_IDLE_TILE_TURN_US)
            turn_us = RENDER_IDLE_TILE_TURN_US;
        if (render_now_us() - started >= turn_us) {
            if (cache->idle_work.pending) cache->idle_budget_exhaustions++;
            break;
        }
    }
    uint64_t elapsed = render_now_us() - started;
    if (startup) {
        cache->startup_visual_slices++;
        cache->startup_visual_us += elapsed;
        if (elapsed > cache->max_startup_visual_slice_us) {
            cache->max_startup_visual_slice_us = elapsed;
        }
    } else {
        cache->idle_slices++;
        cache->idle_units += units;
        cache->idle_us += elapsed;
        if (elapsed > cache->max_idle_slice_us) {
            cache->max_idle_slice_us = elapsed;
        }
        if (elapsed > budget_us) cache->idle_slice_overruns++;
    }
    /* Preserve the older names in diagnostics while callers migrate. */
    cache->prefetch_us += elapsed;
    if (elapsed > cache->max_prefetch_us) cache->max_prefetch_us = elapsed;
    return cache->idle_work.pending;
}

void tile_cache_prepare_startup_visuals(TileCache *cache, int first_world_y,
                                        int viewport_width,
                                        uint64_t total_budget_us,
                                        size_t maximum_rows)
{
    if (cache == NULL || cache->source_layout == NULL || first_world_y < 0
        || viewport_width <= 0 || total_budget_us == 0
        || maximum_rows == 0) return;
    int css_step = viewport_device_to_css(
        &cache->source_layout->viewport, TILEFINCH_TILE_SIZE);
    if (css_step < 1) css_step = 1;
    uint64_t started = render_now_us();
    int world_y = first_world_y;
    for (size_t row = 0; row < maximum_rows; row++) {
        if (world_y >= cache->source_layout->height) break;
        uint64_t elapsed = render_now_us() - started;
        if (elapsed >= total_budget_us) break;
        tile_cache_schedule_prefetch_row(cache, world_y, viewport_width);
        if (!cache->idle_work.pending) break;
        cache->idle_work.startup = true;
        cache->idle_work.allow_large_images = true;
        (void) idle_work_run(cache, total_budget_us - elapsed, 32);
        if (cache->idle_work.pending) break;
        if (world_y > INT_MAX - css_step) break;
        world_y += css_step;
    }
    held_image_end_call(cache);
    if (cache->idle_work.pending) {
        /*
         * The startup allowance is only a policy for the synchronous
         * first-paint window.  Keep the exact tile/range/glyph cursor so the
         * ordinary idle pump can resume it instead of rescanning the row.
         * Completed tiles and cache admissions were already retained; the
         * remaining units continue under the normal post-paint image bound.
         */
        cache->idle_work.startup = false;
        cache->idle_work.allow_large_images = false;
    }
}

void tile_cache_prefetch_row(TileCache *cache, int world_y, int viewport_width)
{
    tile_cache_schedule_prefetch_row(cache, world_y, viewport_width);
    while (tile_cache_idle_work_pending(cache))
        (void) idle_work_run(cache, UINT64_MAX / 2u, 2048);
    if (cache != NULL) held_image_end_call(cache);
}

bool tile_cache_prefetch_satisfied(const TileCache *cache)
{
    return cache != NULL && cache->prefetch_done
        && cache->last_frame_scroll_valid
        && cache->prefetch_done_scroll_y == cache->last_frame_scroll_y;
}

void tile_cache_invalidate_rect(TileCache *cache, int left, int top,
                                int right, int bottom)
{
    if (cache == NULL || cache->tiles == NULL || right <= left
        || bottom <= top) return;
    tile_cache_cancel_frame_work(cache);
    cache->prefetch_done = false;
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile == NULL || !tile->valid) continue;
        int tile_left = tile->tile_x * TILEFINCH_TILE_SIZE;
        int tile_top = tile->tile_y * TILEFINCH_TILE_SIZE;
        if (tile_left < right && tile_left + TILEFINCH_TILE_SIZE > left
            && tile_top < bottom && tile_top + TILEFINCH_TILE_SIZE > top) {
            tile->valid = false;
        }
    }
    cache->invalidations++;
}

static bool fixed_commands_intersect(const LayoutDocument *layout,
                                     int left, int top, int right, int bottom)
{
    for (size_t range = 0; range < layout->fixed_count; range++) {
        const FixedRange *fixed = &layout->fixed_ranges[range];
        size_t end = fixed->command_end < layout->count
            ? fixed->command_end : layout->count;
        for (size_t i = fixed->command_start; i < end; i++) {
            if (intersects(&layout->commands[i], left, top, right, bottom))
                return true;
        }
    }
    return false;
}

bool tile_cache_sync_layout_paint(TileCache *cache, int left, int top,
                                  int right, int bottom)
{
    if (cache == NULL || cache->source_layout == NULL || cache->layout == NULL
        || cache->source_layout->count != cache->layout->count) return false;
    if (cache->owns_visual_layout) {
        for (size_t i = 0; i < cache->source_layout->count; i++) {
            cache->visual_layout.commands[i].color =
                cache->source_layout->commands[i].color;
            cache->visual_layout.commands[i].opacity_scale =
                cache->source_layout->commands[i].opacity_scale;
            const DrawCommand *source = &cache->source_layout->commands[i];
            if (source->type == DRAW_FILL_RECT && source->text != NULL
                && (source->text_length == PSEUDO_BEFORE || source->text_length == PSEUDO_AFTER)) {
                DrawCommand *target = &cache->visual_layout.commands[i];
                target->x = source->x; target->width = source->width;
                target->y = source->y; target->height = source->height;
                viewport_css_box_to_device(&cache->source_layout->viewport, &target->x, &target->width);
                viewport_css_box_to_device(&cache->source_layout->viewport, &target->y, &target->height);
            }
            if (source->type == DRAW_STROKE_RECT
                && source->image_fit == LAYOUT_STROKE_FOCUS_INSET) {
                cache->visual_layout.commands[i].scale = viewport_scale_ceil(
                    source->scale, cache->source_layout->viewport.scale_numerator,
                    cache->source_layout->viewport.scale_denominator);
            }
        }
    }
    int visual_left = viewport_css_to_device(
        &cache->source_layout->viewport, left);
    int visual_top = viewport_css_to_device(
        &cache->source_layout->viewport, top);
    int visual_right = viewport_css_to_device(
        &cache->source_layout->viewport, right) + 1;
    int visual_bottom = viewport_css_to_device(
        &cache->source_layout->viewport, bottom) + 1;
    /* Paint only: colors, opacity, a focus stroke's width and proven
       within-band pseudo translations change, never boxes or indices, so
       the overflow geometry stands. The
       fixed layer is rebuilt only when a repainted command is one of its
       own; the damage is the union of the repainted boxes, so any such
       command intersects it (a drawer's box-shadows take ~0.6 s to redraw). */
    if (fixed_commands_intersect(cache->layout, visual_left, visual_top,
                                 visual_right, visual_bottom)
        && !fixed_cache_patch(cache, visual_left, visual_top,
                              visual_right, visual_bottom)) {
        cache->fixed_ready = false;
        cache->fixed_backdrop = false;
        cache->fixed_backdrop_masked = false;
    }
    sticky_cache_clear(cache);
    tile_cache_invalidate_rect(
        cache, visual_left, visual_top, visual_right, visual_bottom);
    cache->canvas_paint_pending = true;
    if (cache->canvas_overlay_ready) {
        CanvasFastFrameCandidate candidate;
        if (!canvas_fast_frame_candidate_impl(
                cache, cache->canvas_overlay_scroll_y,
                cache->canvas_overlay_viewport_width,
                cache->canvas_overlay_viewport_height, false, &candidate)
            || !canvas_overlay_patch(
                cache, &candidate, visual_left, visual_top,
                visual_right, visual_bottom)) {
            canvas_overlay_cache_clear(cache);
        }
    }
    return true;
}

static bool tile_cache_sync_image_pixels(TileCache *cache, int left, int top,
                                         int right, int bottom,
                                         bool document_images, bool arm_canvas)
{
    if (cache == NULL || cache->source_layout == NULL || cache->layout == NULL
        || cache->source_layout->count != cache->layout->count) return false;
    /* Fixed-image arrivals share canvas's same-geometry publication seam.
       The source image table may have moved: rebind the visual clone without
       staging a new display list or discarding unrelated raster/tile caches. */
    if (cache->owns_visual_layout) {
        for (size_t i = 0; i < cache->visual_layout.count; i++) {
            DrawCommand *command = &cache->visual_layout.commands[i];
            if (command->type == DRAW_IMAGE)
                command->image = cache->source_layout->commands[i].image;
            else if (command->type == DRAW_TEXT && (command->radius & LAYOUT_TEXT_IMAGE_ALT) != 0) {
                command->opacity_scale = cache->source_layout->commands[i].opacity_scale;
                command->radius = cache->source_layout->commands[i].radius;
            }
        }
    }
    int visual_left = viewport_css_to_device(
        &cache->source_layout->viewport, left);
    int visual_top = viewport_css_to_device(
        &cache->source_layout->viewport, top);
    int visual_right = viewport_css_to_device(
        &cache->source_layout->viewport, right);
    int visual_bottom = viewport_css_to_device(
        &cache->source_layout->viewport, bottom);
    if (visual_right < INT_MAX) visual_right++;
    if (visual_bottom < INT_MAX) visual_bottom++;
    /* Overflow geometry and ordinary fixed overlays depend on layout, not on
       mutable canvas pixels. A backdrop-filter is the exception because its
       retained pixels sample the page underneath. */
    bool retained_overlay_samples_canvas =
        layout_has_css_backdrop_filter(cache->layout);
    for (size_t range = 0;
         !retained_overlay_samples_canvas
             && range < cache->layout->fixed_count;
         range++) {
        const FixedRange *fixed = &cache->layout->fixed_ranges[range];
        size_t end = fixed->command_end < cache->layout->count
            ? fixed->command_end : cache->layout->count;
        for (size_t i = fixed->command_start; i < end; i++) {
            const DrawCommand *command = &cache->layout->commands[i];
            /* Same-geometry publication also admits newly decoded fixed
               document images. Their raster must not retain the placeholder. */
            if (command->type == DRAW_IMAGE
                && intersects(command, visual_left, visual_top,
                              visual_right, visual_bottom)
                && (document_images
                    || (command->image != NULL && command->image->is_canvas))) {
                retained_overlay_samples_canvas = true;
                break;
            }
        }
    }
    if (retained_overlay_samples_canvas) {
        cache->fixed_ready = false;
        cache->fixed_backdrop = false;
        cache->fixed_backdrop_masked = false;
    }
    sticky_cache_clear(cache);
    tile_cache_invalidate_rect(
        cache, visual_left, visual_top, visual_right, visual_bottom);
    if (arm_canvas) cache->canvas_paint_pending = true;
    if (document_images && cache->canvas_overlay_ready)
        canvas_overlay_cache_clear(cache);
    return true;
}

bool tile_cache_sync_canvas_paint(TileCache *cache, int left, int top,
                                  int right, int bottom)
{
    return tile_cache_sync_image_pixels(cache, left, top, right, bottom, false, true);
}

bool tile_cache_sync_canvas_pixels(TileCache *cache, int left, int top,
                                   int right, int bottom)
{
    return tile_cache_sync_image_pixels(cache, left, top, right, bottom, false, false);
}

bool tile_cache_sync_document_image_paint(TileCache *cache, int left, int top,
                                          int right, int bottom)
{
    return tile_cache_sync_image_pixels(cache, left, top, right, bottom, true, true);
}

void tile_cache_invalidate_image_identity(TileCache *cache,
                                          const void *identity)
{
    if (cache == NULL || identity == NULL) return;
    if (cache->held_image.identity == identity)
        (void) held_image_release(cache);
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (cache->decoded_images[i].valid
            && cache->decoded_images[i].identity == identity) {
            decoded_image_evict(cache, i);
        }
        if (cache->scaled_images[i].valid
            && cache->scaled_images[i].identity == identity) {
            scaled_image_evict(cache, i);
        }
    }
}

static void tile_cache_clear_layout_transients(TileCache *cache, bool retain_images,
                                               bool retain_fixed)
{
    (void) held_image_release(cache);
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (!retain_images || cache->scaled_images[i].serial == 0)
            scaled_image_evict(cache, i);
        if (!retain_images || cache->decoded_images[i].serial == 0)
            decoded_image_evict(cache, i);
    }
    budget_free(cache->budget, cache->gradient_cache);
    cache->gradient_cache = NULL;
    sticky_cache_clear(cache);
    if (retain_fixed) return;
    budget_free(cache->budget, cache->fixed_alpha);
    budget_free(cache->budget, cache->fixed_pixels);
    budget_free(cache->budget, cache->fixed_row_last);
    budget_free(cache->budget, cache->fixed_row_first);
    cache->fixed_alpha = NULL;
    cache->fixed_pixels = NULL;
    cache->fixed_row_first = NULL;
    cache->fixed_row_last = NULL;
    cache->fixed_ready = false;
    cache->fixed_backdrop = false;
    cache->fixed_backdrop_masked = false;
    cache->fixed_cache_bytes = 0;
}

size_t tile_cache_reclaim_optional(TileCache *cache)
{
    if (cache == NULL || cache->budget == NULL) return 0;
    size_t before = budget_remaining(cache->budget);
    /*
     * Idle prefetch is speculative.  Frame work is deliberately retained:
     * input is only offered after a published frame, and a caller which has
     * explicitly begun a foreground frame remains responsible for cancelling
     * it through the normal cancellation API.
     */
    tile_cache_cancel_idle_work(cache);
    tile_cache_clear_layout_transients(cache, false, false);
    canvas_overlay_cache_clear(cache);
    glyph_cache_clear(cache, true);
    cache->prefetch_done = false;
    /* Paint-ahead slots are the first tiles to go; the base screen stays. */
    for (size_t i = RENDER_TILE_BASE_CAPACITY;
         cache->tiles != NULL && i < cache->tile_capacity; i++) {
        if (cache->tiles[i] == NULL) continue;
        budget_free(cache->budget, cache->tiles[i]);
        cache->tiles[i] = NULL;
        cache->tiles_allocated--;
    }
    overflow_cache_destroy(cache);
    overlay_index_release(cache);
    cache->overflow_cache_disabled = false;
    size_t after = budget_remaining(cache->budget);
    return after > before ? after - before : 0;
}

static bool tile_cache_stage_layout(TileCache *cache,
                                    const LayoutDocument *layout,
                                    LayoutDocument *visual)
{
    if (cache == NULL || layout == NULL || visual == NULL) return false;
    memset(visual, 0, sizeof(*visual));
    if (viewport_context_is_scaled(&layout->viewport)) {
        if (!layout_clone_visual(visual, layout)) return false;
    }
    return true;
}

static void tile_cache_commit_layout(TileCache *cache,
                                     const LayoutDocument *layout,
                                     LayoutDocument *visual, bool retain_fixed)
{
    retain_fixed = retain_fixed
        && cache->fixed_font_generation == font_generation()
        && fixed_cache_image_witness(cache, layout, false);
    tile_cache_cancel_idle_work(cache);
    const FontSet *old_fonts = cache->source_layout != NULL
                               ? cache->source_layout->fonts : NULL;
    overflow_cache_destroy(cache);
    overlay_index_release(cache);
    cache->overflow_cache_disabled = false;
    tile_cache_cancel_frame_work(cache);
    cache->last_frame_scroll_valid = false;
    tile_cache_release_visual_layout(cache);
    cache->source_layout = layout;
    cache->scroll_synced_layout = NULL;
    cache->overflow_scroll_layout = NULL;
    if (visual->budget != NULL) {
        cache->visual_layout = *visual;
        memset(visual, 0, sizeof(*visual));
        cache->layout = &cache->visual_layout;
        cache->owns_visual_layout = true;
    } else {
        cache->layout = layout;
        cache->owns_visual_layout = false;
    }
    tile_cache_clear_layout_transients(cache, cache->retain_layout_rasters,
                                       retain_fixed);
    if (retain_fixed && cache->fixed_ready) {
        /* Rebuild the new display list's optional clip accelerator now.
           Its fresh-cache path normally retires fixed pixels; this caller
           supplied an exact fixed-context proof. Accelerator refusal uses
           the same exact clip scan and must not retire these valid pixels. */
        tile_cache_sync_visual_scroll(cache);
        (void) overflow_cache_prepare(cache);
        cache->fixed_ready = true;
    }
    /* Face lifetime serials reject address reuse without discarding unchanged
       glyphs. Entries own their raster, not the retired font or image body. */
    if (!cache->retain_layout_rasters || old_fonts != layout->fonts) {
        glyph_cache_clear(cache, true);
    }
}

bool tile_cache_replace_layout(TileCache *cache,
                               const LayoutDocument *layout)
{
    if (cache == NULL || layout == NULL) return false;
    LayoutDocument visual = {0};
    if (!tile_cache_stage_layout(cache, layout, &visual)) {
        return false;
    }
    tile_cache_commit_layout(cache, layout, &visual, false);
    canvas_overlay_cache_clear(cache);
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        if (cache->tiles[i] != NULL) cache->tiles[i]->valid = false;
    }
    cache->prefetch_done = false;
    cache->invalidations++;
    return true;
}

static bool canvas_fast_same_surface(
    const CanvasFastFrameCandidate *left,
    const CanvasFastFrameCandidate *right)
{
    return left->image == right->image
        && left->command.x == right->command.x
        && left->command.y == right->command.y
        && left->command.width == right->command.width
        && left->command.height == right->command.height
        && left->command.image_fit == right->command.image_fit
        && left->command.opacity_scale == right->command.opacity_scale
        && left->clip_left == right->clip_left
        && left->clip_top == right->clip_top
        && left->clip_right == right->clip_right
        && left->clip_bottom == right->clip_bottom;
}

static bool tile_cache_replace_layout_damage_internal(TileCache *cache,
                                      const LayoutDocument *layout,
                                      int left, int top,
                                      int right, int bottom, bool retain_fixed)
{
    if (cache == NULL || layout == NULL) return false;
    bool preserve_canvas_overlay = cache->canvas_overlay_ready
        && cache->last_frame_scroll_valid
        && cache->canvas_overlay_scroll_y == cache->last_frame_scroll_y;
    CanvasFastFrameCandidate old_canvas;
    if (preserve_canvas_overlay
        && !canvas_fast_frame_candidate_impl(
            cache, cache->canvas_overlay_scroll_y,
            cache->canvas_overlay_viewport_width,
            cache->canvas_overlay_viewport_height, false, &old_canvas)) {
        preserve_canvas_overlay = false;
    }
    LayoutDocument visual = {0};
    if (!tile_cache_stage_layout(cache, layout, &visual)) {
        return false;
    }
    int visual_left = 0, visual_top = 0, visual_right = 0, visual_bottom = 0;
    if (right > left && bottom > top) {
        visual_left = viewport_css_to_device(&layout->viewport, left);
        visual_top = viewport_css_to_device(&layout->viewport, top);
        visual_right = viewport_css_to_device(&layout->viewport, right) + 1;
        visual_bottom = viewport_css_to_device(&layout->viewport, bottom) + 1;
    }
    /* A canvas frame repaints only the canvas and what is drawn over it.
       Visible damage beside the canvas (text next to an animation) needs
       the tile path, so the previous frame must not be reused. The damage
       edge's extra rounding pixel may pass the canvas's own edge. Damage
       is in unscrolled layout coordinates: a canvas a scrolled box has
       moved is never taken to contain it. */
    if (preserve_canvas_overlay) {
        const DrawCommand *canvas = &old_canvas.command;
        const DrawCommand *placed = &cache->layout->commands[old_canvas.command_index];
        int view_top = cache->canvas_overlay_scroll_y;
        int view_right = cache->canvas_overlay_viewport_width;
        int view_bottom = view_top + cache->canvas_overlay_viewport_height;
        int l = visual_left > 0 ? visual_left : 0;
        int t = visual_top > view_top ? visual_top : view_top;
        int r = visual_right < view_right ? visual_right : view_right;
        int b = visual_bottom < view_bottom ? visual_bottom : view_bottom;
        if (r > l && b > t
            && (placed->x != canvas->x || placed->y != canvas->y
                || l < canvas->x || l < old_canvas.clip_left
                || t < canvas->y || t < old_canvas.clip_top
                || r > (int64_t) canvas->x + canvas->width + 1
                || r > old_canvas.clip_right
                || b > (int64_t) canvas->y + canvas->height + 1
                || b > old_canvas.clip_bottom))
            preserve_canvas_overlay = false;
    }
    tile_cache_commit_layout(cache, layout, &visual, retain_fixed);
    if (preserve_canvas_overlay) {
        cache->last_frame_scroll_y = cache->canvas_overlay_scroll_y;
        cache->last_frame_viewport_width = cache->canvas_overlay_viewport_width;
        cache->last_frame_viewport_height = cache->canvas_overlay_viewport_height;
        cache->last_frame_scroll_valid = true;
        CanvasFastFrameCandidate new_canvas;
        bool same_surface = canvas_fast_frame_candidate_impl(
                cache, cache->canvas_overlay_scroll_y,
                cache->canvas_overlay_viewport_width,
                cache->canvas_overlay_viewport_height, false, &new_canvas)
            && canvas_fast_same_surface(&old_canvas, &new_canvas);
        if (!same_surface
            || !canvas_overlay_patch(
                cache, &new_canvas, visual_left, visual_top,
                visual_right, visual_bottom)) {
            canvas_overlay_cache_clear(cache);
            /* The overlay's regions changed (a menu screen of another
               height). The canvas itself did not: the next canvas frame
               builds the overlay in one piece. The tile path would
               rasterize the whole page in slices behind a frozen canvas. */
            if (!same_surface) cache->last_frame_scroll_valid = false;
        }
    } else {
        canvas_overlay_cache_clear(cache);
    }
    if (right > left && bottom > top) {
        tile_cache_invalidate_rect(cache, visual_left, visual_top,
                                   visual_right, visual_bottom);
    }
    if (preserve_canvas_overlay && cache->last_frame_scroll_valid)
        cache->canvas_paint_pending = true;
    return true;
}

bool tile_cache_replace_layout_damage(TileCache *cache,
    const LayoutDocument *layout, int left, int top, int right, int bottom)
{
    return tile_cache_replace_layout_damage_internal(
        cache, layout, left, top, right, bottom, false);
}

bool tile_cache_replace_layout_damage_preserving_fixed(TileCache *cache,
    const LayoutDocument *layout, int left, int top, int right, int bottom)
{
    return tile_cache_replace_layout_damage_internal(
        cache, layout, left, top, right, bottom, true);
}
