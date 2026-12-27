/* Which retained box a point lands on: where viewport-fixed boxes are on
   screen, and which of two boxes paints over the other. */
#include "tilefinch/layout.h"

#include <limits.h>
#include <stdint.h>

#include "tilefinch/document.h"

/* A box that paints nothing has an empty command span, which lies on the
   edge of any fixed range that starts or ends at its index (a fixed
   sibling's) as much as inside its own fixed ancestor's. Its nearest
   ancestor box with commands places it among the ranges instead. On the
   way, a viewport-fixed box that paints nothing (and so owns no range) is
   found by node: NULL with *empty_fixed set. Only pages with fixed boxes
   walk, and only for boxes that paint nothing. */
static const LayoutNodeBox *fixed_span_box(const LayoutDocument *layout,
                                           lxb_dom_node_t *node,
                                           const LayoutNodeBox *box,
                                           bool *empty_fixed)
{
    *empty_fixed = false;
    if (box->command_start < box->command_end) return box;
    for (unsigned depth = 0; node != NULL && depth < DOCUMENT_ANCESTOR_LIMIT;
         depth++, node = document_flat_parent(node)) {
        for (size_t i = 0; i < layout->empty_fixed_count; i++) {
            if (layout->empty_fixed_nodes[i] != node) continue;
            *empty_fixed = true;
            return NULL;
        }
        const LayoutNodeBox *at = depth == 0 ? box
            : layout_box_for_node(layout, node);
        if (at != NULL && at->command_start < at->command_end) return at;
    }
    return box;
}

bool layout_fixed_box_offset(const LayoutDocument *layout,
                             lxb_dom_node_t *node,
                             const LayoutNodeBox *box, int viewport_height,
                             int scroll_y, bool *matched, int *dy)
{
    if (matched != NULL) *matched = false;
    if (layout == NULL || box == NULL || dy == NULL
        || viewport_height <= 0
        || (layout->fixed_count == 0 && layout->empty_fixed_count == 0))
        return false;
    bool empty_fixed = false;
    box = fixed_span_box(layout, node, box, &empty_fixed);
    if (empty_fixed) {
        /* Layout placed it at its viewport position. */
        if (matched != NULL) *matched = true;
        *dy = 0;
        return true;
    }
    if (box->command_start < box->command_end
        && layout->command_flags != NULL
        && box->command_start < layout->count
        && (layout->command_flags[box->command_start]
            & LAYOUT_COMMAND_FIXED) == 0)
        return false;
    const FixedRange *owner = NULL;
    size_t owner_index = SIZE_MAX;
    size_t owner_span = SIZE_MAX;
    for (size_t at = 0; at < layout->fixed_count; at++) {
        const FixedRange *range = &layout->fixed_ranges[at];
        if (box->command_start < range->command_start
            || box->command_end > range->command_end) continue;
        size_t span = range->command_end >= range->command_start
            ? range->command_end - range->command_start : SIZE_MAX;
        if (owner == NULL || span < owner_span
            || (span == owner_span && at < owner_index)) {
            owner = range;
            owner_index = at;
            owner_span = span;
        }
    }
    if (owner == NULL) return false;
    if (matched != NULL) *matched = true;
    if (owner->scroll_end != INT_MAX
        && scroll_y >= owner->scroll_end) return false;
    int target_y = owner->from_bottom
                   ? viewport_height - owner->inset - owner->height
                   : owner->inset;
    *dy = target_y - owner->origin_y;
    return true;
}

/* The nearest box around `node`, itself included, that paints as a unit of
   its own (LayoutNodeBox.pointer_order). */
static const LayoutNodeBox *paint_unit(const LayoutDocument *layout,
                                       const lxb_dom_node_t *node)
{
    for (unsigned depth = 0; node != NULL && depth < DOCUMENT_ANCESTOR_LIMIT;
         depth++, node = document_flat_parent((lxb_dom_node_t *) node)) {
        const LayoutNodeBox *box = layout_box_for_node(layout, node);
        if (box != NULL && layout_box_pointer_order(box) != 0) return box;
    }
    return NULL;
}

unsigned layout_paint_order_of(const LayoutDocument *layout,
                               const lxb_dom_node_t *node)
{
    const LayoutNodeBox *box = paint_unit(layout, node);
    return box == NULL ? 0 : layout_box_pointer_order(box);
}

/* How `unit` paints against the flow of `outer`, a unit around it (NULL:
   the page): by the outermost unit between them. 0 when `outer` is not
   around it. */
static int paint_unit_within(const LayoutDocument *layout,
                             const LayoutNodeBox *unit,
                             const LayoutNodeBox *outer)
{
    for (unsigned depth = 0; unit != NULL && depth < DOCUMENT_ANCESTOR_LIMIT; depth++) {
        const LayoutNodeBox *next =
            paint_unit(layout, document_flat_parent(unit->node));
        if (next == outer) return unit->pointer_beneath ? -1 : 1;
        unit = next;
    }
    return 0;
}

int layout_paint_compare(const LayoutDocument *layout,
                         const lxb_dom_node_t *left,
                         const lxb_dom_node_t *right)
{
    const LayoutNodeBox *a = paint_unit(layout, left);
    const LayoutNodeBox *b = paint_unit(layout, right);
    if (a == b) return 0;
    int within = a == NULL ? 0 : paint_unit_within(layout, a, b);
    if (within != 0) return within;
    within = b == NULL ? 0 : paint_unit_within(layout, b, a);
    if (within != 0) return -within;
    if (a == NULL || b == NULL) return 0;
    unsigned first = layout_box_pointer_order(a);
    unsigned second = layout_box_pointer_order(b);
    return first < second ? -1 : first > second;
}
