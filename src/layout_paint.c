/* Display-list infrastructure: command emission, paint order,
   spatial bands, sticky/fixed ranges, and visual-range transforms.
   Split out of layout.c. */

#include "clip_shape.h"
#include "layout_internal.h"
#include "layout_block_internal.h"
#include "tilefinch_compiler.h"

void layout_border_triangle(DrawCommand *command, const StyleEdges *borders,
                            unsigned side, int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535
        || borders->left < 0 || borders->top < 0
        || borders->right < 0 || borders->bottom < 0
        || (int64_t) borders->left + borders->right != width
        || (int64_t) borders->top + borders->bottom != height) return;
    /* A dashed or dotted side has no room to break up either. */
    command->type = DRAW_BORDER_TRIANGLE;
    command->scale = 0;
    command->x = x;
    command->y = y;
    command->width = width;
    command->height = height;
    command->text_length = (uint32_t) borders->left;
    command->font_size = borders->top;
    command->image_fit = (uint8_t) side;
}

void layout_mask_background_gradient(LayoutContext *context,
                                      const ComputedStyle *style,
                                      DrawCommand *command)
{
    if (style->background_image_kind != STYLE_BACKGROUND_IMAGE_GRADIENT)
        return;
    const StyleGradient *gradient = stylesheet_background_gradient(
        context->sheet, style);
    if (gradient != NULL) {
        /* This helper runs on a pre-normalized command before
           layout_add_command(); normalize around layout_set_command_gradient
           so transparent fallback stays UINT16_MAX -> 0 on insertion. */
        if (command->opacity_scale == UINT16_MAX) command->opacity_scale = 0;
        else if (command->opacity_scale == 0) command->opacity_scale = 256;
        layout_set_command_gradient(context->layout, command, gradient,
                                    (LayoutGradientTile) {0},
                                    layout_current_color(style));
        if (command->opacity_scale == 0) command->opacity_scale = UINT16_MAX;
    }
}
#include "tilefinch/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int scale_around_center(int value, int origin_twice,
                               uint16_t scale_q14)
{
    int64_t delta_twice = (int64_t) value * 2 - origin_twice;
    int64_t scaled_twice = origin_twice
        + delta_twice * scale_q14 / 16384;
    if (scaled_twice > (int64_t) INT_MAX * 2) return INT_MAX;
    if (scaled_twice < (int64_t) INT_MIN * 2) return INT_MIN;
    return (int) (scaled_twice < 0
                  ? (scaled_twice - 1) / 2 : (scaled_twice + 1) / 2);
}

static int scale_dimension(int value, uint16_t scale_q14)
{
    if (value <= 0 || scale_q14 == 0) return 0;
    int64_t scaled = ((int64_t) value * scale_q14 + 8192) / 16384;
    if (scaled > INT_MAX) return INT_MAX;
    return scaled < 1 ? 1 : (int) scaled;
}

/* Scales a 26.6 coordinate about an origin given in doubled pixels.
   Glyph positions (layout_bidi.c) and command geometry share it so a
   scaled run's glyphs stay on its commands. */
int scale_fixed_around_center(int value_fixed, int origin_twice,
                              uint16_t scale_q14)
{
    int64_t origin_fixed = (int64_t) origin_twice * 32;
    int64_t scaled = origin_fixed
        + ((int64_t) value_fixed - origin_fixed) * scale_q14 / 16384;
    return scaled > INT_MAX ? INT_MAX
           : (scaled < INT_MIN ? INT_MIN : (int) scaled);
}

static int bounded_origin_twice(int box_start, int box_size,
                                uint16_t encoded)
{
    int percent = style_object_position_percent(encoded);
    int offset = style_object_position_offset(encoded);
    int64_t coordinate = (int64_t) box_start
        + (int64_t) box_size * percent / 100 + offset;
    coordinate *= 2;
    if (coordinate > INT_MAX) return INT_MAX;
    if (coordinate < INT_MIN) return INT_MIN;
    return (int) coordinate;
}

void layout_transform_origin_twice(
    const Stylesheet *sheet, const ComputedStyle *style,
    int box_x, int box_y, int box_width, int box_height,
    int *origin_x_twice, int *origin_y_twice)
{
    uint16_t x = style_object_position_encode(50, 0);
    uint16_t y = style_object_position_encode(50, 0);
    const StylePaintStack *paint = style == NULL ? NULL
        : stylesheet_paint_stack(
              sheet, computed_style_paint_stack_id(style));
    if (paint != NULL
        && (paint->components
            & STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN) != 0) {
        x = paint->transform_origin_x;
        y = paint->transform_origin_y;
    }
    if (origin_x_twice != NULL) {
        *origin_x_twice = bounded_origin_twice(box_x, box_width, x);
    }
    if (origin_y_twice != NULL) {
        *origin_y_twice = bounded_origin_twice(box_y, box_height, y);
    }
}

static bool command_has_shadow_offset(const DrawCommand *command)
{
    return command->type == DRAW_SHADOW_RECT
        && (command->image_fit == LAYOUT_SHADOW_OUTSIDE_BOX
            || command->image_fit == LAYOUT_SHADOW_INSIDE_BOX);
}

/* The tiles of a gradient or picture grow with the command that shows
   them. */
static __attribute__((noinline)) void layout_scale_command_gradient(
    LayoutDocument *layout, DrawCommand *command, uint16_t scale_q14)
{
    size_t slot = 0;
    bool fill = draw_command_fill_gradient(command, &slot);
    if ((!fill && !draw_command_color_gradient(command, &slot))
        || slot >= layout->gradient_count) return;
    const LayoutGradient *entry = layout->gradients[slot];
    LayoutGradientTile tile = entry->tile;
    if (tile.width == 0 && tile.gap_x == 0 && tile.gap_y == 0) return;
    tile.x = scale_around_center(tile.x, 0, scale_q14);
    tile.y = scale_around_center(tile.y, 0, scale_q14);
    tile.width = scale_dimension(tile.width, scale_q14);
    tile.height = scale_dimension(tile.height, scale_q14);
    tile.gap_x = scale_dimension(tile.gap_x, scale_q14);
    tile.gap_y = scale_dimension(tile.gap_y, scale_q14);
    if (!layout_intern_gradient(layout, &entry->ramp, tile, &slot)) return;
    if (fill) draw_command_set_fill_gradient(command, slot);
    else draw_command_set_color_gradient(command, slot);
}

/* CSS transforms alter painted and hit-test geometry but do not change normal
   flow. Scale the already-built retained range around the resolved border-box
   transform origin, leaving its flow bottom untouched. */
void layout_scale_range(LayoutDocument *layout, size_t command_start,
                        size_t link_start, size_t control_start,
                        size_t node_box_start, int origin_x_twice,
                        int origin_y_twice, uint16_t scale_q14,
                        lxb_dom_node_t *source)
{
    if (scale_q14 == 16384) return;
    LayoutInlineFragments *fragments = layout->inline_fragments;
    for (size_t i = fragments == NULL ? 0 : fragments->count; i-- != 0;) {
        LayoutInlineFragment *f = &fragments->entries[i];
        if (f->command < command_start) break;
        if (source != NULL
            && !layout_node_within(f->node, source)) continue;
        f->x = scale_around_center(f->x, origin_x_twice, scale_q14);
        f->y = scale_around_center(f->y, origin_y_twice, scale_q14);
        f->width = scale_dimension(f->width, scale_q14);
        f->height = scale_dimension(f->height, scale_q14);
    }
    layout_bidi_scale_commands(
        layout, command_start, origin_x_twice, scale_q14);
    for (size_t i = command_start; i < layout->count; i++) {
        DrawCommand *command = &layout->commands[i];
        if (draw_command_turned(command)) {
            float scale = (float) scale_q14 / 16384.0f;
            const float matrix[4] = {scale, 0.0f, 0.0f, scale};
            layout_turn_command_span(layout, i, i + 1u, origin_x_twice,
                                     origin_y_twice, matrix);
            continue;
        }
        if (command->type == DRAW_TEXT) {
            int x_fixed = scale_fixed_around_center(
                draw_command_text_x_fixed(command), origin_x_twice,
                scale_q14);
            draw_command_set_text_x_fixed(command, x_fixed);
        } else {
            command->x = scale_around_center(command->x, origin_x_twice,
                                             scale_q14);
        }
        command->y = scale_around_center(command->y, origin_y_twice,
                                         scale_q14);
        command->width = scale_dimension(command->width, scale_q14);
        command->height = scale_dimension(command->height, scale_q14);
        if (command->type == DRAW_IMAGE
            && command->image_fit >= LAYOUT_IMAGE_FIT_SPRITE
            && command->image_fit <= LAYOUT_IMAGE_FIT_SPRITE_TILE_XY) {
            /* CSS transforms scale the background's image grid as well as
               its clipping box. Keeping authored tile sizes/offsets here
               would change repetition and crop, not magnify the image.
               Materialize natural sizing before scaling so nested
               transforms also scale it exactly once per ancestor. */
            int width = draw_command_image_sprite_width(command);
            int height = draw_command_image_sprite_height(command);
            if (width <= 0) width = image_resource_intrinsic_width(
                command->image);
            if (height <= 0) height = image_resource_intrinsic_height(
                command->image);
            if (width > 0 && height > 0) {
                draw_command_set_image_sprite_size(
                    command, scale_dimension(width, scale_q14),
                    scale_dimension(height, scale_q14));
            }
            draw_command_set_image_offset(
                command, scale_around_center(
                    draw_command_image_offset_x(command), 0, scale_q14),
                scale_around_center(
                    draw_command_image_offset_y(command), 0, scale_q14));
        }
        if (command->type != DRAW_TEXT && command->type != DRAW_IMAGE
            && command->type != DRAW_ROTATED_FILL) {
            command->radius = style_border_radius_scale(
                command->radius, scale_q14, 16384);
        }
        layout_scale_command_gradient(layout, command, scale_q14);
        if (command->type == DRAW_TEXT) {
            int64_t size_fixed =
                (int64_t) draw_command_text_font_size_fixed(command)
                * scale_q14 + 8192;
            size_fixed /= 16384;
            if (size_fixed > TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64) {
                size_fixed = TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64;
            }
            draw_command_set_text_font_size_fixed(command,
                                                   (int) size_fixed);
            if (draw_command_is_text_shadow(command)) {
                draw_command_set_text_shadow_blur(
                    command, scale_dimension(
                        draw_command_text_shadow_blur(command), scale_q14));
            }
            draw_command_set_text_letter_spacing_fixed(command,
                scale_around_center(draw_command_text_letter_spacing_fixed(command),
                    0, scale_q14));
            int underline_offset = 0;
            if (draw_command_text_underline_offset(
                    command, &underline_offset)) {
                draw_command_set_text_underline_offset(
                    command, scale_around_center(
                        underline_offset, 0, scale_q14));
            }
        }
        if (draw_command_has_rotated_basis(command)) {
            unsigned w = (unsigned) scale_dimension(
                draw_command_rotated_width(command), scale_q14);
            unsigned h = (unsigned) scale_dimension(
                draw_command_rotated_height(command), scale_q14);
            if (w > 65535u) w = 65535u;
            if (h > 65535u) h = 65535u;
            draw_command_set_rotated_extent(command, w, h);
            command->radius = scale_fixed_around_center(command->radius, 0, scale_q14);
            command->scale = scale_fixed_around_center(command->scale, 0, scale_q14);
        }
        if (command->type == DRAW_BORDER_TRIANGLE) {
            command->text_length = (uint32_t) scale_dimension(
                (int) command->text_length, scale_q14);
            command->font_size = scale_dimension(command->font_size, scale_q14);
        }
        if (command->type == DRAW_STROKE_RECT
            && command->image_fit == LAYOUT_STROKE_SIDES) {
            unsigned sides[4];
            for (unsigned side = 0; side < 4; side++) {
                int width = scale_dimension(draw_command_stroke_side(command, side), scale_q14);
                sides[side] = width > 65535 ? 65535u : (unsigned) width;
            }
            draw_command_set_stroke_sides(command, sides);
        }
        if (command->type == DRAW_TEXT
            || command->type == DRAW_STROKE_RECT
            || command->type == DRAW_SHADOW_RECT
            || (command->type == DRAW_IMAGE
                && command->image_fit != LAYOUT_IMAGE_FIT_ROTATED)) {
            if (command->type == DRAW_TEXT) {
                int scale = scale_dimension(draw_command_text_scale(command), scale_q14);
                if (scale > TILEFINCH_BITMAP_FONT_SCALE_LIMIT)
                    scale = TILEFINCH_BITMAP_FONT_SCALE_LIMIT;
                draw_command_set_text_scale(command, scale);
            } else command->scale = command->type == DRAW_IMAGE
                ? style_border_radius_scale(command->scale, scale_q14, 16384)
                : scale_dimension(command->scale, scale_q14);
        }
        if (command_has_shadow_offset(command)) {
            draw_command_set_shadow_offset(command,
                scale_around_center((int16_t) command->text_length, 0, scale_q14),
                scale_around_center((int16_t) (command->text_length >> 16), 0, scale_q14));
            command->font_size =
                scale_around_center(command->font_size, 0, scale_q14);
        }
    }
    for (size_t i = link_start; i < layout->link_count; i++) {
        LinkRegion *link = &layout->links[i];
        link->x = scale_around_center(link->x, origin_x_twice, scale_q14);
        link->y = scale_around_center(link->y, origin_y_twice, scale_q14);
        link->width = scale_dimension(link->width, scale_q14);
        link->height = scale_dimension(link->height, scale_q14);
    }
    for (size_t i = control_start; i < layout->control_count; i++) {
        ControlRegion *control = &layout->controls[i];
        control->x = scale_around_center(control->x, origin_x_twice,
                                         scale_q14);
        control->y = scale_around_center(control->y, origin_y_twice,
                                         scale_q14);
        control->width = scale_dimension(control->width, scale_q14);
        control->height = scale_dimension(control->height, scale_q14);
    }
    for (size_t i = node_box_start; i < layout->node_box_count; i++) {
        LayoutNodeBox *box = &layout->node_boxes[i];
        if (source != NULL && !layout_node_within(box->node, source)) continue;
        if (box->command_start < command_start
            || box->command_end > layout->count) continue;
        int x = scale_around_center(box->x, origin_x_twice, scale_q14);
        int y = scale_around_center(box->y, origin_y_twice, scale_q14);
        layout_record_box_transform(layout, box, x, y);
        box->x = x;
        box->y = y;
        box->width = scale_dimension(box->width, scale_q14);
        box->height = scale_dimension(box->height, scale_q14);
        box->client_width = scale_dimension(box->client_width, scale_q14);
        box->client_height = scale_dimension(box->client_height, scale_q14);
        box->content_width = scale_dimension(box->content_width, scale_q14);
        box->content_height = scale_dimension(box->content_height, scale_q14);
        box->scroll_x = scale_dimension(box->scroll_x, scale_q14);
        box->scroll_y = scale_dimension(box->scroll_y, scale_q14);
        int clip_radius_code = layout_node_box_clip_radius_code(layout, box);
        clip_radius_code = clip_shape_code_kind(clip_radius_code)
                != CLIP_SHAPE_CODE_NONE
            ? clip_shape_scale_code(clip_radius_code, scale_q14, 16384)
            : style_border_radius_scale(
                clip_radius_code, scale_q14, 16384);
        int clip_radius = style_border_radius_maximum(clip_radius_code);
        int clip_margin = scale_dimension(
            (int) layout_node_box_clip_margin(box), scale_q14);
        layout_node_box_set_clip_geometry(
            box, (unsigned) clip_radius, (unsigned) clip_margin,
            layout_node_box_clip_box(box));
        int inset_left = scale_dimension(box->clip_inset_left, scale_q14);
        int inset_top = scale_dimension(box->clip_inset_top, scale_q14);
        box->clip_inset_left = (uint8_t)
            (inset_left > UINT8_MAX ? UINT8_MAX : inset_left);
        box->clip_inset_top = (uint8_t)
            (inset_top > UINT8_MAX ? UINT8_MAX : inset_top);
        if (layout->node_clip_radius_codes != NULL) {
            layout->node_clip_radius_codes[i] =
                !style_border_radius_is_plain(clip_radius_code)
                        || clip_shape_code_kind(clip_radius_code)
                               != CLIP_SHAPE_CODE_NONE
                    ? clip_radius_code : 0;
        }
    }
}

static int rotate_floor_half(int64_t value)
{
    int64_t result = value >= 0 ? value / 2 : -((-value + 1) / 2);
    return result > INT_MAX ? INT_MAX
        : (result < INT_MIN ? INT_MIN : (int) result);
}

static int rotate_ceil_half(int64_t value)
{
    int64_t result = value >= 0 ? (value + 1) / 2 : -((-value) / 2);
    return result > INT_MAX ? INT_MAX
        : (result < INT_MIN ? INT_MIN : (int) result);
}

static void rotate_point_twice(int64_t x, int64_t y,
                               int origin_x_twice, int origin_y_twice,
                               unsigned quadrants,
                               int64_t *rx, int64_t *ry)
{
    int64_t dx = x * 2 - origin_x_twice;
    int64_t dy = y * 2 - origin_y_twice;
    if (quadrants == 1u) {
        *rx = (int64_t) origin_x_twice - dy;
        *ry = (int64_t) origin_y_twice + dx;
    } else if (quadrants == 2u) {
        *rx = (int64_t) origin_x_twice - dx;
        *ry = (int64_t) origin_y_twice - dy;
    } else {
        *rx = (int64_t) origin_x_twice + dy;
        *ry = (int64_t) origin_y_twice - dx;
    }
}

static void rotate_rect_quadrants(int *x, int *y, int *width, int *height,
                                  int origin_x_twice, int origin_y_twice,
                                  unsigned quadrants)
{
    int64_t xs[4], ys[4];
    int64_t right = (int64_t) *x + *width;
    int64_t bottom = (int64_t) *y + *height;
    rotate_point_twice(*x, *y, origin_x_twice, origin_y_twice,
                       quadrants, &xs[0], &ys[0]);
    rotate_point_twice(right, *y, origin_x_twice, origin_y_twice,
                       quadrants, &xs[1], &ys[1]);
    rotate_point_twice(right, bottom, origin_x_twice, origin_y_twice,
                       quadrants, &xs[2], &ys[2]);
    rotate_point_twice(*x, bottom, origin_x_twice, origin_y_twice,
                       quadrants, &xs[3], &ys[3]);
    int64_t min_x = xs[0], max_x = xs[0], min_y = ys[0], max_y = ys[0];
    for (unsigned i = 1; i < 4; i++) {
        if (xs[i] < min_x) min_x = xs[i];
        if (xs[i] > max_x) max_x = xs[i];
        if (ys[i] < min_y) min_y = ys[i];
        if (ys[i] > max_y) max_y = ys[i];
    }
    int left = rotate_floor_half(min_x);
    int top = rotate_floor_half(min_y);
    int right_px = rotate_ceil_half(max_x);
    int bottom_px = rotate_ceil_half(max_y);
    *x = left;
    *y = top;
    *width = right_px < left ? 0 : right_px - left;
    *height = bottom_px < top ? 0 : bottom_px - top;
}

/* Turns a box's clip insets and its clip corners or shape with it. The box
   still has its size from before the turn. */
static void rotate_box_clip(LayoutDocument *layout, size_t index,
                            unsigned quadrants)
{
    LayoutNodeBox *box = &layout->node_boxes[index];
    int32_t *code = layout->node_clip_radius_codes == NULL
        ? NULL : &layout->node_clip_radius_codes[index];
    if (code != NULL && clip_shape_code_kind(*code) != CLIP_SHAPE_CODE_NONE) {
        *code = clip_shape_rotate_code(*code, quadrants,
            box->width - 2 * box->clip_inset_left,
            box->height - 2 * box->clip_inset_top);
    } else if (code != NULL) {
        *code = style_border_radius_turn(*code, quadrants, false);
    }
    if ((quadrants & 1u) != 0) {
        uint8_t inset = box->clip_inset_left;
        box->clip_inset_left = box->clip_inset_top;
        box->clip_inset_top = inset;
    }
}

/* The renderer only draws a gradient, of a fill, a mask or glyphs, the way
   up it was laid out. */
static bool command_has_ramp(const DrawCommand *command)
{
    return draw_command_fill_gradient(command, NULL)
        || draw_command_color_gradient(command, NULL)
        || draw_command_mask_gradient(command, NULL);
}

/* The PSP display list is axis-aligned. Individual rotate therefore retains
   exact quarter turns: their painted bounds, hit regions, and descendants
   remain representable without an offscreen surface or per-command growth.
   Other angles are rejected by the property-value capability check. */
void layout_rotate_range_quadrants(LayoutDocument *layout,
                                   size_t command_start, size_t link_start,
                                   size_t control_start,
                                   size_t node_box_start,
                                   int origin_x_twice, int origin_y_twice,
                                   uint8_t quadrants,
                                   lxb_dom_node_t *source)
{
    if (layout == NULL || (quadrants &= 3u) == 0) return;
    LayoutInlineFragments *fragments = layout->inline_fragments;
    for (size_t i = fragments == NULL ? 0 : fragments->count; i-- != 0;) {
        LayoutInlineFragment *f = &fragments->entries[i];
        if (f->command < command_start) break;
        if (source != NULL
            && !layout_node_within(f->node, source)) continue;
        rotate_rect_quadrants(&f->x, &f->y, &f->width, &f->height,
                              origin_x_twice, origin_y_twice, quadrants);
    }
    static const int8_t cosines[4] = {1, 0, -1, 0}, sines[4] = {0, 1, 0, -1};
    const float matrix[4] = {cosines[quadrants], sines[quadrants],
                             -sines[quadrants], cosines[quadrants]};
    for (size_t i = command_start; i < layout->count; i++) {
        DrawCommand *command = &layout->commands[i];
        if (draw_command_turned(command) || command_has_ramp(command)) {
            layout_turn_command_span(layout, i, i + 1u, origin_x_twice,
                                     origin_y_twice, matrix);
            continue;
        }
        int old_text_x_fixed = command->type == DRAW_TEXT
            ? draw_command_text_x_fixed(command) : 0;
        unsigned combined = (draw_command_rotation_quadrants(command)
                             + quadrants) & 3u;
        rotate_rect_quadrants(
            &command->x, &command->y, &command->width, &command->height,
            origin_x_twice, origin_y_twice, quadrants);
        if (command->type == DRAW_STROKE_RECT
            && command->image_fit == LAYOUT_STROKE_SIDES) {
            unsigned sides[4];
            for (unsigned side = 0; side < 4; side++)
                sides[side] = draw_command_stroke_side(command, (side + 4u - quadrants) & 3u);
            draw_command_set_stroke_sides(command, sides);
            draw_command_set_only_stroke_side(
                command, (unsigned) command->letter_spacing - 1u + quadrants);
        }
        if (command->type == DRAW_FILL_RECT || command->type == DRAW_STROKE_RECT
            || command->type == DRAW_SHADOW_RECT)
            command->radius = style_border_radius_turn(command->radius, quadrants, false);
        if (command_has_shadow_offset(command)) {
            int dx = (int16_t) command->text_length;
            int dy = (int16_t) (command->text_length >> 16);
            for (unsigned turn = quadrants; turn != 0; turn--) {
                int across = -dy;
                dy = dx;
                dx = across;
            }
            draw_command_set_shadow_offset(command, dx, dy);
        }
        draw_command_set_rotation_quadrants(command, combined);
        if (command->type == DRAW_TEXT)
            layout_bidi_rebase_command(layout, i, old_text_x_fixed);
    }
    for (size_t i = link_start; i < layout->link_count; i++) {
        LinkRegion *link = &layout->links[i];
        rotate_rect_quadrants(
            &link->x, &link->y, &link->width, &link->height,
            origin_x_twice, origin_y_twice, quadrants);
    }
    for (size_t i = control_start; i < layout->control_count; i++) {
        ControlRegion *control = &layout->controls[i];
        rotate_rect_quadrants(
            &control->x, &control->y, &control->width, &control->height,
            origin_x_twice, origin_y_twice, quadrants);
    }
    for (size_t i = node_box_start; i < layout->node_box_count; i++) {
        LayoutNodeBox *box = &layout->node_boxes[i];
        if (source != NULL && !layout_node_within(box->node, source)) continue;
        if (box->command_start < command_start
            || box->command_end > layout->count) continue;
        int x = box->x, y = box->y, width = box->width, height = box->height;
        rotate_rect_quadrants(
            &x, &y, &width, &height,
            origin_x_twice, origin_y_twice, quadrants);
        layout_record_box_transform(layout, box, x, y);
        rotate_box_clip(layout, i, quadrants);
        box->x = x;
        box->y = y;
        box->width = width;
        box->height = height;
        if ((quadrants & 1u) != 0) {
            int temporary = box->client_width;
            box->client_width = box->client_height;
            box->client_height = temporary;
            temporary = box->content_width;
            box->content_width = box->content_height;
            box->content_height = temporary;
        }
    }
}

static void mirror_rect(int *x, int width, int origin_x_twice)
{
    int64_t left = (int64_t) origin_x_twice - *x - width;
    *x = left > INT_MAX ? INT_MAX : left < INT_MIN ? INT_MIN : (int) left;
}

/* Mirrors a range left to right about the transform origin. */
void layout_mirror_range(LayoutDocument *layout, size_t command_start,
                         size_t link_start, size_t control_start,
                         size_t node_box_start, int origin_x_twice,
                         lxb_dom_node_t *source)
{
    if (layout == NULL) return;
    LayoutInlineFragments *fragments = layout->inline_fragments;
    for (size_t i = fragments == NULL ? 0 : fragments->count; i-- != 0;) {
        LayoutInlineFragment *f = &fragments->entries[i];
        if (f->command < command_start) break;
        if (source != NULL
            && !layout_node_within(f->node, source)) continue;
        mirror_rect(&f->x, f->width, origin_x_twice);
    }
    for (size_t i = command_start; i < layout->count; i++) {
        DrawCommand *command = &layout->commands[i];
        if (draw_command_turned(command) || command_has_ramp(command)
            || command->type == DRAW_TEXT) {
            static const float over[4] = {-1.0f, 0.0f, 0.0f, 1.0f};
            layout_turn_command_span(layout, i, i + 1u, origin_x_twice, 0,
                                     over);
            continue;
        }
        unsigned turn = draw_command_rotation_quadrants(command);
        mirror_rect(&command->x, command->width, origin_x_twice);
        draw_command_set_rotation_quadrants(command, (4u - turn) & 3u);
        if (command->type == DRAW_IMAGE)
            command->font_italic ^= LAYOUT_COMMAND_FONT_ITALIC;
        else if (command->type == DRAW_BORDER_TRIANGLE) {
            unsigned width = (unsigned) ((turn & 1u) != 0
                ? command->height : command->width);
            if (command->text_length <= width)
                command->text_length = width - command->text_length;
            if ((command->image_fit & 1u) != 0) command->image_fit ^= 2u;
        } else if (command->type == DRAW_ROTATED_FILL) {
            /* The fill then starts from what was the far end of its first
               edge, which keeps its two edges in their order. */
            int width = ((turn & 1u) != 0 ? command->height : command->width)
                * 1024;
            int cosine = draw_command_rotated_cosine(command);
            int sine = draw_command_rotated_sine(command);
            int edge = (int) draw_command_rotated_width(command);
            command->radius = width - command->radius - edge * cosine / 16;
            command->scale += edge * sine / 16;
            draw_command_set_rotated_basis(command, cosine, -sine);
        } else {
            if (command_has_shadow_offset(command))
                draw_command_set_shadow_offset(command,
                    -(int16_t) command->text_length,
                    (int16_t) (command->text_length >> 16));
            command->radius = style_border_radius_turn(command->radius, 0, true);
        }
        if (command->type == DRAW_STROKE_RECT
            && command->image_fit == LAYOUT_STROKE_SIDES) {
            unsigned sides[4];
            for (unsigned side = 0; side < 4; side++)
                sides[side] = draw_command_stroke_side(
                    command, (side & 1u) != 0 ? side ^ 2u : side);
            draw_command_set_stroke_sides(command, sides);
            unsigned only = (unsigned) command->letter_spacing - 1u;
            draw_command_set_only_stroke_side(
                command, (only & 1u) != 0 ? only ^ 2u : only);
        }
    }
    for (size_t i = link_start; i < layout->link_count; i++)
        mirror_rect(&layout->links[i].x, layout->links[i].width,
                    origin_x_twice);
    for (size_t i = control_start; i < layout->control_count; i++)
        mirror_rect(&layout->controls[i].x, layout->controls[i].width,
                    origin_x_twice);
    for (size_t i = node_box_start; i < layout->node_box_count; i++) {
        LayoutNodeBox *box = &layout->node_boxes[i];
        if (source != NULL && !layout_node_within(box->node, source)) continue;
        if (box->command_start < command_start
            || box->command_end > layout->count) continue;
        int x = box->x;
        mirror_rect(&x, box->width, origin_x_twice);
        layout_record_box_transform(layout, box, x, box->y);
        box->x = x;
        if (layout->node_clip_radius_codes != NULL
            && clip_shape_code_kind(layout->node_clip_radius_codes[i])
                == CLIP_SHAPE_CODE_NONE)
            layout->node_clip_radius_codes[i] =
                style_border_radius_turn(layout->node_clip_radius_codes[i], 0, true);
    }
}

bool layout_append_gradient(LayoutDocument *layout,
                            const StyleGradient *gradient,
                            LayoutGradientTile tile)
{
    if (layout->gradient_count == LAYOUT_GRADIENT_LIMIT) return false;
    if (layout->gradient_count == layout->gradient_capacity) {
        size_t capacity = layout->gradient_capacity == 0
            ? 8u : layout->gradient_capacity * 2u;
        LayoutGradient **grown = budget_realloc(
            layout->budget, layout->gradients, capacity * sizeof(*grown));
        if (grown == NULL) return false;
        layout->gradients = grown;
        layout->gradient_capacity = capacity;
    }
    size_t stops = gradient->stop_count * sizeof(*gradient->stops);
    LayoutGradient *entry = budget_malloc(layout->budget,
                                          sizeof(*entry) + stops);
    if (entry == NULL) return false;
    entry->ramp = *gradient;
    entry->tile = tile;
    entry->ramp.stops = NULL;
    if (stops != 0) {
        StyleGradientStop *copy = (StyleGradientStop *) (entry + 1);
        memcpy(copy, gradient->stops, stops);
        for (unsigned i = 0; i < gradient->stop_count; i++)
            copy[i].argb = style_gradient_stop_color(gradient, i,
                                                     gradient->current);
        entry->ramp.stops = copy;
    }
    layout->gradients[layout->gradient_count++] = entry;
    return true;
}

static bool layout_gradient_equal(const LayoutGradient *entry,
                                  const StyleGradient *gradient,
                                  const LayoutGradientTile *tile)
{
    StyleGradient ramp = *gradient;
    ramp.stops = entry->ramp.stops;
    if (memcmp(&entry->ramp, &ramp, sizeof(ramp)) != 0
        || memcmp(&entry->tile, tile, sizeof(*tile)) != 0) return false;
    for (unsigned i = 0; i < ramp.stop_count; i++) {
        const StyleGradientStop *own = &ramp.stops[i];
        const StyleGradientStop *stop = &gradient->stops[i];
        if (own->position != stop->position || own->pixels != stop->pixels
            || own->argb != style_gradient_stop_color(gradient, i,
                                                      gradient->current))
            return false;
    }
    return true;
}

bool layout_command_looks_equal(const LayoutDocument *left,
                                const DrawCommand *command,
                                const LayoutDocument *right)
{
    size_t slot = command->text_length;
    if (draw_command_turned(command)
        && (slot >= left->turned_count || slot >= right->turned_count
            || memcmp(&left->turned[slot], &right->turned[slot],
                      sizeof(left->turned[slot])) != 0)) return false;
    command = layout_drawn_command(left, command);
    if ((draw_command_fill_gradient(command, &slot)
         || draw_command_color_gradient(command, &slot))
        && (slot >= left->gradient_count || slot >= right->gradient_count
            || !layout_gradient_equal(left->gradients[slot],
                                      &right->gradients[slot]->ramp,
                                      &right->gradients[slot]->tile)))
        return false;
    unsigned blend = draw_command_blend_code(command);
    if (blend != 0 && left->mix_blend_modes[blend - 1u]
                          != right->mix_blend_modes[blend - 1u]) return false;
    unsigned filter = draw_command_filter_code(command);
    if (filter != 0
        && (filter > left->color_filter_count
            || filter > right->color_filter_count
            || memcmp(left->color_filters[filter - 1u],
                      right->color_filters[filter - 1u],
                      sizeof(left->color_filters[0])) != 0)) return false;
    unsigned line = draw_command_text_paint_code(command);
    return line < LAYOUT_TEXT_LINE_CODE
        || (line - LAYOUT_TEXT_LINE_CODE < left->text_line_count
            && line - LAYOUT_TEXT_LINE_CODE < right->text_line_count
            && memcmp(&left->text_lines[line - LAYOUT_TEXT_LINE_CODE],
                      &right->text_lines[line - LAYOUT_TEXT_LINE_CODE],
                      sizeof(left->text_lines[0])) == 0);
}

bool layout_gradients_equal(const LayoutDocument *left,
                            const LayoutDocument *right)
{
    if (left->gradient_count != right->gradient_count
        || left->turned_count != right->turned_count
        || (left->turned_count != 0
            && memcmp(left->turned, right->turned,
                      left->turned_count * sizeof(*left->turned)) != 0))
        return false;
    for (size_t i = 0; i < left->gradient_count; i++)
        if (!layout_gradient_equal(left->gradients[i],
                                   &right->gradients[i]->ramp,
                                   &right->gradients[i]->tile)) return false;
    return true;
}

void layout_truncate_gradients(LayoutDocument *layout, size_t count)
{
    while (layout->gradient_count > count)
        budget_free(layout->budget,
                    layout->gradients[--layout->gradient_count]);
}

/* Boxes alike follow one another, so only the latest entries are searched. */
#define LAYOUT_GRADIENT_SEARCH 32u

bool layout_intern_gradient(LayoutDocument *layout,
                            const StyleGradient *gradient,
                            LayoutGradientTile tile, size_t *slot)
{
    size_t count = layout->gradient_count;
    for (size_t i = count;
         i != 0 && count - i < LAYOUT_GRADIENT_SEARCH; i--) {
        if (layout_gradient_equal(layout->gradients[i - 1u], gradient,
                                  &tile)) {
            *slot = i - 1u;
            return true;
        }
    }
    *slot = count;
    return layout_append_gradient(layout, gradient, tile);
}

void layout_set_command_gradient(LayoutDocument *layout, DrawCommand *command,
                                 const StyleGradient *gradient,
                                 LayoutGradientTile tile, uint32_t current)
{
    size_t slot = 0;
    StyleGradient ramp = *gradient;
    if ((ramp.flags & STYLE_GRADIENT_CURRENT_COLOR) != 0)
        ramp.current = current;
    if (layout_intern_gradient(layout, &ramp, tile, &slot)) {
        if (command->type == DRAW_FILL_RECT)
            draw_command_set_fill_gradient(command, slot);
        else draw_command_set_color_gradient(command, slot);
        return;
    }
    uint32_t average = style_gradient_average(gradient, current);
    unsigned scale = command->opacity_scale == UINT16_MAX
        ? 0u : command->opacity_scale > 256u ? 256u : command->opacity_scale;
    scale = scale * (average >> 24) / 255u;
    if ((command->type != DRAW_FILL_RECT)
        || (command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) == 0)
        command->color = average & UINT32_C(0x00ffffff);
    if (command->type == DRAW_FILL_RECT) command->image_fit = 0;
    command->opacity_scale = (uint16_t) scale;
}

static DrawCommand layout_normalize_command(DrawCommand command)
{
    if (command.opacity_scale == UINT16_MAX) command.opacity_scale = 0;
    else if (command.opacity_scale == 0) command.opacity_scale = 256;
    return command;
}

DrawCommand *layout_add_command(LayoutDocument *layout, DrawCommand command)
{
    command = layout_normalize_command(command);
    if (layout->count == layout->capacity) {
        size_t capacity = layout->capacity == 0 ? 128
                          : (layout->capacity < 4096
                             ? layout->capacity * 2
                             : layout->capacity + 4096);
        DrawCommand *commands = budget_realloc(layout->budget, layout->commands,
                                               capacity * sizeof(*commands));
        if (commands == NULL) return NULL;
        layout->commands = commands;
        layout->capacity = capacity;
    }
    layout->commands[layout->count] = command;
    return &layout->commands[layout->count++];
}

bool layout_image_shadow(LayoutContext *context, const ComputedStyle *style,
                         const DrawCommand *image)
{
    if (!computed_style_paint_stack_id(style)
        || (style->has_background && style->background_alpha == 255)
        || image->image_fit > LAYOUT_IMAGE_FIT_SCALE_DOWN) return true;
    const StylePaintStack *paint = stylesheet_paint_stack(
        context->sheet, computed_style_paint_stack_id(style));
    if (!paint || !paint->drop_shadow.argb) return true;
    const StyleBoxShadow *effect = &paint->drop_shadow;
    int pad = style_box_shadow_blur(effect);
    DrawCommand shadow = *image;
    if (image->width > INT_MAX - 2 * pad || image->height > INT_MAX - 2 * pad)
        return true;
    shadow.x = layout_add_coordinate(image->x, effect->offset_x - pad);
    shadow.y = layout_add_coordinate(image->y, effect->offset_y - pad);
    shadow.width += 2 * pad;
    shadow.height += 2 * pad;
    shadow.image_fit |= LAYOUT_IMAGE_DROP_SHADOW;
    shadow.font_weight = (uint8_t) pad;
    bool current = style_box_shadow_uses_current_color(effect);
    shadow.color = current ? style->color : effect->argb & 0xffffffu;
    shadow.opacity_scale = alpha_opacity_scale(
        current ? style->color_alpha : (uint8_t)(effect->argb >> 24));
    return layout_add_command(context->layout, shadow) != NULL;
}

/* Copies of the text that paint below it: its shadows, the first listed on
   top, then its stroke. */
#define TEXT_STROKE_COPIES 8u
#define TEXT_STROKE_REACH_LIMIT 16

/* A stroke straddles the outline. Copies of the glyphs moved outward by half
   its width show its outer half; the text covers its inner half. A reach
   under a pixel is a fainter pixel. False past the last copy. */
static bool layout_text_stroke_copy(const ComputedStyle *style,
                                    const StylePaintStack *paint, size_t at,
                                    DrawCommand *copy)
{
    static const int8_t direction[TEXT_STROKE_COPIES][2] = {
        {0, -1}, {1, 0}, {0, 1}, {-1, 0}, {1, -1}, {1, 1}, {-1, 1}, {-1, -1}
    };
    if (paint->text_stroke_width <= 1u) return false;
    unsigned reach_fixed = (paint->text_stroke_width - 1u) / 2u;
    int reach = (int) ((reach_fixed + 32u) / 64u);
    if (reach < 1) reach = 1;
    if (reach > TEXT_STROKE_REACH_LIMIT) reach = TEXT_STROKE_REACH_LIMIT;
    if (at >= (reach == 1 ? 4u : TEXT_STROKE_COPIES)) return false;
    uint32_t argb = paint->text_stroke_color == STYLE_TEXT_STROKE_COLOR_ARGB
        ? paint->text_stroke_argb
        : ((uint32_t) style->color_alpha << 24)
              | (style->color & UINT32_C(0x00ffffff));
    unsigned alpha = argb >> 24;
    if (reach_fixed < 64u) alpha = alpha * reach_fixed / 64u;
    if (alpha == 0) return false;
    int step = at < 4u ? reach : (reach * 181 + 128) / 256;
    copy->x = layout_add_coordinate(copy->x, direction[at][0] * step);
    copy->y = layout_add_coordinate(copy->y, direction[at][1] * step);
    copy->color = argb & UINT32_C(0x00ffffff);
    copy->opacity_scale = alpha_opacity_scale((uint8_t) alpha);
    draw_command_set_text_shadow_blur(copy, 0);
    return true;
}

/* Copy `at` of the ones below `text`; false past the last one. */
static bool layout_text_underlay(const LayoutContext *context,
                                 const ComputedStyle *style,
                                 const DrawCommand *text, size_t at,
                                 DrawCommand *copy)
{
    if (text->type != DRAW_TEXT) return false;
    const StylePaintStack *paint = stylesheet_paint_stack(
        context->sheet, computed_style_paint_stack_id(style));
    if (paint == NULL) return false;
    size_t count = (paint->components & STYLE_PAINT_COMPONENT_TEXT_SHADOW) != 0
        ? paint->text_shadow_count : 0;
    *copy = *text;
    if (at >= count)
        return layout_text_stroke_copy(style, paint, at - count, copy);
    const StyleBoxShadow *source = &paint->text_shadows[count - 1u - at];
    copy->x = layout_add_coordinate(copy->x, source->offset_x);
    copy->y = layout_add_coordinate(copy->y, source->offset_y);
    uint32_t argb = style_box_shadow_uses_current_color(source)
        ? ((uint32_t) style->color_alpha << 24)
          | (style->color & UINT32_C(0x00ffffff))
        : source->argb;
    copy->color = argb & UINT32_C(0x00ffffff);
    copy->opacity_scale = alpha_opacity_scale((uint8_t) (argb >> 24));
    draw_command_set_text_shadow_blur(copy, style_box_shadow_blur(source));
    return true;
}

bool layout_add_text_shadow_commands(
    LayoutContext *context, const ComputedStyle *style,
    const DrawCommand *text)
{
    /* The caller's command may be one of the table that grows here. */
    DrawCommand source = *text, copy;
    for (size_t at = 0;
         layout_text_underlay(context, style, &source, at, &copy); at++)
        if (layout_add_command(context->layout, copy) == NULL) return false;
    return true;
}

/* Shift every node box index at or after `index` by `count`. Boxes are
   recorded when their element finishes, so only the runs written while the
   inserting element was being laid out (its descendants, and boxes recorded
   again by a repeated layout) can reach the insertion point; the bounds
   skip every other run without reading its boxes. */
static void layout_insert_shift_node_boxes(LayoutDocument *layout,
                                           size_t index, size_t count)
{
    size_t boxes = layout->node_box_count;
    uint32_t *bounds = layout_run_bounds_for(
        &layout->node_box_command_bounds, boxes);
    for (size_t first = 0; first < boxes; first += LAYOUT_BOUND_RUN) {
        size_t run = first / LAYOUT_BOUND_RUN;
        if (bounds != NULL && bounds[run] < index) continue;
        size_t end = boxes - first < LAYOUT_BOUND_RUN
            ? boxes : first + LAYOUT_BOUND_RUN;
        uint32_t maximum = 0;
        for (size_t i = first; i < end; i++) {
            LayoutNodeBox *box = &layout->node_boxes[i];
            if (index <= box->command_start) box->command_start += count;
            if (index < box->command_end) box->command_end += count;
            if (index <= box->scroll_command_start) {
                box->scroll_command_start += count;
            }
            if (index < box->scroll_command_end) {
                box->scroll_command_end += count;
            }
            uint32_t box_maximum = layout_node_box_command_max(box);
            if (box_maximum > maximum) maximum = box_maximum;
        }
        layout->performance.command_insert_visits += end - first;
        if (bounds != NULL) bounds[run] = maximum;
    }
}

/* The same for the transient command index a link keeps until its line is
   flushed: only links of open lines carry one. */
static void layout_insert_shift_links(LayoutDocument *layout,
                                      size_t index, size_t count)
{
    size_t links = layout->link_count;
    uint32_t *bounds = layout_run_bounds_for(
        &layout->link_command_bounds, links);
    for (size_t first = 0; first < links; first += LAYOUT_BOUND_RUN) {
        size_t run = first / LAYOUT_BOUND_RUN;
        if (bounds != NULL && bounds[run] < index) continue;
        size_t end = links - first < LAYOUT_BOUND_RUN
            ? links : first + LAYOUT_BOUND_RUN;
        uint32_t maximum = 0;
        for (size_t i = first; i < end; i++) {
            LinkRegion *link = &layout->links[i];
            if (!link->transient_command) continue;
            size_t command_index =
                (size_t) (-(int64_t) link->z_index - 1);
            if (command_index >= index) {
                if (count <= (size_t) INT_MAX - 1u
                    && command_index
                       <= (size_t) INT_MAX - 1u - count) {
                    command_index += count;
                    link->z_index = -(int) (command_index + 1u);
                } else {
                    link->z_index = 0;
                    link->transient_command = 0;
                    continue;
                }
            }
            if (command_index > maximum) maximum = (uint32_t) command_index;
        }
        layout->performance.command_insert_visits += end - first;
        if (bounds != NULL) bounds[run] = maximum;
    }
}

bool layout_insert_commands(LayoutContext *context, size_t index,
                            const DrawCommand *commands, size_t count)
{
    if (context == NULL || context->layout == NULL
        || (commands == NULL && count != 0)) return false;
    if (count == 0) return true;
    LayoutDocument *layout = context->layout;
    if (index > layout->count) index = layout->count;
    size_t previous_count = layout->count;
    if (count > SIZE_MAX - previous_count
        || previous_count + count > UINT32_MAX) return false;
    for (size_t i = 0; i < count; i++) {
        if (layout_add_command(layout, commands[i]) != NULL) continue;
        layout->count = previous_count;
        return false;
    }
    if (index < previous_count) {
        memmove(layout->commands + index + count, layout->commands + index,
                (previous_count - index) * sizeof(*layout->commands));
        /* layout_add_command normalized the temporary appended copies before
           reserving the range. The shift necessarily overwrites those
           copies, so normalize the caller-owned values again instead of
           copying raw opacity sentinels into the middle of the list. */
        for (size_t i = 0; i < count; i++) {
            layout->commands[index + i] =
                layout_normalize_command(commands[i]);
        }
        layout_bidi_insert_commands(context, index, count);
        layout_adjust_inline_fragment_commands(layout, index, count);
        LayoutLineClamp *clamp = context->line_clamp;
        if (clamp != NULL) {
            if (index <= clamp->command_start) clamp->command_start += count;
            if (index < clamp->command_end) clamp->command_end += count;
        }
        for (size_t i = 0; i < layout->sticky_count; i++) {
            StickyRange *range = &layout->sticky_ranges[i];
            if (index <= range->command_start) range->command_start += count;
            if (index < range->command_end) range->command_end += count;
        }
        for (size_t i = 0; i < layout->fixed_count; i++) {
            FixedRange *range = &layout->fixed_ranges[i];
            if (index <= range->command_start) range->command_start += count;
            if (index < range->command_end) range->command_end += count;
        }
        layout_insert_shift_node_boxes(layout, index, count);
        layout_insert_shift_links(layout, index, count);
        /* The atomic inline boxes of the lines not yet flushed name their
           commands by index: an inline box's border, outline or later
           background fragment inserted before them must not leave a box's
           last command (a control's value, an image's alt text) outside
           the range the flush moves with the box. */
        for (size_t i = 0; i < context->line_atomics.count; i++) {
            LineAtomic *atomic = &context->line_atomics.entries[i];
            if (atomic->command_end == 0) continue;
            if (index <= atomic->command_start)
                atomic->command_start += (uint32_t) count;
            if (index < atomic->command_end)
                atomic->command_end += (uint32_t) count;
        }
        layout->performance.command_insert_visits +=
            context->stacking_context_count
            + context->visibility_range_count
            + context->positioned_range_count
            + context->generated_box_count;
        for (size_t i = 0; i < context->stacking_context_count; i++) {
            LayoutStackingContext *range = &context->stacking_contexts[i];
            if (index <= range->command_start) range->command_start += count;
            if (index < range->command_end) range->command_end += count;
            if (index < range->decoration_end) range->decoration_end += count;
        }
        for (size_t i = 0; i < context->visibility_range_count; i++) {
            LayoutVisibilityRange *range = &context->visibility_ranges[i];
            if (index <= range->command_start) range->command_start += count;
            if (index < range->command_end) range->command_end += count;
        }
        for (size_t i = 0; i < context->positioned_range_count; i++) {
            LayoutPositionedRange *range = &context->positioned_ranges[i];
            if (index <= range->start) range->start += (uint32_t) count;
            if (index < range->end) range->end += (uint32_t) count;
        }
        for (size_t i = 0; i < context->generated_box_count; i++) {
            LayoutGeneratedBox *range = &context->generated_boxes[i];
            if (index <= range->start) range->start += (uint32_t) count;
            if (index < range->end) range->end += (uint32_t) count;
        }
        /* An anchor moves with an insertion at it: that is the containing
           block's own border strokes or ::before content, which precede
           the deferred box in tree order. */
        for (size_t i = 0; i < context->positioned_height_job_count; i++) {
            size_t *anchor = &context->positioned_height_jobs[i].paint_anchor;
            if (index <= *anchor) *anchor += count;
        }
        if (context->anchors != NULL)
            layout_anchor_shift_paint_anchors(context, index, count);
        if (index <= context->deferred_in_place_anchor)
            context->deferred_in_place_anchor += count;
        if (index < context->deferred_in_place_end)
            context->deferred_in_place_end += count;
        for (size_t i = context->deferred_paint_count; i != 0; i--) {
            LayoutDeferredPaint *range = &context->deferred_paint[i - 1u];
            if (index > range->end) break;
            if (index <= range->anchor) range->anchor += (uint32_t) count;
            if (index <= range->start) range->start += (uint32_t) count;
            if (index < range->end) range->end += (uint32_t) count;
        }
    }
    return true;
}

/* Without memory for the record the block's background covers the float. */
__attribute__((noinline)) void layout_note_float_cover(
    LayoutContext *context, const lxb_dom_node_t *node,
    const FloatExclusion *floats, size_t count, int x, int y, int width,
    int height)
{
    size_t at = 0;
    while (at < count
           && (floats[at].node == NULL || floats[at].x >= x + width
               || floats[at].right <= x || floats[at].top >= y + height
               || floats[at].bottom <= y)) at++;
    if (at == count
        || context->float_cover_count == LAYOUT_DEFERRED_PAINT_LIMIT) return;
    if (context->float_cover_count == context->float_cover_capacity) {
        size_t capacity = context->float_cover_capacity == 0
            ? 8 : context->float_cover_capacity * 2u;
        LayoutFloatCover *covers = budget_realloc(
            context->layout->budget, context->float_covers,
            capacity * sizeof(*covers));
        if (covers == NULL) return;
        context->float_covers = covers;
        context->float_cover_capacity = capacity;
    }
    context->float_covers[context->float_cover_count++] =
        (LayoutFloatCover) {.block = node, .over = floats[at].node};
}

bool layout_record_deferred_paint(LayoutContext *context, size_t anchor,
                                  size_t start, size_t end,
                                  uint32_t sequence)
{
    if (end <= start || end > UINT32_MAX) return true;
    /* A box that stayed where its tree position put it is the next item
       at its anchor: boxes queued after it at that anchor follow it. A
       box queued before it holds the same anchor only because nothing was
       emitted in between, and precedes it. */
    if (anchor >= start
        || (anchor == context->deferred_in_place_anchor
            && start == context->deferred_in_place_end
            && sequence > context->deferred_in_place_sequence)) {
        context->deferred_in_place_anchor = anchor;
        context->deferred_in_place_end = end;
        context->deferred_in_place_sequence = sequence;
        return true;
    }
    /* Right after the last range, at its anchor and queued after it
       (out-of-flow siblings before the same item): moving both at once
       paints the same. */
    LayoutDeferredPaint *last = context->deferred_paint_count == 0 ? NULL
        : &context->deferred_paint[context->deferred_paint_count - 1u];
    if (last != NULL && last->anchor == anchor && last->end == start
        && sequence > context->deferred_last_sequence) {
        last->end = (uint32_t) end;
        context->deferred_last_sequence = sequence;
        return true;
    }
    if (context->deferred_paint_count == context->deferred_paint_capacity) {
        size_t capacity = context->deferred_paint_capacity == 0
            ? 8 : context->deferred_paint_capacity * 2u;
        LayoutDeferredPaint *ranges = budget_realloc(
            context->layout->budget, context->deferred_paint,
            capacity * sizeof(*ranges));
        if (ranges == NULL) return false;
        context->deferred_paint = ranges;
        context->deferred_paint_capacity = capacity;
    }
    context->deferred_paint[context->deferred_paint_count++] =
        (LayoutDeferredPaint) {
            .anchor = (uint32_t) anchor,
            .start = (uint32_t) start,
            .end = (uint32_t) end
        };
    context->deferred_last_sequence = sequence;
    return true;
}

bool layout_insert_command(LayoutContext *context, size_t index,
                           DrawCommand command)
{
    return layout_insert_commands(context, index, &command, 1);
}

bool layout_insert_text_shadow_commands(
    LayoutContext *context, const ComputedStyle *style,
    const DrawCommand *text, size_t index, size_t *inserted)
{
    DrawCommand source = *text, part[4];
    size_t total = 0, count;
    do {
        count = 0;
        while (count < 4u && layout_text_underlay(context, style, &source,
                                                  total + count, &part[count]))
            count++;
        if (count != 0
            && !layout_insert_commands(context, index + total, part, count))
            return false;
        total += count;
    } while (count == 4u);
    if (inserted != NULL) *inserted = total;
    return true;
}

uint16_t alpha_opacity_scale(uint8_t alpha)
{
    if (alpha == 0) return UINT16_MAX;
    return (uint16_t) (((unsigned) alpha * 256u + 127u) / 255u);
}

uint32_t blend_color_over(uint32_t foreground, uint8_t alpha,
                                 uint32_t background)
{
    unsigned inverse = 255u - alpha;
    unsigned red = (((foreground >> 16) & 255u) * alpha
                    + ((background >> 16) & 255u) * inverse + 127u) / 255u;
    unsigned green = (((foreground >> 8) & 255u) * alpha
                      + ((background >> 8) & 255u) * inverse + 127u) / 255u;
    unsigned blue = ((foreground & 255u) * alpha
                     + (background & 255u) * inverse + 127u) / 255u;
    return (red << 16) | (green << 8) | blue;
}

bool layout_add_sticky_range(LayoutDocument *layout, const StickyRange *range)
{
    if (layout->sticky_count == layout->sticky_capacity) {
        /* Past the stop a box stays in ordinary flow. */
        if (layout->sticky_capacity >= LAYOUT_STICKY_RANGE_LIMIT) return true;
        size_t capacity = layout->sticky_capacity == 0
                          ? 4 : layout->sticky_capacity * 2;
        StickyRange *ranges = budget_realloc(
            layout->budget, layout->sticky_ranges,
            capacity * sizeof(*ranges));
        if (ranges == NULL) return false;
        layout->sticky_ranges = ranges;
        layout->sticky_capacity = capacity;
    }
    layout->sticky_ranges[layout->sticky_count++] = *range;
    return true;
}

void layout_resolve_sticky_insets(StickyRange *range, const Stylesheet *sheet,
                                  int width, int height)
{
    const uint8_t mask = range->percent_mask;
    if (mask == 0) return;
    range->percent_mask = 0;
    int *insets[] = {&range->top, &range->bottom_inset, &range->left,
                     &range->right_inset};
    static const uint8_t edges[] = {
        STYLE_INSET_TOP_PERCENT, STYLE_INSET_BOTTOM_PERCENT,
        STYLE_INSET_LEFT_PERCENT, STYLE_INSET_RIGHT_PERCENT
    };
    for (unsigned i = 0; i < 4u; i++)
        if (*insets[i] != INT_MAX)
            *insets[i] = layout_block_resolve_positioned_inset(
                sheet, *insets[i], mask, edges[i], i < 2u ? height : width);
}

void layout_bound_sticky_ranges(LayoutContext *context, size_t start,
                                const LayoutNodeBox *box,
                                const ComputedStyle *style)
{
    LayoutDocument *layout = context->layout;
    /* The content box, of all that scrolls when the box is a scroller. */
    int left = box->x + style->border.left + style->padding.left;
    int top = box->y + style->border.top + style->padding.top;
    int right = layout_add_coordinate(
        box->x, box->clips_x && !box->clip_only_x
            ? layout_add_coordinate(style->border.left, box->content_width)
            : box->width - style->border.right) - style->padding.right;
    int bottom = layout_add_coordinate(
        box->y, box->clips_y && !box->clip_only_y
            ? layout_add_coordinate(style->border.top, box->content_height)
            : box->height - style->border.bottom) - style->padding.bottom;
    bool scrolls = ((box->clips_x && !box->clip_only_x)
                    || (box->clips_y && !box->clip_only_y))
        && !document_node_is_tag(box->node, LXB_TAG_HTML)
        && !document_node_is_tag(box->node, LXB_TAG_BODY);
    /* What this box holds is recorded last. */
    for (size_t i = layout->sticky_count;
         i-- > 0 && layout->sticky_ranges[i].command_start >= start;) {
        StickyRange *range = &layout->sticky_ranges[i];
        /* An empty box before this one starts at the same command. */
        if (range->command_start == start && range->command_end == start
            && !layout_node_within(range->node, box->node)) continue;
        if (scrolls && !range->in_scrollport) {
            /* A box sticks inside the padding of its scrollport. */
            range->in_scrollport = true;
            int port_w = box->client_width - style->padding.left
                - style->padding.right;
            int port_h = box->client_height - style->padding.top
                - style->padding.bottom;
            layout_resolve_sticky_insets(
                range, context->sheet,
                port_w > 0 ? port_w : 0, port_h > 0 ? port_h : 0);
            if (range->top != INT_MAX) range->top += style->padding.top;
            if (range->bottom_inset != INT_MAX)
                range->bottom_inset += style->padding.bottom;
            if (range->left != INT_MAX) range->left += style->padding.left;
            if (range->right_inset != INT_MAX)
                range->right_inset += style->padding.right;
        }
        if (range->bound) continue;
        range->bound = true;
        int down = layout_subtract_coordinate(
            bottom, layout_add_coordinate(range->bottom_y,
                                          range->maximum_offset));
        int up = layout_subtract_coordinate(
            layout_add_coordinate(top, range->minimum_offset),
            range->origin_y);
        int forth = layout_subtract_coordinate(
            right, layout_add_coordinate(range->right_x, range->maximum_x));
        int back = layout_subtract_coordinate(
            layout_add_coordinate(left, range->minimum_x), range->origin_x);
        range->maximum_offset = down > 0 ? down : 0;
        range->minimum_offset = up < 0 ? up : 0;
        range->maximum_x = forth > 0 ? forth : 0;
        range->minimum_x = back < 0 ? back : 0;

        /* A fixed descendant retained inside a finite sticky scene is a
           common server-rendered shell for a scroll-driven animation.  When
           author script cannot run, leaving that descendant viewport-fixed
           forever covers every later section.  Preserve ordinary fixed UI,
           but retire a fixed range whose complete command span belongs to
           this bounded scene once the scene itself has scrolled away. */
        for (size_t fixed_index = 0;
             fixed_index < layout->fixed_count; fixed_index++) {
            FixedRange *fixed = &layout->fixed_ranges[fixed_index];
            /* A clip-path box between the two moves with the sticky one. */
            if ((fixed->scroll_end != INT_MAX && fixed->clip_node == NULL)
                || fixed->command_start < range->command_start
                || fixed->command_end > range->command_end) continue;
            fixed->scroll_end = layout_add_coordinate(box->y, box->height);
        }
    }
}

static void sticky_range_translate(StickyRange *range, int dx, int dy)
{
    range->origin_x = layout_add_coordinate(range->origin_x, dx);
    range->right_x = layout_add_coordinate(range->right_x, dx);
    range->origin_y = layout_add_coordinate(range->origin_y, dy);
    range->bottom_y = layout_add_coordinate(range->bottom_y, dy);
}

bool add_fixed_range(LayoutDocument *layout, size_t start, size_t end,
                            size_t link_start, size_t link_end,
                            size_t control_start, size_t control_end,
                            int origin_y, int height, int inset,
                            bool from_bottom)
{
    if (start >= end) return true;
    if (layout->fixed_count == LAYOUT_FIXED_RANGE_LIMIT) {
        /* The deterministic fallback scrolls with the page. Its commands
           remain valid and no additional nested overlay work is retained. */
        return true;
    }
    if (layout->fixed_count == layout->fixed_capacity) {
        size_t capacity = layout->fixed_capacity == 0
                          ? 4 : layout->fixed_capacity * 2;
        FixedRange *ranges = budget_realloc(
            layout->budget, layout->fixed_ranges,
            capacity * sizeof(*ranges));
        if (ranges == NULL) return false;
        layout->fixed_ranges = ranges;
        layout->fixed_capacity = capacity;
    }
    layout->fixed_ranges[layout->fixed_count++] = (FixedRange) {
        .command_start = start,
        .command_end = end,
        .link_start = link_start,
        .link_end = link_end,
        .control_start = control_start,
        .control_end = control_end,
        .origin_y = origin_y,
        .height = height,
        .inset = inset,
        .scroll_end = INT_MAX,
        .from_bottom = from_bottom
    };
    /* A sticky box in here does not scroll away, nor what it holds
       (layout_bound_sticky_ranges). */
    for (size_t i = 0; i + 1u < layout->fixed_count; i++) {
        FixedRange *inner = &layout->fixed_ranges[i];
        if (inner->command_start >= start && inner->command_end <= end
            && inner->clip_node == NULL) inner->scroll_end = INT_MAX;
    }
    return true;
}

void layout_fixed_range_set_owner(LayoutDocument *layout,
                                  size_t command_start, lxb_dom_node_t *node,
                                  size_t box_start, bool placed_x,
                                  bool placed_y)
{
    if (layout->fixed_count == 0) return;
    FixedRange *range = &layout->fixed_ranges[layout->fixed_count - 1u];
    /* The range limit may have refused this one. */
    if (range->command_start != command_start
        || range->command_end != layout->count) return;
    range->node = node;
    range->box_start = box_start;
    range->box_end = layout->node_box_count;
    range->placed_x = placed_x;
    range->placed_y = placed_y;
}

void layout_positioned_clip_index_prepare(
    const LayoutDocument *layout, LayoutPositionedClipIndex *index)
{
    if (index == NULL) return;
    *index = (LayoutPositionedClipIndex) {
        .layout = layout,
        .node_box_count = layout == NULL ? 0 : layout->node_box_count,
        .complete = true
    };
    if (layout == NULL) return;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        if (layout->node_boxes[i].positioned_ancestor_distance == 0) continue;
        if (index->count == LAYOUT_POSITIONED_CLIP_INDEX_LIMIT
            || i > UINT32_MAX) {
            index->complete = false;
            memset(index->boxes, 0, sizeof(index->boxes));
            size_t last = layout->node_box_count - 1u;
            while ((last >> index->group_shift) >= LAYOUT_POSITIONED_CLIP_INDEX_LIMIT * 32u)
                index->group_shift++;
            for (size_t at = 0; at < layout->node_box_count; at++) {
                if (layout->node_boxes[at].positioned_ancestor_distance == 0) continue;
                size_t bit = at >> index->group_shift;
                index->boxes[bit / 32u] |= UINT32_C(1) << (bit % 32u);
            }
            return;
        }
        index->boxes[index->count++] = (uint32_t) i;
    }
}

bool layout_positioned_command_escapes_clip_indexed(
    const LayoutDocument *layout, size_t command_index,
    const LayoutNodeBox *clip_box, LayoutPositionedClipIndex *index)
{
    if (layout == NULL || clip_box == NULL || clip_box->node == NULL) {
        return false;
    }
    /* Deferred out-of-flow layout can place a positioned sibling's command
       inside an earlier normal-flow sibling's numeric command interval. A
       range check alone would then clip the sibling even though it is not a
       DOM descendant (a search submit button was painted underneath its
       overflow:hidden input wrapper). Recover the innermost positioned
       range first; unlike an arbitrary narrow box, it identifies the
       deferred subtree that made the numeric intervals overlap. */
    const LayoutNodeBox *positioned_owner = NULL;
    size_t positioned_span = SIZE_MAX;
    size_t owner_until = SIZE_MAX;
    bool snapshot = index != NULL && index->layout == layout
        && index->node_box_count == layout->node_box_count;
    bool indexed = snapshot && index->complete
        && index->count <= LAYOUT_POSITIONED_CLIP_INDEX_LIMIT;
    bool owner_cached = snapshot && index->owner_ready
        && (index->owner_command == command_index
            || (index->owner_command < command_index
                && command_index < index->owner_until));
    if (index != NULL && !snapshot) index->owner_ready = false;
    if (owner_cached) positioned_owner = index->command_owner;
    size_t cursor = 0, word = 0;
    uint32_t pending = 0;
    bool bitmap = snapshot && !index->complete;
    size_t group_end = 0;
    for (size_t visit = 0; !owner_cached && visit < layout->node_box_count; visit++) {
        size_t at;
        if (indexed) {
            if (cursor == index->count) break;
            at = index->boxes[cursor++];
        } else if (bitmap) {
            if (cursor == group_end) {
                while (pending == 0 && word < LAYOUT_POSITIONED_CLIP_INDEX_LIMIT)
                    pending = index->boxes[word++];
                if (pending == 0) break;
                size_t bit = (word - 1u) * 32u + (unsigned) __builtin_ctz(pending);
                pending &= pending - 1u;
                cursor = bit << index->group_shift;
                group_end = (bit + 1u) << index->group_shift;
            }
            if (cursor >= layout->node_box_count) break;
            at = cursor++;
        } else {
            at = cursor++;
        }
#ifndef TILEFINCH_NO_TRACE
        if (index != NULL) index->candidates_visited++;
#endif
        const LayoutNodeBox *candidate = &layout->node_boxes[at];
        if (candidate->positioned_ancestor_distance == 0) continue;
        if (command_index < candidate->command_start) {
            if (candidate->command_start < owner_until)
                owner_until = candidate->command_start;
            continue;
        }
        if (command_index >= candidate->command_end) continue;
        if (candidate->command_end < owner_until)
            owner_until = candidate->command_end;
        size_t span = candidate->command_end - candidate->command_start;
        if (positioned_owner == NULL || span < positioned_span) {
            positioned_owner = candidate;
            positioned_span = span;
        }
    }
    if (snapshot && !owner_cached) {
        index->command_owner = positioned_owner;
        index->owner_command = command_index;
        /* Start and end boundaries are the only places the innermost
           owner can change. Still check DOM ancestry for each clip. */
        index->owner_until = owner_until;
        index->owner_ready = true;
    }
    if (positioned_owner != NULL
        && !layout_node_within(positioned_owner->node, clip_box->node)) {
        /* A positioned ancestor can legitimately contain the clipping box;
           only a disjoint subtree escapes this clip. */
        return !layout_node_within(clip_box->node, positioned_owner->node);
    }
    if (positioned_owner != NULL && clip_box->clip_path_clip) {
        /* clip-path clips every descendant whatever its containing block.
           Only viewport-fixed content leaves the document-space clip; the
           fixed compositor applies this box's clip in viewport space. */
        for (size_t i = 0; i < layout->fixed_count; i++) {
            const FixedRange *range = &layout->fixed_ranges[i];
            if (command_index >= range->command_start
                && command_index < range->command_end
                && range->clip_node != NULL) return true;
        }
        return false;
    }
    if (positioned_owner != NULL) {
        const LayoutNodeBox *positioned = positioned_owner;
        /* A positioned descendant cannot re-enter a clip escaped by
           its containing block (e.g. an icon in a fixed toolbar).
           Carry the remaining distance just as scroll placement does. */
        unsigned distance = positioned->positioned_ancestor_distance;
        unsigned steps = 0;
        for (lxb_dom_node_t *ancestor = document_flat_parent(positioned->node);
             ancestor != NULL && steps < UINT8_MAX;
             ancestor = document_flat_parent(ancestor), steps++) {
            if (ancestor == clip_box->node) return distance > 1;
            if (distance > 0) distance--;
            if (distance == 0) {
                const LayoutNodeBox *parent = layout_box_for_node(layout, ancestor);
                if (parent) distance = parent->positioned_ancestor_distance;
            }
        }
    }
    return false;
}

bool layout_positioned_command_escapes_clip(
    const LayoutDocument *layout, size_t command_index,
    const LayoutNodeBox *clip_box)
{
    return layout_positioned_command_escapes_clip_indexed(
        layout, command_index, clip_box, NULL);
}

/* A fixed range nested inside the translated subtree keeps its viewport
   position. One that encloses the subtree (content of a fixed drawer being
   aligned inside it) is the coordinate space of the move, and must follow
   it like any other content, together with its clip boxes. */
static bool translate_fixed_range_nested(const FixedRange *range,
                                         size_t command_start,
                                         size_t command_end)
{
    return range->command_start >= command_start
        && range->command_end <= command_end
        && range->command_start < range->command_end;
}

void translate_node_subtree(LayoutDocument *layout,
                                   lxb_dom_node_t *node, int dx, int dy)
{
    LayoutNodeBox *root = layout_box_for_node_mutable(layout, node);
    if (root == NULL) return;
    size_t root_index = (size_t) (root - layout->node_boxes);
    if (layout->node_interaction_ranges == NULL
        || root_index >= layout->node_interaction_capacity) return;
    size_t command_start = root->command_start;
    size_t command_end = root->command_end;
    if (command_end > layout->count) command_end = layout->count;
    if (command_end - command_start > 2000u)
        tilefinch_platform_trace_step("layout-translate-subtree");
    bool has_nested_fixed = false;
    for (size_t fixed = 0; fixed < layout->fixed_count; fixed++) {
        if (translate_fixed_range_nested(
                &layout->fixed_ranges[fixed], command_start, command_end)) {
            has_nested_fixed = true;
            break;
        }
    }
    /* Visual-order glyphs hold absolute x: move them run by run with the
       commands, skipping the ones a nested fixed range keeps in place. */
    size_t moved_start = command_start;
    if (!has_nested_fixed) {
        for (size_t i = command_start; i < command_end; i++) {
            layout->commands[i].x += dx;
            layout->commands[i].y += dy;
        }
    } else {
        for (size_t i = command_start; i < command_end; i++) {
            bool viewport_fixed = false;
            for (size_t fixed = 0; fixed < layout->fixed_count; fixed++) {
                const FixedRange *range = &layout->fixed_ranges[fixed];
                if (translate_fixed_range_nested(
                        range, command_start, command_end)
                    && i >= range->command_start && i < range->command_end) {
                    viewport_fixed = true;
                    break;
                }
            }
            if (viewport_fixed) {
                layout_bidi_translate_commands(layout, moved_start, i, dx);
                moved_start = i + 1;
                continue;
            }
            layout->commands[i].x += dx;
            layout->commands[i].y += dy;
        }
    }
    layout_bidi_translate_commands(layout, moved_start, command_end, dx);
    for (size_t i = 0; i < layout->sticky_count; i++) {
        StickyRange *range = &layout->sticky_ranges[i];
        if (range->command_start >= command_start
            && range->command_end <= command_end)
            sticky_range_translate(range, dx, dy);
    }
    for (size_t i = 0; i < layout->fixed_count; i++) {
        FixedRange *range = &layout->fixed_ranges[i];
        if (range->scroll_end != INT_MAX
            && range->command_start >= command_start
            && range->command_end <= command_end) {
            range->scroll_end = layout_add_coordinate(range->scroll_end, dy);
        }
    }
    const uint32_t *interactions =
        layout->node_interaction_ranges
        + root_index * LAYOUT_NODE_INTERACTION_STRIDE;
    size_t link_start =
        interactions[LAYOUT_NODE_LINK_START] < layout->link_count
        ? interactions[LAYOUT_NODE_LINK_START] : layout->link_count;
    size_t link_end =
        interactions[LAYOUT_NODE_LINK_END] < layout->link_count
        ? interactions[LAYOUT_NODE_LINK_END] : layout->link_count;
    for (size_t i = link_start; i < link_end; i++) {
        bool viewport_fixed = false;
        if (has_nested_fixed) {
            for (size_t fixed = 0; fixed < layout->fixed_count; fixed++) {
                const FixedRange *range = &layout->fixed_ranges[fixed];
                if (translate_fixed_range_nested(
                        range, command_start, command_end)
                    && i >= range->link_start && i < range->link_end) {
                    viewport_fixed = true;
                    break;
                }
            }
        }
        if (viewport_fixed) continue;
        layout->links[i].x += dx;
        layout->links[i].y += dy;
    }
    size_t control_start =
        interactions[LAYOUT_NODE_CONTROL_START] < layout->control_count
        ? interactions[LAYOUT_NODE_CONTROL_START] : layout->control_count;
    size_t control_end =
        interactions[LAYOUT_NODE_CONTROL_END] < layout->control_count
        ? interactions[LAYOUT_NODE_CONTROL_END] : layout->control_count;
    for (size_t i = control_start; i < control_end; i++) {
        bool viewport_fixed = false;
        if (has_nested_fixed) {
            for (size_t fixed = 0; fixed < layout->fixed_count; fixed++) {
                const FixedRange *range = &layout->fixed_ranges[fixed];
                if (translate_fixed_range_nested(
                        range, command_start, command_end)
                    && i >= range->control_start && i < range->control_end) {
                    viewport_fixed = true;
                    break;
                }
            }
        }
        if (viewport_fixed) continue;
        layout->controls[i].x += dx;
        layout->controls[i].y += dy;
    }

    /*
     * Node boxes are appended post-order, so they are not a simple index
     * interval. Walk this subtree, slotted content included, and use the existing box hash rather
     * than testing every document box with another ancestor walk. Boxes of
     * a nested fixed element stay with its (unmoved) commands.
     */
    lxb_dom_node_t *at = node;
    while (at != NULL) {
        LayoutNodeBox *box = layout_box_for_node_mutable(layout, at);
        bool box_fixed = false;
        if (has_nested_fixed && box != NULL) {
            for (size_t fixed = 0; !box_fixed
                                   && fixed < layout->fixed_count; fixed++) {
                const FixedRange *range = &layout->fixed_ranges[fixed];
                box_fixed = translate_fixed_range_nested(
                        range, command_start, command_end)
                    && box->command_start >= range->command_start
                    && box->command_end <= range->command_end;
            }
        }
        if (box != NULL && !box_fixed
            && box->command_start >= command_start
            && box->command_end <= command_end
            /* A viewport-fixed box that paints nothing has no range. */
            && (at == node || box->positioned_ancestor_distance != UINT8_MAX
                || box->command_start != box->command_end)) {
            box->x += dx;
            box->y += dy;
        }
        if (!box_fixed)
            layout_move_node_inline_fragments(layout, at, dx, dy);
        lxb_dom_node_t *next = document_flat_first_child(at);
        while (next == NULL && at != NULL && at != node) {
            next = document_flat_next_sibling(at);
            if (next == NULL) at = document_flat_parent(at);
        }
        at = next;
    }
}


#define PAINT_TREE_NONE UINT32_MAX

typedef struct {
    uint32_t first_child;
    uint32_t next_sibling;
} PaintTreeNode;

_Static_assert(sizeof(PaintTreeNode) == 8,
               "paint-order transient node grew");

typedef struct {
    const LayoutDocument *layout;
    const LayoutContext *context;
    const uint32_t *owners;
    uint32_t root;
    /* Paint-source order of commands [rank_base, rank_limit) when deferred
       positioned boxes moved some of them (paint_deferred_ranks). */
    const uint32_t *rank;
    uint32_t rank_base;
    uint32_t rank_limit;
    /* Innermost LayoutContext.positioned_ranges record of each command, or
       NULL to keep positioned commands in source order. */
    const uint32_t *unit;
    /* The record enclosing each record, or PAINT_TREE_NONE. */
    const uint32_t *unit_parent;
} PaintTreeSortContext;

typedef struct {
    const lxb_dom_node_t *node;
    uint32_t context_plus_one;
} PaintContextMapEntry;

static int paint_tree_z_index(const PaintTreeSortContext *sort,
                              uint32_t node)
{
    if (node < sort->layout->count) {
        /* An effective z-index creates a context. Its value is also copied
           onto descendant commands for hit testing, but must not be applied
           a second time while sorting *inside* that context: doing so lets
           the ancestor's global z-index outrank a nested z-index sibling. */
        if (sort->owners[node] != sort->root) return 0;
        return sort->layout->commands[node].z_index;
    }
    return sort->context->stacking_contexts[
        node - sort->layout->count].z_index;
}

static uint32_t paint_command_rank(const PaintTreeSortContext *sort,
                                   uint32_t command)
{
    if (sort->rank == NULL || command < sort->rank_base
        || command >= sort->rank_limit) return command;
    return sort->rank_base + sort->rank[command - sort->rank_base];
}

static uint32_t paint_tree_source_order(
    const PaintTreeSortContext *sort, uint32_t node)
{
    return paint_command_rank(sort, node < sort->layout->count ? node
        : sort->context->stacking_contexts[
              node - sort->layout->count].command_start);
}

/* The paint unit of a positioned-phase node: a stacking context is its own;
   a command belongs to its innermost positioned box. */
static void paint_unit_range(const PaintTreeSortContext *sort, uint32_t node,
                             uint32_t *start, uint32_t *end)
{
    if (node >= sort->layout->count) {
        const LayoutStackingContext *range =
            &sort->context->stacking_contexts[node - sort->layout->count];
        *start = range->command_start;
        *end = range->command_end;
        return;
    }
    uint32_t unit = sort->unit[node];
    if (unit == PAINT_TREE_NONE) {
        *start = node;
        *end = node + 1u;
        return;
    }
    *start = sort->context->positioned_ranges[unit].start;
    *end = sort->context->positioned_ranges[unit].end;
}

/* The first command of the outermost positioned box that holds
   [start, end) and not [other_start, other_end): of two disjoint units,
   the one inside such a box paints with it, where that box paints. */
static uint32_t paint_unit_place(const PaintTreeSortContext *sort,
                                 uint32_t start, uint32_t end,
                                 uint32_t other_start, uint32_t other_end)
{
    uint32_t place = start;
    /* A stacking context that painted nothing can start past the last
       command, where no box holds it. */
    if (start >= sort->layout->count) return place;
    for (uint32_t unit = sort->unit[start]; unit != PAINT_TREE_NONE;
         unit = sort->unit_parent[unit]) {
        const LayoutPositionedRange *range =
            &sort->context->positioned_ranges[unit];
        if (range->start <= other_start && other_end <= range->end) break;
        if (range->start <= start && end <= range->end) place = range->start;
    }
    return place;
}

/* Positioned units paint in tree order, each box's own content before the
   units inside it. Ranges nest or are disjoint. Two disjoint units paint
   in the order of the boxes that hold each without the other; such a
   box's place is its first command's, which a deferred box takes from its
   anchor. Comparing the units' own first commands instead would order a
   box's child against an outside unit differently from the box itself. */
static int paint_unit_compare(const PaintTreeSortContext *sort,
                              uint32_t left, uint32_t right)
{
    uint32_t left_start, left_end, right_start, right_end;
    paint_unit_range(sort, left, &left_start, &left_end);
    paint_unit_range(sort, right, &right_start, &right_end);
    if (left_start == right_start && left_end == right_end) return 0;
    if (left_start <= right_start && right_end <= left_end) return -1;
    if (right_start <= left_start && left_end <= right_end) return 1;
    uint32_t left_rank = paint_command_rank(sort, paint_unit_place(
        sort, left_start, left_end, right_start, right_end));
    uint32_t right_rank = paint_command_rank(sort, paint_unit_place(
        sort, right_start, right_end, left_start, left_end));
    return left_rank < right_rank ? -1 : left_rank > right_rank;
}

static void paint_reverse_ranks(uint32_t *sequence, size_t from, size_t to)
{
    while (from + 1u < to) {
        uint32_t swap = sequence[from];
        sequence[from] = sequence[--to];
        sequence[to] = swap;
        from++;
    }
}

/* Range `at` to move: the deferred boxes in record order, then the
   decorations that go before a float, an outer block's before those of the
   blocks in it. */
static bool paint_moved_range(const LayoutDocument *layout,
                              const LayoutContext *context, size_t at,
                              LayoutDeferredPaint *range)
{
    if (at < context->deferred_paint_count) {
        *range = context->deferred_paint[at];
        return true;
    }
    at -= context->deferred_paint_count;
    const LayoutFloatCover *cover =
        &context->float_covers[context->float_cover_count - 1u - at];
    const LayoutNodeBox *block = layout_box_for_node(layout, cover->block);
    const LayoutNodeBox *over = layout_box_for_node(layout, cover->over);
    if (block == NULL || over == NULL
        || block->scroll_command_start <= block->command_start
        || block->scroll_command_start > layout->count
        || over->command_start >= block->command_start) return false;
    *range = (LayoutDeferredPaint) {
        .anchor = (uint32_t) over->command_start,
        .start = (uint32_t) block->command_start,
        .end = (uint32_t) block->scroll_command_start};
    return true;
}

/* Deferred positioned boxes (LayoutDeferredPaint) were laid out after
   their containing block, so their commands follow later siblings. Move
   each, in record order, to just before its anchor in a virtual sequence of
   the affected command window; records are post-order and nest, so every
   record's commands are contiguous there when it is moved. The blocks that
   lie under a float go before it the same way. Returns each window
   command's position, or NULL (physical order) without records or
   memory. */
static uint32_t *paint_deferred_ranks(const LayoutDocument *layout,
                                      const LayoutContext *context,
                                      uint32_t *base_out, uint32_t *limit_out)
{
    if (context == NULL) return NULL;
    size_t count = context->deferred_paint_count + context->float_cover_count;
    uint32_t base = UINT32_MAX;
    uint32_t limit = 0;
    LayoutDeferredPaint range;
    for (size_t i = 0; i < count; i++) {
        if (!paint_moved_range(layout, context, i, &range)) continue;
        if (range.anchor < base) base = range.anchor;
        if (range.end > limit) limit = range.end;
    }
    if (limit > layout->count || base >= limit) return NULL;
    size_t window = limit - base;
    uint32_t *sequence = budget_malloc(layout->budget,
                                       window * sizeof(*sequence));
    uint32_t *position = budget_malloc(layout->budget,
                                       window * sizeof(*position));
    if (sequence == NULL || position == NULL) {
        budget_free(layout->budget, sequence);
        budget_free(layout->budget, position);
        return NULL;
    }
    for (size_t i = 0; i < window; i++) {
        sequence[i] = (uint32_t) i;
        position[i] = (uint32_t) i;
    }
    for (size_t i = 0; i < count; i++) {
        if (!paint_moved_range(layout, context, i, &range)) continue;
        size_t start = range.start - base;
        size_t length = range.end - range.start;
        size_t first = position[start];
        for (size_t at = start + 1u; at < start + length; at++) {
            if (position[at] < first) first = position[at];
        }
        size_t target = position[range.anchor - base];
        if (target >= first || first + length > window) continue;
        /* Rotate [target, first + length) so the block leads it. */
        paint_reverse_ranks(sequence, target, first);
        paint_reverse_ranks(sequence, first, first + length);
        paint_reverse_ranks(sequence, target, first + length);
        for (size_t at = target; at < first + length; at++) {
            position[sequence[at]] = (uint32_t) at;
        }
    }
    budget_free(layout->budget, sequence);
    *base_out = base;
    *limit_out = limit;
    return position;
}

static unsigned paint_tree_group(const PaintTreeSortContext *sort,
                                 uint32_t node)
{
    bool positioned = node >= sort->layout->count;
    bool decoration = false;
    if (!positioned) {
        positioned = draw_command_has_positioned_phase(
            &sort->layout->commands[node]);
        uint32_t owner = sort->owners[node];
        if (owner != sort->root) {
            decoration = node < sort->context
                ->stacking_contexts[owner].decoration_end;
        }
    }
    if (decoration) return 0;
    int z_index = paint_tree_z_index(sort, node);
    if (z_index < 0) return 1;
    if (z_index > 0) return 4;
    return positioned ? 3 : 2;
}

static bool paint_tree_before(const PaintTreeSortContext *sort,
                              uint32_t left, uint32_t right)
{
    unsigned left_group = paint_tree_group(sort, left);
    unsigned right_group = paint_tree_group(sort, right);
    if (left_group != right_group) return left_group < right_group;
    if (left_group == 1 || left_group == 4) {
        int left_z = paint_tree_z_index(sort, left);
        int right_z = paint_tree_z_index(sort, right);
        if (left_z != right_z) return left_z < right_z;
    }
    if (left_group == 3 && sort->unit != NULL) {
        int unit = paint_unit_compare(sort, left, right);
        if (unit != 0) return unit < 0;
    }
    return paint_tree_source_order(sort, left)
        <= paint_tree_source_order(sort, right);
}

static uint32_t paint_tree_split(PaintTreeNode *nodes, uint32_t head,
                                 size_t width)
{
    if (head == PAINT_TREE_NONE) return PAINT_TREE_NONE;
    while (--width != 0 && nodes[head].next_sibling != PAINT_TREE_NONE) {
        head = nodes[head].next_sibling;
    }
    uint32_t next = nodes[head].next_sibling;
    nodes[head].next_sibling = PAINT_TREE_NONE;
    return next;
}

static bool paint_order_work(LayoutContext *context, size_t *work)
{
    (*work)++;
    if (context == NULL || (*work & (LAYOUT_BATCH_STRIDE - 1u)) != 0)
        return true;
    return layout_batch_cooperate(context, LAYOUT_BATCH_STRIDE);
}

static uint32_t paint_tree_merge(PaintTreeNode *nodes,
                                 uint32_t left, uint32_t right,
                                 const PaintTreeSortContext *sort,
                                 uint32_t *tail, LayoutContext *context,
                                 size_t *work, bool *ok)
{
    uint32_t head = PAINT_TREE_NONE;
    uint32_t *next = &head;
    uint32_t last = PAINT_TREE_NONE;
    while (left != PAINT_TREE_NONE || right != PAINT_TREE_NONE) {
        uint32_t selected;
        if (right == PAINT_TREE_NONE
            || (left != PAINT_TREE_NONE
                && paint_tree_before(sort, left, right))) {
            selected = left;
            left = nodes[left].next_sibling;
        } else {
            selected = right;
            right = nodes[right].next_sibling;
        }
        *next = selected;
        last = selected;
        next = &nodes[selected].next_sibling;
        if (!paint_order_work(context, work)) {
            *ok = false;
            return head;
        }
    }
    *next = PAINT_TREE_NONE;
    *tail = last;
    return head;
}

static uint32_t paint_tree_sort(PaintTreeNode *nodes, uint32_t head,
                                const PaintTreeSortContext *sort,
                                LayoutContext *context, size_t *work,
                                bool *ok)
{
    if (head == PAINT_TREE_NONE
        || nodes[head].next_sibling == PAINT_TREE_NONE) return head;
    for (size_t width = 1; width <= UINT32_MAX / 2u; width *= 2u) {
        uint32_t at = head;
        uint32_t sorted = PAINT_TREE_NONE;
        uint32_t sorted_tail = PAINT_TREE_NONE;
        size_t merges = 0;
        while (at != PAINT_TREE_NONE) {
            merges++;
            uint32_t left = at;
            uint32_t right = paint_tree_split(nodes, left, width);
            at = paint_tree_split(nodes, right, width);
            uint32_t merged_tail = PAINT_TREE_NONE;
            uint32_t merged = paint_tree_merge(
                nodes, left, right, sort, &merged_tail,
                context, work, ok);
            if (!*ok) return sorted;
            if (sorted == PAINT_TREE_NONE) sorted = merged;
            else nodes[sorted_tail].next_sibling = merged;
            sorted_tail = merged_tail;
        }
        head = sorted;
        if (merges <= 1) break;
    }
    return head;
}

/* Numbers the boxes that paint as units, in painting order, for
   layout_paint_compare. The first `shared` of them get one number. */
typedef struct {
    bool retained;
    size_t shared;
    size_t next;
} PaintUnitOrder;

static size_t paint_unit_number(const PaintUnitOrder *units)
{
    size_t order = units->next > units->shared
        ? units->next - units->shared : units->next != 0;
    return order > LAYOUT_POINTER_ORDER_LIMIT
        ? LAYOUT_POINTER_ORDER_LIMIT : order;
}

static __attribute__((noinline)) void paint_generated_order(
    LayoutDocument *layout, const PaintUnitOrder *units, size_t command)
{
    for (size_t i = 0; i < layout->fixed_count; i++) {
        FixedRange *range = &layout->fixed_ranges[i];
        if (range->generated && range->command_start == command)
            range->pointer_order = (uint16_t) paint_unit_number(units);
    }
}

static void paint_unit_order(LayoutDocument *layout, PaintUnitOrder *units,
                             lxb_dom_node_t *node, bool beneath)
{
    if (!units->retained || node == NULL) return;
    LayoutNodeBox *box = layout_box_for_node_mutable(layout, node);
    if (box == NULL || layout_box_pointer_order(box) != 0) return;
    units->next++;
    size_t order = paint_unit_number(units);
    box->pointer_order_high = (uint8_t) (order >> 8);
    box->pointer_order_low = (uint8_t) order;
    box->pointer_beneath = beneath;
}

bool build_paint_order(LayoutDocument *layout, LayoutContext *context)
{
    if (layout->count == 0) return true;
    size_t context_count = context == NULL
        ? 0 : context->stacking_context_count;
    if (layout->count > UINT32_MAX
        || context_count > UINT32_MAX - layout->count - 1u
        || context_count > SIZE_MAX / 2u) return false;
    size_t node_count = layout->count + context_count + 1u;
    if (node_count > SIZE_MAX / sizeof(PaintTreeNode)) return false;
    uint32_t root = (uint32_t) (node_count - 1u);
    uint32_t *order = budget_malloc(
        layout->budget, layout->count * sizeof(*order));
    PaintTreeNode *nodes = budget_malloc(
        layout->budget, node_count * sizeof(*nodes));
    uint32_t *stack = budget_malloc(
        layout->budget, (context_count + 1u) * sizeof(*stack));
    size_t context_map_capacity = 1u;
    while (context_map_capacity < context_count * 2u) {
        if (context_map_capacity > SIZE_MAX / 2u) {
            context_map_capacity = 0;
            break;
        }
        context_map_capacity *= 2u;
    }
    if (context_count != 0 && context_map_capacity == 0) {
        budget_free(layout->budget, stack);
        budget_free(layout->budget, nodes);
        budget_free(layout->budget, order);
        return false;
    }
    PaintContextMapEntry *context_map = context_count == 0 ? NULL
        : budget_calloc(layout->budget, context_map_capacity,
                        sizeof(*context_map));
    if (order == NULL || nodes == NULL || stack == NULL
        || (context_count != 0 && context_map == NULL)) {
        budget_free(layout->budget, context_map);
        budget_free(layout->budget, stack);
        budget_free(layout->budget, nodes);
        budget_free(layout->budget, order);
        return false;
    }
    layout_finish_work_slice(context);
    for (size_t i = 0; i < node_count; i++) {
        nodes[i].first_child = PAINT_TREE_NONE;
        nodes[i].next_sibling = PAINT_TREE_NONE;
    }
    for (size_t i = 0; i < layout->count; i++) order[i] = root;

    if (context_map != NULL) {
        size_t mask = context_map_capacity - 1u;
        for (size_t i = 0; i < context_count; i++) {
            /* Generated boxes use their originating element for ancestry,
               but are not that element's DOM stacking-context identity. */
            if (context->stacking_contexts[i].generated_pseudo) continue;
            const lxb_dom_node_t *node = context->stacking_contexts[i].node;
            size_t slot = layout_pointer_hash(node) & mask;
            while (context_map[slot].node != NULL) {
                slot = (slot + 1u) & mask;
            }
            context_map[slot].node = node;
            context_map[slot].context_plus_one = (uint32_t) i + 1u;
        }
    }

    size_t work = 0;
    uint32_t *rank = NULL;
    uint32_t *unit = NULL;
    uint32_t *unit_parent = NULL;
    /* Context records are appended post-order. Assign parents before
       children, then let the deepest range win command ownership. */
    for (size_t reverse = context_count; reverse != 0; reverse--) {
        size_t i = reverse - 1u;
        const LayoutStackingContext *range =
            &context->stacking_contexts[i];
        size_t end = range->command_end;
        if (end > layout->count) end = layout->count;
        for (size_t command = range->command_start;
             command < end; command++) {
            order[command] = (uint32_t) i;
            if (!paint_order_work(context, &work)) goto cancelled;
        }
    }

    /*
     * Commands are prepended in reverse source order. Contexts are linked
     * afterward and therefore remain ahead of equal-source commands, just as
     * in the former append-based tree. The stable merge sort decides every
     * observable paint phase.
     */
    for (size_t reverse = layout->count; reverse != 0; reverse--) {
        size_t i = reverse - 1u;
        uint32_t owner = order[i];
        uint32_t parent = owner == root
            ? root : (uint32_t) (layout->count + owner);
        nodes[i].next_sibling = nodes[parent].first_child;
        nodes[parent].first_child = (uint32_t) i;
        if (!paint_order_work(context, &work)) goto cancelled;
    }

    /* The post-order range stack is the common, allocation-free parent
       proof. Flex/grid moves or inserted decorations can make a valid child
       span cease to nest numerically, however. Only when the stack has no
       answer, recover the nearest context from actual DOM ancestry (the CSS
       relationship of record). This preserves the linear fast path and
       avoids treating a deferred positioned sibling as a root context. */
    size_t ancestry_work = 0;
    size_t context_stack_count = 0;
    for (size_t reverse = context_count; reverse != 0; reverse--) {
        size_t i = reverse - 1u;
        const LayoutStackingContext *range =
            &context->stacking_contexts[i];
        uint32_t node_index = (uint32_t) (layout->count + i);
        while (context_stack_count != 0) {
            size_t candidate_index = stack[context_stack_count - 1u];
            const LayoutStackingContext *candidate =
                &context->stacking_contexts[candidate_index];
            if (range->command_start >= candidate->command_start
                && range->command_end <= candidate->command_end
                && layout_node_within(range->node, candidate->node)) {
                break;
            }
            context_stack_count--;
            if (!paint_order_work(context, &work)) goto cancelled;
        }
        uint32_t parent = context_stack_count == 0
            ? root : (uint32_t) (
                layout->count + stack[context_stack_count - 1u]);
        if (parent == root) {
            lxb_dom_node_t *ancestor = range->node == NULL
                ? NULL : (range->generated_pseudo
                          ? range->node : document_flat_parent(range->node));
            while (ancestor != NULL) {
                size_t slot = layout_pointer_hash(ancestor)
                              & (context_map_capacity - 1u);
                while (context_map[slot].node != NULL) {
                    if (context_map[slot].node == ancestor) {
                        uint32_t candidate =
                            context_map[slot].context_plus_one - 1u;
                        parent = (uint32_t) (layout->count + candidate);
                        ancestor = NULL;
                        break;
                    }
                    slot = (slot + 1u) & (context_map_capacity - 1u);
                    if (!paint_order_work(context, &work)) goto cancelled;
                }
                if (ancestor == NULL) break;
                ancestor = document_flat_parent(ancestor);
                ancestry_work++;
                if (!paint_order_work(context, &work)) goto cancelled;
                if (ancestry_work >= LAYOUT_FALLBACK_VISIT_LIMIT) {
                    goto cancelled;
                }
            }
        }
        nodes[node_index].next_sibling = nodes[parent].first_child;
        nodes[parent].first_child = node_index;
        stack[context_stack_count++] = (uint32_t) i;
        if (!paint_order_work(context, &work)) goto cancelled;
    }
    budget_free(layout->budget, context_map);
    context_map = NULL;
    PaintTreeSortContext sort = {
        .layout = layout,
        .context = context,
        .owners = order,
        .root = root
    };
    rank = paint_deferred_ranks(layout, context, &sort.rank_base,
                                &sort.rank_limit);
    sort.rank = rank;
    if (context != NULL && context->positioned_range_count != 0
        && !context->positioned_ranges_lost) {
        unit = budget_malloc(layout->budget, layout->count * sizeof(*unit));
        unit_parent = budget_malloc(layout->budget,
            context->positioned_range_count * sizeof(*unit_parent));
        if (unit_parent == NULL) {
            budget_free(layout->budget, unit);
            unit = NULL;
        }
    }
    if (unit != NULL) {
        memset(unit, 0xff, layout->count * sizeof(*unit));
        /* Records are post-order: backwards, an enclosing box comes before
           the boxes in it, and the innermost one claims each command. What
           held a box's first command before it is the box enclosing it. */
        for (size_t reverse = context->positioned_range_count; reverse != 0;
             reverse--) {
            const LayoutPositionedRange *range =
                &context->positioned_ranges[reverse - 1u];
            size_t end = range->end < layout->count
                ? range->end : layout->count;
            unit_parent[reverse - 1u] = range->start < end
                ? unit[range->start] : PAINT_TREE_NONE;
            for (size_t command = range->start; command < end; command++) {
                unit[command] = (uint32_t) (reverse - 1u);
                if (!paint_order_work(context, &work)) goto cancelled;
            }
        }
        sort.unit = unit;
        sort.unit_parent = unit_parent;
    }
    for (size_t i = 0; i <= context_count; i++) {
        uint32_t node_index = i == context_count
            ? root : (uint32_t) (layout->count + i);
        bool ok = true;
        nodes[node_index].first_child = paint_tree_sort(
            nodes, nodes[node_index].first_child, &sort,
            context, &work, &ok);
        if (!ok) goto cancelled;
    }

    size_t stack_count = 0;
    size_t output = 0;
    PaintUnitOrder units = {0};
    /* If memory pressure refused the box index, don't fall back to a full
       box scan for every context: a press then takes the first box it
       finds. */
    if (context != NULL && layout->node_index != NULL
        && layout->node_index_count == layout->node_box_count) {
        size_t count = context_count
            + (unit == NULL ? 0 : context->positioned_range_count);
        units.retained = true;
        units.shared = count > LAYOUT_POINTER_ORDER_LIMIT
            ? count - LAYOUT_POINTER_ORDER_LIMIT : 0;
        for (size_t i = 0; i < layout->node_box_count; i++) {
            LayoutNodeBox *box = &layout->node_boxes[i];
            box->pointer_order_high = box->pointer_order_low = 0;
            box->pointer_beneath = 0;
        }
    }
    bool generated = false;
    for (size_t i = 0; i < layout->fixed_count; i++)
        generated |= layout->fixed_ranges[i].generated;
    uint32_t painted_unit = PAINT_TREE_NONE;
    uint32_t at = nodes[root].first_child;
    while (at != PAINT_TREE_NONE) {
        uint32_t next = nodes[at].next_sibling;
        if (at >= layout->count) {
            const LayoutStackingContext *range =
                &context->stacking_contexts[at - layout->count];
            paint_unit_order(layout, &units,
                             range->generated_pseudo ? NULL : range->node,
                             range->z_index < 0);
            if (next != PAINT_TREE_NONE) stack[stack_count++] = next;
            at = nodes[at].first_child;
            if (at == PAINT_TREE_NONE && stack_count != 0) {
                at = stack[--stack_count];
            }
            continue;
        }
        if (unit != NULL && unit[at] != painted_unit) {
            painted_unit = unit[at];
            if (painted_unit != PAINT_TREE_NONE)
                paint_unit_order(layout, &units,
                    context->positioned_ranges[painted_unit].node, false);
        }
        if (generated) paint_generated_order(layout, &units, at);
        order[output++] = at;
        at = next;
        if (at == PAINT_TREE_NONE && stack_count != 0) {
            at = stack[--stack_count];
        }
        if (!paint_order_work(context, &work)) goto cancelled;
    }
    if (output != layout->count) goto cancelled;
    if (context != NULL && (work & (LAYOUT_BATCH_STRIDE - 1u)) != 0
        && !layout_batch_cooperate(
               context, work & (LAYOUT_BATCH_STRIDE - 1u))) goto cancelled;
    budget_free(layout->budget, unit);
    budget_free(layout->budget, unit_parent);
    budget_free(layout->budget, rank);
    budget_free(layout->budget, stack);
    budget_free(layout->budget, nodes);
    layout->paint_order = order;
    layout->paint_order_count = layout->count;
    return true;

cancelled:
    budget_free(layout->budget, unit);
    budget_free(layout->budget, unit_parent);
    budget_free(layout->budget, rank);
    budget_free(layout->budget, context_map);
    budget_free(layout->budget, stack);
    budget_free(layout->budget, nodes);
    budget_free(layout->budget, order);
    return false;
}

static void draw_command_vertical_ink_bounds(const LayoutDocument *layout,
                                             const DrawCommand *command,
                                             int64_t *top, int64_t *bottom)
{
    int shadow_blur = draw_command_text_shadow_blur(command);
    *top = (int64_t) command->y - shadow_blur;
    *bottom = (int64_t) command->y + command->height + shadow_blur;
    int underline_offset = 0;
    if (command->type != DRAW_TEXT
        || (command->image_fit & LAYOUT_TEXT_DECORATION_UNDERLINE) == 0
        || !draw_command_text_underline_offset(
               command, &underline_offset)) return;
    const FontFace *face = draw_command_face(layout, command);
    int pixel_height_fixed = draw_command_text_font_size_fixed(command);
    if (pixel_height_fixed > TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64) {
        pixel_height_fixed = TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64;
    }
    if (pixel_height_fixed <= 0) return;
    int thickness = pixel_height_fixed >= 32 * 64 ? 2 : 1;
    int baseline = font_line_baseline_at_size(
        face, pixel_height_fixed, command->height);
    int zero = baseline > 0 ? baseline : command->height - thickness;
    int64_t underline_top = (int64_t) command->y + zero
                            + underline_offset;
    int64_t underline_bottom = underline_top + thickness;
    if (underline_top < *top) *top = underline_top;
    if (underline_bottom > *bottom) *bottom = underline_bottom;
}

static bool draw_commands_intersect(const LayoutDocument *layout,
                                    const DrawCommand *left,
                                    int64_t left_top, int64_t left_bottom,
                                    const DrawCommand *right)
{
    if ((int64_t) left->x >= (int64_t) right->x + right->width
        || (int64_t) right->x >= (int64_t) left->x + left->width)
        return false;
    int64_t right_top = 0, right_bottom = 0;
    draw_command_vertical_ink_bounds(
        layout, right, &right_top, &right_bottom);
    return left_top < right_bottom && right_top < left_bottom;
}

/* Range marking precedes the ordinary band-building checkpoints. Nested
   clips can revisit many commands, so count visits rather than just boxes. */
static bool spatial_range_work(LayoutContext *context, size_t *work)
{
    (*work)++;
    return context == NULL || (*work & 127u) != 0u
        || layout_index_poll(context, 128u);
}

/* Contexts with more commands stay in the tiles: a page whose whole content
   is stacked over a fixed backdrop still scrolls by copying tiles. */
#define LAYOUT_RAISED_CONTEXT_COMMANDS 512u
#define LAYOUT_RAISED_CONTEXTS 64u

typedef struct {
    size_t start, end;             /* commands */
    int64_t left, top, right, bottom;
} LayoutRaisedContext;

/* Drops the contexts that a command painted later, and left in the tiles,
   covers: raised, they would hide it. */
static bool layout_lower_covered(const LayoutDocument *layout,
                                 LayoutContext *context,
                                 LayoutRaisedContext *contexts, size_t count,
                                 uint64_t *raised, size_t *work)
{
    for (size_t at = 0; at < count; at++) {
        LayoutRaisedContext *box = &contexts[at];
        if ((*raised >> at & 1u) == 0) continue;
        box->left = box->top = INT64_MAX;
        box->right = box->bottom = INT64_MIN;
        for (size_t i = box->start; i < box->end; i++) {
            const DrawCommand *command = &layout->commands[i];
            int64_t top, bottom;
            draw_command_vertical_ink_bounds(layout, command, &top, &bottom);
            if (command->x < box->left) box->left = command->x;
            if ((int64_t) command->x + command->width > box->right)
                box->right = (int64_t) command->x + command->width;
            if (top < box->top) box->top = top;
            if (bottom > box->bottom) box->bottom = bottom;
            if (!spatial_range_work(context, work)) return false;
        }
    }
    uint64_t passed = 0;
    for (size_t order = layout->paint_order_count;
         order-- != 0 && (*raised & ~passed) != 0;) {
        size_t index = layout->paint_order[order];
        const DrawCommand *command = &layout->commands[index];
        uint64_t within = 0;
        for (size_t at = 0; at < count; at++)
            if (index >= contexts[at].start && index < contexts[at].end)
                within |= UINT64_C(1) << at;
        passed |= within;
        if (!spatial_range_work(context, work)) return false;
        if ((within & *raised) != 0 || command->opacity_scale == 0
            || (layout->command_flags[index] & LAYOUT_COMMAND_UNTILED) != 0)
            continue;
        int64_t top, bottom;
        draw_command_vertical_ink_bounds(layout, command, &top, &bottom);
        for (size_t at = 0; at < count; at++) {
            uint64_t bit = UINT64_C(1) << at;
            if ((*raised & ~passed & bit) != 0
                && command->x < contexts[at].right
                && (int64_t) command->x + command->width > contexts[at].left
                && top < contexts[at].bottom && bottom > contexts[at].top)
                *raised &= ~bit;
        }
    }
    return true;
}

/* Flags the stacking contexts with a positive z-index that follow a fixed or
   sticky layer in paint order, and the layer commands after the first. */
static __attribute__((noinline)) bool layout_mark_raised(
    LayoutDocument *layout, LayoutContext *context, size_t *work)
{
    if (context == NULL) return true;
    LayoutRaisedContext *contexts = NULL;
    uint64_t raised = 0;
    size_t count = 0, budget = 2u * LAYOUT_RAISED_CONTEXT_COMMANDS;
    bool complete = true;
    for (size_t i = 0; i < context->stacking_context_count
             && count < LAYOUT_RAISED_CONTEXTS; i++) {
        const LayoutStackingContext *stacking = &context->stacking_contexts[i];
        if (!spatial_range_work(context, work)) complete = false;
        if (!complete) break;
        if (stacking->z_index <= 0
            || stacking->command_end <= stacking->command_start
            || stacking->command_end - stacking->command_start
                > LAYOUT_RAISED_CONTEXT_COMMANDS) continue;
        if (contexts == NULL)
            contexts = budget_malloc(layout->budget, LAYOUT_RAISED_CONTEXTS
                                                     * sizeof(*contexts));
        /* Without memory they stay in the tiles. */
        if (contexts == NULL) return true;
        contexts[count].start = stacking->command_start;
        contexts[count++].end = stacking->command_end;
    }
    /* The first walk chooses the contexts, the second one flags what they
       and the layers over them paint. */
    for (unsigned walk = 0; complete && count != 0 && walk < 2u; walk++) {
        uint64_t seen = 0;
        uint8_t layers = 0;
        bool over_fixed = false;
        for (size_t order = 0; complete && order < layout->paint_order_count;
             order++) {
            size_t index = layout->paint_order[order];
            uint8_t *flags = &layout->command_flags[index];
            uint8_t layer = *flags & LAYOUT_COMMAND_UNTILED;
            if (!spatial_range_work(context, work)) complete = false;
            /* A closed menu's faded backdrop is over nothing. */
            if (layout->commands[index].opacity_scale == 0) continue;
            if (layer == 0 && !draw_command_has_positioned_phase(
                    &layout->commands[index])) continue;
            /* Sticky layers already keep their order among themselves. */
            bool follows = layer == LAYOUT_COMMAND_STICKY
                ? (layers & LAYOUT_COMMAND_FIXED) != 0 : layers != 0;
            /* A fixed layer keeps its cached paint under what is raised only
               over sticky ones before it. */
            bool raise = layer == LAYOUT_COMMAND_FIXED
                ? over_fixed : layer != 0 && (raised & seen) != 0;
            for (size_t at = 0;
                 at < count && layer != LAYOUT_COMMAND_FIXED; at++) {
                if (index < contexts[at].start || index >= contexts[at].end)
                    continue;
                uint64_t bit = UINT64_C(1) << at;
                size_t span = contexts[at].end - contexts[at].start;
                if (walk == 0 && (seen & bit) == 0 && follows
                    && span <= budget) {
                    raised |= bit;
                    budget -= span;
                }
                seen |= bit;
                raise |= (raised & bit) != 0;
            }
            if (raise) {
                if (walk != 0) *flags |= LAYOUT_COMMAND_RAISED;
                over_fixed |= (layers & LAYOUT_COMMAND_FIXED) != 0;
            }
            layers |= layer;
        }
        if (raised == 0) break;
        if (walk == 0 && complete)
            complete = layout_lower_covered(layout, context, contexts, count,
                                            &raised, work);
    }
    budget_free(layout->budget, contexts);
    return complete;
}

bool build_spatial_index(LayoutDocument *layout,
                                LayoutContext *context)
{
    if (layout->count == 0) return true;
    if (layout->count > UINT32_MAX) return false;
    layout->command_flags = budget_calloc(layout->budget, layout->count,
                                           sizeof(*layout->command_flags));
    if (layout->command_flags == NULL) return false;
    LayoutPositionedClipIndex positioned;
    bool positioned_prepared = false;
    size_t range_work = 0u;
    for (size_t range = 0; range < layout->fixed_count; range++) {
        if (!spatial_range_work(context, &range_work)) return false;
        size_t end = layout->fixed_ranges[range].command_end;
        if (end > layout->count) end = layout->count;
        for (size_t i = layout->fixed_ranges[range].command_start;
             i < end; i++) {
            layout->command_flags[i] |= LAYOUT_COMMAND_FIXED;
            if (!spatial_range_work(context, &range_work)) return false;
        }
    }
    /* Sticky content stays out of the tile index; the frame compositor
       paints it in every frame (render_paint_sticky_overlays). A fixed
       descendant keeps its fixed-layer paint. */
    for (size_t range = 0; range < layout->sticky_count; range++) {
        if (!spatial_range_work(context, &range_work)) return false;
        size_t end = layout->sticky_ranges[range].command_end;
        if (end > layout->count) end = layout->count;
        for (size_t i = layout->sticky_ranges[range].command_start;
             i < end; i++) {
            if ((layout->command_flags[i] & LAYOUT_COMMAND_FIXED) == 0)
                layout->command_flags[i] |= LAYOUT_COMMAND_STICKY;
            if (!spatial_range_work(context, &range_work)) return false;
        }
    }
    for (size_t box_index = 0; box_index < layout->node_box_count;
         box_index++) {
        if (!spatial_range_work(context, &range_work)) return false;
        const LayoutNodeBox *box = &layout->node_boxes[box_index];
        if (!box->clips_x && !box->clips_y) continue;
        if (!positioned_prepared) {
            layout_positioned_clip_index_prepare(layout, &positioned);
            positioned_prepared = true;
        }
        /* Horizontal scrolling changes x but leaves the command's vertical
         * band stable. Only a vertically scrollable clip must bypass the
         * document-y index. */
        bool dynamic = box->clips_y && box->content_height > box->height;
        uint8_t flags = LAYOUT_COMMAND_OVERFLOW
                        | (dynamic ? LAYOUT_COMMAND_DYNAMIC_OVERFLOW : 0)
                        | (box->clips_x ? LAYOUT_COMMAND_CLIPPED_X : 0)
                        | (box->clips_y ? LAYOUT_COMMAND_CLIPPED_Y : 0);
        size_t end = box->scroll_command_end;
        if (end > layout->count) end = layout->count;
        for (size_t i = box->scroll_command_start; i < end; i++) {
            if (!spatial_range_work(context, &range_work)) return false;
            /* An enclosing clip already supplied these same classification
               bits. There is no per-clip state here to merge, and repeating
               the positioned-owner search cannot change the result. */
            if ((layout->command_flags[i] & flags) == flags) continue;
            if (layout_positioned_command_escapes_clip_indexed(
                    layout, i, box, &positioned)) {
                continue;
            }
            layout->command_flags[i] |= flags;
        }
    }
    if ((layout->fixed_count != 0 || layout->sticky_count != 0)
        && !layout_mark_raised(layout, context, &range_work)) return false;
    if (context != NULL && (range_work & 127u) != 0u
        && !layout_index_poll(context, range_work & 127u)) return false;
    layout->spatial_band_count = ((size_t) layout->height
                                  + LAYOUT_SPATIAL_BAND_HEIGHT - 1)
                                 / LAYOUT_SPATIAL_BAND_HEIGHT;
    if (layout->spatial_band_count == 0) layout->spatial_band_count = 1;
    size_t *counts = budget_calloc(layout->budget,
                                   layout->spatial_band_count,
                                   sizeof(*counts));
    if (counts == NULL) return false;
    size_t global_count = 0, overflow_count = 0, total = 0;
    size_t all_overflow_count = 0;
    bool has_overflow = false;
    size_t checkpoint = LAYOUT_BATCH_STRIDE;
    for (size_t order = 0; order < layout->paint_order_count; order++) {
        if (!layout_batch_checkpoint(
                context, order, layout->paint_order_count,
                &checkpoint)) {
            budget_free(layout->budget, counts);
            return false;
        }
        size_t index = layout->paint_order[order];
        /* A card label can be positioned over its missing photo. Give the
           author's visible text priority over colliding fallback ink. Look
           only at nearby foreground commands in the same scrolling layer;
           keep the alt's identity and geometry for deferred image arrival. */
        DrawCommand *alt = &layout->commands[index];
        if (context && alt->type == DRAW_TEXT && alt->opacity_scale
            && (alt->radius & LAYOUT_TEXT_IMAGE_ALT)) {
            for (size_t j = order + 1; j < layout->paint_order_count
                 && j - order <= 32; j++) {
                size_t k = layout->paint_order[j];
                const DrawCommand *label = &layout->commands[k];
                if (label->type != DRAW_TEXT || !label->opacity_scale
                    || (label->radius & LAYOUT_TEXT_IMAGE_ALT)
                    || draw_command_is_text_shadow(label)
                    || ((layout->command_flags[index] ^ layout->command_flags[k])
                        & (LAYOUT_COMMAND_UNTILED | LAYOUT_COMMAND_DYNAMIC_OVERFLOW)))
                    continue;
                if (draw_commands_intersect(layout, alt, alt->y,
                        (int64_t) alt->y + alt->height, label)) {
                    /* Do not leave a fragment of a wrapped description.
                       Each retired run is visited only once. */
                    size_t first = index;
                    while (first && layout->commands[first - 1].image == alt->image
                           && layout->commands[first - 1].type == DRAW_TEXT
                           && (layout->commands[first - 1].radius
                               & LAYOUT_TEXT_IMAGE_ALT))
                        first--;
                    for (; first < layout->count; first++) {
                        DrawCommand *word = &layout->commands[first];
                        if (word->type != DRAW_TEXT || word->image != alt->image
                            || !(word->radius & LAYOUT_TEXT_IMAGE_ALT)) break;
                        word->opacity_scale = 0;
                        word->radius |= LAYOUT_TEXT_FIND_EXCLUDED;
                    }
                    break;
                }
            }
        }
        if (layout->command_flags[index] & LAYOUT_COMMAND_OVERFLOW) {
            has_overflow = true;
            all_overflow_count++;
        }
        if ((layout->command_flags[index]
             & (LAYOUT_COMMAND_OVERFLOW | LAYOUT_COMMAND_DYNAMIC_OVERFLOW))
              == (LAYOUT_COMMAND_OVERFLOW
                  | LAYOUT_COMMAND_DYNAMIC_OVERFLOW)
            && !(layout->command_flags[index] & LAYOUT_COMMAND_LAYERED)) {
            overflow_count++;
        }
        if (layout->command_flags[index] & LAYOUT_COMMAND_LAYERED) {
            continue;
        }
        const DrawCommand *command = &layout->commands[index];
        int64_t command_top = 0, command_bottom = 0;
        draw_command_vertical_ink_bounds(
            layout, command, &command_top, &command_bottom);
        if (command->height <= 0 || command_top >= layout->height
            || command_bottom <= 0) continue;
        int first = command_top <= 0 ? 0
                    : (int) (command_top / LAYOUT_SPATIAL_BAND_HEIGHT);
        int64_t last_y = command_bottom - 1;
        int last = last_y >= layout->height
                   ? (int) layout->spatial_band_count - 1
                   : (int) (last_y / LAYOUT_SPATIAL_BAND_HEIGHT);
        size_t span = (size_t) (last - first + 1);
        if (span > 8) global_count++;
        else {
            for (int band = first; band <= last; band++) {
                if (counts[band] == SIZE_MAX || total == SIZE_MAX) {
                    budget_free(layout->budget, counts);
                    return false;
                }
                counts[band]++;
                total++;
            }
        }
    }
    if (context != NULL && (layout->paint_order_count & (LAYOUT_BATCH_STRIDE - 1u)) != 0
        && !layout_batch_cooperate(
            context, layout->paint_order_count & (LAYOUT_BATCH_STRIDE - 1u))) {
        budget_free(layout->budget, counts);
        return false;
    }
    layout->spatial_band_offsets = budget_malloc(
        layout->budget, (layout->spatial_band_count + 1)
                        * sizeof(*layout->spatial_band_offsets));
    layout->spatial_band_orders = total == 0 ? NULL : budget_malloc(
        layout->budget, total * sizeof(*layout->spatial_band_orders));
    layout->spatial_global_orders = global_count == 0 ? NULL : budget_malloc(
        layout->budget, global_count * sizeof(*layout->spatial_global_orders));
    layout->overflow_orders = overflow_count == 0 ? NULL : budget_malloc(
        layout->budget, overflow_count * sizeof(*layout->overflow_orders));
    uint32_t *all_overflow_orders = all_overflow_count == 0 ? NULL
        : budget_malloc(
              layout->budget,
              all_overflow_count * sizeof(*all_overflow_orders));
    if (layout->spatial_band_offsets == NULL
        || (total != 0 && layout->spatial_band_orders == NULL)
        || (global_count != 0 && layout->spatial_global_orders == NULL)
        || (overflow_count != 0 && layout->overflow_orders == NULL)
        || (all_overflow_count != 0 && all_overflow_orders == NULL)) {
        budget_free(layout->budget, all_overflow_orders);
        budget_free(layout->budget, counts);
        return false;
    }
    layout->spatial_band_offsets[0] = 0;
    for (size_t band = 0; band < layout->spatial_band_count; band++) {
        layout->spatial_band_offsets[band + 1] =
            layout->spatial_band_offsets[band] + counts[band];
        counts[band] = layout->spatial_band_offsets[band];
    }
    size_t global_at = 0, overflow_at = 0, all_overflow_at = 0;
    checkpoint = LAYOUT_BATCH_STRIDE;
    for (size_t order = 0; order < layout->paint_order_count; order++) {
        if (!layout_batch_checkpoint(
                context, order, layout->paint_order_count,
                &checkpoint)) {
            budget_free(layout->budget, counts);
            budget_free(layout->budget, all_overflow_orders);
            return false;
        }
        size_t index = layout->paint_order[order];
        if (layout->command_flags[index] & LAYOUT_COMMAND_OVERFLOW) {
            all_overflow_orders[all_overflow_at++] = (uint32_t) order;
        }
        if ((layout->command_flags[index]
             & (LAYOUT_COMMAND_OVERFLOW | LAYOUT_COMMAND_DYNAMIC_OVERFLOW))
              == (LAYOUT_COMMAND_OVERFLOW
                  | LAYOUT_COMMAND_DYNAMIC_OVERFLOW)
            && !(layout->command_flags[index] & LAYOUT_COMMAND_LAYERED)) {
            layout->overflow_orders[overflow_at++] = (uint32_t) order;
        }
        if (layout->command_flags[index] & LAYOUT_COMMAND_LAYERED) {
            continue;
        }
        const DrawCommand *command = &layout->commands[index];
        int64_t command_top = 0, command_bottom = 0;
        draw_command_vertical_ink_bounds(
            layout, command, &command_top, &command_bottom);
        if (command->height <= 0 || command_top >= layout->height
            || command_bottom <= 0) continue;
        int first = command_top <= 0 ? 0
                    : (int) (command_top / LAYOUT_SPATIAL_BAND_HEIGHT);
        int64_t last_y = command_bottom - 1;
        int last = last_y >= layout->height
                   ? (int) layout->spatial_band_count - 1
                   : (int) (last_y / LAYOUT_SPATIAL_BAND_HEIGHT);
        if ((size_t) (last - first + 1) > 8) {
            layout->spatial_global_orders[global_at++] = (uint32_t) order;
        } else {
            for (int band = first; band <= last; band++) {
                layout->spatial_band_orders[counts[band]++] = (uint32_t) order;
            }
        }
    }
    if (context != NULL && (layout->paint_order_count & (LAYOUT_BATCH_STRIDE - 1u)) != 0
        && !layout_batch_cooperate(
            context, layout->paint_order_count & (LAYOUT_BATCH_STRIDE - 1u))) {
        budget_free(layout->budget, counts);
        budget_free(layout->budget, all_overflow_orders);
        return false;
    }
    if (has_overflow) {
        /* For small overflow sets, the unique list is cheaper than visiting
           dense bands of unrelated commands. Keep that bounded fast path. */
        bool scan_all_overflow = all_overflow_at <= 128
            && all_overflow_at <= total / layout->spatial_band_count;
        /* The normal bands already index local overflow commands. Retain
           only exceptions in the temporary list: fixed, global and commands
           omitted from the bands. These must still participate in the old
           ink-intersection semantics (including unusual shadow bounds). */
        size_t unbanded_overflow_at = 0;
        checkpoint = LAYOUT_BATCH_STRIDE;
        for (size_t at = 0; at < all_overflow_at; at++) {
            if (!layout_batch_checkpoint(context, at, all_overflow_at,
                                         &checkpoint)) {
                budget_free(layout->budget, counts);
                budget_free(layout->budget, all_overflow_orders);
                return false;
            }
            size_t order = all_overflow_orders[at];
            size_t index = layout->paint_order[order];
            const DrawCommand *command = &layout->commands[index];
            int64_t top = 0, bottom = 0;
            draw_command_vertical_ink_bounds(layout, command, &top, &bottom);
            int64_t first = top <= 0 ? 0 : top / LAYOUT_SPATIAL_BAND_HEIGHT;
            int64_t last = bottom > layout->height
                ? (int64_t) layout->spatial_band_count - 1
                : (bottom - 1) / LAYOUT_SPATIAL_BAND_HEIGHT;
            if (scan_all_overflow
                || (layout->command_flags[index] & LAYOUT_COMMAND_LAYERED) != 0
                || command->height <= 0 || top >= layout->height
                || bottom <= 0 || last - first + 1 > 8) {
                all_overflow_orders[unbanded_overflow_at++] = (uint32_t) order;
            }
        }
        checkpoint = LAYOUT_BATCH_STRIDE;
        size_t late_work = 0;
        for (size_t order = 0; order < layout->paint_order_count; order++) {
            if (!layout_batch_checkpoint(
                    context, order, layout->paint_order_count,
                    &checkpoint)) {
                budget_free(layout->budget, counts);
                budget_free(layout->budget, all_overflow_orders);
                return false;
            }
            size_t index = layout->paint_order[order];
            const DrawCommand *candidate = &layout->commands[index];
            uint8_t flags = layout->command_flags[index];
            if ((flags & (LAYOUT_COMMAND_LAYERED | LAYOUT_COMMAND_OVERFLOW)) != 0
                || candidate->z_index < 0
                || (candidate->z_index == 0
                    && !draw_command_has_positioned_phase(candidate))) {
                continue;
            }
            int64_t top = 0, bottom = 0;
            draw_command_vertical_ink_bounds(
                layout, candidate, &top, &bottom);
            if (candidate->height <= 0 || top >= layout->height
                || bottom <= 0) continue;
            int first = top <= 0 ? 0
                : (int) (top / LAYOUT_SPATIAL_BAND_HEIGHT);
            int64_t last_y = bottom - 1;
            int last = last_y >= layout->height
                ? (int) layout->spatial_band_count - 1
                : (int) (last_y / LAYOUT_SPATIAL_BAND_HEIGHT);
            bool overlaps_prior_overflow = false;
            if (last - first + 1 <= 8) {
                /* Long articles can contain thousands of clipped commands.
                   Compare only nearby bands plus unindexed exceptions, not
                   every clipped command in the document prefix. Lists remain
                   paint ordered; this changes search cost, never paint order. */
                for (int band = scan_all_overflow ? last + 1 : first;
                     band <= last + 1 && !overlaps_prior_overflow; band++) {
                    bool exceptions = band == last + 1;
                    const uint32_t *orders = exceptions ? all_overflow_orders
                        : layout->spatial_band_orders;
                    size_t at = exceptions ? 0 : layout->spatial_band_offsets[band];
                    size_t end = exceptions ? unbanded_overflow_at
                        : layout->spatial_band_offsets[band + 1];
                    for (; at < end && !overlaps_prior_overflow; at++) {
                        size_t prior_order = orders[at];
                        if (prior_order >= order) break;
                        size_t prior_index = layout->paint_order[prior_order];
                        if ((layout->command_flags[prior_index]
                             & LAYOUT_COMMAND_OVERFLOW) != 0
                            && draw_commands_intersect(
                                layout, candidate, top, bottom,
                                &layout->commands[prior_index])) {
                            overlaps_prior_overflow = true;
                        }
                        if (!paint_order_work(context, &late_work)) {
                            budget_free(layout->budget, counts);
                            budget_free(layout->budget, all_overflow_orders);
                            return false;
                        }
                    }
                }
            }
            if (overlaps_prior_overflow) {
                /* A stacking context is one atomic paint unit. Hoisting only
                   its intersecting background would paint that background
                   over later children such as a header logo. Keep the
                   entire smallest context in the exact overlay merge. */
                size_t range_start = index;
                size_t range_end = index + 1u;
                size_t smallest_span = SIZE_MAX;
                if (context != NULL) {
                    for (size_t context_index = 0;
                         context_index < context->stacking_context_count;
                         context_index++) {
                        const LayoutStackingContext *stacking =
                            &context->stacking_contexts[context_index];
                        if (index < stacking->command_start
                            || index >= stacking->command_end) continue;
                        size_t span = stacking->command_end
                                      - stacking->command_start;
                        if (span < smallest_span) {
                            smallest_span = span;
                            range_start = stacking->command_start;
                            range_end = stacking->command_end;
                        }
                        if (!paint_order_work(context, &late_work)) {
                            budget_free(layout->budget, counts);
                            budget_free(
                                layout->budget, all_overflow_orders);
                            return false;
                        }
                    }
                }
                if (range_end > layout->count) range_end = layout->count;
                for (size_t command_index = range_start;
                     command_index < range_end; command_index++) {
                    if ((layout->command_flags[command_index]
                         & (LAYOUT_COMMAND_LAYERED
                            | LAYOUT_COMMAND_OVERFLOW)) == 0) {
                        layout->command_flags[command_index] |=
                            LAYOUT_COMMAND_LATE_POSITIONED;
                    }
                    if (!paint_order_work(context, &late_work)) {
                        budget_free(layout->budget, counts);
                        budget_free(layout->budget, all_overflow_orders);
                        return false;
                    }
                }
            }
        }
        size_t late_count = 0;
        for (size_t order = 0; order < layout->paint_order_count; order++) {
            size_t index = layout->paint_order[order];
            if (layout->command_flags[index]
                & LAYOUT_COMMAND_LATE_POSITIONED) late_count++;
        }
        if (late_count != 0) {
            layout->late_positioned_orders = budget_malloc(
                layout->budget,
                late_count * sizeof(*layout->late_positioned_orders));
            if (layout->late_positioned_orders == NULL) {
                budget_free(layout->budget, counts);
                budget_free(layout->budget, all_overflow_orders);
                return false;
            }
            size_t late_at = 0;
            for (size_t order = 0; order < layout->paint_order_count;
                 order++) {
                size_t index = layout->paint_order[order];
                if (layout->command_flags[index]
                    & LAYOUT_COMMAND_LATE_POSITIONED) {
                    layout->late_positioned_orders[late_at++] =
                        (uint32_t) order;
                }
            }
            layout->late_positioned_order_count = late_at;
        }
    }
    budget_free(layout->budget, all_overflow_orders);
    budget_free(layout->budget, counts);
    layout->spatial_band_order_count = total;
    layout->spatial_global_count = global_at;
    layout->overflow_order_count = overflow_at;
    return true;
}

typedef struct {
    const lxb_dom_node_t *node;
    const LayoutNodeBox *box;
    bool shared;
} ScrollClipEntry;

static size_t scroll_clip_slot(const lxb_dom_node_t *node, size_t capacity)
{
    uintptr_t value = (uintptr_t) node >> 4;
    value ^= value >> 17;
    value *= (uintptr_t) 0x9e3779b1u;
    return (size_t) (value & (capacity - 1u));
}

static int root_scroll_extent_after_clipping(LayoutDocument *layout,
                                            int minimum, bool vertical,
                                            LayoutContext *context)
{
    int maximum = minimum;
    size_t work = 0u;
    ScrollClipEntry *clip_set = NULL;
    bool trace = !vertical && LAYOUT_TRACE(layout, SCROLL_WIDTH);
    size_t trace_lines = 0;
    size_t clip_count = 0;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        if (!spatial_range_work(context, &work)) goto cancelled;
        if (vertical ? layout->node_boxes[i].clips_y
                     : layout->node_boxes[i].clips_x) clip_count++;
    }
    /* Ordinary layouts already have the correct flow/overflow height. Only
       clipping can make that preliminary maximum include hidden descendants. */
    if (vertical && clip_count == 0) return layout->height;
    LayoutPositionedClipIndex positioned;
    if (vertical) layout_positioned_clip_index_prepare(layout, &positioned);
    /* A candidate is clipped when any other clipping box's node is on its
       ancestor chain (its own node included, for a second box of the same
       node). Testing every candidate against every clipping box walked the
       chain once per pair; a large article has thousands of boxes and dozens
       of clippers. Hash the clipping nodes once and walk each chain once,
       keeping the pairwise scan only when that small table is refused. */
    size_t clip_capacity = 0;
    if (clip_count != 0) {
        clip_capacity = 16;
        while (clip_capacity < clip_count * 2u
               && clip_capacity < SIZE_MAX / 2u) clip_capacity *= 2u;
        size_t clip_bytes = clip_capacity * sizeof(*clip_set);
        size_t remaining = budget_remaining(layout->budget);
        if (clip_bytes < remaining && remaining - clip_bytes >= 128) {
            clip_set = budget_calloc(layout->budget, clip_capacity,
                                     sizeof(*clip_set));
        }
        if (clip_set != NULL) {
            for (size_t i = 0; i < layout->node_box_count; i++) {
                if (!spatial_range_work(context, &work)) goto cancelled;
                const LayoutNodeBox *box = &layout->node_boxes[i];
                if (!(vertical ? box->clips_y : box->clips_x)) continue;
                size_t slot = scroll_clip_slot(box->node, clip_capacity);
                while (clip_set[slot].node != NULL
                       && clip_set[slot].node != box->node) {
                    if (!spatial_range_work(context, &work)) goto cancelled;
                    slot = (slot + 1u) & (clip_capacity - 1u);
                }
                if (clip_set[slot].node == NULL) {
                    clip_set[slot].node = box->node;
                    clip_set[slot].box = box;
                } else {
                    clip_set[slot].shared = true;
                }
            }
        }
    }
    for (size_t i = 0; i < layout->node_box_count; i++) {
        if (!spatial_range_work(context, &work)) goto cancelled;
        const LayoutNodeBox *candidate = &layout->node_boxes[i];
        /* An edge inside the known extent cannot extend it, regardless
           of the ancestor clips or the command's positioned owner. */
        int64_t right = vertical
            ? (int64_t) candidate->y + candidate->height
            : (int64_t) candidate->x + candidate->width;
        if (right <= maximum || right > INT_MAX) continue;
        if (vertical && candidate->command_start < layout->count
            && (layout->command_flags[candidate->command_start]
                & LAYOUT_COMMAND_FIXED) != 0) continue;
        bool clipped = false;
        if (clip_set != NULL) {
            for (lxb_dom_node_t *at = candidate->node;
                 at != NULL && !clipped; at = document_flat_parent(at)) {
                if (!spatial_range_work(context, &work)) goto cancelled;
                size_t slot = scroll_clip_slot(at, clip_capacity);
                while (clip_set[slot].node != NULL) {
                    if (!spatial_range_work(context, &work)) goto cancelled;
                    if (clip_set[slot].node == at) {
                        clipped = (clip_set[slot].shared
                                  || clip_set[slot].box != candidate)
                            && (!vertical
                                || !layout_positioned_command_escapes_clip_indexed(
                                    layout, candidate->command_start,
                                    clip_set[slot].box, &positioned));
                        break;
                    }
                    slot = (slot + 1u) & (clip_capacity - 1u);
                }
            }
        } else if (clip_count != 0u) {
            for (size_t j = 0; j < layout->node_box_count && !clipped; j++) {
                if (!spatial_range_work(context, &work)) goto cancelled;
                const LayoutNodeBox *ancestor = &layout->node_boxes[j];
                if (ancestor == candidate
                    || !(vertical ? ancestor->clips_y : ancestor->clips_x)) continue;
                clipped = layout_node_within(candidate->node, ancestor->node)
                    && (!vertical
                        || !layout_positioned_command_escapes_clip_indexed(
                            layout, candidate->command_start, ancestor, &positioned));
            }
        }
        if (!clipped) {
            maximum = (int) right;
            if (trace && trace_lines++ < 64) {
                size_t id_length = 0, class_length = 0;
                const char *id = document_attribute(
                    candidate->node, "id", &id_length);
                const char *class_name = document_attribute(
                    candidate->node, "class", &class_length);
                fprintf(stderr,
                        "layout-scroll-width node=%.*s class=%.*s "
                        "box=%d,%d,%dx%d right=%d\n",
                        (int) id_length, id == NULL ? "" : id,
                        (int) class_length,
                        class_name == NULL ? "" : class_name,
                        candidate->x, candidate->y, candidate->width,
                        candidate->height, maximum);
                size_t depth = 0;
                for (lxb_dom_node_t *parent = candidate->node->parent;
                     parent != NULL && depth < 8;
                     parent = parent->parent, depth++) {
                    size_t parent_class_length = 0;
                    const char *parent_class = document_attribute(
                        parent, "class", &parent_class_length);
                    const LayoutNodeBox *parent_box = layout_box_for_node(
                        layout, parent);
                    fprintf(stderr,
                            "layout-scroll-parent depth=%zu class=%.*s "
                            "box=%d,%d,%dx%d clips=%d/%d\n",
                            depth, (int) parent_class_length,
                            parent_class == NULL ? "" : parent_class,
                            parent_box == NULL ? 0 : parent_box->x,
                            parent_box == NULL ? 0 : parent_box->y,
                            parent_box == NULL ? 0 : parent_box->width,
                            parent_box == NULL ? 0 : parent_box->height,
                            parent_box != NULL && parent_box->clips_x,
                            parent_box != NULL && parent_box->clips_y);
                }
            }
        }
    }
    budget_free(layout->budget, clip_set);
    clip_set = NULL;
    for (size_t i = 0; i < layout->count; i++) {
        if (!spatial_range_work(context, &work)) goto cancelled;
        if ((layout->command_flags[i]
             & ((vertical ? LAYOUT_COMMAND_CLIPPED_Y : LAYOUT_COMMAND_CLIPPED_X)
                | LAYOUT_COMMAND_FIXED)) != 0) {
            continue;
        }
        /* Box shadows are ink overflow, not scrollable overflow. */
        if (layout->commands[i].type == DRAW_SHADOW_RECT) continue;
        int64_t right = vertical
            ? (int64_t) layout->commands[i].y + layout->commands[i].height
            : (int64_t) layout->commands[i].x + layout->commands[i].width;
        if (right > maximum && right <= INT_MAX) {
            maximum = (int) right;
            if (trace && trace_lines++ < 64) {
                fprintf(stderr,
                        "layout-scroll-width command=%zu type=%d "
                        "box=%d,%d,%dx%d right=%d\n",
                        i, layout->commands[i].type,
                        layout->commands[i].x, layout->commands[i].y,
                        layout->commands[i].width,
                        layout->commands[i].height, maximum);
            }
        }
    }
    if (context != NULL && (work & 127u) != 0u
        && !layout_index_poll(context, work & 127u)) goto cancelled;
    return maximum;
cancelled:
    budget_free(layout->budget, clip_set);
    return minimum; /* The cancelled build never adopts this partial extent. */
}

int root_scroll_width_after_clipping(LayoutDocument *layout, int viewport_width,
                                     LayoutContext *context)
{
    return root_scroll_extent_after_clipping(layout, viewport_width, false, context);
}

int root_scroll_height_after_clipping(LayoutDocument *layout, int minimum_height,
                                      LayoutContext *context)
{
    /* Flow keeps its margins and border boxes. Only unclipped descendants
       and commands may extend it: retained contents of a collapsed local
       scroller are not document-space overflow. Reuse the positioned-clip
       rules so an absolute descendant with an outside containing block
       still contributes its genuine overflow. */
    return root_scroll_extent_after_clipping(layout, minimum_height, true, context);
}


void layout_fixed_range_set_generated(LayoutDocument *layout,
                                      size_t command_start,
                                      lxb_dom_node_t *node,
                                      const ComputedStyle *style, int x,
                                      int width)
{
    if (layout->fixed_count == 0) return;
    FixedRange *range = &layout->fixed_ranges[layout->fixed_count - 1u];
    if (range->command_start != command_start || range->node != NULL) return;
    range->node = node;
    range->box_start = range->box_end = layout->node_box_count;
    range->placed_x = style->has_left || style->has_right;
    range->placed_y = style->has_top || style->has_bottom;
    range->generated = true;
    range->generated_beneath = style->has_z_index && style->z_index < 0;
    range->pointer_transparent = layout_pointer_transparent(style);
    range->x = x;
    range->width = width;
}


/* Which axes a fixed box laid out from command `start` on keeps for entry
   `i` when the box around it moves: bit 0 x, bit 1 y. */
unsigned layout_fixed_range_keeps(const LayoutDocument *layout, size_t start,
                                  LayoutFixedSpan span, size_t i)
{
    unsigned keeps = 0;
    for (size_t r = 0; r < layout->fixed_count; r++) {
        const FixedRange *range = &layout->fixed_ranges[r];
        if (range->command_start < start) continue;
        size_t low = span == LAYOUT_FIXED_SPAN_COMMANDS ? range->command_start
            : span == LAYOUT_FIXED_SPAN_LINKS ? range->link_start
            : span == LAYOUT_FIXED_SPAN_CONTROLS ? range->control_start
            : range->box_start;
        size_t high = span == LAYOUT_FIXED_SPAN_COMMANDS ? range->command_end
            : span == LAYOUT_FIXED_SPAN_LINKS ? range->link_end
            : span == LAYOUT_FIXED_SPAN_CONTROLS ? range->control_end
            : range->box_end;
        if (i >= low && i < high)
            keeps |= (range->placed_x ? 1u : 0u) | (range->placed_y ? 2u : 0u);
    }
    return keeps;
}

/* Puts back what layout_translate_range is about to move of the fixed boxes
   inside: their insets place them, wherever the box around them goes. */
static __attribute__((noinline)) void fixed_ranges_hold(
    LayoutDocument *layout, size_t command_start, size_t link_start,
    size_t control_start, size_t box_start, int dx, int dy, bool fragments)
{
    size_t first = SIZE_MAX;
    for (size_t r = 0; r < layout->fixed_count; r++) {
        const FixedRange *range = &layout->fixed_ranges[r];
        if (range->command_start >= command_start
            && (range->placed_x || range->placed_y)
            && range->command_start < first) first = range->command_start;
    }
    for (size_t i = first; i < layout->count; i++) {
        unsigned keeps = layout_fixed_range_keeps(layout, command_start,
                                           LAYOUT_FIXED_SPAN_COMMANDS, i);
        if ((keeps & 1u) != 0) {
            layout->commands[i].x -= dx;
            layout_bidi_translate_commands(layout, i, i + 1u, -dx);
        }
        if ((keeps & 2u) != 0) layout->commands[i].y -= dy;
    }
    if (first == SIZE_MAX) return;
    for (size_t i = link_start; i < layout->link_count; i++) {
        unsigned keeps = layout_fixed_range_keeps(layout, command_start,
                                           LAYOUT_FIXED_SPAN_LINKS, i);
        if ((keeps & 1u) != 0) layout->links[i].x -= dx;
        if ((keeps & 2u) != 0) layout->links[i].y -= dy;
    }
    for (size_t i = control_start; i < layout->control_count; i++) {
        unsigned keeps = layout_fixed_range_keeps(layout, command_start,
                                           LAYOUT_FIXED_SPAN_CONTROLS, i);
        if ((keeps & 1u) != 0) layout->controls[i].x -= dx;
        if ((keeps & 2u) != 0) layout->controls[i].y -= dy;
    }
    for (size_t i = box_start; i < layout->node_box_count; i++) {
        unsigned keeps = layout_fixed_range_keeps(layout, command_start,
                                           LAYOUT_FIXED_SPAN_BOXES, i);
        if ((keeps & 1u) != 0) layout->node_boxes[i].x -= dx;
        if ((keeps & 2u) != 0) layout->node_boxes[i].y -= dy;
        if (keeps != 0 && fragments)
            layout_move_node_inline_fragments(
                layout, layout->node_boxes[i].node,
                (keeps & 1u) != 0 ? -dx : 0, (keeps & 2u) != 0 ? -dy : 0);
    }
}

void layout_translate_range(LayoutDocument *layout, size_t command_start,
                            size_t link_start, size_t control_start,
                            size_t node_box_start, int dx, int dy,
                            const char *phase,
                            lxb_dom_node_t *source)
{
    bool transform = source != NULL && phase != NULL && phase[0] == 't'
        && strcmp(phase, "transform") == 0 && (dx != 0 || dy != 0);
    if ((dx != 0 || dy != 0) && layout->inline_fragments != NULL
        && (phase == NULL || strcmp(phase, "text-align") != 0))
        layout_move_inline_fragments(layout, source, command_start, dx, dy);
    if (layout->count - command_start > 2000u)
        tilefinch_platform_trace_step("layout-translate-range");
    layout_bidi_translate_commands(layout, command_start, SIZE_MAX, dx);
    for (size_t i = command_start; i < layout->count; i++) {
        layout->commands[i].x += dx;
        layout->commands[i].y += dy;
    }
    for (size_t i = link_start; i < layout->link_count; i++) {
        layout->links[i].x += dx;
        layout->links[i].y += dy;
    }
    for (size_t i = control_start; i < layout->control_count; i++) {
        layout->controls[i].x += dx;
        layout->controls[i].y += dy;
    }
    /* Sticky/fixed metadata is registered as descendants finish, before a
       positioned ancestor applies its final relative/out-of-flow offset.
       Keep those retained paint and interaction bounds in the same
       coordinate space as the command range being translated. */
    for (size_t i = layout->sticky_count;
         i-- > 0 && layout->sticky_ranges[i].command_start >= command_start;)
        sticky_range_translate(&layout->sticky_ranges[i], dx, dy);
    if (dy != 0) {
        for (size_t i = 0; i < layout->fixed_count; i++) {
            FixedRange *range = &layout->fixed_ranges[i];
            if (range->scroll_end == INT_MAX
                || range->command_start < command_start
                || range->command_end > layout->count) continue;
            range->scroll_end = layout_add_coordinate(range->scroll_end, dy);
        }
    }
    for (size_t i = node_box_start; i < layout->node_box_count; i++) {
        LayoutNodeBox *box = &layout->node_boxes[i];
        if (source != NULL && !layout_node_within(box->node, source)) continue;
        if (box->command_start < command_start
            || box->command_end > layout->count) continue;
        /* Set only by layout_read_trace_environment, which
           TILEFINCH_NO_TRACE compiles out. */
        const char *trace_class = TILEFINCH_TRACE_COMPILED_IN != 0
            ? layout->trace_range_class : NULL;
        if (trace_class != NULL && dx != 0) {
            size_t class_length = 0;
            const char *class_name = document_attribute(
                box->node, "class", &class_length);
            if (class_name != NULL && strstr(class_name, trace_class) != NULL) {
                size_t source_class_length = 0;
                const char *source_class = source == NULL ? NULL
                    : document_attribute(source, "class",
                                         &source_class_length);
                fprintf(stderr,
                        "layout-range-translate phase=%s source=%.*s "
                        "affected=%.*s command=%zu/%zu box=%d/%d "
                        "delta=%d/%d\n",
                        phase,
                        (int) source_class_length,
                        source_class == NULL ? "" : source_class,
                        (int) class_length, class_name,
                        command_start, (size_t) box->command_start,
                        box->x, box->width, dx, dy);
            }
        }
        if (transform)
            layout_record_box_transform(layout, box, box->x + dx, box->y + dy);
        box->x += dx;
        box->y += dy;
    }
    if (layout->fixed_count != 0 && (dx != 0 || dy != 0))
        fixed_ranges_hold(layout, command_start, link_start, control_start,
                          node_box_start, dx, dy,
                          phase == NULL || strcmp(phase, "text-align") != 0);
}

/* A round dot or ring looks the same at any angle: only its place turns,
   and the one side it paints, to the nearest quarter. */
static bool rotated_round_command(const DrawCommand *source,
    int origin_x_twice, int origin_y_twice, int cosine, int sine,
    DrawCommand *result)
{
    if ((source->type != DRAW_FILL_RECT && source->type != DRAW_STROKE_RECT)
        || source->width != source->height || source->width <= 0
        || source->width > 32767 || source->radius == 0) return false;
    if (source->type == DRAW_FILL_RECT
        ? source->font_size != 0 || draw_command_backdrop_blur(source) != 0
        : draw_command_stroke_side(source, 0) != draw_command_stroke_side(source, 1)
            || draw_command_stroke_side(source, 1) != draw_command_stroke_side(source, 2)
            || draw_command_stroke_side(source, 2) != draw_command_stroke_side(source, 3))
        return false;
    int radii[8];
    style_border_radius_resolve_corners(source->radius, source->width,
                                        source->height, radii);
    for (size_t i = 0; i < 8; i++)
        if (radii[i] * 2 < source->width - 1) return false;
    int64_t dx = (int64_t) source->x * 2 + source->width - origin_x_twice;
    int64_t dy = (int64_t) source->y * 2 + source->height - origin_y_twice;
    int64_t x = (int64_t) (origin_x_twice - source->width) * 16384
        + dx * cosine - dy * sine;
    int64_t y = (int64_t) (origin_y_twice - source->height) * 16384
        + dx * sine + dy * cosine;
    x = (x + 16384) >> 15;
    y = (y + 16384) >> 15;
    if (x < INT_MIN || x > INT_MAX || y < INT_MIN || y > INT_MAX) return false;
    *result = *source;
    result->x = (int) x;
    result->y = (int) y;
    if (source->type == DRAW_STROKE_RECT
        && source->image_fit == LAYOUT_STROKE_SIDES)
        draw_command_set_only_stroke_side(result,
            (unsigned) source->letter_spacing - 1u
            + (abs(cosine) >= abs(sine) ? (cosine < 0 ? 2u : 0u)
               : (sine < 0 ? 3u : 1u)));
    return true;
}

/* Corners this small cannot be told from square ones once turned. */
static bool rotated_corners_negligible(const DrawCommand *source)
{
    if (source->radius == 0) return true;
    int thickness = source->width < source->height
        ? source->width : source->height;
    return thickness <= 4 || style_border_radius_maximum(source->radius) <= 4;
}

/* A solid fill or a stretched picture can rotate without another surface. */
static bool rotated_solid_command(const DrawCommand *source,
    int origin_x_twice, int origin_y_twice, int cosine, int sine,
    DrawCommand *result)
{
    if (source->type == DRAW_IMAGE) {
        if (!source->image || source->scale
            || source->image_fit != LAYOUT_IMAGE_FIT_STRETCH) return false;
        if (draw_command_image_turned(source)) return false;
        if (!source->image->is_canvas
            && (draw_command_image_clip_radius(source) != 0
                || draw_command_mask_gradient(source, NULL))) return false;
    } else if (rotated_round_command(source, origin_x_twice, origin_y_twice,
                                     cosine, sine, result)) {
        return true;
    } else if (source->type != DRAW_FILL_RECT
               || !rotated_corners_negligible(source)
               || source->font_size != 0 || draw_command_backdrop_blur(source) != 0)
        return false;
    if (source->width <= 0 || source->height <= 0
        || source->width > 32767 || source->height > 32767) return false;
    int64_t dx = (int64_t) source->x * 2 - origin_x_twice;
    int64_t dy = (int64_t) source->y * 2 - origin_y_twice;
    int64_t x = (int64_t) origin_x_twice * 512 + (dx * cosine - dy * sine) / 32;
    int64_t y = (int64_t) origin_y_twice * 512 + (dx * sine + dy * cosine) / 32;
    int64_t min_x = x, max_x = x, min_y = y, max_y = y;
    for (unsigned corner = 1; corner < 4; corner++) {
        int64_t w = corner & 1u ? source->width : 0;
        int64_t h = corner & 2u ? source->height : 0;
        int64_t cx = x + (w * cosine - h * sine) / 16;
        int64_t cy = y + (w * sine + h * cosine) / 16;
        if (cx < min_x) min_x = cx;
        if (cx > max_x) max_x = cx;
        if (cy < min_y) min_y = cy;
        if (cy > max_y) max_y = cy;
    }
    int64_t left = min_x < 0 ? (min_x - 1023) / 1024 : min_x / 1024;
    int64_t top = min_y < 0 ? (min_y - 1023) / 1024 : min_y / 1024;
    int64_t right = max_x > 0 ? (max_x + 1023) / 1024 : max_x / 1024;
    int64_t bottom = max_y > 0 ? (max_y + 1023) / 1024 : max_y / 1024;
    if (left < INT_MIN || top < INT_MIN || right > INT_MAX || bottom > INT_MAX
        || right - left > 65535 || bottom - top > 65535) return false;
    *result = *source;
    /* Quarter turns moved a plain fill's bounds and changed nothing else. */
    draw_command_set_rotation_quadrants(result, 0);
    if (source->type == DRAW_IMAGE) result->image_fit = LAYOUT_IMAGE_FIT_ROTATED;
    else result->type = DRAW_ROTATED_FILL;
    draw_command_set_rotated_extent(result, (unsigned) source->width,
                                    (unsigned) source->height);
    draw_command_set_rotated_basis(result, cosine, sine);
    result->radius = (int) (x - left * 1024);
    result->scale = (int) (y - top * 1024);
    result->x = (int) left;
    result->y = (int) top;
    result->width = (int) (right - left);
    result->height = (int) (bottom - top);
    return true;
}

/* A plain fill or picture that only changes its place and size. */
static bool stretched_command(DrawCommand *command, float x, float y,
                              const float matrix[4])
{
    if (matrix[1] != 0.0f || matrix[2] != 0.0f || matrix[0] <= 0.0f
        || matrix[3] <= 0.0f || draw_command_backdrop_blur(command) != 0
        || (command->type == DRAW_FILL_RECT
            ? command->font_size != 0 || !rotated_corners_negligible(command)
            : command->type != DRAW_IMAGE || command->image == NULL
              || command->image_fit != LAYOUT_IMAGE_FIT_STRETCH
              /* It would be fitted into the new shape, not stretched. */
              || (command->image->keeps_ratio && matrix[0] != matrix[3])
              || draw_command_image_turned(command)
              || draw_command_image_clip_radius(command) != 0
              || draw_command_mask_gradient(command, NULL))) return false;
    float right = x + matrix[0] * (float) command->width;
    float bottom = y + matrix[3] * (float) command->height;
    if (fabsf(x) > 1e9f || fabsf(y) > 1e9f || right > 1e9f || bottom > 1e9f)
        return false;
    int left = (int) lroundf(x), top = (int) lroundf(y);
    int width = (int) lroundf(right) - left;
    int height = (int) lroundf(bottom) - top;
    command->x = left;
    command->y = top;
    command->width = width < 1 ? 1 : width;
    command->height = height < 1 ? 1 : height;
    command->radius = command->type == DRAW_FILL_RECT ? 0 : command->radius;
    return true;
}

static LayoutTurned *layout_append_turned(LayoutDocument *layout)
{
    if (layout->turned_count == layout->turned_capacity) {
        size_t capacity = layout->turned_capacity == 0
            ? 8u : layout->turned_capacity * 2u;
        LayoutTurned *grown = capacity > LAYOUT_TURNED_LIMIT ? NULL
            : budget_realloc(layout->budget, layout->turned,
                             capacity * sizeof(*grown));
        if (grown == NULL) return NULL;
        layout->turned = grown;
        layout->turned_capacity = capacity;
    }
    LayoutTurned *entry = &layout->turned[layout->turned_count++];
    memset(entry, 0, sizeof(*entry));
    return entry;
}

void layout_truncate_turned(LayoutDocument *layout, size_t count)
{
    if (layout->turned_count > count) layout->turned_count = count;
    if (count != 0) return;
    budget_free(layout->budget, layout->turned);
    layout->turned = NULL;
    layout->turned_capacity = 0;
}

const DrawCommand *layout_drawn_command(const LayoutDocument *layout,
                                        const DrawCommand *command)
{
    return draw_command_turned(command)
        && command->text_length < layout->turned_count
        ? &layout->turned[command->text_length].drawn : command;
}

/* Shows one command through a matrix about a point. What the renderer cannot
   draw itself becomes an entry of layout->turned; without memory for one,
   or for a picture still to come, the command stays upright around its new
   middle. */
static void layout_turn_command(LayoutDocument *layout, size_t index,
                                float about_x, float about_y,
                                const float by[4])
{
    DrawCommand *command = &layout->commands[index];
    LayoutTurned *held = draw_command_turned(command)
            && command->text_length < layout->turned_count
        ? &layout->turned[command->text_length] : NULL;
    LayoutTurned next = {.matrix = {1.0f, 0.0f, 0.0f, 1.0f}};
    DrawCommand plain = *command;
    if (held != NULL) {
        next = *held;
    } else if (draw_command_has_rotated_basis(command)
               && draw_command_rotation_quadrants(command) == 0) {
        float cosine = (float) draw_command_rotated_cosine(command) / 16384.0f;
        float sine = (float) draw_command_rotated_sine(command) / 16384.0f;
        next.matrix[0] = next.matrix[3] = cosine;
        next.matrix[1] = sine;
        next.matrix[2] = -sine;
        next.x = (float) command->radius / 1024.0f;
        next.y = (float) command->scale / 1024.0f;
        plain.width = (int) draw_command_rotated_width(command);
        plain.height = (int) draw_command_rotated_height(command);
        plain.text_length = 0;
        plain.radius = plain.scale = plain.font_size = 0;
        if (plain.type == DRAW_IMAGE)
            plain.image_fit = LAYOUT_IMAGE_FIT_STRETCH;
        else plain.type = DRAW_FILL_RECT;
    }
    float dx = (float) command->x + next.x - about_x;
    float dy = (float) command->y + next.y - about_y;
    float x = about_x + by[0] * dx + by[2] * dy;
    float y = about_y + by[1] * dx + by[3] * dy;
    float turned[4];
    for (unsigned i = 0; i < 4; i += 2) {
        turned[i] = by[0] * next.matrix[i] + by[2] * next.matrix[i + 1u];
        turned[i + 1u] = by[1] * next.matrix[i] + by[3] * next.matrix[i + 1u];
    }
    if (held == NULL && plain.type == command->type
        && stretched_command(&plain, x, y, turned)) {
        *command = plain;
        return;
    }
    if (held != NULL && fabsf(turned[0] - 1.0f) < 0.00001f
        && fabsf(turned[1]) < 0.00001f && fabsf(turned[2]) < 0.00001f
        && fabsf(turned[3] - 1.0f) < 0.00001f && fabsf(x) < 1e9f
        && fabsf(y) < 1e9f && draw_command_filter_code(command) == 0
        && (held->drawn.type != DRAW_TEXT
            || fabsf(x) < (float) (LAYOUT_COORDINATE_LIMIT / 64))) {
        /* Turned back, it draws itself again. */
        plain = held->drawn;
        int fraction = plain.type != DRAW_TEXT ? 0
            : draw_command_text_x_fixed(&plain);
        plain.x = (int) lroundf(x);
        plain.y = (int) lroundf(y);
        if (plain.type == DRAW_TEXT) {
            int x_sub = (int) lroundf((x - (float) plain.x) * 64.0f);
            draw_command_set_text_x_fixed(&plain,
                layout_fixed_add(layout_fixed_from_integer(plain.x),
                                 x_sub + fraction));
        }
        plain.image = plain.type == DRAW_IMAGE ? command->image : plain.image;
        plain.opacity_scale = (uint16_t) (
            plain.opacity_scale * command->opacity_scale / 256u);
        plain.z_index = command->z_index;
        plain.font_weight = command->font_weight;
        draw_command_set_blend_code(&plain, draw_command_blend_code(command));
        *command = plain;
        return;
    }
    DrawCommand *drawn = held == NULL ? &plain : &held->drawn;
    int width = drawn->width, height = drawn->height;
    /* Glyphs lean and hang out of their line. */
    float ink = drawn->type == DRAW_TEXT ? (float) height / 4.0f + 1.0f : 0.0f;
    float reach_x = ((float) width / 2.0f + ink) * fabsf(turned[0])
        + ((float) height / 2.0f + ink) * fabsf(turned[2]);
    float reach_y = ((float) width / 2.0f + ink) * fabsf(turned[1])
        + ((float) height / 2.0f + ink) * fabsf(turned[3]);
    float middle_x = x + turned[0] * (float) width / 2.0f
        + turned[2] * (float) height / 2.0f;
    float middle_y = y + turned[1] * (float) width / 2.0f
        + turned[3] * (float) height / 2.0f;
    /* This also leaves out a sum that is no number. */
    if (!(fabsf(middle_x) + reach_x < 1e9f
          && fabsf(middle_y) + reach_y < 1e9f)) return;
    if (held == NULL && width > 0 && height > 0
        && (plain.type != DRAW_IMAGE || plain.image != NULL)
        && layout_bidi_command_for_index(layout, index) == NULL)
        held = layout_append_turned(layout);
    if (held == NULL) {
        int left = (int) lroundf(middle_x) - command->width / 2;
        if (command->type == DRAW_TEXT) {
            int before = draw_command_text_x_fixed(command);
            command->x = left;
            layout_bidi_rebase_command(layout, index, before);
        } else command->x = left;
        command->y = (int) lroundf(middle_y) - command->height / 2;
        /* A picture that arrives needs a layout to turn it, so nobody may
           fill this slot. */
        if (command->type == DRAW_IMAGE && command->image == NULL)
            command->text = NULL;
        return;
    }
    if (!draw_command_turned(command)) {
        held->drawn = plain;
        /* A fraction of a pixel stays with the pen. */
        held->drawn.x = held->drawn.y = 0;
        draw_command_set_backdrop_blur(&held->drawn, 0);
        draw_command_set_filter_code(command, 0);
        draw_command_set_backdrop_blur(command, 0);
        draw_command_set_rotation_quadrants(command, 0);
        command->font_italic &= (uint8_t) ~LAYOUT_COMMAND_FONT_ITALIC;
        command->opacity_scale = 256u;
        command->text = NULL;
        command->text_length = (uint32_t) (held - layout->turned);
        command->radius = command->scale = command->font_size = 0;
        command->letter_spacing = 0;
        command->color = 0;
        if (command->type == DRAW_IMAGE) {
            command->image_fit = LAYOUT_IMAGE_FIT_TURNED;
        } else {
            command->type = DRAW_TURNED;
            command->image = NULL;
            command->image_fit = 0;
        }
    }
    memcpy(held->matrix, turned, sizeof(turned));
    command->x = (int) floorf(middle_x - reach_x + 0.01f);
    command->y = (int) floorf(middle_y - reach_y + 0.01f);
    command->width = (int) ceilf(middle_x + reach_x - 0.01f) - command->x;
    command->height = (int) ceilf(middle_y + reach_y - 0.01f) - command->y;
    held->x = x - (float) command->x;
    held->y = y - (float) command->y;
}

void layout_turn_command_span(LayoutDocument *layout, size_t start,
                              size_t end, int origin_x_twice,
                              int origin_y_twice, const float matrix[4])
{
    float x = (float) origin_x_twice / 2.0f, y = (float) origin_y_twice / 2.0f;
    int cosine = (int) lroundf(matrix[0] * 16384.0f);
    int sine = (int) lroundf(matrix[1] * 16384.0f);
    bool rotation = fabsf(matrix[0] - matrix[3]) < 0.00001f
        && fabsf(matrix[1] + matrix[2]) < 0.00001f
        && fabsf(matrix[0] * matrix[0] + matrix[1] * matrix[1] - 1.0f)
            < 0.0001f;
    if (end > layout->count) end = layout->count;
    for (size_t i = start; i < end; i++) {
        DrawCommand rotated;
        if (rotation
            && rotated_solid_command(&layout->commands[i], origin_x_twice,
                   origin_y_twice, cosine, sine, &rotated))
            layout->commands[i] = rotated;
        else layout_turn_command(layout, i, x, y, matrix);
    }
}

/* Generated pseudo boxes can be inserted into the middle of an already-built
   command list.  The ordinary subtree helpers intentionally run to the end of
   the document, so expose a bounded command-only span for those inserted
   boxes.  A shallow view reuses the exact scale/rotation arithmetic without
   touching links, controls, or node boxes owned by the originating element. */
void layout_transform_command_span(
    LayoutDocument *layout, size_t command_start, size_t command_end,
    int origin_x_twice, int origin_y_twice, uint16_t scale_q14,
    uint8_t rotate_quadrants, bool mirrored, const float *turn,
    int dx, int dy)
{
    if (layout == NULL || command_start >= command_end
        || command_start >= layout->count) return;
    if (command_end > layout->count) command_end = layout->count;
    LayoutDocument span = {
        .budget = layout->budget,
        .commands = layout->commands + command_start,
        .count = command_end - command_start,
        .gradients = layout->gradients,
        .gradient_count = layout->gradient_count,
        .gradient_capacity = layout->gradient_capacity,
        .turned = layout->turned,
        .turned_count = layout->turned_count,
        .turned_capacity = layout->turned_capacity
    };
    if (mirrored)
        layout_mirror_range(&span, 0, 0, 0, 0, origin_x_twice, NULL);
    layout_scale_range(&span, 0, 0, 0, 0, origin_x_twice,
                       origin_y_twice, scale_q14, NULL);
    layout_rotate_range_quadrants(&span, 0, 0, 0, 0, origin_x_twice,
                                  origin_y_twice, rotate_quadrants, NULL);
    if (turn != NULL)
        layout_turn_command_span(&span, 0, span.count, origin_x_twice,
                                 origin_y_twice, turn);
    layout_translate_range(&span, 0, 0, 0, 0, dx, dy,
                           "pseudo-transform", NULL);
    layout->gradients = span.gradients;
    layout->gradient_count = span.gradient_count;
    layout->gradient_capacity = span.gradient_capacity;
    layout->turned = span.turned;
    layout->turned_count = span.turned_count;
    layout->turned_capacity = span.turned_capacity;
}

/* Without memory the positioned boxes keep source order among themselves
   (positioned_ranges_lost), which is what painting did before units. */
static void layout_record_positioned_range(LayoutContext *context,
                                           lxb_dom_node_t *node,
                                           size_t start, size_t end)
{
    if (start >= end || context->positioned_ranges_lost) return;
    if (end > UINT32_MAX) {
        context->positioned_ranges_lost = true;
        return;
    }
    if (context->positioned_range_count
        == context->positioned_range_capacity) {
        size_t capacity = context->positioned_range_capacity == 0
            ? 16u : context->positioned_range_capacity * 2u;
        LayoutPositionedRange *ranges = capacity
                > SIZE_MAX / sizeof(*ranges) ? NULL
            : budget_realloc(context->layout->budget,
                             context->positioned_ranges,
                             capacity * sizeof(*ranges));
        if (ranges == NULL) {
            context->positioned_ranges_lost = true;
            return;
        }
        context->positioned_ranges = ranges;
        context->positioned_range_capacity = capacity;
    }
    context->positioned_ranges[context->positioned_range_count++] =
        (LayoutPositionedRange) {
            .node = node,
            .start = (uint32_t) start,
            .end = (uint32_t) end
        };
}

/* The code of the filter that applies the one `inner` names and then `ops`,
   added to the document's table when new; `inner` when it is full. */
static unsigned layout_intern_filter(LayoutDocument *layout, unsigned inner,
                                     const uint16_t ops[STYLE_FILTER_OP_LIMIT])
{
    uint16_t list[STYLE_FILTER_OP_LIMIT] = {0};
    size_t count = 0;
    if (inner != 0 && inner <= layout->color_filter_count) {
        memcpy(list, layout->color_filters[inner - 1u], sizeof(list));
        while (count < STYLE_FILTER_OP_LIMIT && list[count] != 0) count++;
    }
    size_t held = count;
    for (size_t i = 0; i < STYLE_FILTER_OP_LIMIT && ops[i] != 0
             && count < STYLE_FILTER_OP_LIMIT; i++) {
        if (style_filter_op_kind(ops[i]) != STYLE_FILTER_OPACITY
            && !style_filter_op_is_identity(ops[i])) list[count++] = ops[i];
    }
    if (count == held) return inner;
    for (size_t i = 0; i < layout->color_filter_count; i++) {
        if (memcmp(layout->color_filters[i], list, sizeof(list)) == 0)
            return (unsigned) i + 1u;
    }
    if (layout->color_filter_count == LAYOUT_COLOR_FILTER_LIMIT) return inner;
    memcpy(layout->color_filters[layout->color_filter_count], list,
           sizeof(list));
    return (unsigned) ++layout->color_filter_count;
}

/* An element's filter over all it painted, its descendants' own filters
   first. */
static TILEFINCH_OUT_OF_LINE void apply_filter_span(
    LayoutDocument *layout, size_t start, size_t end,
    const uint16_t ops[STYLE_FILTER_OP_LIMIT])
{
    unsigned opacity = STYLE_FILTER_OP_ONE;
    for (size_t i = 0; i < STYLE_FILTER_OP_LIMIT; i++) {
        if (style_filter_op_kind(ops[i]) == STYLE_FILTER_OPACITY)
            opacity = opacity * style_filter_op_amount(ops[i])
                / STYLE_FILTER_OP_ONE;
    }
    unsigned inner = UINT_MAX, code = 0;
    for (size_t i = start; i < end; i++) {
        DrawCommand *command = &layout->commands[i];
        if (inner != draw_command_filter_code(command)) {
            inner = draw_command_filter_code(command);
            code = layout_intern_filter(layout, inner, ops);
        }
        draw_command_set_filter_code(command, code);
        if (opacity != STYLE_FILTER_OP_ONE)
            command->opacity_scale = (uint16_t) (
                command->opacity_scale * opacity / STYLE_FILTER_OP_ONE);
    }
}

/* A document names few blend modes, so its commands need two bits. */
static TILEFINCH_OUT_OF_LINE void apply_blend_span(
    LayoutDocument *layout, size_t start, size_t end, unsigned mode)
{
    unsigned code = 0;
    while (layout->mix_blend_modes[code] != mode) {
        if (layout->mix_blend_modes[code] == 0)
            layout->mix_blend_modes[code] = (uint8_t) mode;
        else if (++code == LAYOUT_MIX_BLEND_LIMIT) {
            /* What darkens, lightens, adds contrast or inverts. */
            static const uint8_t families[] = {
                [LAYOUT_MIX_BLEND_SCREEN] = 1, [LAYOUT_MIX_BLEND_LIGHTEN] = 1,
                [LAYOUT_MIX_BLEND_COLOR_DODGE] = 1,
                [LAYOUT_MIX_BLEND_OVERLAY] = 2,
                [LAYOUT_MIX_BLEND_HARD_LIGHT] = 2,
                [LAYOUT_MIX_BLEND_SOFT_LIGHT] = 2,
                [LAYOUT_MIX_BLEND_DIFFERENCE] = 3,
                [LAYOUT_MIX_BLEND_EXCLUSION] = 3
            };
            while (code-- != 0
                   && families[layout->mix_blend_modes[code]]
                       != families[mode]) {}
            if (code == UINT_MAX) return;
            break;
        }
    }
    /* Commands mix one by one with what they cover, where the standard mixes
       the finished box. Text over the box's own fill would mix with that
       fill and could vanish, so it stays as it is. */
    size_t fill = end;
    for (size_t i = start; i < end; i++) {
        DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_FILL_RECT && command->opacity_scale == 256u
            && !draw_command_fill_gradient(command, NULL)) fill = i;
        if (command->type == DRAW_TEXT && fill != end) {
            const DrawCommand *under = &layout->commands[fill];
            if (command->x >= under->x && command->y >= under->y
                && command->x + command->width <= under->x + under->width
                && command->y + command->height <= under->y + under->height)
                continue;
        }
        draw_command_set_blend_code(command, code + 1u);
    }
}

void layout_fade_commands(LayoutDocument *layout, size_t start, size_t end,
                          unsigned opacity)
{
    if (opacity >= 255) return;
    for (size_t i = start; i < end; i++) {
        DrawCommand *command = &layout->commands[i];
        command->opacity_scale = (uint16_t) (
            (unsigned) command->opacity_scale * opacity / 255u);
        if (opacity == 0) draw_command_set_backdrop_blur(command, 0u);
    }
}

static bool apply_visual_span(LayoutContext *context, lxb_dom_node_t *node,
                        size_t command_start, size_t command_end, size_t link_start,
                        size_t control_start, const ComputedStyle *style,
                        bool flex_or_grid_item, bool generated_pseudo)
{
    LayoutDocument *layout = context->layout;
    const StylePaintStack *paint = stylesheet_paint_stack(
        context->sheet, computed_style_paint_stack_id(style));
    bool blends = paint != NULL
        && (paint->reserved & STYLE_PAINT_MIX_BLEND_MASK) != 0;
    bool effective_z_index = style->has_z_index
        && (style->out_of_flow || style->relative_position
            || style->fixed_position || style->sticky_position
            || flex_or_grid_item);
    layout_fade_commands(layout, command_start, command_end, style->opacity);
    if (paint != NULL && paint->filter_ops[0] != 0)
        apply_filter_span(layout, command_start, command_end,
                          paint->filter_ops);
    if (style_paint_fills_text(paint))
        layout_paint_text_gradient(context, generated_pseudo ? NULL : node,
                                   style, command_start, command_end);
    if (blends)
        apply_blend_span(layout, command_start, command_end,
                         paint->reserved & STYLE_PAINT_MIX_BLEND_MASK);
    if (effective_z_index) {
        for (size_t i = command_start; i < command_end; i++) {
            layout->commands[i].z_index = style->z_index;
        }
        for (size_t i = link_start; i < layout->link_count; i++) {
            layout->links[i].z_index = style->z_index;
        }
        for (size_t i = control_start; i < layout->control_count; i++) {
            layout->controls[i].z_index = style->z_index;
        }
    }
    if (style->out_of_flow || style->fixed_position
        || style->relative_position || style->sticky_position
        || effective_z_index) {
        for (size_t i = command_start; i < command_end; i++) {
            layout->commands[i].font_weight |=
                LAYOUT_COMMAND_POSITIONED_PHASE;
        }
        layout_record_positioned_range(context, generated_pseudo ? NULL : node,
                                       command_start, command_end);
    }
    bool root_context = !generated_pseudo && document_node_is_tag(node, LXB_TAG_BODY)
        && node->parent != NULL && document_node_is_tag(node->parent, LXB_TAG_HTML);
    bool positioned_context = style->fixed_position
        || style->sticky_position
        || style->has_filter || blends
        || computed_style_isolation_isolate(style)
        || effective_z_index;
    if (!root_context && !positioned_context
        && style->opacity == 255 && !style->has_transform
        && !style->has_filter) return true;
    if (command_start > UINT32_MAX || command_end > UINT32_MAX) return false;
    const LayoutNodeBox *box = generated_pseudo
        ? NULL : layout_box_for_node(layout, node);
    size_t decoration_end = box == NULL
        ? command_start : box->scroll_command_start;
    if (decoration_end > command_end) decoration_end = command_end;
    for (size_t i = context->stacking_context_count; i != 0; i--) {
        LayoutStackingContext *existing =
            &context->stacking_contexts[i - 1u];
        if (generated_pseudo || existing->generated_pseudo
            || existing->node != node) continue;
        existing->command_start = (uint32_t) command_start;
        existing->command_end = (uint32_t) command_end;
        existing->decoration_end = (uint32_t) decoration_end;
        existing->z_index = effective_z_index ? style->z_index : 0;
        return true;
    }
    if (context->stacking_context_count
        == context->stacking_context_capacity) {
        size_t capacity = context->stacking_context_capacity == 0
            ? 16 : context->stacking_context_capacity * 2u;
        if (capacity > UINT32_MAX
            || capacity > SIZE_MAX / sizeof(*context->stacking_contexts)) {
            return false;
        }
        LayoutStackingContext *ranges = budget_realloc(
            layout->budget, context->stacking_contexts,
            capacity * sizeof(*ranges));
        if (ranges == NULL) return false;
        context->stacking_contexts = ranges;
        context->stacking_context_capacity = capacity;
    }
    context->stacking_contexts[context->stacking_context_count++] =
        (LayoutStackingContext) {
            .node = node,
            .command_start = (uint32_t) command_start,
            .command_end = (uint32_t) command_end,
            .decoration_end = (uint32_t) decoration_end,
            .z_index = effective_z_index ? style->z_index : 0,
            .generated_pseudo = generated_pseudo
        };
    return true;
}

bool apply_visual_range(LayoutContext *context, lxb_dom_node_t *node,
                        size_t command_start, size_t link_start,
                        size_t control_start, const ComputedStyle *style,
                        bool flex_or_grid_item)
{
    return apply_visual_span(context, node, command_start,
        context->layout->count, link_start, control_start, style,
        flex_or_grid_item, false);
}

bool apply_pseudo_visual_range(LayoutContext *context, lxb_dom_node_t *node,
                              size_t command_start, size_t command_end,
                              const ComputedStyle *style)
{
    if (command_start == command_end) return true;
    return apply_visual_span(context, node, command_start, command_end,
        context->layout->link_count, context->layout->control_count,
        style, false, true);
}

bool layout_record_visibility_range(
    LayoutContext *context, size_t command_start, size_t link_start,
    size_t control_start, bool hidden)
{
    if (context == NULL || context->layout == NULL
        || command_start > UINT32_MAX || context->layout->count > UINT32_MAX
        || link_start > UINT32_MAX
        || context->layout->link_count > UINT32_MAX
        || control_start > UINT32_MAX
        || context->layout->control_count > UINT32_MAX) {
        return false;
    }
    if (context->visibility_range_count
        == context->visibility_range_capacity) {
        size_t capacity = context->visibility_range_capacity == 0
            ? 8u : context->visibility_range_capacity * 2u;
        if (capacity > SIZE_MAX / sizeof(*context->visibility_ranges)) {
            return false;
        }
        LayoutVisibilityRange *ranges = budget_realloc(
            context->layout->budget, context->visibility_ranges,
            capacity * sizeof(*ranges));
        if (ranges == NULL) return false;
        context->visibility_ranges = ranges;
        context->visibility_range_capacity = capacity;
    }
    context->visibility_ranges[context->visibility_range_count++] =
        (LayoutVisibilityRange) {
            .command_start = (uint32_t) command_start,
            .command_end = (uint32_t) context->layout->count,
            .link_start = (uint32_t) link_start,
            .link_end = (uint32_t) context->layout->link_count,
            .control_start = (uint32_t) control_start,
            .control_end = (uint32_t) context->layout->control_count,
            .hidden = hidden
        };
    return true;
}

static bool resolve_visibility_kind(
    LayoutContext *context, size_t count, unsigned kind)
{
    if (count == 0) return true;
    uint8_t *hidden = budget_calloc(
        context->layout->budget, count, sizeof(*hidden));
    if (hidden == NULL) return false;
    for (size_t reverse = context->visibility_range_count;
         reverse != 0; reverse--) {
        const LayoutVisibilityRange *range =
            &context->visibility_ranges[reverse - 1u];
        size_t start = kind == 0 ? range->command_start
            : (kind == 1 ? range->link_start : range->control_start);
        size_t end = kind == 0 ? range->command_end
            : (kind == 1 ? range->link_end : range->control_end);
        if (end > count) end = count;
        if (start > end) start = end;
        memset(hidden + start, range->hidden ? 1 : 0, end - start);
    }
    for (size_t i = 0; i < count; i++) {
        if (!hidden[i]) continue;
        if (kind == 0) {
            context->layout->commands[i].opacity_scale = 0;
            draw_command_set_backdrop_blur(&context->layout->commands[i], 0u);
        } else if (kind == 1) {
            context->layout->links[i].width = 0;
            context->layout->links[i].height = 0;
        } else {
            context->layout->controls[i].width = 0;
            context->layout->controls[i].height = 0;
        }
    }
    budget_free(context->layout->budget, hidden);
    return true;
}

bool layout_resolve_visibility(LayoutContext *context)
{
    if (context == NULL || context->layout == NULL
        || context->visibility_range_count == 0) return true;
    return resolve_visibility_kind(context, context->layout->count, 0)
        && resolve_visibility_kind(context, context->layout->link_count, 1)
        && resolve_visibility_kind(
            context, context->layout->control_count, 2);
}
