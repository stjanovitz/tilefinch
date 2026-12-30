/* Block formatting: length resolution, margin collapsing, positioning,
   and the main block layout algorithm with flex/grid/table dispatch.
   Split out of layout.c. */

#include "clip_shape.h"
#include "layout_block_internal.h"
#include "image_svg_decode_internal.h"
#include "tilefinch/integer_math.h"
#include "tilefinch_compiler.h"

#include <lexbor/html/serialize.h>

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Fixed descendants paint in viewport space and never enlarge an ancestor's
   scrollable overflow.  Their range is registered before control returns to
   the ancestor, avoiding another retained flag on every draw command. */
static bool layout_command_is_fixed_descendant(
    const LayoutDocument *layout, size_t command_index)
{
    if (layout == NULL) return false;
    for (size_t i = 0; i < layout->fixed_count; i++) {
        const FixedRange *range = &layout->fixed_ranges[i];
        if (command_index >= range->command_start
            && command_index < range->command_end) return true;
    }
    return false;
}


/* Length resolution, paint-layer sizing, and box sizing live in
   src/layout_block_geometry.c.  The grid formatting context, together with
   its helper seam, lives in src/layout_block_grid.c. */

/* How far an in-flow block without auto margins moves over `space`, the
   width its line leaves: to the end in a right-to-left parent (CSS 2.1
   10.3.3), and by the parent's HTML alignment, never out of the line. */
__attribute__((noinline))
static int layout_block_start_offset(const ComputedStyle *parent,
                                     const ComputedStyle *style, int space)
{
    if (parent == NULL
        || parent->display == DISPLAY_GRID || parent->display == DISPLAY_INLINE_GRID
        || parent->display == DISPLAY_FLEX || parent->display == DISPLAY_INLINE_FLEX
        || style->out_of_flow || style->fixed_position
        || style->margin_left_auto || style->margin_right_auto
        || style->float_mode != FLOAT_NONE
        || style->display == DISPLAY_TABLE_CELL
        || style->display == DISPLAY_TABLE_ROW) return 0;
    if (parent->text_align & TEXT_ALIGN_BLOCKS && space > 0) {
        TextAlign align = computed_style_used_text_align(parent);
        return align == TEXT_ALIGN_CENTER ? space / 2
            : align == TEXT_ALIGN_RIGHT ? space : 0;
    }
    return computed_style_direction_rtl(parent) ? space : 0;
}

/* CSS 2.1 10.3.4: a block-level replaced element with width:auto takes the
   width an inline replaced element would, from its intrinsic size and
   ratio, instead of filling the line, and so does a box whose height and
   `aspect-ratio` give its width. Returns the border-box width, or 0
   when the element has no intrinsic size yet (it then fills the line like
   any other auto-width block). A positioned one is not on a line: it keeps
   the width its height limits give it, past its containing block too. */
__attribute__((noinline))
static int layout_block_replaced_auto_width(LayoutContext *context,
                                            lxb_dom_node_t *node,
                                            const ComputedStyle *parent,
                                            const ComputedStyle *style,
                                            bool positioned, bool item,
                                            int available,
                                            int containing_height)
{
    if (style->has_width || style->width_max_content) return 0;
    if (!(style->generated_image || layout_replaced_element_tag(node))) {
        int outer = positioned || item ? 0 : layout_ratio_outer_width(
            context, node, parent, style, available, containing_height);
        return outer <= 0 ? 0
            : outer - style->margin.left - style->margin.right;
    }
    LayoutReplacedInfo replaced;
    layout_replaced_info(context, node, style, &replaced);
    /* Inline SVG has a usable viewBox ratio before a bitmap exists, even
       when a single presentation attribute supplies its other dimension. */
    bool available_image = (replaced.available || replaced.ratio_only
                            || node->local_name == LXB_TAG_SVG)
        && !replaced.fallback_dimensions;
    int intrinsic_width = replaced.natural_width;
    int intrinsic_height = replaced.natural_height;
    if (intrinsic_width <= 0 || intrinsic_height <= 0) return 0;
    int width = intrinsic_width;
    int height = layout_block_style_resolved_height(
        context->sheet, style, available, containing_height);
    if (height > 0 && style->box_sizing_border_box) {
        height -= style->padding.top + style->padding.bottom
                  + style->border.top + style->border.bottom;
    }
    if (height > 0 && (available_image || replaced.canvas
        || (style->aspect_width > 0 && style->aspect_height > 0))) {
        width = style->aspect_width > 0 && style->aspect_height > 0
            ? layout_scale_dimension(style->aspect_width, height,
                                     style->aspect_height)
            : layout_scale_dimension(intrinsic_width, height,
                                     intrinsic_height);
    }
    if (width <= 0) return 0;
    if (positioned) {
        int edges = style->padding.left + style->padding.right
                    + style->border.left + style->border.right;
        if (replaced.ratio_only && height <= 0 && available > edges)
            width = available - edges;
        bool height_definite = height > 0;
        if (!height_definite)
            height = layout_scale_dimension(intrinsic_height, width,
                                            intrinsic_width);
        constrain_replaced_content_size(
            context, node, parent, style, available, containing_height,
            false, height_definite, !replaced.fallback_dimensions,
            &width, &height);
    }
    int edges = style->padding.left + style->padding.right
                + style->border.left + style->border.right;
    int outer = width > LAYOUT_COORDINATE_LIMIT - edges
        ? LAYOUT_COORDINATE_LIMIT : width + edges;
    /* An over-wide image still scales down to the line, as the replaced
       paint path below does for an automatic width. */
    return outer > available && !positioned ? available : outer;
}

/* CSS 2.1 10.3.8 / 10.6.5: an absolutely positioned replaced element with
   an auto width or height takes it from its natural size and ratio, not
   from opposing insets; `inset: 0` then over-constrains the box (right, or
   left in rtl, and bottom are ignored, or auto margins center it). A
   replaced element without a natural size yet still fills the insets. */
__attribute__((noinline))
bool layout_replaced_sized(LayoutContext *context, lxb_dom_node_t *node,
                           const ComputedStyle *style)
{
    if (!(style->generated_image || layout_replaced_element_tag(node)))
        return false;
    LayoutReplacedInfo replaced;
    layout_replaced_info(context, node, style, &replaced);
    return replaced.natural_width > 0 && replaced.natural_height > 0;
}

/* Each row starts one vertical border-spacing down (or below the collapsed
   top gutter); the last row placed, in group order, also keeps one below
   it. Out of line: it runs once per table, not per child. */
__attribute__((noinline))
static void layout_table_rows_close(LineState *line, const TableTracks *tracks)
{
    if (tracks == NULL) return;
    line->y = layout_add_coordinate(
        line->y, tracks->border_collapse ? tracks->collapsed_bottom_gutter
                                         : tracks->spacing_y);
}

bool is_block_display(DisplayMode display)
{
    return display == DISPLAY_BLOCK || display == DISPLAY_FLOW_ROOT
           || display == DISPLAY_FLEX
           || display == DISPLAY_GRID || display == DISPLAY_TABLE
           || display == DISPLAY_TABLE_ROW || display == DISPLAY_TABLE_CELL;
}

/* The common block has neither provisional bottom anchors nor clip paths.
   Keep their retained-geometry fixups out of the hot Allegrex entry point.
   `final`: nothing moves the padding box's bottom any more. */
__attribute__((noinline))
static void layout_finish_bottom_fixups(LayoutContext *context, lxb_dom_node_t *node,
                                        int padding_bottom, bool final)
{
    for (size_t i = 0; i < context->bottom_fixup_count;) {
        if (context->bottom_fixups[i].containing_node != node) {
            i++;
            continue;
        }
        int dy = padding_bottom - context->bottom_fixups[i].assumed_bottom;
        if (dy != 0) {
            translate_node_subtree(context->layout,
                                   context->bottom_fixups[i].node, 0, dy);
        }
        if (!final) {
            context->bottom_fixups[i++].assumed_bottom = padding_bottom;
            continue;
        }
        context->bottom_fixups[i] =
            context->bottom_fixups[--context->bottom_fixup_count];
    }
}

__attribute__((noinline))
static void layout_finish_clip_path(LayoutContext *context, lxb_dom_node_t *node,
    bool is_fixed, bool clip_path_empty, StyleOverflowClipBox clip_path_box,
    size_t node_command_start)
{
    LayoutNodeBox *clip_box = layout_box_for_node_mutable(
        context->layout, node);
    if (clip_box != NULL) {
        clip_box->clip_path_clip = 1;
        layout_node_box_set_clip_geometry(clip_box,
            layout_node_box_clip_radius(clip_box), 0,
            clip_path_empty ? (StyleOverflowClipBox) LAYOUT_NODE_CLIP_EMPTY
                            : clip_path_box);
    }
    /* clip-path is not a containing block for fixed descendants, but it
       still clips them (CSS Masking 5.1). A viewport-fixed descendant
       therefore shows only where this box's clip region is on screen,
       and is retired once that region has scrolled away. A fixed clip
       owner moves with its descendants, which the ordinary overflow
       geometry of a fixed range already handles. */
    if (clip_box != NULL && !is_fixed) {
        int clip_bottom = layout_add_coordinate(
            clip_box->y,
            clip_box->height - (int) clip_box->clip_inset_top);
        for (size_t i = 0; i < context->layout->fixed_count; i++) {
            FixedRange *range = &context->layout->fixed_ranges[i];
            if (range->command_start < node_command_start
                || range->command_end > context->layout->count
                || range->clip_node != NULL) continue;
            range->clip_node = node;
            if (clip_bottom < range->scroll_end) {
                range->scroll_end = clip_bottom;
            }
        }
    }
}

__attribute__((noinline))
int layout_contained_size(const LayoutContext *context, lxb_dom_node_t *node,
                          const ComputedStyle *style, bool block_axis)
{
    if (!style->contain_size && (block_axis || !style->contain_inline_size)
        && style->content_visibility != STYLE_CONTENT_VISIBILITY_HIDDEN)
        return -1;
    switch (style->display) {
    case DISPLAY_INLINE: case DISPLAY_TABLE: case DISPLAY_TABLE_ROW:
    case DISPLAY_TABLE_ROW_GROUP: case DISPLAY_TABLE_HEADER_GROUP:
    case DISPLAY_TABLE_FOOTER_GROUP: case DISPLAY_TABLE_CELL:
        return -1;
    default: break;
    }
    if (layout_replaced_element_tag(node)) return -1;
    return context->sheet != NULL && context->sheet->has_intrinsic_size_rules
        ? style_contain_intrinsic_length(context->sheet, node, block_axis) : 0;
}

/* The used content height of a box whose content gives it none: what
   contain-intrinsic-size says, within the box's limits. */
__attribute__((noinline))
static int layout_contained_height(const LayoutContext *context,
                                   const ComputedStyle *style, int contained,
                                   int containing_height)
{
    ComputedStyle sized = *style;
    sized.has_height = true;
    sized.height_percent = false;
    sized.height = contained + (!style->box_sizing_border_box ? 0
        : style->padding.top + style->padding.bottom
          + style->border.top + style->border.bottom);
    return style_content_height(context->sheet, &sized, 0, containing_height);
}

/* The CollapsedMargin accessors and the block margin-collapsing predicates
   are `static inline` in layout_block_internal.h. */

#include "layout_block/multicolumn.inc"

/* Empty portal containers after a flexible main pane do not consume its
   remaining main size. Require a provable zero box, including pseudo content;
   unknown/automatic content keeps the general conservative path. */
static bool column_item_definitely_empty(LayoutContext *context,
                                         const FlatItem *item,
                                         bool check_outer_size)
{
    const ComputedStyle *s = &item->style;
    if (item->anonymous_text || item->generated_pseudo != PSEUDO_NONE
        || item->node == NULL || document_flat_first_child(item->node) != NULL
        || s->display != DISPLAY_BLOCK || s->aspect_height > 0 || s->generated_image)
        return false;
    switch (item->node->local_name) {
    case LXB_TAG_IMG: case LXB_TAG_IFRAME: case LXB_TAG_VIDEO:
    case LXB_TAG_AUDIO: case LXB_TAG_SVG: case LXB_TAG_CANVAS:
    case LXB_TAG_INPUT: case LXB_TAG_TEXTAREA: case LXB_TAG_SELECT:
    case LXB_TAG_BUTTON: case LXB_TAG_HR:
        return false;
    default:
        break;
    }
    if (check_outer_size && (s->min_height != 0
        || (s->has_height && (s->height != 0 || s->height_percent))
        || s->padding.top || s->padding.bottom
        || s->border.top || s->border.bottom || s->margin.top || s->margin.bottom
        || s->margin_top_auto || s->margin_bottom_auto))
        return false;
    if (style_node_pseudo_rules_may_affect_discovery(context->sheet, item->node)) {
        for (unsigned i = 0; i < 2; i++) {
            ComputedStyle pseudo = style_for_pseudo(context->sheet, item->node,
                i == 0 ? PSEUDO_BEFORE : PSEUDO_AFTER, s);
            if (pseudo.generated_content || pseudo.generated_image) return false;
        }
    }
    return true;
}


/* Margin collapsing, its cache, and the list-item probes live in
   src/layout_block_margins.c. */



__attribute__((noinline))
static bool layout_block_fallback(LayoutContext *context,
                                  lxb_dom_node_t *node,
                                  const ComputedStyle *parent,
                                  int x, int y, int width,
                                  const PositionedBox *positioned_box,
                                  int *bottom)
{
    if (context == NULL || context->cancelled || node == NULL
        || parent == NULL || bottom == NULL) return false;
    int safe_width = width < 1 ? 1 : width;
    size_t command_start = context->layout->count;
    LineState line = {
        .start_x = x,
        .base_left = x,
        .x = x,
        .right = x + safe_width,
        .base_right = x + safe_width,
        .y = y,
        .line_gap = 0,
        .strut_fixed = layout_inline_style_line_height_fixed(context, parent),
        .strut_baseline = layout_inline_strut_baseline(context, parent, node),
        .context = context,
        .atomics = &context->line_atomics,
        .atomic_base = context->line_atomics.count,
        .layout = context->layout,
        .command_start = context->layout->count,
        .link_start = context->layout->link_count,
        .control_start = context->layout->control_count,
        .node_box_start = context->layout->node_box_count,
        .text_align = computed_style_used_text_align(parent),
        .direction_rtl = computed_style_direction_rtl(parent),
        .find_block_start = true,
        .positioned_box = positioned_box == NULL
            ? (PositionedBox) {.x = x, .y = y, .width = safe_width}
            : *positioned_box
    };
    if (!flow_subtree_fallback(context, node, parent, &line,
                               NULL, 0, NULL)) return false;
    layout_flush_line(&line);
    line_finish_vertical(&line);
    *bottom = line.y < y ? y : line.y;
    int height = *bottom - y;
    return add_node_box(context->layout, node, x, y, safe_width, height,
                        safe_width, height, safe_width, height,
                        parent->padding.left + parent->padding.right,
                        parent->padding.top + parent->padding.bottom,
                        false, false, 0, 0, 0, 0, false, false,
                        false, true, layout_pointer_transparent(parent),
                        command_start, context->layout->count,
                        command_start, context->layout->count,
                        line.link_start, context->layout->link_count,
                        line.control_start, context->layout->control_count);
}

static bool layout_block_impl(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *parent, int x, int y,
                              int width, int containing_height,
                              bool assigned_width,
                              const PositionedBox *positioned_box,
                              int *bottom, LayoutBlockScratch *scratch,
                              bool share_floats);

LayoutBlockScratch *layout_block_scratch_for_depth(
    LayoutContext *context, size_t depth)
{
    if (context == NULL || context->layout == NULL
        || depth >= LAYOUT_TREE_CALL_DEPTH_LIMIT) return NULL;
    size_t page_index = depth / LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH;
    if (context->block_scratch_pages[page_index] == NULL) {
        context->block_scratch_pages[page_index] = budget_calloc(
            context->layout->budget, LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH,
            sizeof(LayoutBlockScratch));
        if (context->block_scratch_pages[page_index] == NULL) {
            context->block_scratch_allocation_failures++;
            return NULL;
        }
        context->block_scratch_page_count++;
    }
    return &context->block_scratch_pages[page_index]
        [depth % LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH];
}

/* `float_line` is the line the block stands in, which takes over the floats
   that reach out of it, or NULL. */
static bool layout_block_with_float_output(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, int x, int y, int width,
    int containing_height, bool assigned_width,
    const PositionedBox *positioned_box, int *bottom,
    LineState *float_line, TableTracks *row_tracks)
{
    if (!layout_tree_enter(context, node, "block")) {
        return context != NULL && !context->cancelled
            && layout_block_fallback(context, node, parent, x, y, width,
                                     positioned_box, bottom);
    }
    LayoutBlockScratch *scratch = layout_block_scratch_for_depth(
        context, context->tree_call_depth - 1);
    if (scratch == NULL) {
        layout_tree_leave(context);
        return context != NULL && !context->cancelled
            && layout_block_fallback(context, node, parent, x, y, width,
                                     positioned_box, bottom);
    }
    lxb_dom_node_t *link_container = context->link_container;
    LayoutLineClamp *saved_clamp = context->line_clamp;
    const lxb_dom_node_t *saved_row = context->placing_table_row;
    TableTracks *saved_tracks = context->placing_row_tracks;
    if (row_tracks) {
        context->placing_table_row = node;
        context->placing_row_tracks = row_tracks;
    }
    scratch->line.has_baseline = scratch->line.floats_shared = false;
    size_t float_mark = context->float_pool_count;
    scratch->natural_content = -1;
    bool success = layout_block_impl(context, node, parent, x, y, width,
                                     containing_height, assigned_width,
                                     positioned_box, bottom, scratch,
                                     float_line != NULL);
    if (success && scratch->line.floats_shared)
        layout_line_take_floats(float_line, *bottom);
    else context->float_pool_count = float_mark;
    context->completed_baseline_node = success && scratch->line.has_baseline
        ? node : NULL;
    context->completed_first_baseline = scratch->line.first_baseline;
    context->completed_natural_height = success ? scratch->natural_content : -1;
    context->completed_last_baseline = scratch->line.last_baseline;
    context->link_container = link_container;
    context->line_clamp = saved_clamp;
    if (row_tracks) {
        context->placing_table_row = saved_row;
        context->placing_row_tracks = saved_tracks;
    }
    layout_bidi_flow_destroy(scratch->bidi_flow);
    scratch->bidi_flow = NULL;
    if (!success && context != NULL && !context->failure_reported
        && LAYOUT_TRACE(context->layout, LAYOUT)) {
        size_t name_length = 0, id_length = 0, class_length = 0;
        const char *name = document_element_name(node, &name_length);
        const char *id = document_attribute(node, "id", &id_length);
        const char *class_name = document_attribute(node, "class",
                                                     &class_length);
        fprintf(stderr,
                "layout-failure depth=%zu cancelled=%d node=%.*s id=%.*s "
                "class=%.*s commands=%zu boxes=%zu links=%zu controls=%zu\n",
                context->tree_call_depth, context->cancelled,
                (int) name_length, name == NULL ? "" : name,
                (int) id_length, id == NULL ? "" : id,
                (int) class_length, class_name == NULL ? "" : class_name,
                context->layout->count, context->layout->node_box_count,
                context->layout->link_count, context->layout->control_count);
        context->failure_reported = true;
    }
    layout_tree_leave(context);
    return success && !context->cancelled;
}

bool layout_child_is_outside(const lxb_dom_node_t *container,
                             const ComputedStyle *container_style,
                             lxb_dom_node_t *child,
                             const ComputedStyle *style)
{
    bool caption = child->local_name == LXB_TAG_CAPTION
        && container->local_name == LXB_TAG_TABLE
        && container_style->display == DISPLAY_TABLE;
    if (!caption && (child->local_name != LXB_TAG_LEGEND
                     || container->local_name != LXB_TAG_FIELDSET
                     || child->parent != container)) return false;
    if (!is_block_display(style->display) || style->out_of_flow
        || style->fixed_position || style->float_mode != FLOAT_NONE)
        return false;
    for (const lxb_dom_node_t *before = caption ? NULL : child->prev;
         before != NULL; before = before->prev)
        if (document_node_is_tag(before, LXB_TAG_LEGEND)) return false;
    return true;
}

/* The first captions of a table, or the others when `bottom`, one below the
   other from `*y` on. */
static bool layout_table_captions(LayoutContext *context,
                                  lxb_dom_node_t *table,
                                  const ComputedStyle *style,
                                  const PositionedBox *positioned, int x,
                                  int width, bool bottom, int *y)
{
    for (lxb_dom_node_t *child = table->first_child; child != NULL;
         child = child->next) {
        if (child->local_name != LXB_TAG_CAPTION
            || child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        ComputedStyle own = layout_style_for_node(context, child, style);
        if ((own.caption_side == 2u) != bottom
            || !layout_child_is_outside(table, style, child, &own)) continue;
        if (!layout_block(context, child, style, x, *y, width, 0, false,
                          positioned, y)) return false;
    }
    return true;
}

/* Lays out what comes before the content of a table or a fieldset and moves
   `*outer_y`, where the content's box begins, below it. The decoration is
   the commands from `decoration_start` on. */
__attribute__((noinline))
static bool layout_outside_begin(LayoutContext *context, lxb_dom_node_t *node,
                                 const ComputedStyle *style,
                                 const PositionedBox *positioned,
                                 int outer_x, int outer_width,
                                 size_t decoration_start, int *outer_y,
                                 LayoutOutsideParts *outside)
{
    *outside = (LayoutOutsideParts) {
        .box_y = *outer_y, .border_y = *outer_y, .active = true
    };
    size_t decoration_end = context->layout->count;
    if (node->local_name == LXB_TAG_TABLE) {
        if (style->display != DISPLAY_TABLE) {
            outside->active = false;
            return true;
        }
        if (!layout_table_captions(context, node, style, positioned, outer_x,
                                   outer_width, false, outer_y)) return false;
        outside->border_y = *outer_y;
    } else {
        lxb_dom_node_t *legend = node->first_child;
        while (legend != NULL && !document_node_is_tag(legend, LXB_TAG_LEGEND))
            legend = legend->next;
        outside->active = false;
        if (legend == NULL) return true;
        ComputedStyle own = layout_style_for_node(context, legend, style);
        if (!layout_child_is_outside(node, style, legend, &own)) return true;
        int left = outer_x + style->border.left + style->padding.left;
        int room = outer_width - style->border.left - style->border.right
            - style->padding.left - style->padding.right;
        int width = room;
        if (!own.has_width) {
            width = layout_add_coordinate(
                intrinsic_text_width(context, legend, style, room),
                layout_own_margin_extra(context, legend, style, &own));
            if (width > room) width = room;
        }
        size_t length = 0;
        const char *align = document_attribute(legend, "align", &length);
        bool center = align != NULL && length == 6
            && strncasecmp(align, "center", 6) == 0;
        bool end = (align != NULL && length == 5
                    && strncasecmp(align, "right", 5) == 0)
            || (computed_style_direction_rtl(style)
                && (align == NULL || length != 4));
        int bottom = *outer_y;
        if (!layout_block(context, legend, style, left,
                layout_subtract_coordinate(*outer_y, own.margin.top), width,
                0, !own.has_width, positioned, &bottom)) return false;
        const LayoutNodeBox *box = layout_box_for_node(context->layout,
                                                       legend);
        if (box == NULL) return true;
        int free_space = room - box->width - own.margin.left
            - own.margin.right;
        if (free_space > 0 && (center || end))
            translate_node_subtree(context->layout, legend,
                                   center ? free_space / 2 : free_space, 0);
        outside->active = true;
        outside->gap_left = box->x;
        outside->gap_right = box->x + box->width;
        int line = style->border.top, height = box->height;
        if (height < line) {
            translate_node_subtree(context->layout, legend, 0,
                                   (line - height) / 2);
        } else {
            outside->border_y = layout_add_coordinate(
                *outer_y, (height - line) / 2);
        }
        bottom = layout_subtract_coordinate(bottom, line);
        if (bottom > *outer_y) *outer_y = bottom;
    }
    int moved = outside->border_y - outside->box_y;
    for (size_t i = decoration_start; i < decoration_end; i++)
        context->layout->commands[i].y += moved;
    return true;
}

/* Adds what comes after the content and opens the border behind a legend. */
__attribute__((noinline))
static bool layout_outside_finish(LayoutContext *context, lxb_dom_node_t *node,
                                  const ComputedStyle *style,
                                  const PositionedBox *positioned,
                                  int outer_x, int outer_width,
                                  size_t rounded, size_t strokes_start,
                                  size_t *strokes_end, int *content_bottom,
                                  const LayoutOutsideParts *outside)
{
    if (node->local_name == LXB_TAG_TABLE)
        return layout_table_captions(context, node, style, positioned,
                                     outer_x, outer_width, true,
                                     content_bottom);
    return style->border.top <= 0
        || layout_open_top_border(context, rounded, strokes_start,
                                  strokes_end, style->border.top, outside);
}

bool layout_block(LayoutContext *context, lxb_dom_node_t *node,
                  const ComputedStyle *parent, int x, int y, int width,
                  int containing_height, bool assigned_width,
                  const PositionedBox *positioned_box, int *bottom)
{
    return layout_block_with_float_output(
        context, node, parent, x, y, width, containing_height,
        assigned_width, positioned_box, bottom, NULL, NULL);
}

/* An inline containing block's borders and direction. */
typedef struct {
    StyleEdges border;
    bool rtl;
} LayoutInlineHost;

/* What the inline box `node` and those around it fade what is in it by. */
static unsigned layout_inline_opacity(LayoutContext *context,
                                      lxb_dom_node_t *node)
{
    unsigned opacity = 255;
    ComputedStyle style;
    for (; node != NULL && layout_ancestor_style(context, node, &style)
           && style.display == DISPLAY_INLINE
           && style.float_mode == FLOAT_NONE && !style.out_of_flow
           && !style.fixed_position; node = document_flat_parent(node))
        opacity = opacity * style.opacity / 255u;
    return opacity;
}

/* Only static intermediates may be crossed by delayed paint. Their styles
   are resolved through the same retained cascade as flow. Their overflow
   does not clip a box contained outside them, and *OPACITY is what they fade
   it by; a clip path or a blend mode keeps its local paint discipline. */
static bool positioned_height_parent(LayoutContext *context,
    lxb_dom_node_t *node, lxb_dom_node_t *containing, ComputedStyle *result,
    unsigned *opacity, LayoutInlineHost *host)
{
    lxb_dom_node_t *chain[64];
    size_t count = 0;
    /* From the parent up to the containing block and its own parent. */
    bool found = false;
    for (lxb_dom_node_t *at = document_flat_parent(node); at != NULL;
         at = document_flat_parent(at)) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (count == 64) return false;
        chain[count++] = at;
        if (found) break;
        found = at == containing;
    }
    if (!found) return false;
    ComputedStyle parent = layout_initial_root_style();
    if (chain[count - 1u] != containing
        && !layout_ancestor_style(context, chain[--count], &parent))
        return false;
    if (host != NULL && opacity != NULL)
        *opacity = *opacity * layout_inline_opacity(context, containing) / 255u;
    while (count != 0) {
        lxb_dom_node_t *at = chain[--count];
        ComputedStyle style;
        layout_style_for_node_into(context, at, &parent, &style);
        /* A flex or grid item, a float and a positioned box are
           blockified (CSS Display 2.7): an inline <a> item is a block. */
        bool is_inline = style.display == DISPLAY_INLINE
            && parent.display != DISPLAY_FLEX
            && parent.display != DISPLAY_INLINE_FLEX
            && parent.display != DISPLAY_GRID
            && parent.display != DISPLAY_INLINE_GRID
            && style.float_mode == FLOAT_NONE && !style.out_of_flow
            && !style.fixed_position;
        if (at == containing) {
            if (is_inline != (host != NULL)
                || style.display == DISPLAY_CONTENTS
                || document_node_is_tag(at, LXB_TAG_HTML)) return false;
            if (host != NULL) {
                host->border = style.border;
                host->rtl = computed_style_direction_rtl(&style);
            }
        }
        if (at != containing || host != NULL) {
            const StylePaintStack *paint = stylesheet_paint_stack(
                context->sheet, computed_style_paint_stack_id(&style));
            if (style.has_transform || computed_style_filters_colors(&style)
                || (paint != NULL
                    && (paint->reserved & STYLE_PAINT_MIX_BLEND_MASK) != 0)
                || computed_style_clip_path_type(&style)
                       != STYLE_CLIP_PATH_NONE
                || document_node_is_shadow_carrier(at)) return false;
            if (opacity != NULL && at != containing)
                *opacity = *opacity * style.opacity / 255u;
        }
        parent = style;
    }
    if (result != NULL) *result = parent;
    return true;
}

__attribute__((noinline))
bool layout_list_reserve(LayoutContext *context, void *list, size_t *capacity,
                         size_t count, size_t size)
{
    if (count < *capacity) return true;
    void *items;
    memcpy(&items, list, sizeof(items));
    size_t wanted = *capacity == 0 ? 8 : *capacity * 2;
    items = budget_realloc_array(context->layout->budget, items, wanted, size);
    if (items == NULL) return false;
    memcpy(list, &items, sizeof(items));
    *capacity = wanted;
    return true;
}

__attribute__((noinline))
bool layout_defer_positioned_pseudo(LayoutContext *context,
                                    lxb_dom_node_t *node, PseudoElement pseudo,
                                    const PositionedBox *box, int x, int y,
                                    int width)
{
    LayoutInlineHost host;
    lxb_dom_node_t *containing = box->inline_host != NULL
        ? box->inline_host : box->node;
    if (containing == NULL
        || context->deferred_paint_count + context->positioned_height_job_count
            >= LAYOUT_DEFERRED_PAINT_LIMIT
        || !positioned_height_parent(context, node, containing, NULL,
                                     NULL, box->inline_host != NULL ? &host
                                                                    : NULL)
        || !layout_list_reserve(context, &context->positioned_height_jobs,
                                &context->positioned_height_job_capacity,
                                context->positioned_height_job_count,
                                sizeof(*context->positioned_height_jobs)))
        return false;
    context->unresolved_height_count++;
    context->positioned_height_jobs[context->positioned_height_job_count++] =
        (LayoutPositionedHeightJob) {
            .node = node, .containing_node = containing,
            .link_container = context->link_container,
            .x = x, .y = y, .width = width,
            .paint_anchor = context->layout->count,
            .sequence = layout_deferred_sequence(context),
            .pseudo = pseudo, .inline_host = box->inline_host != NULL
        };
    return true;
}

/* The same for an absolutely positioned element. */
__attribute__((noinline))
bool layout_defer_positioned_element(LayoutContext *context,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *style,
                                     const PositionedBox *box, int x, int y,
                                     int width)
{
    if (!style->out_of_flow || style->fixed_position
        || (!box->height_provisional && box->inline_host == NULL)) return false;
    bool depends = (style->has_height && style->height_percent)
        || (box->inline_host != NULL
            && (style->has_left || style->has_right || style->has_top
                || style->has_bottom
                || (style->has_width && style->width_percent)))
        || (style->has_top
            && (style->inset_percent_mask & STYLE_INSET_TOP_PERCENT))
        || (style->has_bottom
            && (style->inset_percent_mask & STYLE_INSET_BOTTOM_PERCENT))
        /* Both insets: an auto height or auto margins resolve against the
           containing block's height (CSS 2.1 10.6.4), e.g. `inset: 0`
           covering its block. */
        || (style->has_top && style->has_bottom
            && (!style->has_height || style->margin_top_auto
                || style->margin_bottom_auto));
    return depends && layout_defer_positioned_pseudo(
        context, node, PSEUDO_NONE, box, x, y, width);
}

/* The padding box of the inline box `node`, from the start of its first
   fragment to the end of its last (CSS 2.1 10.1). */
static void inline_host_box(const LayoutDocument *layout,
                            const lxb_dom_node_t *node,
                            const LayoutInlineHost *host, PositionedBox *box)
{
    const LayoutInlineFragment *last =
        layout_inline_fragment_first(layout, node), *first = last;
    if (last == NULL) return;
    for (const LayoutInlineFragment *at = last; at != NULL;
         at = layout_inline_fragment_next(layout, at)) first = at;
    const LayoutInlineFragment *left = host->rtl ? last : first;
    const LayoutInlineFragment *right = host->rtl ? first : last;
    box->x = left->x + host->border.left;
    box->y = first->y + host->border.top;
    box->width = right->x + right->width - host->border.right - box->x;
    box->height = last->y + last->height - host->border.bottom - box->y;
    if (box->width < 0) box->width = 0;
    if (box->height < 0) box->height = 0;
    box->direction_rtl = host->rtl;
}

/* A deferred positioned child holds a ComputedStyle: kept out of the
   recursive layout_block_impl frame. */
__attribute__((noinline))
static bool finish_positioned_heights(LayoutContext *context,
    lxb_dom_node_t *node, const PositionedBox *box, int height)
{
    for (size_t i = 0; i < context->positioned_height_job_count;) {
        LayoutPositionedHeightJob job = context->positioned_height_jobs[i];
        /* An inline box is in this block, not in one inside it: those
           blocks have placed their own. */
        if (job.inline_host ? !layout_node_within(job.containing_node, node)
                            : job.containing_node != node) {
            i++;
            continue;
        }
        context->positioned_height_job_count--;
        memmove(&context->positioned_height_jobs[i],
            &context->positioned_height_jobs[i + 1],
            (context->positioned_height_job_count - i)
                * sizeof(context->positioned_height_jobs[0]));
        ComputedStyle parent;
        LayoutInlineHost host;
        unsigned opacity = 255;
        if (!positioned_height_parent(context, job.node, job.containing_node,
                &parent, &opacity, job.inline_host ? &host : NULL))
            return false;
        PositionedBox used = *box;
        used.height = height > 0 ? height : 0;
        used.height_provisional = false;
        if (job.inline_host) {
            used.node = node;
            inline_host_box(context->layout, job.containing_node, &host,
                            &used);
            job.width = used.width;
            if (job.marked && job.paint_anchor < context->layout->count)
                job.x = context->layout->commands[job.paint_anchor].x;
        }
        used.inline_host = NULL;
        int ignored = job.y;
        lxb_dom_node_t *saved_link = context->link_container;
        context->link_container = job.link_container;
        size_t start = context->layout->count;
        size_t link_start = context->layout->link_count;
        size_t control_start = context->layout->control_count;
        bool ok;
        if (job.pseudo != PSEUDO_NONE) {
            ComputedStyle own;
            layout_style_for_node_into(context, job.node, &parent, &own);
            LayoutStaticPosition at = {job.x, job.y, job.x, job.y};
            ok = paint_positioned_pseudo(context, job.node, &own, job.pseudo,
                job.x, job.y, job.width, 0, SIZE_MAX, &used, &at);
        } else {
            ok = layout_block(context, job.node, &parent, job.x, job.y,
                              job.width, used.height, false, &used, &ignored);
            if (ok) layout_realign_deferred_flex_child(context, job.node,
                                                       &parent);
        }
        context->link_container = saved_link;
        layout_fade_commands(context->layout, start, context->layout->count,
                             opacity);
        /* Its hidden parent's range ended before it. */
        if (ok && parent.visibility_hidden)
            ok = layout_record_visibility_range(context, start, link_start,
                                                control_start, true);
        if (!ok || !layout_record_deferred_paint(
                context, job.paint_anchor, start, context->layout->count,
                job.sequence))
            return false;
        /* Those queued after it at the command it began at follow it
           (anchor_run_jobs). */
        for (size_t j = 0; j < context->positioned_height_job_count; j++) {
            LayoutPositionedHeightJob *next =
                &context->positioned_height_jobs[j];
            if (next->containing_node == job.containing_node
                && next->paint_anchor == start && next->sequence > job.sequence)
                next->paint_anchor = context->layout->count;
        }
    }
    return true;
}

/* A block-level ::before/::after with clear (the clearfix idiom) is placed
   below the earlier floats it clears, exactly like an in-flow child; its
   bottom then becomes the container's content bottom (CSS 2.1 9.5.2). */
static int layout_block_clear_floats_y(const LineState *line,
                                       ClearMode clear, int y)
{
    if (line == NULL || clear == CLEAR_NONE) return y;
    for (size_t i = 0; i < line->float_count; i++) {
        const FloatExclusion *exclusion = &line_floats(line)[i];
        bool matches = clear == CLEAR_BOTH
            || (clear == CLEAR_LEFT && exclusion->side == FLOAT_LEFT)
            || (clear == CLEAR_RIGHT && exclusion->side == FLOAT_RIGHT);
        if (matches && exclusion->bottom > y) y = exclusion->bottom;
    }
    return y;
}

/* A block whose used height is a synthetic motion scene (a keyframed
   virtual scroll range far taller than its content) or whose subtree has
   saturated the coordinate space is capped to a paintable height. Returns
   true, with the capped bottoms and the line moved, when it contained the
   box. Cold: the caller admits only those two cases. */
__attribute__((noinline))
static bool layout_block_contain_motion_scene(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    LineState *line, int outer_y, size_t node_command_start,
    int viewport_height, int natural_content_height,
    bool synthetic_motion_scene, int content_border_bottom,
    int *content_bottom_io, int *painted_content_bottom_io)
{
    int content_bottom = *content_bottom_io;
    int painted_content_bottom = *painted_content_bottom_io;
    int scene_limit = layout_clamp_coordinate(
        (int64_t) viewport_height * 64);
    int static_motion_limit = viewport_height;
    if (natural_content_height > static_motion_limit) {
        static_motion_limit = natural_content_height;
    }
    int static_motion_maximum = layout_clamp_coordinate(
        (int64_t) viewport_height * 4);
    if (static_motion_limit > static_motion_maximum) {
        static_motion_limit = static_motion_maximum;
    }
    bool root_box = document_node_is_tag(node, LXB_TAG_HTML)
        || document_node_is_tag(node, LXB_TAG_BODY);
    bool saturated_subtree =
        painted_content_bottom >= LAYOUT_COORDINATE_LIMIT;
    int contained_height = synthetic_motion_scene
        ? static_motion_limit : scene_limit;
    int cap = layout_add_coordinate(outer_y, contained_height);
    if (root_box
        && context->layout->performance.coordinate_containments != 0u) {
        /* Recover the last coherently paintable static state around the
           first contained scene. Ignore giant retained backdrop/spacer
           commands, but preserve ordinary text, controls, and images
           immediately around that scene so Bottom remains useful. */
        int useful_cap = layout_add_coordinate(outer_y, viewport_height);
        int useful_limit = layout_add_coordinate(
            context->layout->performance.first_coordinate_clamp_y,
            static_motion_maximum);
        for (size_t i = node_command_start;
             i < context->layout->count; i++) {
            const DrawCommand *command = &context->layout->commands[i];
            if (command->height > static_motion_maximum) continue;
            int command_bottom = layout_add_coordinate(
                command->y, command->height);
            if (command_bottom < LAYOUT_COORDINATE_LIMIT
                && command_bottom <= useful_limit
                && command_bottom > useful_cap) {
                useful_cap = command_bottom;
            }
        }
        cap = useful_cap;
    } else if (saturated_subtree
        && content_bottom < LAYOUT_COORDINATE_LIMIT) {
        /* Flow has already incorporated each contained child's used
           height. Prefer that truthful edge over stale, pre-clip paint
           coordinates retained inside an unsupported scroll scene. This
           also prevents every ancestor from re-expanding the same scene. */
        int minimum_flow_cap = layout_add_coordinate(
            outer_y, viewport_height);
        cap = content_bottom > minimum_flow_cap
            ? content_bottom : minimum_flow_cap;
    }
    if (cap < content_bottom || cap < painted_content_bottom) {
        if (context->layout->performance.coordinate_containments == 0u)
            context->layout->performance.first_coordinate_clamp_y = outer_y;
        context->layout->performance.coordinate_containments++;
        if (painted_content_bottom >= LAYOUT_COORDINATE_LIMIT)
            context->layout->performance.coordinate_clamps++;
        *content_bottom_io = cap;
        *painted_content_bottom_io = cap;
        line->y = layout_subtract_coordinate(
            layout_subtract_coordinate(cap, style->padding.bottom),
            content_border_bottom);
        return true;
    }
    return false;
}

/* The upright rectangle around one seen through a matrix about (x, y). */
static void layout_turn_bounds(int *left, int *top, int *width, int *height,
                               float x, float y, const float turn[4])
{
    float half_x = (float) *width / 2.0f, half_y = (float) *height / 2.0f;
    float dx = (float) *left + half_x - x, dy = (float) *top + half_y - y;
    float reach_x = fabsf(turn[0]) * half_x + fabsf(turn[2]) * half_y;
    float reach_y = fabsf(turn[1]) * half_x + fabsf(turn[3]) * half_y;
    x += dx * turn[0] + dy * turn[2];
    y += dx * turn[1] + dy * turn[3];
    if (!(fabsf(x) + reach_x < 1e9f && fabsf(y) + reach_y < 1e9f)) return;
    /* A rounding error is no further pixel. */
    *left = (int) floorf(x - reach_x + 0.01f);
    *top = (int) floorf(y - reach_y + 0.01f);
    *width = (int) ceilf(x + reach_x - 0.01f) - *left;
    *height = (int) ceilf(y + reach_y - 0.01f) - *top;
}

/* What a transform has besides one scale, quarter turns and a mirror. What
   is read and pressed is the upright bounds of each turned box, without
   changing offsetWidth. */
static TILEFINCH_OUT_OF_LINE void layout_turn_box(
    LayoutContext *context, lxb_dom_node_t *node, const float turn[4],
    int origin_x_twice, int origin_y_twice, size_t command_start,
    size_t link_start, size_t control_start, size_t node_box_start)
{
    LayoutDocument *layout = context->layout;
    layout_turn_command_span(layout, command_start, layout->count,
                             origin_x_twice, origin_y_twice, turn);
    float x = (float) origin_x_twice / 2.0f, y = (float) origin_y_twice / 2.0f;
    for (size_t i = link_start; i < layout->link_count; i++) {
        LinkRegion *link = &layout->links[i];
        layout_turn_bounds(&link->x, &link->y, &link->width, &link->height,
                           x, y, turn);
    }
    for (size_t i = control_start; i < layout->control_count; i++) {
        ControlRegion *control = &layout->controls[i];
        layout_turn_bounds(&control->x, &control->y, &control->width,
                           &control->height, x, y, turn);
    }
    LayoutInlineFragments *fragments = layout->inline_fragments;
    for (size_t i = fragments == NULL ? 0 : fragments->count; i-- != 0;) {
        LayoutInlineFragment *f = &fragments->entries[i];
        if (f->command < command_start) break;
        if (layout_node_within(f->node, node))
            layout_turn_bounds(&f->x, &f->y, &f->width, &f->height, x, y,
                               turn);
    }
    for (size_t i = node_box_start; i < layout->node_box_count; i++) {
        LayoutNodeBox *box = &layout->node_boxes[i];
        if (!layout_node_within(box->node, node)
            || box->command_start < command_start
            || box->command_end > layout->count) continue;
        LayoutNodeBox turned = *box;
        layout_turn_bounds(&turned.x, &turned.y, &turned.width, &turned.height,
                           x, y, turn);
        layout_record_box_transform(layout, box, turned.x, turned.y);
        layout_turn_box_clip(layout, i, &turned, x, y, turn);
        box->x = turned.x;
        box->y = turned.y;
        box->width = turned.width;
        box->height = turned.height;
    }
}

/* A box's transform: scale and rotation about its origin, then translation,
   applied to everything the box emitted. */
__attribute__((noinline))
void layout_apply_box_transform(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int outer_x, int outer_y, int outer_width, int border_height,
    size_t node_command_start, size_t node_link_start,
    size_t node_control_start, size_t node_box_start)
{
    int origin_x_twice = 0, origin_y_twice = 0;
    layout_transform_origin_twice(
        context->sheet, style, outer_x, outer_y,
        outer_width, border_height,
        &origin_x_twice, &origin_y_twice);
    if (style->transform_mirrored)
        layout_mirror_range(context->layout, node_command_start,
                            node_link_start, node_control_start,
                            node_box_start, origin_x_twice, node);
    layout_scale_range(context->layout, node_command_start, node_link_start,
                node_control_start, node_box_start,
                origin_x_twice, origin_y_twice,
                style->transform_scale_q14, node);
    layout_rotate_range_quadrants(
        context->layout, node_command_start, node_link_start,
        node_control_start, node_box_start,
        origin_x_twice, origin_y_twice,
        style->individual_rotate_quadrants, node);
    const float *turn = style_transform_turn(context->sheet, style);
    if (turn != NULL)
        layout_turn_box(context, node, turn, origin_x_twice, origin_y_twice,
                        node_command_start, node_link_start,
                        node_control_start, node_box_start);
    int dx, dy;
    style_transform_resolve_translation(context->sheet, style,
        outer_width, border_height, &dx, &dy);
    layout_translate_range(context->layout, node_command_start, node_link_start,
                    node_control_start, node_box_start, dx, dy,
                    "transform", node);
}

/* An authored start or value attribute: absent (0; also empty or 16 bytes
   or longer), present but not a number (1), or a number (2) in *out,
   saturated to the int range (strtol's long is wider than int on the
   host). */
static int layout_list_integer_attribute(const lxb_dom_node_t *node,
                                         const char *name, int *out)
{
    size_t length = 0;
    const char *text = document_attribute(
        (lxb_dom_node_t *) node, name, &length);
    if (text == NULL || length == 0 || length >= 16) return 0;
    char value[16];
    memcpy(value, text, length);
    value[length] = '\0';
    char *end = NULL;
    long parsed = strtol(value, &end, 10);
    if (end == value) return 1;
    *out = parsed > INT_MAX ? INT_MAX : parsed < INT_MIN ? INT_MIN
        : (int) parsed;
    return 2;
}

bool layout_node_is_list(const lxb_dom_node_t *node)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->ns == LXB_NS_HTML
        && (node->local_name == LXB_TAG_OL || node->local_name == LXB_TAG_UL
            || node->local_name == LXB_TAG_MENU
            || node->local_name == LXB_TAG_DIR);
}

/* The ordinal of a list's <li> child: an <ol>'s start (or, reversed, its
   item count) or 1, counted up (down) per item, an item's value restarting
   the count. Items are numbered in order during a build, so this counts on
   from the <li> numbered last when `node` follows it in the same list. The
   count saturates at the int range instead of overflowing. */
int layout_list_item_ordinal(LayoutContext *context,
                             const lxb_dom_node_t *node)
{
    const lxb_dom_node_t *list = node->parent;
    bool ordered = list->local_name == LXB_TAG_OL;
    /* A boolean attribute: present with or without a value. */
    bool reversed = ordered && lxb_dom_element_has_attribute(
        lxb_dom_interface_element((lxb_dom_node_t *) list),
        (const lxb_char_t *) "reversed", 8);
    LayoutPerformance *performance = &context->layout->performance;
    /* Most recently numbered list first: an outer list's next item comes
       right after the lists nested in its previous item. */
    size_t slot = 0;
    while (slot < LAYOUT_LIST_MARKER_MEMO
           && context->list_markers[slot].list != list) slot++;
    __typeof__(context->list_markers[0]) entry = {.list = list};
    if (slot == LAYOUT_LIST_MARKER_MEMO) slot--;
    else entry = context->list_markers[slot];
    memmove(&context->list_markers[1], &context->list_markers[0],
            slot * sizeof(context->list_markers[0]));
    context->list_markers[0] = entry;
    __typeof__(&context->list_markers[0]) memo = &context->list_markers[0];
    if (memo->item == node) return memo->ordinal;
    int next = 1;
    const lxb_dom_node_t *from = list->first_child;
    if (memo->item != NULL) {
        /* Only a later sibling continues; anything else starts over. */
        const lxb_dom_node_t *at = memo->item->next;
        while (at != NULL && at != node) {
            performance->list_marker_steps++;
            at = at->next;
        }
        if (at == node) {
            from = memo->item->next;
            next = reversed
                ? (memo->ordinal == INT_MIN ? INT_MIN : memo->ordinal - 1)
                : (memo->ordinal == INT_MAX ? INT_MAX : memo->ordinal + 1);
        }
    }
    if (ordered && from == list->first_child
        && layout_list_integer_attribute(list, "start", &next) == 0
        && reversed) {
        if (!memo->counted) {
            int count = 0;
            for (const lxb_dom_node_t *child = list->first_child;
                 child != NULL; child = child->next) {
                performance->list_marker_steps++;
                if (child->type == LXB_DOM_NODE_TYPE_ELEMENT
                    && document_node_is_tag(
                           (lxb_dom_node_t *) child, LXB_TAG_LI)
                    && count != INT_MAX) count++;
            }
            memo->count = count;
            memo->counted = true;
        }
        next = memo->count;
    }
    for (const lxb_dom_node_t *child = from; child != NULL;
         child = child->next) {
        performance->list_marker_steps++;
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT
            || !document_node_is_tag((lxb_dom_node_t *) child, LXB_TAG_LI))
            continue;
        (void) layout_list_integer_attribute(child, "value", &next);
        if (child == node) {
            memo->item = node;
            memo->ordinal = next;
            return next;
        }
        next = reversed ? (next == INT_MIN ? INT_MIN : next - 1)
            : (next == INT_MAX ? INT_MAX : next + 1);
    }
    /* A list-item box that is not an <li> child counts as the first. */
    return 1;
}

static bool layout_block_is_form_control(const lxb_dom_node_t *node)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->ns == LXB_NS_HTML
        && (node->local_name == LXB_TAG_BUTTON
            || node->local_name == LXB_TAG_INPUT
            || node->local_name == LXB_TAG_SELECT
            || node->local_name == LXB_TAG_TEXTAREA);
}

/* What a <details> without a <summary> is opened by. */
__attribute__((noinline))
static bool layout_details_label(LayoutContext *context, lxb_dom_node_t *node,
                                 const ComputedStyle *style, LineState *line)
{
    ComputedStyle label = *style;
    label.list_style_inside = true;
    int x = line->x, y = line->y;
    if (!layout_disclosure_marker(context, node, &label,
            lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
                (const lxb_char_t *) "open", 4), line)
        || !flow_text(context, line, "Details", 7u, style, NULL, 0, NULL))
        return false;
    layout_flush_line(line);
    return layout_add_control(context->layout, x, y, line->right - x,
                              line->y - y, CONTROL_BUTTON, node,
                              style->pointer_events_none);
}

/* The ::marker of a display:list-item block: its ordinal from the list's
   start, reversed and value attributes, its text, and its outside or inside
   placement on the first line. *OWN_HEIGHT is the least height an item gets
   whose marker shares the line of the block it starts with. Cold: the caller
   admits only list items. */
__attribute__((noinline))
static bool layout_block_list_marker(LayoutContext *context,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *style,
                                     LineState *line, int content_x,
                                     int *own_height)
{
    /* Holds the size and color its ::marker rules give the text. */
    ComputedStyle marker_style = *style;
    ListStyleType marker_type;
    size_t marker_length = 0;
    const ImageResource *picture = NULL;
    const char *marker = layout_list_marker(
        context, node, &marker_style, &marker_type, &marker_length, &picture);
    if (marker_type == LIST_STYLE_NONE) return true;
    if (marker_type == LIST_STYLE_DISCLOSURE_CLOSED
        || marker_type == LIST_STYLE_DISCLOSURE_OPEN)
        return layout_disclosure_marker(context, node, &marker_style,
            marker_type == LIST_STYLE_DISCLOSURE_OPEN, line);
    size_t marker_command = context->layout->count;
    size_t marker_link = context->layout->link_count;
    size_t marker_control = context->layout->control_count;
    size_t marker_node_box = context->layout->node_box_count;
    if (picture != NULL ? !flow_marker_picture(context, line, style, picture)
        : marker_length != 0
          && !flow_text(context, line, marker, marker_length,
                        &marker_style, NULL, 0, NULL)) return false;
    int marker_width = line->x - content_x;
    int marker_gap = picture != NULL ? LAYOUT_MARKER_PICTURE_GAP : 0;
    if (marker_length != 0 && marker_type != LIST_STYLE_NAMED) {
        /* The bullet is centered in its glyph; put it where the browsers'
           drawn one lies: a fixed distance from the text outside, a whole
           em before it inside. */
        int size = 0, offset = layout_list_symbol_offset(context, style,
                                                         &size);
        int bearing = (marker_width - size) / 2;
        if (!style->list_style_inside) {
            marker_gap = offset + bearing - marker_width;
        } else {
            layout_translate_range(context->layout, marker_command,
                marker_link, marker_control, marker_node_box, -bearing - 1,
                0, "list-marker", node);
            marker_gap = size - 1 - marker_width
                + computed_style_font_size_fixed(style) / 64;
        }
    }
    if (!style->list_style_inside) {
        layout_translate_range(context->layout, marker_command,
                        marker_link, marker_control, marker_node_box,
                        -(marker_width + marker_gap), 0, "list-marker",
                        node);
        line_cursor_set(line, content_x);
        if (marker_width != 0
            && layout_block_list_item_starts_with_block(context, node, style)) {
            /* An outside marker shares the first line of that block, and
               its margin still collapses through the item. Only an item
               without a line there is as high as the marker's. Inline list
               content keeps the marker's ordinary strut. */
            *own_height = line->line_height;
            line->line_height = 0;
            line->line_height_fixed = 0;
            line->has_text_character = false;
            line->y_fixed_valid = false;
        }
    } else if (marker_width != 0) {
        line_cursor_set(line, line->x + marker_gap);
    }
    layout_line_marker(line, marker_command, !style->list_style_inside,
                       marker_width + marker_gap);
    line->pending_space = false;
    return true;
}

typedef enum {
    LAYOUT_BLOCK_POSITIONED_FAILED,
    LAYOUT_BLOCK_POSITIONED_IN_FLOW,
    /* Moved to its inset position; it does not advance the flow. */
    LAYOUT_BLOCK_POSITIONED_OUT_OF_FLOW
} LayoutBlockPositionedResult;

/* The self alignment of a box between two insets that does not fill them
   (CSS Box Alignment 6.1.2). */
static bool positioned_self_aligned(AlignSelf align)
{
    return align != ALIGN_SELF_AUTO && align != ALIGN_SELF_STRETCH;
}

static int positioned_axis(
    int fallback, int containing, int size, bool has_start, bool has_end,
    int start, int end, int start_margin, int end_margin,
    bool start_auto, bool end_auto, bool horizontal, bool rtl,
    AlignSelf align)
{
    if (!has_start && !has_end) return fallback;
    if (has_start && has_end && (start_auto || end_auto)) {
        int free = containing - size - start - end - start_margin - end_margin;
        if (start_auto) {
            if (end_auto && horizontal && free < 0) {
                if (!rtl) free = 0;
            } else if (end_auto) {
                free /= 2;
            }
            start_margin += free;
        }
        return layout_add_coordinate(start, start_margin);
    }
    if (has_start && has_end && positioned_self_aligned(align)) {
        int free = containing - size - start - end - start_margin - end_margin;
        if (align == ALIGN_SELF_CENTER) free = free > 0 ? free / 2 : 0;
        else if ((align == ALIGN_SELF_END) == rtl || free < 0) free = 0;
        return layout_add_coordinate(layout_add_coordinate(start, start_margin),
                                     free);
    }
    if (has_start && (!has_end || !rtl))
        return layout_add_coordinate(start, start_margin);
    return containing - size - end - end_margin;
}

__attribute__((noinline))
bool layout_block_draws_itself(const lxb_dom_node_t *node)
{
    if (node->ns != LXB_NS_HTML) return true;
    switch (node->local_name) {
    case LXB_TAG_IMG: case LXB_TAG_VIDEO: case LXB_TAG_AUDIO:
    case LXB_TAG_CANVAS: case LXB_TAG_IFRAME: case LXB_TAG_OBJECT:
    case LXB_TAG_EMBED: case LXB_TAG_PROGRESS: case LXB_TAG_METER:
    case LXB_TAG_INPUT: case LXB_TAG_SELECT: case LXB_TAG_TEXTAREA:
        return true;
    default:
        return false;
    }
}

/* The shrink-to-fit width of an absolutely positioned box. The ordinary
   intrinsic helper deliberately ignores out-of-flow roots, so this uses the
   bounded root-inclusive variant, which keeps positioned descendants
   excluded. `taken` is what the insets, or the automatic position, leave out
   of the containing block (CSS 2.1 10.3.7). */
__attribute__((noinline))
static int layout_block_shrink_positioned(LayoutContext *context,
    lxb_dom_node_t *node, const ComputedStyle *parent,
    const ComputedStyle *style, int sizing_width, int outer_width, int taken)
{
    int extra = layout_own_margin_extra(context, node, parent, style)
        - (sizing_width - outer_width);
    int intrinsic = layout_add_coordinate(extra, intrinsic_positioned_width(
        context, node, parent,
        taken < 0 ? layout_subtract_coordinate(sizing_width, taken)
                  : sizing_width));
    outer_width = layout_subtract_coordinate(outer_width, taken);
    if (outer_width < 0) outer_width = 0;
    if (intrinsic >= outer_width) {
        /* The available width, but no less than the content can take. */
        int minimum = intrinsic_min_text_width_ignoring_own_width(
            context, node, parent, LAYOUT_COORDINATE_LIMIT);
        if (minimum >= LAYOUT_COORDINATE_LIMIT) return outer_width;
        minimum += extra;
        return minimum > outer_width ? minimum : outer_width;
    }
    return intrinsic > 0 ? intrinsic : 0;
}

/* Optional, like the grid rows: a forgotten box keeps its first place. */
__attribute__((noinline))
static void layout_note_inset_anchored(LayoutContext *context,
    lxb_dom_node_t *node, const ComputedStyle *style,
    const lxb_dom_node_t *containing_node)
{
    LayoutInsetAnchored note = {
        .node = node, .containing_node = containing_node,
        .bottom = style->bottom,
        .percent = (style->inset_percent_mask & STYLE_INSET_BOTTOM_PERCENT) != 0,
        .from_bottom = !style->has_top && style->has_bottom
            && containing_node != NULL,
        .fixed_x = style->has_left || style->has_right,
        .fixed_y = style->has_top || style->has_bottom
    };
    if (!note.from_bottom && (document_flat_parent(node) == containing_node
                              || !(note.fixed_x || note.fixed_y))) return;
    /* A box laid out again (a measurement, an anchor fallback) is one. */
    for (size_t i = context->inset_anchored_count; i-- != 0;) {
        if (context->inset_anchored[i].node != node) continue;
        context->inset_anchored[i] = note;
        return;
    }
    if (context->inset_anchored_count == context->inset_anchored_capacity) {
        size_t capacity = context->inset_anchored_capacity == 0
            ? 8u : context->inset_anchored_capacity * 2u;
        if (capacity > LAYOUT_INSET_ANCHORED_LIMIT) {
            /* Boxes are moved soon after they are laid out. */
            context->inset_anchored_count /= 2u;
            context->inset_anchored_dropped += context->inset_anchored_count;
            memmove(context->inset_anchored,
                    context->inset_anchored + context->inset_anchored_count,
                    context->inset_anchored_count
                        * sizeof(*context->inset_anchored));
        } else {
            LayoutInsetAnchored *grown = budget_realloc(
                context->layout->budget, context->inset_anchored,
                capacity * sizeof(*grown));
            if (grown == NULL) return;
            context->inset_anchored = grown;
            context->inset_anchored_capacity = capacity;
        }
    }
    context->inset_anchored[context->inset_anchored_count++] = note;
}

/* Final placement of an absolutely positioned, relative, sticky or fixed
   box once its size is known: inset translation, the provisional-bottom
   fix-up, and sticky and fixed range registration. */
__attribute__((noinline))
static LayoutBlockPositionedResult layout_block_finalize_positioned(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const PositionedBox *positioned_box, int outer_x, int outer_y,
    int outer_width, int border_height, int content_bottom,
    int positioning_height, int resolved_left, int resolved_right,
    int resolved_top, int resolved_bottom, bool fixed_captured,
    size_t node_command_start, size_t node_link_start,
    size_t node_control_start, size_t node_box_start)
{
    if (style->out_of_flow || style->fixed_position) {
        const LayoutAnchorActive *anchor =
            layout_anchor_active_for(context, node);
        bool viewport_fixed = style->fixed_position && !fixed_captured
            && !(anchor != NULL && anchor->suppress_fixed);
        int cb_x = fixed_captured ? positioned_box->fixed_x
            : viewport_fixed ? 0 : positioned_box->x;
        int cb_y = fixed_captured ? positioned_box->fixed_y
            : viewport_fixed ? 0 : positioned_box->y;
        int cb_width = fixed_captured ? positioned_box->fixed_width
            : viewport_fixed ? context->layout->width : positioned_box->width;
        int anchor_imcb_h = positioning_height;
        if (anchor != NULL) {
            cb_x = anchor->imcb_x;
            cb_y = anchor->imcb_y;
            cb_width = anchor->imcb_w;
            anchor_imcb_h = anchor->imcb_h;
        }
        bool rtl = fixed_captured ? positioned_box->fixed_direction_rtl
            : positioned_box->direction_rtl;
        int target_x = cb_x + positioned_axis(
            outer_x - cb_x, cb_width, outer_width,
            style->has_left, style->has_right, resolved_left, resolved_right,
            style->margin.left, style->margin.right,
            style->margin_left_auto, style->margin_right_auto, true, rtl,
            computed_style_justify_self(style));
        int target_y = cb_y + positioned_axis(
            outer_y - cb_y, anchor_imcb_h, border_height,
            style->has_top, style->has_bottom, resolved_top, resolved_bottom,
            style->margin.top, style->margin.bottom,
            style->margin_top_auto, style->margin_bottom_auto, false, false,
            style->align_self);
        if (anchor != NULL) {
            layout_anchor_adjust_positioned_axes(
                anchor, style, cb_x, cb_y, cb_width, anchor_imcb_h,
                outer_width, border_height, resolved_left, resolved_right,
                resolved_top, resolved_bottom, &target_x, &target_y);
        }
        /* A viewport-fixed box is pinned by its fixed range, which one that
           paints nothing does not get: place it at its insets now and note
           it, so script geometry keeps it there at every scroll. */
        bool fixed_has_commands = node_command_start < context->layout->count;
        layout_translate_range(context->layout, node_command_start,
            node_link_start, node_control_start, node_box_start,
            target_x - outer_x,
            (viewport_fixed && fixed_has_commands) ? 0 : target_y - outer_y,
            viewport_fixed ? "fixed" : "out-of-flow", node);
        if (viewport_fixed && !fixed_has_commands) {
            LayoutDocument *layout = context->layout;
            size_t at = 0;
            while (at < layout->empty_fixed_count
                   && layout->empty_fixed_nodes[at] != node) at++;
            if (at == layout->empty_fixed_count
                && at < LAYOUT_EMPTY_FIXED_LIMIT)
                layout->empty_fixed_nodes[layout->empty_fixed_count++] = node;
        }
        if (viewport_fixed) {
            /* `bottom` alone pins the box to the viewport's bottom edge.
               In a position-area cell or under an anchor alignment the
               inset is from the cell's edge and the box is where the
               anchor put it. */
            bool from_bottom = style->has_bottom && !style->has_top
                && !(anchor != NULL
                     && (anchor->area_mode || anchor->align_y != 0));
            int inset = from_bottom ? resolved_bottom + style->margin.bottom : target_y;
            if (!add_fixed_range(context->layout, node_command_start,
                    context->layout->count, node_link_start, context->layout->link_count,
                    node_control_start, context->layout->control_count, outer_y,
                    content_bottom - outer_y, inset, from_bottom))
                return LAYOUT_BLOCK_POSITIONED_FAILED;
            layout_fixed_range_set_owner(
                context->layout, node_command_start, node, node_box_start,
                anchor != NULL || style->has_left || style->has_right,
                anchor != NULL || style->has_top || style->has_bottom);
            return LAYOUT_BLOCK_POSITIONED_OUT_OF_FLOW;
        }
        bool provisional_bottom = !fixed_captured && !style->has_top
            && style->has_bottom && (!positioned_box_height_known(positioned_box)
                                  || positioned_box->height_provisional)
                && positioned_box->node != NULL
                && positioned_box->node != node;
        if (!style->fixed_position && anchor == NULL)
            layout_note_inset_anchored(context, node, style,
                                        positioned_box->node);
        /* CSS 2.1 10.6.4: `bottom` refers to the containing block's final
           padding box. An auto-height block's bottom is not known yet;
           use the provisional bound above and correct it when the block
           finishes, including growth beyond an authored minimum height. */
        if (provisional_bottom
            && context->bottom_fixup_count < LAYOUT_BOTTOM_FIXUP_LIMIT
            && layout_list_reserve(context, &context->bottom_fixups,
                                   &context->bottom_fixup_capacity,
                                   context->bottom_fixup_count,
                                   sizeof(*context->bottom_fixups))) {
            size_t at = context->bottom_fixup_count++;
            context->bottom_fixups[at].node = node;
            context->bottom_fixups[at].containing_node = positioned_box->node;
            context->bottom_fixups[at].assumed_bottom =
                layout_add_coordinate(positioned_box->y, positioning_height);
        }
        return LAYOUT_BLOCK_POSITIONED_OUT_OF_FLOW;
    }
    if (style->relative_position) {
        int dx = style->has_left ? resolved_left
                 : (style->has_right ? -resolved_right : 0);
        int dy = style->has_top ? resolved_top
                 : (style->has_bottom ? -resolved_bottom : 0);
        layout_translate_range(context->layout, node_command_start, node_link_start,
                        node_control_start, node_box_start,
                        dx, dy, "relative", node);
    }
    /* Auto insets do not pull the box to an edge of its scrollport. */
    if (style->sticky_position
        && (style->has_top || style->has_bottom || style->has_left
            || style->has_right)) {
        /* A transform moves the stuck box; it does not move where the box
           sticks. */
        const LayoutNodeBox *box = style->has_transform ? NULL
            : layout_box_for_node(context->layout, node);
        LayoutNodeBox plain = {
            .x = outer_x, .y = outer_y, .width = outer_width,
            .height = border_height
        };
        if (box == NULL) box = &plain;
        StickyRange range = {
            .command_start = node_command_start,
            .command_end = context->layout->count,
            .node = node,
            .origin_x = box->x, .origin_y = box->y,
            .right_x = layout_add_coordinate(box->x, box->width),
            .bottom_y = layout_add_coordinate(box->y, box->height),
            .top = style->has_top ? style->top : INT_MAX,
            .bottom_inset = style->has_bottom ? style->bottom : INT_MAX,
            .left = style->has_left ? style->left : INT_MAX,
            .right_inset = style->has_right ? style->right : INT_MAX,
            .percent_mask = style->inset_percent_mask,
            .maximum_offset = style->margin.bottom,
            .minimum_offset = style->margin.top,
            .maximum_x = style->margin.right,
            .minimum_x = style->margin.left
        };
        if (!layout_add_sticky_range(context->layout, &range))
            return LAYOUT_BLOCK_POSITIONED_FAILED;
    }
    return LAYOUT_BLOCK_POSITIONED_IN_FLOW;
}

/* A column flex container's in-flow item count, growing-item count, and
   its single trailing growing item (followed only by provably empty
   items), if any. Out of line: the 1 KiB FlatItem it iterates with must not
   sit in the recursive layout_block_impl frame. */
__attribute__((noinline))
static void layout_block_count_column_items(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const FlexOrderPlan *column_order, size_t *in_flow_count,
    size_t *growing_count, lxb_dom_node_t **growing_tail)
{
    size_t column_in_flow_count = 0;
    size_t column_growing_count = 0;
    lxb_dom_node_t *column_growing_tail = NULL;
    FlexItemIterator count_iterator;
    FlatItem count_item;
    flex_iterator_init(
        &count_iterator, context, node, style, column_order);
    while (flex_iterator_next(&count_iterator, &count_item)) {
        if (!count_item.style.out_of_flow
            && !count_item.style.fixed_position) {
            column_in_flow_count++;
            if (count_item.style.flex_grow > 0) {
                column_growing_count++;
                column_growing_tail = count_item.generated_pseudo
                    == PSEUDO_NONE ? count_item.node : NULL;
            } else if (column_growing_tail != NULL
                && !column_item_definitely_empty(context, &count_item, true)) {
                column_growing_tail = NULL;
            }
        }
    }
    *in_flow_count = column_in_flow_count;
    *growing_count = column_growing_count;
    *growing_tail = column_growing_tail;
}

/* The in-flow child phase of block layout, between the box's own sizing
   and its height and paint finalization: column-flex and table-group
   ordering, every in-flow, floated and out-of-flow child, ::after, multicol
   redistribution, float containment, the natural and max-height-clamped
   content height, trailing-margin collapse, button content centering and
   column-flex main-axis distribution. The flex-row and grid sections have
   already run when this is entered. */
typedef struct LayoutBlockFlowState {
    lxb_dom_node_t *node;
    ComputedStyle *style;
    const PositionedBox *positioned_box;
    LayoutBlockScratch *scratch;
    LineState *line;
    PositionedBox *descendant_positioned_box;
    const MulticolumnLayout *multicolumn;
    const GeneratedPseudoFlow *after_pseudo_flow;
    TableTracks *own_table_tracks;
    int content_x;
    int content_width;
    int containing_height;
    int child_containing_height;
    int declared_content_height;
    int outer_y;
    int content_border_top;
    int content_border_bottom;
    size_t node_box_start;
    size_t node_link_start;
    size_t node_control_start;
    size_t scroll_command_start;
    bool definite_height;
    bool column_minimum_height;
    bool clamped_vertical_box;
    bool flex_container;
    bool flex_row;
    bool grid;
    bool replaced_content;
    bool margin_collapse_context;
    bool contains_floats;
    bool after_flex_item;
    /* In and out. */
    CollapsedMargin trailing_margin;
    bool first_flow_content;
    int flow_bottom_margin;
    /* Out, on success. */
    int natural_content_height;
    /* The margin after the content, which a scroll container scrolls to. */
    int scrolled_end_margin;
    bool after_pseudo_flowed_inline;
    LayoutStaticPosition after_static;
} LayoutBlockFlowState;

/* Resolve definite bases up front so descendants receive their final height
   on the first layout. Auto bases that require a real content measurement
   keep the streaming path instead of laying the whole column out twice. */
__attribute__((noinline))
static bool prepare_column_main(LayoutContext *context, LayoutBlockFlowState *flow,
                               FlexOrderPlan *order, size_t count, bool simple_auto)
{
    if ((!flow->definite_height && !flow->column_minimum_height)
        || flow->style->flex_wrap ||
        count == 0 || count > FLEX_MAIN_LIMIT) return false;
    const int height = flow->declared_content_height, width = flow->content_width;
    /* A min-height can supply free space, but isn't an authored height
       against which a percentage flex basis or height can resolve. */
    const int basis_height = flow->definite_height ? height : 0;
    simple_auto = simple_auto && flow->first_flow_content
        && flow->style->flex_direction == FLEX_COLUMN
        && computed_style_writing_mode(flow->style) == STYLE_WRITING_HORIZONTAL_TB;
    FlexMainItem *items = budget_malloc_category(order->budget,
        BUDGET_CATEGORY_LAYOUT, count * sizeof(*items));
    if (!items) return false;
    FlexItemIterator it;
    FlatItem item;
    size_t i = 0;
    flex_iterator_init(&it, context, flow->node, flow->style, order);
    while (i < count && flex_iterator_next(&it, &item)) {
        ComputedStyle *s = &item.style;
        if (s->out_of_flow || s->fixed_position) continue;
        bool virtual_item = item.anonymous_text || item.generated_pseudo != PSEUDO_NONE;
        bool empty = !virtual_item && column_item_definitely_empty(context, &item, false);
        bool scrollable = s->overflow_y_scroll && !s->overflow_y_clip_only;
        int basis = 0;
        bool measured = false;
        if (!basis_height && (s->flex_basis_percent || s->height_percent
                              || s->min_height_percent || s->max_height_percent))
            break;
        /* Content-keyword bases (sentinels at the top of the length range)
           need a content measurement: keep the streaming path. */
        if (s->has_flex_basis && s->flex_basis >= STYLE_LENGTH_FIT_CONTENT) break;
        if (item.generated_pseudo != PSEUDO_NONE) {
            /* It keeps its own height unless it grows. */
            if (s->flex_grow != 0 || s->generated_text_length != 0
                || s->has_flex_basis || !s->min_height_auto
                || s->max_height != STYLE_LENGTH_NONE) break;
            basis = style_content_height(context->sheet, s, width, basis_height);
            if (s->box_sizing_border_box) {
                resolve_padding(context->sheet, s, width);
                basis = layout_add_coordinate(basis, s->padding.top
                    + s->padding.bottom + s->border.top + s->border.bottom);
            }
            measured = true;
        } else if (virtual_item) {
            if (!simple_auto || !layout_simple_column_basis(context, &item, width, &basis))
                break;
            measured = true;
        } else if (s->has_flex_basis && s->flex_basis >= 0) {
            basis = resolve_declared_length(context->sheet, s->flex_basis,
                s->flex_basis_percent, basis_height);
        } else if (s->has_height && s->height != STYLE_LENGTH_NONE) {
            basis = layout_block_style_resolved_height(context->sheet, s, width, basis_height);
        } else if (!empty) {
            if (!simple_auto || !layout_simple_column_basis(context, &item, width, &basis))
                break;
            measured = true;
        }
        if (((s->min_height_auto && !scrollable)
             || s->min_height == STYLE_LENGTH_MIN_CONTENT)
            && !empty && !measured) break;
        resolve_padding(context->sheet, s, width);
        resolve_margin(context->sheet, s, width);
        int edge = s->padding.top + s->padding.bottom + s->border.top + s->border.bottom;
        int margin = s->margin.top + s->margin.bottom;
        int inner = s->box_sizing_border_box ? layout_subtract_coordinate(basis, edge) : basis;
        if (inner < 0) inner = 0;
        int box_offset = margin + (s->box_sizing_border_box ? 0 : edge);
        int minimum = resolve_declared_length(context->sheet, s->min_height,
            s->min_height_percent, height);
        if (measured && (virtual_item || s->min_height_auto)) minimum = basis;
        int maximum = LAYOUT_COORDINATE_LIMIT;
        if (s->max_height != STYLE_LENGTH_NONE) {
            int value;
            if (resolve_computed_length(context->sheet, s->max_height,
                    s->max_height_percent, height, &value))
                maximum = layout_add_coordinate(value, box_offset);
        }
        minimum = layout_add_coordinate(minimum, box_offset);
        if (minimum < edge + margin) minimum = edge + margin;
        items[i++] = (FlexMainItem) {
            .basis = layout_add_coordinate(inner, edge + margin), .inner = inner,
            .minimum = minimum, .maximum = maximum,
            .grow = s->flex_grow, .shrink = virtual_item ? 0 : s->flex_shrink
        };
    }
    if (i < count) {
        budget_free(order->budget, items);
        return false;
    }
    order->main_items = items;
    int gaps = layout_clamp_coordinate((int64_t) flow->style->row_gap * (count - 1u));
    int available = layout_subtract_coordinate(height, gaps);
    if (flow->column_minimum_height) {
        int64_t intrinsic = 0;
        for (size_t j = 0; j < count; j++)
            intrinsic += items[j].basis > items[j].minimum
                ? items[j].basis : items[j].minimum;
        /* An auto-height column can grow past its minimum; don't shrink
           children to fit an inactive constraint. */
        if (intrinsic > available) {
            order->main_items = NULL;
            budget_free(order->budget, items);
            return false;
        }
    }
    flex_resolve_main(items, count, available);
    return true;
}

__attribute__((noinline))
static void assign_planned_column_height(LayoutContext *context, FlatItem *item,
                                         int width, int outer_height)
{
    ComputedStyle *s = &item->style;
    resolve_padding(context->sheet, s, width);
    int height = outer_height - s->margin.top - s->margin.bottom;
    if (!s->box_sizing_border_box)
        height -= s->padding.top + s->padding.bottom + s->border.top + s->border.bottom;
    context->assigned_flex_node = item->node;
    context->assigned_flex_minimum = false;
    context->assigned_flex_height = height > 0 ? height : -2;
}

/* In a definite column, `item` (number `index` of `count`) declares more
   height than the others leave. Its descendants resolve against the height it
   shrinks to, so that has to be known before they are laid out: assigns it,
   as a floor when the item's own content may keep it taller. Only when the
   item alone can shrink, and by measuring the items after it. */
__attribute__((noinline))
static void assign_shrunk_column_height(LayoutContext *context,
    const LayoutBlockFlowState *flow, const FlexOrderPlan *order,
    const FlatItem *item, size_t index, size_t count, int y, int used)
{
    const ComputedStyle *s = &item->style;
    int width = flow->content_width, height = flow->declared_content_height;
    int available = layout_subtract_coordinate(height, layout_clamp_coordinate(
        (int64_t) flow->style->row_gap * (int64_t) (count - 1u)));
    ComputedStyle *sized = budget_malloc_category(context->layout->budget,
        BUDGET_CATEGORY_LAYOUT, sizeof(*sized) + sizeof(FlexItemIterator)
            + sizeof(FlatItem));
    if (sized == NULL) return;
    *sized = *s;
    resolve_padding(context->sheet, sized, width);
    int edge = sized->padding.top + sized->padding.bottom
        + sized->border.top + sized->border.bottom;
    int margin = s->margin.top + s->margin.bottom;
    int own = layout_add_coordinate(layout_block_style_resolved_height(
        context->sheet, sized, width, height),
        margin + (s->box_sizing_border_box ? 0 : edge));
    used -= layout_clamp_coordinate((int64_t) flow->style->row_gap
                                    * (int64_t) index);
    bool fits = own + used + (index + 1u < count) <= available;
    FlexItemIterator *iterator = (FlexItemIterator *) (sized + 1);
    FlatItem *other = (FlatItem *) (iterator + 1);
    size_t at = 0;
    if (!fits) flex_iterator_init(iterator, context, flow->node, flow->style,
                                  order);
    while (!fits && at < count && flex_iterator_next(iterator, other)) {
        const ComputedStyle *o = &other->style;
        if (o->out_of_flow || o->fixed_position) continue;
        if (at++ == index) continue;
        bool virtual_item = other->anonymous_text
            || other->generated_pseudo != PSEUDO_NONE;
        if (!virtual_item && o->flex_shrink != 0
            && (o->has_height || o->has_flex_basis || !o->min_height_auto
                || (o->overflow_y_scroll && !o->overflow_y_clip_only)))
            goto out;
        if (at <= index) continue;
        int measured = 0;
        if (other->generated_pseudo != PSEUDO_NONE)
            measured = layout_generated_item_height(context, other, width);
        else if (!layout_measure_block(context, other, flow->node,
                     flow->content_x, y, width, height,
                     flex_item_alignment(flow->style, o) == ALIGN_STRETCH
                         && !o->has_width,
                     flow->descendant_positioned_box, available, &measured))
            goto out;
        used = layout_add_coordinate(used, measured);
    }
    int assigned = available - used - margin
        - (s->box_sizing_border_box ? 0 : edge);
    if (!fits && assigned > 0
        && assigned + margin + (s->box_sizing_border_box ? 0 : edge) < own) {
        context->assigned_flex_node = item->node;
        context->assigned_flex_height = assigned;
        context->assigned_flex_minimum = s->min_height_auto
            && (!s->overflow_y_scroll || s->overflow_y_clip_only);
        context->assigned_flex_limit = own - margin
            - (s->box_sizing_border_box ? 0 : edge);
    }
out:
    budget_free(context->layout->budget, sized);
}

/* Where a shrunk item's content box ends: its automatic minimum is its
   content, though no more than the height it declares (Flexbox 4.5). */
__attribute__((noinline))
static int flex_limited_bottom(const LayoutContext *context,
                               const ComputedStyle *style, int bottom,
                               int content_top, int borders)
{
    int limit = context->assigned_flex_limit;
    if (style->box_sizing_border_box)
        limit -= borders + style->padding.top + style->padding.bottom;
    limit = layout_add_coordinate(content_top, limit > 0 ? limit : 0);
    return bottom < limit ? bottom : limit;
}

__attribute__((noinline))
static void align_column_item(LayoutContext *context, const LayoutBlockFlowState *flow,
                              const FlatItem *item, AlignItems alignment)
{
    LayoutNodeBox plain;
    const LayoutNodeBox *box = flex_item_flow_box(context, item, &plain);
    if (!box) return;
    int left = item->style.margin.left, right = item->style.margin.right;
    int free = flow->content_width - box->width - left - right;
    bool trailing = (alignment == ALIGN_END) != flex_column_from_right(flow->style);
    int target = flow->content_x + left
        + (alignment == ALIGN_CENTER ? free / 2 : trailing ? free : 0);
    int dx = target - box->x;
    if (dx) {
        trace_flex_translation(context, "column-cross", flow->node, item->node,
            alignment, flow->content_x, flow->content_width, box->x, box->width,
            target, dx);
        translate_flex_item(context, item, dx, 0);
    }
}

/* The first command of `node`, or of its first child with a box when it
   has none itself (display: contents), if before `anchor`. */
static size_t positioned_item_anchor(const LayoutDocument *layout,
                                     const lxb_dom_node_t *node,
                                     size_t anchor)
{
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box != NULL) return box->command_start < anchor
        ? box->command_start : anchor;
    for (const lxb_dom_node_t *child = node->first_child; child != NULL;
         child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        box = layout_box_for_node(layout, child);
        if (box != NULL && box->command_start < anchor)
            anchor = box->command_start;
    }
    return anchor;
}

/* The earliest first command among `from` and its later siblings
   (SIZE_MAX when none has a box), with its sibling in `scan->first`;
   `stop`: the first sibling with a box (they rise in tree order).
   Otherwise `scan->ordered` says whether they rise. */
static size_t positioned_paint_scan(LayoutContext *context,
    LayoutPositionedPaintScan *scan, const lxb_dom_node_t *from, bool stop)
{
    size_t least = SIZE_MAX, previous = 0;
    if (!stop) scan->ordered = true;
    scan->first = NULL;
    for (; from != NULL; from = from->next) {
        context->layout->performance.positioned_paint_visits++;
        size_t command = from->type != LXB_DOM_NODE_TYPE_ELEMENT ? SIZE_MAX
            : positioned_item_anchor(context->layout, from, SIZE_MAX);
        if (command == SIZE_MAX) continue;
        if (command < previous) scan->ordered = false;
        previous = command;
        if (command < least) {
            least = command;
            scan->first = from;
            if (stop) break;
        }
    }
    return least;
}

/* An out-of-flow flex or grid child is laid out after the in-flow items,
   but it paints among them in tree order: its commands [start, end) paint
   before those of the items after it (a ::before child: all of them).

   Only the in-flow items have boxes while the container's out-of-flow
   children are placed, in tree order, so the later sibling with the
   earliest command stays so until the next child passes it (`scan`): the
   siblings are walked about once for all the children. Past
   LAYOUT_DEFERRED_PAINT_LIMIT records the rest keep physical order. */
static size_t positioned_item_paint_anchor(LayoutContext *context,
    LayoutPositionedPaintScan *scan, const FlatItem *item)
{
    const lxb_dom_node_t *node = item->node;
    size_t least;
    if (item->generated_pseudo == PSEUDO_BEFORE) {
        LayoutPositionedPaintScan children = {0};
        least = positioned_paint_scan(context, &children, node->first_child,
                                      false);
    } else {
        const lxb_dom_node_t *at = scan->after == NULL
            || scan->after->parent != node->parent ? NULL : scan->after->next;
        bool passed = scan->first == node;
        for (; at != NULL && at != node; at = at->next) {
            context->layout->performance.positioned_paint_visits++;
            passed = passed || at == scan->first;
        }
        /* Not passed: the same sibling, its command again. */
        least = positioned_paint_scan(context, scan,
            at != NULL && !passed ? scan->first : node->next,
            at != NULL && (!passed || scan->ordered));
        scan->after = node;
    }
    return least;
}

__attribute__((noinline))
bool layout_record_positioned_item_paint(LayoutContext *context,
    LayoutPositionedPaintScan *scan, const FlatItem *item, size_t start)
{
    if (item->generated_pseudo == PSEUDO_AFTER
        || context->layout->count <= start
        || context->deferred_paint_count
               + context->positioned_height_job_count
           >= LAYOUT_DEFERRED_PAINT_LIMIT) return true;
    size_t least = positioned_item_paint_anchor(context, scan, item);
    return layout_record_deferred_paint(context,
        least < start ? least : start, start, context->layout->count,
        layout_deferred_sequence(context));
}

/* Queues such a child when its place waits for an anchor or, with `heights`,
   for its containing block's height. It paints among the items too. */
__attribute__((noinline))
LayoutPositionedDefer layout_defer_positioned_item(LayoutContext *context,
    LayoutPositionedPaintScan *scan, const FlatItem *item,
    const PositionedBox *box, int x, int y, int width, bool heights)
{
    size_t start = context->layout->count;
    size_t jobs = layout_anchor_job_count(context);
    bool anchored = context->sheet->has_anchor_rules
        && layout_anchor_should_defer(context, item->node, &item->style);
    if (anchored) {
        if (!layout_anchor_defer(context, item->node, &item->style,
                                 &item->parent_style, box, x, y))
            return LAYOUT_POSITIONED_DEFER_FAILED;
        /* Without room to wait it was placed at once. */
        if (layout_anchor_job_count(context) == jobs)
            return layout_record_positioned_item_paint(
                context, scan, item, start)
                ? LAYOUT_POSITIONED_DEFERRED : LAYOUT_POSITIONED_DEFER_FAILED;
    } else if ((!heights && box->inline_host == NULL)
               || !layout_defer_positioned_element(
                   context, item->node, &item->style, box, x, y, width)) {
        return LAYOUT_POSITIONED_IN_PLACE;
    }
    size_t at = positioned_item_paint_anchor(context, scan, item);
    if (at >= start) return LAYOUT_POSITIONED_DEFERRED;
    if (anchored) layout_anchor_place_last_job(context, at);
    else context->positioned_height_jobs[
             context->positioned_height_job_count - 1u].paint_anchor = at;
    return LAYOUT_POSITIONED_DEFERRED;
}

__attribute__((noinline))
static bool layout_positioned_flex_children(LayoutContext *context, const LayoutBlockFrame *frame,
                                            int content_y)
{
    const ComputedStyle *style = frame->style;
    lxb_dom_node_t *node = frame->node;
    /* An out-of-flow flex child is laid out after the in-flow items have
       established the container's used cross size.  Percentage heights
       otherwise see an indefinite zero basis when the flex container's
       height is auto, collapsing common full-bleed hero assets even
       though their containing block has a definite used padding box. */
    PositionedBox box = *frame->descendant_positioned_box;
    /* The provisional box already includes the declared minimum. A
       static row must not overwrite an ancestor's containing block. */
    if (box.node == node && box.height_provisional) {
        int used = layout_subtract_coordinate(
            frame->line->y + style->padding.bottom, box.y);
        if (used > box.height) box.height = used;
        box.height_provisional = false;
    }
    /* Automatic insets leave a child where it would be as the only item of
       this container's content box (Flexbox 4.1), whichever ancestor is its
       containing block. */
    int content_height = layout_subtract_coordinate(frame->line->y, content_y);
    if (frame->definite_height
        || content_height < frame->declared_content_height)
        content_height = frame->declared_content_height;

    FlatItemIterator *iterator = &frame->scratch->traversal.flat.iterator;
    FlatItem *item = &frame->scratch->traversal.flat.item;
    LayoutPositionedPaintScan paint_scan = {0};
    flat_iterator_init(iterator, context, node, style);
    while (flat_iterator_next(iterator, item)) {
        if (item->anonymous_text
            || !(item->style.out_of_flow || item->style.fixed_position)) {
            continue;
        }
        LayoutPositionedDefer deferred = layout_defer_positioned_item(
            context, &paint_scan, item, &box, frame->content_x, content_y,
            box.width, true);
        if (deferred == LAYOUT_POSITIONED_DEFER_FAILED) return false;
        if (deferred == LAYOUT_POSITIONED_DEFERRED) continue;
        int positioned_bottom = box.y;
        size_t positioned_start = context->layout->count;
        if (!layout_block(
                context, item->node, &item->parent_style,
                frame->content_x, content_y,
                box.width, box.height,
                false, &box, &positioned_bottom)
            || !layout_record_positioned_item_paint(context, &paint_scan,
                    item, positioned_start)) {
            return false;
        }
        resolve_margin(context->sheet, &item->style, box.width);
        layout_align_positioned_flex_item(context, style, frame->content_x,
            content_y, frame->content_width, content_height, item);
    }
    return true;
}

__attribute__((noinline))
static bool layout_block_after_pseudo(LayoutContext *context, LayoutBlockFlowState *flow,
                                      CollapsedMargin *trailing, bool first)
{
    const GeneratedPseudoFlow *after = flow->after_pseudo_flow;
    const ComputedStyle *style = flow->style;
    LineState *line = flow->line;
    int reduction = 0;
    if (trailing->valid) {
        reduction = collapsed_margin_add(trailing, after->margin_top);
    } else if (first && block_parent_collapses_top(style)) {
        collapsed_margin_reset(trailing, style->margin.top);
        reduction = collapsed_margin_add(trailing, after->margin_top);
    } else {
        collapsed_margin_reset(trailing, after->margin_top);
    }
    int y = layout_add_coordinate(layout_subtract_coordinate(line->y, reduction),
                                  after->margin_top);
    y = layout_block_clear_floats_y(line, after->clear_mode, y);
    int width = flow->content_width - after->margin_left - after->margin_right;
    if (!paint_pseudo(context, flow->node, style, PSEUDO_AFTER,
                      flow->content_x + after->margin_left, y, width < 0 ? 0 : width,
                      after->border_height, SIZE_MAX, after->border_height, NULL))
        return false;
    line->y = layout_add_coordinate(layout_add_coordinate(y, after->border_height),
                                    after->margin_bottom);
    if (after->border_height == 0 && !after->formatting_root) {
        line->y = layout_subtract_coordinate(line->y,
            collapsed_margin_add(trailing, after->margin_bottom));
    } else {
        collapsed_margin_reset(trailing, after->margin_bottom);
    }
    return true;
}

/* Give a column measured at its natural height the height it declares.
   `follows`: its items' placement depends on that height. */
__attribute__((noinline))
static void layout_block_settle_column(LayoutContext *context,
                                       LayoutBlockFlowState *flow,
                                       const FlexOrderPlan *order,
                                       size_t count, bool grows, bool follows)
{
    /* A parent row or grid may still give the column a height. */
    if (!flow->definite_height && follows) context->unresolved_height_count++;
    /* An automatic height is the sum of the items' flex base sizes. */
    if (!flow->definite_height && !(flow->column_minimum_height && grows)
        && order->natural_heights == NULL) return;
    LineState *line = flow->line;
    int moved = layout_distribute_column(context, flow->node, flow->style,
        order, flow->content_width, flow->definite_height
            || flow->column_minimum_height ? flow->declared_content_height : 0,
        line->y - flow->outer_y - flow->content_border_top
            - flow->style->padding.top,
        count, flow->definite_height, flow->definite_height);
    line->y = layout_add_coordinate(line->y, moved);
}

__attribute__((noinline))
static JustifyContent layout_block_column_justify(const ComputedStyle *style,
    bool reversed, int free_height)
{
    return style_align_content_for_space(
        style_align_content_in_axis(style->justify_content,
            flex_column_justify_reversed(style, reversed)),
        free_height);
}

/* The out-of-flow children of a column, once its height is known. */
__attribute__((noinline))
static void layout_column_positioned_children(LayoutContext *context,
    const LayoutBlockFlowState *flow, int content_y)
{
    int content_height = layout_subtract_coordinate(flow->line->y, content_y);
    if (flow->definite_height
        || content_height < flow->declared_content_height)
        content_height = flow->declared_content_height;
    FlatItemIterator *iterator = &flow->scratch->traversal.flat.iterator;
    FlatItem *item = &flow->scratch->traversal.flat.item;
    flat_iterator_init(iterator, context, flow->node, flow->style);
    while (flat_iterator_next(iterator, item)) {
        if (item->anonymous_text
            || !(item->style.out_of_flow || item->style.fixed_position))
            continue;
        resolve_margin(context->sheet, &item->style,
                       flow->descendant_positioned_box->width);
        layout_align_positioned_flex_item(context, flow->style,
            flow->content_x, content_y, flow->content_width, content_height,
            item);
    }
}

/* The block's own height if it were automatic, from the flow just laid out
   (LayoutContext.completed_natural_height). */
__attribute__((noinline))
static void layout_block_note_natural(LayoutContext *context,
                                      const LayoutBlockFlowState *flow)
{
    const ComputedStyle *style = flow->style;
    LayoutBlockScratch *scratch = flow->scratch;
    int content = scratch->natural_content;
    bool lines = flow->flex_container || flow->grid;
    scratch->natural_content = -1;
    if (flow->replaced_content || layout_control_default_height(flow->node) > 0
        || (lines ? content < 0 && flow->definite_height
                  : style->display == DISPLAY_TABLE)) return;
    if (!lines || content < 0) content = flow->natural_content_height;
    if (document_node_is_tag(flow->node, LXB_TAG_INPUT)) {
        /* Its value's line is painted beside the flow. */
        int line = layout_fixed_ceil(
            layout_inline_style_line_height_fixed(context, style));
        if (content < line) content = line;
    }
    int edges = style->padding.top + style->padding.bottom
        + flow->content_border_top + flow->content_border_bottom;
    int offset = style->box_sizing_border_box ? 0 : edges, limit = 0;
    content = layout_add_coordinate(content, edges);
    if (style->max_height != STYLE_LENGTH_NONE && !style->max_height_percent
        && resolve_computed_length(context->sheet, style->max_height, false,
                                   0, &limit) && content > limit + offset)
        content = limit + offset;
    if (style->min_height > 0 && !style->min_height_percent) {
        limit = resolve_declared_length(context->sheet, style->min_height,
                                        false, 0);
        if (content < limit + offset) content = limit + offset;
    }
    scratch->natural_content = content < edges ? edges : content;
}

/* Adds the item just laid out, `height` tall, to its column's natural
   height, and in a column that may shrink its items (`count` of them) keeps
   the content height each has as its floor. */
__attribute__((noinline))
static void layout_block_note_column_item(
    LayoutContext *context, const LayoutBlockFlowState *flow,
    FlexOrderPlan *order, const FlatItem *item, int height, size_t index,
    size_t count)
{
    LayoutBlockScratch *scratch = flow->scratch;
    int natural = layout_item_natural_height(context, item, height);
    if (scratch->natural_content < 0) scratch->natural_content = natural;
    else scratch->natural_content = layout_add_coordinate(
        scratch->natural_content,
        layout_add_coordinate(natural, flow->style->row_gap));
    bool sized = item->style.has_height || item->style.has_flex_basis;
    if (index >= count || count > LAYOUT_MEASURED_COLUMN_LIMIT || !sized
        || item->anonymous_text || item->generated_pseudo != PSEUDO_NONE
        || context->completed_natural_height < 0) return;
    if (order->natural_heights == NULL)
        order->natural_heights = budget_calloc(order->budget, count,
                                               sizeof(int));
    if (order->natural_heights != NULL)
        order->natural_heights[index] = context->completed_natural_height + 1;
}

/* The lowest edge of the floats placed inside this box, or INT_MIN: those the
   caller passed in belong to the enclosing context. Out of
   layout_block_flow_children: only a box that contains floats asks. */
__attribute__((noinline))
static int layout_block_own_float_bottom(const LayoutBlockFlowState *flow)
{
    const LineState *line = flow->line;
    int float_bottom = INT_MIN;
    for (size_t i = line->float_inherited; i < line->float_count; i++)
        if (line_floats(line)[i].bottom > float_bottom)
            float_bottom = line_floats(line)[i].bottom;
    return float_bottom;
}

JustifyContent layout_block_content_position(const lxb_dom_node_t *node,
                                             const ComputedStyle *style)
{
    /* A flex or grid item keeps the inline display it is blockified from. */
    if (style->display != DISPLAY_BLOCK && style->display != DISPLAY_INLINE
        && style->display != DISPLAY_INLINE_BLOCK
        && style->display != DISPLAY_FLOW_ROOT) return JUSTIFY_START;
    if (document_node_is_tag(node, LXB_TAG_BUTTON)
        || (document_node_is_tag(node, LXB_TAG_SELECT)
            && !document_select_list_box((lxb_dom_node_t *) node))) return JUSTIFY_CENTER;
    /* The content is a single subject: what spreads several apart centers
       it, or leaves it at the start. */
    JustifyContent align = style_align_content_in_axis(style->align_content,
                                                       false);
    return align == JUSTIFY_END ? JUSTIFY_END
        : align == JUSTIFY_CENTER || align == JUSTIFY_SPACE_AROUND
              || align == JUSTIFY_SPACE_EVENLY ? JUSTIFY_CENTER
        : JUSTIFY_START;
}

/* A positioned child with a top inset stays where its container is. */
__attribute__((noinline))
static bool layout_block_child_has_top(LayoutContext *context,
    lxb_dom_node_t *child, const ComputedStyle *style)
{
    ComputedStyle own;
    layout_style_for_node_into(context, child, style, &own);
    return own.has_top;
}

/* Move a block's or table cell's content down inside a box `offset` taller
   than it; what is anchored to the box or outside it stays.
   Out of layout_block_flow_children: ordinary blocks never come here. */
__attribute__((noinline))
static void layout_block_offset_short_content(LayoutContext *context,
    const LayoutBlockFlowState *flow, int offset, int trailing_margin,
    bool cell)
{
    lxb_dom_node_t *node = flow->node;
    LineState *line = flow->line;
    JustifyContent position = cell ? JUSTIFY_START
        : layout_block_content_position(node, flow->style);
    if (!cell && position == JUSTIFY_START) return;
    if (offset >= trailing_margin) offset -= trailing_margin;
    if (cell ? flow->style->vertical_align == VERTICAL_MIDDLE
             : position == JUSTIFY_CENTER) offset /= 2;
    layout_translate_range(context->layout, flow->scroll_command_start,
        flow->node_link_start, flow->node_control_start, flow->node_box_start,
        0, offset, "button-content", node);
    if (context->inset_anchored_count != 0)
        layout_keep_anchored(context, node, true, 0, offset);
    /* Those of its own children are only noted from the bottom. */
    for (size_t i = flow->node_box_start;
         i < context->layout->node_box_count; i++) {
        const LayoutNodeBox *box = &context->layout->node_boxes[i];
        if (box->positioned_ancestor_distance == 1
            && document_flat_parent(box->node) == node
            && layout_block_child_has_top(context, box->node, flow->style))
            translate_node_subtree(context->layout, box->node, 0, -offset);
    }
    if (line->has_baseline) {
        line->first_baseline += offset;
        line->last_baseline += offset;
    }
}

/* A block establishing its own formatting context must not underlap the
   line's floats: narrows its margin box, at `*y` with `*width`, to the band
   free of floats at its top border edge, or moves it below them. */
static TILEFINCH_OUT_OF_LINE void layout_root_beside_floats(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent,
    const ComputedStyle *style, LineState *line, int content_x,
    int content_width, int item_top_margin, int *x, int *y, int *width)
{
    int required_width = 0;
    if (style->has_width
        && !style->width_max_content) {
        required_width = resolve_declared_length(
            context->sheet, style->width,
            style->width_percent, content_width);
        if (!style->box_sizing_border_box) {
            required_width = layout_add_coordinate(required_width,
                style->padding.left
                + style->padding.right
                + style->border.left
                + style->border.right);
        }
    }
    required_width = constrain_border_box_width(
        context, node, parent,
        style, content_width, required_width, NULL);
    ComputedStyle spaced = *style;
    resolve_margin(context->sheet, &spaced, content_width);
    int start = spaced.margin.left, end = spaced.margin.right;
    for (;;) {
        /* *y is the margin edge. Clearance and float
           avoidance both constrain the BFC's border edge. */
        int band_y = layout_add_coordinate(
            *y, item_top_margin);
        int band_left = content_x;
        int band_right = content_x + content_width;
        int next_bottom = INT_MAX;
        line->layout->performance.float_band_queries++;
        for (size_t i = 0; i < line->float_count; i++) {
            line->layout->performance.float_exclusion_probes++;
            const FloatExclusion *exclusion = &line_floats(line)[i];
            if (exclusion->top > band_y
                || exclusion->bottom <= band_y) continue;
            if (exclusion->bottom < next_bottom) {
                next_bottom = exclusion->bottom;
            }
            if (exclusion->side == FLOAT_LEFT) {
                if (exclusion->right > band_left) {
                    band_left = exclusion->right;
                }
            } else if (exclusion->x < band_right) {
                band_right = exclusion->x;
            }
        }
        /* Only the border box keeps clear of the floats: a
           margin is measured from the container's edge, not
           added to the float it spans. */
        if (band_left > content_x) {
            band_left = layout_subtract_coordinate(band_left,
                                                   start);
            if (band_left < content_x)
                band_left = content_x;
        }
        if (band_right < content_x + content_width) {
            band_right = layout_add_coordinate(band_right, end);
            if (band_right > content_x + content_width)
                band_right = content_x + content_width;
        }
        int band_width = band_right - band_left;
        int margins = start + end;
        /*
         * An auto-width BFC may shrink beside a float, but its
         * margin box still has to fit in that band.  If even its
         * horizontal margins do not fit, advance to the next
         * float bottom and recompute instead of manufacturing a
         * negative content box under the float.
         */
        if (band_width >= 0
            && band_width >= layout_add_coordinate(
                margins, required_width)) {
            *x = band_left;
            *width = style->has_width
                ? content_width : band_width;
            /* Automatic margins share out the band, though the
               width still resolves against the container. */
            if (style->margin_left_auto)
                *x -= (*width - band_width)
                    / (style->margin_right_auto ? 2 : 1);
            break;
        }
        if (next_bottom == INT_MAX) break;
        *y = layout_subtract_coordinate(
            next_bottom, item_top_margin);
    }
}

/* Lays out a block inside an inline element: it interrupts the line, and
   then flows as the block's own children do (CSS 2.1 9.2.1.1), collapsing
   its margins with theirs and making room for the floats beside it. */
bool layout_block_in_inline(LayoutContext *context, lxb_dom_node_t *node,
                            const ComputedStyle *parent,
                            ComputedStyle *style, LineState *line,
                            int *block_top, int *block_bottom)
{
    int content_width = line->base_right - line->base_left;
    CollapsedMargin unused = {0};
    CollapsedMargin *trailing = line->block_margin != NULL
        ? line->block_margin : &unused;
    bool open_line = line->x != line->start_x || line->line_height != 0
        || line->line_height_fixed != 0;
    if (open_line) trailing->valid = false;
    bool collapse_top = line->first_inline_block_collapses_top && !open_line;
    line->first_inline_block_collapses_top = false;
    int empty_line_y = line->y;
    layout_flush_line(line);
    if (!open_line) {
        line->y = empty_line_y;
        line->y_fixed_valid = false;
    }
    line_finish_vertical(line);
    bool margin_item = is_block_display(style->display)
        && style->display != DISPLAY_TABLE_ROW
        && style->display != DISPLAY_TABLE_CELL;
    int y = line->y;
    int top_margin = style->margin.top;
    if (margin_item) {
        context->margin_collapse_basis = content_width;
        top_margin = layout_collapsed_block_top_margin(context, node, style);
    }
    if (margin_item) {
        int reduction = 0;
        if (!trailing->valid && collapse_top
            && style->clear_mode == CLEAR_NONE) {
            (void) collapsed_margin_add_edge(context, trailing, top_margin);
            reduction = top_margin;
        } else {
            reduction = collapsed_margin_add_edge(context, trailing,
                                                  top_margin);
        }
        y = layout_subtract_coordinate(y, reduction);
        /* Clearance comes after collapsing (CSS 2.1 9.5.2). */
        int border_top = layout_add_coordinate(y, top_margin);
        int clear_top = layout_block_clear_floats_y(
            line, style->clear_mode, border_top);
        if (clear_top > border_top) {
            y = layout_add_coordinate(y, clear_top - border_top);
            collapsed_margin_reset(trailing, top_margin);
        }
    } else {
        trailing->valid = false;
    }
    int x = line->base_left, width = content_width;
    if (line->float_count != 0 && block_establishes_formatting_context(style))
        layout_root_beside_floats(context, node, parent, style, line, x,
                                  content_width, top_margin, &x, &y, &width);
    PositionedBox positioned_box = line->positioned_box;
    positioned_box.float_base = line->float_base;
    positioned_box.float_count = line->float_count;
    *block_top = *block_bottom = y;
    if (!layout_block_with_float_output(
            context, node, parent, x, y, width, line->containing_height,
            false, &positioned_box, block_bottom, line, NULL))
        return false;
    line->y = *block_bottom;
    line->y_fixed_valid = false;
    if (margin_item) {
        const LayoutNodeBox *box = layout_box_for_node(context->layout, node);
        context->margin_collapse_basis = content_width;
        int bottom_margin = layout_block_collapsed_block_bottom_margin(
            context, node, style, collapse_walk_origin(context));
        if (box != NULL && box->height == 0)
            line->y = layout_subtract_coordinate(
                line->y, collapsed_margin_add_edge(context, trailing,
                                                   bottom_margin));
        else {
            trailing->valid = false;
            (void) collapsed_margin_add_edge(context, trailing,
                                             bottom_margin);
        }
    }
    return true;
}

/* Whether an item of a line-clamped flow is still laid out. After the last
   line only positioned boxes are, and text and the blocks that hold it, whose
   first character then ends the line in its marker. Any other box does so
   itself. Refusing with the clamp still pending is a failure. */
static TILEFINCH_OUT_OF_LINE bool layout_clamp_admits(LineState *line,
                                                      const FlatItem *item)
{
    const ComputedStyle *style = &item->style;
    if (style->out_of_flow || style->fixed_position) return true;
    if (line_clamp_ended(line)) return false;
    if (!line_clamp_pending(line) || item->anonymous_text
        || style->display == DISPLAY_NONE) return true;
    if (item->generated_pseudo == PSEUDO_NONE
        && item->node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && (layout_replaced_element_tag(item->node)
            || document_node_is_tag(item->node, LXB_TAG_BR)
            || (style->display != DISPLAY_INLINE
                && (!is_block_display(style->display)
                    || block_contains_own_floats(style))))) {
        if (!layout_line_clamp_overflow(line)) line->clamp->pending = true;
        return false;
    }
    return true;
}

__attribute__((noinline))
static bool layout_block_flow_children(LayoutContext *context,
                                       LayoutBlockFlowState *flow)
{
    lxb_dom_node_t *node = flow->node;
    ComputedStyle *style = flow->style;
    LayoutBlockScratch *scratch = flow->scratch;
    LineState *line = flow->line;
    PositionedBox *descendant_positioned_box =
        flow->descendant_positioned_box;
    MulticolumnLayout multicolumn = *flow->multicolumn;
    const GeneratedPseudoFlow after_pseudo_flow = *flow->after_pseudo_flow;
    CollapsedMargin trailing_margin = flow->trailing_margin;
    bool first_flow_content = flow->first_flow_content;
    int flow_bottom_margin = flow->flow_bottom_margin;
    bool ok = false;
    line->block_margin = flow->margin_collapse_context
        ? &trailing_margin : NULL;
    bool column_flex = !flow->clamped_vertical_box
                       && (style->display == DISPLAY_FLEX
                        || style->display == DISPLAY_INLINE_FLEX)
                       && (style->flex_direction == FLEX_COLUMN
                           || style->flex_direction == FLEX_COLUMN_REVERSE);
    bool table_group_order = style->display == DISPLAY_TABLE;
    /* The last block placed is a row, which owes its table's bottom
       gutter unless another row follows it. */
    bool table_rows_open = false;
    bool reverse_column = style->flex_direction == FLEX_COLUMN_REVERSE;
    bool column_item_seen = false;
    bool column_positioned = false;
    size_t column_item_count = 0;
    size_t column_auto_main_margins = 0;
    int column_flow_top = line->y;
    bool cut_before = context->preview_truncated;
    /* Every exit, failure or not, leaves through `out`, so a plan that grew
       onto the budget (more than four distinct order values) is always
       released. */
    FlexOrderPlan *column_order = &scratch->column_order;
    *column_order = (FlexOrderPlan) {0};
    if ((column_flex || table_group_order)
        && !flex_order_plan_build(column_order, context, node, style)) {
        goto out;
    }
    size_t column_in_flow_count = 0;
    size_t column_growing_count = 0;
    lxb_dom_node_t *column_growing_tail = NULL;
    bool column_planned = false;
    if (column_flex) {
        layout_block_count_column_items(
            context, node, style, column_order, &column_in_flow_count,
            &column_growing_count, &column_growing_tail);
        column_planned = prepare_column_main(context, flow, column_order,
            column_in_flow_count, column_growing_count == 1 && !column_growing_tail);
    }
    FlexItemIterator *flow_iterator = &scratch->traversal.flex.iterator;
    FlatItem *flow_item = &scratch->traversal.flex.item;
    flex_iterator_init(flow_iterator, context, node, style,
                       column_flex || table_group_order
                           ? column_order : NULL);
    flow_iterator->source.include_whitespace = !column_flex;
    /* Where the last line of a line clamp ends, with the edges of the block
       it is in: the flow ends there, whatever margin or box follows. */
    int clamp_end = INT_MIN;
    while (!(flow->flex_row || flow->grid || flow->replaced_content)
           && flex_iterator_next(flow_iterator, flow_item)) {
        if (line->clamp != NULL && !layout_clamp_admits(line, flow_item)) {
            if (line_clamp_pending(line)) goto out;
            continue;
        }
        resolve_padding(context->sheet, &flow_item->style, flow->content_width);
        int margin_fraction = flow_item->style.float_mode == FLOAT_NONE ? 0
            : layout_margin_fraction(context->sheet, &flow_item->style,
                                     flow->content_width);
        resolve_margin(context->sheet, &flow_item->style, flow->content_width);
        if (flow_item->style.out_of_flow || flow_item->style.fixed_position) {
            if (flow_item->anonymous_text) continue;
            /* An auto inset puts the box where it would have been in the
               flow, which goes on as if it was not there. */
            int static_x = flow->content_x, static_y = line->y;
            if (!column_flex)
                layout_line_static_position(
                    context, flow_item->node, &flow_item->parent_style, line,
                    &flow_item->style, &static_x, &static_y);
            int positioned_bottom = line->y;
            if (context->sheet->has_anchor_rules
                && layout_anchor_should_defer(context, flow_item->node,
                                              &flow_item->style)) {
                if (!layout_anchor_defer(
                        context, flow_item->node, &flow_item->style,
                        &flow_item->parent_style, descendant_positioned_box,
                        static_x, static_y)) {
                    goto out;
                }
                continue;
            }
            /* A column aligns a box without insets in an axis once it has
               placed it. */
            if ((!column_flex
                 || ((flow_item->style.has_top || flow_item->style.has_bottom)
                     && (flow_item->style.has_left
                         || flow_item->style.has_right)))
                && layout_defer_positioned_element(
                    context, flow_item->node, &flow_item->style,
                    descendant_positioned_box, static_x, static_y,
                    flow->content_width)) continue;
            LineInsetRange added = layout_line_inset_begin(context->layout);
            if (!layout_block(context, flow_item->node,
                              &flow_item->parent_style, static_x, static_y,
                              flow->content_width, flow->child_containing_height, false,
                              descendant_positioned_box,
                              &positioned_bottom)) {
                goto out;
            }
            layout_line_inset_end(line, &flow_item->style, added);
            column_positioned = column_positioned || column_flex;
            continue;
        }
        if (layout_preview_limit_reached(context, line->y)) break;
        if (!column_flex && flow_item->style.float_mode != FLOAT_NONE) {
            if (flow_item->style.display == DISPLAY_NONE
                || flow_item->style.hidden
                || flow_item->anonymous_text) {
                continue;
            }
            line->positioned_box = *descendant_positioned_box;
            if (!layout_place_float(
                    context, flow_item->node, &flow_item->parent_style,
                    &flow_item->style, line, flow->child_containing_height,
                    margin_fraction)) {
                goto out;
            }
            if (!line->first_inline_block_collapses_top)
                first_flow_content = false;
            continue;
        }
        bool block_item = column_flex
                          || (!flow_item->anonymous_text
                              && is_block_display(flow_item->style.display));
        if (block_item) {
            bool had_inline_content = line->x != line->start_x
                                      || line->line_height != 0
                                      || line->line_height_fixed != 0;
            if (had_inline_content) {
                trailing_margin.valid = false;
                first_flow_content = false;
            }
            int unadvanced_empty_line_y = line->y;
            layout_flush_line(line);
            if (!column_flex && !had_inline_content) {
                line->y = unadvanced_empty_line_y;
                line->y_fixed_valid = false;
                update_float_band(line);
            }
            line_finish_vertical(line);
            if (table_rows_open
                && flow_item->style.display != DISPLAY_TABLE_ROW) {
                /* A bottom caption follows the rows' bottom spacing. */
                layout_table_rows_close(line, flow->own_table_tracks);
                table_rows_open = false;
            }
            if (column_flex && column_item_seen) {
                line->y = layout_add_coordinate(line->y, style->row_gap);
            }
            bool margin_item = flow->margin_collapse_context
                && is_block_display(flow_item->style.display)
                && flow_item->style.display != DISPLAY_TABLE_ROW
                && flow_item->style.display != DISPLAY_TABLE_CELL
                && flow_item->style.float_mode == FLOAT_NONE
                && !flow_item->style.out_of_flow
                && !flow_item->style.fixed_position;
            bool collapsible_item = margin_item
                && flow_item->style.clear_mode == CLEAR_NONE;
            if (!margin_item && !column_flex) {
                trailing_margin.valid = false;
            }
            bool past_clamp = line_clamp_pending(line);
            if (past_clamp && clamp_end == INT_MIN) clamp_end = line->y;
            int child_y = line->y;
            int item_top_margin = flow_item->style.margin.top;
            bool through_item = false;
            if (margin_item) {
                context->margin_collapse_basis = flow->content_width;
                item_top_margin = layout_block_collapsed_block_top_margin(
                    context, flow_item->node, &flow_item->style,
                    collapse_walk_origin(context));
                through_item = context->margin_collapses_through;
            }
            if (collapsible_item) {
                int reduction = 0;
                if (first_flow_content && block_parent_collapses_top(style)) {
                    /* Exposed above this box already, with the margins of
                       any empty blocks before it. */
                    (void) collapsed_margin_add_edge(
                        context, &trailing_margin, item_top_margin);
                    reduction = item_top_margin;
                } else {
                    reduction = collapsed_margin_add_edge(
                        context, &trailing_margin, item_top_margin);
                }
                child_y = layout_subtract_coordinate(child_y, reduction);
            } else if (margin_item) {
                /* Its margin collapses as any other does; clearance, where
                   a float needs it, is added after that (CSS 2.1 9.5.2). */
                child_y = layout_subtract_coordinate(child_y,
                    collapsed_margin_add_edge(context, &trailing_margin,
                                              item_top_margin));
            }
            if (!column_flex
                && flow_item->style.clear_mode != CLEAR_NONE) {
                int clear_bottom = child_y;
                for (size_t i = 0; i < line->float_count; i++) {
                    line->layout->performance.float_exclusion_probes++;
                    const FloatExclusion *exclusion = &line_floats(line)[i];
                    bool matches =
                        flow_item->style.clear_mode == CLEAR_BOTH
                        || (flow_item->style.clear_mode == CLEAR_LEFT
                            && exclusion->side == FLOAT_LEFT)
                        || (flow_item->style.clear_mode == CLEAR_RIGHT
                            && exclusion->side == FLOAT_RIGHT);
                    if (matches && exclusion->bottom > clear_bottom) {
                        clear_bottom = exclusion->bottom;
                    }
                }
                int hypothetical_top = layout_add_coordinate(
                    child_y, item_top_margin);
                if (clear_bottom > hypothetical_top) {
                    child_y = layout_add_coordinate(
                        child_y, clear_bottom - hypothetical_top);
                    if (margin_item)
                        collapsed_margin_reset(&trailing_margin,
                                               item_top_margin);
                }
            }
            int child_bottom = child_y;
            int child_x = flow->content_x;
            int child_width = multicolumn.active
                ? multicolumn_child_width(context, &multicolumn,
                                          flow_item->node,
                                          flow->content_width)
                : flow->content_width;
            bool assigned_column_cross_size = false;
            AlignItems item_alignment = flex_item_alignment(
                style, &flow_item->style);
            bool cross_auto = column_flex
                && (flow_item->style.margin_left_auto
                    || flow_item->style.margin_right_auto);
            if (column_flex && !flow_item->style.has_width
                && (cross_auto
                        ? flow_item->generated_pseudo == PSEUDO_NONE
                        : item_alignment != ALIGN_STRETCH)) {
                /*
                 * An auto cross-size is stretchable only when the item's
                 * used self-alignment is stretch and neither of its cross
                 * margins is auto (Flexbox 8.1).  Block layout otherwise
                 * fills the available inline size, so give non-stretched
                 * column-flex items their shrink-to-fit outer width before
                 * laying them out.  The intrinsic helpers include the
                 * item's own margins, borders, and padding.
                 */
                int minimum_width = 0;
                if (flow_item->generated_pseudo == PSEUDO_NONE)
                    intrinsic_text_widths(
                        context, flow_item->node, &flow_item->parent_style,
                        flow->content_width, &child_width, &minimum_width);
                if (child_width < minimum_width) {
                    child_width = minimum_width;
                }
                child_width = layout_add_coordinate(child_width,
                    layout_own_margin_extra(context, flow_item->node,
                        &flow_item->parent_style, &flow_item->style));
                int ratio_width = flow_item->generated_pseudo != PSEUDO_NONE
                    ? 0 : layout_ratio_only_item_width(
                          context, flow_item->node, &flow_item->parent_style,
                          &flow_item->style, flow->content_width);
                if (ratio_width > child_width) child_width = ratio_width;
                if (child_width > flow->content_width) {
                    child_width = flow->content_width;
                }
                assigned_column_cross_size = true;
            } else if (column_flex && !flow_item->style.has_width
                       && !flow_item->style.width_max_content
                       && flow_item->generated_pseudo == PSEUDO_NONE
                       && !flow_item->anonymous_text && !cross_auto
                       && layout_replaced_sized(context, flow_item->node,
                                                &flow_item->style)) {
                /* A stretched picture takes the line's width, not its own
                   (Flexbox 8.3). */
                assigned_column_cross_size = true;
            }
            /* A block establishing its own formatting context (overflow
               other than visible, flex/flow->grid/table) must not underlap
               floats; it narrows to the float-free band at its top edge. */
            if (!column_flex && line->float_count > 0
                && !flow_item->anonymous_text
                && block_establishes_formatting_context(&flow_item->style)) {
                layout_root_beside_floats(
                    context, flow_item->node, &flow_item->parent_style,
                    &flow_item->style, line, flow->content_x,
                    flow->content_width, item_top_margin,
                    &child_x, &child_y, &child_width);
            }
            PositionedBox flow_positioned_box = *descendant_positioned_box;
            if (!column_flex) {
                flow_positioned_box.float_base = line->float_base;
                flow_positioned_box.float_count = line->float_count;
            }
            if (flow_item->generated_pseudo != PSEUDO_NONE) {
                if (!layout_generated_area_item(
                        context, flow_item, child_x, child_y, child_width,
                        item_alignment == ALIGN_STRETCH,
                        flow->child_containing_height, &child_bottom)) {
                    goto out;
                }
            } else if (flow_item->anonymous_text) {
                if (!layout_anonymous_text(context, flow_item, node,
                                           child_x, child_y, child_width,
                                           &child_bottom)) {
                    goto out;
                }
            } else {
                const TableTracks *tracks = flow->own_table_tracks;
                if (tracks != NULL
                    && flow_item->style.display == DISPLAY_TABLE_ROW) {
                    /* A row's box leaves out the spacing around it, or the
                       outer halves of the borders. */
                    child_x = layout_add_coordinate(
                        child_x,
                        tracks->spacing_x + tracks->collapsed_left_gutter);
                    child_width = tracks->available_width
                        - 2 * tracks->spacing_x
                        - tracks->collapsed_left_gutter
                        - tracks->collapsed_right_gutter;
                    child_y = layout_add_coordinate(
                        child_y, flow_item->node == tracks->first_row
                            ? tracks->spacing_y + tracks->collapsed_top_gutter
                            : tracks->spacing_y);
                }
                lxb_dom_node_t *saved_flex_node =
                    context->assigned_flex_node;
                int saved_flex_height = context->assigned_flex_height;
                bool saved_flex_minimum =
                    context->assigned_flex_minimum;
                int saved_flex_limit = context->assigned_flex_limit;
                context->assigned_flex_limit = 0;
                int child_height_reference = flow->child_containing_height;
                if (column_planned && column_item_count < column_in_flow_count) {
                    assign_planned_column_height(context, flow_item, flow->content_width,
                        column_order->main_items[column_item_count].result);
                } else if (column_flex) {
                    /* One full-share grower with no measured basis can take
                       the unused minimum as a floor in the streaming pass. */
                    bool growing_at_minimum = flow->column_minimum_height
                        && !style->flex_wrap && column_growing_count == 1
                        && flow_item->node == column_growing_tail
                        && flow_item->style.flex_grow >= 1000
                        && !flow_item->style.has_height
                        && ((!flow_item->style.has_flex_basis
                             && flow_item->style.min_height_auto)
                            || (flow_item->style.has_flex_basis
                                && !flow_item->style.flex_basis_percent
                                && flow_item->style.flex_basis == 0));
                    bool content_basis = !flow->definite_height
                        && flow_item->style.has_flex_basis
                        && flow_item->style.flex_basis_percent;
                    bool growing_single_item =
                        column_in_flow_count == 1
                        && flow_item->style.flex_grow > 0
                        && flow->definite_height
                        && flow->declared_content_height > 0;
                    bool growing_tail_item = column_growing_count == 1
                        && flow_item->node == column_growing_tail
                        && flow_item->style.flex_grow > 0 && flow->definite_height
                        && (!flow_item->style.min_height_auto
                            || (flow_item->style.overflow_y_scroll
                                && !flow_item->style.overflow_y_clip_only));
                    bool definite_minimum =
                        !flow_item->style.has_height
                        && flow_item->style.min_height > 0;
                    bool preserve_automatic_minimum = growing_single_item
                        && !flow_item->style.has_height
                        && flow_item->style.min_height_auto
                        && (!flow_item->style.overflow_y_scroll
                            || flow_item->style.overflow_y_clip_only);
                    int assigned_main = (growing_tail_item || growing_at_minimum)
                        ? flow->declared_content_height - (child_y - column_flow_top)
                          - flow_item->style.margin.top
                          - flow_item->style.margin.bottom
                        : growing_single_item
                        ? flow->declared_content_height
                          - flow_item->style.margin.top
                          - flow_item->style.margin.bottom
                        : (definite_minimum
                           ? style_content_height(
                               context->sheet, &flow_item->style,
                               child_width, flow->child_containing_height)
                           : 0);
                    if ((growing_tail_item || growing_at_minimum)
                        && column_item_count < column_in_flow_count
                        && column_in_flow_count - column_item_count > 1u) {
                        size_t trailing = column_in_flow_count - column_item_count - 1u;
                        assigned_main = layout_subtract_coordinate(assigned_main,
                            tilefinch_mul_div_int(style->row_gap,
                                trailing > INT_MAX ? INT_MAX : (int) trailing, 1));
                    }
                    if ((growing_tail_item || growing_single_item || growing_at_minimum)
                        && !flow_item->style.box_sizing_border_box) {
                        resolve_padding(context->sheet, &flow_item->style, flow->content_width);
                        assigned_main -= flow_item->style.padding.top
                            + flow_item->style.padding.bottom
                            + flow_item->style.border.top
                            + flow_item->style.border.bottom;
                    }
                    trace_flex_sizing(context, "column-main", node,
                        flow_item->node, &flow_item->style,
                        flow->declared_content_height, (int) column_in_flow_count,
                        (int) column_growing_count, (int) column_item_count,
                        flow_item->style.min_height_auto, assigned_main);
                    if (content_basis) {
                        context->assigned_flex_node = flow_item->node;
                        context->assigned_flex_height = -1;
                        context->assigned_flex_minimum = false;
                    } else if (assigned_main > 0) {
                        context->assigned_flex_node = flow_item->node;
                        context->assigned_flex_height = assigned_main;
                        context->assigned_flex_minimum =
                            (growing_at_minimum && flow_item->style.min_height_auto)
                            || preserve_automatic_minimum
                            || (definite_minimum && !growing_single_item
                                && !growing_tail_item);
                        if (growing_at_minimum && flow_item->style.has_flex_basis)
                            child_height_reference = flow->declared_content_height;
                    } else if (flow_item->style.has_height
                               && flow_item->style.flex_shrink != 0
                               && !flow_item->style.has_flex_basis
                               && flow->definite_height && !style->flex_wrap
                               && column_item_count < column_in_flow_count
                               && column_in_flow_count > 1
                               && !context->measuring) {
                        assign_shrunk_column_height(context, flow,
                            column_order, flow_item, column_item_count,
                            column_in_flow_count, child_y,
                            child_y - column_flow_top);
                    }
                }
                bool child_ok = layout_block_with_float_output(
                        context, flow_item->node,
                        &flow_item->parent_style, child_x, child_y,
                        child_width, child_height_reference,
                        assigned_column_cross_size, &flow_positioned_box,
                        &child_bottom, column_flex ? NULL : line,
                        flow_item->style.display == DISPLAY_TABLE_ROW
                            ? flow->own_table_tracks : NULL);
                context->assigned_flex_node = saved_flex_node;
                context->assigned_flex_height = saved_flex_height;
                context->assigned_flex_minimum = saved_flex_minimum;
                context->assigned_flex_limit = saved_flex_limit;
                if (!child_ok) {
                    goto out;
                }
                /* Block containers export their last in-flow line baseline.
                   A naturally sized column flex container exports its first
                   item's baseline instead. Forward the completed child result
                   while it is available: an enclosing inline-block otherwise
                   scans descendant ink and mistakes a later flex item for the
                   container's baseline. Explicit/reversed/distributed columns
                   keep the existing fallback because they translate later. */
                bool natural_column = column_flex
                    && style->flex_direction == FLEX_COLUMN && !style->flex_wrap
                    && !style->has_height && style->min_height == 0
                    && style->justify_content == JUSTIFY_START;
                if ((!column_flex || (natural_column && !line->has_baseline))
                    && context->completed_baseline_node == flow_item->node) {
                    if (!line->has_baseline)
                        line->first_baseline = context->completed_first_baseline;
                    line->last_baseline = natural_column ? line->first_baseline
                        : context->completed_last_baseline;
                    line->has_baseline = true;
                } else if (natural_column && !line->has_baseline) {
                    const LayoutNodeBox *child_box = layout_box_for_node(
                        context->layout, flow_item->node);
                    if (child_box != NULL) {
                        int baseline = child_box->y + child_box->height;
                        (void) layout_box_first_text_baseline(
                            context->layout, child_box, &baseline);
                        line->first_baseline = line->last_baseline = baseline;
                        line->has_baseline = true;
                    }
                }
                /* Only a table's own flow places rows; another flow's
                   stray row has no tracks, and closing it does nothing. */
                table_rows_open =
                    flow_item->style.display == DISPLAY_TABLE_ROW;
            }
            if (column_flex
                && (item_alignment == ALIGN_CENTER
                    || item_alignment == ALIGN_END
                    || flex_column_from_right(style))
                && !cross_auto) {
                align_column_item(context, flow, flow_item, item_alignment);
            } else if (cross_auto && assigned_column_cross_size) {
                /* The auto margins take the free space the item left. */
                align_column_item(context, flow, flow_item,
                    !flow_item->style.margin_left_auto
                        ? (flex_column_from_right(style)
                               ? ALIGN_END : ALIGN_START)
                    : flow_item->style.margin_right_auto ? ALIGN_CENTER
                    : flex_column_from_right(style)
                        ? ALIGN_START : ALIGN_END);
            }
            line->y = child_bottom;
            /* Block layout returns an integer flow bottom. Any fractional
               inline accumulator belongs to the preceding anonymous line
               and must not be reused by a later BR or inline sibling. */
            line->y_fixed_valid = false;
            if (line->clamp != NULL && !past_clamp
                && (line->clamp->pending || line->clamp->ended))
                clamp_end = layout_subtract_coordinate(
                    line->y, flow_item->style.margin.bottom);
            if (line_clamp_ended(line)) {
                trailing_margin.valid = margin_item = false;
                line->y = clamp_end;
            }
            if (margin_item) {
                const LayoutNodeBox *child_box = layout_box_for_node(
                    context->layout, flow_item->node);
                bool empty_block = child_box != NULL
                                   && child_box->height == 0
                                   && !block_establishes_formatting_context(
                                          &flow_item->style);
                through_item = through_item && empty_block && collapsible_item
                    && first_flow_content && block_parent_collapses_top(style);
                context->margin_collapse_basis = flow->content_width;
                int item_bottom_margin = layout_block_collapsed_block_bottom_margin(
                    context, flow_item->node, &flow_item->style,
                    collapse_walk_origin(context));
                if (empty_block) {
                    line->y = layout_subtract_coordinate(
                        line->y, collapsed_margin_add_edge(
                            context, &trailing_margin, item_bottom_margin));
                } else {
                    trailing_margin.valid = false;
                    (void) collapsed_margin_add_edge(
                        context, &trailing_margin, item_bottom_margin);
                }
            }
            if (!through_item) {
                first_flow_content = false;
                line->first_inline_block_collapses_top = false;
            }
            if (column_flex) {
                layout_block_note_column_item(context, flow, column_order,
                    flow_item, child_bottom - child_y, column_item_count,
                    column_planned ? 0 : column_in_flow_count);
                column_item_seen = true;
                column_item_count++;
                if (flow_item->style.margin_top_auto) {
                    column_auto_main_margins++;
                }
                if (flow_item->style.margin_bottom_auto) {
                    column_auto_main_margins++;
                }
            }
            update_float_band(line);
            line_cursor_set(line, line->start_x);
            line->line_height = 0;
            line->line_height_fixed = 0;
            line->y_fixed_valid = false;
            line->command_start = context->layout->count;
            line->link_start = context->layout->link_count;
            line->control_start = context->layout->control_count;
            line->node_box_start = context->layout->node_box_count;
            continue;
        }
        /* Content that makes a line goes below floats which leave it no
           room; a block does not. */
        if (line->float_count != 0
            && line->x == line->start_x && line->line_height == 0
            && (flow_item->anonymous_text ? text_has_content(flow_item->node)
                : flow_item->style.display != DISPLAY_INLINE
                  || document_flat_first_child(flow_item->node) != NULL
                  || layout_block_draws_itself(flow_item->node))) {
            int first_line_indent = line->first_line_indent;
            update_float_bounds(line);
            if (first_line_indent != 0) {
                line->start_x = layout_add_coordinate(line->start_x,
                                                      first_line_indent);
                line_cursor_set(line, line->start_x);
            }
        }
        const char *flow_link = NULL;
        size_t flow_link_length = 0;
        lxb_dom_node_t *flow_link_node = NULL;
        /* Inline content reached through a display:contents <a href>
           (flattened by the iterator) still belongs to that link. */
        flat_text_link(flow_item->node, node, &flow_link,
                       &flow_link_length, &flow_link_node);
        if (!flow_inline(context, flow_item->node, &flow_item->parent_style,
                         line, flow_link, flow_link_length,
                         flow_link_node)) {
            goto out;
        }
        if (line->x != line->start_x || line->line_height != 0) {
            trailing_margin.valid = false;
            first_flow_content = false;
        }
        if (!line->first_inline_block_collapses_top)
            first_flow_content = false;
    }
    bool after_pseudo_flowed_inline = flow->after_flex_item;
    if (!flow->replaced_content && !after_pseudo_flow.active
        && !flow->after_flex_item
        && !flow_generated_inline_pseudo(
            context, node, style, PSEUDO_AFTER, line, NULL, 0, NULL,
            &after_pseudo_flowed_inline)) {
        goto out;
    }
    /* A provisional (preview) cut inside this flow leaves its items' totals
       partial. The passes below that move the items by those totals
       (column balancing, button centering, column-flex distribution,
       wrapping and reversal) would then place the items laid out before
       the cut where the complete layout never does: such a cut is not a
       complete prefix (layout_note_preview_cut). */
    if (!cut_before && context->preview_truncated
        && (multicolumn.active
            || (column_flex && (flow->declared_content_height > 0
                                || reverse_column || style->flex_wrap))
            || (flow->definite_height
                && (document_node_is_tag(node, LXB_TAG_BUTTON)
                    || document_node_is_tag(node, LXB_TAG_SELECT)))))
        layout_note_preview_inexact(context, flow->outer_y);
    if (!flow->replaced_content) {
        /* Aligning the line moves its end with its last command. */
        size_t last = context->layout->count;
        bool aligns = last > line->command_start && line->x != line->start_x;
        int before = aligns ? context->layout->commands[last - 1u].x : 0;
        flow->after_static.x = line->x;
        flow->after_static.y = line->y;
        /* No line follows that would have to go below a wide float. */
        bool floats_enabled = line->floats_enabled;
        line->floats_enabled = false;
        layout_flush_line(line);
        line->floats_enabled = floats_enabled;
        if (aligns && last <= context->layout->count)
            flow->after_static.x = layout_add_coordinate(flow->after_static.x,
                context->layout->commands[last - 1u].x - before);
        line_finish_vertical(line);
        flow->after_static.block_x = flow->content_x;
        flow->after_static.block_y = line->y;
    }
    if (table_rows_open) layout_table_rows_close(line, flow->own_table_tracks);
    if (multicolumn.active) {
        int content_top = layout_add_coordinate(
            layout_add_coordinate(flow->outer_y, flow->content_border_top),
            style->padding.top);
        if (!multicolumn_redistribute(
                context, node, style, &multicolumn, flow->content_x, content_top,
                flow->definite_height ? flow->declared_content_height : 0, &line->y)) {
            goto out;
        }
        trailing_margin.valid = false;
        first_flow_content = false;
    }
    if (after_pseudo_flow.active &&
        !layout_block_after_pseudo(context, flow, &trailing_margin,
                                   first_flow_content)) goto out;
    if (column_flex && !column_planned && column_item_count != 0)
        layout_block_settle_column(context, flow, column_order,
                                   column_item_count,
                                   column_growing_count != 0,
                                   column_growing_count != 0 || reverse_column
                                       || column_auto_main_margins != 0
                                       || style->justify_content
                                              != JUSTIFY_START);
    /* CSS 2.1 10.6.7: an auto-height formatting context root extends to
       the bottom margin edge of the floats placed inside it. Floats the
       caller passed in belong to the enclosing context. */
    if (!column_flex && flow->contains_floats) {
        int float_bottom = layout_block_own_float_bottom(flow);
        int flow_end = layout_subtract_coordinate(
            line->y, trailing_margin.valid
                         && block_parent_collapses_bottom(style, false)
                         ? collapsed_margin_value(&trailing_margin) : 0);
        if (float_bottom > flow_end) {
            line->y = float_bottom;
            trailing_margin.valid = false;
        }
    }
    int content_top_for_height = layout_add_coordinate(
        layout_add_coordinate(flow->outer_y, flow->content_border_top),
        style->padding.top);
    /* A last margin that cannot leave the box is part of its content. */
    int trailing_for_height = trailing_margin.valid
        && block_parent_collapses_bottom(style, false)
        ? collapsed_margin_value(&trailing_margin) : 0;
    int natural_content_height =
        line->y - trailing_for_height - content_top_for_height;
    if (natural_content_height < 0) natural_content_height = 0;
    flow->scrolled_end_margin = trailing_for_height > 0
        ? trailing_for_height : 0;
    int maximum_content_height = 0;
    bool maximum_height_clamped =
        style->max_height != STYLE_LENGTH_NONE
        && (!style->max_height_percent || flow->containing_height > 0)
        && resolve_computed_length(
            context->sheet, style->max_height, style->max_height_percent,
            flow->containing_height, &maximum_content_height);
    if (maximum_height_clamped && style->box_sizing_border_box) {
        maximum_content_height -=
            style->padding.top + style->padding.bottom
            + flow->content_border_top + flow->content_border_bottom;
    }
    if (maximum_content_height < 0) maximum_content_height = 0;
    maximum_height_clamped =
        maximum_height_clamped
        && natural_content_height > maximum_content_height;
    if (maximum_height_clamped) {
        /* An auto-height column can reach its max only after measuring
           the children. Fit its scroll viewport before clipping the box. */
        if (column_flex && !column_planned && !flow->definite_height
            && column_item_count && !style->flex_wrap)
            layout_distribute_column(context, node, style, column_order,
                                     flow->content_width, maximum_content_height,
                                     0, column_item_count, false, true);
        /* A clamping max-height establishes the used flow bottom and keeps a
           child's end margin from escaping past it. Overflow still paints,
           but the following sibling starts at the constrained border box. */
        line->y = layout_add_coordinate(
            content_top_for_height, maximum_content_height);
        flow_bottom_margin = style->margin.bottom;
        trailing_margin.valid = false;
    } else if (!multicolumn.active && trailing_margin.valid
               && block_parent_collapses_bottom(style, flow->definite_height)) {
        int trailing = collapsed_margin_value(&trailing_margin);
        line->y = layout_subtract_coordinate(line->y, trailing);
        int content_top = layout_add_coordinate(
            layout_add_coordinate(flow->outer_y, flow->content_border_top),
            style->padding.top);
        /* Empty children leave the cursor above the content's top. */
        if (flow->declared_content_height
                > (line->y > content_top ? line->y - content_top : 0)) {
            /* CSS 2.1 computes an auto-height block before constraining it
               with min-height.  The child's collapsed end margin is outside
               that tentative height, but once min-height enlarges the box it
               must not be reintroduced into the following sibling's flow. */
            flow_bottom_margin = style->margin.bottom;
        } else {
            (void) collapsed_margin_add(&trailing_margin,
                                        style->margin.bottom);
            flow_bottom_margin = collapsed_margin_value(&trailing_margin);
        }
    }
    int declared_height = flow->declared_content_height;
    /* A button taller than its content centers its anonymous content box, and
       a select its label; other blocks follow align-content. A table cell
       places its content by vertical-align.
       Flex/flow->grid buttons already apply their authored alignment. Root-level
       positioned children are still deferred until the containing box is
       final. A positioned icon contained by an in-flow descendant moves
       with that descendant; only a box anchored outside that content
       subtree prevents translating the whole range. */
    bool cell_offset = style->display == DISPLAY_TABLE_CELL
        && (style->vertical_align == VERTICAL_MIDDLE
            || style->vertical_align == VERTICAL_BOTTOM);
    if (declared_height > natural_content_height && natural_content_height > 0
        && !flow->flex_container && !flow->grid && !maximum_height_clamped
        && (cell_offset ? flow->definite_height
            : style->align_content != JUSTIFY_STRETCH
              || document_node_is_tag(node, LXB_TAG_BUTTON)
              || (document_node_is_tag(node, LXB_TAG_SELECT)
                  && !document_select_list_box(node))))
        layout_block_offset_short_content(
            context, flow, declared_height - natural_content_height,
            trailing_for_height, cell_offset);
    if (column_flex && !style->flex_wrap && column_item_count != 0 && declared_height > 0) {
        int used_height = line->y - column_flow_top;
        int free_height = declared_height - used_height;
        JustifyContent justify = layout_block_column_justify(
            style, reverse_column, free_height);
        if (free_height != 0
            && (column_auto_main_margins != 0
                || justify != JUSTIFY_START)) {
            size_t item_index = 0;
            size_t auto_margin_seen = 0;
            FlexItemIterator *iterator = &scratch->traversal.flex.iterator;
            FlatItem *item = &scratch->traversal.flex.item;
            flex_iterator_init(iterator, context, node, style,
                               column_order);
            while (flex_iterator_next(iterator, item)) {
                if (item->style.out_of_flow || item->style.fixed_position) {
                    continue;
                }
                int offset = 0;
                if (column_auto_main_margins != 0 && free_height > 0) {
                    bool auto_before = reverse_column
                                       ? item->style.margin_bottom_auto
                                       : item->style.margin_top_auto;
                    if (auto_before) auto_margin_seen++;
                    offset = tilefinch_mul_div_int(
                        free_height, auto_margin_seen,
                        column_auto_main_margins);
                } else if (justify == JUSTIFY_CENTER) {
                    offset = free_height / 2;
                } else if (justify == JUSTIFY_END) {
                    offset = free_height;
                } else if (justify == JUSTIFY_SPACE_BETWEEN) {
                    if (column_item_count > 1) {
                        offset = tilefinch_mul_div_int(
                            free_height, item_index, column_item_count - 1);
                    }
                } else if (justify == JUSTIFY_SPACE_AROUND) {
                    offset = tilefinch_mul_div_int(
                        free_height, 2 * item_index + 1,
                        2 * column_item_count);
                } else if (justify == JUSTIFY_SPACE_EVENLY) {
                    offset = tilefinch_mul_div_int(
                        free_height, item_index + 1,
                        column_item_count + 1);
                }
                if (offset != 0) {
                    translate_flex_item(context, item, 0, offset);
                }
                if (column_auto_main_margins != 0) {
                    bool auto_after = reverse_column
                                      ? item->style.margin_top_auto
                                      : item->style.margin_bottom_auto;
                    if (auto_after) auto_margin_seen++;
                }
                item_index++;
            }
        }
    }
    if (column_flex && column_item_count != 0
        && style->flex_wrap && declared_height > 0) {
        if (!place_wrapped_flex_columns(
                context, node, style, column_order, flow->content_x, flow->content_width,
                column_flow_top, declared_height, column_item_count)) {
            goto out;
        }
    } else if (column_flex && column_item_count != 0) {
        int used_height = line->y - column_flow_top;
        int reverse_height = declared_height > 0
                             ? declared_height : used_height;
        reverse_flex_column_items(context, node, style, column_order,
                                  flow->content_width, column_flow_top,
                                  reverse_height);
    }
    if (column_positioned)
        layout_column_positioned_children(context, flow, content_top_for_height);
    flow->natural_content_height = natural_content_height;
    flow->after_pseudo_flowed_inline = after_pseudo_flowed_inline;
    flow->trailing_margin = trailing_margin;
    flow->first_flow_content = first_flow_content;
    flow->flow_bottom_margin = flow_bottom_margin;
    ok = true;
out:
    line->block_margin = NULL;
    flex_order_plan_destroy(column_order);
    return ok;
}

/* Decoration emission and back-patching live in
   src/layout_block_decoration.c. */


/* Whether a preview cut inside `node`, a box with this style, can move what
   the box laid out before the cut: everything but boxes whose children
   stack in block flow. A flex row aligns its items to the cut one, a table
   row its cells; an inline-level box's line aligns to its cut height; a
   transform or a positioned offset can depend on it, and so can a
   positioned descendant placed from the box's bottom (bottom_fixups).
   Multicolumn, column flex and grid containers note their own cuts
   (layout_note_preview_inexact). Out of layout_block_impl's frame: only a
   box the cut ran through asks. */
__attribute__((noinline))
static bool layout_block_cut_can_move(const LayoutContext *context,
                                      const lxb_dom_node_t *node,
                                      const ComputedStyle *style)
{
    for (size_t i = 0; i < context->bottom_fixup_count; i++)
        if (context->bottom_fixups[i].containing_node == node) return true;
    bool column_flex = style->display == DISPLAY_FLEX
        && (style->flex_direction == FLEX_COLUMN
            || style->flex_direction == FLEX_COLUMN_REVERSE);
    bool stacks = style->display == DISPLAY_BLOCK
        || style->display == DISPLAY_FLOW_ROOT
        || style->display == DISPLAY_GRID || column_flex;
    return !stacks || style->has_transform || style->out_of_flow
        || style->fixed_position || style->sticky_position
        || (style->relative_position && style->inset_percent_mask != 0);
}

/* Keep the uncommon percentage/calc inset resolution out of the main
   block-layout function. Relative insets use the normal-flow containing
   block, unlike absolute descendants. */
typedef struct { int left, right, top, bottom; } BlockInsets;

__attribute__((noinline))
static void layout_block_resolve_insets(const Stylesheet *sheet,
    ComputedStyle *style, int width, int height, BlockInsets *insets)
{
    uint8_t mask = style->inset_percent_mask;
    if (style->relative_position && height <= 0) {
        if (mask & STYLE_INSET_TOP_PERCENT) style->has_top = false;
        if (mask & STYLE_INSET_BOTTOM_PERCENT) style->has_bottom = false;
    }
    insets->left = layout_block_resolve_positioned_inset(
        sheet, style->left, mask, STYLE_INSET_LEFT_PERCENT, width);
    insets->right = layout_block_resolve_positioned_inset(
        sheet, style->right, mask, STYLE_INSET_RIGHT_PERCENT, width);
    insets->top = layout_block_resolve_positioned_inset(
        sheet, style->top, mask, STYLE_INSET_TOP_PERCENT, height);
    insets->bottom = layout_block_resolve_positioned_inset(
        sheet, style->bottom, mask, STYLE_INSET_BOTTOM_PERCENT, height);
}

/* A box's overflow clip as add_node_box records it, and the clip-path
   result layout_finish_clip_path applies. */
typedef struct {
    int inset_left, inset_top, radius;
    StyleOverflowClipBox path_box;
    bool clips_x, clips_y, clip_only_x, clip_only_y, path_empty, path_applies;
    /* Something overflows: a scroll offset is possible. */
    bool overflows_x, overflows_y;
} BlockClip;

typedef struct {
    Budget *budget;
    char *text;
    size_t length, capacity;
} ClipMarkup;

/* A stop for runaway art; memory decides before. */
#define CLIP_MARKUP_LIMIT (256u * 1024u)

static lxb_status_t clip_markup_add(const lxb_char_t *data, size_t length,
                                    void *opaque)
{
    ClipMarkup *markup = opaque;
    if (length >= CLIP_MARKUP_LIMIT - markup->length)
        return LXB_STATUS_ERROR;
    size_t wanted = markup->length + length + 1u;
    if (wanted > markup->capacity) {
        size_t capacity = wanted > 256u ? wanted * 2u : 512u;
        char *grown = budget_realloc(markup->budget, markup->text, capacity);
        if (grown == NULL) return LXB_STATUS_ERROR;
        markup->text = grown;
        markup->capacity = capacity;
    }
    memcpy(markup->text + markup->length, data, length);
    markup->length += length;
    markup->text[markup->length] = '\0';
    return LXB_STATUS_OK;
}

static bool clip_markup_text(ClipMarkup *markup, const char *text)
{
    return clip_markup_add((const lxb_char_t *) text, strlen(text), markup)
        == LXB_STATUS_OK;
}

static bool clip_markup_span(ClipMarkup *markup, const char *before,
                             const char *text, size_t length,
                             const char *after)
{
    return clip_markup_text(markup, before)
        && clip_markup_add((const lxb_char_t *) text, length, markup)
               == LXB_STATUS_OK
        && clip_markup_text(markup, after);
}

static lxb_dom_node_t *layout_clip_path_element(const LayoutContext *context,
                                                const ClipShape *shape)
{
    if (context->document == NULL || context->document->html == NULL)
        return NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(context->document->html);
    size_t visited = 0;
    for (lxb_dom_node_t *node = root; node != NULL
         && visited < DOCUMENT_TRAVERSAL_NODE_LIMIT; visited++) {
        if ((visited & 255u) == 255u
            && !layout_cooperate((LayoutContext *) context, node)) {
            return NULL;
        }
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            lxb_dom_attr_t *attr = lxb_dom_interface_element(node)->attr_id;
            size_t length = 0;
            const lxb_char_t *id = attr == NULL ? NULL
                : lxb_dom_attr_value(attr, &length);
            if (id != NULL && length == shape->length
                && memcmp(id, shape->text, length) == 0) {
                const lxb_char_t *name = lxb_dom_element_local_name(
                    lxb_dom_interface_element(node), &length);
                return length == 8u && strncasecmp((const char *) name,
                                                   "clippath", 8u) == 0
                    ? node : NULL;
            }
        }
        lxb_dom_node_t *next = node->first_child;
        while (next == NULL && node != root) {
            next = node->next;
            node = node->parent;
        }
        node = next;
    }
    return NULL;
}

/* A path(), or the shapes of a clipPath element, as the outline the SVG
   decoder draws them with. A reference to nothing does not clip. */
__attribute__((noinline))
static void layout_clip_drawn(const LayoutContext *context,
    const ClipShape *shape, int width, int height, const int box[4],
    ClipShapeRegion *region)
{
    if (width <= 0 || height <= 0) return;
    ClipMarkup markup = {.budget = context->layout->budget};
    int inner[2] = {width - box[1] - box[3], height - box[0] - box[2]};
    char head[96];
    bool evenodd = shape->evenodd, written;
    snprintf(head, sizeof(head), "<svg width=\"%d\" height=\"%d\"><g",
             inner[0], inner[1]);
    written = clip_markup_text(&markup, head);
    if (shape->kind == CLIP_SHAPE_PATH) {
        written = written && clip_markup_span(&markup, "><path d=\"",
            shape->text, shape->length, "\"/>");
    } else {
        lxb_dom_node_t *path = layout_clip_path_element(context, shape);
        size_t length = 0;
        const char *units = path == NULL ? NULL
            : document_attribute(path, "clippathunits", &length);
        if (path != NULL && units == NULL)
            units = document_attribute(path, "clipPathUnits", &length);
        if (units != NULL && length == 17u
            && memcmp(units, "objectBoundingBox", 17u) == 0) {
            snprintf(head, sizeof(head), " transform=\"scale(%d %d)\"",
                     inner[0], inner[1]);
            written = written && clip_markup_text(&markup, head);
        }
        const char *transform = path == NULL ? NULL
            : document_attribute(path, "transform", &length);
        written = written && path != NULL && clip_markup_span(
            &markup, "><g transform=\"", transform == NULL ? "" : transform,
            transform == NULL ? 0 : length, "\">");
        for (lxb_dom_node_t *child = path == NULL ? NULL : path->first_child;
             child != NULL && written; child = child->next) {
            if (child->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
            const char *rule = document_attribute(child, "clip-rule",
                                                  &length);
            if (rule != NULL && length == 7u
                && memcmp(rule, "evenodd", 7u) == 0) evenodd = true;
            written = lxb_html_serialize_tree_cb(child, clip_markup_add,
                                                 &markup) == LXB_STATUS_OK;
        }
        written = written && clip_markup_text(&markup, "</g>");
    }
    written = written && clip_markup_text(&markup, "</g></svg>");
    ClipShapeOutline outline;
    clip_shape_outline_begin(&outline, context->layout->budget, width, height);
    outline.origin[0] = (float) box[3];
    outline.origin[1] = (float) box[0];
    outline.polygon.evenodd = evenodd;
    if (written && image_svg_outline(context->layout->budget, markup.text,
                                     clip_shape_outline_point, &outline)) {
        /* Shapes that enclose nothing hide the box. */
        region->empty = outline.polygon.count == 0 && !outline.failed;
        region->clips = clip_shape_outline_end(&outline, &region->polygon);
    } else budget_free(outline.budget, outline.polygon.vertex);
    budget_free(markup.budget, markup.text);
}

/* The region of a clip-path the style word does not hold itself. */
__attribute__((noinline))
static void layout_block_clip_shape(const LayoutContext *context,
    lxb_dom_node_t *node, const ComputedStyle *style, unsigned clip_path_type,
    int width, int height, ClipShapeRegion *region)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    ClipShape shape;
    *region = (ClipShapeRegion) {0};
    /* A path or a reference points into the value until it is resolved. */
    struct StyleLongValue *mark = context->sheet->long_values;
    bool rect = clip_path_type != STYLE_CLIP_PATH_CIRCLE
        && computed_style_clip_path_type(style) == STYLE_CLIP_PATH_NONE;
    char *value = clip_path_type == STYLE_CLIP_PATH_CIRCLE
        ? memcpy(small, "circle()", sizeof("circle()"))
        : style_retained_property_text(context->sheet, node,
              rect ? "clip" : "clip-path", rect ? 4 : 9, small);
    if (value == NULL
        || !(rect ? clip_shape_parse_rect(context->sheet, value, &shape)
                  : clip_shape_parse(context->sheet, value, &shape))) {
        style_long_values_end(context->sheet, mark);
        return;
    }
    int box[4] = {0};
    if (shape.box == CLIP_SHAPE_PADDING_BOX
        || shape.box == CLIP_SHAPE_CONTENT_BOX) {
        const StyleEdges *padding = &style->padding;
        bool content = shape.box == CLIP_SHAPE_CONTENT_BOX;
        box[0] = style->border.top + (content ? padding->top : 0);
        box[1] = style->border.right + (content ? padding->right : 0);
        box[2] = style->border.bottom + (content ? padding->bottom : 0);
        box[3] = style->border.left + (content ? padding->left : 0);
    } else if (shape.box == CLIP_SHAPE_MARGIN_BOX) {
        box[0] = -style->margin.top;
        box[1] = -style->margin.right;
        box[2] = -style->margin.bottom;
        box[3] = -style->margin.left;
    }
    if (shape.kind == CLIP_SHAPE_PATH || shape.kind == CLIP_SHAPE_REFERENCE)
        layout_clip_drawn(context, &shape, width, height, box, region);
    else
        clip_shape_resolve(context->sheet, &shape, width, height, box,
            (float) computed_style_font_size_fixed(style) / 64.0f,
            context->layout->budget, region);
    style_long_values_end(context->sheet, mark);
}

/* Fold a clip-path into the box's overflow clip. It clips both axes without
   making a scroll container. Returns true when the box's own paint shares
   the clip: the region is the path itself and no scroll offset can move it,
   or the path is empty. path_applies stays false when the path hides nothing
   or cannot be represented; the box is then clipped by its overflow alone. Out
   of layout_block_impl: only a box with a clip-path comes here. */
__attribute__((noinline))
static bool layout_block_clip_path(const LayoutContext *context,
    lxb_dom_node_t *node, const ComputedStyle *style,
    unsigned clip_path_type, StyleOverflowClipBox overflow_clip_box,
    int outer_width, int border_height, BlockClip *clip)
{
    ClipShapeRegion region = {0};
    bool shaped = clip_path_type == STYLE_CLIP_PATH_SHAPE
        || (clip_path_type == STYLE_CLIP_PATH_CIRCLE
            && outer_width != border_height);
    if (shaped) {
        layout_block_clip_shape(context, node, style, clip_path_type,
                                outer_width, border_height, &region);
        if (!region.empty && !region.clips) return false;
        if (region.polygon.count != 0) {
            region.code = layout_store_clip_polygon(context->layout,
                                                    &region.polygon);
            if (region.code == CLIP_SHAPE_CODE_NONE) return false;
        }
    }
    clip->path_applies = true;
    bool overflow_clips = clip->clips_x || clip->clips_y;
    bool overflow_scrolls = (clip->clips_x && !clip->clip_only_x
                             && clip->overflows_x)
        || (clip->clips_y && !clip->clip_only_y && clip->overflows_y);
    int overflow_clip_inset_right =
        overflow_clip_box == STYLE_OVERFLOW_CLIP_BORDER_BOX ? 0
        : style->border.right
          + (overflow_clip_box == STYLE_OVERFLOW_CLIP_CONTENT_BOX
             ? style->padding.right : 0);
    int overflow_clip_inset_bottom =
        overflow_clip_box == STYLE_OVERFLOW_CLIP_BORDER_BOX ? 0
        : style->border.bottom
          + (overflow_clip_box == STYLE_OVERFLOW_CLIP_CONTENT_BOX
             ? style->padding.bottom : 0);
    /* A clip-path never makes a scroll container: an axis clipped only
       by the path stays at scroll offset zero. */
    if (!clip->clips_x) clip->clip_only_x = !region.open[0];
    if (!clip->clips_y) clip->clip_only_y = !region.open[1];
    clip->clips_x |= !region.open[0];
    clip->clips_y |= !region.open[1];
    unsigned clip_path_inset = computed_style_clip_path_inset(style);
    bool percent = (style->clip_path_state
                    & STYLE_CLIP_PATH_INSET_PERCENT) != 0;
    unsigned used_percent = clip_path_inset < 50u ? clip_path_inset : 50u;
    int inset_x = percent
        ? (int) ((int64_t) outer_width * used_percent / 100)
        : (int) clip_path_inset;
    int inset_y = percent
        ? (int) ((int64_t) border_height * used_percent / 100)
        : (int) clip_path_inset;
    if (shaped) {
        inset_x = region.inset_x;
        inset_y = region.inset_y;
        clip->path_empty = region.empty;
    } else if (clip_path_type == STYLE_CLIP_PATH_CIRCLE) {
        inset_x = inset_y = 0;
    } else {
        /* Test the authored percentage before pixel rounding: half of
           an odd one-pixel box still leaves no visible area. */
        clip->path_empty = percent ? clip_path_inset >= 50u
            : inset_x >= outer_width - inset_x
                || inset_y >= border_height - inset_y;
    }
    int path_width = outer_width - 2 * inset_x;
    int path_height = border_height - 2 * inset_y;
    int path_radius = shaped ? 0
        : clip_path_type == STYLE_CLIP_PATH_CIRCLE
        ? (path_width < path_height ? path_width : path_height) / 2
        : (int) computed_style_clip_path_radius(style);
    /* The clip-path reference box is the border box. One clip region
       serves the box, so it is exact when the box's own overflow edge,
       if any, is that border box too. */
    bool path_exact = !overflow_clips
        || (clip->inset_left == 0 && overflow_clip_inset_right == 0
            && clip->inset_top == 0 && overflow_clip_inset_bottom == 0);
    if (path_exact) {
        clip->inset_left = inset_x;
        clip->inset_top = inset_y;
        if (!overflow_clips) clip->radius = 0;
    } else if (inset_x <= clip->inset_left
               && inset_x <= overflow_clip_inset_right
               && inset_y <= clip->inset_top
               && inset_y <= overflow_clip_inset_bottom) {
        /* The path encloses the overflow clip edge, which therefore
           bounds the descendants alone, asymmetric borders included. */
        clip->path_box = overflow_clip_box;
    } else {
        /* Approximate the intersection symmetrically. */
        clip->path_box = STYLE_OVERFLOW_CLIP_CONTENT_BOX;
        if (inset_x > clip->inset_left) clip->inset_left = inset_x;
        if (inset_y > clip->inset_top) clip->inset_top = inset_y;
    }
    if (path_radius > style_border_radius_maximum(clip->radius)) {
        clip->radius = path_radius;
    }
    /* A shape takes the place of the corner radii, so it needs the region
       to itself; beside another clip edge its bounds serve. */
    if (path_exact && region.code != 0) clip->radius = region.code;
    /* Unlike overflow, a clip-path applies to the element's own
       background, border, outline and native control ink as well. That
       paint shares the clip only when the region is the path itself and
       no scroll offset can move it; an empty path hides everything. */
    return clip->path_empty || (path_exact && !overflow_scrolls);
}

bool layout_add_picture_box(LayoutContext *context, lxb_dom_node_t *node,
                            const ComputedStyle *style, int x, int y,
                            int width, int height, size_t command_start,
                            size_t image_command, bool has_image,
                            size_t link_start, size_t control_start)
{
    LayoutDocument *layout = context->layout;
    BlockClip clip = {.path_box = STYLE_OVERFLOW_CLIP_BORDER_BOX};
    unsigned path = computed_style_clip_path_type(style);
    int client_width = width - style->border.left - style->border.right;
    int client_height = height - style->border.top - style->border.bottom;
    size_t start = image_command, end = image_command + (has_image ? 1u : 0u);
    size_t clipped = image_command;
    if (path != STYLE_CLIP_PATH_NONE
        && layout_block_clip_path(context, node, style, path,
                                  STYLE_OVERFLOW_CLIP_BORDER_BOX, width,
                                  height, &clip)) {
        start = command_start;
        end = clipped = layout->count;
    }
    if (!clip.path_applies) {
        clip.inset_left = style->border.left;
        clip.inset_top = style->border.top;
    }
    /* A frame's document is laid out for what its padding leaves. */
    bool frame = document_node_is_tag(node, LXB_TAG_IFRAME);
    int pad_x = style->padding.left + style->padding.right;
    int pad_y = style->padding.top + style->padding.bottom;
    if (!add_node_box(layout, node, x, y, width, height,
                      client_width, client_height,
                      client_width - (frame ? pad_x : 0),
                      client_height - (frame ? pad_y : 0),
                      pad_x, pad_y,
                      clip.clips_x, clip.clips_y, clip.radius, 0,
                      clip.inset_left, clip.inset_top,
                      clip.clip_only_x, clip.clip_only_y,
                      0, true, layout_pointer_transparent(style),
                      start, end, start, clipped,
                      link_start, layout->link_count,
                      control_start, layout->control_count)) return false;
    if (clip.path_applies)
        layout_finish_clip_path(context, node, false, clip.path_empty,
                                clip.path_box, command_start);
    if (computed_style_paint_stack_id(style) != 0)
        layout_apply_mask(context, node, style, command_start, (size_t) -1);
    return true;
}

/* The height a flex or grid line gave `node`, its item, in place of its own.
   True for a stretched grid item, which still has its margins to leave
   (layout_block_fit_grid_area). */
__attribute__((noinline))
static bool layout_block_take_assigned_height(const LayoutContext *context,
                                              const lxb_dom_node_t *node,
                                              ComputedStyle *style)
{
    bool grid_area = context->assigned_grid_node == node
        && context->assigned_grid_height_valid
        && !style->has_height
        && style->align_self != ALIGN_SELF_START
        && style->align_self != ALIGN_SELF_CENTER
        && style->align_self != ALIGN_SELF_END;
    if (grid_area) {
        style->has_height = true;
        style->height_percent = false;
        style->height = context->assigned_grid_height;
    }
    if (context->assigned_flex_node == node
        && context->assigned_flex_height != 0
        && !context->assigned_flex_minimum) {
        style->has_height = context->assigned_flex_height != -1;
        style->height_percent = false;
        style->height = context->assigned_flex_height == -2
            ? 0 : context->assigned_flex_height;
    } else if (context->assigned_flex_node == node
               && context->assigned_flex_minimum) {
        /* The floor stands in for a declared height it shrinks from. */
        style->has_height = false;
    }
    return grid_area;
}

/* A stretched grid item's margin box fills its area, so its margins and,
   for a content-box height, its edges come out of the area's height. */
__attribute__((noinline))
static void layout_block_fit_grid_area(ComputedStyle *style)
{
    int taken = style->margin.top + style->margin.bottom;
    if (!style->box_sizing_border_box)
        taken += style->padding.top + style->padding.bottom
            + style->border.top + style->border.bottom;
    style->height = style->height > taken ? style->height - taken : 0;
}

/* A row none of whose children is a cell (`td { display: block }`, the
   usual stacking of a table on a narrow screen) holds one anonymous cell
   with all of them, which is laid out as an ordinary block would be. */
static TILEFINCH_OUT_OF_LINE bool table_row_is_one_cell(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    LayoutBlockScratch *scratch)
{
    FlatItemIterator *children = &scratch->traversal.flat.iterator;
    FlatItem *child = &scratch->traversal.flat.item;
    bool any = false;
    flat_iterator_init(children, context, node, style);
    while (flat_iterator_next(children, child)) {
        if (child->style.out_of_flow || child->style.fixed_position) continue;
        if (!child->anonymous_text
            && child->style.display == DISPLAY_TABLE_CELL) return false;
        any = true;
    }
    return any;
}

/* The outer width of a box as wide as its contents: a content keyword, or a
   form control's automatic width, whatever its display. Out of
   layout_block_impl: ordinary blocks fill their container. */
__attribute__((noinline))
static int layout_block_content_sized_width(LayoutContext *context,
    lxb_dom_node_t *node, const ComputedStyle *parent,
    const ComputedStyle *style, bool positioned, int sizing_width,
    int outer_width)
{
    bool minimum = computed_style_width_min_content(style);
    bool maximum = computed_style_width_max_content(style);
    int measure_limit = maximum ? LAYOUT_COORDINATE_LIMIT : sizing_width;
    int intrinsic = minimum
        ? intrinsic_min_text_width_ignoring_own_width(
              context, node, parent, measure_limit)
        /* Positioned roots still own in-flow text. The ordinary
           intrinsic helper excludes them when measuring an ancestor. */
        : positioned
            ? intrinsic_positioned_width(context, node, parent, measure_limit)
            : intrinsic_text_width(context, node, parent, measure_limit);
    intrinsic += layout_own_margin_extra(context, node, parent, style)
        - style->margin.left - style->margin.right;
    if (intrinsic < 0) intrinsic = 0;
    return maximum || intrinsic < outer_width ? intrinsic : outer_width;
}

/* `bottom` within the limits that `min-content` and its like give a height:
   the bottom of the content itself. */
__attribute__((noinline))
static int layout_block_content_limits(const ComputedStyle *style,
                                       int natural, int bottom)
{
    bool minimum = style->min_height == STYLE_LENGTH_MIN_CONTENT;
    if (minimum && bottom < natural) return natural;
    return style->max_height == STYLE_LENGTH_MIN_CONTENT && bottom > natural
        && (minimum || style->min_height <= 0) ? natural : bottom;
}

/* Whether a positioned box's containing block lies outside `clip`, one of
   its ancestors, so that `clip` does not cut it off. */
static bool layout_box_escapes_clip(const LayoutNodeBox *box,
                                    const lxb_dom_node_t *clip)
{
    lxb_dom_node_t *at = box->node;
    unsigned distance = box->positioned_ancestor_distance;
    while (distance != 0 && at != NULL) {
        at = document_flat_parent(at);
        distance--;
        if (at == clip) return distance != 0;
    }
    return false;
}

static bool layout_node_in_empty_fixed(const LayoutDocument *layout,
                                       const lxb_dom_node_t *node)
{
    if (layout == NULL || node == NULL || layout->empty_fixed_count == 0)
        return false;
    for (size_t i = 0; i < layout->empty_fixed_count; i++) {
        if (layout_node_within(node, layout->empty_fixed_nodes[i]))
            return true;
    }
    return false;
}

/* Adds the end margins of a scroll container's own children in flow, and its
   end padding after them, to what it scrolls to: the farthest child on each
   axis decides, and only a flex or grid container needs the block axis. */
__attribute__((noinline))
static void layout_scroll_inflow_end(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    size_t box_start, int width, int left, int top, int *right, int *bottom)
{
    const LayoutDocument *layout = context->layout;
    const LayoutNodeBox *wide = NULL, *tall = NULL;
    for (size_t i = layout->node_box_count; i-- > box_start;) {
        const LayoutNodeBox *at = &layout->node_boxes[i];
        if (at->positioned_ancestor_distance != 0
            || document_flat_parent(at->node) != node) continue;
        if (wide == NULL || at->x + at->width > wide->x + wide->width)
            wide = at;
        if (tall == NULL || at->y + at->height > tall->y + tall->height)
            tall = at;
    }
    bool lines = style->display == DISPLAY_FLEX
        || style->display == DISPLAY_INLINE_FLEX
        || style->display == DISPLAY_GRID
        || style->display == DISPLAY_INLINE_GRID;
    for (unsigned axis = 0; axis < (lines ? 2u : 1u); axis++) {
        const LayoutNodeBox *box = axis == 0 ? wide : tall;
        if (box == NULL) continue;
        ComputedStyle child = layout_style_for_node(context, box->node, style);
        if (child.display == DISPLAY_INLINE
            || child.float_mode != FLOAT_NONE) continue;
        resolve_margin(context->sheet, &child, width);
        int end = axis == 0
            ? box->x + box->width + child.margin.right + style->padding.right
                - left
            : box->y + box->height + child.margin.bottom
                + style->padding.bottom - top;
        int *extent = axis == 0 ? right : bottom;
        if (end > *extent) *extent = end;
    }
}

/* The lowest edge of a block's scrollable overflow: `bottom`, or below it
   the lowest descendant that no box in between clips. What lies wholly before
   the left edge, `*text_right` at first, cannot be scrolled to, and a box
   placed against an ancestor of `scroller` does not scroll with it. Node boxes are in DOM
   post-order, so the walk goes backwards to meet a clipping box before what
   it clips, and passes over the commands of that subtree with it. */
static TILEFINCH_OUT_OF_LINE int layout_block_overflow_bottom(
    const LayoutDocument *layout, size_t command_start, size_t box_start,
    const lxb_dom_node_t *scroller, int bottom, int *text_right)
{
    int left = *text_right;
    bool text_only = box_start == layout->node_box_count;
    size_t command = layout->count, box = layout->node_box_count;
    const LayoutNodeBox *clip = NULL;
    for (;;) {
        size_t stop = command_start;
        const LayoutNodeBox *child = NULL;
        while (box > box_start && child == NULL) {
            const LayoutNodeBox *at = &layout->node_boxes[--box];
            if (at->command_start < command_start
                || at->command_end > layout->count
                || layout_node_in_empty_fixed(layout, at->node)
                || (at->command_start < at->command_end
                    && layout_command_is_fixed_descendant(
                           layout, at->command_start))) continue;
            bool clipped = clip != NULL
                && at->command_start >= clip->command_start
                && at->command_end <= clip->command_end
                && (at->command_start > clip->command_start
                    || at->command_end > clip->command_start
                    || layout_node_within(at->node, clip->node));
            if (clipped && !layout_box_escapes_clip(at, clip->node)) continue;
            if (!clipped && clip != NULL
                && at->command_end <= clip->command_start
                && !layout_node_within(at->node, clip->node)) clip = NULL;
            bool outside = scroller != NULL
                && layout_box_escapes_clip(at, scroller);
            int end = layout_add_coordinate(
                at->y, at->clips_y ? at->height : at->content_height);
            if (end > bottom && !outside
                && (scroller == NULL || at->width == 0
                    || at->x + (at->clips_x ? at->width : at->content_width)
                       > left)) bottom = end;
            if ((at->clips_y || outside) && !clipped) child = at;
        }
        if (child != NULL) stop = child->command_end;
        while (command > stop) {
            const DrawCommand *run = &layout->commands[--command];
            /* A box-shadow is ink overflow only: it never extends scrollable
               overflow (CSS Backgrounds 3 7.1, CSS Overflow 3 2.2). Counting
               it let weather.gov's shadowed <main> scroll 6px of body past
               its bottom edge. */
            if (run->type == DRAW_SHADOW_RECT
                || layout_command_is_fixed_descendant(layout, command))
                continue;
            /* A text-only block has no child box to report overflow. Measure
               the line runs here; ancestors inherit this through the normal
               clipped-subtree walk, never through an overflow:hidden child. */
            if (text_only && run->type == DRAW_TEXT
                && !draw_command_is_text_shadow(run)) {
                /* Spacing that pulls the end of the text in leaves its last
                   letter's ink outside, and ink does not scroll. */
                int spacing = draw_command_text_letter_spacing_fixed(run);
                int end = layout_add_coordinate(run->x, run->width);
                if (spacing < 0)
                    end = layout_add_coordinate(
                        end, layout_fixed_floor(spacing));
                if (end > *text_right) *text_right = end;
            }
            int end = layout_add_coordinate(run->y, run->height);
            if (end > bottom
                && (scroller == NULL || run->width == 0
                    || run->x + run->width > left)) bottom = end;
        }
        if (child == NULL) return bottom;
        clip = child;
        if (child->command_start < command) command = child->command_start;
    }
}

/* Flex directions as the lines of vertical text have them. */
static TILEFINCH_OUT_OF_LINE void layout_block_turn_axes(
    ComputedStyle *style, unsigned writing_mode)
{
    if (style->display == DISPLAY_FLEX || style->display == DISPLAY_INLINE_FLEX) {
        bool rtl = computed_style_direction_rtl(style);
        int gap = style->gap;
        style->gap = style->row_gap;
        style->row_gap = gap;
        if (style->flex_direction == FLEX_ROW || style->flex_direction == FLEX_ROW_REVERSE) {
            bool reverse = style->flex_direction == FLEX_ROW_REVERSE;
            style->flex_direction = reverse != rtl ? FLEX_COLUMN_REVERSE : FLEX_COLUMN;
        } else {
            /* The physical row placer already mirrors horizontal rows for
               RTL. Compensate here: direction reverses the vertical axis. */
            bool reverse = style->flex_direction == FLEX_COLUMN_REVERSE;
            bool right = writing_mode == STYLE_WRITING_VERTICAL_RL;
            style->flex_direction = (reverse != right) != rtl ? FLEX_ROW_REVERSE : FLEX_ROW;
            style->flex_wrap_reverse = style->flex_wrap_reverse != rtl;
        }
    }
    /* The half turn that makes sideways lines read upwards would put
       these upside down. A label meant to stand in a narrow column is
       cut off there rather than drawn over the next one. */
    if (style->individual_rotate_quadrants == 2) {
        style->individual_rotate_quadrants = 0;
        style->overflow_x_scroll = style->overflow_x_clip_only = true;
    }
}

/* `declared_content_height`, or more where a form control needs it: for its
   line, its rows or its native height. */
static TILEFINCH_OUT_OF_LINE int layout_block_control_height(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int borders, int declared_content_height, int *rows_height)
{
    int native_control_height = layout_control_default_height(node);
    if (!style->has_height && document_node_is_tag(node, LXB_TAG_INPUT)
        && native_control_height == 0) {
        /* Blockification does not remove the anonymous single-line value
           box. Match inline controls even when the value is empty or native
           appearance is disabled; padding/borders are added by normal flow. */
        int text_height = layout_control_line_height(context, node, style);
        if (declared_content_height < text_height)
            declared_content_height = text_height;
    }
    int textarea_rows_height = style->has_height ? 0
        : layout_textarea_rows_content_height(context, node, style);
    *rows_height = textarea_rows_height;
    if (textarea_rows_height > declared_content_height)
        declared_content_height = textarea_rows_height;
    if (!style->has_height && native_control_height > 0
        && textarea_rows_height == 0
        && !document_node_is_tag(node, LXB_TAG_TEXTAREA)
        && (style->appearance & STYLE_APPEARANCE_MASK) != APPEARANCE_NONE) {
        int native_content_height = native_control_height
            - style->padding.top - style->padding.bottom
            - borders;
        if (native_content_height < 1) native_content_height = 1;
        if (declared_content_height < native_content_height) {
            declared_content_height = native_content_height;
        }
    }
    return declared_content_height;
}

/* Makes the box the containing block of its positioned descendants, and of
   the fixed ones, where its style does. */
static TILEFINCH_OUT_OF_LINE void layout_block_contain_positioned(
    lxb_dom_node_t *node, const ComputedStyle *style, int outer_x,
    int outer_y, int box_y, int outer_width, int content_border_top,
    int declared_content_height, bool definite_height, PositionedBox *box)
{
    if (style->relative_position || style->sticky_position
        || style->out_of_flow || style->fixed_position
        || layout_style_establishes_fixed_containing_block(style)) {
        box->node = node;
        box->inline_host = NULL;
        box->direction_rtl =
            computed_style_direction_rtl(style);
        box->x = outer_x + style->border.left;
        box->y =
            layout_add_coordinate(box_y, content_border_top);
        box->width = outer_width - style->border.left
                                          - style->border.right;
        /* A definite min-height is already a valid lower bound for the
           padding-box containing block even while authored height remains
           auto. Publishing it here avoids incorrectly positioning a
           bottom-anchored asset against the viewport fallback. Normal-flow
           growth beyond that bound remains a later auto-height boundary. */
        box->height =
            definite_height || declared_content_height > 0
                ? declared_content_height + style->padding.top
                  + style->padding.bottom
                : 0;
        box->height_provisional = !definite_height;
        if (box->width < 0) {
            box->width = 0;
        }
    }
    if (layout_style_establishes_fixed_containing_block(style)) {
        box->fixed_node = node;
        box->fixed_direction_rtl =
            computed_style_direction_rtl(style);
        box->fixed_x = outer_x + style->border.left;
        box->fixed_y = layout_add_coordinate(
            outer_y, content_border_top);
        box->fixed_width =
            outer_width - style->border.left - style->border.right;
        box->fixed_height =
            definite_height || declared_content_height > 0
                ? declared_content_height + style->padding.top
                  + style->padding.bottom
                : 0;
        if (box->fixed_width < 0) {
            box->fixed_width = 0;
        }
    }
}

/* Paints a generated box that comes before the block's content, and moves
   the line below it. */
static TILEFINCH_OUT_OF_LINE bool layout_block_before_flow(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    LineState *line, const GeneratedPseudoFlow *before, int content_x,
    int content_width, CollapsedMargin *trailing_margin)
{
    int reduction = 0;
    if (block_parent_collapses_top(style)) {
        collapsed_margin_reset(trailing_margin,
                               before->margin_top);
        reduction = before->margin_top;
    } else {
        collapsed_margin_reset(trailing_margin,
                               before->margin_top);
    }
    int pseudo_y = layout_add_coordinate(
        layout_subtract_coordinate(line->y, reduction),
        before->margin_top);
    pseudo_y = layout_block_clear_floats_y(
        line, before->clear_mode, pseudo_y);
    int pseudo_width = content_width - before->margin_left
                       - before->margin_right;
    if (pseudo_width < 0) pseudo_width = 0;
    if (!paint_pseudo(
            context, node, style, PSEUDO_BEFORE,
            content_x + before->margin_left, pseudo_y,
            pseudo_width, before->border_height,
            SIZE_MAX, before->border_height, NULL)) {
        return false;
    }
    line->y = layout_add_coordinate(
        layout_add_coordinate(
            pseudo_y, before->border_height),
        before->margin_bottom);
    if (before->border_height == 0
        && !before->formatting_root) {
        line->y = layout_subtract_coordinate(
            line->y, collapsed_margin_add(
                trailing_margin, before->margin_bottom));
    } else {
        collapsed_margin_reset(trailing_margin,
                               before->margin_bottom);
    }
    /* The line after it holds none of what it painted. */
    line->command_start = context->layout->count;
    line->link_start = context->layout->link_count;
    line->control_start = context->layout->control_count;
    line->node_box_start = context->layout->node_box_count;
    return true;
}

/* Whether the block's children are table cells or rows without the boxes
   around them, and the columns of a table or of such rows. */
static TILEFINCH_OUT_OF_LINE TableTracks *layout_block_find_table(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    LayoutBlockScratch *scratch, int content_width, bool *css_table_row,
    bool *anonymous_cell_row)
{
    size_t cell_count = 0;
    bool have_explicit_row = false;
    bool only_table_cells = true;
    /* Outside a CSS table (display:table on a non-table element) only
       an all-cell run matters, so the first other child settles it:
       an ordinary block must not resolve every child's style twice
       (100+ references in one list were a 0.1 s stall on the PSP). */
    bool css_table_container = style->display == DISPLAY_TABLE
        && !document_node_is_tag(node, LXB_TAG_TABLE);
    FlatItemIterator *cell_scan = &scratch->traversal.flat.iterator;
    FlatItem *cell = &scratch->traversal.flat.item;
    flat_iterator_init(cell_scan, context, node, style);
    while (flat_iterator_next(cell_scan, cell)) {
        if (cell->style.out_of_flow || cell->style.fixed_position) {
            continue;
        }
        if (!cell->anonymous_text
            && cell->style.display == DISPLAY_TABLE_ROW) {
            have_explicit_row = true;
            break;
        }
        if (cell->anonymous_text
            || cell->style.display != DISPLAY_TABLE_CELL) {
            only_table_cells = false;
            if (!css_table_container
                && !document_node_is_tag(node, LXB_TAG_TABLE)) break;
        }
        cell_count++;
    }
    /* CSS table fix-up wraps consecutive improper children in one
       anonymous row, and each non-cell child in an anonymous cell. A
       run of table-cell children under an ordinary block also acquires
       anonymous table and row wrappers; when the run occupies the
       whole container, the used row layout is identical and needs no
       retained wrapper boxes. */
    bool anonymous_cells = only_table_cells && cell_count != 0;
    *anonymous_cell_row =
        anonymous_cells && style->display != DISPLAY_TABLE;
    *css_table_row = !have_explicit_row && cell_count != 0
                    && (anonymous_cells || css_table_container);
    /* Measure explicit rows together using their table's style. CSS
       anonymous rows retain their existing bounded fix-up. */
    if (style->display == DISPLAY_TABLE && (!css_table_container || have_explicit_row))
        return table_tracks_for_table(context, node, style, content_width);
    if (have_explicit_row)
        return table_tracks_for_rows(context, node, style, content_width);
    return NULL;
}

static bool layout_block_is_item(const ComputedStyle *parent)
{
    return parent != NULL
        && (parent->display == DISPLAY_FLEX
            || parent->display == DISPLAY_INLINE_FLEX
            || parent->display == DISPLAY_GRID
            || parent->display == DISPLAY_INLINE_GRID)
        && !block_clamps_lines(parent);
}

/* Starts the block's first line. `around` has the floats it shares with the
   blocks around it, or is NULL for a root of its own. */
static TILEFINCH_OUT_OF_LINE void layout_block_begin_line(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    LayoutBlockScratch *scratch, int content_x, int content_width,
    int content_y, int containing_height, bool multicolumn,
    bool clamped_vertical_box, const PositionedBox *around)
{
    LineState *line = &scratch->line;
    *line = (LineState) {
        .start_x = content_x,
        .base_left = content_x,
        .x = content_x,
        .right = content_x + content_width,
        .base_right = content_x + content_width,
        .y = content_y,
        .line_gap = 0,
        .strut_fixed = layout_inline_style_line_height_fixed(context, style),
        .strut_baseline = layout_inline_strut_baseline(context, style, node),
        .context = context,
        .atomics = &context->line_atomics,
        .atomic_base = context->line_atomics.count,
        .layout = context->layout,
        .command_start = context->layout->count,
        .link_start = context->layout->link_count,
        .control_start = context->layout->control_count,
        .node_box_start = context->layout->node_box_count,
        .text_align = computed_style_used_text_align(style),
        .text_align_last = style->text_align_last == 0
            ? TEXT_ALIGN_START
            : style->text_align_last == TEXT_ALIGN_JUSTIFY + 1u
            ? TEXT_ALIGN_JUSTIFY
            : text_align_side(style, style->text_align_last - 1u),
        .justify = style->text_align == TEXT_ALIGN_JUSTIFY,
        .never_wraps = style->white_space_mode == WHITE_SPACE_NOWRAP
            || style->white_space_mode == WHITE_SPACE_PRE,
        .gap_base = context->line_gap_count,
        .direction_rtl = computed_style_direction_rtl(style),
        .inline_overflow_ellipsis = computed_style_text_overflow_ellipsis(style)
            && (computed_style_overflow_x_hidden(style)
                || style->overflow_x_clip_only),
        .positioned_box = scratch->descendant_positioned_box,
        .containing_height = containing_height,
        .floats_enabled = true,
        .first_inline_block_collapses_top =
            !multicolumn && block_parent_collapses_top(style)
    };
    /* The lines of a block in the clamped box's own flow count too. */
    if (clamped_vertical_box) {
        scratch->line_clamp = (LayoutLineClamp) {
            .limit = (uint8_t) computed_style_line_clamp(style)
        };
        context->line_clamp = &scratch->line_clamp;
    } else if (around == NULL || multicolumn) {
        context->line_clamp = NULL;
    }
    line->clamp = context->line_clamp;
    /* A block of the same context shares the floats around it and adds its
       own after them; a formatting root begins with none. */
    uint32_t inherited_float_count = around == NULL
        ? 0 : around->float_count;
    line->float_base = around == NULL ? 0 : around->float_base;
    if (inherited_float_count == 0
        || line->float_base + inherited_float_count
               != context->float_pool_count) {
        inherited_float_count = 0;
        line->float_base = (uint32_t) context->float_pool_count;
    }
    line->float_count = line->float_inherited = inherited_float_count;
    update_float_band(line);
    int text_indent = 0;
    if (!style_length_resolve(
            context->sheet, style->text_indent,
            content_width, &text_indent)) {
        text_indent = 0;
    }
    line->first_line_indent = text_indent;
    line->start_x += text_indent;
    line_cursor_set(line, line->start_x);
}

/* Places the items of a grid, a flex row or a table row. */
static TILEFINCH_OUT_OF_LINE bool layout_block_items_section(
    LayoutContext *context, const ComputedStyle *parent,
    const LayoutBlockFlowState *flow, bool table_row, bool css_table_row,
    bool anonymous_cell_row, bool assigned_minimum_basis,
    bool ratio_or_contained)
{
    ComputedStyle *style = flow->style;
    LayoutBlockFrame frame = {
        .node = flow->node,
        .style = flow->style,
        .scratch = flow->scratch,
        .line = flow->line,
        .descendant_positioned_box = flow->descendant_positioned_box,
        .content_x = flow->content_x,
        .content_width = flow->content_width,
        .child_containing_height = flow->child_containing_height,
        .declared_content_height = flow->declared_content_height,
        .definite_height = flow->definite_height
            || (flow->flex_container && assigned_minimum_basis),
        /* A definite min-height constrains the grid's available block
           space even though it does not make descendant percentage
           heights definite. Flex tracks may consume that floor; ordinary
           percentage tracks retain the authored-height rule. */
        .grid_minimum_block_size = flow->grid
            && !style->has_height && flow->declared_content_height > 0
            && ((style->min_height > 0
                 && (!style->min_height_percent || flow->containing_height > 0))
                || ratio_or_contained
                || (context->assigned_flex_node == flow->node
                    && context->assigned_flex_minimum)),
        .stretchable = layout_block_is_item(parent)
            || (parent != NULL && parent->display == DISPLAY_CONTENTS)
            || (style->has_height && style->height_percent),
        .replaced_content = flow->replaced_content,
        .grid = flow->grid,
        .flex_row = flow->flex_row,
        .reverse_row = style->flex_direction == FLEX_ROW_REVERSE,
        .table_row = table_row,
        .css_table_row = css_table_row,
        .anonymous_cell_row = anonymous_cell_row
    };
    int content_y = flow->line->y;
    if (flow->grid && !layout_block_grid_section(context, &frame)) return false;
    if (flow->flex_row && !layout_block_flexrow_section(context, &frame)) {
        return false;
    }
    if (flow->flex_row && !flow->replaced_content
        && !layout_positioned_flex_children(context, &frame, content_y))
        return false;
    return true;
}

static bool layout_block_impl(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *parent, int x, int y,
                              int width, int containing_height,
                              bool assigned_width,
                              const PositionedBox *positioned_box,
                              int *bottom, LayoutBlockScratch *scratch,
                              bool share_floats)
{
    if (context->cancelled || !layout_cooperate(context, node)) return false;
    /* The caller's container decides whether this box inherits an enclosing
       link; this box is then the container for its own descendants. The
       wrapper restores the caller's value. */
    lxb_dom_node_t *link_container = context->link_container;
    context->link_container = node;
    size_t node_command_start = context->layout->count;
    size_t node_link_start = context->layout->link_count;
    size_t node_control_start = context->layout->control_count;
    size_t node_box_start = context->layout->node_box_count;
    bool cut_before = context->preview_truncated;
    ComputedStyle *style = &scratch->style;
    const LayoutAnchorActive *anchor_active =
        layout_anchor_active_for(context, node);
    if (anchor_active != NULL) *style = *anchor_active->style;
    else layout_style_for_node_into(context, node, parent, style);
    bool flex_or_grid_item = layout_block_is_item(parent);
    /* A hidden input has no CSS box even when its parent establishes flex or
       grid formatting.  Waiting until control painting is too late: its
       value text has already become a draw command by then. */
    if (layout_node_is_hidden_input(node)) {
        *bottom = y;
        return true;
    }
    /* Flex row/column follow the inline/block axes. The current text layout
       remains horizontal, but mapping the flex axis here gives vertical
       writing modes their correct physical sizing and ordering without
       changing the authored value exposed through CSSOM. */
    unsigned writing_mode = computed_style_writing_mode(style);
    if (writing_mode != STYLE_WRITING_HORIZONTAL_TB) {
        layout_block_turn_axes(style, writing_mode);
    }
    bool textarea = document_node_is_tag(node, LXB_TAG_TEXTAREA);
    if (textarea) layout_textarea_used_style(node, style);
    if (document_node_is_tag(node, LXB_TAG_SELECT)
        && (style->has_width || assigned_width)
        && !document_select_list_box(node)) {
        /* The label is one line, cut off where the content box ends. */
        style->overflow_x_scroll = style->overflow_x_clip_only = true;
        style->overflow_clip_margin = STYLE_OVERFLOW_CLIP_CONTENT_BOX
            << STYLE_OVERFLOW_CLIP_BOX_SHIFT;
    }
    bool assigned_grid_area = (context->assigned_grid_node == node
                               || context->assigned_flex_node == node)
        && layout_block_take_assigned_height(context, node, style);
    /* Percentage padding and margins refer to the width of the containing
       block. For an out-of-flow box that is its positioned ancestor's padding
       box (or the fixed containing block), not the flow width it was reached
       through. */
    int percentage_basis = width;
    bool assigned_basis = context->percentage_basis_node == node;
    if (assigned_basis) {
        percentage_basis = context->percentage_basis_width;
        context->percentage_basis_node = NULL;
    }
    /* A modal dialog or popover belongs to the screen, whatever ancestor
       other fixed boxes belong to. */
    bool fixed_captured = style->fixed_position
        && positioned_box->fixed_node != NULL
        && style_top_layer(node) == STYLE_TOP_LAYER_NONE;
    if (style->fixed_position) {
        percentage_basis = fixed_captured
            ? positioned_box->fixed_width : context->layout->width;
    } else if (style->out_of_flow) {
        percentage_basis = positioned_box->width;
    }
    bool anchor_imcb_active = anchor_active != NULL;
    if (anchor_imcb_active) {
        percentage_basis = anchor_active->imcb_w;
    }
    resolve_padding(context->sheet, style, percentage_basis);
    resolve_margin(context->sheet, style, percentage_basis);
    table_collapse_outer_edges(context, node, style);
    if (assigned_grid_area)
        layout_block_fit_grid_area(style);
    /* Set only by layout_read_trace_environment, which TILEFINCH_NO_TRACE
       compiles out; the constant lets both class-trace blocks below compile
       out of shipping builds as well. */
    const char *trace_class = TILEFINCH_TRACE_COMPILED_IN != 0
        ? context->layout->trace_layout_class : NULL;
    if (trace_class != NULL && trace_class[0] != '\0') {
        size_t class_length = 0, parent_class_length = 0;
        const char *class_name = document_attribute(
            node, "class", &class_length);
        const char *parent_class = node->parent == NULL ? NULL
            : document_attribute(node->parent, "class",
                                 &parent_class_length);
        if (class_name != NULL
            && strstr(class_name, trace_class) != NULL) {
            fprintf(stderr,
                    "layout-class class=%.*s parent=%.*s display=%d "
                    "float=%d clear=%d flex=%d/%d/%u basis=%d/%d/%d "
                    "gap=%d x=%d y=%d width=%d assigned=%d "
                    "declared=%d/%d min=%d max=%d margin=%d/%d "
                    "padding=%d/%d overflow=%d/%d color=%06x\n",
                    (int) class_length, class_name,
                    (int) parent_class_length,
                    parent_class == NULL ? "" : parent_class,
                    style->display, style->float_mode, style->clear_mode,
                    style->flex_direction, style->flex_grow,
                    style->flex_shrink, style->has_flex_basis,
                    style->flex_basis_percent, style->flex_basis_offset,
                    style->gap,
                    x, y, width, assigned_width,
                    style->has_width, style->width, style->min_width,
                    style->max_width, style->margin.left, style->margin.right,
                    style->padding.left, style->padding.right,
                    style->overflow_x_scroll, style->overflow_y_scroll,
                    (unsigned) style->color);
        }
    }
    /* CSS Overflow propagates a block body's overflow to the viewport when
       the HTML root remains visible in both axes. The body's used overflow
       is visible in that case: it must contribute to the document scroller,
       not become a viewport-sized nested clip. */
    bool root_body_overflow_propagated = parent != NULL
        && document_node_is_tag(node, LXB_TAG_BODY) && node->parent != NULL
        && document_node_is_tag(node->parent, LXB_TAG_HTML)
        && !parent->overflow_x_scroll && !parent->overflow_y_scroll;
    if (root_body_overflow_propagated) {
        style->overflow_x_scroll = false;
        style->overflow_y_scroll = false;
        style->overflow_x_clip_only = false;
        style->overflow_y_clip_only = false;
    }
    if ((style->color_alpha < 255 || style->opacity < 255)
        && LAYOUT_TRACE(context->layout, PAINT)
        && context->trace_paint_lines++ < 64) {
        size_t id_length = 0, class_length = 0;
        const char *id = document_attribute(node, "id", &id_length);
        const char *class_name = document_attribute(node, "class",
                                                     &class_length);
        fprintf(stderr, "layout-block-alpha color=%u opacity=%u id=%.*s "
                "class=%.*s\n", style->color_alpha, style->opacity,
                (int) id_length, id == NULL ? "" : id,
                (int) class_length, class_name == NULL ? "" : class_name);
    }
    if (style->display == DISPLAY_NONE
        || style->display == DISPLAY_TABLE_COLUMN || style->hidden) {
        *bottom = y;
        return true;
    }
    bool positioned = style->out_of_flow || style->fixed_position;
    if (!positioned && layout_preview_limit_reached(context, y)) {
        *bottom = y;
        return true;
    }
    if (style->fixed_position && !layout_add_backdrop(context, node, style))
        return false;
    int positioning_width = positioned ? percentage_basis
                                       : positioned_box->width;
    int viewport_height = context->layout->viewport.css_height > 0
                          ? context->layout->viewport.css_height : 272;
    int positioning_height = style->fixed_position
        ? (fixed_captured && positioned_box->fixed_height > 0
               ? positioned_box->fixed_height : viewport_height)
        : (positioned_box_height_known(positioned_box)
               ? positioned_box->height : viewport_height);
    if (anchor_imcb_active) {
        positioning_width = anchor_active->imcb_w;
        positioning_height = anchor_active->imcb_h;
    }
    /* Percentage sizes of positioned boxes use their positioned containing
       block, not the normal-flow height passed through intermediate nodes.
       Flex-assigned parents can have a definite used height without an
       authored height on those intermediate flow paths. */
    if (positioned) containing_height = positioning_height;
    if (containing_height <= 0
        && ((style->has_height && style->height_percent)
            || (style->min_height_percent && style->min_height > 0)))
        context->unresolved_height_count++;
    else if (style->has_height && style->height_percent)
        context->percent_height_count++;
    BlockInsets insets = {style->left, style->right, style->top, style->bottom};
    if (style->inset_percent_mask != 0)
        layout_block_resolve_insets(context->sheet, style,
            style->relative_position ? percentage_basis : positioning_width,
            style->relative_position ? containing_height : positioning_height,
            &insets);
    int resolved_left = insets.left, resolved_right = insets.right,
        resolved_top = insets.top, resolved_bottom = insets.bottom;
    bool positioned_replaced = positioned && !assigned_width
        && (!style->has_width
            || (!style->has_height && style->has_top && style->has_bottom))
        && layout_replaced_sized(context, node, style);
    bool opposing_width = positioned && !style->has_width
                          && style->has_left && style->has_right
                          && !positioned_replaced
                          && (anchor_imcb_active || !positioned_self_aligned(
                                  computed_style_justify_self(style)))
                          && layout_ratio_outer_width(context, node, parent,
                                 style, positioning_width, 0) == 0;
    int opposing_outer_width = positioning_width - resolved_left
                               - resolved_right - style->margin.left
                               - style->margin.right;
    if (opposing_outer_width < 0) opposing_outer_width = 0;
    bool opposing_height = positioned && !style->has_height
                           && style->has_top && style->has_bottom
                           && !positioned_replaced
                           && (anchor_imcb_active
                               || !positioned_self_aligned(style->align_self));
    int opposing_outer_height = positioning_height - resolved_top
                                - resolved_bottom - style->margin.top
                                - style->margin.bottom;
    if (opposing_outer_height < 0) opposing_outer_height = 0;
    /* A flex or grid item establishes an independent formatting context:
       its children's margins stay inside it. */
    if (flex_or_grid_item && style->display == DISPLAY_BLOCK)
        style->margins_contained = 1;
    context->margin_collapse_basis = width;
    int exposed_top_margin = layout_block_collapsed_block_top_margin(
        context, node, style, collapse_walk_origin(context));
    int outer_y = layout_add_coordinate(y, exposed_top_margin);
    int margin_left = style->margin.left;
    int margin_right = style->margin.right;
    /* Out-of-flow percentages use the positioned containing block. A fixed
       child of a shrink-wrapped flex item is still viewport-wide at 100%. */
    int sizing_width = positioned ? positioning_width : width;
    int outer_width = sizing_width - margin_left - margin_right;
    int replaced_auto_width = assigned_width
        || (positioned && !positioned_replaced)
        ? 0 : layout_block_replaced_auto_width(
                  context, node, parent, style, positioned, flex_or_grid_item,
                  outer_width, containing_height);
    if (opposing_width) {
        outer_width = opposing_outer_width;
    } else if (positioned_replaced && replaced_auto_width > 0) {
        outer_width = replaced_auto_width;
    } else if (positioned && !assigned_width && !style->has_width
               && opposing_height && style->aspect_width > 0
               && style->aspect_height > 0) {
        int edges = style->box_sizing_border_box ? 0
            : style->padding.top + style->padding.bottom
              + style->border.top + style->border.bottom;
        outer_width = tilefinch_mul_div_int(
            opposing_outer_height > edges ? opposing_outer_height - edges : 0,
            style->aspect_width, style->aspect_height);
        if (edges != 0)
            outer_width += style->padding.left + style->padding.right
                + style->border.left + style->border.right;
    } else if (positioned && !assigned_width && !style->has_width) {
        int taken = (style->has_left ? resolved_left : 0)
            + (style->has_right ? resolved_right : 0);
        if (!style->has_left && !style->has_right)
            taken = x - (fixed_captured ? positioned_box->fixed_x
                : style->fixed_position ? 0 : positioned_box->x);
        outer_width = layout_block_shrink_positioned(
            context, node, parent, style, sizing_width, outer_width,
            anchor_imcb_active ? 0 : taken);
    } else if (!assigned_width
               && (style->width_max_content
                   || (!style->has_width && !flex_or_grid_item
                       && layout_block_is_form_control(node)))) {
        outer_width = layout_block_content_sized_width(
            context, node, parent, style, positioned, sizing_width, outer_width);
    } else if (!assigned_width && style->display == DISPLAY_TABLE
               && !style->has_width) {
        /* The principal table box uses the automatic table algorithm; it is
           not an ordinary block that fills its containing block. Captions,
           cell widths, padding, and borders all contribute through the
           shared max-content measurement. */
        int intrinsic = table_intrinsic_width(
            context, node, style, sizing_width, false);
        if (intrinsic > 0 && intrinsic < outer_width) outer_width = intrinsic;
    } else if (replaced_auto_width > 0) {
        outer_width = replaced_auto_width;
    } else if (!assigned_width && style->has_width) {
        int requested = resolve_declared_length(
            context->sheet, style->width, style->width_percent,
            sizing_width);
        int edges = style->padding.left + style->padding.right
                    + style->border.left + style->border.right;
        outer_width = style->box_sizing_border_box
                      ? requested : requested + edges;
    }
    bool has_maximum_width = false;
    outer_width = constrain_border_box_width(
        context, node, parent, style,
        assigned_basis ? percentage_basis : sizing_width, outer_width,
        &has_maximum_width);
    if (style->display == DISPLAY_TABLE && !assigned_width)
        outer_width = table_used_width(context, node, style, outer_width);
    int free_margin = sizing_width - outer_width
                      - margin_left - margin_right;
    if (free_margin < 0) free_margin = 0;
    if (style->margin_left_auto && style->margin_right_auto) {
        margin_left += free_margin / 2;
    } else if (style->margin_left_auto) {
        margin_left += free_margin;
    }
    int outer_x = layout_add_coordinate(
        x + margin_left, flex_or_grid_item ? 0
            : layout_block_start_offset(parent, style, sizing_width
                  - outer_width - margin_left - margin_right));

    LayoutBlockPaintPlan paint_plan;
    size_t decoration_start = context->layout->count;
    if (!layout_block_emit_decoration(context, node, style, parent, outer_x, outer_y,
                                      outer_width, &paint_plan)) {
        return false;
    }
    LayoutOutsideParts *outside = &scratch->outside;
    outside->active = false;
    if ((node->local_name == LXB_TAG_TABLE
         || node->local_name == LXB_TAG_FIELDSET)
        && !layout_outside_begin(context, node, style, positioned_box, outer_x,
                                 outer_width, decoration_start, &outer_y,
                                 outside)) return false;
    size_t before_insertion_index = context->layout->count;
    size_t scroll_command_start = before_insertion_index;

    bool collapsed_table_cell =
        style->display == DISPLAY_TABLE_CELL
        && table_cell_uses_collapsed_geometry(context, node);
    int content_border_left = collapsed_table_cell
        ? (style->border.left + 1) / 2 : style->border.left;
    int content_border_right = collapsed_table_cell
        ? style->border.right / 2 : style->border.right;
    int content_border_top = collapsed_table_cell
        ? (style->border.top + 1) / 2 : style->border.top;
    int content_border_bottom = collapsed_table_cell
        ? style->border.bottom / 2 : style->border.bottom;
    int content_x = layout_add_coordinate(
        layout_add_coordinate(outer_x, content_border_left),
        style->padding.left);
    int content_width = outer_width - content_border_left
                        - content_border_right
                        - style->padding.left - style->padding.right;
    if (content_width < 0) content_width = 0;
    int ratio_width = style->box_sizing_border_box && style->aspect_width > 0
        && (!style->has_height
            || (style->height_percent && containing_height <= 0))
        ? outer_width : content_width;
    /* An auto block size laid out without the box's children: what a
       `size` container's queries read (size containment). -1: definite. */
    int contained_height = -1;
    if ((context->container_live || context->layout->retain_container_padding)
        && !opposing_height
        && !(style->has_height && style->height != STYLE_LENGTH_NONE
             && (!style->height_percent || containing_height > 0))) {
        contained_height = style_content_height(
            context->sheet, style, ratio_width, containing_height);
    }
    /* Before any descendant is styled: its container queries then answer
       against this box, not the previous pass's (style.h). */
    if (context->container_live) {
        style_container_live_update(
            (Stylesheet *) context->sheet, node, content_width,
            contained_height);
    }
    MulticolumnLayout multicolumn = multicolumn_prepare(
        context, node, style, content_width);
    if (context->cancelled) return false;
    style->gap = computed_style_resolve_gap(style->gap, content_width);
    TableTracks *own_table_tracks = NULL;
    int declared_content_height = opposing_height
        ? opposing_outer_height - style->padding.top - style->padding.bottom
          - content_border_top - content_border_bottom
        : style_content_height(context->sheet, style, ratio_width,
                               containing_height);
    int contained_content = opposing_height ? -1
        : layout_contained_size(context, node, style, true);
    if (contained_content >= 0 && !(style->has_height
            && style->height != STYLE_LENGTH_NONE
            && (!style->height_percent || containing_height > 0))
        && !(style->aspect_width > 0 && style->aspect_height > 0))
        declared_content_height = layout_contained_height(
            context, style, contained_content, containing_height);
    else contained_content = -1;
    if (context->assigned_flex_node == node && context->assigned_flex_minimum
        && style->min_height_auto) {
        int floor = context->assigned_flex_height;
        if (style->box_sizing_border_box)
            floor -= content_border_top + content_border_bottom
                + style->padding.top + style->padding.bottom;
        if (floor > declared_content_height) declared_content_height = floor;
    }
    /* A legend is in the height of its fieldset. */
    if (outside->active && node->local_name == LXB_TAG_FIELDSET)
        declared_content_height -= outer_y - outside->box_y;
    if (declared_content_height < 0) declared_content_height = 0;
    bool content_visibility_hidden = style->content_visibility
        == STYLE_CONTENT_VISIBILITY_HIDDEN;
    int textarea_rows_height = 0;
    declared_content_height = layout_block_control_height(
        context, node, style, content_border_top + content_border_bottom,
        declared_content_height, &textarea_rows_height);
    bool assigned_minimum_basis = context->assigned_flex_node == node
        && context->assigned_flex_minimum
        && context->assigned_flex_height > 0 && containing_height > 0;
    bool definite_height = opposing_height || (style->has_height
        && style->height != STYLE_LENGTH_NONE
        && (!style->height_percent || containing_height > 0));
    bool ratio_height = !definite_height && style->aspect_width > 0
        && style->aspect_height > 0;
    style->row_gap = computed_style_resolve_gap(
        style->row_gap, definite_height ? declared_content_height : 0);
    int child_containing_height = definite_height
                                  ? declared_content_height : 0;
    if (assigned_minimum_basis) {
        /* The used flex main size is a definite basis even when a larger
           automatic minimum may let the item itself grow. */
        child_containing_height = declared_content_height;
    } else if (ratio_height) {
        /* So is a height the width gives through aspect-ratio, though the
           content may still make the box taller (CSS Sizing 4 5.1). */
        child_containing_height = declared_content_height;
    }
    /* Only an authored definite height propagates a percentage-height basis.
       Positioned descendants still use their separate initial containing
       block; an auto-height body is not itself the viewport. */
    PositionedBox *descendant_positioned_box =
        &scratch->descendant_positioned_box;
    *descendant_positioned_box = *positioned_box;
    scratch->anchor_job_mark = context->anchors == NULL
        ? 0 : layout_anchor_job_count(context);
    layout_block_contain_positioned(
        node, style, outer_x, outer_y,
        /* The captions are in the box of a table, a legend is not. */
        outside->active && node->local_name == LXB_TAG_TABLE
            ? outside->box_y : outer_y,
        outer_width, content_border_top, declared_content_height,
        definite_height, descendant_positioned_box);
    bool clamped_vertical_box = block_clamps_lines(style);
    LineState *line = &scratch->line;
    /* CSS 2.1 9.4.1/9.5: floats of an enclosing context never intrude
       into a formatting context root (the root itself was already placed
       beside them), so its lines start with no exclusions. Passing them in
       let unrelated earlier floats shift its content and use up the
       bounded active-float slots, dropping the root's own floats.
       A flex/grid item establishes an independent formatting context
       even if its own children use ordinary block layout. */
    bool contains_floats = flex_or_grid_item || block_contains_own_floats(style);
    layout_block_begin_line(
        context, node, style, scratch, content_x, content_width,
        layout_add_coordinate(
            layout_add_coordinate(outer_y, content_border_top),
            style->padding.top),
        child_containing_height, multicolumn.active, clamped_vertical_box,
        contains_floats ? NULL : positioned_box);
    uint32_t inherited_float_count = line->float_inherited;
    if (!textarea && (context->document_bidi_text_present
        || context->document_bidi_markup_present
        || (context->sheet != NULL
            && context->sheet->has_bidi_declarations))) {
        scratch->bidi_flow = layout_bidi_flow_create(
            context, node, style, NULL, 0, &line->bidi_pipeline_expected);
        line->bidi_flow = scratch->bidi_flow;
    }

    /*
     * Adjacent child margins collapse in a block formatting context even
     * when the container's own edge does not share those margins.  A table
     * cell, flow-root and inline-block collapse sibling margins internally,
     * but block_parent_collapses_{top,bottom}() still prevents the result
     * escaping through the container edge.
     */
    bool margin_collapse_context =
        !multicolumn.active
        && (style->display == DISPLAY_BLOCK
            || style->display == DISPLAY_INLINE
            || style->display == DISPLAY_FLOW_ROOT
            || style->display == DISPLAY_INLINE_BLOCK
            || style->display == DISPLAY_TABLE_CELL);
    bool first_flow_content = true;
    CollapsedMargin trailing_margin = {0};
    int flow_bottom_margin = style->margin.bottom;
    GeneratedPseudoFlow before_pseudo_flow = {0};
    GeneratedPseudoFlow after_pseudo_flow = {0};
    /* Generated content flows with the box's inline content in every
       block container, not only display:block -- an inline-block li's
       ::after separator belongs after its last line, not at the box
       origin (Minerva's hlist footers). An inline box laid out here is a
       float, a positioned box or an item: a block container as well. */
    if (!content_visibility_hidden
        && ((style->display == DISPLAY_BLOCK
         || style->display == DISPLAY_INLINE
         || style->display == DISPLAY_FLOW_ROOT)
            || style->display == DISPLAY_INLINE_BLOCK
            || style->display == DISPLAY_TABLE_CELL
            || clamped_vertical_box)) {
        before_pseudo_flow = generated_pseudo_flow(
            context, node, style, PSEUDO_BEFORE,
            content_width, child_containing_height);
        after_pseudo_flow = generated_pseudo_flow(
            context, node, style, PSEUDO_AFTER,
            content_width, child_containing_height);
    }
    if (before_pseudo_flow.active || after_pseudo_flow.active) {
        /* Generated block fragments need their own fragmentation records.
           Keep this bounded path on ordinary direct block children. */
        multicolumn.active = false;
        line->first_inline_block_collapses_top =
            block_parent_collapses_top(style);
        margin_collapse_context =
            style->display == DISPLAY_BLOCK
            || style->display == DISPLAY_INLINE
            || style->display == DISPLAY_FLOW_ROOT
            || style->display == DISPLAY_INLINE_BLOCK
            || style->display == DISPLAY_TABLE_CELL;
    }
    if (before_pseudo_flow.active) {
        if (!layout_block_before_flow(context, node, style, line,
                                      &before_pseudo_flow, content_x,
                                      content_width, &trailing_margin))
            return false;
        first_flow_content = false;
    }
    bool generates_items = layout_generates_items(style);
    bool before_flex_item = generates_items && layout_generated_flex_in_flow(
        context, node, style, PSEUDO_BEFORE);
    bool after_flex_item = generates_items && layout_generated_flex_in_flow(
        context, node, style, PSEUDO_AFTER);
    bool before_pseudo_flowed_inline = before_flex_item;
    if (!content_visibility_hidden && !before_flex_item && !before_pseudo_flow.active
        && !flow_generated_inline_pseudo(
            context, node, style, PSEUDO_BEFORE, line, NULL, 0, NULL,
            &before_pseudo_flowed_inline)) {
        return false;
    }
    if (before_pseudo_flowed_inline) first_flow_content = false;

    bool replaced_image = false;
    if ((style->generated_image || layout_replaced_element_tag(node))
        && !layout_block_replaced_section(
               context, node, parent, style, line, content_x, content_width,
               percentage_basis, containing_height,
               assigned_width && (!style->has_width
                                  || node->local_name == LXB_TAG_SVG),
               paint_plan.border_radius_code, &replaced_image)) {
        return false;
    }

    bool replaced_mask = false;
    if ((paint_plan.element_mask != NULL || paint_plan.mask_layer != NULL)
        && !layout_block_mask_section(
               context, node, style, line, content_x, content_width,
               containing_height, &paint_plan, &replaced_mask)) {
        return false;
    }
    bool missing_image_alt = false;
    if (document_node_is_tag(node, LXB_TAG_IMG) && !replaced_image
        && !layout_block_missing_image_alt(
               context, node, style, line, &missing_image_alt)) {
        return false;
    }
    bool replaced_content = style->generated_image || replaced_image || replaced_mask
        || missing_image_alt
        || textarea
        || document_node_is_tag(node, LXB_TAG_PROGRESS)
        || document_node_is_tag(node, LXB_TAG_METER)
        || content_visibility_hidden;
    if (textarea && !content_visibility_hidden
        && !layout_textarea_flow(context, node, style, line)) return false;

    if (!replaced_content) {
        size_t placeholder_length = 0;
        const char *placeholder = document_attribute(
            node, document_node_is_tag(node, LXB_TAG_OPTGROUP)
                ? "label" : "data-placeholder", &placeholder_length);
        if (placeholder != NULL && placeholder_length != 0
            && !flow_text(context, line, placeholder, placeholder_length,
                          style, NULL, 0, NULL)) return false;
        if (document_node_is_tag(node, LXB_TAG_DETAILS)
            && document_details_summary(node) == NULL
            && !layout_details_label(context, node, style, line)) return false;
    }

    /* CSS renders markers only on display:list-item boxes; an li
       restyled to block, inline-block, flex, etc. loses its marker (tab
       bars, Wikipedia's menu drawer rows). */
    int marker_height = 0;
    if (style->list_item
        && style->display == DISPLAY_BLOCK
        && !layout_block_list_marker(context, node, style, line, content_x,
                                     &marker_height)) {
        return false;
    }

    bool table_row = style->display == DISPLAY_TABLE_ROW
        && !table_row_is_one_cell(context, node, style, scratch);
    /* WebKit's multiline clamp convention uses a vertical legacy box, but
       its contents still form ordinary inline lines.  The compatibility
       parser maps that box to flex for CSSOM and non-clamped layouts; select
       block flow here so the existing bounded ellipsis stage owns the text. */
    bool flex_container = !clamped_vertical_box
        && (style->display == DISPLAY_FLEX
            || style->display == DISPLAY_INLINE_FLEX);
    bool grid = style->display == DISPLAY_GRID
                || style->display == DISPLAY_INLINE_GRID;
    bool css_table_row = false;
    bool anonymous_cell_row = false;
    if (!table_row && !flex_container && !grid && !replaced_content)
        own_table_tracks = layout_block_find_table(
            context, node, style, scratch, content_width, &css_table_row,
            &anonymous_cell_row);
    bool flex_row = (flex_container
                     && (style->flex_direction == FLEX_ROW
                         || style->flex_direction == FLEX_ROW_REVERSE))
                    || table_row || css_table_row;
    /* These formatting contexts now live in separate translation units.
       Keep their admission predicates at the call seam: otherwise every
       ordinary block pays both calls, and the grid callee reserves a 2.4 KiB
       frame and resolves grid metadata before reaching its internal `grid`
       condition. Construct the transfer frame here too: filling seventeen
       fields for every ordinary article block was unnecessary refactor-only
       work even after the calls themselves were gated. */
    uint32_t unresolved_before = context->unresolved_height_count;
    LayoutBlockFlowState flow = {
        .node = node,
        .style = style,
        .positioned_box = positioned_box,
        .scratch = scratch,
        .line = line,
        .descendant_positioned_box = descendant_positioned_box,
        .multicolumn = &multicolumn,
        .after_pseudo_flow = &after_pseudo_flow,
        .own_table_tracks = own_table_tracks,
        .content_x = content_x,
        .content_width = content_width,
        .containing_height = containing_height,
        .child_containing_height = child_containing_height,
        .declared_content_height = declared_content_height,
        .outer_y = outer_y,
        .content_border_top = content_border_top,
        .content_border_bottom = content_border_bottom,
        .node_box_start = node_box_start,
        .node_link_start = node_link_start,
        .node_control_start = node_control_start,
        .scroll_command_start = scroll_command_start,
        .definite_height = definite_height,
        .column_minimum_height = !definite_height && declared_content_height > 0
            && (style->min_height > 0 || assigned_minimum_basis || ratio_height
                || (context->assigned_flex_node == node
                    && context->assigned_flex_minimum)),
        .clamped_vertical_box = clamped_vertical_box,
        .flex_container = flex_container,
        .flex_row = flex_row,
        .grid = grid,
        .replaced_content = replaced_content,
        .margin_collapse_context = margin_collapse_context,
        .contains_floats = contains_floats,
        .after_flex_item = after_flex_item,
        .trailing_margin = trailing_margin,
        .first_flow_content = first_flow_content,
        .flow_bottom_margin = flow_bottom_margin
    };
    if ((grid || flex_row)
        && !layout_block_items_section(
               context, parent, &flow, table_row, css_table_row,
               anonymous_cell_row, assigned_minimum_basis,
               ratio_height || contained_content > 0)) return false;
    uint32_t percent_before = context->percent_height_count;
    if (!layout_block_flow_children(context, &flow)) return false;
    flow_bottom_margin = flow.flow_bottom_margin;
    if (own_table_tracks != NULL) {
        int grown = table_settle_row_spans(context, node, own_table_tracks,
                                           style);
        line->y = layout_add_coordinate(line->y, grown);
        flow.natural_content_height = layout_add_coordinate(
            flow.natural_content_height, grown);
    }
    if (contained_content >= 0) {
        flow.natural_content_height = contained_content;
        scratch->natural_content = contained_content;
        line->y = layout_add_coordinate(layout_add_coordinate(
            outer_y, content_border_top), style->padding.top);
    }
    int natural_content_height = flow.natural_content_height;
    layout_block_note_natural(context, &flow);
    bool after_pseudo_flowed_inline = flow.after_pseudo_flowed_inline;
    size_t scroll_command_end = 0;
    int declared_height = declared_content_height;
    /* Collapsing an empty descendant's start and end margins may move the
       flow cursor back to the parent's content edge.  It must never move it
       above that edge: an auto-height block can have a zero-height border
       box, but not a negative one. */
    int minimum_content_bottom = layout_add_coordinate(
        layout_add_coordinate(outer_y, content_border_top),
        style->padding.top);
    if (line->y < minimum_content_bottom + marker_height) {
        line->y = minimum_content_bottom + marker_height;
    }
    int declared_content_bottom = layout_add_coordinate(
        minimum_content_bottom, declared_height);
    int declared_bottom = layout_add_coordinate(
        layout_add_coordinate(declared_content_bottom,
                              style->padding.bottom),
        content_border_bottom);
    if (style->display == DISPLAY_TABLE && !css_table_row) {
        table_share_height(context, node, style,
            declared_height <= 0 ? -LAYOUT_COORDINATE_LIMIT
            : layout_subtract_coordinate(
                declared_content_bottom, line->y));
    }
    if (own_table_tracks != NULL) {
        table_expand_row_spans(context, own_table_tracks, style);
        if (!table_record_groups(context, node, style)) return false;
    }
    bool table_minimum_height = style->display == DISPLAY_TABLE_ROW
                                || style->display == DISPLAY_TABLE
                                || style->display == DISPLAY_TABLE_CELL
                                || (context->assigned_flex_node == node
                                    && context->assigned_flex_minimum)
                                || (context->assigned_grid_node == node
                                    && context->assigned_grid_minimum
                                    && (!context->assigned_grid_definite
                                        || context->percent_height_count
                                           == percent_before));
    if ((definite_height || (textarea && !style->field_sizing_content)
         || (textarea_rows_height > 0 && !textarea))
        && declared_height >= 0
        && (!table_minimum_height || line->y < declared_content_bottom)) {
        /* CSS table row/cell heights are minimums: content is allowed to grow
           the box.  Ordinary block heights continue to establish a fixed
           content box whose visible overflow does not change normal flow. */
        line->y = declared_content_bottom;
    } else if (declared_height > 0
               && layout_add_coordinate(
                      layout_add_coordinate(line->y, style->padding.bottom),
                      content_border_bottom) < declared_bottom) {
        line->y = declared_content_bottom;
    }
    /* The content is a minimum only while that is automatic and the box does
       not scroll. */
    if (ratio_height && line->y > declared_content_bottom && !replaced_content
        && context->assigned_flex_node != node
        && context->assigned_grid_node != node
        && (!style->min_height_auto
            || (style->overflow_y_scroll && !style->overflow_y_clip_only)))
        line->y = declared_content_bottom;
    if (!replaced_content)
        line->y = layout_block_content_limits(style, layout_add_coordinate(
            minimum_content_bottom, natural_content_height), line->y);
    if (context->assigned_flex_limit != 0
        && context->assigned_flex_node == node
        && context->assigned_flex_minimum)
        line->y = flex_limited_bottom(context, style, line->y,
            minimum_content_bottom,
            content_border_top + content_border_bottom);
    int content_bottom = layout_add_coordinate(
        layout_add_coordinate(line->y, style->padding.bottom),
        content_border_bottom);
    /* Anchor-positioned boxes of this containing block, now that its
       padding box is final: inside its paint, clip and scroll ranges and
       counted in its overflow, like its other positioned descendants. */
    if (context->anchor_host_jobs != 0
        && !layout_anchor_finish_host(context, node, descendant_positioned_box,
               layout_subtract_coordinate(
                   layout_subtract_coordinate(content_bottom, outer_y),
                   content_border_top + content_border_bottom),
               scratch->anchor_job_mark)) {
        return false;
    }
    /* Before the overflow is measured: a box anchored to the bottom is there
       only for as long as it takes to know that bottom. */
    if (context->bottom_fixup_count != 0)
        layout_finish_bottom_fixups(context, node, layout_subtract_coordinate(
            content_bottom, style->border.bottom), false);
    int text_right = outer_x;
    bool scroll_rtl = style->overflow_x_scroll && !style->overflow_x_clip_only
        && computed_style_direction_rtl(style)
            != (flex_container && style->flex_direction == FLEX_ROW_REVERSE);
    const lxb_dom_node_t *scroller = scroll_rtl
        || (!style->overflow_x_scroll && !style->overflow_y_scroll)
        ? NULL : node;
    int painted_content_bottom = layout_block_overflow_bottom(
        context->layout, node_command_start, node_box_start, scroller,
        content_bottom, &text_right);
    if (clamped_vertical_box && scratch->line_clamp.ended) {
        /* The text left out is not measured. One line of it says that there
           is more, which is what scripts compare the scroll height for. */
        int cut = layout_add_coordinate(layout_add_coordinate(
            minimum_content_bottom, natural_content_height),
            layout_fixed_ceil(line->strut_fixed));
        if (cut > painted_content_bottom) painted_content_bottom = cut;
    }
    /* Unrepresentable or synthetic motion-scene heights: the cold arm caps
       the box (layout_block_contain_motion_scene). */
    int scene_limit = layout_clamp_coordinate(
        (int64_t) viewport_height * 64);
    bool synthetic_motion_scene = context->sheet != NULL
        && context->sheet->has_motion_keyframes
        /* Out-of-flow spacers establish virtual scroll ranges without
           pushing later document content away. Unrelated keyframes do not
           make those ranges unsupported motion scenes. Saturation below
           still bounds genuinely unrepresentable coordinates. */
        && !positioned
        && declared_height > scene_limit
        && natural_content_height < viewport_height * 4;
    /* A clipped descendant can still have commands at its pre-containment
       coordinates. The root overflow walk sees those retained commands, so
       it must close the final escape hatch too; otherwise nested scenes are
       individually bounded while the document still reports the sentinel. */
    bool coordinate_contained = (synthetic_motion_scene
                                 || painted_content_bottom
                                    >= LAYOUT_COORDINATE_LIMIT)
        && layout_block_contain_motion_scene(
               context, node, style, line, outer_y, node_command_start,
               viewport_height, natural_content_height,
               synthetic_motion_scene, content_border_bottom,
               &content_bottom, &painted_content_bottom);
    if (coordinate_contained) flow_bottom_margin = 0;
    int border_height = content_bottom - outer_y;
    size_t strokes_start = before_insertion_index;
    if (!layout_block_patch_decoration(
            context, node, style, &paint_plan, outer_x,
            outside->active ? outside->border_y : outer_y, outer_width,
            content_bottom, outside->active
                ? content_bottom - outside->border_y : border_height,
            collapsed_table_cell,
            &before_insertion_index, &scroll_command_start)) {
        return false;
    }
    if (outside->active) {
        if (!layout_outside_finish(context, node, style, positioned_box,
                                   outer_x, outer_width,
                                   paint_plan.rounded_border_index,
                                   strokes_start, &before_insertion_index,
                                   &content_bottom, outside)) return false;
        if (painted_content_bottom < content_bottom)
            painted_content_bottom = content_bottom;
        if (node->local_name == LXB_TAG_FIELDSET)
            scroll_command_start = before_insertion_index;
        outer_y = outside->box_y;
        border_height = content_bottom - outer_y;
    }
    LayoutStaticPosition start_static = {
        content_x, minimum_content_bottom, content_x, minimum_content_bottom
    };
    /* Generated inline content belongs to the element's scrollable content.
       Paint it after the decorations so the single content range remains
       contiguous; the batch insertion fixes every retained command range
       once regardless of how many square border sides the box has. */
    if ((!before_pseudo_flow.active && !before_pseudo_flowed_inline
         && !paint_positioned_pseudo(context, node, style, PSEUDO_BEFORE,
                      outer_x, outer_y, outer_width, border_height,
                      before_insertion_index, descendant_positioned_box,
                      flex_row ? NULL : &start_static))
        || (!after_pseudo_flow.active && !after_pseudo_flowed_inline
            && !paint_positioned_pseudo(context, node, style, PSEUDO_AFTER,
                         outer_x, outer_y, outer_width, border_height,
                         SIZE_MAX, descendant_positioned_box,
                         flex_row ? NULL : flex_container || grid
                             || replaced_content ? &start_static
                             : &flow.after_static))) {
        return false;
    }
    scroll_command_end = context->layout->count;
    /* Before the range ends: what clips the content clips these. */
    if (context->positioned_height_job_count != 0
        && !finish_positioned_heights(context, node, descendant_positioned_box,
            border_height - style->border.top - style->border.bottom)) return false;
    if (scroll_command_end != context->layout->count && !coordinate_contained)
        painted_content_bottom = layout_block_overflow_bottom(
            context->layout, node_command_start, node_box_start, scroller,
            content_bottom, &text_right);
    scroll_command_end = context->layout->count;
    DrawCommand outline;
    if (layout_outline_command(style, outer_x, outer_y, outer_width,
                               border_height, paint_plan.border_radius_code,
                               &outline)
        && layout_add_command(context->layout, outline) == NULL) return false;
    if (layout_block_may_paint_control(context, node)
        && !layout_block_control_paint(context, node, style, outer_x,
                                       outer_y, outer_width, border_height,
                                       content_bottom)) {
        return false;
    }
    {
        size_t href_length = 0;
        const char *href = NULL;
        lxb_dom_node_t *link_node = node;
        if (document_node_is_tag(node, LXB_TAG_A)) {
            href = document_attribute(node, "href", &href_length);
        } else {
            (void) layout_container_link(node, link_container, &href,
                                         &href_length, &link_node);
        }
        if (href != NULL && href_length != 0) {
            DrawCommand link_box = {
                .x = outer_x, .y = outer_y,
                .width = outer_width, .height = border_height,
                .z_index = style->has_z_index ? style->z_index : 0
            };
            if (!layout_add_link(
                    context->layout, &link_box, SIZE_MAX,
                    href, href_length, link_node,
                    style->pointer_events_none)) return false;
        }
    }
    /* painted_content_bottom already includes the box's end padding.  Adding
       it again creates a false scroll tail for padded root descendants. */
    /* Scrollable overflow is measured from the padding edge, not the
       outer border edge. The normal-flow bottom includes our own bottom
       border; overflowing descendants do not. */
    int content_height = painted_content_bottom - outer_y - content_border_top;
    if (painted_content_bottom == content_bottom)
        content_height -= content_border_bottom;
    int client_width = outer_width - content_border_left
                       - content_border_right;
    int client_height = border_height - content_border_top
                        - content_border_bottom;
    if (client_width < 0) client_width = 0;
    if (client_height < 0) client_height = 0;
    if (style->overflow_y_scroll && !flex_container && !grid) {
        /* A scroll container scrolls to the padding below its content. */
        int flow_height = layout_add_coordinate(natural_content_height,
            style->padding.top + style->padding.bottom
                + flow.scrolled_end_margin);
        if (content_height < flow_height) content_height = flow_height;
    }
    if (content_height < client_height) content_height = client_height;
    int scroll_width = client_width;
    bool scroll_up = style->overflow_y_scroll && !style->overflow_y_clip_only
        && flex_container && style->flex_direction == FLEX_COLUMN_REVERSE;
    if (scroll_up) content_height = client_height;
    /* An axis that scrolls backwards ends where its content begins. */
    int fixed_end = INT_MAX;
    if (scroller != NULL && !replaced_content
        && (!style->overflow_x_clip_only || !style->overflow_y_clip_only))
        layout_scroll_inflow_end(
            context, node, style, node_box_start, content_width,
            outer_x + content_border_left, outer_y + content_border_top,
            scroll_rtl ? &fixed_end : &scroll_width,
            scroll_up ? &fixed_end : &content_height);
    if (!scroll_rtl && text_right > outer_x) {
        int extent = layout_subtract_coordinate(text_right, outer_x + content_border_left);
        extent = layout_add_coordinate(extent, style->padding.right);
        if (extent > scroll_width) scroll_width = extent;
    }
    if (line->line_overflow != 0
        && (scroll_rtl || !computed_style_direction_rtl(style))) {
        int extent = layout_add_coordinate(client_width, line->line_overflow);
        if (extent > scroll_width) scroll_width = extent;
    }
    /* Node boxes are appended in DOM post-order. Scan them backwards so a
       clipping descendant is seen before its children and can suppress that
       child's otherwise-visible overflow from the ancestor scroll extent.
       One command-range floor is sufficient because post-order subtree
       ranges are nested or disjoint, never interleaved. */
    size_t clipped_subtree_start = SIZE_MAX;
    for (size_t i = context->layout->node_box_count;
         i-- > node_box_start;) {
        const LayoutNodeBox *child_box = &context->layout->node_boxes[i];
        if ((child_box->command_start < child_box->command_end
                && (child_box->command_start < scroll_command_start
                    || child_box->command_end > scroll_command_end))
            || child_box->positioned_ancestor_distance == UINT8_MAX
            || layout_command_is_fixed_descendant(
                   context->layout, child_box->command_start)) {
            continue;
        }
        if (clipped_subtree_start != SIZE_MAX) {
            if (child_box->command_start >= clipped_subtree_start) continue;
            clipped_subtree_start = SIZE_MAX;
        }
        if (scroller != NULL && layout_box_escapes_clip(child_box, scroller)) {
            clipped_subtree_start = child_box->command_start;
            continue;
        }
        int child_width = child_box->clips_x
                          ? child_box->width : child_box->content_width;
        int extent = scroll_rtl
            ? outer_x + outer_width - content_border_right - child_box->x
                + style->padding.left
                + (child_box->scroll_rtl && !child_box->clips_x
                    ? child_width - child_box->client_width : 0)
            : layout_add_coordinate(child_box->x - outer_x
                                        - content_border_left, child_width);
        if (extent > scroll_width) scroll_width = extent;
        extent = !scroll_up ? 0
            : outer_y + border_height - content_border_bottom - child_box->y
                + style->padding.top;
        if (extent > content_height) content_height = extent;
        if (child_box->clips_x) {
            clipped_subtree_start = child_box->command_start;
        }
    }
    uint8_t positioned_ancestor_distance = 0;
    if (style->out_of_flow || style->fixed_position) {
        positioned_ancestor_distance = UINT8_MAX;
        lxb_dom_node_t *containing_node = !style->fixed_position
            ? positioned_box->node
            : fixed_captured ? positioned_box->fixed_node : NULL;
        if (containing_node != NULL) {
            unsigned distance = 1;
            for (lxb_dom_node_t *ancestor = document_flat_parent(node);
                 ancestor != NULL && distance < UINT8_MAX;
                 ancestor = document_flat_parent(ancestor), distance++) {
                if (ancestor == containing_node) {
                    positioned_ancestor_distance = (uint8_t) distance;
                    break;
                }
            }
        }
    }
    StyleOverflowClipBox overflow_clip_box =
        computed_style_overflow_clip_box(style);
    BlockClip clip = {
        .inset_left = overflow_clip_box == STYLE_OVERFLOW_CLIP_BORDER_BOX ? 0
            : style->border.left
              + (overflow_clip_box == STYLE_OVERFLOW_CLIP_CONTENT_BOX
                 ? style->padding.left : 0),
        .inset_top = overflow_clip_box == STYLE_OVERFLOW_CLIP_BORDER_BOX ? 0
            : style->border.top
              + (overflow_clip_box == STYLE_OVERFLOW_CLIP_CONTENT_BOX
                 ? style->padding.top : 0),
        .radius = paint_plan.border_radius_code,
        .path_box = STYLE_OVERFLOW_CLIP_BORDER_BOX,
        .clips_x = style->overflow_x_scroll,
        .clips_y = style->overflow_y_scroll || coordinate_contained,
        .clip_only_x = style->overflow_x_clip_only,
        .clip_only_y = style->overflow_y_clip_only,
        .overflows_x = scroll_width > client_width,
        .overflows_y = content_height > client_height
    };
    unsigned clip_path_type = computed_style_clip_path_type(style);
    if (style->clip_rect && clip_path_type == STYLE_CLIP_PATH_NONE
        && (style->out_of_flow || style->fixed_position))
        clip_path_type = STYLE_CLIP_PATH_SHAPE;
    if (clip_path_type != STYLE_CLIP_PATH_NONE
        && layout_block_clip_path(context, node, style, clip_path_type,
                                  overflow_clip_box,
                                  outer_width, border_height, &clip)) {
        scroll_command_start = node_command_start;
        scroll_command_end = context->layout->count;
    }
    if (!cut_before && context->preview_truncated
        && layout_block_cut_can_move(context, node, style))
        layout_note_preview_moved(context, outer_y);
    if (!add_node_box(context->layout, node, outer_x, outer_y, outer_width,
                      border_height, client_width, client_height,
                      scroll_width, content_height,
                      style->padding.left + style->padding.right,
                      style->padding.top + style->padding.bottom,
                      clip.clips_x, clip.clips_y,
                      clip.radius, style->overflow_clip_margin,
                      clip.inset_left, clip.inset_top,
                      clip.clip_only_x, clip.clip_only_y,
                      positioned_ancestor_distance,
                      true,
                      layout_pointer_transparent(style),
                      node_command_start, context->layout->count,
                      scroll_command_start, scroll_command_end,
                      node_link_start, context->layout->link_count,
                      node_control_start, context->layout->control_count)) {
        return false;
    }
    if (inherited_float_count != 0 && scroll_command_start > node_command_start
        && style->float_mode == FLOAT_NONE && !style->out_of_flow
        && !style->fixed_position)
        layout_note_float_cover(context, node,
                                line_floats(line), inherited_float_count, outer_x, outer_y,
                                outer_width, border_height);
    if (style->has_anchor_name) {
        layout_anchor_register_node(context, node, style->fixed_position);
    }
    /* add_node_box starts every record from clear flags. */
    bool scroll_hidden_x = clip.clips_x
        && computed_style_overflow_x_hidden(style);
    if (scroll_rtl || scroll_up || scroll_hidden_x
        || (clip.clips_y && style->overflow_y_hidden)) {
        LayoutNodeBox *box = layout_box_for_node_mutable(context->layout, node);
        if (box != NULL) {
            box->scroll_rtl = scroll_rtl;
            if (scroll_up && !clip.path_applies)
                box->clip_flags_reserved = LAYOUT_NODE_CLIP_EMPTY;
            box->scroll_hidden_x = scroll_hidden_x;
            box->scroll_hidden_y = clip.clips_y && style->overflow_y_hidden;
        }
    }
    layout_note_contained_height(context->layout, node, contained_height);
    if (context->bottom_fixup_count != 0)
        layout_finish_bottom_fixups(context, node, layout_subtract_coordinate(
            layout_add_coordinate(outer_y, border_height), style->border.bottom),
            true);
    if (clip.path_applies)
        layout_finish_clip_path(context, node, style->fixed_position,
                                clip.path_empty, clip.path_box, node_command_start);
    if (computed_style_paint_stack_id(style) != 0)
        layout_apply_mask(context, node, style, node_command_start,
                          paint_plan.background_index);
    if ((style->transform_hides
         || (parent != NULL
             && style->visibility_hidden != parent->visibility_hidden))
        && !layout_record_visibility_range(
            context, node_command_start, node_link_start, node_control_start,
            style->visibility_hidden || style->transform_hides)) {
        return false;
    }
    if (trace_class != NULL && trace_class[0] != '\0') {
        size_t class_length = 0;
        const char *class_name = document_attribute(
            node, "class", &class_length);
        if (class_name != NULL && strstr(class_name, trace_class) != NULL) {
            fprintf(stderr,
                    "layout-class-box class=%.*s x=%d y=%d width=%d "
                    "height=%d content=%d/%d bottom=%d font=%d/%d "
                    "margin=%d/%d/%d/%d padding=%d/%d/%d/%d\n",
                    (int) class_length, class_name, outer_x, outer_y,
                    outer_width, border_height, scroll_width, content_height,
                    content_bottom + flow_bottom_margin,
                    style->font_size, style->line_height,
                    style->margin.top, style->margin.right,
                    style->margin.bottom, style->margin.left,
                    style->padding.top, style->padding.right,
                    style->padding.bottom, style->padding.left);
        }
    }
    if (style->out_of_flow || style->fixed_position
        || style->relative_position || style->sticky_position)
        layout_anchor_hold_paint_anchors(context, scratch->anchor_job_mark,
                                         context->layout->count);
    if (!apply_visual_range(context, node, node_command_start,
                            node_link_start, node_control_start, style,
                            flex_or_grid_item)) {
        return false;
    }
    if (style->has_transform) {
        layout_apply_box_transform(
            context, node, style, outer_x, outer_y, outer_width,
            border_height, node_command_start, node_link_start,
            node_control_start, node_box_start);
    }
    /* Sticky descendants are constrained by their first enclosing block.
       Their ranges are registered in post-order, so the current node is the
       first finalized containing box that can publish the lower boundary.
       Bind before registering this node's own sticky range. */
    LayoutNodeBox *sticky_containing_box = layout_box_for_node_mutable(
        context->layout, node);
    if (sticky_containing_box != NULL) {
        sticky_containing_box->unresolved_descendant_height =
            context->unresolved_height_count != unresolved_before;
        /* The containing block of a cell, a row or a row group is the
           table. */
        if (style->display == DISPLAY_TABLE)
            layout_sticky_row_groups(context, node, style);
        if (style->display != DISPLAY_TABLE_ROW)
            layout_bound_sticky_ranges(context, node_command_start,
                                       sticky_containing_box, style);
    }
    if (style->out_of_flow || style->relative_position
        || style->sticky_position || style->fixed_position) {
        /* The start side wins where both are set (CSS 2.1 9.4.3). */
        if (style->relative_position && style->has_left && style->has_right
            && computed_style_direction_rtl(parent)) style->has_left = false;
        LayoutBlockPositionedResult placed = layout_block_finalize_positioned(
            context, node, style, positioned_box, outer_x, outer_y,
            outer_width, border_height, content_bottom, positioning_height,
            resolved_left, resolved_right, resolved_top, resolved_bottom,
            fixed_captured, node_command_start, node_link_start,
            node_control_start, node_box_start);
        if (placed == LAYOUT_BLOCK_POSITIONED_FAILED) return false;
        if (style->fixed_position)
            layout_place_backdrop(context, node, style);
        if (placed == LAYOUT_BLOCK_POSITIONED_OUT_OF_FLOW) {
            *bottom = y;
            return true;
        }
    }
    line->floats_shared = share_floats && style->display == DISPLAY_BLOCK
        && !contains_floats;
    *bottom = layout_add_coordinate(content_bottom, flow_bottom_margin);
    return true;
}
