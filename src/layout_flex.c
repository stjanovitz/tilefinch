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
    if (item->align_self == ALIGN_SELF_BASELINE) return ALIGN_BASELINE;
    AlignItems alignment = item->align_self == ALIGN_SELF_STRETCH
        ? ALIGN_STRETCH : container->align_items;
    /* No taller than its content, so there is nothing to stretch. */
    if (alignment == ALIGN_STRETCH
        && item->max_height == STYLE_LENGTH_MIN_CONTENT
        && (container->display == DISPLAY_GRID
            || (container->flex_direction != FLEX_COLUMN
                && container->flex_direction != FLEX_COLUMN_REVERSE)))
        return ALIGN_START;
    return alignment;
}

/* An item's style as the cascade left it holds percentage margins and
   padding as percentages. Both refer to the width of its containing block:
   `width`, the content box of the flex container, for one in flow, else the
   padding box of the ancestor layout placed it against. */
static void resolve_item_edges(const LayoutContext *context, FlatItem *item,
                               int width)
{
    if (item->style.out_of_flow) {
        const LayoutDocument *layout = context->layout;
        const LayoutNodeBox *box = flex_item_box(layout, item);
        unsigned distance = box == NULL
            ? 0 : box->positioned_ancestor_distance;
        lxb_dom_node_t *owner = item->node;
        if (distance == UINT8_MAX) width = layout->width;
        else if (distance != 0) {
            while (distance-- != 0) owner = document_flat_parent(owner);
            box = owner == NULL ? NULL : layout_box_for_node(layout, owner);
            if (box != NULL) width = box->client_width;
        }
    }
    resolve_margin(context->sheet, &item->style, width);
    resolve_padding(context->sheet, &item->style, width);
}

/* `height`, the size an item would stretch to, within its maximum. Both are
   in terms of its `height` property; `containing_height` is negative where a
   percentage has nothing definite to refer to. */
static int flex_stretch_within_maximum(const LayoutContext *context,
                                       const ComputedStyle *style, int height,
                                       int containing_height)
{
    int maximum = 0;
    if (style->max_height == STYLE_LENGTH_NONE
        || style->max_height == STYLE_LENGTH_MIN_CONTENT
        || (style->max_height_percent && containing_height < 0)
        || !resolve_computed_length(context->sheet, style->max_height,
               style->max_height_percent, containing_height, &maximum)
        || maximum < 0) return height;
    return height < maximum ? height : maximum;
}

/* An item's border-box height; an estimate for a generated item this plan
   did not place, -1 for an item with no box. */
static int flex_item_height(LayoutContext *context, const FlatItem *item,
                            int width)
{
    LayoutNodeBox plain;
    const LayoutNodeBox *box = flex_item_flow_box(context, item, &plain);
    if (box != NULL) return box->height;
    if (item->generated_pseudo == PSEUDO_NONE) return -1;
    int height = layout_generated_item_height(context, item, width)
        - item->style.margin.top - item->style.margin.bottom;
    return height > 0 ? height : 0;
}

/* The next item in flow, with its edges resolved. */
static bool flex_next_in_flow(FlexItemIterator *iterator, FlatItem *item,
                              int width)
{
    do {
        if (!flex_iterator_next(iterator, item)) return false;
    } while (item->style.out_of_flow || item->style.fixed_position);
    resolve_item_edges(iterator->source.context, item, width);
    return true;
}

/* Moves a flex container's fixed child. The viewport holds its commands
   where they are, so its range steps aside, and takes the vertical part. */
__attribute__((noinline))
static void translate_fixed_flex_item(LayoutContext *context,
    const FlatItem *item, const LayoutNodeBox *box, int dx, int dy)
{
    LayoutDocument *layout = context->layout;
    size_t start = box->command_start, end = box->command_end;
    FixedRange *range = NULL;
    for (size_t i = layout->fixed_count; i-- != 0 && range == NULL;) {
        FixedRange *at = &layout->fixed_ranges[i];
        if (at->command_start == start && at->command_end == end
            && start < end) range = at;
    }
    if (range != NULL) {
        range->command_end = start;
        range->inset = layout_add_coordinate(range->inset, dy);
        dy = 0;
    }
    translate_flex_item(context, item, dx, dy);
    if (range != NULL) range->command_end = end;
}

/* Places an absolutely positioned child of a flex container on each axis
   where both its insets are auto: where it would be as the container's only
   item (Flexbox 4.1). The rectangle is the container's content box. The
   child's margins are resolved; an auto one counts as zero. */
void layout_align_positioned_flex_item(LayoutContext *context,
    const ComputedStyle *style, int content_x, int content_y,
    int content_width, int content_height, const FlatItem *item)
{
    LayoutNodeBox plain;
    const LayoutNodeBox *box = flex_item_flow_box(context, item, &plain);
    if (box == NULL) return;
    bool column = style->flex_direction == FLEX_COLUMN
        || style->flex_direction == FLEX_COLUMN_REVERSE;
    bool reversed = style->flex_direction == FLEX_ROW_REVERSE
        || style->flex_direction == FLEX_COLUMN_REVERSE;
    bool rtl = computed_style_direction_rtl(style);
    int moved[2] = {0, 0};
    for (int axis = 0; axis < 2; axis++) {
        bool vertical = axis != 0;
        if (vertical ? item->style.has_top || item->style.has_bottom
                     : item->style.has_left || item->style.has_right) continue;
        const StyleEdges *margin = &item->style.margin;
        int before = vertical ? margin->top : margin->left;
        int after = vertical ? margin->bottom : margin->right;
        int space = (vertical ? content_height - box->height
                              : content_width - box->width) - before - after;
        bool flipped;
        JustifyContent justify;
        if (vertical == column) {
            justify = style->justify_content & (JustifyContent) ~JUSTIFY_FLAGS;
            flipped = reversed != (!column && rtl);
            /* The physical sides are the start of a column. */
            if (justify == JUSTIFY_LEFT || justify == JUSTIFY_RIGHT)
                justify = column ? JUSTIFY_START_EXPLICIT
                    : (justify == JUSTIFY_RIGHT) != flipped
                        ? JUSTIFY_END : JUSTIFY_FLEX_START;
            justify = style_align_content_in_axis(
                justify | (style->justify_content & JUSTIFY_SAFE), reversed);
        } else {
            AlignItems align = flex_item_alignment(style, &item->style);
            justify = align == ALIGN_CENTER ? JUSTIFY_CENTER
                : align == ALIGN_END ? JUSTIFY_END : JUSTIFY_START;
            flipped = column ? flex_column_from_right(style) : style->flex_wrap_reverse;
        }
        int unused_gap = 0;
        int offset = layout_content_offset(justify, space, 1, &unused_gap);
        if (flipped) offset = space - offset;
        moved[axis] = (vertical ? content_y - box->y : content_x - box->x)
            + before + offset;
    }
    if (moved[0] == 0 && moved[1] == 0) return;
    if (item->style.fixed_position)
        translate_fixed_flex_item(context, item, box, moved[0], moved[1]);
    else translate_flex_item(context, item, moved[0], moved[1]);
}

/* The same, when the container's box and its style's edges are final. */
static void realign_positioned_flex_item(LayoutContext *context,
    const ComputedStyle *style, const LayoutNodeBox *box, const FlatItem *item)
{
    int left = style->border.left + style->padding.left;
    int top = style->border.top + style->padding.top;
    layout_align_positioned_flex_item(context, style,
        layout_add_coordinate(box->x, left), layout_add_coordinate(box->y, top),
        box->width - left - style->border.right - style->padding.right,
        box->height - top - style->border.bottom - style->padding.bottom, item);
}

void layout_realign_deferred_flex_child(LayoutContext *context,
    lxb_dom_node_t *child, const ComputedStyle *container)
{
    if (container->display != DISPLAY_FLEX
        && container->display != DISPLAY_INLINE_FLEX) return;
    lxb_dom_node_t *node = document_flat_parent(child);
    const LayoutNodeBox *box = layout_box_for_node(context->layout, node);
    const LayoutNodeBox *around = node == NULL ? NULL
        : layout_box_for_node(context->layout, document_flat_parent(node));
    if (box == NULL) return;
    ComputedStyle style = *container;
    resolve_padding(context->sheet, &style,
                    around == NULL ? box->width : around->client_width);
    FlatItem item = {.node = child};
    layout_style_for_node_into(context, child, container, &item.style);
    resolve_margin(context->sheet, &item.style, box->width);
    realign_positioned_flex_item(context, &style, box, &item);
}

static LayoutGeneratedBox *generated_box_find(LayoutContext *context,
                                              const lxb_dom_node_t *node,
                                              PseudoElement pseudo)
{
    for (size_t i = context->generated_box_count; i != 0; i--) {
        LayoutGeneratedBox *box = &context->generated_boxes[i - 1u];
        if (box->node == node && box->pseudo == pseudo) return box;
    }
    return NULL;
}

void layout_note_generated_box(LayoutContext *context,
                               const LayoutNodeBox *box, PseudoElement pseudo)
{
    LayoutGeneratedBox *boxes = context->generated_boxes;
    if (context->generated_box_count == LAYOUT_GENERATED_BOX_LIMIT) {
        /* Containers are resized soon after they are laid out. */
        context->generated_box_count /= 2u;
        memmove(boxes, boxes + context->generated_box_count,
                context->generated_box_count * sizeof(*boxes));
    } else if (context->generated_box_count
               == context->generated_box_capacity) {
        size_t capacity = context->generated_box_capacity == 0
            ? 16u : context->generated_box_capacity * 2u;
        boxes = budget_realloc_array(context->layout->budget, boxes,
                                     capacity, sizeof(*boxes));
        if (boxes == NULL) return;
        context->generated_boxes = boxes;
        context->generated_box_capacity = capacity;
    }
    const DrawCommand *first = box->command_start < box->command_end
        ? &context->layout->commands[box->command_start] : NULL;
    boxes[context->generated_box_count++] = (LayoutGeneratedBox) {
        .node = box->node, .pseudo = pseudo,
        .start = box->command_start, .end = box->command_end,
        .dx = first == NULL ? 0 : box->x - first->x,
        .dy = first == NULL ? 0 : box->y - first->y,
        .width = box->width, .height = box->height
    };
}

/* Gives a plan the generated items laid out before it was built. */
void flex_plan_recall_generated(LayoutContext *context,
                                const lxb_dom_node_t *node,
                                const ComputedStyle *style,
                                FlexOrderPlan *plan)
{
    plan->generated_boxes = plan->inline_generated_boxes;
    plan->no_generated_items = !layout_generates_items(style);
    if (plan->no_generated_items) return;
    for (unsigned i = 0; i < 2u; i++) {
        const LayoutGeneratedBox *kept = generated_box_find(
            context, node, i == 0 ? PSEUDO_BEFORE : PSEUDO_AFTER);
        if (kept == NULL || kept->end > context->layout->count) continue;
        const DrawCommand *first = kept->start < kept->end
            ? &context->layout->commands[kept->start] : NULL;
        plan->inline_generated_boxes[i] = (LayoutNodeBox) {
            .node = (lxb_dom_node_t *) node,
            .x = first == NULL ? 0 : first->x + kept->dx,
            .y = first == NULL ? 0 : first->y + kept->dy,
            .width = kept->width, .height = kept->height,
            .client_width = kept->width, .client_height = kept->height,
            .command_start = kept->start, .command_end = kept->end
        };
    }
}

/* `node`'s padding box grew by `delta` to `height`: the boxes anchored to
   its bottom follow. */
__attribute__((noinline))
static void shift_bottom_anchored(LayoutContext *context,
                                  const lxb_dom_node_t *node,
                                  int height, int delta)
{
    for (size_t i = 0; i < context->inset_anchored_count; i++) {
        const LayoutInsetAnchored *note = &context->inset_anchored[i];
        if (note->containing_node != node || !note->from_bottom) continue;
        int dy = delta;
        if (note->percent)
            dy -= resolve_declared_length(context->sheet, note->bottom, true,
                                          height)
                - resolve_declared_length(context->sheet, note->bottom, true,
                                          height - delta);
        translate_node_subtree(context->layout, note->node, 0, dy);
    }
}

/* The strip of the one horizontal border of a box no taller than it: the
   last decoration with the border box's own geometry. Any earlier one is a
   background, which grows with the box where the strip does not. */
static size_t only_border_strip(const LayoutDocument *layout,
                                const LayoutNodeBox *box, size_t command_end)
{
    for (size_t i = command_end; i-- > box->command_start;) {
        const DrawCommand *command = &layout->commands[i];
        if (i >= box->scroll_command_start && i < box->scroll_command_end)
            i = box->scroll_command_start;
        else if (command->type != DRAW_TEXT && command->x == box->x
                 && command->y == box->y && command->width == box->width
                 && command->height == box->height) return i;
    }
    return SIZE_MAX;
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
    bool only_border = old_height > 0
        && old_height == style->border.top + style->border.bottom
        && (style->border.top == 0 || style->border.bottom == 0);
    size_t strip = only_border
        ? only_border_strip(layout, box, command_end) : SIZE_MAX;
    for (size_t i = box->command_start; i < command_end; i++) {
        if (i >= box->scroll_command_start
            && i < box->scroll_command_end) continue;
        DrawCommand *command = &layout->commands[i];
        if (i == strip) {
            if (style->border.bottom > 0) command->y += delta;
            continue;
        }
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
            } else if (generated) {
                command->y = layout_add_coordinate(command->y,
                    layout_generated_text_offset(style, delta, true));
            }
            continue;
        }
        if (style->border.bottom > 0 && !only_border
            && (command->y == old_bottom - style->border.bottom
                /* A collapsed border lies half outside its cell. */
                || (style->display == DISPLAY_TABLE_CELL
                    && command->y == old_bottom - style->border.bottom / 2))
            && command->height == style->border.bottom) {
            command->y += delta;
        } else if (command->y == box->y
                   && command->height == old_height) {
            command->height = target_height;
        } else if ((command->y == box->y + style->border.top
                    && command->height
                       == old_height - style->border.top
                                       - style->border.bottom)
                   /* A native control's face lies one pixel inside its
                      edge, under a thicker border. */
                   || (style->border.top > 1 && style->border.bottom > 1
                       && command->y == box->y + 1
                       && command->height == old_height - 2)) {
            command->height += delta;
        }
    }
    if (generated) {
        box->height = target_height;
        box->client_height += delta;
        LayoutGeneratedBox *kept = generated_box_find(
            context, node, item->generated_pseudo);
        if (kept != NULL) kept->height = target_height;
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
    layout_box_stretched(layout, box, delta);
    if (box->content_height < box->client_height) {
        box->content_height = box->client_height;
    }
    if (context->inset_anchored_count != 0)
        shift_bottom_anchored(context, node, target_height
            - style->border.top - style->border.bottom, delta);
    JustifyContent position = layout_block_content_position(node, style);
    if (position != JUSTIFY_START)
        layout_translate_box_contents(layout, node,
            position == JUSTIFY_CENTER ? delta / 2 : delta);
    /* A nested auto-height row was aligned at its natural height before
       its parent stretched it. Its own center/end-aligned children must
       follow the new used cross size, not remain pinned to the top. Apply
       only the difference: replaying alignment would double the old offset.
       Wrapping rows require line distribution and stay on their existing
       path; this is the single-line cross-axis correction. An absolutely
       positioned child is alone in its container whatever the direction. */
    if (style->display == DISPLAY_FLEX
        || style->display == DISPLAY_INLINE_FLEX) {
        bool single_row = (style->flex_direction == FLEX_ROW
                           || style->flex_direction == FLEX_ROW_REVERSE)
                          && !style->flex_wrap;
        int edges = style->padding.top + style->padding.bottom
                    + style->border.top + style->border.bottom;
        int old_content = old_height - edges;
        int new_content = target_height - edges;
        int content_width = box->width
            - style->padding.left - style->padding.right
            - style->border.left - style->border.right;
        FlexOrderPlan generated_items = {0};
        flex_plan_recall_generated(context, node, style, &generated_items);
        if (!single_row) generated_items.no_generated_items = true;
        FlexItemIterator iterator;
        FlatItem item;
        flex_iterator_init(&iterator, context, node, style, &generated_items);
        while (flex_iterator_next(&iterator, &item)) {
            resolve_item_edges(context, &item, content_width);
            if (item.style.out_of_flow || item.style.fixed_position)
                realign_positioned_flex_item(context, style, box, &item);
            if (!single_row || item.style.out_of_flow
                || item.style.fixed_position) continue;
            const LayoutNodeBox *child = flex_item_box(layout, &item);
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
                else if (alignment == ALIGN_STRETCH && !item.style.has_height
                         && item.generated_pseudo != PSEUDO_NONE)
                    stretch_flex_item_cross(context, &item, &item.style,
                        new_content - item.style.margin.top
                            - item.style.margin.bottom, false);
            }
            if (offset != 0)
                translate_flex_item(context, &item, 0, offset);
        }
    }
}

static FlexMainItem *plan_measured_column(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const FlexOrderPlan *order, int width, int height, int extent,
    size_t count, bool definite, bool shrink);

/* Final content-sized grid tracks are definite for stretched items. Carry
   that size through percentage-height descendants, including lifted
   display:contents children, without laying out the entire row twice. The
   item's edges are resolved.
   `column_growth`: the height is a flexed main size, definite for
   percentages only if the column's own is (`definite_percent`). */
static void stretch_definite_item(LayoutContext *context, const FlatItem *item,
                                  int target_height, unsigned depth,
                                  bool flex_cross, bool definite_percent,
                                  bool column_growth)
{
    if (item->generated_pseudo != PSEUDO_NONE) {
        /* It has no children to size, and `node` is its container. */
        stretch_flex_item_cross(context, item, &item->style, target_height,
                                false);
        return;
    }
    const LayoutNodeBox *box = flex_item_box(context->layout, item);
    if (box == NULL || target_height < 0 || depth >= 16 ||
        (target_height == box->height && column_growth) ||
        (!flex_cross && !column_growth && (target_height < box->height
            /* Of the same height, but not yet a definite one. */
            || (target_height == box->height
                && !box->unresolved_descendant_height))) ||
        (target_height < box->height && !definite_percent)) return;
    bool grid = item->style.display == DISPLAY_GRID
        || item->style.display == DISPLAY_INLINE_GRID;
    /* A row passes the height on to the items it stretches. */
    bool single_row = (item->style.display == DISPLAY_FLEX
                       || item->style.display == DISPLAY_INLINE_FLEX)
        && (item->style.flex_direction == FLEX_ROW
            || item->style.flex_direction == FLEX_ROW_REVERSE)
        && !item->style.flex_wrap;
    if (flex_cross && !box->unresolved_descendant_height && !grid
        && !single_row) {
        stretch_flex_item_cross(context, item, &item->style,
                                target_height, definite_percent);
        return;
    }
    int old_height = box->height;
    ComputedStyle style = item->style;
    int edges = style.padding.top + style.padding.bottom
                + style.border.top + style.border.bottom;
    int content_width = box->width - style.padding.left - style.padding.right
        - style.border.left - style.border.right;
    ComputedStyle sized = style;
    sized.has_height = true;
    sized.height_percent = false;
    sized.height = target_height - (style.box_sizing_border_box ? 0 : edges);
    target_height = style_content_height(context->sheet, &sized, box->width,
                                         target_height) + edges;
    if ((!flex_cross && !column_growth && (target_height < old_height
            || (target_height == old_height
                && !box->unresolved_descendant_height)))
        || (target_height < old_height && !definite_percent)) return;
    int old_content = old_height > edges ? old_height - edges : 0;
    int content = target_height > edges ? target_height - edges : 0;
    bool column = (style.display == DISPLAY_FLEX
                   || style.display == DISPLAY_INLINE_FLEX)
                  && (style.flex_direction == FLEX_COLUMN
                      || style.flex_direction == FLEX_COLUMN_REVERSE)
                  && !style.flex_wrap;
    bool row = single_row;
    FlexOrderPlan order = {0};
    if (column && !flex_order_plan_build(&order, context, item->node, &style)) return;
    flex_plan_recall_generated(context, item->node, &style, &order);
    stretch_flex_item_cross(context, item, &style, target_height, definite_percent);
    box = flex_item_box(context->layout, item);
    if (box == NULL || box->height != target_height) {
        flex_order_plan_destroy(&order);
        return;
    }
    if (style.has_height && style.height_percent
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
    if (grid) grid = layout_restretch_grid(context, item->node, &style,
                                           content_width, content);
    bool reverse = style.flex_direction == FLEX_COLUMN_REVERSE;
    FlexItemIterator iterator;
    FlatItem child;
    size_t count = 0;
    size_t auto_margins = 0;
    size_t growers = 0;
    int used = 0;
    if (column) {
        flex_iterator_init(&iterator, context, item->node, &style, &order);
        while (flex_next_in_flow(&iterator, &child, content_width)) {
            int child_height = flex_item_height(context, &child, content_width);
            if (child_height < 0) continue;
            if (count++) used = layout_add_coordinate(used, style.row_gap);
            if (child.style.flex_grow) growers++;
            used = layout_add_coordinate(used, child_height
                + child.style.margin.top + child.style.margin.bottom);
            auto_margins += child.style.margin_top_auto
                            + child.style.margin_bottom_auto;
        }
    }
    int growth = 0;
    /* A nested column that just acquired a definite size distributes its
       surplus among its own growers. */
    bool resolves_percent = !column_growth || definite_percent;
    FlexMainItem *plan = growers != 0 && content > used
        ? plan_measured_column(context, item->node, &style, &order,
                               content_width, content, 0, count,
                               resolves_percent, false)
        : NULL;
    size_t planned = 0;
    flex_iterator_init(&iterator, context, item->node, &style, &order);
    while (flex_iterator_next(&iterator, &child)) {
        if (child.style.fixed_position || (grid && !child.style.out_of_flow))
            continue;
        const LayoutNodeBox *child_box = flex_item_box(context->layout, &child);
        if (child_box == NULL) {
            if (child.generated_pseudo != PSEUDO_NONE) planned++;
            continue;
        }
        const FlexMainItem *main = plan != NULL && !child.style.out_of_flow
            ? &plan[planned++] : NULL;
        int old_child_height = child_box->height;
        resolve_item_edges(context, &child, content_width);
        int child_edges = child.style.padding.top + child.style.padding.bottom
            + child.style.border.top + child.style.border.bottom;
        bool positioned = child.style.out_of_flow
            && (style.relative_position || style.out_of_flow);
        int reference = positioned
            ? target_height - style.border.top - style.border.bottom : content;
        if (main != NULL && main->grow != 0) {
            stretch_definite_item(context, &child, main->result
                - child.style.margin.top - child.style.margin.bottom,
                depth + 1, false, resolves_percent, true);
        } else if (resolves_percent && !child.anonymous_text
            && child.generated_pseudo == PSEUDO_NONE
            && (child.style.has_height ? child.style.height_percent
                : child.style.min_height_percent
                  && child.style.min_height > 0)) {
            /* A percentage minimum only ever makes the child taller. */
            bool exact = child.style.has_height
                && (flex_cross || column_growth);
            int height = style_content_height(context->sheet, &child.style,
                                              box->width, reference);
            stretch_definite_item(context, &child, height + child_edges,
                                  depth + 1, flex_cross, exact, column_growth);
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
        } else if (row && !child.style.out_of_flow && !child.style.has_height
                   && !child.style.margin_top_auto && !child.style.margin_bottom_auto
                   && flex_item_alignment(&style, &child.style) == ALIGN_STRETCH) {
            stretch_definite_item(context, &child, content
                - child.style.margin.top - child.style.margin.bottom, depth + 1,
                flex_cross, column_growth && definite_percent, column_growth);
        }
        child_box = flex_item_box(context->layout, &child);
        int added = child_box != NULL ? child_box->height - old_child_height : 0;
        if (positioned && added != 0 && !child.style.has_top
            && child.style.has_bottom)
            translate_flex_item(context, &child, 0, -added);
        if (positioned && child_box != NULL && child.style.has_top
            && (child.style.inset_percent_mask & STYLE_INSET_TOP_PERCENT) != 0) {
            /* Placed by the height the box had before. */
            int moved = resolve_declared_length(context->sheet, child.style.top,
                                                true, reference)
                - resolve_declared_length(context->sheet, child.style.top, true,
                                          reference - target_height + old_height);
            if (moved != 0) translate_flex_item(context, &child, 0, moved);
        }
        /* Its own percentage height may have changed since. */
        if ((row || column) && child.style.out_of_flow && added != 0)
            realign_positioned_flex_item(context, &style, box, &child);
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
            if (offset) translate_flex_item(context, &child, 0, offset);
        }
        if ((column || (flex_cross && !row)) && !child.style.out_of_flow) {
            int offset = reverse ? -growth - added : growth;
            if (offset) translate_flex_item(context, &child, 0, offset);
            growth = layout_add_coordinate(growth, added);
        }
    }
    if (column && count != 0) {
        size_t index = 0, seen_margins = 0;
        int before = old_content > used ? old_content - used : 0;
        int after = content > used + growth ? content - used - growth : 0;
        /* `end`/`start` follow the writing mode, not the reversed main axis;
           `before` and `after` are never an overflow. */
        JustifyContent justify = style_align_content_for_space(
            style_align_content_in_axis(style.justify_content, reverse), 0);
        flex_iterator_init(&iterator, context, item->node, &style, &order);
        while (flex_iterator_next(&iterator, &child)) {
            if (child.style.out_of_flow || child.style.fixed_position
                || (child.generated_pseudo == PSEUDO_NONE
                    && flex_item_box(context->layout, &child) == NULL)) continue;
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
            if (offset) translate_flex_item(context, &child, 0, offset);
            if (auto_margins) seen_margins += reverse ? child.style.margin_top_auto
                                                     : child.style.margin_bottom_auto;
            index++;
        }
    }
    if (plan != NULL) budget_free(order.budget, plan);
    flex_order_plan_destroy(&order);
}

void layout_stretch_grid_item(LayoutContext *context, const FlatItem *item,
                              int target_height)
{
    stretch_definite_item(context, item, target_height, 0, false, false, false);
}

/* The same for a row that became shorter than the item. */
void layout_shrink_grid_item(LayoutContext *context, const FlatItem *item,
                             int target_height)
{
    const LayoutNodeBox *box = flex_item_box(context->layout, item);
    if (box != NULL && target_height < box->height)
        stretch_definite_item(context, item, target_height < 0 ? 0 : target_height,
                              0, true, true, false);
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
        layout_translate_box_contents(context->layout, cell,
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

static int flex_limit_main(const FlexMainItem *item, int value)
{
    if (value > item->maximum) value = item->maximum;
    return value < item->minimum ? item->minimum : value;
}

/* Flexbox 9.7 for a single-line column whose items are already laid out at
   their natural heights, which stand in for content sizes. The result is in
   iterator order. An item with a height of its own shrinks to its content's
   (order->natural_heights), a scroll container and one without an automatic
   minimum further; the rest keep their natural height. `extent`: the
   column's natural height, if generated content beside the items may take
   part of it. `definite`: percentages resolve against `height`. NULL when no
   item can change, or for a column this does not cover; the caller frees the
   result. */
__attribute__((noinline))
static FlexMainItem *plan_measured_column(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const FlexOrderPlan *order, int width, int height, int extent,
    size_t count, bool definite, bool shrink)
{
    if (count == 0 || count > LAYOUT_MEASURED_COLUMN_LIMIT) return NULL;
    FlexMainItem *items = budget_alloc_array_category(
        order->budget, BUDGET_CATEGORY_LAYOUT, count, sizeof(*items));
    if (items == NULL) return NULL;
    const Stylesheet *sheet = context->sheet;
    int available = layout_subtract_coordinate(height, layout_clamp_coordinate(
        (int64_t) style->row_gap * (int64_t) (count - 1u)));
    int64_t used = 0, hypothetical = 0;
    size_t i = 0;
    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, node, style, order);
    while (flex_iterator_next(&iterator, &item)) {
        ComputedStyle *s = &item.style;
        if (s->out_of_flow || s->fixed_position) continue;
        resolve_padding(sheet, s, width);
        resolve_margin(sheet, s, width);
        int box_height = flex_item_height(context, &item, width);
        if (box_height < 0 || i == count) goto decline;
        int margin = s->margin.top + s->margin.bottom;
        int measured = layout_add_coordinate(box_height, margin);
        used += measured;
        FlexMainItem *main = &items[i++];
        *main = (FlexMainItem) {
            .basis = measured, .inner = box_height, .minimum = measured,
            .natural = measured,
            .maximum = LAYOUT_COORDINATE_LIMIT
        };
        if (item.anonymous_text || item.generated_pseudo != PSEUDO_NONE) {
            if (!item.anonymous_text) main->grow = s->flex_grow;
            hypothetical += measured;
            continue;
        }
        int edge = s->padding.top + s->padding.bottom
            + s->border.top + s->border.bottom;
        int offset = margin + (s->box_sizing_border_box ? 0 : edge);
        main->grow = s->flex_grow;
        main->shrink = s->flex_shrink;
        main->inner = box_height > edge ? box_height - edge : 0;
        if (s->has_flex_basis && s->flex_basis >= 0
            && s->flex_basis < STYLE_LENGTH_FIT_CONTENT
            && (definite || !s->flex_basis_percent)) {
            int basis = resolve_declared_length(sheet, s->flex_basis,
                s->flex_basis_percent, height);
            if (s->box_sizing_border_box)
                basis = layout_subtract_coordinate(basis, edge);
            main->inner = basis > 0 ? basis : 0;
            main->basis = layout_add_coordinate(main->inner, edge + margin);
        }
        int natural = order->natural_heights == NULL ? 0
            : order->natural_heights[i - 1u];
        if (s->min_height == STYLE_LENGTH_MIN_CONTENT) {
            main->minimum = layout_add_coordinate(
                natural != 0 ? natural - 1 : box_height, margin);
        } else if (!s->min_height_auto
            || (s->overflow_y_scroll && !s->overflow_y_clip_only)
            || document_node_is_tag(item.node, LXB_TAG_TEXTAREA)) {
            int minimum = definite || !s->min_height_percent
                ? resolve_declared_length(sheet, s->min_height,
                                          s->min_height_percent, height) : 0;
            main->minimum = layout_add_coordinate(minimum, offset);
            if (main->minimum < edge + margin) main->minimum = edge + margin;
        } else if (natural != 0 && natural - 1 < box_height
                   && !layout_replaced_element_tag(item.node)) {
            main->minimum = layout_add_coordinate(natural - 1, margin);
        }
        int maximum;
        if (s->max_height != STYLE_LENGTH_NONE
            && (definite || !s->max_height_percent)
            && resolve_computed_length(sheet, s->max_height,
                                       s->max_height_percent, height, &maximum))
            main->maximum = layout_add_coordinate(maximum, offset);
        hypothetical += flex_limit_main(main, main->basis);
    }
    if (extent > used + (height - available))
        available = layout_subtract_coordinate(available,
            layout_clamp_coordinate(extent - used - (height - available)));
    if (!shrink && hypothetical > available)
        available = layout_clamp_coordinate(hypothetical);
    if (i == count) {
        flex_resolve_main(items, count, available);
        for (size_t at = 0; at < count; at++)
            if (items[at].result != items[at].natural) return items;
    }
decline:
    budget_free(order->budget, items);
    return NULL;
}

static int distribute_column(LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const FlexOrderPlan *order, int width,
    int height, int extent, size_t count, bool definite, bool shrink,
    unsigned depth);

/* A column item shrank below its content. When it is a column too, its own
   items shrink to fit before anything overflows: the scroll area of a
   dialog, above buttons that stay in view. */
static void shrink_nested_column(LayoutContext *context, const FlatItem *item,
                                 bool definite, unsigned depth)
{
    const ComputedStyle *style = &item->style;
    const LayoutNodeBox *box = flex_item_box(context->layout, item);
    if (box == NULL || depth >= 16 || style->flex_wrap
        || style->flex_direction != FLEX_COLUMN
        || (style->display != DISPLAY_FLEX
            && style->display != DISPLAY_INLINE_FLEX)) return;
    int width = box->width - style->padding.left - style->padding.right
        - style->border.left - style->border.right;
    int height = box->height - style->padding.top - style->padding.bottom
        - style->border.top - style->border.bottom;
    if (width <= 0 || height <= 0) return;
    FlexOrderPlan order = {0};
    if (!flex_order_plan_build(&order, context, item->node, style)) return;
    flex_plan_recall_generated(context, item->node, style, &order);
    FlexItemIterator iterator;
    FlatItem child;
    size_t count = 0;
    int64_t used = 0;
    flex_iterator_init(&iterator, context, item->node, style, &order);
    while (flex_next_in_flow(&iterator, &child, width)) {
        int child_height = flex_item_height(context, &child, width);
        if (child_height < 0) continue;
        if (count++) used += style->row_gap;
        used += (int64_t) child_height + child.style.margin.top
            + child.style.margin.bottom;
    }
    int moved = count == 0 || used <= height ? 0
        : distribute_column(context, item->node, style, &order, width, height,
                            0, count, definite, true, depth);
    flex_order_plan_destroy(&order);
    LayoutNodeBox *shrunk = layout_box_for_node_mutable(context->layout,
                                                        item->node);
    if (shrunk == NULL || moved >= 0) return;
    shrunk->content_height += moved;
    if (shrunk->content_height < shrunk->client_height)
        shrunk->content_height = shrunk->client_height;
}

int layout_distribute_column(LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const FlexOrderPlan *order, int width,
    int height, int extent, size_t count, bool definite, bool shrink)
{
    return distribute_column(context, node, style, order, width, height,
                             extent, count, definite, shrink, 0);
}

static int distribute_column(LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const FlexOrderPlan *order, int width,
    int height, int extent, size_t count, bool definite, bool shrink,
    unsigned depth)
{
    if (style->flex_wrap) return 0;
    FlexMainItem *items = plan_measured_column(
        context, node, style, order, width, height, extent, count, definite,
        shrink);
    if (items == NULL) return 0;
    int moved = 0;
    size_t i = 0;
    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, node, style, order);
    while (i < count && flex_next_in_flow(&iterator, &item, width)) {
        LayoutNodeBox plain;
        const LayoutNodeBox *box = flex_item_flow_box(context, &item,
                                                      &plain);
        if (box == NULL) {
            if (item.generated_pseudo == PSEUDO_NONE) break;
            i++;
            continue;
        }
        int old_height = box->height;
        int target = items[i++].result - item.style.margin.top
            - item.style.margin.bottom;
        if (moved != 0) translate_flex_item(context, &item, 0, moved);
        if (item.anonymous_text || target == old_height) continue;
        if (target > old_height) {
            stretch_definite_item(context, &item, target, 0, false, definite, true);
        } else if (item.style.overflow_y_scroll
                   && !item.style.overflow_y_clip_only) {
            stretch_flex_item_cross(context, &item, &item.style, target, false);
        } else {
            stretch_definite_item(context, &item, target, 0, false, true, true);
        }
        if (target < old_height)
            shrink_nested_column(context, &item, definite, depth + 1);
        box = flex_item_flow_box(context, &item, &plain);
        if (box != NULL) moved += box->height - old_height;
    }
    budget_free(order->budget, items);
    return moved;
}

/* Move the in-flow contents of a table cell within its row-height shell.  An
   absolutely/fixed positioned descendant is positioned against its
   containing block, not the cell's vertical-align content offset.  Move the
   retained range first, then undo that translation once for every top-level
   out-of-flow subtree so paint, hit regions and node geometry stay coherent. */

bool text_has_content(lxb_dom_node_t *node)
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
            if (layout_child_is_outside(iterator->container,
                                        &iterator->container_style, node,
                                        &item->style)) continue;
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
    budget_free(plan->budget, plan->values);
    budget_free(plan->budget, plan->baselines);
    budget_free(plan->budget, plan->main_items);
    budget_free(plan->budget, plan->natural_heights);
    budget_free(plan->budget, plan->ordered_nodes);
    budget_free(plan->budget, plan->line_starts);
    plan->ordered_nodes = NULL;
    plan->line_starts = NULL;
    plan->main_items = NULL;
    plan->natural_heights = NULL;
    plan->baselines = NULL;
    plan->baseline_count = 0;
    plan->values = NULL;
    plan->count = 0;
    plan->active = false;
    plan->item_count = 0;
}

typedef struct {
    lxb_dom_node_t *node;
    int order;
    uint32_t at;
} FlexOrderEntry;

static int flex_order_compare(const void *left, const void *right)
{
    const FlexOrderEntry *a = left, *b = right;
    if (a->order != b->order) return a->order < b->order ? -1 : 1;
    return a->at < b->at ? -1 : a->at > b->at;
}

/* Lists the `count` items of a container in order-modified document order.
   Without the memory the plan has no list. */
__attribute__((noinline))
static void flex_order_plan_list(FlexOrderPlan *plan, LayoutContext *context,
                                 lxb_dom_node_t *container,
                                 const ComputedStyle *style, size_t count)
{
    if (count > FLEX_ORDER_ITEM_LIMIT) return;
    FlexOrderEntry *entries = budget_alloc_array_category(
        plan->budget, BUDGET_CATEGORY_LAYOUT, count, sizeof(*entries));
    if (entries == NULL) return;
    FlatItemIterator iterator;
    FlatItem item;
    flat_iterator_init(&iterator, context, container, style);
    size_t used = 0;
    while (used < count && flat_iterator_next(&iterator, &item)) {
        entries[used] = (FlexOrderEntry) {
            item.node, item.style.order, (uint32_t) used
        };
        used++;
    }
    qsort(entries, used, sizeof(*entries), flex_order_compare);
    /* The nodes alone stay, in the same block. */
    lxb_dom_node_t **nodes = (lxb_dom_node_t **) entries;
    for (size_t i = 0; i < used; i++) {
        lxb_dom_node_t *node = entries[i].node;
        memcpy(&nodes[i], &node, sizeof(node));
    }
    plan->ordered_nodes = nodes;
    plan->ordered_count = used;
}

bool flex_order_plan_build(FlexOrderPlan *plan,
                                  LayoutContext *context,
                                  lxb_dom_node_t *container,
                                  const ComputedStyle *style)
{
    *plan = (FlexOrderPlan) {.budget = context->layout->budget};
    /* One proof per plan, not two empty ComputedStyles per iterator pass.
       CSSOM changes produce a fresh plan on the next layout. */
    plan->no_generated_items = !layout_generates_items(style)
        || (!style_pseudo_may_generate(context->sheet, PSEUDO_BEFORE)
            && !style_pseudo_may_generate(context->sheet, PSEUDO_AFTER));
    plan->generated_boxes = plan->inline_generated_boxes;
    FlexItemIterator scan;
    FlatItem item;
    bool generated = false;
    bool ordered = false;
    size_t count = 0;
    int values[FLEX_ORDER_VALUE_LIMIT];
    flex_iterator_init(&scan, context, container, style, plan);
    while (flex_iterator_next(&scan, &item)) {
        bool placed = item.style.out_of_flow || item.style.fixed_position;
        generated = generated || item.generated_pseudo != PSEUDO_NONE;
        plan->item_count += !placed;
        count++;
        /* Rows borrow the iterator, not flex ordering. The count is enough. */
        if (style->display == DISPLAY_TABLE_ROW) continue;
        ordered = ordered || item.style.order != 0;
        size_t insert = 0;
        while (insert < plan->count && values[insert] < item.style.order)
            insert++;
        if (insert < plan->count && values[insert] == item.style.order)
            continue;
        if (plan->count == FLEX_ORDER_VALUE_LIMIT) continue;
        memmove(values + insert + 1, values + insert,
                (plan->count - insert) * sizeof(*values));
        values[insert] = item.style.order;
        plan->count++;
    }
    if (!ordered) return true;
    if (plan->count == 1) return true;
    if (!generated)
        flex_order_plan_list(plan, context, container, style, count);
    /* A walk per value finds generated items too. With very many values the
       items keep their document order instead of a walk for each. */
    if (plan->ordered_nodes != NULL || plan->count == FLEX_ORDER_VALUE_LIMIT)
        return true;
    plan->values = budget_alloc_array(plan->budget, plan->count,
                                      sizeof(*values));
    if (plan->values == NULL) {
        flex_order_plan_destroy(plan);
        return false;
    }
    memcpy(plan->values, values, plan->count * sizeof(*values));
    plan->active = true;
    return true;
}

bool layout_generates_items(const ComputedStyle *style)
{
    if (style->display == DISPLAY_GRID || style->display == DISPLAY_INLINE_GRID)
        return true;
    if (style->display != DISPLAY_FLEX && style->display != DISPLAY_INLINE_FLEX)
        return false;
    /* A clamped vertical box flows as a block (layout_block_impl). */
    return style->flex_direction == FLEX_ROW
        || style->flex_direction == FLEX_ROW_REVERSE
        || computed_style_line_clamp(style) == 0;
}

/* Generated children are virtual flex or grid items: their geometry is
   transient in the container's plan, never a fabricated DOM node or
   retained handle. */
static bool flex_source_next(FlexItemIterator *iterator, FlatItem *item)
{
    FlatItemIterator *source = &iterator->source;
    if (iterator->plan != NULL && iterator->plan->no_generated_items)
        return flat_iterator_next(source, item);
    const ComputedStyle *parent = &source->container_style;
    if (!layout_generates_items(parent)) return flat_iterator_next(source, item);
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
        if (iterator->order_index >= iterator->plan->ordered_count)
            return false;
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
    if (item->generated_pseudo == PSEUDO_NONE)
        return layout_box_for_node(layout, item->node);
    /* A plan built after layout never placed it. */
    return item->generated_box != NULL && item->generated_box->node != NULL
        ? item->generated_box : NULL;
}

const LayoutNodeBox *flex_item_flow_box(const LayoutContext *context,
                                       const FlatItem *item,
                                       LayoutNodeBox *plain)
{
    const LayoutDocument *layout = context->layout;
    const LayoutNodeBox *box = flex_item_box(layout, item);
    const ComputedStyle *style = &item->style;
    if (box == NULL || item->generated_pseudo != PSEUDO_NONE
        || (layout->untransformed_count == 0 && !style->relative_position))
        return box;
    layout_box_untransformed(layout, box, plain);
    if (style->relative_position && !item->anonymous_text) {
        /* A percentage has no one base here, and is rare. */
        if ((style->has_left || style->has_right)
            && (style->inset_percent_mask & (STYLE_INSET_LEFT_PERCENT
                                             | STYLE_INSET_RIGHT_PERCENT)) == 0)
            plain->x -= style->has_left
                ? resolve_declared_length(context->sheet, style->left, false, 0)
                : -resolve_declared_length(context->sheet, style->right,
                                           false, 0);
        if ((style->has_top || style->has_bottom)
            && (style->inset_percent_mask & (STYLE_INSET_TOP_PERCENT
                                             | STYLE_INSET_BOTTOM_PERCENT)) == 0)
            plain->y -= style->has_top
                ? resolve_declared_length(context->sheet, style->top, false, 0)
                : -resolve_declared_length(context->sheet, style->bottom,
                                           false, 0);
    }
    return plain;
}

__attribute__((noinline))
void layout_keep_anchored(LayoutContext *context, const lxb_dom_node_t *root,
                          bool contents, int dx, int dy)
{
    if (dx == 0 && dy == 0) return;
    for (size_t i = 0; i < context->inset_anchored_count; i++) {
        const LayoutInsetAnchored *note = &context->inset_anchored[i];
        int back_x = note->fixed_x ? -dx : 0, back_y = note->fixed_y ? -dy : 0;
        if (back_x == 0 && back_y == 0) continue;
        for (lxb_dom_node_t *at = document_flat_parent(note->node);
             at != NULL; at = document_flat_parent(at)) {
            if (at == root && (contents || at != note->containing_node)) {
                translate_node_subtree(context->layout, note->node,
                                       back_x, back_y);
                break;
            }
            if (at == note->containing_node) break;
        }
    }
}

void translate_flex_item(LayoutContext *context, const FlatItem *item,
                                 int dx, int dy)
{
    LayoutDocument *layout = context->layout;
    if (item->generated_pseudo == PSEUDO_NONE) {
        translate_node_subtree(layout, item->node, dx, dy);
        if (context->inset_anchored_count != 0)
            layout_keep_anchored(context, item->node, false, dx, dy);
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
    for (lxb_dom_node_t *at = document_flat_parent(node);
         at != NULL && at != container; at = document_flat_parent(at)) {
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
    for (lxb_dom_node_t *at = document_flat_parent((lxb_dom_node_t *) node);
         at != NULL && steps < LAYOUT_TREE_CALL_DEPTH_LIMIT;
         at = document_flat_parent(at), steps++) {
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

bool layout_item_text(LayoutContext *context, LineState *line,
                      lxb_dom_node_t *node, const ComputedStyle *style,
                      const char *text, size_t length, const char *link_url,
                      size_t link_length, lxb_dom_node_t *link_node)
{
    if (text != NULL && length != 0
        && (context->document_bidi_text_present
            || context->document_bidi_markup_present
            || (context->sheet != NULL
                && context->sheet->has_bidi_declarations)))
        line->bidi_flow = layout_bidi_flow_create(
            context, node, style, text, length,
            &line->bidi_pipeline_expected);
    bool flowed = text == NULL || length == 0
        || flow_text(context, line, text, length, style,
                     link_url, link_length, link_node);
    if (flowed) layout_flush_line(line);
    layout_bidi_flow_destroy(line->bidi_flow);
    line->bidi_flow = NULL;
    return flowed;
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
        .right = x + (width < 1 ? 1 : width),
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
    if (!layout_item_text(context, &line,
            item->node->parent != NULL ? item->node->parent : container,
            &item->style, text, length, link_url, link_length, link_node))
        return false;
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
                      false, true, layout_pointer_transparent(&item->style),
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
        basis = layout_ratio_only_item_width(context, item->node,
            &item->parent_style, child_style, content_width);
        if (basis == 0)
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
        basis = layout_add_coordinate(basis, layout_own_margin_extra(
            context, item->node, &item->parent_style, child_style));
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

int layout_content_offset(JustifyContent alignment, int space, int tracks,
                          int *gap)
{
    if (space == 0 || tracks <= 0) return 0;
    switch (style_align_content_for_space(alignment, space)) {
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
    int carried = 0;
    for (size_t i = 0; i < count; i++) {
        FlexMainItem *item = &items[i];
        if (item->fraction != 0) {
            int basis = item->basis;
            carried = layout_carry_fraction(&basis, carried + item->fraction);
            if (item->minimum == item->basis) item->minimum = basis;
            if (item->maximum == item->basis) item->maximum = basis;
            item->basis = basis;
            item->fraction = 0;
        }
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
    int fraction = layout_margin_fraction(context->sheet, s, width);
    resolve_margin(context->sheet, s, width);
    fraction += s->has_flex_basis
        ? layout_width_fraction(context->sheet, s, s->flex_basis,
                                s->flex_basis_percent, width, basis)
        : layout_width_fraction(context->sheet, s, s->width,
                                s->has_width && s->width_percent
                                    && !s->width_max_content, width, basis);
    int edge = s->padding.left + s->padding.right + s->border.left + s->border.right;
    int margin = s->margin.left + s->margin.right;
    int ratio_width = s->aspect_width, ratio_height = s->aspect_height;
    int transferred = 0;
    if (stretch_height && (ratio_width <= 0 || ratio_height <= 0)
        && layout_replaced_element_tag(item->node)) {
        LayoutReplacedInfo replaced;
        layout_replaced_info(context, item->node, s, &replaced);
        if (replaced.available) {
            ratio_width = replaced.natural_width;
            ratio_height = replaced.natural_height;
        }
    }
    if (stretch_height && !s->has_height && !s->has_width
        && ratio_width > 0 && ratio_height > 0
        && !s->margin_top_auto && !s->margin_bottom_auto) {
        int cross = height - s->margin.top - s->margin.bottom;
        if (!s->box_sizing_border_box)
            cross -= s->padding.top + s->padding.bottom + s->border.top + s->border.bottom;
        cross = flex_stretch_within_maximum(context, s, cross, height);
        if (cross > 0) transferred = layout_add_coordinate(
            tilefinch_mul_div_int(cross, ratio_width, ratio_height),
            margin + (s->box_sizing_border_box ? 0 : edge));
        if (cross > 0 && !s->has_flex_basis) basis = transferred;
    }
    int maximum = 0;
    bool has_max = style_maximum_width(context->sheet, s, width, &maximum);
    int minimum = flex_child_row_minimum(context, item, width, false);
    int noncontent = margin + edge;
    maximum = has_max
        ? layout_add_coordinate(maximum, margin + (s->box_sizing_border_box ? 0 : edge))
        : LAYOUT_COORDINATE_LIMIT;
    /* Nor is a picture's automatic minimum more than its height gives it. */
    if (s->min_width_auto && transferred > 0 && minimum > transferred
        && layout_replaced_element_tag(item->node)) minimum = transferred;
    /* A definite maximum caps the content-based minimum (Flexbox 4.5). */
    if (s->min_width_auto && minimum > maximum) minimum = maximum;
    if (minimum < noncontent) minimum = noncontent;
    *main = (FlexMainItem){
        .basis = basis,
        .inner = basis > noncontent
            ? layout_subtract_coordinate(basis, noncontent) : 0,
        .minimum = minimum, .maximum = maximum,
        .grow = s->flex_grow, .shrink = s->flex_shrink,
        .fraction = (int16_t) fraction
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
        /* Browsers clip an inline SVG by default (`svg:not(:root)
           {overflow:hidden}`), so it has no automatic minimum either. */
        if (document_node_is_tag(item->node, LXB_TAG_SVG)) return 0;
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
           Measure through that width so fixed-size replaced content can
           overflow the content box instead of being silently squeezed below
           its authored size. */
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
            || document_node_is_tag(item->node, LXB_TAG_VIDEO)
            || document_node_is_tag(item->node, LXB_TAG_IFRAME);
        /* An unloaded image can have no independently known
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
    int carried = 0;
    lxb_dom_node_t *first = iterator->source.cursor;
    size_t order = iterator->order_index;
    unsigned phase = iterator->generated_phase;
    while (flex_iterator_next(iterator, item)) {
        if (item->style.out_of_flow || item->style.fixed_position) {
            continue;
        }
        int basis, fraction = 0;
        if (sizes && metrics.count < capacity) {
            FlexMainItem *main = &sizes[metrics.count];
            bool previous = context->intrinsic_pair_mode;
            context->intrinsic_pair_mode = true;
            flex_measure_row_main(context, item, main, content_width, content_height, false);
            context->intrinsic_pair_mode = previous;
            basis = flex_limit_main(main, main->basis);
            if (basis == main->basis) fraction = main->fraction;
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
            && (int64_t) layout_add_coordinate(occupied, basis) * 64
                   + carried + fraction > (int64_t) content_width * 64) break;
        if (sizes && metrics.count == capacity) {
            /* The line itself exceeded the workspace. Restart it once
               using the same streaming bases as the placement pass. */
            sizes = NULL;
            metrics = (FlexLineMetrics) {0};
            carried = 0;
            iterator->source.cursor = first;
            iterator->order_index = order;
            iterator->generated_phase = phase;
            continue;
        }
        metrics.count++;
        carried += fraction;
        metrics.basis = layout_add_coordinate(metrics.basis, basis);
        metrics.grow = flex_add_grow(metrics.grow, item->style.flex_grow);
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

static bool flex_item_cross_metrics(const LayoutContext *context,
                                    const FlatItem *item,
                                    int *origin, int *height)
{
    LayoutNodeBox plain;
    const LayoutNodeBox *box = flex_item_flow_box(context, item, &plain);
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
        LayoutNodeBox plain;
        const LayoutNodeBox *box = flex_item_flow_box(context, &item,
                                                      &plain);
        if (box == NULL) continue;
        resolve_margin(context->sheet, &item.style, content_width);
        int target_x = content_x + content_width
                       - (box->x - content_x) - box->width
                       + item.style.margin.left - item.style.margin.right;
        int dx = target_x - box->x;
        if (dx != 0) {
            trace_flex_translation(context, "row-reverse", container,
                                   item.node, style->align_items,
                                   content_x, content_width, box->x,
                                   box->width, target_x, dx);
            translate_flex_item(context, &item, dx, 0);
        }
    }
}

static void reflect_flex_items_y(LayoutContext *context,
                                 lxb_dom_node_t *container,
                                 const ComputedStyle *style,
                                 const FlexOrderPlan *order_plan,
                                 int content_width, int content_top,
                                 int content_height)
{
    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, container, style, order_plan);
    while (flex_next_in_flow(&iterator, &item, content_width)) {
        LayoutNodeBox plain;
        const LayoutNodeBox *box = flex_item_flow_box(context, &item,
                                                      &plain);
        if (box == NULL) continue;
        int target_y = content_top + content_height
                       - (box->y - content_top) - box->height
                       + item.style.margin.top - item.style.margin.bottom;
        int dy = target_y - box->y;
        if (dy != 0) {
            translate_flex_item(context, &item, 0, dy);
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
                              int content_width, int content_top,
                              int content_height)
{
    if (!style->flex_wrap_reverse || content_height <= 0) return;
    reflect_flex_items_y(context, container, style, order_plan,
                         content_width, content_top, content_height);
}

void reverse_flex_column_items(LayoutContext *context,
                               lxb_dom_node_t *container,
                               const ComputedStyle *style,
                               const FlexOrderPlan *order_plan,
                               int content_width, int content_top,
                               int content_height)
{
    if (style->flex_direction != FLEX_COLUMN_REVERSE
        || content_height <= 0) return;
    reflect_flex_items_y(context, container, style, order_plan,
                         content_width, content_top, content_height);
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
    int *tracks = budget_alloc_array(context->layout->budget,
                                     item_count, 5u * sizeof(*tracks));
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
    while (flex_next_in_flow(&scan, &item, content_width)) {
        LayoutNodeBox plain;
        const LayoutNodeBox *box = flex_item_flow_box(context, &item,
                                                      &plain);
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
    const JustifyContent column_justify = style_align_content_in_axis(
        style->justify_content,
        flex_column_justify_reversed(style,
            style->flex_direction == FLEX_COLUMN_REVERSE));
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
    align = style_align_content_for_space(align, free_width);
    int initial_offset = layout_content_offset(align, free_width, (int) column_count,
                                              &between_extra);
    if (align == JUSTIFY_STRETCH && free_width > 0) {
        stretch_each = free_width / (int) column_count;
        stretch_remainder = free_width % (int) column_count;
    }

    bool from_right = flex_column_from_right(style);
    if (!from_right) {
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
    while (flex_next_in_flow(&place, &item, content_width)) {
        LayoutNodeBox plain;
        const LayoutNodeBox *box = flex_item_flow_box(context, &item,
                                                      &plain);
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
        JustifyContent justify = style_align_content_for_space(
            column_justify, free_height);
        int main_offset = 0;
        if (auto_margins[column] != 0 && free_height > 0) {
            bool auto_before = style->flex_direction == FLEX_COLUMN_REVERSE
                ? item.style.margin_bottom_auto
                : item.style.margin_top_auto;
            if (auto_before) auto_margin_seen++;
            main_offset = tilefinch_mul_div_int(
                free_height, auto_margin_seen, auto_margins[column]);
        } else if (justify == JUSTIFY_CENTER) {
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
        int target_x = from_right
            ? origins[column] + track_width - item.style.margin.right
              - box->width
            : origins[column] + item.style.margin.left;
        translate_flex_item(context, &item,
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
                                int width, int declared,
                                int *stretch_free,
                                size_t *stretch_lines)
{
    *stretch_free = 0;
    *stretch_lines = 0;
    if (!style->flex_wrap || declared <= 0) return declared;
    JustifyContent align = style_align_content_in_axis(style->align_content,
                                                      flex_row_align_reversed(style));
    FlexItemIterator scan;
    FlatItem item;
    flex_iterator_init(&scan, context, container, style, order_plan);
    size_t line_count = 0;
    int line_origin = 0;
    int natural_top = 0;
    int natural_bottom = 0;
    size_t index = 0;
    while (flex_next_in_flow(&scan, &item, width)) {
        size_t current = index++;
        int origin = 0, height = 0;
        if (!flex_item_cross_metrics(context, &item,
                                     &origin, &height)) continue;
        if (line_count == 0 || flex_new_line(order_plan, current, origin, line_origin)) {
            line_origin = origin;
            if (line_count == 0) natural_top = origin;
            line_count++;
        }
        if (origin + height > natural_bottom) natural_bottom = origin + height;
    }
    int free_cross = declared - (natural_bottom - natural_top);
    align = style_align_content_for_space(align, free_cross);
    if (line_count == 0
        || align == JUSTIFY_START) return declared;
    if (free_cross > 0 && align == JUSTIFY_STRETCH) {
        *stretch_free = free_cross;
        *stretch_lines = line_count;
    }
    FlexItemIterator place;
    flex_iterator_init(&place, context, container, style, order_plan);
    size_t line_index = 0;
    bool have_line = false;
    line_origin = 0;
    index = 0;
    while (flex_next_in_flow(&place, &item, width)) {
        size_t current = index++;
        int origin = 0, height = 0;
        if (!flex_item_cross_metrics(context, &item,
                                     &origin, &height)) continue;
        if (!have_line) {
            line_origin = origin;
            have_line = true;
        } else if (flex_new_line(order_plan, current, origin, line_origin)) {
            line_origin = origin;
            line_index++;
        }
        int offset = 0;
        if (align == JUSTIFY_CENTER) {
            offset = free_cross / 2;
        } else if (align == JUSTIFY_END) {
            offset = free_cross;
        } else if (align == JUSTIFY_SPACE_BETWEEN) {
            if (line_count > 1) {
                offset = tilefinch_mul_div_int(
                    free_cross, line_index, line_count - 1);
            }
        } else if (align == JUSTIFY_SPACE_AROUND) {
            offset = tilefinch_mul_div_int(
                free_cross, 2 * line_index + 1, 2 * line_count);
        } else if (align == JUSTIFY_SPACE_EVENLY) {
            offset = tilefinch_mul_div_int(
                free_cross, line_index + 1, line_count + 1);
        } else if (align == JUSTIFY_STRETCH) {
            offset = tilefinch_mul_div_int(
                free_cross, line_index, line_count);
        }
        if (offset != 0) {
            translate_flex_item(context, &item, 0, offset);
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
                                 int width, int declared, bool definite,
                                 int stretch_free, size_t stretch_lines)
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
            if (!flex_next_in_flow(&scan, &item, width)) break;
            size_t current = index++;
            int origin = 0, height = 0;
            if (!flex_item_cross_metrics(context, &item,
                                         &origin, &height)) continue;
            if (line_items == 0) line_origin = origin;
            else if (style->flex_wrap && flex_new_line(order_plan, current, origin, line_origin)) {
                index--;
                next_line = before;
                boundary = true;
                break;
            }
            /* The rows a cell spans share its height later. */
            if (style->display == DISPLAY_TABLE_ROW && !item.anonymous_text
                && table_cell_leaves_row(context, item.node)) {
                line_items++;
                continue;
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
            /* The one line of a flex container with a definite height is
               that height, even when an item is taller. */
            if (declared > line_height
                || (definite && declared >= 0
                    && (style->display == DISPLAY_FLEX
                        || style->display == DISPLAY_INLINE_FLEX)))
                line_height = declared;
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
        while (placed < line_items
               && flex_next_in_flow(&place, &item, width)) {
            if (shift) translate_flex_item(context, &item, 0, shift);
            int origin = 0, height = 0;
            if (!flex_item_cross_metrics(context, &item,
                                         &origin, &height)) continue;
            int free_cross = line_height - height;
            bool table_cell = (style->display == DISPLAY_TABLE_ROW
                               || style->display == DISPLAY_TABLE)
                              && !item.anonymous_text
                              && item.style.display == DISPLAY_TABLE_CELL;
            if (table_cell) {
                if (table_cell_leaves_row(context, item.node)) {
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
                    layout_translate_box_contents(context->layout,
                                                  item.node,
                                                  content_offset);
                }
                placed++;
                continue;
            }
            AlignItems alignment = flex_item_alignment(style, &item.style);
            /* reverse_flex_cross_items() reflects physical Y afterwards when
               flex_wrap_reverse is set; swap physical top/bottom auto margins
               here so margin-top:auto still lands at the physical bottom. */
            bool top_auto = style->flex_wrap_reverse
                ? item.style.margin_bottom_auto : item.style.margin_top_auto;
            bool bottom_auto = style->flex_wrap_reverse
                ? item.style.margin_top_auto : item.style.margin_bottom_auto;
            if (top_auto || bottom_auto) {
                int offset = top_auto
                    ? (bottom_auto ? free_cross / 2 : free_cross)
                    : 0;
                if (offset > 0) {
                    translate_flex_item(context, &item,
                                           0, offset);
                }
                placed++;
                continue;
            }
            if (alignment == ALIGN_STRETCH && !item.style.has_height) {
                int target_height = line_height - item.style.margin.top
                                    - item.style.margin.bottom;
                int edges = item.style.box_sizing_border_box ? 0
                    : item.style.padding.top + item.style.padding.bottom
                        + item.style.border.top + item.style.border.bottom;
                target_height = edges + flex_stretch_within_maximum(
                    context, &item.style, target_height - edges,
                    definite ? declared : -1);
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
                        translate_flex_item(context, &item,
                                               0, offset);
                    }
                }
                placed++;
                continue;
            }
            int offset = alignment == ALIGN_CENTER
                         ? free_cross / 2 : free_cross;
            if ((alignment == ALIGN_CENTER || alignment == ALIGN_END)
                && offset != 0) {
                translate_flex_item(context, &item, 0, offset);
            }
            placed++;
        }
        line_index++;
        if (!boundary) break;
    }
}
