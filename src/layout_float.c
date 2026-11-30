/* Bounded CSS float exclusions shared by block and inline formatting.
   Keeping the active set and all band transitions here prevents the two
   formatting paths from acquiring subtly different collision semantics. */

#include "layout_internal.h"

void update_float_band(LineState *line)
{
    if (!line->floats_enabled) return;
    line->layout->performance.float_band_queries++;
    int left = line->base_left;
    int right = line->base_right;
    for (size_t i = 0; i < line->float_count; i++) {
        line->layout->performance.float_exclusion_probes++;
        const FloatExclusion *exclusion = &line->floats[i];
        if (exclusion->top > line->y
            || exclusion->bottom <= line->y) continue;
        if (exclusion->side == FLOAT_LEFT
            && exclusion->right > left) {
            left = exclusion->right;
        } else if (exclusion->side == FLOAT_RIGHT
                   && exclusion->x < right) {
            right = exclusion->x;
        }
    }
    line->start_x = left;
    line->right = right > left ? right : left;
    line_cursor_set(line, line->start_x);
}

void update_float_bounds(LineState *line)
{
    if (!line->floats_enabled) return;
    for (;;) {
        update_float_band(line);
        if (line->right - line->start_x >= 8) return;
        int next_bottom = INT_MAX;
        for (size_t i = 0; i < line->float_count; i++) {
            line->layout->performance.float_exclusion_probes++;
            const FloatExclusion *exclusion = &line->floats[i];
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
        const FloatExclusion *exclusion = &line->floats[i];
        if (exclusion->top >= span_bottom
            || exclusion->bottom <= line->y) continue;
        if (exclusion->side == FLOAT_LEFT && exclusion->right > left) {
            left = exclusion->right;
        } else if (exclusion->side == FLOAT_RIGHT
                   && exclusion->x < right) {
            right = exclusion->x;
        }
    }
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
        const FloatExclusion *exclusion = &line->floats[i];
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

void make_float_slot(LineState *line)
{
    if (line->float_count < ACTIVE_FLOAT_LIMIT) return;
    /* Recycle expired exclusions only when admitting a later float. A
       negative-margin block can revisit them before then, whereas a later
       float cannot be placed above its predecessors. Header floats must
       not consume the bounded slots needed by a new row far below them. */
    size_t kept = 0;
    for (size_t i = 0; i < line->float_count; i++) {
        line->layout->performance.float_exclusion_probes++;
        if (line->floats[i].bottom > line->y) {
            line->floats[kept++] = line->floats[i];
        }
    }
    line->float_count = kept;
    if (kept < ACTIVE_FLOAT_LIMIT) return;
    int bottom = line->y;
    for (size_t i = 0; i < line->float_count; i++) {
        line->layout->performance.float_exclusion_probes++;
        if (line->floats[i].bottom > bottom) bottom = line->floats[i].bottom;
    }
    line->y = bottom;
    line->float_count = 0;
    update_float_bounds(line);
}

bool layout_place_float(LayoutContext *context, lxb_dom_node_t *node,
                        const ComputedStyle *parent,
                        const ComputedStyle *style, LineState *line,
                        int containing_height)
{
    if (context == NULL || node == NULL || parent == NULL || style == NULL
        || line == NULL || style->float_mode == FLOAT_NONE) return false;
    int preceding_line_y = line->y;
    int preceding_line_space = line->right - line->x;
    bool preceding_line = line->line_height != 0 || line->line_height_fixed != 0;
    bool may_share_preceding_line = preceding_line
        && style->float_mode == FLOAT_RIGHT && style->clear_mode == CLEAR_NONE
        && line->float_count < ACTIVE_FLOAT_LIMIT;
    for (size_t i = 0; may_share_preceding_line && i < line->float_count; i++) {
        if (line->floats[i].top > preceding_line_y) may_share_preceding_line = false;
    }
    /* Keep a fitting right float out of an open left-aligned line's
       baseline accounting, rather than flushing its preceding inline and
       incorrectly starting the following inline on the next line. Reuse
       the existing bounded atomic stack; unsupported alignment/bidi or a
       full stack retains the conservative finalized-line path. */
    bool continue_line = may_share_preceding_line
        && line->text_align == TEXT_ALIGN_LEFT && !line->direction_rtl
        && !line->bidi_pipeline_expected && line->bidi_flow == NULL
        && !line->inline_overflow_ellipsis && line->clamp_limit == 0
        && line->atomics != NULL && line->atomics->count < LINE_ATOMIC_LIMIT;
    int saved_cursor = line->x;
    int saved_cursor_fixed = line->x_fixed;
    bool saved_cursor_valid = line->x_fixed_valid;
    if (!continue_line && (line->line_height != 0 || line->line_height_fixed != 0
        || line->x != line->start_x)) {
        layout_flush_line(line);
    }
    /* CSS 2.1 9.5.1: a later float may not be placed above an earlier
       float. Advancing through the earlier float row also lets slot
       retirement discard only exclusions we cannot revisit. */
    for (size_t i = 0; i < line->float_count; i++) {
        line->layout->performance.float_exclusion_probes++;
        if (line->floats[i].top > line->y) line->y = line->floats[i].top;
    }
    int normal_flow_y = line->y;
    clear_line_floats(line, style->clear_mode);
    make_float_slot(line);
    update_float_band(line);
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
    } else {
        minimum_width = intrinsic_min_text_width(
            context, node, parent, containing_width);
    }
    if (desired_width < minimum_width) desired_width = minimum_width;
    if (!definite_float_width && desired_width < 8) desired_width = 8;
    if (!definite_float_width && desired_width > containing_width) {
        desired_width = containing_width;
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
    }
    /* A right float that fits beside content already on the line belongs
       at that line's top (CSS 2.1 9.5.1), not below it. Finalize the inline
       commands first so their alignment cannot move the float's subtree;
       keep the finalized flow cursor for subsequent normal content. */
    if (may_share_preceding_line && desired_width <= preceding_line_space) {
        line->y = preceding_line_y;
        update_float_band(line);
    }
    int available = line->right - line->start_x;
    while (desired_width > available) {
        int next_bottom = INT_MAX;
        for (size_t i = 0; i < line->float_count; i++) {
            line->layout->performance.float_exclusion_probes++;
            const FloatExclusion *exclusion = &line->floats[i];
            if (exclusion->top <= line->y
                && exclusion->bottom > line->y
                && exclusion->bottom < next_bottom) {
                next_bottom = exclusion->bottom;
            }
        }
        if (next_bottom == INT_MAX) break;
        line->y = next_bottom;
        update_float_band(line);
        available = line->right - line->start_x;
    }
    if (!definite_float_width && desired_width > available) {
        desired_width = available;
    }
    if (!definite_float_width && desired_width < 8) desired_width = 8;
    int float_x = style->float_mode == FLOAT_RIGHT
        ? line->right - desired_width : line->start_x;
    int float_top = line->y;
    int float_bottom = float_top;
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
    line->floats[line->float_count++] = (FloatExclusion) {
        .x = float_x,
        .right = float_x + desired_width,
        .top = float_top,
        .bottom = float_bottom,
        .side = style->float_mode
    };
    line->y = normal_flow_y;
    update_float_band(line);
    if (continue_line) {
        line->x = saved_cursor;
        line->x_fixed = saved_cursor_fixed;
        line->x_fixed_valid = saved_cursor_valid;
    }
    return true;
}
