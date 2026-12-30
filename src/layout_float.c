/* Bounded CSS float exclusions shared by block and inline formatting.
   Keeping the active set and all band transitions here prevents the two
   formatting paths from acquiring subtly different collision semantics. */

#include "layout_internal.h"

/* The band at the line's top, beside the floats from `first` on: none
   before it may reach that far down. */
static void update_float_band_from(LineState *line, size_t first)
{
    if (!line->floats_enabled) return;
    line->layout->performance.float_band_queries++;
    int left = line->base_left;
    int right = line->base_right;
    line->start_fraction = line->right_fraction = 0;
    for (size_t i = first; i < line->float_count; i++) {
        line->layout->performance.float_exclusion_probes++;
        const FloatExclusion *exclusion = &line_floats(line)[i];
        if (exclusion->top > line->y
            || exclusion->bottom <= line->y) continue;
        if (exclusion->side == FLOAT_LEFT
            && exclusion->right > left) {
            left = exclusion->right;
            line->start_fraction = exclusion->fraction;
        } else if (exclusion->side == FLOAT_RIGHT
                   && exclusion->x < right) {
            right = exclusion->x;
            line->right_fraction = exclusion->fraction;
        }
    }
    left += line->clone_start;
    right -= line->clone_end;
    line->start_x = left;
    line->right = right > left ? right : left;
    line_cursor_set(line, line->start_x);
}

void update_float_band(LineState *line)
{
    update_float_band_from(line, 0);
}

void update_float_bounds(LineState *line)
{
    if (!line->floats_enabled) return;
    for (;;) {
        update_float_band(line);
        if (line->right - line->start_x >= 8 || line->never_wraps) return;
        int next_bottom = INT_MAX;
        for (size_t i = 0; i < line->float_count; i++) {
            line->layout->performance.float_exclusion_probes++;
            const FloatExclusion *exclusion = &line_floats(line)[i];
            if (exclusion->top <= line->y
                && exclusion->bottom > line->y
                && exclusion->bottom < next_bottom) {
                next_bottom = exclusion->bottom;
            }
        }
        if (next_bottom == INT_MAX) {
            line->right = line->start_x + 8;
            return;
        }
        line->y = next_bottom;
    }
}

void update_float_bounds_for_span(LineState *line, int height)
{
    if (!line->floats_enabled || height <= 0) return;
    int left = line->base_left;
    int right = line->base_right;
    int span_bottom = layout_add_coordinate(line->y, height);
    line->layout->performance.float_band_queries++;
    for (size_t i = 0; i < line->float_count; i++) {
        line->layout->performance.float_exclusion_probes++;
        const FloatExclusion *exclusion = &line_floats(line)[i];
        if (exclusion->top >= span_bottom
            || exclusion->bottom <= line->y) continue;
        if (exclusion->side == FLOAT_LEFT && exclusion->right > left) {
            left = exclusion->right;
        } else if (exclusion->side == FLOAT_RIGHT
                   && exclusion->x < right) {
            right = exclusion->x;
        }
    }
    left += line->clone_start;
    right -= line->clone_end;
    line->start_x = left;
    line->right = right > left ? right : left;
    line_cursor_set(line, left);
}

void clear_line_floats(LineState *line, ClearMode clear)
{
    if (!line->floats_enabled || clear == CLEAR_NONE) return;
    int bottom = line->y;
    for (size_t i = 0; i < line->float_count; i++) {
        line->layout->performance.float_exclusion_probes++;
        const FloatExclusion *exclusion = &line_floats(line)[i];
        bool matches = clear == CLEAR_BOTH
            || (clear == CLEAR_LEFT && exclusion->side == FLOAT_LEFT)
            || (clear == CLEAR_RIGHT && exclusion->side == FLOAT_RIGHT);
        if (matches && exclusion->bottom > bottom) {
            bottom = exclusion->bottom;
        }
    }
    line->y = bottom;
    update_float_bounds(line);
}

/* Floats above the flow no longer narrow a line. A negative margin can take
   the flow back to them, so those close above it stay, and the lowest on
   each side, which the container's height and clearance go by. */
static size_t line_drop_passed_floats(LineState *line, FloatExclusion *own,
                                      size_t count, int flow_y)
{
    if (count < 8u) return count;
    size_t kept = 0, lowest[2] = {SIZE_MAX, SIZE_MAX};
    for (size_t i = 0; i < count; i++) {
        size_t *low = &lowest[own[i].side == FLOAT_RIGHT];
        if (*low == SIZE_MAX || own[i].bottom >= own[*low].bottom) *low = i;
    }
    flow_y = layout_subtract_coordinate(flow_y, 128);
    for (size_t i = 0; i < count; i++) {
        line->layout->performance.float_exclusion_probes++;
        if (own[i].bottom > flow_y || i == lowest[0] || i == lowest[1])
            own[kept++] = own[i];
    }
    return kept;
}

/* Takes over the floats a block inside left in the pool. */
void layout_line_take_floats(LineState *line, int flow_y)
{
    LayoutContext *context = line->context;
    size_t start = (size_t) line->float_base + line->float_inherited;
    size_t count = context->float_pool_count <= start ? 0
        : line_drop_passed_floats(line, context->float_pool + start,
                                  context->float_pool_count - start, flow_y);
    if (context->float_pool_count > start)
        context->float_pool_count = start + count;
    line->float_count =
        (uint32_t) (context->float_pool_count - line->float_base);
}

void layout_line_add_float(LineState *line, int flow_y, FloatExclusion added)
{
    LayoutContext *context = line->context;
    FloatExclusion *own = context->float_pool == NULL ? NULL
        : context->float_pool + line->float_base + line->float_inherited;
    size_t count = line->float_count - line->float_inherited;
    /* Now and then: with the flow above them all, none goes. */
    if ((count & 15u) == 0)
        count = line_drop_passed_floats(line, own, count, flow_y);
    line->y = flow_y;
    FloatExclusion *last = count == 0 ? NULL : &own[count - 1u];
    bool left = added.side == FLOAT_LEFT;
    if (last != NULL && last->side == added.side && last->top == added.top
        && last->bottom == added.bottom
        && (left ? last->right == added.x : last->x == added.right)) {
        /* One of a negative width leaves the edge where it is. */
        if (left ? added.right >= last->right : added.x <= last->x) {
            if (left) last->right = added.right;
            else last->x = added.x;
            last->fraction = added.fraction;
        }
        if (last->node == NULL) last->node = added.node;
    } else {
        size_t at = line->float_base + line->float_inherited + count;
        if (at == context->float_pool_capacity) {
            size_t capacity = at == 0 ? 8u : at * 2u;
            FloatExclusion *grown = capacity > LAYOUT_FLOAT_LIMIT ? NULL
                : budget_realloc(line->layout->budget, context->float_pool,
                                 capacity * sizeof(*grown));
            if (grown != NULL) {
                context->float_pool = grown;
                context->float_pool_capacity = capacity;
            }
        }
        if (at < context->float_pool_capacity) {
            context->float_pool[at] = added;
            count++;
        } else if (added.bottom > line->y) {
            line->y = added.bottom;
        }
    }
    line->float_count = line->float_inherited + (uint32_t) count;
    context->float_pool_count = line->float_base + line->float_count;
}

/* The open line starts after what is painted so far: a float is not one of
   its items, and stays in place when text-align moves them. */
void layout_line_leave_painted(LineState *line)
{
    line->command_start = line->layout->count;
    line->link_start = line->layout->link_count;
    line->control_start = line->layout->control_count;
    line->node_box_start = line->layout->node_box_count;
}

int layout_shrink_to_fit_limit(LayoutContext *context, lxb_dom_node_t *node,
                               const ComputedStyle *parent,
                               const ComputedStyle *style, int available)
{
    int margins = style->margin.left + style->margin.right;
    int minimum = intrinsic_min_text_width(context, node, parent,
                                           LAYOUT_COORDINATE_LIMIT)
        + layout_own_margin_extra(context, node, parent, style) - margins;
    minimum = constrain_border_box_width(context, node, parent, style,
                                         available, minimum, NULL) + margins;
    return minimum > available ? minimum : available;
}

bool layout_place_float(LayoutContext *context, lxb_dom_node_t *node,
                        const ComputedStyle *parent,
                        const ComputedStyle *style, LineState *line,
                        int containing_height, int margin_fraction)
{
    if (context == NULL || node == NULL || parent == NULL || style == NULL
        || line == NULL || style->float_mode == FLOAT_NONE) return false;
    int preceding_line_y = line->y;
    int preceding_line_space = line->right - line->x;
    bool preceding_line = line->line_height != 0 || line->line_height_fixed != 0;
    bool may_share_preceding_line = preceding_line
        && style->clear_mode == CLEAR_NONE;
    for (size_t i = 0; may_share_preceding_line && i < line->float_count; i++) {
        if (line_floats(line)[i].top > preceding_line_y) may_share_preceding_line = false;
    }
    /* Keep a fitting right float out of an open left-aligned line's
       baseline accounting, rather than flushing its preceding inline and
       incorrectly starting the following inline on the next line. Reuse
       the existing bounded atomic stack; unsupported alignment/bidi or a
       full stack retains the conservative finalized-line path. */
    bool continue_line = may_share_preceding_line
        && line->text_align == TEXT_ALIGN_LEFT && !line->direction_rtl
        && !line->bidi_pipeline_expected && line->bidi_flow == NULL
        && !line->inline_overflow_ellipsis && line->clamp == NULL
        && line->atomics != NULL && line->atomics->count < LINE_ATOMIC_LIMIT;
    if (style->float_mode == FLOAT_LEFT) {
        /* A left float moves what the open line holds over. Its commands
           are one range until a float is among them, and the block's own
           unless an inline element around the float is still open. */
        continue_line = continue_line && parent->display != DISPLAY_INLINE;
        for (size_t i = 0; continue_line && i < line->atomics->count; i++)
            if (line->atomics->entries[i].mode == LINE_ATOMIC_FLOAT)
                continue_line = false;
        may_share_preceding_line = continue_line;
    }
    bool open_line = preceding_line || line->x != line->start_x;
    int saved_start = line->start_x;
    int saved_cursor = line->x;
    int saved_cursor_fixed = line->x_fixed;
    bool saved_cursor_valid = line->x_fixed_valid;
    if (!continue_line && (line->line_height != 0 || line->line_height_fixed != 0
        || line->x != line->start_x)) {
        layout_flush_line(line);
    }
    int normal_flow_y = line->y;
    /* CSS 2.1 9.5.1: a later float may not be placed above an earlier
       float. */
    for (size_t i = 0; i < line->float_count; i++) {
        line->layout->performance.float_exclusion_probes++;
        if (line_floats(line)[i].top > line->y)
            line->y = line_floats(line)[i].top;
    }
    clear_line_floats(line, style->clear_mode);
    /* Those that end above it cannot hold it back. */
    size_t beside = 0;
    while (beside < line->float_count
           && line_floats(line)[beside].bottom <= line->y) beside++;
    update_float_band_from(line, beside);
    int containing_width = line->base_right - line->base_left;
    int desired_width = 0;
    bool definite_float_width = style->has_width
                                && !style->width_max_content;
    if (definite_float_width) {
        desired_width = resolve_declared_length(
            context->sheet, style->width, style->width_percent,
            containing_width);
        if (!style->box_sizing_border_box) {
            desired_width += style->padding.left + style->padding.right
                + style->border.left + style->border.right;
        }
        desired_width += style->margin.left + style->margin.right;
    }
    int minimum_width = 0;
    if (style->width_max_content) {
        if (computed_style_width_min_content(style)) {
            desired_width = intrinsic_min_text_width_ignoring_own_width(
                context, node, parent, containing_width);
            minimum_width = desired_width;
        } else {
            int limit = computed_style_width_max_content(style)
                ? LAYOUT_COORDINATE_LIMIT : containing_width;
            desired_width = intrinsic_text_width(
                context, node, parent, limit);
            minimum_width = intrinsic_min_text_width_ignoring_own_width(
                context, node, parent, containing_width);
        }
    } else if (!definite_float_width) {
        intrinsic_text_widths(
            context, node, parent, containing_width,
            &desired_width, &minimum_width);
        int filled = layout_ratio_only_item_width(
            context, node, parent, style, containing_width);
        if (filled > desired_width) desired_width = filled;
    }
    /* A negative margin may leave a sized float less than no width. */
    if (!definite_float_width && desired_width < minimum_width)
        desired_width = minimum_width;
    if (!definite_float_width)
        desired_width = layout_add_coordinate(desired_width,
            layout_own_margin_extra(context, node, parent, style));
    if (!definite_float_width && desired_width >= containing_width) {
        desired_width = containing_width;
        if (minimum_width >= containing_width - style->margin.left
                - style->margin.right)
            desired_width = layout_shrink_to_fit_limit(
                context, node, parent, style, containing_width);
    }
    /* CSS 2.1 10.4: max-width then min-width apply to the tentative
       (declared or shrink-to-fit) width, with percentages of the
       containing block. The exclusion must use that used width. */
    {
        int margins = style->margin.left + style->margin.right;
        int border_box = constrain_border_box_width(
            context, node, parent, style, containing_width,
            desired_width - margins, NULL);
        desired_width = border_box + margins;
    }
    if (continue_line && desired_width > preceding_line_space) {
        layout_flush_line(line);
        normal_flow_y = line->y;
        continue_line = false;
        if (style->float_mode == FLOAT_LEFT) may_share_preceding_line = false;
    }
    /* A float that fits beside content already on the line belongs
       at that line's top (CSS 2.1 9.5.1), not below it. Finalize the inline
       commands first so their alignment cannot move the float's subtree;
       keep the finalized flow cursor for subsequent normal content. */
    if (may_share_preceding_line && desired_width <= preceding_line_space) {
        line->y = preceding_line_y;
        beside = 0;
        update_float_band(line);
    }
    int available = line->right - line->start_x;
    int fraction = margin_fraction;
    if (definite_float_width)
        fraction += layout_width_fraction(
            context->sheet, style, style->width, style->width_percent,
            containing_width, desired_width);
    while (desired_width > available
           && (int64_t) (desired_width - available) * 64 + fraction
                  + line->start_fraction + line->right_fraction > 0) {
        int next_bottom = INT_MAX;
        for (size_t i = beside; i < line->float_count; i++) {
            line->layout->performance.float_exclusion_probes++;
            const FloatExclusion *exclusion = &line_floats(line)[i];
            if (exclusion->top <= line->y
                && exclusion->bottom > line->y
                && exclusion->bottom < next_bottom) {
                next_bottom = exclusion->bottom;
            }
        }
        if (next_bottom == INT_MAX) break;
        line->y = next_bottom;
        update_float_band_from(line, beside);
        available = line->right - line->start_x;
    }
    int float_x = style->float_mode == FLOAT_RIGHT
        ? line->right - desired_width : line->start_x;
    int float_top = line->y;
    int float_bottom = float_top;
    if (continue_line && style->float_mode == FLOAT_LEFT) {
        layout_line_shift(line, desired_width);
    }
    lxb_dom_node_t *saved_basis_node = context->percentage_basis_node;
    int saved_basis_width = context->percentage_basis_width;
    context->percentage_basis_node = node;
    context->percentage_basis_width = containing_width;
    size_t float_commands = context->layout->count;
    bool placed = layout_block(context, node, parent, float_x, float_top,
                               desired_width, containing_height, true,
                               &line->positioned_box, &float_bottom);
    context->percentage_basis_node = saved_basis_node;
    context->percentage_basis_width = saved_basis_width;
    if (!placed) return false;
    /* What the float painted moves with the float, not with the line it
       interrupts. Its own lines aligned their text already; text painted
       in a box (an unloaded image's alt text) would otherwise join the
       baseline pass of the line beside the float and grow it. */
    for (size_t i = float_commands; i < context->layout->count; i++)
        if (context->layout->commands[i].type == DRAW_TEXT)
            context->layout->commands[i].radius |= LAYOUT_TEXT_BASELINE_ALIGNED;
    if (continue_line) {
        line->atomics->entries[line->atomics->count++] = (LineAtomic) {
            .node = node, .mode = LINE_ATOMIC_FLOAT,
            .top = float_top, .height = float_bottom - float_top
        };
    }
    if (float_bottom <= float_top) float_bottom = float_top + 1;
    int width = desired_width;
    fraction = layout_carry_fraction(
        &width, fraction + (style->float_mode == FLOAT_RIGHT
                                ? line->right_fraction : line->start_fraction));
    layout_line_add_float(line, normal_flow_y, (FloatExclusion) {
        .x = style->float_mode == FLOAT_RIGHT
            ? float_x + desired_width - width : float_x,
        .right = style->float_mode == FLOAT_RIGHT
            ? float_x + desired_width : float_x + width,
        .fraction = (int8_t) fraction,
        .top = float_top,
        .bottom = float_bottom,
        .side = style->float_mode,
        .node = node
    });
    update_float_band(line);
    if (continue_line) {
        int moved = line->start_x - saved_start;
        line->x = layout_add_coordinate(saved_cursor, moved);
        line->x_fixed = layout_fixed_add(
            saved_cursor_fixed, layout_fixed_from_integer(moved));
        line->x_fixed_valid = saved_cursor_valid;
    } else {
        layout_line_leave_painted(line);
    }
    /* A float is out of flow: the margins before and after it still collapse
       (CSS 2.1 8.3.1), unless a line it ended or its row keeps them apart. */
    if (open_line || line->y != preceding_line_y) {
        line->first_inline_block_collapses_top = false;
        if (line->block_margin != NULL) line->block_margin->valid = false;
    }
    return true;
}
