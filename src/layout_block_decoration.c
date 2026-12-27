/* Block decorations: the paint-command emission phase that runs before a
   block's children are laid out, and the back-patch phase that resizes those
   same commands once the border-box height is known. The two halves
   communicate through LayoutBlockPaintPlan. Split out of layout_block.c. */

#include "clip_shape.h"
#include "layout_block_internal.h"

#include <math.h>
#include <stdio.h>
#include "tilefinch_compiler.h"

/* Turns the fill of a dashed or dotted border side into a stroke as thick
   as the side, which the rasterizer breaks up along its longer way. */
void layout_border_broken_line(DrawCommand *side, unsigned line, int thickness)
{
    if (line != STYLE_BORDER_DASHED && line != STYLE_BORDER_DOTTED) return;
    side->type = DRAW_STROKE_RECT;
    side->scale = thickness;
    side->image_fit = line == STYLE_BORDER_DASHED
        ? LAYOUT_STROKE_DASHED : LAYOUT_STROKE_DOTTED;
}

bool layout_outline_command(const ComputedStyle *style, int x, int y,
                            int width, int height, int border_radius_code,
                            DrawCommand *outline)
{
    int thickness = (int) computed_style_outline_width(style);
    unsigned line = computed_style_outline_style(style);
    if (thickness == 0 || line == STYLE_OUTLINE_NONE || height <= 0)
        return false;
    bool current = (style->outline_state & STYLE_OUTLINE_CURRENT_COLOR) != 0;
    int outset = computed_style_outline_offset(style) + thickness;
    *outline = (DrawCommand) {
        .type = DRAW_STROKE_RECT, .x = x - outset, .y = y - outset,
        .width = width + 2 * outset, .height = height + 2 * outset,
        .color = current ? style->color : style->outline_color,
        .scale = thickness,
        .radius = style_border_radius_adjust(border_radius_code, outset),
        .opacity_scale = alpha_opacity_scale(
            current ? style->color_alpha : style->outline_alpha),
        .image_fit = line == STYLE_OUTLINE_DASHED ? LAYOUT_STROKE_DASHED
            : line == STYLE_OUTLINE_DOTTED ? LAYOUT_STROKE_DOTTED
                                           : LAYOUT_STROKE_SOLID
    };
    return outline->width > 0 && outline->height > 0;
}

/* The corners of a shadow grown by `spread`. */
static int layout_shadow_radius(int code, int spread, int width)
{
    if (code == 0 || spread == 0) return code;
    return style_border_radius_is_plain(code)
        ? style_border_radius_adjust(code, spread)
        : style_border_radius_outset(code, spread, width, width);
}

#define LAYOUT_BACKDROP_FILTER_COMMAND_LIMIT 4u

/* Where a box lies seen from the corner of `command`. */
static LayoutGradientTile layout_gradient_tile_around(
    const DrawCommand *command, int x, int y, int width, int height)
{
    return (LayoutGradientTile) {x - command->x, y - command->y, width,
                                 height, 0, 0, 0};
}

/* Paints the straight sides of a border with its border-image gradient. */
static TILEFINCH_OUT_OF_LINE void layout_border_image(
    LayoutContext *context, const ComputedStyle *style, DrawCommand *sides,
    size_t count, int x, int y, int width, int height)
{
    const StylePaintStack *paint = stylesheet_paint_stack(
        context->sheet, computed_style_paint_stack_id(style));
    if (paint == NULL || paint->border_image.stop_count == 0) return;
    for (size_t i = 0; i < count; i++) {
        DrawCommand *side = &sides[i];
        if (side->type != DRAW_FILL_RECT || side->image_fit != 0
            || side->font_size != 0 || side->width <= 0 || side->height <= 0)
            continue;
        side->opacity_scale = 256u;
        layout_set_command_gradient(
            context->layout, side, &paint->border_image,
            layout_gradient_tile_around(side, x, y, width, height),
            layout_current_color(style));
        if (side->opacity_scale == 0) side->opacity_scale = UINT16_MAX;
    }
}

/* The loaded picture of the element's border, or NULL. */
static __attribute__((noinline)) const ImageResource *layout_border_picture(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const StyleBorderPicture **border)
{
    const StylePaintStack *paint = stylesheet_paint_stack(
        context->sheet, computed_style_paint_stack_id(style));
    if (paint == NULL || paint->border_picture == NULL || node == NULL)
        return NULL;
    *border = paint->border_picture;
    if (context->reuse != NULL) context->reuse->pictures_as_content = true;
    const ImageResource *picture = images_find_background_source(
        context->images, node, (*border)->image, PSEUDO_MARKER);
    if (image_resource_available(picture)
        && image_resource_intrinsic_width(picture) > 0
        && image_resource_intrinsic_height(picture) > 0) return picture;
    layout_note_unresolved_external_visual(
        context, node, (*border)->image, IMAGE_PRIORITY_KIND_BACKGROUND,
        PSEUDO_MARKER);
    return NULL;
}

/* One axis of a part of a border picture: `size` pixels of the picture that
   fill `room` in `count` tiles of `tile` pixels, `step` apart from `first`
   on. */
typedef struct {
    float source, size, start, room;
    float tile, first, step;
    int count;
} BorderPictureAxis;

static void border_picture_tiles(BorderPictureAxis *axis, unsigned fill,
                                 float scale)
{
    enum { TILE_LIMIT = 256 };
    float tile = axis->size * scale, fits = axis->room / tile;
    axis->tile = axis->step = axis->room;
    axis->first = 0.0f;
    axis->count = 1;
    /* Tiles this fine look like the stretched picture. */
    if (fill == STYLE_BORDER_PICTURE_STRETCH || !(tile > 0.0f)
        || fits > (float) TILE_LIMIT) return;
    if (fill == STYLE_BORDER_PICTURE_ROUND) {
        axis->count = fits < 1.5f ? 1 : (int) (fits + 0.5f);
        axis->tile = axis->step = axis->room / (float) axis->count;
        return;
    }
    axis->tile = axis->step = tile;
    if (fill == STYLE_BORDER_PICTURE_SPACE) {
        axis->count = (int) (fits + 0.001f);
        float gap = (axis->room - (float) axis->count * tile)
            / (float) (axis->count + 1);
        axis->first = gap;
        axis->step = tile + gap;
        return;
    }
    /* One tile in the middle, and more to either side as far as they show. */
    int beside = (int) ceilf((fits - 1.0f) / 2.0f);
    if (beside < 0) beside = 0;
    axis->count = 2 * beside + 1;
    axis->first = (axis->room - tile) / 2.0f - (float) beside * tile;
}

/* The place on one axis of tile `at`, cut to its part, and of the whole
   picture around it. */
static bool border_picture_place(const BorderPictureAxis *axis, int at,
                                 int whole, int *from, int *extent,
                                 int *offset, int *picture)
{
    float place = axis->start + axis->first + (float) at * axis->step;
    int start = (int) floorf(place + 0.5f);
    int end = (int) floorf(place + axis->tile + 0.5f);
    int low = (int) floorf(axis->start + 0.5f);
    int high = (int) floorf(axis->start + axis->room + 0.5f);
    /* Whole pixels, so that a tile shows nothing beside its slice. */
    float scale = (float) (end - start) / axis->size;
    if ((float) whole * scale > 65000.0f) scale = 65000.0f / (float) whole;
    *picture = (int) ((float) whole * scale + 0.5f);
    *from = start > low ? start : low;
    *extent = (end < high ? end : high) - *from;
    *offset = start - *from - (int) floorf(axis->source * scale + 0.5f);
    return *extent > 0;
}

/* Paints a border with its picture, cut in nine: the corners, the sides
   between them and, with `fill`, the middle. The commands go in at `index`;
   `count` becomes their number. */
static __attribute__((noinline)) bool layout_paint_border_picture(
    LayoutContext *context, const ComputedStyle *style,
    const StyleBorderPicture *border, const ImageResource *picture,
    const int box[4], size_t index, size_t *count)
{
    const int whole[2] = {image_resource_intrinsic_width(picture),
                          image_resource_intrinsic_height(picture)};
    const int widths[4] = {style->border.top, style->border.right,
                           style->border.bottom, style->border.left};
    float slice[4], width[4], outset[4], fit = 1.0f, area[2];
    for (unsigned side = 0; side < 4u; side++) {
        float value = border->length[side], out = border->length[side + 8u];
        float limit = (float) whole[~side & 1u];
        if (border->unit[side] == STYLE_BORDER_PICTURE_PERCENT)
            value = value * limit / 100.0f;
        slice[side] = value < limit ? value : limit;
        outset[side] = border->unit[side + 8u] == STYLE_BORDER_PICTURE_NUMBER
            ? out * (float) widths[side] : out;
    }
    area[0] = (float) box[2] + outset[1] + outset[3];
    area[1] = (float) box[3] + outset[0] + outset[2];
    for (unsigned side = 0; side < 4u; side++) {
        float value = border->length[side + 4u];
        unsigned unit = border->unit[side + 4u];
        width[side] = unit == STYLE_BORDER_PICTURE_AUTO ? slice[side]
            : unit == STYLE_BORDER_PICTURE_NUMBER
                ? value * (float) widths[side]
            : unit == STYLE_BORDER_PICTURE_PERCENT
                ? value * area[~side & 1u] / 100.0f : value;
    }
    for (unsigned axis = 0; axis < 2u; axis++) {
        float both = width[axis] + width[axis + 2u], room = area[axis ^ 1u];
        if (both * fit > room) fit = room / both;
    }
    BorderPictureAxis cut[2][3];
    for (unsigned axis = 0; axis < 2u; axis++) {
        /* The sides that end this axis: left and right, top and bottom. */
        unsigned near = axis == 0 ? 3u : 0, far = axis == 0 ? 1u : 2u;
        float low = width[near] * fit, high = width[far] * fit;
        float start = (float) box[axis] - outset[near];
        float size = (float) whole[axis] - slice[near] - slice[far];
        cut[axis][0] = (BorderPictureAxis) {
            .size = slice[near], .start = start, .room = low};
        cut[axis][1] = (BorderPictureAxis) {
            .source = slice[near], .size = size, .start = start + low,
            .room = area[axis] - low - high};
        cut[axis][2] = (BorderPictureAxis) {
            .source = (float) whole[axis] - slice[far], .size = slice[far],
            .start = start + area[axis] - high, .room = high};
    }
    DrawCommand strip[16];
    size_t held = 0;
    *count = 0;
    for (unsigned part = 0; part < 9u; part++) {
        BorderPictureAxis axes[2] = {cut[0][part % 3u], cut[1][part / 3u]};
        if ((part == 4u && !border->center) || !(axes[0].size > 0.0f)
            || !(axes[1].size > 0.0f) || !(axes[0].room > 0.0f)
            || !(axes[1].room > 0.0f)) continue;
        for (unsigned axis = 0; axis < 2u; axis++) {
            /* A side is as large as it is deep; the middle follows the
               sides beside it. */
            const BorderPictureAxis *deep = cut[axis ^ 1u];
            unsigned at = axis == 0 ? part / 3u : part % 3u;
            if (at == 1u) at = deep[0].size > 0.0f && deep[0].room > 0.0f
                ? 0 : 2u;
            border_picture_tiles(
                &axes[axis],
                (axis == 0 ? part % 3u : part / 3u) == 1u ? border->fill[axis]
                    : STYLE_BORDER_PICTURE_STRETCH,
                deep[at].size > 0.0f && deep[at].room > 0.0f
                    ? deep[at].room / deep[at].size : 1.0f);
        }
        if (axes[0].count * axes[1].count > 1024)
            for (unsigned axis = 0; axis < 2u; axis++)
                border_picture_tiles(&axes[axis],
                                     STYLE_BORDER_PICTURE_STRETCH, 1.0f);
        for (int tile = 0; tile < axes[0].count * axes[1].count; tile++) {
            DrawCommand command = {
                .type = DRAW_IMAGE, .image = picture, .opacity_scale = 256u,
                .image_fit = LAYOUT_IMAGE_FIT_SPRITE};
            int offset[2], size[2];
            if (!border_picture_place(&axes[0], tile % axes[0].count,
                                      whole[0], &command.x, &command.width,
                                      &offset[0], &size[0])
                || !border_picture_place(&axes[1], tile / axes[0].count,
                                         whole[1], &command.y,
                                         &command.height, &offset[1],
                                         &size[1])) continue;
            draw_command_set_image_offset(&command, offset[0], offset[1]);
            draw_command_set_image_sprite_size(&command, size[0], size[1]);
            if (held == sizeof(strip) / sizeof(strip[0])) {
                if (!layout_insert_commands(context, index + *count, strip,
                                            held)) return false;
                *count += held;
                held = 0;
            }
            strip[held++] = command;
        }
    }
    if (!layout_insert_commands(context, index + *count, strip, held))
        return false;
    *count += held;
    return true;
}

/* Gives the text of a box whose gradient background is clipped to its text
   the colors of that gradient: each command shows the part of the ramp that
   lies behind it. */
__attribute__((noinline)) void layout_paint_text_gradient(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    size_t start, size_t end)
{
    LayoutDocument *layout = context->layout;
    StylePaintLayers scratch;
    const StylePaintLayers *layers = layout_background_layers(
        context->sheet, style, &scratch);
    const StylePaintLayer *layer = NULL;
    for (size_t i = 0; layer == NULL && i < layers->count; i++)
        if (style_paint_layer(layers, i)->kind == STYLE_PAINT_IMAGE_GRADIENT)
            layer = style_paint_layer(layers, i);
    if (layer == NULL) return;
    LayoutGradientTile tile = {0};
    const LayoutNodeBox *box = node == NULL
        ? NULL : layout_box_for_node(layout, node);
    int left = INT_MAX, top = INT_MAX, right = INT_MIN, bottom = INT_MIN;
    if (box != NULL && box->width > 0 && box->height > 0) {
        left = box->x;
        top = box->y;
        right = box->x + box->width;
        bottom = box->y + box->height;
    }
    for (unsigned pass = box != NULL && right > left ? 1u : 0u; pass < 2u;
         pass++) {
        if (pass == 1u) {
            /* The tiles that a fill of the box would show, seen from the
               page's corner. */
            if (right <= left || bottom <= top) return;
            const int origin[4] = {left, top, right - left, bottom - top};
            DrawCommand fill = {.x = left, .y = top, .width = origin[2],
                                .height = origin[3]};
            size_t slot = 0;
            if (layout_place_layer(layout, &fill, layer, NULL, origin,
                                   layout_current_color(style))
                && draw_command_fill_gradient(&fill, &slot)
                && slot < layout->gradient_count)
                tile = layout->gradients[slot]->tile;
            if (tile.width == 0) {
                tile.width = fill.width;
                tile.height = fill.height;
            }
            tile.x += fill.x;
            tile.y += fill.y;
        }
        for (size_t i = start; i < end; i++) {
            DrawCommand *text = &layout->commands[i];
            if (text->type != DRAW_TEXT || text->color != style->color
                || draw_command_is_text_shadow(text) || text->width <= 0
                || text->height <= 0) continue;
            if (pass == 0) {
                if (text->x < left) left = text->x;
                if (text->y < top) top = text->y;
                if (text->x + text->width > right)
                    right = text->x + text->width;
                if (text->y + text->height > bottom)
                    bottom = text->y + text->height;
                continue;
            }
            LayoutGradientTile behind = tile;
            behind.x -= text->x;
            behind.y -= text->y;
            layout_set_command_gradient(layout, text, &layer->gradient,
                                        behind, layout_current_color(style));
        }
    }
}

/* `background-size: 0` turns the picture off. */
static bool background_size_empty(unsigned fit, unsigned flags,
                                  unsigned width, unsigned height)
{
    return fit == 0 && (flags & STYLE_BACKGROUND_SIZE_EXPLICIT) != 0
        && ((width == 0 && (flags & STYLE_BACKGROUND_WIDTH_AUTO) == 0)
            || (height == 0 && (flags & STYLE_BACKGROUND_HEIGHT_AUTO) == 0));
}

/* The ::backdrop of a modal dialog or popover: one fill over the whole
   screen, first in its element's range, so it moves and stacks with it. */
static bool layout_backdrop_command(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    DrawCommand *fill)
{
    ComputedStyle backdrop = style_for_pseudo(context->sheet, node,
                                              PSEUDO_BACKDROP, style);
    if (!backdrop.has_background || backdrop.background_alpha == 0
        || backdrop.opacity == 0 || backdrop.display == DISPLAY_NONE
        || backdrop.visibility_hidden) return false;
    *fill = (DrawCommand) {
        .type = DRAW_FILL_RECT,
        .width = context->layout->width,
        .height = context->layout->viewport.css_height > 0
            ? context->layout->viewport.css_height : 272,
        .color = backdrop.background,
        .opacity_scale = alpha_opacity_scale(
            (unsigned) backdrop.background_alpha * backdrop.opacity / 255u)
    };
    return true;
}

bool layout_add_backdrop(LayoutContext *context, lxb_dom_node_t *node,
                         const ComputedStyle *style)
{
    DrawCommand fill;
    return style_top_layer(node) == STYLE_TOP_LAYER_NONE
        || !layout_backdrop_command(context, node, style, &fill)
        || layout_add_command(context->layout, fill) != NULL;
}

/* Undoes what placing the element did to its backdrop. */
void layout_place_backdrop(LayoutContext *context, lxb_dom_node_t *node,
                           const ComputedStyle *style)
{
    if (style_top_layer(node) == STYLE_TOP_LAYER_NONE) return;
    const LayoutNodeBox *box = layout_box_for_node(context->layout, node);
    DrawCommand fill;
    if (box == NULL || box->command_start >= context->layout->count
        || !layout_backdrop_command(context, node, style, &fill)) return;
    DrawCommand *command = &context->layout->commands[box->command_start];
    if (command->type != DRAW_FILL_RECT || command->color != fill.color)
        return;
    /* A box pinned to the screen keeps its flow position in the page and is
       moved by its range as it is painted. */
    const FixedRange *range = context->layout->fixed_count == 0 ? NULL
        : &context->layout->fixed_ranges[context->layout->fixed_count - 1u];
    if (range != NULL && range->command_start == box->command_start)
        fill.y = layout_subtract_coordinate(range->origin_y,
            range->from_bottom ? layout_subtract_coordinate(
                    fill.height, range->inset + range->height)
                : range->inset);
    command->x = fill.x;
    command->y = fill.y;
    command->width = fill.width;
    command->height = fill.height;
    command->opacity_scale = fill.opacity_scale == UINT16_MAX
        ? 0 : fill.opacity_scale;
}

/* `color` at `*alpha` over black at `dim`, as one color and its alpha. */
static TILEFINCH_OUT_OF_LINE uint32_t layout_dim_background(
    uint32_t color, unsigned *alpha, unsigned dim)
{
    unsigned own = *alpha, total = own + dim * (255u - own) / 255u;
    *alpha = total;
    if (total == 0) return 0;
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 24u; shift += 8u)
        result |= ((color >> shift & 255u) * own / total) << shift;
    return result;
}

static unsigned layout_admit_backdrop_blur(
    LayoutContext *context, unsigned radius)
{
    if (context == NULL || radius == 0u
        || context->backdrop_filter_disabled) return 0u;
    if (context->backdrop_filter_count
          < LAYOUT_BACKDROP_FILTER_COMMAND_LIMIT) {
        context->backdrop_filter_count++;
        return radius;
    }
    /* All-or-nothing degradation avoids retaining one filtered fixed range
       that would still disable the fixed-layer cache while an attacker adds
       arbitrarily many unfiltered siblings. This scan happens once during
       layout, never in the frame loop. */
    for (size_t i = 0; i < context->layout->count; i++)
        draw_command_set_backdrop_blur(&context->layout->commands[i], 0u);
    context->backdrop_filter_count = 0;
    context->backdrop_filter_disabled = true;
    return 0u;
}

/* Adds the commands of a box's background layers, from back to front: the
   topmost layer is listed first. Each waits for its place
   (layout_place_layer), and text_length holds its number till then. */
static bool layout_add_layers(LayoutContext *context, lxb_dom_node_t *node,
                              const StylePaintLayers *layers,
                              const ImageResource *noscript_cover, int x,
                              int y, int width)
{
    for (size_t i = layers->count; i-- > 0;) {
        const StylePaintLayer *layer = style_paint_layer(layers, i);
        if (layer->kind == STYLE_PAINT_IMAGE_NONE
            || layer->clip == STYLE_PAINT_BOX_TEXT
            || background_size_empty(layer->fit, layer->flags,
                                     layer->width, layer->height))
            continue;
        DrawCommand command = {
            .type = DRAW_FILL_RECT, .x = x, .y = y,
            .width = width, .text_length = (uint32_t) i,
            .opacity_scale = alpha_opacity_scale(255)
        };
        if (layer->kind == STYLE_PAINT_IMAGE_URL) {
            command.type = DRAW_IMAGE;
            command.image = noscript_cover != NULL ? noscript_cover
                : layer->image == NULL
                ? images_find_background_node(context->images, node)
                : images_find_background_source(
                      context->images, node, layer->image, PSEUDO_NONE);
            if (!image_resource_available(command.image)) continue;
        }
        if (layout_add_command(context->layout, command) == NULL) return false;
    }
    return true;
}

bool layout_paints_background(const Stylesheet *sheet,
                              const ComputedStyle *style)
{
    StylePaintLayers scratch;
    const StylePaintLayers *layers = layout_background_layers(sheet, style,
                                                              &scratch);
    for (size_t i = 0; i < layers->count; i++)
        if (style_paint_layer(layers, i)->kind != STYLE_PAINT_IMAGE_NONE)
            return true;
    return style->has_background && style->background_alpha != 0;
}

bool layout_begin_canvas(LayoutContext *context, lxb_dom_node_t *node,
                         const ComputedStyle *style)
{
    StylePaintLayers scratch;
    const StylePaintLayers *layers = layout_background_layers(
        context->sheet, style, &scratch);
    context->canvas_node = node;
    return layout_add_layers(context, node, layers, NULL, 0, 0, 0);
}

void layout_finish_canvas(LayoutContext *context, const ComputedStyle *style,
                          size_t count, int root_height)
{
    LayoutDocument *layout = context->layout;
    StylePaintLayers scratch;
    const StylePaintLayers *layers = layout_background_layers(
        context->sheet, style, &scratch);
    int screen_width = layout->viewport.css_width;
    int screen_height = layout->viewport.css_height;
    for (size_t i = 0; i < count && i < layout->count; i++) {
        DrawCommand *command = &layout->commands[i];
        StylePaintLayer layer = *style_paint_layer(layers,
                                                   command->text_length);
        int origin[4] = {0, 0, screen_width, root_height};
        layer.tiling |= STYLE_LAYER_CANVAS;
        command->text_length = 0;
        command->width = layout->scroll_width > layout->width
            ? layout->scroll_width : layout->width;
        command->height = layout->height;
        /* The page is drawn once and then scrolled, so a background fixed
           to the screen shows once on each screenful of the page, and a
           ramp runs along the whole page instead. */
        if ((layer.tiling & STYLE_LAYER_FIXED) != 0) {
            origin[3] = layer.kind == STYLE_PAINT_IMAGE_URL
                ? screen_height : layout->height;
            if (layer.fit == LAYOUT_IMAGE_FIT_COVER)
                layer.flags &= (uint8_t) ~STYLE_BACKGROUND_NO_REPEAT_Y;
        }
        if (!layout_place_layer(layout, command, &layer,
                                command->type == DRAW_IMAGE
                                    ? command->image : NULL,
                                origin, layout_current_color(style)))
            command->width = command->height = 0;
    }
}

/* Emit the decoration commands for one block: outer box shadows, the rounded
   border stroke, the background fill, the background gradient, the background
   image and the overlay gradient.  Their heights are not known yet -- the command indices recorded in `plan` are back-patched by
   layout_block_patch_decoration() once the content bottom is final. */
static bool layout_emit_decoration(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const ComputedStyle *parent,
    int outer_x, int outer_y, int outer_width,
    LayoutBlockPaintPlan *plan)
{
    /* Resolve optional focus geometry before borrowing any paint-stack
       pointers: resolving a new focus value can intern another stack. */
    StyleBoxShadow focus_shadow;
    size_t focus_shadow_index = 0;
    bool outset_slot = context->focus_inset_slot_count < 64u
        && (node->local_name == LXB_TAG_A || node->local_name == LXB_TAG_BUTTON
            || node->local_name == LXB_TAG_INPUT || node->local_name == LXB_TAG_TEXTAREA
            || node->local_name == LXB_TAG_SELECT
            || document_attribute(node, "tabindex", NULL) != NULL)
        && style_node_focus_outset_shadow(context->sheet, node, parent, style,
                                         &focus_shadow, &focus_shadow_index);
    if (outset_slot) context->focus_inset_slot_count++;
    const StylePaintStack *paint_stack = stylesheet_paint_stack(
        context->sheet, computed_style_paint_stack_id(style));
    unsigned backdrop_blur = paint_stack == NULL ? 0u
        : (paint_stack->reserved & STYLE_PAINT_BACKDROP_BLUR_MASK)
          >> STYLE_PAINT_BACKDROP_BLUR_SHIFT;
    /* Keep backdrop filtering out of ordinary scrolling content.  Fixed and
       sticky page chrome is the high-value mobile use, and bounding it here
       prevents long articles from turning a cosmetic declaration into
       repeated full-page pixel work on the PSP. */
    if ((!style->fixed_position && !style->sticky_position)
        || style->opacity == 0 || style->visibility_hidden) {
        backdrop_blur = 0u;
    }
    int border_radius_code = stylesheet_border_radius_code(
        context->sheet, style);
    StylePaintLayers scratch;
    const StylePaintLayers *layers = layout_background_layers(
        context->sheet, style, &scratch);
    const StylePaintLayer *mask_layer =
        paint_stack != NULL && paint_stack->masks.count != 0
        ? style_paint_layer(&paint_stack->masks, 0) : NULL;
    /* An image mask gives its shape to a color or a ramp. A background
       picture it cannot cut, or a mask element of the page, shows whole. */
    bool whole = false;
    if (mask_layer != NULL && mask_layer->kind == STYLE_PAINT_IMAGE_URL) {
        whole = mask_layer->image != NULL && mask_layer->image[0] == '#';
        for (size_t i = 0; i < layers->count && !whole; i++)
            whole = style_paint_layer(layers, i)->kind
                == STYLE_PAINT_IMAGE_URL;
        if (whole) mask_layer = NULL;
    }
    const ImageResource *element_mask = mask_layer != NULL
        && mask_layer->kind == STYLE_PAINT_IMAGE_URL
        ? images_find_mask_source(context->images, node,
                                  mask_layer->image, PSEUDO_NONE)
        : whole ? NULL : images_find_mask_node(context->images, node);
    /* Gradients go over the finished box (layout_apply_mask). */
    bool element_mask_declared = mask_layer != NULL
        && mask_layer->kind == STYLE_PAINT_IMAGE_URL;
    /* An empty placeholder the page's script left unfilled shows its
       <noscript> image (image_noscript_arm), keyed to the box itself. */
    size_t noscript_length = 0;
    const ImageResource *noscript_cover = NULL;
    if (layers->count == 0
        && image_noscript_placeholder_source(context->sheet, node,
                                             &noscript_length) != NULL)
        noscript_cover = images_find_node(context->images, node);
    if (!image_resource_available(noscript_cover)) noscript_cover = NULL;
    if (layers->count == 0) {
        /* A picture attached to the node itself, unless the one it has is
           its content. */
        const ImageResource *attached = noscript_cover != NULL
            ? noscript_cover : style->generated_image ? NULL
            : images_find_background_node(context->images, node);
        if (image_resource_available(attached)) {
            scratch.count = 1;
            scratch.one.kind = STYLE_PAINT_IMAGE_URL;
            if (noscript_cover != NULL)
                scratch.one = (StylePaintLayer) {
                    .kind = STYLE_PAINT_IMAGE_URL,
                    .fit = LAYOUT_IMAGE_FIT_COVER,
                    .position_x = 50, .position_y = 50};
        }
    }
    if (element_mask_declared && !image_resource_available(element_mask))
        layout_size_mask_visual(context,
            layout_note_unresolved_external_visual(
                context, node, mask_layer->image,
                IMAGE_PRIORITY_KIND_MASK, PSEUDO_NONE), style);
    for (size_t i = 0; i < layers->count; i++) {
        const StylePaintLayer *layer = style_paint_layer(layers, i);
        if (layer->kind != STYLE_PAINT_IMAGE_URL || layer->image == NULL
            || background_size_empty(layer->fit, layer->flags,
                                     layer->width, layer->height)
            || image_resource_available(images_find_background_source(
                   context->images, node, layer->image, PSEUDO_NONE)))
            continue;
        ImagePriorityTarget *target = layout_note_unresolved_external_visual(
            context, node, layer->image,
            IMAGE_PRIORITY_KIND_BACKGROUND, PSEUDO_NONE);
        /* Its tile size, for the loader (the area is filled in once the
           box is final). The root and body backgrounds paint the canvas,
           not their box. */
        if (target != NULL && layers == &scratch
            && node->local_name != LXB_TAG_HTML
            && node->local_name != LXB_TAG_BODY) {
            target->background_size_width = layer->width;
            target->background_size_height = layer->height;
            target->background_size_flags = layer->flags;
            target->background_fit = layer->fit;
            target->background_sized = true;
        }
    }
    size_t background_index = (size_t) -1;
    size_t rounded_border_index = (size_t) -1;
    DrawCommand rounded_border_command = {0};
    bool rounded_border_pending = false;
    /* The color is clipped as the bottom layer is. */
    const StylePaintLayers *clipped = paint_stack != NULL
        && paint_stack->backgrounds.count != 0
        ? &paint_stack->backgrounds : layers;
    StylePaintBox background_clip = clipped->count == 0
        ? STYLE_PAINT_BOX_BORDER
        : (StylePaintBox) style_paint_layer(clipped,
                                            clipped->count - 1u)->clip;
    bool background_clips_to_text =
        background_clip == STYLE_PAINT_BOX_TEXT;
    int background_inset_left = 0, background_inset_top = 0;
    int background_inset_right = 0, background_inset_bottom = 0;
    layout_block_style_paint_box_insets(
        style, background_clip, &background_inset_left,
        &background_inset_top, &background_inset_right,
        &background_inset_bottom);
    int background_radius = style_border_radius_adjust(
        border_radius_code, -background_inset_left);
    /* Outer `box-shadow` layers paint beneath the border and background, in
       reverse declaration order so the first-declared layer ends up on top
       exactly as CSS specifies.  Each layer is one DRAW_SHADOW_RECT whose
       box is the border box offset, inflated by the spread and then by the
       blur radius; the rasteriser derives the shadow rect back from that.
       The parser bounds their number (STYLE_PAINT_LIST_LIMIT).

       CSS clips an outer shadow to outside the border box. A layer carries
       LAYOUT_SHADOW_OUTSIDE_BOX, its spread in font_size and its bounded
       offsets in the unused text length, so rasterization can recover the
       original border box and skip the covered interior. Boxes with unequal
       corners are clipped as if every corner had the largest radius.

       Inline boxes draw one unblurred layer of their own
       (inline_fragment_shadow in layout_inline.c). Inset layers are emitted
       later (layout_inset_shadow_command). */
    size_t shadow_index_start = context->layout->count;
    size_t shadow_command_count = 0;
    size_t box_shadow_count = stylesheet_box_shadow_count(
        context->sheet, style);
    size_t drop_shadow_index = box_shadow_count
        + (outset_slot && box_shadow_count == focus_shadow_index);
    /* The drop shadow of an opaque box is its box shadow, under the others.
       What a see-through element or its contents would cast is not drawn. */
    bool drop_shadow = paint_stack != NULL
        && paint_stack->drop_shadow.argb != 0 && style->has_background
        && style->background_alpha == 255 && !element_mask_declared
        && !background_clips_to_text;
    for (size_t i = drop_shadow_index + drop_shadow; i-- > 0;) {
        bool drop_layer = i == drop_shadow_index;
        bool focus_layer = outset_slot && !drop_layer && i == focus_shadow_index;
        const StyleBoxShadow *shadow = drop_layer ? &paint_stack->drop_shadow
            : focus_layer && i == box_shadow_count ? &focus_shadow
            : stylesheet_box_shadow(context->sheet, style, i);
        if (shadow == NULL) continue;
        if (style_box_shadow_is_inset(shadow)) continue;
        uint32_t color = shadow->argb & 0x00ffffffu;
        uint8_t alpha = (uint8_t) ((shadow->argb >> 24) & 0xffu);
        if (style_box_shadow_uses_current_color(shadow)) {
            color = style->color;
            alpha = style->color_alpha;
        }
        if (focus_layer && i == box_shadow_count) alpha = 0;
        if (alpha == 0 && !focus_layer) continue;
        int blur = style_box_shadow_blur(shadow);
        int spread = shadow->spread;
        int inflate = spread + blur;
        int width = outer_width + 2 * inflate;
        if (width <= 0) continue;
        int radius = layout_shadow_radius(border_radius_code, spread,
                                          outer_width);
        /* A hard (unblurred), unspread shadow on a square box offset along
           one axis is visible only as the strip it sticks out by; the
           patch below turns it into that fill once the height is known.
           MDN's table-of-contents links draw their left rule this way
           (`box-shadow: -2px 0 0`) over a transparent background, so the
           full-silhouette approximation painted grey blocks. */
        bool strip = blur == 0 && spread == 0 && radius == 0
            && ((shadow->offset_x != 0) != (shadow->offset_y != 0));
        DrawCommand layer = {
            .type = DRAW_SHADOW_RECT,
            .text = focus_layer || (!outset_slot && !drop_layer
                    && box_shadow_count == 1 && blur == 0)
                ? (const char *) node : NULL,
            .font_weight = focus_layer ? (uint8_t) (i + 1u) : 0,
            .font_size = spread,
            .text_length = (uint16_t) (int16_t) shadow->offset_x
                | ((uint32_t) (uint16_t) (int16_t) shadow->offset_y << 16),
            .x = outer_x + shadow->offset_x - inflate,
            .y = outer_y + shadow->offset_y - inflate,
            .width = width,
            .height = 0,
            .color = color,
            .scale = blur,
            .radius = radius,
            .opacity_scale = alpha == 0 ? UINT16_MAX : alpha_opacity_scale(alpha),
            .image_fit = strip ? LAYOUT_SHADOW_OFFSET_STRIP
                               : LAYOUT_SHADOW_OUTSIDE_BOX
        };
        if (layout_add_command(context->layout, layer) == NULL) {
            if (focus_layer && alpha == 0) continue;
            return false;
        }
        shadow_command_count++;
    }
    /* A rounded border is retained as one hollow stroke.  The old outer-fill
       plus inner-background approximation became a solid pill whenever the
       element's background was transparent.  Unequal/partial borders keep
       using the bounded four-side fallback below. */
    uint32_t border_colors[STYLE_BORDER_SIDE_COUNT] = {0};
    uint8_t border_alphas[STYLE_BORDER_SIDE_COUNT] = {0};
    for (unsigned side = 0; side < STYLE_BORDER_SIDE_COUNT; side++) {
        border_colors[side] = stylesheet_border_color(
            context->sheet, style, (StyleBorderSide) side,
            &border_alphas[side]);
        /* What a collapsed carved line of the text color shows: its shadow. */
        if (stylesheet_border_line(context->sheet, style,
                                   (StyleBorderSide) side)
                >= STYLE_BORDER_GROOVE
            && stylesheet_border_color_current(context->sheet, style,
                                               (StyleBorderSide) side))
            border_colors[side] = 0x9b9b9b;
    }
    unsigned border_line = stylesheet_border_line(context->sheet, style,
                                                  STYLE_BORDER_TOP);
    bool uniform_border_visual =
        border_line <= STYLE_BORDER_DOTTED && border_colors[STYLE_BORDER_TOP] == border_colors[STYLE_BORDER_RIGHT]
        && border_colors[STYLE_BORDER_TOP]
           == border_colors[STYLE_BORDER_BOTTOM]
        && border_colors[STYLE_BORDER_TOP] == border_colors[STYLE_BORDER_LEFT]
        && border_alphas[STYLE_BORDER_TOP] == border_alphas[STYLE_BORDER_RIGHT]
        && border_alphas[STYLE_BORDER_TOP]
           == border_alphas[STYLE_BORDER_BOTTOM]
        && border_alphas[STYLE_BORDER_TOP] == border_alphas[STYLE_BORDER_LEFT]
        && computed_style_border_line(style, STYLE_BORDER_TOP)
           == computed_style_border_line(style, STYLE_BORDER_RIGHT)
        && computed_style_border_line(style, STYLE_BORDER_TOP)
           == computed_style_border_line(style, STYLE_BORDER_BOTTOM)
        && computed_style_border_line(style, STYLE_BORDER_TOP)
           == computed_style_border_line(style, STYLE_BORDER_LEFT);
    const StyleBorderPicture *border_picture = NULL;
    bool rounded_border = style_border_radius_maximum(border_radius_code) > 0
                          && uniform_border_visual
                          && layout_border_picture(context, node, style,
                                                   &border_picture) == NULL
                          && computed_style_border_line(
                                 style, STYLE_BORDER_TOP)
                             != STYLE_BORDER_NONE
                          && style->border.top > 0
                          && style->border.top == style->border.right
                          && style->border.top == style->border.bottom
                          && style->border.top == style->border.left;
    /* Backgrounds nominally extend beneath a border-box clip.  For a fully
       opaque uniform rounded border those covered pixels are unobservable,
       and clipping the background at the inner edge is the compositing-
       equivalent form.  It is also the only form that rasterizes the two
       antialiased curves independently without letting the background's
       corner colour bleed through the partially covered outer stroke.
       Preserve literal border-box painting for translucent or nonuniform
       borders, where content beneath the border is observable. */
    bool background_covered = rounded_border
        && border_alphas[STYLE_BORDER_TOP] == 255;
    if (background_covered && background_clip == STYLE_PAINT_BOX_BORDER) {
        background_inset_left = style->border.left;
        background_inset_top = style->border.top;
        background_inset_right = style->border.right;
        background_inset_bottom = style->border.bottom;
        background_radius = style_border_radius_adjust(
            border_radius_code, -style->border.left);
    }
    if (rounded_border) {
        rounded_border_command = (DrawCommand) {
            .type = DRAW_STROKE_RECT, .text = (const char *) node, .x = outer_x,
            .y = outer_y, .width = outer_width, .height = 0,
            .color = border_colors[STYLE_BORDER_TOP],
            .scale = style->border.left,
            .radius = border_radius_code,
            .opacity_scale = alpha_opacity_scale(
                border_alphas[STYLE_BORDER_TOP])
        };
        layout_border_broken_line(
            &rounded_border_command,
            computed_style_border_line(style, STYLE_BORDER_TOP),
            style->border.left);
        rounded_border_pending = true;
    }
    /* A declared mask whose pixels have not arrived yet is transparent
       black, not an unmasked fallback. Keeping the box in layout prevents
       geometry shifts while suppressing the solid icon-colored rectangles
       that would otherwise flash during a streaming first paint. */
    if (!element_mask_declared)
        backdrop_blur = layout_admit_backdrop_blur(context, backdrop_blur);
    /* A blur that is not drawn leaves what lies behind sharp, and text over
       it unreadable. A background that hides most of it already hides more
       instead; a faint one keeps its tint. */
    unsigned background_alpha = style->background_alpha;
    if (backdrop_blur == 0u && background_alpha >= 128u && paint_stack != NULL
        && (paint_stack->reserved & STYLE_PAINT_BACKDROP_BLUR_MASK) != 0)
        background_alpha = 255u - (255u - background_alpha) / 4u;
    if (!style->has_background) background_alpha = 0;
    uint32_t background_color = style->background;
    unsigned backdrop_dim =
        paint_stack == NULL ? 0u : paint_stack->backdrop_dim;
    if (backdrop_dim != 0)
        background_color = layout_dim_background(
            background_color, &background_alpha, backdrop_dim);
    bool paints_canvas = node == context->canvas_node;
    if (!background_clips_to_text && !paints_canvas
        && (style->has_background || backdrop_blur != 0u
            || backdrop_dim != 0)
        && !element_mask_declared) {
        DrawCommand background = {.type = DRAW_FILL_RECT,
                                  .x = outer_x + background_inset_left,
                                  .y = outer_y + background_inset_top,
                                  .width = outer_width
                                      - background_inset_left
                                      - background_inset_right,
                                  .height = 0, .color = background_color,
                                  .scale = 1, .radius = background_radius,
                                  .opacity_scale = alpha_opacity_scale(
                                      background_alpha)};
        draw_command_set_backdrop_blur(&background, backdrop_blur);
        if (LAYOUT_TRACE(context->layout, PAINT)) {
            size_t class_length = 0;
            const char *class_name = document_attribute(
                node, "class", &class_length);
            fprintf(stderr,
                    "layout-paint-background class=%.*s box=%d,%d,%dx%d "
                    "clip=%u insets=%d/%d/%d/%d radius=%d "
                    "color=%06x alpha=%u scale=%u\n",
                    (int) class_length,
                    class_name == NULL ? "" : class_name,
                    background.x, background.y, background.width,
                    background.height, (unsigned) background_clip,
                    background_inset_top, background_inset_right,
                    background_inset_bottom, background_inset_left,
                    background.radius, (unsigned) background.color,
                    (unsigned) style->background_alpha,
                    (unsigned) background.opacity_scale);
        }
        background_index = context->layout->count;
        if (layout_add_command(context->layout, background) == NULL) return false;
    }
    size_t first_layer = context->layout->count;
    if (!element_mask_declared && !paints_canvas
        && !layout_add_layers(context, node, layers, noscript_cover, outer_x,
                              outer_y, outer_width)) return false;
    size_t layer_count = context->layout->count - first_layer;
    /* Borders paint above every background layer.  Deferring this one
       command also keeps rounded and square borders in the same CSS paint
       order; adding the rounded stroke before the background let an image
       overwrite it and expose pixels outside the padding curve. */
    if (rounded_border_pending) {
        rounded_border_index = context->layout->count;
        if (layout_add_command(
                context->layout, rounded_border_command) == NULL) {
            return false;
        }
    }
    plan->mask_layer = mask_layer;
    plan->element_mask = element_mask;
    plan->noscript_cover = noscript_cover;
    plan->first_layer = first_layer;
    plan->layer_count = layer_count;
    plan->background_index = background_index;
    plan->rounded_border_index = rounded_border_index;
    plan->shadow_index_start = shadow_index_start;
    plan->shadow_command_count = shadow_command_count;
    plan->border_radius_code = border_radius_code;
    plan->background_clip = background_clip;
    plan->background_covered = background_covered;
    for (unsigned side = 0; side < STYLE_BORDER_SIDE_COUNT; side++) {
        plan->border_colors[side] = border_colors[side];
        plan->border_alphas[side] = border_alphas[side];
    }
    plan->rounded_border = rounded_border;
    /* One extra command per eligible control, at most 64 per layout. Keeping
       its geometry even when transparent preserves spatial-index membership
       and command order across focus changes, without insertion at input time. */
    int focus_top = context->reuse == NULL ? 0 : context->reuse->focus_scroll;
    bool near_focus = outer_y >= focus_top
        && outer_y - focus_top < context->layout->viewport.css_height;
    plan->focus_inset_slot = !outset_slot && context->focus_inset_slot_count < 64u
        && (near_focus || context->focus_inset_offscreen_slots < 16u)
        && (node->local_name == LXB_TAG_BUTTON || node->local_name == LXB_TAG_A
            || node->local_name == LXB_TAG_LABEL || node->local_name == LXB_TAG_INPUT
            || node->local_name == LXB_TAG_SELECT || node->local_name == LXB_TAG_TEXTAREA
            || node->local_name == LXB_TAG_SUMMARY
            || document_attribute(node, "tabindex", NULL) != NULL)
        && (stylesheet_box_shadow_count(context->sheet, style) == 1
            || style_node_focus_shadow_may_match(context->sheet, node, false))
        && stylesheet_box_shadow_count(context->sheet, style) <= 1;
    if (plan->focus_inset_slot) {
        context->focus_inset_slot_count++;
        if (!near_focus) context->focus_inset_offscreen_slots++;
    }
    return true;
}

/* One `inset` box-shadow layer inside the border box `layer` comes with (its
   bounds and radius), or false when it shows nothing. An unblurred layer is
   the frame between the padding box and a smaller rect: a ring when it is
   even, else four side widths. */
static TILEFINCH_OUT_OF_LINE bool layout_inset_shadow_command(
    const ComputedStyle *style, const StyleBoxShadow *shadow,
    bool inside_border, DrawCommand *layer)
{
    if (!style_box_shadow_is_inset(shadow)) return false;
    uint32_t color = shadow->argb & 0x00ffffffu;
    uint8_t alpha = (uint8_t) ((shadow->argb >> 24) & 0xffu);
    if (style_box_shadow_uses_current_color(shadow)) {
        color = style->color;
        alpha = style->color_alpha;
    }
    if (alpha == 0) return false;
    if (inside_border) {
        layer->x += style->border.left;
        layer->y += style->border.top;
        layer->width -= style->border.left + style->border.right;
        layer->height -= style->border.top + style->border.bottom;
        layer->radius = style_border_radius_adjust(
            layer->radius, -style->border.left);
    }
    if (layer->width <= 0 || layer->height <= 0) return false;
    layer->color = color;
    layer->opacity_scale = alpha_opacity_scale(alpha);
    int blur = style_box_shadow_blur(shadow), spread = shadow->spread;
    int across = shadow->offset_x, down = shadow->offset_y;
    if (blur != 0) {
        layer->type = DRAW_SHADOW_RECT;
        layer->image_fit = LAYOUT_SHADOW_INSIDE_BOX;
        layer->scale = blur;
        layer->font_size = spread;
        draw_command_set_shadow_offset(layer, across, down);
        return true;
    }
    layer->type = DRAW_STROKE_RECT;
    if (across == 0 && down == 0) {
        layer->image_fit = LAYOUT_STROKE_SOLID;
        layer->scale = spread;
        return spread > 0;
    }
    const int widths[4] = {spread + down, spread - across,
                           spread - down, spread + across};
    unsigned sides[4], widest = 0;
    for (unsigned side = 0; side < 4u; side++) {
        sides[side] = widths[side] > 0 ? (unsigned) widths[side] : 0u;
        if (sides[side] > widest) widest = sides[side];
    }
    layer->image_fit = LAYOUT_STROKE_SIDES;
    layer->scale = (int) widest;
    draw_command_set_stroke_sides(layer, sides);
    return widest != 0;
}

/* The two shades of a side that looks carved: the lighter one is the color
   itself, unless its shadow could not be told from it. */
static uint32_t layout_border_shade(uint32_t color, bool shadow)
{
    float part[3], most = 0.0f, light = 0.05f, dark = 0.05f;
    static const float seen[3] = {0.21f, 0.72f, 0.07f};
    for (unsigned i = 0; i < 3u; i++) {
        part[i] = (float) (color >> (16u - 8u * i) & 255u) / 255.0f;
        if (part[i] > most) most = part[i];
    }
    float darker = most > 0.33f ? (most - 0.33f) / most : 0.0f;
    for (unsigned i = 0; i < 3u; i++) {
        light += seen[i] * part[i] * part[i];
        dark += seen[i] * part[i] * part[i] * darker * darker;
    }
    float by = darker;
    if (!shadow) {
        if (light >= 1.75f * dark) return color;
        if (most <= 0.0f) return 0x545454u;
        by = (most > 0.67f ? 1.0f : most + 0.33f) / most;
    }
    uint32_t shaded = 0;
    for (unsigned i = 0; i < 3u; i++)
        shaded = shaded << 8 | (uint32_t) (part[i] * by * 255.0f + 0.5f);
    return shaded;
}

TILEFINCH_OUT_OF_LINE size_t layout_border_strokes(
    const Stylesheet *sheet, const ComputedStyle *style,
    const DrawCommand *box, DrawCommand *strokes)
{
    const int widths[4] = {style->border.top, style->border.right,
                           style->border.bottom, style->border.left};
    int64_t across = (int64_t) widths[1] + widths[3];
    int64_t down = (int64_t) widths[0] + widths[2];
    bool rounded = style_border_radius_maximum(box->radius) > 0;
    if (across > box->width || down > box->height) return 0;
    unsigned lines[4];
    uint32_t colors[4];
    uint8_t alphas[4];
    bool shown[4], shaded = false, slanted = rounded;
    for (unsigned side = 0; side < 4u; side++) {
        lines[side] = stylesheet_border_line(sheet, style,
                                             (StyleBorderSide) side);
        colors[side] = stylesheet_border_color(
            sheet, style, (StyleBorderSide) side, &alphas[side]);
        /* The text color is no color to carve in. */
        if (lines[side] >= STYLE_BORDER_GROOVE
            && stylesheet_border_color_current(sheet, style,
                                               (StyleBorderSide) side))
            colors[side] = 0xeeeeee;
        shown[side] = widths[side] > 0
            && style_border_line_plain(lines[side]) != STYLE_BORDER_NONE;
        if (!shown[side]) continue;
        if (lines[side] == STYLE_BORDER_DASHED
            || lines[side] == STYLE_BORDER_DOTTED || widths[side] > 65535)
            return 0;
        /* Two lines need a pixel each and one between them. */
        if (widths[side] < (lines[side] == STYLE_BORDER_DOUBLE ? 3 : 2)
            && lines[side] <= STYLE_BORDER_RIDGE)
            lines[side] = STYLE_BORDER_SOLID;
        shaded |= lines[side] != STYLE_BORDER_SOLID;
    }
    for (unsigned side = 0; side < 4u; side++) {
        unsigned next = (side + 1u) % 4u;
        if (shown[side] && shown[next]
            && (alphas[side] != 255u || alphas[next] != 255u
                || colors[side] != colors[next])) slanted = true;
    }
    if (!shaded && (!slanted || (!rounded && across == box->width
                                 && down == box->height))) return 0;
    size_t count = 0;
    /* A line of two parts has one in each of these rings. */
    for (unsigned ring = 0; ring < 2u; ring++) {
        unsigned sides[4] = {0};
        int from[4] = {0}, widest = 0, deepest = 0;
        uint32_t shades[4] = {0};
        size_t first = 4u;
        bool one_color = true;
        for (unsigned side = 0; side < 4u; side++) {
            if (!shown[side]) continue;
            int width = widths[side], outer = width, inner = width;
            unsigned line = lines[side];
            if (line == STYLE_BORDER_DOUBLE) {
                outer = (width + 1) / 3;
                inner = width - outer;
            } else if (line == STYLE_BORDER_GROOVE
                       || line == STYLE_BORDER_RIDGE)
                outer = inner = (width + 1) / 2;
            from[side] = ring == 0 ? 0 : inner;
            int part = ring == 0 ? outer : width - inner;
            shades[side] = colors[side];
            if (line >= STYLE_BORDER_GROOVE) {
                bool sunk = line == STYLE_BORDER_INSET
                    || (line == STYLE_BORDER_GROOVE) == (ring == 0);
                if (line == STYLE_BORDER_OUTSET) sunk = false;
                shades[side] = layout_border_shade(
                    colors[side], sunk == (side == 0 || side == 3u));
            }
            if (from[side] > deepest) deepest = from[side];
            if (part <= 0) continue;
            sides[side] = (unsigned) part;
            if (part > widest) widest = part;
            if (first == 4u) first = side;
            else if (shades[side] != shades[first]
                     || alphas[side] != alphas[first]) one_color = false;
        }
        for (unsigned side = 0; side < 4u; side++) {
            if (sides[side] == 0 || (one_color && side != first)
                || alphas[side] == 0) continue;
            DrawCommand *stroke = &strokes[count++];
            *stroke = *box;
            stroke->type = DRAW_STROKE_RECT;
            stroke->x += from[3];
            stroke->y += from[0];
            stroke->width -= from[1] + from[3];
            stroke->height -= from[0] + from[2];
            stroke->radius = style_border_radius_adjust(box->radius, -deepest);
            stroke->image_fit = LAYOUT_STROKE_SIDES;
            stroke->letter_spacing = one_color ? 0 : (int8_t) (side + 1u);
            stroke->scale = widest;
            stroke->color = shades[side];
            stroke->opacity_scale = alpha_opacity_scale(alphas[side]);
            draw_command_set_stroke_sides(stroke, sides);
        }
    }
    return count;
}

/* A fill whose area has no height paints nothing. It is hidden for good
   (false) unless `stretches`: then a flex or grid container that gives the
   box a height only has to give the fill the same one. */
static bool layout_decoration_area(DrawCommand *command, bool stretches)
{
    if (command->height > 0) return true;
    command->height = 0;
    if (!stretches) {
        command->width = 0;
        command->opacity_scale = 0;
    }
    return false;
}

static void layout_background_insets(const ComputedStyle *style,
                                     const LayoutBlockPaintPlan *plan,
                                     StylePaintBox clip, int *left, int *top,
                                     int *right, int *bottom)
{
    if (plan->background_covered && clip == STYLE_PAINT_BOX_BORDER)
        clip = STYLE_PAINT_BOX_PADDING;
    layout_block_style_paint_box_insets(style, clip, left, top, right, bottom);
}

/* Places the background layers in the final border box. */
static TILEFINCH_OUT_OF_LINE void layout_patch_layers(
    LayoutContext *context, const ComputedStyle *style,
    const LayoutBlockPaintPlan *plan, int outer_x, int outer_y,
    int outer_width, int outer_height)
{
    if (plan->layer_count == 0) return;
    StylePaintLayers scratch;
    const StylePaintLayers *layers = layout_background_layers(
        context->sheet, style, &scratch);
    if (plan->noscript_cover != NULL)
        scratch.one = (StylePaintLayer) {
            .fit = LAYOUT_IMAGE_FIT_COVER, .position_x = 50,
            .position_y = 50};
    for (size_t i = 0; i < plan->layer_count; i++) {
        DrawCommand *command =
            &context->layout->commands[plan->first_layer + i];
        const StylePaintLayer *layer =
            style_paint_layer(layers, command->text_length);
        const ImageResource *image =
            command->type == DRAW_IMAGE ? command->image : NULL;
        int left, top, right, bottom;
        command->text_length = 0;
        layout_background_insets(style, plan, (StylePaintBox) layer->clip,
                                 &left, &top, &right, &bottom);
        command->x += left;
        command->y += top;
        command->width -= left + right;
        command->height = outer_height - top - bottom;
        command->radius = style_border_radius_adjust(
            plan->border_radius_code, -left);
        layout_block_style_paint_box_insets(
            style, (StylePaintBox) layer->origin, &left, &top, &right,
            &bottom);
        const int origin[4] = {outer_x + left, outer_y + top,
                               outer_width - left - right,
                               outer_height - top - bottom};
        if (LAYOUT_TRACE(context->layout, PAINT)
            && context->trace_paint_lines++ < 64) {
            fprintf(stderr,
                    "layout-paint-layer kind=%u box=%d,%d,%dx%d "
                    "fit=%u flags=%u image=%dx%d source=%s\n",
                    (unsigned) layer->kind, command->x, command->y,
                    command->width, command->height,
                    (unsigned) layer->fit, (unsigned) layer->flags,
                    image == NULL ? 0 : image->source_width,
                    image == NULL ? 0 : image->source_height,
                    layer->image == NULL ? "" : layer->image);
        }
        if (layout_place_layer(context->layout, command, layer, image,
                               origin, layout_current_color(style))) continue;
        /* A box without a height may still be stretched by the flex or grid
           container it is in, which then grows what fills it. */
        bool fills = layer->fit != 0 || (image == NULL
            && (layer->flags & STYLE_BACKGROUND_SIZE_EXPLICIT) == 0);
        if (image != NULL) {
            command->scale = command->radius;
            command->radius = 0;
            command->image_fit = layer->fit;
            if (layer->fit != 0)
                layout_layer_object_position(command, layer);
        } else if (fills && outer_height <= 0) {
            layout_set_command_gradient(context->layout, command,
                                        &layer->gradient,
                                        (LayoutGradientTile) {0},
                                        layout_current_color(style));
        }
        if (command->height > 0) command->height = 0;
        layout_decoration_area(command, fills && command->width > 0
                                            && outer_height <= 0);
    }
}

/* Places one gradient of a mask, seen from the corner (left, top) of the
   border box of width by height; false when it covers nothing. */
static bool layout_place_mask_layer(LayoutContext *context,
                                    const ComputedStyle *style,
                                    const StylePaintLayer *layer, int left,
                                    int top, int width, int height,
                                    DrawCommand *fill)
{
    int edge[4];
    layout_block_style_paint_box_insets(style, (StylePaintBox) layer->origin,
                                        &edge[0], &edge[1], &edge[2], &edge[3]);
    const int origin[4] = {edge[0] - left, edge[1] - top,
                           width - edge[0] - edge[2],
                           height - edge[1] - edge[3]};
    layout_block_style_paint_box_insets(style, (StylePaintBox) layer->clip,
                                        &edge[0], &edge[1], &edge[2], &edge[3]);
    *fill = (DrawCommand) {
        .type = DRAW_FILL_RECT, .x = edge[0] - left, .y = edge[1] - top,
        .width = width - edge[0] - edge[2],
        .height = height - edge[1] - edge[3], .scale = 1,
        .radius = style_border_radius_adjust(
            stylesheet_border_radius_code(context->sheet, style), -edge[0]),
        .opacity_scale = alpha_opacity_scale(255)};
    if (layer->kind == STYLE_PAINT_IMAGE_GRADIENT
        && layer->gradient.stop_count >= 2
        && layout_place_layer(context->layout, fill, layer, NULL, origin,
                              layout_current_color(style))) return true;
    fill->width = fill->height = 0;
    return false;
}

__attribute__((noinline))
void layout_apply_mask(LayoutContext *context, lxb_dom_node_t *node,
                       const ComputedStyle *style, size_t command_start,
                       size_t background)
{
    LayoutDocument *layout = context->layout;
    const StylePaintStack *paint = stylesheet_paint_stack(
        context->sheet, computed_style_paint_stack_id(style));
    if (paint == NULL || paint->masks.count == 0
        || style_paint_layer(&paint->masks, 0)->kind
               != STYLE_PAINT_IMAGE_GRADIENT) return;
    const StylePaintLayers *layers = &paint->masks;
    LayoutNodeBox *box = layout_box_for_node_mutable(layout, node);
    if (box == NULL || box->width <= 0 || box->height <= 0) return;
    int left = box->x, top = box->y;
    int right = left + box->width, bottom = top + box->height;
    bool clips = box->clips_x && box->clips_y;
    ClipShapePolygon polygon = {.runs = {1u, 1u}};
    if (clips) {
        layout_node_box_clip_rect(box, box->x, box->y, &left, &top, &right,
                                  &bottom);
        if (right <= left || bottom <= top) return;
        int code = layout_node_box_effective_clip_radius_code(layout, box);
        if (code != 0) {
            ClipShapeOutline outline;
            clip_shape_outline_begin(&outline, layout->budget, right - left,
                                     bottom - top);
            if (!clip_shape_outline_code(&outline, code,
                                         layout_clip_polygon(layout, code),
                                         right - left, bottom - top)
                || !clip_shape_outline_end(&outline, &polygon)) return;
        }
    }
    polygon.mask_size = (uint32_t) (sizeof(LayoutMask)
        + layers->count * sizeof(LayoutMaskLayer));
    polygon.mask = budget_calloc(layout->budget, 1, polygon.mask_size);
    if (polygon.mask == NULL) {
        clip_shape_polygon_free(layout->budget, &polygon);
        return;
    }
    polygon.mask->width = right - left;
    polygon.mask->height = bottom - top;
    polygon.mask->count = layers->count;
    for (unsigned i = 0; i < layers->count; i++) {
        const StylePaintLayer *layer = style_paint_layer(
            layers, layers->count - 1u - i);
        LayoutMaskLayer *placed = &polygon.mask->layer[i];
        (void) layout_place_mask_layer(context, style, layer, left - box->x,
                                       top - box->y, box->width, box->height,
                                       &placed->fill);
        placed->mode = layer->tiling & STYLE_LAYER_MODE_MASK;
    }
    /* A box that scrolls, or clips inside its border, masks its content
       alone. */
    bool whole = !clips || box->clip_path_clip
        || (left == box->x && top == box->y && right - left == box->width
            && bottom - top == box->height
            && box->content_width <= box->client_width
            && box->content_height <= box->client_height);
    if (!layout_set_box_clip_polygon(
            layout, (size_t) (box - layout->node_boxes), &polygon,
            clips ? layout_node_box_clip_box(box)
                  : STYLE_OVERFLOW_CLIP_BORDER_BOX)) return;
    if (!clips) {
        box->clip_only_x |= !box->clips_x;
        box->clip_only_y |= !box->clips_y;
        box->clips_x = box->clips_y = 1;
        box->clip_path_clip = 1;
        box->clip_inset_left = box->clip_inset_top = 0;
        box->scroll_command_end = (uint32_t) layout->count;
    }
    if (whole) {
        box->scroll_command_start = (uint32_t) command_start;
        return;
    }
    if (background >= layout->count) return;
    DrawCommand *fill = &layout->commands[background], ramp;
    if (fill->type != DRAW_FILL_RECT || fill->font_size != 0
        || !layout_place_mask_layer(context, style,
                                    style_paint_layer(layers, 0), 0, 0,
                                    box->width, box->height, &ramp)) return;
    ramp.x += box->x;
    ramp.y += box->y;
    ramp.color = fill->color;
    ramp.opacity_scale = fill->opacity_scale;
    ramp.image_fit |= LAYOUT_FILL_GRADIENT_AS_MASK;
    *fill = ramp;
}

/* Resize the decoration commands recorded in `plan` now that the border-box
   height is final, then insert the square border strokes ahead of the block's
   own content so CSS paint order is preserved.  Both insertion cursors are
   advanced by the number of border commands inserted. */
static bool layout_patch_decoration(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const LayoutBlockPaintPlan *plan, int outer_x, int outer_y,
    int outer_width, int content_bottom, int border_height,
    bool collapsed_table_cell, size_t *insertion_index_io,
    size_t *scroll_command_start_io)
{
    size_t rounded_border_index = plan->rounded_border_index;
    size_t shadow_index_start = plan->shadow_index_start;
    size_t shadow_command_count = plan->shadow_command_count;
    const uint32_t *border_colors = plan->border_colors;
    const uint8_t *border_alphas = plan->border_alphas;
    bool rounded_border = plan->rounded_border;
    size_t before_insertion_index = *insertion_index_io;
    size_t scroll_command_start = *scroll_command_start_io;
    /* The border-box height is only known now.  Each shadow layer inflated
       the border box by the same amount on all four sides, so the vertical
       inflation is recoverable from the horizontal one without retaining any
       per-layer bookkeeping. */
    for (size_t i = 0; i < shadow_command_count; i++) {
        DrawCommand *layer = &context->layout->commands[shadow_index_start + i];
        layer->height = layout_add_coordinate(
            content_bottom - outer_y, layer->width - outer_width);
        if (layer->image_fit != LAYOUT_SHADOW_OFFSET_STRIP) continue;
        /* The silhouette is the border box moved by one offset: keep only
           the part outside the box (CSS Backgrounds 7.1.1 clips it). */
        int height = content_bottom - outer_y;
        int offset_x = layer->x - outer_x;
        int offset_y = layer->y - outer_y;
        layer->type = DRAW_FILL_RECT;
        layer->image_fit = 0;
        layer->scale = 0;
        if (offset_x != 0) {
            int magnitude = offset_x < 0 ? -offset_x : offset_x;
            layer->width = magnitude < outer_width ? magnitude : outer_width;
            layer->x = offset_x < 0 ? outer_x + offset_x
                                    : outer_x + outer_width + offset_x
                                      - layer->width;
            layer->height = height;
        } else {
            int magnitude = offset_y < 0 ? -offset_y : offset_y;
            layer->height = magnitude < height ? magnitude : height;
            layer->y = offset_y < 0 ? outer_y + offset_y
                                    : outer_y + height + offset_y
                                      - layer->height;
        }
        if (layer->width <= 0 || layer->height <= 0) {
            layer->width = 0;
            layer->opacity_scale = 0;
        }
    }
    int box_height = content_bottom - outer_y;
    if (plan->background_index != (size_t) -1) {
        DrawCommand *background =
            &context->layout->commands[plan->background_index];
        int left, top, right, bottom;
        layout_background_insets(style, plan, plan->background_clip, &left,
                                 &top, &right, &bottom);
        background->height = box_height - top - bottom;
        layout_decoration_area(background, true);
    }
    layout_patch_layers(context, style, plan, outer_x, outer_y, outer_width,
                        box_height);
    if (rounded_border_index != (size_t) -1) {
        context->layout->commands[rounded_border_index].height =
            content_bottom - outer_y;
    }
    /* Longer lists of inset shadows are inserted in parts. */
    enum { INSET_SHADOWS = 4 };
    DrawCommand decoration_strokes[INSET_SHADOWS + 1 + LAYOUT_BORDER_STROKES];
    size_t decoration_stroke_count = 0;
    size_t box_shadow_count = stylesheet_box_shadow_count(
        context->sheet, style);
    if (plan->focus_inset_slot) {
        decoration_strokes[decoration_stroke_count++] = (DrawCommand) {
            .type = DRAW_STROKE_RECT, .text = (const char *) node, .x = outer_x, .y = outer_y,
            .width = outer_width, .height = content_bottom - outer_y,
            .scale = 1, .radius = plan->border_radius_code,
            .opacity_scale = UINT16_MAX, .image_fit = LAYOUT_STROKE_FOCUS_INSET
        };
    }
    for (size_t i = box_shadow_count; i-- > 0;) {
        const StyleBoxShadow *shadow = stylesheet_box_shadow(
            context->sheet, style, i);
        DrawCommand layer = {
            .x = outer_x, .y = outer_y, .width = outer_width,
            .height = content_bottom - outer_y,
            .radius = plan->border_radius_code
        };
        if (shadow == NULL || !layout_inset_shadow_command(
                style, shadow, !collapsed_table_cell, &layer)) continue;
        bool ring = layer.type == DRAW_STROKE_RECT
            && layer.image_fit == LAYOUT_STROKE_SOLID;
        if (!plan->focus_inset_slot || !ring) {
            if (decoration_stroke_count == INSET_SHADOWS) {
                if (!layout_insert_commands(context, before_insertion_index,
                                            decoration_strokes,
                                            decoration_stroke_count))
                    return false;
                before_insertion_index += decoration_stroke_count;
                scroll_command_start += decoration_stroke_count;
                decoration_stroke_count = 0;
            }
            decoration_strokes[decoration_stroke_count++] = layer;
            continue;
        }
        /* The slot keeps the border box it is found by. */
        DrawCommand *slot = &decoration_strokes[0];
        slot->color = layer.color;
        slot->scale = layer.scale;
        slot->opacity_scale = layer.opacity_scale;
    }
    size_t border_start = decoration_stroke_count;
    if (!rounded_border && !collapsed_table_cell) {
        const DrawCommand box = {
            .x = outer_x, .y = outer_y, .width = outer_width,
            .height = content_bottom - outer_y,
            .radius = plan->border_radius_code};
        const StylePaintStack *paint = stylesheet_paint_stack(
            context->sheet, computed_style_paint_stack_id(style));
        /* A border image takes four straight sides. */
        size_t sides = box.radius == 0 && paint != NULL
                && paint->border_image.stop_count != 0
            ? 0 : layout_border_strokes(context->sheet, style, &box,
                      &decoration_strokes[decoration_stroke_count]);
        decoration_stroke_count += sides;
        rounded_border = sides != 0;
    }
    if (!rounded_border && style->border.top > 0
        && computed_style_border_line(
               style, STYLE_BORDER_TOP) != STYLE_BORDER_NONE) {
        int collapsed_left_outset =
            collapsed_table_cell ? style->border.left / 2 : 0;
        int collapsed_right_outset =
            collapsed_table_cell
                ? style->border.right - style->border.right / 2 : 0;
        decoration_strokes[decoration_stroke_count++] = (DrawCommand) {
            .type = DRAW_FILL_RECT,
            .x = outer_x - collapsed_left_outset,
            .y = outer_y - (collapsed_table_cell
                            ? style->border.top / 2 : 0),
            .width = outer_width + collapsed_left_outset
                     + collapsed_right_outset,
            .height = style->border.top,
            .color = border_colors[STYLE_BORDER_TOP],
            .opacity_scale = alpha_opacity_scale(
                border_alphas[STYLE_BORDER_TOP])
        };
        layout_border_broken_line(
            &decoration_strokes[decoration_stroke_count - 1],
            computed_style_border_line(style, STYLE_BORDER_TOP),
            style->border.top);
        if (!collapsed_table_cell)
            layout_border_triangle(&decoration_strokes[decoration_stroke_count - 1],
                &style->border, STYLE_BORDER_TOP, outer_x, outer_y,
                outer_width, content_bottom - outer_y);
    }
    if (!rounded_border && style->border.bottom > 0
        && computed_style_border_line(
               style, STYLE_BORDER_BOTTOM) != STYLE_BORDER_NONE) {
        int collapsed_left_outset =
            collapsed_table_cell ? style->border.left / 2 : 0;
        int collapsed_right_outset =
            collapsed_table_cell
                ? style->border.right - style->border.right / 2 : 0;
        decoration_strokes[decoration_stroke_count++] = (DrawCommand) {
            .type = DRAW_FILL_RECT,
            .x = outer_x - collapsed_left_outset,
            .y = content_bottom
                 - (collapsed_table_cell
                    ? style->border.bottom / 2
                    : style->border.bottom),
            .width = outer_width + collapsed_left_outset
                     + collapsed_right_outset,
            .height = style->border.bottom,
            .color = border_colors[STYLE_BORDER_BOTTOM],
            .opacity_scale = alpha_opacity_scale(
                border_alphas[STYLE_BORDER_BOTTOM])
        };
        layout_border_broken_line(
            &decoration_strokes[decoration_stroke_count - 1],
            computed_style_border_line(style, STYLE_BORDER_BOTTOM),
            style->border.bottom);
        if (!collapsed_table_cell)
            layout_border_triangle(&decoration_strokes[decoration_stroke_count - 1],
                &style->border, STYLE_BORDER_BOTTOM, outer_x, outer_y,
                outer_width, content_bottom - outer_y);
    }
    if (!rounded_border && style->border.left > 0
        && (border_height > 0 || !collapsed_table_cell)
        && computed_style_border_line(
               style, STYLE_BORDER_LEFT) != STYLE_BORDER_NONE) {
        decoration_strokes[decoration_stroke_count++] = (DrawCommand) {
            .type = DRAW_FILL_RECT,
            .x = outer_x - (collapsed_table_cell
                            ? style->border.left / 2 : 0),
            .y = outer_y,
            .width = style->border.left,
            .height = border_height,
            .color = border_colors[STYLE_BORDER_LEFT],
            .opacity_scale = alpha_opacity_scale(
                border_alphas[STYLE_BORDER_LEFT])
        };
        layout_border_broken_line(
            &decoration_strokes[decoration_stroke_count - 1],
            computed_style_border_line(style, STYLE_BORDER_LEFT),
            style->border.left);
        if (!collapsed_table_cell)
            layout_border_triangle(&decoration_strokes[decoration_stroke_count - 1],
                &style->border, STYLE_BORDER_LEFT, outer_x, outer_y,
                outer_width, content_bottom - outer_y);
    }
    if (!rounded_border && style->border.right > 0
        && (border_height > 0 || !collapsed_table_cell)
        && computed_style_border_line(
               style, STYLE_BORDER_RIGHT) != STYLE_BORDER_NONE) {
        decoration_strokes[decoration_stroke_count++] = (DrawCommand) {
            .type = DRAW_FILL_RECT,
            .x = outer_x + outer_width
                 - (collapsed_table_cell
                    ? style->border.right / 2
                    : style->border.right),
            .y = outer_y,
            .width = style->border.right,
            .height = border_height,
            .color = border_colors[STYLE_BORDER_RIGHT],
            .opacity_scale = alpha_opacity_scale(
                border_alphas[STYLE_BORDER_RIGHT])
        };
        layout_border_broken_line(
            &decoration_strokes[decoration_stroke_count - 1],
            computed_style_border_line(style, STYLE_BORDER_RIGHT),
            style->border.right);
        if (!collapsed_table_cell)
            layout_border_triangle(&decoration_strokes[decoration_stroke_count - 1],
                &style->border, STYLE_BORDER_RIGHT, outer_x, outer_y,
                outer_width, content_bottom - outer_y);
    }
    if (!rounded_border)
        layout_border_image(context, style, decoration_strokes + border_start,
                            decoration_stroke_count - border_start, outer_x,
                            outer_y, outer_width, content_bottom - outer_y);
    const StyleBorderPicture *border = NULL;
    const ImageResource *picture = plan->rounded_border || collapsed_table_cell
        ? NULL : layout_border_picture(context, node, style, &border);
    if (picture != NULL) {
        const int box[4] = {outer_x, outer_y, outer_width,
                            content_bottom - outer_y};
        size_t pictures = 0;
        if (!layout_paint_border_picture(context, style, border, picture, box,
                                         before_insertion_index, &pictures))
            return false;
        decoration_stroke_count = border_start;
        scroll_command_start += pictures;
        *insertion_index_io += pictures;
        /* Inner shadows lie beneath the border. */
        if (!layout_insert_commands(context, before_insertion_index,
                                    decoration_strokes, border_start))
            return false;
        *insertion_index_io += border_start;
        *scroll_command_start_io = scroll_command_start + border_start;
        return true;
    }
    if (!layout_insert_commands(context, before_insertion_index,
                                decoration_strokes,
                                decoration_stroke_count)) {
        /* Reserving an invisible optimization must not make otherwise
           admissible author decoration fail. Insertion is transactional;
           retry without only the transparent placeholder, never a shadow. */
        if (!plan->focus_inset_slot || decoration_stroke_count == 0
            || decoration_strokes[0].opacity_scale != UINT16_MAX
            || !layout_insert_commands(context, before_insertion_index,
                                        decoration_strokes + 1,
                                        decoration_stroke_count - 1)) return false;
        decoration_stroke_count--;
    }
    before_insertion_index += decoration_stroke_count;
    scroll_command_start += decoration_stroke_count;
    *insertion_index_io = before_insertion_index;
    *scroll_command_start_io = scroll_command_start;
    return true;
}

bool layout_open_top_border(LayoutContext *context, size_t rounded,
                            size_t first, size_t *end, int border_width,
                            const LayoutOutsideParts *outside)
{
    DrawCommand pieces[2 * LAYOUT_BORDER_STROKES];
    size_t count = 0, from = rounded < first ? rounded : first;
    for (size_t i = from; i < *end
         && count + 2u <= sizeof(pieces) / sizeof(pieces[0]);
         i = i < first ? first : i + 1u) {
        DrawCommand *stroke = &context->layout->commands[i];
        DrawCommand line = *stroke;
        if (stroke->type == DRAW_STROKE_RECT
            && (stroke->image_fit == LAYOUT_STROKE_SOLID
                || stroke->image_fit == LAYOUT_STROKE_SIDES)) {
            unsigned sides[4];
            for (unsigned side = 0; side < 4u; side++)
                sides[side] = stroke->image_fit == LAYOUT_STROKE_SOLID
                    ? (unsigned) stroke->scale
                    : draw_command_stroke_side(stroke, side);
            bool top = stroke->image_fit == LAYOUT_STROKE_SOLID
                || stroke->letter_spacing <= 1;
            if (!top || sides[0] == 0) continue;
            int corner = style_border_radius_maximum(stroke->radius);
            line = (DrawCommand) {
                .type = DRAW_FILL_RECT, .x = stroke->x + corner,
                .y = stroke->y, .width = stroke->width - 2 * corner,
                .height = (int) sides[0], .color = stroke->color,
                .opacity_scale = stroke->opacity_scale,
                .z_index = stroke->z_index
            };
            sides[0] = 0;
            if (stroke->image_fit == LAYOUT_STROKE_SOLID)
                stroke->letter_spacing = 0;
            stroke->image_fit = LAYOUT_STROKE_SIDES;
            draw_command_set_stroke_sides(stroke, sides);
            if (stroke->letter_spacing == 1) stroke->opacity_scale = 0;
        } else if (i >= first && stroke->type != DRAW_STROKE_RECT
                   && stroke->y == outside->border_y
                   && stroke->height == border_width) {
            stroke->opacity_scale = 0;
            stroke->width = 0;
        } else {
            continue;
        }
        int right = line.x + line.width;
        if (outside->gap_left > line.x) {
            pieces[count] = line;
            pieces[count].width =
                (outside->gap_left < right ? outside->gap_left : right)
                - line.x;
            count++;
        }
        if (outside->gap_right < right) {
            pieces[count] = line;
            if (outside->gap_right > line.x)
                pieces[count].x = outside->gap_right;
            pieces[count].width = right - pieces[count].x;
            count++;
        }
    }
    if (count != 0
        && !layout_insert_commands(context, *end, pieces, count)) return false;
    *end += count;
    return true;
}

/* The browser's own frame is drawn as a thin rounded line at the edge of the
   border it reserves, whose rest shows the control's face. */
static void layout_native_frame_style(ComputedStyle *style, bool rounded)
{
    style->border = (StyleEdges) {1, 1, 1, 1};
    style->border_color = 0x767676;
    if (rounded) style->border_radius = 2;
}

static TILEFINCH_OUT_OF_LINE bool layout_emit_native_frame(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const ComputedStyle *parent,
    int outer_x, int outer_y, int outer_width,
    LayoutBlockPaintPlan *plan)
{
    ComputedStyle frame = *style;
    layout_native_frame_style(&frame, node->local_name != LXB_TAG_TEXTAREA);
    return layout_emit_decoration(context, node, &frame, parent, outer_x,
                                  outer_y, outer_width, plan);
}

static TILEFINCH_OUT_OF_LINE bool layout_patch_native_frame(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const LayoutBlockPaintPlan *plan, int outer_x, int outer_y,
    int outer_width, int content_bottom, int border_height,
    bool collapsed_table_cell, size_t *insertion_index_io,
    size_t *scroll_command_start_io)
{
    ComputedStyle frame = *style;
    layout_native_frame_style(&frame, node->local_name != LXB_TAG_TEXTAREA);
    return layout_patch_decoration(
        context, node, &frame, plan, outer_x, outer_y, outer_width,
        content_bottom, border_height, collapsed_table_cell,
        insertion_index_io, scroll_command_start_io);
}

bool layout_block_emit_decoration(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const ComputedStyle *parent,
    int outer_x, int outer_y, int outer_width,
    LayoutBlockPaintPlan *plan)
{
    return (layout_control_native_frame(node, style)
                ? layout_emit_native_frame : layout_emit_decoration)(
        context, node, style, parent, outer_x, outer_y, outer_width, plan);
}

bool layout_block_patch_decoration(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    const LayoutBlockPaintPlan *plan, int outer_x, int outer_y,
    int outer_width, int content_bottom, int border_height,
    bool collapsed_table_cell, size_t *insertion_index_io,
    size_t *scroll_command_start_io)
{
    return (layout_control_native_frame(node, style)
                ? layout_patch_native_frame : layout_patch_decoration)(
        context, node, style, plan, outer_x, outer_y, outer_width,
        content_bottom, border_height, collapsed_table_cell,
        insertion_index_io, scroll_command_start_io);
}
