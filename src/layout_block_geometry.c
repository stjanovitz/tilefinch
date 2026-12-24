/* Block-layout geometry: length resolution, paint-layer sizing, and box
   sizing (heights, min/max widths, replaced-content constraints).
   Split out of layout_block.c. */

#include "layout_block_internal.h"
#include "tilefinch/integer_math.h"

int tilefinch_mul_div_int_wide(int value, int multiplier, int denominator)
{
    int64_t wide = (int64_t) value * multiplier / denominator;
    if (wide > INT_MAX) return INT_MAX;
    if (wide < INT_MIN) return INT_MIN;
    return (int) wide;
}

int tilefinch_mul_div_round_wide(int value, int multiplier, int denominator,
                               bool round_up)
{
    const int64_t product = (int64_t) value * multiplier;
    int64_t quotient = product / denominator;
    /* The quotient is truncated toward zero, so its scaled magnitude
       cannot exceed the product's. This avoids a second wide division. */
    const bool inexact = quotient * denominator != product;
    if (inexact && (round_up ? product > 0 : product < 0))
        quotient += round_up ? 1 : -1;
    if (quotient > INT_MAX) return INT_MAX;
    if (quotient < INT_MIN) return INT_MIN;
    return (int) quotient;
}

bool resolve_computed_length(const Stylesheet *sheet, int value,
                                    bool percent, int reference,
                                    int *resolved)
{
    if (resolved == NULL) return false;
    /* Integral percentages retain the legacy small integer encoding. Mixed
       length-percentage expressions use a high tagged program reference. */
    if (percent && value > -1000000 && value < 1000000) {
        *resolved = tilefinch_mul_div_int(reference, value, 100);
        return true;
    }
    return style_length_resolve(sheet, value, reference, resolved);
}

int resolve_declared_length(const Stylesheet *sheet, int value,
                                   bool percent, int reference)
{
    int resolved = 0;
    (void) resolve_computed_length(sheet, value, percent, reference,
                                   &resolved);
    /* CSS sizing properties reject negative used values.  Packed mixed
       expressions cannot be clamped during cascade because their sign
       depends on the eventual percentage basis. */
    return resolved < 0 ? 0 : resolved;
}

void resolve_padding(const Stylesheet *sheet, ComputedStyle *style,
                            int containing_inline_width)
{
    if (style == NULL) return;
    int *edges[] = {&style->padding.top, &style->padding.right,
                    &style->padding.bottom, &style->padding.left};
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        int used = 0;
        if (!style_length_resolve(sheet, *edges[i],
                                  containing_inline_width, &used)
            || used < 0) used = 0;
        *edges[i] = used;
    }
}

void resolve_margin(const Stylesheet *sheet, ComputedStyle *style,
                    int containing_inline_width)
{
    if (style == NULL) return;
    int *edges[] = {&style->margin.top, &style->margin.right,
                    &style->margin.bottom, &style->margin.left};
    bool percentages[] = {
        style->margin_top_percent, style->margin_right_percent,
        style->margin_bottom_percent, style->margin_left_percent
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        if (!percentages[i]) continue;
        int used = 0;
        if (!resolve_computed_length(
                sheet, *edges[i], true, containing_inline_width, &used)) {
            used = 0;
        }
        *edges[i] = used;
    }
    style->margin_top_percent = false;
    style->margin_right_percent = false;
    style->margin_bottom_percent = false;
    style->margin_left_percent = false;
}

static int layout_length_fraction(const Stylesheet *sheet, int value,
                                  bool percent, int reference)
{
    if (!percent) return 0;
    if (value > -1000000 && value < 1000000) {
        if (value <= 0 || reference <= 0) return 0;
        return (int) ((int64_t) reference * value * 64 / 100)
            - tilefinch_mul_div_int(reference, value, 100) * 64;
    }
    return style_length_fraction(sheet, value, reference);
}

int layout_margin_fraction(const Stylesheet *sheet,
                           const ComputedStyle *style, int reference)
{
    return layout_length_fraction(sheet, style->margin.left,
                                  style->margin_left_percent, reference)
        + layout_length_fraction(sheet, style->margin.right,
                                 style->margin_right_percent, reference);
}

int layout_width_fraction(const Stylesheet *sheet, const ComputedStyle *style,
                          int value, bool percent, int reference, int outer)
{
    if (!percent) return 0;
    int width = resolve_declared_length(sheet, value, true, reference)
        + style->margin.left + style->margin.right;
    if (!style->box_sizing_border_box)
        width += style->padding.left + style->padding.right
            + style->border.left + style->border.right;
    return width != outer ? 0
        : layout_length_fraction(sheet, value, true, reference);
}

int layout_carry_fraction(int *position, int fraction)
{
    while (fraction <= -32) {
        --*position;
        fraction += 64;
    }
    while (fraction > 32) {
        ++*position;
        fraction -= 64;
    }
    return fraction;
}

void layout_block_style_paint_box_insets(const ComputedStyle *style,
                                         StylePaintBox box,
                                         int *left, int *top,
                                         int *right, int *bottom)
{
    *left = *top = *right = *bottom = 0;
    if (style == NULL || box == STYLE_PAINT_BOX_BORDER) return;
    *left = style->border.left;
    *top = style->border.top;
    *right = style->border.right;
    *bottom = style->border.bottom;
    if (box == STYLE_PAINT_BOX_CONTENT) {
        *left += style->padding.left;
        *top += style->padding.top;
        *right += style->padding.right;
        *bottom += style->padding.bottom;
    }
}

void layout_block_set_paint_layer_object_position(
    DrawCommand *command, const StylePaintLayer *layer)
{
    bool x_pixels =
        (layer->flags & STYLE_BACKGROUND_POSITION_PIXELS) != 0
        || (layer->position_edges
            & STYLE_PAINT_POSITION_X_PIXELS) != 0;
    bool y_pixels =
        (layer->flags & STYLE_BACKGROUND_POSITION_PIXELS) != 0
        || (layer->position_edges
            & STYLE_PAINT_POSITION_Y_PIXELS) != 0;
    bool from_right =
        (layer->position_edges
         & STYLE_PAINT_POSITION_FROM_RIGHT) != 0;
    bool from_bottom =
        (layer->position_edges
         & STYLE_PAINT_POSITION_FROM_BOTTOM) != 0;
    int x_percent = x_pixels ? (from_right ? 100 : 0)
                             : (from_right
                                ? 100 - layer->position_x
                                : layer->position_x);
    int y_percent = y_pixels ? (from_bottom ? 100 : 0)
                             : (from_bottom
                                ? 100 - layer->position_y
                                : layer->position_y);
    int x_offset = x_pixels
        ? (from_right ? -layer->position_x : layer->position_x) : 0;
    int y_offset = y_pixels
        ? (from_bottom ? -layer->position_y : layer->position_y) : 0;
    draw_command_set_object_position(
        command,
        style_object_position_encode(x_percent, x_offset),
        style_object_position_encode(y_percent, y_offset));
}

bool layout_declared_box_size(const Stylesheet *sheet,
                              const ComputedStyle *style, int reference,
                              int *width, int *height)
{
    if (style == NULL || !style->has_width || style->width_percent
        || computed_style_width_max_content(style)
        || computed_style_width_min_content(style)
        || !style->has_height || style->height_percent) return false;
    bool edges = style->padding.top != 0 || style->padding.right != 0
        || style->padding.bottom != 0 || style->padding.left != 0
        || style->border.top != 0 || style->border.right != 0
        || style->border.bottom != 0 || style->border.left != 0;
    return (!edges || style->box_sizing_border_box)
        && style_length_resolve(sheet, style->width, reference, width)
        && style_length_resolve(sheet, style->height, reference, height)
        && *width > 0 && *height > 0;
}

void layout_size_mask_visual(LayoutContext *context,
                             ImagePriorityTarget *target,
                             const ComputedStyle *style)
{
    if (context == NULL || target == NULL || style == NULL) return;
    const StylePaintStack *paint = stylesheet_paint_stack(
        context->sheet, computed_style_paint_stack_id(style));
    int width = 0, height = 0;
    if (paint == NULL || paint->mask_count != 1
        || !layout_declared_box_size(context->sheet, style,
                                     context->layout->viewport.css_width,
                                     &width, &height)) return;
    const StylePaintLayer *layer = &paint->masks[0];
    target->display_width =
        width > UINT16_MAX ? UINT16_MAX : (uint16_t) width;
    target->display_height =
        height > UINT16_MAX ? UINT16_MAX : (uint16_t) height;
    target->background_size_width = layer->width;
    target->background_size_height = layer->height;
    target->background_size_flags = layer->flags;
    target->background_fit = layer->fit;
    target->background_sized = true;
}

void layout_image_auto_size(const ImageResource *image, int area_width,
                            int area_height, int *width, int *height)
{
    int natural_width = image_resource_intrinsic_width(image);
    int natural_height = image_resource_intrinsic_height(image);
    *width = natural_width;
    *height = natural_height;
    if (image == NULL || !image->no_natural_size || natural_width <= 0
        || natural_height <= 0 || area_width <= 0 || area_height <= 0)
        return;
    if ((int64_t) area_width * natural_height
        <= (int64_t) area_height * natural_width) {
        *width = area_width;
        *height = layout_scale_dimension(area_width, natural_height,
                                         natural_width);
    } else {
        *height = area_height;
        *width = layout_scale_dimension(area_height, natural_width,
                                        natural_height);
    }
    if (*width < 1) *width = 1;
    if (*height < 1) *height = 1;
}

void layout_background_tile_size(unsigned flags, int width, int height,
                                 int area_width, int area_height,
                                 const ImageResource *image,
                                 int *tile_width, int *tile_height)
{
    bool width_auto = (flags & STYLE_BACKGROUND_WIDTH_AUTO) != 0;
    bool height_auto = (flags & STYLE_BACKGROUND_HEIGHT_AUTO) != 0;
    int resolved_width = width_auto ? 0
        : ((flags & STYLE_BACKGROUND_WIDTH_PERCENT) != 0
           ? layout_scale_dimension(area_width, width, 100) : width);
    int resolved_height = height_auto ? 0
        : ((flags & STYLE_BACKGROUND_HEIGHT_PERCENT) != 0
           ? layout_scale_dimension(area_height, height, 100) : height);
    int natural_width = image_resource_intrinsic_width(image);
    int natural_height = image_resource_intrinsic_height(image);
    if (width_auto && height_auto) {
        layout_image_auto_size(image, area_width, area_height,
                               &resolved_width, &resolved_height);
    } else if (width_auto && resolved_height > 0 && natural_height > 0) {
        resolved_width = layout_scale_dimension(
            resolved_height, natural_width, natural_height);
    } else if (height_auto && resolved_width > 0 && natural_width > 0) {
        resolved_height = layout_scale_dimension(
            resolved_width, natural_height, natural_width);
    }
    *tile_width = resolved_width < 1 ? 1 : resolved_width;
    *tile_height = resolved_height < 1 ? 1 : resolved_height;
}

/* Ceiling of value * numerator / denominator in 64 bits, saturating. */
static int layout_raster_scaled(int64_t value, int64_t numerator,
                                int64_t denominator)
{
    if (value <= 0 || numerator <= 0 || denominator <= 0) return 0;
    int64_t result = (value * numerator + denominator - 1) / denominator;
    return result > INT32_MAX ? INT32_MAX : (int) result;
}

bool layout_background_raster_size(
    uint8_t fit, uint8_t size_flags, int size_width, int size_height,
    int area_width, int area_height, int scale_numerator,
    int scale_denominator, int source_width, int source_height,
    int *width, int *height)
{
    if (width == NULL || height == NULL || area_width <= 0
        || area_height <= 0 || scale_numerator <= 0
        || scale_denominator <= 0 || source_width <= 0
        || source_height <= 0) return false;
    /* One tile in CSS pixels, as layout_block_decoration sizes it. */
    int tile_width = 0, tile_height = 0;
    bool stretch = false;
    if ((size_flags & STYLE_BACKGROUND_SIZE_EXPLICIT) != 0) {
        ImageResource natural = {
            .source_width = source_width, .source_height = source_height,
            .width = source_width, .height = source_height
        };
        layout_background_tile_size(size_flags, size_width, size_height,
                                    area_width, area_height, &natural,
                                    &tile_width, &tile_height);
        stretch = true;
    } else if (fit == LAYOUT_IMAGE_FIT_COVER
               || fit == LAYOUT_IMAGE_FIT_CONTAIN) {
        /* The larger (cover) or smaller (contain) of the two axis ratios. */
        bool width_rules = (int64_t) area_width * source_height
            >= (int64_t) area_height * source_width;
        if (fit == LAYOUT_IMAGE_FIT_CONTAIN) width_rules = !width_rules;
        if (width_rules) {
            tile_width = area_width;
            tile_height = layout_raster_scaled(
                area_width, source_height, source_width);
        } else {
            tile_height = area_height;
            tile_width = layout_raster_scaled(
                area_height, source_width, source_height);
        }
    } else if (fit == LAYOUT_IMAGE_FIT_STRETCH) {
        /* background-size: auto paints the natural size. */
        tile_width = source_width;
        tile_height = source_height;
    } else {
        return false;
    }
    int device_width = layout_raster_scaled(
        tile_width, scale_numerator, scale_denominator);
    int device_height = layout_raster_scaled(
        tile_height, scale_numerator, scale_denominator);
    if (device_width <= 0 || device_height <= 0) return false;
    if (stretch) {
        /* An explicit size may stretch the tile; keep the source aspect and
           cover the tile so neither axis is enlarged at paint. */
        bool width_rules = (int64_t) device_width * source_height
            >= (int64_t) device_height * source_width;
        if (width_rules) {
            device_height = layout_raster_scaled(
                device_width, source_height, source_width);
        } else {
            device_width = layout_raster_scaled(
                device_height, source_width, source_height);
        }
    }
    *width = device_width;
    *height = device_height;
    return true;
}

void layout_block_size_paint_image_command(
    DrawCommand *command, const StylePaintLayer *layer,
    const ImageResource *image, int area_width, int area_height)
{
    if (command == NULL || layer == NULL || image == NULL
        || area_width <= 0 || area_height <= 0) return;
    command->image_fit = layer->fit;
    if ((layer->flags & STYLE_BACKGROUND_SIZE_EXPLICIT) != 0) {
        int width = 0, height = 0;
        layout_background_tile_size(layer->flags, layer->width,
                                    layer->height, area_width, area_height,
                                    image, &width, &height);
        bool x_pixels =
            (layer->flags & STYLE_BACKGROUND_POSITION_PIXELS) != 0
            || (layer->position_edges
                & STYLE_PAINT_POSITION_X_PIXELS) != 0;
        bool y_pixels =
            (layer->flags & STYLE_BACKGROUND_POSITION_PIXELS) != 0
            || (layer->position_edges
                & STYLE_PAINT_POSITION_Y_PIXELS) != 0;
        int offset_x = x_pixels
            ? layer->position_x
            : (area_width - width) * layer->position_x / 100;
        int offset_y = y_pixels
            ? layer->position_y
            : (area_height - height) * layer->position_y / 100;
        if ((layer->position_edges
             & STYLE_PAINT_POSITION_FROM_RIGHT) != 0) {
            offset_x = area_width - width - offset_x;
        }
        if ((layer->position_edges
             & STYLE_PAINT_POSITION_FROM_BOTTOM) != 0) {
            offset_y = area_height - height - offset_y;
        }
        bool tile_x = (layer->flags & STYLE_BACKGROUND_NO_REPEAT_X) == 0;
        bool tile_y = (layer->flags & STYLE_BACKGROUND_NO_REPEAT_Y) == 0;
        command->image_fit =
            tile_x && tile_y ? LAYOUT_IMAGE_FIT_SPRITE_TILE_XY
            : (tile_x ? LAYOUT_IMAGE_FIT_SPRITE_TILE_X
               : (tile_y ? LAYOUT_IMAGE_FIT_SPRITE_TILE_Y
                         : LAYOUT_IMAGE_FIT_SPRITE));
        draw_command_set_image_offset(command, offset_x, offset_y);
        draw_command_set_image_sprite_size(command, width, height);
        return;
    }
    if (layer->fit != 0) {
        layout_block_set_paint_layer_object_position(command, layer);
        return;
    }
    int natural_width = 0, natural_height = 0;
    layout_image_auto_size(image, area_width, area_height,
                           &natural_width, &natural_height);
    bool x_pixels =
        (layer->flags & STYLE_BACKGROUND_POSITION_PIXELS) != 0
        || (layer->position_edges
            & STYLE_PAINT_POSITION_X_PIXELS) != 0;
    bool y_pixels =
        (layer->flags & STYLE_BACKGROUND_POSITION_PIXELS) != 0
        || (layer->position_edges
            & STYLE_PAINT_POSITION_Y_PIXELS) != 0;
    int offset_x = x_pixels
        ? layer->position_x
        : (area_width - natural_width) * layer->position_x / 100;
    int offset_y = y_pixels
        ? layer->position_y
        : (area_height - natural_height) * layer->position_y / 100;
    if ((layer->position_edges
         & STYLE_PAINT_POSITION_FROM_RIGHT) != 0) {
        offset_x = area_width - natural_width - offset_x;
    }
    if ((layer->position_edges
         & STYLE_PAINT_POSITION_FROM_BOTTOM) != 0) {
        offset_y = area_height - natural_height - offset_y;
    }
    bool tile_x = (layer->flags & STYLE_BACKGROUND_NO_REPEAT_X) == 0;
    bool tile_y = (layer->flags & STYLE_BACKGROUND_NO_REPEAT_Y) == 0;
    command->image_fit =
        tile_x && tile_y ? LAYOUT_IMAGE_FIT_SPRITE_TILE_XY
        : (tile_x ? LAYOUT_IMAGE_FIT_SPRITE_TILE_X
           : (tile_y ? LAYOUT_IMAGE_FIT_SPRITE_TILE_Y
                     : LAYOUT_IMAGE_FIT_SPRITE));
    draw_command_set_image_offset(command, offset_x, offset_y);
    if (image->no_natural_size)
        draw_command_set_image_sprite_size(command, natural_width,
                                           natural_height);
}


bool layout_bind_fixed_mask_image(const Stylesheet *sheet,
                                  DrawCommand *command,
                                  const ImageResource *image)
{
    if (command == NULL || command->type != DRAW_IMAGE
        || (command->font_family & LAYOUT_IMAGE_SLOT_MASK) == 0
        || command->image != NULL || !image_resource_available(image)
        || !image->is_mask || command->text_length > UINT8_MAX) return false;
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, (uint8_t) command->text_length);
    if (stack == NULL || stack->mask_count != 1
        || stack->masks[0].kind != STYLE_PAINT_IMAGE_URL) return false;
    command->text_length = 0;
    layout_block_size_paint_image_command(command, &stack->masks[0], image,
        command->width, command->height);
    command->image = image;
    return true;
}

/* The height an automatic block size takes from the box's width. */
static int style_ratio_height(const ComputedStyle *style, int width)
{
    if (style->aspect_width <= 0 || style->aspect_height <= 0 || width <= 0)
        return 0;
    int height = tilefinch_mul_div_int(
        width, style->aspect_height, style->aspect_width);
    return height > 1000000 ? 1000000 : height;
}

int style_pixel_height(const Stylesheet *sheet,
                              const ComputedStyle *style, int reference)
{
    if (style == NULL) return 0;
    if (!style->has_height) return style_ratio_height(style, reference);
    /* Percentage heights require a definite containing-block height. This
       layout pass tracks width but not that vertical constraint, so auto is
       the standards-compatible fallback here. */
    if (style->height_percent) return 0;
    int resolved = 0;
    return style_length_resolve(sheet, style->height, reference, &resolved)
           ? resolved : 0;
}

int layout_block_style_resolved_height(const Stylesheet *sheet,
                                       const ComputedStyle *style,
                                       int width_reference,
                                       int containing_height)
{
    if (style == NULL) return 0;
    if (style->has_height && style->height_percent) {
        /* A percentage of an unknown height is automatic. */
        if (containing_height <= 0)
            return style_ratio_height(style, width_reference);
        return resolve_declared_length(sheet, style->height, true,
                                       containing_height);
    }
    return style_pixel_height(sheet, style, width_reference);
}

int style_content_height(const Stylesheet *sheet,
                                const ComputedStyle *style,
                                int width_reference,
                                int containing_height)
{
    int declared = layout_block_style_resolved_height(sheet, style, width_reference,
                                         containing_height);
    int vertical_edges = style->padding.top + style->padding.bottom
                         + style->border.top + style->border.bottom;
    if (style->box_sizing_border_box && declared > 0) {
        declared -= vertical_edges;
        if (declared < 0) declared = 0;
    }
    int maximum_height = 0;
    bool has_maximum = style->max_height != STYLE_LENGTH_NONE
        && style->max_height != STYLE_LENGTH_MIN_CONTENT
        && (!style->max_height_percent || containing_height > 0)
        && resolve_computed_length(sheet, style->max_height,
                                   style->max_height_percent,
                                   containing_height, &maximum_height);
    if (has_maximum) {
        int maximum = style->box_sizing_border_box
                      ? maximum_height - vertical_edges
                      : maximum_height;
        if (maximum < 0) maximum = 0;
        /* max-height constrains an auto height after normal-flow content is
           measured; it does not turn auto into the maximum itself. */
        if (style->has_height && declared > maximum) declared = maximum;
    }
    int minimum_height = 0;
    if (!style->min_height_percent || containing_height > 0) {
        (void) resolve_computed_length(sheet, style->min_height,
                                       style->min_height_percent,
                                       containing_height, &minimum_height);
    }
    int minimum = style->box_sizing_border_box
                  ? minimum_height - vertical_edges : minimum_height;
    if (minimum < 0) minimum = 0;
    if (declared < minimum) declared = minimum;
    return declared;
}

int layout_block_resolve_positioned_inset(const Stylesheet *sheet, int value,
                                          uint8_t percent_mask,
                                          uint8_t edge, int reference)
{
    if ((percent_mask & edge) == 0) return value;
    int resolved = 0;
    return resolve_computed_length(sheet, value, true, reference, &resolved)
           ? resolved : 0;
}

int style_minimum_width(const Stylesheet *sheet,
                               const ComputedStyle *style,
                               int containing_width)
{
    if (style == NULL || style->min_width == STYLE_LENGTH_MIN_CONTENT
        || style->min_width == STYLE_LENGTH_MAX_CONTENT
        || style->min_width == STYLE_LENGTH_FIT_CONTENT) return 0;
    return resolve_declared_length(sheet, style->min_width,
                                   style->min_width_percent,
                                   containing_width);
}

bool style_maximum_width(const Stylesheet *sheet,
                                const ComputedStyle *style,
                                int containing_width, int *maximum)
{
    if (style == NULL || style->max_width == STYLE_LENGTH_NONE
        || style->max_width == STYLE_LENGTH_MIN_CONTENT
        || style->max_width == STYLE_LENGTH_MAX_CONTENT
        || style->max_width == STYLE_LENGTH_FIT_CONTENT
        || !resolve_computed_length(sheet, style->max_width,
                                    style->max_width_percent,
                                    containing_width, maximum)) return false;
    if (*maximum < 0) *maximum = 0;
    return true;
}

void constrain_replaced_content_size(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, const ComputedStyle *style,
    int containing_width, int containing_height,
    bool width_definite, bool height_definite, bool preserve_ratio,
    int *width, int *height)
{
    if (context == NULL || style == NULL || width == NULL || height == NULL
        || *width <= 0 || *height <= 0) return;
    int horizontal_edges = style->padding.left + style->padding.right
                           + style->border.left + style->border.right;
    int vertical_edges = style->padding.top + style->padding.bottom
                         + style->border.top + style->border.bottom;
    int original_width = *width;
    int original_height = *height;
    int border_width = original_width + horizontal_edges;
    border_width = constrain_border_box_width(
        context, node, parent, style, containing_width,
        border_width, NULL);
    int content_width = border_width - horizontal_edges;
    if (content_width < 0) content_width = 0;
    int content_height = original_height;
    if (preserve_ratio && content_width != original_width && !height_definite
        && original_width > 0) {
        content_height = layout_scale_dimension(
            original_height, content_width, original_width);
    }

    int maximum_height = 0;
    bool has_maximum =
        style->max_height != STYLE_LENGTH_NONE
        && style->max_height != STYLE_LENGTH_MIN_CONTENT
        && (!style->max_height_percent || containing_height > 0)
        && resolve_computed_length(
            context->sheet, style->max_height, style->max_height_percent,
            containing_height, &maximum_height);
    if (has_maximum) {
        int maximum = style->box_sizing_border_box
            ? maximum_height - vertical_edges : maximum_height;
        if (maximum < 0) maximum = 0;
        if (content_height > maximum) content_height = maximum;
    }
    int minimum_height = 0;
    if ((!style->min_height_percent || containing_height > 0)
        && resolve_computed_length(
            context->sheet, style->min_height, style->min_height_percent,
            containing_height, &minimum_height)) {
        int minimum = style->box_sizing_border_box
            ? minimum_height - vertical_edges : minimum_height;
        if (minimum < 0) minimum = 0;
        /* CSS sizing applies the minimum after the maximum. */
        if (content_height < minimum) content_height = minimum;
    }
    if (preserve_ratio && content_height != original_height && !width_definite
        && original_height > 0) {
        int ratio_width = layout_scale_dimension(
            original_width, content_height, original_height);
        int ratio_border = ratio_width + horizontal_edges;
        ratio_border = constrain_border_box_width(
            context, node, parent, style, containing_width,
            ratio_border, NULL);
        content_width = ratio_border - horizontal_edges;
        if (content_width < 0) content_width = 0;
    }
    *width = content_width;
    *height = content_height;
}

int constrain_border_box_width(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, const ComputedStyle *style,
    int containing_width, int candidate, bool *has_maximum)
{
    /* Content sizing must not feed this box's own max/min back into the
       intrinsic value being computed. Descendant constraints still apply. */
    if (node != NULL && node == context->intrinsic_constraint_node)
        return candidate;
    int edges = style->padding.left + style->padding.right
                + style->border.left + style->border.right;
    int maximum_width = 0;
    bool intrinsic_maximum = context->intrinsic_constraint_node == NULL
        && (style->max_width == STYLE_LENGTH_MIN_CONTENT
        || style->max_width == STYLE_LENGTH_MAX_CONTENT
        || style->max_width == STYLE_LENGTH_FIT_CONTENT);
    bool bounded = intrinsic_maximum || style_maximum_width(
        context->sheet, style, containing_width, &maximum_width);
    if (has_maximum != NULL) *has_maximum = bounded;
    if (bounded) {
        int maximum;
        if (intrinsic_maximum) {
            int measure_limit = style->max_width == STYLE_LENGTH_MAX_CONTENT
                ? LAYOUT_COORDINATE_LIMIT : containing_width;
            context->intrinsic_constraint_node = node;
            maximum = style->max_width == STYLE_LENGTH_MIN_CONTENT
                ? intrinsic_min_text_width_ignoring_own_width(
                      context, node, parent, measure_limit)
                : intrinsic_text_width(
                      context, node, parent, measure_limit);
            context->intrinsic_constraint_node = NULL;
            maximum += layout_own_margin_extra(context, node, parent, style)
                - style->margin.left - style->margin.right;
            if (maximum < 0) maximum = 0;
        } else {
            maximum = style->box_sizing_border_box
                      ? maximum_width : maximum_width + edges;
        }
        if (candidate > maximum) candidate = maximum;
    }
    /* CSS sizing resolves max first and min second, so a conflicting
       minimum wins. Keep that rule identical across formatting contexts. */
    if (!style->min_width_auto) {
        int minimum;
        bool intrinsic_minimum =
            style->min_width == STYLE_LENGTH_MIN_CONTENT
            || style->min_width == STYLE_LENGTH_MAX_CONTENT
            || style->min_width == STYLE_LENGTH_FIT_CONTENT;
        if (intrinsic_minimum && context->intrinsic_constraint_node == NULL) {
            int measure_limit = style->min_width == STYLE_LENGTH_MAX_CONTENT
                ? LAYOUT_COORDINATE_LIMIT : containing_width;
            context->intrinsic_constraint_node = node;
            minimum = style->min_width == STYLE_LENGTH_MIN_CONTENT
                ? intrinsic_min_text_width_ignoring_own_width(
                      context, node, parent, measure_limit)
                : intrinsic_text_width(
                      context, node, parent, measure_limit);
            context->intrinsic_constraint_node = NULL;
            minimum += layout_own_margin_extra(context, node, parent, style)
                - style->margin.left - style->margin.right;
            if (minimum < 0) minimum = 0;
        } else if (!intrinsic_minimum) {
            minimum = style_minimum_width(
                context->sheet, style, containing_width);
        } else {
            minimum = 0;
        }
        /* Intrinsic helpers return the complete border-box contribution
           (after margin removal above); only authored numeric content-box
           minima still need their padding and border added here. */
        if (!intrinsic_minimum && !style->box_sizing_border_box) {
            minimum += edges;
        }
        if (candidate < minimum) candidate = minimum;
    }
    /* An authored border-box size below its own padding and borders leaves
       a zero-sized content box; it cannot make the physical border box
       narrower than those edges. Keep this invariant shared by block,
       flex, grid, and native form-control layout. */
    if (candidate < edges) candidate = edges;
    return candidate > 0 ? candidate : 0;
}
