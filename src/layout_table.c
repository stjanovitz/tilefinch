/* Table layout: cell spans, row measurement, and column tracks.
   Split out of layout.c. */

#include "layout_internal.h"
#include "tilefinch/integer_math.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Past this a cell's content is measured no further. */
#define TABLE_CELL_WIDTH_LIMIT 8191

/* Next node of a pre-order walk of `root`'s subtree; `skip` passes over
   the current node's children. */
static lxb_dom_node_t *table_cell_walk_next(lxb_dom_node_t *at,
                                            const lxb_dom_node_t *root,
                                            bool skip)
{
    if (!skip && at->first_child != NULL) return at->first_child;
    while (at != root && at->next == NULL) at = at->parent;
    return at == root ? NULL : at->next;
}

/* Move a box's vertically aligned content down by dy, leaving the box
   itself, its background and interaction regions in place. Work is bounded by
   the box: the index finds the root, links and controls come from the
   range it recorded (everything its layout produced), and boxes from a
   walk of its DOM subtree. Positioned descendants keep their positions. */
void layout_translate_box_contents(LayoutDocument *layout,
                                   lxb_dom_node_t *node, int dy)
{
    if (layout == NULL || node == NULL || dy == 0) return;
    LayoutNodeBox *root = layout_box_for_node_mutable(layout, node);
    if (root == NULL) return;
    size_t root_index = (size_t) (root - layout->node_boxes);
    if (layout->node_interaction_ranges == NULL
        || root_index >= layout->node_interaction_capacity) return;
    size_t command_start = root->scroll_command_start;
    size_t command_end = root->scroll_command_end;
    if (command_start > layout->count) command_start = layout->count;
    if (command_end > layout->count) command_end = layout->count;
    for (size_t i = command_start; i < command_end; i++) {
        layout->commands[i].y += dy;
    }
    const uint32_t *interactions = layout->node_interaction_ranges
        + root_index * LAYOUT_NODE_INTERACTION_STRIDE;
    size_t link_start = interactions[LAYOUT_NODE_LINK_START];
    size_t link_end = interactions[LAYOUT_NODE_LINK_END];
    if (link_end > layout->link_count) link_end = layout->link_count;
    for (size_t i = link_start; i < link_end; i++) {
        layout->performance.table_cell_shift_visits++;
        if (layout->links[i].node != node
            && layout_node_within(layout->links[i].node, node)) {
            layout->links[i].y += dy;
        }
    }
    size_t control_start = interactions[LAYOUT_NODE_CONTROL_START];
    size_t control_end = interactions[LAYOUT_NODE_CONTROL_END];
    if (control_end > layout->control_count)
        control_end = layout->control_count;
    for (size_t i = control_start; i < control_end; i++) {
        layout->performance.table_cell_shift_visits++;
        if (layout->controls[i].node != node
            && layout_node_within(layout->controls[i].node, node)) {
            layout->controls[i].y += dy;
        }
    }
    for (lxb_dom_node_t *at = node->first_child; at != NULL;
         at = table_cell_walk_next(at, node, false)) {
        layout->performance.table_cell_shift_visits++;
        LayoutNodeBox *box = layout_box_for_node_mutable(layout, at);
        if (box != NULL) box->y += dy;
        layout_move_node_inline_fragments(layout, at, 0, dy);
    }
    /* Undo the move for each outermost positioned descendant; a positioned
       box nested in another moves with it. */
    for (lxb_dom_node_t *at = node->first_child; at != NULL;) {
        layout->performance.table_cell_shift_visits++;
        const LayoutNodeBox *box = layout_box_for_node(layout, at);
        bool positioned = box != NULL
            && box->positioned_ancestor_distance != 0;
        if (positioned) translate_node_subtree(layout, at, 0, -dy);
        at = table_cell_walk_next(at, node, positioned);
    }
}


static bool table_is_html_cell(const lxb_dom_node_t *cell)
{
    return cell != NULL && cell->ns == LXB_NS_HTML
        && (document_node_is_tag(cell, LXB_TAG_TD) || document_node_is_tag(cell, LXB_TAG_TH));
}

/* HTML: a cell spans at most 1000 columns and 65534 rows. */
#define TABLE_COLUMN_LIMIT 1000u
#define TABLE_ROW_SPAN_LIMIT 65534u

/* A span attribute by HTML's rules for parsing non-negative integers, one
   when it has none. */
static unsigned table_span_attribute(lxb_dom_node_t *node, const char *name,
                                     unsigned maximum)
{
    size_t length = 0, at = 0;
    const char *text = document_attribute(node, name, &length);
    if (text == NULL) return 1;
    while (at < length && (text[at] == ' ' || text[at] == '\t'
                           || text[at] == '\n' || text[at] == '\r'
                           || text[at] == '\f')) at++;
    if (at < length && text[at] == '+') at++;
    if (at == length || text[at] < '0' || text[at] > '9') return 1;
    unsigned value = 0;
    for (; at < length && text[at] >= '0' && text[at] <= '9'; at++) {
        if (value <= maximum) value = value * 10u + (unsigned) (text[at] - '0');
    }
    return value > maximum ? maximum : value;
}

size_t table_cell_span(lxb_dom_node_t *cell)
{
    unsigned value = table_is_html_cell(cell)
        ? table_span_attribute(cell, "colspan", TABLE_COLUMN_LIMIT) : 1;
    return value == 0 ? 1 : value;
}

/* Zero spans the rest of the row group, where every span ends. */
size_t table_cell_row_span(lxb_dom_node_t *cell)
{
    unsigned value = table_is_html_cell(cell)
        ? table_span_attribute(cell, "rowspan", TABLE_ROW_SPAN_LIMIT) : 1;
    return value == 0 ? TABLE_ROW_SPAN_LIMIT : value;
}

void table_expand_row_spans(LayoutContext *context, const TableTracks *tracks,
                            const ComputedStyle *table_style)
{
    if (tracks == NULL || !tracks->has_row_spans) return;
    for (size_t i = 0; i < tracks->placement_count; i++) {
        const TableCellPlacement *place = &tracks->placements[i];
        if (place->row_span <= 1) continue;
        lxb_dom_node_t *row = place->cell->parent;
        const LayoutNodeBox *cell_box = layout_box_for_node(context->layout,
                                                           place->cell);
        if (row == NULL || cell_box == NULL) continue;
        int end = cell_box->y + cell_box->height;
        unsigned rows = 0;
        /* A rowspan stops at its row group. Unpublished preview rows
           have no box and cannot supply a definite extent yet. */
        for (lxb_dom_node_t *at = row;
             at != NULL && rows < place->row_span; at = at->next) {
            if (!document_node_is_tag(at, LXB_TAG_TR)) continue;
            const LayoutNodeBox *box = layout_box_for_node(context->layout, at);
            if (box == NULL) continue;
            rows++;
            int bottom = box->y + box->height;
            if (bottom > end) end = bottom;
            /* The cell lies on the backgrounds of the rows it reaches. */
            if (rows > 1 && box->scroll_command_start > box->command_start)
                layout_note_float_cover(
                    context, at,
                    &(FloatExclusion) {.node = place->cell, .x = box->x,
                                       .right = box->x + 1, .top = box->y,
                                       .bottom = bottom + 1},
                    1, box->x, box->y, 1, 1);
        }
        if (end <= cell_box->y + cell_box->height) continue;
        ComputedStyle group = row->parent == tracks->table ? *table_style
            : layout_style_for_node(context, row->parent, table_style);
        ComputedStyle row_style = layout_style_for_node(context, row, &group);
        ComputedStyle cell = layout_style_for_node(context, place->cell, &row_style);
        layout_expand_table_cell(context, place->cell, &cell, end - cell_box->y);
    }
}

/* The columns a col, or a colgroup without cols, stands for. */
static size_t table_column_element_span(lxb_dom_node_t *node)
{
    unsigned value = table_span_attribute(node, "span", TABLE_COLUMN_LIMIT);
    return value == 0 ? 1 : value;
}

static size_t table_declared_column_count(lxb_dom_node_t *table)
{
    size_t count = 0;
    for (lxb_dom_node_t *child = table->first_child;
         child != NULL && count < TABLE_COLUMN_LIMIT; child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (document_node_is_tag(child, LXB_TAG_COL)) {
            count += table_column_element_span(child);
            continue;
        }
        if (!document_node_is_tag(child, LXB_TAG_COLGROUP)) continue;
        size_t nested = 0;
        for (lxb_dom_node_t *col = child->first_child;
             col != NULL && count + nested < TABLE_COLUMN_LIMIT; col = col->next) {
            if (col->type == LXB_DOM_NODE_TYPE_ELEMENT
                && document_node_is_tag(col, LXB_TAG_COL)) {
                nested += table_column_element_span(col);
            }
        }
        count += nested != 0
            ? nested : table_column_element_span(child);
    }
    return count > TABLE_COLUMN_LIMIT ? TABLE_COLUMN_LIMIT : count;
}

/* Places the cells of every row (HTML 4.9.12) and counts the columns in
   `tracks->count`. */
static bool table_build_placements(LayoutContext *context,
                                   lxb_dom_node_t *table,
                                   const ComputedStyle *table_style,
                                   TableTracks *tracks)
{
    Budget *budget = context->layout->budget;
    TableCellPlacement *placements = NULL;
    size_t count = 0, capacity = 0, columns = 0;
    size_t declared_columns = table_declared_column_count(table);
    size_t reach = declared_columns;
    /* The row from which on each column is free of the cells above. */
    uint32_t *free_from = NULL;
    size_t tracked = 0;
    uint32_t row_index = 0;
    const lxb_dom_node_t *group = NULL;
    FlatItemIterator rows;
    FlatItem row;
    flat_iterator_init(&rows, context, table, table_style);
    while (flat_iterator_next(&rows, &row)) {
        if (row.anonymous_text
            || row.style.display != DISPLAY_TABLE_ROW) continue;
        if (!layout_cooperate(context, row.node)) goto failed;
        /* No cell reaches into the next row group. */
        if (row.node->parent != group && tracked != 0)
            memset(free_from, 0, tracked * sizeof(*free_from));
        group = row.node->parent;
        row_index++;
        size_t cursor = 0;
        ComputedStyle row_style = layout_style_for_node(
            context, row.node, &row.parent_style);
        for (lxb_dom_node_t *cell = row.node->first_child;
             cell != NULL; cell = cell->next) {
            if (cell->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
            ComputedStyle cell_style = layout_style_for_node(
                context, cell, &row_style);
            if (cell_style.display != DISPLAY_TABLE_CELL) continue;
            size_t span = table_cell_span(cell);
            size_t column = cursor;
            /* The next run of `span` free columns; those never covered by a
               cell above are free. */
            for (size_t at = column; at < tracked && at < column + span;
                 at++) {
                if (free_from[at] > row_index) column = at + 1;
            }
            if (column >= TABLE_COLUMN_LIMIT) break;
            if (span > 1 && declared_columns > column
                && span > declared_columns - column) {
                span = declared_columns - column;
            }
            if (span > TABLE_COLUMN_LIMIT - column)
                span = TABLE_COLUMN_LIMIT - column;
            size_t row_span = table_cell_row_span(cell);
            if (count == capacity) {
                size_t next = capacity == 0 ? 32 : capacity * 2;
                TableCellPlacement *grown = budget_realloc_array(
                    budget, placements, next, sizeof(*grown));
                if (grown == NULL) goto failed;
                placements = grown;
                capacity = next;
            }
            placements[count++] = (TableCellPlacement) {
                .cell = cell,
                .column = (uint16_t) column,
                .column_span = (uint16_t) span,
                .row_span = (uint16_t) row_span,
                .row_column_span = (uint16_t) span
            };
            cursor = column + span;
            if (row_span > 1) {
                tracks->has_row_spans = true;
                if (cursor > tracked) {
                    uint32_t *grown = budget_realloc_array(
                        budget, free_from, cursor, sizeof(*grown));
                    if (grown == NULL) goto failed;
                    memset(grown + tracked, 0,
                           (cursor - tracked) * sizeof(*grown));
                    free_from = grown;
                    tracked = cursor;
                }
                for (size_t at = column; at < cursor; at++)
                    free_from[at] = row_index + (uint32_t) row_span;
            }
            if (cursor > columns) columns = cursor;
            if (column >= reach) reach = column + 1;
        }
    }
    budget_free(budget, free_from);
    /* An auto-layout table has no column past the last one a cell starts
       in or a <col> makes, as in Chromium, which gives a column no cell
       starts in no width: a colspan=1000 cell over two columns makes a
       table two columns wide. A fixed layout keeps the first row's
       columns. */
    if (!(table_style->table_layout_fixed && table_style->has_width)
        && columns > reach) {
        for (size_t i = 0; i < count; i++) {
            TableCellPlacement *placement = &placements[i];
            if (placement->column_span > reach - placement->column) {
                placement->column_span =
                    (uint16_t) (reach - placement->column);
            }
        }
        columns = reach;
    }
    tracks->placements = placements;
    tracks->placement_count = count;
    tracks->count = columns;
    return true;
failed:
    budget_free(budget, free_from);
    budget_free(budget, placements);
    return false;
}

/* Cells are asked for in document order, over and over: look from where the
   last one was found. */
static const TableCellPlacement *table_find_placement(
    TableTracks *tracks, const lxb_dom_node_t *cell)
{
    size_t at = tracks->placement_hint;
    for (size_t i = 0; i < tracks->placement_count; i++, at++) {
        if (at >= tracks->placement_count) at = 0;
        if (tracks->placements[at].cell != cell) continue;
        tracks->placement_hint = at;
        return &tracks->placements[at];
    }
    return NULL;
}

bool table_cell_placement(TableTracks *tracks, lxb_dom_node_t *cell,
                          size_t *column, size_t *column_span)
{
    const TableCellPlacement *placement = tracks == NULL || cell == NULL
        ? NULL : table_find_placement(tracks, cell);
    if (placement == NULL) return false;
    if (column != NULL) *column = placement->column;
    if (column_span != NULL) *column_span = placement->column_span;
    return true;
}

/* The CSS Tables 3 constraints of one column while the widths are worked
   out: its maximum (`preferred`) and content minimum, whether a cell covers
   it (`seen`), whether it has a fixed width (`constrained`, whose maximum is
   then that width, never its minimum), and its largest percentage width in
   hundredths of a percent. */
typedef struct {
    int preferred;
    int minimum;
    int width;
    /* Its part of the room table_spread gives out, or -1 for none. */
    int weight;
    uint16_t percent;
    /* `percent` cut where the columns before it reach 100%. */
    uint16_t points;
    bool seen;
    bool constrained;
    bool percentage;
} TableColumn;

/* The columns of a table, or what one row says of them, with its spanning
   cells: a table keeps one per column and span, shortest span first and
   then by column. */
typedef struct {
    TableColumn *column;
    size_t count;
    size_t capacity;
    TableSpanCell *spans;
    size_t span_count;
    size_t span_capacity;
} TableColumns;

static void table_columns_release(LayoutContext *context,
                                  TableColumns *columns)
{
    budget_free(context->layout->budget, columns->column);
    budget_free(context->layout->budget, columns->spans);
    *columns = (TableColumns) {0};
}

static bool table_columns_reserve(LayoutContext *context,
                                  TableColumns *columns, size_t count)
{
    if (count <= columns->capacity) return true;
    size_t capacity = columns->capacity == 0 ? 8 : columns->capacity * 2;
    if (capacity < count) capacity = count;
    TableColumn *grown = budget_realloc_array(context->layout->budget,
                                              columns->column,
                                              capacity, sizeof(*grown));
    if (grown == NULL) return false;
    memset(grown + columns->capacity, 0,
           (capacity - columns->capacity) * sizeof(*grown));
    columns->column = grown;
    columns->capacity = capacity;
    return true;
}

/* Keeps a spanning cell; equal column and span take the largest widths. */
static bool table_note_span(LayoutContext *context, TableColumns *columns,
                            const TableSpanCell *cell)
{
    size_t low = 0, high = columns->span_count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        const TableSpanCell *other = &columns->spans[middle];
        if (other->span < cell->span
            || (other->span == cell->span && other->column < cell->column))
            low = middle + 1;
        else
            high = middle;
    }
    TableSpanCell *same = columns->spans + low;
    if (low < columns->span_count && same->span == cell->span
        && same->column == cell->column) {
        if (cell->minimum > same->minimum) same->minimum = cell->minimum;
        if (cell->maximum > same->maximum) same->maximum = cell->maximum;
        if (cell->points > same->points) same->points = cell->points;
        return true;
    }
    if (columns->span_count == columns->span_capacity) {
        size_t capacity = columns->span_capacity == 0
            ? 8 : columns->span_capacity * 2;
        TableSpanCell *grown = budget_realloc_array(
            context->layout->budget, columns->spans,
            capacity, sizeof(*grown));
        if (grown == NULL) return false;
        columns->spans = grown;
        columns->span_capacity = capacity;
    }
    memmove(columns->spans + low + 1, columns->spans + low,
            (columns->span_count - low) * sizeof(*cell));
    columns->spans[low] = *cell;
    columns->span_count++;
    return true;
}

/* A width that is a pure percentage (no length part), in hundredths of a
   percent of the table grid. */
static bool table_width_points(const Stylesheet *sheet,
                               const ComputedStyle *style, uint16_t *points)
{
    if (!style->has_width || !style->width_percent
        || style->width_max_content) return false;
    int at = resolve_declared_length(sheet, style->width, true, 10000);
    int twice = resolve_declared_length(sheet, style->width, true, 20000);
    int linear = twice - 2 * at;
    if (linear < -1 || linear > 1) return false;
    if (at < 0) at = 0;
    *points = at > 65535 ? 65535 : (uint16_t) at;
    return true;
}

/* Merge one cell's (or col's, or row's) contribution into a column, as
   Chromium does: minimums take the largest; a fixed-width contribution's
   maximum replaces an auto column's, and auto maximums do not raise a
   fixed column's. */
static void table_column_encompass(TableColumn *column, int min, int max,
                                   bool constrained, bool percent,
                                   uint16_t points)
{
    if (!column->seen) {
        column->minimum = min;
        column->preferred = max;
        column->constrained = constrained;
    } else {
        if (min > column->minimum) column->minimum = min;
        if (column->constrained == constrained) {
            if (max > column->preferred) column->preferred = max;
        } else if (constrained) {
            column->preferred = max;
            column->constrained = true;
        }
    }
    if (column->preferred < column->minimum)
        column->preferred = column->minimum;
    column->seen = true;
    if (percent) {
        column->percentage = true;
        if (points > column->percent) column->percent = points;
    }
}

/* The min-content width of a cell whose content reaches `limit`, where the
   measurement stops. Text and boxes with a width of their own keep the cell
   as wide as they are; pictures, and what is a part of the cell's width,
   still fit into the space there is. */
__attribute__((noinline))
static int table_overflowing_minimum(LayoutContext *context,
                                     lxb_dom_node_t *cell,
                                     const ComputedStyle *row_style,
                                     int limit, bool ignore_own_width)
{
    if (context->intrinsic_without_pictures) return limit;
    context->intrinsic_without_pictures = true;
    /* A width is remembered under its limit, and no other measurement has
       these. One that follows its limit is no width of the content. */
    int wide = limit + TABLE_CELL_WIDTH_LIMIT;
    int width = intrinsic_min_text_width_internal(
        context, cell, row_style, wide, ignore_own_width);
    if (width > limit && width != intrinsic_min_text_width_internal(
            context, cell, row_style, wide + TABLE_CELL_WIDTH_LIMIT,
            ignore_own_width))
        width = limit;
    context->intrinsic_without_pictures = false;
    return width > limit ? width : limit;
}

static bool table_measure_row(LayoutContext *context, lxb_dom_node_t *row,
                              const ComputedStyle *row_parent,
                              int available_width, TableTracks *tracks,
                              TableColumns *columns)
{
    size_t column = 0;
    ComputedStyle row_style = layout_style_for_node(context, row, row_parent);
    for (lxb_dom_node_t *cell = row->first_child; cell != NULL;
         cell = cell->next) {
        if (cell->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        ComputedStyle cell_style = layout_style_for_node(context, cell,
                                                         &row_style);
        if (cell_style.display != DISPLAY_TABLE_CELL) continue;
        const TableCellPlacement *placement = table_find_placement(tracks,
                                                                   cell);
        if (placement == NULL) break;
        column = placement->column;
        size_t span = placement->row_column_span;
        int wanted = 0;
        int floor = 0;
        intrinsic_text_widths(
            context, cell, &row_style, available_width, &wanted, &floor);
        uint16_t points = 0;
        bool percent = table_width_points(context->sheet, &cell_style,
                                          &points);
        bool fixed = cell_style.has_width && !percent
                     && !cell_style.width_max_content;
        if (fixed) {
            /* The min-content measure of a fixed-width cell is its width;
               the column minimum is its content's. Its width is the
               column maximum. */
            floor = intrinsic_min_text_width_internal(
                context, cell, &row_style, available_width, true);
            resolve_padding(context->sheet, &cell_style, available_width);
            int authored = resolve_declared_length(
                context->sheet, cell_style.width,
                cell_style.width_percent, available_width);
            if (!cell_style.box_sizing_border_box) {
                authored += cell_style.padding.left + cell_style.padding.right
                            + cell_style.border.left + cell_style.border.right;
            }
            wanted = authored;
        }
        if (floor >= available_width)
            floor = table_overflowing_minimum(context, cell, &row_style,
                                              available_width, fixed);
        if (wanted < floor) wanted = floor;
        if (tracks->border_collapse) {
            /* Only the inward half of a collapsed border belongs to the
               column track. Apply this after authored-width handling too:
               CSS cell widths include the full border box, while the table
               reserves the two outward halves as its outer gutters. */
            int outward = cell_style.border.left / 2
                          + (cell_style.border.right + 1) / 2;
            wanted = wanted > outward ? wanted - outward : 0;
            floor = floor > outward ? floor - outward : 0;
        }
        if (!table_columns_reserve(context, columns, column + span))
            return false;
        /* A spanning cell waits until every single-column cell is merged
           (table_distribute_spans), which takes off the spacing between
           its columns once the table's columns are known. Its fixed width
           only raises its columns' maximums, as in Chromium: it never
           makes them fixed columns, which an auto cell in another row
           could then no longer widen. */
        if (span > 1) {
            if (!table_note_span(context, columns, &(TableSpanCell) {
                    .minimum = floor, .maximum = wanted, .points = points,
                    .column = (uint16_t) column, .span = (uint16_t) span
                })) return false;
        } else {
            table_column_encompass(&columns->column[column], floor, wanted,
                                   fixed, percent, points);
        }
        column += span;
        if (column > columns->count) columns->count = column;
    }
    return true;
}

/* The halves of the outer cells' borders that a collapsing table keeps
   around its columns and rows. */
static void table_collapsed_gutters(LayoutContext *context,
                                    lxb_dom_node_t *table,
                                    const ComputedStyle *table_style,
                                    TableTracks *tracks)
{
    if (!table_style->table_border_collapse) return;
    tracks->border_collapse = true;
    FlatItemIterator rows;
    FlatItem row;
    size_t measured_rows = 0;
    flat_iterator_init(&rows, context, table, table_style);
    while (flat_iterator_next(&rows, &row)) {
        if (row.anonymous_text
            || row.style.display != DISPLAY_TABLE_ROW) continue;
        if (context->preview_y_limit > 0 && !context->preview_through
            && measured_rows >= LAYOUT_PREVIEW_TABLE_ROW_LIMIT) {
            layout_note_preview_inexact(context, INT_MIN);
            break;
        }
        if (!layout_cooperate(context, row.node)) break;
        int top = 0, bottom = 0;
        ComputedStyle row_style = layout_style_for_node(context, row.node,
                                                        &row.parent_style);
        for (lxb_dom_node_t *cell = row.node->first_child; cell != NULL;
             cell = cell->next) {
            if (cell->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
            ComputedStyle cell_style = layout_style_for_node(
                context, cell, &row_style);
            if (cell_style.display != DISPLAY_TABLE_CELL) continue;
            const TableCellPlacement *placement = table_find_placement(
                tracks, cell);
            if (placement == NULL) break;
            const StyleEdges *border = &cell_style.border;
            if (border->top / 2 > top) top = border->top / 2;
            if (border->bottom - border->bottom / 2 > bottom)
                bottom = border->bottom - border->bottom / 2;
            bool first = placement->column == 0;
            bool last = placement->column + placement->column_span
                >= tracks->count;
            if ((tracks->rtl ? last : first)
                && border->left / 2 > tracks->collapsed_left_gutter)
                tracks->collapsed_left_gutter = border->left / 2;
            if ((tracks->rtl ? first : last)
                && (border->right + 1) / 2 > tracks->collapsed_right_gutter)
                tracks->collapsed_right_gutter = (border->right + 1) / 2;
        }
        if (measured_rows == 0) {
            tracks->first_row = row.node;
            tracks->collapsed_top_gutter = top;
        }
        tracks->collapsed_bottom_gutter = bottom;
        measured_rows++;
    }
}

static size_t table_row_cache_home(lxb_dom_node_t *row, int available_width)
{
    size_t hash = layout_pointer_hash(row);
    hash ^= (size_t) (unsigned) available_width * (size_t) 0x9e3779b1u;
    return hash & (LAYOUT_REUSE_TABLE_ROW_CAPACITY - 1u);
}

static bool table_row_cache_get(LayoutContext *context, lxb_dom_node_t *row,
                                int available_width, TableColumns *columns)
{
    if (context->reuse == NULL || context->container_live) return false;
    if (context->reuse->table_rows == NULL) {
        context->reuse->stats.table_row_misses++;
        return false;
    }
    size_t home = table_row_cache_home(row, available_width);
    for (size_t probe = 0; probe < LAYOUT_REUSE_TABLE_ROW_PROBE_LIMIT;
         probe++) {
        LayoutReuseTableRowEntry *entry = &context->reuse->table_rows[
            (home + probe) & (LAYOUT_REUSE_TABLE_ROW_CAPACITY - 1u)];
        if (entry->row == row
            && entry->available_width == available_width) {
            if (!table_columns_reserve(context, columns, entry->count))
                return false;
            columns->count = entry->count;
            for (size_t i = 0; i < entry->count; i++) {
                columns->column[i] = (TableColumn) {
                    .preferred = entry->preferred[i],
                    .minimum = entry->minimum[i],
                    .percent = entry->percent[i],
                    .seen = (entry->seen >> i) & 1u,
                    .constrained = (entry->constrained >> i) & 1u,
                    .percentage = (entry->percent_columns >> i) & 1u
                };
            }
            for (size_t i = 0; i < entry->span_count; i++)
                if (!table_note_span(context, columns, &entry->spans[i]))
                    return false;
            entry->stamp = ++context->reuse->clock;
            context->reuse->stats.table_row_hits++;
            context->counter_reads += entry->reads_counters;
            return true;
        }
    }
    context->reuse->stats.table_row_misses++;
    return false;
}

static void table_row_cache_put(LayoutContext *context, lxb_dom_node_t *row,
                                int available_width,
                                const TableColumns *columns,
                                bool reads_counters)
{
    if (context->reuse == NULL || columns->count > LAYOUT_REUSE_TABLE_COLUMNS
        || columns->span_count > LAYOUT_TABLE_ROW_SPAN_CELLS) return;
    if (context->reuse->table_rows == NULL) {
        context->reuse->table_rows = budget_calloc(
            context->reuse->budget, LAYOUT_REUSE_TABLE_ROW_CAPACITY,
            sizeof(*context->reuse->table_rows));
        if (context->reuse->table_rows == NULL) return;
        context->reuse->stats.retained_bytes +=
            LAYOUT_REUSE_TABLE_ROW_CAPACITY
            * sizeof(*context->reuse->table_rows);
    }
    size_t home = table_row_cache_home(row, available_width);
    size_t replacement = home;
    uint64_t oldest = UINT64_MAX;
    for (size_t probe = 0; probe < LAYOUT_REUSE_TABLE_ROW_PROBE_LIMIT;
         probe++) {
        size_t slot = (home + probe)
                      & (LAYOUT_REUSE_TABLE_ROW_CAPACITY - 1u);
        LayoutReuseTableRowEntry *entry =
            &context->reuse->table_rows[slot];
        /* A row measured at two widths (an auto-width table's own width,
           then its columns) keeps an entry for each. */
        if (entry->row == NULL
            || (entry->row == row
                && entry->available_width == available_width)) {
            replacement = slot;
            break;
        }
        if (entry->stamp < oldest) {
            oldest = entry->stamp;
            replacement = slot;
        }
    }
    LayoutReuseTableRowEntry *entry =
        &context->reuse->table_rows[replacement];
    *entry = (LayoutReuseTableRowEntry) {
        .row = row,
        .available_width = available_width,
        .count = columns->count,
        .span_count = (uint8_t) columns->span_count,
        .reads_counters = reads_counters,
        .stamp = ++context->reuse->clock
    };
    for (size_t i = 0; i < columns->count; i++) {
        const TableColumn *column = &columns->column[i];
        entry->preferred[i] = column->preferred;
        entry->minimum[i] = column->minimum;
        entry->percent[i] = column->percent;
        entry->seen |= (uint16_t) (column->seen << i);
        entry->constrained |= (uint16_t) (column->constrained << i);
        entry->percent_columns |= (uint16_t) (column->percentage << i);
    }
    if (columns->span_count != 0)
        memcpy(entry->spans, columns->spans,
               columns->span_count * sizeof(*columns->spans));
}

/* A row whose own height or a cell's holds it back while others can take a
   tall table's extra height. */
static bool table_row_height_declared(LayoutContext *context,
                                      const FlatItem *row)
{
    if (row->style.has_height && !row->style.height_percent) return true;
    for (lxb_dom_node_t *cell = row->node->first_child; cell != NULL;
         cell = cell->next) {
        if (cell->type != LXB_DOM_NODE_TYPE_ELEMENT
            || table_cell_row_span(cell) > 1) continue;
        ComputedStyle own = layout_style_for_node(context, cell, &row->style);
        if (own.has_height && !own.height_percent) return true;
    }
    return false;
}

/* The rows of one display group: -1 headers, 0 bodies, 1 footers. */
static bool table_next_group_row(FlatItemIterator *rows, int group,
                                 FlatItem *row)
{
    while (flat_iterator_next(rows, row)) {
        if (row->anonymous_text || row->style.display != DISPLAY_TABLE_ROW)
            continue;
        int own = row->style.order < 0 ? -1 : row->style.order > 0;
        if (own == group) return true;
    }
    return false;
}

/* Moves a laid-out row down and makes it, and the cells that end in it,
   `grown` higher. */
static void table_move_row(LayoutContext *context, FlatItem *row, int moved,
                           int grown)
{
    if (moved != 0) {
        translate_node_subtree(context->layout, row->node, 0, moved);
        layout_keep_anchored(context, row->node, false, 0, moved);
    }
    if (grown <= 0) return;
    const LayoutNodeBox *box = NULL;
    for (lxb_dom_node_t *cell = row->node->first_child; cell != NULL;
         cell = cell->next) {
        box = cell->type == LXB_DOM_NODE_TYPE_ELEMENT
            && table_cell_row_span(cell) <= 1
            ? layout_box_for_node(context->layout, cell) : NULL;
        if (box == NULL) continue;
        ComputedStyle own = layout_style_for_node(context, cell, &row->style);
        if (own.display == DISPLAY_TABLE_CELL)
            layout_expand_table_cell(context, cell, &own,
                                     box->height + grown);
    }
    box = layout_box_for_node(context->layout, row->node);
    row->style.vertical_align = VERTICAL_BASELINE;
    if (box != NULL)
        layout_expand_table_cell(context, row->node, &row->style,
                                 box->height + grown);
}

/* A laid-out row while the cells that span rows get their height. */
typedef struct {
    const lxb_dom_node_t *group;
    int top;
    int height;
    /* A share of the missing height, or -1 for none. */
    int weight;
    bool declared;
    /* A cell that spans further rows starts here. */
    bool spans;
} TableRowSize;

typedef struct {
    uint32_t first;
    uint32_t last;
    int height;
} TableRowSpan;

/* Cells are given their height from the top of the table on, and one within
   the rows of another before that. */
static int table_row_span_order(const void *left, const void *right)
{
    const TableRowSpan *a = left, *b = right;
    if (a->last != b->last) return a->last < b->last ? -1 : 1;
    return a->first == b->first ? 0 : a->first > b->first ? -1 : 1;
}

/* Makes the rows of a spanning cell as high as it needs, as Chromium does:
   the rows in which other spanning cells start grow alike; else those with
   content but no height of their own, and then all with content, by their
   height; and the last row when all are empty. */
static void table_grow_spanned_rows(TableRowSize *rows,
                                    const TableRowSpan *cell)
{
    int64_t missing64 = cell->height;
    int kind = 3;
    for (uint32_t i = cell->first; i <= cell->last; i++) {
        const TableRowSize *row = &rows[i];
        missing64 -= row->height;
        if (i != cell->first) {
            missing64 -= (int64_t) row->top - rows[i - 1].top
                - rows[i - 1].height;
        }
        if (missing64 <= 0) return;
        int own = row->spans && i != cell->first ? 0
            : row->height == 0 ? 3 : row->declared ? 2 : 1;
        if (own < kind) kind = own;
    }
    if (missing64 <= 0) return;
    int missing = missing64 > LAYOUT_COORDINATE_LIMIT
        ? LAYOUT_COORDINATE_LIMIT : (int) missing64;
    int64_t total = 0, seen = 0;
    for (uint32_t i = cell->first; i <= cell->last; i++) {
        TableRowSize *row = &rows[i];
        bool member = kind == 0 ? row->spans && i != cell->first
            : kind == 1 ? row->height != 0 && !row->declared
            : kind == 2 ? row->height != 0 : i == cell->last;
        row->weight = !member ? -1 : kind == 1 || kind == 2 ? row->height : 1;
        if (member) total += row->weight;
    }
    if (total <= 0) return;
    int given = 0;
    for (uint32_t i = cell->first; i <= cell->last; i++) {
        TableRowSize *row = &rows[i];
        /* The gaps between the rows stay. */
        row->top = layout_add_coordinate(row->top, given);
        if (row->weight < 0) continue;
        seen += row->weight;
        int part = (int) (((double) missing * (double) seen + (double) total * 0.5)
                          / (double) total);
        if (part < given) part = given;
        if (part > missing) part = missing;
        row->height = layout_add_coordinate(row->height, part - given);
        given = part;
    }
}

/* A cell that spans rows takes no part in the height of its first one. Once
   every row is laid out, its rows share the height it still needs. Returns
   how much higher the table became. */
__attribute__((noinline))
int table_settle_row_spans(LayoutContext *context, lxb_dom_node_t *table,
                           TableTracks *tracks,
                           const ComputedStyle *table_style)
{
    if (!tracks->has_row_spans) return 0;
    size_t capacity = 0, span_count = 0;
    for (size_t i = 0; i < tracks->placement_count; i++) {
        const TableCellPlacement *place = &tracks->placements[i];
        if (i == 0 || place->cell->parent != place[-1].cell->parent)
            capacity++;
        span_count += place->row_span > 1;
    }
    Budget *budget = context->layout->budget;
    TableRowSize *rows = budget_calloc(budget, capacity, sizeof(*rows));
    TableRowSpan *spans = budget_alloc_array(budget, span_count,
                                             sizeof(*spans));
    size_t count = 0, used = 0;
    int moved = 0;
    if (rows == NULL || spans == NULL) goto out;
    FlatItemIterator iterator;
    FlatItem row;
    /* Rows without cells are empty, and the spans that reach them are not
       counted on them. */
    for (int group = -1; group <= 1; group++) {
        flat_iterator_init(&iterator, context, table, table_style);
        while (table_next_group_row(&iterator, group, &row)) {
            const LayoutNodeBox *box = layout_box_for_node(context->layout,
                                                           row.node);
            if (box == NULL) continue;
            if (!layout_cooperate(context, row.node)) goto out;
            if (count == capacity) {
                if (capacity > SIZE_MAX - 32u) goto out;
                TableRowSize *grown = budget_realloc_array(
                    budget, rows, capacity + 32u, sizeof(*rows));
                if (grown == NULL) goto out;
                rows = grown;
                capacity += 32u;
            }
            rows[count] = (TableRowSize) {
                .group = row.node->parent, .top = box->y,
                .height = box->height,
                .declared = table_row_height_declared(context, &row)
            };
            for (lxb_dom_node_t *cell = row.node->first_child; cell != NULL;
                 cell = cell->next) {
                size_t span = table_cell_row_span(cell);
                if (span <= 1 || used == span_count) continue;
                box = layout_box_for_node(context->layout, cell);
                if (box != NULL)
                    spans[used++] = (TableRowSpan) {
                        (uint32_t) count, (uint32_t) (count + span - 1),
                        box->height
                    };
            }
            count++;
        }
    }
    for (size_t i = 0; i < used; i++) {
        uint32_t last = spans[i].first;
        while (last < spans[i].last && last + 1 < count
               && rows[last + 1].group == rows[last].group) last++;
        spans[i].last = last;
        if (last != spans[i].first) rows[spans[i].first].spans = true;
    }
    if (used > 1) qsort(spans, used, sizeof(*spans), table_row_span_order);
    for (size_t i = 0; i < used; i++) {
        int before = layout_add_coordinate(rows[spans[i].last].top,
                                           rows[spans[i].last].height);
        table_grow_spanned_rows(rows, &spans[i]);
        int grown = layout_subtract_coordinate(
            layout_add_coordinate(rows[spans[i].last].top,
                                  rows[spans[i].last].height), before);
        if (grown == 0) continue;
        moved = layout_add_coordinate(moved, grown);
        for (size_t later = spans[i].last + 1u; later < count; later++)
            rows[later].top = layout_add_coordinate(rows[later].top, grown);
    }
    if (moved == 0) goto out;
    size_t at = 0;
    for (int group = -1; group <= 1; group++) {
        flat_iterator_init(&iterator, context, table, table_style);
        while (at < count && table_next_group_row(&iterator, group, &row)) {
            const LayoutNodeBox *box = layout_box_for_node(context->layout,
                                                           row.node);
            if (box == NULL) continue;
            table_move_row(context, &row, rows[at].top - box->y,
                           rows[at].height - box->height);
            at++;
        }
    }
out:
    budget_free(budget, spans);
    budget_free(budget, rows);
    return moved;
}

/* A row group has no box of its own in the flow; scripts see one around its
   rows, as wide as they are. */
__attribute__((noinline))
bool table_record_groups(LayoutContext *context, lxb_dom_node_t *table,
                         const ComputedStyle *table_style)
{
    for (lxb_dom_node_t *group = table->first_child; group != NULL;
         group = group->next) {
        if (group->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        ComputedStyle style = layout_style_for_node(context, group,
                                                    table_style);
        if (style.display != DISPLAY_TABLE_ROW_GROUP
            && style.display != DISPLAY_TABLE_HEADER_GROUP
            && style.display != DISPLAY_TABLE_FOOTER_GROUP) continue;
        const LayoutNodeBox *first = NULL, *last = NULL;
        for (lxb_dom_node_t *row = group->first_child; row != NULL;
             row = row->next) {
            const LayoutNodeBox *box = row->type == LXB_DOM_NODE_TYPE_ELEMENT
                ? layout_box_for_node(context->layout, row) : NULL;
            if (box == NULL) continue;
            if (first == NULL) first = box;
            last = box;
        }
        if (first == NULL) continue;
        int height = last->y + last->height - first->y;
        size_t end = context->layout->count;
        size_t links = context->layout->link_count;
        size_t controls = context->layout->control_count;
        if (height >= 0
            && !add_node_box(context->layout, group, first->x, first->y,
                             first->width, height, first->width, height,
                             first->width, height, 0, 0, false, false, 0, 0,
                             0, 0, false, false,
                             first->positioned_ancestor_distance > 1
                                 ? first->positioned_ancestor_distance - 1
                                 : 0,
                             true, false, end, end, end, end, links, links,
                             controls, controls)) return false;
    }
    return true;
}

__attribute__((noinline))
void table_share_height(LayoutContext *context, lxb_dom_node_t *table,
                        const ComputedStyle *table_style, int extra)
{
    if (extra <= 0) return;
    /* First count, then move: auto rows of the bodies share the height by
       their own heights, else all rows of the bodies, else all rows. */
    int64_t heights[3] = {0, 0, 0};
    int counts[3] = {0, 0, 0};
    int kind = 2, moved = 0;
    int64_t seen = 0;
    for (int step = 0; step < 6; step++) {
        FlatItemIterator rows;
        FlatItem row;
        int group = step % 3 - 1;
        if (step == 3) {
            if (counts[2] == 0) return;
            kind = counts[0] != 0 ? 0 : counts[1] != 0 ? 1 : 2;
        }
        flat_iterator_init(&rows, context, table, table_style);
        while (table_next_group_row(&rows, group, &row)) {
            const LayoutNodeBox *box = layout_box_for_node(context->layout,
                                                           row.node);
            if (box == NULL) continue;
            if (!layout_cooperate(context, row.node)) return;
            int first = group != 0 ? 2
                : table_row_height_declared(context, &row) ? 1 : 0;
            int height = box->height;
            if (step < 3) {
                for (int at = first; at < 3; at++) {
                    heights[at] += height;
                    counts[at]++;
                }
                continue;
            }
            int grown = 0, before = moved;
            if (first <= kind) {
                seen += heights[kind] != 0 ? height : 1;
                int64_t total = heights[kind] != 0 ? heights[kind]
                                                   : counts[kind];
                grown = (int) (extra * seen / total) - moved;
                if (grown < 0) grown = 0;
                moved += grown;
            }
            table_move_row(context, &row, before, grown);
        }
    }
}

/* A row group has no box of its own: it sticks as what its rows paint. */
__attribute__((noinline))
void layout_sticky_row_groups(LayoutContext *context, lxb_dom_node_t *table,
                              const ComputedStyle *style)
{
    FlatItemIterator rows;
    FlatItem row;
    lxb_dom_node_t *group = NULL;
    StickyRange range = {0};
    flat_iterator_init(&rows, context, table, style);
    for (bool more = true; more;) {
        more = flat_iterator_next(&rows, &row);
        lxb_dom_node_t *parent = more ? document_flat_parent(row.node) : NULL;
        if (parent != group) {
            if (range.node != NULL)
                (void) layout_add_sticky_range(context->layout, &range);
            range.node = NULL;
            group = parent;
        }
        const LayoutNodeBox *box = more && parent != table
            && row.parent_style.sticky_position
            ? layout_box_for_node(context->layout, row.node) : NULL;
        if (box == NULL) continue;
        if (range.node == NULL) {
            const ComputedStyle *own = &row.parent_style;
            range = (StickyRange) {
                .node = group, .command_start = box->command_start,
                .origin_x = box->x, .origin_y = box->y,
                .top = own->has_top ? own->top : INT_MAX,
                .bottom_inset = own->has_bottom ? own->bottom : INT_MAX,
                .left = own->has_left ? own->left : INT_MAX,
                .right_inset = own->has_right ? own->right : INT_MAX,
                .percent_mask = own->inset_percent_mask
            };
        }
        range.command_end = box->command_end;
        range.right_x = layout_add_coordinate(box->x, box->width);
        range.bottom_y = layout_add_coordinate(box->y, box->height);
    }
}

/* The outer half of a collapsed table's border is shared with its outer
   cells: only what is wider than theirs stays with the table, whose padding
   does not apply. */
__attribute__((noinline))
void table_collapse_outer_edges(LayoutContext *context, lxb_dom_node_t *table,
                                ComputedStyle *style)
{
    if (!style->table_border_collapse || style->display != DISPLAY_TABLE)
        return;
    style->padding = (StyleEdges) {0, 0, 0, 0};
    StyleEdges *border = &style->border;
    if ((border->top | border->right | border->bottom | border->left) == 0)
        return;
    FlatItemIterator rows;
    FlatItem row;
    flat_iterator_init(&rows, context, table, style);
    while (flat_iterator_next(&rows, &row)) {
        if (row.anonymous_text || row.style.display != DISPLAY_TABLE_ROW)
            continue;
        StyleEdges cells = {0, 0, 0, 0};
        bool any = false;
        for (lxb_dom_node_t *cell = row.node->first_child; cell != NULL;
             cell = cell->next) {
            if (cell->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
            ComputedStyle own = layout_style_for_node(context, cell,
                                                      &row.style);
            if (own.display != DISPLAY_TABLE_CELL) continue;
            if (!any) {
                cells = own.border;
                any = true;
            }
            cells.right = own.border.right;
        }
        if (!any) continue;
        border->left -= cells.left < border->left ? cells.left : border->left;
        border->right -= cells.right < border->right
            ? cells.right : border->right;
        border->top -= cells.top < border->top ? cells.top : border->top;
        border->bottom -= cells.bottom < border->bottom
            ? cells.bottom : border->bottom;
        return;
    }
}

static bool table_apply_column_constraint(
    LayoutContext *context, ComputedStyle *style, int available_width,
    size_t column, size_t span, TableColumns *columns)
{
    if (column >= TABLE_COLUMN_LIMIT) return true;
    if (span > TABLE_COLUMN_LIMIT - column) span = TABLE_COLUMN_LIMIT - column;
    if (!table_columns_reserve(context, columns, column + span)) return false;
    if (column + span > columns->count) columns->count = column + span;
    if (!style->has_width || style->width_max_content) return true;
    uint16_t points = 0;
    bool percent = table_width_points(context->sheet, style, &points);
    int width = percent ? 0 : resolve_declared_length(
        context->sheet, style->width, style->width_percent, available_width);
    if (width < 0) width = 0;
    /* A col (or colgroup) that spans columns gives each of them its
       width, as HTML's column model and Chromium do. It constrains the
       column's maximum, not its minimum. */
    for (size_t i = 0; i < span; i++)
        table_column_encompass(&columns->column[column + i], 0, width,
                               !percent, percent, points);
    return true;
}

static bool table_measure_columns(
    LayoutContext *context, lxb_dom_node_t *table,
    const ComputedStyle *table_style, int available_width,
    TableColumns *columns)
{
    size_t column = 0;
    for (lxb_dom_node_t *child = table->first_child;
         child != NULL && column < TABLE_COLUMN_LIMIT; child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        bool group = document_node_is_tag(child, LXB_TAG_COLGROUP);
        if (!group && !document_node_is_tag(child, LXB_TAG_COL)) continue;
        ComputedStyle group_style = layout_style_for_node(
            context, child, table_style);
        /* A colgroup's width is the width of each of its columns that
           has none of its own. */
        bool have_columns = false;
        for (lxb_dom_node_t *col = group ? child->first_child : NULL;
             col != NULL && column < TABLE_COLUMN_LIMIT; col = col->next) {
            if (col->type != LXB_DOM_NODE_TYPE_ELEMENT
                || !document_node_is_tag(col, LXB_TAG_COL)) continue;
            have_columns = true;
            size_t span = table_column_element_span(col);
            ComputedStyle col_style = layout_style_for_node(
                context, col, &group_style);
            if (!table_apply_column_constraint(
                    context, col_style.has_width ? &col_style : &group_style,
                    available_width, column, span, columns)) return false;
            column += span;
        }
        if (!have_columns) {
            size_t span = table_column_element_span(child);
            if (!table_apply_column_constraint(context, &group_style,
                                               available_width, column, span,
                                               columns)) return false;
            column += span;
        }
    }
    return true;
}

/* Gives `room` to the columns with a weight, in proportion to it (cumulative,
   so that the parts sum to `room`), or evenly when every weight is zero. */
static void table_spread(TableColumn *columns, size_t count, int room)
{
    int64_t total = 0, seen = 0;
    int members = 0, given = 0;
    for (size_t i = 0; i < count; i++) {
        if (columns[i].weight < 0) continue;
        members++;
        total += columns[i].weight;
    }
    if (room <= 0 || members == 0) return;
    bool even = total == 0;
    if (even) total = members;
    /* A thousand weights near INT_MAX: keep room * seen in range. */
    int shift = 0;
    while ((total >> shift) > INT_MAX) shift++;
    for (size_t i = 0; i < count; i++) {
        if (columns[i].weight < 0) continue;
        seen += even ? 1 : columns[i].weight;
        int part = (int) ((int64_t) room * (seen >> shift)
                          / (total >> shift));
        columns[i].width = layout_add_coordinate(columns[i].width,
                                                 part - given);
        given = part;
    }
}

/* Column percentages cut at 100% in column order (Chromium): a column
   whose percentage would take the grid past 100% keeps only what is left,
   down to none, and stays a percentage column. Returns the points left. */
static int table_column_points(TableColumn *columns, size_t count)
{
    int left = 10000;
    for (size_t i = 0; i < count; i++) {
        int kept = !columns[i].percentage ? 0
            : columns[i].percent < left ? columns[i].percent : left;
        columns[i].points = (uint16_t) kept;
        left -= kept;
    }
    return left;
}

/* CSS Tables 3 width distribution for an auto-layout table, as Chromium
   implements it. Every column has a content minimum and a maximum (a fixed
   column's width, else its max-content). Four guesses grow from all
   minimums: percentage columns to their percentage of the grid, then fixed
   columns to their widths, then auto columns to their max-content. The
   grid's width falls between two guesses, and the columns that grow in
   that step share the room in proportion to what each still asks for.
   Past every maximum, the auto columns take the rest in proportion to
   their maximums, else the fixed columns, else the percentage columns by
   percentage. A grid narrower than every minimum overflows at them. */
static void table_distribute(TableColumn *columns, size_t count, int target)
{
    (void) table_column_points(columns, count);
    int64_t reached = 0;
    bool any[3] = {false, false, false};
    for (size_t i = 0; i < count; i++) {
        TableColumn *column = &columns[i];
        column->width = column->minimum;
        reached += column->minimum;
        any[column->percentage ? 0 : column->constrained ? 1 : 2] = true;
    }
    if ((int64_t) target <= reached) return;
    for (int kind = 0; kind < 3; kind++) {
        int64_t asked = 0;
        for (size_t i = 0; i < count; i++) {
            TableColumn *column = &columns[i];
            int own = column->percentage ? 0 : column->constrained ? 1 : 2;
            int wanted = own != 0 ? column->preferred
                : tilefinch_mul_div_int(target, column->points, 10000);
            column->weight = own != kind ? -1
                : wanted > column->minimum ? wanted - column->minimum : 0;
            if (own == kind) asked += column->weight;
        }
        if ((int64_t) target <= reached + asked) {
            int64_t extra = (int64_t) target - reached;
            table_spread(columns, count,
                         extra > INT_MAX ? INT_MAX : (int) extra);
            return;
        }
        for (size_t i = 0; i < count; i++)
            if (columns[i].weight > 0) columns[i].width += columns[i].weight;
        reached += asked;
    }
    int last = any[2] ? 2 : any[1] ? 1 : 0;
    for (size_t i = 0; i < count; i++) {
        TableColumn *column = &columns[i];
        int own = column->percentage ? 0 : column->constrained ? 1 : 2;
        column->weight = own != last ? -1
            : own == 0 ? column->points : column->width;
    }
    if ((int64_t) target > reached) {
        int64_t extra = (int64_t) target - reached;
        table_spread(columns, count, extra > INT_MAX ? INT_MAX : (int) extra);
    }
}

/* Spanning cells after the single-column ones, as in Chromium: smallest
   span first, ties by starting column. Each cell's minimum and then its
   maximum spread over its columns by the guesses table_distribute makes
   for a whole table, which raise the columns' minimums and maximums.
   A 200px cell over 60px and
   100px columns makes them 75 and 125; a 100px cell over 30px and 300px
   columns leaves them. A percentage cell first gives the part of its
   percentage its percentage columns do not hold to its other columns, in
   proportion to their maximums, which makes them percentage columns. */
static void table_distribute_spans(TableColumns *columns)
{
    for (size_t s = 0; s < columns->span_count; s++) {
        const TableSpanCell *cell = &columns->spans[s];
        TableColumn *column = columns->column + cell->column;
        size_t length = cell->span;
        int surplus = cell->points;
        int64_t others = 0;
        int free_columns = 0;
        for (size_t i = 0; i < length; i++) {
            if (column[i].percentage) {
                surplus -= column[i].percent;
            } else {
                others += column[i].preferred;
                free_columns++;
            }
        }
        for (size_t i = 0; surplus > 0 && i < length; i++) {
            if (column[i].percentage) continue;
            column[i].percent = (uint16_t) (others > 0
                ? surplus * (int64_t) column[i].preferred / others
                : surplus / free_columns);
            column[i].percentage = true;
        }
        /* The widths never fall below the minimums, so the first spread
           gives the new minimums. */
        table_distribute(column, length, cell->minimum);
        for (size_t i = 0; i < length; i++) {
            column[i].minimum = column[i].width;
            if (column[i].preferred < column[i].minimum)
                column[i].preferred = column[i].minimum;
        }
        table_distribute(column, length, cell->maximum);
        for (size_t i = 0; i < length; i++) {
            if (column[i].width > column[i].preferred)
                column[i].preferred = column[i].width;
            column[i].seen = true;
        }
    }
}

/* Merges what each row says of the columns; `columns->count` is final. */
static bool table_measure_rows(LayoutContext *context, lxb_dom_node_t *table,
                               const ComputedStyle *table_style,
                               int available_width, TableTracks *tracks,
                               TableColumns *columns)
{
    int spacing_x = 0, spacing_y = 0;
    if (!tracks->border_collapse)
        style_table_spacing(context->sheet, table, table_style, &spacing_x,
                            &spacing_y);
    FlatItemIterator rows;
    FlatItem row;
    size_t measured_rows = 0;
    TableColumns own = {0};
    bool success = true;
    flat_iterator_init(&rows, context, table, table_style);
    while (success && flat_iterator_next(&rows, &row)) {
        if (row.anonymous_text
            || row.style.display != DISPLAY_TABLE_ROW) continue;
        if (context->preview_y_limit > 0 && !context->preview_through
            && measured_rows >= LAYOUT_PREVIEW_TABLE_ROW_LIMIT) {
            layout_note_preview_inexact(context, INT_MIN);
            break;
        }
        success = layout_cooperate(context, row.node);
        if (!success) break;
        if (own.count != 0)
            memset(own.column, 0, own.count * sizeof(*own.column));
        own.count = own.span_count = 0;
        /* Rows measure (and the row cache keeps) the spans their cells give
           them, which only another row's rowspan can change; the table's
           columns cut them here. */
        if (tracks->has_row_spans || !table_row_cache_get(
                context, row.node, available_width, &own)) {
            uint32_t counter_reads = context->counter_reads;
            success = table_measure_row(context, row.node, &row.parent_style,
                                        available_width, tracks, &own)
                && !context->cancelled;
            if (success && !tracks->has_row_spans)
                table_row_cache_put(context, row.node, available_width, &own,
                                    context->counter_reads != counter_reads);
        }
        for (size_t i = 0; success && i < own.count && i < columns->count;
             i++) {
            const TableColumn *part = &own.column[i];
            if (part->seen)
                table_column_encompass(&columns->column[i], part->minimum,
                                       part->preferred, part->constrained,
                                       part->percentage, part->percent);
        }
        for (size_t i = 0; success && i < own.span_count; i++) {
            TableSpanCell cell = own.spans[i];
            if (cell.column >= columns->count) continue;
            if (cell.span > columns->count - cell.column)
                cell.span = (uint16_t) (columns->count - cell.column);
            int internal = spacing_x * (cell.span - 1);
            cell.minimum = cell.minimum > internal
                ? cell.minimum - internal : 0;
            cell.maximum = cell.maximum > internal
                ? cell.maximum - internal : 0;
            success = table_note_span(context, columns, &cell);
        }
        measured_rows++;
    }
    table_columns_release(context, &own);
    if (success) table_distribute_spans(columns);
    return success;
}

/* CSS table fix-up for a display:table element (not <table>) with no row
   child: consecutive table-cell children form one anonymous row, which
   layout_block.c lays out as that row. Measure those cells so the table
   shrinks to fit them; without this an anonymous-row table measured as
   zero columns and collapsed to its own padding. Only an all-cell run is
   measured here; mixed or text content keeps the previous behaviour. */
static bool table_measure_anonymous_row(
    LayoutContext *context, lxb_dom_node_t *table,
    const ComputedStyle *table_style, int available_width,
    TableColumns *columns)
{
    if (document_node_is_tag(table, LXB_TAG_TABLE)) return true;
    size_t cells = 0;
    FlatItemIterator items;
    FlatItem item;
    flat_iterator_init(&items, context, table, table_style);
    while (flat_iterator_next(&items, &item)) {
        if (!item.anonymous_text
            && (item.style.out_of_flow || item.style.fixed_position)) {
            continue;
        }
        if (item.anonymous_text || item.style.display != DISPLAY_TABLE_CELL)
            return true;
        if (!layout_cooperate(context, item.node)
            || !table_columns_reserve(context, columns, cells + 1))
            return false;
        int wanted = 0;
        int floor = 0;
        intrinsic_text_widths(context, item.node, &item.parent_style,
                              available_width, &wanted, &floor);
        resolve_padding(context->sheet, &item.style, available_width);
        if (item.style.has_width) {
            int authored = resolve_declared_length(
                context->sheet, item.style.width,
                item.style.width_percent, available_width);
            if (!item.style.box_sizing_border_box) {
                authored += item.style.padding.left
                            + item.style.padding.right
                            + item.style.border.left
                            + item.style.border.right;
            }
            if (authored > wanted) wanted = authored;
        }
        columns->column[cells++].preferred = wanted;
    }
    columns->count = cells;
    return true;
}

/* The grid's maximum width for an auto-width table: the columns'
   maximums, widened so each percentage column can have its percentage at
   its maximum and the other columns the rest at theirs (CSS Tables 3 and
   Chromium). Percentages that leave the other columns nothing fill
   `available`. */
static int table_grid_maximum(TableColumns *columns, int available)
{
    int left = table_column_points(columns->column, columns->count);
    int64_t total = 0;
    int64_t others = 0;
    int64_t estimate = 0;
    bool percentage = false;
    for (size_t i = 0; i < columns->count; i++) {
        const TableColumn *column = &columns->column[i];
        total += column->preferred;
        percentage = percentage || column->percentage;
        if (!column->percentage) {
            others += column->preferred;
        } else if (column->points > 0) {
            int64_t needed = (int64_t) column->preferred * 10000
                / column->points;
            if (needed > estimate) estimate = needed;
        }
    }
    if (percentage && others > 0) {
        int64_t needed = left > 0 ? others * 10000 / left : available;
        if (needed > estimate) estimate = needed;
    }
    return layout_clamp_coordinate(estimate > total ? estimate : total);
}

static void table_tracks_empty(LayoutContext *context, TableTracks *tracks)
{
    budget_free(context->layout->budget, tracks->placements);
    budget_free(context->layout->budget, tracks->widths);
    *tracks = (TableTracks) {0};
}

/* Places the cells of a table and measures its columns. */
static bool table_measure(LayoutContext *context, lxb_dom_node_t *table,
                          const ComputedStyle *table_style,
                          int available_width, TableTracks *tracks,
                          TableColumns *columns)
{
    tracks->rtl = computed_style_direction_rtl(table_style);
    if (!table_build_placements(context, table, table_style, tracks)
        || !table_columns_reserve(context, columns, tracks->count))
        return false;
    columns->count = tracks->count;
    if (!table_measure_columns(context, table, table_style, available_width,
                               columns)) return false;
    tracks->count = columns->count;
    table_collapsed_gutters(context, table, table_style, tracks);
    return !context->cancelled
        && table_measure_rows(context, table, table_style, available_width,
                              tracks, columns);
}

/* The width a table's captions need: they wrap rather than widen it more. */
static int table_caption_minimum(LayoutContext *context,
                                 lxb_dom_node_t *table,
                                 const ComputedStyle *table_style, int limit)
{
    int width = 0;
    for (lxb_dom_node_t *child = table->first_child; child != NULL;
         child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT
            || !document_node_is_tag(child, LXB_TAG_CAPTION)) continue;
        int caption = intrinsic_min_text_width(context, child, table_style,
                                               limit);
        if (caption > width) width = caption;
    }
    return width;
}

int table_intrinsic_width(LayoutContext *context, lxb_dom_node_t *table,
                          const ComputedStyle *table_style,
                          int available_width, bool minimum)
{
    if (context == NULL || table == NULL || table_style == NULL
        || available_width <= 0) return 0;
    TableTracks tracks = {0};
    TableColumns columns = {0};
    int width = 0;
    if (!table_measure(context, table, table_style, available_width, &tracks,
                       &columns)) goto out;
    if (columns.count == 0) {
        if (!table_measure_anonymous_row(context, table, table_style,
                                         available_width, &columns)) goto out;
        /* Row groups made blocks: one anonymous cell holds them all. */
        if (columns.count == 0
            && !table_columns_reserve(context, &columns, 1)) goto out;
        TableColumn *only = columns.column;
        for (lxb_dom_node_t *child = columns.count == 0
                 ? table->first_child : NULL;
             child != NULL; child = child->next) {
            if (child->type != LXB_DOM_NODE_TYPE_ELEMENT
                || document_node_is_tag(child, LXB_TAG_CAPTION)) continue;
            int wanted = minimum
                ? intrinsic_min_text_width(context, child, table_style,
                                           available_width)
                : intrinsic_text_width(context, child, table_style,
                                       available_width);
            if (wanted > only->preferred) only->preferred = wanted;
        }
        if (only->preferred != 0 && columns.count == 0) columns.count = 1;
    }
    width = table_style->border.left + table_style->border.right
            + table_style->padding.left + table_style->padding.right;
    if (tracks.border_collapse && columns.count != 0) {
        width += tracks.collapsed_left_gutter + tracks.collapsed_right_gutter;
    } else {
        int spacing_x, spacing_y;
        style_table_spacing(context->sheet, table, table_style, &spacing_x,
                            &spacing_y);
        width = layout_add_coordinate(width,
                                      spacing_x * ((int) columns.count + 1));
    }
    if (minimum && tracks.count != 0) {
        for (size_t i = 0; i < columns.count; i++)
            width = layout_add_coordinate(width, columns.column[i].minimum);
    } else {
        width = layout_add_coordinate(
            width, table_grid_maximum(&columns, available_width));
    }
    int caption = table_caption_minimum(context, table, table_style,
                                        available_width);
    if (caption > width) width = caption;
    if (width > available_width) width = available_width;
out:
    table_columns_release(context, &columns);
    table_tracks_empty(context, &tracks);
    return width;
}

/* Fits the first row's columns to a fixed table (Chromium's order):
   percentages shrink to what the other widths leave, and room left over goes
   to the columns without a width, else to the fixed ones, else to the
   percentages, in proportion. */
static void table_fixed_fit(TableColumn *columns, size_t count,
                            int available)
{
    int fixed = 0, share = 0;
    bool any_auto = false, any_fixed = false;
    for (size_t i = 0; i < count; i++) {
        if (columns[i].percentage)
            share = layout_add_coordinate(share, columns[i].width);
        else if (columns[i].constrained)
            fixed = layout_add_coordinate(fixed, columns[i].width);
        any_fixed = any_fixed
            || (columns[i].constrained && !columns[i].percentage);
        any_auto = any_auto
            || (!columns[i].constrained && !columns[i].percentage);
    }
    int left = available > fixed ? available - fixed : 0;
    bool shrink = share > left;
    for (size_t i = 0; i < count; i++) {
        TableColumn *column = &columns[i];
        bool member = shrink || (!any_auto && !any_fixed) ? column->percentage
            : !column->percentage && column->constrained == !any_auto;
        column->weight = !member ? -1 : any_auto && !shrink ? 0
            : column->width;
        if (shrink && member) column->width = 0;
    }
    table_spread(columns, count, shrink ? left : left - share);
}

/* The widths of a fixed table: its cols, then the cells of its first row. */
static bool table_fixed_first_row_tracks(
    LayoutContext *context, lxb_dom_node_t *table,
    const ComputedStyle *table_style, int available_width,
    TableTracks *tracks, TableColumns *columns)
{
    size_t capacity = columns->count;
    memset(columns->column, 0, columns->count * sizeof(*columns->column));
    columns->count = 0;
    if (!table_measure_columns(context, table, table_style, available_width,
                               columns)) return false;
    size_t count = columns->count;
    for (size_t i = 0; i < count; i++) {
        TableColumn *column = &columns->column[i];
        column->width = !column->percentage ? column->preferred
            : tilefinch_mul_div_int(available_width, column->percent, 10000);
        column->constrained = column->width > 0;
        column->percentage = column->percentage && column->constrained;
    }
    FlatItemIterator rows;
    FlatItem row;
    flat_iterator_init(&rows, context, table, table_style);
    while (flat_iterator_next(&rows, &row)) {
        if (row.anonymous_text
            || row.style.display != DISPLAY_TABLE_ROW) continue;
        ComputedStyle row_style = layout_style_for_node(
            context, row.node, &row.parent_style);
        for (lxb_dom_node_t *cell = row.node->first_child; cell != NULL;
             cell = cell->next) {
            if (cell->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
            ComputedStyle cell_style = layout_style_for_node(
                context, cell, &row_style);
            if (cell_style.display != DISPLAY_TABLE_CELL) continue;
            const TableCellPlacement *placement = table_find_placement(
                tracks, cell);
            if (placement == NULL) break;
            size_t first = placement->column;
            int span = placement->column_span;
            if (first + (size_t) span > count) count = first + (size_t) span;
            if (!cell_style.has_width) continue;
            resolve_padding(context->sheet, &cell_style, available_width);
            int authored = resolve_declared_length(
                context->sheet, cell_style.width,
                cell_style.width_percent, available_width);
            if (!cell_style.box_sizing_border_box) {
                authored += cell_style.padding.left
                            + cell_style.padding.right
                            + cell_style.border.left
                            + cell_style.border.right;
            }
            if (authored < 0) authored = 0;
            int seen = 0;
            for (int i = 0; i < span; i++) {
                int next = tilefinch_mul_div_int(authored, i + 1, span);
                TableColumn *column = &columns->column[first + (size_t) i];
                if (!column->constrained) {
                    column->width = next - seen;
                    column->constrained = true;
                    column->percentage = cell_style.width_percent;
                }
                seen = next;
            }
        }
        if (count > capacity || capacity == 0) break;
        /* Later rows give no widths, but their columns take a share. */
        count = capacity;
        table_fixed_fit(columns->column, count, available_width);
        for (size_t i = 0; i < count; i++)
            if (columns->column[i].width < 1) columns->column[i].width = 1;
        columns->count = count;
        return true;
    }
    columns->count = capacity;
    return false;
}

/* A slot for `table`'s tracks: a free one, else the least recently used
   slot whose table does not enclose `table`. Slots of enclosing tables are
   still in use by their rows, so they are never taken; NULL when every slot
   belongs to one (nesting deeper than LAYOUT_TABLE_TRACK_SLOTS). */
static TableTracks *table_tracks_acquire(LayoutContext *context,
                                         const lxb_dom_node_t *table)
{
    TableTracks *victim = NULL;
    for (size_t i = 0; i < context->table_track_count; i++) {
        TableTracks *slot = &context->table_tracks[i];
        if (slot->table == NULL) return slot;
        if (layout_node_within(table, slot->table)) continue;
        if (victim == NULL || slot->last_use < victim->last_use) {
            victim = slot;
        }
    }
    if (context->table_track_count < LAYOUT_TABLE_TRACK_SLOTS) {
        return &context->table_tracks[context->table_track_count++];
    }
    if (victim != NULL) {
        table_tracks_empty(context, victim);
    }
    return victim;
}

static void table_tracks_release(LayoutContext *context, TableTracks *tracks)
{
    table_tracks_empty(context, tracks);
    if (tracks == &context->table_tracks[context->table_track_count - 1u]) {
        context->table_track_count--;
    }
}

TableTracks *table_tracks_for_table(
    LayoutContext *context, lxb_dom_node_t *table,
    const ComputedStyle *table_style, int available_width)
{
    if (table == NULL || table_style == NULL || available_width < 1) {
        return NULL;
    }
    for (size_t i = 0; i < context->table_track_count; i++) {
        if (context->table_tracks[i].table == table
            && context->table_tracks[i].available_width == available_width) {
            context->table_tracks[i].last_use = ++context->table_track_clock;
            return &context->table_tracks[i];
        }
    }
    TableTracks *tracks = table_tracks_acquire(context, table);
    if (tracks == NULL) return NULL;
    TableColumns columns = {0};
    *tracks = (TableTracks) {
        .table = table, .available_width = available_width,
        .last_use = ++context->table_track_clock
    };
    if (!table_style->table_border_collapse) {
        int spacing_x, spacing_y;
        style_table_spacing(context->sheet, table, table_style, &spacing_x,
                            &spacing_y);
        tracks->spacing_x = (uint8_t) (spacing_x > 255 ? 255 : spacing_x);
        tracks->spacing_y = (uint8_t) (spacing_y > 255 ? 255 : spacing_y);
    }
    if (!table_measure(context, table, table_style, available_width, tracks,
                       &columns) || columns.count == 0) goto failed;
    int grid_available = available_width
                         - tracks->collapsed_left_gutter
                         - tracks->collapsed_right_gutter
                         - (int) tracks->spacing_x
                             * ((int) columns.count + 1);
    if (grid_available < 0) grid_available = 0;
    if (table_style->table_layout_fixed && table_style->has_width
        && !table_fixed_first_row_tracks(context, table, table_style,
                                         grid_available, tracks, &columns))
        goto failed;
    if (!(table_style->table_layout_fixed && table_style->has_width))
        table_distribute(columns.column, columns.count, grid_available);
    tracks->widths = budget_alloc_array(context->layout->budget,
                                        columns.count,
                                        sizeof(*tracks->widths));
    if (tracks->widths == NULL) goto failed;
    tracks->count = columns.count;
    for (size_t i = 0; i < columns.count; i++)
        tracks->widths[i] = columns.column[i].width;
    table_columns_release(context, &columns);
    return tracks;
failed:
    table_columns_release(context, &columns);
    table_tracks_release(context, tracks);
    return NULL;
}

/* A table is never narrower than its columns (CSS Tables 3): the outer width
   it gets for the `outer_width` it was to have. */
__attribute__((noinline))
int table_used_width(LayoutContext *context, lxb_dom_node_t *table,
                     const ComputedStyle *style, int outer_width)
{
    int edges = style->border.left + style->border.right
        + style->padding.left + style->padding.right;
    int caption = table_caption_minimum(context, table, style,
                                        LAYOUT_COORDINATE_LIMIT);
    if (caption > outer_width) outer_width = caption;
    int inside = outer_width - edges;
    TableTracks *tracks = table_tracks_for_table(context, table, style,
                                                 inside < 1 ? 1 : inside);
    if (tracks == NULL) return outer_width;
    int width = layout_clamp_coordinate(
        (int64_t) tracks->collapsed_left_gutter
        + tracks->collapsed_right_gutter
        + (int64_t) tracks->spacing_x * (int64_t) (tracks->count + 1u));
    for (size_t i = 0; i < tracks->count; i++)
        width = layout_add_coordinate(width, tracks->widths[i]);
    if (width <= inside) return outer_width;
    /* The columns stay as they are at that width. */
    tracks->available_width = width;
    return layout_add_coordinate(width, edges);
}

/* Rows directly in an ordinary block, such as a `display: block` table: the
   anonymous table around them is as wide as its columns need. */
__attribute__((noinline))
TableTracks *table_tracks_for_rows(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int available_width)
{
    ComputedStyle table = *style;
    table.display = DISPLAY_TABLE;
    table.padding = table.border = (StyleEdges) {0, 0, 0, 0};
    table.has_width = table.table_layout_fixed = false;
    int width = table_intrinsic_width(context, node, &table, available_width,
                                      false);
    return table_tracks_for_table(context, node, &table, width);
}

static TableTracks *table_tracks_for_cell(
    const LayoutContext *context, const lxb_dom_node_t *cell)
{
    return context && cell && cell->parent == context->placing_table_row
        ? context->placing_row_tracks : NULL;
}

bool table_cell_uses_collapsed_geometry(
    const LayoutContext *context, const lxb_dom_node_t *cell)
{
    const TableTracks *tracks = table_tracks_for_cell(context, cell);
    return tracks != NULL && tracks->border_collapse;
}

/* Whether table_expand_row_spans will size this rowspan cell: the table
   kept tracks and placed it. Others fall back to their own row. */
bool table_cell_row_span_placed(const LayoutContext *context,
                                lxb_dom_node_t *cell)
{
    return table_cell_placement(table_tracks_for_cell(context, cell), cell,
                                NULL, NULL);
}
