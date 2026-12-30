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

/* The rows of a grid while it is laid out: provisional until
   grid_settle_rows(). */
typedef struct {
    const ComputedStyle *style;
    /* Sizes known before the content is: zero for the other rows. */
    int *known;
    int *starts, *extents;
    int count;
    /* Rows that have a track. Later ones only hold what found no cell, and
       those of a subgrid are its parent's: they are sized by content. */
    int sized;
    int origin;
    /* The gap of the style, and with what align-content adds. */
    int own_gap;
    int gap;
    /* The space align-content has put above the first row so far. */
    int leading;
    /* What percentages refer to, when there is something. */
    int basis;
    bool definite;
} GridRows;

static StyleGridTrack grid_row_track(const LayoutContext *context,
                                     const GridRows *rows, int row)
{
    if (row < rows->sized)
        return stylesheet_grid_track(context->sheet, rows->style, true,
                                     row - rows->origin);
    return (StyleGridTrack) {
        .type = GRID_TRACK_AUTO, .automatic_minimum = true
    };
}

static int grid_track_floor(const Stylesheet *sheet,
                            const StyleGridTrack *track, int basis)
{
    return track->minimum & GRID_TRACK_PERCENT_MINIMUM
        ? stylesheet_grid_track_percent(
            sheet, track->minimum & ~GRID_TRACK_PERCENT_MINIMUM, basis)
        : (int) track->minimum;
}

/* The size a row has whatever it holds, or zero. */
static int grid_row_own_size(const LayoutContext *context,
                             const GridRows *rows, const StyleGridTrack *track)
{
    int size = track->type == GRID_TRACK_FIXED ? track->value
        : track->type == GRID_TRACK_PERCENT && rows->definite
        ? stylesheet_grid_track_percent(context->sheet, track->value,
                                        rows->basis) : 0;
    int floor = size == 0 ? 0
        : grid_track_floor(context->sheet, track, rows->basis);
    return size < floor ? floor : size;
}

static bool grid_row_grows(const GridRows *rows, const StyleGridTrack *track)
{
    return track->type != GRID_TRACK_FIXED
        && (track->type != GRID_TRACK_PERCENT || !rows->definite)
        && (track->type != GRID_TRACK_FLEX || track->value != 0);
}

/* Gives rows up to `past` their provisional places. */
static void grid_start_rows(const LayoutContext *context, GridRows *rows,
                            int past)
{
    for (; rows->count < past; rows->count++) {
        int row = rows->count;
        StyleGridTrack track = grid_row_track(context, rows, row);
        int size = grid_track_floor(context->sheet, &track, rows->basis);
        if (size < rows->known[row]) size = rows->known[row];
        if (row != 0)
            rows->starts[row] = layout_add_coordinate(rows->extents[row - 1],
                                                      rows->gap);
        rows->extents[row] = layout_add_coordinate(rows->starts[row], size);
    }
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
   a pass use the same candidate fraction, independent of track order. Tracks
   that take their floor lose their weight. */
static void grid_share_fraction_tracks(int *sizes, const int *floors,
                                       uint16_t *weights, int count,
                                       int space)
{
    unsigned total = 0;
    for (int i = 0; i < count; i++) total += weights[i];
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

/* A positioned child without insets in an axis is aligned as if it were the
   only item of `area`: its grid area, or the grid's content box when the
   grid is not its containing block (CSS Grid 9.2). */
__attribute__((noinline))
static void grid_align_positioned_item(LayoutContext *context,
    const ComputedStyle *grid, FlatItem *item, const PositionedBox *area)
{
    LayoutNodeBox plain;
    const LayoutNodeBox *box = flex_item_flow_box(context, item, &plain);
    if (box == NULL) return;
    const ComputedStyle *style = &item->style;
    resolve_margin(context->sheet, &item->style, area->width);
    int dx = 0, dy = 0;
    if (!style->has_left && !style->has_right) {
        AlignSelf align = grid_item_justify_self(grid, style);
        int free = area->width - box->width - style->margin.left
            - style->margin.right;
        if (align == ALIGN_SELF_CENTER) free /= 2;
        else if ((align == ALIGN_SELF_END) == computed_style_direction_rtl(grid))
            free = 0;
        dx = area->x + style->margin.left + free - box->x;
    }
    if (!style->has_top && !style->has_bottom) {
        AlignItems align = flex_item_alignment(grid, style);
        int free = area->height - box->height - style->margin.top
            - style->margin.bottom;
        free = align == ALIGN_CENTER ? free / 2 : align == ALIGN_END ? free : 0;
        dy = area->y + style->margin.top + free - box->y;
    }
    if (dx != 0 || dy != 0) translate_flex_item(context, item, dx, dy);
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
                   computed_style_justify_self(&item->style))
            && (computed_style_justify_self(&item->style) != ALIGN_SELF_AUTO
                || layout_ratio_outer_width(context, item->node,
                       &item->parent_style, &item->style, area_width, 0)
                       == 0))) return width;
    int filled = layout_ratio_only_item_width(
        context, item->node, &item->parent_style, &item->style, area_width);
    if (filled > 0) return filled < area_width ? filled : area_width;
    intrinsic_text_widths(context, item->node, &item->parent_style,
                          area_width, &width, &minimum);
    if (width < minimum) width = minimum;
    return width > area_width ? area_width : width;
}

/* The least margin-box height of a stretched scroll container. */
__attribute__((noinline))
static int grid_scroller_minimum(const LayoutContext *context,
                                 const ComputedStyle *item, int width)
{
    ComputedStyle measured = *item;
    resolve_padding(context->sheet, &measured, width);
    resolve_margin(context->sheet, &measured, width);
    int edges = measured.padding.top + measured.padding.bottom
        + measured.border.top + measured.border.bottom;
    int minimum = measured.min_height > 0 && !measured.min_height_percent
        && measured.min_height != STYLE_LENGTH_MIN_CONTENT
        ? measured.min_height + (measured.box_sizing_border_box ? 0 : edges)
        : 0;
    if (minimum < edges) minimum = edges;
    minimum += measured.margin.top + measured.margin.bottom;
    return minimum < 0 ? 0 : minimum;
}

/* How often repeat(auto-fill/auto-fit) fits into `space`, or covers it when
   that is only a minimum (CSS Grid 7.2.3.2). */
static void grid_count_repeats(const Stylesheet *sheet, ComputedStyle *style,
                               bool rows, int gap, int space, bool minimum)
{
    unsigned start = 0, tracks = 0;
    bool fits = false;
    if (!stylesheet_grid_automatic_repeat(sheet, style, rows, &start, &tracks,
                                          &fits)) return;
    computed_style_set_grid_repeats(style, rows, 1u);
    unsigned count = stylesheet_grid_track_count(sheet, style, rows);
    int64_t repeated = 0, others = -gap;
    for (unsigned i = 0; i < count; i++) {
        StyleGridTrack track = stylesheet_grid_track(sheet, style, rows,
                                                     (int) i);
        int size = grid_track_floor(sheet, &track, space);
        int most = track.type == GRID_TRACK_FIXED ? track.value
            : track.type == GRID_TRACK_PERCENT
            ? stylesheet_grid_track_percent(sheet, track.value, space) : 0;
        if (size < most) size = most;
        if (size < 1) size = 1;
        *(i - start < tracks ? &repeated : &others) += size + gap;
    }
    int64_t left = space - others, repeats = left / repeated;
    if (minimum && left % repeated != 0) repeats++;
    unsigned room = (GRID_TRACK_LIMIT - (count - tracks)) / tracks;
    computed_style_set_grid_repeats(style, rows, repeats < 1 ? 1u
        : repeats > room ? room : (unsigned) repeats);
}

/* Whether grid-auto-columns gives every implicit column one length. */
static bool grid_implicit_columns_alike(const Stylesheet *sheet,
                                        const ComputedStyle *style)
{
    unsigned length = 0;
    for (int i = 0; i < GRID_TRACK_LIMIT; i++) {
        StyleGridTrack track = stylesheet_grid_track(sheet, style, false, i);
        if (track.type != GRID_TRACK_FIXED || track.value == 0
            || track.bounded || (i != 0 && track.value != length))
            return false;
        length = track.value;
    }
    return true;
}

/* How far justify-content or align-content moves a track: each place is
   rounded on its own, so that errors do not add up. */
static int grid_content_shift(JustifyContent alignment, int space, int tracks,
                              int track)
{
    int step = 2 * track, parts;
    switch (style_align_content_for_space(alignment, space)) {
    case JUSTIFY_CENTER: return space / 2;
    case JUSTIFY_END: return space;
    case JUSTIFY_SPACE_BETWEEN: parts = 2 * (tracks - 1); break;
    case JUSTIFY_SPACE_AROUND: step++; parts = 2 * tracks; break;
    case JUSTIFY_SPACE_EVENLY: step += 2; parts = 2 * (tracks + 1); break;
    default: return 0;
    }
    return parts <= 0 ? 0
        : (int) (((int64_t) space * step + parts / 2) / parts);
}

/* The width of the area that `span` columns from `column` make up. */
static int grid_area_width(const int *starts, const int *widths, int column,
                           int span, bool rtl)
{
    int last = column + span - 1;
    if (last >= GRID_TRACK_LIMIT) last = GRID_TRACK_LIMIT - 1;
    return rtl ? starts[column] + widths[column] - starts[last]
               : starts[last] + widths[last] - starts[column];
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
    int grid_row_origin, int explicit_grid_rows, int content_width,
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
        if (stylesheet_grid_track(context->sheet, container_style, true,
                                  explicit_row).type != GRID_TRACK_AUTO)
            continue;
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

/* A laid-out grid item, for the final row sizes. */
typedef struct {
    int row;
    int span;
    /* Where its first row began then, and how far below it is. */
    int top;
    int dy;
    /* Its margin box. */
    int extent;
    /* What it keeps an fr row from shrinking below: a stretched scroll
       container's automatic minimum is zero (CSS Grid 6.6), and the item
       shrinks with its row. */
    int minimum;
    int baseline;
    AlignItems alignment;
    /* Stretched to a height that was known: it cannot shrink again. */
    bool filled;
    /* A row subgrid, and its margin, border and padding above its first row
       and below its last. */
    bool subgrid;
    int edges[2];
    size_t command_start;
    size_t link_start;
    size_t control_start;
    size_t box_start;
    /* A generated item's box, which no recorded range moves. */
    LayoutNodeBox *generated_box;
    const lxb_dom_node_t *node;
} GridLaidItem;

/* Transient and optional: without it the rows keep their provisional
   sizes. */
typedef struct {
    GridLaidItem *items;
    size_t count;
    size_t capacity;
} GridLaidItems;

/* A row while the final sizes are worked out. */
typedef struct {
    int size;
    int minimum;
    int planned;
    /* The lowest first baseline of the items aligned by it. */
    int baseline;
    uint16_t weight;
    bool grows;
    bool stretches;
    /* minmax(0, 1fr): the content is no minimum. */
    bool own_minimum;
} GridRowSize;

/* What the rows of a grid of automatic height share: their own height,
   kept between min-height and max-height. */
__attribute__((noinline))
static int grid_automatic_rows_height(LayoutContext *context,
    const ComputedStyle *style, int minimum, int occupied)
{
    int height = occupied;
    int maximum = 0;
    if (style->max_height != STYLE_LENGTH_NONE
        && style->max_height != STYLE_LENGTH_MIN_CONTENT
        && !style->max_height_percent
        && resolve_computed_length(context->sheet, style->max_height, false,
                                   0, &maximum)) {
        if (style->box_sizing_border_box)
            maximum -= style->padding.top + style->padding.bottom
                + style->border.top + style->border.bottom;
        if (maximum < 0) maximum = 0;
        if (height > maximum) height = maximum;
    }
    return height < minimum ? minimum : height;
}

/* The rows kept for a grid; one laid out twice is kept twice. */
static LayoutGridRows *grid_kept_rows(LayoutContext *context,
                                      const lxb_dom_node_t *node)
{
    for (size_t i = context->grid_rows_count; i-- != 0;)
        if (context->grid_rows[i].node == node) return &context->grid_rows[i];
    return NULL;
}

/* The rows of a subgrid make its parent's rows as high as its content needs
   (CSS Grid 9). False when they are not known. */
static bool grid_grow_subgrid_rows(LayoutContext *context,
                                   GridRowSize *sizes, int gap,
                                   const GridLaidItem *item)
{
    const LayoutGridRows *kept = item->subgrid
        ? grid_kept_rows(context, item->node) : NULL;
    if (kept == NULL || kept->rows != item->span) return false;
    const LayoutGridRow *rows = kept->row;
    int own_gap = item->span < 2 ? gap
        : rows[1].start - rows[0].start - rows[0].height;
    for (int row = 0; row < item->span; row++) {
        GridRowSize *size = &sizes[item->row + row];
        int needed = grid_subgrid_track_size(rows[row].height, own_gap, gap,
            (unsigned) row, (unsigned) item->span);
        if (row == 0) needed += item->edges[0];
        if (row == item->span - 1) needed += item->edges[1];
        if (!size->grows) continue;
        if (size->size < needed) size->size = needed;
        if (size->minimum < needed && !size->own_minimum)
            size->minimum = needed;
    }
    return true;
}

/* What an item needs of its rows past what they have; `flexible` tells
   whether it crosses an fr row. */
static int grid_span_shortfall(const GridRowSize *sizes, int gap,
                               const GridLaidItem *item, bool *flexible)
{
    int needed = item->extent - gap * (item->span - 1);
    *flexible = false;
    for (int row = item->row; row < item->row + item->span; row++) {
        needed -= sizes[row].size;
        *flexible = *flexible || sizes[row].weight != 0;
    }
    return needed;
}

/* CSS Grid 12.5.1: items spanning rows without an fr row grow them, those
   with the fewest rows first. Equal spans plan against the same sizes, and
   each row takes the largest increase. Rows without content of their own
   come before the others. */
static void grid_grow_spanned_rows(GridRowSize *sizes, int rows, int gap,
                                   const GridLaidItems *laid)
{
    for (int span = 2; span <= rows;) {
        int next = INT_MAX;
        for (size_t i = 0; i < laid->count; i++) {
            const GridLaidItem *item = &laid->items[i];
            if (item->span > span && item->span < next) next = item->span;
            if (item->span != span) continue;
            bool flexible = false;
            int extra = grid_span_shortfall(sizes, gap, item, &flexible);
            if (extra <= 0 || flexible) continue;
            int counts[2] = {0, 0};
            for (int row = item->row; row < item->row + span; row++)
                if (sizes[row].grows) counts[sizes[row].size != 0]++;
            int kind = counts[0] == 0;
            for (int row = item->row, seen = 0;
                 counts[kind] != 0 && row < item->row + span; row++) {
                if (!sizes[row].grows || (sizes[row].size != 0) != kind)
                    continue;
                int share = extra / counts[kind]
                    + (seen++ < extra % counts[kind]);
                if (share > sizes[row].planned) sizes[row].planned = share;
            }
        }
        for (int row = 0; row < rows; row++) {
            sizes[row].size += sizes[row].planned;
            sizes[row].planned = 0;
        }
        if (next == INT_MAX) break;
        span = next;
    }
}

/* Sizes the fr rows. Without a definite `space` (below zero) one fr is as
   high as the content that needs most (CSS Grid 12.7.1). */
static bool grid_size_flexible_rows(LayoutContext *context,
    const GridRows *rows, GridRowSize *sizes, const GridLaidItems *laid,
    int space)
{
    int fixed = rows->own_gap * (rows->count - 1);
    int numerator = 0;
    unsigned denominator = 1;
    for (int row = 0; row < rows->count; row++) {
        if (sizes[row].weight == 0) {
            fixed = layout_add_coordinate(fixed, sizes[row].size);
            continue;
        }
        unsigned weight = sizes[row].weight < 1000u ? 1000u
                                                    : sizes[row].weight;
        if ((int64_t) sizes[row].size * denominator
            > (int64_t) numerator * weight) {
            numerator = sizes[row].size;
            denominator = weight;
        }
    }
    for (size_t i = 0; i < laid->count; i++) {
        const GridLaidItem *item = &laid->items[i];
        bool flexible = false;
        if (item->span < 2) continue;
        int needed = grid_span_shortfall(sizes, rows->own_gap, item, &flexible);
        if (!flexible) continue;
        unsigned weight = 0;
        for (int row = item->row; row < item->row + item->span; row++) {
            if (sizes[row].weight == 0) continue;
            weight += sizes[row].weight;
            needed += sizes[row].size;
        }
        /* Its automatic minimum is shared by weight. All items that cross fr
           rows count together: a row takes its largest share. */
        int floor = item->minimum - item->extent + needed;
        for (int row = item->row, left = (int) weight;
             floor > 0 && row < item->row + item->span; row++) {
            if (sizes[row].weight == 0) continue;
            /* The larger half first, as the sizes above round. */
            left -= sizes[row].weight;
            int share = floor - tilefinch_mul_div_int(floor, left,
                left + sizes[row].weight);
            floor -= share;
            if (!sizes[row].own_minimum && sizes[row].minimum < share)
                sizes[row].minimum = share;
        }
        if (weight < 1000u) weight = 1000u;
        if ((int64_t) needed * denominator > (int64_t) numerator * weight) {
            numerator = needed;
            denominator = weight;
        }
    }
    int64_t reached = 0;
    int natural = fixed, edge = 0;
    for (int row = 0; row < rows->count; row++) {
        if (sizes[row].weight == 0) continue;
        reached += sizes[row].weight;
        int next = layout_clamp_coordinate(
            (numerator * reached + denominator / 2u) / denominator);
        sizes[row].size = next - edge;
        if (sizes[row].size < sizes[row].minimum)
            sizes[row].size = sizes[row].minimum;
        natural = layout_add_coordinate(natural, sizes[row].size);
        edge = next;
    }
    if (!rows->definite && space >= 0) {
        space = grid_automatic_rows_height(context, rows->style, space,
                                           natural);
        if (space == natural) return true;
    }
    if (space < 0) return true;
    int *shares = budget_alloc_array(
        context->layout->budget, (size_t) rows->count,
        2u * sizeof(int) + sizeof(uint16_t));
    if (shares == NULL) return false;
    int *floors = shares + rows->count;
    uint16_t *weights = (uint16_t *) (void *) (floors + rows->count);
    for (int row = 0; row < rows->count; row++) {
        shares[row] = floors[row] = sizes[row].minimum;
        weights[row] = sizes[row].weight;
    }
    grid_share_fraction_tracks(shares, floors, weights, rows->count,
                               space - fixed);
    for (int row = 0; row < rows->count; row++)
        if (sizes[row].weight != 0) sizes[row].size = shares[row];
    budget_free(context->layout->budget, shares);
    return true;
}

/*
 * Rows are placed before their content is measured, so once every item is
 * laid out they are sized again and the items are moved with them (CSS Grid
 * 12.4 to 12.8 and Box Alignment 5). `space` is the height the rows are to
 * fill, or below zero. Returns whether a row became smaller than the items
 * in it were laid out for.
 */
__attribute__((noinline))
static bool grid_settle_rows(LayoutContext *context, GridRows *rows,
                             const GridLaidItems *laid, int space)
{
    if (laid->items == NULL || rows->count == 0) return false;
    Budget *budget = context->layout->budget;
    GridRowSize *sizes = budget_calloc(budget, (size_t) rows->count,
                                       sizeof(*sizes));
    if (sizes == NULL) return false;
    bool flexible = false;
    for (int row = 0; row < rows->count; row++) {
        StyleGridTrack track = grid_row_track(context, rows, row);
        GridRowSize *size = &sizes[row];
        size->grows = grid_row_grows(rows, &track);
        size->size = grid_track_floor(context->sheet, &track, rows->basis);
        int own = rows->sized == 0 ? rows->known[row]
            : grid_row_own_size(context, rows, &track);
        if (own != 0) {
            size->size = own;
            size->grows = false;
        }
        size->minimum = size->size;
        size->stretches = track.type == GRID_TRACK_AUTO
            && track.value == GRID_TRACK_AUTO_VALUE;
        size->own_minimum = !track.automatic_minimum;
        size->baseline = -1;
        if (track.type == GRID_TRACK_FLEX) size->weight = track.value;
        flexible = flexible || size->weight != 0;
    }
    for (size_t i = 0; i < laid->count; i++) {
        const GridLaidItem *item = &laid->items[i];
        if (item->baseline > sizes[item->row].baseline)
            sizes[item->row].baseline = item->baseline;
    }
    for (size_t i = 0; i < laid->count; i++) {
        const GridLaidItem *item = &laid->items[i];
        GridRowSize *size = &sizes[item->row];
        if (grid_grow_subgrid_rows(context, sizes, rows->own_gap, item)
            || item->span != 1 || !size->grows) continue;
        int shift = item->baseline < 0 ? 0 : size->baseline - item->baseline;
        if (item->extent + shift > size->size)
            size->size = item->extent + shift;
        int minimum = size->own_minimum && !item->filled ? 0
            : item->minimum + shift;
        if (minimum > size->minimum) size->minimum = minimum;
    }
    grid_grow_spanned_rows(sizes, rows->count, rows->own_gap, laid);
    if (flexible && !grid_size_flexible_rows(context, rows, sizes, laid,
                                             space)) {
        budget_free(budget, sizes);
        return false;
    }
    int free_space = 0, stretching = 0;
    if (space >= 0) {
        int occupied = rows->own_gap * (rows->count - 1);
        for (int row = 0; row < rows->count; row++) {
            occupied = layout_add_coordinate(occupied, sizes[row].size);
            stretching += sizes[row].stretches;
        }
        if (!rows->definite)
            space = grid_automatic_rows_height(context, rows->style, space,
                                               occupied);
        free_space = space - occupied;
        /* Rows taller than a mere min-height make the box taller. */
        if (!rows->definite && free_space < 0) free_space = 0;
    }
    if (free_space > 0 && !flexible && stretching != 0
        && rows->style->align_content == JUSTIFY_STRETCH) {
        int each = free_space / stretching;
        int remainder = free_space % stretching;
        for (int row = 0; row < rows->count; row++) {
            if (!sizes[row].stretches) continue;
            sizes[row].size += each + (remainder > 0);
            remainder--;
        }
        free_space = 0;
    }
    JustifyContent align = style_align_content_in_axis(
        rows->style->align_content, false);
    int top = layout_add_coordinate(rows->starts[0], -rows->leading);
    bool shrunk = false;
    for (int row = 0; row < rows->count; row++) {
        shrunk = shrunk || sizes[row].size
            < rows->extents[row] - rows->starts[row];
        rows->starts[row] = layout_add_coordinate(
            top, grid_content_shift(align, free_space, rows->count, row));
        rows->extents[row] = layout_add_coordinate(rows->starts[row],
                                                   sizes[row].size);
        top = layout_add_coordinate(top, sizes[row].size + rows->own_gap);
    }
    int applied = 0;
    bool anchored = context->inset_anchored_count != 0;
    for (size_t i = 0; i < laid->count; i++) {
        GridLaidItem *item = &laid->items[i];
        int unused = rows->extents[item->row + item->span - 1]
            - rows->starts[item->row] - item->extent;
        if (unused < 0) unused = 0;
        int dy = item->alignment == ALIGN_END ? unused
            : item->alignment == ALIGN_CENTER ? unused / 2
            : item->baseline >= 0
            ? sizes[item->row].baseline - item->baseline : 0;
        int needed = rows->starts[item->row] - item->top + dy - item->dy;
        if (needed != applied)
            layout_translate_range(
                context->layout, item->command_start, item->link_start,
                item->control_start, item->box_start, 0, needed - applied,
                "grid-final-rows", NULL);
        applied = needed;
        item->dy = needed;
        if (item->generated_box != NULL)
            item->generated_box->y = layout_add_coordinate(
                item->generated_box->y, needed);
    }
    for (size_t i = 0; anchored && i < laid->count; i++)
        if (laid->items[i].node != NULL)
            layout_keep_anchored(context, laid->items[i].node, false, 0,
                                 laid->items[i].dy);
    budget_free(budget, sizes);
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
        LayoutGridRows *grown = budget_realloc_array(
            budget, context->grid_rows, capacity, sizeof(*grown));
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

/* An item with a percentage height takes its part of the settled area: until
   then the percentage counted as automatic (CSS Grid 6.6 cyclic sizes).
   Returns by how much the item grew. */
__attribute__((noinline))
static int grid_size_percent_item(LayoutContext *context, const FlatItem *item,
                                  int area_height)
{
    LayoutNodeBox plain;
    const LayoutNodeBox *box = flex_item_flow_box(context, item, &plain);
    if (box == NULL) return 0;
    const ComputedStyle *style = &item->style;
    int before = box->height;
    int height = style_content_height(context->sheet, style, box->width,
                                      area_height)
        + style->padding.top + style->padding.bottom
        + style->border.top + style->border.bottom;
    layout_shrink_grid_item(context, item, height);
    layout_stretch_grid_item(context, item, height);
    box = flex_item_flow_box(context, item, &plain);
    return box == NULL ? 0 : box->height - before;
}

static void grid_apply_subgrid_rows(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int content_width, const int *starts, const int *sizes, int span);

/* Moves and resizes the items of a laid-out grid for its new rows. */
static void grid_move_items(LayoutContext *context, lxb_dom_node_t *node,
                            const ComputedStyle *style, int content_width,
                            const LayoutGridRows *kept, const int *starts,
                            const int *sizes)
{
    LayoutGridRow *rows = kept->row;
    const int count = kept->rows;
    const size_t items = kept->items;
    FlexOrderPlan order = {0};
    if (!flex_order_plan_build(&order, context, node, style)) return;
    flex_plan_recall_generated(context, node, style, &order);
    const uint8_t *placed = (const uint8_t *) (rows + count);
    size_t index = 0;
    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, node, style, &order);
    while (index < items && flex_iterator_next(&iterator, &item)) {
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
        if (item.generated_pseudo == PSEUDO_NONE
            && computed_style_grid_subgrid_rows(s))
            grid_apply_subgrid_rows(context, item.node, s, box->width,
                starts + first, sizes + first, last - first + 1);
        if (s->has_height && s->height_percent) {
            (void) grid_size_percent_item(context, &item, area);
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
}

/* A subgrid laid out before its parent's rows had their sizes takes the
   final ones of the rows it spans (CSS Grid 9). */
__attribute__((noinline))
static void grid_apply_subgrid_rows(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int content_width, const int *starts, const int *sizes, int span)
{
    const LayoutGridRows *kept = grid_kept_rows(context, node);
    if (kept == NULL || kept->rows != span
        || span > LAYOUT_ASSIGNED_GRID_TRACK_LIMIT) return;
    const LayoutGridRow *rows = kept->row;
    int own_starts[LAYOUT_ASSIGNED_GRID_TRACK_LIMIT];
    int own_sizes[LAYOUT_ASSIGNED_GRID_TRACK_LIMIT];
    int parent_gap = span < 2 ? 0 : starts[1] - starts[0] - sizes[0];
    int gap = span < 2 || !computed_style_grid_row_gap_specified(style)
        ? parent_gap : rows[1].start - rows[0].start - rows[0].height;
    bool changed = false;
    for (int row = 0; row < span; row++) {
        int size = grid_subgrid_track_size(sizes[row], parent_gap, gap,
                                           (unsigned) row, (unsigned) span);
        if (row == 0) size -= style->padding.top + style->border.top;
        if (row == span - 1)
            size -= style->padding.bottom + style->border.bottom;
        own_sizes[row] = size < 0 ? 0 : size;
        own_starts[row] = row == 0 ? rows[0].start
            : own_starts[row - 1] + own_sizes[row - 1] + gap;
        changed = changed || own_sizes[row] != rows[row].height
            || own_starts[row] != rows[row].start;
    }
    if (changed)
        grid_move_items(context, node, style, content_width, kept, own_starts,
                        own_sizes);
}

__attribute__((noinline))
bool layout_restretch_grid(LayoutContext *context, lxb_dom_node_t *node,
                           const ComputedStyle *style, int content_width,
                           int content_height)
{
    const LayoutGridRows *kept = grid_kept_rows(context, node);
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
    JustifyContent align = JUSTIFY_START;
    if (flexible) {
        grid_share_fraction_tracks(sizes, floors, weights, count, shared);
    } else if (style->align_content == JUSTIFY_STRETCH) {
        for (int row = 0, seen = 0; row < count && automatic != 0; row++) {
            if (!rows[row].automatic) continue;
            sizes[row] += free_space / automatic
                + (seen++ < free_space % automatic);
        }
    } else {
        align = style_align_content_in_axis(style->align_content, false);
    }
    int starts[GRID_PLACEMENT_ROW_LIMIT];
    for (int row = 0, grown = 0; row < count; row++) {
        starts[row] = rows[row].start + grown
            + grid_content_shift(align, free_space, count, row);
        grown += sizes[row] - rows[row].height;
    }
    grid_move_items(context, node, style, content_width, kept, starts, sizes);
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
    /* Rows whose final sizes or places may differ from the first ones. */
    bool settle_rows = false;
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
    if (!inherited_grid_columns)
        grid_count_repeats(context->sheet, style, false, grid_column_gap,
                           content_width, false);
    else computed_style_set_grid_repeats(style, false, inherited_grid->column_count);
    if (inherited_grid_rows)
        computed_style_set_grid_repeats(style, true, inherited_grid->row_count);
    if (!inherited_grid_rows && flex_track_space_definite)
        grid_count_repeats(context->sheet, style, true, grid_row_gap_base,
                           declared_content_height, !definite_height);
    int declared_grid_columns = inherited_grid_columns
        ? inherited_grid->column_count
        : (int) stylesheet_grid_track_count(
            context->sheet, style, false);
    int explicit_grid_columns = declared_grid_columns;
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
        && grid_implicit_columns_alike(context->sheet, style)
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
            AlignItems alignment = flex_item_alignment(style, &item->style);
            settle_rows = settle_rows
                || computed_style_grid_row_span(&item->style) > 1
                || computed_style_grid_row_end(&item->style) != 0
                || computed_style_grid_subgrid_rows(&item->style)
                || item->style.margin_top_auto
                || item->style.margin_bottom_auto
                || (alignment != ALIGN_STRETCH && alignment != ALIGN_START);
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
        unsigned repeat_start = 0, repeat_tracks = 0;
        bool collapse_empty = false;
        if (!inherited_grid_columns
            && stylesheet_grid_automatic_repeat(context->sheet, style, false,
                   &repeat_start, &repeat_tracks, &collapse_empty))
            repeat_tracks *= computed_style_grid_repeats(style, false);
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
        if (!measure_columns && placement_template.columns > columns)
            track_columns = columns = placement_template.columns;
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
                if (area.column >= 0 && area.column < 32
                    && area.column_span > 0) {
                    uint32_t span_mask = area.column_span >= 32
                        ? UINT32_MAX
                        : (UINT32_C(1) << area.column_span) - 1u;
                    occupied_columns |= span_mask << area.column;
                }
            }
            placement_template.columns = (uint8_t) columns;
            if (measure_columns) track_columns = columns;
        }
        unsigned collapse_shift = repeat_start + (unsigned) grid_column_origin;
        uint32_t column_mask = columns <= 0 ? 0u
            : columns >= 32 ? UINT32_MAX : (UINT32_C(1) << columns) - 1u;
        uint32_t repeat_mask = repeat_tracks == 0 ? 0u
            : repeat_tracks >= 32u ? UINT32_MAX
            : (UINT32_C(1) << repeat_tracks) - 1u;
        uint32_t collapsed = collapse_empty
            && collapse_shift < (unsigned) columns && collapse_shift < 32u
            ? (repeat_mask << collapse_shift) & ~occupied_columns & column_mask
            : 0u;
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
            /*
             * grid-template-areas can enlarge the explicit grid beyond the
             * tracks named by grid-template-columns. Those extra tracks are
             * explicit for line placement, but grid-auto-columns supplies
             * their sizing function just as it does for ordinary implicit
             * tracks.
             */
            StyleGridTrack track = stylesheet_grid_track(
                context->sheet, style, false, explicit_column);
            uint8_t type = track.type;
            unsigned value = track.value;
            int minimum = grid_track_floor(context->sheet, &track,
                                           content_width);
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
            bool bounded = !inherited_grid_columns && track.bounded;
            automatic_minimums[column] = (type == GRID_TRACK_FLEX || bounded)
                && !inherited_grid_columns && track.automatic_minimum;
            if (type == GRID_TRACK_AUTO)
                value = stylesheet_grid_track_fit_cap(context->sheet, value,
                                                      content_width);
            track_values[column] = value > UINT16_MAX
                ? UINT16_MAX : (uint16_t) value;
            track_floors[column] = minimum;
            if (type == GRID_TRACK_FIXED) {
                track_widths[column] = (int) value;
                if (track_widths[column] < minimum) track_widths[column] = minimum;
                if (!bounded) track_floors[column] = track_widths[column];
            } else if (type == GRID_TRACK_PERCENT) {
                track_widths[column] = stylesheet_grid_track_percent(
                    context->sheet, value, content_width);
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
            uint16_t weights[GRID_TRACK_LIMIT];
            for (int column = 0; column < columns; column++)
                weights[column] = track_types[column] == GRID_TRACK_FLEX
                    ? track_values[column] : 0;
            grid_share_fraction_tracks(track_widths, track_floors, weights,
                                       columns, remaining);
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
        if (inherited_grid_columns) free_space = 0;
        (void) layout_content_offset(justify, free_space, visible_columns,
                                     &distributed_gap);
        int track_cursor = rtl ? content_x + content_width : content_x;
        int seen_columns = 0;
        for (int column = 0; column < columns; column++) {
            if (collapsed & (UINT32_C(1) << column)) {
                track_starts[column] = track_cursor;
                continue;
            }
            int shift = grid_content_shift(justify, free_space,
                                           visible_columns, seen_columns);
            if (seen_columns++)
                track_cursor += rtl ? -grid_column_gap : grid_column_gap;
            if (rtl) track_cursor -= track_widths[column];
            track_starts[column] = track_cursor + (rtl ? -shift : shift);
            if (!rtl) track_cursor += track_widths[column];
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
        GridRows rows = {
            .style = style, .known = row_track_heights,
            .starts = row_starts, .extents = row_extents,
            .sized = inherited_grid_rows ? 0 : placement_rows,
            .origin = grid_row_origin, .own_gap = grid_row_gap_base,
            .gap = grid_row_gap_base,
            .basis = definite_height ? declared_content_height : 0,
            .definite = definite_height
        };
        bool flex_rows = false;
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
        } else {
            int row_available = declared_content_height
                - grid_row_gap_base * ((int) explicit_rows - 1);
            if (row_available < 0) row_available = 0;
            int fixed_space = 0;
            uint16_t row_weights[GRID_PLACEMENT_ROW_LIMIT] = {0};
            for (unsigned row = 0; row < explicit_rows; row++) {
                StyleGridTrack track = stylesheet_grid_track(
                    context->sheet, style, true, (int) row);
                int used = grid_row_own_size(context, &rows, &track);
                if (flex_track_space_definite && used == 0)
                    used = grid_track_floor(context->sheet, &track,
                                            rows.basis);
                row_track_heights[row] = used;
                if (track.type == GRID_TRACK_FLEX && track.value != 0) {
                    flex_rows = true;
                    row_weights[row] = track.value;
                } else {
                    fixed_space += used;
                }
            }
            if (flex_track_space_definite && flex_rows) {
                grid_seed_definite_auto_row_contributions(
                    context, node, style, scratch, grid_order,
                    &placement_template, grid_row_origin, explicit_grid_rows,
                    content_width, rows.basis,
                    &(GridColumnGeometry) {
                        .starts = track_starts, .widths = track_widths,
                        .gap = distributed_gap, .rtl = rtl, .top = line->y,
                        .available = row_available,
                        .positioned_box = descendant_positioned_box
                    }, row_track_heights, &fixed_space);
                grid_share_fraction_tracks(row_track_heights,
                    row_track_heights, row_weights, (int) explicit_rows,
                    row_available - fixed_space);
            }
            /* Without fr rows to share with, a floor alone is no size. */
            for (unsigned row = 0; !flex_rows && row < explicit_rows; row++) {
                StyleGridTrack track = stylesheet_grid_track(
                    context->sheet, style, true, (int) row);
                row_track_heights[row] = grid_row_own_size(context, &rows,
                                                           &track);
            }
        }
        /* Backwards, so that no explicit row is overwritten before it has
           moved past the implicit rows above it. */
        bool rows_known = measured_rows <= placement_rows;
        for (int row = placement_rows - 1; row >= 0; row--) {
            int explicit_row = row - grid_row_origin;
            if (explicit_row >= 0 && explicit_row < explicit_grid_rows) {
                row_track_heights[row] = row_track_heights[explicit_row];
            } else {
                StyleGridTrack track = grid_row_track(context, &rows, row);
                row_track_heights[row] = grid_row_own_size(context, &rows,
                                                           &track);
                flex_rows = flex_rows || track.type == GRID_TRACK_FLEX;
            }
            rows_known = rows_known && row_track_heights[row] != 0;
        }
        if (!inherited_grid_rows && flex_track_space_definite && rows_known) {
            int occupied_rows = rows.gap * (placement_rows - 1);
            for (int row = 0; row < placement_rows; row++) {
                occupied_rows += row_track_heights[row];
            }
            int row_free_space = declared_content_height - occupied_rows;
            /* Rows taller than a mere min-height make the box taller. */
            if (!definite_height && row_free_space < 0) row_free_space = 0;
            rows.leading = layout_content_offset(
                style_align_content_in_axis(style->align_content, false),
                row_free_space, placement_rows, &rows.gap);
        }
        row_starts[0] = layout_add_coordinate(line->y, rows.leading);
        grid_start_rows(context, &rows, grid_row_origin + explicit_grid_rows
                            < 1 ? 1
                        : grid_row_origin + explicit_grid_rows
                            > placement_rows ? placement_rows
                        : grid_row_origin + explicit_grid_rows);
        int grid_content_top = line->y;
        GridPlacementState placement_state = placement_template;
        FlexItemIterator *iterator = &scratch->traversal.flex.iterator;
        FlatItem *item = &scratch->traversal.flex.item;
        /* Latest row that already holds a laid-out item. */
        int laid_out_row = -1;
        GridLaidItems laid = {0};
        settle_rows = settle_rows || flex_rows
            || (!inherited_grid_rows && flex_track_space_definite);
        if ((settle_rows || grid_locked_children != 0)
            && grid_children != 0) {
            laid.items = budget_calloc(context->layout->budget,
                                       grid_children, sizeof(*laid.items));
            if (laid.items != NULL) laid.capacity = grid_children;
        }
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
            int row_past = grid_row + item_placement.row_span;
            if (row_past > row_capacity) row_past = row_capacity;
            if (placed && !inherited_grid_rows) {
                for (int row = rows.sized; row < row_past; row++) {
                    rows.sized = row + 1;
                    StyleGridTrack track = grid_row_track(context, &rows,
                                                          row);
                    row_track_heights[row] = grid_row_own_size(
                        context, &rows, &track);
                }
            }
            grid_start_rows(context, &rows, row_past);
            int row_top = row_starts[grid_row];
            bool truncated_inside = context->preview_truncated;
            if (layout_preview_limit_reached(context, row_top)) {
                own_cut = !truncated_inside;
                break;
            }
            GridLaidItem *settled = laid.count < laid.capacity
                ? &laid.items[laid.count++] : NULL;
            if (settled != NULL)
                *settled = (GridLaidItem) {
                    .row = grid_row,
                    .span = row_past - grid_row,
                    .top = row_top,
                    .baseline = -1,
                    .command_start = context->layout->count,
                    .link_start = context->layout->link_count,
                    .control_start = context->layout->control_count,
                    .box_start = context->layout->node_box_count,
                    .node = item->generated_pseudo == PSEUDO_NONE
                        && !item->anonymous_text ? item->node : NULL
                };
            int column = item_placement.column;
            int column_span = item_placement.column_span;
            int assigned_cell_width = grid_area_width(
                track_starts, track_widths, column, column_span, rtl);
            int child_x = track_starts[rtl ? column + column_span - 1 : column];
            if (repeat_column) {
                child_x = layout_clamp_coordinate((int64_t) child_x
                    + (rtl ? -(int64_t) repeated_columns : (int64_t) repeated_columns)
                        * ((int64_t) track_widths[column] + distributed_gap));
            }
            int child_bottom = row_top;
            if (item->anonymous_text) {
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
                if (!layout_anonymous_text(context, item, node, child_x,
                                           row_top, text_width,
                                           &child_bottom)) {
                    budget_free(context->layout->budget, laid.items);
                    budget_free(context->layout->budget, row_tables);
                    flex_order_plan_destroy(grid_order);
                    return false;
                }
                if (settled != NULL) {
                    settled->alignment = flex_item_alignment(style,
                                                             &item->style);
                    settled->extent = child_bottom - row_top;
                    settled->minimum = settled->extent;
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
                        StyleGridTrack track = grid_row_track(
                            context, &rows, row);
                        if (grid_row_grows(&rows, &track)) {
                            definite_cell_height = false;
                            break;
                        }
                    }
                    assigned_cell_height += row_track_heights[row];
                    if (offset != 0) {
                        assigned_cell_height += rows.gap;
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
                            budget_free(context->layout->budget, laid.items);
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
                        assigned.row_gap = rows.gap;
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
                    /* In a row that can still grow, let content extend the
                       stretched item so the row grows below. */
                    StyleGridTrack track = grid_row_track(context, &rows,
                                                          grid_row);
                    context->assigned_grid_definite = definite_height;
                    context->assigned_grid_minimum =
                        (!definite_height
                         || (item->style.min_height_auto
                             && (!item->style.overflow_y_scroll
                                 || item->style.overflow_y_clip_only)
                             && track.automatic_minimum))
                        && track.type == GRID_TRACK_FLEX && track.value != 0
                        && item_placement.row_span == 1;
                }
                /* The grid area is a grid item's containing block (CSS
                   Grid 9.1): with definite rows a percentage height inside
                   the item resolves against the area, not the whole grid.
                   MDN's play editor (`height:100%`) sits in a 1fr row of a
                   fixed-height grid and otherwise claimed the full grid. */
                /* Rows of a grid of automatic height may still grow, so a
                   percentage maximum waits for the final row below. */
                bool maximum_waits = !definite_height
                    && item->style.max_height_percent
                    && item->style.overflow_y_scroll;
                /* An area of undecided height is no basis for percentages,
                   unless its rows are to fill the grid's definite height. */
                int area_basis = definite_cell_height ? assigned_cell_height
                    : item_placement.row_span < measured_rows
                      || style->align_content != JUSTIFY_STRETCH
                    ? 0 : child_containing_height;
                bool child_ok = generated
                    ? layout_generated_area_item(context, item, child_x,
                        row_top, assigned_cell_width,
                        item_justify_self == ALIGN_SELF_STRETCH,
                        area_basis,
                        &child_bottom)
                    : layout_block(
                    context, item->node, &item->parent_style,
                    child_x, row_top, grid_child_width,
                    maximum_waits ? child_containing_height : area_basis,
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
                    budget_free(context->layout->budget, laid.items);
                    budget_free(context->layout->budget, row_tables);
                    flex_order_plan_destroy(grid_order);
                    return false;
                }
                LayoutNodeBox plain;
                const LayoutNodeBox *item_box = flex_item_flow_box(
                    context, item, &plain);
                int item_dy = 0;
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
                }
                if (settled != NULL) {
                    bool scroller = (definite_cell_height || !definite_height)
                        && item->style.overflow_y_scroll
                        && !item->style.overflow_y_clip_only
                        && (item->style.has_height
                            ? item->style.height_percent
                            : item_alignment == ALIGN_STRETCH);
                    settled->dy = item_dy;
                    settled->extent = child_bottom - item_dy - row_top;
                    settled->minimum = scroller
                        ? grid_scroller_minimum(context, &item->style,
                                                grid_child_width)
                        : settled->extent;
                    settled->alignment = item_alignment;
                    /* A height of its own is not stretched, and in a grid of
                       automatic height the final row sizes the item again
                       below. */
                    settled->filled = item_alignment == ALIGN_STRETCH
                        && !scroller && definite_height
                        && (!item->style.has_height
                            || item->style.height_percent);
                    settled->generated_box = generated
                        ? item->generated_box : NULL;
                    if (!generated && !definite_cell_height
                        && computed_style_grid_subgrid_rows(&item->style)) {
                        ComputedStyle resolved = item->style;
                        resolve_padding(context->sheet, &resolved,
                                        assigned_cell_width);
                        resolve_margin(context->sheet, &resolved,
                                       assigned_cell_width);
                        settled->subgrid = true;
                        settled->edges[0] = resolved.margin.top
                            + resolved.border.top + resolved.padding.top;
                        settled->edges[1] = resolved.margin.bottom
                            + resolved.border.bottom + resolved.padding.bottom;
                    }
                    if (item_alignment == ALIGN_BASELINE && item_box != NULL) {
                        settled->baseline = settled->extent;
                        int baseline = 0;
                        if (layout_box_first_text_baseline(
                                context->layout, item_box, &baseline))
                            settled->baseline = baseline - row_top;
                    }
                }
            }
            /* A row is never shorter than its content, an fr one included
               (it is minmax(auto, <flex>), CSS Grid 7.2.4): the later rows
               move down. grid_settle_rows() sizes the rows an item spans, and
               moves what is already in later rows. */
            if (row_past - grid_row == 1
                && child_bottom > row_extents[grid_row]) {
                StyleGridTrack track = grid_row_track(context, &rows,
                                                      grid_row);
                int grown = child_bottom - row_extents[grid_row];
                if (grid_row_grows(&rows, &track)
                    && (row_track_heights[grid_row] <= 0
                        || track.type == GRID_TRACK_FLEX)) {
                    row_extents[grid_row] = child_bottom;
                    for (int later = grid_row + 1; later < rows.count;
                         later++) {
                        row_starts[later] =
                            layout_add_coordinate(row_starts[later], grown);
                        row_extents[later] =
                            layout_add_coordinate(row_extents[later], grown);
                    }
                }
            }
            if (grid_row > laid_out_row) laid_out_row = grid_row;
        }
        /* A provisional (preview) cut inside the grid leaves its rows
           partial. Items laid out before it stay the complete layout's
           own (layout_note_preview_cut) only when nothing below moves
           them by what the cut skipped: fr resharing, deferred alignment
           and align-content use the final rows; a cut inside an item
           leaves that item's row partial, and its row-mates are stretched
           to it; and a later item placed in a row already laid out grows
           it and shifts the rows after it. */
        if (!cut_before && context->preview_truncated) {
            bool moved = settle_rows || (!own_cut && columns != 1);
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
        bool rows_shrunk = grid_settle_rows(context, &rows, &laid,
            !inherited_grid_rows && flex_track_space_definite
                ? declared_content_height : -1);
        LayoutGridRows *kept = (inherited_grid_rows ? !rows_known
                : frame->stretchable && !flex_track_space_definite)
            && !context->measuring && !context->preview_truncated
            ? grid_keep_rows(context, node, rows.count, grid_children)
            : NULL;
        for (int row = 0; kept != NULL && row < rows.count; row++) {
            StyleGridTrack track = grid_row_track(context, &rows, row);
            kept->row[row] = (LayoutGridRow) {
                .start = row_starts[row] - grid_content_top,
                .height = row_extents[row] - row_starts[row],
                .weight = track.type == GRID_TRACK_FLEX ? track.value : 0,
                .automatic = track.type == GRID_TRACK_AUTO
                    && track.value == GRID_TRACK_AUTO_VALUE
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
                bool known = row >= 0 && last < rows.count;
                *kept_item++ = known ? (uint8_t) row : UINT8_MAX;
                *kept_item++ = known ? (uint8_t) last : UINT8_MAX;
            }
            if (row < 0 || last >= rows.count || item->anonymous_text)
                continue;
            int area_height = row_extents[last] - row_starts[row];
            int column = final_placement.column;
            int cell_width = grid_area_width(
                track_starts, track_widths, column,
                final_placement.column_span, rtl);
            resolve_margin(context->sheet, &item->style, cell_width);
            resolve_padding(context->sheet, &item->style, cell_width);
            /* A percentage height resolves against the grid area. */
            if (item->style.has_height && item->style.height_percent
                && !(rows_shrunk && item->style.overflow_y_scroll)) {
                int grown = grid_size_percent_item(context, item, area_height);
                /* It was aligned at its first height. */
                AlignItems alignment = grown == 0 || laid.items == NULL
                    ? ALIGN_START : grid_item_alignment(context, style, item);
                if (alignment == ALIGN_CENTER) grown /= 2;
                if (alignment == ALIGN_CENTER || alignment == ALIGN_END)
                    translate_flex_item(context, item, 0, -grown);
                continue;
            }
            if (item->style.has_height
                && (item->style.height_percent ? rows_shrunk
                    : item->style.max_height_percent
                      && (rows_shrunk || !definite_height))) {
                layout_shrink_grid_scroller(context, item, area_height, true);
                continue;
            }
            if (item->generated_pseudo == PSEUDO_NONE
                && computed_style_grid_subgrid_rows(&item->style)
                && last - row < LAYOUT_ASSIGNED_GRID_TRACK_LIMIT) {
                int sizes[LAYOUT_ASSIGNED_GRID_TRACK_LIMIT];
                for (int i = row; i <= last; i++)
                    sizes[i - row] = row_extents[i] - row_starts[i];
                grid_apply_subgrid_rows(context, item->node, &item->style,
                    cell_width, row_starts + row, sizes, last - row + 1);
            }
            if (item->style.has_height || item->style.margin_top_auto
                || item->style.margin_bottom_auto
                || grid_item_alignment(context, style, item)
                       != ALIGN_STRETCH) continue;
            int height = area_height
                - item->style.margin.top - item->style.margin.bottom;
            if (rows_shrunk && !definite_height
                && !item->style.overflow_y_scroll)
                layout_shrink_grid_item(context, item, height);
            else if (rows_shrunk)
                layout_shrink_grid_scroller(context, item, height, false);
            layout_stretch_grid_item(context, item, height);
        }
        budget_free(context->layout->budget, laid.items);
        int grid_bottom = line->y;
        for (int row = 0; row < rows.count; row++) {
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
                /* Grid lines constrain only descendants whose containing
                   block is this grid. Fixed children use the inherited
                   viewport or transform, just as in ordinary block flow. */
                bool outside = positioned_item->style.fixed_position
                    || descendant_positioned_box->node != node;
                LayoutPositionedDefer deferred = layout_defer_positioned_item(
                    context, &paint_scan, positioned_item,
                    descendant_positioned_box, content_x, grid_content_top,
                    content_width, outside);
                if (deferred == LAYOUT_POSITIONED_DEFER_FAILED) {
                    budget_free(context->layout->budget, row_tables);
                    flex_order_plan_destroy(grid_order);
                    return false;
                }
                if (deferred == LAYOUT_POSITIONED_DEFERRED) continue;
                if (outside) {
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
                    if (!positioned_item->style.fixed_position) {
                        PositionedBox content = {
                            .x = content_x, .y = grid_content_top,
                            .width = content_width,
                            .height = line->y - grid_content_top
                        };
                        if (content.height < declared_content_height)
                            content.height = declared_content_height;
                        grid_align_positioned_item(context, style,
                                                   positioned_item, &content);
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
                int track_bottom = row_extents[rows.count - 1] + style->padding.bottom;
                if (track_bottom > area_bottom) area_bottom = track_bottom;
                if (row_start > 0 && row_start <= rows.count)
                    area_y = row_starts[row_start - 1];
                if (row_end > 1 && row_end <= rows.count + 1)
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
                grid_align_positioned_item(context, style, positioned_item,
                                           &grid_area);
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
