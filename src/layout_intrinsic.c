/* Intrinsic sizing: max-content and min-content widths, their per-pass
   cache, replaced-element natural widths, and grid intrinsic track widths.
   Split out of layout_flex.c; block, float, table, grid, inline and flex
   layout all measure through it. */

#include "layout_internal.h"
#include "layout_block_internal.h"
#include "tilefinch_compiler.h"

#include <ctype.h>
#include <string.h>

static int intrinsic_text_width_impl(LayoutContext *context,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *parent, int limit,
                                     bool include_positioned_root);

/* Options measured for the width of one menu list. */
#define INTRINSIC_SELECT_NODE_LIMIT 1024u

/* A grid item's max- or min-content margin-box width. */
int intrinsic_item_width(LayoutContext *context, const FlatItem *item,
                         int limit, bool minimum)
{
    if (item->generated_pseudo == PSEUDO_NONE)
        return minimum
            ? intrinsic_min_text_width(context, item->node,
                                       &item->parent_style, limit)
            : intrinsic_text_width(context, item->node, &item->parent_style,
                                   limit);
    int width = generated_inline_pseudo_width(
        context, item->node, &item->parent_style, item->generated_pseudo,
        NULL);
    if (minimum && !item->style.has_width)
        width = layout_add_coordinate(width, layout_subtract_coordinate(
            layout_generated_flex_width(context, item, true),
            layout_generated_flex_width(context, item, false)));
    return width < 0 ? 0 : width < limit ? width : limit;
}

int grid_item_minimum_contribution(
    LayoutContext *context, const FlatItem *item, int available,
    int start, int span, const uint8_t track_types[GRID_TRACK_LIMIT])
{
    if (context == NULL || item == NULL || available <= 0) return 0;
    ComputedStyle resolved = item->style;
    resolve_padding(context->sheet, &resolved, available);
    resolve_margin(context->sheet, &resolved, available);
    if (resolved.min_width_auto) {
        bool scrollable = resolved.overflow_x_scroll
                          && !resolved.overflow_x_clip_only;
        bool spans_flexible_track = false;
        if (span > 1 && track_types != NULL) {
            for (int offset = 0; offset < span; offset++) {
                int track = start + offset;
                if (track >= 0 && track < GRID_TRACK_LIMIT
                    && track_types[track] == GRID_TRACK_FLEX) {
                    spans_flexible_track = true;
                    break;
                }
            }
        }
        /* Grid's automatic minimum is content-based only for a
           non-scrollable item that does not span multiple tracks including
           a flexible one. In every other case auto resolves to zero. */
        if (scrollable || spans_flexible_track) return 0;
        return intrinsic_item_width(context, item, available, true);
    }
    int margins = resolved.margin.left + resolved.margin.right;
    int minimum = item->generated_pseudo != PSEUDO_NONE
        ? style_minimum_width(context->sheet, &resolved, available) + margins
            + (resolved.box_sizing_border_box ? 0
               : resolved.padding.left + resolved.padding.right
                 + resolved.border.left + resolved.border.right)
        : constrain_border_box_width(
        context, item->node, &item->parent_style, &resolved,
        available, 0, NULL) + margins;
    return minimum > 0 ? minimum : 0;
}

/*
 * Collect the inline intrinsic contributions of a bounded Grid into its
 * physical tracks.  Ordinary intrinsic flow takes the widest block child,
 * which is not sufficient for inline-grid shrink wrapping, and a subgrid
 * must expose each descendant contribution to the corresponding parent
 * track instead of presenting one aggregate width for the spanning subgrid
 * item.
 *
 * The engine's fixed track and placement-row limits keep both the work and
 * scratch fixed.  Recursion follows nested subgrids only and shares
 * the layout tree's depth ceiling and cancellation hook.
 */
static void intrinsic_grid_resolve_placement(
    LayoutContext *context, lxb_dom_node_t *container,
    const ComputedStyle *container_style, ComputedStyle *item)
{
    (void) container;
    (void) stylesheet_resolve_named_grid_area(
        context->sheet, container_style, item);
    (void) stylesheet_resolve_named_grid_lines(
        context->sheet, container_style, item);
}

static bool intrinsic_grid_track_widths(
    LayoutContext *context, lxb_dom_node_t *container,
    const ComputedStyle *container_style, int column_override,
    int row_override, int limit, bool minimum_phase, size_t depth,
    int widths[GRID_TRACK_LIMIT], int *used_columns)
{
    if (context == NULL || container == NULL || container_style == NULL
        || widths == NULL || limit <= 0 || context->cancelled) return false;
    /*
     * Intrinsic feedback is an optimization of the parent sizing pass, not
     * authority to fail the page.  At the shared layout depth ceiling,
     * retain the already-collected outer requirements and let ordinary
     * block-layout fallback handle the deeper subtree.
     */
    if (depth >= LAYOUT_TREE_CALL_DEPTH_LIMIT) return true;
    int columns = column_override > 0 ? column_override
        : (int) stylesheet_grid_track_count(
            context->sheet, container_style, false);
    int rows = row_override > 0 ? row_override
        : (int) stylesheet_grid_track_count(
            context->sheet, container_style, true);
    if (columns < 1) columns = 1;
    if (columns > GRID_TRACK_LIMIT) columns = GRID_TRACK_LIMIT;
    if (rows < 1) rows = 1;
    if (rows > GRID_PLACEMENT_ROW_LIMIT) rows = GRID_PLACEMENT_ROW_LIMIT;

    FlexOrderPlan order;
    if (!flex_order_plan_build(&order, context, container, container_style)) {
        return false;
    }
    FlexItemIterator scan;
    FlatItem item;
    /*
     * Items placed on implicit columns (grid-column: 2 with no template,
     * or a negative line) widen the grid exactly as layout_block_grid does.
     * Sizing only the explicit tracks dropped those items from the grid's
     * max-content width, so a shrink-wrapped grid squeezed them: the
     * Turnstile checkbox label wrapped onto a second line. A subgrid's
     * tracks are its parent's, so an override keeps the explicit count.
     */
    int explicit_columns = columns;
    int column_origin = 0;
    bool locked_items = false;
    if (column_override <= 0) {
        int minimum_column = 0, maximum_column = explicit_columns;
        flex_iterator_init(&scan, context, container, container_style,
                           &order);
        size_t extent_visits = 0;
        while (flex_iterator_next(&scan, &item)) {
            if (++extent_visits > GRID_PLACEMENT_ROW_LIMIT * GRID_TRACK_LIMIT)
                break;
            (void) stylesheet_resolve_named_grid_area(
                context->sheet, container_style, &item.style);
            (void) stylesheet_resolve_named_grid_lines(
                context->sheet, container_style, &item.style);
            if (item.style.out_of_flow || item.style.fixed_position)
                continue;
            if (grid_item_locked_to_major_axis(&item.style,
                                               container_style)) {
                locked_items = true;
            }
            grid_axis_extent(
                computed_style_grid_column_start(&item.style),
                computed_style_grid_column_end(&item.style),
                computed_style_grid_column_span(&item.style),
                explicit_columns, &minimum_column, &maximum_column);
        }
        if (minimum_column < -(GRID_TRACK_LIMIT - 1))
            minimum_column = -(GRID_TRACK_LIMIT - 1);
        column_origin = -minimum_column;
        columns = maximum_column - minimum_column;
        if (columns > GRID_TRACK_LIMIT) columns = GRID_TRACK_LIMIT;
        if (columns < 1) columns = 1;
    }

    /* Items flowing into columns make as many as they need, as in
       layout_block_grid. */
    if (column_override <= 0
        && computed_style_grid_auto_flow_column(container_style)) {
        GridPlacementState probe;
        grid_placement_init(&probe, GRID_TRACK_LIMIT, rows, container_style);
        probe.explicit_columns = (uint8_t) explicit_columns;
        probe.explicit_rows = (uint8_t) rows;
        probe.column_origin = (uint8_t) column_origin;
        if (locked_items
            && !grid_placement_reserve(
                   &probe, context, container, container_style, &order,
                   intrinsic_grid_resolve_placement, &scan, &item)) {
            flex_order_plan_destroy(&order);
            return false;
        }
        size_t flow_visits = 0;
        flex_iterator_init(&scan, context, container, container_style, &order);
        while (flow_visits++ < GRID_PLACEMENT_ROW_LIMIT * GRID_TRACK_LIMIT
               && flex_iterator_next(&scan, &item)) {
            intrinsic_grid_resolve_placement(
                context, container, container_style, &item.style);
            if (item.style.out_of_flow || item.style.fixed_position) continue;
            GridItemPlacement area;
            (void) grid_place_item(&probe, &item.style, &area);
            int past = area.column + area.column_span;
            if (past > columns) columns = past;
        }
        if (columns > GRID_TRACK_LIMIT) columns = GRID_TRACK_LIMIT;
    }

    uint8_t types[GRID_TRACK_LIMIT] = {0};
    int gap = computed_style_resolve_gap(container_style->gap, limit);
    for (int column = 0; column < columns; column++) {
        int explicit_column = column - column_origin;
        /* Implicit tracks take grid-auto-columns, alternating with its
           second value when it names two. */
        bool implicit = column_override <= 0
            && (explicit_column < 0 || explicit_column >= explicit_columns);
        int auto_index = explicit_column < 0
            ? explicit_column : explicit_column - explicit_columns;
        uint16_t second = container_style->grid_auto_column_second;
        bool use_second = implicit && second != 0 && (auto_index & 1) != 0;
        uint8_t type = column_override > 0
            ? GRID_TRACK_AUTO
            : implicit
            ? (use_second ? grid_auto_second_type(second)
                          : (uint8_t) container_style->grid_auto_column_type)
            : stylesheet_grid_track_type(
                context->sheet, container_style, false,
                (unsigned) explicit_column);
        unsigned value = column_override > 0
            ? GRID_TRACK_AUTO_VALUE
            : implicit
            ? (use_second ? grid_auto_second_value(second)
                          : (unsigned) container_style->grid_auto_column_value)
            : stylesheet_grid_track_value(
                context->sheet, container_style, false,
                (unsigned) explicit_column);
        unsigned floor = column_override > 0 || implicit ? 0
            : stylesheet_grid_track_minimum(
                context->sheet, container_style, false,
                (unsigned) explicit_column);
        types[column] = type;
        widths[column] = (floor & GRID_TRACK_PERCENT_MINIMUM) ? 0 : (int) floor;
        /* minmax(0, <length>) can shrink to its floor. */
        if (type == GRID_TRACK_FIXED && (int) value > widths[column]
            && !(minimum_phase
                 && stylesheet_grid_track_bounded(
                     context->sheet, container_style, false,
                     (unsigned) explicit_column)
                 && !stylesheet_grid_track_automatic_minimum(
                     context->sheet, container_style, false,
                     (unsigned) explicit_column))) {
            widths[column] = (int) value;
        }
        /* Intrinsic percentage tracks are cyclic and therefore automatic.
           Their fixed component, when present, is retained in the floor by
           the parsed minmax representation above. */
        if (type == GRID_TRACK_PERCENT) types[column] = GRID_TRACK_AUTO;
    }

    GridPlacementState placement;
    grid_placement_init(&placement, columns, rows, container_style);
    placement.explicit_columns = (uint8_t) explicit_columns;
    placement.explicit_rows = (uint8_t) rows;
    placement.column_origin = (uint8_t) column_origin;
    if (locked_items
        && !grid_placement_reserve(
               &placement, context, container, container_style, &order,
               intrinsic_grid_resolve_placement, &scan, &item)) {
        flex_order_plan_destroy(&order);
        return false;
    }
    if (used_columns != NULL) *used_columns = columns;
    flex_iterator_init(&scan, context, container, container_style, &order);
    const GridPlacementState first_placement = placement;
    GridSpanOrder spans = {.current = 1};
    bool success = true;
    while ((spans.visits++ < GRID_PLACEMENT_ROW_LIMIT * GRID_TRACK_LIMIT
            && flex_iterator_next(&scan, &item))
           || grid_next_span_pass(
                  &spans, context, container, container_style, &order,
                  &first_placement, &placement, &scan, &item)) {
        if (!layout_cooperate(context, item.node)) {
            success = !context->cancelled;
            break;
        }
        (void) stylesheet_resolve_named_grid_area(
            context->sheet, container_style, &item.style);
        (void) stylesheet_resolve_named_grid_lines(
            context->sheet, container_style, &item.style);
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        GridItemPlacement placed;
        (void) grid_place_item(&placement, &item.style, &placed);
        int start = placed.column;
        int span = placed.column_span;
        if (start < 0 || start >= columns) continue;
        if (span < 1) span = 1;
        if (span > columns - start) span = columns - start;
        if (!grid_span_is_due(&spans, start, span, types)) continue;

        if (!item.anonymous_text && item.generated_pseudo == PSEUDO_NONE
            && computed_style_grid_subgrid_columns(&item.style)) {
            int local[GRID_TRACK_LIMIT] = {0};
            int local_rows = computed_style_grid_subgrid_rows(&item.style)
                ? placed.row_span : (int) stylesheet_grid_track_count(
                    context->sheet, &item.style, true);
            if (!intrinsic_grid_track_widths(
                    context, item.node, &item.style, span, local_rows,
                    limit, minimum_phase, depth + 1, local, NULL)) {
                success = false;
                break;
            }
            ComputedStyle resolved = item.style;
            resolve_padding(context->sheet, &resolved, limit);
            resolve_margin(context->sheet, &resolved, limit);
            int local_gap = computed_style_resolve_gap(
                resolved.gap, limit);
            int difference = gap - local_gap;
            int before = difference / 2;
            int after = difference - before;
            for (int offset = 0; offset < span; offset++) {
                if (types[start + offset] == GRID_TRACK_FIXED) continue;
                int adjustment = 0;
                if (offset != 0) adjustment += after;
                if (offset + 1 < span) adjustment += before;
                int required = local[offset] - adjustment;
                if (offset == 0) {
                    required += resolved.padding.left
                                + resolved.border.left
                                + resolved.margin.left;
                }
                if (offset + 1 == span) {
                    required += resolved.padding.right
                                + resolved.border.right
                                + resolved.margin.right;
                }
                if (required > widths[start + offset]) {
                    widths[start + offset] = required;
                }
            }
            continue;
        }

        int contribution = minimum_phase
            ? grid_item_minimum_contribution(
                context, &item, limit, start, span, types)
            : intrinsic_item_width(context, &item, limit, false);
        int occupied = gap * (span - 1);
        int eligible = 0;
        for (int offset = 0; offset < span; offset++) {
            occupied += widths[start + offset];
            if (spans.flexible ? types[start + offset] == GRID_TRACK_FLEX
                               : types[start + offset] != GRID_TRACK_FIXED)
                eligible++;
        }
        int extra = contribution - occupied;
        while (extra > 0 && eligible > 0) {
            int share = extra / eligible;
            if (share < 1) share = 1;
            for (int offset = 0; offset < span && extra > 0; offset++) {
                if (spans.flexible
                    ? types[start + offset] != GRID_TRACK_FLEX
                    : types[start + offset] == GRID_TRACK_FIXED) continue;
                int addition = share < extra ? share : extra;
                widths[start + offset] += addition;
                extra -= addition;
            }
        }
    }
    flex_order_plan_destroy(&order);
    return success && !context->cancelled;
}

static int intrinsic_grid_width(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int limit, bool minimum_phase)
{
    int widths[GRID_TRACK_LIMIT] = {0};
    int columns = 1;
    if (!intrinsic_grid_track_widths(
            context, node, style, 0, 0, limit, minimum_phase, 0, widths,
            &columns)) {
        return 0;
    }
    if (columns < 1) columns = 1;
    if (columns > GRID_TRACK_LIMIT) columns = GRID_TRACK_LIMIT;
    int gap = computed_style_resolve_gap(style->gap, limit);
    int64_t total = (int64_t) gap * (columns - 1);
    for (int column = 0; column < columns; column++) {
        total += widths[column];
    }
    total += style->padding.left + style->padding.right
             + style->border.left + style->border.right
             + style->margin.left + style->margin.right;
    if (total < 0) return 0;
    return total < limit ? (int) total : limit;
}

bool intrinsic_grid_subgrid_column_requirements(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int columns, int rows, int limit,
    int minimums[GRID_TRACK_LIMIT], int maximums[GRID_TRACK_LIMIT])
{
    if (minimums == NULL || maximums == NULL || columns < 1
        || columns > GRID_TRACK_LIMIT) return false;
    memset(minimums, 0, sizeof(int) * GRID_TRACK_LIMIT);
    memset(maximums, 0, sizeof(int) * GRID_TRACK_LIMIT);
    return intrinsic_grid_track_widths(
               context, node, style, columns, rows, limit, true, 0,
               minimums, NULL)
           && intrinsic_grid_track_widths(
               context, node, style, columns, rows, limit, false, 0,
               maximums, NULL);
}

enum {
    INTRINSIC_CACHE_MAXIMUM = 1,
    INTRINSIC_CACHE_MINIMUM = 2,
    INTRINSIC_CACHE_POSITIONED_MAXIMUM = 3
};

static void intrinsic_l1_put(LayoutContext *context, size_t hash,
                             const LayoutIntrinsicCacheEntry *src)
{
    size_t home = hash & (LAYOUT_INTRINSIC_CACHE_CAPACITY - 1u);
    size_t replacement = home;
    uint64_t oldest = UINT64_MAX;
    for (size_t probe = 0; probe < LAYOUT_INTRINSIC_CACHE_PROBE_LIMIT;
         probe++) {
        size_t slot = (home + probe)
                      & (LAYOUT_INTRINSIC_CACHE_CAPACITY - 1u);
        LayoutIntrinsicCacheEntry *entry =
            &context->intrinsic_cache[slot];
        if (entry->node == NULL
            || (entry->node == src->node && entry->limit == src->limit
                && entry->kind == src->kind
                && entry->ignore_own_width == src->ignore_own_width)) {
            replacement = slot;
            break;
        }
        if (entry->stamp < oldest) {
            oldest = entry->stamp;
            replacement = slot;
        }
    }
    context->intrinsic_cache[replacement] = *src;
    context->intrinsic_cache[replacement].stamp =
        ++context->intrinsic_cache_clock;
}

static bool intrinsic_cache_get(LayoutContext *context,
                                lxb_dom_node_t *node, int limit,
                                unsigned kind, bool ignore_own_width,
                                int *width)
{
    if (node == context->intrinsic_constraint_node) return false;
    size_t hash = layout_intrinsic_cache_hash(
        node, limit, kind, ignore_own_width);
    size_t home = hash & (LAYOUT_INTRINSIC_CACHE_CAPACITY - 1u);
    for (size_t probe = 0; probe < LAYOUT_INTRINSIC_CACHE_PROBE_LIMIT;
         probe++) {
        LayoutIntrinsicCacheEntry *entry = &context->intrinsic_cache[
            (home + probe) & (LAYOUT_INTRINSIC_CACHE_CAPACITY - 1u)];
        if (entry->node == NULL) break;
        if (entry->node == node && entry->limit == limit
            && entry->kind == kind
            && entry->ignore_own_width == ignore_own_width) {
            entry->stamp = ++context->intrinsic_cache_clock;
            context->intrinsic_cache_hits++;
            context->counter_reads += entry->reads_counters;
            *width = entry->width;
            return true;
        }
    }
    /* A container-query pass cannot vouch for sizes measured under an
       earlier pass's container geometry. */
    if (context->reuse != NULL && !context->container_live) {
        LayoutReuseCache *reuse = context->reuse;
        if (reuse->intrinsic != NULL) {
            size_t l2_home = hash & reuse->intrinsic_mask;
            for (size_t probe = 0; probe < LAYOUT_REUSE_INTRINSIC_PROBE_LIMIT;
                 probe++) {
                LayoutIntrinsicCacheEntry *entry = &reuse->intrinsic[
                    (l2_home + probe) & reuse->intrinsic_mask];
                if (entry->node == NULL) continue;
                if (entry->node == node && entry->limit == limit
                    && entry->kind == kind
                    && entry->ignore_own_width == ignore_own_width) {
                    entry->stamp = ++reuse->intrinsic_clock;
                    reuse->stats.intrinsic_hits++;
                    context->counter_reads += entry->reads_counters;
                    intrinsic_l1_put(context, hash, entry);
                    *width = entry->width;
                    return true;
                }
            }
        }
        reuse->stats.intrinsic_misses++;
    }
    context->intrinsic_cache_misses++;
    return false;
}

static void intrinsic_cache_put(LayoutContext *context,
                                lxb_dom_node_t *node, int limit,
                                unsigned kind, bool ignore_own_width,
                                int width, bool reads_counters)
{
    if (node == context->intrinsic_constraint_node) return;
    size_t hash = layout_intrinsic_cache_hash(
        node, limit, kind, ignore_own_width);
    LayoutIntrinsicCacheEntry fresh = {
        .node = node,
        .limit = limit,
        .width = width,
        .kind = (uint8_t) kind,
        .ignore_own_width = ignore_own_width,
        .reads_counters = reads_counters,
        .stamp = 0
    };
    intrinsic_l1_put(context, hash, &fresh);
    if (context->reuse != NULL && !context->container_live) {
        LayoutReuseCache *reuse = context->reuse;
        if (!layout_reuse_intrinsic_ensure(reuse)) return;
        size_t l2_home = hash & reuse->intrinsic_mask;
        size_t replacement = l2_home;
        size_t first_empty = SIZE_MAX;
        uint64_t oldest = UINT64_MAX;
        bool matched = false;
        for (size_t probe = 0; probe < LAYOUT_REUSE_INTRINSIC_PROBE_LIMIT;
             probe++) {
            size_t slot = (l2_home + probe) & reuse->intrinsic_mask;
            LayoutIntrinsicCacheEntry *entry = &reuse->intrinsic[slot];
            if (entry->node == NULL) {
                if (first_empty == SIZE_MAX) first_empty = slot;
                continue;
            }
            if (entry->node == node && entry->limit == limit
                && entry->kind == kind
                && entry->ignore_own_width == ignore_own_width) {
                replacement = slot;
                matched = true;
                break;
            }
            if (entry->stamp < oldest) {
                oldest = entry->stamp;
                replacement = slot;
            }
        }
        if (!matched && first_empty != SIZE_MAX) replacement = first_empty;
        LayoutIntrinsicCacheEntry *old = &reuse->intrinsic[replacement];
        if (!matched && old->node != NULL
            && old->stamp > reuse->intrinsic_build_clock) {
            reuse->intrinsic_shortfall++;
            if (reuse->intrinsic_mask + 1u
                >= LAYOUT_REUSE_INTRINSIC_CAPACITY_LIMIT) {
                return;
            }
        }
        if (old->node == NULL) reuse->intrinsic_count++;
        fresh.stamp = ++reuse->intrinsic_clock;
        *old = fresh;
    }
}

/* The content height a percentage height of a child of `parent` resolves
   against while widths are being measured: the nearest definite height
   above, through ancestors whose own heights are percentages of it and
   inline ones a block sits in. 0: the height is not definite. */
TILEFINCH_OUT_OF_LINE
static int intrinsic_percent_height_basis(LayoutContext *context,
                                          lxb_dom_node_t *node,
                                          const ComputedStyle *parent)
{
    enum { CHAIN_LIMIT = 8 };
    struct { int32_t height; int edges; } percent[CHAIN_LIMIT];
    size_t count = 0;
    ComputedStyle style = *parent;
    lxb_dom_node_t *at = document_flat_parent(node);
    for (size_t level = 0; at != NULL && level < 2u * CHAIN_LIMIT; level++) {
        if (style.display != DISPLAY_INLINE
            && style.display != DISPLAY_CONTENTS) {
            if (!style.has_height) return 0;
            int edges = style.box_sizing_border_box
                ? style.padding.top + style.padding.bottom
                    + style.border.top + style.border.bottom : 0;
            if (!style.height_percent) {
                int height = style_pixel_height(context->sheet, &style, 0)
                             - edges;
                while (count != 0 && height > 0) {
                    count--;
                    height = resolve_declared_length(
                        context->sheet, percent[count].height, true, height)
                        - percent[count].edges;
                }
                return height > 0 ? height : 0;
            }
            if (count == CHAIN_LIMIT) return 0;
            percent[count].height = style.height;
            percent[count++].edges = edges;
        }
        at = document_flat_parent(at);
        if (at == NULL || !layout_ancestor_style(context, at, &style))
            return 0;
    }
    return 0;
}

/* `available`: the width a ratio-only picture fills, or 0 while a width is
   measured from content, when such a picture has none and -1 is returned. */
static int intrinsic_replaced_width_within(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, const ComputedStyle *style, int available)
{
    if (context == NULL || node == NULL || style == NULL) return 0;
    LayoutReplacedInfo replaced;
    layout_replaced_info(context, node, style, &replaced);
    int natural_width = replaced.natural_width;
    int natural_height = replaced.natural_height;
    if (natural_width <= 0) {
        size_t length = 0;
        const char *attribute = document_attribute(node, "width", &length);
        if (attribute != NULL && length != 0 && length < 32) {
            char value[32];
            memcpy(value, attribute, length);
            value[length] = '\0';
            natural_width = atoi(value);
        }
    }
    /* A height-only replaced flex/grid item contributes its aspect-ratio
       width. Returning the decoded source width over-allocates the flex item
       even though the later paint path correctly scales the image. */
    bool fallback_dimensions = replaced.fallback_dimensions;
    int height_basis = natural_width;
    bool definite_height = !style->height_percent;
    if (style->height_percent && style->has_height && !style->has_width
        && parent != NULL && natural_width > 0) {
        height_basis = intrinsic_percent_height_basis(context, node, parent);
        definite_height = height_basis > 0;
    }
    if (!fallback_dimensions && !style->has_width && style->has_height
        && definite_height
        && natural_width > 0 && natural_height > 0) {
        int height = style->height_percent
            ? resolve_declared_length(context->sheet,style->height,true,height_basis)
            : style_pixel_height(context->sheet,style,natural_width);
        if (style->box_sizing_border_box && height > 0) {
            height -= style->padding.top + style->padding.bottom
                      + style->border.top + style->border.bottom;
        }
        if (height > 0) {
            natural_width = style->aspect_width > 0
                            && style->aspect_height > 0
                ? layout_scale_dimension(
                    style->aspect_width, height, style->aspect_height)
                : layout_scale_dimension(
                    natural_width, height, natural_height);
            natural_height = height;
        }
    } else if (replaced.ratio_only && !style->has_width) {
        if (available <= 0) return -1;
        natural_height = layout_scale_dimension(
            natural_height, available, natural_width);
        natural_width = available;
    }
    /* Transfer a definite cross-axis min/max through the intrinsic ratio
       before flex/grid distributes inline size. Clamping only in the child
       layout leaves a too-large flex basis, which is then forced back onto
       the correctly height-constrained replaced element. Percentages remain
       unresolved here: this intrinsic query has no definite cross size. */
    if (!fallback_dimensions && !style->has_width
        && natural_width > 0 && natural_height > 0) {
        if (!style->has_height && style->aspect_width > 0 && style->aspect_height > 0)
            natural_height = layout_scale_dimension(
                style->aspect_height, natural_width, style->aspect_width);
        int height = natural_height, bound = 0;
        int edges = style->box_sizing_border_box
            ? style->padding.top + style->padding.bottom
                + style->border.top + style->border.bottom : 0;
        if (!style->max_height_percent
            && style->max_height != STYLE_LENGTH_NONE
            && style->max_height != STYLE_LENGTH_MIN_CONTENT
            && resolve_computed_length(context->sheet, style->max_height,
                                       false, 0, &bound)) {
            bound = bound > edges ? bound - edges : 0;
            if (height > bound) height = bound;
        }
        if (!style->min_height_percent
            && resolve_computed_length(context->sheet, style->min_height,
                                       false, 0, &bound)) {
            bound = bound > edges ? bound - edges : 0;
            if (height < bound) height = bound;
        }
        if (height != natural_height)
            natural_width = layout_scale_dimension(
                natural_width, height, natural_height);
    }
    return natural_width;
}

int intrinsic_replaced_width(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *parent,
                             const ComputedStyle *style)
{
    return intrinsic_replaced_width_within(context, node, parent, style, 0);
}

int layout_ratio_only_item_width(LayoutContext *context, lxb_dom_node_t *node,
                                 const ComputedStyle *parent,
                                 const ComputedStyle *style, int available)
{
    if (style->has_width || style->width_max_content
        || !(style->generated_image || layout_replaced_element_tag(node)))
        return 0;
    LayoutReplacedInfo replaced;
    layout_replaced_info(context, node, style, &replaced);
    if (!replaced.ratio_only) return 0;
    int edges = style->padding.left + style->padding.right
                + style->border.left + style->border.right
                + style->margin.left + style->margin.right;
    if (available <= edges) return 0;
    return edges + intrinsic_replaced_width_within(
        context, node, parent, style, available - edges);
}

__attribute__((noinline))
static int own_margin_extra(LayoutContext *context, lxb_dom_node_t *node,
                            const ComputedStyle *parent,
                            const ComputedStyle *used)
{
    ComputedStyle counted = layout_style_for_node(context, node, parent);
    if (!counted.margin_left_percent && !counted.margin_right_percent)
        return 0;
    resolve_margin(context->sheet, &counted, 0);
    return used->margin.left + used->margin.right
        - counted.margin.left - counted.margin.right;
}

int layout_own_margin_extra(LayoutContext *context, lxb_dom_node_t *node,
                            const ComputedStyle *parent,
                            const ComputedStyle *used)
{
    return !context->sheet->percent_margins || node == NULL
            || node->type != LXB_DOM_NODE_TYPE_ELEMENT ? 0
        : own_margin_extra(context, node, parent, used);
}

int intrinsic_text_width(LayoutContext *context, lxb_dom_node_t *node,
                                const ComputedStyle *parent, int limit)
{
    LAYOUT_FLOW_SCOPE(context, LAYOUT_FLOW_INTRINSIC);
    int cached = 0;
    if (context != NULL && node != NULL && limit > 0
        && intrinsic_cache_get(
               context, node, limit, INTRINSIC_CACHE_MAXIMUM, false,
               &cached)) return cached;
    if (!layout_tree_enter(context, node, "intrinsic-max")) {
        /* A conservative full-width contribution prevents deep content from
           collapsing into an unusably narrow flex/grid item. */
        return context != NULL && !context->cancelled && limit > 0 ? limit : 0;
    }
    uint32_t counter_reads = context->counter_reads;
    int width = intrinsic_text_width_impl(
        context, node, parent, limit, false);
    layout_tree_leave(context);
    if (!context->cancelled && node != NULL && limit > 0) {
        intrinsic_cache_put(
            context, node, limit, INTRINSIC_CACHE_MAXIMUM, false, width,
            context->counter_reads != counter_reads);
    }
    return width;
}

int intrinsic_min_text_width_ignoring_own_width(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, int limit)
{
    return intrinsic_min_text_width_internal(
        context, node, parent, limit, true);
}

__attribute__((noinline))
static int constrain_intrinsic_outer_width(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, const ComputedStyle *style,
    int limit, int outer_width)
{
    int margins = style->margin.left + style->margin.right;
    int border_box = outer_width - margins;
    if (border_box < 0) border_box = 0;
    ComputedStyle cyclic;
    if (style->min_width_percent && !style->min_width_auto) {
        /* A percentage of a width that depends on this one is zero (CSS
           Sizing 5.2.1). `limit` is no basis: it may be unbounded. */
        cyclic = *style;
        cyclic.min_width = style_minimum_width(context->sheet, style, 0);
        cyclic.min_width_percent = false;
        style = &cyclic;
    }
    border_box = constrain_border_box_width(
        context, node, parent, style, limit, border_box, NULL);
    int constrained = border_box + margins;
    if (constrained < 0) constrained = 0;
    return constrained < limit ? constrained : limit;
}

int intrinsic_positioned_width(LayoutContext *context,
                               lxb_dom_node_t *node,
                               const ComputedStyle *parent, int limit)
{
    int cached = 0;
    if (context != NULL && node != NULL && limit > 0
        && intrinsic_cache_get(
               context, node, limit, INTRINSIC_CACHE_POSITIONED_MAXIMUM,
               false, &cached)) return cached;
    if (!layout_tree_enter(context, node, "intrinsic-positioned-max")) {
        return context != NULL && !context->cancelled && limit > 0 ? limit : 0;
    }
    uint32_t counter_reads = context->counter_reads;
    int width = intrinsic_text_width_impl(
        context, node, parent, limit, true);
    layout_tree_leave(context);
    if (!context->cancelled && node != NULL && limit > 0) {
        intrinsic_cache_put(
            context, node, limit, INTRINSIC_CACHE_POSITIONED_MAXIMUM,
            false, width, context->counter_reads != counter_reads);
    }
    return width;
}

/* What a flex item adds to its row's own width: an item that cannot shrink
   adds at least its basis, one that cannot grow at most that (CSS Flexbox
   9.9.1). */
static TILEFINCH_OUT_OF_LINE int intrinsic_flex_item_width(
    LayoutContext *context, const FlatItem *item, int limit, int width)
{
    const ComputedStyle *style = &item->style;
    if (style->flex_basis < 0 || style->flex_basis >= STYLE_LENGTH_FIT_CONTENT
        || (style->flex_grow != 0 && style->flex_shrink != 0)) return width;
    int basis = resolve_declared_length(
        context->sheet, style->flex_basis, false, 0);
    ComputedStyle used = *style;
    resolve_padding(context->sheet, &used, 0);
    resolve_margin(context->sheet, &used, 0);
    basis = layout_add_coordinate(basis,
                                  used.margin.left + used.margin.right);
    if (!style->box_sizing_border_box)
        basis = layout_add_coordinate(basis,
            used.padding.left + used.padding.right
                + style->border.left + style->border.right);
    int adjusted = width;
    if (style->flex_grow == 0 && adjusted > basis) adjusted = basis;
    if (style->flex_shrink == 0 && adjusted < basis) adjusted = basis;
    if (adjusted == width) return width;
    int minimum = flex_child_row_minimum(context, item, limit, false);
    if (adjusted < minimum) adjusted = minimum;
    return constrain_intrinsic_outer_width(
        context, item->node, &item->parent_style, &used, limit, adjusted);
}

static bool intrinsic_text_has_visible_character(
    const char *text, size_t length)
{
    for (size_t at = 0; text != NULL && at < length;) {
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0) break;
        if (!font_codepoint_default_ignorable(codepoint)
            && !(codepoint < 0x80u
                 && isspace((unsigned char) codepoint))) {
            return true;
        }
        at += used;
    }
    return false;
}

static bool intrinsic_has_generated_inline_text(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, PseudoElement first, PseudoElement last)
{
    if (!style_node_pseudo_rules_may_affect_discovery(context->sheet, node))
        return false;
    for (PseudoElement p = first; p <= last; p++) {
        ComputedStyle generated = layout_style_for_pseudo(context, node, p, style);
        if (generated.generated_content && !generated.hidden
            && !generated.out_of_flow && !generated.fixed_position
            && generated.display == DISPLAY_INLINE
            && intrinsic_text_has_visible_character(
                generated.generated_text, generated.generated_text_length))
            return true;
    }
    return false;
}

/* The width a block needs with the floats before it on its line. One that
   starts a formatting context sits between them, its margins overlapping
   them; any other runs underneath. */
static TILEFINCH_OUT_OF_LINE int intrinsic_block_beside_floats(
    const LayoutContext *context, const ComputedStyle *child, int width,
    int left, int right)
{
    int floats = layout_add_coordinate(left, right);
    if (!block_establishes_formatting_context(child))
        return width > floats ? width : floats;
    ComputedStyle used = *child;
    resolve_margin(context->sheet, &used, 0);
    int start = used.margin.left > 0 ? used.margin.left : 0;
    int end = used.margin.right > 0 ? used.margin.right : 0;
    if (left > start) width = layout_add_coordinate(width, left - start);
    if (right > end) width = layout_add_coordinate(width, right - end);
    return width;
}

typedef enum {
    INTRINSIC_GENERATED_PLAIN,
    /* A box of its own on the line: the space beside it in the source is
       kept as it is beside a picture. */
    INTRINSIC_GENERATED_ATOMIC,
    /* Text that does not itself begin with a space. */
    INTRINSIC_GENERATED_TEXT,
    INTRINSIC_GENERATED_FLOAT_LEFT,
    INTRINSIC_GENERATED_FLOAT_RIGHT
} IntrinsicGenerated;

static IntrinsicGenerated intrinsic_generated_kind(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, PseudoElement pseudo)
{
    ComputedStyle generated =
        layout_style_for_pseudo(context, node, pseudo, style);
    if (!generated.generated_content || generated.hidden
        || generated.out_of_flow || generated.fixed_position)
        return INTRINSIC_GENERATED_PLAIN;
    if (generated.float_mode != FLOAT_NONE)
        return generated.float_mode == FLOAT_LEFT
            ? INTRINSIC_GENERATED_FLOAT_LEFT : INTRINSIC_GENERATED_FLOAT_RIGHT;
    if (generated.display == DISPLAY_INLINE_BLOCK
        || generated.display == DISPLAY_INLINE_FLEX
        || generated.display == DISPLAY_INLINE_GRID
        || (generated.display == DISPLAY_INLINE && generated.generated_image))
        return INTRINSIC_GENERATED_ATOMIC;
    return generated.display == DISPLAY_INLINE
        && intrinsic_text_has_visible_character(
               generated.generated_text, generated.generated_text_length)
        && !isspace((unsigned char) generated.generated_text[0])
        ? INTRINSIC_GENERATED_TEXT : INTRINSIC_GENERATED_PLAIN;
}

/* The width of the space between two runs of one line. */
static int intrinsic_space_width(const LayoutContext *context,
                                 const ComputedStyle *style)
{
    const FontFace *face = font_context_face_at_weight(
        context->fonts, context->web_fonts, style->font_family,
        style->font_italic, style_uses_bold_face(style),
        computed_style_font_weight(style));
    int fixed = font_text_width_for_family_at_size_fixed(
        face,
        font_context_metric_family(
            context->web_fonts, style->font_family, face),
        " ", 1, computed_style_font_size_fixed(style),
        style_uses_synthetic_weight(
            context->fonts, context->web_fonts, style, face),
        style_uses_bold_face(style));
    return fixed < 0 ? 6 * style->font_scale : layout_fixed_ceil(fixed);
}

static bool intrinsic_wraps_single_atomic(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent)
{
    bool found = false;
    for (lxb_dom_node_t *child = document_flat_first_child(node);
         child != NULL; child = document_flat_next_sibling(child)) {
        if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = layout_text_data(child, &length);
            if (intrinsic_text_has_visible_character(text, length)) {
                return false;
            }
            continue;
        }
        /* Comments (template part markers) are not boxes. */
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (found) return false;
        ComputedStyle style = layout_style_for_node(context, child, parent);
        found = style.display == DISPLAY_INLINE_BLOCK
                || style.display == DISPLAY_INLINE_FLEX
                || style.display == DISPLAY_INLINE_GRID
                || document_node_is_tag(child, LXB_TAG_IMG)
                || document_node_is_tag(child, LXB_TAG_SVG)
                || document_node_is_tag(child, LXB_TAG_VIDEO)
                || document_node_is_tag(child, LXB_TAG_AUDIO);
        if (!found) return false;
    }
    return found;
}

/* What an inline element's content puts at its two ends: a blank there
   collapses with its neighbors' blanks into one space. */
typedef struct {
    bool visible, leading_space, trailing_space, started;
} IntrinsicInlineEdges;

static void intrinsic_inline_edges(lxb_dom_node_t *node, unsigned depth,
                                   unsigned *budget,
                                   IntrinsicInlineEdges *edges)
{
    for (lxb_dom_node_t *child = document_flat_first_child(node);
         child != NULL && *budget != 0;
         child = document_flat_next_sibling(child)) {
        --*budget;
        if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = layout_text_data(child, &length);
            if (text == NULL || length == 0) continue;
            if (!edges->started)
                edges->leading_space = isspace((unsigned char) text[0]);
            edges->started = true;
            edges->trailing_space = isspace((unsigned char) text[length - 1]);
            edges->visible = edges->visible
                || intrinsic_text_has_visible_character(text, length);
        } else if (child->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            if (document_node_is_tag(child, LXB_TAG_IMG)
                || document_node_is_tag(child, LXB_TAG_SVG)
                || document_node_is_tag(child, LXB_TAG_VIDEO)
                || document_node_is_tag(child, LXB_TAG_AUDIO)) {
                edges->started = true;
                edges->trailing_space = false;
            } else if (depth != 0) {
                intrinsic_inline_edges(child, depth - 1u, budget, edges);
            }
        }
    }
}

/* The max-content width of one run of text in `parent`'s font, measured
   exactly like flow_text lays it out. In paired mode a text node
   (`cache_node`) also records its min-content width. */
static int intrinsic_string_max_width(LayoutContext *context,
                                      lxb_dom_node_t *cache_node,
                                      const char *text, size_t length,
                                      const ComputedStyle *parent, int limit)
{
    const FontFace *face = font_context_face_at_weight(
        context->fonts, context->web_fonts, parent->font_family,
        parent->font_italic, style_uses_bold_face(parent), computed_style_font_weight(parent));
    bool metric_bold = style_uses_bold_face(parent);
    FontFamily metric_family = font_context_metric_family(
        context->web_fonts, parent->font_family, face);
    bool synthetic_bold = style_uses_synthetic_weight(
        context->fonts, context->web_fonts, parent, face);
    /* Accumulate in 26.6 fixed point exactly like flow_text and take
       the ceiling once at the end: max-content must never be narrower
       than the single line the inline flow will actually produce, or
       shrink-to-fit boxes wrap internally where reference browsers
       keep one line. */
    int width_fixed = 0;
    bool has_word = false;
    int minimum_width = 0;
    bool pair_intrinsics = context->intrinsic_pair_mode
                           && cache_node != NULL;
    bool break_for_minimum = pair_intrinsics
        && (computed_style_word_break(parent) == WORD_BREAK_ALL
            || computed_style_overflow_wrap(parent)
                   == OVERFLOW_WRAP_ANYWHERE);
    int limit_fixed = limit > INT_MAX / 64 ? INT_MAX
                      : layout_fixed_from_integer(limit);
    LayoutBidiIntrinsicShaping shaping;
    layout_bidi_intrinsic_shaping_begin(&shaping, context, text, length);
    for (size_t at = 0; at < length;) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        size_t end = at;
        while (end < length && !isspace((unsigned char) text[end])) end++;
        if (end == at) break;
        int word_fixed = 0;
        if (!layout_bidi_intrinsic_shaped_width(
                &shaping, at, end, face, metric_family,
                computed_style_font_size_fixed(parent), synthetic_bold,
                metric_bold, parent->letter_spacing_fixed,
                parent->text_transform,
                !computed_style_kerning_none(parent), &word_fixed))
            word_fixed = layout_text_measure(
                context->reuse, face, metric_family, text + at, end - at,
                computed_style_font_size_fixed(parent),
                synthetic_bold, metric_bold, parent->font_scale,
                parent->letter_spacing_fixed, parent->text_transform,
                !computed_style_kerning_none(parent));
        if (pair_intrinsics) {
            int minimum_word = 0;
            for (size_t segment_at = at; segment_at < end;) {
                bool discard = false;
                size_t segment_length = utf8_line_segment_length(
                    text + segment_at, end - segment_at,
                    computed_style_word_break(parent)
                        == WORD_BREAK_KEEP_ALL,
                    computed_style_hyphens_none(parent),
                    &discard);
                if (segment_length == 0) break;
                int segment_width = discard ? 0 : measured_flow_text_width(
                    face, metric_family, text + segment_at,
                    segment_length,
                    computed_style_font_size_fixed(parent),
                    synthetic_bold, metric_bold, parent->font_scale,
                    parent->letter_spacing_fixed,
                    parent->text_transform == TEXT_TRANSFORM_CAPITALIZE
                        && segment_at != at ? TEXT_TRANSFORM_NONE
                        : parent->text_transform,
                    !computed_style_kerning_none(parent));
                int shaped_fixed = 0;
                if (!discard && layout_bidi_intrinsic_shaped_width(
                        &shaping, segment_at, segment_at + segment_length,
                        face, metric_family,
                        computed_style_font_size_fixed(parent),
                        synthetic_bold, metric_bold,
                        parent->letter_spacing_fixed,
                        parent->text_transform,
                        !computed_style_kerning_none(parent),
                        &shaped_fixed))
                    segment_width = layout_fixed_ceil(shaped_fixed);
                if (break_for_minimum && !discard) {
                    segment_width = 0;
                    size_t segment_end = segment_at + segment_length;
                    for (size_t character_at = segment_at;
                         character_at < segment_end;) {
                        size_t character_length = utf8_character_length(
                            text + character_at,
                            segment_end - character_at);
                        if (character_length == 0) break;
                        int character_width = measured_flow_text_width(
                            face, metric_family, text + character_at,
                            character_length,
                            computed_style_font_size_fixed(parent),
                            synthetic_bold, metric_bold,
                            parent->font_scale, 0,
                            parent->text_transform == TEXT_TRANSFORM_CAPITALIZE
                                && character_at != at ? TEXT_TRANSFORM_NONE
                                : parent->text_transform,
                            !computed_style_kerning_none(parent));
                        if (character_width > segment_width) {
                            segment_width = character_width;
                        }
                        character_at += character_length;
                    }
                }
                if (segment_width > minimum_word) {
                    minimum_word = segment_width;
                }
                segment_at += segment_length;
            }
            if (minimum_word > minimum_width) {
                minimum_width = minimum_word;
            }
        }
        int space_fixed = font_text_width_for_family_at_size_fixed(
            face, metric_family, " ", 1,
            computed_style_font_size_fixed(parent), synthetic_bold,
            metric_bold);
        if (space_fixed < 0) {
            space_fixed = 6 * parent->font_scale * 64;
        }
        space_fixed = layout_fixed_add(
            space_fixed,
            layout_fixed_from_integer(parent->word_spacing));
        if (space_fixed < 0) space_fixed = 0;
        width_fixed = layout_fixed_add(
            width_fixed,
            layout_fixed_add(
                has_word
                    ? layout_fixed_add(
                          space_fixed,
                          parent->letter_spacing_fixed * 2)
                    : 0,
                word_fixed));
        has_word = true;
        if (width_fixed >= limit_fixed) {
            layout_bidi_intrinsic_shaping_end(&shaping);
            return limit;
        }
        at = end;
    }
    layout_bidi_intrinsic_shaping_end(&shaping);
    int maximum_width = layout_fixed_ceil(width_fixed);
    if (pair_intrinsics) {
        if (parent->white_space_mode == WHITE_SPACE_NOWRAP
            || parent->white_space_mode == WHITE_SPACE_PRE) {
            minimum_width = maximum_width;
        }
        if (minimum_width > limit) minimum_width = limit;
        /* A text node's own data: no generated counter. */
        intrinsic_cache_put(
            context, cache_node, limit, INTRINSIC_CACHE_MINIMUM,
            false, minimum_width, false);
        context->intrinsic_paired_text_measurements++;
    }
    return maximum_width;
}

/* A menu list is as wide as its widest option, chosen or not (HTML 15.5.16),
   so that choosing another does not resize it. */
static __attribute__((noinline)) int intrinsic_select_width(
    LayoutContext *context, lxb_dom_node_t *select,
    const ComputedStyle *style, int limit)
{
    int widest = 0;
    unsigned visited = 0;
    for (lxb_dom_node_t *at = select->first_child;
         at != NULL && visited++ < INTRINSIC_SELECT_NODE_LIMIT;) {
        if (document_node_is_tag(at, LXB_TAG_OPTION)) {
            size_t length = 0;
            const char *text = document_attribute(at, "label", &length);
            if (text == NULL || length == 0)
                text = at->first_child == NULL
                    || at->first_child->type != LXB_DOM_NODE_TYPE_TEXT ? NULL
                    : layout_text_data(at->first_child, &length);
            int width = text == NULL ? 0 : intrinsic_string_max_width(
                context, NULL, text, length, style, limit);
            if (width > widest) widest = width;
        } else if (document_node_is_tag(at, LXB_TAG_OPTGROUP)
                   && at->first_child != NULL) {
            at = at->first_child;
            continue;
        }
        while (at != select && at->next == NULL) at = at->parent;
        at = at == select ? NULL : at->next;
    }
    return widest;
}

/* An <img> that lays out as its alt text (layout_inline.c: no image, no
   definite box, no reserved ratio box, not a zero-width spacer) contributes
   that text's widths, so a shrink-to-fit or flex ancestor sizes around the
   text the line will hold. Without this the ancestor collapsed to zero and
   sibling alt texts overprinted (gitlab's project badges). */
static const char *intrinsic_image_alt_text(lxb_dom_node_t *node,
                                            const ComputedStyle *style,
                                            size_t *length)
{
    *length = 0;
    if (style->generated_image || !document_node_is_tag(node, LXB_TAG_IMG)
        || (style->has_width && style->has_height)) return NULL;
    int ratio_width = 0, ratio_height = 0;
    if (layout_unloaded_image_ratio(node, style, &ratio_width, &ratio_height))
        return NULL;
    size_t width_length = 0;
    const char *width = document_attribute(node, "width", &width_length);
    if (width != NULL && width_length != 0 && width_length < 32) {
        char value[32];
        memcpy(value, width, width_length);
        value[width_length] = '\0';
        if (atoi(value) == 0) return NULL;
    }
    const char *alt = document_attribute(node, "alt", length);
    return alt != NULL && *length != 0 ? alt : NULL;
}

bool layout_indent_negative(const LayoutContext *context,
                            const ComputedStyle *style)
{
    int indent = 0;
    return style->text_indent != 0
        && style_length_resolve(context->sheet, style->text_indent, 0, &indent)
        && indent < 0;
}

/* Whether an element's content starts a line of its own, as an inline
   item of a flex or grid container does. */
static bool intrinsic_starts_line(const ComputedStyle *style,
                                  const ComputedStyle *parent)
{
    if (style->display == DISPLAY_CONTENTS) return false;
    return style->display != DISPLAY_INLINE
        || style->float_mode != FLOAT_NONE
        || (parent != NULL && (parent->display == DISPLAY_FLEX
                || parent->display == DISPLAY_INLINE_FLEX
                || parent->display == DISPLAY_GRID
                || parent->display == DISPLAY_INLINE_GRID));
}

/* The width of a finished line whose start a negative text-indent pulled
   back. Only the first line that has content is pulled. */
static int intrinsic_pull_line(int width, int *pull)
{
    if (width <= 0) return width;
    width = width > *pull ? width - *pull : 0;
    *pull = 0;
    return width;
}

/* Content that already fills `limit` ends its box's measurement early, but
   the box's own maximum still caps what it contributes. */
#define INTRINSIC_FULL_WIDTH() constrain_intrinsic_outer_width( \
    context, node, parent, &style, limit, limit)

static int intrinsic_text_width_impl(LayoutContext *context,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *parent, int limit,
                                     bool include_positioned_root)
{
    context->intrinsic_width_visits++;
    if (node == NULL || limit <= 0) return 0;
    if (!layout_cooperate(context, node)) return 0;
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        if (text == NULL) return 0;
        return intrinsic_string_max_width(
            context, node, text, length, parent, limit);
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return 0;
    if (layout_node_is_hidden_input(node)) return 0;
    ComputedStyle style = layout_style_for_node(context, node, parent);
    /*
     * Percentage padding is cyclic while computing an intrinsic inline
     * contribution and therefore contributes zero; fixed and calc() length
     * components survive when resolved against a zero percentage basis.
     */
    resolve_padding(context->sheet, &style, 0);
    resolve_margin(context->sheet, &style, 0);
    if (style.display == DISPLAY_NONE
        || style.display == DISPLAY_TABLE_COLUMN
        || style.hidden
        || ((style.out_of_flow || style.fixed_position)
            && !include_positioned_root)) {
        return 0;
    }
    /* A definite inline size is also the max-content contribution of a
       block-level descendant.  Restricting this to atomic inlines made
       width:max-content containers collapse around empty fixed-width flex
       children. */
    if (node != context->intrinsic_constraint_node
        && style.has_width && !style.width_max_content
        && !style.width_percent) {
        int width = resolve_declared_length(
            context->sheet, style.width, style.width_percent, limit);
        int edges = style.padding.left + style.padding.right
                    + style.border.left + style.border.right;
        if (!style.box_sizing_border_box) width += edges;
        width += style.margin.left + style.margin.right;
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    if (style.generated_image || layout_replaced_element_tag(node)) {
        int replaced_width = intrinsic_replaced_width(
            context, node, parent, &style);
        if (replaced_width != 0) {
            if (replaced_width < 0) replaced_width = 0;
            int width = replaced_width + style.padding.left
                        + style.padding.right
                        + style.border.left + style.border.right
                        + style.margin.left + style.margin.right;
            return constrain_intrinsic_outer_width(
                context, node, parent, &style, limit, width);
        }
    }
    size_t alt_length = 0;
    const char *alt = intrinsic_image_alt_text(node, &style, &alt_length);
    if (alt != NULL) {
        /* The alt text flows on the parent's line, outside the image's
           own box edges (layout_inline.c). */
        ComputedStyle alt_style = layout_alt_text_flow_style(&style);
        return intrinsic_string_max_width(
            context, NULL, alt, alt_length, &alt_style, limit);
    }
    int control_width = layout_control_default_width(node, &style);
    if (control_width > 0
        && ((style.appearance & STYLE_APPEARANCE_MASK) != APPEARANCE_NONE
            || document_node_is_tag(node, LXB_TAG_TEXTAREA)
            || (document_node_is_tag(node, LXB_TAG_INPUT)
                && layout_input_control_type(node) == CONTROL_INPUT))) {
        /* Removing native chrome does not remove a text field's intrinsic
           editing area. In a shrink-to-fit table/flex ancestor, percentage
           widths are cyclic: measuring only its empty DOM collapses it. */
        control_width += style.margin.left + style.margin.right;
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, control_width);
    }
    if (document_node_is_tag(node, LXB_TAG_SELECT)) {
        int width = layout_add_coordinate(
            intrinsic_select_width(context, node, &style, limit),
            style.margin.left + style.margin.right + style.padding.left
                + style.padding.right + style.border.left
                + style.border.right);
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    /* A fixed-layout percentage-width table has a definite percentage basis
       when measured as a flex item's max-content contribution.  Retaining
       that contribution lets sibling flex items shrink from equal bases
       instead of collapsing the cyclic table to its borders. */
    if (style.display == DISPLAY_TABLE && style.table_layout_fixed
        && style.has_width && style.width_percent) {
        int width = resolve_declared_length(
            context->sheet, style.width, true, limit);
        int edges = style.padding.left + style.padding.right
                    + style.border.left + style.border.right;
        if (!style.box_sizing_border_box) width += edges;
        width += style.margin.left + style.margin.right;
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    if (style.display == DISPLAY_TABLE) {
        /* A table contributes the combined column widths, not just the
           widest cell encountered by the ordinary block-child walker. */
        table_collapse_outer_edges(context, node, &style);
        int width = table_intrinsic_width(context, node, &style, limit);
        width = layout_add_coordinate(
            width, style.margin.left + style.margin.right);
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    const ImageResource *mask = style.mask_image != NULL
        ? images_find_mask_source(
            context->images, node, style.mask_image, PSEUDO_NONE)
        : images_find_mask_node(context->images, node);
    if (image_resource_available(mask)) {
        int width = style.has_width
                    ? resolve_declared_length(
                        context->sheet, style.width,
                        style.width_percent, limit)
                    : image_resource_intrinsic_width(mask);
        int minimum_width = style_minimum_width(context->sheet, &style,
                                                limit);
        if (width < minimum_width) width = minimum_width;
        width += style.margin.left + style.margin.right;
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    if (style.display == DISPLAY_GRID
        || style.display == DISPLAY_INLINE_GRID) {
        int width = intrinsic_grid_width(
            context, node, &style, limit, false);
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    bool horizontal_flex = (style.display == DISPLAY_FLEX
                            || style.display == DISPLAY_INLINE_FLEX)
                           && (style.flex_direction == FLEX_ROW
                               || style.flex_direction == FLEX_ROW_REVERSE);
    bool before_block = false;
    int inline_width = generated_inline_pseudo_width(
        context, node, &style, PSEUDO_BEFORE, &before_block);
    int block_width = before_block ? inline_width : 0;
    if (before_block) inline_width = 0;
    IntrinsicGenerated before_kind = inline_width > 0
        && !layout_generates_items(&style)
        ? intrinsic_generated_kind(context, node, &style, PSEUDO_BEFORE)
        : INTRINSIC_GENERATED_PLAIN;
    int float_left_width = 0, float_right_width = 0;
    if (before_kind >= INTRINSIC_GENERATED_FLOAT_LEFT) {
        *(before_kind == INTRINSIC_GENERATED_FLOAT_LEFT
              ? &float_left_width : &float_right_width) = inline_width;
        inline_width = 0;
    }
    size_t horizontal_flex_items = 0;
    /* Flex layout promotes the children of display:contents wrappers to
       flex items. Intrinsic sizing must walk that same flattened sequence:
       measuring the wrapper as one ordinary block returns only its widest
       child, so a max-content horizontal navigation is clipped even though
       its items were positioned side by side. */
    if (horizontal_flex) {
        inline_width = 0;
        FlexItemIterator iterator;
        FlatItem item;
        flex_iterator_init(&iterator, context, node, &style, NULL);
        while (flex_iterator_next(&iterator, &item)) {
            if (item.style.out_of_flow || item.style.fixed_position) {
                continue;
            }
            int item_width = item.generated_pseudo != PSEUDO_NONE
                ? generated_inline_pseudo_width(context, node, &style,
                                                 item.generated_pseudo, NULL)
                : intrinsic_text_width(context, item.node, &item.parent_style, limit);
            if (item.style.has_flex_basis && !item.style.flex_basis_percent
                && item.generated_pseudo == PSEUDO_NONE)
                item_width = intrinsic_flex_item_width(context, &item, limit,
                                                       item_width);
            /* An empty item has a zero max-content contribution, but it
               still occupies a position in the flex sequence and therefore
               contributes a gap beside the next item. */
            if (item_width < 0) item_width = 0;
            int gap = horizontal_flex_items == 0
                ? 0 : computed_style_resolve_gap(style.gap, limit);
            if (inline_width > limit - gap
                || inline_width + gap > limit - item_width) {
                return INTRINSIC_FULL_WIDTH();
            }
            inline_width += gap + item_width;
            horizontal_flex_items++;
        }
        block_width = inline_width;
        block_width += style.border.left + style.border.right
                       + style.padding.left + style.padding.right
                       + style.margin.left + style.margin.right;
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, block_width);
    }
    /* Text children measure their own words, but collapsed whitespace at
       a child boundary ("with <a>…" or "…</a> next") still produces one
       space in the inline flow.  Losing it makes shrink-to-fit boxes
       narrower than the line they must hold, wrapping their last inline
       piece internally. */
    int first_line_indent = 0;
    /* A negative indent pulls the first line's start back over its text, so
       it shortens that line once the line's whole width is known. */
    int first_line_pull = 0;
    if (intrinsic_starts_line(&style, parent)) {
        /* Cyclic percentage indentation contributes zero to intrinsic
           sizing; a fixed component still moves the first formatted line.
           Inline descendants inherit text-indent without starting another
           line, so they must not charge it again. */
        if (!style_length_resolve(
                context->sheet, style.text_indent, 0, &first_line_indent))
            first_line_indent = 0;
        if (first_line_indent < 0) {
            first_line_pull = layout_subtract_coordinate(0, first_line_indent);
            first_line_indent = 0;
        }
        if (style.list_item && style.list_style_inside
            && !style.list_style_none) {
            int size = 0;
            bool disclosure = style.list_style_type
                    == LIST_STYLE_DISCLOSURE_CLOSED
                || style.list_style_type == LIST_STYLE_DISCLOSURE_OPEN;
            if (disclosure) {
                size = layout_disclosure_offset(&style, &size);
            } else {
                (void) layout_list_symbol_offset(context, &style, &size);
                size += computed_style_font_size_fixed(&style) / 64;
            }
            first_line_indent = layout_add_coordinate(first_line_indent, size);
        }
    }
    bool first_line_indent_pending = true;
    if (inline_width > 0) {
        inline_width = layout_add_coordinate(inline_width, first_line_indent);
        first_line_indent_pending = false;
    }
    int boundary_space_width = -1;
    bool pending_boundary_space = false;
    bool has_inline_text = inline_width > 0
        && intrinsic_has_generated_inline_text(
            context, node, &style, PSEUDO_BEFORE, PSEUDO_BEFORE);
    bool previous_atomic = before_kind == INTRINSIC_GENERATED_ATOMIC;
    has_inline_text = has_inline_text || previous_atomic;
    for (lxb_dom_node_t *child = document_flat_first_child(node);
         child != NULL; child = document_flat_next_sibling(child)) {
        if (child->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_node_is_tag(child, LXB_TAG_BR)) {
            inline_width = intrinsic_pull_line(inline_width, &first_line_pull);
            first_line_pull = 0;
            if (inline_width > block_width) block_width = inline_width;
            inline_width = 0;
            pending_boundary_space = false;
            has_inline_text = false;
            previous_atomic = false;
            first_line_indent_pending = false;
            continue;
        }
        bool block = false;
        bool child_atomic = false;
        ComputedStyle child_style = style;
        if (child->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            if (layout_node_is_hidden_input(child)) continue;
            child_style = layout_style_for_node(
                context, child, &style);
            if (child_style.display == DISPLAY_NONE
                || child_style.display == DISPLAY_TABLE_COLUMN
                || child_style.hidden
                || child_style.out_of_flow
                || child_style.fixed_position) {
                continue;
            }
            block = is_block_display(child_style.display);
            child_atomic =
                child_style.display == DISPLAY_INLINE_BLOCK
                || child_style.display == DISPLAY_INLINE_FLEX
                || child_style.display == DISPLAY_INLINE_GRID
                || document_node_is_tag(child, LXB_TAG_IMG)
                || document_node_is_tag(child, LXB_TAG_SVG)
                || document_node_is_tag(child, LXB_TAG_VIDEO)
                || document_node_is_tag(child, LXB_TAG_AUDIO);
        }
        int child_width = intrinsic_text_width(context, child, &style, limit);
        bool leading_space = false, trailing_space = false;
        bool child_has_text = false;
        if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t text_length = 0;
            const char *text = layout_text_data(child, &text_length);
            if (text != NULL && text_length != 0) {
                leading_space = isspace((unsigned char) text[0]);
                trailing_space =
                    isspace((unsigned char) text[text_length - 1]);
                child_has_text = intrinsic_text_has_visible_character(
                    text, text_length);
            }
        } else if (child->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            IntrinsicInlineEdges edges = {0};
            unsigned budget = 64u;
            if (!block) intrinsic_inline_edges(child, 8u, &budget, &edges);
            child_has_text = edges.visible;
            if (!child_atomic) {
                leading_space = edges.leading_space;
                /* Unless the walk ended early. */
                trailing_space = budget != 0 && edges.trailing_space;
            }
            /* Generated glyphs are text too. A following source-space must
               survive intrinsic sizing just as it survives actual flow. */
            if (!child_has_text && child_width > 0 && !block)
                child_has_text = intrinsic_has_generated_inline_text(
                    context, child, &child_style, PSEUDO_BEFORE, PSEUDO_AFTER);
            /*
             * A transparent wrapper around one atomic child remains part of
             * that atomic run. Do not infer atomicity merely from a non-zero
             * width: an empty ordinary inline can have borders or padding,
             * and those edges do not create letter-spacing boundaries.
             */
            if (!child_has_text && child_width > 0 && !block
                && !child_atomic) {
                child_atomic = intrinsic_wraps_single_atomic(
                    context, child, &child_style);
            }
        }
        bool child_has_unit = child_has_text || child_atomic;
        if (child_style.clear_mode != CLEAR_NONE
            && child->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            int row = layout_add_coordinate(float_left_width, float_right_width);
            if (row > block_width) block_width = row;
            if (child_style.clear_mode != CLEAR_RIGHT) float_left_width = 0;
            if (child_style.clear_mode != CLEAR_LEFT) float_right_width = 0;
        }
        if (child->type == LXB_DOM_NODE_TYPE_ELEMENT
            && child_style.float_mode != FLOAT_NONE
            && !child_style.out_of_flow && !child_style.fixed_position) {
            int *side = child_style.float_mode == FLOAT_LEFT
                ? &float_left_width : &float_right_width;
            *side = layout_add_coordinate(*side, child_width);
            if (layout_add_coordinate(float_left_width, float_right_width) >= limit)
                return INTRINSIC_FULL_WIDTH();
            continue;
        }
        if (block) {
            inline_width = intrinsic_pull_line(inline_width, &first_line_pull);
            if (inline_width > block_width) block_width = inline_width;
            inline_width = 0;
            pending_boundary_space = false;
            has_inline_text = false;
            previous_atomic = false;
            if ((float_left_width | float_right_width) != 0) {
                child_width = intrinsic_block_beside_floats(
                    context, &child_style, child_width,
                    float_left_width, float_right_width);
                float_left_width = float_right_width = 0;
            }
            if (child_width > block_width) block_width = child_width;
        } else {
            if (child_width > 0) {
                if (first_line_indent_pending) {
                    inline_width = layout_add_coordinate(
                        inline_width, first_line_indent);
                    first_line_indent_pending = false;
                }
                if (has_inline_text && child_has_unit
                    && (pending_boundary_space || leading_space)) {
                    if (boundary_space_width < 0)
                        boundary_space_width =
                            intrinsic_space_width(context, &style);
                    inline_width += boundary_space_width
                                    + layout_fixed_ceil(style.letter_spacing_fixed * 2);
                } else if (has_inline_text && child_has_unit
                           && !(previous_atomic && child_atomic)) {
                    inline_width += layout_fixed_ceil(style.letter_spacing_fixed);
                }
                pending_boundary_space = trailing_space;
            } else if (child->type == LXB_DOM_NODE_TYPE_TEXT
                       && (leading_space || trailing_space)) {
                pending_boundary_space = true;
            }
            inline_width += child_width;
            if (child_has_unit) previous_atomic = child_atomic;
            has_inline_text = has_inline_text || child_has_unit;
        }
        if (inline_width - first_line_pull >= limit || block_width >= limit)
            return INTRINSIC_FULL_WIDTH();
    }
    bool after_block = false;
    int after_width = generated_inline_pseudo_width(
        context, node, &style, PSEUDO_AFTER, &after_block);
    if (after_block) {
        if (after_width > block_width) block_width = after_width;
        after_width = 0;
    }
    IntrinsicGenerated after_kind = after_width > 0
        ? intrinsic_generated_kind(context, node, &style, PSEUDO_AFTER)
        : INTRINSIC_GENERATED_PLAIN;
    if (after_kind >= INTRINSIC_GENERATED_FLOAT_LEFT) {
        /* The last float: which side it is on no longer matters. */
        float_right_width = layout_add_coordinate(float_right_width,
                                                  after_width);
        after_width = 0;
    }
    if (pending_boundary_space && has_inline_text
        && (after_kind == INTRINSIC_GENERATED_ATOMIC
            || after_kind == INTRINSIC_GENERATED_TEXT))
        inline_width = layout_add_coordinate(inline_width,
            boundary_space_width >= 0 ? boundary_space_width
                : intrinsic_space_width(context, &style));
    if (has_inline_text && after_width > 0)
        inline_width = layout_add_coordinate(inline_width,
            layout_fixed_ceil(style.letter_spacing_fixed));
    if (first_line_indent_pending && after_width > 0) {
        inline_width = layout_add_coordinate(inline_width, first_line_indent);
    }
    inline_width += after_width;
    inline_width = intrinsic_pull_line(inline_width, &first_line_pull);
    inline_width = layout_add_coordinate(inline_width,
        layout_add_coordinate(float_left_width, float_right_width));
    if (inline_width > block_width) block_width = inline_width;
    if (style.display != DISPLAY_CONTENTS
        && style.display != DISPLAY_TABLE_ROW_GROUP
        && style.display != DISPLAY_TABLE_HEADER_GROUP
        && style.display != DISPLAY_TABLE_FOOTER_GROUP) {
        block_width += style.border.left + style.border.right
                       + style.padding.left + style.padding.right
                       + style.margin.left + style.margin.right;
    }
    return constrain_intrinsic_outer_width(
        context, node, parent, &style, limit, block_width);
}

static int intrinsic_min_text_width_impl(LayoutContext *context,
                                         lxb_dom_node_t *node,
                                         const ComputedStyle *parent,
                                         int limit,
                                         bool ignore_own_width);

int intrinsic_min_text_width_internal(LayoutContext *context,
                                      lxb_dom_node_t *node,
                                      const ComputedStyle *parent,
                                      int limit,
                                      bool ignore_own_width)
{
    LAYOUT_FLOW_SCOPE(context, LAYOUT_FLOW_INTRINSIC);
    if (context == NULL) return 0;
    int cached = 0;
    if (node != NULL && limit > 0
        && intrinsic_cache_get(
               context, node, limit, INTRINSIC_CACHE_MINIMUM,
               ignore_own_width, &cached)) return cached;
    if (!layout_tree_enter(context, node, "intrinsic-min")) {
        return !context->cancelled && limit > 0 ? limit : 0;
    }
    uint32_t counter_reads = context->counter_reads;
    int width = intrinsic_min_text_width_impl(
        context, node, parent, limit, ignore_own_width);
    layout_tree_leave(context);
    if (!context->cancelled && node != NULL && limit > 0) {
        intrinsic_cache_put(
            context, node, limit, INTRINSIC_CACHE_MINIMUM,
            ignore_own_width, width,
            context->counter_reads != counter_reads);
    }
    return width;
}

/* The min-content width of one run of wrappable text in `parent`'s font:
   its widest unbreakable segment. */
static int intrinsic_string_min_width(LayoutContext *context,
                                      const char *text, size_t length,
                                      const ComputedStyle *parent, int limit)
{
    const FontFace *face = font_context_face_at_weight(
        context->fonts, context->web_fonts, parent->font_family,
        parent->font_italic, style_uses_bold_face(parent), computed_style_font_weight(parent));
    bool metric_bold = style_uses_bold_face(parent);
    FontFamily metric_family = font_context_metric_family(
        context->web_fonts, parent->font_family, face);
    bool synthetic_bold = style_uses_synthetic_weight(
        context->fonts, context->web_fonts, parent, face);
    bool break_for_minimum = computed_style_word_break(parent)
                                 == WORD_BREAK_ALL
        || computed_style_overflow_wrap(parent)
               == OVERFLOW_WRAP_ANYWHERE;
    int widest = 0;
    LayoutBidiIntrinsicShaping shaping;
    layout_bidi_intrinsic_shaping_begin(&shaping, context, text, length);
    for (size_t at = 0; at < length;) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        size_t end = at;
        while (end < length && !isspace((unsigned char) text[end])) end++;
        if (end == at) break;
        int word = 0;
        for (size_t segment_at = at; segment_at < end;) {
            bool discard = false;
            size_t segment_length = utf8_line_segment_length(
                text + segment_at, end - segment_at,
                computed_style_word_break(parent)
                    == WORD_BREAK_KEEP_ALL,
                computed_style_hyphens_none(parent),
                &discard);
            if (segment_length == 0) break;
            int segment_width = discard ? 0 : measured_flow_text_width(
                face, metric_family, text + segment_at, segment_length,
                computed_style_font_size_fixed(parent),
                synthetic_bold, metric_bold, parent->font_scale,
                parent->letter_spacing_fixed,
                parent->text_transform == TEXT_TRANSFORM_CAPITALIZE
                    && segment_at != at ? TEXT_TRANSFORM_NONE
                    : parent->text_transform,
                !computed_style_kerning_none(parent));
            int shaped_fixed = 0;
            if (!discard && layout_bidi_intrinsic_shaped_width(
                    &shaping, segment_at, segment_at + segment_length,
                    face, metric_family,
                    computed_style_font_size_fixed(parent),
                    synthetic_bold, metric_bold,
                    parent->letter_spacing_fixed, parent->text_transform,
                    !computed_style_kerning_none(parent), &shaped_fixed))
                segment_width = layout_fixed_ceil(shaped_fixed);
            if (break_for_minimum && !discard) {
                /* anywhere adds opportunities inside each ordinary
                   Unicode line-breaking segment. */
                segment_width = 0;
                size_t segment_end = segment_at + segment_length;
                for (size_t character_at = segment_at;
                     character_at < segment_end;) {
                    size_t character_length = utf8_character_length(
                        text + character_at,
                        segment_end - character_at);
                    if (character_length == 0) break;
                    int character_width = measured_flow_text_width(
                        face, metric_family, text + character_at,
                        character_length,
                        computed_style_font_size_fixed(parent),
                        synthetic_bold, metric_bold,
                        parent->font_scale, 0,
                        parent->text_transform == TEXT_TRANSFORM_CAPITALIZE
                            && character_at != at ? TEXT_TRANSFORM_NONE
                            : parent->text_transform,
                        !computed_style_kerning_none(parent));
                    if (character_width > segment_width) {
                        segment_width = character_width;
                    }
                    character_at += character_length;
                }
            }
            if (segment_width > word) word = segment_width;
            segment_at += segment_length;
        }
        if (word > widest) widest = word;
        if (widest >= limit) break;
        at = end;
    }
    layout_bidi_intrinsic_shaping_end(&shaping);
    return widest >= limit ? limit : widest;
}

static int intrinsic_min_text_width_impl(LayoutContext *context,
                                         lxb_dom_node_t *node,
                                         const ComputedStyle *parent,
                                         int limit,
                                         bool ignore_own_width)
{
    context->intrinsic_min_visits++;
    if (node == NULL || limit <= 0) return 0;
    if (!layout_cooperate(context, node)) return 0;
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        if (text == NULL) return 0;
        if (parent->white_space_mode == WHITE_SPACE_NOWRAP
            || parent->white_space_mode == WHITE_SPACE_PRE) {
            return intrinsic_text_width(context, node, parent, limit);
        }
        return intrinsic_string_min_width(context, text, length, parent,
                                          limit);
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return 0;
    if (layout_node_is_hidden_input(node)) return 0;
    ComputedStyle style = layout_style_for_node(context, node, parent);
    /* Match max-content: cyclic percentage padding contributes zero. */
    if (node == context->intrinsic_constraint_node) ignore_own_width = true;
    resolve_padding(context->sheet, &style, 0);
    resolve_margin(context->sheet, &style, 0);
    if (style.display == DISPLAY_NONE
        || style.display == DISPLAY_TABLE_COLUMN
        || style.hidden) return 0;
    /* A positioned box adds nothing to an ancestor, only to itself. */
    if ((style.out_of_flow || style.fixed_position) && !ignore_own_width)
        return 0;
    /*
     * A definite max-content inline size is also the item's min-content
     * contribution. Treating the retained zero payload as a fixed width
     * collapses min-content grid tracks around width:max-content children.
     */
    if (!ignore_own_width && computed_style_width_max_content(&style)) {
        return intrinsic_text_width(context, node, parent, limit);
    }
    if (!ignore_own_width && style.has_width
        && !style.width_percent) {
        int width = resolve_declared_length(
            context->sheet, style.width, style.width_percent, limit);
        int margins = style.margin.left + style.margin.right;
        if (!style.box_sizing_border_box) {
            width += style.padding.left + style.padding.right
                     + style.border.left + style.border.right;
        }
        width += margins;
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    if (style.generated_image || layout_replaced_element_tag(node)) {
        int replaced_width = intrinsic_replaced_width(
            context, node, parent, &style);
        if (replaced_width != 0) {
            if (replaced_width < 0) replaced_width = 0;
            /* A percentage-sized replaced element has a cyclic inline-size
               while its containing block is being measured at min-content.
               That percentage contributes zero here (CSS Sizing 3, 5.2.2);
               the final replaced size is resolved after flex/grid assigns a
               definite containing width. */
            int width = layout_replaced_element_tag(node) && style.has_width
                        && style.width_percent ? 0 : replaced_width;
            width += style.padding.left + style.padding.right
                     + style.border.left + style.border.right
                     + style.margin.left + style.margin.right;
            return constrain_intrinsic_outer_width(
                context, node, parent, &style, limit, width);
        }
    }
    size_t alt_length = 0;
    const char *alt = intrinsic_image_alt_text(node, &style, &alt_length);
    if (alt != NULL) {
        ComputedStyle alt_style = layout_alt_text_flow_style(&style);
        if (alt_style.white_space_mode == WHITE_SPACE_NOWRAP
            || alt_style.white_space_mode == WHITE_SPACE_PRE)
            return intrinsic_string_max_width(
                context, NULL, alt, alt_length, &alt_style, limit);
        return intrinsic_string_min_width(
            context, alt, alt_length, &alt_style, limit);
    }
    int control_width = layout_control_default_width(node, &style);
    if (control_width > 0
        && ((style.appearance & STYLE_APPEARANCE_MASK) != APPEARANCE_NONE
            || document_node_is_tag(node, LXB_TAG_TEXTAREA)
            || (document_node_is_tag(node, LXB_TAG_INPUT)
                && layout_input_control_type(node) == CONTROL_INPUT))) {
        /* A percentage preferred size is cyclic at min-content. Keep the
           control's editing area for max-content, but let a compact flex
           ancestor shrink to its fixed basis, just like a percentage image. */
        if (style.has_width && style.width_percent) {
            control_width = style.padding.left + style.padding.right
                + style.border.left + style.border.right;
        }
        control_width += style.margin.left + style.margin.right;
        return control_width < limit ? control_width : limit;
    }
    if (document_node_is_tag(node, LXB_TAG_SELECT)
        && !(style.has_width && style.width_percent)) {
        /* The label never wraps. */
        int width = layout_add_coordinate(
            intrinsic_select_width(context, node, &style, limit),
            style.margin.left + style.margin.right + style.padding.left
                + style.padding.right + style.border.left
                + style.border.right);
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    if (style.display == DISPLAY_GRID
        || style.display == DISPLAY_INLINE_GRID) {
        int width = intrinsic_grid_width(
            context, node, &style, limit, true);
        return constrain_intrinsic_outer_width(
            context, node, parent, &style, limit, width);
    }
    int widest = 0;
    /* Generated children have the same min-content and gap positions as
       real items, including in reversed and wrapping rows. */
    if ((style.display == DISPLAY_FLEX || style.display == DISPLAY_INLINE_FLEX)
        && (style.flex_direction == FLEX_ROW
            || style.flex_direction == FLEX_ROW_REVERSE)) {
        FlexItemIterator scan;
        FlatItem item;
        flex_iterator_init(&scan, context, node, &style, NULL);
        int total = 0;
        size_t count = 0;
        while (flex_iterator_next(&scan, &item)) {
            if (item.style.out_of_flow || item.style.fixed_position) continue;
            /* A definite generated box contributes its specified inline
               size, not its own (possibly zero) flex automatic minimum. */
            int contribution = item.generated_pseudo != PSEUDO_NONE
                ? (item.style.has_width && !item.style.width_percent
                    ? generated_inline_pseudo_width(context,node,&style,item.generated_pseudo,NULL)
                    : flex_child_row_minimum(context, &item, limit, false))
                : intrinsic_min_text_width_internal(
                    context, item.node, &item.parent_style, limit, false);
            if (item.style.has_flex_basis && !item.style.flex_basis_percent
                && item.generated_pseudo == PSEUDO_NONE)
                contribution = intrinsic_flex_item_width(
                    context, &item, limit, contribution);
            if (contribution > widest) widest = contribution;
            if (count++ != 0) total = layout_add_coordinate(total, style.gap);
            total = layout_add_coordinate(total, contribution);
        }
        if (!style.flex_wrap) widest = total;
    } else {
        for (lxb_dom_node_t *child = document_flat_first_child(node);
             child != NULL; child = document_flat_next_sibling(child)) {
            int child_width = intrinsic_min_text_width_internal(
                context, child, &style, limit, false);
            if (child_width > widest) widest = child_width;
            if (widest < limit) continue;
            /* A negative indent may still take the width away below. */
            if (intrinsic_starts_line(&style, parent)
                && layout_indent_negative(context, &style)) break;
            return INTRINSIC_FULL_WIDTH();
        }
        /* Definite generated decorations participate in min-content just
           like real children. Without them an auto grid track can squeeze
           an icon-only control down to its padding. */
        for (unsigned i = 0; i < 2; i++) {
            PseudoElement pseudo = i == 0 ? PSEUDO_BEFORE : PSEUDO_AFTER;
            ComputedStyle generated = layout_style_for_pseudo(
                context, node, pseudo, &style);
            if (!generated.has_width || generated.width_percent) continue;
            int contribution = generated_inline_pseudo_width(
                context, node, &style, pseudo, NULL);
            if (contribution > widest) widest = contribution;
        }
    }
    if (style.display != DISPLAY_CONTENTS
        && style.display != DISPLAY_TABLE_ROW_GROUP
        && style.display != DISPLAY_TABLE_HEADER_GROUP
        && style.display != DISPLAY_TABLE_FOOTER_GROUP) {
        widest += style.border.left + style.border.right
                  + style.padding.left + style.padding.right
                  + style.margin.left + style.margin.right;
    }
    /* Words pulled out by a negative indent hold no box open. */
    if (widest > 0 && intrinsic_starts_line(&style, parent)
        && layout_indent_negative(context, &style)) {
        int maximum = intrinsic_text_width(context, node, parent, limit);
        if (maximum < widest) widest = maximum;
    }
    if (style.min_width_auto && style.max_width == STYLE_LENGTH_NONE) {
        return widest < limit ? widest : limit;
    }
    return constrain_intrinsic_outer_width(
        context, node, parent, &style, limit, widest);
}

int intrinsic_min_text_width(LayoutContext *context,
                                    lxb_dom_node_t *node,
                                    const ComputedStyle *parent, int limit)
{
    return intrinsic_min_text_width_internal(context, node, parent, limit,
                                             false);
}

void intrinsic_text_widths(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, int limit,
    int *maximum, int *minimum)
{
    if (maximum == NULL || minimum == NULL) return;
    bool previous = context != NULL && context->intrinsic_pair_mode;
    if (context != NULL) context->intrinsic_pair_mode = true;
    *maximum = intrinsic_text_width(context, node, parent, limit);
    *minimum = intrinsic_min_text_width(context, node, parent, limit);
    if (context != NULL) context->intrinsic_pair_mode = previous;
}
