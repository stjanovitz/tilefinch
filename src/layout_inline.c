/* Inline formatting: line boxes, floats, text measurement and flow,
   generated-content pseudo elements, and the inline fallback path.
   Split out of layout.c. */

#include "layout_text_run.h"
#include "layout_block_internal.h"
#include "tilefinch/integer_math.h"
#include "tilefinch/platform.h"
#include "tilefinch_compiler.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Keep the single definitions beside the main text-flow caller so the
   compiler can still see their register use when generating that path. */
TILEFINCH_OUT_OF_LINE int layout_fixed_add(int left, int right)
{
    int64_t sum = (int64_t) left + right;
    return sum > INT_MAX ? INT_MAX
           : (sum < INT_MIN ? INT_MIN : (int) sum);
}

TILEFINCH_OUT_OF_LINE int layout_fixed_subtract(int left, int right)
{
    int64_t difference = (int64_t) left - right;
    return difference > INT_MAX ? INT_MAX
           : (difference < INT_MIN ? INT_MIN : (int) difference);
}

/* The decorations of an inline picture or control are those of a block, and
   its size is known already. The plan stays off the recursive frame. */
static __attribute__((noinline)) bool layout_decorate_atomic(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const ComputedStyle *parent, int outer_x, int outer_y, int outer_width,
    int outer_height)
{
    const StyleEdges *border = &style->border;
    if (!style->has_background && computed_style_paint_stack_id(style) == 0
        && style->background_image_kind == STYLE_BACKGROUND_IMAGE_NONE
        && (border->top | border->right | border->bottom | border->left) == 0)
        return true;
    LayoutBlockPaintPlan plan;
    if (!layout_block_emit_decoration(context, node, style, parent, outer_x,
                                      outer_y, outer_width, &plan))
        return false;
    size_t insertion = context->layout->count, scroll_start = insertion;
    return layout_block_patch_decoration(
        context, node, style, &plan, outer_x, outer_y, outer_width,
        layout_add_coordinate(outer_y, outer_height), outer_height, false,
        &insertion, &scroll_start);
}

static int line_y_fixed(LineState *line)
{
    if (!line->y_fixed_valid
        || layout_fixed_floor(line->y_fixed) != line->y) {
        line->y_fixed = layout_fixed_from_integer(line->y);
        line->y_fixed_valid = true;
    }
    return line->y_fixed;
}

typedef struct InlineCssomOpenBox {
    struct InlineCssomOpenBox *parent;
    lxb_dom_node_t *node;
    /* The style of what the element stands in. */
    const ComputedStyle *outer_style;
    /* The box starts at its first content, `left_edge` before it, when a
       collapsed space precedes it; that space is only placed with it. */
    size_t command_start;
    uint32_t text_generation;
    int start_x, height, top_edge, left_edge, right_margin, right_edge;
    /* The style of the element itself, how far below the line's baseline it
       and the boxes around it are lowered, and the baseline of a line that
       holds nothing else. */
    const ComputedStyle *style;
    int lowered, baseline;
    /* Commands placed before the box opened, and the left margin and whole
       left edge the cursor moved by: an edge with nothing after it wraps
       with the first content. */
    size_t open_command;
    int left_margin, left_advance;
    /* The fragment last added around its block children, index plus one. */
    uint32_t block_piece;
    /* The strut of this box and the ones around it, from the baseline up and
       down; the ascent is 0 where they add nothing to the block's own. */
    int16_t ascent, descent;
    bool emitted, spaced, carried;
} InlineCssomOpenBox;

static void line_height_include_fixed(LineState *line, int height_fixed)
{
    if (height_fixed <= 0) return;
    if (line->cssom_open != NULL && line->cssom_open->ascent > 0) {
        /* Content puts the inline boxes it stands in on this line. */
        const InlineCssomOpenBox *open = line->cssom_open;
        if (line->inline_ascent == 0 || open->descent > line->inline_descent)
            line->inline_descent = open->descent;
        if (open->ascent > line->inline_ascent)
            line->inline_ascent = open->ascent;
    }
    if (height_fixed > line->line_height_fixed) {
        line->line_height_fixed = height_fixed;
    }
    int height = layout_fixed_ceil(height_fixed);
    if (height > line->line_height) line->line_height = height;
}

void line_finish_vertical(LineState *line)
{
    if (line == NULL || !line->y_fixed_valid) return;
    line->y = layout_fixed_ceil(line->y_fixed);
    line->y_fixed = layout_fixed_from_integer(line->y);
}

int layout_fixed_scale_floor(int value, int numerator,
                                    int denominator)
{
    if (denominator <= 0) return 0;
    return tilefinch_mul_div_floor_int(value, numerator, denominator);
}

void line_cursor_set(LineState *line, int x)
{
    line->x = x;
    line->x_fixed = layout_fixed_from_integer(x);
    line->x_fixed_valid = true;
}

static void line_cursor_set_fixed(LineState *line, int x_fixed)
{
    line->x_fixed = x_fixed;
    /* Atomic integer boxes placed after text must not overlap its fractional
       advance. Text-to-text placement continues to use x_fixed exactly. */
    line->x = layout_fixed_ceil(x_fixed);
    line->x_fixed_valid = true;
}

static int line_cursor_fixed(LineState *line)
{
    if (!line->x_fixed_valid) line_cursor_set(line, line->x);
    return line->x_fixed;
}

bool generated_pseudo_is_flow_block(const ComputedStyle *style)
{
    if (style == NULL || !style->generated_content || style->hidden
        || style->display == DISPLAY_NONE
        || style->display == DISPLAY_TABLE_COLUMN || style->out_of_flow
        || style->fixed_position || style->float_mode != FLOAT_NONE) {
        return false;
    }
    return style->display == DISPLAY_BLOCK
           || style->display == DISPLAY_FLOW_ROOT
           || style->display == DISPLAY_FLEX
           || style->display == DISPLAY_GRID
           || style->display == DISPLAY_TABLE;
}

static bool is_atomic_inline(DisplayMode display)
{
    return display == DISPLAY_INLINE_BLOCK
           || display == DISPLAY_INLINE_FLEX
           || display == DISPLAY_INLINE_GRID;
}

/* Collapsible white space alone creates no line box (CSS Text 4.1.1), so
   the clearfix idiom's content:" " block or table contributes no height.
   Preserved spaces, and pre-line's segment breaks, do form a line. */
static bool generated_text_forms_line(const ComputedStyle *style)
{
    if (style->generated_text == NULL || style->generated_text_length == 0) {
        return false;
    }
    uint8_t mode = style->white_space_mode;
    if (mode == WHITE_SPACE_PRE || mode == WHITE_SPACE_PRE_WRAP
        || mode == WHITE_SPACE_BREAK_SPACES) return true;
    for (size_t i = 0; i < style->generated_text_length; i++) {
        char c = style->generated_text[i];
        if (c == '\n' && mode == WHITE_SPACE_PRE_LINE) return true;
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r'
            && c != '\f') return true;
    }
    return false;
}

/* A generated box's border-box width within its min-width and max-width. */
static int generated_limit_width(LayoutContext *context,
                                 const ComputedStyle *style, int reference,
                                 int width)
{
    int edges = style->padding.left + style->padding.right
                + style->border.left + style->border.right;
    int sizing = style->box_sizing_border_box ? 0 : edges;
    int limit = 0;
    if (style_maximum_width(context->sheet, style, reference, &limit)
        && width > layout_add_coordinate(limit, sizing))
        width = layout_add_coordinate(limit, sizing);
    if (!style->min_width_auto) {
        limit = layout_add_coordinate(
            style_minimum_width(context->sheet, style, reference), sizing);
        if (width < limit) width = limit;
    }
    return width < edges ? edges : width;
}

/* Resolves a generated block's horizontal margins (CSS 2.1 10.3.3) so that
   what they leave of `width` is its border box: a definite width and its
   limits resolve once, against the containing block, then auto margins
   share the free space. A relative box's inline offset moves it as a pair
   of opposite margins. */
__attribute__((noinline))
static void generated_block_margins(LayoutContext *context,
                                    const ComputedStyle *parent,
                                    ComputedStyle *style, int width)
{
    resolve_margin(context->sheet, style, width);
    int edges = style->padding.left + style->padding.right
                + style->border.left + style->border.right;
    int sizing_edges = style->box_sizing_border_box ? 0 : edges;
    int used = width - style->margin.left - style->margin.right;
    if (style->width_max_content) {
        /* Generated text is painted as one line, so its min-content width
           is that line's too. */
        int content = layout_style_text_width(
            context, style, style->generated_text,
            style->generated_text_length) + edges;
        if (!computed_style_width_fit_content(style) || content < used)
            used = content;
    } else if (style->has_width) {
        used = resolve_declared_length(context->sheet, style->width,
                                       style->width_percent, width)
               + sizing_edges;
    }
    used = generated_limit_width(context, style, width, used);
    int remaining = width - used - style->margin.left - style->margin.right;
    if (style->margin_left_auto && remaining > 0) {
        style->margin.left += style->margin_right_auto
                              ? remaining / 2 : remaining;
    } else if (!style->margin_left_auto && !style->margin_right_auto
               && computed_style_direction_rtl(parent)) {
        style->margin.left += remaining;
    }
    if (style->relative_position && (style->has_left || style->has_right)) {
        style->margin.left += style->has_left
            ? layout_block_resolve_positioned_inset(
                  context->sheet, style->left, style->inset_percent_mask,
                  STYLE_INSET_LEFT_PERCENT, width)
            : -layout_block_resolve_positioned_inset(
                  context->sheet, style->right, style->inset_percent_mask,
                  STYLE_INSET_RIGHT_PERCENT, width);
    }
    style->margin.right = width - used - style->margin.left;
}

/* Whether the text of a generated box takes more lines than one, `width`
   wide. */
static bool generated_text_breaks(LayoutContext *context,
                                  const ComputedStyle *style, int width)
{
    uint8_t mode = style->white_space_mode;
    if (!generated_text_forms_line(style)) return false;
    if (mode != WHITE_SPACE_NORMAL && mode != WHITE_SPACE_NOWRAP
        && memchr(style->generated_text, '\n',
                  style->generated_text_length) != NULL) return true;
    return mode != WHITE_SPACE_NOWRAP && mode != WHITE_SPACE_PRE
        && layout_style_text_width(context, style, style->generated_text,
                                   style->generated_text_length) > width;
}

/* Where one box goes in `free` space, from the start of its axis. */
static int generated_content_offset(JustifyContent value, int free,
                                    bool reversed, bool rtl)
{
    value = style_align_content_for_space(
        style_align_content_in_axis(value, reversed), free);
    if (value == JUSTIFY_LEFT) return 0;
    if (value == JUSTIFY_RIGHT) return free;
    int at = value == JUSTIFY_CENTER || value == JUSTIFY_SPACE_AROUND
        || value == JUSTIFY_SPACE_EVENLY ? free / 2
        : value == JUSTIFY_END ? free : 0;
    return reversed != rtl ? free - at : at;
}

/* How far into its content box the text of a generated box starts, on one
   axis with `free` space. The text of a flex or grid container is its one
   anonymous item; elsewhere only text-align moves it. */
int layout_generated_text_offset(const ComputedStyle *style, int free,
                                 bool block_axis)
{
    DisplayMode display = style->display;
    bool grid = display == DISPLAY_GRID || display == DISPLAY_INLINE_GRID;
    bool flex = display == DISPLAY_FLEX || display == DISPLAY_INLINE_FLEX;
    TextAlign text_align = computed_style_used_text_align(style);
    int offset = block_axis || text_align == TEXT_ALIGN_LEFT ? 0
        : text_align == TEXT_ALIGN_CENTER ? free / 2 : free;
    if (!grid && !flex) return offset;
    bool rtl = !block_axis && computed_style_direction_rtl(style);
    bool column = style->flex_direction == FLEX_COLUMN
        || style->flex_direction == FLEX_COLUMN_REVERSE;
    if (flex && column == block_axis)
        return generated_content_offset(style->justify_content, free,
            style->flex_direction == FLEX_ROW_REVERSE
                || style->flex_direction == FLEX_COLUMN_REVERSE, rtl);
    unsigned item = grid && !block_axis ? style->justify_items
                                        : (unsigned) style->align_items;
    JustifyContent tracks = block_axis ? style->align_content
                                       : style->justify_content;
    if (grid && tracks != JUSTIFY_START && tracks != JUSTIFY_STRETCH)
        return generated_content_offset(tracks, free, false, rtl);
    if (item == ALIGN_STRETCH) return offset;
    return generated_content_offset(item == ALIGN_CENTER ? JUSTIFY_CENTER
        : item == ALIGN_END ? JUSTIFY_END_LOGICAL : JUSTIFY_START_EXPLICIT,
        free, false, rtl);
}

/* Moves the lines of a generated box, laid out from the start of its
   content box, to where the box aligns its content. */
static void generated_text_align(LayoutContext *context, lxb_dom_node_t *node,
                                 const ComputedStyle *style, size_t start,
                                 int content_width, int free_height)
{
    int free = content_width - layout_style_text_width(
        context, style, style->generated_text, style->generated_text_length);
    TextAlign align = computed_style_used_text_align(style);
    /* Text of several lines is as wide as the box. */
    int dx = free <= 0 ? 0 : layout_generated_text_offset(style, free, false)
        - (align == TEXT_ALIGN_LEFT ? 0
           : align == TEXT_ALIGN_CENTER ? free / 2 : free);
    int dy = layout_generated_text_offset(style, free_height, true);
    if (dx != 0 || dy != 0)
        layout_translate_range(context->layout, start,
            context->layout->link_count, context->layout->control_count,
            context->layout->node_box_count, dx, dy, "generated-align", node);
}

/* Lays the text of a generated box out in lines. The border box starts at
   (x, y); `bottom` receives the end of its last line. */
static bool generated_text_lines(LayoutContext *context, lxb_dom_node_t *node,
                                 const ComputedStyle *style, int x, int y,
                                 int width, int *bottom)
{
    int left = x + style->padding.left + style->border.left;
    LineState line = {
        .start_x = left, .x = left,
        .right = x + width - style->padding.right - style->border.right,
        .y = y + style->padding.top + style->border.top,
        .layout = context->layout, .command_start = context->layout->count,
        .link_start = context->layout->link_count,
        .control_start = context->layout->control_count,
        .node_box_start = context->layout->node_box_count,
        .text_align = computed_style_used_text_align(style),
        .direction_rtl = computed_style_direction_rtl(style),
        .find_block_start = true
    };
    if (!layout_item_text(context, &line, node, style,
                          style->generated_text, style->generated_text_length,
                          NULL, 0, NULL)) return false;
    line_finish_vertical(&line);
    *bottom = line.y;
    return true;
}

/* The content height of a generated box whose margin box is `width` wide. */
static int generated_content_height(LayoutContext *context,
                                    lxb_dom_node_t *node,
                                    const ComputedStyle *style, int width,
                                    int containing_height)
{
    int content_height = style_content_height(context->sheet, style, width,
                                              containing_height);
    /* Only an auto height grows to its line: the bold-width reservation
       idiom (content: attr(...); height: 0; overflow: hidden) takes no
       room. */
    bool definite_height = style->has_height
        && (!style->height_percent || containing_height > 0);
    if (content_height <= 0 && !definite_height
        && style->line_height != STYLE_LINE_HEIGHT_ZERO
        && generated_text_forms_line(style)) {
        int box = width - style->margin.left - style->margin.right;
        if (generated_text_breaks(context, style, box - style->padding.left
                - style->padding.right - style->border.left
                - style->border.right)) {
            LayoutAttemptSnapshot before;
            layout_attempt_snapshot(context, &before);
            bool laid = generated_text_lines(context, node, style, 0, 0, box,
                                             &content_height);
            layout_attempt_restore(context, &before);
            if (laid) return content_height - style->padding.top
                - style->border.top;
        }
        const FontFace *face = font_context_face_at_weight(
            context->fonts, context->web_fonts, style->font_family,
            style->font_italic, style_uses_bold_face(style), computed_style_font_weight(style));
        int normal_fixed = font_normal_line_height_fixed(
            face, style->font_family, computed_style_font_size_fixed(style));
        content_height = style->line_height > 0 ? style->line_height
            : normal_fixed >= 0 ? layout_fixed_ceil(normal_fixed)
                                : 7 * style->font_scale;
    }
    return content_height;
}

GeneratedPseudoFlow generated_pseudo_flow(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, PseudoElement pseudo,
    int width, int containing_height)
{
    ComputedStyle style = layout_style_for_pseudo(context, node, pseudo,
                                           parent);
    if (!style.generated_content) return (GeneratedPseudoFlow) {0};
    layout_resolve_generated_text(context, node, pseudo, &style);
    resolve_padding(context->sheet, &style, width);
    /* Set only by layout_read_trace_environment, which TILEFINCH_NO_TRACE
       compiles out. */
    const char *trace_class = TILEFINCH_TRACE_COMPILED_IN != 0
        ? context->layout->trace_pseudo_class : NULL;
    if (trace_class != NULL && trace_class[0] != '\0') {
        size_t class_length = 0;
        const char *class_name = document_attribute(
            node, "class", &class_length);
        if (class_name != NULL && strstr(class_name, trace_class) != NULL) {
            fprintf(stderr,
                    "layout-pseudo class=%.*s pseudo=%d generated=%d "
                    "display=%d hidden=%d out=%d float=%d padding=%d/%d "
                    "height=%d/%d background=%d image=%s mask=%s\n",
                    (int) class_length, class_name, pseudo,
                    style.generated_content, style.display, style.hidden,
                    style.out_of_flow, style.float_mode,
                    style.padding.top, style.padding.bottom,
                    style.has_height, style.height, style.has_background,
                    style.background_image == NULL
                        ? "" : style.background_image,
                    style.mask_image == NULL ? "" : style.mask_image);
        }
    }
    if (!generated_pseudo_is_flow_block(&style)) {
        return (GeneratedPseudoFlow) {0};
    }
    generated_block_margins(context, parent, &style, width);
    int content_height = generated_content_height(context, node, &style,
                                                  width, containing_height);
    int64_t border_height = (int64_t) content_height + style.padding.top
                            + style.padding.bottom + style.border.top
                            + style.border.bottom;
    if (border_height > INT_MAX) border_height = INT_MAX;
    if (border_height < 0) border_height = 0;
    return (GeneratedPseudoFlow) {
        .active = true,
        .margin_top = style.margin.top,
        .margin_right = style.margin.right,
        .margin_bottom = style.margin.bottom,
        .margin_left = style.margin.left,
        .border_height = (int) border_height,
        .clear_mode = style.clear_mode,
        .formatting_root = style.display != DISPLAY_BLOCK
    };
}

/* Reads an HTML dimension attribute (`width`/`height`) as a non-negative
   pixel count.  Returns -1 when the attribute is absent or is not a plain
   run of digits, which keeps an explicit `width="0"` distinguishable from an
   unspecified dimension. */
int html_dimension_attribute(lxb_dom_node_t *node, const char *name)
{
    size_t length = 0;
    const char *attribute = document_attribute(node, name, &length);
    if (attribute == NULL || length == 0 || length >= 32) return -1;
    char value[32];
    memcpy(value, attribute, length);
    value[length] = '\0';
    size_t at = 0;
    while (value[at] == ' ' || value[at] == '\t' || value[at] == '\n'
           || value[at] == '\f' || value[at] == '\r') at++;
    if (value[at] < '0' || value[at] > '9') return -1;
    long parsed = 0;
    while (value[at] >= '0' && value[at] <= '9') {
        parsed = parsed * 10 + (value[at] - '0');
        if (parsed > 1 << 20) return 1 << 20;
        at++;
    }
    return (int) parsed;
}

/* The advance of `text` in `style`'s font, in 26.6 pixels. */
static int layout_style_text_width_fixed(LayoutContext *context,
                                         const ComputedStyle *style,
                                         const char *text, size_t length)
{
    if (context == NULL || style == NULL || text == NULL || length == 0) {
        return 0;
    }
    LayoutTextRun run;
    layout_resolve_text_run(&run, context, style);
    return layout_run_width(context->reuse, &run, text, length);
}

/* The same, rounded up to whole pixels. */
int layout_style_text_width(LayoutContext *context,
                            const ComputedStyle *style,
                            const char *text, size_t length)
{
    return layout_fixed_ceil(
        layout_style_text_width_fixed(context, style, text, length));
}

static bool inline_has_border(const ComputedStyle *style)
{
    return style->border.top > 0 || style->border.right > 0
        || style->border.bottom > 0 || style->border.left > 0;
}

/* A command that moves with the inline box's command before it. */
#define LAYOUT_INLINE_FOLLOWER INT_MIN

/* During the first full layout, a late square icon behind an inline link
   needs only pixels. Reserve its exact clipped sprite with the usual layer
   geometry. No slot in previews, generated content, other fragments or
   multi-layer paint. Publication checks the actual source and aspect. */
static bool inline_background_slot(
    const LayoutContext *context, PseudoElement pseudo,
    const ComputedStyle *style, const StylePaintLayers *layers,
    const StylePaintLayer *layer, const DrawCommand *command)
{
    return context->record_unresolved_visuals && context->preview_y_limit <= 0
        && !context->preview_through && !style->box_decoration_clone
        && command->z_index == LAYOUT_INLINE_FOLLOWER
        && pseudo == PSEUDO_NONE && !style->generated_image
        && layers->count == 1 && layer->fit == 0 && layer->tiling == 0
        && layer->width > 0 && layer->position_edges == 0
        && layer->flags == (STYLE_BACKGROUND_SIZE_EXPLICIT
            | STYLE_BACKGROUND_HEIGHT_AUTO | STYLE_BACKGROUND_NO_REPEAT_X
            | STYLE_BACKGROUND_NO_REPEAT_Y);
}

/* Turns `command`, the border box of a box whose layers `layers` are, into
   layer `at`, or returns false for one that shows nothing. Edges the box
   does not have there are set in `style` to zero. */
static bool layout_generated_layer(
    LayoutContext *context, lxb_dom_node_t *node, PseudoElement pseudo,
    const ComputedStyle *style, const StylePaintLayers *layers, size_t at,
    bool note, DrawCommand *command)
{
    static const ImageResource square = {
        .source_width = 1, .source_height = 1, .is_background = true,
        .keeps_ratio = true
    };
    const StylePaintLayer *layer = style_paint_layer(layers, at);
    const ImageResource *image = NULL;
    if (layer->kind == STYLE_PAINT_IMAGE_NONE
        || layer->clip == STYLE_PAINT_BOX_TEXT) return false;
    if (layer->kind == STYLE_PAINT_IMAGE_URL) {
        if (layer->image == NULL || layer->image[0] == '\0') return false;
        image = images_find_background_source(context->images, node,
                                              layer->image, pseudo);
        if (!image_resource_available(image)) {
            if (!note || layout_note_unresolved_external_visual(
                    context, node, layer->image, IMAGE_PRIORITY_KIND_BACKGROUND,
                    pseudo) == NULL || image != NULL
                || !inline_background_slot(
                    context, pseudo, style, layers, layer, command))
                return false;
            image = &square;
        }
    }
    int left, top, right, bottom;
    const DrawCommand box = *command;
    layout_block_style_paint_box_insets(style, (StylePaintBox) layer->clip,
                                        &left, &top, &right, &bottom);
    command->x += left;
    command->y += top;
    command->width -= left + right;
    command->height -= top + bottom;
    command->radius = style_border_radius_adjust(box.radius, -left);
    layout_block_style_paint_box_insets(style, (StylePaintBox) layer->origin,
                                        &left, &top, &right, &bottom);
    const int origin[4] = {box.x + left, box.y + top,
                           box.width - left - right,
                           box.height - top - bottom};
    if (!layout_place_layer(context->layout, command, layer, image, origin,
                            layout_current_color(style))) return false;
    if (image == &square) {
        command->image = NULL;
        command->text = (const char *) node;
        command->font_family = LAYOUT_IMAGE_SLOT_BACKGROUND;
    }
    if (command->opacity_scale == 0) command->opacity_scale = UINT16_MAX;
    return true;
}

/* Paints the background layers of a generated box at `*insertion`. */
static __attribute__((noinline)) bool layout_pseudo_layers(
    LayoutContext *context, lxb_dom_node_t *node, PseudoElement pseudo,
    const ComputedStyle *style, const DrawCommand *box, size_t *insertion)
{
    StylePaintLayers scratch;
    const StylePaintLayers *layers = layout_background_layers(
        context->sheet, style, &scratch);
    for (size_t i = layers->count; i-- > 0;) {
        DrawCommand command = *box;
        if (!layout_generated_layer(context, node, pseudo, style, layers, i,
                                    true, &command)) continue;
        if (!layout_insert_commands(context, *insertion, &command, 1u))
            return false;
        ++*insertion;
    }
    return true;
}

static bool inline_has_background_image(const ComputedStyle *style)
{
    return style->background_image_kind == STYLE_BACKGROUND_IMAGE_GRADIENT
        || (style->background_image != NULL
            && style->background_image[0] != '\0');
}

/* Generated content that is an inline box with ink of its own: a border or
   background around its text, or around nothing (a separator). */
static bool generated_pseudo_is_inline_box(const ComputedStyle *style)
{
    return style->display == DISPLAY_INLINE
        && (style->mask_image == NULL || style->mask_image[0] == '\0')
        && (style->has_background || inline_has_border(style)
            || inline_has_background_image(style));
}

static bool paint_inline_background(
    LayoutContext *context, LineState *line, lxb_dom_node_t *node,
    PseudoElement pseudo, const ComputedStyle *style, size_t index,
    bool sides, int box_x, int box_width);
static int atomic_inline_spacing_fixed(
    LayoutContext *context, const ComputedStyle *parent,
    const LineState *line);

int generated_inline_pseudo_width(LayoutContext *context,
                                  lxb_dom_node_t *node,
                                  const ComputedStyle *parent,
                                  PseudoElement pseudo, bool *block)
{
    if (block != NULL) *block = false;
    ComputedStyle style = layout_style_for_pseudo(context, node, pseudo,
                                           parent);
    if (!style.generated_content) return 0;
    layout_resolve_generated_text(context, node, pseudo, &style);
    bool item = layout_generates_items(parent);
    bool horizontal_flex = item && parent->display != DISPLAY_GRID
        && parent->display != DISPLAY_INLINE_GRID
        && (parent->flex_direction == FLEX_ROW
            || parent->flex_direction == FLEX_ROW_REVERSE);
    bool flow_block = !horizontal_flex
        && (item || generated_pseudo_is_flow_block(&style));
    if (style.generated_content && !style.hidden && !style.out_of_flow
        && !style.fixed_position && style.display != DISPLAY_NONE
        && (is_atomic_inline(style.display) || horizontal_flex
            || flow_block || style.float_mode != FLOAT_NONE)) {
        if (block != NULL) *block = flow_block;
        /* Percentages do not resolve against the viewport during intrinsic
           sizing; their containing inline size is not known yet. */
        int reference = 0;
        resolve_padding(context->sheet, &style, reference);
        resolve_margin(context->sheet, &style, reference);
        int width = style.has_width
            ? resolve_declared_length(context->sheet, style.width,
                                      style.width_percent, reference)
            : layout_style_text_width(context, &style, style.generated_text,
                                       style.generated_text_length);
        if (!style.box_sizing_border_box || !style.has_width)
            width = layout_add_coordinate(width, style.padding.left
                + style.padding.right + style.border.left + style.border.right);
        width = generated_limit_width(context, &style, reference, width);
        return layout_add_coordinate(width, style.margin.left
                                              + style.margin.right);
    }
    if (!style.generated_content || style.display == DISPLAY_NONE
        || style.hidden || style.out_of_flow || style.fixed_position
        || (style.has_width && style.display != DISPLAY_INLINE)
        || (style.mask_image != NULL && style.mask_image[0] != '\0')
        || generated_pseudo_is_flow_block(&style)) return 0;
    bool inline_box = generated_pseudo_is_inline_box(&style);
    resolve_padding(context->sheet, &style, 0);
    resolve_margin(context->sheet, &style, 0);
    int box_edges = style.margin.left + style.padding.left
        + style.border.left + style.border.right + style.padding.right
        + style.margin.right;
    if (inline_box && style.generated_text_length == 0) return box_edges;
    if (!inline_box
        && ((style.background_image != NULL
             && style.background_image[0] != '\0')
            || style.has_background || inline_has_border(&style)
            || style.generated_text == NULL
            || style.generated_text_length == 0)) return 0;
    LayoutTextRun run;
    layout_resolve_text_run(&run, context, &style);
    int width_fixed = layout_run_width(NULL, &run, style.generated_text,
                                       style.generated_text_length);
    width_fixed = layout_fixed_add(width_fixed, style.letter_spacing_fixed);
    int width = layout_fixed_ceil(width_fixed);
    return width + box_edges;
}

/* Text-only generated content participates in the inline flow of its
   originating box (hlist separators, quote marks). Relatively positioned
   text keeps its flow advance but shifts only the generated fragment;
   out-of-flow and box-bearing pseudos keep the rectangle painter. */
static bool flow_generated_atomic_pseudo(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent,
    PseudoElement pseudo, const ComputedStyle *style, LineState *line,
    bool *flowed);

LineInsetRange layout_line_inset_begin(const LayoutDocument *layout)
{
    return (LineInsetRange) {
        .command_start = (uint32_t) layout->count,
        .link_start = (uint32_t) layout->link_count,
        .control_start = (uint32_t) layout->control_count,
        .node_box_start = (uint32_t) layout->node_box_count
    };
}

/* Whether nothing follows the positioned `node` in its line. */
static bool line_stays_empty(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *parent)
{
    if (parent->display == DISPLAY_INLINE) return false;
    while ((node = document_flat_next_sibling(node)) != NULL) {
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            if (text_has_content(node)) return false;
        } else if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            ComputedStyle style = layout_style_for_node(context, node, parent);
            if (style.display != DISPLAY_NONE && !style.out_of_flow
                && !style.fixed_position)
                return is_block_display(style.display);
        }
    }
    return true;
}

/* Where a positioned box without insets goes. An inline one sits at the text
   before it; a block one goes to the start of the next line, as it would in
   flow, but does not end the line it is written in. */
void layout_line_static_position(LayoutContext *context,
                                 lxb_dom_node_t *node,
                                 const ComputedStyle *parent,
                                 const LineState *line,
                                 const ComputedStyle *style, int *x, int *y)
{
    *x = line->x;
    *y = line->y;
    if (!is_block_display(style->display)) {
        TextAlign align = line->text_align & (TextAlign) ~TEXT_ALIGN_BLOCKS;
        if ((align == TEXT_ALIGN_CENTER || align == TEXT_ALIGN_RIGHT)
            && !style->has_left && !style->has_right && !line->direction_rtl
            && line->x == line->start_x && line->line_height == 0
            && line->line_height_fixed == 0
            && line_stays_empty(context, node, parent))
            *x += (line->right - line->start_x)
                / (align == TEXT_ALIGN_CENTER ? 2 : 1);
        return;
    }
    *x = line->start_x;
    int y_fixed = line->y_fixed_valid ? line->y_fixed
        : layout_fixed_from_integer(line->y);
    if (line->x != line->start_x)
        y_fixed = layout_fixed_add(
            y_fixed, line->line_height_fixed != 0 ? line->line_height_fixed
                : layout_fixed_from_integer(line->line_height));
    *y = layout_fixed_ceil(y_fixed);
}

/* Notes what a positioned box added since layout_line_inset_begin when its
   own left or right placed it, or it starts at the line's edge. An inline
   one without either sits at the text beside it. */
void layout_line_inset_end(LineState *line, const ComputedStyle *style,
                           LineInsetRange range)
{
    if ((!style->has_left && !style->has_right
         && !is_block_display(style->display))
        || line->inset_count >= LINE_INSET_LIMIT) return;
    range.command_end = (uint32_t) line->layout->count;
    range.link_end = (uint32_t) line->layout->link_count;
    range.control_end = (uint32_t) line->layout->control_count;
    range.node_box_end = (uint32_t) line->layout->node_box_count;
    line->inset[line->inset_count++] = range;
}

/* Keeps the noted command ranges right when an inline box's background or
   border goes in front of its content. */
static void line_inset_inserted(LineState *line, size_t index, size_t count)
{
    for (unsigned i = 0; i < line->inset_count; i++) {
        LineInsetRange *range = &line->inset[i];
        if (range->command_start >= index)
            range->command_start += (uint32_t) count;
        if (range->command_end > index)
            range->command_end += (uint32_t) count;
    }
    for (unsigned i = 0; i < line->relative_count; i++) {
        if (line->relative_start[i] >= index)
            line->relative_start[i] += (uint32_t) count;
        if (line->relative_end[i] > index)
            line->relative_end[i] += (uint32_t) count;
    }
    if (line->marker_end > line->marker_start) {
        if (line->marker_start >= index) line->marker_start += (uint32_t) count;
        if (line->marker_end > index) line->marker_end += (uint32_t) count;
    }
}

/* How far the open line's relatively positioned boxes around the command
   moved it from its place in the line. */
static int line_relative_offset(const LineState *line, size_t command)
{
    int dy = 0;
    for (unsigned r = 0; r < line->relative_count; r++)
        if (command >= line->relative_start[r]
            && command < line->relative_end[r]) dy += line->relative_dy[r];
    return dy;
}

static void line_marker_move(LineState *line, int dx)
{
    if (line->marker_start < line->command_start) return;
    layout_bidi_translate_commands(line->layout, line->marker_start,
                                   line->marker_end, dx);
    for (size_t i = line->marker_start;
         i < line->marker_end && i < line->layout->count; i++)
        line->layout->commands[i].x += dx;
}

void layout_line_marker_mirror(LineState *line, int right)
{
    if (line->marker_start >= line->marker_end
        || line->marker_end > line->layout->count) return;
    int left = INT_MAX, end = INT_MIN;
    for (size_t i = line->marker_start; i < line->marker_end; i++) {
        const DrawCommand *command = &line->layout->commands[i];
        if (command->x < left) left = command->x;
        if (command->x + command->width > end)
            end = command->x + command->width;
    }
    line_marker_move(line, right - (end - line->start_x) - left);
}

void layout_line_marker(LineState *line, size_t start, bool outside,
                        int room)
{
    line->marker_start = (uint32_t) start;
    line->marker_end = (uint32_t) line->layout->count;
    line->marker_outside = outside;
    line->marker_room = outside ? 0 : room;
    if (outside && line->direction_rtl)
        layout_line_marker_mirror(line, line->right);
}

/* Whether layout_translate_range left the entry where a fixed box's own
   insets put it. */
static bool line_fixed_holds(const LineState *line, LayoutFixedSpan span,
                             size_t i)
{
    return line->layout->fixed_count != 0
        && (layout_fixed_range_keeps(line->layout, line->command_start,
                                     span, i) & 1u) != 0;
}

/* Puts the noted boxes back after the whole line moved by dx. */
static void line_inset_restore(LineState *line, int dx)
{
    LayoutDocument *layout = line->layout;
    for (unsigned r = 0; r < line->inset_count; r++) {
        const LineInsetRange *range = &line->inset[r];
        /* A block or a break inside the line's inline content started a new
           line without finishing this one. */
        if (range->command_start < line->command_start
            || range->node_box_start < line->node_box_start) continue;
        for (size_t i = range->command_start;
             i < range->command_end && i < layout->count; i++) {
            if (line_fixed_holds(line, LAYOUT_FIXED_SPAN_COMMANDS, i)) continue;
            layout_bidi_translate_commands(layout, i, i + 1u, -dx);
            layout->commands[i].x -= dx;
        }
        for (size_t i = range->link_start;
             i < range->link_end && i < layout->link_count; i++)
            if (!line_fixed_holds(line, LAYOUT_FIXED_SPAN_LINKS, i))
                layout->links[i].x -= dx;
        for (size_t i = range->control_start;
             i < range->control_end && i < layout->control_count; i++)
            if (!line_fixed_holds(line, LAYOUT_FIXED_SPAN_CONTROLS, i))
                layout->controls[i].x -= dx;
        for (size_t i = range->node_box_start;
             i < range->node_box_end && i < layout->node_box_count; i++)
            if (!line_fixed_holds(line, LAYOUT_FIXED_SPAN_BOXES, i))
                layout->node_boxes[i].x -= dx;
    }
}

/* The same for boxes inside the line's inline blocks whose containing block
   is outside the line, and so has no box yet. */
__attribute__((noinline))
static void line_keep_anchored(LineState *line, int dx)
{
    LayoutDocument *layout = line->layout;
    const LayoutContext *context = line->context;
    for (size_t i = context->inset_anchored_count; i-- != 0;) {
        const LayoutInsetAnchored *note = &context->inset_anchored[i];
        const LayoutNodeBox *box = note->fixed_x
            ? layout_box_for_node(layout, note->node) : NULL;
        if (box == NULL) continue;
        size_t at = (size_t) (box - layout->node_boxes);
        bool stays = at >= line->node_box_start;
        for (unsigned r = 0; stays && r < line->inset_count; r++)
            stays = at < line->inset[r].node_box_start
                || at >= line->inset[r].node_box_end;
        box = !stays || note->containing_node == NULL ? NULL
            : layout_box_for_node(layout, note->containing_node);
        if (stays && (box == NULL || (size_t) (box - layout->node_boxes)
                                        < line->node_box_start))
            translate_node_subtree(layout, note->node, -dx, 0);
    }
}

/* The collapsed space before the open boxes without content yet is `space`
   wide: they start after it. */
static void line_open_boxes_place(LineState *line, int space)
{
    for (InlineCssomOpenBox *open = line->cssom_open;
         open != NULL && open->spaced
             && open->text_generation == line->text_generation;
         open = open->parent) {
        open->start_x = layout_add_coordinate(open->start_x, space);
        open->spaced = false;
    }
}

/* A box inside them moves their first text by its own left edge. */
static void line_open_boxes_lead(LineState *line, int edge)
{
    for (InlineCssomOpenBox *open = line->cssom_open;
         edge != 0 && open != NULL && open->spaced
             && open->text_generation == line->text_generation;
         open = open->parent)
        open->left_edge = layout_add_coordinate(open->left_edge, edge);
}

static void wrap_line(LineState *line);
static bool generated_box_wraps(LayoutContext *context, LineState *line,
                                lxb_dom_node_t *node,
                                const ComputedStyle *parent,
                                PseudoElement pseudo);

static bool flow_generated_inline_content(LayoutContext *context,
                                  lxb_dom_node_t *node,
                                  const ComputedStyle *parent,
                                  PseudoElement pseudo, LineState *line,
                                  const char *link_url,
                                  size_t link_url_length,
                                  lxb_dom_node_t *link_node, bool *flowed)
{
    if (flowed != NULL) *flowed = false;
    ComputedStyle style = layout_style_for_pseudo(context, node, pseudo,
                                           parent);
    if (!style.generated_content) return true;
    layout_resolve_generated_text(context, node, pseudo, &style);
    if (!style.generated_content || style.display == DISPLAY_NONE
        || style.hidden) return true;
    bool out_of_flow = style.out_of_flow || style.fixed_position;
    if (!out_of_flow && style.float_mode != FLOAT_NONE) {
        /* A right float shares the line of the text it follows where it
           fits, as an element's does (layout_place_float). */
        int shared_y = line->y, shared_space = 0;
        if (line->line_height != 0 || line->line_height_fixed != 0
            || line->x != line->start_x) {
            if (style.float_mode == FLOAT_RIGHT
                && style.clear_mode == CLEAR_NONE)
                shared_space = line->right - line->x;
            for (size_t i = 0; i < line->float_count; i++)
                if (line_floats(line)[i].top > shared_y) shared_space = 0;
            layout_flush_line(line);
        }
        /* Generated floats participate in exclusions, not the inline strut.
           Like element floats, later floats cannot rise above earlier ones. */
        int normal_y = line->y;
        for (size_t i = 0; i < line->float_count; i++) {
            if (line_floats(line)[i].top > line->y)
                line->y = line_floats(line)[i].top;
        }
        clear_line_floats(line, style.clear_mode);
        update_float_band(line);
        int reference = line->base_right - line->base_left;
        resolve_padding(context->sheet, &style, reference);
        resolve_margin(context->sheet, &style, reference);
        int width = style.has_width
            ? resolve_declared_length(context->sheet, style.width,
                                      style.width_percent, reference)
            : layout_style_text_width(context, &style, style.generated_text,
                                      style.generated_text_length);
        if (!style.has_width || !style.box_sizing_border_box)
            width = layout_add_coordinate(width, style.padding.left
                + style.padding.right + style.border.left + style.border.right);
        width = generated_limit_width(context, &style, reference, width);
        int height = style_content_height(context->sheet, &style, reference,
                                          line->containing_height);
        if (!style.has_height && generated_text_forms_line(&style)) {
            int text_height = layout_fixed_ceil(
                layout_inline_style_line_height_fixed(context, &style));
            if (height < text_height) height = text_height;
        }
        height = layout_add_coordinate(height, style.padding.top
            + style.padding.bottom + style.border.top + style.border.bottom);
        int outer_width = layout_add_coordinate(width,
            style.margin.left + style.margin.right);
        if (outer_width > 0 && outer_width <= shared_space) {
            line->y = shared_y;
            update_float_band(line);
        }
        while (outer_width > line->right - line->start_x) {
            int next = INT_MAX;
            for (size_t i = 0; i < line->float_count; i++)
                if (line_floats(line)[i].bottom > line->y
                    && line_floats(line)[i].bottom < next)
                    next = line_floats(line)[i].bottom;
            if (next == INT_MAX) break;
            line->y = next;
            update_float_band(line);
        }
        int x = style.float_mode == FLOAT_RIGHT ? line->right - outer_width : line->start_x;
        int y = line->y;
        if (!paint_pseudo(context, node, parent, pseudo,
            layout_add_coordinate(x, style.margin.left),
            layout_add_coordinate(y, style.margin.top), width, height,
            SIZE_MAX, height, &line->positioned_box)) return false;
        layout_line_add_float(line, normal_y, (FloatExclusion) {
            .x = x, .right = layout_add_coordinate(x, outer_width), .top = y,
            .bottom = layout_add_coordinate(y, layout_add_coordinate(height,
                style.margin.top + style.margin.bottom)),
            .side = style.float_mode
        });
        update_float_band(line);
        layout_line_leave_painted(line);
        if (flowed != NULL) *flowed = true;
        return true;
    }
    /* Its static flex alignment needs the final content box, not the
       inline strut while the container's row is still being assembled. */
    if (style.out_of_flow
        && (parent->display == DISPLAY_FLEX
            || parent->display == DISPLAY_INLINE_FLEX)) return true;
    /* An absolutely positioned pseudo of a non-positioned inline element
       belongs to the line's containing block; nothing else paints it (the
       block path, which passes `flowed`, paints its own pseudos). Its
       static position is the current inline cursor. A positioned inline
       would be the containing block itself and is left unpainted. */
    if (style.fixed_position && flowed == NULL) {
        LayoutStaticPosition at = {line->x, line->y, line->start_x, line->y};
        return paint_positioned_pseudo(context, node, parent, pseudo, line->x,
                                       line->y, 0, 0, SIZE_MAX,
                                       &line->positioned_box, &at);
    }
    if (style.out_of_flow && !style.fixed_position && flowed == NULL
        && !parent->relative_position && !parent->sticky_position
        && !parent->has_transform) {
        int line_height = line->line_height > 0 ? line->line_height
                                                : parent->line_height;
        LineInsetRange added = layout_line_inset_begin(context->layout);
        LayoutStaticPosition at = {
            line->x, line->y, line->start_x,
            line->x == line->start_x ? line->y
                : layout_add_coordinate(line->y, line_height)
        };
        if (!paint_positioned_pseudo(context, node, parent, pseudo, line->x,
                                     line->y, 0, line_height, SIZE_MAX,
                                     &line->positioned_box, &at)) return false;
        layout_line_inset_end(line, &style, added);
        return true;
    }
    /* Width does not apply to a non-replaced inline, including generated
       text. Its glyphs must still advance the surrounding line cursor. */
    bool own_box = (style.has_width && style.display != DISPLAY_INLINE)
        || (style.mask_image != NULL && style.mask_image[0] != '\0')
        || (style.background_image != NULL
            && style.background_image[0] != '\0')
        || style.has_background
        || style.border.left > 0 || style.border.right > 0
        || style.border.top > 0 || style.border.bottom > 0;
    if (!out_of_flow && is_atomic_inline(style.display)) {
        return flow_generated_atomic_pseudo(
            context, node, parent, pseudo, &style, line, flowed);
    }
    bool inline_box = generated_pseudo_is_inline_box(&style);
    if (out_of_flow || (own_box && !inline_box)
        || generated_pseudo_is_flow_block(&style)
        || (!inline_box && (style.generated_text == NULL
                            || style.generated_text_length == 0))) {
        return true;
    }
    int reference = line->base_right - line->base_left;
    resolve_padding(context->sheet, &style, reference);
    resolve_margin(context->sheet, &style, reference);
    size_t command_start = context->layout->count;
    /* Text of its own that does not wrap is one box as well. */
    if ((inline_box || style.white_space_mode == WHITE_SPACE_NOWRAP
         || style.white_space_mode == WHITE_SPACE_PRE)
        && (line->pending_space || line->previous_atomic)
        && generated_box_wraps(context, line, node, parent, pseudo))
        wrap_line(line);
    if (line_clamp_pending(line)) return layout_line_clamp_overflow(line);
    if (inline_box) {
        if (line->pending_space) {
            int before = line->x;
            line_cursor_set_fixed(line, layout_fixed_add(
                line_cursor_fixed(line),
                atomic_inline_spacing_fixed(context, parent, line)));
            line_open_boxes_place(line, line->x - before);
            line->pending_space = false;
        }
        DrawCommand placeholder = {
            .type = DRAW_FILL_RECT, .x = line->x, .y = line->y
        };
        if (layout_add_command(context->layout, placeholder) == NULL)
            return false;
        line_height_include_fixed(
            line, layout_inline_style_line_height_fixed(context, &style));
    }
    int box_x = line->x + style.margin.left, box_y = line->y;
    int left_edges = style.margin.left + style.border.left
                     + style.padding.left;
    line_open_boxes_lead(line, left_edges);
    if (left_edges != 0) line_cursor_set(line, line->x + left_edges);
    size_t link_start = context->layout->link_count;
    size_t control_start = context->layout->control_count;
    size_t node_box_start = context->layout->node_box_count;
    if (style.generated_text_length != 0) {
        line->text_node = node;
        line->text_pseudo = pseudo;
        line->text_host_style = parent;
        line->text_host_edges = style.margin.right + style.border.right
                                + style.padding.right;
        if (!flow_text(context, line, style.generated_text,
                       style.generated_text_length, &style, link_url,
                       link_url_length, link_node)) return false;
    }
    if (inline_box && !paint_inline_background(
            context, line, node, pseudo, &style, command_start, true, box_x,
            line->y != box_y ? 0
                : line->x + style.padding.right + style.border.right - box_x))
        return false;
    if (style.relative_position) {
        int reference_width = line->right - line->start_x;
        int reference_height = line->line_height > 0 ? line->line_height
                                                      : style.line_height;
        if (reference_height < 1) reference_height = 1;
        int dx = 0, dy = 0, inset = 0;
        if (style.has_left
            && resolve_computed_length(
                context->sheet, style.left,
                (style.inset_percent_mask & STYLE_INSET_LEFT_PERCENT) != 0,
                reference_width, &inset)) {
            dx = inset;
        } else if (style.has_right
                   && resolve_computed_length(
                       context->sheet, style.right,
                       (style.inset_percent_mask
                        & STYLE_INSET_RIGHT_PERCENT) != 0,
                       reference_width, &inset)) {
            dx = -inset;
        }
        if (style.has_top
            && resolve_computed_length(
                context->sheet, style.top,
                (style.inset_percent_mask & STYLE_INSET_TOP_PERCENT) != 0,
                reference_height, &inset)) {
            dy = inset;
        } else if (style.has_bottom
                   && resolve_computed_length(
                       context->sheet, style.bottom,
                       (style.inset_percent_mask
                        & STYLE_INSET_BOTTOM_PERCENT) != 0,
                       reference_height, &inset)) {
            dy = -inset;
        }
        if (dx != 0 || dy != 0) {
            layout_translate_range(
                context->layout, command_start, link_start, control_start,
                node_box_start, dx, dy, "generated-relative", node);
        }
    }
    /* A space the words end with stays before what follows them. */
    int right_edges = style.padding.right + style.border.right
                      + style.margin.right;
    if (right_edges != 0) line_cursor_set(line, line->x + right_edges);
    if (flowed != NULL) *flowed = true;
    return apply_pseudo_visual_range(context, node, command_start,
                                    context->layout->count, &style);
}

/* What inline generated content adds to the line's text for bidi: the words
   themselves, or one `atomic` piece for a box of its own. Neither when the
   pseudo is absent or out of the line. The words are the ones the line will
   emit: resolved content is retained once per value. */
const char *layout_generated_line_text(LayoutContext *context,
                                       lxb_dom_node_t *node,
                                       const ComputedStyle *parent,
                                       PseudoElement pseudo, size_t *length,
                                       bool *atomic)
{
    *length = 0;
    *atomic = false;
    ComputedStyle style = layout_style_for_pseudo(context, node, pseudo,
                                                  parent);
    if (!style.generated_content || style.out_of_flow || style.fixed_position
        || style.hidden || style.display == DISPLAY_NONE
        || style.float_mode != FLOAT_NONE
        || generated_pseudo_is_flow_block(&style)) return NULL;
    if (style.display != DISPLAY_INLINE
        || generated_pseudo_is_inline_box(&style)) {
        *atomic = true;
        return NULL;
    }
    layout_resolve_generated_text(context, node, pseudo, &style);
    *length = style.generated_text == NULL ? 0 : style.generated_text_length;
    return style.generated_text;
}

bool flow_generated_inline_pseudo(LayoutContext *context,
                                  lxb_dom_node_t *node,
                                  const ComputedStyle *parent,
                                  PseudoElement pseudo, LineState *line,
                                  const char *link_url,
                                  size_t link_url_length,
                                  lxb_dom_node_t *link_node, bool *flowed)
{
    LayoutDocument *layout = context->layout;
    size_t command_start = layout->count, link_start = layout->link_count;
    size_t control_start = layout->control_count;
    size_t node_box_start = layout->node_box_count;
    size_t line_command_start = line->command_start;
    int cursor = line->x_fixed_valid ? line->x_fixed
        : layout_fixed_from_integer(line->x);
    if (!flow_generated_inline_content(context, node, parent, pseudo, line,
            link_url, link_url_length, link_node, flowed)) return false;
    layout_bidi_note_atomic(line, node, pseudo, command_start, link_start,
                            control_start, node_box_start,
                            line_command_start, cursor);
    return true;
}

/* A card whose one link is stretched over it by a positioned ::after or
   ::before: the generated box takes the link's presses, painted or not. */
static __attribute__((noinline)) bool layout_stretched_link(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int x, int y, int width, int height)
{
    /* Thinner ones are underlines and arrows; one with a negative z-index
       is behind the card. */
    if (!document_node_is_tag(node, LXB_TAG_A) || width < 24 || height < 24
        || layout_pointer_transparent(style)
        || (style->has_z_index && style->z_index < 0)) return true;
    size_t length = 0;
    const char *href = document_attribute(node, "href", &length);
    DrawCommand box = {
        .x = x, .y = y, .width = width, .height = height,
        .z_index = style->has_z_index ? style->z_index : 0
    };
    LayoutDocument *layout = context->layout;
    size_t index = layout->link_count;
    if (!layout_add_link(layout, &box, SIZE_MAX, href, length, node, false))
        return false;
    if (index < layout->link_count) layout->links[index].stretched = 1;
    return true;
}

/* What contains a fixed generated box: a transformed (or alike) box around
   it, or the screen, for which this returns true. */
static bool generated_fixed_block(const LayoutContext *context,
                                  const PositionedBox *containing,
                                  PositionedBox *block)
{
    const ViewportContext *viewport = &context->layout->viewport;
    int height = viewport->css_height > 0 ? viewport->css_height : 272;
    bool captured = containing != NULL && containing->fixed_node != NULL;
    *block = (PositionedBox) {
        .width = context->layout->width, .height = height
    };
    if (!captured) return true;
    block->node = containing->fixed_node;
    block->x = containing->fixed_x;
    block->y = containing->fixed_y;
    block->width = containing->fixed_width;
    if (containing->fixed_height > 0) block->height = containing->fixed_height;
    return false;
}

/* The strokes of a generated box's border, when it has such. */
static TILEFINCH_OUT_OF_LINE bool pseudo_border_strokes(
    LayoutContext *context, const ComputedStyle *style, int x, int y,
    int width, int height, int radius, size_t *insertion, bool *stroked)
{
    const DrawCommand box = {
        .x = x, .y = y, .width = width, .height = height, .radius = radius};
    DrawCommand strokes[LAYOUT_BORDER_STROKES];
    size_t count = layout_border_strokes(context->sheet, style, &box, strokes);
    *stroked = count != 0;
    if (*insertion > context->layout->count)
        *insertion = context->layout->count;
    if (!layout_insert_commands(context, *insertion, strokes, count))
        return false;
    *insertion += count;
    return true;
}

static bool paint_pseudo_internal(LayoutContext *context, lxb_dom_node_t *node,
                         const ComputedStyle *parent, PseudoElement pseudo,
                         int x, int y, int width, int height,
                         size_t insertion_index, int forced_border_height,
                         const PositionedBox *containing,
                         const LayoutStaticPosition *at,
                         const ComputedStyle *flex_style)
{
    bool flex_item = flex_style != NULL;
    ComputedStyle style = flex_item ? *flex_style
        : layout_style_for_pseudo(context, node, pseudo, parent);
    if (!style.generated_content) return true;
    int border_radius_code = stylesheet_border_radius_code(
        context->sheet, &style);
    layout_resolve_generated_text(context, node, pseudo, &style);
    if (flex_item) {
        /* The item formatter paints wrapping text separately, after the
           decoration range. Its main size is already assigned by flex. */
        style.generated_text = NULL;
        style.generated_text_length = 0;
    }
    if (!flex_item) resolve_padding(context->sheet, &style, width);
    /* visibility:hidden boxes keep their geometry (the callers already
       reserved it) but paint nothing; MDN hides its heading anchors' `#`
       this way until hover. */
    bool focus_visibility = !flex_item
        && context->focus_pseudo_visibility_slots < 64u
        && !parent->visibility_hidden
        && style_focus_pseudo_visibility_slot(context->sheet, &style);
    if (!style.generated_content || style.display == DISPLAY_NONE
        || style.hidden || (style.visibility_hidden && !focus_visibility)) return true;
    if (focus_visibility) context->focus_pseudo_visibility_slots++;
    const ImageResource *pseudo_mask = style.mask_image != NULL
                                       && style.mask_image[0] != '\0'
                                       ? images_find_mask_source(
                                           context->images, node,
                                           style.mask_image, pseudo)
                                       : NULL;
    if (style.mask_image != NULL && style.mask_image[0] != '\0'
        && !image_resource_available(pseudo_mask)) {
        layout_size_mask_visual(context, layout_note_unresolved_external_visual(
            context, node, style.mask_image, IMAGE_PRIORITY_KIND_MASK,
            pseudo), &style);
    }
    /* A masked pseudo needs its pixels, not an unmasked solid fallback. */
    if (style.mask_image != NULL && style.mask_image[0] != '\0'
        && pseudo_mask == NULL) return true;
    const FontFace *face = font_context_face_at_weight(
        context->fonts, context->web_fonts, style.font_family,
        style.font_italic, style_uses_bold_face(&style), computed_style_font_weight(&style));
    int text_width = 0;
    int text_height = 0;
    int text_line_height = 0;
    if (style.generated_text != NULL && style.generated_text_length != 0) {
        text_width = layout_style_text_width(
            context, &style, style.generated_text,
            style.generated_text_length);
        text_height = font_line_height_at_size(
            face, computed_style_font_size_fixed(&style));
        if (text_height < 0) text_height = 7 * style.font_scale;
        text_line_height = layout_fixed_ceil(
            layout_inline_style_line_height_fixed(context, &style));
    }
    bool flow_block = generated_pseudo_is_flow_block(&style);
    /* CSS 2.1 10.1: an absolutely positioned pseudo is placed in its
       containing block -- the nearest positioned ancestor's padding box --
       not in the originating box, which is only that block when the
       element is itself positioned.  Insets locate the margin edge
       (10.3.7/10.6.4), so margins and percentages resolve against it too.
       Guardian's pillar underlines are `a::after` bars anchored to the
       positioned list item below the link text. */
    PositionedBox screen;
    bool viewport_fixed = false;
    if (style.fixed_position && forced_border_height <= 0) {
        viewport_fixed = generated_fixed_block(context, containing, &screen);
        containing = &screen;
    }
    bool contained = (style.out_of_flow || style.fixed_position)
                     && containing != NULL && containing->width >= 0
                     && forced_border_height <= 0;
    if (!contained) at = NULL;
    if (at != NULL) {
        bool block = is_block_display(style.display);
        x = block ? at->block_x : at->x;
        y = block ? at->block_y : at->y;
    }
    if (contained && (containing->inline_host != NULL
        || (containing->height_provisional && containing->node != node
        && ((style.has_top && (style.inset_percent_mask
                               & STYLE_INSET_TOP_PERCENT) != 0)
            || (style.has_bottom && (!style.has_top || !style.has_height))
            || (style.has_height && style.height_percent)
            || layout_anchor_pseudo_uses(context, &style))))
        && layout_defer_positioned_pseudo(context, node, pseudo,
                                          containing, x, y, width))
        return true;
    if (contained && layout_anchor_pseudo_uses(context, &style))
        layout_anchor_resolve_pseudo(context, node, pseudo, containing,
                                     &style);
    int box_x = x, box_y = y, box_width = width, box_height = height;
    if (contained) {
        box_x = containing->x;
        box_y = containing->y;
        box_width = containing->width;
        box_height = positioned_box_height_known(containing)
            ? containing->height : height;
        resolve_margin(context->sheet, &style, box_width);
        resolve_padding(context->sheet, &style, box_width);
    }
    if (flow_block && !flex_item) {
        /* generated_block_margins() moved the box already. */
        style.has_left = style.has_right = false;
    }
    /* An in-flow box's percentage block offsets have no definite basis. */
    int inset_height = style.out_of_flow || style.fixed_position
        ? box_height : 0;
    int inset_left = layout_block_resolve_positioned_inset(
        context->sheet, style.left, style.inset_percent_mask,
        STYLE_INSET_LEFT_PERCENT, box_width);
    int inset_right = layout_block_resolve_positioned_inset(
        context->sheet, style.right, style.inset_percent_mask,
        STYLE_INSET_RIGHT_PERCENT, box_width);
    int inset_top = layout_block_resolve_positioned_inset(
        context->sheet, style.top, style.inset_percent_mask,
        STYLE_INSET_TOP_PERCENT, inset_height);
    int inset_bottom = layout_block_resolve_positioned_inset(
        context->sheet, style.bottom, style.inset_percent_mask,
        STYLE_INSET_BOTTOM_PERCENT, inset_height);
    int margin_left = contained ? style.margin.left : 0;
    int margin_right = contained ? style.margin.right : 0;
    int margin_top = contained ? style.margin.top : 0;
    int margin_bottom = contained ? style.margin.bottom : 0;
    int horizontal_edges = style.padding.left + style.padding.right
                           + style.border.left + style.border.right;
    int pseudo_width = style.has_width
                       ? resolve_declared_length(
                           context->sheet, style.width,
                           style.width_percent, box_width)
                         + (contained && !style.box_sizing_border_box
                            ? horizontal_edges : 0)
                       : (flow_block ? width
                          : (text_width > 0
                          ? text_width + horizontal_edges : width));
    if ((flex_item || flow_block || is_atomic_inline(style.display)
         || style.float_mode != FLOAT_NONE) && !style.out_of_flow
        && forced_border_height > 0) {
        /* The caller already resolved the entire border box. Do
           not resolve percentages a second time against that box itself. */
        pseudo_width = width;
    }
    if (!style.has_width && style.has_left && style.has_right) {
        pseudo_width = box_width - inset_left - inset_right
                       - margin_left - margin_right;
    } else if (contained && !style.has_width && text_width <= 0) {
        /* Shrink-to-fit of an empty box is its edges alone. */
        pseudo_width = horizontal_edges;
    }
    if (contained)
        pseudo_width = generated_limit_width(context, &style, box_width,
                                             pseudo_width);
    int pseudo_content_height = style_content_height(
        context->sheet, &style, box_width, box_height);
    if (!style.has_height && pseudo_content_height < text_line_height)
        pseudo_content_height = text_line_height;
    int64_t used_height = (int64_t) pseudo_content_height
                          + style.padding.top + style.padding.bottom
                          + style.border.top + style.border.bottom;
    if (used_height > INT_MAX) used_height = INT_MAX;
    int pseudo_height = forced_border_height > 0
                        ? forced_border_height : (int) used_height;
    /* The block-axis counterpart of left+right above: an auto-height box
       placed by both top and bottom (inset: 4px) spans between them.
       chatgpt.com's send button is such a ::before disc and was never
       drawn. */
    if (forced_border_height <= 0 && !style.has_height && style.has_top
        && style.has_bottom) {
        pseudo_height = box_height - inset_top - inset_bottom
                        - margin_top - margin_bottom;
    }
    /* A row or grid may still stretch an empty item to its height. */
    if (pseudo_width <= 0 || pseudo_height < 0
        || (pseudo_height == 0 && (!flex_item || style.has_height))) return true;
    if (contained && style.has_width && style.has_left && style.has_right) {
        int remaining = box_width - inset_left - inset_right - pseudo_width
            - margin_left - margin_right;
        if (style.margin_left_auto && style.margin_right_auto && remaining >= 0)
            margin_left += remaining / 2;
        else if (style.margin_left_auto && !style.margin_right_auto)
            margin_left += remaining;
    }
    if (contained && style.has_height && style.has_top && style.has_bottom) {
        int remaining = box_height - inset_top - inset_bottom - pseudo_height
            - margin_top - margin_bottom;
        if (style.margin_top_auto && style.margin_bottom_auto)
            margin_top += remaining / 2;
        else if (style.margin_top_auto) margin_top += remaining;
    }
    int pseudo_x = style.has_left ? box_x + inset_left + margin_left
                   : (style.has_right
                      ? box_x + box_width - inset_right - margin_right
                        - pseudo_width
                      : x + margin_left);
    int pseudo_y = style.has_top ? box_y + inset_top + margin_top
                   : (style.has_bottom
                      ? box_y + box_height - inset_bottom - margin_bottom
                        - pseudo_height
                      : (pseudo == PSEUDO_AFTER && at == NULL
                         ? y + height - pseudo_height : y) + margin_top);
    if (at == NULL && style.out_of_flow && !style.has_top && !style.has_bottom
        && (parent->display == DISPLAY_FLEX
            || parent->display == DISPLAY_INLINE_FLEX)
        && (parent->flex_direction == FLEX_ROW
            || parent->flex_direction == FLEX_ROW_REVERSE)) {
        int free = height - parent->border.top - parent->border.bottom
            - parent->padding.top - parent->padding.bottom - pseudo_height
            - style.margin.top - style.margin.bottom;
        AlignItems alignment = flex_item_alignment(parent, &style);
        pseudo_y = y + parent->border.top + parent->padding.top
            + style.margin.top + (alignment == ALIGN_CENTER ? free / 2
                                  : alignment == ALIGN_END ? free : 0);
    }
    size_t link_start = context->layout->link_count;
    if (contained && containing->node != node
        && !layout_stretched_link(context, node, &style, pseudo_x, pseudo_y,
                                  pseudo_width, pseudo_height)) return false;
    size_t command_count_before = context->layout->count;
    if (viewport_fixed && !layout_pointer_transparent(&style)) {
        /* It takes presses whether it paints or not. */
        DrawCommand clear = {
            .type = DRAW_FILL_RECT, .x = pseudo_x, .y = pseudo_y,
            .width = pseudo_width, .height = pseudo_height,
            .opacity_scale = UINT16_MAX
        };
        if (insertion_index > command_count_before)
            insertion_index = command_count_before;
        if (!layout_insert_commands(context, insertion_index, &clear, 1u))
            return false;
        command_count_before++;
        insertion_index++;
    }
    size_t pseudo_command_start = insertion_index <= command_count_before
                                  ? insertion_index : command_count_before;
    /* Normalize the append sentinel before advancing through layers. An
       increment of SIZE_MAX would put the next layer before the entire
       document, shifting pending ancestor background and border indices. */
    size_t next_insertion = pseudo_command_start;
    /* A mask remains one colored image command: painting its source color as
       a separate fill would erase the masked transparency.  A background
       image, however, is an independent CSS layer and must be painted over
       the background color so transparent pixels reveal that color. */
    if (pseudo_mask != NULL) {
        DrawCommand mask = {
            .type = DRAW_IMAGE, .x = pseudo_x, .y = pseudo_y,
            .width = pseudo_width, .height = pseudo_height,
            .color = style.has_background ? style.background : style.color,
            .image = pseudo_mask, .image_fit = style.background_fit,
            .scale = border_radius_code,
            .opacity_scale = alpha_opacity_scale(
                style.has_background ? style.background_alpha
                                     : style.color_alpha)
        };
        const StylePaintStack *paint = stylesheet_paint_stack(
            context->sheet, computed_style_paint_stack_id(&style));
        if (paint != NULL && paint->masks.count != 0)
            layout_place_mask(&mask, style_paint_layer(&paint->masks, 0),
                              pseudo_mask);
        layout_mask_background_gradient(context, &style, &mask);
        if (!layout_insert_command(context, next_insertion++, mask)) return false;
    } else {
        if (style.has_background) {
            DrawCommand fill = {
                .type = DRAW_FILL_RECT, .x = pseudo_x, .y = pseudo_y,
                .text = (const char *) node, .text_length = (uint32_t) pseudo,
                .font_weight = document_attribute(node, "data-tilefinch-focus", NULL) != NULL,
                .width = pseudo_width, .height = pseudo_height,
                .color = style.background, .radius = border_radius_code,
                .opacity_scale = alpha_opacity_scale(style.background_alpha)
            };
            if (!layout_insert_command(context, next_insertion++, fill)) return false;
        }
        const DrawCommand box = {
            .x = pseudo_x, .y = pseudo_y,
            .width = pseudo_width, .height = pseudo_height,
            .radius = border_radius_code,
            .opacity_scale = alpha_opacity_scale(255)
        };
        if (!layout_pseudo_layers(context, node, pseudo, &style, &box,
                                  &next_insertion)) return false;
    }
    bool stroked = false;
    if (pseudo_mask == NULL && !pseudo_border_strokes(
            context, &style, pseudo_x, pseudo_y, pseudo_width, pseudo_height,
            border_radius_code, &next_insertion, &stroked)) return false;
    /* Generated boxes draw their solid border sides like any box (MDN's
       search-button caret and Guardian's pillar separators are bordered
       empty pseudos). Square sides only. */
    for (unsigned side = 0; side < 4u && pseudo_mask == NULL && !stroked; side++) {
        int thickness = side == 0 ? style.border.top
                        : side == 1 ? style.border.right
                        : side == 2 ? style.border.bottom
                                    : style.border.left;
        if (thickness <= 0) continue;
        DrawCommand edge = {
            .type = DRAW_FILL_RECT,
            .x = side == 1 ? pseudo_x + pseudo_width - thickness : pseudo_x,
            .y = side == 2 ? pseudo_y + pseudo_height - thickness : pseudo_y,
            .width = side == 1 || side == 3 ? thickness : pseudo_width,
            .height = side == 0 || side == 2 ? thickness : pseudo_height
        };
        uint8_t edge_alpha = 255;
        edge.color = stylesheet_border_color(
            context->sheet, &style,
            side == 0 ? STYLE_BORDER_TOP
            : side == 1 ? STYLE_BORDER_RIGHT
            : side == 2 ? STYLE_BORDER_BOTTOM : STYLE_BORDER_LEFT,
            &edge_alpha);
        edge.opacity_scale = alpha_opacity_scale(edge_alpha);
        if (edge.width > pseudo_width) edge.width = pseudo_width;
        if (edge.height > pseudo_height) edge.height = pseudo_height;
        if (computed_style_border_line(&style, (StyleBorderSide) side)
            == STYLE_BORDER_NONE) continue;
        if (computed_style_border_line(&style, (StyleBorderSide) side)
            == STYLE_BORDER_SOLID)
            layout_border_triangle(&edge, &style.border, side,
                                   pseudo_x, pseudo_y, pseudo_width, pseudo_height);
        layout_border_broken_line(&edge, computed_style_border_line(
            &style, (StyleBorderSide) side), thickness);
        if (!layout_insert_command(context, next_insertion++, edge)) return false;
    }
    if (style.generated_text != NULL && style.generated_text_length != 0
        && computed_style_font_size_fixed(&style) != 0) {
        int text_space = pseudo_width - style.padding.left
                         - style.padding.right - style.border.left
                         - style.border.right - text_width;
        int text_offset_y = layout_generated_text_offset(&style,
            pseudo_height - style.padding.top - style.padding.bottom
                - style.border.top - style.border.bottom - text_line_height,
            true);
        DrawCommand text = {
            .type = DRAW_TEXT,
            .x = pseudo_x + style.padding.left + style.border.left
                 + layout_generated_text_offset(&style, text_space, false),
            .y = pseudo_y + style.padding.top + style.border.top
                 + text_offset_y + (text_line_height - text_height) / 2,
            .width = text_width,
            .height = text_height,
            .color = style.color,
            .text = style.generated_text,
            .text_length = style.generated_text_length,
            .scale = style.font_scale,
            .font_size = style.font_size,
            .font_weight = draw_font_weight_code_for_style(&style),
            .font_italic = style.font_italic,
            .radius = (int) style.font_size_fraction
                      << LAYOUT_TEXT_FONT_SIZE_FRACTION_SHIFT
                      | (int) style.text_transform
                        << LAYOUT_TEXT_TRANSFORM_SHIFT
                      | (computed_style_kerning_none(&style)
                         ? LAYOUT_TEXT_KERNING_NONE : 0),
            .image_fit = text_decoration_bits(&style),
            .opacity_scale = alpha_opacity_scale(style.color_alpha)
        };
        draw_command_set_text_font_family(&text, style.font_family);
        if (style.word_break_mode & STYLE_TABULAR_NUMS) text.scale |= LAYOUT_TEXT_TABULAR;
        draw_command_set_text_letter_spacing_fixed(&text, style.letter_spacing_fixed);
        layout_style_text_lines(context, &style, &text);
        /* Absolute generated ink has already been positioned. It neither
           aligns to the surrounding line nor contributes to its height. */
        if (style.out_of_flow) text.radius |= LAYOUT_TEXT_BASELINE_ALIGNED;
        if (style.out_of_flow || style.fixed_position)
            text.radius |= LAYOUT_TEXT_OUT_OF_FLOW;
        if (focus_visibility) {
            text.image = (const ImageResource *) node;
            text.image_fit |= (uint8_t) pseudo;
            text.radius |= LAYOUT_TEXT_FIND_EXCLUDED;
            if (style.visibility_hidden) text.opacity_scale = UINT16_MAX;
        }
        size_t shadow_count = 0;
        if (!layout_insert_text_shadow_commands(
                context, &style, &text, next_insertion, &shadow_count)
            || !layout_insert_command(context, next_insertion + shadow_count, text))
            return false;
    }
    size_t inserted = context->layout->count - command_count_before;
    size_t visual_end = flex_item ? context->layout->count
                                  : pseudo_command_start + inserted;
    if (style.has_transform) {
        int origin_x_twice = 0, origin_y_twice = 0;
        layout_transform_origin_twice(
            context->sheet, &style, pseudo_x, pseudo_y,
            pseudo_width, pseudo_height,
            &origin_x_twice, &origin_y_twice);
        int dx, dy;
        style_transform_resolve_translation(context->sheet, &style,
            pseudo_width, pseudo_height, &dx, &dy);
        layout_transform_command_span(
            context->layout, pseudo_command_start,
            visual_end,
            origin_x_twice, origin_y_twice, style.transform_scale_q14,
            style.individual_rotate_quadrants, style.transform_mirrored,
            style_transform_turn(context->sheet, &style), dx, dy);
    }
    if (viewport_fixed && !layout_pointer_transparent(&style))
        pseudo_command_start--;
    if (!apply_pseudo_visual_range(context, node, pseudo_command_start,
                                   visual_end, &style)) return false;
    if (!viewport_fixed || pseudo_command_start >= visual_end) return true;
    LayoutDocument *layout = context->layout;
    bool from_bottom = style.has_bottom && !style.has_top;
    if (!add_fixed_range(layout, pseudo_command_start, visual_end,
            link_start, layout->link_count, layout->control_count,
            layout->control_count, pseudo_y, pseudo_height,
            from_bottom ? inset_bottom + margin_bottom : pseudo_y,
            from_bottom)) return false;
    layout_fixed_range_set_generated(layout, pseudo_command_start, node,
                                     &style, pseudo_x, pseudo_width);
    return true;
}

bool paint_pseudo(LayoutContext *context, lxb_dom_node_t *node,
                         const ComputedStyle *parent, PseudoElement pseudo,
                         int x, int y, int width, int height,
                         size_t insertion_index, int forced_border_height,
                         const PositionedBox *containing)
{
    if (insertion_index == SIZE_MAX && containing == NULL
        && forced_border_height > 0) {
        /* A block in the flow: its text may take several lines. */
        ComputedStyle style = layout_style_for_pseudo(context, node, pseudo,
                                                      parent);
        layout_resolve_generated_text(context, node, pseudo, &style);
        resolve_padding(context->sheet, &style, width);
        if (generated_pseudo_is_flow_block(&style)
            && generated_text_breaks(context, &style, width
                - style.padding.left - style.padding.right
                - style.border.left - style.border.right)) {
            /* generated_block_margins() moved it sideways already. */
            style.has_left = style.has_right = false;
            if (style.relative_position && (style.has_top || style.has_bottom))
                y += style.has_top
                    ? layout_block_resolve_positioned_inset(context->sheet,
                          style.top, style.inset_percent_mask,
                          STYLE_INSET_TOP_PERCENT, 0)
                    : -layout_block_resolve_positioned_inset(context->sheet,
                          style.bottom, style.inset_percent_mask,
                          STYLE_INSET_BOTTOM_PERCENT, 0);
            style.has_top = style.has_bottom = false;
            size_t start = context->layout->count;
            int bottom;
            if (!generated_text_lines(context, node, &style, x, y, width,
                                      &bottom)) return false;
            generated_text_align(context, node, &style, start, 0,
                y + height - style.padding.bottom - style.border.bottom
                    - bottom);
            if (style.visibility_hidden) context->layout->count = start;
            return paint_pseudo_internal(context, node, parent, pseudo, x, y,
                width, height, start, forced_border_height, NULL, NULL,
                &style);
        }
    }
    return paint_pseudo_internal(context, node, parent, pseudo, x, y,
        width, height, insertion_index, forced_border_height, containing,
        NULL, NULL);
}

bool paint_positioned_pseudo(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *parent, PseudoElement pseudo,
                             int x, int y, int width, int height,
                             size_t insertion_index,
                             const PositionedBox *containing,
                             const LayoutStaticPosition *at)
{
    return paint_pseudo_internal(context, node, parent, pseudo, x, y,
        width, height, insertion_index, 0, containing, at, NULL);
}

int layout_generated_flex_width(LayoutContext *context, const FlatItem *item,
                                 bool minimum)
{
    ComputedStyle style = item->style;
    layout_resolve_generated_text(context, item->node, item->generated_pseudo, &style);
    if (!minimum || style.white_space_mode == WHITE_SPACE_NOWRAP
        || style.white_space_mode == WHITE_SPACE_PRE) {
        return layout_style_text_width(context, &style,
            style.generated_text, style.generated_text_length);
    }
    int widest = 0;
    size_t start = 0;
    for (size_t i = 0; i <= style.generated_text_length; i++) {
        if (i != style.generated_text_length && style.generated_text[i] != ' '
            && style.generated_text[i] != '\n' && style.generated_text[i] != '\t')
            continue;
        int width = layout_style_text_width(context, &style,
            style.generated_text != NULL ? style.generated_text + start : NULL,
            i - start);
        if (width > widest) widest = width;
        start = i + 1;
    }
    return widest;
}

bool layout_generated_flex_in_flow(LayoutContext *context, lxb_dom_node_t *node,
                                    const ComputedStyle *style,
                                    PseudoElement pseudo)
{
    ComputedStyle generated = layout_style_for_pseudo(context, node, pseudo, style);
    return generated.generated_content && !generated.hidden
        && generated.display != DISPLAY_NONE && !generated.out_of_flow
        && !generated.fixed_position;
}

bool layout_generated_flex_item(LayoutContext *context, const FlatItem *item,
                                 int x, int y, int width,
                                 int percentage_basis,
                                 int containing_height, int *bottom)
{
    ComputedStyle style = item->style;
    resolve_padding(context->sheet, &style, percentage_basis);
    resolve_margin(context->sheet, &style, percentage_basis);
    int top = style.padding.top + style.border.top;
    int tail = style.padding.bottom + style.border.bottom;
    int box_width = width - style.margin.left - style.margin.right;
    if (box_width < 0) box_width = 0;
    x = layout_add_coordinate(x, style.margin.left);
    y = layout_add_coordinate(y, style.margin.top);
    size_t start = context->layout->count;
    int text_bottom = 0;
    layout_resolve_generated_text(context, item->node, item->generated_pseudo, &style);
    if (!generated_text_lines(context, item->node, &style, x, y, box_width,
                              &text_bottom)) return false;
    if (style.visibility_hidden) context->layout->count = start;
    int height = style_content_height(context->sheet, &style, width,
                                      containing_height) + top + tail;
    if (!style.has_height && text_bottom + tail - y > height)
        height = text_bottom + tail - y;
    generated_text_align(context, item->node, &style, start,
        box_width - style.padding.left - style.padding.right
            - style.border.left - style.border.right,
        y + height - tail - text_bottom);
    if (!paint_pseudo_internal(context, item->node, &item->parent_style,
        item->generated_pseudo, x, y, box_width, height, start, height,
        NULL, NULL, &style)) return false;
    if (item->generated_box != NULL) {
        *item->generated_box = (LayoutNodeBox) {
            .node = item->node,
            .x = x, .y = y, .width = box_width, .height = height,
            .client_width = box_width, .client_height = height,
            .command_start = (uint32_t) start,
            .command_end = (uint32_t) context->layout->count
        };
        layout_note_generated_box(context, item->generated_box,
                                  item->generated_pseudo);
    }
    *bottom = layout_add_coordinate(y + height, style.margin.bottom);
    return true;
}

int layout_generated_item_height(LayoutContext *context, const FlatItem *item,
                                 int width)
{
    ComputedStyle style = item->style;
    layout_resolve_generated_text(context, item->node, item->generated_pseudo, &style);
    resolve_padding(context->sheet, &style, width);
    resolve_margin(context->sheet, &style, width);
    int height = generated_content_height(context, item->node, &style, width,
                                          0);
    return layout_clamp_coordinate((int64_t) height + style.padding.top
        + style.padding.bottom + style.border.top + style.border.bottom
        + style.margin.top + style.margin.bottom);
}

bool layout_generated_area_item(LayoutContext *context, const FlatItem *item,
                                int x, int y, int available, bool stretch,
                                int containing_height, int *bottom)
{
    ComputedStyle style = item->style;
    resolve_padding(context->sheet, &style, available);
    resolve_margin(context->sheet, &style, available);
    int margins = style.margin.left + style.margin.right;
    int edges = style.padding.left + style.padding.right
        + style.border.left + style.border.right;
    int sizing = style.box_sizing_border_box ? 0 : edges;
    int width = available - margins;
    if (style.has_width && !style.width_max_content) {
        width = layout_add_coordinate(resolve_declared_length(context->sheet,
            style.width, style.width_percent, available), sizing);
    } else if (!stretch || style.width_max_content || style.margin_left_auto
               || style.margin_right_auto) {
        int content = layout_add_coordinate(
            layout_generated_flex_width(context, item, false), edges);
        if (content < width) width = content;
    }
    width = generated_limit_width(context, &style, available, width);
    int spare = available - margins - width;
    if (spare > 0 && style.margin_left_auto)
        x = layout_add_coordinate(x, style.margin_right_auto
            ? spare / 2 : spare);
    return layout_generated_flex_item(context, item, x, y,
        layout_add_coordinate(width, margins), available, containing_height,
        bottom);
}

/* The alt text an unloaded <img> paints in a box that holds its slot (a
   DRAW_IMAGE naming the node with no pixels, fixed or ratio): both layout
   sites add it directly after the slot. When the picture arrives the slot
   paints it in place and the alt text is retired
   (navigation_publish_fixed_image_paint), so the box's geometry must be
   the loaded picture's: such alt text is neither a baseline candidate nor
   the text an inline box's background or border is fitted to. Alt text of
   an image with no slot is the box's content and still counts. */
#define LAYOUT_ALT_LINE_LIMIT 6u
#define LAYOUT_ALT_WORD_LIMIT 64u

static bool layout_slotted_alt_text(const LayoutDocument *layout, size_t index)
{
    if (index == 0 || index >= layout->count) return false;
    const DrawCommand *command = &layout->commands[index];
    const DrawCommand *slot = &layout->commands[index - 1];
    /* Later lines of the same text follow the first. */
    for (unsigned line = 1; line < LAYOUT_ALT_LINE_LIMIT && index-- > 1u
             && slot->type == DRAW_TEXT && slot->image == command->image
             && (slot->radius & LAYOUT_TEXT_IMAGE_ALT) != 0; line++) slot--;
    return command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_IMAGE_ALT) != 0
        && slot->type == DRAW_IMAGE && slot->image == NULL
        && slot->text != NULL
        && (const void *) slot->text == (const void *) command->image;
}

/* Fills the inline background placeholder at `index` for the first line
   fragment of the content after it and inserts one rectangle per later
   fragment. Each fragment spans the content on its line, plus the padding
   at the box's own start and end. */
static int line_text_baseline(const LayoutDocument *layout,
                              const DrawCommand *command);

/* The content area of an inline box (CSS 2.1 10.6.1): its own font's
   ascent and descent, whatever the line height or the text inside. */
static bool inline_content_area(const LayoutContext *context,
                                const ComputedStyle *style,
                                const FontFace **used_face,
                                int *ascent, int *height)
{
    const FontFace *face = font_context_face_at_weight(
        context->fonts, context->web_fonts, style->font_family,
        style->font_italic, style_uses_bold_face(style),
        computed_style_font_weight(style));
    *used_face = face;
    return font_content_area_at_size(
        face, computed_style_font_size_fixed(style), ascent, height);
}

/* A bullet's box in browsers: how far left of the text an outside one
   starts, and its size, both from the ascent. */
int layout_list_symbol_offset(const LayoutContext *context,
                              const ComputedStyle *style, int *size)
{
    const FontFace *face = NULL;
    int ascent = 0, height = 0;
    if (!inline_content_area(context, style, &face, &ascent, &height))
        ascent = computed_style_font_size_fixed(style) / 64;
    int offset = ascent * 2 / 3;
    *size = (offset + 1) / 2;
    return offset + 8;
}

int layout_disclosure_offset(const ComputedStyle *style, int *size)
{
    int em = computed_style_font_size_fixed(style);
    *size = em * 2 / 3 / 64;
    return (em * 2 / 3 + em * 2 / 5) / 64;
}

bool layout_disclosure_marker(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *style, bool open,
                              LineState *line)
{
    int size = 0, offset = layout_disclosure_offset(style, &size);
    int x = line->x;
    size_t start = context->layout->count;
    if (!style->list_style_inside) x -= offset;
    int y = layout_add_coordinate(line->y,
        layout_inline_strut_baseline(context, style, node) - size);
    if (size > 1) {
        DrawCommand triangle = {
            .color = style->color,
            .opacity_scale = alpha_opacity_scale(style->color_alpha)};
        /* The one border of an empty box that has a color. */
        StyleEdges sides = {.top = size / 2, .bottom = size - size / 2,
                            .left = size};
        StyleBorderSide side = STYLE_BORDER_LEFT;
        if (open) {
            side = STYLE_BORDER_TOP;
            sides = (StyleEdges) {.left = size / 2, .top = size,
                                  .right = size - size / 2};
        } else if (line->direction_rtl) {
            side = STYLE_BORDER_RIGHT;
            sides.right = size;
            sides.left = 0;
        }
        layout_border_triangle(&triangle, &sides, side, x, y, size, size);
        if (layout_add_command(context->layout, triangle) == NULL)
            return false;
    }
    if (style->list_style_inside) line_cursor_set(line, line->x + offset);
    layout_line_marker(line, start, !style->list_style_inside, offset);
    line->pending_space = false;
    return true;
}

/* Fits a box's vertical extent to the content area around the baseline of
   `text`, its first text on the line. Text without font metrics keeps its
   own line box. */
static int inline_box_extent(const LayoutContext *context,
                             const ComputedStyle *style,
                             const DrawCommand *text, int *y, int *height)
{
    int baseline = line_text_baseline(context->layout, text);
    const FontFace *face;
    int ascent = 0, content = 0;
    *y = text->y;
    *height = text->height;
    if (baseline >= 0
        && inline_content_area(context, style, &face, &ascent, &content)) {
        *y = text->y + baseline - ascent;
        *height = content;
    }
    *y -= style->padding.top + style->border.top;
    *height += style->padding.top + style->padding.bottom
        + style->border.top + style->border.bottom;
    return baseline;
}

/* The same for a box without text on a line that starts at `line_y`. */
static int inline_textless_box_extent(LayoutContext *context,
                                      const ComputedStyle *style, int line_y,
                                      int *y, int *height)
{
    const FontFace *face;
    int ascent = 0, content = 0;
    if (!inline_content_area(context, style, &face, &ascent, &content))
        return -1;
    int baseline = font_line_baseline_at_size(
        face, computed_style_font_size_fixed(style), layout_fixed_ceil(
            layout_inline_style_line_height_fixed(context, style)));
    *y = line_y + baseline - ascent - style->padding.top - style->border.top;
    *height = content + style->padding.top + style->padding.bottom
        + style->border.top + style->border.bottom;
    return baseline;
}

/* The commands of the blocks that split the open inline element (CSS 2.1
   9.2.1.1). Text between two such blocks counts as theirs. */
static bool inline_split_commands(const LayoutDocument *layout,
                                  const LineState *line,
                                  size_t *start, size_t *end)
{
    if (line->split_first == NULL) return false;
    const LayoutNodeBox *first = layout_box_for_node(layout, line->split_first);
    const LayoutNodeBox *last = layout_box_for_node(layout, line->split_last);
    if (first == NULL || last == NULL) return false;
    *start = first->command_start;
    *end = last->command_end;
    return *start < *end;
}

/* What one line fragment of an inline box paints behind its text. The first
   command holds the fragment's baseline until the line is aligned; images
   and gradients use the fields that would hold it, so they follow that
   command (LAYOUT_INLINE_FOLLOWER). */
#define INLINE_FRAGMENT_LAYERS 4u
typedef struct {
    DrawCommand commands[10u + INLINE_FRAGMENT_LAYERS];
    unsigned count;
} InlineFragmentPaint;

/* Whether paint_inline_strokes draws the border as one outline. */
static bool inline_border_uniform(const ComputedStyle *style)
{
    unsigned lines = style->paint_stack_state >> STYLE_BORDER_LINES_SHIFT;
    unsigned line = lines & 3u;
    return style->border.top > 0
        && style->border.top == style->border.right
        && style->border.top == style->border.bottom
        && style->border.top == style->border.left
        && line != STYLE_BORDER_NONE && lines == line * 0x55u;
}

/* Appends the background layers of a fragment's border box `box`. A picture
   that does not repeat along the line belongs to the unbroken box, so of
   several fragments the one nearest its position paints it. */
static void inline_fragment_image(
    LayoutContext *context, lxb_dom_node_t *node, PseudoElement pseudo,
    const ComputedStyle *style, const DrawCommand *box, bool first, bool last,
    InlineFragmentPaint *paint)
{
    StylePaintLayers scratch;
    const StylePaintLayers *layers = layout_background_layers(
        context->sheet, style, &scratch);
    ComputedStyle edges = *style;
    if (!first) edges.border.left = edges.padding.left = 0;
    if (!last) edges.border.right = edges.padding.right = 0;
    size_t count = layers->count < INLINE_FRAGMENT_LAYERS
        ? layers->count : INLINE_FRAGMENT_LAYERS;
    while (count-- > 0) {
        const StylePaintLayer *layer = style_paint_layer(layers, count);
        if (layer->kind == STYLE_PAINT_IMAGE_URL && layer->fit == 0
            && (layer->flags & STYLE_BACKGROUND_NO_REPEAT_X) != 0
            && (layer->flags & STYLE_BACKGROUND_WIDTH_PERCENT) == 0) {
            bool at_end =
                (layer->position_edges & STYLE_PAINT_POSITION_X_PIXELS) != 0
                ? (layer->position_edges & STYLE_PAINT_POSITION_FROM_RIGHT)
                      != 0
                : style_percent_offset_split(layer->position_x,
                                             &(int) {0}) > 50;
            if (at_end ? !last : !first) continue;
        }
        DrawCommand image = {
            .x = box->x, .y = box->y, .width = box->width,
            .height = box->height, .z_index = LAYOUT_INLINE_FOLLOWER,
            .radius = box->radius,
            .opacity_scale = alpha_opacity_scale(255)
        };
        if (layout_generated_layer(context, node, pseudo, &edges, layers,
                                   count, first, &image))
            paint->commands[paint->count++] = image;
    }
}

/* Appends the top unblurred box-shadow layer of a fragment's border box: an
   underline or marker drawn by an offset, or a ring. Like the borders it is
   open where the box continues on another line. Blurred layers and those
   below the first are left out. */
static TILEFINCH_OUT_OF_LINE void inline_fragment_shadow(
    LayoutContext *context, const ComputedStyle *style,
    const DrawCommand *box, bool first, bool last, InlineFragmentPaint *paint)
{
    size_t count = stylesheet_box_shadow_count(context->sheet, style);
    for (size_t i = 0; i < count; i++) {
        const StyleBoxShadow *shadow = stylesheet_box_shadow(
            context->sheet, style, i);
        if (shadow == NULL || style_box_shadow_blur(shadow) != 0) continue;
        bool current = style_box_shadow_uses_current_color(shadow);
        uint8_t alpha = current ? style->color_alpha
                                : (uint8_t) (shadow->argb >> 24);
        if (alpha == 0) continue;
        bool inset = style_box_shadow_is_inset(shadow);
        int spread = shadow->spread;
        int across = shadow->offset_x, down = shadow->offset_y;
        DrawCommand layer = *box;
        layer.color = current ? style->color
                              : shadow->argb & UINT32_C(0x00ffffff);
        layer.opacity_scale = alpha_opacity_scale(alpha);
        /* The shadow fills `outer` except for `hole`: left, top, right and
           bottom of each. */
        int border[4] = {box->x, box->y, box->x + box->width,
                         box->y + box->height};
        int moved[4] = {border[0] + across - spread,
                        border[1] + down - spread,
                        border[2] + across + spread,
                        border[3] + down + spread};
        int outer[4], hole[4];
        if (inset) {
            const int inside[4] = {
                first ? style->border.left : 0, style->border.top,
                last ? style->border.right : 0, style->border.bottom};
            for (unsigned at = 0; at < 4u; at++) {
                int in = at < 2u ? inside[at] : -inside[at];
                int by = (at & 1u) != 0 ? down : across;
                outer[at] = border[at] + in;
                hole[at] = outer[at] + by + (at < 2u ? spread : -spread);
            }
        } else {
            memcpy(outer, moved, sizeof(outer));
            memcpy(hole, border, sizeof(hole));
        }
        if (!first) outer[0] = hole[0] = box->x;
        if (!last) outer[2] = hole[2] = box->x + box->width;
        if (outer[2] <= outer[0] || outer[3] <= outer[1]) return;
        for (unsigned at = 0; at < 4u; at++) {
            unsigned axis = at & 1u;
            if (hole[at] < outer[axis]) hole[at] = outer[axis];
            if (hole[at] > outer[axis + 2u]) hole[at] = outer[axis + 2u];
        }
        if (first && last && across == 0 && down == 0 && spread > 0
            && style_border_radius_maximum(box->radius) > 0) {
            layer.type = DRAW_STROKE_RECT;
            layer.x = outer[0];
            layer.y = outer[1];
            layer.width = outer[2] - outer[0];
            layer.height = outer[3] - outer[1];
            layer.radius = style_border_radius_adjust(
                box->radius, inset ? -style->border.left : spread);
            layer.scale = spread;
            paint->commands[paint->count++] = layer;
            return;
        }
        layer.radius = 0;
        for (unsigned side = 0; side < 4u; side++) {
            bool level = side < 2u;
            DrawCommand part = layer;
            part.x = side == 3u ? hole[2] : outer[0];
            part.y = side == 0u ? outer[1] : side == 1u ? hole[3] : hole[1];
            part.width = (side == 2u ? hole[0] : outer[2]) - part.x;
            part.height = (side == 0u ? hole[1]
                           : level ? outer[3] : hole[3]) - part.y;
            if (part.width > 0 && part.height > 0)
                paint->commands[paint->count++] = part;
        }
        return;
    }
}

/* Fills `paint` for the fragment whose border box is `box`. `sides` leaves a
   border that paint_inline_strokes draws to it. */
static __attribute__((noinline)) void inline_fragment_paint(
    LayoutContext *context, lxb_dom_node_t *node, PseudoElement pseudo,
    const ComputedStyle *style, const DrawCommand *box, bool first, bool last,
    bool sides, InlineFragmentPaint *paint)
{
    paint->count = 1;
    paint->commands[0] = *box;
    if (!style->has_background || style->background_alpha == 0
        || box->width < 0) paint->commands[0].width = 0;
    if (inline_has_background_image(style))
        inline_fragment_image(context, node, pseudo, style, box, first, last,
                              paint);
    inline_fragment_shadow(context, style, box, first, last, paint);
    if (sides && first && last && inline_border_uniform(style)
        && style_border_radius_maximum(box->radius) > 0 && box->width > 0) {
        uint8_t alpha = 255;
        DrawCommand ring = *box;
        ring.type = DRAW_STROKE_RECT;
        ring.color = stylesheet_border_color(context->sheet, style,
                                             STYLE_BORDER_TOP, &alpha);
        ring.opacity_scale = alpha_opacity_scale(alpha);
        ring.scale = style->border.top;
        layout_border_broken_line(&ring, computed_style_border_line(
            style, STYLE_BORDER_TOP), style->border.top);
        paint->commands[paint->count++] = ring;
        return;
    }
    for (unsigned side = 0; sides && side < 4u; side++) {
        int thickness = side == 0 ? style->border.top
            : side == 1 ? style->border.right
            : side == 2 ? style->border.bottom : style->border.left;
        if (thickness <= 0 || (side == 1 && !last) || (side == 3 && !first)
            || computed_style_border_line(style, (StyleBorderSide) side)
                == STYLE_BORDER_NONE) continue;
        uint8_t alpha = 255;
        DrawCommand edge = *box;
        edge.radius = 0;
        edge.color = stylesheet_border_color(
            context->sheet, style, (StyleBorderSide) side, &alpha);
        edge.opacity_scale = alpha_opacity_scale(alpha);
        if (side == 0 || side == 2) edge.height = thickness;
        else edge.width = thickness;
        if (side == 1) edge.x = box->x + box->width - thickness;
        if (side == 2) edge.y = box->y + box->height - thickness;
        if (edge.width > box->width) edge.width = box->width;
        layout_border_broken_line(&edge, computed_style_border_line(
            style, (StyleBorderSide) side), thickness);
        paint->commands[paint->count++] = edge;
    }
}

/* Paints an inline box that has no text on its one, still open line: behind
   the pictures and boxes in it, or as an empty box. */
static __attribute__((noinline)) bool paint_textless_inline_box(
    LayoutContext *context, LineState *line, lxb_dom_node_t *node,
    PseudoElement pseudo, const ComputedStyle *style, size_t index,
    bool sides, int x, int width)
{
    int y = 0, height = 0;
    int baseline = inline_textless_box_extent(context, style, line->y, &y,
                                              &height);
    if (baseline < 0) return true;
    DrawCommand box = {
        .type = DRAW_FILL_RECT, .x = x, .y = y,
        .width = width, .height = height,
        .color = style->background,
        .radius = stylesheet_border_radius_code(context->sheet, style),
        .font_size = -2, .text_length = (uint32_t) baseline,
        .opacity_scale = alpha_opacity_scale(style->background_alpha)
    };
    InlineFragmentPaint paint;
    inline_fragment_paint(context, node, pseudo, style, &box, true, true,
                          sides, &paint);
    context->layout->commands[index] = paint.commands[0];
    for (unsigned i = 1; i < paint.count; i++) {
        if (!layout_insert_command(context, index + i, paint.commands[i]))
            return false;
        line_inset_inserted(line, index + i, 1);
    }
    return true;
}

/* The corners of a fragment: square where the box is broken. */
static int inline_fragment_radius(int code, bool first, bool last)
{
    if (code == 0 || (first && last)) return code;
    if (!first && !last) return 0;
    StyleCornerRadii radii;
    style_border_radius_read(code, &radii);
    return style_border_radius_write(&radii, first ? 1u | 8u : 2u | 4u);
}

/* Widens `fill`, a fragment on a finished line of a box that repeats its
   edges, by those of the boxes inside it that do so too. */
static void inline_clone_extent(const LayoutDocument *layout,
                                const lxb_dom_node_t *node, DrawCommand *fill)
{
    for (const LayoutInlineFragment *part =
             layout_inline_fragment_first(layout, node); part != NULL;
         part = layout_inline_fragment_next(layout, part)) {
        if (part->y >= fill->y + fill->height
            || part->y + part->height <= fill->y || part->x > fill->x
            || part->x + part->width < fill->x + fill->width
            || abs(part->y - fill->y) > 1) continue;
        fill->x = part->x;
        fill->width = part->width;
        return;
    }
}

/* Paints an inline box: its color, image and `sides` behind each line
   fragment of the content after the placeholder at `index`. On the open line
   the box spans `box_width` from `box_x`, when that is not 0; elsewhere it
   spans its text and the pictures beside it. */
static bool paint_inline_background(
    LayoutContext *context, LineState *line, lxb_dom_node_t *node,
    PseudoElement pseudo, const ComputedStyle *style, size_t index,
    bool sides, int box_x, int box_width)
{
    LayoutDocument *layout = context->layout;
    int radius = stylesheet_border_radius_code(context->sheet, style);
    size_t group_start = SIZE_MAX;
    int group_left = 0, group_right = 0, group_top = 0, group_bottom = 0;
    bool first = true;
    int fragment_baseline = 0, fragment_y = 0, fragment_height = 0;
    size_t split_start = 0, split_end = 0;
    bool split = inline_split_commands(layout, line, &split_start, &split_end);
    InlineFragmentPaint paint;
    /* A picture of the next line fragment, seen before its text. */
    DrawCommand picture = {0};
    /* Bounded by the content just laid out; the scan revisits nothing. */
    for (size_t i = index + 1; i <= layout->count; i++) {
        const DrawCommand *command = i < layout->count
            ? &layout->commands[i] : NULL;
        bool text = command != NULL && command->type == DRAW_TEXT
            && command->width > 0 && !layout_slotted_alt_text(layout, i)
            /* On the open line only the text of a box in it is aligned. */
            && !(i >= line->command_start
                 && draw_command_text_baseline_aligned(command))
            && !(split && i >= split_start && i < split_end);
        bool new_line = text && group_start != SIZE_MAX
            && command->y > group_top + (group_bottom - group_top) / 2;
        if (group_start != SIZE_MAX && (command == NULL || new_line)) {
            bool last = command == NULL;
            /* The fragment's text bounds the content area; padding is
               added at the box's own start and end only. */
            bool clone = style->box_decoration_clone;
            int x0 = group_left - (first || clone
                ? style->padding.left + style->border.left : 0);
            int x1 = group_right + (last || clone
                ? style->padding.right + style->border.right : 0);
            DrawCommand fill = {
                .type = DRAW_FILL_RECT, .x = x0,
                .y = fragment_y, .width = x1 - x0, .height = fragment_height,
                .color = style->background,
                .radius = inline_fragment_radius(radius, first || clone,
                                                 last || clone),
                .opacity_scale = alpha_opacity_scale(style->background_alpha)
            };
            /* The fragment follows its text's baseline, not the larger
               surrounding line. Consumed before the display list escapes. */
            bool open = group_start >= line->command_start;
            if (open && last && box_width > 0) {
                fill.x = box_x;
                fill.width = box_width;
            }
            if (clone && !open && pseudo == PSEUDO_NONE)
                inline_clone_extent(layout, node, &fill);
            if (open) {
                fill.font_size = -2;
                fill.text_length = (uint32_t) fragment_baseline;
            }
            inline_fragment_paint(context, node, pseudo, style, &fill,
                                  first || clone, last || clone, sides,
                                  &paint);
            /* A block inside the element ended the line the placeholder at
               `index` is on. A fragment on the open line belongs in that
               line's commands, which its flush aligns; the placeholder then
               stays empty. */
            size_t at = group_start;
            unsigned from = 0;
            if (first && (index >= line->command_start || !open)) {
                paint.commands[0].z_index = 0;
                layout->commands[index] = paint.commands[0];
                at = index + 1u;
                from = 1;
            }
            for (unsigned c = from; c < paint.count; c++, at++) {
                DrawCommand added = paint.commands[c];
                if (!open) added.z_index = 0;
                if (at < line->command_start) line->command_start++;
                if (!layout_insert_command(context, at, added)) return false;
                line_inset_inserted(line, at, 1);
                i++;
                if (split) split = inline_split_commands(
                    layout, line, &split_start, &split_end);
            }
            first = false;
            group_start = SIZE_MAX;
            if (command == NULL) break;
            command = &layout->commands[i];
        }
        if (command == NULL) break;
        int command_right = command->x + command->width;
        int command_bottom = command->y + command->height;
        if (!text) {
            if (command->type != DRAW_IMAGE || i >= line->command_start
                || (split && i >= split_start && i < split_end)) continue;
            if (group_start == SIZE_MAX || command->y >= group_bottom) {
                picture = *command;
                continue;
            }
            if (command->x < group_left) group_left = command->x;
            if (command_right > group_right) group_right = command_right;
            continue;
        }
        if (group_start == SIZE_MAX) {
            group_start = i;
            group_left = command->x;
            group_right = command_right;
            group_top = command->y;
            group_bottom = command_bottom;
            if (picture.width > 0 && picture.y < group_bottom
                && picture.y + picture.height > group_top) {
                if (picture.x < group_left) group_left = picture.x;
                if (picture.x + picture.width > group_right)
                    group_right = picture.x + picture.width;
            }
            picture.width = 0;
            fragment_baseline = inline_box_extent(
                context, style, command, &fragment_y, &fragment_height);
            continue;
        }
        if (command->x < group_left) group_left = command->x;
        if (command_right > group_right) group_right = command_right;
        if (command->y < group_top) group_top = command->y;
        if (command_bottom > group_bottom) group_bottom = command_bottom;
    }
    return !first || index < line->command_start || box_width <= 0
        || paint_textless_inline_box(context, line, node, pseudo, style,
                                     index, sides, box_x, box_width);
}

static bool flow_generated_block_pseudo(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, PseudoElement pseudo,
    LineState *line, const GeneratedPseudoFlow *flow)
{
    if (flow == NULL || !flow->active) return true;
    /* A block-level generated child splits an inline formatting box.  Flush
       any preceding inline content, place the generated margin/border box,
       and start a fresh line so later text alignment cannot translate the
       pseudo fragment with the following text. */
    layout_flush_line(line);
    int width = line->right - line->start_x
                - flow->margin_left - flow->margin_right;
    if (width < 0) width = 0;
    int y = layout_add_coordinate(line->y, flow->margin_top);
    if (!paint_pseudo(context, node, parent, pseudo,
                      line->start_x + flow->margin_left, y,
                      width, flow->border_height, SIZE_MAX,
                      flow->border_height, NULL)) {
        return false;
    }
    line->y = layout_add_coordinate(
        layout_add_coordinate(y, flow->border_height), flow->margin_bottom);
    layout_flush_line(line);
    return true;
}

bool layout_add_link(LayoutDocument *layout, const DrawCommand *command,
                     size_t command_index, const char *url, size_t url_length,
                     lxb_dom_node_t *node, bool pointer_transparent)
{
    if (url == NULL || url_length == 0) return true;
    if (document_node_is_inert(node)) return true;
    if (url_length > LAYOUT_LINK_URL_LENGTH_LIMIT) return false;
    if (layout->link_count == layout->link_capacity) {
        size_t capacity = layout->link_capacity == 0 ? 64
                          : (layout->link_capacity < 1024
                             ? layout->link_capacity * 2
                             : layout->link_capacity + 1024);
        LinkRegion *links = budget_realloc_array(layout->budget, layout->links,
                                                 capacity, sizeof(*links));
        if (links == NULL) return false;
        layout->links = links;
        layout->link_capacity = capacity;
        if (layout_run_bounds_grow(layout->budget,
                                   &layout->link_command_bounds, capacity)) {
            for (size_t i = 0; i < layout->link_count; i++)
                if (links[i].transient_command)
                    layout_run_bounds_raise(
                        &layout->link_command_bounds, i,
                        (uint32_t) (-(int64_t) links[i].z_index - 1));
        }
    }
    int z_index = command->z_index;
    bool transient_command = false;
    if (command->type == DRAW_TEXT && command_index < (size_t) INT_MAX) {
        /*
         * Text links are appended with their draw command. Retain that
         * one-based relationship as a negative value only until the line
         * baseline pass; authored z-index is applied to both objects later.
         */
        z_index = -(int) (command_index + 1u);
        transient_command = true;
        layout_run_bounds_raise(&layout->link_command_bounds,
                                layout->link_count,
                                (uint32_t) command_index);
    }
    layout->links[layout->link_count++] = (LinkRegion) {
        .url = url, .node = node, .x = command->x, .y = command->y,
        .width = command->width, .height = command->height,
        .z_index = z_index, .url_length = (uint32_t) url_length,
        .pointer_transparent = pointer_transparent,
        .transient_command = transient_command
    };
    return true;
}

bool layout_add_control(LayoutDocument *layout, int x, int y,
                        int width, int height, ControlType type,
                        lxb_dom_node_t *node, bool pointer_transparent)
{
    if (document_node_is_inert(node)) return true;
    if (!document_node_is_tag(node, LXB_TAG_LABEL) && node_effectively_disabled(node)) {
        return true;
    }
    if (layout->control_count == layout->control_capacity) {
        size_t capacity = layout->control_capacity == 0
                          ? 16 : layout->control_capacity * 2;
        ControlRegion *controls = budget_realloc_array(
            layout->budget, layout->controls,
            capacity, sizeof(*controls));
        if (controls == NULL) return false;
        layout->controls = controls;
        layout->control_capacity = capacity;
    }
    layout->controls[layout->control_count++] = (ControlRegion) {
        x, y, width, height, type, pointer_transparent, node, 0
    };
    return true;
}

static int line_text_baseline(const LayoutDocument *layout,
                              const DrawCommand *command)
{
    if (layout == NULL || command == NULL || command->type != DRAW_TEXT) {
        return -1;
    }
    const FontFace *face = draw_command_face(layout, command);
    int baseline = font_line_baseline_at_size(
        face, draw_command_text_font_size_fixed(command), command->height);
    if (baseline < 0) {
        baseline = command->height > 0
            ? command->height * 3 / 4 : 0;
    }
    if ((command->radius & LAYOUT_TEXT_ZERO_LINE_HEIGHT) != 0)
        baseline -= command->height / 2;
    return baseline;
}

static int inline_style_line_height_fixed(
    LayoutContext *context, const ComputedStyle *style);

/* A background or border of an inline box, kept beside its text until the
   line's baseline is known. */
static bool command_is_inline_box(const DrawCommand *command)
{
    return command->font_size == -2
        && (command->type == DRAW_FILL_RECT
            || (command->type == DRAW_STROKE_RECT
                && command->image_fit != LAYOUT_STROKE_SIDES));
}

/* Bounds of the first-baseline scan's descendant walk: it visits at most
   as many node boxes as atomic_block_baseline does, keeps at most this many
   out-of-flow command ranges, and looks at most this many commands between
   two ranges to join them. The walk starts at the earliest descendant,
   whose text the scan reaches first; past these bounds later out-of-flow
   text counts, as it did before the walk existed. */
#define BASELINE_DESCENDANT_VISIT_LIMIT 256u
#define BASELINE_OUT_OF_FLOW_RANGE_LIMIT 32u
#define BASELINE_RANGE_JOIN_GAP_LIMIT 64u

typedef struct {
    uint32_t start;
    uint32_t end;
} BaselineCommandRange;

/* The node_boxes index of box, or SIZE_MAX when box is not in that array:
   a generated flex item's box lives in its FlexOrderPlan and has no
   descendant boxes. Compared as integers, since relational operators on
   pointers into different objects are undefined. */
static size_t layout_node_box_index(const LayoutDocument *layout,
                                    const LayoutNodeBox *box)
{
    if (layout->node_boxes == NULL || box == NULL) return SIZE_MAX;
    uintptr_t base = (uintptr_t) layout->node_boxes;
    uintptr_t at = (uintptr_t) box;
    if (at < base) return SIZE_MAX;
    uintptr_t offset = at - base;
    if (offset % sizeof(*box) != 0
        || offset / sizeof(*box) >= layout->node_box_count) return SIZE_MAX;
    return (size_t) (offset / sizeof(*box));
}

/* True when commands [start, end) hold no text, so joining the ranges on
   either side cannot change which text the baseline scan counts. */
static bool baseline_gap_without_text(const LayoutDocument *layout,
                                      size_t start, size_t end)
{
    if (end < start || end - start > BASELINE_RANGE_JOIN_GAP_LIMIT
        || end > layout->count) return false;
    for (size_t i = start; i < end; i++) {
        if (layout->commands[i].type == DRAW_TEXT
            && layout->commands[i].text_length != 0) return false;
    }
    return true;
}

/* One bounded pass over box's descendant boxes collecting the command
   ranges of its out-of-flow (absolute or fixed) descendants, in command
   order. Node boxes are appended in post-order, so the descendants' boxes
   directly precede the container's own, and every box before them was
   finished before the container began (command_start below the
   container's); a binary search finds the first descendant, and the walk
   goes forward from there. A descendant's range comes before its
   ancestor's, which replaces it; a range separated from the previous one
   by no text joins it, so a run of out-of-flow siblings (stacked slides)
   takes one entry. Returns the range count. */
static size_t out_of_flow_descendant_ranges(const LayoutDocument *layout,
                                            const LayoutNodeBox *box,
                                            BaselineCommandRange *ranges)
{
    size_t box_index = layout_node_box_index(layout, box);
    if (box_index == SIZE_MAX) return 0;
    size_t low = 0, high = box_index;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (layout->node_boxes[middle].command_start < box->command_start)
            low = middle + 1;
        else
            high = middle;
    }
    size_t count = 0;
    unsigned visited = 0;
    for (size_t i = low; i < box_index
         && visited < BASELINE_DESCENDANT_VISIT_LIMIT; i++, visited++) {
        const LayoutNodeBox *descendant = &layout->node_boxes[i];
        if (descendant->positioned_ancestor_distance == 0
            || descendant->command_start < box->command_start
            || descendant->command_end <= descendant->command_start) continue;
        BaselineCommandRange range = {
            descendant->command_start, descendant->command_end
        };
        while (count != 0 && ranges[count - 1].start >= range.start
               && ranges[count - 1].end <= range.end) count--;
        if (count != 0) {
            BaselineCommandRange *last = &ranges[count - 1];
            if (range.start >= last->start && range.end <= last->end)
                continue;
            if (range.start >= last->end
                && baseline_gap_without_text(layout, last->end,
                                             range.start)) {
                last->end = range.end;
                continue;
            }
        }
        if (count == BASELINE_OUT_OF_FLOW_RANGE_LIMIT) break;
        ranges[count++] = range;
    }
    return count;
}

bool layout_box_first_text_baseline(const LayoutDocument *layout,
                                    const LayoutNodeBox *box, int *baseline)
{
    BaselineCommandRange ranges[BASELINE_OUT_OF_FLOW_RANGE_LIMIT];
    size_t range_count = 0;
    bool ranges_collected = false;
    size_t end = box->command_end < layout->count ? box->command_end : layout->count;
    for (size_t i = box->command_start; i < end; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT || command->text_length == 0
            || layout_slotted_alt_text(layout, i)) continue;
        /* Out-of-flow text is in the positioned paint phase, as is the
           in-flow text of relative, sticky and z-indexed boxes. Generated
           out-of-flow text carries its own bit; an element's lies inside
           an out-of-flow descendant box. */
        if (draw_command_text_out_of_flow(command)) continue;
        if (draw_command_has_positioned_phase(command)) {
            if (!ranges_collected) {
                range_count = out_of_flow_descendant_ranges(
                    layout, box, ranges);
                ranges_collected = true;
            }
            size_t skip = i;
            for (size_t r = 0; r < range_count; r++) {
                if (ranges[r].start <= i && i < ranges[r].end
                    && ranges[r].end > skip) skip = ranges[r].end;
            }
            if (skip > i) {
                i = skip - 1;
                continue;
            }
        }
        int text = line_text_baseline(layout, command);
        if (text >= 0) {
            *baseline = command->y + text;
            return true;
        }
    }
    return false;
}

/* Moves one atomic inline box, its descendants and the interaction
   regions registered after its own box. */
static void line_translate_atomic(LineState *line, const LineAtomic *atomic,
                                  int dy)
{
    LayoutDocument *layout = line->layout;
    if (dy == 0) return;
    if (atomic->command_end == 0) {
        translate_node_subtree(layout, atomic->node, 0, dy);
        if (line->context != NULL && line->context->inset_anchored_count != 0)
            layout_keep_anchored(line->context, atomic->node, false, 0, dy);
    } else {
        for (size_t i = atomic->command_start;
             i < atomic->command_end && i < layout->count; i++) {
            layout->commands[i].y =
                layout_add_coordinate(layout->commands[i].y, dy);
        }
        LayoutNodeBox *box = layout_box_for_node_mutable(
            layout, atomic->node);
        if (box != NULL) box->y = layout_add_coordinate(box->y, dy);
    }
    for (size_t i = atomic->extra_link_start;
         i < atomic->extra_link_end && i < layout->link_count; i++) {
        layout->links[i].y = layout_add_coordinate(layout->links[i].y, dy);
    }
    for (size_t i = atomic->extra_control_start;
         i < atomic->extra_control_end && i < layout->control_count; i++) {
        layout->controls[i].y =
            layout_add_coordinate(layout->controls[i].y, dy);
    }
}

/* CSS 2.1 10.8: text runs align on their baselines, and atomic inline boxes
   align their own baseline (or, for vertical-align:middle, their midpoint
   raised by half the parent's x-height) to the line baseline; top/bottom
   boxes align to the line box edges once its height is known. On a line
   holding atomic boxes the block's strut takes part as well, which is what
   leaves the descender gap under an image on a line of its own. */
/* Returns how far the line's baseline is below its top, 0 without one. */
static int align_line_text_baselines(LineState *line)
{
    if (line == NULL || line->layout == NULL) return 0;
    LineAtomicStack *stack = line->atomics;
    size_t atomic_first = line->atomic_base;
    size_t atomic_last = stack != NULL ? stack->count : 0;
    if (atomic_first > atomic_last) atomic_first = atomic_last;
    /* An unpainted inline-block still takes part in line alignment. */
    if (line->command_start >= line->layout->count && atomic_first == atomic_last) {
        if (stack != NULL) stack->count = atomic_first;
        return 0;
    }
    /* Text painted inside an atomic box (a control's value, an image's
       alt text) moves with that box, not with the line's own text. */
    for (size_t i = atomic_first; stack != NULL && i < atomic_last; i++) {
        const LineAtomic *atomic = &stack->entries[i];
        size_t start = atomic->command_start, end = atomic->command_end;
        if (end == 0) {
            const LayoutNodeBox *box = layout_box_for_node(
                line->layout, atomic->node);
            if (box == NULL) continue;
            start = box->command_start;
            end = box->command_end;
        }
        for (size_t c = start; c < end && c < line->layout->count; c++) {
            DrawCommand *command = &line->layout->commands[c];
            if (command->type == DRAW_TEXT) {
                command->radius |= LAYOUT_TEXT_BASELINE_ALIGNED;
            }
        }
    }
    int target = 0;
    int line_descent = 0;
    int skip_followers = 0;
    for (size_t i = line->command_start; i < line->layout->count; i++) {
        DrawCommand *command = &line->layout->commands[i];
        if (skip_followers > 0) {
            skip_followers--;
            continue;
        }
        if (command->z_index == LAYOUT_INLINE_FOLLOWER) continue;
        if (draw_command_text_baseline_aligned(command)) continue;
        bool decoration = command_is_inline_box(command);
        if (decoration && command->type == DRAW_FILL_RECT
            && command->width == 0 && command->height == 0
            && command->scale > 0) {
            skip_followers = command->scale;
        }
        int baseline = decoration ? (int) command->text_length
            : line_text_baseline(line->layout, command);
        /* Raised or lowered text takes its room in the line with it. */
        int lowered = decoration || baseline < 0
            || (command->radius & LAYOUT_TEXT_ZERO_LINE_HEIGHT) != 0 ? 0
            : command->y - line->y - line_relative_offset(line, i);
        /* Its shadows and stroke, painted beside it, take none. */
        if (!draw_command_is_text_shadow(command)) {
            if (baseline - lowered > target) target = baseline - lowered;
            if (!decoration && baseline >= 0
                && command->height - baseline + lowered > line_descent)
                line_descent = command->height - baseline + lowered;
        }
        command->z_index = baseline < INT_MAX ? baseline + 1 : INT_MAX;
    }
    int line_baseline = target;
    bool has_atomics = stack != NULL && atomic_last > atomic_first;
    /* The strut takes part in every line box with content (CSS 2.1
       10.8.1): a run of smaller text, or an atomic box, in a block with a
       larger font still gets the block's line height. */
    bool strut = line->strut_baseline > 0 && line->strut_fixed > 0;
    int strut_descent = strut
        ? layout_fixed_ceil(line->strut_fixed) - line->strut_baseline : 0;
    if (line->inline_ascent > 0
        && (!strut || line->inline_descent > strut_descent))
        strut_descent = line->inline_descent;
    int strut_baseline = strut ? line->strut_baseline : 0;
    if (line->inline_ascent > strut_baseline)
        strut_baseline = line->inline_ascent;
    strut = strut_baseline > 0 && (has_atomics || target > 0);
    if (strut && strut_baseline > line_baseline)
        line_baseline = strut_baseline;
    if (has_atomics) {
        int bottom_aligned_height = 0;
        if (strut && strut_descent > line_descent)
            line_descent = strut_descent;
        for (size_t i = atomic_first; i < atomic_last; i++) {
            const LineAtomic *atomic = &stack->entries[i];
            if (atomic->mode == LINE_ATOMIC_BOTTOM
                && atomic->height > bottom_aligned_height)
                bottom_aligned_height = atomic->height;
            if (atomic->mode != LINE_ATOMIC_BASELINE) continue;
            int anchor = atomic->top - line->y + atomic->baseline;
            if (anchor > line_baseline) line_baseline = anchor;
            int descent = atomic->height - atomic->baseline;
            if (descent > line_descent) line_descent = descent;
        }
        /* A taller bottom-aligned box can grow the line above its
           baseline. Retain the baseline-aligned content's descent rather
           than placing all of that extra height below an adjacent image. */
        int required_baseline = bottom_aligned_height - line_descent;
        if (required_baseline > line_baseline)
            line_baseline = required_baseline;
    }
    for (size_t i = line->link_start;
         i < line->layout->link_count; i++) {
        LinkRegion *link = &line->layout->links[i];
        if (!link->transient_command) continue;
        size_t command_index =
            (size_t) (-(int64_t) link->z_index - 1);
        if (command_index >= line->command_start
            && command_index < line->layout->count) {
            const DrawCommand *command =
                &line->layout->commands[command_index];
            if (!draw_command_text_baseline_aligned(command)
                && command->z_index > 0) {
                int baseline = command->z_index - 1;
                link->y = layout_add_coordinate(
                    link->y, line_baseline - baseline);
            }
        }
        link->transient_command = 0;
        link->z_index = 0;
    }
    int used_height = line->line_height, box_dy = 0, shift_followers = 0;
    for (size_t i = line->command_start; i < line->layout->count; i++) {
        DrawCommand *command = &line->layout->commands[i];
        if (shift_followers > 0) {
            shift_followers--;
            command->y = layout_add_coordinate(command->y, box_dy);
            continue;
        }
        if (command->z_index == LAYOUT_INLINE_FOLLOWER) {
            command->z_index = 0;
            command->y = layout_add_coordinate(command->y, box_dy);
            continue;
        }
        if (draw_command_text_baseline_aligned(command)) continue;
        int baseline = command->z_index > 0
            ? command->z_index - 1 : -1;
        command->z_index = 0;
        if (baseline < 0) continue;
        int dy = line_baseline - baseline;
        command->y = layout_add_coordinate(command->y, dy);
        if (command->type != DRAW_TEXT && command->font_size == -2) {
            /* Inline padding/borders paint outside the text but do not
               enlarge its line box or carry text-only radius flags. */
            command->font_size = 0;
            command->text_length = 0;
            if (command->type == DRAW_FILL_RECT && command->width == 0
                && command->height == 0 && command->scale > 0) {
                shift_followers = command->scale;
                command->scale = 0;
            }
            box_dy = dy;
            continue;
        }
        int bottom = command->y - line->y + command->height
            - line_relative_offset(line, i);
        if ((command->radius & LAYOUT_TEXT_ZERO_LINE_HEIGHT) == 0
            && !draw_command_is_text_shadow(command)
            && bottom > used_height) used_height = bottom;
        command->radius |= LAYOUT_TEXT_BASELINE_ALIGNED;
    }
    if (strut && line_baseline + strut_descent > used_height)
        used_height = line_baseline + strut_descent;
    if (has_atomics) {
        for (size_t i = atomic_first; i < atomic_last; i++) {
            const LineAtomic *atomic = &stack->entries[i];
            if (atomic->mode == LINE_ATOMIC_FLOAT) continue;
            int top = atomic->top - line->y;
            if (atomic->mode == LINE_ATOMIC_BASELINE) {
                int dy = line_baseline - (top + atomic->baseline);
                line_translate_atomic(line, atomic, dy);
                top += dy;
            }
            int bottom = atomic->mode == LINE_ATOMIC_BOTTOM
                ? atomic->height : top + atomic->height;
            if (bottom > used_height) used_height = bottom;
        }
        for (size_t i = atomic_first; i < atomic_last; i++) {
            const LineAtomic *atomic = &stack->entries[i];
            if (atomic->mode != LINE_ATOMIC_BOTTOM) continue;
            line_translate_atomic(
                line, atomic,
                used_height - (atomic->top - line->y) - atomic->height);
        }
    }
    if (stack != NULL) stack->count = atomic_first;
    if (used_height > line->line_height) line->line_height = used_height;
    int absolute_baseline = layout_add_coordinate(line->y, line_baseline);
    if (!line->has_baseline) line->first_baseline = absolute_baseline;
    line->last_baseline = absolute_baseline;
    line->has_baseline = true;
    return line_baseline;
}

/* How far `vertical-align: <length>` lifts a box, in whole pixels. */
static int inline_raise(const ComputedStyle *style)
{
    if (style->vertical_align != VERTICAL_LENGTH) return 0;
    int fixed = style->vertical_raise;
    return fixed < 0 ? -((31 - fixed) / 64) : (fixed + 32) / 64;
}

/* How far below its line's baseline `vertical-align` puts an inline box in a
   parent with a font of `size` pixels. */
static int inline_lowered(const ComputedStyle *style, int size)
{
    switch (style->vertical_align) {
    case VERTICAL_SUPER: return -(size / 3 + 1);
    case VERTICAL_SUB: return size / 5 + 1;
    case VERTICAL_MIDDLE: return -size / 8;
    default: return -inline_raise(style);
    }
}

/* The same for text, with the inline boxes it stands in. */
static int line_text_lowered(const LineState *line, const ComputedStyle *style)
{
    const InlineCssomOpenBox *open = line->cssom_open;
    if (open == NULL)
        return style->display != DISPLAY_INLINE || style->out_of_flow
            || style->fixed_position
            ? 0 : inline_lowered(style, style->font_size);
    return open->style == style ? open->lowered
        : open->lowered + inline_lowered(style, style->font_size);
}

/* Records an atomic inline box placed at the top of `line` so the line
   flush can move it to its vertical-align position. `baseline` is the
   box's own baseline from its margin-box top. Past the bounded stack the
   box keeps the historical top alignment. */
static void line_record_atomic(LineState *line, lxb_dom_node_t *node,
                               const ComputedStyle *style,
                               const ComputedStyle *parent,
                               int top, int height, int baseline,
                               size_t command_start,
                               size_t extra_link_start,
                               size_t extra_control_start)
{
    LineAtomicStack *stack = line == NULL ? NULL : line->atomics;
    if (stack == NULL || style == NULL || parent == NULL
        || (node == NULL && command_start == SIZE_MAX)
        || height < 0) return;
    if (stack->count < line->atomic_base) stack->count = line->atomic_base;
    if (stack->count >= LINE_ATOMIC_LIMIT) return;
    uint8_t mode = LINE_ATOMIC_BASELINE;
    int anchor = baseline;
    int parent_size = parent->font_size > 0 ? parent->font_size : 16;
    switch (style->vertical_align) {
    case VERTICAL_TOP:
        mode = LINE_ATOMIC_TOP;
        break;
    case VERTICAL_BOTTOM:
        mode = LINE_ATOMIC_BOTTOM;
        break;
    case VERTICAL_TEXT_TOP:
    case VERTICAL_TEXT_BOTTOM: {
        /* The edge of the parent's content area, not of the line. */
        const FontFace *face;
        int ascent = 0, content = 0;
        bool top_edge = style->vertical_align == VERTICAL_TEXT_TOP;
        if (line->context != NULL
            && inline_content_area(line->context, parent, &face, &ascent,
                                   &content))
            anchor = top_edge ? ascent : height - (content - ascent);
        else mode = top_edge ? LINE_ATOMIC_TOP : LINE_ATOMIC_BOTTOM;
        break;
    }
    case VERTICAL_MIDDLE: {
        const LayoutContext *ctx = line->context;
        const FontFace *face = ctx ? font_context_face_at_weight(
            ctx->fonts, ctx->web_fonts, parent->font_family,
            parent->font_italic, style_uses_bold_face(parent),
            computed_style_font_weight(parent)) : NULL;
        int64_t x_height = font_x_height_fixed(face, computed_style_font_size_fixed(parent));
        if (x_height == 0) x_height = (int64_t)parent_size * 33;
        anchor = (int)(((int64_t)height * 64 + x_height + 64) / 128);
        break;
    }
    case VERTICAL_SUPER:
        anchor = baseline + parent_size / 3 + 1;
        break;
    case VERTICAL_SUB:
        anchor = baseline - (parent_size / 5 + 1);
        break;
    case VERTICAL_LENGTH:
        anchor = baseline + inline_raise(style);
        break;
    default:
        break;
    }
    if (mode == LINE_ATOMIC_BASELINE && parent->display == DISPLAY_INLINE)
        anchor += inline_raise(parent);
    stack->entries[stack->count++] = (LineAtomic) {
        .node = node,
        .command_start = (uint32_t) command_start,
        .command_end = command_start == SIZE_MAX
            ? 0u : (uint32_t) line->layout->count,
        .extra_link_start = (uint32_t) extra_link_start,
        .extra_link_end = (uint32_t) line->layout->link_count,
        .extra_control_start = (uint32_t) extra_control_start,
        .extra_control_end = (uint32_t) line->layout->control_count,
        .top = top,
        .height = height,
        .baseline = anchor,
        .mode = mode
    };
}

/* The baseline of an inline-level block container from its margin-box top:
   its last line box (the first for buttons, flex and grid containers), or
   its bottom margin edge when it has none or clips its overflow
   (CSS 2.1 10.8.1, CSS Flexbox 8.5). */
static int atomic_block_baseline(const LayoutContext *context,
                                 lxb_dom_node_t *node,
                                 const ComputedStyle *style,
                                 int top, int height)
{
    const LayoutDocument *layout = context->layout;
    bool first = document_node_is_tag(node, LXB_TAG_BUTTON)
        || style->display == DISPLAY_INLINE_FLEX
        || style->display == DISPLAY_INLINE_GRID;
    /* Only a block container's baseline falls back to its margin edge when
       it clips; flex and grid containers keep their items' baseline. */
    if (!first && (style->overflow_x_scroll || style->overflow_y_scroll
                   || style->overflow_x_clip_only
                   || style->overflow_y_clip_only)) {
        return height;
    }
    if (style->display == DISPLAY_INLINE_BLOCK
        && context->completed_baseline_node == node) {
        return (first ? context->completed_first_baseline
                      : context->completed_last_baseline) - top;
    }
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box == NULL) return height;
    bool found = false;
    int baseline = height;
    size_t end = box->command_end < layout->count
        ? box->command_end : layout->count;
    for (size_t i = box->command_start; i < end; i++) {
        const DrawCommand *command = &layout->commands[i];
        int candidate;
        if (command->type == DRAW_IMAGE) {
            /* The container's own background is no content. */
            if (command->image != NULL && command->image->node == node
                && command->image->is_background
                && command->image->pseudo == PSEUDO_NONE) continue;
            /* A replaced box in the content sits on its line's baseline
               with its bottom edge. */
            candidate = command->y + command->height - top;
        } else {
            if (command->type != DRAW_TEXT
                || !draw_command_text_baseline_aligned(command)
                || layout_slotted_alt_text(layout, i)) continue;
            int text = line_text_baseline(layout, command);
            if (text < 0) continue;
            candidate = command->y + text - top;
        }
        if (!found || (first ? candidate < baseline : candidate > baseline)) {
            baseline = candidate;
        }
        found = true;
    }
    /* Replaced descendants (loaded or not) sit on their line's baseline
       with their bottom edge. Node boxes are appended in post-order, so the
       descendants' boxes directly precede the container's own. */
    size_t box_index = (size_t) (box - layout->node_boxes);
    unsigned visited = 0;
    for (size_t i = box_index; i-- > 0 && visited < 256u; visited++) {
        const LayoutNodeBox *descendant = &layout->node_boxes[i];
        if (descendant->command_start < box->command_start) break;
        if (descendant->node == NULL || descendant->height <= 0
            || !(document_node_is_tag(descendant->node, LXB_TAG_IMG)
                 || document_node_is_tag(descendant->node, LXB_TAG_SVG)
                 || document_node_is_tag(descendant->node, LXB_TAG_VIDEO)
                 || document_node_is_tag(descendant->node, LXB_TAG_CANVAS)
                 || document_node_is_tag(descendant->node, LXB_TAG_IFRAME))) {
            continue;
        }
        int candidate = descendant->y + descendant->height - top;
        if (!found || (first ? candidate < baseline : candidate > baseline)) {
            baseline = candidate;
        }
        found = true;
    }
    /* A button's flow-root baseline is synthesized at its content edge
       when there is no in-flow line. Padding is not part of that baseline. */
    if (!found && document_node_is_tag(node, LXB_TAG_BUTTON))
        return height - style->margin.bottom - style->border.bottom
                      - style->padding.bottom;
    if (!found || baseline < 0 || baseline > height) return height;
    return baseline;
}

/* The baseline of a single-line form control: its text line, centred in
   the content box, sits on the control's baseline. */
static int atomic_control_baseline(LayoutContext *context,
                                   const ComputedStyle *style,
                                   int content_offset, int content_height)
{
    const FontFace *face = font_context_face_at_weight(
        context->fonts, context->web_fonts, style->font_family,
        style->font_italic, style_uses_bold_face(style), computed_style_font_weight(style));
    int size_fixed = computed_style_font_size_fixed(style);
    int line_height = layout_fixed_ceil(
        font_line_height_fixed_at_size(face, size_fixed));
    if (line_height <= 0) line_height = 7 * style->font_scale;
    int baseline = font_line_baseline_at_size(face, size_fixed, line_height);
    if (baseline < 0) baseline = line_height * 3 / 4;
    return content_offset + (content_height - line_height) / 2 + baseline;
}

int layout_inline_strut_baseline(LayoutContext *context,
                                 const ComputedStyle *style,
                                 lxb_dom_node_t *node)
{
    if (context == NULL || style == NULL) return 0;
    /* Quirks mode's line height quirk: lines holding only atomic boxes
       have no strut. */
    if (node != NULL && node->owner_document != NULL
        && node->owner_document->compat_mode
               == LXB_DOM_DOCUMENT_CMODE_QUIRKS) return 0;
    int line_height = layout_fixed_ceil(
        inline_style_line_height_fixed(context, style));
    if (line_height <= 0) return 0;
    const FontFace *face = font_context_face_at_weight(
        context->fonts, context->web_fonts, style->font_family,
        style->font_italic, style_uses_bold_face(style), computed_style_font_weight(style));
    int baseline = font_line_baseline_at_size(
        face, computed_style_font_size_fixed(style), line_height);
    return baseline > 0 ? baseline : 0;
}

void layout_resolve_text_run(LayoutTextRun *run, const LayoutContext *context,
                             const ComputedStyle *style)
{
    run->metric_bold = style_uses_bold_face(style);
    run->face = font_context_face_at_weight(
        context->fonts, context->web_fonts, style->font_family,
        style->font_italic, run->metric_bold, computed_style_font_weight(style));
    run->family = font_context_metric_family(
        context->web_fonts, style->font_family, run->face);
    if (style->word_break_mode & STYLE_TABULAR_NUMS) run->family |= FONT_METRIC_TABULAR;
    run->synthetic_bold = style_uses_synthetic_weight(
        context->fonts, context->web_fonts, style, run->face);
    run->size_fixed = computed_style_font_size_fixed(style);
    run->scale = style->font_scale;
    run->spacing = style->letter_spacing_fixed;
    run->transform = style->text_transform;
    run->kerning = !computed_style_kerning_none(style);
}

int layout_run_space(LayoutReuseCache *cache, const LayoutTextRun *run,
                     int word_spacing)
{
    int space = layout_text_measure(
        cache, run->face, run->family, " ", 1, run->size_fixed,
        run->synthetic_bold, run->metric_bold, run->scale, 0,
        TEXT_TRANSFORM_NONE, true);
    space = layout_fixed_add(space, word_spacing);
    return space < 0 ? 0 : space;
}

static LayoutTextRun line_command_run(const LayoutDocument *layout,
                                      const DrawCommand *command)
{
    DrawTextFace resolved = draw_command_text_face(layout, command);
    return (LayoutTextRun) {
        .face = resolved.face, .family = resolved.metric_family,
        .size_fixed = draw_command_text_font_size_fixed(command),
        .scale = draw_command_text_scale(command),
        .spacing = draw_command_text_letter_spacing_fixed(command),
        .transform = draw_command_text_transform(command),
        .synthetic_bold = resolved.synthetic_bold,
        .metric_bold = resolved.bold_face,
        .kerning = !draw_command_text_kerning_none(command)
    };
}

static bool layout_word_advance(const LayoutDocument *layout,
    const DrawCommand *c, size_t bytes, int *width)
{
    LayoutTextRun run = line_command_run(layout, c);
    bool exact;
    *width = measured_flow_text_width_fixed_checked(
        run.face, run.family, c->text, bytes, run.size_fixed,
        run.synthetic_bold, run.metric_bold, run.scale, run.spacing,
        run.transform, run.kerning, &exact);
    return exact;
}

/* A decorated run reaches across a collapsed word space to the next
   origin. Reconstruct both widths from the retained font and subpixel
   positions, accepting only an intact, single-line label. */
bool layout_apply_focus_underline(
    LayoutDocument *layout, lxb_dom_node_t *node, bool underline, bool dry_run,
    int *left, int *top, int *right, int *bottom)
{
    enum { MAX_WORDS = 8, MAX_BYTES = 128 };
    /* A zoomed cache owns a scaled copy of each command. Keep its
       geometry and underline state together through ordinary layout. */
    if (layout->viewport.scale_numerator != layout->viewport.scale_denominator)
        return false;
    const char *text = NULL;
    size_t length = 0, children = 0;
    for (lxb_dom_node_t *n = node->first_child; n; n = n->next) {
        if (++children > MAX_WORDS) return false;
        if (n->local_name == LXB_TAG_SVG) continue;
        if (n->type != LXB_DOM_NODE_TYPE_TEXT) return false;
        size_t len = 0;
        const char *s = document_text_data(n, &len);
        if (s == NULL || len > MAX_BYTES) return false;
        while (len && *s == ' ') { s++; len--; }
        while (len && s[len - 1] == ' ') len--;
        if (!len) continue;
        if (text != NULL) return false;
        text = s;
        length = len;
    }
    if (!text) return false;
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    size_t start = box ? box->command_start : 0;
    size_t end = box ? box->command_end : layout->count;
    if (end > layout->count || start > end || end - start > 256) return false;
    while (start < end && (layout->commands[start].type != DRAW_TEXT
           || layout->commands[start].text != text)) start++;
    if (start == end) return false;
    DrawCommand *words = &layout->commands[start];
    int widths[MAX_WORDS];
    size_t count = 0;
    for (size_t pos = 0; pos < length; count++) {
        if (count == MAX_WORDS || count >= end - start) return false;
        const DrawCommand *c = &words[count];
        if (c->type != DRAW_TEXT || c->text != text + pos || !c->text_length
            || c->text_length > length - pos || c->y != words->y
            || c->height != words->height || c->width <= 0
            || (c->radius & LAYOUT_TEXT_RTL) || draw_command_is_text_shadow(c)
            || draw_command_text_paint_code(c) != 0
            || c->image_fit != (underline ? 0 : LAYOUT_TEXT_DECORATION_UNDERLINE))
            return false;
        pos += c->text_length;
        widths[count] = c->width;
        if (pos == length) continue;
        if (text[pos++] != ' ' || pos == length || count + 1 >= end - start)
            return false;
        const DrawCommand *next = c + 1;
        if (!draw_command_text_find_space_before(next) || next->x <= c->x) return false;
        int advance;
        if (!layout_word_advance(layout, c, c->text_length, &advance)) return false;
        int plain = layout_fixed_ceil(layout_fixed_add(advance,
            layout_fixed_fraction(draw_command_text_x_fixed(c))));
        int line = layout_subtract_coordinate(
            layout_fixed_ceil(draw_command_text_x_fixed(next)), c->x);
        if (plain <= 0 || plain > line
            || c->width != (underline ? plain : line)) return false;
        widths[count] = underline ? line : plain;
    }
    if (!dry_run) {
        for (size_t i = 0; i < count; i++) {
            words[i].image_fit = underline ? LAYOUT_TEXT_DECORATION_UNDERLINE : 0;
            words[i].width = widths[i];
        }
    }
    *left = words->x;
    *right = layout_add_coordinate(words[count - 1].x, words[count - 1].width);
    *top = words->y;
    *bottom = layout_add_coordinate(words->y, words->height);
    return true;
}

int layout_text_prefix_width(const LayoutDocument *layout,
                             const DrawCommand *command, size_t bytes,
                             bool trailing, bool *exact)
{
    if (exact) *exact = true;
    if (!bytes || !command->text_length) return 0;
    int spacing = draw_command_text_letter_spacing_fixed(command);
    int full = trailing ? layout_add_coordinate(command->width, (spacing + 32) >> 6)
                        : command->width;
    if (full <= 0) return 0;
    int fraction = layout_fixed_fraction(draw_command_text_x_fixed(command));
    int fixed;
    if (bytes >= command->text_length) {
        /* A Range ending before the word space excludes that space even
           when the underline paints across it. */
        if (trailing && draw_command_text_has_underline(command)
            && command->text_length <= LAYOUT_TEXT_TRANSFORM_LIMIT
            && layout_word_advance(layout, command, command->text_length, &fixed)) {
            int width = layout_fixed_ceil(layout_fixed_add(fixed, fraction));
            int end = layout_add_coordinate(width, (spacing + 32) >> 6);
            if (end >= 0 && end < full) return end;
        }
        return full;
    }
    if (!layout_word_advance(layout, command, bytes, &fixed)) {
        if (exact) *exact = false;
        return (int)((int64_t)full * (int64_t)bytes / command->text_length);
    }
    /* Interior boundaries include the gap before the next glyph.
       Round once at the command's actual subpixel origin. */
    int64_t edge = ((int64_t)fixed + spacing + fraction + 32) / 64;
    return edge < 0 ? 0 : edge > full ? full : (int)edge;
}

static size_t fitting_text_prefix(const LayoutTextRun *run,
                                  const char *text, size_t length,
                                  int available_fixed);

static int run_advance(const LayoutTextRun *run, const char *text, size_t length,
                       int spacing, TextTransformMode transform)
{
    return measured_flow_text_width_fixed(
        run->face, run->family, text, length, run->size_fixed,
        run->synthetic_bold, run->metric_bold, run->scale,
        spacing, transform, run->kerning);
}

static int line_clamp_measure_text(const LayoutDocument *layout,
                                   const DrawCommand *command,
                                   const char *text, size_t length,
                                   TextTransformMode transform)
{
    if (layout == NULL || command == NULL || text == NULL || length == 0) {
        return 0;
    }
    LayoutTextRun run = line_command_run(layout, command);
    return run_advance(&run, text, length, run.spacing, transform);
}

/* How much of a command's text fits in `available` pixels, none if not its
   first character. */
static size_t line_fitting_prefix(const LayoutDocument *layout,
                                  const DrawCommand *text, int available)
{
    LayoutTextRun run = line_command_run(layout, text);
    int limit = layout_fixed_from_integer(available);
    size_t prefix = fitting_text_prefix(&run, text->text, text->text_length, limit);
    if (prefix > text->text_length) prefix = text->text_length;
    return run_advance(&run, text->text, prefix, run.spacing, run.transform)
        > limit ? 0 : prefix;
}

static bool line_ellipsis_marker(LayoutDocument *layout,
    size_t start, size_t end, size_t link_start, size_t link_end, int right)
{
    if (layout == NULL || start >= end || end > layout->count) return true;
    DrawCommand *last = NULL;
    size_t last_index = 0;
    for (size_t i = end; i-- > start;) {
        DrawCommand *candidate = &layout->commands[i];
        if (candidate->type == DRAW_TEXT
            && !draw_command_is_text_shadow(candidate)) {
            last = candidate;
            last_index = i;
            break;
        }
    }
    if (last == NULL) return true;
    static const char marker_text[] = "\xe2\x80\xa6";
    int marker_fixed = line_clamp_measure_text(
        layout, last, marker_text, sizeof(marker_text) - 1,
        TEXT_TRANSFORM_NONE);
    int marker_width = layout_fixed_ceil(marker_fixed);
    if (marker_width < 1) marker_width = 1;
    int available = right - last->x - marker_width;
    if (available < 0) available = 0;
    size_t prefix = available <= 0 ? 0
        : line_fitting_prefix(layout, last, available);
    int prefix_fixed = prefix == 0 ? 0 : line_clamp_measure_text(
        layout, last, last->text, prefix,
        draw_command_text_transform(last));
    /* Preserve the prefix's 26.6 advance.  Rounding it to an integer before
       positioning the marker shifts an injected ellipsis by one pixel for
       common fractional glyph advances, even though an authored ellipsis on
       the same line retains the fraction through the normal inline path. */
    int64_t marker_x_wide = (int64_t) draw_command_text_x_fixed(last)
                            + prefix_fixed;
    int marker_x_fixed = marker_x_wide > INT_MAX ? INT_MAX
        : (marker_x_wide < INT_MIN ? INT_MIN : (int) marker_x_wide);
    DrawCommand marker = *last;
    draw_command_set_text_x_fixed(&marker, marker_x_fixed);
    marker.width = marker_width;
    marker.text = marker_text;
    marker.text_length = sizeof(marker_text) - 1;
    marker.image_fit &= LAYOUT_TEXT_FOCUS_PSEUDO_MASK;
    marker.radius &= ~(LAYOUT_TEXT_FIND_SPACE_BEFORE
                       | LAYOUT_TEXT_FIND_BLOCK_START);
    marker.z_index = 0;
    /* Admit before trimming: failure leaves both text and hit regions intact.
       The append can move the command array, so reacquire by stable index. */
    if (layout_add_command(layout, marker) == NULL) return false;
    last = &layout->commands[last_index];
    last->text_length = (uint32_t) prefix;
    last->width = layout_fixed_ceil(prefix_fixed);
    for (size_t i = link_start; i < link_end && i < layout->link_count; i++) {
        LinkRegion *link = &layout->links[i];
        if (link->x == last->x && link->y == last->y
            && link->width > last->width) link->width = last->width;
    }
    return true;
}

/* A field shows as much of its one line of text as its content box holds. */
bool layout_control_text_fit(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *style, size_t start,
                             int x, int width)
{
    LayoutDocument *layout = context->layout;
    layout_bidi_control_text(context, node, style, start);
    int right = layout_add_coordinate(x, width);
    for (size_t i = start, end = layout->count; i < end; i++) {
        DrawCommand *text = &layout->commands[i];
        if (text->type != DRAW_TEXT) continue;
        if (layout_bidi_command_for_index(layout, i) != NULL) {
            if (!layout_bidi_clip_command(layout, i,
                    layout_fixed_from_integer(x),
                    layout_fixed_from_integer(right)))
                text->opacity_scale = 0;
            continue;
        }
        if ((int64_t) text->x * 64 + line_clamp_measure_text(
                layout, text, text->text, text->text_length,
                draw_command_text_transform(text)) < (int64_t) right * 64 + 64)
            continue; /* aligned text starts at a whole pixel */
        if (computed_style_text_overflow_ellipsis(style)
            && !draw_command_is_text_shadow(text)) {
            if (!line_ellipsis_marker(layout, i, i + 1u, 0, 0, right))
                return false;
            continue;
        }
        int room = layout_subtract_coordinate(right, text->x);
        text->text_length = room <= 0 ? 0 : (uint32_t) line_fitting_prefix(
            layout, text, room);
    }
    return true;
}

bool layout_line_clamp_overflow(LineState *line)
{
    if (line == NULL || !line_clamp_pending(line)) return line != NULL;
    LayoutLineClamp *clamp = line->clamp;
    clamp->pending = false;
    clamp->ended = true;
    return line_ellipsis_marker(line->layout, clamp->command_start,
        clamp->command_end, clamp->link_start, clamp->link_end, clamp->right);
}

/* The same for a line in visual order: the marker stands where the line ends,
   at the left in a right-to-left line, which is still to be moved so that its
   right end meets the edge. Glyphs beyond the marker are not drawn. */
__attribute__((noinline))
static bool line_bidi_ellipsis(LineState *line)
{
    static const char marker_text[] = "\xe2\x80\xa6";
    LayoutDocument *layout = line->layout;
    bool rtl = line->direction_rtl;
    int cursor = line_cursor_fixed(line);
    int low = layout_fixed_from_integer(line->start_x);
    int high = layout_fixed_from_integer(line->right);
    if (rtl) {
        low = layout_fixed_add(low, layout_fixed_subtract(cursor, high));
        high = cursor;
    }
    /* The text nearest the end that still shows gives the marker its font. */
    size_t end = layout->count, selected = SIZE_MAX;
    int width = 0;
    for (size_t i = line->command_start; i < end; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT || command->text_length == 0
            || layout_bidi_command_for_index(layout, i) == NULL) continue;
        int marker = line_clamp_measure_text(
            layout, command, marker_text, sizeof(marker_text) - 1u,
            TEXT_TRANSFORM_NONE);
        int left = draw_command_text_x_fixed(command);
        int right = layout_fixed_add(
            left, layout_fixed_from_integer(command->width));
        if (rtl ? right <= layout_fixed_add(low, marker)
                : left >= layout_fixed_subtract(high, marker)) continue;
        if (selected != SIZE_MAX
            && (left < draw_command_text_x_fixed(&layout->commands[selected]))
                   != rtl) continue;
        selected = i;
        width = marker;
    }
    if (selected == SIZE_MAX) return false;
    DrawCommand marker = layout->commands[selected];
    marker.width = layout_fixed_ceil(width);
    marker.text = marker_text;
    marker.text_length = sizeof(marker_text) - 1u;
    marker.image_fit &= LAYOUT_TEXT_FOCUS_PSEUDO_MASK;
    marker.radius &= ~(LAYOUT_TEXT_FIND_SPACE_BEFORE
                       | LAYOUT_TEXT_FIND_BLOCK_START);
    marker.z_index = 0;
    size_t marker_at = layout->count;
    if (layout_add_command(layout, marker) == NULL) return false;
    if (rtl) low = layout_fixed_add(low, width);
    else high = layout_fixed_subtract(high, width);
    int edge = rtl ? high : low;
    for (size_t i = line->command_start; i < end; i++) {
        DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT || command->text_length == 0) continue;
        if (!layout_bidi_clip_command(layout, i, low, high)) {
            command->opacity_scale = 0;
            continue;
        }
        int left = draw_command_text_x_fixed(command);
        int right = layout_fixed_add(
            left, layout_fixed_from_integer(command->width));
        if (rtl ? left < edge : right > edge) edge = rtl ? left : right;
    }
    if (rtl) edge = layout_fixed_subtract(edge, width);
    draw_command_set_text_x_fixed(&layout->commands[marker_at], edge);
    int left = layout_fixed_floor(low), right = layout_fixed_ceil(high);
    for (size_t i = line->link_start; i < layout->link_count; i++) {
        LinkRegion *link = &layout->links[i];
        int link_right = layout_add_coordinate(link->x, link->width);
        if (link->x < left) link->x = left;
        if (link_right > right) link_right = right;
        link->width = link_right > link->x ? link_right - link->x : 0;
    }
    return true;
}

static bool text_goes_on(const char *text, size_t length, size_t at)
{
    while (at < length && isspace((unsigned char) text[at])) at++;
    return at < length;
}

/* Whether the text of a line that ends in an ellipsis already reaches past
   its edge: what follows is only measured, for the scroll width. */
static bool line_text_past_ellipsis(const LineState *line)
{
    const LayoutDocument *layout = line->layout;
    if (!line->inline_overflow_ellipsis || line->direction_rtl
        || line->bidi_pipeline_expected
        || layout->count <= line->command_start) return false;
    const DrawCommand *last = &layout->commands[layout->count - 1u];
    return last->type == DRAW_TEXT && last->text_length != 0
        && !draw_command_is_text_shadow(last)
        && (int64_t) last->x + last->width > line->right;
}

/* text-overflow belongs to the block's line, not its descendants' inherited
   style. A normal-wrapping block can still overflow through joined no-wrap
   inlines. Reuse the bounded clamp marker without ending subsequent lines. */
static bool line_inline_overflow_ellipsis(LineState *line, bool bidi_resolved)
{
    if (!line->inline_overflow_ellipsis
        || line_cursor_fixed(line) <= (int64_t) line->right * 64) return false;
    if (bidi_resolved) return line_bidi_ellipsis(line);
    if (line->direction_rtl) return false;
    size_t end = line->layout->count, selected = SIZE_MAX;
    bool overflow = false;
    for (size_t i = line->command_start; i < end; i++) {
        const DrawCommand *command = &line->layout->commands[i];
        if (command->type != DRAW_TEXT || command->text_length == 0
            || draw_command_is_text_shadow(command)) continue;
        if ((int64_t) command->x + command->width > line->right)
            overflow = true;
        static const char marker[] = "\xe2\x80\xa6";
        int width = layout_fixed_ceil(line_clamp_measure_text(
            line->layout, command, marker, sizeof(marker) - 1u,
            TEXT_TRANSFORM_NONE));
        if (selected == SIZE_MAX || command->x < line->right - width)
            selected = i;
        if (overflow) break;
    }
    if (!overflow || selected == SIZE_MAX) return false;
    /* Marker admission is optional paint. A refusal retains ordinary box
       clipping, never fails the document or changes its layout geometry. */
    if (!line_ellipsis_marker(line->layout, line->command_start, selected + 1u,
            line->link_start, line->layout->link_count, line->right))
        return false;
    DrawCommand *marker = &line->layout->commands[line->layout->count - 1u];
    int right = marker->x;
    for (size_t i = selected + 1u; i < end; i++) {
        DrawCommand *command = &line->layout->commands[i];
        if (command->x < right) continue;
        /* An image or other box that leaves room for the marker stays. */
        int after = layout_add_coordinate(command->x, command->width);
        if (command->type != DRAW_TEXT
            && after <= layout_subtract_coordinate(line->right, marker->width))
            marker->x = right = after;
        else command->opacity_scale = 0;
    }
    for (size_t i = line->link_start; i < line->layout->link_count; i++) {
        LinkRegion *link = &line->layout->links[i];
        if (link->x >= right) link->width = 0;
        else if ((int64_t) link->x + link->width > right)
            link->width = right - link->x;
    }
    return true;
}

/* A failed flow leaves the open box: the line must not keep pointing at
   the caller's stack frame. */
static bool cssom_box_abandon(LineState *line, InlineCssomOpenBox *open)
{
    line->cssom_open = open->parent;
    return false;
}

/* An inline box takes part in its lines with its own line height even where
   all its text is in child elements (CSS 2.1 10.8.1). */
__attribute__((noinline))
static void inline_box_strut(LayoutContext *context,
                             const ComputedStyle *style,
                             const ComputedStyle *parent,
                             InlineCssomOpenBox *open)
{
    if (open->parent != NULL) {
        open->ascent = open->parent->ascent;
        open->descent = open->parent->descent;
    }
    int height = layout_fixed_ceil(
        inline_style_line_height_fixed(context, style));
    if (style->vertical_align != VERTICAL_BASELINE
        || height > INT16_MAX / 2
        || (height == layout_fixed_ceil(
                inline_style_line_height_fixed(context, parent))
            && computed_style_font_size_fixed(style)
                == computed_style_font_size_fixed(parent)
            && style->font_family == parent->font_family)) return;
    int ascent = layout_inline_strut_baseline(context, style, open->node);
    if (ascent <= 0) return;
    if (open->ascent == 0 || height - ascent > open->descent)
        open->descent = (int16_t) (height - ascent);
    if (ascent > open->ascent) open->ascent = (int16_t) ascent;
}

/* The reported box is around its text's baseline, which the finished line
   gives (layout_align_inline_fragments). */
static void inline_cssom_content_area(LayoutContext *context,
                                      const LineState *line,
                                      const ComputedStyle *style,
                                      InlineCssomOpenBox *open)
{
    const FontFace *face;
    int ascent = 0, content = 0;
    int baseline = line->strut_fixed > 0 ? line->strut_baseline : 0;
    open->style = style;
    open->lowered = inline_lowered(style, open->outer_style->font_size)
        + (open->parent != NULL ? open->parent->lowered : 0);
    int height = layout_fixed_ceil(
        inline_style_line_height_fixed(context, style));
    bool measured = inline_content_area(
        context, style, &face, &ascent, &content);
    int own = font_line_baseline_at_size(
        face, computed_style_font_size_fixed(style), height);
    if (own < 0) own = height * 3 / 4; /* as line_text_baseline() */
    if (own > baseline) baseline = own;
    if (measured) open->height = content;
    else ascent = own;
    open->baseline = open->ascent > baseline ? open->ascent : baseline;
    open->top_edge += ascent - open->lowered;
}

/* Gives the line the room that the open boxes which repeat their edges leave
   it. `next` is for a line about to start: the boxes open on it have their
   left edges there too. */
static __attribute__((noinline)) void line_clone_edges(LineState *line,
                                                       bool next)
{
    int start = next ? 0 : line->clone_start, end = 0;
    int limit = layout_subtract_coordinate(line->base_right, line->base_left);
    if (limit > INT16_MAX) limit = INT16_MAX;
    for (const InlineCssomOpenBox *open = line->cssom_open; open != NULL;
         open = open->parent) {
        if (!open->style->box_decoration_clone) continue;
        /* Edges that leave no room for text are not repeated. */
        int left = next && !open->carried ? open->left_advance : 0;
        int right = open->right_edge + open->right_margin;
        if (left < 0 || right < 0 || left >= limit || right >= limit
            || start + end + left + right > limit - 8) continue;
        start += left;
        end += right;
    }
    line->right += line->clone_end - end;
    if (next) line->start_x += start - line->clone_start;
    line->clone_start = (int16_t) start;
    line->clone_end = (int16_t) end;
}

/* The open boxes stand before the left edges they repeat on a new line. */
static void line_clone_place(LineState *line)
{
    int x = line->start_x;
    for (InlineCssomOpenBox *open = line->cssom_open;
         line->clone_start != 0 && open != NULL; open = open->parent) {
        if (open->style->box_decoration_clone && !open->carried
            && x - open->left_advance >= line->start_x - line->clone_start)
            x -= open->left_advance;
        open->start_x = x + (open->style->box_decoration_clone
                             && !open->carried ? open->left_margin : 0);
    }
}

/* `tail` is the room of the right edges the fragment repeats. */
static void seal_inline_fragment(LineState *line, InlineCssomOpenBox *open,
                                 bool last, int tail)
{
    for (size_t i = open->command_start;
         open->spaced && i < line->layout->count; i++) {
        const DrawCommand *text = &line->layout->commands[i];
        if (text->type != DRAW_TEXT
            || draw_command_text_out_of_flow(text)) continue;
        if (text->x - open->left_edge > open->start_x)
            open->start_x = text->x - open->left_edge;
        open->spaced = false;
    }
    int width = line->x - open->start_x - (last ? open->right_margin : 0);
    /* If the first word moved to the next line, don't report a phantom
       fragment on the previous one. An empty inline still has a box. */
    if (width <= 0 && (!last || open->emitted)) return;
    /* Repeated edges alone make no fragment. */
    if (!last && line->clone_start != 0 && line->x == line->start_x) return;
    width += tail;
    layout_add_inline_fragment(line, open->node, open->start_x,
        line->y - open->top_edge, width > 0 ? width : 0, open->height);
    if (open->baseline > line->fragment_baseline)
        line->fragment_baseline = open->baseline;
    if (line->bidi_flow != NULL)
        layout_bidi_note_fragment(line, open->command_start);
    open->emitted = true;
    open->block_piece = 0;
}

/* A block child splits the inline elements it stands in: each has a piece
   as wide as the line's band around the block. Successive blocks share one
   piece, so an unknown element around a page's sections stays one entry. */
static void add_block_child_fragments(LineState *line, lxb_dom_node_t *child,
                                      int y, int bottom)
{
    LayoutDocument *layout = line->layout;
    if (line->cssom_open == NULL || layout->inline_fragments_disabled) return;
    const LayoutNodeBox *box = layout_box_for_node(layout, child);
    if (box != NULL) {
        y = box->y;
        bottom = layout_add_coordinate(y, box->height);
    }
    int height = layout_subtract_coordinate(bottom, y);
    if (height < 0) height = 0;
    uint16_t own_line = line->cssom_line;
    for (InlineCssomOpenBox *open = line->cssom_open; open != NULL;
         open = open->parent) {
        LayoutInlineFragments *table = layout->inline_fragments;
        LayoutInlineFragment *piece = table != NULL && open->block_piece != 0
            && open->block_piece <= table->count
            ? &table->entries[open->block_piece - 1u] : NULL;
        if (piece != NULL && piece->node == open->node && y >= piece->y) {
            int grown = layout_subtract_coordinate(bottom, piece->y);
            if (grown > piece->height) piece->height = grown;
            continue;
        }
        size_t before = layout_inline_fragment_count(layout);
        layout_add_inline_fragment(
            line, open->node, line->base_left, y,
            layout_subtract_coordinate(line->base_right, line->base_left),
            height);
        size_t after = layout_inline_fragment_count(layout);
        open->block_piece = after > before ? (uint32_t) after : 0;
        open->emitted = true;
    }
    /* The pieces are where the block is, not on a line to align. */
    line->cssom_line = own_line;
}

/* The open line's commands, regions and boxes, all but its fragments. */
static void line_shift_boxes(LineState *line, int offset)
{
    layout_translate_range(line->layout, line->command_start,
                           line->link_start, line->control_start,
                           line->node_box_start, offset, 0,
                           "text-align", NULL);
    line_inset_restore(line, offset);
    if (line->context != NULL && line->context->inset_anchored_count != 0)
        line_keep_anchored(line, offset);
}

void layout_line_shift(LineState *line, int offset)
{
    layout_align_inline_fragments(line, offset, 0, false, 0);
    line_shift_boxes(line, offset);
}

/* Gives the boxes of inline elements on the line the baseline it got, and in
   a reordered line the place of their text. */
static void line_place_inline_boxes(LineState *line, int baseline,
                                    bool reordered)
{
    for (size_t i = line->node_box_start; i < line->layout->node_box_count;
         i++) {
        LayoutNodeBox *box = &line->layout->node_boxes[i];
        if (box->pointer_order_low == 0) continue;
        box->pointer_order_low = 0;
        box->y = layout_add_coordinate(box->y, baseline);
        const LayoutInlineFragment *part = reordered
            ? layout_inline_fragment_first(line->layout, box->node) : NULL;
        if (part == NULL) continue;
        box->x = part->x;
        box->width = part->width;
    }
}

static bool text_span_has_strong_rtl(const char *text, size_t length);

/* A run of right-to-left letters with no Latin one among them. */
static bool text_span_reads_right(const char *text, size_t length)
{
    for (size_t i = 0; i < length; i++)
        if (isalpha((unsigned char) text[i])) return false;
    return text_span_has_strong_rtl(text, length);
}

static bool line_spreads(const LineState *line)
{
    return line->justify || line->text_align_last == TEXT_ALIGN_JUSTIFY;
}

/* Han and kana spread between each other (U+3000 to U+9FFF). */
static bool line_ends_in_ideograph(const LineState *line)
{
    if (line->layout->count <= line->command_start) return false;
    const DrawCommand *last = &line->layout->commands[line->layout->count - 1u];
    return last->type == DRAW_TEXT && last->text_length >= 3u
        && (unsigned char) (last->text[last->text_length - 3u] - 0xe3) <= 6u;
}

/* What a justified line may be spread at. */
static TILEFINCH_OUT_OF_LINE void line_note_gap(LineState *line,
                                                int cursor_fixed)
{
    enum { LINE_GAP_LIMIT = 1 << 16 };
    LayoutContext *context = line->context;
    if (context == NULL) return;
    if (context->line_gap_count == context->line_gap_capacity) {
        size_t capacity = context->line_gap_capacity == 0
            ? 32u : context->line_gap_capacity * 2u;
        int *grown = capacity > LINE_GAP_LIMIT ? NULL
            : budget_realloc_array(line->layout->budget, context->line_gaps,
                                   capacity, sizeof(*grown));
        if (grown == NULL) return;
        context->line_gaps = grown;
        context->line_gap_capacity = capacity;
    }
    /* A space before the start of an element comes before its padding. */
    for (const InlineCssomOpenBox *open = line->cssom_open;
         open != NULL && open->spaced
             && open->text_generation == line->text_generation;
         open = open->parent)
        cursor_fixed = layout_fixed_subtract(
            cursor_fixed, layout_fixed_from_integer(open->left_advance));
    context->line_gaps[context->line_gap_count++] = cursor_fixed;
}

/* `line` with `room` 26.6 pixels to divide among its gaps. */
typedef struct {
    const LineState *line;
    int room;
} LineSpread;

/* How far the gaps before `x_fixed` move what starts, or ends, there. */
static int line_spread_at(const LineSpread *spread, int x_fixed, bool end)
{
    const LineState *line = spread->line;
    const LayoutContext *context = line->context;
    if (x_fixed >= layout_fixed_from_integer(line->right) && !end) return 0;
    size_t count = context->line_gap_count - line->gap_base, before = 0;
    for (size_t i = 0; i < count; i++) {
        int gap = context->line_gaps[line->gap_base + i];
        before += end ? gap + 64 < x_fixed : gap < x_fixed + 64;
    }
    return (int) ((int64_t) spread->room * (int64_t) before
                  / (int64_t) count);
}

static void line_spread_box(const LineSpread *spread, int *x, int *width)
{
    int start = line_spread_at(spread, layout_fixed_from_integer(*x), false);
    int end = line_spread_at(spread, layout_fixed_from_integer(
        layout_add_coordinate(*x, *width)), true);
    int moved = layout_fixed_floor(start);
    *x = layout_add_coordinate(*x, moved);
    if (end > start)
        *width = layout_add_coordinate(*width,
                                       layout_fixed_floor(end) - moved);
}

/* A positioned box in the text stays where its own insets put it. */
static bool line_inset_holds(const LineState *line, LayoutFixedSpan span,
                             size_t i)
{
    for (unsigned r = 0; r < line->inset_count; r++) {
        const LineInsetRange *range = &line->inset[r];
        size_t start = span == LAYOUT_FIXED_SPAN_COMMANDS
            ? range->command_start
            : span == LAYOUT_FIXED_SPAN_LINKS ? range->link_start
            : span == LAYOUT_FIXED_SPAN_CONTROLS ? range->control_start
            : range->node_box_start;
        size_t end = span == LAYOUT_FIXED_SPAN_COMMANDS ? range->command_end
            : span == LAYOUT_FIXED_SPAN_LINKS ? range->link_end
            : span == LAYOUT_FIXED_SPAN_CONTROLS ? range->control_end
            : range->node_box_end;
        if (i >= start && i < end) return true;
    }
    return false;
}

/* Divides the room left on the line, `room` 26.6 pixels, among the spaces
   in it (CSS Text 3, 6.4). */
static TILEFINCH_OUT_OF_LINE void line_justify(LineState *line, int room)
{
    LayoutContext *context = line->context;
    LayoutDocument *layout = line->layout;
    if (line->direction_rtl) {
        int ends = layout_fixed_add(layout_fixed_from_integer(line->start_x),
                                    line_cursor_fixed(line));
        for (size_t i = line->gap_base; i < context->line_gap_count; i++)
            context->line_gaps[i] = layout_fixed_subtract(
                ends, context->line_gaps[i]);
    }
    const LineSpread spread = {line, room};
    for (size_t i = line->command_start; i < layout->count; i++) {
        DrawCommand *command = &layout->commands[i];
        if (line_inset_holds(line, LAYOUT_FIXED_SPAN_COMMANDS, i)) continue;
        if (command->type != DRAW_TEXT) {
            line_spread_box(&spread, &command->x, &command->width);
            continue;
        }
        int x = draw_command_text_x_fixed(command), end = command->x;
        int moved = line_spread_at(&spread, x, false);
        line_spread_box(&spread, &end, &command->width);
        draw_command_set_text_x_fixed(command, layout_fixed_add(x, moved));
        layout_bidi_rebase_command(layout, i, x);
    }
    for (size_t i = line->link_start; i < layout->link_count; i++)
        if (!line_inset_holds(line, LAYOUT_FIXED_SPAN_LINKS, i))
            line_spread_box(&spread, &layout->links[i].x,
                            &layout->links[i].width);
    for (size_t i = line->control_start; i < layout->control_count; i++)
        if (!line_inset_holds(line, LAYOUT_FIXED_SPAN_CONTROLS, i))
            line_spread_box(&spread, &layout->controls[i].x,
                            &layout->controls[i].width);
    for (size_t i = line->node_box_start; i < layout->node_box_count; i++)
        if (!line_inset_holds(line, LAYOUT_FIXED_SPAN_BOXES, i))
            line_spread_box(&spread, &layout->node_boxes[i].x,
                            &layout->node_boxes[i].width);
    LayoutInlineFragments *table = layout->inline_fragments;
    for (size_t i = table == NULL ? 0 : table->count; i-- != 0;) {
        LayoutInlineFragment *f = &table->entries[i];
        if (f->command < line->command_start) break;
        if (f->line == line->cssom_line || f->command > line->command_start)
            line_spread_box(&spread, &f->x, &f->width);
    }
}

/* An inline box without width in a line that holds nothing has no height
   either. */
static void line_flatten_empty_fragments(LineState *line)
{
    LayoutInlineFragments *table = line->layout->inline_fragments;
    if (line->cssom_line == 0 || table == NULL) return;
    for (size_t i = table->count; i-- != 0;) {
        LayoutInlineFragment *f = &table->entries[i];
        if (f->line != line->cssom_line || f->command < line->command_start)
            break;
        if (f->width != 0) continue;
        f->y = line->y;
        f->height = 0;
    }
}

void layout_flush_line(LineState *line)
{
    int tail = 0;
    for (InlineCssomOpenBox *open = line->cssom_open; open != NULL;
         open = open->parent) {
        bool clone = open->style->box_decoration_clone && line->clone_end != 0;
        if (open->carried) continue;
        if (clone) tail += open->right_edge;
        seal_inline_fragment(line, open, false, tail);
        if (clone) tail += open->right_margin;
    }
    if (line->line_height != 0 || line->line_height_fixed != 0
        || line->has_text_character) {
        bool bidi_resolved = layout_bidi_resolve_line(line);
        if (line->bidi_flow != NULL)
            layout_bidi_place_fragments(line, bidi_resolved);
        if (line->bidi_pipeline_expected && !bidi_resolved) {
            /* Without levels, a run of right-to-left letters still reads
               from the right; any other keeps its logical order. */
            for (size_t i = line->command_start;
                 i < line->layout->count; i++) {
                DrawCommand *command = &line->layout->commands[i];
                if (command->type == DRAW_TEXT
                    && !text_span_reads_right(
                        command->text, command->text_length))
                    command->radius &= ~LAYOUT_TEXT_RTL;
            }
        }
        int fragment_height = line->line_height_fixed != 0
            ? layout_fixed_ceil(line->line_height_fixed)
            : line->line_height;
        for (size_t i = line->command_start;
             i < line->layout->count; i++) {
            DrawCommand *command = &line->layout->commands[i];
            if (command->type == DRAW_STROKE_RECT
                && command->font_size == -1) {
                command->height = fragment_height;
                command->font_size = 0;
            }
        }
        if (line->direction_rtl && !bidi_resolved) {
            int start_fixed = layout_fixed_from_integer(line->start_x);
            int content_right_fixed = line_cursor_fixed(line);
            int content_right = layout_fixed_ceil(content_right_fixed);
            for (size_t i = line->command_start;
                 i < line->layout->count; i++) {
                DrawCommand *command = &line->layout->commands[i];
                if (line->marker_outside && i >= line->marker_start
                    && i < line->marker_end) continue;
                if (command->type == DRAW_TEXT) {
                    int old_x_fixed = draw_command_text_x_fixed(command);
                    int mirrored = layout_fixed_add(
                        start_fixed,
                        layout_fixed_subtract(
                            layout_fixed_subtract(
                                content_right_fixed, old_x_fixed),
                            layout_fixed_from_integer(command->width)));
                    draw_command_set_text_x_fixed(command, mirrored);
                    layout_bidi_rebase_command(line->layout, i, old_x_fixed);
                } else {
                    command->x = layout_add_coordinate(
                        line->start_x,
                        content_right - command->x - command->width);
                }
            }
            for (size_t i = line->link_start;
                 i < line->layout->link_count; i++) {
                LinkRegion *link = &line->layout->links[i];
                link->x = layout_add_coordinate(
                    line->start_x,
                    content_right - link->x - link->width);
            }
            for (size_t i = line->control_start;
                 i < line->layout->control_count; i++) {
                ControlRegion *control = &line->layout->controls[i];
                control->x = layout_add_coordinate(
                    line->start_x,
                    content_right - control->x - control->width);
            }
            for (size_t i = line->node_box_start;
                 i < line->layout->node_box_count; i++) {
                LayoutNodeBox *box = &line->layout->node_boxes[i];
                box->x = layout_add_coordinate(
                    line->start_x,
                    content_right - box->x - box->width);
            }
        }
        int baseline = align_line_text_baselines(line);
        if (baseline <= 0) baseline = line->fragment_baseline;
        line_place_inline_boxes(line, baseline, bidi_resolved);
        bool ended = line_inline_overflow_ellipsis(line, bidi_resolved);
        int64_t right_fixed = (int64_t) line->right * 64;
        int64_t cursor_fixed = line_cursor_fixed(line);
        int64_t remaining_fixed = right_fixed - cursor_fixed;
        TextAlign align = line->text_align;
        bool justify = line->wrapped && line->justify;
        if (!line->wrapped && line->text_align_last != TEXT_ALIGN_START) {
            justify = line->text_align_last == TEXT_ALIGN_JUSTIFY;
            if (!justify) align = line->text_align_last;
        }
        int64_t offset_fixed = align == TEXT_ALIGN_CENTER
            ? remaining_fixed / 2
            : (align == TEXT_ALIGN_RIGHT ? remaining_fixed : 0);
        if (remaining_fixed < 0) {
            /* What does not fit a right-to-left line overflows it to the
               left. */
            if (line->direction_rtl) offset_fixed = remaining_fixed;
            int past = layout_subtract_coordinate(
                layout_fixed_ceil(line_cursor_fixed(line)),
                line->direction_rtl ? line->right : line->base_right);
            /* Preserved spaces hang. */
            if (past > line->line_overflow && !line->preserved_space)
                line->line_overflow = past;
        }
        int bounded_offset_fixed = offset_fixed > INT_MAX ? INT_MAX
            : (offset_fixed < INT_MIN ? INT_MIN : (int) offset_fixed);
        int offset = layout_fixed_floor(bounded_offset_fixed);
        if (offset < 0 && !line->direction_rtl) offset = 0;
        justify = justify && remaining_fixed > 0
            && line->context != NULL
            && line->context->line_gap_count > line->gap_base;
        if (justify || (!line->wrapped
                        && line->text_align_last == TEXT_ALIGN_JUSTIFY
                        && !line->direction_rtl)) offset = 0;
        layout_align_inline_fragments(line, offset, baseline,
            line->direction_rtl && !bidi_resolved, layout_fixed_ceil(cursor_fixed));
        if (justify) line_justify(line, (int) remaining_fixed);
        if (offset != 0) {
            line_shift_boxes(line, offset);
            if (line->marker_outside) line_marker_move(line, -offset);
        }
        int height_fixed = line->line_height_fixed;
        if (height_fixed == 0
            || line->line_height > layout_fixed_ceil(height_fixed)) {
            height_fixed = layout_fixed_from_integer(line->line_height);
        }
        if (height_fixed <= 0 && line->strut_fixed > 0
            && (line->has_text_character
                || line->layout->count > line->command_start)) {
            height_fixed = line->strut_fixed;
        }
        if (line->line_gap != 0) {
            height_fixed = layout_fixed_add(
                height_fixed, layout_fixed_from_integer(line->line_gap));
        }
        LayoutLineClamp *clamp = line->clamp;
        if (clamp != NULL && clamp->lines < clamp->limit
            && ++clamp->lines == clamp->limit) {
            clamp->pending = true;
            /* An empty range adds no second marker. */
            clamp->command_start = ended
                ? line->layout->count : line->command_start;
            clamp->command_end = line->layout->count;
            clamp->link_start = line->link_start;
            clamp->link_end = line->layout->link_count;
            clamp->right = line->right;
        }
        line->y_fixed = layout_fixed_add(line_y_fixed(line), height_fixed);
        line->y = layout_fixed_floor(line->y_fixed);
        line->y_fixed_valid = true;
    } else {
        layout_align_inline_fragments(
            line, 0, line->fragment_baseline, false, 0);
        line_flatten_empty_fragments(line);
        line_place_inline_boxes(line, line->fragment_baseline, false);
        /* Nothing to align the paint of an empty inline box to. */
        for (size_t i = line->command_start; i < line->layout->count; i++) {
            DrawCommand *command = &line->layout->commands[i];
            if (command->z_index == LAYOUT_INLINE_FOLLOWER)
                command->z_index = 0;
            if (command_is_inline_box(command)) {
                command->font_size = 0;
                command->text_length = 0;
                if (command->type == DRAW_FILL_RECT && command->width == 0
                    && command->height == 0 && command->scale > 0)
                    command->scale = 0;
            }
        }
    }
    if (line->clone_start != 0 || line->clone_end != 0
        || line->cssom_open != NULL) line_clone_edges(line, true);
    line_cursor_set(line, line->start_x);
    line->wrapped = false;
    if (line->context != NULL && line->context->line_gap_count > line->gap_base)
        line->context->line_gap_count = line->gap_base;
    line->box_fraction = 0;
    line->line_height = 0;
    line->line_height_fixed = 0;
    line->inline_ascent = line->inline_descent = 0;
    /* font_line_height already includes the face's normal line gap. */
    line->line_gap = 0;
    line->first_line_indent = 0;
    line->pending_space = false;
    line->has_text_character = false;
    line->previous_atomic = line->preserved_space = false;
    line->pending_space_letter_spacing = 0;
    line->command_start = line->layout->count;
    line->link_start = line->layout->link_count;
    line->control_start = line->layout->control_count;
    line->node_box_start = line->layout->node_box_count;
    line->cssom_line = 0;
    line->fragment_baseline = 0;
    line->relative_count = 0;
    line->inset_count = 0;
    line->marker_start = line->marker_end = 0;
    line->marker_room = 0;
    line->marker_outside = false;
    if (line->atomics != NULL && line->atomics->count > line->atomic_base) {
        line->atomics->count = line->atomic_base;
    }
    update_float_bounds(line);
    for (InlineCssomOpenBox *open = line->cssom_open; open != NULL;
         open = open->parent) open->start_x = line->start_x;
    line_clone_place(line);
}

/* Ends the line because the next content does not fit. The left edges of
   inline boxes that opened just before that content go with it. */
static void wrap_line(LineState *line)
{
    int x = line->x, advance = 0;
    size_t end = line->layout->count;
    InlineCssomOpenBox *kept = line->cssom_open;
    for (; kept != NULL; kept = kept->parent) {
        int opened = kept->start_x - kept->left_margin;
        if (kept->emitted || kept->command_start != end
            || layout_add_coordinate(opened, kept->left_advance) != x) break;
        kept->carried = true;
        advance = layout_add_coordinate(advance, kept->left_advance);
        x = opened;
        end = kept->open_command;
    }
    if (advance != 0) line_cursor_set(line, x);
    line->wrapped = true;
    layout_flush_line(line);
    x = layout_add_coordinate(line->x, advance);
    for (InlineCssomOpenBox *open = line->cssom_open; open != kept;
         open = open->parent) {
        int opened = layout_subtract_coordinate(x, open->left_advance);
        open->start_x = layout_add_coordinate(opened, open->left_margin);
        open->carried = false;
        x = opened;
    }
    if (advance != 0)
        line_cursor_set(line, layout_add_coordinate(line->x, advance));
}

/* Ends the line before an atomic box that does not fit it, unless the text
   around the box may not wrap (CSS Text 3 3). */
static TILEFINCH_OUT_OF_LINE bool line_wrap_before_atomic(
    LineState *line, const ComputedStyle *parent, int *spacing_fixed,
    int64_t advance_fixed)
{
    if (parent->white_space_mode == WHITE_SPACE_NOWRAP
        || parent->white_space_mode == WHITE_SPACE_PRE
        || line->x == line->start_x
        || (int64_t) line_cursor_fixed(line) + *spacing_fixed + advance_fixed
               <= (int64_t) line->right * 64) {
        if (line_spreads(line) && *spacing_fixed > 0)
            line_note_gap(line, line_cursor_fixed(line));
        return false;
    }
    wrap_line(line);
    *spacing_fixed = 0;
    return true;
}

/* An atomic box that does not fit the still empty line beside floats goes
   down until it does, or until no float is left (CSS 2.1 9.5). `height` is
   the box's own when known, else 0. */
static TILEFINCH_OUT_OF_LINE void line_drop_below_floats(
    LineState *line, int width, int fraction, int height)
{
    fraction += line->box_fraction;
    for (;;) {
        int64_t over = (int64_t) width + line->x - line->right;
        if (over <= 0 || over * 64 + fraction + line->start_fraction
                             + line->right_fraction <= 0) return;
        int end = layout_add_coordinate(line->y, height > 0 ? height : 1);
        int next = INT_MAX;
        for (size_t i = 0; i < line->float_count; i++) {
            const FloatExclusion *exclusion = &line_floats(line)[i];
            if (exclusion->top < end && exclusion->bottom > line->y
                && exclusion->bottom < next) next = exclusion->bottom;
        }
        if (next == INT_MAX) return;
        int start = line->start_x, advance = line->x - start;
        line->y = next;
        line->y_fixed_valid = false;
        update_float_band(line);
        update_float_bounds_for_span(line, height);
        line->start_x = layout_add_coordinate(line->start_x,
                                              line->first_line_indent);
        line_cursor_set(line, layout_add_coordinate(line->start_x, advance));
        for (InlineCssomOpenBox *open = line->cssom_open; open != NULL;
             open = open->parent) open->start_x += line->start_x - start;
    }
}

static int inline_style_line_height_fixed(
    LayoutContext *context, const ComputedStyle *style);

int layout_inline_style_line_height_fixed(
    LayoutContext *context, const ComputedStyle *style)
{
    return inline_style_line_height_fixed(context, style);
}

static int inline_style_line_height_fixed(
    LayoutContext *context, const ComputedStyle *style)
{
    if (style->line_height == STYLE_LINE_HEIGHT_ZERO) return 0;
    const FontFace *face = font_context_face_at_weight(
        context->fonts, context->web_fonts, style->font_family,
        style->font_italic, style_uses_bold_face(style), computed_style_font_weight(style));
    int height_fixed = style->line_height > 0
        ? layout_fixed_from_integer(style->line_height)
        : font_normal_line_height_fixed(
            face, style->font_family, computed_style_font_size_fixed(style));
    return height_fixed >= 0
        ? height_fixed
        : layout_fixed_from_integer(7 * style->font_scale);
}

static void force_line_break(LayoutContext *context, LineState *line,
                             const ComputedStyle *style,
                             const lxb_dom_node_t *node)
{
    /* A BR creates a line box even when the current line has no painted
       content.  In particular, consecutive BR elements must retain their
       intervening blank line instead of collapsing into one break. */
    /* Quirks mode's line height quirk: a BR `node` gives no height to a line
       that has content of its own. */
    if (node == NULL || (line->line_height == 0 && !line->has_text_character)
        || node->owner_document->compat_mode != LXB_DOM_DOCUMENT_CMODE_QUIRKS)
        line_height_include_fixed(
            line, inline_style_line_height_fixed(context, style));
    if (style->line_height != 0) line->line_gap = 0;
    layout_flush_line(line);
}

static bool paint_inline_strokes(
    LayoutContext *context, const ComputedStyle *style,
    int x, int y, int width, size_t background_insertion)
{
    /* A negative margin inside can take back more than the box adds. */
    if (width < 0) width = 0;
    int border_radius_code = stylesheet_border_radius_code(
        context->sheet, style);
    int height = 0, baseline = -1;
    for (size_t i = background_insertion; i < context->layout->count; i++) {
        const DrawCommand *text = &context->layout->commands[i];
        if (text->type != DRAW_TEXT || draw_command_text_baseline_aligned(text)
            || layout_slotted_alt_text(context->layout, i)) continue;
        baseline = inline_box_extent(context, style, text, &y, &height);
        break;
    }
    if (baseline < 0)
        baseline = inline_textless_box_extent(context, style, y, &y, &height);
    if (inline_border_uniform(style)) {
        uint8_t alpha = 255;
        uint32_t color = stylesheet_border_color(
            context->sheet, style, STYLE_BORDER_TOP, &alpha);
        DrawCommand border = {
            .type = DRAW_STROKE_RECT,
            .x = x, .y = y, .width = width > 0 ? width : 1,
            .height = height, .color = color, .scale = style->border.top,
            .font_size = baseline >= 0 ? -2 : -1,
            .text_length = baseline >= 0 ? (uint32_t) baseline : 0,
            .radius = border_radius_code,
            .opacity_scale = alpha_opacity_scale(alpha),
            .image_fit = LAYOUT_STROKE_SOLID
        };
        layout_border_broken_line(&border, computed_style_border_line(
            style, STYLE_BORDER_TOP), style->border.top);
        if (!layout_insert_command(
                context, background_insertion, border)) {
            return false;
        }
        background_insertion++;
    }
    DrawCommand outline;
    if (layout_outline_command(style, x, y, width > 0 ? width : 1, height, 0,
                               &outline)) {
        /* It lies on the box of the line, which is not final yet. */
        outline.x = x;
        outline.y = y;
        outline.width = width > 0 ? width : 1;
        outline.height = height;
        outline.radius = 0;
        outline.font_size = baseline >= 0 ? -2 : -1;
        outline.text_length = baseline >= 0 ? (uint32_t) baseline : 0;
        if (!layout_insert_command(context, background_insertion, outline))
            return false;
    }
    return true;
}

/* Absolutely positioned generated boxes of a relatively positioned inline
   box, which is their containing block (CSS 2.1 10.1): it runs from the
   start of the first line fragment to the end of the last. On the open line
   they move with the box when the line is aligned. */
static __attribute__((noinline)) bool paint_inline_positioned_pseudos(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    LineState *line, size_t command_start, int start_x, int start_y)
{
    ComputedStyle pseudos[2];
    bool painted[2], any = false;
    for (unsigned i = 0; i < 2u; i++) {
        pseudos[i] = layout_style_for_pseudo(
            context, node, i == 0 ? PSEUDO_BEFORE : PSEUDO_AFTER, style);
        painted[i] = pseudos[i].generated_content && pseudos[i].out_of_flow
            && !pseudos[i].fixed_position && !pseudos[i].hidden
            && pseudos[i].display != DISPLAY_NONE;
        any = any || painted[i];
    }
    if (!any) return true;
    LayoutDocument *layout = context->layout;
    int baseline = -1, y = start_y, height = 0;
    bool open;
    for (size_t i = command_start; i < layout->count; i++) {
        const DrawCommand *text = &layout->commands[i];
        if (text->type != DRAW_TEXT || layout_slotted_alt_text(layout, i)
            || (text->radius & LAYOUT_TEXT_OUT_OF_FLOW) != 0) continue;
        baseline = inline_box_extent(context, style, text, &y, &height);
        break;
    }
    if (height == 0)
        baseline = inline_textless_box_extent(context, style, start_y, &y,
                                              &height);
    open = line->y == start_y && baseline >= 0;
    PositionedBox box = line->positioned_box;
    box.node = node;
    box.inline_host = NULL;
    box.height_provisional = false;
    box.x = start_x + style->border.left;
    box.y = y + style->border.top;
    box.width = line->x - style->margin.right - style->border.right - box.x;
    box.height = height - style->border.top - style->border.bottom;
    if (box.width < 0) box.width = 0;
    size_t marker_index = SIZE_MAX;
    if (open) {
        DrawCommand marker = {
            .type = DRAW_FILL_RECT, .x = box.x, .y = y, .font_size = -2,
            .text_length = (uint32_t) baseline
        };
        marker_index = layout->count;
        if (layout_add_command(layout, marker) == NULL) return false;
    }
    for (unsigned i = 0; i < 2u; i++) {
        LayoutStaticPosition at = {
            i == 0 ? box.x + style->padding.left
                   : box.x + box.width - style->padding.right,
            i == 0 ? start_y : line->y, line->start_x,
            layout_add_coordinate(box.y, box.height)
        };
        if (painted[i] && !paint_positioned_pseudo(
                context, node, style, i == 0 ? PSEUDO_BEFORE : PSEUDO_AFTER,
                at.x, box.y, 0, box.height, SIZE_MAX, &box, &at)) return false;
    }
    if (marker_index != SIZE_MAX && layout->count > marker_index + 1u) {
        /* Record how many following commands belong to these pseudos so
           baseline alignment shifts them without clobbering their z-index. */
        size_t count = layout->count - (marker_index + 1u);
        layout->commands[marker_index].scale =
            count > (size_t) INT_MAX ? INT_MAX : (int) count;
    }
    return true;
}

static bool coalesce_rtl_text_fragment(
    LayoutContext *context, size_t command_start, size_t link_start)
{
    if (context == NULL || context->layout == NULL
        || context->layout->count <= command_start + 1
        || context->layout->link_count != link_start) return true;
    DrawCommand *first = &context->layout->commands[command_start];
    if (first->type != DRAW_TEXT) return true;
    char text[256];
    size_t used = 0;
    int right = first->x;
    for (size_t i = command_start; i < context->layout->count; i++) {
        const DrawCommand *command = &context->layout->commands[i];
        if (command->type != DRAW_TEXT || command->text == NULL
            || command->text_length > sizeof(text) - used
            || command->y != first->y || command->height != first->height
            || command->color != first->color
            || command->scale != first->scale
            || command->font_size != first->font_size
            || command->font_family != first->font_family
            || ((command->radius ^ first->radius)
                & LAYOUT_TEXT_FONT_FAMILY_HIGH) != 0
            || command->font_weight != first->font_weight
            || command->font_italic != first->font_italic
            || command->letter_spacing != first->letter_spacing
            || command->image_fit != first->image_fit
            || command->opacity_scale != first->opacity_scale
            || (i != command_start && command->x > right + 1)) {
            return true;
        }
        memcpy(text + used, command->text, command->text_length);
        used += command->text_length;
        right = command->x + command->width;
    }
    const char *retained = layout_retain_generated_text(
        context->layout, text, used);
    if (retained == NULL) return true;
    first = &context->layout->commands[command_start];
    first->text = retained;
    first->text_length = (uint32_t) used;
    first->width = right - first->x;
    context->layout->count = command_start + 1;
    layout_clamp_inline_fragment_commands(context->layout);
    return true;
}


/*
 * Atomic inlines form one typographic run: letter spacing belongs between
 * that run and adjacent text, but not between consecutive atomic boxes.
 * Keep this state in the shared line cursor so images, controls, and CSS
 * atomic boxes cannot drift into subtly different boundary behavior.
 */
static int atomic_inline_spacing_fixed(
    LayoutContext *context, const ComputedStyle *parent,
    const LineState *line)
{
    if (context == NULL || parent == NULL || line == NULL
        || line->x == line->start_x || !line->has_text_character) {
        return 0;
    }
    int spacing = 0;
    if (line->pending_space) {
        LayoutTextRun run;
        layout_resolve_text_run(&run, context, parent);
        spacing = layout_fixed_add(
            layout_run_space(NULL, &run, parent->word_spacing),
            line->pending_space_letter_spacing);
    }
    return spacing;
}

static void line_note_atomic(LineState *line,
                             const ComputedStyle *parent)
{
    int space = !line->pending_space ? 0 : layout_fixed_ceil(
        atomic_inline_spacing_fixed(line->context, parent, line));
    line_open_boxes_place(line, space);
    line->pending_space = false;
    line->has_text_character = true;
    line->previous_atomic = true;
    line->preserved_space = false;
    line->text_generation++;
}

/* A generated inline-block has no DOM box of its own. Reserve its advance
   and register only its commands with the same bounded baseline machinery
   used for replaced elements; moving the originating element would also
   move the surrounding text. Relative offsets affect paint, not the line. */
static bool flow_generated_atomic_pseudo(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent,
    PseudoElement pseudo, const ComputedStyle *style, LineState *line,
    bool *flowed)
{
    ComputedStyle used = *style;
    int reference = line->right - line->start_x;
    resolve_padding(context->sheet, &used, reference);
    resolve_margin(context->sheet, &used, reference);
    int width = used.has_width
        ? resolve_declared_length(context->sheet, used.width,
                                  used.width_percent, reference)
        : layout_style_text_width(context, &used, used.generated_text,
                                   used.generated_text_length);
    int height = style_content_height(context->sheet, &used, reference, 0);
    if (!used.has_height && used.generated_text_length != 0) {
        int line_height = layout_fixed_ceil(
            layout_inline_style_line_height_fixed(context, &used));
        if (height < line_height) height = line_height;
    }
    if (!used.box_sizing_border_box || !used.has_width)
        width = layout_add_coordinate(width, used.padding.left
            + used.padding.right + used.border.left + used.border.right);
    width = generated_limit_width(context, &used, reference, width);
    height = layout_add_coordinate(height, used.padding.top
        + used.padding.bottom + used.border.top + used.border.bottom);
    if (width <= 0 || height <= 0) return true;
    int advance = layout_add_coordinate(width,
                                        used.margin.left + used.margin.right);
    int spacing = atomic_inline_spacing_fixed(context, parent, line);
    (void) line_wrap_before_atomic(line, parent, &spacing,
                                   (int64_t) advance * 64);
    int x = layout_fixed_ceil(
        layout_fixed_add(line_cursor_fixed(line), spacing));
    int top = layout_fixed_ceil(line_y_fixed(line));
    size_t commands = context->layout->count;
    size_t links = context->layout->link_count;
    size_t controls = context->layout->control_count;
    if (!paint_pseudo(context, node, parent, pseudo,
                      layout_add_coordinate(x, used.margin.left),
                      layout_add_coordinate(top, used.margin.top),
                      width, height, SIZE_MAX, height, NULL)) return false;
    int outer_height = layout_add_coordinate(height,
        used.margin.top + used.margin.bottom);
    int baseline = outer_height;
    if (used.generated_text_length != 0
        && !used.overflow_x_scroll && !used.overflow_y_scroll
        && !used.overflow_x_clip_only && !used.overflow_y_clip_only) {
        for (size_t i = commands; i < context->layout->count; i++) {
            const DrawCommand *command = &context->layout->commands[i];
            int text_baseline = line_text_baseline(context->layout, command);
            if (text_baseline >= 0) {
                int relative_y = used.has_top ? used.top
                    : used.has_bottom ? -used.bottom : 0;
                baseline = command->y - top - relative_y + text_baseline;
            }
        }
    }
    line_record_atomic(line, NULL, &used, parent, top, outer_height,
                        baseline, commands, links, controls);
    line_height_include_fixed(line,
                               layout_fixed_from_integer(outer_height));
    line_cursor_set(line, layout_add_coordinate(x, advance));
    line_note_atomic(line, parent);
    line->pending_space = false;
    if (flowed != NULL) *flowed = true;
    return true;
}

/* A picture in place of a list item's marker, at its own size. */
bool flow_marker_picture(LayoutContext *context, LineState *line,
                         const ComputedStyle *style,
                         const ImageResource *picture)
{
    LayoutDocument *layout = context->layout;
    size_t commands = layout->count, links = layout->link_count;
    size_t controls = layout->control_count;
    DrawCommand command = {
        .type = DRAW_IMAGE, .x = line->x,
        .y = layout_fixed_ceil(line_y_fixed(line)),
        .width = image_resource_intrinsic_width(picture),
        .height = image_resource_intrinsic_height(picture),
        .image = picture, .opacity_scale = alpha_opacity_scale(
            style->visibility_hidden ? 0 : 255)
    };
    if (layout_add_command(layout, command) == NULL) return false;
    line_record_atomic(line, NULL, style, style, command.y, command.height,
                       command.height, commands, links, controls);
    line_height_include_fixed(line, layout_fixed_from_integer(command.height));
    line_cursor_set(line, layout_add_coordinate(command.x, command.width));
    line_note_atomic(line, style);
    return true;
}

int layout_single_text_advance_fixed(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int used_width)
{
    if (context == NULL || node == NULL || style == NULL
        || style->has_width || node->first_child == NULL
        || node->first_child != node->last_child
        || node->first_child->type != LXB_DOM_NODE_TYPE_TEXT) {
        return layout_fixed_from_integer(used_width);
    }
    size_t length = 0;
    const char *text = layout_text_data(node->first_child, &length);
    if (text == NULL) return layout_fixed_from_integer(used_width);
    LayoutTextRun run;
    layout_resolve_text_run(&run, context, style);
    int content = layout_run_width(NULL, &run, text, length);
    int edges = style->margin.left + style->margin.right
                + style->border.left + style->border.right
                + style->padding.left + style->padding.right;
    int measured = layout_fixed_add(
        layout_fixed_add(content, style->letter_spacing_fixed),
        layout_fixed_from_integer(edges));
    /* Keep every min/max/shrink-to-fit clamp authoritative. Only retain the
       fractional advance when it rounds to the already-selected used box
       width, so visual geometry and the inline cursor cannot diverge. */
    return layout_fixed_ceil(measured) == used_width
           ? measured : layout_fixed_from_integer(used_width);
}

size_t utf8_codepoints(const char *text, size_t length)
{
    size_t count = 0;
    for (size_t at = 0; at < length;) {
        unsigned codepoint = 0;
        size_t used = font_utf8_next(
            text + at, length - at, &codepoint);
        if (used == 0) break;
        if (!font_codepoint_default_ignorable(codepoint)) count++;
        at += used;
    }
    return count;
}

size_t utf8_character_length(const char *text, size_t available)
{
    if (available == 0) return 0;
    unsigned char lead = (unsigned char) text[0];
    size_t length = lead < 0x80u ? 1
                    : ((lead & 0xe0u) == 0xc0u ? 2
                       : ((lead & 0xf0u) == 0xe0u ? 3
                          : ((lead & 0xf8u) == 0xf0u ? 4 : 1)));
    if (length > available) return 1;
    for (size_t i = 1; i < length; i++) {
        if (((unsigned char) text[i] & 0xc0u) != 0x80u) return 1;
    }
    return length;
}

static bool unicode_line_break_ideograph(unsigned codepoint)
{
    return (codepoint >= 0x2e80u && codepoint <= 0x9fffu)
        || (codepoint >= 0xac00u && codepoint <= 0xd7a3u)
        || (codepoint >= 0xf900u && codepoint <= 0xfaffu)
        || (codepoint >= 0x3040u && codepoint <= 0x30ffu)
        || (codepoint >= 0x31f0u && codepoint <= 0x31ffu)
        || (codepoint >= 0x20000u && codepoint <= 0x3ffffu);
}

static bool unicode_line_break_extender(unsigned codepoint)
{
    return (codepoint >= 0x0300u && codepoint <= 0x036fu)
        || (codepoint >= 0x0591u && codepoint <= 0x05c7u)
        || (codepoint >= 0x0610u && codepoint <= 0x061au)
        || (codepoint >= 0x064bu && codepoint <= 0x065fu)
        || (codepoint >= 0x06d6u && codepoint <= 0x06edu)
        || (codepoint >= 0x08d3u && codepoint <= 0x0903u)
        || (codepoint >= 0x093au && codepoint <= 0x094fu)
        || (codepoint >= 0x0951u && codepoint <= 0x0957u)
        || (codepoint >= 0x0962u && codepoint <= 0x0963u)
        || (codepoint >= 0x1ab0u && codepoint <= 0x1affu)
        || (codepoint >= 0x1dc0u && codepoint <= 0x1dffu)
        || (codepoint >= 0xfe00u && codepoint <= 0xfe0fu)
        || (codepoint >= 0xfe20u && codepoint <= 0xfe2fu)
        || (codepoint >= 0xe0100u && codepoint <= 0xe01efu)
        || codepoint == 0x200du;
}

size_t layout_text_cluster_length(const char *text, size_t available)
{
    size_t used = utf8_character_length(text, available);
    if (used == 0) return 0;
    bool join_next = false;
    while (used < available) {
        unsigned codepoint = 0;
        size_t next = font_utf8_next(
            text + used, available - used, &codepoint);
        if (next == 0) break;
        if (unicode_line_break_extender(codepoint) || join_next) {
            used += next;
            join_next = codepoint == 0x200du;
            continue;
        }
        break;
    }
    return used;
}

static bool unicode_line_break_closing(unsigned codepoint)
{
    switch (codepoint) {
        case 0x3001u: case 0x3002u: case 0xff01u: case 0xff0cu:
        case 0xff0eu: case 0xff1au: case 0xff1bu: case 0xff1fu:
        case 0x3009u: case 0x300bu: case 0x300du: case 0x300fu:
        case 0x3011u: case 0x3015u: case 0x3017u: case 0x3019u:
        case 0x301bu: case 0xff09u: case 0xff3du: case 0xff5du:
            return true;
        default:
            return false;
    }
}

static bool unicode_line_break_opening(unsigned codepoint)
{
    switch (codepoint) {
        case 0x3008u: case 0x300au: case 0x300cu: case 0x300eu:
        case 0x3010u: case 0x3014u: case 0x3016u: case 0x3018u:
        case 0x301au: case 0xff08u: case 0xff3bu: case 0xff5bu:
            return true;
        default:
            return false;
    }
}

static size_t line_segment_length(const char *text, size_t available,
                                 bool keep_cjk_together, bool hyphens_none,
                                 bool *discard, bool *ascii)
{
    if (discard != NULL) *discard = false;
    if (ascii != NULL) *ascii = false;
    if (text == NULL || available == 0) return 0;
    unsigned first = 0;
    size_t first_length = font_utf8_next(text, available, &first);
    if (first_length == 0) return 0;
    /* U+200B creates an ordinary opportunity without ink. Soft hyphen is
       likewise invisible unless the line ends there: flow_soft_hyphen(). */
    if (first == 0x200bu || (first == 0x00adu && !hyphens_none)) {
        if (discard != NULL) *discard = true;
        return first_length;
    }
    bool ideographic = unicode_line_break_ideograph(first);
    bool all_ascii = first >= 0x21u && first <= 0x7eu;
    size_t used = first_length;
    bool keep_next = ideographic && unicode_line_break_opening(first);
    while (used < available) {
        unsigned char byte = (unsigned char) text[used];
        if (byte >= 0x21u && byte <= 0x7eu
            && (!ideographic || keep_cjk_together)) {
            used++;
            continue;
        }
        unsigned next = 0;
        size_t next_length = font_utf8_next(
            text + used, available - used, &next);
        if (next_length == 0
            || (next < 0x80u && isspace((unsigned char) next))
            || next == 0x200bu
            || (next == 0x00adu && !hyphens_none)) break;
        if (unicode_line_break_extender(next)
            || (ideographic && unicode_line_break_closing(next))) {
            all_ascii = false;
            used += next_length;
            continue;
        }
        if (ideographic && !keep_cjk_together) {
            if (!keep_next) break;
            all_ascii = false;
            used += next_length;
            keep_next = unicode_line_break_opening(next);
            continue;
        }
        if (!keep_cjk_together
            && unicode_line_break_ideograph(next)) break;
        all_ascii = all_ascii && next >= 0x21u && next <= 0x7eu;
        used += next_length;
    }
    if (ascii != NULL) *ascii = all_ascii;
    return used;
}

/* Can start a line after a hyphen, dash, question mark or ellipsis. */
static bool line_break_follower(unsigned codepoint)
{
    if (codepoint < 0x80u)
        return isalnum((int) codepoint) || codepoint == '('
            || codepoint == '[' || codepoint == '@' || codepoint == '#';
    switch (codepoint) {
        case 0x00a0u: case 0x00bbu: case 0x2010u: case 0x2011u:
        case 0x2012u: case 0x2013u: case 0x2014u: case 0x2019u:
        case 0x201du: case 0x2026u: case 0x202fu: case 0x2060u:
            return false;
        default:
            return !unicode_line_break_extender(codepoint)
                && !unicode_line_break_closing(codepoint);
    }
}

/* The offset of the first opportunity at a mark inside an unspaced run, or
   zero (Unicode line breaking classes HY, BA, B2, EX and IN, as browsers
   apply them): after a hyphen, dash, question mark or ellipsis, and before
   an em dash. A hyphen that starts a number, or a word that is not ASCII,
   stays with it;
   `joined` says that other text ends right before the run. The scan ends
   where line_segment_length ends a segment for another reason, so repeated
   calls over ideographs stay linear. */
static size_t line_mark_break(const char *text, size_t length, bool joined)
{
    unsigned before = 0, previous = joined ? 'a' : 0;
    for (size_t at = 0; at < length;) {
        unsigned codepoint = (unsigned char) text[at];
        size_t used = 1;
        if (codepoint >= 0x80u) {
            used = font_utf8_next(text + at, length - at, &codepoint);
            if (used == 0 || codepoint == 0x200bu || codepoint == 0x00adu
                || unicode_line_break_ideograph(codepoint)) return 0;
        } else if (isspace((int) codepoint)) {
            return 0;
        }
        bool hyphen = previous == '-' || previous == 0x2010u;
        if (at != 0 && (hyphen || previous == '?' || previous == 0x2013u
                        || previous == 0x2014u || previous == 0x2026u)
            && line_break_follower(codepoint)
            && (!hyphen || before != 0
                || (previous == '-' && codepoint < 0x80u))
            && (previous != '-' || codepoint < '0' || codepoint > '9'
                || (before < 0x80u && isalnum((int) before)))) return at;
        if (codepoint == 0x2014u && at != 0
            && (previous < 0x80u ? isalnum((int) previous) != 0
                    || previous == ')' || previous == '.' || previous == ','
                                 : line_break_follower(previous)
                                       || previous == 0x201du)) return at;
        before = previous;
        previous = codepoint;
        at += used;
    }
    return 0;
}

size_t utf8_line_segment_length(const char *text, size_t available,
                               bool keep_cjk_together, bool hyphens_none,
                               bool *discard)
{
    size_t mark = text == NULL ? 0 : line_mark_break(text, available, false);
    return line_segment_length(text, mark != 0 ? mark : available,
                               keep_cjk_together, hyphens_none, discard, NULL);
}

/* Longer unspaced runs are divided before they are measured. */
#define FLOW_MARKED_WORD_MEASURE_LIMIT 256u

static bool text_span_has_strong_rtl(const char *text, size_t length)
{
    for (size_t at = 0; at < length;) {
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0) break;
        if ((codepoint >= 0x0590u && codepoint <= 0x08ffu)
            || (codepoint >= 0xfb1du && codepoint <= 0xfdffu)
            || (codepoint >= 0xfe70u && codepoint <= 0xfeffu)) return true;
        at += used;
    }
    return false;
}

static size_t text_spacing_units(const char *text, size_t length)
{
    size_t units = 0;
    for (size_t at = 0; at < length;) {
        unsigned codepoint = 0;
        size_t used = layout_text_cluster_length(text + at, length - at);
        if (used == 0) break;
        (void) font_utf8_next(text + at, used, &codepoint);
        if (!font_codepoint_default_ignorable(codepoint)) units++;
        at += used;
    }
    return units;
}

/* `exact`, when given, reports whether the face measured the run: false
   when it could not (a missing face, a refused size or variation change)
   and the advance is the 6px-per-character estimate. */
static int measured_text_width_fixed_checked(
    const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int scale, int letter_spacing,
    bool kerning, bool *exact)
{
    int width = font_text_width_for_family_at_size_fixed_mode(
        face, metric_family, text, length, font_size_fixed,
        synthetic_bold, metric_bold, kerning);
    if (exact != NULL) *exact = width >= 0;
    /* With valid nonnegative advances and no tracking, the character-based
       minimum cannot exceed width. No second grapheme walk is needed. */
    if (width >= 0 && letter_spacing == 0) return width;
    /* CSS letter-spacing is inserted between typographic character units,
       not around default-ignorable formatting controls such as bidi marks,
       joiners, or a zero-width break opportunity. The font path already
       gives these controls zero advance; keep spacing and fallback metrics
       on the same set of visible units. */
    size_t characters = text_spacing_units(text, length);
    if (width < 0) {
        int64_t fallback = (int64_t) characters * 6 * scale * 64;
        width = fallback > INT_MAX ? INT_MAX : (int) fallback;
    }
    int minimum = characters == 0 ? 0 : width / (int) characters;
    if (characters > 1) {
        int64_t spaced = (int64_t) width
            + (int64_t) (characters - 1) * letter_spacing;
        width = spaced > INT_MAX ? INT_MAX
                : (spaced < INT_MIN ? INT_MIN : (int) spaced);
    }
    if (width < minimum) width = minimum;
    return width;
}

int measured_text_width_fixed_mode(const FontFace *face,
                                     FontFamily metric_family,
                                     const char *text, size_t length,
                                     int font_size_fixed,
                                     bool synthetic_bold, bool metric_bold,
                                     int scale, int letter_spacing,
                                     bool kerning)
{
    return measured_text_width_fixed_checked(
        face, metric_family, text, length, font_size_fixed, synthetic_bold,
        metric_bold, scale, letter_spacing, kerning, NULL);
}

int measured_flow_text_width_fixed_checked(
    const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int scale, int letter_spacing,
    TextTransformMode transform, bool kerning, bool *exact)
{
    if (transform == TEXT_TRANSFORM_NONE || length > LAYOUT_TEXT_TRANSFORM_LIMIT) {
        return measured_text_width_fixed_checked(
            face, metric_family, text, length, font_size_fixed,
            synthetic_bold, metric_bold, scale, letter_spacing, kerning,
            exact);
    }
    char transformed[LAYOUT_TEXT_TRANSFORM_LIMIT + 1u];
    memcpy(transformed, text, length);
    layout_text_case_in_place(transformed, length, transform, true);
    return measured_text_width_fixed_checked(
        face, metric_family, transformed, length, font_size_fixed,
        synthetic_bold, metric_bold, scale, letter_spacing, kerning, exact);
}

int measured_flow_text_width_fixed(
    const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int scale, int letter_spacing,
    TextTransformMode transform, bool kerning)
{
    return measured_flow_text_width_fixed_checked(
        face, metric_family, text, length, font_size_fixed, synthetic_bold,
        metric_bold, scale, letter_spacing, transform, kerning, NULL);
}

int measured_flow_text_width(
    const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int scale, int letter_spacing,
    TextTransformMode transform, bool kerning)
{
    int fixed = measured_flow_text_width_fixed(
        face, metric_family, text, length, font_size_fixed, synthetic_bold,
        metric_bold, scale, letter_spacing, transform, kerning);
    return fixed > INT_MAX - 32 ? INT_MAX / 64 : (fixed + 32) / 64;
}

static size_t fitting_text_prefix(const LayoutTextRun *run,
                                  const char *text, size_t length,
                                  int available_fixed)
{
    size_t used = 0;
    int width = 0;
    /* The caller measures the accepted piece as one kerned run, so each
       step's advance includes the pair kerning with the previous grapheme:
       width(previous + this) - width(previous). */
    size_t previous_start = 0, previous_length = 0;
    int previous_width = 0;
    while (used < length) {
        size_t character = layout_text_cluster_length(
            text + used, length - used);
        if (character == 0) break;
        int alone_width = run_advance(run, text + used, character, 0,
            layout_piece_transform(run->transform, used != 0));
        int character_width = alone_width;
        if (run->kerning && previous_length != 0) {
            int pair_width = run_advance(run, text + previous_start,
                previous_length + character, 0,
                layout_piece_transform(run->transform, previous_start != 0));
            character_width = pair_width - previous_width;
        }
        previous_start = used;
        previous_length = character;
        previous_width = alone_width;
        if (used != 0) {
            int64_t spaced = (int64_t) character_width
                             + (int64_t) run->spacing;
            character_width = spaced > INT_MAX ? INT_MAX
                : (spaced < INT_MIN ? INT_MIN : (int) spaced);
        }
        if (used != 0
            && (int64_t) width + character_width > available_fixed) break;
        int64_t next_width = (int64_t) width + character_width;
        width = next_width > INT_MAX ? INT_MAX
                : (next_width < INT_MIN ? INT_MIN : (int) next_width);
        used += character;
        if (width > available_fixed) break;
    }
    return used == 0 ? 1 : used;
}

static int measured_line_text_width_fixed(
    LineState *line, LayoutReuseCache *reuse, const LayoutTextRun *run,
    const char *text, size_t length)
{
    int shaped = 0;
    if (layout_bidi_measure_shaped_text(
            line, run->face, run->family, text, length, run->size_fixed,
            run->synthetic_bold, run->metric_bold, run->spacing,
            run->transform, run->kerning, &shaped)) return shaped;
    return layout_run_width(reuse, run, text, length);
}

/* Keep the bounded balancing scratch off the ordinary text-flow stack. */
__attribute__((noinline))
static int measured_balanced_text_width_fixed(
    LineState *line, LayoutReuseCache *reuse, const LayoutTextRun *run,
    const char *text, size_t length, uint8_t white_space)
{
    char collapsed[512];
    if (length <= sizeof(collapsed)
        && (white_space == WHITE_SPACE_NORMAL
            || white_space == WHITE_SPACE_NOWRAP)) {
        /* A shrink-to-fit label fits at max-content width, but measuring
           source indentation would manufacture extra balanced lines. */
        size_t used = 0;
        bool pending_space = false;
        for (size_t i = 0; i < length; i++) {
            if (isspace((unsigned char) text[i])) {
                pending_space = used != 0;
                continue;
            }
            if (pending_space) collapsed[used++] = ' ';
            collapsed[used++] = text[i];
            pending_space = false;
        }
        text = collapsed;
        length = used;
    }
    return measured_line_text_width_fixed(line, reuse, run, text, length);
}

static unsigned balanced_word_lines(const int *words, size_t count,
                                    int separator, int width)
{
    int used = 0;
    unsigned lines = 1;
    for (size_t i = 0; i < count; i++) {
        int64_t next = (int64_t) used + separator + words[i];
        if (used != 0 && next > width) {
            if (++lines > 6u) return lines;
            used = words[i];
        } else {
            used = used == 0 ? words[i] : (int) next;
        }
    }
    return lines;
}

/* `text-wrap: pretty` acts only on a last line under a third of the width.
   Lines are rarely full, so only their words tell how long it gets. */
static bool balanced_last_line_short(const int *words, size_t count,
                                     int separator, int width)
{
    int used = 0;
    for (size_t i = 0; i < count; i++) {
        int64_t next = (int64_t) used + separator + words[i];
        used = used == 0 || next > width ? words[i] : (int) next;
    }
    return used < width / 3;
}

/* The even share of `total_fixed` text over the lines it needs, or 0 where
   `text-wrap` leaves the lines as they are. */
static int balanced_ideal_width(int total_fixed, int available_fixed,
                                int space_width_fixed, StyleTextWrap wrap)
{
    if (total_fixed <= available_fixed || available_fixed <= 0) return 0;
    int64_t lines64 = ((int64_t) total_fixed + available_fixed - 1)
        / available_fixed;
    /* Only `pretty` keeps lines near full: `balance` is as narrow as the
       line count allows. */
    bool balance = wrap == STYLE_TEXT_WRAP_BALANCE;
    if (lines64 <= 0 || lines64 > 6
        || (!balance && total_fixed % available_fixed >= available_fixed / 3))
        return 0;
    int lines = (int) lines64;
    /* Two collapsed spaces of slack keep the bounded target from adding a
       line merely because a word boundary lies just beyond the ideal
       mathematical division. */
    int target = layout_fixed_add(
        (total_fixed + lines - 1) / lines,
        layout_fixed_add(space_width_fixed, space_width_fixed));
    int minimum = balance ? target / 2 : available_fixed / 4 * 3;
    return balance || target < minimum ? minimum : target;
}

/* The narrowest width from `target_fixed` up that keeps the words on as many
   lines as `available_fixed` does. */
static int balanced_words_width(const int *words, size_t count,
                                int separator, int available_fixed,
                                int target_fixed)
{
    unsigned lines = balanced_word_lines(words, count, separator,
                                         available_fixed);
    int low = layout_fixed_ceil(target_fixed);
    int high = layout_fixed_ceil(available_fixed);
    if (lines > 6u) return high;
    /* At most 16 integer partitions; ordinary 480px headings need nine. */
    for (unsigned step = 0; low < high && step < 16u; step++) {
        int middle = low + (high - low) / 2;
        if (balanced_word_lines(words, count, separator,
                                layout_fixed_from_integer(middle)) <= lines)
            high = middle;
        else low = middle + 1;
    }
    return high;
}

/* The ideal width can fall inside a word and manufacture a third line in
   a two-line heading. Widen it only as far as the original line count needs.
   Short, collapsed text gets one metric pass, then integer-only partitions. */
__attribute__((noinline))
static int balanced_text_target_width(
    LineState *line, LayoutReuseCache *reuse, const LayoutTextRun *run,
    const char *text, size_t length, int space_width_fixed,
    int available_fixed, int target_fixed, StyleTextWrap wrap)
{
    int words[256];
    size_t count = 0;
    int separator = layout_fixed_add(space_width_fixed, run->spacing);
    size_t at = 0;
    while (at < length) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        size_t begin = at;
        while (at < length && !isspace((unsigned char) text[at])) at++;
        if (begin == at) break;
        int word = measured_line_text_width_fixed(
            line, reuse, run, text + begin, at - begin);
        if (word >= 0) word = layout_fixed_add(word, run->spacing);
        /* Emergency word splitting and invalid metrics keep normal flow. */
        if (word < 0 || word > available_fixed
            || count == sizeof(words) / sizeof(words[0]))
            return layout_fixed_ceil(available_fixed);
        words[count++] = word;
        if (word > target_fixed) target_fixed = word;
    }
    if (wrap == STYLE_TEXT_WRAP_PRETTY
        && !balanced_last_line_short(words, count, separator,
                                     available_fixed))
        return layout_fixed_ceil(available_fixed);
    return balanced_words_width(words, count, separator, available_fixed,
                                target_fixed);
}

static size_t fit_line_piece(LineState *line, LayoutReuseCache *reuse,
                             const LayoutTextRun *run, const char *text,
                             size_t length, int available_fixed, int *width)
{
    size_t prefix = 0;
    if (!layout_bidi_fitting_shaped_prefix(
            line, run->face, run->family, text, length, run->size_fixed,
            run->synthetic_bold, run->metric_bold, run->spacing,
            run->transform, run->kerning, available_fixed, &prefix))
        prefix = fitting_text_prefix(run, text, length, available_fixed);
    if (prefix > length) prefix = length;
    *width = measured_line_text_width_fixed(line, reuse, run, text, prefix);
    return prefix;
}

bool layout_ratio_image_matches(const Stylesheet *sheet,
                                lxb_dom_node_t *node,
                                const ImageResource *image)
{
    if (node != NULL) node = image_dimension_element(sheet, node);
    return node != NULL && image_resource_available(image)
        && image->width > 0 && image->height > 0
        && image_resource_intrinsic_width(image)
               == html_dimension_attribute(node, "width")
        && image_resource_intrinsic_height(image)
               == html_dimension_attribute(node, "height");
}

bool layout_unloaded_image_ratio(const Stylesheet *sheet,
                                 lxb_dom_node_t *node,
                                 const ComputedStyle *style,
                                 int *ratio_width, int *ratio_height)
{
    *ratio_width = 0;
    *ratio_height = 0;
    if (node == NULL || style == NULL || !document_node_is_tag(node, LXB_TAG_IMG)
        || (!style->has_width && !style->has_height)) return false;
    int width = style->aspect_width, height = style->aspect_height;
    if (width <= 0 || height <= 0) {
        node = image_dimension_element(sheet, node);
        width = html_dimension_attribute(node, "width");
        height = html_dimension_attribute(node, "height");
    }
    if (width <= 0 || height <= 0) return false;
    *ratio_width = width;
    *ratio_height = height;
    return true;
}

ComputedStyle layout_alt_text_flow_style(const ComputedStyle *style)
{
    ComputedStyle flow = *style;
    /* Match boxed alt text: keep fallback words free of inherited shadow/stroke
       underlays so wrapped runs stay contiguous and retire completely when an
       overlay label collides. */
    computed_style_set_paint_stack_id(&flow, 0);
    if (flow.line_height == STYLE_LINE_HEIGHT_ZERO
        || (flow.line_height < 0 && flow.line_height > -1000)
        || (flow.line_height > 0
            && flow.line_height < style->font_size)) {
        flow.line_height = 0;
    }
    return flow;
}

/* Give wrapped fallback words the same owner as boxed alt lines. */
void layout_mark_flowed_alt(LayoutDocument *layout, size_t start,
                            lxb_dom_node_t *node)
{
    for (size_t i = start; i < layout->count; i++) {
        DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT || command->image != NULL
            || draw_command_is_text_shadow(command)) continue;
        command->image = (const ImageResource *) node;
        command->radius |= LAYOUT_TEXT_IMAGE_ALT;
    }
}

bool layout_add_replaced_alt_text(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int x, int y, int width, int height)
{
    if (context == NULL || node == NULL || style == NULL
        || !document_node_is_tag(node, LXB_TAG_IMG) || width < 3 || height < 3) {
        return true;
    }
    size_t length = 0;
    const char *alt = document_attribute(node, "alt", &length);
    if (alt == NULL || length == 0) return true;
    int inset = width >= 8 ? 2 : 1;
    int available = width - inset * 2;
    LayoutTextRun run;
    layout_resolve_text_run(&run, context, style);
    run.transform = TEXT_TRANSFORM_NONE;
    int font_size_fixed = run.size_fixed;
    if (font_size_fixed == 0) return true;
    int line_height = style->line_height > 0 ? style->line_height
        : font_line_height_at_size(run.face, font_size_fixed);
    if (line_height < 1) line_height = 7 * style->font_scale;
    if (line_height > height) line_height = height;
    /* The text fills the box's lines, broken at spaces where it has them. */
    size_t starts[LAYOUT_ALT_LINE_LIMIT], lengths[LAYOUT_ALT_LINE_LIMIT];
    int widths[LAYOUT_ALT_LINE_LIMIT];
    unsigned lines = 0, line_limit = (unsigned) (height / line_height);
    if (line_limit > LAYOUT_ALT_LINE_LIMIT) line_limit = LAYOUT_ALT_LINE_LIMIT;
    for (size_t at = 0; lines < line_limit; lines++) {
        while (at < length && isspace((unsigned char) alt[at])) at++;
        if (at == length) break;
        /* Whole words, measured once through the retained cache; only a word
           too wide for a line of its own is cut. */
        size_t prefix = 0;
        int line_width = 0;
        while (at + prefix < length) {
            size_t end = at + prefix;
            while (end < length && isspace((unsigned char) alt[end])) end++;
            size_t word = end;
            while (end < length && end - word <= LAYOUT_ALT_WORD_LIMIT
                   && !isspace((unsigned char) alt[end])) end++;
            if (end == word || end - word > LAYOUT_ALT_WORD_LIMIT) break;
            int added = layout_run_width(context->reuse, &run,
                alt + at + prefix, end - at - prefix);
            if (added < 0 || added > layout_fixed_from_integer(available)
                                     - line_width) break;
            line_width += added;
            prefix = end - at;
        }
        if (prefix == 0) prefix = fitting_text_prefix(
            &run, alt + at, length - at, layout_fixed_from_integer(available));
        if (prefix > length - at) prefix = length - at;
        if (prefix == 0) break;
        starts[lines] = at;
        /* A cut word fills its line. */
        widths[lines] = line_width > 0 ? layout_fixed_ceil(line_width)
                                       : available;
        lengths[lines] = prefix > UINT32_MAX ? UINT32_MAX : prefix;
        at += prefix;
    }
    DrawCommand fallback = {
        .type = DRAW_TEXT,
        .x = x + inset,
        /* From the top of the box, as any text in it. */
        .y = y + (height - (int) lines * line_height >= inset * 2 ? inset : 0),
        .width = available,
        .height = line_height,
        .color = style->color,
        .image = (const ImageResource *) node,
        .scale = style->font_scale,
        .font_size = style->font_size,
        .font_weight = draw_font_weight_code_for_style(style),
        .font_italic = style->font_italic,
        .radius = LAYOUT_TEXT_IMAGE_ALT | (int) style->font_size_fraction
                  << LAYOUT_TEXT_FONT_SIZE_FRACTION_SHIFT
                  | (computed_style_kerning_none(style)
                     ? LAYOUT_TEXT_KERNING_NONE : 0),
        .opacity_scale = alpha_opacity_scale(style->color_alpha)
    };
    draw_command_set_text_font_family(&fallback, style->font_family);
    if (style->word_break_mode & STYLE_TABULAR_NUMS) fallback.scale |= LAYOUT_TEXT_TABULAR;
    draw_command_set_text_letter_spacing_fixed(&fallback, style->letter_spacing_fixed);
    const TextAlign align = computed_style_used_text_align(style);
    for (unsigned i = 0; i < lines; i++, fallback.y += line_height) {
        fallback.text = alt + starts[i];
        fallback.text_length = (uint32_t) lengths[i];
        int slack = widths[i] < available ? available - widths[i] : 0;
        if (align == TEXT_ALIGN_CENTER) slack /= 2;
        else if (align != TEXT_ALIGN_RIGHT) slack = 0;
        fallback.x = x + inset + slack;
        fallback.width = available - slack;
        if (layout_add_command(context->layout, fallback) == NULL) return false;
    }
    return true;
}

/* A DOM-node quota does not bound work inside a single long text run.
   Count loop progress, not byte offsets (break-spaces can rewind), and keep
   clock/syscall work off the ordinary short-word path. Cancellation discards
   the private layout through the same owner as every other layout poll. */
static bool layout_text_work(LayoutContext *context, unsigned *work)
{
    *work += 1;
    return (*work & 255u) != 0 || layout_text_cooperate(context, 256);
}

/* The text joined to the end of a word by markup: the comma in
   `<a>word</a>, next`. It starts no line of its own, so the word goes to the
   next line with it. `text` holds the word's own end first. */
typedef struct {
    LayoutContext *context;
    char text[80];
    size_t tail, used;
    int width_fixed;
    /* What percentage margins and padding refer to. */
    int reference;
    unsigned nodes;
    bool keep_cjk, hyphens_none, joined;
    /* Generated content, or text after a space, may join the word: only
       styles can tell. */
    bool generated;
    /* Text that does not wrap joined it whole. */
    bool unwrapped;
} JoinedText;

/* The first place after the word's end where the line may break. */
static size_t joined_text_end(const JoinedText *joined)
{
    size_t at = 0;
    while (at < joined->used) {
        bool discard = false;
        size_t part = line_segment_length(
            joined->text + at, joined->used - at, joined->keep_cjk,
            joined->hyphens_none, &discard, NULL);
        if (part == 0) return joined->used;
        size_t mark = line_mark_break(joined->text + at, part,
                                      at != 0 || joined->joined);
        at += mark != 0 ? mark : part;
        if (at >= joined->tail) return at;
    }
    return at;
}

/* Adds text that does not wrap, as wide as it is drawn. False when a line or
   a word may end after it. */
static bool joined_text_add_unwrapped(JoinedText *joined, const char *text,
                                      size_t length,
                                      const ComputedStyle *style)
{
    size_t end = 0;
    int width = style->letter_spacing_fixed;
    if (style->white_space_mode == WHITE_SPACE_PRE) {
        while (end < length && text[end] != '\n' && text[end] != '\r') end++;
        if (end != 0)
            width = layout_fixed_add(width, layout_style_text_width_fixed(
                joined->context, style, text, end));
    } else {
        for (end = length; end != 0
             && isspace((unsigned char) text[end - 1u]);) end--;
        for (size_t at = 0; at < end;) {
            size_t start = at;
            while (isspace((unsigned char) text[at])) at++;
            if (at != start)
                width = layout_fixed_add(width, layout_style_text_width_fixed(
                    joined->context, style, " ", 1));
            /* Single spaces are measured with the words they part. */
            start = at;
            while (at < end && (!isspace((unsigned char) text[at])
                                || (text[at] == ' '
                                    && !isspace((unsigned char) text[at + 1u]))))
                at++;
            width = layout_fixed_add(width, layout_style_text_width_fixed(
                joined->context, style, text + start, at - start));
        }
    }
    if (end == 0) return false;
    joined->width_fixed = layout_fixed_add(joined->width_fixed, width);
    joined->joined = joined->unwrapped = true;
    joined->tail = joined->used = 0;
    if (end != length) return false;
    /* Its last word is what goes on. */
    size_t from = length > 16u ? length - 16u : 0;
    for (size_t i = from; i < length; i++)
        if (isspace((unsigned char) text[i])) from = i + 1u;
    while (from != 0 && from < length
           && ((unsigned char) text[from] & 0xc0u) == 0x80u) from++;
    joined->tail = joined->used = length - from;
    memcpy(joined->text, text + from, joined->used);
    return joined->used != 0;
}

/* Adds the start of `text` up to the first place to break in it. False when
   there is one. */
static bool joined_text_add(JoinedText *joined, const char *text,
                            size_t length, const ComputedStyle *style)
{
    size_t start = joined->used, taken = 0;
    if (style != NULL && length != 0
        && (style->white_space_mode == WHITE_SPACE_NOWRAP
            || style->white_space_mode == WHITE_SPACE_PRE))
        return joined_text_add_unwrapped(joined, text, length, style);
    while (taken < length && !isspace((unsigned char) text[taken])
           && joined->used < sizeof(joined->text))
        joined->text[joined->used++] = text[taken++];
    size_t end = joined_text_end(joined);
    bool ended = end < joined->used || taken < length;
    if (end < start) end = start;
    joined->used = end;
    if (style != NULL)
        joined->width_fixed = layout_fixed_add(
            layout_fixed_add(joined->width_fixed,
                             style->letter_spacing_fixed),
            layout_style_text_width_fixed(
                joined->context, style, joined->text + start, end - start));
    return !ended;
}

static void joined_text_edge(JoinedText *joined, int edge)
{
    joined->width_fixed = layout_fixed_add(
        joined->width_fixed, layout_fixed_from_integer(edge));
}

/* The same for the ::before or ::after of `node`, whose style is `parent`. */
static bool joined_text_generated(JoinedText *joined, lxb_dom_node_t *node,
                                  const ComputedStyle *parent,
                                  PseudoElement pseudo)
{
    LayoutContext *context = joined->context;
    if (parent == NULL) {
        joined->generated = style_pseudo_may_generate(context->sheet, pseudo)
            || style_pseudo_quotes(node, pseudo);
        return !joined->generated;
    }
    ComputedStyle own = layout_style_for_pseudo(context, node, pseudo, parent);
    if (!own.generated_content || own.display == DISPLAY_NONE || own.hidden
        || own.out_of_flow || own.fixed_position) return true;
    if (own.display != DISPLAY_INLINE || own.float_mode != FLOAT_NONE
        || own.generated_image
        || (own.mask_image != NULL && own.mask_image[0] != '\0')) return false;
    layout_resolve_generated_text(context, node, pseudo, &own);
    bool inked = generated_pseudo_is_inline_box(&own);
    if (own.generated_text_length == 0 && !inked) return true;
    resolve_padding(context->sheet, &own, joined->reference);
    resolve_margin(context->sheet, &own, joined->reference);
    joined_text_edge(joined,
                     own.margin.left + own.border.left + own.padding.left);
    if (own.generated_text_length != 0
        && !joined_text_add(joined, own.generated_text,
                            own.generated_text_length, &own)) return false;
    joined_text_edge(joined,
                     own.margin.right + own.border.right + own.padding.right);
    return true;
}

/* Adds what `node` puts after the word, measured when its style is given.
   False once the joined text has ended. */
__attribute__((noinline))
static bool joined_text_visit(JoinedText *joined, lxb_dom_node_t *node,
                              const ComputedStyle *style, unsigned depth)
{
    if (++joined->nodes > 16u || depth > 3u) return false;
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        /* The space that starts an element's text ends the word unless the
           element does not wrap. */
        if (style == NULL && depth != 0 && text != NULL && length != 0
            && isspace((unsigned char) text[0])) joined->generated = true;
        return text == NULL || joined_text_add(joined, text, length, style);
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || layout_node_is_ruby_text(node)) return true;
    if (document_node_is_tag(node, LXB_TAG_BR)
        || document_node_is_tag(node, LXB_TAG_WBR)
        || layout_replaced_element_tag(node)
        || document_node_is_tag(node, LXB_TAG_INPUT)
        || document_node_is_tag(node, LXB_TAG_BUTTON)
        || document_node_is_tag(node, LXB_TAG_SELECT)
        || document_node_is_tag(node, LXB_TAG_TEXTAREA)) return false;
    ComputedStyle own;
    if (style != NULL) {
        own = layout_style_for_node(joined->context, node, style);
        if (own.display == DISPLAY_NONE || own.hidden || own.out_of_flow
            || own.fixed_position) return true;
        if (own.display != DISPLAY_INLINE || own.float_mode != FLOAT_NONE)
            return false;
        resolve_padding(joined->context->sheet, &own, joined->reference);
        resolve_margin(joined->context->sheet, &own, joined->reference);
        joined_text_edge(joined, own.margin.left + own.border.left
                                 + own.padding.left);
        style = &own;
    }
    if (!joined_text_generated(joined, node, style, PSEUDO_BEFORE))
        return false;
    for (lxb_dom_node_t *child = document_flat_first_child(node);
         child != NULL; child = document_flat_next_sibling(child))
        if (!joined_text_visit(joined, child, style, depth + 1u)) return false;
    if (!joined_text_generated(joined, node, style, PSEUDO_AFTER))
        return false;
    if (style != NULL)
        joined_text_edge(joined, own.margin.right + own.border.right
                                 + own.padding.right);
    return true;
}

/* Whether the open line's end and the text to come meet in a box that does
   not wrap, whatever the inline boxes that start here do. */
static bool line_meets_unwrapped(const LineState *line)
{
    const ComputedStyle *outer = NULL;
    for (const InlineCssomOpenBox *open = line->cssom_open;
         open != NULL && open->text_generation == line->text_generation;
         open = open->parent)
        outer = open->outer_style;
    return outer != NULL && (outer->white_space_mode == WHITE_SPACE_NOWRAP
        || outer->white_space_mode == WHITE_SPACE_PRE);
}

/* Whether `text` goes on with the word that ends the open line: an element
   edge between two letters is no place to break. */
__attribute__((noinline))
static bool line_word_goes_on(const LineState *line,
                              const ComputedStyle *style,
                              const char *text, size_t length)
{
    if (line_meets_unwrapped(line)) return true;
    if (line->pending_space || line->previous_atomic || line->preserved_space
        || !line->has_text_character
        || line->break_generation == line->text_generation
        || computed_style_overflow_wrap(style) != OVERFLOW_WRAP_NORMAL)
        return false;
    for (size_t i = line->layout->count; i-- > line->command_start;) {
        const DrawCommand *last = &line->layout->commands[i];
        if (last->type != DRAW_TEXT || last->text == NULL
            || last->text_length == 0
            || draw_command_text_out_of_flow(last)) continue;
        size_t from = last->text_length - 1u, next = 1;
        while (from != 0 && last->text_length - from < 4u
               && ((unsigned char) last->text[from] & 0xc0u) == 0x80u) from--;
        /* A hyphen that starts the line is kept with its word. */
        bool after_text = from != 0;
        while (!after_text && i-- > line->command_start) {
            const DrawCommand *earlier = &line->layout->commands[i];
            after_text = earlier->type == DRAW_TEXT
                && earlier->text_length != 0
                && !draw_command_text_out_of_flow(earlier);
        }
        JoinedText joined = {
            .joined = after_text,
            .keep_cjk = computed_style_word_break(style)
                == WORD_BREAK_KEEP_ALL,
            .hyphens_none = computed_style_hyphens_none(style)
        };
        while (next < length && next < 4u
               && ((unsigned char) text[next] & 0xc0u) == 0x80u) next++;
        joined.tail = last->text_length - from;
        joined.used = joined.tail + next;
        memcpy(joined.text, last->text + from, joined.tail);
        memcpy(joined.text + joined.tail, text, next);
        return joined_text_end(&joined) > joined.tail;
    }
    return false;
}

/* The width of the text joined to `word`, the last one of the text `node`,
   or of the `pseudo` of the element `node` whose own edges follow it; with
   no word, that of the pseudo's box and all that joins it. Few words have
   any, which is mostly known before a style is resolved. */
__attribute__((noinline))
static int joined_text_width_fixed(LayoutContext *context,
                                   const LineState *line,
                                   lxb_dom_node_t *node, PseudoElement pseudo,
                                   int edges, const ComputedStyle *style,
                                   const char *word, size_t length)
{
    JoinedText joined = {
        .context = context,
        .reference = line->base_right - line->base_left,
        .keep_cjk = computed_style_word_break(style) == WORD_BREAK_KEEP_ALL,
        .hyphens_none = computed_style_hyphens_none(style)
    };
    size_t from = length > 16u ? length - 16u : 0;
    while (from != 0 && from < length
           && ((unsigned char) word[from] & 0xc0u) == 0x80u) from++;
    joined.joined = from != 0;
    joined.tail = joined.used = length - from;
    if (length != 0) memcpy(joined.text, word + from, joined.used);
    for (int measured = length == 0; measured < 2; measured++) {
        joined.used = joined.tail;
        joined.nodes = 0;
        joined.width_fixed = layout_fixed_from_integer(edges);
        const ComputedStyle *current = measured != 0 ? style : NULL;
        const InlineCssomOpenBox *open = line->cssom_open;
        lxb_dom_node_t *at = pseudo == PSEUDO_NONE ? node : NULL;
        bool open_end = length != 0
            || joined_text_generated(&joined, node, current, pseudo);
        while (open_end) {
            lxb_dom_node_t *next = at != NULL ? document_flat_next_sibling(at)
                : pseudo == PSEUDO_BEFORE ? document_flat_first_child(node)
                : NULL;
            if (next != NULL) {
                if (!joined_text_visit(&joined, next, current, 0)) break;
                at = next;
                continue;
            }
            /* Out of an inline element: its parent's text goes on. */
            bool ended = at == NULL && pseudo == PSEUDO_AFTER;
            at = at == NULL ? node : document_flat_parent(at);
            if (at == NULL
                || (!ended && !joined_text_generated(&joined, at, current,
                                                     PSEUDO_AFTER))
                || open == NULL || open->node != at) break;
            if (current != NULL)
                joined_text_edge(&joined,
                                 open->right_margin + open->right_edge);
            if (current != NULL && open->outer_style != NULL)
                current = open->outer_style;
            open = open->parent;
        }
        if (joined.used == joined.tail && !joined.unwrapped && length != 0
            && (measured != 0 || !joined.generated)) return 0;
    }
    return joined.width_fixed;
}

/* The width of what is joined to the end of the inline element `node`, whose
   own text does not wrap, in whole pixels. */
__attribute__((noinline))
static int unwrapped_joined_width(LayoutContext *context,
                                  const LineState *line, lxb_dom_node_t *node,
                                  const ComputedStyle *parent)
{
    lxb_dom_node_t *last = node;
    while (last != NULL && last->type != LXB_DOM_NODE_TYPE_TEXT) {
        lxb_dom_node_t *next = document_flat_first_child(last);
        for (last = next; next != NULL; next = document_flat_next_sibling(next))
            last = next;
    }
    size_t length = 0;
    const char *text = last == NULL ? NULL : layout_text_data(last, &length);
    size_t from = length;
    while (text != NULL && from != 0 && length - from < 16u
           && !isspace((unsigned char) text[from - 1u])) from--;
    /* What follows may break after any letter. */
    if (from == length || computed_style_word_break(parent) == WORD_BREAK_ALL)
        return 0;
    int width = layout_fixed_ceil(joined_text_width_fixed(
        context, line, node, PSEUDO_NONE, 0, parent, text + from,
        length - from));
    if (width <= 0) return 0;
    /* A line may break after an atomic inline that holds the last word. */
    lxb_dom_node_t *path[8];
    size_t depth = 0;
    for (lxb_dom_node_t *at = document_flat_parent(last);
         at != NULL && at != node && depth < sizeof(path) / sizeof(path[0]);
         at = document_flat_parent(at)) path[depth++] = at;
    if (depth == 0 || document_flat_parent(path[depth - 1u]) != node)
        return width;
    ComputedStyle own = layout_style_for_node(context, node, parent);
    while (depth-- != 0) {
        own = layout_style_for_node(context, path[depth], &own);
        if (is_atomic_inline(own.display)) return 0;
    }
    return width;
}

/* Whether the inline box of generated content, which a break may precede,
   goes to the next line with the text joined to it. */
__attribute__((noinline))
static bool generated_box_wraps(LayoutContext *context, LineState *line,
                                lxb_dom_node_t *node,
                                const ComputedStyle *parent,
                                PseudoElement pseudo)
{
    int cursor = line_cursor_fixed(line);
    if (parent->white_space_mode == WHITE_SPACE_NOWRAP
        || parent->white_space_mode == WHITE_SPACE_PRE
        || cursor == layout_fixed_from_integer(line->start_x)) return false;
    int space = atomic_inline_spacing_fixed(context, parent, line);
    int width = joined_text_width_fixed(context, line, node, pseudo, 0,
                                        parent, "", 0);
    return (int64_t) cursor + space + width
           > layout_fixed_from_integer(line->right);
}

/* The words of a paragraph whose text is split over inline elements. */
typedef struct {
    LayoutContext *context;
    /* What percentage margins and padding refer to. */
    int reference;
    int edge_fixed;    /* inline edges before the next word */
    size_t count, bytes;
    unsigned nodes, texts;
    bool open;         /* the last word goes on in the next text */
    int words[256];
} BalancedParagraph;

/* Adds the words of `node`; false where they cannot be balanced. */
__attribute__((noinline))
static bool balanced_paragraph_visit(BalancedParagraph *paragraph,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *style,
                                     unsigned depth)
{
    enum { WORDS = sizeof(paragraph->words) / sizeof(paragraph->words[0]) };
    if (++paragraph->nodes > 64u || depth > 3u) return false;
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        if (text == NULL) return true;
        paragraph->bytes += length;
        if (paragraph->bytes > 2048u
            || style->white_space_mode != WHITE_SPACE_NORMAL
            || computed_style_word_break(style) == WORD_BREAK_ALL)
            return false;
        paragraph->texts++;
        for (size_t at = 0; at < length;) {
            if (isspace((unsigned char) text[at])) {
                paragraph->open = false;
                at++;
                continue;
            }
            size_t start = at;
            while (at < length && !isspace((unsigned char) text[at])) at++;
            int width = layout_fixed_add(
                layout_fixed_add(paragraph->edge_fixed,
                                 style->letter_spacing_fixed),
                layout_style_text_width_fixed(
                    paragraph->context, style, text + start, at - start));
            paragraph->edge_fixed = 0;
            if (!paragraph->open) {
                if (paragraph->count == WORDS) return false;
                paragraph->words[paragraph->count++] = 0;
            }
            int *word = &paragraph->words[paragraph->count - 1u];
            *word = layout_fixed_add(*word, width);
            paragraph->open = true;
        }
        return true;
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return true;
    if (document_node_is_tag(node, LXB_TAG_BR)
        || layout_replaced_element_tag(node)
        || layout_block_draws_itself(node)) return false;
    ComputedStyle own = layout_style_for_node(paragraph->context, node, style);
    if (own.display == DISPLAY_NONE || own.hidden || own.out_of_flow
        || own.fixed_position) return true;
    if (own.display != DISPLAY_INLINE || own.float_mode != FLOAT_NONE
        || layout_style_for_pseudo(paragraph->context, node, PSEUDO_BEFORE,
                                   &own).generated_content
        || layout_style_for_pseudo(paragraph->context, node, PSEUDO_AFTER,
                                   &own).generated_content) return false;
    resolve_padding(paragraph->context->sheet, &own, paragraph->reference);
    resolve_margin(paragraph->context->sheet, &own, paragraph->reference);
    paragraph->edge_fixed = layout_fixed_add(
        paragraph->edge_fixed, layout_fixed_from_integer(
            own.margin.left + own.border.left + own.padding.left));
    for (lxb_dom_node_t *child = document_flat_first_child(node);
         child != NULL; child = document_flat_next_sibling(child))
        if (!balanced_paragraph_visit(paragraph, child, &own, depth + 1u))
            return false;
    if (paragraph->count != 0) {
        int *word = &paragraph->words[paragraph->count - 1u];
        *word = layout_fixed_add(*word, layout_fixed_from_integer(
            own.margin.right + own.border.right + own.padding.right));
    }
    return true;
}

/* LineState.balance_width for the block whose first text is `text`: links and
   emphasis do not split a paragraph, so all its words share one width. */
__attribute__((noinline))
static int balanced_paragraph_width(LayoutContext *context,
                                    const LineState *line,
                                    lxb_dom_node_t *text,
                                    const ComputedStyle *style,
                                    int space_width_fixed)
{
    lxb_dom_node_t *top = text;
    for (const InlineCssomOpenBox *open = line->cssom_open; open != NULL;
         open = open->parent) {
        top = open->node;
        style = open->outer_style;
        if (style == NULL) return -1;
    }
    lxb_dom_node_t *block = document_flat_parent(top);
    if (block == NULL || line->float_count != 0 || line->first_line_indent != 0
        || (style->display != DISPLAY_BLOCK
            && style->display != DISPLAY_INLINE_BLOCK
            && style->display != DISPLAY_FLOW_ROOT
            && style->display != DISPLAY_TABLE_CELL)) return -1;
    space_width_fixed = layout_fixed_add(space_width_fixed,
                                         style->letter_spacing_fixed);
    BalancedParagraph *paragraph = budget_calloc(
        context->layout->budget, 1, sizeof(*paragraph));
    if (paragraph == NULL) return -1;
    paragraph->context = context;
    paragraph->reference = line->base_right - line->base_left;
    bool whole = true;
    for (lxb_dom_node_t *child = document_flat_first_child(block);
         child != NULL && whole; child = document_flat_next_sibling(child))
        whole = balanced_paragraph_visit(paragraph, child, style, 0);
    int available = line->right - line->start_x, width = -1;
    if (whole && paragraph->texts > 1u && paragraph->count != 0) {
        int available_fixed = layout_fixed_from_integer(available);
        int total = 0, widest = 0;
        for (size_t i = 0; i < paragraph->count; i++) {
            total = layout_fixed_add(total, layout_fixed_add(
                paragraph->words[i], i == 0 ? 0 : space_width_fixed));
            if (paragraph->words[i] > widest) widest = paragraph->words[i];
        }
        width = available;
        int target = balanced_ideal_width(total, available_fixed,
                                          space_width_fixed,
                                          computed_style_text_wrap(style));
        if (target > 0 && widest <= available_fixed
            && (computed_style_text_wrap(style) != STYLE_TEXT_WRAP_PRETTY
                || balanced_last_line_short(
                    paragraph->words, paragraph->count, space_width_fixed,
                    available_fixed)))
            width = balanced_words_width(
                paragraph->words, paragraph->count, space_width_fixed,
                available_fixed, target > widest ? target : widest);
    }
    budget_free(context->layout->budget, paragraph);
    return width;
}

static bool text_soft_hyphen_at(const char *text, size_t length, size_t at)
{
    return length > at + 1u && (unsigned char) text[at] == 0xc2u
        && (unsigned char) text[at + 1u] == 0xadu;
}

/* The hyphen shown where a line ends at a soft hyphen. It stays on the line
   even when the part before it has filled the line. */
static TILEFINCH_OUT_OF_LINE bool flow_soft_hyphen(
    LayoutContext *context, LineState *line, const ComputedStyle *style,
    const char *link_url, size_t link_url_length, lxb_dom_node_t *link_node)
{
    if (line->pending_space || !line->has_text_character) return true;
    size_t first = context->layout->count;
    int right = line->right, balance = line->balance_width;
    line->right = layout_add_coordinate(
        right > line->x ? right : line->x, style->font_size * 2);
    line->balance_width = 0;
    bool placed = flow_text(context, line, "-", 1, style, link_url,
                            link_url_length, link_node);
    line->right = right;
    line->balance_width = balance;
    if (!placed) return false;
    for (; first < context->layout->count; first++)
        if (context->layout->commands[first].type == DRAW_TEXT)
            context->layout->commands[first].radius |=
                LAYOUT_TEXT_FIND_EXCLUDED;
    return true;
}

int layout_tab_advance(const ComputedStyle *style, int space, int position)
{
    bool length = false;
    int size = (int) computed_style_tab_size(style, &length);
    int64_t stop64 = 0;
    if (length) {
        stop64 = (int64_t) size * 64;
    } else {
        int64_t cell = (int64_t) space + (int64_t) style->letter_spacing_fixed;
        if (cell > 0 && size > 0) stop64 = (int64_t) size * cell;
    }
    if (stop64 > INT_MAX / 2) stop64 = INT_MAX / 2;
    if (stop64 <= 0) return 0;
    int64_t advance = stop64 - (position > 0 ? (int64_t) position % stop64 : 0);
    /* A tab always shows. */
    if (advance * 2 < (int64_t) space) advance += stop64;
    return advance > INT_MAX ? INT_MAX : (int) advance;
}

/* Puts a run of preserved spaces and tabs on the line. Where every space may
   end a line (break-spaces), one that starts past the edge starts the next
   line, and before a kept line break the first one does too. */
static TILEFINCH_OUT_OF_LINE bool flow_preserved_spaces(
    LayoutContext *context, unsigned *work, LineState *line,
    const ComputedStyle *style, const char *text, size_t length,
    int space_fixed, int line_height_fixed, int wrap_right, bool before_break)
{
    bool wraps = style->white_space_mode == WHITE_SPACE_BREAK_SPACES;
    int right = layout_fixed_from_integer(wrap_right);
    /* A collapsed space of the text before stands in front of them. */
    if (length != 0 && line->pending_space && line->has_text_character)
        line_cursor_set_fixed(line, layout_fixed_add(
            line_cursor_fixed(line), layout_fixed_add(
                line->pending_space_fixed,
                line->pending_space_letter_spacing)));
    if (length != 0) line->pending_space = false;
    for (size_t i = 0; i < length; i++) {
        if (!layout_text_work(context, work)) return false;
        int cursor = line_cursor_fixed(line);
        int start = layout_fixed_from_integer(line->start_x);
        if (wraps && cursor != start
            && (cursor > right
                || (cursor == right && (before_break || i != 0)))) {
            layout_flush_line(line);
            if (line_clamp_pending(line)) return true;
            cursor = line_cursor_fixed(line);
            start = layout_fixed_from_integer(line->start_x);
        }
        line_cursor_set_fixed(line, layout_fixed_add(
            cursor, text[i] != '\t'
                ? layout_fixed_add(space_fixed, style->letter_spacing_fixed)
                : layout_tab_advance(style, space_fixed,
                      layout_fixed_subtract(cursor, start))));
        line->has_text_character = line->preserved_space = true;
        line->previous_atomic = false;
        line->text_generation++;
        line_height_include_fixed(line, line_height_fixed);
    }
    return true;
}

bool flow_text(LayoutContext *context, LineState *line,
                      const char *text, size_t length,
                      const ComputedStyle *style,
                      const char *link_url, size_t link_url_length,
                      lxb_dom_node_t *link_node)
{
    LAYOUT_FLOW_SCOPE(context, LAYOUT_FLOW_INLINE);
    lxb_dom_node_t *text_node = line->text_node;
    PseudoElement text_pseudo = line->text_pseudo;
    int text_edges = line->text_host_edges;
    const ComputedStyle *joined_style = text_pseudo == PSEUDO_NONE ? style
        : line->text_host_style;
    line->text_node = NULL;
    line->text_pseudo = PSEUDO_NONE;
    line->text_host_edges = 0;
    if (line_clamp_ended(line)) return true;
    if (line_clamp_pending(line)) {
        bool visible = false;
        for (size_t i = 0; i < length; i++) {
            if (!isspace((unsigned char) text[i])) {
                visible = true;
                break;
            }
        }
        if (visible) return layout_line_clamp_overflow(line);
    }
    if (style->color_alpha < 255 && LAYOUT_TRACE(context->layout, PAINT)
        && context->trace_paint_lines++ < 64) {
        fprintf(stderr, "layout-text-alpha value=%u text=%.*s\n",
                style->color_alpha, (int) (length < 48 ? length : 48), text);
    }
    size_t at = 0;
    unsigned text_work = 0;
    size_t previous_decorated_command = SIZE_MAX;
    /* The end of a word being placed part by part. */
    size_t marked_word_end = 0;
    LayoutTextRun run;
    layout_resolve_text_run(&run, context, style);
    int scale = run.scale;
    int font_size_fixed = run.size_fixed;
    const FontFace *face = run.face;
    int space_width_fixed = layout_run_space(context->reuse, &run, style->word_spacing);
    int line_height_fixed = style->line_height > 0
        ? layout_fixed_from_integer(style->line_height)
        : font_normal_line_height_fixed(face, style->font_family,
                                        font_size_fixed);
    if (line_height_fixed < 0) {
        line_height_fixed = layout_fixed_from_integer(7 * scale);
    }
    /* Keep a positive ink box for rasterization; CSS zero affects only the
       line box and its leading, not the visibility of the glyphs. */
    int ink_height_fixed = line_height_fixed;
    bool zero_line_height = style->line_height == STYLE_LINE_HEIGHT_ZERO;
    if (zero_line_height) line_height_fixed = 0;
    if (font_size_fixed == 0) {
        /* No ink and no advance. A space is still a place to wrap, and a
           word still gives its line a height and a baseline. */
        size_t word = 0;
        while (word < length && isspace((unsigned char) text[word])) word++;
        if (word != 0 || (length != 0
                          && isspace((unsigned char) text[length - 1u]))) {
            line->pending_space = true;
            line->pending_space_fixed = 0;
            line->pending_space_letter_spacing = 0;
        }
        if (word == length) return true;
        DrawCommand mark = {
            .type = DRAW_TEXT, .x = line->x, .y = line->y,
            .height = layout_fixed_ceil(line_height_fixed),
            .text = text + word, .text_length = 1u, .scale = scale,
            .font_weight = draw_font_weight_code_for_style(style),
            .radius = LAYOUT_TEXT_FIND_EXCLUDED
        };
        draw_command_set_text_font_family(&mark, style->font_family);
        line_height_include_fixed(line, line_height_fixed);
        line->has_text_character = true;
        return layout_add_command(context->layout, mark) != NULL;
    }
    /* Floats can end on the way down, so the edge follows each new line;
       a balanced run keeps its own width instead. */
    int wrap_right = line->right, balanced = 0;
    StyleTextWrap text_wrap = computed_style_text_wrap(style);
    int available_pixels = line->right - line->start_x;
    if (text_wrap != STYLE_TEXT_WRAP_NORMAL && line->balance_width == 0)
        line->balance_width = text_node == NULL || text_pseudo != PSEUDO_NONE
            ? -1
            : balanced_paragraph_width(context, line, text_node, style,
                                       space_width_fixed);
    if (text_wrap != STYLE_TEXT_WRAP_NORMAL && line->balance_width > 0) {
        balanced = line->start_x + line->balance_width;
    } else if (text_wrap != STYLE_TEXT_WRAP_NORMAL
        && line_cursor_fixed(line)
               == layout_fixed_from_integer(line->start_x)
        && available_pixels > 0 && length <= 512u) {
        int total_fixed = measured_balanced_text_width_fixed(
            line, context->reuse, &run, text, length, style->white_space_mode);
        int available_fixed = layout_fixed_from_integer(available_pixels);
        int target_fixed = balanced_ideal_width(
            total_fixed, available_fixed, space_width_fixed, text_wrap);
        int target = layout_fixed_ceil(target_fixed);
        if (target_fixed > 0 && target < available_pixels
            && (text_wrap == STYLE_TEXT_WRAP_BALANCE
                || target >= available_pixels / 2)
            && style->white_space_mode == WHITE_SPACE_NORMAL
            && computed_style_word_break(style) != WORD_BREAK_ALL)
            balanced = line->start_x + balanced_text_target_width(
                line, context->reuse, &run, text, length, space_width_fixed,
                available_fixed, layout_fixed_from_integer(target), text_wrap);
    }
    bool preserve_spaces = style->white_space_mode == WHITE_SPACE_PRE
        || style->white_space_mode == WHITE_SPACE_PRE_WRAP
        || style->white_space_mode == WHITE_SPACE_BREAK_SPACES;
    bool preserve_newlines = preserve_spaces
        || style->white_space_mode == WHITE_SPACE_PRE_LINE;
    bool wrap_preserved_spaces =
        style->white_space_mode == WHITE_SPACE_BREAK_SPACES;
    struct {
        bool valid;
        size_t at, command_count, link_count;
        int cursor_fixed, line_height, line_height_fixed, line_gap;
        bool pending_space, has_text_character, previous_atomic;
        int16_t pending_space_letter_spacing;
        uint32_t text_generation;
    } rollback = {0};
    /*
     * Every pass of either loop below consumes at least one byte of `text`,
     * and the one rewind -- the break-spaces rollback -- disarms itself, so
     * twice the run's length is already unreachable.  It is a ceiling rather
     * than an assertion because the alternative to a wrong line break is a
     * navigation pump that never completes. Progress checkpoints below keep
     * input serviceable even before this defensive ceiling is reached.
     */
    size_t flow_guard = length <= (SIZE_MAX - 64u) / 2u
        ? length * 2u + 64u : SIZE_MAX;
    bool any_stored = false;
    while (at < length) {
        if (!layout_text_work(context, &text_work)) return false;
        if (line_clamp_pending(line)) return layout_line_clamp_overflow(line);
        if (layout_preview_limit_reached(context, line->y)) break;
        wrap_right = balanced != 0 ? balanced : line->right;
        if (flow_guard == 0) {
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            fprintf(stderr, "layout-work-limit phase=%s bytes=%zu\n",
                    "inline-text", length);
#endif
            break;
        }
        flow_guard--;
        bool separated = false;
        size_t spaces_at = at;
        while (at < length && isspace((unsigned char) text[at])) {
            if (!layout_text_work(context, &text_work)) return false;
            bool newline = text[at] == '\n' || text[at] == '\r'
                           || text[at] == '\f';
            if (newline && preserve_newlines) {
                if (preserve_spaces && at != spaces_at
                    && !flow_preserved_spaces(
                        context, &text_work, line, style, text + spaces_at,
                        at - spaces_at, space_width_fixed, line_height_fixed,
                        wrap_right, true)) return false;
                if (line_clamp_pending(line)) {
                    return layout_line_clamp_overflow(line);
                }
                force_line_break(context, line, style, NULL);
                if (line_clamp_pending(line)) {
                    return layout_line_clamp_overflow(line);
                }
                previous_decorated_command = SIZE_MAX;
                separated = false;
                if (text[at] == '\r' && at + 1 < length
                    && text[at + 1] == '\n') {
                    at++;
                }
                spaces_at = at + 1u;
            } else if (!preserve_spaces) {
                separated = true;
            }
            at++;
        }
        bool had_preserved_spaces = preserve_spaces && at != spaces_at;
        if (had_preserved_spaces) {
            if (!flow_preserved_spaces(
                    context, &text_work, line, style, text + spaces_at,
                    at - spaces_at, space_width_fixed, line_height_fixed,
                    wrap_right, false)) return false;
            if (line_clamp_pending(line)) return layout_line_clamp_overflow(line);
        }
        /*
         * break-spaces creates an opportunity after each preserved run. Keep
         * the latest opportunity that still fits the line so an emergency
         * break can move already-emitted text to the next line instead of
         * splitting at a later, overflowing space. The checkpoint owns no
         * allocation and can only roll back commands emitted by this call.
         */
        if (wrap_preserved_spaces && had_preserved_spaces && at < length
            && line_cursor_fixed(line)
                   <= layout_fixed_from_integer(wrap_right)) {
            rollback.valid = true;
            rollback.at = at;
            rollback.command_count = context->layout->count;
            rollback.link_count = context->layout->link_count;
            rollback.cursor_fixed = line_cursor_fixed(line);
            rollback.line_height = line->line_height;
            rollback.line_height_fixed = line->line_height_fixed;
            rollback.line_gap = line->line_gap;
            rollback.pending_space = line->pending_space;
            rollback.has_text_character = line->has_text_character;
            rollback.previous_atomic = line->previous_atomic;
            rollback.pending_space_letter_spacing =
                line->pending_space_letter_spacing;
            rollback.text_generation = line->text_generation;
        }
        if (separated && !line->pending_space) {
            line->pending_space = true;
            line->pending_space_letter_spacing = style->letter_spacing_fixed;
            line->pending_space_fixed = space_width_fixed;
        }
        bool discard = false, ascii = false;
        size_t segment = at < marked_word_end ? marked_word_end - at
            : line_segment_length(
                text + at, length - at,
                computed_style_word_break(style) == WORD_BREAK_KEEP_ALL,
                computed_style_hyphens_none(style), &discard, &ascii);
        if (segment == 0) break;
        if (discard) {
            line->break_generation = line->text_generation;
            at += segment;
            continue;
        }
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PROFILE_LAYOUT_FLOW)
        context->layout->performance.ascii_text_segments += ascii;
#endif
        size_t end = at + segment;
        if (!ascii && utf8_codepoints(text + at, segment) == 0) {
            at = end;
            continue;
        }
        bool no_wrap = style->white_space_mode == WHITE_SPACE_NOWRAP
            || style->white_space_mode == WHITE_SPACE_PRE;
        int word_width_fixed = 0;
        /* A word that fits stays whole. Only one that does not is divided
           at its hyphens and dashes, one part a turn. A very long run is
           divided without measuring all that is left of it each time. */
        for (bool whole = segment <= FLOW_MARKED_WORD_MEASURE_LIMIT;;
             whole = true) {
            if (whole) {
                word_width_fixed = measured_line_text_width_fixed(
                    line, context->reuse, &run, text + at, end - at);
                /* A word takes the spacing after its last letter along. */
                word_width_fixed = layout_fixed_add(
                    word_width_fixed, style->letter_spacing_fixed);
                int gap_fixed = line->pending_space && line->has_text_character
                    ? layout_fixed_add(line->pending_space_fixed,
                                       line->pending_space_letter_spacing)
                    : 0;
                if (no_wrap || end - at != segment
                    || (int64_t) line_cursor_fixed(line)
                               + gap_fixed + word_width_fixed
                           <= layout_fixed_from_integer(wrap_right)) break;
            }
            size_t part = no_wrap ? 0 : line_mark_break(
                text + at, segment,
                line->has_text_character && !line->pending_space);
            if (part != 0) {
                marked_word_end = at + segment;
                end = at + part;
            } else if (whole) {
                break;
            }
        }
        if (wrap_preserved_spaces && rollback.valid
            && line_cursor_fixed(line)
                   != layout_fixed_from_integer(line->start_x)
            && (int64_t) line_cursor_fixed(line) + word_width_fixed
                   > layout_fixed_from_integer(wrap_right)) {
            context->layout->count = rollback.command_count;
            context->layout->link_count = rollback.link_count;
            line_cursor_set_fixed(line, rollback.cursor_fixed);
            line->line_height = rollback.line_height;
            line->line_height_fixed = rollback.line_height_fixed;
            line->line_gap = rollback.line_gap;
            line->pending_space = rollback.pending_space;
            line->has_text_character = rollback.has_text_character;
            line->previous_atomic = rollback.previous_atomic;
            line->pending_space_letter_spacing =
                rollback.pending_space_letter_spacing;
            line->text_generation = rollback.text_generation;
            at = rollback.at;
            marked_word_end = 0;
            rollback.valid = false;
            previous_decorated_command = SIZE_MAX;
            layout_flush_line(line);
            if (line_clamp_pending(line)) {
                return layout_line_clamp_overflow(line);
            }
            continue;
        }
        /* A word that may not be divided and is too long for the space
           beside floats goes below them. */
        if (line->float_count != 0 && !no_wrap && balanced == 0
            && computed_style_overflow_wrap(style) == OVERFLOW_WRAP_NORMAL
            && computed_style_word_break(style) != WORD_BREAK_ALL
            && computed_style_word_break(style) != WORD_BREAK_LEGACY
            && word_width_fixed > layout_fixed_from_integer(
                   wrap_right - line->start_x)) {
            if (line_cursor_fixed(line)
                    != layout_fixed_from_integer(line->start_x)) {
                wrap_line(line);
                if (line_clamp_pending(line))
                    return layout_line_clamp_overflow(line);
            }
            line_drop_below_floats(line, layout_fixed_ceil(word_width_fixed),
                                   0, layout_fixed_ceil(line_height_fixed));
            wrap_right = balanced != 0 ? balanced : line->right;
        }
        int empty_line_width_fixed = layout_fixed_subtract(
            layout_fixed_from_integer(wrap_right),
            layout_fixed_from_integer(line->start_x));
        bool emergency_break = !no_wrap
            && (computed_style_overflow_wrap(style) != OVERFLOW_WRAP_NORMAL
                || computed_style_word_break(style) == WORD_BREAK_LEGACY)
            && word_width_fixed > empty_line_width_fixed;

        /* overflow-wrap is an emergency opportunity, not break-all: first
           take the ordinary whitespace opportunity before the word.  Only a
           word that still cannot fit an empty line may be split. */
        if (emergency_break
            && computed_style_word_break(style) != WORD_BREAK_ALL
            && line_cursor_fixed(line)
                   != layout_fixed_from_integer(line->start_x)) {
            wrap_line(line);
            if (line_clamp_pending(line)) {
                return layout_line_clamp_overflow(line);
            }
        }
        bool break_inside = !no_wrap
                            && (computed_style_word_break(style)
                                    == WORD_BREAK_ALL
                                || emergency_break);
        if (end == length && text_node != NULL && !no_wrap && !break_inside
            && (line->pending_space || line->previous_atomic || at != 0
                || (line->has_text_character
                    && line->break_generation == line->text_generation
                    && !line_meets_unwrapped(line)))
            && line_cursor_fixed(line)
                   != layout_fixed_from_integer(line->start_x)) {
            int joined_fixed = joined_text_width_fixed(
                context, line, text_node, text_pseudo, text_edges,
                joined_style, text + at, end - at);
            int64_t needed = (int64_t) word_width_fixed + joined_fixed;
            int gap_fixed = line->pending_space && line->has_text_character
                ? layout_fixed_add(line->pending_space_fixed,
                                   line->pending_space_letter_spacing)
                : 0;
            if (joined_fixed > 0
                && (needed <= empty_line_width_fixed
                    || computed_style_overflow_wrap(style)
                           == OVERFLOW_WRAP_NORMAL)
                && line_cursor_fixed(line) + needed + gap_fixed
                       > layout_fixed_from_integer(wrap_right)) {
                wrap_line(line);
                if (line_clamp_pending(line))
                    return layout_line_clamp_overflow(line);
            }
        }
        size_t piece_at = at;
        bool first_piece = true;
        bool authored_space_before = line->pending_space;
        while (piece_at < end) {
            if (!layout_text_work(context, &text_work)) return false;
            if (line_clamp_pending(line)) return layout_line_clamp_overflow(line);
            if (layout_preview_limit_reached(context, line->y)) break;
            wrap_right = balanced != 0 ? balanced : line->right;
            if (flow_guard == 0) {
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
                fprintf(stderr, "layout-work-limit phase=%s bytes=%zu\n",
                        "inline-text-piece", length);
#endif
                break;
            }
            flow_guard--;
            int cursor_fixed = line_cursor_fixed(line);
            int start_fixed = layout_fixed_from_integer(line->start_x);
            int space_fixed = 0;
            if (first_piece && cursor_fixed != start_fixed
                && line->has_text_character && line->pending_space)
                space_fixed = layout_fixed_add(
                    line->pending_space_fixed,
                    line->pending_space_letter_spacing);
            int available_fixed = layout_fixed_subtract(
                layout_fixed_subtract(
                    layout_fixed_from_integer(wrap_right), cursor_fixed),
                layout_fixed_add(space_fixed, style->letter_spacing_fixed));
            size_t piece_end = end;
            int width_fixed;
            if (!no_wrap && break_inside) {
                run.transform = layout_piece_transform(style->text_transform, !first_piece);
                piece_end = piece_at + fit_line_piece(line, context->reuse,
                    &run, text + piece_at, end - piece_at, available_fixed,
                    &width_fixed);
                if (width_fixed > available_fixed
                    && cursor_fixed != start_fixed) {
                    wrap_line(line);
                    if (line_clamp_pending(line)) {
                        return layout_line_clamp_overflow(line);
                    }
                    cursor_fixed = line_cursor_fixed(line);
                    space_fixed = 0;
                    wrap_right = balanced != 0 ? balanced : line->right;
                    available_fixed = layout_fixed_subtract(
                        layout_fixed_from_integer(wrap_right),
                        layout_fixed_add(cursor_fixed,
                                         style->letter_spacing_fixed));
                    piece_end = piece_at + fit_line_piece(line, context->reuse,
                        &run, text + piece_at, end - piece_at, available_fixed,
                        &width_fixed);
                }
            } else {
                width_fixed = word_width_fixed;
                if (!no_wrap && cursor_fixed != start_fixed
                    && (int64_t) cursor_fixed + space_fixed + width_fixed
                               + (text_soft_hyphen_at(text, length, end)
                                  ? layout_style_text_width_fixed(
                                        context, style, "-", 1) : 0)
                           > layout_fixed_from_integer(wrap_right)
                    && (at != 0 || !line_word_goes_on(line, style, text,
                                                      length))) {
                    if (at >= 2u && text_soft_hyphen_at(text, length, at - 2u)
                        && !flow_soft_hyphen(context, line, style, link_url,
                                             link_url_length, link_node))
                        return false;
                    wrap_line(line);
                    if (line_clamp_pending(line)) {
                        return layout_line_clamp_overflow(line);
                    }
                    cursor_fixed = line_cursor_fixed(line);
                    space_fixed = 0;
                }
                width_fixed = layout_fixed_subtract(
                    width_fixed, style->letter_spacing_fixed);
            }
            if (piece_end - piece_at > UINT32_MAX) return false;
            int height_fixed = line_height_fixed;
            int height = layout_fixed_ceil(ink_height_fixed);
            (void) line_y_fixed(line);
            int command_x_fixed = layout_fixed_add(
                cursor_fixed, space_fixed);
            int command_x = layout_fixed_floor(command_x_fixed);
            int command_right = layout_fixed_ceil(
                layout_fixed_add(command_x_fixed, width_fixed));
            int64_t command_width_wide = (int64_t) command_right - command_x;
            int command_width = command_width_wide <= 0 ? 0
                : (command_width_wide > INT_MAX
                   ? INT_MAX : (int) command_width_wide);
            DrawCommand command = {
                .type = DRAW_TEXT,
                .x = command_x,
                .y = line->y - (zero_line_height ? height / 2 : 0)
                             + line_text_lowered(line, style),
                .width = command_width,
                .height = height,
                .color = style->color,
                .text = text + piece_at,
                .text_length = (uint32_t) (piece_end - piece_at),
                .scale = scale,
                .font_size = style->font_size,
                .font_weight = draw_font_weight_code_for_style(style),
                .font_italic = style->font_italic,
                .radius = layout_fixed_fraction(command_x_fixed)
                    | ((int) style->font_size_fraction
                       << LAYOUT_TEXT_FONT_SIZE_FRACTION_SHIFT)
                    | ((int) run.transform
                       << LAYOUT_TEXT_TRANSFORM_SHIFT)
                    | ((computed_style_direction_rtl(style)
                        || (!computed_style_bidi_override(style)
                            && !ascii && text_span_has_strong_rtl(
                                text + piece_at,
                                piece_end - piece_at)))
                       ? LAYOUT_TEXT_RTL : 0),
                .image_fit = text_decoration_bits(style),
                .opacity_scale = alpha_opacity_scale(style->color_alpha)
            };
            if (computed_style_kerning_none(style)) {
                command.radius |= LAYOUT_TEXT_KERNING_NONE;
            }
            draw_command_set_text_font_family(&command, style->font_family);
            if (style->word_break_mode & STYLE_TABULAR_NUMS) command.scale |= LAYOUT_TEXT_TABULAR;
            draw_command_set_text_letter_spacing_fixed(&command, style->letter_spacing_fixed);
            layout_style_text_lines(context, style, &command);
            if (zero_line_height)
                command.radius |= LAYOUT_TEXT_ZERO_LINE_HEIGHT;
            if (first_piece && authored_space_before)
                command.radius |= LAYOUT_TEXT_FIND_SPACE_BEFORE;
            if (line->find_block_start)
                command.radius |= LAYOUT_TEXT_FIND_BLOCK_START;
            if (computed_style_inert(style))
                command.radius |= LAYOUT_TEXT_FIND_EXCLUDED;
            bool underlined = draw_command_text_has_underline(&command)
                || draw_command_text_is_struck(&command);
            if (underlined && space_fixed > 0
                && previous_decorated_command < context->layout->count) {
                DrawCommand *previous = &context->layout->commands[
                    previous_decorated_command];
                int desired_right = layout_fixed_ceil(command_x_fixed);
                int64_t previous_right = (int64_t) previous->x
                                         + previous->width;
                int extension = desired_right > previous_right
                    && desired_right - previous_right <= INT_MAX
                    ? (int) (desired_right - previous_right) : 0;
                if (previous->type == DRAW_TEXT
                    && (draw_command_text_has_underline(previous)
                        || draw_command_text_is_struck(previous))
                    && previous->y == command.y
                    && extension > 0
                    && previous->width <= INT_MAX - extension) {
                    previous->width += extension;
                }
            }
            if (link_node != NULL && space_fixed > 0
                && context->layout->link_count > line->link_start) {
                /* The space between two words of a link is in the link. */
                LinkRegion *link = &context->layout->links[
                    context->layout->link_count - 1u];
                int right = layout_subtract_coordinate(
                    layout_fixed_ceil(command_x_fixed), link->x);
                if (link->node == link_node && link->transient_command
                    && link->y == command.y && link->width < right)
                    link->width = right;
            }
            if (line_spreads(line) && cursor_fixed != start_fixed
                && (space_fixed > 0
                    || (unsigned char) (text[piece_at] - 0xe3) <= 6u
                    || line_ends_in_ideograph(line)))
                line_note_gap(line, cursor_fixed);
            DrawCommand *stored = NULL;
            /* Past the ellipsis a text's first and last words are enough to
               tell where it is. */
            if (piece_end != piece_at
                && !(no_wrap && ascii && any_stored
                     && text_goes_on(text, length, end)
                     && line_text_past_ellipsis(line))) {
                any_stored = true;
                if (!line->bidi_pipeline_expected
                    && !layout_add_text_shadow_commands(
                           context, style, &command)) {
                    return false;
                }
                size_t command_index = context->layout->count;
                stored = layout_add_command(context->layout, command);
                if (stored == NULL
                    || !layout_add_link(
                           context->layout, stored, command_index,
                           link_url, link_url_length, link_node,
                           style->pointer_events_none)) {
                    return false;
                }
                layout_bidi_note_text_command(
                    line, command_index, command.text, command.text_length,
                    width_fixed,
                    layout_fixed_add(
                        space_width_fixed,
                        style->letter_spacing_fixed));
                line->find_block_start = false;
                if (underlined) {
                    previous_decorated_command = command_index;
                }
            }
            if (!underlined || stored == NULL)
                previous_decorated_command = SIZE_MAX;
            line_cursor_set_fixed(line, layout_fixed_add(
                command_x_fixed,
                layout_fixed_add(width_fixed, style->letter_spacing_fixed)));
            line->has_text_character = true;
            line->previous_atomic = line->preserved_space = false;
            line->text_generation++;
            line_height_include_fixed(line, height_fixed);
            if (style->line_height != 0) line->line_gap = 0;
            line->pending_space = false;
            run.transform = style->text_transform;
            piece_at = piece_end;
            first_piece = false;
            if (piece_at < end) {
                line->wrapped = true;
                layout_flush_line(line);
            }
        }
        at = end;
    }
    /* A zero-width space at the end is a <wbr>. */
    if (style->white_space_mode != WHITE_SPACE_NOWRAP
        && style->white_space_mode != WHITE_SPACE_PRE
        && length >= 3u && line->has_text_character
        && memcmp(text + length - 3u, "\xe2\x80\x8b", 3u) == 0)
        line->previous_atomic = true;
    return true;
}

static lxb_dom_node_t *layout_fallback_next(lxb_dom_node_t *node,
                                             lxb_dom_node_t *root,
                                             bool descend)
{
    if (node == NULL) return NULL;
    if (descend && node->first_child != NULL) return node->first_child;
    while (node != NULL && node != root) {
        if (node->next != NULL) return node->next;
        node = node->parent;
    }
    return NULL;
}

static bool layout_fallback_consume_work(LayoutContext *context,
                                         lxb_dom_node_t *node)
{
    if (context == NULL || context->cancelled) return false;
    if (context->fallback_visits >= LAYOUT_FALLBACK_VISIT_LIMIT) {
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
        fprintf(stderr,
                "layout-work-limit phase=depth-fallback limit=%u\n",
                (unsigned) LAYOUT_FALLBACK_VISIT_LIMIT);
#endif
        context->cancelled = true;
        return false;
    }
    context->fallback_visits++;
    return layout_cooperate(context, node);
}

/* Preserve readable content once the full CSS state machine reaches its
   native-call ceiling.  This is intentionally generic: descendants use the
   last safely computed inherited style, anchors remain interactive, and the
   traversal is constant-stack.  Geometry beyond the boundary is approximate
   but content is neither silently dropped nor allowed to exhaust the PSP
   stack. */
__attribute__((noinline))
bool flow_subtree_fallback(LayoutContext *context,
                                  lxb_dom_node_t *root,
                                  const ComputedStyle *style,
                                  LineState *line,
                                  const char *inherited_link_url,
                                  size_t inherited_link_length,
                                  lxb_dom_node_t *inherited_link_node)
{
    lxb_dom_node_t *node = root;
    while (node != NULL) {
        if (layout_preview_limit_reached(context, line->y)) break;
        if (!layout_fallback_consume_work(context, node)) return false;
        ComputedStyle node_style;
        bool style_hides_subtree = false;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            layout_style_for_node_into(
                context, node, style, &node_style);
            style_hides_subtree = node_style.display == DISPLAY_NONE
                || node_style.hidden;
        }
        bool skip_subtree = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (document_node_is_tag(node, LXB_TAG_SCRIPT) || document_node_is_tag(node, LXB_TAG_STYLE)
                || document_node_is_tag(node, LXB_TAG_HEAD)
                || style_hides_subtree
                || lxb_dom_element_has_attribute(
                       lxb_dom_interface_element(node),
                       (const lxb_char_t *) "hidden", 6));
        if (skip_subtree) {
            node = layout_fallback_next(node, root, false);
            continue;
        }
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_node_is_tag(node, LXB_TAG_BR)) {
            force_line_break(context, line, style, node);
            node = layout_fallback_next(node, root, false);
            continue;
        }
        if (node->type != LXB_DOM_NODE_TYPE_TEXT) {
            node = layout_fallback_next(node, root, true);
            continue;
        }
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        if (text == NULL || length == 0) {
            node = layout_fallback_next(node, root, false);
            continue;
        }
        const char *link_url = inherited_link_url;
        size_t link_length = inherited_link_length;
        lxb_dom_node_t *link_node = inherited_link_node;
        for (lxb_dom_node_t *at = node->parent; at != NULL;
             at = at->parent) {
            /* A comb-shaped deep tree can otherwise turn one bounded node
               walk into quadratic unaccounted ancestry work. */
            if (!layout_fallback_consume_work(context, at)) return false;
            if (document_node_is_tag(at, LXB_TAG_A)) {
                size_t href_length = 0;
                const char *href = document_attribute(
                    at, "href", &href_length);
                if (href != NULL && href_length != 0) {
                    link_url = href;
                    link_length = href_length;
                    link_node = at;
                }
                break;
            }
            if (at == root) break;
        }
        if (!flow_text(context, line, text, length, style, link_url,
                       link_length, link_node)) return false;
        node = layout_fallback_next(node, root, false);
    }
    return true;
}

__attribute__((noinline))
static bool flow_inline_fallback(LayoutContext *context,
                                 lxb_dom_node_t *node,
                                 const ComputedStyle *parent,
                                 LineState *line,
                                 const char *link_url,
                                 size_t link_url_length,
                                 lxb_dom_node_t *link_node)
{
    return flow_subtree_fallback(context, node, parent, line, link_url,
                                 link_url_length, link_node);
}

typedef struct {
    unsigned nodes, bytes, state;
    unsigned char last[2];
} InlineWordProbe;

/* An ordinary inline boundary does not itself create a break. Preserve the
   existing conservative behavior for Unicode/punctuation opportunities and
   atomic inlines, but keep joined Latin no-wrap fragments on the same line. */
static bool inline_nowrap_boundary_can_wrap(const LineState *line)
{
    if (line->pending_space || line->previous_atomic || line->preserved_space
        || !line->has_text_character) return true;
    for (size_t i = line->layout->count; i-- > line->command_start;) {
        const DrawCommand *command = &line->layout->commands[i];
        if (command->type != DRAW_TEXT || command->text_length == 0) continue;
        unsigned char last = (unsigned char) command->text[command->text_length - 1u];
        return last >= 0x80u || last == '-' || last == '/';
    }
    return true;
}

/* Markup is not a word-break opportunity. Recognize short ordinary inline
   words before any fragment is painted, so emphasis/link boundaries cannot
   strand an opening bracket or half a word on the preceding line. Decline
   complex formatting rather than guessing at its break opportunities. */
static bool inline_single_word(LayoutContext *context, lxb_dom_node_t *node,
                               const ComputedStyle *style, unsigned depth,
                               InlineWordProbe *probe)
{
    if (++probe->nodes > 64u || depth > 8u) return false;
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        if (length > 512u - probe->bytes) return false;
        probe->bytes += (unsigned) length;
        for (size_t i = 0; text != NULL && i < length; i++) {
            unsigned char byte = (unsigned char) text[i];
            if (isspace(byte)) {
                if (probe->state == 1u) probe->state = 2u;
            } else {
                if (byte < 0x21u || byte > 0x7eu || probe->state == 2u)
                    return false;
                /* A hyphen or question mark inside is an opportunity. */
                if ((probe->last[1] == '-' || probe->last[1] == '?')
                    && isalnum(probe->last[0]) && isalnum(byte))
                    return false;
                probe->last[0] = probe->last[1];
                probe->last[1] = byte;
                probe->state = 1u;
            }
        }
        return true;
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return true;
    if (style->display == DISPLAY_NONE || style->hidden) return true;
    if (style->display != DISPLAY_INLINE || style->out_of_flow
        || style->fixed_position || style->float_mode != FLOAT_NONE
        || style->white_space_mode != WHITE_SPACE_NORMAL
        || computed_style_word_break(style) == WORD_BREAK_ALL
        || style->has_width || style->has_height
        || style->margin.left || style->margin.right
        || style->padding.left || style->padding.right
        || style->border.left || style->border.right)
        return false;
    lxb_dom_node_t *child = document_flat_first_child(node);
    if (child == NULL) return false;
    for (; child != NULL; child = document_flat_next_sibling(child)) {
        if (child->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            ComputedStyle next = layout_style_for_node(context, child, style);
            if (!inline_single_word(context, child, &next, depth + 1u, probe))
                return false;
        } else if (!inline_single_word(context, child, style, depth + 1u, probe))
            return false;
    }
    /* Most multi-child inlines contain ordinary spaced text. Reject those
       before resolving two additional pseudo styles for word preflight. */
    if (style_node_pseudo_rules_may_affect_discovery(context->sheet, node)) {
        for (PseudoElement p = PSEUDO_BEFORE; p <= PSEUDO_AFTER; p++) {
            ComputedStyle pseudo = layout_style_for_pseudo(context, node, p, style);
            if (pseudo.generated_content && pseudo.display != DISPLAY_NONE)
                return false;
        }
    }
    return true;
}

/* Whether a declared width or height comes to zero. */
static TILEFINCH_OUT_OF_LINE bool layout_length_is_zero(
    const Stylesheet *sheet, bool declared, int length, bool percent,
    int containing)
{
    if (!declared || length == STYLE_LENGTH_NONE) return false;
    return length == 0 || (!(percent && containing <= 0)
        && resolve_declared_length(sheet, length, percent, containing) == 0);
}

/* A replaced element with no size of its own (an <img> before its pixels
   arrive) flows its alt text, or nothing. With nothing to flow it is still
   a zero-size box at its place on the line, as in CSS: script geometry
   (getBoundingClientRect, an IntersectionObserver target) answers there,
   so a lazy loader observing a sizeless image sees it on screen, and so
   does the look for pictures near the reader. */
static bool flow_unboxed_image(LayoutContext *context, LineState *line,
                               lxb_dom_node_t *node,
                               const ComputedStyle *style,
                               const char *link_url, size_t link_url_length,
                               lxb_dom_node_t *link_node)
{
    size_t alt_length = 0;
    const char *alt = document_node_is_tag(node, LXB_TAG_IMG)
        ? document_attribute(node, "alt", &alt_length) : NULL;
    if (alt == NULL || alt_length == 0) {
        layout_add_inline_fragment(line, node, line->x, line->y, 0, 0);
        return true;
    }
    ComputedStyle alt_style = layout_alt_text_flow_style(style);
    /* The text has a box on each line it takes, as an inline element's. */
    InlineCssomOpenBox box = {
        .parent = line->cssom_open, .node = node, .outer_style = style,
        .start_x = line->x,
        .height = layout_fixed_ceil(computed_style_font_size_fixed(&alt_style)),
        .open_command = context->layout->count,
        .command_start = context->layout->count,
        .text_generation = line->text_generation,
        .spaced = line->pending_space
    };
    inline_cssom_content_area(context, line, &alt_style, &box);
    line->cssom_open = &box;
    size_t start = context->layout->count;
    if (!flow_text(context, line, alt, alt_length, &alt_style,
                   link_url, link_url_length, link_node))
        return cssom_box_abandon(line, &box);
    layout_mark_flowed_alt(context->layout, start, node);
    seal_inline_fragment(line, &box, true, 0);
    line->cssom_open = box.parent;
    return true;
}

static bool flow_inline_impl(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *parent, LineState *line,
                             const char *link_url, size_t link_url_length,
                             lxb_dom_node_t *link_node,
                             bool *resolved_hidden);

bool flow_inline(LayoutContext *context, lxb_dom_node_t *node,
                        const ComputedStyle *parent, LineState *line,
                        const char *link_url, size_t link_url_length,
                        lxb_dom_node_t *link_node)
{
    if (line != NULL && line_clamp_ended(line)) return true;
    size_t command_start = context == NULL || context->layout == NULL
        ? 0 : context->layout->count;
    size_t link_start = context == NULL || context->layout == NULL
        ? 0 : context->layout->link_count;
    size_t control_start = context == NULL || context->layout == NULL
        ? 0 : context->layout->control_count;
    size_t node_box_start = context == NULL || context->layout == NULL
        ? 0 : context->layout->node_box_count;
    size_t previous_line_command_start = line == NULL
        ? 0 : line->command_start;
    int previous_cursor_fixed = line == NULL ? 0
        : (line->x_fixed_valid ? line->x_fixed
                               : layout_fixed_from_integer(line->x));
    if (!layout_tree_enter(context, node, "inline")) {
        bool success = context != NULL && !context->cancelled
            && flow_inline_fallback(context, node, parent, line, link_url,
                                    link_url_length, link_node);
        if (success && parent != NULL && parent->visibility_hidden
            && !layout_record_visibility_range(
                context, command_start, link_start, control_start, true)) {
            success = false;
        }
        return success;
    }
    bool resolved_hidden = parent != NULL && parent->visibility_hidden;
    bool success = flow_inline_impl(context, node, parent, line, link_url,
                                    link_url_length, link_node,
                                    &resolved_hidden);
    if (success) {
        layout_bidi_note_atomic(
            line, node, PSEUDO_NONE, command_start, link_start,
            control_start, node_box_start, previous_line_command_start,
            previous_cursor_fixed);
    }
    if (success && parent != NULL
        && resolved_hidden != parent->visibility_hidden
        && !layout_record_visibility_range(
            context, command_start, link_start, control_start,
            resolved_hidden)) {
        success = false;
    }
    layout_tree_leave(context);
    return success && !context->cancelled;
}

/* Moves what a relatively positioned inline box painted from the given
   starts by its insets (CSS 2.1 9.4.3), after its place on the line is
   known. */
static TILEFINCH_OUT_OF_LINE void inline_shift_relative(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent,
    const ComputedStyle *style, LineState *line, size_t commands,
    size_t links, size_t controls, size_t boxes)
{
    if (!style->relative_position) return;
    int dx = 0, dy = 0;
    bool right = style->has_right && (!style->has_left
        || computed_style_direction_rtl(parent));
    if (style->has_left || right) {
        (void) resolve_computed_length(context->sheet,
            right ? style->right : style->left,
            (style->inset_percent_mask & (right ? STYLE_INSET_RIGHT_PERCENT
                                                : STYLE_INSET_LEFT_PERCENT)) != 0,
            line->base_right - line->base_left, &dx);
        if (right) dx = -dx;
    }
    if (style->has_top || style->has_bottom) {
        bool bottom = !style->has_top;
        /* A percentage of an automatic height is no offset. */
        (void) resolve_computed_length(context->sheet,
            bottom ? style->bottom : style->top,
            (style->inset_percent_mask & (bottom ? STYLE_INSET_BOTTOM_PERCENT
                                                 : STYLE_INSET_TOP_PERCENT)) != 0,
            line->containing_height, &dy);
        if (bottom) dy = -dy;
    }
    if (dx != 0 || dy != 0)
        layout_translate_range(context->layout, commands, links, controls,
            boxes, dx, dy, "relative inline", node);
    /* Lines already flushed were sized before the shift; the open line
       must not count it toward its height (CSS 2.1 9.4.3). */
    size_t first = commands > line->command_start
        ? commands : line->command_start;
    unsigned slot = line->relative_count;
    if (dy != 0 && first < context->layout->count && slot < LINE_RELATIVE_LIMIT) {
        line->relative_start[slot] = (uint32_t) first;
        line->relative_end[slot] = (uint32_t) context->layout->count;
        line->relative_dy[slot] = dy;
        line->relative_count = (uint8_t) (slot + 1);
    }
}

/* A checkbox or radio button without its native face draws its generated
   content (a tick, a switch's knob) like any inline block. */
static TILEFINCH_OUT_OF_LINE bool inline_toggle_generates(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style)
{
    if ((style->appearance & STYLE_APPEARANCE_MASK) != APPEARANCE_NONE
        || layout_input_control_type(node) != CONTROL_TOGGLE) return false;
    for (unsigned i = 0; i < 2; i++) {
        ComputedStyle pseudo = layout_style_for_pseudo(
            context, node, i == 0 ? PSEUDO_BEFORE : PSEUDO_AFTER, style);
        if (pseudo.display != DISPLAY_NONE
            && (pseudo.generated_content || pseudo.generated_image))
            return true;
    }
    return false;
}

/* Puts an annotation on top of its base, `parent` being the <ruby>. */
static __attribute__((noinline)) void ruby_text_raise(
    const LayoutContext *context, const ComputedStyle *parent,
    ComputedStyle *style)
{
    const FontFace *face;
    int base = 0, ascent = 0, height = 0;
    if (style->display != DISPLAY_INLINE) return;
    if (!inline_content_area(context, parent, &face, &base, &height))
        base = parent->font_size;
    if (!inline_content_area(context, style, &face, &ascent, &height))
        height = ascent = 0;
    int raise = (base + height - ascent) * 64;
    style->vertical_align = VERTICAL_LENGTH;
    style->vertical_raise = (int16_t) (raise < INT16_MAX ? raise : INT16_MAX);
}

/* The width of the text of an annotation, or -1 where it is none. */
static __attribute__((noinline)) int ruby_text_width(
    LayoutContext *context, lxb_dom_node_t *text, const ComputedStyle *ruby,
    int limit)
{
    if (text == NULL) return -1;
    ComputedStyle style = layout_style_for_node(context, text, ruby);
    if (style.display != DISPLAY_INLINE || style.out_of_flow
        || style.fixed_position) return -1;
    int width = 0;
    for (lxb_dom_node_t *child = text->first_child; child != NULL;
         child = child->next)
        width = layout_add_coordinate(
            width, intrinsic_text_width(context, child, &style, limit));
    return width;
}

/* Between the parts of a <ruby>, white space is no text. */
static bool ruby_space_between(const lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *text = node->type == LXB_DOM_NODE_TYPE_TEXT
        ? layout_text_data((lxb_dom_node_t *) node, &length) : NULL;
    if (text == NULL) return false;
    while (length > 0 && isspace((unsigned char) text[length - 1u])) length--;
    return length == 0
        && (node->prev == NULL || node->next == NULL
            || document_node_is_tag(node->prev, LXB_TAG_RT)
            || document_node_is_tag(node->prev, LXB_TAG_RP)
            || document_node_is_tag(node->next, LXB_TAG_RT)
            || document_node_is_tag(node->next, LXB_TAG_RP));
}

/* The content of a <ruby>: each annotation stands over the middle of the
   base before it, which has room beside it where the annotation is wider. */
static __attribute__((noinline)) bool flow_ruby(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    LineState *line, const char *link_url, size_t link_url_length,
    lxb_dom_node_t *link_node)
{
    size_t base = SIZE_MAX;
    int width = -1;
    for (lxb_dom_node_t *child = node->first_child; child != NULL;
         child = child->next) {
        bool annotates = document_node_is_tag(child, LXB_TAG_RT);
        if (ruby_space_between(child)) continue;
        if (base == SIZE_MAX) {
            lxb_dom_node_t *text = child;
            while (text != NULL && !document_node_is_tag(text, LXB_TAG_RT))
                text = text->next;
            int room = line->right - line->start_x;
            width = room <= 0 ? -1
                : ruby_text_width(context, text, style, room);
            if (width >= 0) {
                int own = layout_ruby_base_width(context, text, style, room);
                int spacing = 0;
                (void) line_wrap_before_atomic(
                    line, style, &spacing,
                    (int64_t) (width > own ? width : own) * 64);
                if (width > own)
                    line_cursor_set(line, line->x + (width - own) / 2);
            }
            base = context->layout->count;
        }
        if (!annotates || width < 0) {
            if (!flow_inline(context, child, style, line, link_url,
                             link_url_length, link_node)) return false;
            if (annotates) base = SIZE_MAX;
            continue;
        }
        int end = line->x, left = end, right = line->right, y = line->y;
        size_t at = base > line->command_start ? base : line->command_start;
        for (; at < context->layout->count; at++) {
            const DrawCommand *command = &context->layout->commands[at];
            if ((command->type != DRAW_TEXT && command->type != DRAW_IMAGE)
                || command->x > end) continue;
            left = command->x;
            break;
        }
        int start = left + (end - left - width) / 2;
        if (start < line->start_x) start = line->start_x;
        /* It never wraps by itself. */
        line->pending_space = false;
        line->right = layout_add_coordinate(right, width + 64);
        line_cursor_set(line, start);
        if (!flow_inline(context, child, style, line, link_url,
                         link_url_length, link_node)) return false;
        if (line->y == y) {
            line->right = right;
            if (line->x < end) line_cursor_set(line, end);
        }
        base = SIZE_MAX;
    }
    return true;
}

static bool flow_inline_impl(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *parent, LineState *line,
                             const char *link_url, size_t link_url_length,
                             lxb_dom_node_t *link_node,
                             bool *resolved_hidden)
{
    if (layout_preview_limit_reached(context, line->y)) return true;
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        for (size_t i = 0; text != NULL && i < length; i++) {
            if (!isspace((unsigned char) text[i])) {
                line->first_inline_block_collapses_top = false;
                break;
            }
        }
        line->text_node = node;
        return text == NULL || flow_text(context, line, text, length, parent,
                                         link_url, link_url_length, link_node);
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return true;
    /* A block's inline content (a menu, a reference list line) can hold
       hundreds of elements: check the clock without charging work units.
       A cancelled build is discarded whole. */
    if ((++context->inline_visits & 3u) == 0
        && !layout_cooperate_timed(context)) return false;
    ComputedStyle style = layout_style_for_node(context, node, parent);
    if (resolved_hidden != NULL) {
        *resolved_hidden = style.visibility_hidden || style.transform_hides;
    }
    resolve_padding(context->sheet, &style,
                    line->base_right - line->base_left);
    if (layout_node_is_ruby_text(node))
        ruby_text_raise(context, parent, &style);
    int margin_fraction = layout_margin_fraction(
        context->sheet, &style, line->base_right - line->base_left);
    resolve_margin(context->sheet, &style,
                   line->base_right - line->base_left);
    if (style.color_alpha < 255 && LAYOUT_TRACE(context->layout, PAINT)
        && context->trace_paint_lines++ < 64) {
        size_t id_length = 0, class_length = 0;
        const char *id = document_attribute(node, "id", &id_length);
        const char *class_name = document_attribute(node, "class",
                                                     &class_length);
        fprintf(stderr, "layout-inline-alpha value=%u id=%.*s class=%.*s\n",
                style.color_alpha,
                (int) id_length, id == NULL ? "" : id,
                (int) class_length, class_name == NULL ? "" : class_name);
    }
    if (style.opacity < 255 && LAYOUT_TRACE(context->layout, PAINT)
        && context->trace_paint_lines++ < 64) {
        size_t id_length = 0, class_length = 0;
        const char *id = document_attribute(node, "id", &id_length);
        const char *class_name = document_attribute(node, "class",
                                                     &class_length);
        fprintf(stderr, "layout-opacity value=%u id=%.*s class=%.*s\n",
                style.opacity,
                (int) id_length, id == NULL ? "" : id,
                (int) class_length, class_name == NULL ? "" : class_name);
    }
    if (style.display == DISPLAY_NONE
        || style.display == DISPLAY_TABLE_COLUMN || style.hidden) return true;
    if (style.out_of_flow || style.fixed_position) {
        bool fixed_captured = style.fixed_position
            && line->positioned_box.fixed_node != NULL;
        int containing_width = style.fixed_position
            ? (fixed_captured ? line->positioned_box.fixed_width
                              : context->layout->width)
            : line->positioned_box.width;
        int containing_height = style.fixed_position
            ? (fixed_captured && line->positioned_box.fixed_height > 0
                   ? line->positioned_box.fixed_height
                   : (context->layout->viewport.css_height > 0
                      ? context->layout->viewport.css_height : 272))
            : line->positioned_box.height;
        if (containing_width <= 0) {
            containing_width = line->base_right - line->base_left;
        }
        /* A tooltip in a link or label: wait for its anchors like one in
           block flow. */
        if (context->sheet->has_anchor_rules
            && layout_anchor_should_defer(context, node, &style)) {
            return layout_anchor_defer(context, node, &style, parent,
                                       &line->positioned_box,
                                       line->x, line->y);
        }
        int ignored_bottom = line->y, static_x, static_y;
        layout_line_static_position(context, node, parent, line, &style,
                                    &static_x, &static_y);
        if (layout_defer_positioned_element(context, node, &style,
                &line->positioned_box, static_x, static_y, containing_width)) {
            LayoutPositionedHeightJob *job = &context->positioned_height_jobs[
                context->positioned_height_job_count - 1u];
            job->marked = job->inline_host && !style.has_left
                && !style.has_right;
            return !job->marked || layout_add_command(context->layout,
                (DrawCommand) {.type = DRAW_FILL_RECT, .x = static_x,
                               .y = static_y}) != NULL;
        }
        /* Absolutely positioned descendants do not advance the inline
           formatting cursor, but they still generate their box.  Keep the
           static-position origin at the current cursor while resolving
           percentages against the nearest retained positioned padding box. */
        LineInsetRange added = layout_line_inset_begin(context->layout);
        if (!layout_block(context, node, parent, static_x, static_y,
                          containing_width, containing_height, false,
                          &line->positioned_box, &ignored_bottom))
            return false;
        layout_line_inset_end(line, &style, added);
        return true;
    }
    if (document_node_is_tag(node, LXB_TAG_BR)) {
        /*
         * `clear` applies to a BR's forced break.  Merely flushing a normal
         * line leaves the cursor in a float exclusion band, so the next
         * row can continue beside the floats instead of below them.  A
         * clearing BR has no independently visible line box: finish any
         * preceding inline content, then advance directly to the matching
         * float bottom.
         */
        if (style.clear_mode != CLEAR_NONE) {
            if (line->line_height != 0 || line->line_height_fixed != 0
                || line->x != line->start_x) {
                layout_flush_line(line);
            }
            clear_line_floats(line, style.clear_mode);
            return true;
        }
        force_line_break(context, line, parent, node);
        return true;
    }
    if (document_node_is_tag(node, LXB_TAG_A)) {
        size_t href_length = 0;
        const char *href = document_attribute(node, "href", &href_length);
        if (href != NULL && href_length != 0) {
            link_url = href;
            link_url_length = href_length;
            link_node = node;
        }
    }
    bool input_control = document_node_is_tag(node, LXB_TAG_INPUT);
    bool textarea_control = document_node_is_tag(node, LXB_TAG_TEXTAREA);
    bool button_control = document_node_is_tag(node, LXB_TAG_BUTTON);
    bool select_control = document_node_is_tag(node, LXB_TAG_SELECT);
    bool label_control = document_node_is_tag(node, LXB_TAG_LABEL);
    size_t editable_length = 0;
    const char *editable_value = document_attribute(
        node, "contenteditable", &editable_length);
    bool editable_control = lxb_dom_element_has_attribute(
        lxb_dom_interface_element(node),
        (const lxb_char_t *) "contenteditable", 15)
        && !(editable_value != NULL && editable_length == 5
             && strncasecmp(editable_value, "false", 5) == 0);
    if (is_block_display(style.display)
        && style.float_mode == FLOAT_NONE) {
        /*
         * A block descendant splits its inline ancestor into anonymous
         * block fragments.  The inline box itself contributes no atomic
         * dimensions; place the descendant in the containing block's full
         * inline band and resume a fresh anonymous line after it.
         */
        int block_y = 0, block_bottom = 0;
        if (!layout_block_in_inline(context, node, parent, &style, line,
                                    &block_y, &block_bottom)) return false;
        if (line->split_first == NULL) line->split_first = node;
        line->split_last = node;
        add_block_child_fragments(line, node, block_y, block_bottom);
        line->line_height = 0;
        line->line_height_fixed = 0;
        update_float_bounds(line);
        line_cursor_set(line, line->start_x);
        layout_line_leave_painted(line);
        return true;
    }
    if (style.float_mode != FLOAT_NONE) {
        return layout_place_float(
            context, node, parent, &style, line,
            line->positioned_box.height, margin_fraction);
    }
    bool replaced_element = style.generated_image || document_node_is_tag(node, LXB_TAG_IMG)
        || document_node_is_tag(node, LXB_TAG_SVG)
        || document_node_is_tag(node, LXB_TAG_VIDEO)
        || document_node_is_tag(node, LXB_TAG_AUDIO)
        || document_node_is_tag(node, LXB_TAG_CANVAS)
        || document_node_is_tag(node, LXB_TAG_IFRAME);
    if (textarea_control) layout_textarea_used_style(node, &style);
    /* Button contents and a textarea's value form an atomic control face even
       when an author requests inline display; its vertical padding still
       belongs to the face, rather than ordinary non-replaced inline
       line-height. */
    if (textarea_control || (input_control
            ? inline_toggle_generates(context, node, &style)
            : (is_atomic_inline(style.display)
               || (button_control && style.display == DISPLAY_INLINE))
              && !editable_control && !replaced_element)) {
        int atomic_span_height = style_pixel_height(
            context->sheet, &style,
            line->base_right - line->base_left);
        if (atomic_span_height > 0) {
            if (!style.box_sizing_border_box) {
                atomic_span_height += style.padding.top
                    + style.padding.bottom + style.border.top
                    + style.border.bottom;
            }
            atomic_span_height += style.margin.top + style.margin.bottom;
        }
        if (atomic_span_height > 0
            && line->x == line->start_x && line->line_height == 0
            && line->line_height_fixed == 0) {
            int first_line_indent = line->first_line_indent;
            update_float_bounds_for_span(line, atomic_span_height);
            if (first_line_indent != 0) {
                line->start_x = layout_add_coordinate(
                    line->start_x, first_line_indent);
                line_cursor_set(line, line->start_x);
            }
        }
        /* Floats narrow the line, not the containing block the width
           refers to (CSS 2.1 10.3.9). */
        int available = line->base_right - line->base_left;
        int margins = style.margin.left + style.margin.right;
        int width, minimum = 0;
        bool explicit_width = style.has_width;
        if (style.width_max_content) {
            if (computed_style_width_min_content(&style)) {
                width = intrinsic_min_text_width_ignoring_own_width(
                    context, node, parent, available);
            } else {
                int limit = computed_style_width_max_content(&style)
                    ? LAYOUT_COORDINATE_LIMIT : available;
                width = intrinsic_text_width(context, node, parent, limit);
            }
            width += layout_own_margin_extra(context, node, parent, &style);
            if (width < margins) width = margins;
        } else if (style.has_width) {
            width = resolve_declared_length(
                context->sheet, style.width, style.width_percent, available);
            int edges = style.padding.left + style.padding.right
                        + style.border.left + style.border.right;
            if (!style.box_sizing_border_box) width += edges;
            width = constrain_border_box_width(
                context, node, parent, &style, available, width, NULL);
            width += margins;
        } else {
            /* A textarea is as wide as its columns, whatever is available. */
            int own = textarea_control
                ? layout_control_default_width(context, node, &style) : 0;
            if (own > 0) {
                width = layout_add_coordinate(margins, own);
            } else {
                intrinsic_text_widths(context, node, parent, available,
                                      &width, &minimum);
                int extra = layout_own_margin_extra(context, node, parent,
                                                    &style);
                width += extra;
                minimum += extra;
            }
            if (width < margins) width = margins;
            width = constrain_border_box_width(
                context, node, parent, &style, available,
                width - margins, NULL) + margins;
        }
        /* A specified inline size may overflow its containing line, and so
           may a textarea's own columns. Auto shrink-to-fit remains bounded
           by the available inline size. */
        if (!explicit_width && !textarea_control && width >= available)
            width = minimum < available ? available
                : layout_shrink_to_fit_limit(context, node, parent, &style,
                                             available);
        int fraction = margin_fraction;
        if (explicit_width && !style.width_max_content)
            fraction += layout_width_fraction(
                context->sheet, &style, style.width, style.width_percent,
                available, width);
        int spacing_fixed = atomic_inline_spacing_fixed(
            context, parent, line);
        if (line_wrap_before_atomic(line, parent, &spacing_fixed,
                line->box_fraction + fraction + (int64_t) width * 64)
            && atomic_span_height > 0)
            update_float_bounds_for_span(line, atomic_span_height);
        if (line->float_count != 0 && line->line_height == 0
            && line->line_height_fixed == 0 && !line->has_text_character
            && !line->never_wraps)
            line_drop_below_floats(line, width, fraction, atomic_span_height);
        int atomic_x = layout_fixed_ceil(
            layout_fixed_add(line_cursor_fixed(line), spacing_fixed));
        /* A wrapped atomic inline begins at the exact accumulated line
           boundary. Its retained integer box must round that boundary up,
           just as a block boundary does, rather than painting one pixel
           above the line when prior normal line heights were fractional. */
        int atomic_y = layout_fixed_ceil(line_y_fixed(line));
        int atomic_bottom = atomic_y;
        lxb_dom_node_t *saved_basis_node = context->percentage_basis_node;
        int saved_basis_width = context->percentage_basis_width;
        context->percentage_basis_node = node;
        context->percentage_basis_width = line->base_right - line->base_left;
        bool atomic_placed = layout_block(
            context, node, parent, atomic_x, atomic_y, width,
            line->containing_height, true,
            &line->positioned_box, &atomic_bottom);
        context->percentage_basis_node = saved_basis_node;
        context->percentage_basis_width = saved_basis_width;
        if (!atomic_placed) return false;
        const LayoutNodeBox *box = layout_box_for_node(context->layout, node);
        int atomic_height = atomic_bottom - line->y;
        if (atomic_height < 1) atomic_height = 1;
        size_t atomic_extra_link_start = context->layout->link_count;
        size_t atomic_extra_control_start = context->layout->control_count;
        if (link_node == node && link_url != NULL && link_url_length != 0) {
            DrawCommand region = {.x = atomic_x, .y = atomic_y,
                                  .width = width, .height = atomic_height};
            if (!layout_add_link(
                    context->layout, &region, SIZE_MAX,
                    link_url, link_url_length, link_node,
                    style.pointer_events_none)) return false;
        }
        if (button_control || select_control) {
            int control_x = box != NULL ? box->x : atomic_x;
            int control_y = box != NULL ? box->y : atomic_y;
            int control_width = box != NULL ? box->width : width;
            int control_height = box != NULL ? box->height : atomic_height;
            bool already_registered = false;
            for (size_t i = 0; i < context->layout->control_count; i++) {
                if (context->layout->controls[i].node == node) {
                    already_registered = true;
                    break;
                }
            }
            if (!already_registered
                && !layout_add_control(
                    context->layout, control_x, control_y,
                    control_width, control_height,
                    button_control ? CONTROL_BUTTON : CONTROL_SELECT,
                    node, style.pointer_events_none)) return false;
        }
        int atomic_advance_fixed = layout_single_text_advance_fixed(
            context, node, &style, width);
        int atomic_end = atomic_x;
        line->box_fraction = (int8_t) layout_carry_fraction(
            &atomic_end, line->box_fraction + fraction);
        line_cursor_set_fixed(
            line, layout_fixed_add(
                layout_fixed_from_integer(atomic_end),
                atomic_advance_fixed));
        line_height_include_fixed(
            line, layout_fixed_from_integer(atomic_height));
        line_record_atomic(
            line, node, &style, parent, line->y, atomic_height,
            atomic_block_baseline(context, node, &style, line->y,
                                  atomic_height),
            SIZE_MAX, atomic_extra_link_start, atomic_extra_control_start);
        line_note_atomic(line, parent);
        return true;
    }
    bool image_button = input_control && style.generated_image;
    if (image_button && !layout_image_button_drawn(context, node, &style)) {
        image_button = false;
        layout_note_unresolved_external_visual(
            context, node, style.generated_text,
            IMAGE_PRIORITY_KIND_BACKGROUND, PSEUDO_NONE);
    }
    if ((input_control && !image_button) || editable_control) {
        size_t inline_control_command_start = context->layout->count;
        size_t inline_control_link_start = context->layout->link_count;
        size_t inline_control_region_start = context->layout->control_count;
        size_t inline_control_box_start = context->layout->node_box_count;
        size_t type_length = 0;
        const char *input_type = input_control
            ? document_attribute(node, "type", &type_length) : NULL;
        ControlType input_control_type = input_control
            ? layout_input_control_type(node) : CONTROL_INPUT;
        if (layout_node_is_hidden_input(node)) return true;
        int available = line->right - line->start_x;
        int horizontal_edges = style.padding.left + style.padding.right
                               + style.border.left + style.border.right;
        int vertical_edges = style.padding.top + style.padding.bottom
                             + style.border.top + style.border.bottom;
        bool definite_width = style.has_width && !style.width_max_content;
        int default_width = layout_control_default_width(context, node, &style);
        if (default_width <= 0) default_width = 220;
        int specified_width = definite_width
            ? resolve_declared_length(context->sheet, style.width,
                                      style.width_percent, available)
            : default_width;
        /* A push button's auto width is its label plus its own padding
           and borders, like a <button> (HTML 15.5.15-17); the bounded
           character heuristic ignored both. */
        bool push_button = input_control
            && input_control_type == CONTROL_BUTTON && input_type != NULL
            && ((type_length == 6
                 && (strncasecmp(input_type, "submit", 6) == 0
                     || strncasecmp(input_type, "button", 6) == 0))
                || (type_length == 5
                    && (strncasecmp(input_type, "reset", 5) == 0
                        || strncasecmp(input_type, "image", 5) == 0)));
        if (push_button && !definite_width) {
            size_t label_length = 0;
            bool placeholder = false;
            const char *label = layout_control_value_text(
                node, true, CONTROL_BUTTON, &label_length, &placeholder);
            specified_width = layout_style_text_width(
                context, &style, label, label_length) + horizontal_edges;
        }
        int outer_width = definite_width && !style.box_sizing_border_box
                          ? specified_width + horizontal_edges
                          : specified_width;
        /* min-width/max-width apply to form controls like any other
           replaced box. */
        outer_width = constrain_border_box_width(
            context, node, parent, &style, available, outer_width, NULL);
        int maximum_outer_width = available - style.margin.left
                                  - style.margin.right;
        int minimum_outer_width = input_control_type == CONTROL_TOGGLE
            ? horizontal_edges + 18 : horizontal_edges;
        if (maximum_outer_width < minimum_outer_width) {
            maximum_outer_width = minimum_outer_width;
        }
        /* A field keeps its width in a narrower line, as browsers do; an
           editing host has none of its own. */
        if (editable_control && !definite_width && outer_width > maximum_outer_width) {
            outer_width = maximum_outer_width;
        }
        if (outer_width < minimum_outer_width) {
            outer_width = minimum_outer_width;
        }
        int content_width = outer_width - horizontal_edges;
        if (content_width < 1) content_width = 1;
        int specified_height = style_pixel_height(context->sheet, &style,
                                                  available);
        int outer_height = 0;
        if (specified_height > 0) {
            outer_height = style.box_sizing_border_box
                           ? specified_height
                           : specified_height + vertical_edges;
        } else if (editable_control) {
            outer_height = 64;
        } else if (input_control_type == CONTROL_TOGGLE) {
            outer_height = 18 + vertical_edges;
        } else if (input_control_type == CONTROL_RANGE) {
            outer_height = 20 + vertical_edges;
        } else if (push_button) {
            /* A push button's content box is one line of its label. An
               authored line-height is used as is; `normal` follows
               Chromium's control face (Arial, 1.15em, whole pixels) rather
               than the fallback face's own line gap: 21px for the default
               13.33px control font. */
            int text_height = style.line_height > 0
                ? layout_fixed_ceil(
                      inline_style_line_height_fixed(context, &style))
                : computed_style_font_size_fixed(&style) * 115 / 6400;
            if (text_height < 1) text_height = 7 * style.font_scale;
            outer_height = text_height + vertical_edges;
        } else {
            outer_height = layout_control_line_height(context, node, &style)
                + vertical_edges;
        }
        if (outer_height < vertical_edges + 1) {
            outer_height = vertical_edges + 1;
        }
        int content_height = outer_height - vertical_edges;
        int spacing_fixed = atomic_inline_spacing_fixed(
            context, parent, line);
        int advance = style.margin.left + outer_width + style.margin.right;
        (void) line_wrap_before_atomic(line, parent, &spacing_fixed,
                                       (int64_t) advance * 64);
        int control_start_x = layout_fixed_ceil(
            layout_fixed_add(line_cursor_fixed(line), spacing_fixed));
        int outer_x = control_start_x + style.margin.left;
        int outer_y = line->y + style.margin.top;
        int content_x = outer_x + style.border.left + style.padding.left;
        int content_y = outer_y + style.border.top + style.padding.top;
        bool special_input = false, parts = false;
        if (input_control
            && !layout_paint_special_input(
                context, node, &style, outer_x, outer_y,
                outer_width, outer_height, &special_input)) {
            return false;
        }
        if (!special_input) {
        if (!layout_decorate_atomic(context, node, &style, parent, outer_x,
                                    outer_y, outer_width, outer_height))
            return false;
        size_t value_length = 0;
        bool placeholder_value = false;
        if (input_control
            && !layout_paint_input_parts(
                context, node, &style, content_x, content_y, content_width,
                content_height, line->atomics != NULL
                    ? LAYOUT_TEXT_BASELINE_ALIGNED : 0, &parts)) return false;
        const char *value = parts ? NULL : layout_control_value_text(
            node, input_control, input_control_type, &value_length,
            &placeholder_value);
        if (value != NULL && value_length != 0) {
            if (value_length > UINT32_MAX) return false;
            int text_indent = 0;
            if (!style_length_resolve(
                    context->sheet, style.text_indent,
                    content_width, &text_indent)) {
                text_indent = 0;
            }
            DrawCommand text = {
                .type = DRAW_TEXT,
                .x = layout_add_coordinate(content_x, text_indent),
                .y = content_y
                     + (content_height - 7 * style.font_scale) / 2,
                .width = content_width,
                .height = 7 * style.font_scale,
                .text = value,
                .text_length = (uint32_t) value_length,
                /* The line moves the whole control to its baseline. */
                .radius = line->atomics != NULL ? LAYOUT_TEXT_BASELINE_ALIGNED : 0
            };
            size_t text_start = context->layout->count;
            if (layout_control_text_style(context, node, &style, placeholder_value, &text)
                && layout_add_command(context->layout, text) == NULL) return false;
            if (!layout_control_text_fit(context, node, &style, text_start,
                                         content_x, content_width))
                return false;
        }
        }
        ControlType control_type = input_control ? input_control_type
                                   : CONTROL_EDITABLE;
        if (!layout_add_control(context->layout, outer_x, outer_y,
                         outer_width, outer_height,
                         control_type, node,
                         style.pointer_events_none)) return false;
        /* Like inline replaced elements, inline form controls need a
           queryable box. */
        {
            int client_width = outer_width - style.border.left
                               - style.border.right;
            int client_height = outer_height - style.border.top
                                - style.border.bottom;
            if (client_width < 0) client_width = 0;
            if (client_height < 0) client_height = 0;
            if (!add_node_box(context->layout, node, outer_x, outer_y,
                              outer_width, outer_height,
                              client_width, client_height,
                              client_width, client_height,
                              style.padding.left + style.padding.right,
                              style.padding.top + style.padding.bottom,
                              false, false, 0, 0,
                              style.border.left, style.border.top, false,
                              false, false, true, layout_pointer_transparent(&style),
                              inline_control_command_start,
                              context->layout->count,
                              inline_control_command_start,
                              inline_control_command_start,
                              inline_control_link_start,
                              context->layout->link_count,
                              inline_control_region_start,
                              context->layout->control_count)) {
                return false;
            }
        }
        if (!apply_visual_range(
                context, node, inline_control_command_start,
                inline_control_link_start, inline_control_region_start,
                &style, false)) {
            return false;
        }
        line_cursor_set(line, control_start_x + advance);
        int line_height = style.margin.top + outer_height
                          + style.margin.bottom;
        line_height_include_fixed(
            line, layout_fixed_from_integer(line_height));
        /* Text fields and push buttons sit on their text's baseline;
           toggles, ranges and editing hosts on their bottom margin edge. */
        int control_baseline = line_height;
        if (input_control && input_control_type != CONTROL_TOGGLE
            && input_control_type != CONTROL_RANGE && !special_input) {
            control_baseline = atomic_control_baseline(
                context, &style,
                style.margin.top + style.border.top + style.padding.top,
                content_height);
            /* A colour field's swatch stands on the line. */
            if (parts && input_control_type == CONTROL_INPUT)
                control_baseline = style.margin.top + style.border.top
                    + style.padding.top + content_height - 4;
        }
        line_record_atomic(line, node, &style, parent, line->y,
                           line_height, control_baseline,
                           inline_control_command_start,
                           inline_control_link_start,
                           inline_control_region_start);
        inline_shift_relative(context, node, parent, &style, line,
                              inline_control_command_start,
                              inline_control_link_start,
                              inline_control_region_start,
                              inline_control_box_start);
        line_note_atomic(line, parent);
        return true;
    }
    if (style.generated_image || document_node_is_tag(node, LXB_TAG_IMG) || document_node_is_tag(node, LXB_TAG_SVG)
        || document_node_is_tag(node, LXB_TAG_VIDEO)
        || document_node_is_tag(node, LXB_TAG_AUDIO)
        || document_node_is_tag(node, LXB_TAG_CANVAS)
        || document_node_is_tag(node, LXB_TAG_IFRAME)) {
        LayoutReplacedInfo replaced;
        layout_replaced_info(context, node, &style, &replaced);
        bool canvas_element = replaced.canvas;
        bool audio_controls = replaced.audio_controls;
        bool declared_media_card = document_is_declared_video_card(
            context->document, node);
        size_t replaced_link_start = context->layout->link_count;
        size_t replaced_control_start = context->layout->control_count;
        size_t replaced_box_start = context->layout->node_box_count;
        const ImageResource *image = replaced.image;
        layout_replaced_note_unresolved(context, node, &style, &replaced);
        bool image_available = replaced.available;
        int width = replaced.natural_width;
        int height = replaced.natural_height;
        int horizontal_edges = style.padding.left + style.padding.right
                               + style.border.left + style.border.right;
        int vertical_edges = style.padding.top + style.padding.bottom
                             + style.border.top + style.border.bottom;
        int declared_width = html_dimension_attribute(node, "width");
        int declared_height = html_dimension_attribute(node, "height");
        int intrinsic_height = height;
        /* A zero dimension attribute is an explicit request for a degenerate
           replaced box, not an unknown size.  Spacer images such as
           <img src="s.gif" height="10" width="0"> paint nothing but still
           reserve their height on the line, and a
           zero-wide box could never show alt text, so both fallbacks below
           would silently swallow the spacing the author asked for. */
        bool zero_width_spacer = declared_width == 0
                                 && (style.has_height
                                     || declared_height > 0);
        /* Positive HTML dimensions already entered ComputedStyle as
           presentational hints before the author cascade. Reapplying them
           here made a later `img { height:auto }` ineffective and distorted
           responsive logos. The separate attribute read is retained only
           for the explicit zero-width spacer contract above. */
        bool declared_box = style.has_width && style.has_height;
        /* A size of zero is a size, for what has one: the box stays on the
           line and paints nothing. A missing picture shows its text. */
        size_t alt_length = 0;
        bool sized = image_available
            || !document_node_is_tag(node, LXB_TAG_IMG)
            || document_attribute(node, "alt", &alt_length) == NULL
            || alt_length == 0;
        bool zero_width = sized && layout_length_is_zero(
            context->sheet, style.has_width && !style.width_max_content,
            style.width, style.width_percent, line->right - line->start_x);
        bool zero_height = sized && layout_length_is_zero(
            context->sheet, style.has_height, style.height,
            style.height_percent, line->containing_height);
        if (!sized && declared_box) declared_box = style.width != 0
            && style.height != 0;
        int ratio_width = 0, ratio_height = 0;
        if (!image_available && !declared_box && !zero_width_spacer
            && layout_unloaded_image_ratio(
                   context->sheet, node, &style, &ratio_width, &ratio_height)) {
            /* Reserve the ratio box the loaded image will occupy, so the
               page does not reflow when it arrives and the alt text paints
               inside it on one clipped line. */
            width = ratio_width;
            height = ratio_height;
            declared_box = true;
        }
        if (!image_available && !declared_box && !zero_width_spacer
            && !document_node_is_tag(node, LXB_TAG_SVG)
            && !document_node_is_tag(node, LXB_TAG_VIDEO)
            && !document_node_is_tag(node, LXB_TAG_AUDIO)
            && !canvas_element
            && !document_node_is_tag(node, LXB_TAG_IFRAME)) {
            return flow_unboxed_image(context, line, node, &style,
                                      link_url, link_url_length, link_node);
        }
        /* The 300x150 video/iframe fallback is two independent default
           dimensions, not intrinsic media metadata or an aspect ratio. */
        bool fallback_dimensions = replaced.fallback_dimensions;
        bool styled_width = style.has_width;
        if (styled_width) {
            int styled_width = resolve_declared_length(
                context->sheet, style.width, style.width_percent,
                line->right - line->start_x);
            if (styled_width > 0) {
                int content_width = style.box_sizing_border_box
                                    ? styled_width - horizontal_edges
                                    : styled_width;
                if (content_width < 0) content_width = 0;
                if (width > 0 && !fallback_dimensions) {
                    height = style.aspect_width > 0
                             && style.aspect_height > 0
                        ? layout_scale_dimension(
                            style.aspect_height, content_width,
                            style.aspect_width)
                        : layout_scale_dimension(
                            height, content_width, width);
                }
                width = content_width;
            }
        }
        int styled_height = layout_block_style_resolved_height(
            context->sheet, &style, width, line->containing_height);
        if (styled_height > 0) {
            int content_height = style.box_sizing_border_box
                                 ? styled_height - vertical_edges
                                 : styled_height;
            if (content_height < 0) content_height = 0;
            if (!styled_width && height > 0 && !fallback_dimensions) {
                width = style.aspect_width > 0
                        && style.aspect_height > 0
                    ? layout_scale_dimension(
                        style.aspect_width, content_height,
                        style.aspect_height)
                    : layout_scale_dimension(
                        width, content_height, height);
            }
            height = content_height;
        } else if (!style.has_height && style.aspect_width > 0
                   && style.aspect_height > 0 && width > 0) {
            height = layout_scale_dimension(
                style.aspect_height, width, style.aspect_width);
        }
        if (style.max_height == STYLE_LENGTH_MIN_CONTENT
            && intrinsic_height > 0 && height > intrinsic_height) {
            height = intrinsic_height;
        }
        if (zero_width) {
            width = 0;
            if (!style.has_height && !fallback_dimensions) height = 0;
        }
        if (zero_height) {
            height = 0;
            if (!style.has_width && !fallback_dimensions) width = 0;
        }
        constrain_replaced_content_size(
            context, node, parent, &style,
            line->right - line->start_x, line->containing_height,
            style.has_width, style.has_height, !fallback_dimensions,
            &width, &height);
        if (((width <= 0 && !zero_width_spacer) || height <= 0)
            && !zero_width && !zero_height
            && (!sized || (replaced.natural_width <= 0 && !canvas_element))) {
            return flow_unboxed_image(context, line, node, &style,
                                      link_url, link_url_length, link_node);
        }
        /* A picture wider than its container overflows it. One wider than
           the page is fitted, so that it is seen without scrolling. */
        int maximum_content_width = line->right - line->start_x
            - horizontal_edges - style.margin.left - style.margin.right;
        if (maximum_content_width < 1) maximum_content_width = 1;
        if (width > maximum_content_width
            && !layout_replaced_overflows(node, &style, &replaced)
            && width + horizontal_edges > context->layout->width) {
            height = layout_scale_dimension(
                height, maximum_content_width, width);
            width = maximum_content_width;
        }
        int outer_width = width + horizontal_edges;
        int outer_height = height + vertical_edges;
        int advance = style.margin.left + outer_width + style.margin.right;
        int spacing_fixed = atomic_inline_spacing_fixed(
            context, parent, line);
        (void) line_wrap_before_atomic(line, parent, &spacing_fixed,
                                       (int64_t) advance * 64);
        bool painted = width > 0 && height > 0;
        size_t replaced_command_start = context->layout->count;
        int replaced_start_x = layout_fixed_ceil(
            layout_fixed_add(line_cursor_fixed(line), spacing_fixed));
        int outer_x = replaced_start_x + style.margin.left;
        int outer_y = line->y + style.margin.top;
        int content_x = outer_x + style.border.left + style.padding.left;
        int content_y = outer_y + style.border.top + style.padding.top;
        if (!layout_decorate_atomic(context, node, &style, parent, outer_x,
                                    outer_y, outer_width, outer_height))
            return false;
        size_t image_command = context->layout->count;
        bool fixed_image_slot = painted
            && layout_fixed_image_slot(node, &style, parent, 0);
        /* ratio_width is set only for an unloaded image boxed by its ratio. */
        bool ratio_image_slot = !fixed_image_slot && ratio_width > 0
            && layout_ratio_image_slot(node, &style, parent);
        if (!painted) {
            /* Only its borders are. */
        } else if (image_available || fixed_image_slot || ratio_image_slot) {
            int border_radius_code = stylesheet_border_radius_code(
                context->sheet, &style);
            DrawCommand command = {
                .type = DRAW_IMAGE, .x = content_x, .y = content_y,
                .width = width, .height = height,
                .image = image_available ? image : NULL,
                .text = fixed_image_slot || ratio_image_slot
                    ? (const char *) node : NULL,
                .font_family = ratio_image_slot ? LAYOUT_IMAGE_SLOT_RATIO : 0,
                .image_fit = style.object_fit,
                .scale = border_radius_code
            };
            draw_command_set_object_position(
                &command, style.object_position_x, style.object_position_y);
            layout_place_inline_svg(&command, &style);
            if (!layout_image_shadow(context, &style, &command)) return false;
            image_command = context->layout->count;
            DrawCommand *stored = layout_add_command(
                context->layout, command);
            if (stored == NULL
                || !layout_add_link(
                       context->layout, stored, image_command,
                       link_url, link_url_length, link_node,
                       style.pointer_events_none)) {
                return false;
            }
            image_command = (size_t) (
                stored - context->layout->commands);
            if (!image_available && !layout_add_replaced_alt_text(
                    context, node, &style, content_x, content_y, width, height))
                return false;
        } else if (!canvas_element && !layout_add_replaced_alt_text(
                       context, node, &style, content_x, content_y,
                       width, height)) {
            return false;
        }
        if (audio_controls && painted
            && !layout_paint_audio_control(
                context, &style, outer_x, outer_y,
                outer_width, outer_height)) return false;
        bool opens_player = painted
            && (layout_video_opens_player(node) || declared_media_card);
        if (opens_player
            && !layout_paint_video_control(
                context, node, outer_x, outer_y,
                outer_width, outer_height)) {
            return false;
        }
        /* Page media is a single native-player activation target. It uses
           the existing retained control map so d-pad focus and pointer taps
           share the same DOM activation/cancellation path as buttons. */
        if (painted && (opens_player || audio_controls || image_button
             || document_node_is_tag(node, LXB_TAG_IFRAME))
            && !layout_add_control(
                   context->layout, outer_x, outer_y,
                   outer_width, outer_height,
                   document_node_is_tag(node, LXB_TAG_IFRAME)
                       ? CONTROL_FRAME : CONTROL_BUTTON,
                   node, style.pointer_events_none)) {
            return false;
        }
        if (!opens_player && document_node_is_tag(node, LXB_TAG_VIDEO)) {
            DrawCommand box = {.x = outer_x, .y = outer_y,
                               .width = outer_width, .height = outer_height};
            if (!layout_add_link(context->layout, &box, SIZE_MAX, link_url,
                                 link_url_length, link_node,
                                 style.pointer_events_none)) return false;
        }
        /* Inline replaced elements need a queryable box: page scripts
           (lazy-image loaders, IntersectionObserver clients) read their
           geometry, which only block layout used to register. */
        DrawCommand outline;
        if (layout_outline_command(&style, outer_x, outer_y, outer_width,
                                   outer_height,
                                   stylesheet_border_radius_code(
                                       context->sheet, &style), &outline)
            && layout_add_command(context->layout, outline) == NULL)
            return false;
        if (!layout_add_picture_box(context, node, &style, outer_x, outer_y,
                                    outer_width, outer_height,
                                    replaced_command_start, image_command,
                                    painted && (image_available
                                        || fixed_image_slot
                                        || ratio_image_slot),
                                    replaced_link_start,
                                    replaced_control_start)) return false;
        line_cursor_set(line, replaced_start_x + advance);
        int line_height = style.margin.top + outer_height + style.margin.bottom;
        line_height_include_fixed(
            line, layout_fixed_from_integer(line_height));
        /* A replaced box's baseline is its bottom margin edge. */
        line_record_atomic(line, node, &style, parent, line->y, line_height,
                           line_height, replaced_command_start,
                           replaced_link_start, replaced_control_start);
        if (!apply_visual_range(
                context, node, replaced_command_start, replaced_link_start,
                replaced_control_start, &style, false)) return false;
        if (style.has_transform)
            layout_apply_box_transform(
                context, node, &style, outer_x, outer_y, outer_width,
                outer_height, replaced_command_start, replaced_link_start,
                replaced_control_start, replaced_box_start);
        inline_shift_relative(context, node, parent, &style, line,
                              replaced_command_start, replaced_link_start,
                              replaced_control_start, replaced_box_start);
        line_note_atomic(line, parent);
        return true;
    }
    const ImageResource *mask = style.mask_image != NULL
        ? images_find_mask_source(
            context->images, node, style.mask_image, PSEUDO_NONE)
        : images_find_mask_node(context->images, node);
    if (style.mask_image != NULL && style.mask_image[0] != '\0'
        && !image_resource_available(mask)) {
        layout_size_mask_visual(context, layout_note_unresolved_external_visual(
            context, node, style.mask_image, IMAGE_PRIORITY_KIND_MASK,
            PSEUDO_NONE), &style);
    }
    if (image_resource_available(mask)) {
        int width = style.has_width && !style.width_max_content
                    ? resolve_declared_length(
                        context->sheet, style.width, style.width_percent,
                        line->right - line->start_x)
                    : image_resource_intrinsic_width(mask);
        int height = style_pixel_height(context->sheet, &style,
                                        line->right - line->start_x);
        if (height <= 0) height = image_resource_intrinsic_height(mask);
        int minimum_width = style_minimum_width(
            context->sheet, &style, line->right - line->start_x);
        if (width < minimum_width) width = minimum_width;
        int minimum_height = 0;
        if (!style.min_height_percent
            && resolve_computed_length(
                context->sheet, style.min_height, false,
                line->right - line->start_x, &minimum_height)
            && height < minimum_height) {
            height = minimum_height;
        }
        if (width <= 0 || height <= 0) return true;
        int spacing_fixed = atomic_inline_spacing_fixed(
            context, parent, line);
        (void) line_wrap_before_atomic(line, parent, &spacing_fixed,
                                       (int64_t) width * 64);
        int mask_x = layout_fixed_ceil(
            layout_fixed_add(line_cursor_fixed(line), spacing_fixed));
        size_t pseudo_insertion_index = context->layout->count;
        size_t mask_link_start = context->layout->link_count;
        int border_radius_code = stylesheet_border_radius_code(
            context->sheet, &style);
        DrawCommand command = {.type = DRAW_IMAGE, .x = mask_x,
                               .y = line->y, .width = width, .height = height,
                               .color = style.has_background
                                        ? style.background : style.color,
                               .image = mask,
                               .scale = border_radius_code,
                               .opacity_scale = alpha_opacity_scale(
                                   style.has_background
                                   ? style.background_alpha
                                   : style.color_alpha)};
        layout_mask_background_gradient(context, &style, &command);
        DrawCommand *stored = layout_add_command(context->layout, command);
        if (stored == NULL
            || !layout_add_link(
                   context->layout, stored, pseudo_insertion_index,
                   link_url, link_url_length, link_node,
                   style.pointer_events_none)) return false;
        if (!paint_pseudo(context, node, &style, PSEUDO_BEFORE,
                          command.x, command.y, command.width, command.height,
                          pseudo_insertion_index, 0, &line->positioned_box)
            || !paint_pseudo(context, node, &style, PSEUDO_AFTER,
                             command.x, command.y, command.width,
                             command.height, SIZE_MAX, 0,
                             &line->positioned_box)) return false;
        line_cursor_set(line, mask_x + width);
        line_height_include_fixed(
            line, layout_fixed_from_integer(height));
        inline_shift_relative(context, node, parent, &style, line,
                              pseudo_insertion_index, mask_link_start,
                              context->layout->control_count,
                              context->layout->node_box_count);
        line_note_atomic(line, parent);
        return true;
    }
    int pseudo_reference_width = line->right - line->start_x;
    size_t aligned_inline_commands = context->layout->count;
    size_t aligned_inline_links = context->layout->link_count;
    size_t aligned_inline_controls = context->layout->control_count;
    size_t aligned_inline_boxes = context->layout->node_box_count;
    size_t aligned_inline_atomics = line->atomics == NULL ? 0 : line->atomics->count;
    int aligned_inline_y = line->y;
    uint8_t aligned_inline_relative = line->relative_count;
    GeneratedPseudoFlow inline_before = generated_pseudo_flow(
        context, node, &style, PSEUDO_BEFORE,
        pseudo_reference_width, 0);
    GeneratedPseudoFlow inline_after = generated_pseudo_flow(
        context, node, &style, PSEUDO_AFTER,
        pseudo_reference_width, 0);
    if (!flow_generated_block_pseudo(context, node, &style, PSEUDO_BEFORE,
                                     line, &inline_before)) {
        return false;
    }
    int control_x = line->x;
    int control_y = line->y;
    size_t inline_command_start = context->layout->count;
    size_t inline_link_start = context->layout->link_count;
    size_t inline_control_start = context->layout->control_count;
    /* Inline boxes contribute their horizontal margin/border/padding around
       their content (nav pills and tab rows render unseparated otherwise).
       Vertical edges stay out of inline
       line-height per CSS. */
    int inline_left_edges = style.margin.left + style.border.left
                            + style.padding.left;
    int inline_right_edges = style.padding.right + style.border.right
                             + style.margin.right;
    /* An inline nowrap box establishes one unbreakable group.  Measuring
       only each descendant text node lets the first word enter the current
       line and strands the rest beyond its right edge.  Preflight the
       bounded intrinsic width while the group can still move as a unit. */
    bool word_group = false;
    if (style.white_space_mode == WHITE_SPACE_NORMAL
        && line_cursor_fixed(line) != layout_fixed_from_integer(line->start_x)) {
        lxb_dom_node_t *first = document_flat_first_child(node);
        if (first != NULL && document_flat_next_sibling(first) != NULL) {
            InlineWordProbe probe = {0};
            word_group = inline_single_word(context, node, &style, 0u, &probe)
                && probe.state != 0u;
        }
    }
    if (((style.white_space_mode == WHITE_SPACE_NOWRAP
          || style.white_space_mode == WHITE_SPACE_PRE) || word_group)
        && parent->white_space_mode != WHITE_SPACE_NOWRAP
        && parent->white_space_mode != WHITE_SPACE_PRE
        && (word_group || line->float_count != 0
            || line_cursor_fixed(line)
                   != layout_fixed_from_integer(line->start_x))
        && (word_group || inline_nowrap_boundary_can_wrap(line))) {
        int line_width = line->right - line->start_x;
        int group_width = intrinsic_text_width(
            context, node, parent, word_group || line->float_count == 0
                ? line_width : line->base_right - line->base_left);
        int spacing_fixed = atomic_inline_spacing_fixed(
            context, parent, line);
        if (group_width > 0 && !word_group)
            group_width = layout_add_coordinate(
                group_width,
                unwrapped_joined_width(context, line, node, parent));
        if (group_width > 0 && (!word_group || group_width <= line_width)
            && (int64_t) line_cursor_fixed(line) + spacing_fixed
                       + (int64_t) group_width * 64
                   > (int64_t) line->right * 64) {
            /* Only what stands before the first line break inside has to
               fit. */
            int first = word_group ? -1 : layout_intrinsic_first_line(
                context, node, &style, line_width);
            if (first < 0) first = group_width;
            if ((int64_t) line_cursor_fixed(line) + spacing_fixed
                       + (int64_t) first * 64
                   > (int64_t) line->right * 64) {
                if (line_cursor_fixed(line)
                        != layout_fixed_from_integer(line->start_x))
                    wrap_line(line);
                if (!word_group && line->float_count != 0)
                    line_drop_below_floats(line, first, 0, 0);
            }
        }
    }
    InlineCssomOpenBox cssom_inline = {
        .parent = line->cssom_open, .node = node, .outer_style = parent,
        .start_x = line->x + style.margin.left,
        .height = layout_fixed_ceil(computed_style_font_size_fixed(&style)),
        .top_edge = style.padding.top + style.border.top,
        .left_edge = style.padding.left + style.border.left,
        .right_margin = style.margin.right,
        .right_edge = style.border.right + style.padding.right,
        .open_command = context->layout->count,
        .text_generation = line->text_generation,
        .left_margin = style.margin.left,
        .left_advance = inline_left_edges,
        .spaced = line->pending_space
    };
    inline_box_strut(context, &style, parent, &cssom_inline);
    inline_cssom_content_area(context, line, &style, &cssom_inline);
    cssom_inline.height += style.padding.top + style.padding.bottom
        + style.border.top + style.border.bottom;
    line_open_boxes_lead(line, inline_left_edges);
    line->cssom_open = &cssom_inline;
    if (style.box_decoration_clone) line_clone_edges(line, false);
    lxb_dom_node_t *outer_host = line->positioned_box.inline_host;
    if (style.relative_position || style.sticky_position)
        line->positioned_box.inline_host = node;
    if (inline_left_edges != 0) {
        line_cursor_set(line, line->x + inline_left_edges);
    }
    /* An inline box paints its background behind its content area plus
       padding, one rectangle per line fragment (CSS 2.1 / Backgrounds 3):
       MDN's `code` spans and highlighted links. A placeholder reserved
       before the content keeps the first fragment's paint order without an
       insertion; later fragments are inserted before their line's text. */
    size_t inline_background_index = SIZE_MAX;
    const lxb_dom_node_t *outer_split = line->split_first;
    line->split_first = NULL;
    if (((style.has_background && style.background_alpha != 0)
         || inline_has_border(&style) || inline_has_background_image(&style)
         || stylesheet_box_shadow_count(context->sheet, &style) != 0)
        && !select_control && !button_control && !input_control
        && !textarea_control && !editable_control) {
        DrawCommand placeholder = {
            .type = DRAW_FILL_RECT, .x = line->x, .y = line->y,
            .width = 0, .height = 0, .color = style.background,
            .opacity_scale = 0
        };
        inline_background_index = context->layout->count;
        if (layout_add_command(context->layout, placeholder) == NULL)
            return cssom_box_abandon(line, &cssom_inline);
    }
    cssom_inline.command_start = context->layout->count;
    /* Generated inline content belongs inside the originating inline's
       left padding/border and background, just like its real children. */
    if (!inline_before.active
        && !flow_generated_inline_pseudo(
            context, node, &style, PSEUDO_BEFORE, line, link_url,
            link_url_length, link_node, NULL)) {
        return cssom_box_abandon(line, &cssom_inline);
    }
    if (select_control) {
        lxb_dom_node_t *option = document_selected_option(node);
        if (option != NULL
            && !flow_inline(context, option, &style, line,
                            link_url, link_url_length, link_node))
            return cssom_box_abandon(line, &cssom_inline);
    } else if (document_node_is_tag(node, LXB_TAG_RUBY)) {
        if (!flow_ruby(context, node, &style, line, link_url,
                       link_url_length, link_node))
            return cssom_box_abandon(line, &cssom_inline);
    } else {
        for (lxb_dom_node_t *child = document_flat_first_child(node);
             child != NULL; child = document_flat_next_sibling(child)) {
            if (!flow_inline(context, child, &style, line,
                             link_url, link_url_length, link_node))
                return cssom_box_abandon(line, &cssom_inline);
        }
    }
    if (!inline_after.active
        && !flow_generated_inline_pseudo(
            context, node, &style, PSEUDO_AFTER, line, link_url,
            link_url_length, link_node, NULL)) {
        return cssom_box_abandon(line, &cssom_inline);
    }
    if (!flow_generated_block_pseudo(context, node, &style, PSEUDO_AFTER,
                                     line, &inline_after)) {
        return cssom_box_abandon(line, &cssom_inline);
    }
    if (inline_right_edges != 0)
        line_cursor_set(line, line->x + inline_right_edges);
    /* An empty inline box with horizontal padding, borders or (outside
       quirks mode) margins still makes a line (CSS 2.1 9.4.2). */
    if (context->layout->count == cssom_inline.command_start
        && line->y == control_y && line->line_height == 0
        && line->line_height_fixed == 0
        && (style.padding.left != 0 || style.padding.right != 0
            || style.border.left != 0 || style.border.right != 0
            || ((style.margin.left != 0 || style.margin.right != 0)
                && node->owner_document->compat_mode
                       != LXB_DOM_DOCUMENT_CMODE_QUIRKS)))
        line_height_include_fixed(
            line, inline_style_line_height_fixed(context, &style));
    seal_inline_fragment(line, &cssom_inline, true, 0);
    line->cssom_open = cssom_inline.parent;
    if (style.box_decoration_clone) line_clone_edges(line, false);
    line->positioned_box.inline_host = outer_host;
    /* A word may break where a <wbr> is, as at an atomic box. */
    if (document_node_is_tag(node, LXB_TAG_WBR)) line->previous_atomic = true;
    size_t bg_added = 0;
    if (inline_background_index != SIZE_MAX) {
        size_t bg_before = context->layout->count;
        if (!paint_inline_background(
                context, line, node, PSEUDO_NONE, &style,
                inline_background_index,
                line->y != control_y || !inline_border_uniform(&style),
                cssom_inline.start_x, line->x - style.margin.right
                    - cssom_inline.start_x)) {
            return false;
        }
        if (inline_background_index >= line->command_start
            && context->layout->count > bg_before) {
            bg_added = context->layout->count - bg_before;
        }
    }
    if (style.relative_position && !paint_inline_positioned_pseudos(
            context, node, &style, line, cssom_inline.command_start,
            cssom_inline.start_x, control_y)) return false;
    if (outer_split != NULL) line->split_first = outer_split;
    bool inline_box_visual =
        style.border.top > 0 || style.border.right > 0
        || style.border.bottom > 0 || style.border.left > 0
        || (computed_style_outline_width(&style) != 0
            && computed_style_outline_style(&style)
                   != STYLE_OUTLINE_NONE);
    bool rtl_fragment = computed_style_direction_rtl(&style)
                        && !computed_style_direction_rtl(parent)
                        && line->y == control_y;
    if (rtl_fragment
        && !coalesce_rtl_text_fragment(
            context, inline_command_start, inline_link_start)) {
        return false;
    }
    if (inline_box_visual && line->y == control_y) {
        if (inline_has_border(&style)
            && (line->line_height != 0 || line->line_height_fixed != 0
                || line->has_text_character)) {
            line_height_include_fixed(
                line, inline_style_line_height_fixed(context, &style));
        }
        int fragment_x = cssom_inline.start_x;
        int fragment_width = line->x - style.margin.right - fragment_x;
        size_t insertion = inline_background_index == SIZE_MAX
            ? inline_command_start : inline_background_index + 1u + bg_added;
        size_t before = context->layout->count;
        if (!paint_inline_strokes(
                context, &style, fragment_x, control_y,
                fragment_width, insertion)) {
            return false;
        }
        line_inset_inserted(line, insertion, context->layout->count - before);
    }
    if (rtl_fragment) {
        int left_fixed = layout_fixed_from_integer(control_x);
        int right_fixed = line_cursor_fixed(line);
        for (size_t i = inline_command_start;
             i < context->layout->count; i++) {
            DrawCommand *command = &context->layout->commands[i];
            if (command->type == DRAW_TEXT) {
                int old_x_fixed = draw_command_text_x_fixed(command);
                draw_command_set_text_x_fixed(
                    command,
                    layout_fixed_add(
                        left_fixed,
                        layout_fixed_subtract(
                            layout_fixed_subtract(right_fixed, old_x_fixed),
                            layout_fixed_from_integer(command->width))));
                layout_bidi_rebase_command(
                    context->layout, i, old_x_fixed);
            } else {
                command->x = layout_add_coordinate(
                    control_x,
                    layout_fixed_ceil(right_fixed)
                        - command->x - command->width);
            }
        }
        int right = layout_fixed_ceil(right_fixed);
        for (size_t i = inline_link_start;
             i < context->layout->link_count; i++) {
            LinkRegion *link = &context->layout->links[i];
            link->x = layout_add_coordinate(
                control_x, right - link->x - link->width);
        }
    }
    if (button_control || select_control || label_control) {
        int width = line->x - control_x;
        int height = line->line_height;
        if (width < 12) width = 12;
        if (height < 12) height = 12;
        if (!layout_add_control(context->layout, control_x, control_y, width, height,
                         select_control ? CONTROL_SELECT : CONTROL_BUTTON,
                         node, style.pointer_events_none)) return false;
    }
    size_t id_length = 0;
    const char *id = document_attribute(node, "id", &id_length);
    size_t name_length = 0;
    bool named_anchor = node->local_name == LXB_TAG_A
        && document_attribute(node, "name", &name_length) != NULL && name_length != 0;
    bool css_anchor = style.has_anchor_name != 0u;
    if (((id != NULL && id_length != 0) || named_anchor || css_anchor)
        && line->y == control_y) {
        int box_x = control_x + style.margin.left;
        int box_width = line->x - control_x
                        - style.margin.left - style.margin.right;
        int box_y = control_y, box_height = line->line_height;
        if (box_width > 0) {
            /* The box script reads is the painted one (seal_inline_fragment),
               not the line around it. */
            box_width -= cssom_inline.start_x - box_x;
            box_x = cssom_inline.start_x;
            box_y = layout_subtract_coordinate(control_y, cssom_inline.top_edge);
            box_height = cssom_inline.height;
        }
        if (box_width < 0) box_width = 0;
        if (!add_node_box(
                context->layout, node, box_x, box_y,
                box_width, box_height,
                box_width, box_height,
                box_width, box_height,
                style.padding.left + style.padding.right,
                style.padding.top + style.padding.bottom,
                false, false, 0, 0, 0, 0, false, false, 0, true,
                layout_pointer_transparent(&style),
                inline_command_start, context->layout->count,
                inline_command_start, context->layout->count,
                inline_link_start, context->layout->link_count,
                inline_control_start,
                context->layout->control_count)) {
            return false;
        }
        LayoutNodeBox *box = &context->layout->node_boxes[
            context->layout->node_box_count - 1u];
        if (box->node == node) box->pointer_order_low = box_width > 0;
        if (css_anchor) {
            layout_anchor_register_node(context, node, false);
        }
    }
    /* An inline element's alignment applies to its complete fragment,
       including generated children. Treat a single-line text-only fragment
       as one baseline group; nested atomic boxes and wrapped fragments keep
       their own existing alignment records. No pseudo inherits a property
       that CSS does not inherit. */
    if (style.vertical_align != VERTICAL_BASELINE
        && line->y == aligned_inline_y && !inline_before.active && !inline_after.active
        && line->atomics != NULL && line->atomics->count == aligned_inline_atomics
        && aligned_inline_atomics < LINE_ATOMIC_LIMIT
        && context->layout->count > aligned_inline_commands) {
        int height = layout_fixed_ceil(inline_style_line_height_fixed(context, &style));
        const FontFace *face = font_context_face_at_weight(
            context->fonts, context->web_fonts, style.font_family,
            style.font_italic, style_uses_bold_face(&style), computed_style_font_weight(&style));
        int baseline = font_line_baseline_at_size(
            face, computed_style_font_size_fixed(&style), height);
        if (baseline < 0) baseline = height * 3 / 4;
        /* The fragment is as high as its text and its children's together,
           but `middle` is that of its own line. */
        int above = baseline, below = height - baseline;
        for (size_t i = aligned_inline_commands; i < context->layout->count; i++) {
            const DrawCommand *command = &context->layout->commands[i];
            int child = line_text_baseline(context->layout, command);
            if (child < 0 || draw_command_text_baseline_aligned(command)
                || (command->radius & LAYOUT_TEXT_ZERO_LINE_HEIGHT) != 0)
                continue;
            if (child > above) above = child;
            if (command->height - child > below)
                below = command->height - child;
        }
        int middle = above - baseline + height / 2 - (above + below) / 2;
        baseline = above;
        height = above + below;
        /* Backwards, so a box moves with the text it was painted around.
           The fragment then aligns as a whole: its boxes no longer align to
           the line by themselves. */
        int text_dy = 0;
        for (size_t i = context->layout->count; i-- > aligned_inline_commands;) {
            DrawCommand *command = &context->layout->commands[i];
            int child_baseline = line_text_baseline(context->layout, command);
            if (child_baseline >= 0 && !draw_command_text_baseline_aligned(command)) {
                int y = layout_add_coordinate(aligned_inline_y,
                    baseline - child_baseline + line_relative_offset(line, i));
                text_dy = layout_subtract_coordinate(y, command->y);
                command->y = y;
            } else if (command->z_index == LAYOUT_INLINE_FOLLOWER) {
                command->z_index = 0;
                command->y = layout_add_coordinate(command->y, text_dy);
            } else if (command_is_inline_box(command)) {
                command->y = layout_add_coordinate(command->y, text_dy);
                command->font_size = 0;
                command->text_length = 0;
                if (command->type == DRAW_FILL_RECT && command->width == 0
                    && command->height == 0 && command->scale > 0) {
                    size_t followers = (size_t) command->scale;
                    command->scale = 0;
                    for (size_t f = 1u; f <= followers
                         && i + f < context->layout->count; f++) {
                        context->layout->commands[i + f].y =
                            layout_add_coordinate(
                                context->layout->commands[i + f].y, text_dy);
                    }
                }
            }
        }
        for (size_t i = aligned_inline_links; i < context->layout->link_count; i++) {
            LinkRegion *link = &context->layout->links[i];
            if (link->transient_command)
                link->y = context->layout->commands[
                    (size_t) (-(int64_t) link->z_index - 1)].y;
        }
        /* The fragment now moves as one: its children's offsets are used. */
        line->relative_count = aligned_inline_relative;
        line_record_atomic(line, node, &style, parent, aligned_inline_y, height,
            baseline, aligned_inline_commands, aligned_inline_links, aligned_inline_controls);
        if (style.vertical_align == VERTICAL_MIDDLE
            && line->atomics->count > aligned_inline_atomics)
            line->atomics->entries[aligned_inline_atomics].baseline += middle;
    }
    if ((style.opacity < 255 || style.has_filter
         || layout_paint_spans_box(context, &style))
        && !apply_visual_range(context, node, aligned_inline_commands,
                               aligned_inline_links, aligned_inline_controls,
                               &style, false)) return false;
    inline_shift_relative(context, node, parent, &style, line,
                          aligned_inline_commands, aligned_inline_links,
                          aligned_inline_controls, aligned_inline_boxes);
    return true;
}
