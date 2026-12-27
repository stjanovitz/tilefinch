/* Internal seam header for the block-layout translation units.
   Shared by src/layout_block.c and the layout_block_*.c units split out of
   it.  Only tiny, hot helpers live here as `static inline`; everything else
   is declared and defined in exactly one TU. */

#ifndef TILEFINCH_LAYOUT_BLOCK_INTERNAL_H
#define TILEFINCH_LAYOUT_BLOCK_INTERNAL_H

#include "layout_internal.h"

#include <limits.h>
#include <stdint.h>

/* --- layout_block_geometry.c ------------------------------------------- */

/* Border/padding insets for the requested paint box. */
void layout_block_style_paint_box_insets(const ComputedStyle *style,
                                         StylePaintBox box,
                                         int *left, int *top,
                                         int *right, int *bottom);

/* The position of a fitted picture. */
void layout_layer_object_position(DrawCommand *command,
                                  const StylePaintLayer *layer);

/* Turns `command`, whose box the mask covers and whose scale rounds it, into
   the picture `image` placed as `layer` says. */
void layout_place_mask(DrawCommand *command, const StylePaintLayer *layer,
                       const ImageResource *image);

/* Pixels of a stored background percentage of `basis`. */
int layout_background_percent(int basis, int value);

/* Where `layer` places a tile of `size` along one axis of its positioning
   area. */
int layout_paint_layer_offset(const StylePaintLayer *layer, bool vertical,
                              int area, int size);

/* The size an auto-sized background or mask layer paints `image` at in an
   area_width x area_height area: its natural size or, for an image with
   none (image->no_natural_size), its ratio contained in the area, as CSS
   sizes an image that has only a ratio. */
void layout_image_auto_size(const ImageResource *image, int area_width,
                            int area_height, int *width, int *height);

/* The tile size of an explicit background-size (`flags` holds the
   STYLE_BACKGROUND_* size bits): lengths, percentages of the positioning
   area, and `auto` from the image's natural size, never the decoded copy,
   which budget limits or display retargeting may have reduced. At least
   1x1. */
void layout_background_tile_size(unsigned flags, int width, int height,
                                 int area_width, int area_height,
                                 const ImageResource *image,
                                 int *tile_width, int *tile_height);

/* style_pixel_height() plus the percentage case against a definite
   containing-block height. */
int layout_block_style_resolved_height(const Stylesheet *sheet,
                                       const ComputedStyle *style,
                                       int width_reference,
                                       int containing_height);

int layout_block_resolve_positioned_inset(const Stylesheet *sheet, int value,
                                          uint8_t percent_mask,
                                          uint8_t edge, int reference);

/* --- Decoration paint plan ---------------------------------------------- */

/* A block's decorations are emitted before its children are laid out, so the
   border-box height is not yet known.  The emission phase records the command
   indices and the geometry it derived; the back-patch phase resizes those
   exact commands once the content bottom is final.  Always passed by pointer:
   it lives in a layout_block_impl frame that recurses to depth 48. */
typedef struct LayoutBlockPaintPlan {
    const StylePaintLayer *mask_layer;
    const ImageResource *element_mask;
    /* The box's <noscript> picture, painted as a centered cover
       background (image_noscript_placeholder_source). */
    const ImageResource *noscript_cover;
    /* The commands of the background layers follow one another; until they
       are placed, text_length is the layer of each. */
    size_t first_layer;
    size_t layer_count;
    /* (size_t) -1 when the corresponding command was not emitted. */
    size_t background_index;
    size_t rounded_border_index;
    size_t shadow_index_start;
    size_t shadow_command_count;
    int border_radius_code;
    /* The box the background color fills. */
    StylePaintBox background_clip;
    /* An opaque border hides what of the background lies under it, which
       is then cut at the border's inner edge. */
    bool background_covered;
    uint32_t border_colors[STYLE_BORDER_SIDE_COUNT];
    uint8_t border_alphas[STYLE_BORDER_SIDE_COUNT];
    bool rounded_border;
    bool focus_inset_slot;
} LayoutBlockPaintPlan;

/* --- Block layout frame -------------------------------------------------- */

/* The subset of layout_block_impl's frame that an extracted formatting-context
   section needs.  Every member is established before the section runs and is
   never reassigned by it; the sections mutate only through the pointers (and
   through the LayoutContext).  Always passed by pointer -- ComputedStyle is
   344 bytes on PSP (376 on 64-bit hosts) and layout_block_impl recurses to
   depth 48. */
typedef struct LayoutBlockFrame {
    lxb_dom_node_t *node;
    ComputedStyle *style;
    LayoutBlockScratch *scratch;
    LineState *line;
    PositionedBox *descendant_positioned_box;
    int content_x;
    int content_width;
    int child_containing_height;
    int declared_content_height;
    bool definite_height;
    bool grid_minimum_block_size;
    /* An enclosing flex or grid line may stretch this box later. */
    bool stretchable;
    bool replaced_content;
    bool grid;
    bool flex_row;
    bool reverse_row;
    bool table_row;
    bool css_table_row;
    bool anonymous_cell_row;
} LayoutBlockFrame;

/* --- layout_block_grid.c ------------------------------------------------- */

bool layout_block_grid_section(LayoutContext *context,
                               const LayoutBlockFrame *frame);

/* --- layout_block_flexrow.c ---------------------------------------------- */

bool layout_block_flexrow_section(LayoutContext *context,
                                  const LayoutBlockFrame *frame);

/* --- layout_block_replaced.c --------------------------------------------- */

bool layout_block_replaced_section(LayoutContext *context,
                                   lxb_dom_node_t *node,
                                   const ComputedStyle *parent,
                                   const ComputedStyle *style,
                                   LineState *line, int content_x,
                                   int content_width, int percentage_width,
                                   int containing_height, bool assigned_width,
                                   int border_radius_code, bool *replaced_box);

bool layout_block_mask_section(LayoutContext *context, lxb_dom_node_t *node,
                               const ComputedStyle *style, LineState *line,
                               int content_x, int content_width,
                               int containing_height,
                               const LayoutBlockPaintPlan *plan,
                               bool *replaced_mask_out);

bool layout_block_missing_image_alt(LayoutContext *context,
                                    lxb_dom_node_t *node,
                                    const ComputedStyle *style,
                                    LineState *line, bool *flowed);

/* --- layout_block_decoration.c ------------------------------------------ */

bool layout_block_emit_decoration(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const ComputedStyle *parent,
    int outer_x, int outer_y, int outer_width,
    LayoutBlockPaintPlan *plan);

/* Opens the top border, whose strokes are the commands from `first` to `*end`
   and perhaps `rounded`, behind a legend. */
bool layout_open_top_border(LayoutContext *context, size_t rounded,
                            size_t first, size_t *end, int border_width,
                            const LayoutOutsideParts *outside);

/* The outline around a box, or false when it has none. */
bool layout_outline_command(const ComputedStyle *style, int x, int y,
                            int width, int height, int border_radius_code,
                            DrawCommand *outline);
/* Whether a style has a background of its own, color or picture. */
bool layout_paints_background(const Stylesheet *sheet,
                              const ComputedStyle *style);
/* The canvas behind the page takes the background of `node`, the root or
   else the body, whose own box then has none. Its layers are the first
   commands of the layout, `count` of them once the page is laid out, and
   start from the root's box. */
bool layout_begin_canvas(LayoutContext *context, lxb_dom_node_t *node,
                         const ComputedStyle *style);
void layout_finish_canvas(LayoutContext *context, const ComputedStyle *style,
                          size_t count, int root_height);
bool layout_block_patch_decoration(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const LayoutBlockPaintPlan *plan, int outer_x, int outer_y,
    int outer_width, int content_bottom, int border_height,
    bool collapsed_table_cell, size_t *insertion_index_io,
    size_t *scroll_command_start_io);

/* --- layout_block.c ----------------------------------------------------- */

/* Margin collapsing recurses over page-controlled depth while holding the
   largest objects layout has -- a ComputedStyle is 344 bytes on PSP, a
   FlatItem 1008 -- so its frames were the widest on the stack, and it counted its own
   depth from zero rather than continuing the layout tree's, which let the
   two budgets sum against pspsdk's 256 KB default with no guard page.  The
   per-level state now lives in the same bounded heap arena layout_block
   uses, indexed by the shared depth. */
LayoutBlockScratch *layout_block_scratch_for_depth(
    LayoutContext *context, size_t depth);

/* --- layout_block_margins.c -------------------------------------------- */

/* Whether an element is content whatever its children: a picture, a control
   or anything outside HTML, such as an SVG. */
bool layout_block_draws_itself(const lxb_dom_node_t *node);
int layout_block_collapsed_block_top_margin(LayoutContext *context,
                                            lxb_dom_node_t *node,
                                            const ComputedStyle *style,
                                            size_t depth);

int layout_block_collapsed_block_bottom_margin(LayoutContext *context,
                                               lxb_dom_node_t *node,
                                               const ComputedStyle *style,
                                               size_t depth);

bool layout_block_list_item_starts_with_block(LayoutContext *context,
                                              lxb_dom_node_t *node,
                                              const ComputedStyle *style);

/* The margin walk continues the layout tree's depth budget rather than
   starting a fresh one.  Two independent 64-level budgets summed on the same
   C stack; sharing one keeps the total bounded by a single budget, and the
   depth also selects the scratch slot, which is free precisely because no
   layout_block frame has descended past this point yet. */
static inline size_t collapse_walk_origin(const LayoutContext *context)
{
    return context == NULL ? 0 : context->tree_call_depth;
}

/* --- Collapsed-margin accumulator accessors ---------------------------- */

static inline int collapsed_margin_value(const CollapsedMargin *margin)
{
    if (margin == NULL || !margin->valid) return 0;
    int64_t value = (int64_t) margin->largest_positive
                    + margin->smallest_negative;
    if (value > INT_MAX) return INT_MAX;
    if (value < INT_MIN) return INT_MIN;
    return (int) value;
}

static inline void collapsed_margin_reset(CollapsedMargin *margin, int value)
{
    *margin = (CollapsedMargin) {
        .largest_positive = value > 0 ? value : 0,
        .smallest_negative = value < 0 ? value : 0,
        .valid = true
    };
}

/* Return the amount by which the previously laid-out, additive margin pair
   must be shortened.  Keeping both extrema makes empty-block chains correct
   for arbitrary mixtures of positive and negative margins without a heap
   worklist or per-node retained state. */
static inline int collapsed_margin_add(CollapsedMargin *margin, int value)
{
    int before = collapsed_margin_value(margin);
    if (!margin->valid) {
        collapsed_margin_reset(margin, value);
        return 0;
    }
    if (value > margin->largest_positive) {
        margin->largest_positive = value;
    }
    if (value < margin->smallest_negative) {
        margin->smallest_negative = value;
    }
    int after = collapsed_margin_value(margin);
    int64_t reduction = (int64_t) before + value - after;
    if (reduction > INT_MAX) return INT_MAX;
    if (reduction < INT_MIN) return INT_MIN;
    return (int) reduction;
}

/* Adds the margins of the edge the last margin walk looked at, whose sum is
   `value`. Returns what collapsed_margin_add does. */
static inline int collapsed_margin_add_edge(const LayoutContext *context,
                                            CollapsedMargin *margin, int value)
{
    int before = collapsed_margin_value(margin);
    int positive = context->margin_edge[0], negative = context->margin_edge[1];
    if (!margin->valid) *margin = (CollapsedMargin) {.valid = true};
    if (positive > margin->largest_positive)
        margin->largest_positive = positive;
    if (negative < margin->smallest_negative)
        margin->smallest_negative = negative;
    return layout_subtract_coordinate(layout_add_coordinate(before, value),
                                      collapsed_margin_value(margin));
}

/* --- Block margin-collapsing predicates -------------------------------- */

/* `align-content` on an ordinary block places its content as a whole, which
   takes a formatting context of its own (CSS Box Alignment 5.1.1). */
static inline bool block_aligns_content(const ComputedStyle *style)
{
    return style->display == DISPLAY_BLOCK
           && style->align_content != JUSTIFY_STRETCH;
}

/* css-contain 3.3 and 4: the box is a formatting context of its own. */
static inline bool block_contains_layout(const ComputedStyle *style)
{
    return style->has_layout_containment
           || style->content_visibility != STYLE_CONTENT_VISIBILITY_VISIBLE;
}

static inline bool block_parent_shares_child_margins(
    const ComputedStyle *style)
{
    return style != NULL && style->display == DISPLAY_BLOCK
           && !block_contains_layout(style) && !style->margins_contained && !block_aligns_content(style)
           && style->float_mode == FLOAT_NONE
           && !style->out_of_flow && !style->fixed_position
           && !style->overflow_x_scroll && !style->overflow_y_scroll
           && !style->overflow_x_clip_only && !style->overflow_y_clip_only;
}

/* The prefixed clamp operates only in a vertical legacy box, whose children
   then flow as those of a block. Keeping the computed count on ordinary
   blocks is useful for CSSOM, but must not truncate their normally wrapping
   text. */
static inline bool block_clamps_lines(const ComputedStyle *style)
{
    return computed_style_line_clamp(style) != 0
        && (style->display == DISPLAY_FLEX
            || style->display == DISPLAY_INLINE_FLEX)
        && (style->flex_direction == FLEX_COLUMN
            || style->flex_direction == FLEX_COLUMN_REVERSE);
}

static inline bool block_establishes_formatting_context(
    const ComputedStyle *style)
{
    return style != NULL
           && (style->overflow_x_scroll || style->overflow_y_scroll
               || style->overflow_x_clip_only || style->overflow_y_clip_only
               || block_contains_layout(style)
               || style->margins_contained || block_aligns_content(style)
               || style->display == DISPLAY_FLOW_ROOT
               || style->display == DISPLAY_FLEX
               || style->display == DISPLAY_GRID
               || style->display == DISPLAY_TABLE);
}

/* Boxes whose auto height contains the floats placed inside them: formatting
   context roots (CSS 2.1 10.6.7), including floats, inline-blocks, table
   cells and absolutely positioned boxes. */
static inline bool block_contains_own_floats(const ComputedStyle *style)
{
    return block_establishes_formatting_context(style)
           || style->float_mode != FLOAT_NONE
           || style->display == DISPLAY_INLINE_BLOCK
           || style->display == DISPLAY_TABLE_CELL
           || style->out_of_flow || style->fixed_position;
}

/* The margin-box height of an item just laid out, `height` tall, had it not
   been stretched or flexed. */
static inline int layout_item_natural_height(const LayoutContext *context,
                                             const FlatItem *item, int height)
{
    const ComputedStyle *style = &item->style;
    if (item->anonymous_text || item->generated_pseudo != PSEUDO_NONE
        || (style->has_height && !style->height_percent)
        || context->completed_natural_height < 0) return height;
    return layout_add_coordinate(context->completed_natural_height,
                                 style->margin.top + style->margin.bottom);
}

static inline bool block_parent_collapses_top(const ComputedStyle *style)
{
    return block_parent_shares_child_margins(style)
           && style->border.top == 0 && style->padding.top == 0;
}

static inline bool block_parent_collapses_bottom(const ComputedStyle *style,
                                                 bool definite_height)
{
    return block_parent_shares_child_margins(style)
           && style->border.bottom == 0 && style->padding.bottom == 0
           && !definite_height;
}

static inline bool block_item_has_collapsible_margins(
    const ComputedStyle *style)
{
    return style != NULL && is_block_display(style->display)
           && style->display != DISPLAY_TABLE_ROW
           && style->display != DISPLAY_TABLE_CELL
           && style->float_mode == FLOAT_NONE
           && !style->out_of_flow && !style->fixed_position
           && style->clear_mode == CLEAR_NONE;
}

#endif /* TILEFINCH_LAYOUT_BLOCK_INTERNAL_H */
