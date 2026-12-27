/* Block margin collapsing: the mutually recursive top/bottom margin walk,
   its per-node cache, and the list-item probes that share the flat-item
   traversal. Split out of layout_block.c. */

#include "layout_block_internal.h"

#include <ctype.h>
#include <string.h>

bool layout_block_list_item_starts_with_block(LayoutContext *context,
                                              lxb_dom_node_t *node,
                                              const ComputedStyle *style)
{
    enum { INLINE_DEPTH = 4 };
    FlatItemIterator iterator;
    FlatItem item;
    /* A link around a whole card starts with the card's first block. */
    for (unsigned depth = 0; depth < INLINE_DEPTH; depth++) {
        flat_iterator_init(&iterator, context, node, style);
        iterator.include_whitespace = false;
        do {
            if (!flat_iterator_next(&iterator, &item)) return false;
        } while (item.style.out_of_flow || item.style.fixed_position
                 || item.style.display == DISPLAY_NONE);
        if (item.anonymous_text) return false;
        if (item.style.display != DISPLAY_INLINE)
            return is_block_display(item.style.display);
        node = item.node;
        style = &item.style;
    }
    return false;
}

#define MARGIN_CACHE_TOP UINT8_C(1)
#define MARGIN_CACHE_BOTTOM UINT8_C(2)

static uint32_t margin_style_signature(const ComputedStyle *style,
                                       size_t depth)
{
    if (style == NULL) return 0;
    uint32_t hash = UINT32_C(2166136261);
#define MIX_MARGIN_FIELD(field) do {                                          \
        hash ^= (uint32_t) (style->field);                                    \
        hash *= UINT32_C(16777619);                                           \
    } while (0)
    MIX_MARGIN_FIELD(display);
    MIX_MARGIN_FIELD(margin.top);
    MIX_MARGIN_FIELD(margin.bottom);
    MIX_MARGIN_FIELD(margin_top_percent);
    MIX_MARGIN_FIELD(margin_bottom_percent);
    MIX_MARGIN_FIELD(padding.top);
    MIX_MARGIN_FIELD(padding.bottom);
    MIX_MARGIN_FIELD(border.top);
    MIX_MARGIN_FIELD(border.bottom);
    MIX_MARGIN_FIELD(min_height);
    MIX_MARGIN_FIELD(has_height);
    MIX_MARGIN_FIELD(min_height_percent);
    MIX_MARGIN_FIELD(overflow_x_scroll);
    MIX_MARGIN_FIELD(overflow_y_scroll);
    MIX_MARGIN_FIELD(overflow_x_clip_only);
    MIX_MARGIN_FIELD(overflow_y_clip_only);
    MIX_MARGIN_FIELD(out_of_flow);
    MIX_MARGIN_FIELD(fixed_position);
    MIX_MARGIN_FIELD(float_mode);
    MIX_MARGIN_FIELD(clear_mode);
#undef MIX_MARGIN_FIELD
    hash ^= (uint32_t) depth;
    hash *= UINT32_C(16777619);
    return hash;
}

static bool margin_cache_get(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *style, size_t depth,
                             uint8_t kind, int *value)
{
    if (context == NULL || node == NULL || style == NULL || value == NULL) {
        return false;
    }
    uint32_t signature = margin_style_signature(style, depth);
    size_t home = layout_pointer_hash(node)
                  & (LAYOUT_MARGIN_CACHE_CAPACITY - 1u);
    for (size_t probe = 0; probe < LAYOUT_MARGIN_CACHE_PROBE_LIMIT; probe++) {
        LayoutMarginCacheEntry *entry = &context->margin_cache[
            (home + probe) & (LAYOUT_MARGIN_CACHE_CAPACITY - 1u)];
        if (entry->node == NULL) break;
        if (entry->node == node && entry->style_signature == signature) {
            if ((entry->valid_mask & kind) == 0) break;
            entry->stamp = ++context->margin_cache_clock;
            const int *edge = kind == MARGIN_CACHE_TOP ? entry->top
                                                       : entry->bottom;
            context->margin_edge[0] = edge[0];
            context->margin_edge[1] = edge[1];
            *value = edge[0] + edge[1];
            if (kind == MARGIN_CACHE_TOP)
                context->margin_collapses_through = entry->through;
            context->margin_cache_hits++;
            return true;
        }
    }
    context->margin_cache_misses++;
    return false;
}

static void margin_cache_put(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *style, size_t depth,
                             uint8_t kind, const CollapsedMargin *margins)
{
    if (context == NULL || node == NULL || style == NULL) return;
    context->margin_edge[0] = margins->largest_positive;
    context->margin_edge[1] = margins->smallest_negative;
    uint32_t signature = margin_style_signature(style, depth);
    size_t home = layout_pointer_hash(node)
                  & (LAYOUT_MARGIN_CACHE_CAPACITY - 1u);
    size_t replacement = home;
    uint64_t oldest = UINT64_MAX;
    for (size_t probe = 0; probe < LAYOUT_MARGIN_CACHE_PROBE_LIMIT; probe++) {
        size_t slot = (home + probe)
                      & (LAYOUT_MARGIN_CACHE_CAPACITY - 1u);
        LayoutMarginCacheEntry *entry = &context->margin_cache[slot];
        if (entry->node == NULL
            || (entry->node == node
                && entry->style_signature == signature)) {
            replacement = slot;
            break;
        }
        if (entry->stamp < oldest) {
            oldest = entry->stamp;
            replacement = slot;
        }
    }
    LayoutMarginCacheEntry *entry = &context->margin_cache[replacement];
    if (entry->node != node || entry->style_signature != signature) {
        *entry = (LayoutMarginCacheEntry) {
            .node = node,
            .style_signature = signature
        };
    }
    if (kind == MARGIN_CACHE_TOP) {
        memcpy(entry->top, context->margin_edge, sizeof(entry->top));
        entry->through = context->margin_collapses_through;
    } else {
        memcpy(entry->bottom, context->margin_edge, sizeof(entry->bottom));
    }
    entry->valid_mask |= kind;
    entry->stamp = ++context->margin_cache_clock;
}

/* 1 found a block margin, 0 found only empty inline wrappers, -1 encountered
   inline content which terminates the anonymous block's collapsible edge. */
static int collapsed_inline_first_block_top(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, size_t depth, int *margin);

/* Whether generated content of a box that is otherwise empty keeps its two
   margins apart. `floated`: it holds floats, which such content clears. */
__attribute__((noinline))
static bool generated_content_parts_margins(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    bool floated, ComputedStyle *pseudo)
{
    for (int i = 0; i < 2; i++) {
        *pseudo = layout_style_for_pseudo(
            context, node, i == 0 ? PSEUDO_BEFORE : PSEUDO_AFTER, style);
        if (!pseudo->generated_content || pseudo->hidden
            || pseudo->display == DISPLAY_NONE || pseudo->out_of_flow
            || pseudo->fixed_position || pseudo->float_mode != FLOAT_NONE)
            continue;
        if ((pseudo->display != DISPLAY_BLOCK
             && pseudo->display != DISPLAY_INLINE)
            || pseudo->generated_text_length != 0 || pseudo->has_height
            || pseudo->min_height != 0
            || pseudo->padding.top != 0 || pseudo->padding.bottom != 0
            || pseudo->border.top != 0 || pseudo->border.bottom != 0
            || (floated && pseudo->clear_mode != CLEAR_NONE)) return true;
    }
    return false;
}

/* An inline element without content or edges makes no line. */
static bool empty_inline_wrapper(LayoutContext *context, lxb_dom_node_t *node,
                                 const ComputedStyle *style, size_t depth)
{
    LayoutBlockScratch *scratch = layout_block_scratch_for_depth(context,
                                                                 depth);
    int margin = 0;
    return scratch != NULL && style->display == DISPLAY_INLINE
        && lxb_dom_node_first_child(node) == document_flat_first_child(node)
        && (node->first_child == NULL
            || (node->first_child == node->last_child
                && node->first_child->type == LXB_DOM_NODE_TYPE_TEXT))
        && style->padding.left == 0 && style->padding.right == 0
        && style->border.left == 0 && style->border.right == 0
        && style->margin.left == 0 && style->margin.right == 0
        && collapsed_inline_first_block_top(context, node, style, depth,
                                            &margin) == 0
        && !generated_content_parts_margins(
               context, node, style, false,
               &scratch->traversal.collapse.through_child);
}

static bool block_collapses_through(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, size_t depth)
{
    if (context != NULL) context->margin_collapse_visits++;
    if (context == NULL || node == NULL || style == NULL
        || depth >= LAYOUT_TREE_CALL_DEPTH_LIMIT
        || !block_parent_collapses_top(style)
        || !block_parent_collapses_bottom(style, style->has_height)) {
        return false;
    }
    LayoutBlockScratch *scratch = layout_block_scratch_for_depth(
        context, depth);
    /* Without scratch the conservative answer matches the depth-limit
       branch above: assume the block does not collapse through. */
    if (scratch == NULL) return false;
    ComputedStyle *resolved = &scratch->traversal.collapse.through_resolved;
    ComputedStyle *child_style = &scratch->traversal.collapse.through_child;
    *resolved = *style;
    resolve_padding(context->sheet, resolved, 0);
    int minimum_height = 0;
    if (!resolve_computed_length(
            context->sheet, resolved->min_height,
            resolved->min_height_percent, 0, &minimum_height)) {
        minimum_height = 0;
    }
    if (resolved->border.top != 0 || resolved->border.bottom != 0
        || resolved->padding.top != 0 || resolved->padding.bottom != 0
        || minimum_height != 0) {
        return false;
    }
    bool floated = false;
    for (lxb_dom_node_t *child = document_flat_first_child(node);
         child != NULL; child = document_flat_next_sibling(child)) {
        if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = layout_text_data(child, &length);
            for (size_t i = 0; text != NULL && i < length; i++) {
                if (!isspace((unsigned char) text[i])) return false;
            }
            continue;
        }
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        *child_style = layout_style_for_node(context, child, resolved);
        if (child_style->display == DISPLAY_NONE || child_style->hidden
            || child_style->out_of_flow || child_style->fixed_position
            || child_style->float_mode != FLOAT_NONE) {
            floated = floated || (child_style->float_mode != FLOAT_NONE
                                  && !child_style->out_of_flow
                                  && !child_style->fixed_position
                                  && !child_style->hidden);
            continue;
        }
        if (empty_inline_wrapper(context, child, child_style, depth + 1))
            continue;
        if (!block_item_has_collapsible_margins(child_style)
            || !block_collapses_through(
                context, child, child_style, depth + 1)) {
            return false;
        }
    }
    return !generated_content_parts_margins(context, node, style, floated,
                                            child_style);
}

static int collapse_margin(const LayoutContext *context,
                           const ComputedStyle *style, bool top)
{
    int margin = top ? style->margin.top : style->margin.bottom;
    if (!(top ? style->margin_top_percent : style->margin_bottom_percent))
        return margin;
    int used = 0;
    return context != NULL
        && resolve_computed_length(context->sheet, margin, true,
                                   context->margin_collapse_basis, &used)
        ? used : 0;
}

int layout_block_collapsed_block_top_margin(LayoutContext *context,
                                            lxb_dom_node_t *node,
                                            const ComputedStyle *style,
                                            size_t depth)
{
    LAYOUT_FLOW_SCOPE(context, LAYOUT_FLOW_MARGIN);
    if (context != NULL) context->margin_collapse_visits++;
    if (style == NULL) return 0;
    int cached = 0;
    if (margin_cache_get(
            context, node, style, depth, MARGIN_CACHE_TOP, &cached)) {
        return cached;
    }
    CollapsedMargin collapsed;
    collapsed_margin_reset(&collapsed, collapse_margin(context, style, true));
    if (context != NULL) context->margin_collapses_through = false;
    if (depth >= LAYOUT_TREE_CALL_DEPTH_LIMIT
        || !block_parent_collapses_top(style)) {
        int value = collapsed_margin_value(&collapsed);
        margin_cache_put(
            context, node, style, depth, MARGIN_CACHE_TOP, &collapsed);
        return value;
    }
    LayoutBlockScratch *scratch = layout_block_scratch_for_depth(
        context, depth);
    if (scratch == NULL) {
        /* Same answer the depth-limit branch gives: report the declared
           margin rather than a collapsed one. */
        int value = collapsed_margin_value(&collapsed);
        margin_cache_put(
            context, node, style, depth, MARGIN_CACHE_TOP, &collapsed);
        return value;
    }
    ComputedStyle *before = &scratch->traversal.collapse.pseudo;
    *before = layout_style_for_pseudo(
        context, node, PSEUDO_BEFORE, style);
    if (generated_pseudo_is_flow_block(before)) {
        (void) collapsed_margin_add(&collapsed, collapse_margin(context, before, true));
        int value = collapsed_margin_value(&collapsed);
        margin_cache_put(
            context, node, style, depth, MARGIN_CACHE_TOP, &collapsed);
        return value;
    }
    FlatItemIterator *iterator = &scratch->traversal.collapse.iterator;
    FlatItem *item = &scratch->traversal.collapse.item;
    flat_iterator_init(iterator, context, node, style);
    iterator->include_whitespace = false;
    while (flat_iterator_next(iterator, item)) {
        if (item->style.out_of_flow || item->style.fixed_position
            || item->style.float_mode != FLOAT_NONE) {
            continue;
        }
        if (item->anonymous_text
            || (!block_item_has_collapsible_margins(&item->style)
                && item->style.display != DISPLAY_INLINE
                && item->style.display != DISPLAY_CONTENTS)) {
            break;
        }
        if (block_item_has_collapsible_margins(&item->style)) {
            int descendant = layout_block_collapsed_block_top_margin(
                context, item->node, &item->style, depth + 1);
            (void) collapsed_margin_add_edge(context, &collapsed, descendant);
            /* The margins of a child that holds nothing meet the next's. */
            if (context->margin_collapses_through) continue;
            break;
        }
        int descendant = 0;
        int result = collapsed_inline_first_block_top(
            context, item->node, &item->style, depth + 1, &descendant);
        if (result > 0) {
            (void) collapsed_margin_add_edge(context, &collapsed, descendant);
            break;
        }
        if (result < 0) break;
    }
    context->margin_collapses_through =
        block_collapses_through(context, node, style, depth);
    if (context->margin_collapses_through) {
        (void) collapsed_margin_add(&collapsed, collapse_margin(context, style, false));
    }
    int value = collapsed_margin_value(&collapsed);
    margin_cache_put(context, node, style, depth, MARGIN_CACHE_TOP, &collapsed);
    return value;
}

int layout_collapsed_block_top_margin(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style)
{
    return layout_block_collapsed_block_top_margin(
        context, node, style, collapse_walk_origin(context));
}

static int collapsed_inline_first_block_top(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, size_t depth, int *margin)
{
    if (context != NULL) context->margin_collapse_visits++;
    if (context == NULL || node == NULL || style == NULL || margin == NULL
        || depth >= LAYOUT_TREE_CALL_DEPTH_LIMIT) return -1;
    /* A picture or a line break has no children, but is no empty wrapper. */
    if (document_node_is_tag(node, LXB_TAG_BR)
        || layout_block_draws_itself(node)) return -1;
    LayoutBlockScratch *scratch = layout_block_scratch_for_depth(
        context, depth);
    if (scratch == NULL) return -1;
    ComputedStyle *child_style = &scratch->traversal.collapse.inline_child;
    for (lxb_dom_node_t *child = document_flat_first_child(node);
         child != NULL; child = document_flat_next_sibling(child)) {
        if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = layout_text_data(child, &length);
            for (size_t i = 0; text != NULL && i < length; i++) {
                if (!isspace((unsigned char) text[i])) return -1;
            }
            continue;
        }
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        *child_style = layout_style_for_node(context, child, style);
        if (child_style->display == DISPLAY_NONE || child_style->hidden
            || child_style->out_of_flow || child_style->fixed_position
            || child_style->float_mode != FLOAT_NONE) {
            continue;
        }
        if (block_item_has_collapsible_margins(child_style)) {
            *margin = layout_block_collapsed_block_top_margin(
                context, child, child_style, depth + 1);
            return 1;
        }
        if (child_style->display == DISPLAY_INLINE
            || child_style->display == DISPLAY_CONTENTS) {
            int result = collapsed_inline_first_block_top(
                context, child, child_style, depth + 1, margin);
            if (result != 0) return result;
            continue;
        }
        return -1;
    }
    return 0;
}

/* Whether an inline element ends with a block, whose bottom margin is then
   at the end of the block around both. */
static bool collapsed_inline_last_block_bottom(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, size_t depth, int *margin)
{
    context->margin_collapse_visits++;
    if (depth >= LAYOUT_TREE_CALL_DEPTH_LIMIT
        || document_node_is_tag(node, LXB_TAG_BR)
        || layout_block_draws_itself(node)) return false;
    LayoutBlockScratch *scratch = layout_block_scratch_for_depth(
        context, depth);
    if (scratch == NULL) return false;
    ComputedStyle *child_style = &scratch->traversal.collapse.inline_child;
    lxb_dom_node_t *last = NULL;
    for (lxb_dom_node_t *child = document_flat_first_child(node);
         child != NULL; child = document_flat_next_sibling(child)) {
        if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = layout_text_data(child, &length);
            for (size_t i = 0; text != NULL && i < length; i++) {
                if (isspace((unsigned char) text[i])) continue;
                last = NULL;
                break;
            }
            continue;
        }
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        *child_style = layout_style_for_node(context, child, style);
        if (child_style->display == DISPLAY_NONE || child_style->hidden
            || child_style->out_of_flow || child_style->fixed_position
            || child_style->float_mode != FLOAT_NONE) continue;
        last = child;
    }
    if (last == NULL) return false;
    *child_style = layout_style_for_node(context, last, style);
    if (block_item_has_collapsible_margins(child_style)) {
        *margin = layout_block_collapsed_block_bottom_margin(
            context, last, child_style, depth + 1);
        return true;
    }
    return (child_style->display == DISPLAY_INLINE
            || child_style->display == DISPLAY_CONTENTS)
        && collapsed_inline_last_block_bottom(
               context, last, child_style, depth + 1, margin);
}

/* The last child is empty: its margins, and those of any empty children
   before it, meet the bottom margin of the last child that is not. */
__attribute__((noinline))
static void collapsed_empty_tail_margins(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    size_t depth, CollapsedMargin *collapsed)
{
    LayoutBlockScratch *scratch = layout_block_scratch_for_depth(context,
                                                                 depth);
    if (scratch == NULL) return;
    FlatItemIterator *iterator = &scratch->traversal.collapse.iterator;
    FlatItem *item = &scratch->traversal.collapse.item;
    FlatItem *last = &scratch->traversal.collapse.last;
    CollapsedMargin tail = {0};
    bool have_last = false;
    flat_iterator_init(iterator, context, node, style);
    iterator->include_whitespace = false;
    while (flat_iterator_next(iterator, item)) {
        if (item->style.out_of_flow || item->style.fixed_position
            || item->style.float_mode != FLOAT_NONE) continue;
        const LayoutNodeBox *box = item->anonymous_text
                || !block_item_has_collapsible_margins(&item->style)
            ? NULL : layout_box_for_node(context->layout, item->node);
        if (box != NULL && box->height == 0) {
            int margin = layout_block_collapsed_block_top_margin(
                context, item->node, &item->style, depth + 1);
            if (context->margin_collapses_through) {
                (void) collapsed_margin_add_edge(context, &tail, margin);
                continue;
            }
        }
        *last = *item;
        have_last = box != NULL;
        tail.valid = false;
    }
    if (have_last)
        (void) collapsed_margin_add_edge(context, collapsed,
            layout_block_collapsed_block_bottom_margin(
                context, last->node, &last->style, depth + 1));
    if (tail.valid) {
        (void) collapsed_margin_add(collapsed, tail.largest_positive);
        (void) collapsed_margin_add(collapsed, tail.smallest_negative);
    }
}

int layout_block_collapsed_block_bottom_margin(LayoutContext *context,
                                               lxb_dom_node_t *node,
                                               const ComputedStyle *style,
                                               size_t depth)
{
    LAYOUT_FLOW_SCOPE(context, LAYOUT_FLOW_MARGIN);
    if (context != NULL) context->margin_collapse_visits++;
    if (style == NULL) return 0;
    int cached = 0;
    if (margin_cache_get(
            context, node, style, depth, MARGIN_CACHE_BOTTOM, &cached)) {
        return cached;
    }
    CollapsedMargin collapsed;
    collapsed_margin_reset(&collapsed, collapse_margin(context, style, false));
    if (depth >= LAYOUT_TREE_CALL_DEPTH_LIMIT
        || !block_parent_collapses_bottom(style, style->has_height)) {
        int value = collapsed_margin_value(&collapsed);
        margin_cache_put(
            context, node, style, depth, MARGIN_CACHE_BOTTOM, &collapsed);
        return value;
    }
    LayoutBlockScratch *scratch = layout_block_scratch_for_depth(
        context, depth);
    if (scratch == NULL) {
        int value = collapsed_margin_value(&collapsed);
        margin_cache_put(
            context, node, style, depth, MARGIN_CACHE_BOTTOM, &collapsed);
        return value;
    }
    ComputedStyle *after = &scratch->traversal.collapse.pseudo;
    *after = layout_style_for_pseudo(context, node, PSEUDO_AFTER, style);
    if (generated_pseudo_is_flow_block(after)) {
        (void) collapsed_margin_add(&collapsed, collapse_margin(context, after, false));
        int value = collapsed_margin_value(&collapsed);
        margin_cache_put(
            context, node, style, depth, MARGIN_CACHE_BOTTOM, &collapsed);
        return value;
    }
    FlatItemIterator *iterator = &scratch->traversal.collapse.iterator;
    FlatItem *item = &scratch->traversal.collapse.item;
    FlatItem *last = &scratch->traversal.collapse.last;
    memset(last, 0, sizeof(*last));
    bool have_last = false;
    flat_iterator_init(iterator, context, node, style);
    iterator->include_whitespace = false;
    while (flat_iterator_next(iterator, item)) {
        if (item->style.out_of_flow || item->style.fixed_position
            || item->style.float_mode != FLOAT_NONE) {
            continue;
        }
        *last = *item;
        have_last = true;
    }
    if (have_last && !last->anonymous_text && style->min_height != 0) {
        /* A minimum height that made the box taller keeps what it holds
           from its edge (CSS 2.1 10.7). */
        const LayoutNodeBox *own = layout_box_for_node(context->layout, node);
        const LayoutNodeBox *end = layout_box_for_node(context->layout,
                                                       last->node);
        if (own != NULL && end != NULL
            && end->y + end->height < own->y + own->height) have_last = false;
    }
    if (have_last && !last->anonymous_text
        && block_item_has_collapsible_margins(&last->style)) {
        int descendant = layout_block_collapsed_block_bottom_margin(
            context, last->node, &last->style, depth + 1);
        (void) collapsed_margin_add_edge(context, &collapsed, descendant);
        const LayoutNodeBox *box = layout_box_for_node(context->layout,
                                                       last->node);
        if (box != NULL && box->height == 0)
            collapsed_empty_tail_margins(context, node, style, depth,
                                         &collapsed);
    } else if (have_last && !last->anonymous_text
               && (last->style.display == DISPLAY_INLINE
                   || last->style.display == DISPLAY_CONTENTS)) {
        int descendant = 0;
        if (collapsed_inline_last_block_bottom(
                context, last->node, &last->style, depth + 1, &descendant))
            (void) collapsed_margin_add_edge(context, &collapsed, descendant);
    }
    int value = collapsed_margin_value(&collapsed);
    margin_cache_put(
        context, node, style, depth, MARGIN_CACHE_BOTTOM, &collapsed);
    return value;
}
