/* Grid formatting context: track sizing, item placement, subgrid inheritance,
   and the item layout/alignment walk. Split out of layout_block.c, where it
   ran as one phase of layout_block_impl. */

#include "layout_block_internal.h"
#include "tilefinch/integer_math.h"
#include "tilefinch_compiler.h"

#include <string.h>

static int grid_relative_line(unsigned encoded, int explicit_tracks)
{
    int line = computed_style_decode_grid_line(encoded);
    return line < 0 ? explicit_tracks + 1 + line : line - 1;
}

void grid_axis_extent(unsigned start, unsigned end, unsigned span,
                      int explicit_tracks, int *minimum_track,
                      int *maximum_track)
{
    if (minimum_track == NULL || maximum_track == NULL) return;
    int used_span = span > 0 ? (int) span : 1;
    if (start == 0 && end == 0) {
        /* An auto-placed spanning item still requires enough implicit tracks
           for its area even though its starting line is selected later. */
        if (span > 1 && used_span > *maximum_track) {
            *maximum_track = used_span;
        }
        return;
    }
    int first;
    int last;
    if (start != 0) {
        first = grid_relative_line(start, explicit_tracks);
        last = end != 0
            ? grid_relative_line(end, explicit_tracks)
            : first + used_span;
        if (last <= first) last = first + used_span;
    } else {
        last = grid_relative_line(end, explicit_tracks);
        first = last - used_span;
    }
    if (first < *minimum_track) *minimum_track = first;
    if (last > *maximum_track) *maximum_track = last;
}

static bool grid_track_accepts_max_content(uint8_t type, uint16_t value)
{
    return type == GRID_TRACK_AUTO
           && value != GRID_TRACK_MIN_CONTENT_VALUE;
}

static bool grid_track_stretches(uint8_t type, uint16_t value)
{
    return type == GRID_TRACK_AUTO && value == GRID_TRACK_AUTO_VALUE;
}

static void grid_defined_row_track(
    const Stylesheet *sheet, const ComputedStyle *style,
    unsigned row, unsigned declared_rows,
    uint16_t second_auto_row, uint8_t *type, unsigned *value)
{
    bool auto_sized = row >= declared_rows;
    unsigned auto_index = auto_sized ? row - declared_rows : 0;
    bool use_second = auto_sized && second_auto_row != 0
                      && (auto_index & 1u) != 0;
    *type = use_second
        ? grid_auto_second_type(second_auto_row)
        : (auto_sized
           ? style->grid_auto_row_type
           : stylesheet_grid_track_type(sheet, style, true, row));
    *value = use_second
        ? grid_auto_second_value(second_auto_row)
        : (auto_sized
           ? style->grid_auto_row_value
           : stylesheet_grid_track_value(sheet, style, true, row));
}

/* The fixed size of implicit row `implicit` (counted from the end of the
   explicit grid), or 0 when grid-auto-rows leaves it content-sized. */
static int grid_implicit_fixed_row_height(
    const ComputedStyle *style, uint16_t second_auto_row, int implicit,
    int percent_basis)
{
    bool second = second_auto_row != 0 && (implicit & 1) != 0;
    uint8_t type = second ? grid_auto_second_type(second_auto_row)
                          : style->grid_auto_row_type;
    unsigned value = second ? grid_auto_second_value(second_auto_row)
                            : style->grid_auto_row_value;
    if (type == GRID_TRACK_FIXED) return (int) value;
    return type == GRID_TRACK_PERCENT
        ? tilefinch_mul_div_int(percent_basis, (int) value, 10000) : 0;
}

static int grid_track_used_minimum(const Stylesheet *sheet,
    const ComputedStyle *style, bool rows, unsigned index, int basis)
{
    unsigned minimum = stylesheet_grid_track_minimum(sheet, style, rows, index);
    return minimum & GRID_TRACK_PERCENT_MINIMUM
        ? tilefinch_mul_div_int(basis,
            (int) (minimum & ~GRID_TRACK_PERCENT_MINIMUM), 10000)
        : (int) minimum;
}

static int grid_inherited_named_line(
    const LayoutContext *context, lxb_dom_node_t *container,
    bool rows, uint8_t name)
{
    if (context == NULL || name == 0
        || context->assigned_grid_tracks.node != container) return 0;
    const LayoutAssignedGridTracks *assigned =
        &context->assigned_grid_tracks;
    unsigned count = rows ? assigned->row_count : assigned->column_count;
    const uint8_t (*names)[STYLE_GRID_LINE_NAMES_PER_LINE] = rows
        ? assigned->row_line_names : assigned->column_line_names;
    int occurrence = stylesheet_grid_line_reference(context->sheet, &name);
    if (!name) return 0;
    if (!occurrence) occurrence = 1;
    int step = occurrence < 0 ? -1 : 1;
    if (count > GRID_TRACK_REPEAT_LIMIT) count = GRID_TRACK_REPEAT_LIMIT;
    for (int line = step < 0 ? (int) count : 0;
         (unsigned) line <= count; line += step) {
        for (unsigned slot = 0;
             slot < STYLE_GRID_LINE_NAMES_PER_LINE; slot++) {
            if (names[line][slot] == name) {
                if ((occurrence -= step) == 0) return line + 1;
                break;
            }
        }
    }
    return 0;
}

static void grid_resolve_item_placement(
    LayoutContext *context, lxb_dom_node_t *container,
    const ComputedStyle *container_style, ComputedStyle *item)
{
    (void) stylesheet_resolve_named_grid_area(
        context->sheet, container_style, item);
    (void) stylesheet_resolve_named_grid_lines(
        context->sheet, container_style, item);
#define RESOLVE_INHERITED_GRID_LINE(axis, field, rows_value)                 \
    do {                                                                     \
        uint8_t name =                                                       \
            computed_style_grid_##axis##_##field##_name(item);               \
        int line = grid_inherited_named_line(                                \
            context, container, rows_value, name);                           \
        if (line != 0) {                                                     \
            computed_style_set_grid_##axis##_##field(                        \
                item, computed_style_encode_grid_line(line));                \
            computed_style_set_grid_##axis##_##field##_name(item, 0);        \
        }                                                                    \
    } while (0)
    RESOLVE_INHERITED_GRID_LINE(row, start, true);
    RESOLVE_INHERITED_GRID_LINE(row, end, true);
    RESOLVE_INHERITED_GRID_LINE(column, start, false);
    RESOLVE_INHERITED_GRID_LINE(column, end, false);
#undef RESOLVE_INHERITED_GRID_LINE
}

static int grid_subgrid_track_size(
    int inherited_size, int inherited_gap, int used_gap,
    unsigned index, unsigned count)
{
    if (count < 2 || inherited_gap == used_gap) return inherited_size;
    int difference = inherited_gap - used_gap;
    int before = difference / 2;
    int after = difference - before;
    int adjusted = inherited_size;
    if (index != 0) adjusted += after;
    if (index + 1u < count) adjusted += before;
    return adjusted > 0 ? adjusted : 1;
}

/*
 * Grow the intrinsic tracks spanned by one item toward a contribution. The
 * track count is tiny and fixed, so a bounded redistribution pass is cheaper
 * than retained per-item scratch. fit-content() caps only the max-content
 * phase; its automatic minimum remains eligible in the first. An item that
 * crosses a flexible track grows flexible tracks alone.
 */
static void grid_distribute_intrinsic_extra(
    int start, int span, int extra, bool maximum_phase, bool flexible,
    const uint8_t *types, const uint16_t *values,
    const bool *automatic_minimums, int *widths)
{
    if (extra <= 0 || types == NULL || values == NULL || widths == NULL) {
        return;
    }
    bool locked[GRID_TRACK_LIMIT] = {false};
    for (int pass = 0; pass < span && extra > 0; pass++) {
        int eligible = 0;
        for (int offset = 0; offset < span; offset++) {
            int track = start + offset;
            if (track < 0 || track >= GRID_TRACK_LIMIT) continue;
            if (locked[track] || (types[track] == GRID_TRACK_AUTO ? flexible
                : maximum_phase || !automatic_minimums[track])) continue;
            if (maximum_phase
                && !grid_track_accepts_max_content(
                       types[track], values[track])) {
                continue;
            }
            eligible++;
        }
        if (eligible == 0) break;
        int share = extra / eligible;
        if (share < 1) share = 1;
        bool capped = false;
        for (int offset = 0; offset < span && extra > 0; offset++) {
            int track = start + offset;
            if (track < 0 || track >= GRID_TRACK_LIMIT) continue;
            if (locked[track] || (types[track] == GRID_TRACK_AUTO ? flexible
                : maximum_phase || !automatic_minimums[track])) continue;
            if (maximum_phase
                && !grid_track_accepts_max_content(
                       types[track], values[track])) {
                continue;
            }
            int addition = share < extra ? share : extra;
            if (maximum_phase
                && (values[track] & GRID_TRACK_FIT_CONTENT_FLAG) != 0) {
                int cap = values[track] & GRID_TRACK_FIT_CONTENT_MASK;
                int capacity = cap - widths[track];
                if (capacity <= 0) {
                    locked[track] = true;
                    capped = true;
                    continue;
                }
                if (addition > capacity) {
                    addition = capacity;
                    locked[track] = true;
                    capped = true;
                }
            }
            widths[track] += addition;
            extra -= addition;
        }
        if (!capped) break;
    }
}

/* Fits the inflexible tracks, each at the most it wants, into `space`: they
   start again at their floors and share the rest equally, each up to what
   it wanted (CSS Grid 12.6). Returns the width they and the flexible tracks'
   present sizes take. */
static TILEFINCH_OUT_OF_LINE int grid_fit_tracks(
    int *widths, const int *floors, const uint8_t *types, int count, int space)
{
    int limits[GRID_TRACK_LIMIT];
    int total = 0;
    for (int i = 0; i < count; i++) {
        limits[i] = widths[i];
        if (types[i] != GRID_TRACK_FLEX) widths[i] = floors[i];
        total += widths[i];
    }
    while (total < space) {
        int growing = 0;
        for (int i = 0; i < count; i++) growing += widths[i] < limits[i];
        if (growing == 0) break;
        int each = (space - total) / growing;
        int extra = (space - total) % growing;
        for (int i = 0; i < count; i++) {
            int room = limits[i] - widths[i];
            if (room <= 0) continue;
            int share = each;
            if (extra > 0) {
                share++;
                extra--;
            }
            if (share > room) share = room;
            widths[i] += share;
            total += share;
        }
    }
    return total;
}

/* Resolve the same bounded fr algorithm on either axis. All floor tests in
   a pass use the same candidate fraction, independent of track order. */
static void grid_share_fraction_tracks(int *sizes, const int *floors,
    const uint8_t *types, const uint16_t *values, int count, int space)
{
    uint16_t weights[GRID_PLACEMENT_ROW_LIMIT];
    unsigned total = 0;
    for (int i = 0; i < count; i++) {
        weights[i] = !types || types[i] == GRID_TRACK_FLEX ? values[i] : 0;
        total += weights[i];
    }
    for (int pass = 0; pass < count && total; pass++) {
        if (space < 0) space = 0;
        unsigned divisor = total < 1000u ? 1000u : total;
        unsigned before = total;
        int free = space;
        for (int i = 0; i < count; i++) {
            if (!weights[i] || (int64_t) floors[i] * divisor
                                 <= (int64_t) free * weights[i]) continue;
            sizes[i] = floors[i];
            space -= floors[i];
            total -= weights[i];
            weights[i] = 0;
        }
        if (before == total) {
            int extra = tilefinch_mul_div_int(space, (int) total, (int) divisor);
            for (int i = 0; i < count; i++) {
                if (!weights[i]) continue;
                sizes[i] = tilefinch_mul_div_int(space, weights[i], (int) divisor);
                extra -= sizes[i];
            }
            for (int i = 0; extra > 0 && i < count; i++) {
                if (!weights[i]) continue;
                sizes[i]++;
                extra--;
            }
            break;
        }
    }
}

static AlignSelf grid_item_justify_self(const ComputedStyle *grid,
                                        const ComputedStyle *item)
{
    AlignSelf justify = computed_style_justify_self(item);
    if (justify != ALIGN_SELF_AUTO) return justify;
    switch (grid->justify_items) {
    case ALIGN_CENTER: return ALIGN_SELF_CENTER;
    case ALIGN_END: return ALIGN_SELF_END;
    case ALIGN_START: return ALIGN_SELF_START;
    case ALIGN_BASELINE: return ALIGN_SELF_BASELINE;
    default: return ALIGN_SELF_STRETCH;
    }
}

/* An item that would stretch only by default, and does not because it is a
   picture with a size or ratio of its own (CSS Grid 6.2). */
static bool grid_item_keeps_size(LayoutContext *context, const FlatItem *item,
                                 AlignSelf own_alignment)
{
    return own_alignment == ALIGN_SELF_AUTO
        && item->generated_pseudo == PSEUDO_NONE && !item->anonymous_text
        && layout_replaced_sized(context, item->node, &item->style);
}

static AlignItems grid_item_alignment(LayoutContext *context,
                                      const ComputedStyle *grid,
                                      const FlatItem *item)
{
    AlignItems alignment = flex_item_alignment(grid, &item->style);
    return alignment == ALIGN_STRETCH
        && grid_item_keeps_size(context, item, item->style.align_self)
        ? ALIGN_START : alignment;
}

/* The width an item is laid out at: its area's, or shrink-to-fit when it
   does not stretch. */
static int grid_item_width(LayoutContext *context, const FlatItem *item,
                           AlignSelf justify, int area_width)
{
    int width = area_width, minimum = 0;
    if (item->generated_pseudo != PSEUDO_NONE || item->style.has_width
        || (justify == ALIGN_SELF_STRETCH && !item->style.margin_left_auto
            && !item->style.margin_right_auto
            && !grid_item_keeps_size(context, item,
                   computed_style_justify_self(&item->style)))) return width;
    int filled = layout_ratio_only_item_width(
        context, item->node, &item->parent_style, &item->style, area_width);
    if (filled > 0) return filled < area_width ? filled : area_width;
    intrinsic_text_widths(context, item->node, &item->parent_style,
                          area_width, &width, &minimum);
    if (width < minimum) width = minimum;
    return width > area_width ? area_width : width;
}

/* The settled columns a row measurement lays its items out in. */
typedef struct {
    const int *starts, *widths;
    int gap;
    bool rtl;
    int top;
    /* Rows sized to their content share this with the fr rows. */
    int available;
    const PositionedBox *positioned_box;
} GridColumnGeometry;

/* fr rows share the space the other rows leave, so neighbouring auto rows
   are sized first: from a declared height, or by laying the item out once
   more. Content past the available space is not measured; the fr rows get
   nothing then, and the auto row keeps the ordinary growth path below. The
   heights are still indexed by explicit row, without the implicit rows
   before them. */
static void grid_seed_definite_auto_row_contributions(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *container_style, LayoutBlockScratch *scratch,
    FlexOrderPlan *grid_order, const GridPlacementState *placement_template,
    int grid_row_origin, int explicit_grid_rows, int declared_grid_rows,
    uint16_t second_implicit_row, int content_width,
    int containing_height, const GridColumnGeometry *geometry,
    int *row_track_heights, int *fixed_space)
{
    GridPlacementState placement = *placement_template;
    FlexItemIterator *iterator = &scratch->traversal.flex.iterator;
    FlatItem *item = &scratch->traversal.flex.item;
    flex_iterator_init(
        iterator, context, node, container_style, grid_order);
    while (flex_iterator_next(iterator, item)) {
        grid_resolve_item_placement(
            context, node, container_style, &item->style);
        if (item->style.out_of_flow || item->style.fixed_position) continue;
        GridItemPlacement item_placement;
        (void) grid_place_item(&placement, &item->style, &item_placement);
        if (item_placement.row_span != 1) continue;
        int explicit_row = item_placement.row - grid_row_origin;
        if (explicit_row < 0 || explicit_row >= explicit_grid_rows) continue;
        uint8_t type = GRID_TRACK_AUTO;
        unsigned value = 0;
        grid_defined_row_track(
            context->sheet, container_style, (unsigned) explicit_row,
            (unsigned) declared_grid_rows, second_implicit_row,
            &type, &value);
        (void) value;
        if (type != GRID_TRACK_AUTO) continue;
        int contribution = 0;
        if (!item->anonymous_text && item->style.has_height
            && !item->style.height_percent) {
            ComputedStyle measured = item->style;
            resolve_padding(context->sheet, &measured, content_width);
            resolve_margin(context->sheet, &measured, content_width);
            contribution = style_content_height(
                context->sheet, &measured, content_width, containing_height);
            contribution += measured.padding.top + measured.padding.bottom
                + measured.border.top + measured.border.bottom
                + measured.margin.top + measured.margin.bottom;
        } else {
            int column = item_placement.column;
            int last = column + item_placement.column_span - 1;
            int width = geometry->gap * (last - column);
            for (int i = column; i <= last; i++) width += geometry->widths[i];
            AlignSelf justify = grid_item_justify_self(container_style,
                                                       &item->style);
            if (!item->anonymous_text)
                width = grid_item_width(context, item, justify, width);
            int limit = geometry->available - *fixed_space
                + row_track_heights[explicit_row];
            if (item->generated_pseudo != PSEUDO_NONE) {
                contribution = layout_generated_item_height(context, item,
                                                            width);
            } else if (!layout_measure_block(context, item, node,
                    geometry->starts[geometry->rtl ? last : column],
                    geometry->top, width, 0, !item->style.has_width,
                    geometry->positioned_box, limit, &contribution)) continue;
            if (contribution >= limit) {
                *fixed_space = geometry->available;
                return;
            }
        }
        if (contribution <= row_track_heights[explicit_row]) continue;
        *fixed_space += contribution - row_track_heights[explicit_row];
        row_track_heights[explicit_row] = contribution;
    }
}

/* In an indefinite all-fr axis, a definite spanning item establishes an
   fr fraction from its contribution divided over the spanned weights.
   Seed that lower bound before laying out/aliging the other items, instead
   of charging the entire spanning height to its first row. Unknown content
   still uses the existing bounded content-growth path below. */
static void grid_seed_indefinite_fraction_rows(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, FlexOrderPlan *order,
    const GridPlacementState *placement_template, int rows,
    int content_width, int row_gap, int *heights)
{
    if (rows < 2 || rows > GRID_TRACK_REPEAT_LIMIT) return;
    unsigned weights[GRID_TRACK_REPEAT_LIMIT];
    for (int row = 0; row < rows; row++) {
        if (stylesheet_grid_track_type(context->sheet, style, true,
                                        (unsigned) row) != GRID_TRACK_FLEX)
            return;
        weights[row] = stylesheet_grid_track_value(
            context->sheet, style, true, (unsigned) row);
        if (weights[row] == 0) return;
    }
    int numerator = 0;
    unsigned denominator = 1;
    GridPlacementState placement = *placement_template;
    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, node, style, order);
    while (flex_iterator_next(&iterator, &item)) {
        grid_resolve_item_placement(context, node, style, &item.style);
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        GridItemPlacement area;
        if (!grid_place_item(&placement, &item.style, &area)
            || item.anonymous_text || !item.style.has_height
            || item.style.height_percent
            || area.row_span > rows - area.row) continue;
        ComputedStyle measured = item.style;
        resolve_padding(context->sheet, &measured, content_width);
        resolve_margin(context->sheet, &measured, content_width);
        int contribution = style_content_height(
            context->sheet, &measured, content_width, 0)
            + measured.padding.top + measured.padding.bottom
            + measured.border.top + measured.border.bottom
            + measured.margin.top + measured.margin.bottom
            - row_gap * (area.row_span - 1);
        unsigned weight = 0;
        for (int offset = 0; offset < area.row_span; offset++)
            weight += weights[area.row + offset];
        if (weight < 1000u) weight = 1000u;
        if ((int64_t) contribution * denominator > (int64_t) numerator * weight) {
            numerator = contribution;
            denominator = weight;
        }
    }
    unsigned cumulative = 0;
    int previous = 0;
    for (int row = 0; row < rows; row++) {
        cumulative += weights[row];
        int edge = (int) (((int64_t) numerator * cumulative + denominator / 2u)
                           / denominator);
        if (edge - previous > heights[row]) heights[row] = edge - previous;
        previous = edge;
    }
}

/* A grid item as laid out, for the fr re-share after layout. */
typedef struct {
    int row;
    int dy;
    int extent;
    /* A stretched scroll container's automatic minimum is zero (CSS Grid
       6.6): its fr row may shrink below the extent it was laid out at,
       down to this margin-box minimum, and the item shrinks with it. */
    int scroller_minimum;
    bool scroller;
    AlignItems alignment;
    size_t command_start;
    size_t link_start;
    size_t control_start;
    size_t box_start;
    /* A generated item's box, which no recorded range moves. */
    LayoutNodeBox *generated_box;
    const lxb_dom_node_t *node;
} GridReshareItem;

#define GRID_RESHARE_ITEM_LIMIT 32

/* False when the final row pass cannot follow this item: too many of them,
   a row span, or a row before the last item's. */
static bool grid_reshare_note(GridReshareItem *items, size_t *count,
                              int row_span, const GridReshareItem *item)
{
    if (*count == GRID_RESHARE_ITEM_LIMIT || row_span != 1
        || item->row >= GRID_PLACEMENT_ROW_LIMIT
        || (*count != 0 && item->row < items[*count - 1u].row)) return false;
    items[(*count)++] = *item;
    return true;
}

/* An end/center-aligned item whose content-sized rows were not yet final
   when it was laid out. */
typedef struct {
    lxb_dom_node_t *node;
    /* A generated item's box, which has no node of its own. */
    LayoutNodeBox *generated_box;
    PseudoElement pseudo;
    int row;
    int span;
    int offset;
    int height;
    bool center;
} GridSpanAlignItem;

#define GRID_SPAN_ALIGN_LIMIT 8

/* A row-spanning item's margin-box height below its first row's start. Its
   rows are sized only once every item is laid out (CSS Grid 12.5: spanning
   items are sized after the single-row items). */
typedef struct {
    int row;
    int span;
    int height;
    bool flexible;  /* crosses a flexible row */
    uint64_t grow_rows;
    int grow_each;
    int grow_remainder;
} GridSpanGrowItem;

#define GRID_SPAN_GROW_LIMIT 8
_Static_assert(GRID_PLACEMENT_ROW_LIMIT <= 64, "row-span growth mask must fit");

/* A laid-out grid item's row and the start of its output ranges. Kept only
   for grids whose items can arrive out of row order (items with definite
   rows are placed before auto-placed ones, CSS Grid 8.5), so a row that
   grows after a later row already holds content can move that content. */
typedef struct {
    int row;
    size_t command_start;
    size_t link_start;
    size_t control_start;
    size_t box_start;
    const lxb_dom_node_t *node;
} GridLaidItem;

typedef struct {
    GridLaidItem *items;
    size_t count;
    size_t capacity;
} GridLaidItems;

static void grid_laid_items_release(LayoutContext *context,
                                    GridLaidItems *laid)
{
    if (laid->items != NULL) budget_free(context->layout->budget, laid->items);
    *laid = (GridLaidItems) {0};
}

/* Row `grown_row` grew by `grown` after items in later rows were laid out:
   move exactly those items' output down. Each translation runs to the end
   of the output arrays, so walk the items in layout order and apply the
   change in the required cumulative offset at each item's start. Returns
   false when the record is incomplete (the caller then leaves later rows
   where they were laid out). */
static bool grid_shift_later_rows(LayoutContext *context,
                                  const GridLaidItems *laid,
                                  int grown_row, int grown)
{
    if (laid->items == NULL || grown == 0) return false;
    int applied = 0;
    bool moved_anchors = false;
    for (size_t i = 0; i < laid->count; i++) {
        const GridLaidItem *item = &laid->items[i];
        int needed = item->row > grown_row ? grown : 0;
        if (needed != 0 && context->inset_anchored_count != 0)
            moved_anchors = true;
        if (needed == applied) continue;
        layout_translate_range(
            context->layout, item->command_start, item->link_start,
            item->control_start, item->box_start, 0, needed - applied,
            "grid-row-growth", NULL);
        applied = needed;
    }
    for (size_t i = 0; moved_anchors && i < laid->count; i++)
        if (laid->items[i].row > grown_row)
            layout_keep_anchored(context, laid->items[i].node, false, 0,
                                 grown);
    return true;
}

/*
 * Rows are sized before content-sized rows are measured (only items with a
 * declared height seed them), so once every item is laid out a definite
 * grid's rows are resolved again against the final heights and the items
 * are moved with their rows:
 *
 * - Overflowing, its fr rows share the space again, shrinking only and
 *   never below their minimum or content. chatgpt.com's page grid
 *   (minmax(4.5rem,1fr) auto 1fr) otherwise pushed its composer onto the
 *   disclaimer in the last row.
 * - Underfilled, with align-content normal/stretch and no fr rows, its
 *   auto rows grow equally to fill it (CSS Grid "stretch auto tracks"), so
 *   an item aligned to the centre of a one-row icon button is centred.
 *
 * End- and centre-aligned items are realigned in a resized row. A
 * stretched item cannot shrink with its row, so a grid that would shrink
 * one is left as laid out.
 */
/* The sizing function of a real grid row, explicit or implicit. Rows
   beyond that range can exist as synthetic cells for placement overflow. */
static void grid_row_track_type(
    const LayoutContext *context, const ComputedStyle *style, int row,
    int sized_rows, int grid_row_origin, int explicit_grid_rows,
    int declared_grid_rows,
    uint16_t second_implicit_row, uint8_t *type, unsigned *value)
{
    if (row >= sized_rows) {
        *type = GRID_TRACK_AUTO;
        *value = GRID_TRACK_AUTO_VALUE;
        return;
    }
    int explicit_row = row - grid_row_origin;
    if (explicit_row >= 0 && explicit_row < explicit_grid_rows) {
        grid_defined_row_track(
            context->sheet, style, (unsigned) explicit_row,
            (unsigned) declared_grid_rows, second_implicit_row, type, value);
        return;
    }
    int implicit = explicit_row < 0
        ? explicit_row : explicit_row - explicit_grid_rows;
    bool second = second_implicit_row != 0 && (implicit & 1) != 0;
    *type = second ? grid_auto_second_type(second_implicit_row)
                   : style->grid_auto_row_type;
    *value = second ? grid_auto_second_value(second_implicit_row)
                    : style->grid_auto_row_value;
}

static bool grid_row_can_grow_intrinsically(uint8_t type, unsigned value,
                                            bool definite_height)
{
    return type != GRID_TRACK_FIXED
        && (type != GRID_TRACK_PERCENT || !definite_height)
        && (type != GRID_TRACK_FLEX || value != 0);
}

static bool grid_resolve_final_rows(
    LayoutContext *context, const ComputedStyle *style,
    int *row_starts, int *row_extents, int rows,
    int declared_content_height, int grid_row_origin,
    int explicit_grid_rows, int declared_grid_rows,
    uint16_t second_implicit_row,
    const GridReshareItem *items, size_t item_count)
{
    if (rows <= 0 || rows > GRID_PLACEMENT_ROW_LIMIT || item_count == 0)
        return false;
    int total = row_extents[rows - 1] - row_starts[0];
    if (total == declared_content_height) return false;
    int heights[GRID_PLACEMENT_ROW_LIMIT];
    int floors[GRID_PLACEMENT_ROW_LIMIT];
    uint16_t weights[GRID_PLACEMENT_ROW_LIMIT];
    bool automatic[GRID_PLACEMENT_ROW_LIMIT];
    bool stretched[GRID_PLACEMENT_ROW_LIMIT];
    int available = declared_content_height;
    unsigned total_weight = 0;
    int automatic_rows = 0;
    for (int row = 0; row < rows; row++) {
        heights[row] = row_extents[row] - row_starts[row];
        floors[row] = 0;
        weights[row] = 0;
        stretched[row] = false;
        if (row > 0) available -= row_starts[row] - row_extents[row - 1];
        int explicit_row = row - grid_row_origin;
        uint8_t type;
        unsigned value;
        grid_row_track_type(context, style, row, rows, grid_row_origin,
            explicit_grid_rows, declared_grid_rows, second_implicit_row,
            &type, &value);
        automatic[row] = type == GRID_TRACK_AUTO;
        if (automatic[row]) automatic_rows++;
        if (type == GRID_TRACK_FLEX && value != 0) {
            weights[row] = value;
            total_weight += value;
            if (explicit_row >= 0 && explicit_row < explicit_grid_rows)
                floors[row] = grid_track_used_minimum(context->sheet, style,
                    true, (unsigned) explicit_row, declared_content_height);
        } else {
            available -= heights[row];
        }
    }
    for (size_t i = 0; i < item_count; i++) {
        const GridReshareItem *item = &items[i];
        int floor = item->scroller ? item->scroller_minimum : item->extent;
        if (floor > floors[item->row]) floors[item->row] = floor;
        if (item->alignment == ALIGN_STRETCH && !item->scroller)
            stretched[item->row] = true;
    }
    int resized[GRID_PLACEMENT_ROW_LIMIT];
    for (int row = 0; row < rows; row++) resized[row] = heights[row];
    bool changed = false;
    bool shrunk = false;
    if (total > declared_content_height && total_weight != 0) {
        grid_share_fraction_tracks(resized, floors, NULL, weights, rows, available);
        for (int row = 0; row < rows; row++) {
            if (resized[row] < heights[row]) {
                if (stretched[row]) return false;
                changed = true;
                shrunk = true;
            } else {
                resized[row] = heights[row];
            }
        }
    } else if (total < declared_content_height && total_weight == 0
               && automatic_rows != 0
               && style->align_content == JUSTIFY_STRETCH) {
        int free_space = declared_content_height - total;
        int remaining = free_space;
        for (int row = 0; row < rows; row++) {
            if (!automatic[row]) continue;
            int grow = free_space / automatic_rows;
            if (remaining > grow * automatic_rows) {
                grow++;
                remaining--;
            }
            resized[row] += grow;
            changed = true;
        }
    }
    if (!changed) return false;
    int starts[GRID_PLACEMENT_ROW_LIMIT];
    starts[0] = row_starts[0];
    for (int row = 1; row < rows; row++) {
        starts[row] = starts[row - 1] + resized[row - 1]
            + (row_starts[row] - row_extents[row - 1]);
    }
    int applied = 0;
    int items_moved[GRID_RESHARE_ITEM_LIMIT];
    for (size_t i = 0; i < item_count; i++) {
        const GridReshareItem *item = &items[i];
        int dy = item->dy;
        if (resized[item->row] != heights[item->row]) {
            int free_space = resized[item->row] - item->extent;
            if (free_space < 0) free_space = 0;
            if (item->alignment == ALIGN_END) dy = free_space;
            else if (item->alignment == ALIGN_CENTER) dy = free_space / 2;
        }
        int needed = starts[item->row] - row_starts[item->row]
            + dy - item->dy;
        if (needed != applied) {
            layout_translate_range(
                context->layout, item->command_start, item->link_start,
                item->control_start, item->box_start, 0, needed - applied,
                "grid-final-rows", NULL);
            applied = needed;
        }
        items_moved[i] = needed;
        if (item->generated_box != NULL)
            item->generated_box->y = layout_add_coordinate(
                item->generated_box->y, needed);
    }
    for (size_t i = 0; context->inset_anchored_count != 0 && i < item_count;
         i++) {
        const GridReshareItem *item = &items[i];
        if (item->node != NULL)
            layout_keep_anchored(context, item->node, false, 0,
                                 items_moved[i]);
    }
    for (int row = 0; row < rows; row++) {
        row_starts[row] = starts[row];
        row_extents[row] = starts[row] + resized[row];
    }
    return shrunk;
}

void layout_grid_rows_forget(LayoutContext *context, size_t kept)
{
    while (context->grid_rows_count > kept)
        budget_free(context->layout->budget,
                    context->grid_rows[--context->grid_rows_count].row);
}

void layout_grid_rows_release(LayoutContext *context)
{
    layout_grid_rows_forget(context, 0);
    budget_free(context->layout->budget, context->grid_rows);
    context->grid_rows = NULL;
}

/* Room for the rows of a grid that may be stretched. Transient and
   optional: without it the grid keeps its rows when its box grows. */
__attribute__((noinline))
static LayoutGridRows *grid_keep_rows(LayoutContext *context,
                                      const lxb_dom_node_t *node, int rows,
                                      size_t items)
{
    Budget *budget = context->layout->budget;
    if (rows <= 0 || rows > GRID_PLACEMENT_ROW_LIMIT || items == 0
        || items > UINT16_MAX) return NULL;
    if (context->grid_rows_count == context->grid_rows_capacity) {
        size_t capacity = context->grid_rows_capacity == 0
            ? 16u : context->grid_rows_capacity * 2u;
        LayoutGridRows *grown = budget_realloc(budget, context->grid_rows,
                                               capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        context->grid_rows = grown;
        context->grid_rows_capacity = capacity;
    }
    LayoutGridRow *row = budget_calloc(budget, 1,
        (size_t) rows * sizeof(*row) + items * 2u);
    if (row == NULL) return NULL;
    LayoutGridRows *kept = &context->grid_rows[context->grid_rows_count++];
    *kept = (LayoutGridRows) {
        .node = node, .rows = (uint16_t) rows, .items = (uint16_t) items,
        .row = row
    };
    return kept;
}

__attribute__((noinline))
bool layout_restretch_grid(LayoutContext *context, lxb_dom_node_t *node,
                           const ComputedStyle *style, int content_width,
                           int content_height)
{
    LayoutGridRows *kept = NULL;
    /* A stretched grid was laid out a short while ago; one laid out twice
       is kept twice. */
    for (size_t i = context->grid_rows_count; kept == NULL && i-- != 0;)
        if (context->grid_rows[i].node == node) kept = &context->grid_rows[i];
    if (kept == NULL) return false;
    LayoutGridRow *rows = kept->row;
    const int count = kept->rows;
    int free_space = content_height
        - (rows[count - 1].start + rows[count - 1].height);
    if (free_space <= 0) return true;
    int sizes[GRID_PLACEMENT_ROW_LIMIT], floors[GRID_PLACEMENT_ROW_LIMIT];
    uint16_t weights[GRID_PLACEMENT_ROW_LIMIT];
    int automatic = 0, shared = free_space;
    bool flexible = false;
    for (int row = 0; row < count; row++) {
        sizes[row] = floors[row] = rows[row].height;
        weights[row] = rows[row].weight;
        automatic += rows[row].automatic;
        if (weights[row] == 0) continue;
        flexible = true;
        shared += rows[row].height;
    }
    int leading = 0, gap = 0;
    if (flexible) {
        grid_share_fraction_tracks(sizes, floors, NULL, weights, count, shared);
    } else if (style->align_content == JUSTIFY_STRETCH) {
        for (int row = 0, seen = 0; row < count && automatic != 0; row++) {
            if (!rows[row].automatic) continue;
            sizes[row] += free_space / automatic
                + (seen++ < free_space % automatic);
        }
    } else {
        leading = layout_content_offset(
            style_align_content_in_axis(style->align_content, false),
            free_space, count, &gap);
    }
    int starts[GRID_PLACEMENT_ROW_LIMIT];
    for (int row = 0; row < count; row++) {
        starts[row] = row == 0 ? rows[0].start + leading
            : starts[row - 1] + sizes[row - 1] + gap + rows[row].start
                - rows[row - 1].start - rows[row - 1].height;
    }
    FlexOrderPlan order = {0};
    if (!flex_order_plan_build(&order, context, node, style)) return true;
    flex_plan_recall_generated(context, node, style, &order);
    const uint8_t *placed = (const uint8_t *) (rows + count);
    size_t index = 0;
    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, node, style, &order);
    while (index < kept->items && flex_iterator_next(&iterator, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        int first = placed[index * 2u], last = placed[index * 2u + 1u];
        index++;
        LayoutNodeBox plain;
        const LayoutNodeBox *box = flex_item_flow_box(context, &item,
                                                      &plain);
        if (first >= count || last >= count || box == NULL) continue;
        int before = rows[last].start + rows[last].height - rows[first].start;
        int area = starts[last] + sizes[last] - starts[first];
        resolve_padding(context->sheet, &item.style, content_width);
        resolve_margin(context->sheet, &item.style, content_width);
        const ComputedStyle *s = &item.style;
        int margins = s->margin.top + s->margin.bottom;
        int dy = starts[first] - rows[first].start;
        AlignItems alignment = grid_item_alignment(context, style, &item);
        if (s->margin_top_auto || s->margin_bottom_auto)
            alignment = !s->margin_top_auto ? ALIGN_START
                : s->margin_bottom_auto ? ALIGN_CENTER : ALIGN_END;
        int old_free = before - box->height - margins;
        int new_free = area - box->height - margins;
        if (old_free < 0) old_free = 0;
        if (new_free < 0) new_free = 0;
        if (alignment == ALIGN_CENTER) dy += new_free / 2 - old_free / 2;
        else if (alignment == ALIGN_END) dy += new_free - old_free;
        if (dy != 0) translate_flex_item(context, &item, 0, dy);
        if (item.anonymous_text) continue;
        if (s->has_height && s->height_percent) {
            int width = box->width;
            layout_stretch_grid_item(context, &item,
                style_content_height(context->sheet, s, width, area)
                    + s->padding.top + s->padding.bottom
                    + s->border.top + s->border.bottom);
        } else if (!s->has_height && alignment == ALIGN_STRETCH) {
            layout_stretch_grid_item(context, &item, area - margins);
        }
    }
    flex_order_plan_destroy(&order);
    /* The items above may have moved the table, never this grid's rows. */
    for (int row = 0; row < count; row++) {
        rows[row].start = starts[row];
        rows[row].height = sizes[row];
    }
    return true;
}

bool layout_block_grid_section(LayoutContext *context,
                               const LayoutBlockFrame *frame)
{
    if (frame == NULL || !frame->grid) return true;
    lxb_dom_node_t *node = frame->node;
    ComputedStyle *style = frame->style;
    LayoutBlockScratch *scratch = frame->scratch;
    LineState *line = frame->line;
    PositionedBox *descendant_positioned_box =
        frame->descendant_positioned_box;
    int content_x = frame->content_x;
    int content_width = frame->content_width;
    int child_containing_height = frame->child_containing_height;
    int declared_content_height = frame->declared_content_height;
    bool definite_height = frame->definite_height;
    bool flex_track_space_definite = definite_height
        || frame->grid_minimum_block_size;
    bool replaced_content = frame->replaced_content;
    bool grid = frame->grid;
    const bool rtl = computed_style_direction_rtl(style);
    size_t grid_children = 0;
    size_t grid_positioned_children = 0;
    size_t grid_locked_children = 0;
    size_t grid_row_spanning_children = 0;
    const LayoutAssignedGridTracks *inherited_grid =
        context->assigned_grid_tracks.node == node
        ? &context->assigned_grid_tracks : NULL;
    bool inherited_grid_columns = inherited_grid != NULL
        && computed_style_grid_subgrid_columns(style)
        && inherited_grid->column_count != 0;
    bool inherited_grid_rows = inherited_grid != NULL
        && computed_style_grid_subgrid_rows(style)
        && inherited_grid->row_count != 0;
    int grid_column_gap = inherited_grid_columns
        && !computed_style_grid_column_gap_specified(style)
        ? inherited_grid->column_gap : style->gap;
    int grid_row_gap_base = inherited_grid_rows
        && !computed_style_grid_row_gap_specified(style)
        ? inherited_grid->row_gap : style->row_gap;
    int declared_grid_columns = inherited_grid_columns
        ? inherited_grid->column_count
        : (int) stylesheet_grid_track_count(
            context->sheet, style, false);
    int explicit_grid_columns = declared_grid_columns;
    int repeat_floor = 0;
    if (!inherited_grid_columns && declared_grid_columns == 0
        && style->grid_min_column_width > 0) {
        if (!style_length_resolve(context->sheet, style->grid_min_column_width,
                                  content_width, &repeat_floor) || repeat_floor < 1)
            repeat_floor = 0;
        else {
            explicit_grid_columns = (content_width + grid_column_gap)
                / (repeat_floor + grid_column_gap);
            if (explicit_grid_columns < 1) explicit_grid_columns = 1;
            if (explicit_grid_columns > GRID_TRACK_LIMIT)
                explicit_grid_columns = GRID_TRACK_LIMIT;
            declared_grid_columns = explicit_grid_columns;
        }
    }
    unsigned named_area_columns =
        stylesheet_grid_template_area_columns(context->sheet, style);
    if (!inherited_grid_columns
        && (unsigned) explicit_grid_columns < named_area_columns) {
        explicit_grid_columns = (int) named_area_columns;
    }
    int declared_grid_rows = inherited_grid_rows
        ? inherited_grid->row_count
        : (int) stylesheet_grid_track_count(
            context->sheet, style, true);
    int explicit_grid_rows = declared_grid_rows;
    unsigned named_area_rows =
        stylesheet_grid_template_area_rows(context->sheet, style);
    if (!inherited_grid_rows
        && (unsigned) explicit_grid_rows < named_area_rows) {
        explicit_grid_rows = (int) named_area_rows;
    }
    int grid_min_column = 0;
    int grid_max_column = explicit_grid_columns;
    int grid_min_row = 0;
    int grid_max_row = explicit_grid_rows;
    /* A single row of identical fixed implicit columns needs no occupancy
       or sizing storage beyond the existing table: further auto items can
       repeat its last track arithmetically. Other grids keep their bounded
       general-placement fallback. */
    bool repeat_fixed_columns = computed_style_grid_auto_flow_column(style)
        && explicit_grid_columns == 0 && explicit_grid_rows == 0
        && !inherited_grid_columns && !inherited_grid_rows
        && style->grid_auto_column_type == GRID_TRACK_FIXED
        && style->grid_auto_column_value > 0
        && style->grid_auto_column_second == 0
        && (style->justify_content == JUSTIFY_START
            || style->justify_content == JUSTIFY_STRETCH);
    if (grid && !replaced_content) {
        FlexItemIterator *iterator = &scratch->traversal.flex.iterator;
        FlatItem *item = &scratch->traversal.flex.item;
        flex_iterator_init(iterator, context, node, style, NULL);
        while (flex_iterator_next(iterator, item)) {
            grid_resolve_item_placement(
                context, node, style, &item->style);
            if (item->style.out_of_flow || item->style.fixed_position) {
                grid_positioned_children++;
                continue;
            }
            grid_children++;
            if (repeat_fixed_columns
                && (computed_style_grid_column_start(&item->style) != 0
                || computed_style_grid_column_end(&item->style) != 0
                || computed_style_grid_row_start(&item->style) != 0
                || computed_style_grid_row_end(&item->style) != 0
                || computed_style_grid_column_span(&item->style) > 1
                || computed_style_grid_row_span(&item->style) > 1)) {
                repeat_fixed_columns = false;
            }
            if (grid_item_locked_to_major_axis(&item->style, style)) {
                grid_locked_children++;
            }
            if (computed_style_grid_row_span(&item->style) > 1
                || computed_style_grid_row_end(&item->style) != 0) {
                grid_row_spanning_children++;
            }
            grid_axis_extent(
                computed_style_grid_column_start(&item->style),
                computed_style_grid_column_end(&item->style),
                computed_style_grid_column_span(&item->style),
                explicit_grid_columns, &grid_min_column, &grid_max_column);
            grid_axis_extent(
                computed_style_grid_row_start(&item->style),
                computed_style_grid_row_end(&item->style),
                computed_style_grid_row_span(&item->style),
                explicit_grid_rows, &grid_min_row, &grid_max_row);
        }
    }
    if (inherited_grid_columns) {
        grid_min_column = 0;
        grid_max_column = explicit_grid_columns;
    }
    if (inherited_grid_rows) {
        grid_min_row = 0;
        grid_max_row = explicit_grid_rows;
    }
    if (grid && (grid_children != 0 || grid_positioned_children != 0)
        && !replaced_content) {
        layout_flush_line(line);
        int columns = grid_max_column - grid_min_column;
        int grid_column_origin = -grid_min_column;
        int grid_row_origin = -grid_min_row;
        bool adaptive_columns = repeat_floor > 0;
        /* Column tracks that really exist. A grid whose only children are
           absolutely positioned has none, but layout still runs one
           placeholder column; an out-of-flow item must not take that
           zero-width placeholder as its grid area. */
        int track_columns = columns;
        if (columns < 1) columns = 1;
        int placement_rows = grid_max_row - grid_min_row;
        if (placement_rows < 1) placement_rows = 1;
        if (columns > GRID_TRACK_LIMIT) columns = GRID_TRACK_LIMIT;
        if (placement_rows > GRID_PLACEMENT_ROW_LIMIT) {
            placement_rows = GRID_PLACEMENT_ROW_LIMIT;
        }
        if (grid_column_origin >= columns) grid_column_origin = columns - 1;
        if (grid_row_origin >= placement_rows) {
            grid_row_origin = placement_rows - 1;
        }
        bool measure_columns = !inherited_grid_columns && !repeat_fixed_columns
            && grid_children != 0 && computed_style_grid_auto_flow_column(style);
        if (!measure_columns && !inherited_grid_columns
            && computed_style_grid_auto_flow_column(style)) {
            int flow_columns =
                ((int) grid_children + placement_rows - 1) / placement_rows;
            if (flow_columns > columns) columns = flow_columns;
        }
        if (columns > GRID_TRACK_LIMIT) columns = GRID_TRACK_LIMIT;
        bool collapse_empty = adaptive_columns && !computed_style_grid_auto_fill(style);
        int track_widths[GRID_TRACK_LIMIT] = {0};
        int track_floors[GRID_TRACK_LIMIT] = {0};
        int track_starts[GRID_TRACK_LIMIT] = {0};
        uint8_t track_types[GRID_TRACK_LIMIT] = {0};
        uint16_t track_values[GRID_TRACK_LIMIT] = {0};
        bool automatic_minimums[GRID_TRACK_LIMIT] = {false};
        FlexOrderPlan *grid_order = &scratch->row_order;
        *grid_order = (FlexOrderPlan) {0};
        if (!flex_order_plan_build(grid_order, context, node, style)) {
            return false;
        }
        GridPlacementState placement_template;
        grid_placement_init(&placement_template,
            measure_columns ? GRID_TRACK_LIMIT : columns, placement_rows, style);
        placement_template.explicit_columns = (uint8_t) explicit_grid_columns;
        placement_template.explicit_rows = (uint8_t) explicit_grid_rows;
        placement_template.column_origin = (uint8_t) grid_column_origin;
        placement_template.row_origin = (uint8_t) grid_row_origin;
        placement_template.inherited_columns = inherited_grid_columns;
        placement_template.inherited_rows = inherited_grid_rows;
        if (grid_locked_children != 0
            && !grid_placement_reserve(
                   &placement_template, context, node, style, grid_order,
                   grid_resolve_item_placement,
                   &scratch->traversal.flex.iterator,
                   &scratch->traversal.flex.item)) {
            flex_order_plan_destroy(grid_order);
            return false;
        }
        uint32_t occupied_columns = 0;
        if (collapse_empty || measure_columns) {
            GridPlacementState probe = placement_template;
            FlexItemIterator *it = &scratch->traversal.flex.iterator;
            FlatItem *item = &scratch->traversal.flex.item;
            flex_iterator_init(it, context, node, style, grid_order);
            while (flex_iterator_next(it, item)) {
                grid_resolve_item_placement(context, node, style, &item->style);
                if (item->style.out_of_flow || item->style.fixed_position) continue;
                GridItemPlacement area;
                (void) grid_place_item(&probe, &item->style, &area);
                int past = area.column + area.column_span;
                if (measure_columns && past > columns) columns = past;
                occupied_columns |= ((UINT32_C(1) << area.column_span) - 1u)
                    << area.column;
            }
            placement_template.columns = (uint8_t) columns;
            if (measure_columns) track_columns = columns;
        }
        uint32_t collapsed = collapse_empty
            ? (((UINT32_C(1) << declared_grid_columns) - 1u) << grid_column_origin)
                & ~occupied_columns & ((UINT32_C(1) << columns) - 1u) : 0;
        int visible_columns = columns;
        for (uint32_t bits = collapsed; bits; bits &= bits - 1u) visible_columns--;
        if (visible_columns < 1) visible_columns = 1;
        int available = content_width - grid_column_gap * (visible_columns - 1);
        if (available < 0) available = 0;
        unsigned flex_weight = 0;
        for (int column = 0; column < columns; column++) {
            if (collapsed & (UINT32_C(1) << column)) {
                track_types[column] = GRID_TRACK_FIXED;
                continue;
            }
            int explicit_column = column - grid_column_origin;
            bool repeat = adaptive_columns && explicit_column >= 0
                && explicit_column < declared_grid_columns;
            /*
             * grid-template-areas can enlarge the explicit grid beyond the
             * tracks named by grid-template-columns. Those extra tracks are
             * explicit for line placement, but grid-auto-columns supplies
             * their sizing function just as it does for ordinary implicit
             * tracks.
             */
            bool auto_sized_column = !repeat
                && (explicit_column < 0
                    || explicit_column >= declared_grid_columns);
            uint16_t implicit_column_second =
                !inherited_grid_columns
                ? style->grid_auto_column_second : 0;
            int auto_column_index = explicit_column < 0
                ? explicit_column
                : explicit_column - declared_grid_columns;
            bool use_second_implicit_column =
                auto_sized_column && implicit_column_second != 0
                && (auto_column_index & 1) != 0;
            uint8_t type = repeat
                ? (computed_style_grid_repeats_fixed(style)
                   ? GRID_TRACK_FIXED : GRID_TRACK_FLEX)
                : (use_second_implicit_column
                   ? grid_auto_second_type(implicit_column_second)
                   : (auto_sized_column
                   ? style->grid_auto_column_type
                   : stylesheet_grid_track_type(
                       context->sheet, style, false,
                       (unsigned) explicit_column)));
            unsigned value = repeat
                ? (type == GRID_TRACK_FIXED ? (unsigned) repeat_floor : 1000u)
                : (use_second_implicit_column
                   ? grid_auto_second_value(implicit_column_second)
                   : (auto_sized_column
                      ? style->grid_auto_column_value
                      : stylesheet_grid_track_value(
                          context->sheet, style, false,
                          (unsigned) explicit_column)));
            int minimum = repeat ? repeat_floor
                          : (auto_sized_column ? 0
                             : grid_track_used_minimum(
                                 context->sheet, style, false,
                                 (unsigned) explicit_column, content_width));
            if (inherited_grid_columns && explicit_column >= 0
                && explicit_column < inherited_grid->column_count) {
                type = GRID_TRACK_FIXED;
                value = (unsigned) grid_subgrid_track_size(
                    inherited_grid->column_widths[explicit_column],
                    inherited_grid->column_gap, grid_column_gap,
                    (unsigned) explicit_column,
                    inherited_grid->column_count);
                int edge_inset = 0;
                if (explicit_column == 0) {
                    edge_inset += style->padding.left
                                  + style->border.left;
                }
                if (explicit_column + 1
                    == inherited_grid->column_count) {
                    edge_inset += style->padding.right
                                  + style->border.right;
                }
                if ((unsigned) edge_inset >= value) value = 1;
                else value -= (unsigned) edge_inset;
                minimum = (int) value;
            }
            track_types[column] = type;
            /* minmax(<floor>, <length>) starts at its floor and grows
               toward the length only as far as there is room. */
            bool bounded = !repeat && !auto_sized_column
                && !inherited_grid_columns
                && (type == GRID_TRACK_PERCENT || type == GRID_TRACK_FIXED)
                && stylesheet_grid_track_bounded(
                    context->sheet, style, false, (unsigned) explicit_column);
            automatic_minimums[column] = (type == GRID_TRACK_FLEX || bounded)
                && !repeat && !auto_sized_column
                && !inherited_grid_columns
                && stylesheet_grid_track_automatic_minimum(
                    context->sheet, style, false, (unsigned) explicit_column);
            track_values[column] = value > UINT16_MAX
                ? UINT16_MAX : (uint16_t) value;
            track_floors[column] = minimum;
            if (type == GRID_TRACK_FIXED) {
                track_widths[column] = (int) value;
                if (track_widths[column] < minimum) track_widths[column] = minimum;
                if (!bounded) track_floors[column] = track_widths[column];
            } else if (type == GRID_TRACK_PERCENT) {
                track_widths[column] = tilefinch_mul_div_int(
                    content_width, (int) value, 10000);
                if (track_widths[column] < minimum) track_widths[column] = minimum;
                if (!bounded) track_floors[column] = track_widths[column];
            } else if (type == GRID_TRACK_FLEX) {
                track_widths[column] = value == 0 ? minimum : 0;
                flex_weight += value;
            }
            if (type != GRID_TRACK_FLEX
                && track_widths[column] < track_floors[column]) {
                track_widths[column] = track_floors[column];
            }
        }
        GridPlacementState measured_placement = placement_template;
        /* Every placement pass replays the same sequence, so the rows this
           one reaches are the rows layout below must size. */
        int measured_rows = placement_rows;
        FlexItemIterator *measurement =
            &scratch->traversal.flex.iterator;
        FlatItem *measured_item = &scratch->traversal.flex.item;
        flex_iterator_init(measurement, context, node, style, grid_order);
        GridSpanOrder spans = {.current = 1};
        while (flex_iterator_next(measurement, measured_item)
               || grid_next_span_pass(
                   &spans, context, node, style, grid_order,
                   &placement_template, &measured_placement, measurement,
                   measured_item)) {
            grid_resolve_item_placement(
                context, node, style, &measured_item->style);
            if (measured_item->style.out_of_flow
                || measured_item->style.fixed_position) continue;
            GridItemPlacement item_placement;
            (void) grid_place_item(
                &measured_placement, &measured_item->style,
                &item_placement);
            if (item_placement.row + item_placement.row_span
                > measured_rows) {
                measured_rows = item_placement.row + item_placement.row_span;
            }
            int item_start = item_placement.column;
            int item_span = item_placement.column_span;
            if (!grid_span_is_due(&spans, item_start, item_span, track_types))
                continue;
            if (!measured_item->anonymous_text
                && measured_item->generated_pseudo == PSEUDO_NONE
                && computed_style_grid_subgrid_columns(
                    &measured_item->style)) {
                int local_minimums[GRID_TRACK_LIMIT] = {0};
                int local_maximums[GRID_TRACK_LIMIT] = {0};
                int local_rows = computed_style_grid_subgrid_rows(
                    &measured_item->style)
                    ? item_placement.row_span
                    : (int) stylesheet_grid_track_count(
                        context->sheet, &measured_item->style, true);
                if (!intrinsic_grid_subgrid_column_requirements(
                        context, measured_item->node,
                        &measured_item->style, item_span, local_rows,
                        available, local_minimums, local_maximums)) {
                    flex_order_plan_destroy(grid_order);
                    return false;
                }
                ComputedStyle resolved_subgrid = measured_item->style;
                resolve_padding(
                    context->sheet, &resolved_subgrid, available);
                resolve_margin(
                    context->sheet, &resolved_subgrid, available);
                int local_gap = computed_style_resolve_gap(
                    resolved_subgrid.gap, available);
                int difference = grid_column_gap - local_gap;
                int before = difference / 2;
                int after = difference - before;
                int required_floors[GRID_TRACK_LIMIT] = {0};
                int required_preferred[GRID_TRACK_LIMIT] = {0};
                for (int offset = 0; offset < item_span; offset++) {
                    int column = item_start + offset;
                    if (column < 0 || column >= columns
                        || track_types[column] == GRID_TRACK_FIXED
                        || track_types[column] == GRID_TRACK_PERCENT) {
                        continue;
                    }
                    int adjustment = 0;
                    if (offset != 0) adjustment += after;
                    if (offset + 1 < item_span) adjustment += before;
                    int edge = 0;
                    if (offset == 0) {
                        edge += resolved_subgrid.padding.left
                                + resolved_subgrid.border.left
                                + resolved_subgrid.margin.left;
                    }
                    if (offset + 1 == item_span) {
                        edge += resolved_subgrid.padding.right
                                + resolved_subgrid.border.right
                                + resolved_subgrid.margin.right;
                    }
                    int floor = local_minimums[offset]
                                - adjustment + edge;
                    int preferred = local_maximums[offset]
                                    - adjustment + edge;
                    if (floor < 0) floor = 0;
                    if (preferred < floor) preferred = floor;
                    required_floors[offset] = floor;
                    required_preferred[offset] = preferred;
                }
                /*
                 * Intrinsic text advances are retained in 26.6 but each
                 * local track arrives here as an integer ceiling.  With a
                 * changed subgrid gutter, summing those independent ceilings
                 * biases the leading edge by one pixel per internal line.
                 * Reconcile the fixed total in source order so the parent
                 * and subgrid gutter centers remain aligned.
                 */
                if (local_gap != grid_column_gap && item_span > 1) {
                    for (int offset = 1; offset < item_span; offset++) {
                        if (required_floors[0] > 0) {
                            required_floors[0]--;
                            required_floors[offset]++;
                        }
                        if (required_preferred[0] > 0) {
                            required_preferred[0]--;
                            required_preferred[offset]++;
                        }
                    }
                }
                for (int offset = 0; offset < item_span; offset++) {
                    int column = item_start + offset;
                    if (column < 0 || column >= columns
                        || track_types[column] == GRID_TRACK_FIXED
                        || track_types[column] == GRID_TRACK_PERCENT) {
                        continue;
                    }
                    int floor = required_floors[offset];
                    int preferred = required_preferred[offset];
                    if (floor > track_floors[column]) {
                        track_floors[column] = floor;
                    }
                    if (track_types[column] == GRID_TRACK_AUTO
                        && preferred > track_widths[column]) {
                        track_widths[column] = preferred;
                    }
                }
                continue;
            }
            int intrinsic_tracks = 0;
            int flexible_minimum_tracks = 0;
            int minimum_occupied =
                grid_column_gap * (item_span - 1);
            for (int offset = 0; offset < item_span; offset++) {
                int column = item_start + offset;
                if (track_types[column] == GRID_TRACK_AUTO) {
                    intrinsic_tracks++;
                    minimum_occupied += track_floors[column];
                } else {
                    if (automatic_minimums[column]) flexible_minimum_tracks++;
                    /* A fixed track's floor is its size; a bounded one's is
                       all its items can count on. */
                    minimum_occupied += track_floors[column];
                }
            }
            /* An automatic item minimum also contributes to a single
               minmax(auto, fr) track, except for scrollable items. */
            if (intrinsic_tracks > 0 || (flexible_minimum_tracks > 0
                && (!measured_item->style.min_width_auto || item_span == 1))) {
                int preferred = intrinsic_tracks > 0 && !spans.flexible
                    ? intrinsic_item_width(context, measured_item, available,
                                           false) : 0;
                int floor = grid_item_minimum_contribution(
                    context, measured_item, available,
                    item_start, item_span, track_types);
                /* A min-content track holds the item's min-content size. A
                   smaller minimum of the item's own does not shrink it. */
                if (item_span == 1
                    && track_types[item_start] == GRID_TRACK_AUTO
                    && track_values[item_start]
                           == GRID_TRACK_MIN_CONTENT_VALUE) {
                    int content = intrinsic_item_width(
                        context, measured_item, available, true);
                    if (content > floor) floor = content;
                }
                grid_distribute_intrinsic_extra(
                    item_start, item_span,
                    floor > minimum_occupied
                        ? floor - minimum_occupied : 0,
                    false, spans.flexible, track_types, track_values,
                    automatic_minimums, track_floors);
                for (int offset = 0; offset < item_span; offset++) {
                    int column = item_start + offset;
                    if (track_types[column] != GRID_TRACK_AUTO) continue;
                    if (track_widths[column] < track_floors[column]) {
                        track_widths[column] = track_floors[column];
                    }
                }
                int preferred_occupied =
                    grid_column_gap * (item_span - 1);
                for (int offset = 0; offset < item_span; offset++) {
                    preferred_occupied +=
                        track_widths[item_start + offset];
                }
                grid_distribute_intrinsic_extra(
                    item_start, item_span,
                    preferred > preferred_occupied
                        ? preferred - preferred_occupied : 0,
                    true, false, track_types, track_values,
                    automatic_minimums, track_widths);
                for (int offset = 0; offset < item_span; offset++) {
                    int column = item_start + offset;
                    if (track_types[column] == GRID_TRACK_AUTO
                        && track_values[column]
                           == GRID_TRACK_MAX_CONTENT_VALUE
                        && track_floors[column] < track_widths[column]) {
                        track_floors[column] = track_widths[column];
                    }
                }
            }
        }
        int occupied = 0, flexible_floors = 0;
        for (int column = 0; column < columns; column++) {
            if (track_widths[column] < 0) track_widths[column] = 0;
            if (track_floors[column] < 0) track_floors[column] = 0;
            if (track_types[column] != GRID_TRACK_FLEX
                && track_floors[column] > track_widths[column]) {
                /* A specified min-width contributes to an automatic track's
                   base size even when it exceeds the item's max-content
                   text width.  Shrinking the floor to max-content lets the
                   item overflow a centered track and visibly shifts it. */
                track_widths[column] = track_floors[column];
            }
            occupied += track_widths[column];
            if (track_types[column] == GRID_TRACK_FLEX
                && track_floors[column] > track_widths[column])
                flexible_floors += track_floors[column] - track_widths[column];
        }
        if (occupied + flexible_floors > available)
            occupied = grid_fit_tracks(track_widths, track_floors, track_types,
                                       columns, available - flexible_floors);
        int remaining = available - occupied;
        if (flex_weight != 0) {
            grid_share_fraction_tracks(track_widths, track_floors, track_types,
                                       track_values, columns, remaining);
        } else if (remaining > 0
                   && (style->justify_content == JUSTIFY_STRETCH
                       /* The initial "normal" behaves as stretch for grid
                          (CSS Box Alignment 5.1): auto tracks fill the
                          container. Without it a grid's single auto column
                          shrank to its content (ChatGPT's 456px composer
                          column rendered 328px wide). */
                       || style->justify_content == JUSTIFY_START)) {
            int automatic = 0;
            for (int column = 0; column < columns; column++) {
                if (grid_track_stretches(
                        track_types[column], track_values[column])) {
                    automatic++;
                }
            }
            if (automatic > 0) {
                int each = remaining / automatic;
                int remainder = remaining - each * automatic;
                for (int column = 0; column < columns; column++) {
                    if (!grid_track_stretches(
                            track_types[column], track_values[column])) {
                        continue;
                    }
                    track_widths[column] += each;
                    if (remainder > 0) {
                        track_widths[column]++;
                        remainder--;
                    }
                }
            }
        }
        int final_occupied = 0;
        for (int column = 0; column < columns; column++) {
            final_occupied += track_widths[column];
        }
        int free_space = available - final_occupied;
        int distributed_gap = grid_column_gap;
        JustifyContent justify = style_align_content_in_axis(style->justify_content, false);
        justify = style_align_content_for_space(justify, free_space);
        if (justify == JUSTIFY_LEFT) justify = rtl ? JUSTIFY_END : JUSTIFY_START;
        if (justify == JUSTIFY_RIGHT) justify = rtl ? JUSTIFY_START : JUSTIFY_END;
        int leading_space = 0;
        if (!inherited_grid_columns)
            leading_space = layout_content_offset(justify, free_space,
                                                  visible_columns, &distributed_gap);
        int track_cursor = rtl ? content_x + content_width - leading_space
                               : content_x + leading_space;
        int seen_columns = 0;
        for (int column = 0; column < columns; column++) {
            /* An authored 0px or 0fr track stays empty: Guardian's grids
               bracket their content with `0px` edge tracks. */
            if (track_widths[column] < 1
                && !((track_types[column] == GRID_TRACK_FLEX
                      || track_types[column] == GRID_TRACK_FIXED)
                     && track_values[column] == 0)) {
                track_widths[column] = 1;
            }
            if (collapsed & (UINT32_C(1) << column)) {
                track_starts[column] = track_cursor;
                continue;
            }
            if (seen_columns++) track_cursor += rtl ? -distributed_gap : distributed_gap;
            if (rtl) {
                track_starts[column] = track_cursor - track_widths[column];
                track_cursor = track_starts[column];
            } else {
                track_starts[column] = track_cursor;
                track_cursor += track_widths[column];
            }
        }
        layout_record_grid_columns(context->layout, node, track_widths,
                                   (unsigned) columns,
                                   (unsigned) grid_column_origin);
        /* Grids of up to 64 rows size them on the stack. A longer one (a
           feed or card list) gets one Budget-charged table for its row
           sizes and positions; if that is refused, placement keeps to the
           64-row window and later items share its last cell as before. */
        int row_track_stack[GRID_PLACEMENT_ROW_LIMIT] = {0};
        int row_start_stack[GRID_PLACEMENT_ROW_LIMIT];
        int row_extent_stack[GRID_PLACEMENT_ROW_LIMIT];
        int *row_track_heights = row_track_stack;
        int *row_starts = row_start_stack;
        int *row_extents = row_extent_stack;
        int row_capacity = GRID_PLACEMENT_ROW_LIMIT;
        int *row_tables = NULL;
        if (measured_rows > GRID_PLACEMENT_ROW_LIMIT) {
            row_tables = budget_calloc(context->layout->budget,
                                       (size_t) measured_rows * 3u,
                                       sizeof(*row_tables));
            if (row_tables != NULL) {
                row_capacity = measured_rows;
                row_track_heights = row_tables;
                row_starts = row_tables + measured_rows;
                row_extents = row_starts + measured_rows;
            } else {
                placement_template.row_limit = GRID_PLACEMENT_ROW_LIMIT;
            }
        }
        unsigned explicit_rows = (unsigned) explicit_grid_rows;
        int uniform_row_height = 0;
        if (!inherited_grid_rows && explicit_rows != 0) {
            uint8_t first_type = stylesheet_grid_track_type(
                context->sheet, style, true, 0);
            unsigned first_value = stylesheet_grid_track_value(
                context->sheet, style, true, 0);
            bool uniform = first_type == GRID_TRACK_FIXED && first_value != 0;
            for (unsigned row = 0; uniform && row < explicit_rows; row++) {
                uniform = stylesheet_grid_track_type(
                              context->sheet, style, true, row)
                              == GRID_TRACK_FIXED
                    && stylesheet_grid_track_value(
                           context->sheet, style, true, row) == first_value
                    && stylesheet_grid_track_minimum(
                           context->sheet, style, true, row) <= first_value;
            }
            if (uniform) uniform_row_height = (int) first_value;
        }
        uint16_t second_implicit_row =
            !inherited_grid_rows ? style->grid_auto_row_second : 0;
        if (!inherited_grid_rows && !flex_track_space_definite
            && placement_rows == explicit_grid_rows && grid_row_origin == 0)
            grid_seed_indefinite_fraction_rows(
                context, node, style, grid_order, &placement_template,
                explicit_grid_rows, content_width, grid_row_gap_base,
                row_track_heights);
        if (inherited_grid_rows) {
            for (unsigned row = 0;
                 row < explicit_rows
                 && row < LAYOUT_ASSIGNED_GRID_TRACK_LIMIT; row++) {
                int inherited_height = inherited_grid->row_heights[row];
                if (inherited_height <= 0) {
                    /*
                     * An unresolved automatic parent row stays indefinite
                     * during the subgrid's child layout.  Coercing it to one
                     * pixel makes stretch replace the descendant's natural
                     * height; preserving zero lets the ordinary row extent
                     * feed that natural contribution back to the parent.
                     */
                    row_track_heights[row] = 0;
                    continue;
                }
                row_track_heights[row] = grid_subgrid_track_size(
                    inherited_height, inherited_grid->row_gap,
                    grid_row_gap_base, row, explicit_rows);
                int edge_inset = 0;
                if (row == 0) {
                    edge_inset += style->padding.top + style->border.top;
                }
                if (row + 1u == explicit_rows) {
                    edge_inset += style->padding.bottom
                                  + style->border.bottom;
                }
                if (row_track_heights[row] <= edge_inset) {
                    row_track_heights[row] = 1;
                } else {
                    row_track_heights[row] -= edge_inset;
                }
            }
        } else if (uniform_row_height == 0) {
            int row_available = declared_content_height
                - grid_row_gap_base * ((int) explicit_rows - 1);
            if (row_available < 0) row_available = 0;
            int fixed_space = 0;
            bool flex_rows = false;
            uint16_t row_weights[GRID_PLACEMENT_ROW_LIMIT];
            for (unsigned row = 0; row < explicit_rows; row++) {
                uint8_t type = GRID_TRACK_AUTO;
                unsigned value = 0;
                grid_defined_row_track(
                    context->sheet, style, row,
                    (unsigned) declared_grid_rows,
                    second_implicit_row, &type, &value);
                int minimum = grid_track_used_minimum(context->sheet, style, true,
                    row, definite_height ? declared_content_height : 0);
                row_weights[row] = type == GRID_TRACK_FLEX ? (uint16_t) value : 0;
                int used = minimum;
                if (type == GRID_TRACK_FIXED) {
                    if ((int) value > used) used = (int) value;
                } else if (type == GRID_TRACK_PERCENT
                           && definite_height) {
                    int percent = tilefinch_mul_div_int(
                        declared_content_height, (int) value, 10000);
                    if (percent > used) used = percent;
                }
                if (row_track_heights[row] < used || type != GRID_TRACK_FLEX)
                    row_track_heights[row] = used;
                if (row_weights[row]) flex_rows = true;
                else fixed_space += used;
            }
            if (flex_track_space_definite && flex_rows != 0) {
                grid_seed_definite_auto_row_contributions(
                    context, node, style, scratch, grid_order,
                    &placement_template, grid_row_origin, explicit_grid_rows, declared_grid_rows,
                    second_implicit_row, content_width,
                    definite_height ? declared_content_height : 0,
                    &(GridColumnGeometry) {
                        .starts = track_starts, .widths = track_widths,
                        .gap = distributed_gap, .rtl = rtl, .top = line->y,
                        .available = row_available,
                        .positioned_box = descendant_positioned_box
                    }, row_track_heights, &fixed_space);
            }
            if (flex_track_space_definite && flex_rows)
                grid_share_fraction_tracks(row_track_heights, row_track_heights, NULL,
                    row_weights, (int) explicit_rows, row_available - fixed_space);
        }
        /* placement_rows is structurally capped at 64. Keep a complete
           snapshot because the remapping loop below may overwrite an entry
           before a shifted explicit row reads it. The former eight-entry
           cache indexed past its stack object on a ninth mixed-size row. */
        int explicit_row_heights[GRID_PLACEMENT_ROW_LIMIT] = {0};
        for (int row = 0; row < explicit_grid_rows
                          && row < GRID_PLACEMENT_ROW_LIMIT; row++) {
            explicit_row_heights[row] = uniform_row_height > 0
                ? uniform_row_height : row_track_heights[row];
        }
        for (int row = 0; row < placement_rows; row++) {
            int explicit_row = row - grid_row_origin;
            if (explicit_row >= 0
                && explicit_row < explicit_grid_rows
                && explicit_row < GRID_PLACEMENT_ROW_LIMIT) {
                if (uniform_row_height > 0) {
                    row_track_heights[row] = uniform_row_height;
                } else {
                    row_track_heights[row] =
                        explicit_row_heights[explicit_row];
                }
                continue;
            }
            int implicit = explicit_row < 0
                ? explicit_row : explicit_row - explicit_grid_rows;
            row_track_heights[row] = grid_implicit_fixed_row_height(
                style, second_implicit_row, implicit,
                definite_height ? declared_content_height : 0);
        }
        int grid_row_gap = grid_row_gap_base;
        int row_leading_space = 0;
        if (!inherited_grid_rows
            && flex_track_space_definite && placement_rows > 0) {
            int occupied_rows = grid_row_gap * (placement_rows - 1);
            for (int row = 0; row < placement_rows; row++) {
                occupied_rows += row_track_heights[row];
            }
            int row_free_space = declared_content_height - occupied_rows;
            row_leading_space = layout_content_offset(
                style_align_content_in_axis(style->align_content, false),
                row_free_space, placement_rows, &grid_row_gap);
        }
        for (int row = 0; row < row_capacity; row++) {
            row_starts[row] = -1;
            row_extents[row] = -1;
        }
        row_starts[0] = layout_add_coordinate(
            line->y, row_leading_space);
        row_extents[0] = layout_add_coordinate(
            row_starts[0], row_track_heights[0]);
        int initialized_rows = 1;
        int initially_known_rows =
            grid_row_origin + explicit_grid_rows;
        if (initially_known_rows > placement_rows) {
            initially_known_rows = placement_rows;
        }
        while (initialized_rows < initially_known_rows) {
            int previous = initialized_rows - 1;
            row_starts[initialized_rows] = layout_add_coordinate(
                row_extents[previous], grid_row_gap);
            row_extents[initialized_rows] = layout_add_coordinate(
                row_starts[initialized_rows],
                row_track_heights[initialized_rows]);
            initialized_rows++;
        }
        int grid_content_top = line->y;
        GridPlacementState placement_state = placement_template;
        int sized_rows = placement_rows;
        size_t in_flow_commands = context->layout->count;
        size_t in_flow_links = context->layout->link_count;
        size_t in_flow_controls = context->layout->control_count;
        size_t in_flow_boxes = context->layout->node_box_count;
        FlexItemIterator *iterator = &scratch->traversal.flex.iterator;
        FlatItem *item = &scratch->traversal.flex.item;
        /* Latest row that already holds a laid-out item: rows after it can
           still move down when an earlier fr row grows to its content. */
        int laid_out_row = -1;
        GridLaidItems laid = {0};
        if ((grid_locked_children != 0 || grid_row_spanning_children != 0)
            && grid_children > 1
            && grid_children <= SIZE_MAX / sizeof(GridLaidItem)) {
            /* Transient and optional: without it an out-of-order row only
               loses the ability to push already laid-out later rows. */
            laid.items = budget_calloc(context->layout->budget,
                                       grid_children, sizeof(*laid.items));
            if (laid.items != NULL) laid.capacity = grid_children;
        }
        GridReshareItem reshare_items[GRID_RESHARE_ITEM_LIMIT];
        size_t reshare_count = 0;
        /* Content-sized rows reach their final height only after every
           item has been laid out. Defer end/center alignment for single
           rows as well as spanning areas (CSS Grid 10.4). Bounded: further
           items retain their initial placement. */
        GridSpanAlignItem span_align[GRID_SPAN_ALIGN_LIMIT];
        size_t span_align_count = 0;
        GridSpanGrowItem span_grow[GRID_SPAN_GROW_LIMIT];
        size_t span_grow_count = 0;
        bool reshare_possible = !inherited_grid_rows
            && flex_track_space_definite;
        size_t repeated_columns = 0;
        bool cut_before = context->preview_truncated;
        bool own_cut = false;
        flex_iterator_init(iterator, context, node, style, grid_order);
        while (flex_iterator_next(iterator, item)) {
            grid_resolve_item_placement(
                context, node, style, &item->style);
            if (item->style.out_of_flow || item->style.fixed_position) {
                continue;
            }
            GridItemPlacement item_placement;
            bool placed = grid_place_item(
                &placement_state, &item->style, &item_placement);
            bool repeat_column = !placed && repeat_fixed_columns;
            if (repeat_column) {
                item_placement.row = 0;
                repeated_columns++;
            }
            if (item_placement.row + item_placement.row_span
                > row_capacity) {
                item_placement.row = (uint16_t) (
                    row_capacity - item_placement.row_span);
            }
            int grid_row = item_placement.row;
            /* Auto-placement adds rows past placement_rows as items
               arrive. Each takes its grid-auto-rows size, cycling through
               the track list (CSS Grid 7.6). An item that found no cell
               lands in the overflow cell at the last row instead; the rows
               it skips are not real tracks and stay empty. */
            if (placed) {
                for (int row = initialized_rows > placement_rows
                                   ? initialized_rows : placement_rows;
                     row < grid_row + item_placement.row_span
                     && row < row_capacity; row++) {
                    row_track_heights[row] = grid_implicit_fixed_row_height(
                        style, second_implicit_row,
                        row - grid_row_origin - explicit_grid_rows,
                        definite_height ? declared_content_height : 0);
                    sized_rows = row + 1;
                }
            }
            while (initialized_rows <= grid_row) {
                int previous = initialized_rows - 1;
                row_starts[initialized_rows] = layout_add_coordinate(
                    row_extents[previous], grid_row_gap);
                row_extents[initialized_rows] = layout_add_coordinate(
                    row_starts[initialized_rows],
                    row_track_heights[initialized_rows]);
                initialized_rows++;
            }
            int row_top = row_starts[grid_row];
            bool truncated_inside = context->preview_truncated;
            if (layout_preview_limit_reached(context, row_top)) {
                own_cut = !truncated_inside;
                break;
            }
            if (laid.items != NULL) {
                if (laid.count < laid.capacity) {
                    laid.items[laid.count++] = (GridLaidItem) {
                        .row = grid_row,
                        .command_start = context->layout->count,
                        .link_start = context->layout->link_count,
                        .control_start = context->layout->control_count,
                        .box_start = context->layout->node_box_count,
                        .node = item->node
                    };
                } else {
                    grid_laid_items_release(context, &laid);
                }
            }
            int column = item_placement.column;
            int column_span = item_placement.column_span;
            int assigned_cell_width =
                distributed_gap * (column_span - 1);
            for (int offset = 0; offset < column_span; offset++) {
                assigned_cell_width += track_widths[column + offset];
            }
            int child_x = track_starts[rtl ? column + column_span - 1 : column];
            if (repeat_column) {
                child_x = layout_clamp_coordinate((int64_t) child_x
                    + (rtl ? -(int64_t) repeated_columns : (int64_t) repeated_columns)
                        * ((int64_t) track_widths[column] + distributed_gap));
            }
            int child_bottom = row_top;
            if (item->anonymous_text) {
                GridReshareItem settled = {
                    .row = grid_row,
                    .command_start = context->layout->count,
                    .link_start = context->layout->link_count,
                    .control_start = context->layout->control_count,
                    .box_start = context->layout->node_box_count
                };
                AlignSelf justify = grid_item_justify_self(style,
                                                           &item->style);
                int text_width = assigned_cell_width;
                if (justify != ALIGN_SELF_STRETCH) {
                    text_width = intrinsic_item_width(
                        context, item, assigned_cell_width, false);
                    int free_space = assigned_cell_width - text_width;
                    if (justify == ALIGN_SELF_CENTER) child_x += free_space / 2;
                    else if ((justify == ALIGN_SELF_END) != rtl)
                        child_x += free_space;
                }
                AlignItems alignment = flex_item_alignment(style,
                                                           &item->style);
                if (layout_anonymous_text(context, item, node, child_x,
                                          row_top, text_width,
                                          &child_bottom)) {
                    if ((alignment == ALIGN_CENTER || alignment == ALIGN_END)
                        && span_align_count < GRID_SPAN_ALIGN_LIMIT)
                        span_align[span_align_count++] = (GridSpanAlignItem) {
                            .node = item->node, .row = grid_row,
                            .span = item_placement.row_span,
                            .height = child_bottom - row_top,
                            .center = alignment == ALIGN_CENTER
                        };
                    settled.alignment = alignment;
                    settled.extent = child_bottom - row_top;
                    reshare_possible = reshare_possible
                        && grid_reshare_note(reshare_items, &reshare_count,
                                             item_placement.row_span,
                                             &settled);
                } else {
                    grid_laid_items_release(context, &laid);
                    budget_free(context->layout->budget, row_tables);
                    flex_order_plan_destroy(grid_order);
                    return false;
                }
            } else {
                lxb_dom_node_t *saved_assigned_node =
                    context->assigned_grid_node;
                int saved_assigned_height = context->assigned_grid_height;
                bool saved_assigned_height_valid =
                    context->assigned_grid_height_valid;
                LayoutAssignedGridTracks saved_assigned_tracks =
                    context->assigned_grid_tracks;
                int assigned_cell_height = 0;
                bool definite_cell_height = true;
                size_t item_command_start = context->layout->count;
                size_t item_link_start = context->layout->link_count;
                size_t item_control_start = context->layout->control_count;
                size_t item_box_start = context->layout->node_box_count;
                AlignSelf item_justify_self =
                    grid_item_justify_self(style, &item->style);
                bool inline_auto_margin =
                    item->style.margin_left_auto
                    || item->style.margin_right_auto;
                int grid_child_width = grid_item_width(
                    context, item, item_justify_self, assigned_cell_width);
                for (int offset = 0;
                     offset < item_placement.row_span; offset++) {
                    int row = grid_row + offset;
                    if (row >= row_capacity) {
                        definite_cell_height = false;
                        break;
                    }
                    if (row_track_heights[row] == 0) {
                        uint8_t row_type;
                        unsigned row_value;
                        grid_row_track_type(context, style, row,
                            sized_rows, grid_row_origin, explicit_grid_rows,
                            declared_grid_rows, second_implicit_row,
                            &row_type, &row_value);
                        if (grid_row_can_grow_intrinsically(
                                row_type, row_value, definite_height)) {
                            definite_cell_height = false;
                            break;
                        }
                    }
                    assigned_cell_height += row_track_heights[row];
                    if (offset != 0) {
                        assigned_cell_height += grid_row_gap;
                    }
                }
                AlignItems item_alignment =
                    grid_item_alignment(context, style, item);
                bool block_auto_margin = item->style.margin_top_auto
                    || item->style.margin_bottom_auto;
                /* Auto margins absorb free space before self-alignment,
                   and keep the item from stretching in that axis. Carry
                   that choice through final fr sizing and span alignment. */
                if (block_auto_margin)
                    item_alignment = !item->style.margin_top_auto
                        ? ALIGN_START : item->style.margin_bottom_auto
                        ? ALIGN_CENTER : ALIGN_END;
                bool generated = item->generated_pseudo != PSEUDO_NONE;
                if (!generated
                    && (computed_style_grid_subgrid_columns(&item->style)
                        || computed_style_grid_subgrid_rows(&item->style))) {
                    LayoutAssignedGridTracks assigned = {0};
                    assigned.node = item->node;
                    if (computed_style_grid_subgrid_columns(&item->style)) {
                        assigned.column_count =
                            (uint8_t) column_span;
                        assigned.column_gap = distributed_gap;
                        int local_minimums[GRID_TRACK_LIMIT] = {0};
                        int local_maximums[GRID_TRACK_LIMIT] = {0};
                        int local_rows =
                            computed_style_grid_subgrid_rows(&item->style)
                            ? item_placement.row_span
                            : (int) stylesheet_grid_track_count(
                                context->sheet, &item->style, true);
                        if (!intrinsic_grid_subgrid_column_requirements(
                                context, item->node, &item->style,
                                column_span, local_rows,
                                assigned_cell_width,
                                local_minimums, local_maximums)) {
                            grid_laid_items_release(context, &laid);
                            budget_free(context->layout->budget, row_tables);
                            flex_order_plan_destroy(grid_order);
                            return false;
                        }
                        ComputedStyle resolved_subgrid = item->style;
                        resolve_padding(
                            context->sheet, &resolved_subgrid,
                            assigned_cell_width);
                        int local_gap = computed_style_resolve_gap(
                            resolved_subgrid.gap, assigned_cell_width);
                        int difference = distributed_gap - local_gap;
                        int before = difference / 2;
                        int after = difference - before;
                        int candidate_widths[GRID_TRACK_LIMIT] = {0};
                        int candidate_total =
                            distributed_gap * (column_span - 1);
                        for (int offset = 0;
                             offset < column_span
                             && offset
                                < LAYOUT_ASSIGNED_GRID_TRACK_LIMIT;
                             offset++) {
                            int adjustment = 0;
                            if (offset != 0) adjustment += after;
                            if (offset + 1 < column_span) {
                                adjustment += before;
                            }
                            int edge = 0;
                            if (offset == 0) {
                                edge += resolved_subgrid.padding.left
                                        + resolved_subgrid.border.left;
                            }
                            if (offset + 1 == column_span) {
                                edge += resolved_subgrid.padding.right
                                        + resolved_subgrid.border.right;
                            }
                            int intrinsic_width =
                                local_maximums[offset] - adjustment + edge;
                            bool parent_track_is_intrinsic =
                                track_types[column + offset]
                                    == GRID_TRACK_AUTO
                                || track_types[column + offset]
                                    == GRID_TRACK_FLEX;
                            candidate_widths[offset] =
                                parent_track_is_intrinsic
                                && intrinsic_width > 0
                                    ? intrinsic_width
                                    : track_widths[column + offset];
                            candidate_total += candidate_widths[offset];
                        }
                        /*
                         * When the parent area is exactly the descendant's
                         * intrinsic total, retain the local per-track
                         * rounding that produced that total.  Parent track
                         * sizing has already reconciled the sum, but integer
                         * distribution can otherwise move a pixel across a
                         * changed subgrid gutter.  A larger fixed or
                         * stretched parent area continues to inherit the
                         * parent's settled tracks verbatim.
                         */
                        bool reconcile_intrinsic_rounding =
                            candidate_total == assigned_cell_width;
                        for (int offset = 0;
                             offset < column_span
                             && offset
                                < LAYOUT_ASSIGNED_GRID_TRACK_LIMIT;
                             offset++) {
                            assigned.column_widths[offset] =
                                reconcile_intrinsic_rounding
                                    ? candidate_widths[offset]
                                    : track_widths[column + offset];
                        }
                        for (int line_index = 0;
                             line_index <= column_span
                             && line_index <= GRID_TRACK_REPEAT_LIMIT;
                             line_index++) {
                            int parent_line =
                                column + line_index - grid_column_origin;
                            for (unsigned slot = 0;
                                 slot < STYLE_GRID_LINE_NAMES_PER_LINE;
                                 slot++) {
                                uint8_t name =
                                    parent_line < 0 ? 0
                                    : stylesheet_grid_track_line_name(
                                        context->sheet, style, false,
                                        (unsigned) parent_line, slot);
                                if (name == 0 && inherited_grid_columns
                                    && column + line_index
                                       <= inherited_grid->column_count) {
                                    name = inherited_grid
                                        ->column_line_names[
                                            column + line_index][slot];
                                }
                                assigned.column_line_names[
                                    line_index][slot] = name;
                            }
                        }
                    }
                    if (computed_style_grid_subgrid_rows(&item->style)) {
                        int row_span = item_placement.row_span;
                        if (row_span > LAYOUT_ASSIGNED_GRID_TRACK_LIMIT) {
                            row_span = LAYOUT_ASSIGNED_GRID_TRACK_LIMIT;
                        }
                        assigned.row_count = (uint8_t) row_span;
                        assigned.row_gap = grid_row_gap;
                        for (int offset = 0; offset < row_span; offset++) {
                            assigned.row_heights[offset] =
                                row_track_heights[grid_row + offset];
                        }
                        for (int line_index = 0;
                             line_index <= row_span
                             && line_index <= GRID_TRACK_REPEAT_LIMIT;
                             line_index++) {
                            int parent_line =
                                grid_row + line_index - grid_row_origin;
                            for (unsigned slot = 0;
                                 slot < STYLE_GRID_LINE_NAMES_PER_LINE;
                                 slot++) {
                                uint8_t name =
                                    parent_line < 0 ? 0
                                    : stylesheet_grid_track_line_name(
                                        context->sheet, style, true,
                                        (unsigned) parent_line, slot);
                                if (name == 0 && inherited_grid_rows
                                    && grid_row + line_index
                                       <= inherited_grid->row_count) {
                                    name = inherited_grid
                                        ->row_line_names[
                                            grid_row + line_index][slot];
                                }
                                assigned.row_line_names[
                                    line_index][slot] = name;
                            }
                        }
                    }
                    context->assigned_grid_tracks = assigned;
                }
                bool saved_assigned_minimum = context->assigned_grid_minimum;
                bool saved_assigned_definite = context->assigned_grid_definite;
                context->assigned_grid_minimum = false;
                if (definite_cell_height
                    && item_alignment == ALIGN_STRETCH) {
                    context->assigned_grid_node = item->node;
                    context->assigned_grid_height = assigned_cell_height;
                    context->assigned_grid_height_valid = true;
                    /* In a row that can still grow (a single-row fr item
                       with no laid-out item in a later row), let content
                       extend the stretched item so the row grows below. */
                    int stretch_explicit_row = grid_row - grid_row_origin;
                    uint8_t stretch_row_type = GRID_TRACK_AUTO;
                    unsigned stretch_row_value = 0;
                    if (stretch_explicit_row >= 0
                        && stretch_explicit_row < explicit_grid_rows) {
                        grid_defined_row_track(
                            context->sheet, style,
                            (unsigned) stretch_explicit_row,
                            (unsigned) declared_grid_rows,
                            second_implicit_row, &stretch_row_type,
                            &stretch_row_value);
                    }
                    context->assigned_grid_definite = definite_height;
                    context->assigned_grid_minimum =
                        (!definite_height
                         || (item->style.min_height_auto
                             && (!item->style.overflow_y_scroll
                                 || item->style.overflow_y_clip_only)
                             && stylesheet_grid_track_automatic_minimum(
                                    context->sheet, style, true,
                                    (unsigned) stretch_explicit_row)))
                        && stretch_row_type == GRID_TRACK_FLEX
                        && stretch_row_value != 0
                        && item_placement.row_span == 1
                        && laid_out_row <= grid_row;
                }
                /* The grid area is a grid item's containing block (CSS
                   Grid 9.1): with definite rows a percentage height inside
                   the item resolves against the area, not the whole grid.
                   MDN's play editor (`height:100%`) sits in a 1fr row of a
                   fixed-height grid and otherwise claimed the full grid. */
                bool child_ok = generated
                    ? layout_generated_area_item(context, item, child_x,
                        row_top, assigned_cell_width,
                        item_justify_self == ALIGN_SELF_STRETCH,
                        definite_cell_height
                            ? assigned_cell_height : child_containing_height,
                        &child_bottom)
                    : layout_block(
                    context, item->node, &item->parent_style,
                    child_x, row_top, grid_child_width,
                    definite_cell_height
                        ? assigned_cell_height : child_containing_height,
                    !item->style.has_width,
                    descendant_positioned_box, &child_bottom);
                context->assigned_grid_node = saved_assigned_node;
                context->assigned_grid_height = saved_assigned_height;
                context->assigned_grid_height_valid =
                    saved_assigned_height_valid;
                context->assigned_grid_minimum = saved_assigned_minimum;
                context->assigned_grid_definite = saved_assigned_definite;
                context->assigned_grid_tracks = saved_assigned_tracks;
                if (!child_ok) {
                    grid_laid_items_release(context, &laid);
                    budget_free(context->layout->budget, row_tables);
                    flex_order_plan_destroy(grid_order);
                    return false;
                }
                LayoutNodeBox plain, placed_plain;
                const LayoutNodeBox *item_box = flex_item_flow_box(
                    context, item, &plain);
                int item_dy = 0;
                if (item_box == NULL) reshare_possible = false;
                if (item_box != NULL) {
                    int dx = 0;
                    int dy = 0;
                    ComputedStyle aligned = item->style;
                    resolve_margin(context->sheet, &aligned, assigned_cell_width);
                    int inline_free = assigned_cell_width - item_box->width
                        - aligned.margin.left - aligned.margin.right;
                    if (inline_auto_margin) {
                        /* Only distribute the extra room beyond the block's
                           assigned width. Rebuilding x from the area origin
                           would undo relative offsets and transforms. */
                        if (inline_free > 0 && item->style.margin_left_auto) {
                            int used = inline_free - (assigned_cell_width - grid_child_width);
                            if (used < 0) used = 0;
                            dx = item->style.margin_right_auto
                                ? inline_free / 2 - used / 2 : inline_free - used;
                        }
                    } else if (inline_free > 0) {
                        /* start/end and the start fallback of stretch and
                           baseline follow the grid's inline direction. */
                        if (item_justify_self == ALIGN_SELF_CENTER) {
                            dx = inline_free / 2;
                        } else if ((item_justify_self == ALIGN_SELF_END) != rtl) {
                            dx = inline_free;
                        }
                    }
                    if (definite_cell_height) {
                        int block_free = assigned_cell_height - item_box->height
                            - aligned.margin.top - aligned.margin.bottom;
                        if (block_free > 0) {
                            if (item_alignment == ALIGN_CENTER) {
                                dy = block_free / 2;
                            } else if (item_alignment == ALIGN_END) {
                                dy = block_free;
                            }
                        }
                    }
                    if (generated && (dx != 0 || dy != 0)) {
                        translate_flex_item(context, item, dx, dy);
                        child_bottom = layout_add_coordinate(
                            child_bottom, dy);
                    } else if (dx != 0 || dy != 0) {
                        layout_translate_range(
                            context->layout, item_command_start,
                            item_link_start, item_control_start,
                            item_box_start, dx, dy, "grid-align",
                            item->node);
                        if (context->inset_anchored_count != 0)
                            layout_keep_anchored(context, item->node, false,
                                                 dx, dy);
                        child_bottom = layout_add_coordinate(
                            child_bottom, dy);
                    }
                    item_dy = dy;
                    if (!definite_cell_height
                        && (item_alignment == ALIGN_END
                            || item_alignment == ALIGN_CENTER)
                        && span_align_count < GRID_SPAN_ALIGN_LIMIT) {
                        /* The item is moved later without its style, so its
                           place there includes the relative offset. */
                        bool relative = item->style.relative_position;
                        item->style.relative_position = false;
                        const LayoutNodeBox *placed = flex_item_flow_box(
                            context, item, &placed_plain);
                        item->style.relative_position = relative;
                        span_align[span_align_count++] = (GridSpanAlignItem) {
                            .node = item->node,
                            .generated_box = generated
                                ? item->generated_box : NULL,
                            .pseudo = item->generated_pseudo,
                            .row = grid_row,
                            .span = item_placement.row_span,
                            .offset = placed->y - row_top,
                            .height = item_box->height + aligned.margin.top + aligned.margin.bottom,
                            .center = item_alignment == ALIGN_CENTER
                        };
                    }
                }
                if (reshare_possible) {
                    bool scroller = definite_cell_height
                        && item->style.overflow_y_scroll
                        && !item->style.overflow_y_clip_only
                        && (item->style.has_height
                            ? item->style.height_percent
                            : item_alignment == ALIGN_STRETCH);
                    int scroller_minimum = 0;
                    if (scroller) {
                        ComputedStyle measured = item->style;
                        resolve_padding(context->sheet, &measured,
                                        grid_child_width);
                        resolve_margin(context->sheet, &measured,
                                       grid_child_width);
                        int edges = measured.padding.top
                            + measured.padding.bottom + measured.border.top
                            + measured.border.bottom;
                        int minimum = measured.min_height > 0
                            && !measured.min_height_percent
                            ? measured.min_height
                              + (measured.box_sizing_border_box ? 0 : edges)
                            : 0;
                        if (minimum < edges) minimum = edges;
                        scroller_minimum = minimum + measured.margin.top
                            + measured.margin.bottom;
                        if (scroller_minimum < 0) scroller_minimum = 0;
                    }
                    GridReshareItem settled = {
                        .row = grid_row,
                        .dy = item_dy,
                        .extent = child_bottom - item_dy - row_top,
                        .scroller_minimum = scroller_minimum,
                        .scroller = scroller,
                        .alignment = item_alignment,
                        .command_start = item_command_start,
                        .link_start = item_link_start,
                        .control_start = item_control_start,
                        .box_start = item_box_start,
                        .generated_box = generated
                            ? item->generated_box : NULL,
                        .node = generated ? NULL : item->node
                    };
                    reshare_possible = grid_reshare_note(
                        reshare_items, &reshare_count,
                        item_placement.row_span, &settled);
                }
            }
            uint8_t row_type;
            unsigned row_value;
            grid_row_track_type(context, style, grid_row, sized_rows, grid_row_origin,
                explicit_grid_rows, declared_grid_rows, second_implicit_row,
                &row_type, &row_value);
            if (item_placement.row_span > 1 && laid.items != NULL
                && span_grow_count < GRID_SPAN_GROW_LIMIT) {
                /* Growing its first row would overlap the next one, and
                   stretch that row's other items to the whole span. */
                if (child_bottom > row_extents[grid_row]) {
                    span_grow[span_grow_count++] = (GridSpanGrowItem) {
                        .row = grid_row,
                        .span = item_placement.row_span,
                        .height = child_bottom - row_top
                    };
                }
            } else if (row_track_heights[grid_row] <= 0
                && grid_row_can_grow_intrinsically(row_type, row_value,
                                                   definite_height)
                && child_bottom > row_extents[grid_row]) {
                int grown = child_bottom - row_extents[grid_row];
                row_extents[grid_row] = child_bottom;
                /* Explicit rows were positioned before any content was
                   measured. A content-sized row that grows must push the
                   later rows down, as a growing fr row does below, or the
                   next row's items land on top of it. */
                if (item_placement.row_span == 1
                    && (laid_out_row <= grid_row
                        || grid_shift_later_rows(
                               context, &laid, grid_row, grown))) {
                    for (int later = grid_row + 1; later < initialized_rows;
                         later++) {
                        row_starts[later] =
                            layout_add_coordinate(row_starts[later], grown);
                        row_extents[later] =
                            layout_add_coordinate(row_extents[later], grown);
                    }
                }
            } else if (row_type == GRID_TRACK_FLEX && row_value != 0
                       && item_placement.row_span == 1
                       && child_bottom > row_extents[grid_row]
                       && (laid_out_row <= grid_row
                           || grid_shift_later_rows(
                                  context, &laid, grid_row,
                                  child_bottom - row_extents[grid_row]))) {
                /* An fr row is minmax(auto, <flex>): it is never shorter
                   than its content (CSS Grid 7.2.4). Its share of the free
                   space was fixed before content was measured, so grow it
                   now and move the later rows, none of which holds a
                   laid-out item yet. ChatGPT's auto/1fr/auto page grid
                   otherwise drew its disclaimer (row 3) over the composer
                   whenever the middle row's content outgrew its share. */
                int grown = child_bottom - row_extents[grid_row];
                row_extents[grid_row] = child_bottom;
                for (int later = grid_row + 1; later < initialized_rows;
                     later++) {
                    row_starts[later] =
                        layout_add_coordinate(row_starts[later], grown);
                    row_extents[later] =
                        layout_add_coordinate(row_extents[later], grown);
                }
            }
            if (grid_row > laid_out_row) laid_out_row = grid_row;
        }
        /* CSS Grid 12.5.1: spans crossing no flexible row first, fewest
           rows first, then those crossing one. */
        for (size_t i = 0; i < span_grow_count; i++) {
            GridSpanGrowItem *span = &span_grow[i];
            int last = span->row + span->span - 1;
            if (last >= row_capacity) last = row_capacity - 1;
            span->flexible = false;
            for (int row = span->row; row <= last; row++) {
                uint8_t row_type;
                unsigned row_value;
                grid_row_track_type(context, style, row, sized_rows, grid_row_origin,
                    explicit_grid_rows, declared_grid_rows,
                    second_implicit_row, &row_type, &row_value);
                if (row_type == GRID_TRACK_FLEX && row_value != 0
                    && row_track_heights[row] <= 0) span->flexible = true;
            }
            for (size_t j = i; j > 0
                 && (span_grow[j - 1].flexible > span_grow[j].flexible
                     || (span_grow[j - 1].flexible == span_grow[j].flexible
                         && span_grow[j - 1].span > span_grow[j].span));
                 j--) {
                GridSpanGrowItem moved = span_grow[j];
                span_grow[j] = span_grow[j - 1];
                span_grow[j - 1] = moved;
            }
        }
        for (size_t first = 0; first < span_grow_count;) {
            size_t past = first;
            int first_row = row_capacity, past_row = 0;
            do {
                const GridSpanGrowItem *span = &span_grow[past++];
                if (span->row < first_row) first_row = span->row;
                if (span->row + span->span > past_row)
                    past_row = span->row + span->span;
            } while (past < span_grow_count
                     && span_grow[past].flexible == span_grow[first].flexible
                     && span_grow[past].span == span_grow[first].span);
            if (past_row > row_capacity) past_row = row_capacity;
            while (initialized_rows < past_row) {
                int previous = initialized_rows - 1;
                row_starts[initialized_rows] = layout_add_coordinate(
                    row_extents[previous], grid_row_gap);
                row_extents[initialized_rows] = layout_add_coordinate(
                    row_starts[initialized_rows],
                    row_track_heights[initialized_rows]);
                initialized_rows++;
            }
            /* Equal-length spans in the same sizing phase calculate their
               shares against the same row sizes. Apply the largest planned
               increase per row only after considering the whole group. */
            for (size_t i = first; i < past; i++) {
                GridSpanGrowItem *span = &span_grow[i];
                int last = span->row + span->span - 1;
                if (last >= past_row) last = past_row - 1;
                int grown = layout_add_coordinate(row_starts[span->row],
                    span->height) - row_extents[last];
                if (grown <= 0) continue;
                /* Prefer flexible rows (12.7), then content-sized rows
                   without any content of their own, then all content-sized
                   rows. A span of fixed rows only overflows. */
                uint64_t sharing[3] = {0, 0, 0};
                int counts[3] = {0, 0, 0};
                for (int row = span->row; row <= last; row++) {
                    uint8_t row_type;
                    unsigned row_value;
                    grid_row_track_type(context, style, row,
                        sized_rows, grid_row_origin, explicit_grid_rows,
                        declared_grid_rows, second_implicit_row,
                        &row_type, &row_value);
                    bool flexible = row_type == GRID_TRACK_FLEX;
                    if (row_track_heights[row] > 0
                        || !grid_row_can_grow_intrinsically(
                            row_type, row_value, definite_height)) continue;
                    int kind = flexible ? 0
                        : row_extents[row] == row_starts[row] ? 1 : 2;
                    sharing[kind] |= UINT64_C(1) << (row - span->row);
                    counts[kind]++;
                }
                int kind = counts[0] != 0 ? 0 : counts[1] != 0 ? 1 : 2;
                if (counts[kind] == 0) continue;
                span->grow_rows = sharing[kind];
                span->grow_each = grown / counts[kind];
                span->grow_remainder = grown % counts[kind];
            }
            int64_t total_growth = 0;
            for (int row = first_row; row < initialized_rows; row++) {
                int growth = 0;
                if (row < past_row) {
                    for (size_t i = first; i < past; i++) {
                        GridSpanGrowItem *span = &span_grow[i];
                        int offset = row - span->row;
                        if (offset < 0 || offset >= span->span
                            || !(span->grow_rows & (UINT64_C(1) << offset)))
                            continue;
                        int share = span->grow_each;
                        if (span->grow_remainder > 0) {
                            share++;
                            span->grow_remainder--;
                        }
                        if (share > growth) growth = share;
                    }
                }
                row_starts[row] = layout_clamp_coordinate(
                    (int64_t) row_starts[row] + total_growth);
                if (growth != 0)
                    grid_shift_later_rows(context, &laid, row, growth);
                total_growth += growth;
                row_extents[row] = layout_clamp_coordinate(
                    (int64_t) row_extents[row] + total_growth);
            }
            first = past;
        }
        grid_laid_items_release(context, &laid);
        JustifyContent rows_align = style_align_content_in_axis(style->align_content, false);
        JustifyContent rows_position = style_align_content_for_space(rows_align, 0);
        bool rows_align_later = rows_position == JUSTIFY_CENTER
            || rows_position == JUSTIFY_END;
        /* A provisional (preview) cut inside the grid leaves its rows
           partial. Items laid out before it stay the complete layout's
           own (layout_note_preview_cut) only when nothing below moves
           them by what the cut skipped: fr resharing, deferred alignment
           and align-content use the final rows; a cut inside an item
           leaves that item's row partial, and its row-mates are stretched
           to it; and a later item placed in a row already laid out grows
           it and shifts the rows after it. */
        if (!cut_before && context->preview_truncated) {
            bool moved = reshare_possible || span_align_count != 0
                || span_grow_count != 0
                || (flex_track_space_definite && rows_align_later)
                || (!own_cut && columns != 1);
            /* Only explicitly placed items can go back to a row already
               laid out. Placement alone, for a bounded number of them. */
            for (size_t scanned = 0; !moved && grid_locked_children != 0
                 && flex_iterator_next(iterator, item); scanned++) {
                if (scanned == 256) {
                    moved = true;
                    break;
                }
                grid_resolve_item_placement(
                    context, node, style, &item->style);
                if (item->style.out_of_flow || item->style.fixed_position)
                    continue;
                GridItemPlacement later;
                moved = grid_place_item(&placement_state, &item->style,
                                        &later)
                    && later.row <= laid_out_row;
            }
            if (moved)
                layout_note_preview_inexact(context, row_starts[0]);
        }
        bool rows_shrunk = reshare_possible
            && grid_resolve_final_rows(
                context, style, row_starts, row_extents, initialized_rows,
                declared_content_height, grid_row_origin,
                explicit_grid_rows, declared_grid_rows,
                second_implicit_row, reshare_items, reshare_count);
        LayoutGridRows *kept = frame->stretchable && !inherited_grid_rows
            && !flex_track_space_definite && !context->measuring
            && !context->preview_truncated
            ? grid_keep_rows(context, node, initialized_rows, grid_children)
            : NULL;
        for (int row = 0; kept != NULL && row < initialized_rows; row++) {
            uint8_t type;
            unsigned value;
            grid_row_track_type(context, style, row, sized_rows,
                grid_row_origin, explicit_grid_rows, declared_grid_rows,
                second_implicit_row, &type, &value);
            kept->row[row] = (LayoutGridRow) {
                .start = row_starts[row] - grid_content_top,
                .height = row_extents[row] - row_starts[row],
                .weight = type == GRID_TRACK_FLEX ? (uint16_t) value : 0,
                .automatic = type == GRID_TRACK_AUTO
            };
        }
        uint8_t *kept_item = kept == NULL ? NULL
            : (uint8_t *) (kept->row + kept->rows);
        placement_state = placement_template;
        flex_iterator_init(iterator, context, node, style, grid_order);
        while (flex_iterator_next(iterator, item)) {
            grid_resolve_item_placement(context, node, style, &item->style);
            if (item->style.out_of_flow || item->style.fixed_position) continue;
            GridItemPlacement final_placement;
            if (!grid_place_item(&placement_state, &item->style, &final_placement)) {
                if (!repeat_fixed_columns) {
                    if (kept_item != NULL) {
                        *kept_item++ = UINT8_MAX;
                        *kept_item++ = UINT8_MAX;
                    }
                    continue;
                }
                final_placement.row = 0;
            }
            int row = final_placement.row;
            int last = row + final_placement.row_span - 1;
            if (kept_item != NULL) {
                bool known = row >= 0 && last < initialized_rows;
                *kept_item++ = known ? (uint8_t) row : UINT8_MAX;
                *kept_item++ = known ? (uint8_t) last : UINT8_MAX;
            }
            if (row < 0 || last >= initialized_rows || item->anonymous_text)
                continue;
            int area_height = row_extents[last] - row_starts[row];
            int column = final_placement.column;
            int cell_width = distributed_gap
                * (final_placement.column_span - 1);
            for (int i = 0; i < final_placement.column_span; i++)
                if (column + i >= 0 && column + i < GRID_TRACK_LIMIT)
                    cell_width += track_widths[column + i];
            resolve_margin(context->sheet, &item->style, cell_width);
            resolve_padding(context->sheet, &item->style, cell_width);
            /* A percentage height resolves against the grid area. */
            if (rows_shrunk && item->style.has_height
                && item->style.height_percent) {
                layout_shrink_grid_scroller(context, item, area_height, true);
                continue;
            }
            if (item->style.has_height || item->style.margin_top_auto
                || item->style.margin_bottom_auto
                || grid_item_alignment(context, style, item)
                       != ALIGN_STRETCH) continue;
            int height = area_height
                - item->style.margin.top - item->style.margin.bottom;
            if (rows_shrunk)
                layout_shrink_grid_scroller(context, item, height, false);
            layout_stretch_grid_item(context, item, height);
        }
        for (size_t i = 0; i < span_align_count; i++) {
            const GridSpanAlignItem *span = &span_align[i];
            int last = span->row + span->span - 1;
            if (last >= initialized_rows) last = initialized_rows - 1;
            if (last < span->row) continue;
            int area_height = row_extents[last] - row_starts[span->row];
            int free_space = area_height - span->height;
            if (free_space <= 0) continue;
            int target = span->center ? free_space / 2 : free_space;
            /* `offset` already holds the in-flow placement plus any
               relative offset. Row resharing may have aligned this item
               already; move to the final position, not by a second shift. */
            FlatItem aligned = {
                .node = span->node, .generated_pseudo = span->pseudo,
                .generated_box = span->generated_box
            };
            LayoutNodeBox plain;
            const LayoutNodeBox *box = flex_item_flow_box(
                context, &aligned, &plain);
            if (box == NULL) continue;
            int desired = layout_add_coordinate(row_starts[span->row],
                layout_add_coordinate(span->offset, target));
            int shift = desired - box->y;
            if (shift != 0) {
                translate_flex_item(context, &aligned, 0, shift);
            }
        }
        /* Auto rows acquire their height while laying out their contents.
           The provisional free space above used zero for those rows; align
           the completed group, not that empty placeholder. Positioned grid
           children precede these ranges and retain their own containing box. */
        if (flex_track_space_definite && initialized_rows > 0 && rows_align_later) {
            int occupied = row_extents[initialized_rows - 1] - row_starts[0];
            int free_space = declared_content_height - occupied;
            rows_align = style_align_content_for_space(rows_align, free_space);
            int leading = rows_align == JUSTIFY_END ? free_space
                : rows_align == JUSTIFY_CENTER ? free_space / 2 : 0;
            int shift = leading - row_leading_space;
            if (shift != 0) {
                layout_translate_range(context->layout, in_flow_commands,
                    in_flow_links, in_flow_controls, in_flow_boxes,
                    0, shift, "grid-content-align", node);
                if (context->inset_anchored_count != 0)
                    layout_keep_anchored(context, node, true, 0, shift);
                for (int row = 0; row < initialized_rows; row++) {
                    row_starts[row] = layout_add_coordinate(row_starts[row], shift);
                    row_extents[row] = layout_add_coordinate(row_extents[row], shift);
                }
            }
        }
        int grid_bottom = line->y;
        for (int row = 0; row < initialized_rows; row++) {
            if (row_extents[row] > grid_bottom) {
                grid_bottom = row_extents[row];
            }
        }
        line->y = grid_bottom;
        /* Positioned children are laid out once the rows are final (their
           areas and an auto-height grid's padding box depend on them), and
           paint in tree order among the items. */
        if (grid_positioned_children != 0) {
            FlatItemIterator *positioned_iterator =
                &scratch->traversal.flat.iterator;
            FlatItem *positioned_item = &scratch->traversal.flat.item;
            LayoutPositionedPaintScan paint_scan = {0};
            flat_iterator_init(positioned_iterator, context, node, style);
            while (flat_iterator_next(positioned_iterator,
                                      positioned_item)) {
                grid_resolve_item_placement(
                    context, node, style, &positioned_item->style);
                if ((!positioned_item->style.out_of_flow
                     && !positioned_item->style.fixed_position)
                    || positioned_item->anonymous_text) {
                    continue;
                }
                if (context->sheet->has_anchor_rules
                    && layout_anchor_should_defer(context, positioned_item->node,
                                                  &positioned_item->style)) {
                    if (!layout_anchor_defer(
                            context, positioned_item->node,
                            &positioned_item->style,
                            &positioned_item->parent_style,
                            descendant_positioned_box, content_x,
                            grid_content_top)) {
                        budget_free(context->layout->budget, row_tables);
                        flex_order_plan_destroy(grid_order);
                        return false;
                    }
                    continue;
                }
                /* Grid lines constrain only descendants whose containing
                   block is this grid. Fixed children use the inherited
                   viewport or transform, just as in ordinary block flow. */
                if (positioned_item->style.fixed_position || descendant_positioned_box->node != node) {
                    size_t start = context->layout->count;
                    int bottom = grid_content_top;
                    if (!layout_block(context, positioned_item->node,
                            &positioned_item->parent_style, content_x, grid_content_top,
                            content_width, child_containing_height, false,
                            descendant_positioned_box, &bottom)
                        || !layout_record_positioned_item_paint(context, &paint_scan,
                                positioned_item, start)) {
                        budget_free(context->layout->budget, row_tables);
                        flex_order_plan_destroy(grid_order);
                        return false;
                    }
                    continue;
                }
                int area_x = content_x - style->padding.left;
                int area_y = grid_content_top - style->padding.top;
                int area_right = content_x + content_width + style->padding.right;
                int area_height = declared_content_height
                    + style->padding.top + style->padding.bottom;
                int column_start = computed_style_grid_column_start(
                    &positioned_item->style);
                int column_end = computed_style_grid_column_end(
                    &positioned_item->style);
                /* Lines that do not exist resolve to auto: the padding
                   edge of the grid container (CSS Grid 11.1). ChatGPT's
                   header is the sole, absolutely positioned child of a
                   rows-only grid; it was laid out in a 0px placeholder
                   column and collapsed to its own padding. */
                /* Only the tracks layout built exist: track_columns is
                   the implicit count before the GRID_TRACK_LIMIT clamp. */
                int area_columns = track_columns < columns
                    ? track_columns : columns;
                if (column_start > 0 && column_start <= area_columns) {
                    int first = column_start - 1;
                    if (rtl) area_right = track_starts[first] + track_widths[first];
                    else area_x = track_starts[first];
                }
                if (column_end > 1 && column_end <= area_columns + 1) {
                    int last = column_end - 2;
                    if (rtl) area_x = track_starts[last];
                    else area_right = track_starts[last] + track_widths[last];
                }
                int area_width = area_right > area_x ? area_right - area_x : 0;
                int row_start = computed_style_grid_row_start(
                    &positioned_item->style);
                int row_end = computed_style_grid_row_end(
                    &positioned_item->style);
                int area_bottom = area_y + area_height;
                int track_bottom = row_extents[initialized_rows - 1] + style->padding.bottom;
                if (track_bottom > area_bottom) area_bottom = track_bottom;
                if (row_start > 0 && row_start <= initialized_rows)
                    area_y = row_starts[row_start - 1];
                if (row_end > 1 && row_end <= initialized_rows + 1)
                    area_bottom = row_extents[row_end - 2];
                area_height = area_bottom - area_y;
                if (area_height < 0) area_height = 0;
                PositionedBox grid_area = *descendant_positioned_box;
                grid_area.node = node;
                grid_area.x = area_x;
                grid_area.y = area_y;
                grid_area.width = area_width;
                grid_area.height = area_height;
                grid_area.height_provisional = false;
                int positioned_bottom = area_y;
                size_t positioned_start = context->layout->count;
                if (!layout_block(
                        context, positioned_item->node,
                        &positioned_item->parent_style,
                        area_x, area_y, area_width, area_height, false,
                        &grid_area, &positioned_bottom)
                    || !layout_record_positioned_item_paint(
                           context, &paint_scan, positioned_item,
                           positioned_start)) {
                    budget_free(context->layout->budget, row_tables);
                    flex_order_plan_destroy(grid_order);
                    return false;
                }
                /* With auto inline insets the static-position rectangle
                   is the grid's content box, not the inset containing
                   area derived from the item's grid lines (Grid §10.2). */
                if (!positioned_item->style.has_left
                    && !positioned_item->style.has_right
                    && computed_style_justify_self(&positioned_item->style)
                        == ALIGN_SELF_CENTER) {
                    const LayoutNodeBox *box = layout_box_for_node(
                        context->layout, positioned_item->node);
                    if (box != NULL) {
                        resolve_margin(context->sheet, &positioned_item->style, area_width);
                        int free = content_width - box->width
                            + positioned_item->style.margin.left
                            - positioned_item->style.margin.right;
                        int dx = layout_subtract_coordinate(
                            layout_add_coordinate(content_x, free / 2), box->x);
                        if (dx != 0) translate_node_subtree(
                            context->layout, positioned_item->node, dx, 0);
                    }
                }
            }
        }
        budget_free(context->layout->budget, row_tables);
        flex_order_plan_destroy(grid_order);
        line_cursor_set(line, line->start_x);
        line->line_height = 0;
        line->line_height_fixed = 0;
        line->y_fixed_valid = false;
    }
    return true;
}
