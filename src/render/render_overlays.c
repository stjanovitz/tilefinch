/* What is painted over the tiles: overflow clip geometry and its cache,
   the overflow and overlay commands, the overlay index, the retained
   fixed layer, sticky ranges and their cache, focus outlines and the
   find highlight.
   Part of the renderer (src/render/render_internal.h). */

#include "render/render_internal.h"

#define node_is_descendant document_flat_node_within

static void overflow_fallback_prepare(const LayoutDocument *layout,
                                      OverflowFallback *fallback)
{
    if (fallback == NULL || fallback->prepared) return;
    layout_positioned_clip_index_prepare(layout, &fallback->positioned);
    fallback->clips_complete = true;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        if (!box->clips_x && !box->clips_y) continue;
        if (fallback->clip_count == OVERFLOW_FALLBACK_CLIPS || i > UINT32_MAX) {
            fallback->clips_complete = false;
            memset(fallback->clips, 0, sizeof(fallback->clips));
            size_t prefix = OVERFLOW_FALLBACK_CLIPS * 32u;
            if (prefix > layout->node_box_count) prefix = layout->node_box_count;
            for (size_t at = 0; at < prefix; at++) {
                if (layout->node_boxes[at].clips_x || layout->node_boxes[at].clips_y)
                    fallback->clips[at / 32u] |= UINT32_C(1) << (at % 32u);
            }
            break;
        }
        fallback->clips[fallback->clip_count++] = (uint32_t) i;
    }
    fallback->prepared = true;
}

typedef struct { size_t cursor, word; uint32_t pending; } OverflowClipCursor;

static inline const LayoutNodeBox *overflow_clip_next(
    const LayoutDocument *layout, const OverflowFallback *fallback,
    OverflowClipCursor *cursor)
{
    size_t at;
    if (fallback == NULL) {
        if (cursor->cursor >= layout->node_box_count) return NULL;
        at = cursor->cursor++;
    } else if (fallback->clips_complete) {
        if (cursor->cursor == fallback->clip_count) return NULL;
        at = fallback->clips[cursor->cursor++];
    } else {
        while (cursor->pending == 0 && cursor->word < OVERFLOW_FALLBACK_CLIPS)
            cursor->pending = fallback->clips[cursor->word++];
        if (cursor->pending != 0) {
            at = (cursor->word - 1u) * 32u
                + (unsigned) __builtin_ctz(cursor->pending);
            cursor->pending &= cursor->pending - 1u;
        } else {
            if (cursor->cursor < OVERFLOW_FALLBACK_CLIPS * 32u)
                cursor->cursor = OVERFLOW_FALLBACK_CLIPS * 32u;
            if (cursor->cursor >= layout->node_box_count) return NULL;
            at = cursor->cursor++;
        }
    }
    return &layout->node_boxes[at];
}

static bool overflow_command_escapes_clip(const LayoutDocument *layout,
                                         size_t index, const LayoutNodeBox *box,
                                         OverflowFallback *fallback)
{
    return layout_positioned_command_escapes_clip_indexed(layout, index, box,
        fallback == NULL ? NULL : &fallback->positioned);
}
static void box_visual_origin(const LayoutDocument *layout,
                              const LayoutNodeBox *box, int *x, int *y,
                              OverflowFallback *fallback)
{
    if (fallback != NULL) {
        for (size_t i = 0; i < fallback->origin_count; i++) {
            if (fallback->origins[i].box != box) continue;
            *x = fallback->origins[i].x;
            *y = fallback->origins[i].y;
            return;
        }
    }
    *x = box->x;
    *y = box->y;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        const LayoutNodeBox *ancestor = &layout->node_boxes[i];
        /* Only a scrolled ancestor changes this origin. Avoid walking DOM
           ancestry for every stationary box in the allocation-free fallback. */
        if (ancestor->scroll_x == 0 && ancestor->scroll_y == 0) continue;
        if (ancestor == box || ancestor->node == NULL || box->node == NULL
            || !node_is_descendant(document_flat_parent(box->node),
                                   ancestor->node)) {
            continue;
        }
        *x -= ancestor->scroll_x;
        *y -= ancestor->scroll_y;
    }
    if (fallback != NULL) {
        size_t at = fallback->origin_next;
        fallback->origins[at].box = box;
        fallback->origins[at].x = *x;
        fallback->origins[at].y = *y;
        fallback->origin_next = (at + 1u) % OVERFLOW_FALLBACK_ORIGINS;
        if (fallback->origin_count < OVERFLOW_FALLBACK_ORIGINS)
            fallback->origin_count++;
    }
}

static int overflow_clip_radius(const LayoutDocument *layout,
                                const LayoutNodeBox *box)
{
    return layout_node_box_effective_clip_radius_code(layout, box);
}

static bool sticky_clip_moves(const LayoutNodeBox *box,
                              const StickyRange *range)
{
    if (range == NULL || box->command_start < range->command_start
        || box->command_end > range->command_end) return false;
    const lxb_dom_node_t *at = box->node, *end = range->node;
    for (unsigned depth = 0; at != NULL && depth < 256u;
         depth++, at = at->parent) {
        if (at == end) return true;
    }
    return false;
}

/* A clip box inside the sticky box that moves a command moves with it. */
static void sticky_clip_offset(const LayoutNodeBox *box,
                               const StickyMove *move, int *x, int *y)
{
    if (move == NULL) return;
    if (sticky_clip_moves(box, move->range_x))
        *x = render_saturating_add_int(*x, move->dx);
    if (sticky_clip_moves(box, move->range_y))
        *y = render_saturating_add_int(*y, move->dy);
}

bool render_overflow_command_geometry_moved(const LayoutDocument *layout,
                                      size_t index, int *dx, int *dy,
                                      int *clip_left, int *clip_top,
                                      int *clip_right, int *clip_bottom,
                                      OverflowFallback *fallback,
                                      const StickyMove *sticky)
{
    overflow_fallback_prepare(layout, fallback);
    bool found = false;
    *dx = 0;
    *dy = 0;
    *clip_left = INT_MIN / 2;
    *clip_top = INT_MIN / 2;
    *clip_right = INT_MAX / 2;
    *clip_bottom = INT_MAX / 2;
    OverflowClipCursor cursor = {0};
    for (size_t visit = 0; visit < layout->node_box_count; visit++) {
        const LayoutNodeBox *box = overflow_clip_next(layout, fallback, &cursor);
        if (box == NULL) break;
        if ((!box->clips_x && !box->clips_y)
            || index < box->scroll_command_start
            || index >= box->scroll_command_end
            || overflow_command_escapes_clip(
                   layout, index, box, fallback)) continue;
        found = true;
        *dx -= box->scroll_x;
        *dy -= box->scroll_y;
        int x = 0, y = 0;
        box_visual_origin(layout, box, &x, &y, fallback);
        sticky_clip_offset(box, sticky, &x, &y);
        int left, top, right, bottom;
        layout_node_box_clip_rect(box, x, y, &left, &top, &right, &bottom);
        if (box->clips_x) {
            if (left > *clip_left) *clip_left = left;
            if (right < *clip_right) *clip_right = right;
        }
        if (box->clips_y) {
            if (top > *clip_top) *clip_top = top;
            if (bottom < *clip_bottom) *clip_bottom = bottom;
        }
    }
    return found && *clip_right > *clip_left && *clip_bottom > *clip_top;
}

size_t render_overflow_rounded_clips_moved(const LayoutDocument *layout,
                                     size_t index, RoundedClip *clips,
                                     size_t capacity, OverflowFallback *fallback,
                                     const StickyMove *sticky)
{
    overflow_fallback_prepare(layout, fallback);
    size_t count = 0;
    OverflowClipCursor cursor = {0};
    for (size_t visit = 0; visit < layout->node_box_count; visit++) {
        const LayoutNodeBox *box = overflow_clip_next(layout, fallback, &cursor);
        if (box == NULL) break;
        if (!box->clips_x || !box->clips_y
            || layout_node_box_clip_radius(box) == 0
            || index < box->scroll_command_start
            || index >= box->scroll_command_end
            || overflow_command_escapes_clip(
                   layout, index, box, fallback)) continue;
        if (count >= capacity) continue;
        int x = 0, y = 0;
        box_visual_origin(layout, box, &x, &y, fallback);
        sticky_clip_offset(box, sticky, &x, &y);
        int left, top, right, bottom;
        layout_node_box_clip_rect(box, x, y, &left, &top, &right, &bottom);
        int radius = overflow_clip_radius(layout, box);
        if (style_border_radius_maximum(radius) <= 0) continue;
        clips[count++] = (RoundedClip) {
            left, top, right - left, bottom - top, radius,
            layout_clip_polygon(layout, radius)
        };
    }
    return count;
}

#define OVERFLOW_PARENT_NONE UINT32_MAX
void render_overflow_cache_destroy(TileCache *cache)
{
    if (cache == NULL || cache->overflow_cache == NULL) return;
    struct RenderOverflowCache *overflow = cache->overflow_cache;
    budget_free(cache->budget, overflow->geometry);
    budget_free(cache->budget, overflow->clip_boxes);
    budget_free(cache->budget, overflow->scroll_values);
    budget_free(cache->budget, overflow->parent_indices);
    budget_free(cache->budget, overflow);
    cache->overflow_cache = NULL;
    cache->overflow_cache_bytes = 0;
}

static bool overflow_cache_size_add(size_t *total, size_t count,
                                    size_t width)
{
    if (count != 0 && width > SIZE_MAX / count) return false;
    size_t bytes = count * width;
    if (*total > SIZE_MAX - bytes) return false;
    *total += bytes;
    return true;
}

static int overflow_clip_key_order(const void *left, const void *right)
{
    uint64_t a = *(const uint64_t *) left, b = *(const uint64_t *) right;
    return a < b ? -1 : (a > b);
}

typedef struct {
    /* Clip boxes by scroll_command_start: start << 32 | box index. */
    const uint64_t *order;
    uint32_t *active;        /* boxes whose scroll range holds the command */
    uint32_t *applying;      /* of those, the ones it does not escape */
    uint32_t *previous;      /* the previous flagged command's applying */
    size_t clip_count;
} OverflowRunSweep;

/* Group the overflow-flagged commands into runs that the same clip boxes
   apply to (render_overflow_cache_prepare folds exactly those boxes, so every
   command of a run gets identical geometry). A run ends at an unflagged
   command and wherever the applying boxes change. Counts the runs; also
   records them when `runs` is not NULL. Clip boxes enter in scroll-range
   order and leave in place, so equal sets of consecutive commands are
   equal lists. */
static size_t overflow_sweep_runs(TileCache *cache,
                                  const LayoutDocument *layout,
                                  OverflowRunSweep *sweep,
                                  OverflowGeometry *runs)
{
    LayoutPositionedClipIndex positioned = {0};
    layout_positioned_clip_index_prepare(layout, &positioned);
    size_t next = 0, active_count = 0, previous_count = 0, run_count = 0;
    bool open = false;
    for (size_t i = 0; i < layout->count; i++) {
        render_prepare_checkpoint(cache);
        if (!(layout->command_flags[i] & LAYOUT_COMMAND_OVERFLOW)) {
            open = false;
            continue;
        }
        while (next < sweep->clip_count
               && (sweep->order[next] >> 32) <= i) {
            sweep->active[active_count++] =
                (uint32_t) (sweep->order[next++] & UINT32_MAX);
        }
        size_t kept = 0, applying_count = 0;
        for (size_t at = 0; at < active_count; at++) {
            uint32_t box_index = sweep->active[at];
            const LayoutNodeBox *box = &layout->node_boxes[box_index];
            if (i >= box->scroll_command_end) continue;
            sweep->active[kept++] = box_index;
            if (!layout_positioned_command_escapes_clip_indexed(
                    layout, i, box, &positioned))
                sweep->applying[applying_count++] = box_index;
        }
        active_count = kept;
        bool same = open && applying_count == previous_count
            && memcmp(sweep->applying, sweep->previous,
                      applying_count * sizeof(*sweep->applying)) == 0;
        if (same) {
            if (runs != NULL) runs[run_count - 1u].command_end++;
            continue;
        }
        if (runs != NULL) {
            runs[run_count].command_index = (uint32_t) i;
            runs[run_count].command_end = (uint32_t) i + 1u;
        }
        run_count++;
        open = true;
        uint32_t *swap = sweep->previous;
        sweep->previous = sweep->applying;
        sweep->applying = swap;
        previous_count = applying_count;
    }
    return run_count;
}

/* The accelerator's own allowance grows with the page: the base budget plus
   TILEFINCH_OVERFLOW_CACHE_BYTES_PER_BOX per node box, never above
   TILEFINCH_OVERFLOW_CACHE_MAX_BYTES. */
static size_t overflow_cache_allowance(const LayoutDocument *layout)
{
    size_t allowance = TILEFINCH_OVERFLOW_CACHE_BYTES;
    size_t room = TILEFINCH_OVERFLOW_CACHE_MAX_BYTES - allowance;
    if (layout->node_box_count >= room / TILEFINCH_OVERFLOW_CACHE_BYTES_PER_BOX)
        return TILEFINCH_OVERFLOW_CACHE_MAX_BYTES;
    return allowance
        + layout->node_box_count * TILEFINCH_OVERFLOW_CACHE_BYTES_PER_BOX;
}

static bool overflow_cache_build(TileCache *cache)
{
    const LayoutDocument *layout = cache->layout;
    if (layout == NULL || layout->command_flags == NULL
        || layout->node_box_count == 0
        || layout->node_box_count > UINT32_MAX
        || layout->count > UINT32_MAX - 1u) return false;
    size_t clip_count = 0;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        render_prepare_checkpoint(cache);
        if (layout->node_boxes[i].clips_x || layout->node_boxes[i].clips_y) {
            clip_count++;
        }
    }
    bool flagged = false;
    for (size_t i = 0; i < layout->count && !flagged; i++) {
        render_prepare_checkpoint(cache);
        flagged = (layout->command_flags[i] & LAYOUT_COMMAND_OVERFLOW) != 0;
    }
    if (clip_count == 0 || !flagged) return false;
    size_t allowance = overflow_cache_allowance(layout);
    size_t persistent_bytes = sizeof(struct RenderOverflowCache);
    if (!overflow_cache_size_add(&persistent_bytes, layout->node_box_count,
                                 sizeof(uint32_t))
        || !overflow_cache_size_add(&persistent_bytes,
                                    layout->node_box_count, 2u * sizeof(int))
        || !overflow_cache_size_add(&persistent_bytes, clip_count,
                                    sizeof(OverflowClipBox))
        || persistent_bytes > allowance
        || clip_count > SIZE_MAX / (sizeof(uint64_t)
                                    + 3u * sizeof(uint32_t))) return false;

    /* Transient sweep state: the sorted clip boxes and three index
       lists. */
    uint64_t *order = budget_alloc_array(
        cache->budget, clip_count, sizeof(uint64_t) + 3u * sizeof(uint32_t));
    if (order == NULL) return false;
    uint32_t *sweep_storage = (uint32_t *) (order + clip_count);
    size_t clip_at = 0;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        if (box->clips_x || box->clips_y)
            order[clip_at++] = (uint64_t) box->scroll_command_start << 32 | i;
    }
    qsort(order, clip_count, sizeof(*order), overflow_clip_key_order);
    OverflowRunSweep sweep = {
        .order = order,
        .active = sweep_storage,
        .applying = sweep_storage + clip_count,
        .previous = sweep_storage + 2u * clip_count,
        .clip_count = clip_count
    };
    size_t geometry_count = overflow_sweep_runs(cache, layout, &sweep, NULL);
    if (!overflow_cache_size_add(&persistent_bytes, geometry_count,
                                 sizeof(OverflowGeometry))
        || persistent_bytes > allowance) {
        budget_free(cache->budget, order);
        return false;
    }

    struct RenderOverflowCache *overflow = budget_calloc(
        cache->budget, 1, sizeof(*overflow));
    if (overflow == NULL) {
        budget_free(cache->budget, order);
        return false;
    }
    overflow->parent_indices = budget_alloc_array(
        cache->budget, layout->node_box_count, sizeof(uint32_t));
    overflow->scroll_values = budget_alloc_array(
        cache->budget, layout->node_box_count, 2u * sizeof(int));
    overflow->clip_boxes = budget_calloc(
        cache->budget, clip_count, sizeof(*overflow->clip_boxes));
    overflow->geometry = budget_calloc(
        cache->budget, geometry_count, sizeof(*overflow->geometry));
    if (overflow->parent_indices == NULL || overflow->scroll_values == NULL
        || overflow->clip_boxes == NULL
        || overflow->geometry == NULL) {
        budget_free(cache->budget, order);
        cache->overflow_cache = overflow;
        render_overflow_cache_destroy(cache);
        return false;
    }
    overflow->clip_count = clip_count;
    sweep.applying = sweep_storage + clip_count;
    sweep.previous = sweep_storage + 2u * clip_count;
    overflow->geometry_count = overflow_sweep_runs(
        cache, layout, &sweep, overflow->geometry);
    budget_free(cache->budget, order);

    for (size_t i = 0; i < layout->node_box_count; i++) {
        uint32_t parent = OVERFLOW_PARENT_NONE;
        render_prepare_checkpoint(cache);
        const lxb_dom_node_t *node = layout->node_boxes[i].node;
        for (const lxb_dom_node_t *at = node != NULL ? node->parent : NULL;
             at != NULL; at = at->parent) {
            render_prepare_checkpoint(cache);
            const LayoutNodeBox *parent_box = layout_box_for_node(layout, at);
            if (parent_box == NULL) continue;
            ptrdiff_t index = parent_box - layout->node_boxes;
            if (index >= 0 && (size_t) index < layout->node_box_count) {
                parent = (uint32_t) index;
                break;
            }
        }
        overflow->parent_indices[i] = parent;
    }

    clip_at = 0;
    size_t rounded = 0;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        render_prepare_checkpoint(cache);
        if (!box->clips_x && !box->clips_y) continue;
        int rounded_ordinal = -1;
        if (box->clips_x && box->clips_y
            && layout_node_box_clip_radius(box) != 0) {
            if (rounded < 64u) {
                rounded_ordinal = (int) rounded;
                overflow->rounded_clip_indices[rounded] = (uint32_t) clip_at;
            }
            rounded++;
        }
        overflow->clip_boxes[clip_at++] = (OverflowClipBox) {
            .box_index = (uint32_t) i,
            .rounded_ordinal = rounded_ordinal
        };
    }
    overflow->layout_generation = layout->build_generation;
    overflow->rounded_count = rounded;
    layout_positioned_clip_index_prepare(layout, &overflow->positioned);
    cache->overflow_cache = overflow;
    cache->overflow_cache_bytes = persistent_bytes;
    cache->overflow_cache_builds++;
    return true;
}
/* Names the scroll offsets cache->layout holds: the source layout and its
   scroll_generation, which every scroll change bumps; for a scaled visual
   copy, the generation last mirrored into it. False when unknown (a visual
   copy not yet synced). A relayout destroys the overflow cache, so a reused
   layout address never matches a stale check. */
static bool overflow_scroll_state(const TileCache *cache,
                                  const LayoutDocument **layout,
                                  uint32_t *generation)
{
    const LayoutDocument *source = cache->source_layout;
    if (source == NULL) return false;
    if (cache->owns_visual_layout) {
        if (cache->scroll_synced_layout != source) return false;
        *generation = cache->scroll_synced_generation;
    } else {
        if (cache->layout != source) return false;
        *generation = source->scroll_generation;
    }
    *layout = source;
    return true;
}

static uint64_t overflow_fixed_geometry_signature(const TileCache *cache);

bool render_overflow_cache_prepare(TileCache *cache)
{
    if (cache->overflow_cache_disabled) return false;
    if (cache->overflow_cache != NULL
        && cache->overflow_cache->layout_generation
               != cache->layout->build_generation) {
        render_overflow_cache_destroy(cache);
    }
    if (cache->overflow_cache == NULL && !overflow_cache_build(cache)) {
        cache->overflow_cache_disabled = true;
        cache->overflow_cache_fallbacks++;
        if (cache->overflow_static_active) {
            cache->overflow_static_active = false;
            cache->overflow_tile_generation++;
        }
        return false;
    }
    if (!cache->overflow_static_active) {
        cache->overflow_static_active = true;
        cache->overflow_tile_generation++;
    }
    struct RenderOverflowCache *overflow = cache->overflow_cache;
    const LayoutDocument *layout = cache->layout;
    const LayoutDocument *state_layout = NULL;
    uint32_t state_generation = 0;
    bool named = overflow_scroll_state(cache, &state_layout,
                                       &state_generation);
    bool fresh = !overflow->prepared;
    bool changed = fresh;
    if (!changed && named && overflow->checked_layout == state_layout
        && overflow->checked_generation == state_generation) {
        cache->overflow_prepare_skips++;
        return true;
    }
    overflow->checked_layout = named ? state_layout : NULL;
    overflow->checked_generation = state_generation;
    if (!changed) {
        for (size_t i = 0; i < layout->node_box_count; i++) {
            render_prepare_checkpoint(cache);
            if (overflow->scroll_values[i * 2u]
                    != layout->node_boxes[i].scroll_x
                || overflow->scroll_values[i * 2u + 1u]
                    != layout->node_boxes[i].scroll_y) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) return true;
    /* The stream depends on which boxes are scrolled and by how much; the
       tiles only on whether any is (overflow_stream_static bakes the stream
       into them while none is, and their own content never holds it). So
       scrolling a box that is already scrolled keeps every tile, and a
       rebuild after damage-limited relayout with nothing scrolled keeps
       every undamaged tile. */
    uint64_t signature = RENDER_OVERFLOW_SIGNATURE_EMPTY;
    bool scrolled = false;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        render_prepare_checkpoint(cache);
        const LayoutNodeBox *box = &layout->node_boxes[i];
        if (box->scroll_x == 0 && box->scroll_y == 0) continue;
        scrolled = true;
        const int values[4] = { box->x, box->y, box->scroll_x, box->scroll_y };
        const unsigned char *bytes = (const unsigned char *) values;
        for (size_t at = 0; at < sizeof(values); at++) {
            signature = (signature ^ bytes[at]) * UINT64_C(1099511628211);
        }
    }
    if (scrolled && signature == RENDER_OVERFLOW_SIGNATURE_EMPTY)
        signature ^= 1u;
    bool was_scrolled =
        cache->overflow_scroll_signature != RENDER_OVERFLOW_SIGNATURE_EMPTY;
    if (scrolled != was_scrolled) cache->overflow_tile_generation++;
    cache->overflow_scroll_signature = signature;
    LayoutPositionedClipIndex positioned = {0};
    if (overflow->clip_count != 0 && overflow->geometry_count != 0)
        layout_positioned_clip_index_prepare(layout, &positioned);
    for (size_t i = 0; i < layout->node_box_count; i++) {
        overflow->scroll_values[i * 2u] = layout->node_boxes[i].scroll_x;
        render_prepare_checkpoint(cache);
        overflow->scroll_values[i * 2u + 1u] = layout->node_boxes[i].scroll_y;
    }
    for (size_t i = 0; i < overflow->clip_count; i++) {
        OverflowClipBox *clip = &overflow->clip_boxes[i];
        render_prepare_checkpoint(cache);
        const LayoutNodeBox *box = &layout->node_boxes[clip->box_index];
        clip->visual_x = box->x;
        clip->visual_y = box->y;
        uint32_t parent = overflow->parent_indices[clip->box_index];
        size_t guard = 0;
        while (parent != OVERFLOW_PARENT_NONE
               && parent < layout->node_box_count
               && guard++ < layout->node_box_count) {
            render_prepare_checkpoint(cache);
            clip->visual_x -= layout->node_boxes[parent].scroll_x;
            clip->visual_y -= layout->node_boxes[parent].scroll_y;
            parent = overflow->parent_indices[parent];
        }
    }
    for (size_t i = 0; i < overflow->geometry_count; i++) {
        OverflowGeometry *geometry = &overflow->geometry[i];
        render_prepare_checkpoint(cache);
        geometry->dx = 0;
        geometry->dy = 0;
        geometry->clip_left = INT_MIN / 2;
        geometry->clip_top = INT_MIN / 2;
        geometry->clip_right = INT_MAX / 2;
        geometry->clip_bottom = INT_MAX / 2;
        geometry->rounded_mask = 0;
        geometry->found = false;
    }
    for (size_t i = 0; i < overflow->clip_count; i++) {
        const OverflowClipBox *clip = &overflow->clip_boxes[i];
        const LayoutNodeBox *box = &layout->node_boxes[clip->box_index];
        size_t at = overflow_geometry_lower_bound(
            overflow, box->scroll_command_start);
        while (at < overflow->geometry_count
               && overflow->geometry[at].command_index
                  < box->scroll_command_end) {
            render_prepare_checkpoint(cache);
            OverflowGeometry *geometry = &overflow->geometry[at++];
            if (layout_positioned_command_escapes_clip_indexed(
                    layout, geometry->command_index, box, &positioned)) {
                continue;
            }
            geometry->found = true;
            geometry->dx -= box->scroll_x;
            geometry->dy -= box->scroll_y;
            int left, top, right, bottom;
            layout_node_box_clip_rect(box, clip->visual_x, clip->visual_y,
                                      &left, &top, &right, &bottom);
            if (box->clips_x) {
                if (left > geometry->clip_left) {
                    geometry->clip_left = left;
                }
                if (right < geometry->clip_right) {
                    geometry->clip_right = right;
                }
            }
            if (box->clips_y) {
                if (top > geometry->clip_top) {
                    geometry->clip_top = top;
                }
                if (bottom < geometry->clip_bottom) {
                    geometry->clip_bottom = bottom;
                }
            }
            if (clip->rounded_ordinal >= 0) {
                geometry->rounded_mask |= UINT64_C(1)
                    << (unsigned) clip->rounded_ordinal;
            }
        }
    }
    overflow->prepared = true;
    /* Fixed descendants participate in the same scroll/clip geometry, so
       the cached fixed layer is stale when one of their offsets or clips
       moved -- not when some other scroller did (a 2 px nested scroll
       beside an open drawer cost a ~0.6 s rebuild of its shadows). */
    uint64_t fixed_signature = overflow_fixed_geometry_signature(cache);
    if (fresh || fixed_signature != cache->fixed_overflow_signature)
        cache->fixed_ready = false;
    cache->fixed_overflow_signature = fixed_signature;
    return true;
}
static bool append_cached_rounded_clip(const LayoutDocument *layout,
                                       const OverflowClipBox *clip,
                                       RoundedClip *clips, size_t capacity,
                                       size_t *count)
{
    const LayoutNodeBox *box = &layout->node_boxes[clip->box_index];
    if (!box->clips_x || !box->clips_y
        || layout_node_box_clip_radius(box) == 0) return true;
    if (*count >= capacity) return false;
    int left, top, right, bottom;
    layout_node_box_clip_rect(box, clip->visual_x, clip->visual_y,
                              &left, &top, &right, &bottom);
    int radius = overflow_clip_radius(layout, box);
    if (style_border_radius_maximum(radius) <= 0) return true;
    clips[(*count)++] = (RoundedClip) {
        left, top, right - left, bottom - top, radius,
            layout_clip_polygon(layout, radius)
    };
    return true;
}

size_t render_overflow_cached_rounded_clips(const TileCache *cache,
                                            size_t command_index,
                                            RoundedClip *clips,
                                            size_t capacity)
{
    const struct RenderOverflowCache *overflow = cache->overflow_cache;
    const OverflowGeometry *geometry = overflow_cached_geometry(
        cache, command_index);
    if (overflow == NULL || geometry == NULL) return 0;
    size_t count = 0;
    if (overflow->rounded_count <= 64u) {
        uint64_t mask = geometry->rounded_mask;
        for (size_t ordinal = 0; ordinal < overflow->rounded_count; ordinal++) {
            if (!(mask & (UINT64_C(1) << ordinal))) continue;
            uint32_t clip_index = overflow->rounded_clip_indices[ordinal];
            if (clip_index >= overflow->clip_count
                || !append_cached_rounded_clip(
                    cache->layout, &overflow->clip_boxes[clip_index], clips,
                    capacity, &count)) break;
        }
        return count;
    }
    for (size_t i = 0; i < overflow->clip_count; i++) {
        const OverflowClipBox *clip = &overflow->clip_boxes[i];
        const LayoutNodeBox *box = &cache->layout->node_boxes[clip->box_index];
        if (command_index < box->scroll_command_start
            || command_index >= box->scroll_command_end) continue;
        if (!append_cached_rounded_clip(cache->layout, clip, clips, capacity,
                                        &count)) break;
    }
    return count;
}

static uint64_t signature_mix_int(uint64_t signature, int64_t value)
{
    for (unsigned shift = 0; shift < 64u; shift += 8u) {
        signature = (signature ^ (uint8_t) ((uint64_t) value >> shift))
                    * UINT64_C(1099511628211);
    }
    return signature;
}

/* Everything fixed_screen_command_geometry() reads from the overflow cache,
   for the fixed ranges' overflow commands. */
static uint64_t overflow_fixed_geometry_signature(const TileCache *cache)
{
    const LayoutDocument *layout = cache->layout;
    uint64_t signature = RENDER_OVERFLOW_SIGNATURE_EMPTY;
    if (layout->command_flags == NULL) return signature;
    for (size_t range = 0; range < layout->fixed_count; range++) {
        const FixedRange *fixed = &layout->fixed_ranges[range];
        size_t end = fixed->command_end < layout->count
            ? fixed->command_end : layout->count;
        for (size_t i = fixed->command_start; i < end; i++) {
            if (!(layout->command_flags[i] & LAYOUT_COMMAND_OVERFLOW))
                continue;
            const OverflowGeometry *geometry =
                overflow_cached_geometry(cache, i);
            if (geometry == NULL) continue;
            signature = signature_mix_int(signature, (int64_t) i);
            signature = signature_mix_int(signature, geometry->found);
            signature = signature_mix_int(signature, geometry->dx);
            signature = signature_mix_int(signature, geometry->dy);
            signature = signature_mix_int(signature, geometry->clip_left);
            signature = signature_mix_int(signature, geometry->clip_top);
            signature = signature_mix_int(signature, geometry->clip_right);
            signature = signature_mix_int(signature, geometry->clip_bottom);
            RoundedClip clips[MAXIMUM_ROUNDED_CLIPS];
            size_t count = render_overflow_cached_rounded_clips(
                cache, i, clips, MAXIMUM_ROUNDED_CLIPS);
            signature = signature_mix_int(signature, (int64_t) count);
            for (size_t clip = 0; clip < count; clip++) {
                signature = signature_mix_int(signature, clips[clip].x);
                signature = signature_mix_int(signature, clips[clip].y);
                signature = signature_mix_int(signature, clips[clip].width);
                signature = signature_mix_int(signature, clips[clip].height);
                signature = signature_mix_int(signature, clips[clip].radius);
                /* Another layout's table may hold another outline there. */
                const uint8_t *outline = (const uint8_t *) clips[clip].polygon;
                for (size_t at = 0; outline != NULL
                         && at < sizeof(*clips[clip].polygon); at++)
                    signature = (signature ^ outline[at])
                        * UINT64_C(1099511628211);
            }
        }
    }
    return signature;
}
/* Rasterizes a moved copy of layout->commands[source]. */
static void rasterize_command_copy(TileCache *cache, RasterTarget *target,
                                   const DrawCommand *copy, size_t source)
{
    cache->raster_copy_source = source + 1u;
    render_rasterize_command(cache, target, copy);
    cache->raster_copy_source = 0;
}
void render_sticky_cache_clear(TileCache *cache)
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
void render_paint_overflow_command(TileCache *cache, uint16_t *frame,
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
        ? render_overflow_cached_rounded_clips(cache, index, rounded_clips,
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
    render_damage_ink_command(cache, &command, visible_left, visible_top,
                       visible_right, visible_bottom, scroll_y);
#endif
    rasterize_command_copy(cache, &target, &command, index);
    cache->overflow_direct_commands++;
}
void render_paint_overlay_command(TileCache *cache, uint16_t *frame,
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
    render_damage_ink_command(cache, command, 0, scroll_y, viewport_width,
                       scroll_y + viewport_height, scroll_y);
#endif
    render_rasterize_command(cache, &target, command);
}

void tile_cache_paint_box(TileCache *cache, const DrawCommand *box)
{
    render_paint_overlay_command(cache, cache->frame, box, 0,
                          cache->last_frame_viewport_width,
                          cache->last_frame_viewport_height);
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

static bool command_raised(const LayoutDocument *layout, size_t i)
{
    return layout->command_flags != NULL
        && (layout->command_flags[i] & LAYOUT_COMMAND_RAISED) != 0;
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

/* A few raised commands next to each other in paint order, and the rows
   they cover: every row for a layer or a scrolled command. */
#define RENDER_RAISED_RUN 8u
#define OVERLAY_STICKY_RUN 16u
typedef struct {
    uint32_t low, high;
    int top, bottom;
} OverlayRaisedRun;

struct RenderOverlayIndex {
    const LayoutDocument *layout;
    uint64_t layout_generation;
    size_t count;
    size_t fixed_count;
    size_t sticky_count;
    const uint32_t *paint_order;
    OverlayPaintEntry *fixed;
    size_t fixed_entries;
    OverlayPaintEntry *sticky;
    size_t sticky_entries;
    OverlayRaisedRun *raised;
    size_t raised_runs;
    /* The rows each OVERLAY_STICKY_RUN entries of `sticky` stand in, top and
       bottom: every row where one of them can move up or down. */
    int (*sticky_rows)[2];
    /* Runs from here on paint over a fixed layer before them. */
    size_t raised_over_fixed;
    bool fixed_indexed;
    bool sticky_indexed;
};

void render_overlay_index_release(TileCache *cache)
{
    if (cache == NULL || cache->overlay_index == NULL) return;
    budget_free(cache->budget, cache->overlay_index->fixed);
    budget_free(cache->budget, cache->overlay_index->sticky);
    budget_free(cache->budget, cache->overlay_index->sticky_rows);
    budget_free(cache->budget, cache->overlay_index->raised);
    budget_free(cache->budget, cache->overlay_index);
    cache->overlay_index = NULL;
}

static bool overlay_command_sticky(const LayoutDocument *layout,
                                   size_t command_index)
{
    if (layout->command_flags != NULL)
        return (layout->command_flags[command_index]
                & LAYOUT_COMMAND_STICKY) != 0;
    return layout_sticky_range_at(layout, command_index) != NULL;
}

/* The index for the current layout, or NULL when it cannot be held (the
   passes then walk the display list as before). */
static void overlay_raised_run_add(const LayoutDocument *layout,
                                   OverlayRaisedRun *run, size_t order,
                                   size_t i, bool first)
{
    const DrawCommand *command = &layout->commands[i];
    bool moves = (layout->command_flags[i]
                  & (LAYOUT_COMMAND_UNTILED | LAYOUT_COMMAND_OVERFLOW)) != 0;
    int top = moves ? INT_MIN : command->y;
    int bottom = moves ? INT_MAX
        : render_saturating_add_int(command->y, command->height);
    if (first) *run = (OverlayRaisedRun) { (uint32_t) order, 0, top, bottom };
    if (top < run->top) run->top = top;
    if (bottom > run->bottom) run->bottom = bottom;
    run->high = (uint32_t) order + 1u;
}

/* What sticks to a side alone, in boxes none of which scrolls up or down,
   never leaves its rows: a table's first column. */
static bool overlay_sticky_keeps_rows(const LayoutDocument *layout, size_t i)
{
    const StickyRange *range = layout_sticky_range_at(layout, i);
    if (range == NULL || range->top != INT_MAX
        || range->bottom_inset != INT_MAX || range->outer_plus_one != 0)
        return false;
    const lxb_dom_node_t *node = range->node;
    for (unsigned depth = 0; node != NULL; node = node->parent, depth++) {
        const LayoutNodeBox *box = depth > 256u ? NULL
            : layout_box_for_node(layout, node);
        if (depth > 256u || (box != NULL && box->clips_y
                             && box->content_height > box->client_height))
            return false;
    }
    return true;
}

static void overlay_sticky_rows_fill(TileCache *cache,
                                     struct RenderOverlayIndex *index)
{
    const LayoutDocument *layout = cache->layout;
    size_t runs = (index->sticky_entries + OVERLAY_STICKY_RUN - 1u)
        / OVERLAY_STICKY_RUN;
    /* A few are cheaper to paint than to ask about. */
    if (runs < 4u) return;
    index->sticky_rows = budget_alloc_array(cache->budget,
                                            runs, sizeof(*index->sticky_rows));
    for (size_t run = 0; index->sticky_rows != NULL && run < runs; run++) {
        int top = INT_MAX, bottom = INT_MIN;
        for (size_t at = run * OVERLAY_STICKY_RUN;
             at < index->sticky_entries && at < (run + 1u) * OVERLAY_STICKY_RUN;
             at++) {
            size_t i = index->sticky[at].command;
            const DrawCommand *command = &layout->commands[i];
            if (!overlay_sticky_keeps_rows(layout, i)) {
                top = INT_MIN;
                bottom = INT_MAX;
                break;
            }
            int end = render_saturating_add_int(command->y, command->height);
            if (command->y < top) top = command->y;
            if (end > bottom) bottom = end;
        }
        index->sticky_rows[run][0] = render_saturating_subtract_int(top, 64);
        index->sticky_rows[run][1] = render_saturating_add_int(bottom, 64);
    }
}

static const struct RenderOverlayIndex *overlay_index_prepare(TileCache *cache)
{
    const LayoutDocument *layout = cache->layout;
    struct RenderOverlayIndex *index = cache->overlay_index;
    if (index != NULL && index->layout == layout
        && index->layout_generation == layout->build_generation
        && index->count == layout->count
        && index->fixed_count == layout->fixed_count
        && index->sticky_count == layout->sticky_count
        && index->paint_order == layout->paint_order) return index;
    render_overlay_index_release(cache);
    if (layout->count > UINT32_MAX) return NULL;
    size_t sticky_ranges = layout->sticky_count;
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
    size_t raised_runs = 0, raised_over_fixed = SIZE_MAX;
    for (size_t pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            index = budget_calloc(cache->budget, 1, sizeof(*index));
            if (index == NULL) return NULL;
            index->fixed_indexed = fixed_entries <= RENDER_OVERLAY_INDEX_LIMIT;
            index->sticky_indexed =
                sticky_entries <= RENDER_OVERLAY_INDEX_LIMIT;
            if (!index->fixed_indexed) fixed_entries = 0;
            if (!index->sticky_indexed) sticky_entries = 0;
            index->fixed = fixed_entries == 0 ? NULL : budget_alloc_array(
                cache->budget, fixed_entries, sizeof(*index->fixed));
            index->sticky = sticky_entries == 0 ? NULL : budget_alloc_array(
                cache->budget, sticky_entries, sizeof(*index->sticky));
            index->raised = raised_runs == 0 ? NULL : budget_alloc_array(
                cache->budget, raised_runs, sizeof(*index->raised));
            cache->overlay_index = index;
            if ((raised_runs != 0 && index->raised == NULL)
                || (fixed_entries != 0 && index->fixed == NULL)
                || (sticky_entries != 0 && index->sticky == NULL)) {
                render_overlay_index_release(cache);
                return NULL;
            }
        }
        size_t fixed_at = 0, sticky_at = 0;
        size_t runs = 0, run_start = 0, run_end = SIZE_MAX;
        raised_over_fixed = SIZE_MAX;
        for (size_t order = 0; order < layout->count; order++) {
            render_prepare_checkpoint(cache);
            size_t i = ordered ? layout->paint_order[order] : order;
            if (raised_over_fixed == SIZE_MAX && flagged
                && (layout->command_flags[i] & LAYOUT_COMMAND_FIXED) != 0) {
                raised_over_fixed = runs;
                run_end = SIZE_MAX;
            }
            if (command_raised(layout, i)) {
                if (order != run_end || order - run_start >= RENDER_RAISED_RUN) {
                    run_start = order;
                    runs++;
                }
                run_end = order + 1u;
                if (pass == 1)
                    overlay_raised_run_add(layout, &index->raised[runs - 1u],
                                           order, i, order == run_start);
            }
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
                && overlay_command_sticky(layout, i)) {
                if (pass == 1) index->sticky[sticky_at] = (OverlayPaintEntry) {
                    (uint32_t) order, (uint32_t) i };
                sticky_at++;
            }
        }
        fixed_entries = fixed_at;
        sticky_entries = sticky_at;
        raised_runs = runs;
    }
    index->layout = layout;
    index->layout_generation = layout->build_generation;
    index->count = layout->count;
    index->fixed_count = layout->fixed_count;
    index->sticky_count = layout->sticky_count;
    index->paint_order = layout->paint_order;
    index->fixed_entries = fixed_entries;
    index->sticky_entries = sticky_entries;
    index->raised_runs = raised_runs;
    index->raised_over_fixed = raised_over_fixed;
    if (index->sticky_indexed) overlay_sticky_rows_fill(cache, index);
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
        fixed->rounded_clip_count = render_overflow_cached_rounded_clips(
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
bool render_fixed_cache_composition_order(const LayoutDocument *layout,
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

bool render_fixed_cache_image_witness(TileCache *cache,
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

bool render_build_fixed_cache(TileCache *cache, int viewport_width,
                              int viewport_height)
{
    if (fixed_cache_disabled_by_env()) return false;
    if (cache->layout->fixed_count == 0) return true;
    /* A backdrop filter samples the already-composited page.  The ordinary
       fixed cache is deliberately page-independent, so route only these rare
       bounded commands through the direct framebuffer path. */
    if (layout_has_unbounded_css_backdrop_filter(
            cache->layout, viewport_width, viewport_height)) return false;
    if (!render_fixed_cache_composition_order(cache->layout, NULL)) return false;
    if (cache->layout->command_flags != NULL) {
        (void) render_overflow_cache_prepare(cache);
    }
    if (cache->fixed_ready
        && cache->fixed_viewport_width == viewport_width
        && cache->fixed_viewport_height == viewport_height
        && cache->fixed_font_generation == font_generation()) return true;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_fixed_changed(cache);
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
    const struct RenderOverlayIndex *index = overlay_index_prepare(cache);
    bool indexed = index != NULL && index->fixed_indexed;
    size_t scan_end = indexed ? index->fixed_entries : cache->layout->count;
    /* Global paint order, not range order: stacking between separate
       fixed elements follows z-index (a z-index:2 drawer above the
       z-index:1 scrim that follows it in the document). */
    for (size_t order = 0; order < scan_end; order++) {
        size_t i = indexed ? index->fixed[order].command
                   : (cache->layout->paint_order_count == cache->layout->count
                      ? cache->layout->paint_order[order] : order);
        render_prepare_checkpoint(cache);
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX || command_raised(cache->layout, i))
            continue;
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
        (void) render_fixed_cache_image_witness(cache, cache->layout, true);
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
    cache->fixed_row_first = budget_alloc_array(
        cache->budget, height, sizeof(*cache->fixed_row_first));
    cache->fixed_row_last = budget_alloc_array(
        cache->budget, height, sizeof(*cache->fixed_row_last));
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
    for (size_t order = 0; order < scan_end; order++) {
        size_t i = indexed ? index->fixed[order].command
                   : (cache->layout->paint_order_count == cache->layout->count
                      ? cache->layout->paint_order[order] : order);
        render_prepare_checkpoint(cache);
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX || command_raised(cache->layout, i))
            continue;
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
    (void) render_fixed_cache_image_witness(cache, cache->layout, true);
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
bool render_fixed_cache_patch(TileCache *cache, int left, int top,
                              int right, int bottom)
{
    if (!cache->fixed_ready || cache->fixed_backdrop
        || cache->fixed_pixels == NULL || cache->fixed_alpha == NULL)
        return false;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_fixed_changed(cache);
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
    const struct RenderOverlayIndex *patch_index = overlay_index_prepare(cache);
    bool patch_indexed = patch_index != NULL && patch_index->fixed_indexed;
    size_t patch_end = patch_indexed
        ? patch_index->fixed_entries : cache->layout->count;
    for (size_t at = 0; at < patch_end; at++) {
        size_t i = patch_indexed ? patch_index->fixed[at].command : at;
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX || command_raised(cache->layout, i))
            continue;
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
    /* The same global paint order and clips as render_build_fixed_cache. */
    const struct RenderOverlayIndex *index = overlay_index_prepare(cache);
    bool indexed = index != NULL && index->fixed_indexed;
    size_t end = indexed ? index->fixed_entries : cache->layout->count;
    for (size_t at = 0; at < end; at++) {
        cache->overlay_commands_visited++;
        size_t i = indexed ? index->fixed[at].command
            : cache->layout->paint_order_count == cache->layout->count
                ? cache->layout->paint_order[at] : at;
        size_t range_index = fixed_command_owner(cache->layout, i);
        if (range_index == SIZE_MAX || command_raised(cache->layout, i))
            continue;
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

void render_paint_cached_fixed_overlays(TileCache *cache, uint16_t *frame,
                                        int viewport_width,
                                        int viewport_height)
{
    if (!cache->fixed_ready || cache->fixed_pixels == NULL
        || cache->fixed_alpha == NULL) return;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_fixed_blit(cache);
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
        render_damage_span(cache, &fixed_run, cache->fixed_left + first,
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
            if (render_damage_parked_at(cache, screen_x, screen_y)) continue;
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
    render_damage_span_flush(cache, &fixed_run);
    if (mask_backdrop) render_damage_fixed_changed(cache);
#endif
    if (mask_backdrop) cache->fixed_backdrop_masked = true;
    cache->fixed_cache_blits++;
}

/* Clip geometry for stuck sticky commands, built from the overflow cache.
   A stuck range moves only the clip boxes inside its subtree, so the cached
   geometry of a run (which folds every box that applies to it) cannot be
   used as is. Walking every node box per command instead cost a frame
   ~1.3 ms on a host page of 8,000 boxes. `clips` lists the cached clip
   boxes whose scroll range meets the commands of the ranges that move the
   command, with bits set for those that move along an axis; the last run's
   moved geometry is kept, since every command of a run has the same clip
   boxes. */
enum { STICKY_CLIP_LIST = 24 };
typedef struct {
    const StickyRange *range_x, *range_y;
    size_t count;
    bool complete;
    uint32_t clips[STICKY_CLIP_LIST];
    const OverflowGeometry *run;
    StickyMove move;
    OverflowGeometry geometry;
    RoundedClip rounded[MAXIMUM_ROUNDED_CLIPS];
    size_t rounded_count;
} StickyClipScratch;

#define STICKY_CLIP_MOVES_X UINT32_C(0x80000000)
#define STICKY_CLIP_MOVES_Y UINT32_C(0x40000000)
#define STICKY_CLIP_INDEX UINT32_C(0x3fffffff)

/* Clip box `c` with its bits, or UINT32_MAX when it holds none of the
   commands. */
static uint32_t sticky_clip_entry(TileCache *cache, size_t c,
                                  const StickyMove *move)
{
    const LayoutNodeBox *box = &cache->layout->node_boxes[
        cache->overflow_cache->clip_boxes[c].box_index];
    const StickyRange *range =
        move->range_y != NULL ? move->range_y : move->range_x;
    cache->sticky_overflow_box_visits++;
    if ((!box->clips_x && !box->clips_y)
        || box->scroll_command_start >= range->command_end
        || box->scroll_command_end <= range->command_start) return UINT32_MAX;
    return (uint32_t) c
        | (sticky_clip_moves(box, move->range_x) ? STICKY_CLIP_MOVES_X : 0)
        | (sticky_clip_moves(box, move->range_y) ? STICKY_CLIP_MOVES_Y : 0);
}

static void sticky_clip_list_prepare(TileCache *cache,
                                     StickyClipScratch *scratch,
                                     const StickyMove *move)
{
    if (scratch->range_x == move->range_x
        && scratch->range_y == move->range_y) return;
    const struct RenderOverflowCache *overflow = cache->overflow_cache;
    scratch->range_x = move->range_x;
    scratch->range_y = move->range_y;
    scratch->count = 0;
    scratch->complete = true;
    scratch->run = NULL;
    for (size_t c = 0; c < overflow->clip_count; c++) {
        uint32_t entry = sticky_clip_entry(cache, c, move);
        if (entry == UINT32_MAX) continue;
        if (scratch->count == STICKY_CLIP_LIST) {
            scratch->complete = false;
            return;
        }
        scratch->clips[scratch->count++] = entry;
    }
}

/* The cached geometry of `run` with the clip boxes inside the sticky boxes
   moved: the same boxes, origins and rounded clips the uncached walk
   (render_overflow_command_geometry_moved) finds for the run's commands. */
static const OverflowGeometry *sticky_run_geometry(
    TileCache *cache, StickyClipScratch *scratch,
    const OverflowGeometry *run, const StickyMove *move)
{
    if (scratch->run == run && scratch->move.range_x == move->range_x
        && scratch->move.range_y == move->range_y
        && scratch->move.dx == move->dx
        && scratch->move.dy == move->dy) return &scratch->geometry;
    struct RenderOverflowCache *overflow = cache->overflow_cache;
    const LayoutDocument *layout = cache->layout;
    sticky_clip_list_prepare(cache, scratch, move);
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
        uint32_t entry = scratch->complete ? scratch->clips[at]
            : sticky_clip_entry(cache, at, move);
        if (entry == UINT32_MAX) continue;
        size_t c = entry & STICKY_CLIP_INDEX;
        const OverflowClipBox *clip = &overflow->clip_boxes[c];
        const LayoutNodeBox *box = &layout->node_boxes[clip->box_index];
        if (command < box->scroll_command_start
            || command >= box->scroll_command_end
            || layout_positioned_command_escapes_clip_indexed(
                   layout, command, box, &overflow->positioned)) continue;
        geometry->found = true;
        geometry->dx -= box->scroll_x;
        geometry->dy -= box->scroll_y;
        int x = render_saturating_add_int(clip->visual_x,
            (entry & STICKY_CLIP_MOVES_X) != 0 ? move->dx : 0);
        int y = render_saturating_add_int(clip->visual_y,
            (entry & STICKY_CLIP_MOVES_Y) != 0 ? move->dy : 0);
        int left, top, right, bottom;
        layout_node_box_clip_rect(box, x, y,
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
                    left, top, right - left, bottom - top, radius,
            layout_clip_polygon(layout, radius)
                };
            }
        }
    }
    scratch->run = run;
    scratch->move = *move;
    return geometry;
}

/* Paints sticky command `i` moved with its sticky boxes, clipped like the
   tile pass would clip it when it sits in an overflow box. `layer`: into the
   cached sticky layer instead of the frame. */
static void paint_sticky_command(TileCache *cache,
                                 RasterTarget *base_target, size_t i,
                                 const StickyMove *move, int scroll_y,
                                 bool layer, StickyClipScratch *scratch)
{
    DrawCommand command = cache->layout->commands[i];
    command.x = render_saturating_add_int(command.x, move->dx);
    command.y = render_saturating_add_int(command.y, move->dy);
    if (cache->layout->command_flags == NULL
        || !(cache->layout->command_flags[i] & LAYOUT_COMMAND_OVERFLOW)) {
        if (!layer) {
            cache->raster_copy_source = i + 1u;
            render_paint_overlay_command(cache, base_target->pixels, &command,
                                         scroll_y, base_target->width,
                                         base_target->height);
            cache->raster_copy_source = 0;
        } else if (intersects(&command, base_target->left, base_target->top,
                              base_target->right, base_target->bottom)) {
            rasterize_command_copy(cache, base_target, &command, i);
        }
        return;
    }
    int dx = 0, dy = 0, clip_left = 0, clip_top = 0;
    int clip_right = 0, clip_bottom = 0;
    const OverflowGeometry *geometry = overflow_cached_geometry(cache, i);
    const RoundedClip *moved_rounded = NULL;
    size_t moved_rounded_count = 0;
    if (geometry != NULL && (move->dx != 0 || move->dy != 0)) {
        geometry = sticky_run_geometry(cache, scratch, geometry, move);
        moved_rounded = scratch->rounded;
        moved_rounded_count = scratch->rounded_count;
    }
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
    } else {
        cache->sticky_overflow_box_visits += cache->layout->node_box_count;
        if (!render_overflow_command_geometry_moved(
                cache->layout, i, &dx, &dy, &clip_left, &clip_top,
                &clip_right, &clip_bottom, NULL, move)) return;
    }
    command.x = render_saturating_add_int(command.x, dx);
    command.y = render_saturating_add_int(command.y, dy);
    RasterTarget target = *base_target;
    if (clip_left > target.left) target.left = clip_left;
    if (clip_right < target.right) target.right = clip_right;
    if (clip_top > target.top) target.top = clip_top;
    if (clip_bottom < target.bottom) target.bottom = clip_bottom;
    if (target.right <= target.left || target.bottom <= target.top
        || !intersects(&command, target.left, target.top, target.right,
                       target.bottom)) return;
    RoundedClip rounded_clips[MAXIMUM_ROUNDED_CLIPS];
    target.rounded_clips = rounded_clips;
    if (moved_rounded != NULL) {
        target.rounded_clips = moved_rounded;
        target.rounded_clip_count = moved_rounded_count;
    } else if (geometry != NULL) {
        target.rounded_clip_count = render_overflow_cached_rounded_clips(
            cache, i, rounded_clips, MAXIMUM_ROUNDED_CLIPS);
    } else {
        target.rounded_clip_count = render_overflow_rounded_clips_moved(
            cache->layout, i, rounded_clips, MAXIMUM_ROUNDED_CLIPS, NULL,
            move);
    }
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (!layer)
        render_damage_ink_command(cache, &command, target.left, target.top,
                                  target.right, target.bottom, scroll_y);
#endif
    rasterize_command_copy(cache, &target, &command, i);
}

static RasterTarget sticky_frame_target(uint16_t *frame, int scroll_y,
                                        int viewport_width,
                                        int viewport_height)
{
    return (RasterTarget) {
        .pixels = frame,
        .stride = (size_t) viewport_width,
        .origin_y = scroll_y,
        .width = viewport_width,
        .height = viewport_height,
        .top = scroll_y,
        .right = viewport_width,
        .bottom = render_saturating_add_int(scroll_y, viewport_height)
    };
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
        render_damage_span(cache, &sticky_run, cache->sticky_left + first,
                    cache->sticky_left + last + 1, screen_y);
#endif
        for (int x = first; x <= last; x++) {
            int screen_x = cache->sticky_left + x;
            if (screen_x < 0 || screen_x >= viewport_width) continue;
#ifdef TILEFINCH_LIBRARY_DISPLAY
            if (render_damage_parked_at(cache, screen_x, screen_y)) continue;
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
    render_damage_span_flush(cache, &sticky_run);
#endif
    cache->sticky_cache_blits++;
}

static bool build_sticky_cache(TileCache *cache, int scroll_y,
                               int viewport_width, int viewport_height,
                               uint64_t state_hash, bool indexed,
                               const OverlayPaintEntry *entries,
                               size_t entry_count, bool ordered)
{
    const LayoutDocument *layout = cache->layout;
    int viewport_bottom = render_saturating_add_int(scroll_y, viewport_height);
    int left = viewport_width, top = viewport_height, right = 0, bottom = 0;
    StickyClipScratch clip_scratch = { .range_x = NULL };
    size_t end = indexed ? entry_count : layout->count;
    for (size_t at = 0; at < end; at++) {
        size_t i = indexed ? entries[at].command
            : ordered ? layout->paint_order[at] : at;
        if ((layout->command_flags[i] & LAYOUT_COMMAND_RAISED) != 0
            || (layout->command_flags[i] & LAYOUT_COMMAND_STICKY) == 0) continue;
        StickyMove move = layout_sticky_move(layout, i, scroll_y,
                                             viewport_height);
        const DrawCommand *cmd = &layout->commands[i];
        if (draw_command_backdrop_blur(cmd) != 0u
            || draw_command_blend_code(cmd) != 0
            || (cmd->type == DRAW_IMAGE && cmd->image != NULL
                && cmd->image->is_canvas)) {
            return false;
        }
        int screen_l = 0, screen_r = viewport_width;
        int doc_y = scroll_y, doc_b = viewport_bottom;
        if ((layout->command_flags[i] & LAYOUT_COMMAND_OVERFLOW) != 0) {
            /* Where its scroll containers show it. */
            int dx, dy, clip_left, clip_top, clip_right, clip_bottom;
            const OverflowGeometry *geometry =
                overflow_cached_geometry(cache, i);
            if (geometry != NULL
                && (move.dx != 0 || move.dy != 0))
                geometry = sticky_run_geometry(cache, &clip_scratch, geometry,
                                               &move);
            if (geometry != NULL) {
                if (!geometry->found) continue;
                dx = geometry->dx;
                dy = geometry->dy;
                clip_left = geometry->clip_left;
                clip_top = geometry->clip_top;
                clip_right = geometry->clip_right;
                clip_bottom = geometry->clip_bottom;
            } else if (!render_overflow_command_geometry_moved(
                           layout, i, &dx, &dy, &clip_left, &clip_top,
                           &clip_right, &clip_bottom, NULL, &move)) {
                continue;
            }
            move.dx = render_saturating_add_int(move.dx, dx);
            move.dy = render_saturating_add_int(move.dy, dy);
            if (clip_left > screen_l) screen_l = clip_left;
            if (clip_right < screen_r) screen_r = clip_right;
            if (clip_top > doc_y) doc_y = clip_top;
            if (clip_bottom < doc_b) doc_b = clip_bottom;
        }
        int ink = cmd->type == DRAW_TEXT ? 2 : 0;
        int x = render_saturating_add_int(cmd->x, move.dx);
        int y = render_saturating_add_int(cmd->y, move.dy);
        if (x - ink > screen_l) screen_l = x - ink;
        if (y - ink > doc_y) doc_y = y - ink;
        x = render_saturating_add_int(x, cmd->width + ink);
        y = render_saturating_add_int(y, cmd->height + ink);
        if (x < screen_r) screen_r = x;
        if (y < doc_b) doc_b = y;
        if (doc_b <= doc_y || screen_r <= screen_l) continue;
        int screen_t = doc_y - scroll_y, screen_b = doc_b - scroll_y;
        if (screen_l < left) left = screen_l;
        if (screen_t < top) top = screen_t;
        if (screen_r > right) right = screen_r;
        if (screen_b > bottom) bottom = screen_b;
    }
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > viewport_width) right = viewport_width;
    if (bottom > viewport_height) bottom = viewport_height;
    render_sticky_cache_clear(cache);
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
    cache->sticky_row_first = budget_alloc_array(
        cache->budget, height, sizeof(*cache->sticky_row_first));
    cache->sticky_row_last = budget_alloc_array(
        cache->budget, height, sizeof(*cache->sticky_row_last));
    if (cache->sticky_pixels == NULL || cache->sticky_alpha == NULL
        || cache->sticky_row_first == NULL || cache->sticky_row_last == NULL) {
        render_sticky_cache_clear(cache);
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
    for (size_t at = 0; at < end; at++) {
        cache->overlay_commands_visited++;
        size_t i = indexed ? entries[at].command
            : ordered ? layout->paint_order[at] : at;
        if ((layout->command_flags[i] & LAYOUT_COMMAND_RAISED) != 0
            || (layout->command_flags[i] & LAYOUT_COMMAND_STICKY) == 0) continue;
        StickyMove move = layout_sticky_move(layout, i, scroll_y,
                                             viewport_height);
        paint_sticky_command(cache, &target, i, &move, scroll_y, true,
                             &clip_scratch);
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
void render_paint_sticky_overlays(TileCache *cache, uint16_t *frame,
                                  int scroll_y, int viewport_width,
                                  int viewport_height, size_t first_order)
{
    const LayoutDocument *layout = cache->layout;
    bool untiled = layout->command_flags != NULL;
    StickyClipScratch clip_scratch = { .range_x = NULL };
    bool painting = untiled && layout->sticky_count != 0;
    uint64_t state_hash = UINT64_C(14695981039346656037);
    bool any_pinned = false;
    for (size_t range_index = 0; range_index < layout->sticky_count;
         range_index++) {
        const StickyRange *range = &layout->sticky_ranges[range_index];
        int dy = layout_sticky_offset(layout, range, scroll_y, viewport_height);
        int screen_top = render_saturating_subtract_int(
            render_saturating_add_int(range->origin_y, dy), scroll_y);
        int screen_bottom = render_saturating_subtract_int(
            render_saturating_add_int(range->bottom_y, dy), scroll_y);
        bool shown = screen_bottom > -64 && screen_top < viewport_height + 64;
        if (!shown && painting) continue;
        int dx = layout_sticky_offset_x(layout, range);
        painting |= dx != 0 || dy != 0;
        if (shown) {
            if (dx != 0 || dy != 0) any_pinned = true;
            uint64_t key = ((uint64_t) (range_index + 1u) << 32)
                | (uint32_t) render_saturating_subtract_int(dy, scroll_y);
            state_hash ^= key;
            state_hash *= UINT64_C(1099511628211);
            state_hash ^= (uint32_t) dx;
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
                && build_sticky_cache(cache, scroll_y,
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
    }
    /* One pass in paint order, each command once. */
    RasterTarget target = sticky_frame_target(frame, scroll_y, viewport_width,
                                              viewport_height);
    size_t end = indexed ? entry_count : layout->count;
    int screen_end = render_saturating_add_int(scroll_y, viewport_height);
    for (size_t at = indexed ? entry_start : first_order; at < end; at++) {
        if (indexed && index->sticky_rows != NULL
            && (at == entry_start || at % OVERLAY_STICKY_RUN == 0)) {
            const int *rows = index->sticky_rows[at / OVERLAY_STICKY_RUN];
            if (rows[1] <= scroll_y || rows[0] >= screen_end) {
                at |= OVERLAY_STICKY_RUN - 1u;
                continue;
            }
        }
        cache->overlay_commands_visited++;
        size_t i = indexed ? entries[at].command
            : ordered ? layout->paint_order[at] : at;
        if (!overlay_command_sticky(layout, i) || command_raised(layout, i))
            continue;
        StickyMove move = layout_sticky_move(layout, i, scroll_y,
                                             viewport_height);
        if (!untiled && move.dx == 0 && move.dy == 0) continue;
        paint_sticky_command(cache, &target, i, &move, scroll_y, false,
                             &clip_scratch);
    }
}

/* Paints a command of a fixed range at its place on the screen. */
static void paint_fixed_command(TileCache *cache, uint16_t *frame, size_t i,
                                const FixedRange *range, int scroll_y,
                                int viewport_width, int viewport_height)
{
    if (range->scroll_end != INT_MAX && scroll_y >= range->scroll_end) return;
    FixedScreenCommand fixed;
    if (!fixed_screen_command_geometry(cache, range, i, viewport_width,
                                       viewport_height, &fixed)) return;
    if (range->clip_node != NULL) {
        /* The clip-path ancestor scrolls with the document. */
        const LayoutNodeBox *owner = layout_box_for_node(
            cache->layout, range->clip_node);
        if (owner == NULL) return;
        int inset_x = owner->clip_inset_left;
        int inset_y = owner->clip_inset_top;
        int owner_x = owner->x, owner_y = owner->y;
        layout_apply_node_sticky(cache->layout, owner->node, scroll_y,
                                 viewport_height, &owner_x, &owner_y);
        int left = render_saturating_add_int(owner_x, inset_x);
        int right = render_saturating_add_int(
            owner_x, owner->width - inset_x);
        int top = render_saturating_subtract_int(
            render_saturating_add_int(owner_y, inset_y), scroll_y);
        int bottom = render_saturating_subtract_int(
            render_saturating_add_int(
                owner_y, owner->height - inset_y), scroll_y);
        if (left > fixed.clip_left) fixed.clip_left = left;
        if (right < fixed.clip_right) fixed.clip_right = right;
        if (top > fixed.clip_top) fixed.clip_top = top;
        if (bottom < fixed.clip_bottom) fixed.clip_bottom = bottom;
        if (fixed.clip_right <= fixed.clip_left
            || fixed.clip_bottom <= fixed.clip_top) return;
    }
    RasterTarget clipped = {
        .pixels = frame,
        .stride = (size_t) viewport_width,
        .width = viewport_width,
        .height = viewport_height,
        .left = fixed.clip_left,
        .top = fixed.clip_top,
        .right = fixed.clip_right,
        .bottom = fixed.clip_bottom,
        .rounded_clips = fixed.rounded_clips,
        .rounded_clip_count = fixed.rounded_clip_count
    };
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_ink_command(cache, &fixed.command, clipped.left,
                       clipped.top, clipped.right, clipped.bottom, 0);
#endif
    rasterize_command_copy(cache, &clipped, &fixed.command, i);
}

static void paint_fixed_overlays(TileCache *cache, uint16_t *frame,
                                 int scroll_y, int viewport_width,
                                 int viewport_height, bool bounded_only)
{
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
        if (range_index == SIZE_MAX || command_raised(cache->layout, i))
            continue;
        const FixedRange *range = &cache->layout->fixed_ranges[range_index];
        if (bounded_only && range->scroll_end == INT_MAX) continue;
        paint_fixed_command(cache, frame, i, range, scroll_y, viewport_width,
                            viewport_height);
    }
}

static void paint_raised_run(TileCache *cache, uint16_t *frame, size_t low,
                             size_t high, int scroll_y, int viewport_width,
                             int viewport_height)
{
    const LayoutDocument *layout = cache->layout;
    StickyClipScratch clip_scratch = { .range_x = NULL };
    RasterTarget target = sticky_frame_target(frame, scroll_y, viewport_width,
                                              viewport_height);
    OverflowFallback fallback = {0};
    for (size_t at = low; at < high; at++) {
        size_t i = layout->paint_order[at];
        uint8_t flags = layout->command_flags[i];
        if ((flags & LAYOUT_COMMAND_RAISED) == 0) continue;
        cache->overlay_commands_visited++;
        size_t fixed = fixed_command_owner(layout, i);
        if (fixed != SIZE_MAX) {
            paint_fixed_command(cache, frame, i, &layout->fixed_ranges[fixed],
                                scroll_y, viewport_width, viewport_height);
            continue;
        }
        if ((flags & LAYOUT_COMMAND_STICKY) != 0) {
            StickyMove move = layout_sticky_move(layout, i, scroll_y,
                                                 viewport_height);
            paint_sticky_command(cache, &target, i, &move, scroll_y, false,
                                 &clip_scratch);
        }
        else if ((flags & LAYOUT_COMMAND_OVERFLOW) != 0)
            render_paint_overflow_command(cache, frame, i, scroll_y,
                                          viewport_width, viewport_height,
                                          &fallback);
        else
            render_paint_overlay_command(cache, frame, &layout->commands[i],
                                         scroll_y, viewport_width,
                                         viewport_height);
    }
}

/* The commands above a layer they follow, and the layers above those:
   either the ones that come before every fixed layer or the others. */
static __attribute__((noinline)) void paint_raised_overlays(
    TileCache *cache, uint16_t *frame, int scroll_y, int viewport_width,
    int viewport_height, bool over_fixed)
{
    const LayoutDocument *layout = cache->layout;
    const struct RenderOverlayIndex *index = overlay_index_prepare(cache);
    if (layout->command_flags == NULL
        || layout->paint_order_count != layout->count
        || (index != NULL && index->raised_runs == 0)) return;
    if (index == NULL) {
        size_t split = 0;
        while (split < layout->count
               && (layout->command_flags[layout->paint_order[split]]
                   & LAYOUT_COMMAND_FIXED) == 0) split++;
        paint_raised_run(cache, frame, over_fixed ? split : 0,
                         over_fixed ? layout->count : split, scroll_y,
                         viewport_width, viewport_height);
        return;
    }
    for (size_t at = 0; at < index->raised_runs; at++) {
        const OverlayRaisedRun *run = &index->raised[at];
        if ((at >= index->raised_over_fixed) == over_fixed
            && run->bottom > scroll_y
            && run->top < render_saturating_add_int(scroll_y, viewport_height))
            paint_raised_run(cache, frame, run->low, run->high, scroll_y,
                             viewport_width, viewport_height);
    }
}

/* The fixed layers over the page and its sticky ones, then what paints over
   them. `fixed_cached`: render_build_fixed_cache() holds the layer. */
void render_paint_layers(TileCache *cache, uint16_t *frame, int scroll_y,
                         int viewport_width, int viewport_height,
                         bool fixed_cached)
{
    bool layered = cache->layout->fixed_count != 0
        || cache->layout->sticky_count != 0;
    if (layered)
        paint_raised_overlays(cache, frame, scroll_y, viewport_width,
                              viewport_height, false);
    if (cache->layout->fixed_count != 0) {
        bool bounded_first = false;
        if (fixed_cached)
            (void) render_fixed_cache_composition_order(cache->layout,
                                                        &bounded_first);
        if (!fixed_cached || bounded_first)
            paint_fixed_overlays(cache, frame, scroll_y, viewport_width,
                                 viewport_height, fixed_cached);
        if (fixed_cached) {
            render_paint_cached_fixed_overlays(cache, frame, viewport_width,
                                               viewport_height);
            if (!bounded_first)
                paint_fixed_overlays(cache, frame, scroll_y, viewport_width,
                                     viewport_height, true);
        }
    }
    if (layered)
        paint_raised_overlays(cache, frame, scroll_y, viewport_width,
                              viewport_height, true);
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
    int64_t left = (int64_t) x - 2, top = (int64_t) y - 2;
    int64_t right = (int64_t) x + width + 1;
    int64_t bottom = (int64_t) y + height + 1;
    if (right < 0 || bottom < 0 || left >= viewport_width
        || top >= viewport_height) return;
    uint16_t white = rgb565(0xffffff);
    uint16_t blue = rgb565(0x0a84ff);
    int64_t px_begin = left < 0 ? 0 : left;
    int64_t px_end = right >= viewport_width ? (int64_t) viewport_width - 1 : right;
    bool draw_h = (top >= 0 && top < viewport_height)
        || (bottom >= 0 && bottom < viewport_height)
        || (top + 1 >= 0 && top + 1 < viewport_height)
        || (bottom - 1 >= 0 && bottom - 1 < viewport_height);
    if (draw_h) {
        for (int64_t px = px_begin; px <= px_end; px++) {
            if (top >= 0 && top < viewport_height)
                focus_pixel(frame, viewport_width, viewport_height,
                            (int) px, (int) top, white);
            if (bottom >= 0 && bottom < viewport_height)
                focus_pixel(frame, viewport_width, viewport_height,
                            (int) px, (int) bottom, white);
            if (top + 1 >= 0 && top + 1 < viewport_height)
                focus_pixel(frame, viewport_width, viewport_height,
                            (int) px, (int) (top + 1), blue);
            if (bottom - 1 >= 0 && bottom - 1 < viewport_height)
                focus_pixel(frame, viewport_width, viewport_height,
                            (int) px, (int) (bottom - 1), blue);
        }
    }
    int64_t py_begin = top < 0 ? 0 : top;
    int64_t py_end = bottom >= viewport_height ? (int64_t) viewport_height - 1 : bottom;
    bool draw_v = (left >= 0 && left < viewport_width)
        || (right >= 0 && right < viewport_width)
        || (left + 1 >= 0 && left + 1 < viewport_width)
        || (right - 1 >= 0 && right - 1 < viewport_width);
    if (draw_v) {
        for (int64_t py = py_begin; py <= py_end; py++) {
            if (left >= 0 && left < viewport_width)
                focus_pixel(frame, viewport_width, viewport_height,
                            (int) left, (int) py, white);
            if (right >= 0 && right < viewport_width)
                focus_pixel(frame, viewport_width, viewport_height,
                            (int) right, (int) py, white);
            if (left + 1 >= 0 && left + 1 < viewport_width)
                focus_pixel(frame, viewport_width, viewport_height,
                            (int) (left + 1), (int) py, blue);
            if (right - 1 >= 0 && right - 1 < viewport_width)
                focus_pixel(frame, viewport_width, viewport_height,
                            (int) (right - 1), (int) py, blue);
        }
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
        ? tilefinch_rgb565_round_u8((color >> 16) & 0xffu,
                                    (color >> 8) & 0xffu, color & 0xffu)
        : blend_rgb565(frame[index], color, alpha);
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
    int64_t outset = (int64_t) outline_offset + outline_width;
    int64_t left = (int64_t) x - outset, top = (int64_t) y - outset;
    int64_t right = (int64_t) x + width + outset - 1;
    int64_t bottom = (int64_t) y + height + outset - 1;
    if (right < 0 || bottom < 0 || left >= viewport_width
        || top >= viewport_height) return;
    for (int line = 0; line < outline_width; line++) {
        int64_t line_left = left + line, line_top = top + line;
        int64_t line_right = right - line, line_bottom = bottom - line;
        if (line_left > line_right || line_top > line_bottom) break;
        bool top_in = line_top >= 0 && line_top < viewport_height;
        bool bottom_in = line_bottom >= 0 && line_bottom < viewport_height;
        if (top_in || bottom_in) {
            int64_t px_begin = line_left < 0 ? 0 : line_left;
            int64_t px_end = line_right >= viewport_width
                ? (int64_t) viewport_width - 1 : line_right;
            for (int64_t px = px_begin; px <= px_end; px++) {
                int64_t pos64 = px - line_left;
                int position = pos64 > INT_MAX ? (int) (pos64 % (outline_width * 6))
                    : (int) pos64;
                if (!focus_outline_pattern(
                        outline_style, position, outline_width)) continue;
                if (top_in)
                    paint_authored_focus_pixel(
                        frame, viewport_width, viewport_height,
                        (int) px, (int) line_top, color, alpha);
                if (bottom_in)
                    paint_authored_focus_pixel(
                        frame, viewport_width, viewport_height,
                        (int) px, (int) line_bottom, color, alpha);
            }
        }
        bool left_in = line_left >= 0 && line_left < viewport_width;
        bool right_in = line_right >= 0 && line_right < viewport_width;
        if ((left_in || right_in) && line_top + 1 < line_bottom) {
            int64_t py_begin = line_top + 1 < 0 ? 0 : line_top + 1;
            int64_t py_end = line_bottom - 1 >= viewport_height
                ? (int64_t) viewport_height - 1 : line_bottom - 1;
            for (int64_t py = py_begin; py <= py_end; py++) {
                int64_t pos64 = py - line_top;
                int position = pos64 > INT_MAX ? (int) (pos64 % (outline_width * 6))
                    : (int) pos64;
                if (!focus_outline_pattern(
                        outline_style, position, outline_width)) continue;
                if (left_in)
                    paint_authored_focus_pixel(
                        frame, viewport_width, viewport_height,
                        (int) line_left, (int) py, color, alpha);
                if (right_in)
                    paint_authored_focus_pixel(
                        frame, viewport_width, viewport_height,
                        (int) line_right, (int) py, color, alpha);
            }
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
