/* Block decorations: the paint-command emission phase that runs before a
   block's children are laid out, and the back-patch phase that resizes those
   same commands once the border-box height is known. The two halves
   communicate through LayoutBlockPaintPlan. Split out of layout_block.c. */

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

#define LAYOUT_BACKDROP_FILTER_COMMAND_LIMIT 4u

/* The color `fraction` of the way between two stops. Channels weigh by
   alpha, as the painted ramp does: fading in does not darken. */
static uint32_t layout_gradient_color_between(uint32_t from, uint32_t to,
                                              float fraction)
{
    float from_weight = (float) (from >> 24) * (1.0f - fraction);
    float to_weight = (float) (to >> 24) * fraction;
    float alpha = from_weight + to_weight;
    if (alpha < 0.5f) return 0;
    uint32_t color = (uint32_t) (alpha + 0.5f) << 24;
    for (unsigned bits = 0; bits < 24u; bits += 8u) {
        float value = ((float) ((from >> bits) & 0xffu) * from_weight
                       + (float) ((to >> bits) & 0xffu) * to_weight) / alpha;
        color |= (uint32_t) (value + 0.5f) << bits;
    }
    return color;
}

/* Repoints a linear gradient's stops so that a window of its box shows the
   same colors when it is filled as a box of its own. Position is linear
   along the gradient line whatever the angle, so the window's own line is a
   scaled and shifted part of the full one. */
static StyleGradient layout_gradient_window(
    const StyleGradient *full, int box_x, int box_y, int box_width,
    int box_height, int x, int y, int width, int height)
{
    StyleGradient window = *full;
    float radians = (float) (full->angle & STYLE_GRADIENT_ANGLE_MASK)
                    * 0.017453292f;
    float across = sinf(radians), down = -cosf(radians);
    float full_line = fabsf((float) box_width * across)
                      + fabsf((float) box_height * down);
    float line = fabsf((float) width * across)
                 + fabsf((float) height * down);
    if (full_line < 1.0f || line < 1.0f) return window;
    float shift = ((float) (2 * (box_x - x) + box_width - width) * across
                   + (float) (2 * (box_y - y) + box_height - height) * down)
                  / 2.0f;
    unsigned count = full->stop_count, kept = 0;
    if (count > STYLE_GRADIENT_STOP_LIMIT) count = STYLE_GRADIENT_STOP_LIMIT;
    /* Stops are stored in 255ths, so one meant for the window's edge can
       land this far beside it. */
    float slack = 0.5f / 255.0f * full_line / line;
    float before = 0.0f;
    for (unsigned i = 0; i < count; i++) {
        float at = 0.5f + (((float) full->stop_position[i] / 255.0f - 0.5f)
                               * full_line + shift) / line;
        bool starts = at <= slack, ends = at >= 1.0f - slack && !starts;
        uint32_t color = full->stop_argb[i];
        if (i != 0 && ((!starts && before < 0.0f) || (ends && before < 1.0f))
            && at > before) {
            uint32_t from = full->stop_argb[i - 1u];
            /* The stop kept from before the start becomes the start. */
            if (!starts && before < 0.0f)
                window.stop_argb[kept - 1u] = layout_gradient_color_between(
                    from, color, -before / (at - before));
            if (ends)
                color = layout_gradient_color_between(
                    from, color, (1.0f - before) / (at - before));
        }
        before = at;
        if (starts) kept = 0;
        window.stop_argb[kept] = color;
        window.stop_position[kept++] = starts ? 0u : ends ? 255u
            : (int16_t) (at * 255.0f + 0.5f);
        if (ends) break;
    }
    if (kept == 1u) {
        window.stop_argb[1] = window.stop_argb[0];
        window.stop_position[0] = 0u;
        window.stop_position[kept++] = 255u;
    }
    window.stop_count = (uint8_t) kept;
    return window;
}

/* `background-size: 0` turns the picture off. */
static bool background_size_empty(unsigned fit, unsigned flags,
                                  unsigned width, unsigned height)
{
    return fit == 0 && (flags & STYLE_BACKGROUND_SIZE_EXPLICIT) != 0
        && ((width == 0 && (flags & STYLE_BACKGROUND_WIDTH_AUTO) == 0)
            || (height == 0 && (flags & STYLE_BACKGROUND_HEIGHT_AUTO) == 0));
}

/* Gives a gradient fill, so far covering the paint area, the box that
   background-size, -position and -repeat ask for. A box larger than the
   area shows a window of the ramp; what a window cannot express is painted
   box by box. */
__attribute__((noinline)) void layout_place_gradient_fill(
    LayoutContext *context, DrawCommand *command,
    const StylePaintLayer *layer, int origin_x, int origin_y,
    int origin_width, int origin_height)
{
    size_t slot = 0;
    if ((layer->flags & STYLE_BACKGROUND_SIZE_EXPLICIT) == 0
        || layer->fit != 0 || command->width <= 0 || command->height <= 0
        || origin_width <= 0 || origin_height <= 0
        || !draw_command_fill_gradient(command, &slot)
        || slot >= context->layout->gradient_count) return;
    const StyleGradient gradient = context->layout->gradients[slot];
    int width = (layer->flags & STYLE_BACKGROUND_WIDTH_AUTO) != 0
        ? origin_width
        : (layer->flags & STYLE_BACKGROUND_WIDTH_PERCENT) != 0
              ? layout_scale_dimension(origin_width, layer->width, 100)
              : layer->width;
    int height = (layer->flags & STYLE_BACKGROUND_HEIGHT_AUTO) != 0
        ? origin_height
        : (layer->flags & STYLE_BACKGROUND_HEIGHT_PERCENT) != 0
              ? layout_scale_dimension(origin_height, layer->height, 100)
              : layer->height;
    if (width <= 0 || height <= 0) {
        command->width = 0;
        command->opacity_scale = 0;
        return;
    }
    bool pixels = (layer->flags & STYLE_BACKGROUND_POSITION_PIXELS) != 0;
    int x = pixels || (layer->position_edges
                       & STYLE_PAINT_POSITION_X_PIXELS) != 0
        ? layer->position_x
        : (int) ((int64_t) (origin_width - width) * layer->position_x / 100);
    int y = pixels || (layer->position_edges
                       & STYLE_PAINT_POSITION_Y_PIXELS) != 0
        ? layer->position_y
        : (int) ((int64_t) (origin_height - height) * layer->position_y / 100);
    if ((layer->position_edges & STYLE_PAINT_POSITION_FROM_RIGHT) != 0)
        x = origin_width - width - x;
    if ((layer->position_edges & STYLE_PAINT_POSITION_FROM_BOTTOM) != 0)
        y = origin_height - height - y;
    x += origin_x;
    y += origin_y;
    unsigned angle = gradient.angle & STYLE_GRADIENT_ANGLE_MASK;
    bool linear = (gradient.angle & STYLE_GRADIENT_RADIAL) == 0;
    bool repeats = false;
    bool flat = true;
    for (unsigned i = 1; i < gradient.stop_count
             && i < STYLE_GRADIENT_STOP_LIMIT; i++)
        flat = flat && gradient.stop_argb[i] == gradient.stop_argb[0];
    int left = command->x, right = command->x + command->width;
    int top = command->y, bottom = command->y + command->height;
    /* Repeats of a ramp that does not change in a direction join up. Where
       the box covers its origin area and only the border shows a repeat,
       the end colors go on under the border instead. */
    if ((layer->flags & STYLE_BACKGROUND_NO_REPEAT_X) != 0) {
        if (x > left) left = x;
        if (x + width < right) right = x + width;
    } else if (flat || (linear && angle % 180u == 0u)) {
        x = left;
        width = right - left;
    } else if (x > origin_x || x + width < origin_x + origin_width) {
        repeats = true;
    }
    if ((layer->flags & STYLE_BACKGROUND_NO_REPEAT_Y) != 0) {
        if (y > top) top = y;
        if (y + height < bottom) bottom = y + height;
    } else if (flat || (linear && angle % 180u == 90u)) {
        y = top;
        height = bottom - top;
    } else if (y > origin_y || y + height < origin_y + origin_height) {
        repeats = true;
    }
    if (right <= left || bottom <= top) {
        command->width = 0;
        command->opacity_scale = 0;
        return;
    }
    if (repeats || (!flat && (!linear || gradient.flags != 0
                              || (gradient.angle
                                  & STYLE_GRADIENT_REPEATING) != 0)
                    && (left != x || top != y || right != x + width
                        || bottom != y + height))) {
        LayoutGradientTile tile = {x - left, y - top, width, height};
        if (!layout_intern_gradient_tile(context->layout, &gradient, tile,
                                         &slot)) return;
        draw_command_set_fill_gradient(command, slot);
    } else if (left != x || top != y || right != x + width
               || bottom != y + height) {
        StyleGradient window = layout_gradient_window(
            &gradient, x, y, width, height, left, top, right - left,
            bottom - top);
        if (!layout_intern_gradient(context->layout, &window, &slot)) return;
        draw_command_set_fill_gradient(command, slot);
    }
    if (left != command->x || top != command->y
        || right != command->x + command->width
        || bottom != command->y + command->height) command->radius = 0;
    command->x = left;
    command->y = top;
    command->width = right - left;
    command->height = bottom - top;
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
    command->opacity_scale = fill.opacity_scale;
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

/* Emit the decoration commands for one block: outer box shadows, the rounded
   border stroke, the background fill, the background gradient, the background
   image, the overlay gradient, and a gradient mask.  Their heights are not
   known yet -- the command indices recorded in `plan` are back-patched by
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
    const StylePaintLayer *mask_layer =
        paint_stack != NULL && paint_stack->mask_count != 0
        ? &paint_stack->masks[0] : NULL;
    const ImageResource *element_mask = mask_layer != NULL
        && mask_layer->kind == STYLE_PAINT_IMAGE_URL
        ? images_find_mask_source(context->images, node,
                                  mask_layer->image, PSEUDO_NONE)
        : images_find_mask_node(context->images, node);
    bool element_mask_declared = mask_layer != NULL
        && mask_layer->kind != STYLE_PAINT_IMAGE_NONE;
    bool layered_background = paint_stack != NULL
        && (paint_stack->components
            & STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE) != 0;
    const bool background_sized_away = !layered_background
        && background_size_empty(style->background_fit,
                                 style->background_size_flags,
                                 style->background_width,
                                 style->background_height);
    const ImageResource *element_background =
        layered_background || background_sized_away ? NULL
        : (style->background_image != NULL
           ? images_find_background_source(
               context->images, node, style->background_image, PSEUDO_NONE)
           : images_find_background_node(context->images, node));
    /* An empty placeholder the page's script left unfilled shows its
       <noscript> image (image_noscript_arm), keyed to the box itself. */
    size_t noscript_length = 0;
    bool noscript_cover = !layered_background
        && style->background_image == NULL
        && !image_resource_available(element_background)
        && image_noscript_placeholder_source(context->sheet, node,
                                             &noscript_length) != NULL
        && image_resource_available(images_find_node(context->images, node));
    if (noscript_cover)
        element_background = images_find_node(context->images, node);
    if (element_mask_declared
        && !image_resource_available(element_mask)) {
        if (mask_layer->kind == STYLE_PAINT_IMAGE_URL) {
            layout_size_mask_visual(context,
                layout_note_unresolved_external_visual(
                    context, node, mask_layer->image,
                    IMAGE_PRIORITY_KIND_MASK, PSEUDO_NONE), style);
        }
    }
    if (layered_background) {
        for (size_t i = 0; i < paint_stack->background_count; i++) {
            const StylePaintLayer *layer = &paint_stack->backgrounds[i];
            if (layer->kind != STYLE_PAINT_IMAGE_URL
                || background_size_empty(layer->fit, layer->flags,
                                         layer->width, layer->height))
                continue;
            const ImageResource *resource = images_find_background_source(
                context->images, node, layer->image, PSEUDO_NONE);
            if (!image_resource_available(resource)) {
                layout_note_unresolved_external_visual(
                    context, node, layer->image,
                    IMAGE_PRIORITY_KIND_BACKGROUND, PSEUDO_NONE);
            }
        }
    } else if (style->background_image_kind == STYLE_BACKGROUND_IMAGE_URL
        && !background_sized_away
        && !image_resource_available(element_background)) {
        ImagePriorityTarget *target = layout_note_unresolved_external_visual(
            context, node, style->background_image,
            IMAGE_PRIORITY_KIND_BACKGROUND, PSEUDO_NONE);
        /* Its tile size, for the loader (the area is filled in once the
           box is final). The root and body backgrounds paint the canvas,
           not their box. */
        if (target != NULL && node->local_name != LXB_TAG_HTML
            && node->local_name != LXB_TAG_BODY) {
            uint8_t fit = style->background_fit;
            if (paint_stack != NULL && paint_stack->background_count != 0
                && paint_stack->backgrounds[0].fit != 0)
                fit = paint_stack->backgrounds[0].fit;
            target->background_size_width = style->background_width;
            target->background_size_height = style->background_height;
            target->background_size_flags = style->background_size_flags;
            target->background_fit = fit;
            target->background_sized = true;
        }
    }
    size_t background_index = (size_t) -1;
    size_t background_gradient_index = (size_t) -1;
    size_t background_image_index = (size_t) -1;
    size_t background_overlay_index = (size_t) -1;
    size_t mask_gradient_index = (size_t) -1;
    size_t rounded_border_index = (size_t) -1;
    size_t background_layer_indices[STYLE_PAINT_LAYER_LIMIT] = {
        (size_t) -1, (size_t) -1, (size_t) -1
    };
    const ImageResource *background_layer_resources[
        STYLE_PAINT_LAYER_LIMIT] = {0};
    uint8_t background_layer_stack_indices[STYLE_PAINT_LAYER_LIMIT] = {0};
    uint8_t background_layer_count = 0;
    DrawCommand rounded_border_command = {0};
    bool rounded_border_pending = false;
    const StylePaintLayer *background_geometry =
        paint_stack != NULL && paint_stack->background_count != 0
        ? &paint_stack->backgrounds[
              layered_background ? paint_stack->background_count - 1u : 0u]
        : NULL;
    StylePaintBox background_clip = background_geometry != NULL
        && (paint_stack->components
            & STYLE_PAINT_COMPONENT_BACKGROUND_BOX) != 0
        ? (StylePaintBox) background_geometry->clip
        : STYLE_PAINT_BOX_BORDER;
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
       The layer count and every geometry component are hard-clamped at parse
       time (STYLE_BOX_SHADOW_* in style.h), so this loop is bounded and adds
       at most four commands per element.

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
    for (size_t i = box_shadow_count + (outset_slot && box_shadow_count == focus_shadow_index);
         i-- > 0;) {
        bool focus_layer = outset_slot && i == focus_shadow_index;
        const StyleBoxShadow *shadow = focus_layer && i == box_shadow_count ? &focus_shadow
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
        /* The analytic shadow distance field is uniform-radius. Preserve the
           largest authored corner so a nonuniform box never leaks shadow
           through its silhouette; fills, images, borders, and masks retain
           the exact four-corner code. */
        int radius = style_border_radius_maximum(border_radius_code);
        if (radius > 0) radius = style_border_radius_adjust(radius, spread);
        /* A hard (unblurred), unspread shadow on a square box offset along
           one axis is visible only as the strip it sticks out by; the
           patch below turns it into that fill once the height is known.
           MDN's table-of-contents links draw their left rule this way
           (`box-shadow: -2px 0 0`) over a transparent background, so the
           full-silhouette approximation painted grey blocks. */
        bool strip = blur == 0 && spread == 0 && radius == 0
            && !style_border_radius_is_packed(border_radius_code)
            && ((shadow->offset_x != 0) != (shadow->offset_y != 0));
        DrawCommand layer = {
            .type = DRAW_SHADOW_RECT,
            .text = focus_layer || (!outset_slot && box_shadow_count == 1 && blur == 0)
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
    }
    bool uniform_border_visual =
        border_colors[STYLE_BORDER_TOP] == border_colors[STYLE_BORDER_RIGHT]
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
    bool rounded_border = style_border_radius_maximum(border_radius_code) > 0
                          && uniform_border_visual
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
    if (rounded_border
        && border_alphas[STYLE_BORDER_TOP] == 255
        && background_clip == STYLE_PAINT_BOX_BORDER) {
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
    if (!background_clips_to_text
        && (style->has_background || backdrop_blur != 0u)
        && !element_mask_declared) {
        DrawCommand background = {.type = DRAW_FILL_RECT,
                                  .x = outer_x + background_inset_left,
                                  .y = outer_y + background_inset_top,
                                  .width = outer_width
                                      - background_inset_left
                                      - background_inset_right,
                                  .height = 0, .color = style->background,
                                  .scale = 1, .radius = background_radius,
                                  .opacity_scale = alpha_opacity_scale(
                                      style->has_background
                                      ? style->background_alpha : 0)};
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
    /* Paint retained multi-layer backgrounds from back to front. CSS lists
       the topmost layer first, so reverse declaration order is the display-
       list order. Each command keeps its stack index for final-height
       geometry patching below. */
    if (layered_background && !element_mask_declared) {
        for (size_t i = paint_stack->background_count; i-- > 0;) {
            const StylePaintLayer *layer = &paint_stack->backgrounds[i];
            StylePaintBox clip = (paint_stack->components
                                  & STYLE_PAINT_COMPONENT_BACKGROUND_BOX) != 0
                ? (StylePaintBox) layer->clip : STYLE_PAINT_BOX_BORDER;
            if (clip == STYLE_PAINT_BOX_TEXT
                || background_size_empty(layer->fit, layer->flags,
                                         layer->width, layer->height))
                continue;
            int left = 0, top = 0, right = 0, bottom = 0;
            layout_block_style_paint_box_insets(
                style, clip, &left, &top, &right, &bottom);
            DrawCommand command = {
                .x = outer_x + left,
                .y = outer_y + top,
                .width = outer_width - left - right,
                .height = 0,
                .scale = style_border_radius_adjust(
                    border_radius_code, -left),
                .opacity_scale = alpha_opacity_scale(255)
            };
            const ImageResource *resource = NULL;
            if (layer->kind == STYLE_PAINT_IMAGE_GRADIENT
                && layer->gradient.stop_count >= 2) {
                size_t gradient_slot = 0;
                if (!layout_intern_gradient(
                        context->layout, &layer->gradient,
                        &gradient_slot)) continue;
                command.type = DRAW_FILL_RECT;
                /* Fills read their corners from radius; only image
                   commands carry them in scale. */
                command.radius = command.scale;
                command.scale = 1;
                draw_command_set_fill_gradient(&command, gradient_slot);
            } else if (layer->kind == STYLE_PAINT_IMAGE_URL) {
                resource = images_find_background_source(
                    context->images, node, layer->image, PSEUDO_NONE);
                if (!image_resource_available(resource)) continue;
                command.type = DRAW_IMAGE;
                command.image = resource;
                command.image_fit = layer->fit;
            } else {
                continue;
            }
            if (command.width <= 0) continue;
            if (background_layer_count >= STYLE_PAINT_LAYER_LIMIT) break;
            background_layer_indices[background_layer_count] =
                context->layout->count;
            background_layer_resources[background_layer_count] = resource;
            background_layer_stack_indices[background_layer_count] =
                (uint8_t) i;
            background_layer_count++;
            if (layout_add_command(context->layout, command) == NULL) {
                return false;
            }
        }
    }
    /* The gradient arm of the background-image union paints as its own fill
       rect layered over any background colour, mirroring CSS's image-over-
       colour order.  Reusing DRAW_FILL_RECT means border-radius, clipping,
       opacity and paint order all compose exactly as they do for a solid
       background. */
    const StyleGradient *primary_gradient =
        stylesheet_background_gradient(context->sheet, style);
    if (!layered_background
        && !background_clips_to_text
        && style->background_image_kind == STYLE_BACKGROUND_IMAGE_GRADIENT
        && primary_gradient != NULL
        && !element_mask_declared) {
        size_t gradient_slot = 0;
        if (layout_intern_gradient(context->layout,
                                   primary_gradient,
                                   &gradient_slot)) {
            DrawCommand gradient = {.type = DRAW_FILL_RECT,
                                    .x = outer_x + background_inset_left,
                                    .y = outer_y + background_inset_top,
                                    .width = outer_width
                                        - background_inset_left
                                        - background_inset_right,
                                    .height = 0,
                                    .color = style->background,
                                    .scale = 1,
                                    .radius = background_radius,
                                    .opacity_scale =
                                        alpha_opacity_scale(255)};
            draw_command_set_fill_gradient(&gradient, gradient_slot);
            background_gradient_index = context->layout->count;
            if (layout_add_command(context->layout, gradient) == NULL) {
                return false;
            }
        }
    }
    if (!layered_background
        && !background_clips_to_text
        && image_resource_available(element_background)
        && !element_mask_declared) {
        DrawCommand background_image = {
            .type = DRAW_IMAGE,
            .x = outer_x + background_inset_left,
            .y = outer_y + background_inset_top,
            .width = outer_width
                - background_inset_left - background_inset_right,
            .height = 0,
            .image = element_background,
            .image_fit = noscript_cover ? LAYOUT_IMAGE_FIT_COVER
                                        : style->background_fit,
            .scale = background_radius
        };
        if (noscript_cover)
            draw_command_set_object_position(&background_image, 50, 50);
        background_image_index = context->layout->count;
        if (layout_add_command(context->layout, background_image) == NULL) return false;
    }
    const StyleGradient *overlay =
        stylesheet_background_overlay_gradient(
            context->sheet,
            computed_style_background_overlay_gradient(style));
    if (!layered_background && !background_clips_to_text
        && overlay != NULL && !element_mask_declared) {
        size_t gradient_slot = 0;
        if (layout_intern_gradient(context->layout, overlay,
                                   &gradient_slot)) {
            DrawCommand gradient = {
                .type = DRAW_FILL_RECT,
                .x = outer_x + background_inset_left,
                .y = outer_y + background_inset_top,
                .width = outer_width
                    - background_inset_left - background_inset_right,
                .height = 0,
                .radius = background_radius,
                .opacity_scale = 256
            };
            draw_command_set_fill_gradient(&gradient, gradient_slot);
            background_overlay_index = context->layout->count;
            if (layout_add_command(context->layout, gradient) == NULL) {
                return false;
            }
        }
    }
    /* A gradient mask paints the box's own background through it. With no
       background the box has nothing of its own to paint: the mask only
       fades its content, which paints unmasked here. */
    if (mask_layer != NULL && style->has_background
        && mask_layer->kind == STYLE_PAINT_IMAGE_GRADIENT
        && mask_layer->gradient.stop_count >= 2) {
        size_t gradient_slot = 0;
        if (layout_intern_gradient(context->layout, &mask_layer->gradient,
                                   &gradient_slot)) {
            DrawCommand mask = {
                .type = DRAW_FILL_RECT,
                .x = outer_x,
                .y = outer_y,
                .width = outer_width,
                .height = 0,
                .color = style->background,
                .radius = border_radius_code,
                .opacity_scale = alpha_opacity_scale(
                    style->background_alpha),
                .image_fit = LAYOUT_FILL_GRADIENT_AS_MASK
            };
            draw_command_set_fill_gradient(&mask, gradient_slot);
            mask_gradient_index = context->layout->count;
            if (layout_add_command(context->layout, mask) == NULL) {
                return false;
            }
        }
    }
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
    plan->paint_stack = paint_stack;
    plan->mask_layer = mask_layer;
    plan->background_geometry = background_geometry;
    plan->element_mask = element_mask;
    plan->element_background = element_background;
    plan->noscript_cover = noscript_cover;
    plan->background_index = background_index;
    plan->background_gradient_index = background_gradient_index;
    plan->background_image_index = background_image_index;
    plan->background_overlay_index = background_overlay_index;
    plan->mask_gradient_index = mask_gradient_index;
    plan->rounded_border_index = rounded_border_index;
    plan->shadow_index_start = shadow_index_start;
    plan->shadow_command_count = shadow_command_count;
    plan->background_layer_count = background_layer_count;
    for (size_t i = 0; i < STYLE_PAINT_LAYER_LIMIT; i++) {
        plan->background_layer_indices[i] = background_layer_indices[i];
        plan->background_layer_resources[i] =
            background_layer_resources[i];
        plan->background_layer_stack_indices[i] =
            background_layer_stack_indices[i];
    }
    plan->border_radius_code = border_radius_code;
    plan->background_inset_left = background_inset_left;
    plan->background_inset_top = background_inset_top;
    plan->background_inset_right = background_inset_right;
    plan->background_inset_bottom = background_inset_bottom;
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

/* The solid sides of a rounded border that differ in width or color, as one
   stroke for each color side by side needs, into `strokes` (room for four).
   Zero when each side is drawn square as before: no rounding, a dashed or
   dotted side, or a box that is all border. */
static TILEFINCH_OUT_OF_LINE size_t layout_rounded_border_sides(
    const ComputedStyle *style, const LayoutBlockPaintPlan *plan,
    const DrawCommand *box, DrawCommand *strokes)
{
    const int widths[4] = {style->border.top, style->border.right,
                           style->border.bottom, style->border.left};
    if (style_border_radius_maximum(plan->border_radius_code) <= 0
        || (int64_t) widths[1] + widths[3] >= box->width
        || (int64_t) widths[0] + widths[2] >= box->height) return 0;
    unsigned sides[4] = {0};
    int widest = 0;
    size_t shown = 0, first = 0;
    bool one_color = true;
    for (unsigned side = 0; side < 4u; side++) {
        StyleBorderLine line = computed_style_border_line(
            style, (StyleBorderSide) side);
        if (widths[side] <= 0 || line == STYLE_BORDER_NONE) continue;
        if (line != STYLE_BORDER_SOLID || widths[side] > 65535) return 0;
        sides[side] = (unsigned) widths[side];
        if (widths[side] > widest) widest = widths[side];
        if (shown++ == 0) first = side;
        else if (plan->border_colors[side] != plan->border_colors[first]
                 || plan->border_alphas[side] != plan->border_alphas[first])
            one_color = false;
    }
    size_t count = 0;
    for (unsigned side = 0; side < 4u; side++) {
        if (sides[side] == 0 || (one_color && side != first)
            || plan->border_alphas[side] == 0) continue;
        DrawCommand *stroke = &strokes[count++];
        *stroke = *box;
        stroke->type = DRAW_STROKE_RECT;
        stroke->image_fit = LAYOUT_STROKE_SIDES;
        stroke->letter_spacing = one_color ? 0 : (int8_t) (side + 1u);
        stroke->scale = widest;
        stroke->radius = plan->border_radius_code;
        stroke->color = plan->border_colors[side];
        stroke->opacity_scale = alpha_opacity_scale(plan->border_alphas[side]);
        draw_command_set_stroke_sides(stroke, sides);
    }
    return count;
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
    const StylePaintStack *paint_stack = plan->paint_stack;
    const StylePaintLayer *background_geometry = plan->background_geometry;
    const ImageResource *element_background = plan->element_background;
    size_t background_index = plan->background_index;
    size_t background_gradient_index = plan->background_gradient_index;
    size_t background_image_index = plan->background_image_index;
    size_t background_overlay_index = plan->background_overlay_index;
    size_t mask_gradient_index = plan->mask_gradient_index;
    size_t rounded_border_index = plan->rounded_border_index;
    size_t shadow_index_start = plan->shadow_index_start;
    size_t shadow_command_count = plan->shadow_command_count;
    uint8_t background_layer_count = plan->background_layer_count;
    int background_inset_left = plan->background_inset_left;
    int background_inset_top = plan->background_inset_top;
    int background_inset_right = plan->background_inset_right;
    int background_inset_bottom = plan->background_inset_bottom;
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
    if (background_index != (size_t) -1) {
        DrawCommand *background =
            &context->layout->commands[background_index];
        background->height =
            content_bottom - outer_y - background_inset_top
            - background_inset_bottom;
        if (background->height <= 0) {
            background->width = 0;
            background->opacity_scale = 0;
        }
    }
    if (background_gradient_index != (size_t) -1) {
        DrawCommand *gradient =
            &context->layout->commands[background_gradient_index];
        gradient->height =
            content_bottom - outer_y - background_inset_top
            - background_inset_bottom;
        if (gradient->height <= 0) {
            gradient->width = 0;
            gradient->opacity_scale = 0;
        }
        const StylePaintLayer placed = {
            .width = style->background_width,
            .height = style->background_height,
            .position_x = style->background_position_x,
            .position_y = style->background_position_y,
            .fit = style->background_fit,
            .flags = style->background_size_flags};
        const StylePaintLayer *layer = background_geometry != NULL
            ? background_geometry : &placed;
        StylePaintBox origin = background_geometry != NULL
            && (paint_stack->components
                & STYLE_PAINT_COMPONENT_BACKGROUND_BOX) != 0
            ? (StylePaintBox) background_geometry->origin
            : STYLE_PAINT_BOX_PADDING;
        int left = 0, top = 0, right = 0, bottom = 0;
        layout_block_style_paint_box_insets(
            style, origin, &left, &top, &right, &bottom);
        layout_place_gradient_fill(
            context, gradient, layer, outer_x + left, outer_y + top,
            outer_width - left - right,
            content_bottom - outer_y - top - bottom);
    }
    if (background_overlay_index != (size_t) -1) {
        DrawCommand *gradient =
            &context->layout->commands[background_overlay_index];
        gradient->height =
            content_bottom - outer_y - background_inset_top
            - background_inset_bottom;
        if (gradient->height <= 0) {
            gradient->width = 0;
            gradient->opacity_scale = 0;
        }
    }
    if (mask_gradient_index != (size_t) -1) {
        DrawCommand *mask =
            &context->layout->commands[mask_gradient_index];
        mask->height = content_bottom - outer_y;
        if (mask->height <= 0) {
            mask->width = 0;
            mask->opacity_scale = 0;
        }
    }
    for (size_t i = 0; i < background_layer_count; i++) {
        size_t command_index = plan->background_layer_indices[i];
        size_t stack_index = plan->background_layer_stack_indices[i];
        if (command_index == (size_t) -1 || paint_stack == NULL
            || stack_index >= paint_stack->background_count) continue;
        const StylePaintLayer *layer =
            &paint_stack->backgrounds[stack_index];
        DrawCommand *command = &context->layout->commands[command_index];
        StylePaintBox clip = (paint_stack->components
                              & STYLE_PAINT_COMPONENT_BACKGROUND_BOX) != 0
            ? (StylePaintBox) layer->clip : STYLE_PAINT_BOX_BORDER;
        int clip_left = 0, clip_top = 0, clip_right = 0, clip_bottom = 0;
        layout_block_style_paint_box_insets(
            style, clip, &clip_left, &clip_top,
            &clip_right, &clip_bottom);
        int area_width = outer_width - clip_left - clip_right;
        int area_height = content_bottom - outer_y
                          - clip_top - clip_bottom;
        command->x = outer_x + clip_left;
        command->y = outer_y + clip_top;
        command->width = area_width;
        command->height = area_height;
        int layer_radius = style_border_radius_adjust(
            plan->border_radius_code, -clip_left);
        if (command->type == DRAW_FILL_RECT) command->radius = layer_radius;
        else command->scale = layer_radius;
        if (area_width <= 0 || area_height <= 0) {
            command->width = 0;
            command->opacity_scale = 0;
            continue;
        }
        const ImageResource *resource =
            plan->background_layer_resources[i];
        if (LAYOUT_TRACE(context->layout, PAINT)
            && context->trace_paint_lines++ < 64) {
            fprintf(stderr,
                    "layout-paint-layer stack=%zu kind=%u box=%d,%d,%dx%d "
                    "fit=%u flags=%u image=%dx%d source=%s\n",
                    stack_index, (unsigned) layer->kind,
                    command->x, command->y,
                    command->width, command->height,
                    (unsigned) layer->fit, (unsigned) layer->flags,
                    resource == NULL ? 0 : resource->source_width,
                    resource == NULL ? 0 : resource->source_height,
                    layer->image == NULL ? "" : layer->image);
        }
        if (command->type == DRAW_FILL_RECT
            || image_resource_available(resource)) {
            StylePaintBox origin = (paint_stack->components
                                    & STYLE_PAINT_COMPONENT_BACKGROUND_BOX)
                != 0 ? (StylePaintBox) layer->origin
                     : STYLE_PAINT_BOX_PADDING;
            int origin_left = 0, origin_top = 0;
            int origin_right = 0, origin_bottom = 0;
            layout_block_style_paint_box_insets(
                style, origin, &origin_left, &origin_top,
                &origin_right, &origin_bottom);
            if (command->type == DRAW_FILL_RECT) {
                layout_place_gradient_fill(
                    context, command, layer, outer_x + origin_left,
                    outer_y + origin_top,
                    outer_width - origin_left - origin_right,
                    content_bottom - outer_y - origin_top - origin_bottom);
                continue;
            }
            command->x += origin_left - clip_left;
            command->y += origin_top - clip_top;
            layout_block_size_paint_image_command(
                command, layer, resource,
                outer_width - origin_left - origin_right,
                content_bottom - outer_y - origin_top - origin_bottom);
        }
    }
    if (background_image_index != (size_t) -1) {
        DrawCommand *background_image =
            &context->layout->commands[background_image_index];
        int area_width = outer_width - background_inset_left
                         - background_inset_right;
        int area_height = content_bottom - outer_y - background_inset_top
                          - background_inset_bottom;
        StylePaintBox origin_box = background_geometry != NULL
            && (paint_stack->components
                & STYLE_PAINT_COMPONENT_BACKGROUND_BOX) != 0
            ? (StylePaintBox) background_geometry->origin
            : STYLE_PAINT_BOX_PADDING;
        int origin_left = 0, origin_top = 0;
        int origin_right = 0, origin_bottom = 0;
        layout_block_style_paint_box_insets(
            style, origin_box, &origin_left, &origin_top,
            &origin_right, &origin_bottom);
        int origin_width = outer_width - origin_left - origin_right;
        int origin_height = content_bottom - outer_y - origin_top
                            - origin_bottom;
        int origin_delta_x = origin_left - background_inset_left;
        int origin_delta_y = origin_top - background_inset_top;
        if (origin_width < 0) origin_width = 0;
        if (origin_height < 0) origin_height = 0;
        background_image->height = area_height;
        if (area_height <= 0) {
            background_image->width = 0;
            background_image->opacity_scale = 0;
        }
        if (background_geometry != NULL
            && background_geometry->fit != 0) {
            background_image->image_fit = background_geometry->fit;
            layout_block_set_paint_layer_object_position(
                background_image, background_geometry);
        } else if (style->background_fit != 0 && !plan->noscript_cover) {
            const StylePaintLayer placed = {
                .position_x = style->background_position_x,
                .position_y = style->background_position_y,
                .flags = style->background_size_flags
                    & STYLE_BACKGROUND_POSITION_PIXELS};
            layout_block_set_paint_layer_object_position(
                background_image, &placed);
        }
        if (plan->noscript_cover) {
            /* Already a centered cover of the paint area. */
        } else if ((style->background_size_flags
             & STYLE_BACKGROUND_SIZE_EXPLICIT) != 0) {
            int image_width = 0, image_height = 0;
            layout_background_tile_size(
                style->background_size_flags, style->background_width,
                style->background_height, area_width, area_height,
                element_background, &image_width, &image_height);
            bool pixels = (style->background_size_flags
                           & STYLE_BACKGROUND_POSITION_PIXELS) != 0;
            int offset_x = origin_delta_x
                + (pixels ? style->background_position_x
                   : (origin_width - image_width)
                     * style->background_position_x / 100);
            int offset_y = origin_delta_y
                + (pixels ? style->background_position_y
                   : (origin_height - image_height)
                     * style->background_position_y / 100);
            bool tile_x = (style->background_size_flags
                           & STYLE_BACKGROUND_NO_REPEAT_X) == 0;
            bool tile_y = (style->background_size_flags
                           & STYLE_BACKGROUND_NO_REPEAT_Y) == 0;
            background_image->image_fit =
                tile_x && tile_y ? LAYOUT_IMAGE_FIT_SPRITE_TILE_XY
                : (tile_x ? LAYOUT_IMAGE_FIT_SPRITE_TILE_X
                   : (tile_y ? LAYOUT_IMAGE_FIT_SPRITE_TILE_Y
                             : LAYOUT_IMAGE_FIT_SPRITE));
            draw_command_set_image_offset(background_image,
                                          offset_x, offset_y);
            draw_command_set_image_sprite_size(background_image,
                                               image_width, image_height);
        } else if (style->background_fit == 0) {
            /* CSS initial sizing: paint at the image's natural size,
               positioned by background-position and tiled per
               background-repeat, clipped by the paint area.  Pixel
               positions are sprite-sheet crops; percent positions align
               natural size against the area. */
            bool pixels = (style->background_size_flags
                           & STYLE_BACKGROUND_POSITION_PIXELS) != 0;
            int natural_width = 0, natural_height = 0;
            layout_image_auto_size(element_background, origin_width,
                                   origin_height, &natural_width,
                                   &natural_height);
            int offset_x = pixels ? style->background_position_x
                : (origin_width - natural_width)
                  * style->background_position_x / 100;
            int offset_y = pixels ? style->background_position_y
                : (origin_height - natural_height)
                  * style->background_position_y / 100;
            offset_x += origin_delta_x;
            offset_y += origin_delta_y;
            bool tile_x = (style->background_size_flags
                           & STYLE_BACKGROUND_NO_REPEAT_X) == 0;
            bool tile_y = (style->background_size_flags
                           & STYLE_BACKGROUND_NO_REPEAT_Y) == 0;
            background_image->image_fit =
                tile_x && tile_y ? LAYOUT_IMAGE_FIT_SPRITE_TILE_XY
                : (tile_x ? LAYOUT_IMAGE_FIT_SPRITE_TILE_X
                   : (tile_y ? LAYOUT_IMAGE_FIT_SPRITE_TILE_Y
                             : LAYOUT_IMAGE_FIT_SPRITE));
            draw_command_set_image_offset(background_image,
                                          offset_x, offset_y);
            if (element_background->no_natural_size)
                draw_command_set_image_sprite_size(
                    background_image, natural_width, natural_height);
        }
    }
    if (rounded_border_index != (size_t) -1) {
        context->layout->commands[rounded_border_index].height =
            content_bottom - outer_y;
    }
    DrawCommand decoration_strokes[STYLE_BOX_SHADOW_LIMIT + 5u];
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
            decoration_strokes[decoration_stroke_count++] = layer;
            continue;
        }
        /* The slot keeps the border box it is found by. */
        DrawCommand *slot = &decoration_strokes[0];
        slot->color = layer.color;
        slot->scale = layer.scale;
        slot->opacity_scale = layer.opacity_scale;
    }
    if (!rounded_border && !collapsed_table_cell) {
        const DrawCommand box = {
            .x = outer_x, .y = outer_y, .width = outer_width,
            .height = content_bottom - outer_y};
        size_t sides = layout_rounded_border_sides(
            style, plan, &box, &decoration_strokes[decoration_stroke_count]);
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
        if (!collapsed_table_cell && computed_style_border_line(
                style, STYLE_BORDER_TOP) == STYLE_BORDER_SOLID)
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
        if (!collapsed_table_cell && computed_style_border_line(
                style, STYLE_BORDER_BOTTOM) == STYLE_BORDER_SOLID)
            layout_border_triangle(&decoration_strokes[decoration_stroke_count - 1],
                &style->border, STYLE_BORDER_BOTTOM, outer_x, outer_y,
                outer_width, content_bottom - outer_y);
    }
    if (!rounded_border && style->border.left > 0 && border_height > 0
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
        if (!collapsed_table_cell && computed_style_border_line(
                style, STYLE_BORDER_LEFT) == STYLE_BORDER_SOLID)
            layout_border_triangle(&decoration_strokes[decoration_stroke_count - 1],
                &style->border, STYLE_BORDER_LEFT, outer_x, outer_y,
                outer_width, content_bottom - outer_y);
    }
    if (!rounded_border && style->border.right > 0 && border_height > 0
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
        if (!collapsed_table_cell && computed_style_border_line(
                style, STYLE_BORDER_RIGHT) == STYLE_BORDER_SOLID)
            layout_border_triangle(&decoration_strokes[decoration_stroke_count - 1],
                &style->border, STYLE_BORDER_RIGHT, outer_x, outer_y,
                outer_width, content_bottom - outer_y);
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
