/* Flex and flat-item layout: order plans, item iteration, line metrics,
   distribution, and alignment. Split out of layout.c; intrinsic sizing
   lives in layout_intrinsic.c and grid placement in
   layout_grid_placement.c. */

#include "layout_internal.h"
#include "tilefinch/integer_math.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

AlignItems flex_item_alignment(const ComputedStyle *container,
                                      const ComputedStyle *item)
{
    if (item->align_self == ALIGN_SELF_START) return ALIGN_START;
    if (item->align_self == ALIGN_SELF_CENTER) return ALIGN_CENTER;
    if (item->align_self == ALIGN_SELF_END) return ALIGN_END;
    if (item->align_self == ALIGN_SELF_STRETCH) return ALIGN_STRETCH;
    if (item->align_self == ALIGN_SELF_BASELINE) return ALIGN_BASELINE;
    return container->align_items;
}

/* Expand an auto-sized row-flex item to its used cross size after the line's
   tallest item is known. The retained background/border geometry and the
   item's own full-box interaction region grow in place. Ordinary block
   descendants retain their positions; a nested row updates cross alignment. */
static void stretch_flex_item_cross(LayoutContext *context,
                                    const FlatItem *item,
                                    const ComputedStyle *style,
                                    int target_height, bool definite_percent)
{
    LayoutDocument *layout = context->layout;
    lxb_dom_node_t *node = item->node;
    LayoutNodeBox *box = item->generated_pseudo != PSEUDO_NONE
        ? item->generated_box : layout_box_for_node_mutable(layout, node);
    if (box == NULL || target_height < 0) return;
    /* A stretched cross size is definite, even when it equals the content
       height: a `size` container's queries read it, not its contained
       height. */
    if (item->generated_pseudo == PSEUDO_NONE)
        layout_note_contained_height(layout, node, -1);
    if (target_height == box->height) return;
    /* A column's flexible scroll viewport may shrink while its retained
       contents keep their natural extent. Ordinary cross-axis stretching
       still never shrinks non-scrollable content. */
    if (target_height < box->height && !definite_percent
        && (!style->overflow_y_scroll || style->overflow_y_clip_only)) return;
    bool generated = item->generated_pseudo != PSEUDO_NONE;
    size_t box_index = generated ? 0 : (size_t) (box - layout->node_boxes);
    if (!generated && (layout->node_interaction_ranges == NULL
        || box_index >= layout->node_interaction_capacity)) return;
    const uint32_t *interactions =
        generated ? NULL : layout->node_interaction_ranges
        + box_index * LAYOUT_NODE_INTERACTION_STRIDE;
    int old_height = box->height;
    int delta = target_height - old_height;
    int old_bottom = box->y + old_height;
    size_t command_end = box->command_end < layout->count
                         ? box->command_end : layout->count;
    for (size_t i = box->command_start; i < command_end; i++) {
        if (i >= box->scroll_command_start
            && i < box->scroll_command_end) continue;
        DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT) {
            /* A blockified single-line input paints its value/placeholder
               centred in its provisional border box. Unlike normal block
               descendants or a multiline textarea, that anonymous text
               must follow the used cross size, including its shadows.
               Recompute the two centres rather than rounding delta/2 so
               odd sizes and initially undersized boxes keep exact offsets. */
            if (document_node_is_tag(node, LXB_TAG_INPUT)) {
                int offset = (target_height - command->height) / 2
                    - (old_height - command->height) / 2;
                command->y = layout_add_coordinate(command->y, offset);
            }
            continue;
        }
        if (style->border.bottom > 0
            && command->y == old_bottom - style->border.bottom
            && command->height == style->border.bottom) {
            command->y += delta;
        } else if (command->y == box->y
                   && command->height == old_height) {
            command->height = target_height;
        } else if (command->y == box->y + style->border.top
                   && command->height
                      == old_height - style->border.top
                                      - style->border.bottom) {
            command->height += delta;
        }
    }
    if (generated) {
        box->height = target_height;
        box->client_height += delta;
        return;
    }
    size_t link_start =
        interactions[LAYOUT_NODE_LINK_START] < layout->link_count
        ? interactions[LAYOUT_NODE_LINK_START] : layout->link_count;
    size_t link_end =
        interactions[LAYOUT_NODE_LINK_END] < layout->link_count
        ? interactions[LAYOUT_NODE_LINK_END] : layout->link_count;
    for (size_t i = link_start; i < link_end; i++) {
        LinkRegion *link = &layout->links[i];
        if (link->node == node) {
            link->x = box->x;
            link->y = box->y;
            link->width = box->width;
            link->height = target_height;
        }
    }
    size_t control_start =
        interactions[LAYOUT_NODE_CONTROL_START] < layout->control_count
        ? interactions[LAYOUT_NODE_CONTROL_START] : layout->control_count;
    size_t control_end =
        interactions[LAYOUT_NODE_CONTROL_END] < layout->control_count
        ? interactions[LAYOUT_NODE_CONTROL_END] : layout->control_count;
    for (size_t i = control_start; i < control_end; i++) {
        ControlRegion *control = &layout->controls[i];
        if (control->node == node) {
            control->y = box->y;
            control->height = target_height;
        }
    }
    box->height = target_height;
    box->client_height += delta;
    if (box->content_height < box->client_height) {
        box->content_height = box->client_height;
    }
    /* A nested auto-height row was aligned at its natural height before
       its parent stretched it. Its own center/end-aligned children must
       follow the new used cross size, not remain pinned to the top. Apply
       only the difference: replaying alignment would double the old offset.
       Wrapping rows require line distribution and stay on their existing
       path; this is the single-line cross-axis correction. */
    if ((style->display == DISPLAY_FLEX
         || style->display == DISPLAY_INLINE_FLEX)
        && (style->flex_direction == FLEX_ROW
            || style->flex_direction == FLEX_ROW_REVERSE)
        && !style->flex_wrap) {
        int edges = style->padding.top + style->padding.bottom
                    + style->border.top + style->border.bottom;
        int old_content = old_height - edges;
        int new_content = target_height - edges;
        FlatItemIterator iterator;
        FlatItem item;
        flat_iterator_init(&iterator, context, node, style);
        while (flat_iterator_next(&iterator, &item)) {
            if (item.style.out_of_flow || item.style.fixed_position) continue;
            const LayoutNodeBox *child = layout_box_for_node(layout, item.node);
            if (child == NULL) continue;
            int outer = child->height + item.style.margin.top
                        + item.style.margin.bottom;
            int old_free = old_content > outer ? old_content - outer : 0;
            int new_free = new_content > outer ? new_content - outer : 0;
            AlignItems alignment = flex_item_alignment(style, &item.style);
            int offset = 0;
            if (item.style.margin_top_auto) {
                offset = item.style.margin_bottom_auto
                    ? new_free / 2 - old_free / 2 : new_free - old_free;
            } else if (!item.style.margin_bottom_auto) {
                if (alignment == ALIGN_CENTER)
                    offset = new_free / 2 - old_free / 2;
                else if (alignment == ALIGN_END)
                    offset = new_free - old_free;
            }
            if (offset != 0)
                translate_node_subtree(layout, item.node, 0, offset);
        }
    }
}

static void translate_flex_item(LayoutDocument *layout, const FlatItem *item,
                                int dx, int dy);

/* Final content-sized grid tracks are definite for stretched items. Carry
   that size through percentage-height descendants, including lifted
   display:contents children, without laying out the entire row twice. */
static void stretch_definite_item(LayoutContext *context, const FlatItem *item,
                                  int target_height, unsigned depth,
                                  bool flex_cross, bool definite_percent,
                                  bool column_growth)
{
    const LayoutNodeBox *box = flex_item_box(context->layout, item);
    if (box == NULL || target_height < 0 || depth >= 16 ||
        (target_height == box->height && column_growth) ||
        (!flex_cross && !column_growth && target_height <= box->height) ||
        (target_height < box->height && !definite_percent)) return;
    if (flex_cross && !box->unresolved_descendant_height) {
        stretch_flex_item_cross(context, item, &item->style,
                                target_height, definite_percent);
        return;
    }
    int old_height = box->height;
    ComputedStyle style = item->style;
    resolve_padding(context->sheet, &style, box->width);
    int edges = style.padding.top + style.padding.bottom
                + style.border.top + style.border.bottom;
    ComputedStyle sized = style;
    sized.has_height = true;
    sized.height_percent = false;
    sized.height = target_height - (style.box_sizing_border_box ? 0 : edges);
    target_height = style_content_height(context->sheet, &sized, box->width,
                                         target_height) + edges;
    if ((!flex_cross && !column_growth && target_height <= old_height)
        || (target_height < old_height && !definite_percent)) return;
    int old_content = old_height > edges ? old_height - edges : 0;
    int content = target_height > edges ? target_height - edges : 0;
    bool column = (style.display == DISPLAY_FLEX
                   || style.display == DISPLAY_INLINE_FLEX)
                  && (style.flex_direction == FLEX_COLUMN
                      || style.flex_direction == FLEX_COLUMN_REVERSE)
                  && !style.flex_wrap;
    bool row = (style.display == DISPLAY_FLEX || style.display == DISPLAY_INLINE_FLEX)
        && !column && !style.flex_wrap;
    FlexOrderPlan order = {0};
    if (column && !flex_order_plan_build(&order, context, item->node, &style)) return;
    stretch_flex_item_cross(context, item, &style, target_height, definite_percent);
    box = flex_item_box(context->layout, item);
    if (box == NULL || box->height != target_height) {
        flex_order_plan_destroy(&order);
        return;
    }
    if (column_growth && style.has_height && style.height_percent
        && layout_replaced_element_tag(item->node)) {
        /* The replaced content is in the scrollable command range, which
           the decoration stretch intentionally leaves alone. Its image
           slot also needs the new CSS height; fit is applied at paint. */
        LayoutDocument *layout = context->layout;
        size_t end = box->scroll_command_end < layout->count
            ? box->scroll_command_end : layout->count;
        for (size_t i = box->scroll_command_start; i < end; i++) {
            DrawCommand *command = &layout->commands[i];
            if (command->type == DRAW_IMAGE && command->image != NULL
                && command->image->node == item->node
                && !command->image->is_background && !command->image->is_mask)
                command->height = content;
        }
    }
    bool reverse = style.flex_direction == FLEX_COLUMN_REVERSE;
    FlexItemIterator iterator;
    FlatItem child;
    size_t count = 0;
    size_t auto_margins = 0;
    size_t growers = 0;
    int used = 0;
    if (column) {
        flex_iterator_init(&iterator, context, item->node, &style, &order);
        while (flex_iterator_next(&iterator, &child)) {
            if (child.style.out_of_flow || child.style.fixed_position) continue;
            const LayoutNodeBox *child_box = flex_item_box(context->layout, &child);
            if (child_box == NULL) continue;
            if (count++) used = layout_add_coordinate(used, style.row_gap);
            if (child.style.flex_grow) growers++;
            used = layout_add_coordinate(used, child_box->height
                + child.style.margin.top + child.style.margin.bottom);
            auto_margins += child.style.margin_top_auto
                            + child.style.margin_bottom_auto;
        }
    }
    int growth = 0;
    flex_iterator_init(&iterator, context, item->node, &style, column ? &order : NULL);
    while (flex_iterator_next(&iterator, &child)) {
        if (child.style.fixed_position) continue;
        const LayoutNodeBox *child_box = flex_item_box(context->layout, &child);
        if (child_box == NULL) continue;
        int old_child_height = child_box->height;
        resolve_padding(context->sheet, &child.style, box->width);
        int child_edges = child.style.padding.top + child.style.padding.bottom
            + child.style.border.top + child.style.border.bottom;
        bool positioned = child.style.out_of_flow
            && (style.relative_position || style.out_of_flow);
        int reference = positioned
            ? target_height - style.border.top - style.border.bottom : content;
        if (!child.anonymous_text && child.generated_pseudo == PSEUDO_NONE
            && child.style.has_height && child.style.height_percent) {
            int height = style_content_height(context->sheet, &child.style,
                                              box->width, reference);
            stretch_definite_item(context, &child, height + child_edges,
                                  depth + 1, flex_cross, flex_cross || column_growth,
                                  column_growth);
        } else if (positioned && !child.style.has_height
                   && child.style.has_top && child.style.has_bottom
                   && !child.anonymous_text && child.generated_pseudo == PSEUDO_NONE) {
            int padding_height = reference;
            int top = resolve_declared_length(context->sheet, child.style.top,
                (child.style.inset_percent_mask & STYLE_INSET_TOP_PERCENT) != 0, padding_height);
            int bottom = resolve_declared_length(context->sheet, child.style.bottom,
                (child.style.inset_percent_mask & STYLE_INSET_BOTTOM_PERCENT) != 0, padding_height);
            int height = padding_height - top - bottom
                - child.style.margin.top - child.style.margin.bottom;
            stretch_definite_item(context, &child, height, depth + 1,
                                  flex_cross, flex_cross || column_growth,
                                  column_growth);
        } else if (column_growth && column && growers == 1
                   && child.style.flex_grow >= 1000 && !child.style.has_height
                   && !child.style.out_of_flow && !child.anonymous_text
                   && child.generated_pseudo == PSEUDO_NONE
                   && child.style.max_height == STYLE_LENGTH_NONE
                   && content > used) {
            /* A nested column that just acquired a definite size can
               distribute its surplus to a single auto-sized grower. */
            stretch_definite_item(context, &child,
                layout_add_coordinate(old_child_height, content - used),
                depth + 1, false, false, true);
        } else if (row && !child.style.out_of_flow && !child.style.has_height
                   && !child.style.margin_top_auto && !child.style.margin_bottom_auto
                   && flex_item_alignment(&style, &child.style) == ALIGN_STRETCH) {
            stretch_definite_item(context, &child, content
                - child.style.margin.top - child.style.margin.bottom, depth + 1,
                flex_cross, false, column_growth);
        }
        child_box = flex_item_box(context->layout, &child);
        int added = child_box != NULL ? child_box->height - old_child_height : 0;
        if (column_growth && positioned && !child.style.has_top
            && child.style.has_bottom
            && !(child.style.inset_percent_mask & STYLE_INSET_BOTTOM_PERCENT))
            translate_flex_item(context->layout, &child, 0, content - old_content - added);
        /* An absolutely positioned child of a flex box keeps its static
           cross alignment when the box and its own percentages change. */
        if (column_growth && positioned && row
            && !child.style.has_top && !child.style.has_bottom) {
            AlignItems alignment = flex_item_alignment(&style, &child.style);
            int delta = content - old_content - added;
            if (alignment == ALIGN_CENTER)
                translate_flex_item(context->layout, &child, 0,
                    (content - old_child_height - added) / 2
                    - (old_content - old_child_height) / 2);
            else if (alignment == ALIGN_END)
                translate_flex_item(context->layout, &child, 0, delta);
        }
        if (row && !child.style.out_of_flow && added != 0) {
            int old_outer = old_child_height + child.style.margin.top + child.style.margin.bottom;
            int before = content > old_outer ? content - old_outer : 0;
            int after = content > old_outer + added ? content - old_outer - added : 0;
            int offset = 0;
            AlignItems alignment = flex_item_alignment(&style, &child.style);
            if (child.style.margin_top_auto)
                offset = child.style.margin_bottom_auto ? after / 2 - before / 2 : after - before;
            else if (!child.style.margin_bottom_auto)
                offset = alignment == ALIGN_CENTER ? after / 2 - before / 2
                    : alignment == ALIGN_END ? after - before : 0;
            if (offset) translate_flex_item(context->layout, &child, 0, offset);
        }
        if ((column || (flex_cross && !row)) && !child.style.out_of_flow) {
            int offset = reverse ? -growth - added : growth;
            if (offset) translate_flex_item(context->layout, &child, 0, offset);
            growth = layout_add_coordinate(growth, added);
        }
    }
    if (column && count != 0) {
        size_t index = 0, seen_margins = 0;
        int before = old_content > used ? old_content - used : 0;
        int after = content > used + growth ? content - used - growth : 0;
        /* `end`/`start` follow the writing mode, not the reversed main axis;
           unsafe center keeps centering when nothing overflows. */
        JustifyContent justify = style_align_content_in_axis(style.justify_content, reverse);
        if (justify == JUSTIFY_UNSAFE_CENTER) justify = JUSTIFY_CENTER;
        flex_iterator_init(&iterator, context, item->node, &style, &order);
        while (flex_iterator_next(&iterator, &child)) {
            if (child.style.out_of_flow || child.style.fixed_position
                || flex_item_box(context->layout, &child) == NULL) continue;
            int extra = after - before;
            int offset = 0;
            if (auto_margins) {
                seen_margins += reverse ? child.style.margin_bottom_auto
                                        : child.style.margin_top_auto;
                offset = tilefinch_mul_div_int(after, seen_margins, auto_margins)
                    - tilefinch_mul_div_int(before, seen_margins, auto_margins);
            } else if (justify == JUSTIFY_CENTER) offset = after / 2 - before / 2;
            else if (justify == JUSTIFY_END) offset = extra;
            else if (justify == JUSTIFY_SPACE_BETWEEN && count > 1)
                offset = tilefinch_mul_div_int(after, index, count - 1)
                    - tilefinch_mul_div_int(before, index, count - 1);
            else if (justify == JUSTIFY_SPACE_AROUND)
                offset = tilefinch_mul_div_int(after, 2 * index + 1, 2 * count)
                    - tilefinch_mul_div_int(before, 2 * index + 1, 2 * count);
            else if (justify == JUSTIFY_SPACE_EVENLY)
                offset = tilefinch_mul_div_int(after, index + 1, count + 1)
                    - tilefinch_mul_div_int(before, index + 1, count + 1);
            if (reverse) offset = target_height - old_height - offset;
            if (offset) translate_flex_item(context->layout, &child, 0, offset);
            if (auto_margins) seen_margins += reverse ? child.style.margin_top_auto
                                                     : child.style.margin_bottom_auto;
            index++;
        }
    }
    flex_order_plan_destroy(&order);
}

void layout_stretch_grid_item(LayoutContext *context, const FlatItem *item,
                              int target_height)
{
    stretch_definite_item(context, item, target_height, 0, false, false, false);
}

/* A scroll container in a grid row that final fr sizing shrank takes the
   row's height (stretched) or its percentage of the area (`percent_of_area`
   with the area height); its content keeps its extent and scrolls. */
void layout_shrink_grid_scroller(LayoutContext *context, const FlatItem *item,
                                 int target_height, bool percent_of_area)
{
    const LayoutNodeBox *box = flex_item_box(context->layout, item);
    if (box == NULL || !item->style.overflow_y_scroll
        || item->style.overflow_y_clip_only) return;
    ComputedStyle style = item->style;
    resolve_padding(context->sheet, &style, box->width);
    int edges = style.padding.top + style.padding.bottom
        + style.border.top + style.border.bottom;
    if (percent_of_area)
        target_height = style_content_height(context->sheet, &style,
                                             box->width, target_height)
            + edges;
    if (target_height < edges) target_height = edges;
    if (target_height >= box->height) return;
    stretch_flex_item_cross(context, item, &style, target_height, false);
}

void layout_expand_table_cell(LayoutContext *context, lxb_dom_node_t *cell,
                              const ComputedStyle *style, int height)
{
    const LayoutNodeBox *box = layout_box_for_node(context->layout, cell);
    if (box == NULL || height <= box->height) return;
    int free_height = height - box->height;
    FlatItem item = {.node = cell};
    stretch_flex_item_cross(context, &item, style, height, false);
    if (style->vertical_align == VERTICAL_MIDDLE
        || style->vertical_align == VERTICAL_BOTTOM)
        translate_table_cell_contents(context->layout, cell,
            style->vertical_align == VERTICAL_MIDDLE
                ? (free_height + 1) / 2 : free_height);
}

/* A cheap, exact sizing path for the simple automatic items that often
   surround a single growing app panel. Decline anything that would need
   actual block layout. Do not publish a speculative layout or run the
   display-list traversal a second time. */
bool layout_simple_column_basis(LayoutContext *context, const FlatItem *item,
                                int width, int *basis)
{
    const ComputedStyle *style = &item->style;
    if (style->flex_grow != 0 || style->content_visibility != 0) return false;
    if (item->anonymous_text) {
        size_t length = 0;
        const char *text = layout_text_data(item->node, &length);
        if (!text || !length || length > 32 || style->letter_spacing_fixed != 0
            || style->text_transform != 0 || computed_style_direction_rtl(style)
            || computed_style_word_break(style) != WORD_BREAK_NORMAL
            || computed_style_overflow_wrap(style) != OVERFLOW_WRAP_NORMAL)
            return false;
        /* A single short ASCII word has no forced/wrap opportunities and
           no mixed-face or bidi strut. Reject the narrow cross-size case. */
        for (size_t i = 0; i < length; i++) {
            unsigned char c = (unsigned char) text[i];
            if (c < 'A' || (c > 'Z' && c < 'a') || c > 'z') return false;
        }
        const FontFace *face = font_context_face(
            context->fonts, context->web_fonts, style->font_family);
        if (font_text_width_at_size_fixed(face, text, length,
                computed_style_font_size_fixed(style), style->font_bold) / 64
                >= width - 2)
            return false;
        *basis = layout_fixed_ceil(layout_inline_style_line_height_fixed(context, style));
        return true;
    }
    if (item->generated_pseudo != PSEUDO_NONE) return false;
    if (style->display != DISPLAY_BLOCK || style->has_height || style->list_item
        || style->has_layout_containment || context->sheet->has_multicolumn_rules
        || style->aspect_height > 0 || style->generated_image
        || style->max_height != STYLE_LENGTH_NONE
        || layout_replaced_element_tag(item->node)) return false;
    if (style_node_pseudo_rules_may_affect_discovery(context->sheet, item->node)) {
        for (unsigned i = 0; i < 2; i++) {
            ComputedStyle pseudo = style_for_pseudo(context->sheet, item->node,
                i ? PSEUDO_AFTER : PSEUDO_BEFORE, style);
            if (pseudo.generated_content || pseudo.generated_image) return false;
        }
    }
    lxb_dom_node_t *only = NULL;
    unsigned scanned = 0;
    for (lxb_dom_node_t *node = document_flat_first_child(item->node); node;
         node = document_flat_next_sibling(node)) {
        if (scanned++ == 16u) return false;
        if (node->type == LXB_DOM_NODE_TYPE_COMMENT) continue;
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = layout_text_data(node, &length);
            if (length > 64u || (length && !text) || style->white_space_mode != 0)
                return false;
            for (size_t i = 0; i < length; i++)
                if (text[i] != ' ' && text[i] != '\t' && text[i] != '\n'
                    && text[i] != '\r') return false;
            continue;
        }
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT || only) return false;
        only = node;
    }
    if (!only || layout_replaced_element_tag(only)) return false;
    ComputedStyle child;
    layout_style_for_node_into(context, only, style, &child);
    if (child.display != DISPLAY_BLOCK || !child.has_height || child.height_percent
        || child.height < 0 || child.height >= STYLE_LENGTH_FIT_CONTENT
        || child.min_height || child.max_height != STYLE_LENGTH_NONE
        || child.out_of_flow || child.fixed_position || child.float_mode != FLOAT_NONE
        || child.clear_mode != CLEAR_NONE || child.content_visibility != 0
        || child.margin_top_auto || child.margin_bottom_auto)
        return false;
    /* Vertical edges can depend on the wrapper's eventual width or
       collapse through it. Only admit zero terms. */
    if (child.margin.top != 0 || child.margin.bottom != 0 ||
        child.padding.top != 0 || child.padding.bottom != 0 ||
        child.border.top != 0 || child.border.bottom != 0) return false;
    *basis = child.height;
    return true;
}

int layout_fit_column_grower(LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const FlexOrderPlan *order, int width, int height)
{
    if (height <= 0 || style->flex_wrap) return 0;
    FlexItemIterator iterator;
    FlatItem item;
    lxb_dom_node_t *grower = NULL;
    bool expand_panel = false;
    bool shrinkable_sibling = false;
    int used = 0, old_height = 0;
    size_t count = 0;
    flex_iterator_init(&iterator, context, node, style, order);
    while (flex_iterator_next(&iterator, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        const LayoutNodeBox *box = flex_item_box(context->layout, &item);
        if (box == NULL) return 0;
        if (count++) used = layout_add_coordinate(used, style->row_gap);
        used = layout_add_coordinate(used,
            box->height + item.style.margin.top + item.style.margin.bottom);
        if (item.style.flex_grow <= 0) {
            shrinkable_sibling |= item.style.has_height && item.style.flex_shrink > 0;
            continue;
        }
        /* Other flexible items require full main-axis distribution. This
           retained fast path has one flexible viewport and content-sized
           siblings, whose automatic minima remain at their measured sizes. */
        if (grower != NULL || item.anonymous_text
            || item.generated_pseudo != PSEUDO_NONE || item.style.has_height
            || item.style.min_height > 0
            || item.style.max_height != STYLE_LENGTH_NONE)
            return 0;
        if (!item.style.overflow_y_scroll || item.style.overflow_y_clip_only) {
            /* A single zero-basis panel can take the remaining height
               after complex non-growing siblings have been measured.
               Only grow here; never shrink retained panel content. */
            if (style->flex_direction != FLEX_COLUMN
                || item.style.flex_grow < 1000 || item.style.min_height_auto
                || !item.style.has_flex_basis
                || item.style.flex_basis != 0) return 0;
            expand_panel = true;
        }
        grower = item.node;
        old_height = box->height;
    }
    if (grower == NULL || (!expand_panel && shrinkable_sibling)) return 0;
    int target = layout_subtract_coordinate(height, used - old_height);
    if (expand_panel && target <= old_height) return 0;
    int delta = 0;
    bool after = false;
    flex_iterator_init(&iterator, context, node, style, order);
    while (flex_iterator_next(&iterator, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        if (item.node == grower) {
            resolve_padding(context->sheet, &item.style, width);
            int edges = item.style.padding.top + item.style.padding.bottom
                + item.style.border.top + item.style.border.bottom;
            if (target < edges) target = edges;
            if (expand_panel)
                stretch_definite_item(context, &item, target, 0, false, false, true);
            else
                stretch_flex_item_cross(context, &item, &item.style, target, false);
            const LayoutNodeBox *box = flex_item_box(context->layout, &item);
            if (box == NULL) return 0;
            delta = box->height - old_height;
            after = true;
        } else if (after && delta != 0) {
            translate_flex_item(context->layout, &item, 0, delta);
        }
    }
    return delta;
}

/* Move the in-flow contents of a table cell within its row-height shell.  An
   absolutely/fixed positioned descendant is positioned against its
   containing block, not the cell's vertical-align content offset.  Move the
   retained range first, then undo that translation once for every top-level
   out-of-flow subtree so paint, hit regions and node geometry stay coherent. */

static bool text_has_content(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *text = layout_text_data(node, &length);
    if (text == NULL) return false;
    for (size_t i = 0; i < length; i++) {
        if (!isspace((unsigned char) text[i])) return true;
    }
    return false;
}

/* The next node in flattened (display:contents-lifted) flat-tree order:
   a slotted light child continues with the next node assigned to its
   slot, then after the slot (document_flat_next_sibling). */
static lxb_dom_node_t *flat_node_after(lxb_dom_node_t *node,
                                       lxb_dom_node_t *container)
{
    while (node != NULL && node != container) {
        lxb_dom_node_t *next = document_flat_next_sibling(node);
        if (next != NULL) return next;
        node = document_flat_parent(node);
    }
    return NULL;
}

static bool flat_parent_style(LayoutContext *context,
                              lxb_dom_node_t *container,
                              const ComputedStyle *container_style,
                              lxb_dom_node_t *parent,
                              ComputedStyle *result)
{
    if (parent == container) {
        *result = *container_style;
        return true;
    }
    lxb_dom_node_t *path[LAYOUT_TREE_CALL_DEPTH_LIMIT];
    size_t count = 0;
    for (lxb_dom_node_t *at = parent; at != container;
         at = document_flat_parent(at)) {
        if (at == NULL || at->type != LXB_DOM_NODE_TYPE_ELEMENT) {
            return false;
        }
        if (count == LAYOUT_TREE_CALL_DEPTH_LIMIT) {
            layout_tree_note_fallback(context, at, "display-contents");
            *result = *container_style;
            return true;
        }
        path[count++] = at;
    }
    *result = *container_style;
    while (count != 0) {
        lxb_dom_node_t *at = path[--count];
        ComputedStyle style = layout_style_for_node(context, at, result);
        bool flattened = style.display == DISPLAY_CONTENTS
            || style.display == DISPLAY_TABLE_ROW_GROUP
            || style.display == DISPLAY_TABLE_HEADER_GROUP
            || style.display == DISPLAY_TABLE_FOOTER_GROUP;
        if (!flattened || style.hidden) return false;
        *result = style;
    }
    return true;
}

void flat_iterator_init(FlatItemIterator *iterator,
                               LayoutContext *context,
                               lxb_dom_node_t *container,
                               const ComputedStyle *container_style)
{
    if (context != NULL) context->flat_iterator_passes++;
    *iterator = (FlatItemIterator) {
        .context = context,
        .container = container,
        .cursor = document_flat_first_child(container),
        .container_style = *container_style
    };
}

__attribute__((noinline))
bool flat_iterator_next(FlatItemIterator *iterator, FlatItem *item)
{
    while (iterator->cursor != NULL) {
        lxb_dom_node_t *node = iterator->cursor;
        iterator->cursor = flat_node_after(node, iterator->container);
        /* Most of a list's nodes are comments and whitespace: settle those
           before the parent's style, which they never use. */
        if (node->type == LXB_DOM_NODE_TYPE_TEXT
            ? !iterator->include_whitespace && !text_has_content(node)
            : node->type != LXB_DOM_NODE_TYPE_ELEMENT
              || layout_node_is_hidden_input(node)) continue;
        if (!flat_parent_style(iterator->context, iterator->container,
                               &iterator->container_style,
                               document_flat_parent(node),
                               &item->parent_style)) continue;
        /* The caller already owns both style records. Resolve into them:
           streaming sizing and placement revisit a row several times. */
        layout_style_for_node_into(iterator->context, node,
                                   &item->parent_style, &item->style);
        bool text = node->type == LXB_DOM_NODE_TYPE_TEXT;
        if (!text) {
            if (item->style.display == DISPLAY_NONE
                || item->style.display == DISPLAY_TABLE_COLUMN || item->style.hidden)
                continue;
            if (item->style.display == DISPLAY_CONTENTS
                || item->style.display == DISPLAY_TABLE_ROW_GROUP
                || item->style.display == DISPLAY_TABLE_HEADER_GROUP
                || item->style.display == DISPLAY_TABLE_FOOTER_GROUP) {
                lxb_dom_node_t *inside = document_flat_first_child(node);
                if (inside != NULL) iterator->cursor = inside;
                continue;
            }
        }
        item->node = node;
        item->anonymous_text = text;
        item->generated_pseudo = PSEUDO_NONE;
        item->generated_box = NULL;
        iterator->context->flat_iterator_yields++;
        return true;
    }
    return false;
}

void flex_order_plan_destroy(FlexOrderPlan *plan)
{
    if (plan == NULL) return;
    if (plan->values != NULL && plan->values != plan->inline_values) {
        budget_free(plan->budget, plan->values);
    }
    budget_free(plan->budget, plan->baselines);
    budget_free(plan->budget, plan->main_items);
    budget_free(plan->budget, plan->ordered_nodes);
    budget_free(plan->budget, plan->line_starts);
    plan->ordered_nodes = NULL;
    plan->line_starts = NULL;
    plan->main_items = NULL;
    plan->baselines = NULL;
    plan->baseline_count = 0;
    plan->values = NULL;
    plan->count = 0;
    plan->capacity = 0;
    plan->active = false;
    plan->item_count = 0;
}

bool flex_order_plan_build(FlexOrderPlan *plan,
                                  LayoutContext *context,
                                  lxb_dom_node_t *container,
                                  const ComputedStyle *style)
{
    *plan = (FlexOrderPlan) {.budget = context->layout->budget};
    /* One proof per plan, not two empty ComputedStyles per iterator pass.
       CSSOM changes produce a fresh plan on the next layout. */
    bool row = (style->display == DISPLAY_FLEX || style->display == DISPLAY_INLINE_FLEX)
        && (style->flex_direction == FLEX_ROW || style->flex_direction == FLEX_ROW_REVERSE);
    plan->no_generated_row_items = !row
        || (!style_pseudo_may_generate(context->sheet, PSEUDO_BEFORE)
            && !style_pseudo_may_generate(context->sheet, PSEUDO_AFTER));
    plan->generated_boxes = plan->inline_generated_boxes;
    plan->values = plan->inline_values;
    plan->capacity = sizeof(plan->inline_values)
                     / sizeof(plan->inline_values[0]);
    FlexItemIterator scan;
    FlatItem item;
    bool indexable = true;
    size_t ends[FLEX_ORDER_VALUE_LIMIT];
    flex_iterator_init(&scan, context, container, style, plan);
    while (flex_iterator_next(&scan, &item)) {
        if (item.generated_pseudo != PSEUDO_NONE || item.style.out_of_flow
            || item.style.fixed_position) indexable = false;
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        plan->item_count++;
        /* Rows borrow the iterator, not flex ordering. The count is enough. */
        if (style->display == DISPLAY_TABLE_ROW) continue;
        size_t insert = 0;
        while (insert < plan->count && plan->values[insert] < item.style.order) {
            insert++;
        }
        if (insert < plan->count && plan->values[insert] == item.style.order) {
            ends[insert]++;
            continue;
        }
        if (plan->count == FLEX_ORDER_VALUE_LIMIT) {
            /* More distinct authored order groups would make every later
               iterator rescan the full child list again. Degrade the whole
               container to stable DOM order rather than retain a partial,
               semantically misleading order plan or quadratic work. */
            flex_order_plan_destroy(plan);
            plan->budget = context->layout->budget;
            plan->values = plan->inline_values;
            plan->generated_boxes = plan->inline_generated_boxes;
            plan->capacity = sizeof(plan->inline_values)
                             / sizeof(plan->inline_values[0]);
            return true;
        }
        if (plan->count == plan->capacity) {
            size_t capacity = plan->capacity * 2;
            int *values;
            if (plan->values == plan->inline_values) {
                values = budget_malloc(plan->budget,
                                       capacity * sizeof(*values));
                if (values != NULL) {
                    memcpy(values, plan->inline_values,
                           plan->count * sizeof(*values));
                }
            } else {
                values = budget_realloc(plan->budget, plan->values,
                                        capacity * sizeof(*values));
            }
            if (values == NULL) {
                flex_order_plan_destroy(plan);
                return false;
            }
            plan->values = values;
            plan->capacity = capacity;
        }
        if (insert < plan->count) {
            memmove(ends + insert + 1, ends + insert, (plan->count - insert) * sizeof(*ends));
            memmove(plan->values + insert + 1, plan->values + insert,
                    (plan->count - insert) * sizeof(*plan->values));
        }
        ends[insert] = 1;
        plan->values[insert] = item.style.order;
        plan->count++;
    }
    plan->active = plan->count > 1
                   || (plan->count == 1 && plan->values[0] != 0);
    /* Stable counting sort for multi-group lists. Store only node pointers;
       generated items and a refused allocation retain the streaming path. */
    if (indexable && plan->count > 1 && plan->item_count <= 2048) {
        lxb_dom_node_t **nodes = budget_malloc_category(plan->budget,
            BUDGET_CATEGORY_LAYOUT, plan->item_count * sizeof(*nodes));
        if (nodes) {
            size_t next[FLEX_ORDER_VALUE_LIMIT], total = 0;
            for (size_t i = 0; i < plan->count; i++) {
                next[i] = total;
                total += ends[i];
                ends[i] = total;
            }
            FlatItemIterator it;
            flat_iterator_init(&it, context, container, style);
            size_t n = 0;
            while (flat_iterator_next(&it, &item)) {
                size_t group = 0;
                while (group < plan->count && plan->values[group] != item.style.order) group++;
                if (group == plan->count || next[group] == ends[group]) break;
                nodes[next[group]++] = item.node;
                n++;
            }
            if (n == plan->item_count) plan->ordered_nodes = nodes;
            else budget_free(plan->budget, nodes);
        }
    }
    return true;
}

/* Generated children are virtual flex items: their geometry is transient
   in the container's plan, never a fabricated DOM node or retained handle. */
static bool flex_source_next(FlexItemIterator *iterator, FlatItem *item)
{
    FlatItemIterator *source = &iterator->source;
    if (iterator->plan != NULL && iterator->plan->no_generated_row_items)
        return flat_iterator_next(source, item);
    const ComputedStyle *parent = &source->container_style;
    bool row = (parent->display == DISPLAY_FLEX
                 || parent->display == DISPLAY_INLINE_FLEX)
        && (parent->flex_direction == FLEX_ROW
            || parent->flex_direction == FLEX_ROW_REVERSE);
    if (!row) return flat_iterator_next(source, item);
    for (;;) {
        unsigned phase = iterator->generated_phase;
        if (phase == 1 && flat_iterator_next(source, item)) return true;
        if (phase >= 3) return false;
        iterator->generated_phase++;
        if (phase == 1) continue;
        PseudoElement pseudo = phase == 0 ? PSEUDO_BEFORE : PSEUDO_AFTER;
        ComputedStyle generated = layout_style_for_pseudo(
            source->context, source->container, pseudo, parent);
        if (!generated.generated_content || generated.hidden
            || generated.display == DISPLAY_NONE || generated.out_of_flow
            || generated.fixed_position) continue;
        *item = (FlatItem) {
            .node = source->container, .parent_style = *parent,
            .style = generated, .generated_pseudo = pseudo,
            .generated_box = iterator->plan != NULL
                ? &iterator->plan->generated_boxes[phase == 0 ? 0 : 1] : NULL
        };
        return true;
    }
}

void flex_iterator_init(FlexItemIterator *iterator,
                               LayoutContext *context,
                               lxb_dom_node_t *container,
                               const ComputedStyle *style,
                               const FlexOrderPlan *plan)
{
    if (context != NULL) context->flex_iterator_passes++;
    iterator->plan = plan;
    iterator->order_index = 0;
    iterator->generated_phase = 0;
    flat_iterator_init(&iterator->source, context, container, style);
}

__attribute__((noinline))
bool flex_iterator_next(FlexItemIterator *iterator, FlatItem *item)
{
    if (iterator->plan && iterator->plan->ordered_nodes) {
        if (iterator->order_index >= iterator->plan->item_count) return false;
        iterator->source.cursor = iterator->plan->ordered_nodes[iterator->order_index++];
        if (!flat_iterator_next(&iterator->source, item)) return false;
        iterator->source.context->flex_iterator_yields++;
        return true;
    }
    if (iterator->plan == NULL || !iterator->plan->active) {
        bool found = flex_source_next(iterator, item);
        if (found) iterator->source.context->flex_iterator_yields++;
        return found;
    }
    while (iterator->order_index < iterator->plan->count) {
        while (flex_source_next(iterator, item)) {
            if (item->style.order
                == iterator->plan->values[iterator->order_index]) {
                iterator->source.context->flex_iterator_yields++;
                return true;
            }
        }
        iterator->order_index++;
        if (iterator->order_index < iterator->plan->count) {
            LayoutContext *context = iterator->source.context;
            lxb_dom_node_t *container = iterator->source.container;
            ComputedStyle container_style = iterator->source.container_style;
            flat_iterator_init(&iterator->source,
                               context, container, &container_style);
            iterator->generated_phase = 0;
        }
    }
    return false;
}

const LayoutNodeBox *flex_item_box(const LayoutDocument *layout,
                                  const FlatItem *item)
{
    return item->generated_pseudo != PSEUDO_NONE
        ? item->generated_box : layout_box_for_node(layout, item->node);
}

static void translate_flex_item(LayoutDocument *layout, const FlatItem *item,
                                 int dx, int dy)
{
    if (item->generated_pseudo == PSEUDO_NONE) {
        translate_node_subtree(layout, item->node, dx, dy);
        return;
    }
    LayoutNodeBox *box = item->generated_box;
    if (box == NULL) return;
    size_t command_end = box->command_end < layout->count
        ? box->command_end : layout->count;
    for (size_t i = box->command_start; i < command_end; i++) {
        layout->commands[i].x = layout_add_coordinate(layout->commands[i].x, dx);
        layout->commands[i].y = layout_add_coordinate(layout->commands[i].y, dy);
    }
    /* Visual-order glyphs hold absolute x (layout_internal.h). */
    layout_bidi_translate_commands(layout, box->command_start, command_end, dx);
    box->x = layout_add_coordinate(box->x, dx);
    box->y = layout_add_coordinate(box->y, dy);
}

void flat_text_link(lxb_dom_node_t *node, lxb_dom_node_t *container,
                           const char **url, size_t *url_length,
                           lxb_dom_node_t **link_node)
{
    *url = NULL;
    *url_length = 0;
    *link_node = NULL;
    for (lxb_dom_node_t *at = node != NULL ? node->parent : NULL;
         at != NULL && at != container; at = at->parent) {
        if (!document_node_is_tag(at, LXB_TAG_A)) continue;
        const char *href = document_attribute(at, "href", url_length);
        if (href != NULL && *url_length != 0) {
            *url = href;
            *link_node = at;
        }
        return;
    }
}

/*
 * HTML lets an <a href> wrap flow content. When the anchor is inline (a
 * block-in-inline split) or display:contents, it has no box of its own that
 * could carry the link, so the outermost boxes laid out inside it carry it
 * instead, as in browsers. Walk from the box's parent to its layout
 * container: an <a> met on the way owns the box. Deeper boxes have a nearer
 * container and so never reach the anchor, giving one region per outermost
 * box rather than one per descendant. A box laid out outside its parent
 * container's pass (the container is not an ancestor) inherits nothing.
 */
bool layout_container_link(const lxb_dom_node_t *node,
                           const lxb_dom_node_t *container,
                           const char **url, size_t *url_length,
                           lxb_dom_node_t **link_node)
{
    *url = NULL;
    *url_length = 0;
    *link_node = NULL;
    if (node == NULL || container == NULL) return false;
    const char *found_url = NULL;
    size_t found_length = 0;
    lxb_dom_node_t *found_node = NULL;
    bool anchor_seen = false;
    size_t steps = 0;
    for (lxb_dom_node_t *at = node->parent;
         at != NULL && steps < LAYOUT_TREE_CALL_DEPTH_LIMIT;
         at = at->parent, steps++) {
        if (at == container) {
            if (found_url == NULL) return false;
            *url = found_url;
            *url_length = found_length;
            *link_node = found_node;
            return true;
        }
        if (anchor_seen || !document_node_is_tag(at, LXB_TAG_A)) continue;
        anchor_seen = true;
        size_t length = 0;
        const char *href = document_attribute(at, "href", &length);
        if (href != NULL && length != 0) {
            found_url = href;
            found_length = length;
            found_node = at;
        }
    }
    return false;
}

bool layout_anonymous_text(LayoutContext *context,
                                  const FlatItem *item,
                                  lxb_dom_node_t *container,
                                  int x, int y, int width, int *bottom)
{
    size_t command_start = context->layout->count;
    LineState line = {
        .start_x = x,
        .x = x,
        .right = x + (width < 8 ? 8 : width),
        .y = y,
        .line_gap = 0,
        .layout = context->layout,
        .command_start = context->layout->count,
        .link_start = context->layout->link_count,
        .control_start = context->layout->control_count,
        .node_box_start = context->layout->node_box_count,
        .text_align = computed_style_used_text_align(&item->style),
        .direction_rtl = computed_style_direction_rtl(&item->style),
        .find_block_start = true
    };
    size_t length = 0;
    const char *text = layout_text_data(item->node, &length);
    const char *link_url = NULL;
    size_t link_length = 0;
    lxb_dom_node_t *link_node = NULL;
    flat_text_link(item->node, container, &link_url, &link_length, &link_node);
    if (text != NULL
        && !flow_text(context, &line, text, length, &item->style,
                      link_url, link_length, link_node)) return false;
    layout_flush_line(&line);
    line_finish_vertical(&line);
    /* Collapsible whitespace at the start or end of an anonymous inline box
       does not generate a line box.  In particular, indentation around block
       children must not acquire a synthetic minimum height. */
    *bottom = line.y;
    if (!add_node_box(context->layout, item->node, x, y, width,
                      *bottom - y, width, *bottom - y,
                      width, *bottom - y,
                      item->style.padding.left + item->style.padding.right,
                      item->style.padding.top + item->style.padding.bottom,
                      false, false, 0, 0, 0, 0,
                      false, false,
                      false, true, item->style.pointer_events_none,
                      command_start, context->layout->count,
                      command_start, context->layout->count,
                      line.link_start, context->layout->link_count,
                      line.control_start,
                      context->layout->control_count)) return false;
    return true;
}

static int flex_measure_basis(LayoutContext *context, const FlatItem *item,
                     int content_width, int content_height, bool clamp)
{
    context->flex_basis_resolutions++;
    ComputedStyle resolved_style = item->style;
    resolve_padding(context->sheet, &resolved_style, content_width);
    resolve_margin(context->sheet, &resolved_style, content_width);
    const ComputedStyle *child_style = &resolved_style;
    if (item->generated_pseudo != PSEUDO_NONE) {
        int edges = child_style->padding.left + child_style->padding.right
                    + child_style->border.left + child_style->border.right;
        int width = layout_generated_flex_width(context, item, false);
        bool definite = child_style->has_flex_basis
            && child_style->flex_basis >= 0;
        if (definite || (child_style->has_width
                         && !child_style->width_max_content)) {
            width = resolve_declared_length(context->sheet,
                definite ? child_style->flex_basis : child_style->width,
                definite ? child_style->flex_basis_percent
                         : child_style->width_percent, content_width);
            if (child_style->box_sizing_border_box) edges = 0;
        }
        return layout_add_coordinate(layout_add_coordinate(width, edges),
            child_style->margin.left + child_style->margin.right);
    }
    int basis;
    bool explicit_size = false;
    if (child_style->has_flex_basis) {
        if (child_style->flex_basis == STYLE_LENGTH_MIN_CONTENT) {
            basis = intrinsic_min_text_width_ignoring_own_width(
                context, item->node, &item->parent_style, content_width);
        } else if (child_style->flex_basis == STYLE_LENGTH_MAX_CONTENT
                   || child_style->flex_basis
                          == STYLE_LENGTH_FIT_CONTENT) {
            basis = intrinsic_text_width(
                context, item->node, &item->parent_style,
                child_style->flex_basis == STYLE_LENGTH_MAX_CONTENT
                    ? LAYOUT_COORDINATE_LIMIT : content_width);
        } else {
            basis = resolve_declared_length(
                context->sheet, child_style->flex_basis,
                child_style->flex_basis_percent, content_width);
            explicit_size = true;
        }
    } else if (child_style->width_max_content) {
        basis = computed_style_width_min_content(child_style)
            ? intrinsic_min_text_width_ignoring_own_width(
                  context, item->node, &item->parent_style, content_width)
            : intrinsic_text_width(context, item->node,
                                   &item->parent_style,
                                   computed_style_width_max_content(child_style)
                                       ? LAYOUT_COORDINATE_LIMIT
                                       : content_width);
    } else if (child_style->has_width) {
        basis = resolve_declared_length(
            context->sheet, child_style->width,
            child_style->width_percent, content_width);
        explicit_size = true;
    } else if (child_style->aspect_width > 0 && child_style->aspect_height > 0
               && child_style->has_height && child_style->height >= 0
               && (!child_style->height_percent || content_height > 0)) {
        int cross = resolve_declared_length(context->sheet, child_style->height,
            child_style->height_percent, content_height);
        basis = tilefinch_mul_div_int(cross, child_style->aspect_width,
                                    child_style->aspect_height);
        explicit_size = true;
    } else {
        basis = intrinsic_text_width(context, item->node,
                                     &item->parent_style, content_width);
    }
    int edges = child_style->padding.left + child_style->padding.right
                + child_style->border.left + child_style->border.right;
    int margins = child_style->margin.left + child_style->margin.right;
    if (explicit_size) {
        if (child_style->box_sizing_border_box) {
            if (basis < edges) basis = edges;
        } else {
            basis += edges;
        }
        basis += margins;
    } else {
        /* The intrinsic contribution counts percentage padding as zero
           (cyclic in general), but a flex item's containing block is the
           definite container: its content-sized base includes the padding
           resolved against it, as the item is later laid out with. */
        ComputedStyle zero_basis = item->style;
        resolve_padding(context->sheet, &zero_basis, 0);
        int percentage_padding =
            child_style->padding.left + child_style->padding.right
            - zero_basis.padding.left - zero_basis.padding.right;
        if (percentage_padding > 0) {
            basis = layout_add_coordinate(basis, percentage_padding);
        }
    }
    if (basis < margins) basis = margins;
    if (clamp) {
        basis = constrain_border_box_width(
            context, item->node, &item->parent_style, child_style,
            content_width, basis - margins, NULL) + margins;
    }
    /* Flex bases are box sizes, not text-flow widths. Empty and explicitly
       zero-width items may consume no main-axis space; a text safety floor
       here silently shrinks their neighbours inside intrinsic containers. */
    if (basis < 0) basis = 0;
    /* The streaming fallback has no per-line shrink solver. Bound wrapped
       bases there so width:100% plus padding cannot overflow the viewport. */
    if (clamp && (!explicit_size || item->parent_style.flex_wrap)
        && basis > content_width) basis = content_width;
    return basis;
}

int flex_child_basis(LayoutContext *context, const FlatItem *item,
                     int content_width, int content_height)
{
    return flex_measure_basis(context, item, content_width, content_height, true);
}

static int flex_limit_main(const FlexMainItem *item, int value)
{
    if (value > item->maximum) value = item->maximum;
    return value < item->minimum ? item->minimum : value;
}

int layout_content_offset(JustifyContent alignment, int space, int tracks,
                          int *gap)
{
    if (alignment == JUSTIFY_UNSAFE_CENTER) return space / 2;
    if (space <= 0 || tracks <= 0) return 0;
    switch (alignment) {
    case JUSTIFY_CENTER: return space / 2;
    case JUSTIFY_END: return space;
    case JUSTIFY_SPACE_BETWEEN:
        if (tracks > 1) *gap += space / (tracks - 1);
        return 0;
    case JUSTIFY_SPACE_AROUND: {
        int each = space / tracks;
        *gap += each;
        return each / 2;
    }
    case JUSTIFY_SPACE_EVENLY: {
        int each = space / (tracks + 1);
        *gap += each;
        return each;
    }
    default: return 0;
    }
}

static int flex_free_space(int available, int64_t occupied)
{
    int64_t space = (int64_t) available - occupied;
    const int64_t limit = INT64_C(1) << 28;
    return (int) (space > limit ? limit : (space < -limit ? -limit : space));
}

/* Flexbox 9.7. Keep the unclamped base separate from the hypothetical size:
   a min/max violation freezes a target, not its original flex weight. */
int flex_resolve_main(FlexMainItem *items, size_t count, int available)
{
    int64_t hypothetical = 0, occupied = 0;
    for (size_t i = 0; i < count; i++) {
        FlexMainItem *item = &items[i];
        item->result = flex_limit_main(item, item->basis);
        hypothetical += item->result;
    }
    bool growing = hypothetical < available;
    for (size_t i = 0; i < count; i++) {
        FlexMainItem *item = &items[i];
        item->frozen = growing ? item->grow == 0 || item->basis > item->result
                               : item->shrink == 0 || item->basis < item->result;
        occupied += item->frozen ? item->result : item->basis;
    }
    /* Free space saturates at 2^28, not the coordinate limit: clipping it
       there left huge bases (a sum of up to FLEX_MAIN_LIMIT clamped sizes)
       mostly unshrunk. */
    int initial = flex_free_space(available, occupied);
    for (size_t pass = 0; pass < count; pass++) {
        int factor = 0;
        int64_t weight = 0;
        for (size_t i = 0; i < count; i++) {
            const FlexMainItem *item = &items[i];
            if (!item->frozen) {
                factor += growing ? item->grow : (int) item->shrink;
                weight += growing ? item->grow : (int64_t) item->shrink * item->inner;
            }
        }
        if (factor == 0) break;
        int space = flex_free_space(available, occupied);
        int unit = growing ? 1000 : 512;
        if (factor < unit) {
            int scaled = tilefinch_mul_div_int(initial, factor, unit);
            if (abs(scaled) < abs(space)) space = scaled;
        }
        if ((growing && space < 0) || (!growing && space > 0)) space = 0;
        /* Keep space * weight inside int64 (|space| <= 2^28): drop low weight
           bits once the weight reaches 2^34, far beyond ordinary pages. */
        unsigned weight_shift = 0;
        while ((weight >> weight_shift) >= (INT64_C(1) << 34)) weight_shift++;
        weight >>= weight_shift;
        int64_t next_weight = 0, violation = 0;
        int previous_share = 0;
        for (size_t i = 0; i < count; i++) {
            FlexMainItem *item = &items[i];
            if (item->frozen) continue;
            next_weight += growing ? item->grow : (int64_t) item->shrink * item->inner;
            int share = weight == 0 ? 0 : (int) (((int64_t) space
                * (next_weight >> weight_shift)
                + (space < 0 ? -weight / 2 : weight / 2)) / weight);
            item->result = layout_clamp_coordinate(
                (int64_t) item->basis + share - previous_share);
            previous_share = share;
            violation += (int64_t) flex_limit_main(item, item->result) - item->result;
        }
        for (size_t i = 0; i < count; i++) {
            FlexMainItem *item = &items[i];
            if (item->frozen) continue;
            int limited = flex_limit_main(item, item->result);
            if (violation > 0 ? limited > item->result
                : violation < 0 ? limited < item->result : true) {
                item->frozen = true;
                occupied += (int64_t) limited - item->basis;
            }
            item->result = limited;
        }
        if (violation == 0) break;
    }
    int64_t total = 0;
    for (size_t i = 0; i < count; i++) total += items[i].result;
    return layout_clamp_coordinate(total);
}

void flex_measure_row_main(LayoutContext *context, FlatItem *item,
                           FlexMainItem *main, int width, int height,
                           bool stretch_height)
{
    int basis = flex_measure_basis(context, item, width, height, false);
    ComputedStyle *s = &item->style;
    resolve_padding(context->sheet, s, width);
    resolve_margin(context->sheet, s, width);
    int edge = s->padding.left + s->padding.right + s->border.left + s->border.right;
    int margin = s->margin.left + s->margin.right;
    if (stretch_height && !s->has_height && !s->has_width && !s->has_flex_basis
        && s->aspect_width > 0 && s->aspect_height > 0
        && !s->margin_top_auto && !s->margin_bottom_auto) {
        int cross = height - s->margin.top - s->margin.bottom;
        if (!s->box_sizing_border_box)
            cross -= s->padding.top + s->padding.bottom + s->border.top + s->border.bottom;
        if (cross > 0) basis = layout_add_coordinate(
            tilefinch_mul_div_int(cross, s->aspect_width, s->aspect_height),
            margin + (s->box_sizing_border_box ? 0 : edge));
    }
    int maximum = 0;
    bool has_max = style_maximum_width(context->sheet, s, width, &maximum);
    int minimum = flex_child_row_minimum(context, item, width, false);
    int noncontent = margin + edge;
    if (minimum < noncontent) minimum = noncontent;
    *main = (FlexMainItem){
        .basis = basis,
        .inner = basis > noncontent
            ? layout_subtract_coordinate(basis, noncontent) : 0,
        .minimum = minimum, .maximum = has_max
            ? layout_add_coordinate(maximum, margin + (s->box_sizing_border_box ? 0 : edge))
            : LAYOUT_COORDINATE_LIMIT,
        .grow = s->flex_grow, .shrink = s->flex_shrink
    };
}

static int flex_child_minimum(LayoutContext *context, const FlatItem *item,
                              int content_width)
{
    context->flex_minimum_resolutions++;
    ComputedStyle resolved_style = item->style;
    resolve_padding(context->sheet, &resolved_style, content_width);
    resolve_margin(context->sheet, &resolved_style, content_width);
    const ComputedStyle *style = &resolved_style;
    if (item->generated_pseudo != PSEUDO_NONE) {
        int minimum = style->min_width_auto
            ? layout_generated_flex_width(context, item, true)
            : resolve_declared_length(context->sheet, style->min_width,
                                       style->min_width_percent, content_width);
        if (style->min_width_auto && style->overflow_x_scroll
            && !style->overflow_x_clip_only) minimum = 0;
        if (style->min_width_auto && style->has_width && !style->width_max_content) {
            int specified = resolve_declared_length(context->sheet, style->width,
                style->width_percent, content_width);
            if (minimum > specified) minimum = specified;
        }
        if (!style->box_sizing_border_box || style->min_width_auto)
            minimum += style->padding.left + style->padding.right
                       + style->border.left + style->border.right;
        return minimum + style->margin.left + style->margin.right;
    }
    if (style->min_width_auto) {
        /* `clip` clips paint but is deliberately not a scrollable overflow
           value. Flexbox therefore keeps the item's content-based automatic
           minimum for clip, while hidden/auto/scroll suppress it. */
        if (style->overflow_x_scroll
            && !style->overflow_x_clip_only) return 0;
        int margins = style->margin.left + style->margin.right;
        int edges = style->padding.left + style->padding.right
                    + style->border.left + style->border.right;
        int specified = 0;
        bool definite_width = style->has_width && !style->width_percent
            && !style->width_max_content;
        if (definite_width) {
            specified = resolve_declared_length(
                context->sheet, style->width, false, content_width)
                + margins;
            if (!style->box_sizing_border_box) specified += edges;
        }
        /* A flex item's definite width remains its automatic minimum even
           when padding on the parent leaves a smaller nominal content box.
           Measure through that width so fixed-size replaced controls (for
           example SVG icons) can overflow the content box instead of being
           silently squeezed below their authored size. */
        int measurement_limit = content_width;
        if (definite_width && specified > measurement_limit) {
            measurement_limit = specified;
        }
        int minimum = intrinsic_min_text_width_internal(
            context, item->node, &item->parent_style,
            measurement_limit, true);
        if (!style->has_width && measurement_limit > 0
            && minimum >= measurement_limit && measurement_limit < LAYOUT_COORDINATE_LIMIT)
            minimum = intrinsic_min_text_width_internal(context, item->node,
                &item->parent_style, LAYOUT_COORDINATE_LIMIT, true);
        bool replaced = document_node_is_tag(item->node, LXB_TAG_IMG)
            || document_node_is_tag(item->node, LXB_TAG_SVG)
            || document_node_is_tag(item->node, LXB_TAG_VIDEO)
            || document_node_is_tag(item->node, LXB_TAG_IFRAME);
        /* An unloaded image or inline SVG can have no independently known
           intrinsic width even though its authored definite width reserves
           real geometry. In that one replaced-element case, the specified
           size is the only automatic-minimum suggestion; permitting a zero
           content suggestion squeezes fixed icons into the parent's leftover
           content width. Replaced content with a known natural width keeps
           the usual min(content suggestion, specified suggestion) rule. */
        if (definite_width && replaced
            && intrinsic_replaced_width(context, item->node, &item->parent_style, style) <= 0) {
            minimum = specified;
        }
        if (style->has_width && !style->width_max_content) {
            if (!definite_width) {
                specified = resolve_declared_length(
                    context->sheet, style->width, style->width_percent,
                    content_width) + margins;
                if (!style->box_sizing_border_box) specified += edges;
            }
            if (minimum > specified) minimum = specified;
        }
        return minimum;
    }
    int margins = style->margin.left + style->margin.right;
    int minimum = constrain_border_box_width(
        context, item->node, &item->parent_style, style,
        content_width, 0, NULL) + margins;
    return minimum > 0 ? minimum : 0;
}

int flex_child_row_minimum(LayoutContext *context,
                                  const FlatItem *item, int content_width,
                                  bool css_table_row)
{
    if (css_table_row && item->style.has_width
        && (item->style.width_percent || !item->style.width_max_content)) {
        /* Percentage and fixed cell widths participate in table
           distribution (CSS Tables 3 column minimums are content
           minimums); they do not cap the cell's content minimum as a
           definite flex width would. The row's fixed-cell paths decide
           when a fixed width still holds. */
        return intrinsic_min_text_width_internal(
            context, item->node, &item->parent_style,
            content_width, true);
    }
    return flex_child_minimum(context, item, content_width);
}

/*
 * Reuse one bounded set of main sizes across all wrapped lines.
 * The caller starts this scan at the first in-flow item on the line, so each
 * item participates in one bounded look-ahead scan and one layout pass.
 */
FlexLineMetrics flex_line_metrics(LayoutContext *context,
                                         FlexItemIterator *iterator,
                                         FlatItem *item,
                                         int content_width, int content_height,
                                         int gap, FlexMainItem *sizes, size_t capacity)
{
    FlexLineMetrics metrics = {0};
    lxb_dom_node_t *first = iterator->source.cursor;
    size_t order = iterator->order_index;
    unsigned phase = iterator->generated_phase;
    while (flex_iterator_next(iterator, item)) {
        if (item->style.out_of_flow || item->style.fixed_position) {
            continue;
        }
        int basis;
        if (sizes && metrics.count < capacity) {
            FlexMainItem *main = &sizes[metrics.count];
            bool previous = context->intrinsic_pair_mode;
            context->intrinsic_pair_mode = true;
            flex_measure_row_main(context, item, main, content_width, content_height, false);
            context->intrinsic_pair_mode = previous;
            basis = flex_limit_main(main, main->basis);
        } else {
            basis = flex_child_basis(context, item, content_width, content_height);
        }
        int occupied = metrics.basis;
        if (metrics.count != 0) {
            int gaps = layout_clamp_coordinate(
                (int64_t) gap * (int64_t) metrics.count);
            occupied = layout_add_coordinate(occupied, gaps);
        }
        if (metrics.count != 0
            && layout_add_coordinate(occupied, basis) > content_width) break;
        if (sizes && metrics.count == capacity) {
            /* The line itself exceeded the workspace. Restart it once
               using the same streaming bases as the placement pass. */
            sizes = NULL;
            metrics = (FlexLineMetrics) {0};
            iterator->source.cursor = first;
            iterator->order_index = order;
            iterator->generated_phase = phase;
            continue;
        }
        metrics.count++;
        metrics.basis = layout_add_coordinate(metrics.basis, basis);
        metrics.grow = layout_add_coordinate(
            metrics.grow, item->style.flex_grow);
        if (item->style.margin_left_auto) metrics.auto_main_margins++;
        if (item->style.margin_right_auto) metrics.auto_main_margins++;
    }
    if (sizes && metrics.count && metrics.count <= capacity) {
        int gaps = layout_clamp_coordinate((int64_t) gap * (int64_t) (metrics.count - 1));
        metrics.basis = flex_resolve_main(sizes, metrics.count,
            layout_subtract_coordinate(content_width, gaps));
        metrics.grow = 0;
        metrics.resolved = true;
    }
    return metrics;
}

static bool flex_item_cross_metrics(const LayoutDocument *layout,
                                    const FlatItem *item,
                                    int *origin, int *height)
{
    const LayoutNodeBox *box = flex_item_box(layout, item);
    if (box == NULL) return false;
    *origin = box->y - item->style.margin.top;
    *height = box->height + item->style.margin.top
              + item->style.margin.bottom;
    return true;
}

/* Return the first in-flow text baseline relative to the item's margin-box
   top, measured as inline layout measures it (half-leading included). A
   textless flex item synthesizes its baseline at the margin-box end. */
static bool flex_item_baseline(LayoutContext *context, const FlatItem *item,
                               const FlexOrderPlan *plan,
                               int origin, int height, int *baseline)
{
    const LayoutNodeBox *box = flex_item_box(context->layout, item);
    if (box == NULL) return false;
    int text = 0;
    if (!layout_box_first_text_baseline(context->layout, box, &text)) {
        *baseline = height;
        /* Textless atomic inlines still establish a line baseline. Use the
           one measured by their own formatting context before synthesizing. */
        for (size_t i = 0; i < plan->baseline_count; i++) {
            if (plan->baselines[i].node != item->node) continue;
            text = box->y + plan->baselines[i].offset;
            *baseline = text - origin;
            if (*baseline < 0) *baseline = 0;
            if (*baseline > height) *baseline = height;
            break;
        }
        return true;
    }
    *baseline = text - origin;
    if (*baseline < 0) *baseline = 0;
    if (*baseline > height) *baseline = height;
    return true;
}

void reverse_flex_row_items(LayoutContext *context,
                                   lxb_dom_node_t *container,
                                   const ComputedStyle *style,
                                   const FlexOrderPlan *order_plan,
                                   int content_x, int content_width)
{
    if ((style->flex_direction == FLEX_ROW_REVERSE)
        == computed_style_direction_rtl(style)) return;
    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, container, style, order_plan);
    while (flex_iterator_next(&iterator, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        const LayoutNodeBox *box = flex_item_box(context->layout, &item);
        if (box == NULL) continue;
        int target_x = content_x + content_width
                       - (box->x - content_x) - box->width
                       + item.style.margin.left - item.style.margin.right;
        int dx = target_x - box->x;
        if (dx != 0) {
            trace_flex_translation(context, "row-reverse", container,
                                   item.node, style->align_items,
                                   content_x, content_width, box->x,
                                   box->width, target_x, dx);
            translate_flex_item(context->layout, &item, dx, 0);
        }
    }
}

static void reflect_flex_items_y(LayoutContext *context,
                                 lxb_dom_node_t *container,
                                 const ComputedStyle *style,
                                 const FlexOrderPlan *order_plan,
                                 int content_top, int content_height)
{
    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, container, style, order_plan);
    while (flex_iterator_next(&iterator, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        const LayoutNodeBox *box = flex_item_box(context->layout, &item);
        if (box == NULL) continue;
        int target_y = content_top + content_height
                       - (box->y - content_top) - box->height
                       + item.style.margin.top - item.style.margin.bottom;
        int dy = target_y - box->y;
        if (dy != 0) {
            translate_flex_item(context->layout, &item, 0, dy);
        }
    }
}

/* Reflect wrapped rows across the used cross axis. Performing this after
   line packing and per-item alignment makes cross-start/end, baseline,
   automatic margins, links, and controls follow the reversed axis without a
   retained line table. Physical margins keep their authored sides. The
   entry-point gates remain separate from the shared reflection operation. */
void reverse_flex_cross_items(LayoutContext *context,
                              lxb_dom_node_t *container,
                              const ComputedStyle *style,
                              const FlexOrderPlan *order_plan,
                              int content_top, int content_height)
{
    if (!style->flex_wrap_reverse || content_height <= 0) return;
    reflect_flex_items_y(context, container, style, order_plan,
                         content_top, content_height);
}

void reverse_flex_column_items(LayoutContext *context,
                               lxb_dom_node_t *container,
                               const ComputedStyle *style,
                               const FlexOrderPlan *order_plan,
                               int content_top, int content_height)
{
    if (style->flex_direction != FLEX_COLUMN_REVERSE
        || content_height <= 0) return;
    reflect_flex_items_y(context, container, style, order_plan,
                         content_top, content_height);
}

/* Pack a column-axis flex container after its children have been measured.
   Only two integers per possible track are transiently retained; item
   geometry remains in the existing node-box table.  This keeps wrapping
   bounded by the page budget without a second retained flex layout tree. */
bool place_wrapped_flex_columns(LayoutContext *context,
                               lxb_dom_node_t *container,
                               const ComputedStyle *style,
                               const FlexOrderPlan *order_plan,
                               int content_x, int content_width,
                               int content_top, int content_height,
                               size_t item_count)
{
    if (item_count == 0 || content_height <= 0) return true;
    if (item_count > SIZE_MAX / (5 * sizeof(int))) return false;
    int *tracks = budget_malloc(context->layout->budget,
                                item_count * 5 * sizeof(*tracks));
    if (tracks == NULL) return false;
    int *widths = tracks;
    int *origins = tracks + item_count;
    int *used_heights = origins + item_count;
    int *item_counts = used_heights + item_count;
    int *auto_margins = item_counts + item_count;
    memset(tracks, 0, item_count * 5 * sizeof(*tracks));

    FlexItemIterator scan;
    FlatItem item;
    flex_iterator_init(&scan, context, container, style, order_plan);
    size_t column = 0;
    int used_height = 0;
    while (flex_iterator_next(&scan, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        const LayoutNodeBox *box = flex_item_box(context->layout, &item);
        if (box == NULL) continue;
        int outer_height = box->height + item.style.margin.top
                           + item.style.margin.bottom;
        int next_height = used_height == 0
                          ? outer_height
                          : used_height + style->row_gap + outer_height;
        if (used_height != 0 && next_height > content_height
            && column + 1 < item_count) {
            used_heights[column] = used_height;
            column++;
            used_height = outer_height;
        } else {
            used_height = next_height;
        }
        item_counts[column]++;
        if (item.style.margin_top_auto) auto_margins[column]++;
        if (item.style.margin_bottom_auto) auto_margins[column]++;
        int outer_width = box->width + item.style.margin.left
                          + item.style.margin.right;
        if (outer_width > widths[column]) widths[column] = outer_width;
    }
    used_heights[column] = used_height;
    size_t column_count = column + 1;
    JustifyContent justify = style_align_content_in_axis(style->justify_content,
        style->flex_direction == FLEX_COLUMN_REVERSE);
    int natural_width = style->gap * (int) (column_count - 1);
    for (size_t i = 0; i < column_count; i++) {
        natural_width = layout_add_coordinate(natural_width, widths[i]);
    }
    int free_width = content_width - natural_width;
    int between_extra = 0;
    int stretch_each = 0;
    int stretch_remainder = 0;
    JustifyContent align = style_align_content_in_axis(style->align_content,
                                                      style->flex_wrap_reverse);
    int initial_offset = layout_content_offset(align, free_width, (int) column_count,
                                              &between_extra);
    if (align == JUSTIFY_STRETCH && free_width > 0) {
        stretch_each = free_width / (int) column_count;
        stretch_remainder = free_width % (int) column_count;
    }

    if (!style->flex_wrap_reverse) {
        int cursor = content_x + initial_offset;
        for (size_t i = 0; i < column_count; i++) {
            origins[i] = cursor;
            int stretch = stretch_each
                          + ((int) i < stretch_remainder ? 1 : 0);
            cursor = layout_add_coordinate(
                cursor, widths[i] + stretch + style->gap + between_extra);
        }
    } else {
        int cursor = content_x + content_width - initial_offset;
        for (size_t i = 0; i < column_count; i++) {
            int stretch = stretch_each
                          + ((int) i < stretch_remainder ? 1 : 0);
            origins[i] = cursor - widths[i] - stretch;
            cursor = layout_subtract_coordinate(
                origins[i], style->gap + between_extra);
        }
    }

    FlexItemIterator place;
    flex_iterator_init(&place, context, container, style, order_plan);
    column = 0;
    used_height = 0;
    int item_index = 0;
    int auto_margin_seen = 0;
    while (flex_iterator_next(&place, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        const LayoutNodeBox *box = flex_item_box(context->layout, &item);
        if (box == NULL) continue;
        int outer_height = box->height + item.style.margin.top
                           + item.style.margin.bottom;
        int next_height = used_height == 0
                          ? outer_height
                          : used_height + style->row_gap + outer_height;
        if (used_height != 0 && next_height > content_height
            && column + 1 < column_count) {
            column++;
            used_height = 0;
            item_index = 0;
            auto_margin_seen = 0;
        }
        int before = used_height == 0 ? 0 : style->row_gap;
        used_height += before;
        int free_height = content_height - used_heights[column];
        if (free_height < 0 && justify != JUSTIFY_UNSAFE_CENTER) free_height = 0;
        int main_offset = 0;
        if (auto_margins[column] != 0 && free_height > 0) {
            bool auto_before = style->flex_direction == FLEX_COLUMN_REVERSE
                ? item.style.margin_bottom_auto
                : item.style.margin_top_auto;
            if (auto_before) auto_margin_seen++;
            main_offset = tilefinch_mul_div_int(
                free_height, auto_margin_seen, auto_margins[column]);
        } else if (justify == JUSTIFY_CENTER || justify == JUSTIFY_UNSAFE_CENTER) {
            main_offset = free_height / 2;
        } else if (justify == JUSTIFY_END) {
            main_offset = free_height;
        } else if (justify == JUSTIFY_SPACE_BETWEEN
                   && item_counts[column] > 1) {
            main_offset = tilefinch_mul_div_int(
                free_height, item_index, item_counts[column] - 1);
        } else if (justify == JUSTIFY_SPACE_AROUND) {
            main_offset = tilefinch_mul_div_int(
                free_height, 2 * item_index + 1, 2 * item_counts[column]);
        } else if (justify == JUSTIFY_SPACE_EVENLY) {
            main_offset = tilefinch_mul_div_int(
                free_height, item_index + 1, item_counts[column] + 1);
        }
        int target_y;
        if (style->flex_direction == FLEX_COLUMN_REVERSE) {
            target_y = content_top + content_height - used_height
                       - item.style.margin.bottom - box->height
                       - main_offset;
        } else {
            target_y = content_top + used_height + item.style.margin.top
                       + main_offset;
        }
        int track_width = widths[column] + stretch_each
            + ((int) column < stretch_remainder ? 1 : 0);
        int target_x = style->flex_wrap_reverse
            ? origins[column] + track_width - item.style.margin.right
              - box->width
            : origins[column] + item.style.margin.left;
        translate_flex_item(context->layout, &item,
                               target_x - box->x, target_y - box->y);
        used_height += outer_height;
        if (auto_margins[column] != 0) {
            bool auto_after = style->flex_direction == FLEX_COLUMN_REVERSE
                ? item.style.margin_top_auto
                : item.style.margin_bottom_auto;
            if (auto_after) auto_margin_seen++;
        }
        item_index++;
    }
    budget_free(context->layout->budget, tracks);
    return true;
}

/* Layout already chose the line boundaries. A relative offset or transform
   changes the visual origin, not the line to which an item belongs. */
static bool flex_new_line(const FlexOrderPlan *plan, size_t index,
                          int origin, int previous)
{
    if (plan->line_starts && index < plan->item_count)
        return (plan->line_starts[index / 8] & (1u << (index % 8))) != 0;
    return origin != previous;
}

int distribute_flex_rows(LayoutContext *context,
                                lxb_dom_node_t *container,
                                const ComputedStyle *style,
                                const FlexOrderPlan *order_plan,
                                int declared, int *stretch_free,
                                size_t *stretch_lines)
{
    *stretch_free = 0;
    *stretch_lines = 0;
    if (!style->flex_wrap || declared <= 0) return declared;
    JustifyContent align = style_align_content_in_axis(style->align_content,
                                                      style->flex_wrap_reverse);
    FlexItemIterator scan;
    FlatItem item;
    flex_iterator_init(&scan, context, container, style, order_plan);
    size_t line_count = 0;
    int line_origin = 0;
    int natural_top = 0;
    int natural_bottom = 0;
    size_t index = 0;
    while (flex_iterator_next(&scan, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        size_t current = index++;
        int origin = 0, height = 0;
        if (!flex_item_cross_metrics(context->layout, &item,
                                     &origin, &height)) continue;
        if (line_count == 0 || flex_new_line(order_plan, current, origin, line_origin)) {
            line_origin = origin;
            if (line_count == 0) natural_top = origin;
            line_count++;
        }
        if (origin + height > natural_bottom) natural_bottom = origin + height;
    }
    int free_cross = declared - (natural_bottom - natural_top);
    if (line_count == 0
        || align == JUSTIFY_START) return declared;
    if (free_cross > 0
        && style->align_content == JUSTIFY_STRETCH) {
        *stretch_free = free_cross;
        *stretch_lines = line_count;
    }
    FlexItemIterator place;
    flex_iterator_init(&place, context, container, style, order_plan);
    size_t line_index = 0;
    bool have_line = false;
    line_origin = 0;
    index = 0;
    while (flex_iterator_next(&place, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        size_t current = index++;
        int origin = 0, height = 0;
        if (!flex_item_cross_metrics(context->layout, &item,
                                     &origin, &height)) continue;
        if (!have_line) {
            line_origin = origin;
            have_line = true;
        } else if (flex_new_line(order_plan, current, origin, line_origin)) {
            line_origin = origin;
            line_index++;
        }
        int offset = 0;
        if (align == JUSTIFY_CENTER || align == JUSTIFY_UNSAFE_CENTER) {
            offset = free_cross / 2;
        } else if (align == JUSTIFY_END) {
            offset = free_cross;
        } else if (style->align_content == JUSTIFY_SPACE_BETWEEN) {
            if (free_cross > 0 && line_count > 1) {
                offset = tilefinch_mul_div_int(
                    free_cross, line_index, line_count - 1);
            }
        } else if (style->align_content == JUSTIFY_SPACE_AROUND) {
            /* The overflow fallback for distributed space-around is safe
               center; it must translate the intact line group rather than
               distributing a negative gap through it. */
            offset = free_cross < 0
                ? free_cross / 2
                : tilefinch_mul_div_int(
                    free_cross, 2 * line_index + 1, 2 * line_count);
        } else if (style->align_content == JUSTIFY_SPACE_EVENLY) {
            offset = free_cross < 0
                ? free_cross / 2
                : tilefinch_mul_div_int(
                    free_cross, line_index + 1, line_count + 1);
        } else if (style->align_content == JUSTIFY_STRETCH
                   && free_cross > 0) {
            offset = tilefinch_mul_div_int(
                free_cross, line_index, line_count);
        }
        if (offset != 0) {
            translate_flex_item(context->layout, &item, 0, offset);
        }
    }
    return declared;
}

/*
 * Resolve row cross-axis alignment after the line's tallest item is known.
 * Two streaming scans per line avoid a retained child table while keeping
 * links, controls, and descendant boxes attached to translated items.
 */
void align_flex_row_items(LayoutContext *context,
                                 lxb_dom_node_t *container,
                                 const ComputedStyle *style,
                                 const FlexOrderPlan *order_plan,
                                 int declared, int stretch_free,
                                 size_t stretch_lines)
{
    FlexItemIterator next_line;
    flex_iterator_init(&next_line, context, container, style, order_plan);
    size_t line_index = 0;
    size_t index = 0;
    int carry = 0;
    for (;;) {
        FlexItemIterator line_start = next_line;
        FlexItemIterator scan = line_start;
        FlatItem item;
        size_t line_items = 0;
        int line_origin = 0;
        int line_height = 0;
        int baseline_ascent = 0;
        int baseline_descent = 0;
        bool boundary = false;
        while (true) {
            FlexItemIterator before = scan;
            if (!flex_iterator_next(&scan, &item)) break;
            if (item.style.out_of_flow || item.style.fixed_position) continue;
            size_t current = index++;
            int origin = 0, height = 0;
            if (!flex_item_cross_metrics(context->layout, &item,
                                         &origin, &height)) continue;
            if (line_items == 0) line_origin = origin;
            else if (style->flex_wrap && flex_new_line(order_plan, current, origin, line_origin)) {
                index--;
                next_line = before;
                boundary = true;
                break;
            }
            if (height > line_height) line_height = height;
            AlignItems alignment = flex_item_alignment(style, &item.style);
            if (alignment == ALIGN_BASELINE
                && !item.style.margin_top_auto
                && !item.style.margin_bottom_auto) {
                int baseline = 0;
                if (flex_item_baseline(context, &item, order_plan, origin, height,
                                       &baseline)) {
                    if (baseline > baseline_ascent) {
                        baseline_ascent = baseline;
                    }
                    if (height - baseline > baseline_descent) {
                        baseline_descent = height - baseline;
                    }
                }
            }
            line_items++;
        }
        if (line_items == 0) break;
        if (!style->flex_wrap) {
            if (declared > line_height) line_height = declared;
        }
        if (stretch_free > 0 && line_index < stretch_lines) {
            int before = tilefinch_mul_div_int(
                stretch_free, line_index, stretch_lines);
            int after = tilefinch_mul_div_int(
                stretch_free, line_index + 1, stretch_lines);
            line_height += after - before;
        }
        int baseline_height = baseline_ascent + baseline_descent;
        int shift = carry;
        if (baseline_height > line_height) {
            /* Shift each following item once, not the entire tail of the
               container each time a line needs more descent. */
            carry = layout_add_coordinate(carry, baseline_height - line_height);
            line_height = baseline_height;
        }
        FlexItemIterator place = line_start;
        size_t placed = 0;
        while (placed < line_items && flex_iterator_next(&place, &item)) {
            if (item.style.out_of_flow || item.style.fixed_position) continue;
            if (shift) translate_flex_item(context->layout, &item, 0, shift);
            int origin = 0, height = 0;
            if (!flex_item_cross_metrics(context->layout, &item,
                                         &origin, &height)) continue;
            int free_cross = line_height - height;
            bool table_cell = style->display == DISPLAY_TABLE_ROW
                              && !item.anonymous_text
                              && item.style.display == DISPLAY_TABLE_CELL;
            if (table_cell) {
                if (table_cell_row_span(item.node) > 1
                    && table_cell_row_span_placed(context, item.node)) {
                    /* The table knows the final height of every row spanned;
                       aligning here would center the content twice. */
                    placed++;
                    continue;
                }
                int target_height = line_height - item.style.margin.top
                                    - item.style.margin.bottom;
                int content_offset = 0;
                if (free_cross > 0) {
                    if (item.style.vertical_align == VERTICAL_MIDDLE) {
                        content_offset = (free_cross + 1) / 2;
                    } else if (item.style.vertical_align
                               == VERTICAL_BOTTOM) {
                        content_offset = free_cross;
                    }
                }
                if (target_height > 0) {
                    stretch_flex_item_cross(context, &item,
                                            &item.style, target_height, false);
                }
                if (content_offset > 0) {
                    translate_table_cell_contents(context->layout,
                                                  item.node,
                                                  content_offset);
                }
                placed++;
                continue;
            }
            AlignItems alignment = flex_item_alignment(style, &item.style);
            if (item.style.margin_top_auto
                || item.style.margin_bottom_auto) {
                int offset = item.style.margin_top_auto
                    ? (item.style.margin_bottom_auto
                       ? free_cross / 2 : free_cross)
                    : 0;
                if (offset > 0) {
                    translate_flex_item(context->layout, &item,
                                           0, offset);
                }
                placed++;
                continue;
            }
            if (alignment == ALIGN_STRETCH && !item.style.has_height) {
                int target_height = line_height - item.style.margin.top
                                    - item.style.margin.bottom;
                if (target_height > 0) {
                    if (item.anonymous_text || item.generated_pseudo != PSEUDO_NONE)
                        stretch_flex_item_cross(context, &item, &item.style,
                                                target_height, false);
                    else
                        stretch_definite_item(context, &item, target_height, 0,
                                              true, false, false);
                }
                placed++;
                continue;
            }
            if (alignment == ALIGN_BASELINE) {
                int baseline = 0;
                if (flex_item_baseline(context, &item, order_plan, origin, height,
                                       &baseline)) {
                    int offset = baseline_ascent - baseline;
                    if (offset > 0) {
                        translate_flex_item(context->layout, &item,
                                               0, offset);
                    }
                }
                placed++;
                continue;
            }
            int offset = alignment == ALIGN_CENTER
                         ? free_cross / 2 : free_cross;
            if ((alignment == ALIGN_CENTER || alignment == ALIGN_END)
                && offset > 0) {
                translate_flex_item(context->layout, &item, 0, offset);
            }
            placed++;
        }
        line_index++;
        if (!boundary) break;
    }
}
