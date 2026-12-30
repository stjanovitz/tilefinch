/* The intrinsic model of a replaced element (img, svg, video, audio, canvas,
   iframe, or an element replaced by CSS content), shared by the block,
   inline and flex/grid intrinsic paths. Each path keeps its own placement;
   which elements count, their natural size and the 300x150 (audio 300x54)
   default box are answered here once. */

#include "layout_internal.h"

#include <math.h>

#include "tilefinch_compiler.h"

/* A root <svg> without width and height attributes gives only the ratio of
   its viewBox; a picture file's decoder has noted the same of its root. */
static bool layout_replaced_ratio_only(lxb_dom_node_t *node,
                                       const ImageResource *image)
{
    if (node->local_name != LXB_TAG_SVG) return image->no_natural_size;
    static const char *const sizes[] = {"width", "height"};
    size_t length = 0;
    for (size_t i = 0; i < 2; i++) {
        const char *value = document_attribute(node, sizes[i], &length);
        if (value != NULL && length != 0 && value[length - 1u] != '%'
            && value[0] >= '0' && value[0] <= '9') return false;
    }
    return document_attribute(node, "viewBox", &length) != NULL;
}

/* The ratio an inline <svg>'s viewBox gives its box before the picture is
   drawn. Without one the box is empty, no look finds it near the reader,
   and an icon a script adds late is never drawn at all. */
static TILEFINCH_OUT_OF_LINE bool layout_svg_view_box_size(
    lxb_dom_node_t *node, int *width, int *height)
{
    enum { LONGER_SIDE = 4096 };
    size_t length = 0;
    const char *value = document_attribute(node, "viewBox", &length);
    char text[96];
    if (value == NULL || length == 0 || length >= sizeof(text)) return false;
    for (size_t i = 0; i < length; i++)
        text[i] = value[i] == ',' ? ' ' : value[i];
    text[length] = '\0';
    float x = 0.0f, y = 0.0f, across = 0.0f, down = 0.0f;
    if (sscanf(text, "%f %f %f %f", &x, &y, &across, &down) != 4
        || !(across > 0.0f && down > 0.0f)
        || !isfinite(across) || !isfinite(down)) return false;
    /* Keep small integer ratios exact: rounding 3:2 to 4096:2731
       loses a pixel when a definite height determines the width. */
    float longer = fmaxf(across, down);
    if (longer <= LONGER_SIDE && across == (int)across && down == (int)down) {
        *width = (int)across;
        *height = (int)down;
    } else {
        *width = (int) fmaxf(1.0f, roundf(across / longer * LONGER_SIDE));
        *height = (int) fmaxf(1.0f, roundf(down / longer * LONGER_SIDE));
    }
    return true;
}

/* An <svg>'s width or height in pixels, or -1 for a percentage or none. */
static int layout_svg_attribute_size(lxb_dom_node_t *node, const char *name)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    return value != NULL && memchr(value, '%', length) != NULL
        ? -1 : html_dimension_attribute(node, name);
}

void layout_replaced_info(LayoutContext *context, lxb_dom_node_t *node,
                          const ComputedStyle *style,
                          LayoutReplacedInfo *info)
{
    const ImageResource *image = layout_replaced_image(context, node, style);
    bool available = image_resource_available(image)
                     && image->width > 0 && image->height > 0;
    lxb_tag_id_t tag = node->local_name;
    bool canvas = tag == LXB_TAG_CANVAS;
    bool audio_controls = layout_audio_has_controls(node);
    /* Video, iframe and controlled audio size as two independent default
       lengths; canvas as a 300x150 bitmap with that ratio. */
    bool default_lengths = tag == LXB_TAG_VIDEO || tag == LXB_TAG_IFRAME
                           || audio_controls;
    /* A frame's picture is drawn to the box it got, so it says nothing of
       the size the frame should have. */
    bool natural = available && tag != LXB_TAG_IFRAME;
    int width = natural ? image_resource_intrinsic_width(image) : 0;
    int height = natural ? image_resource_intrinsic_height(image) : 0;
    if (canvas) {
        /* A published bitmap may hold fewer pixels than the page asked for. */
        width = html_dimension_attribute(node, "width");
        height = html_dimension_attribute(node, "height");
        if (width < 0) width = 300;
        if (height < 0) height = 150;
    } else if (default_lengths && (width <= 0 || height <= 0)) {
        width = 300;
        height = audio_controls ? 54 : 150;
    }
    /* An <svg> without a viewBox has a ratio only from two sizes in
       pixels; a side without one is as long as the default object. */
    size_t length = 0;
    /* One without a width or a height shows nothing: pages keep symbols and
       filters in such an element. */
    int across = tag == LXB_TAG_SVG
        ? layout_svg_attribute_size(node, "width") : -1;
    int down = tag == LXB_TAG_SVG
        ? layout_svg_attribute_size(node, "height") : -1;
    bool nothing = tag == LXB_TAG_SVG
        && ((style->has_width ? !style->width_percent && style->width == 0
                                    && style->width_offset == 0
                              : across == 0)
            || (style->has_height ? !style->height_percent
                                        && style->height == 0 : down == 0));
    if (nothing) {
        available = false;
        width = height = 0;
    }
    bool sides = tag == LXB_TAG_SVG && !nothing && (available
        ? image->svg_box == IMAGE_SVG_BOX_CUT
            || image->svg_box == IMAGE_SVG_BOX_FOLLOWED
        : document_attribute(node, "viewBox", &length) == NULL);
    if (sides) {
        sides = across <= 0 || down <= 0;
        width = across > 0 ? across : 300;
        height = down > 0 ? down : 150;
    }
    enum { PAST_ANY_CONTAINER = 8192 };
    bool from_view_box = !nothing && !available && tag == LXB_TAG_SVG
        && layout_svg_view_box_size(node, &width, &height);
    bool ratio_only = !nothing && (available || from_view_box)
        && !(style->aspect_width > 0 && style->aspect_height > 0)
        && layout_replaced_ratio_only(node, image);
    /* An <svg> with a small integer viewBox and auto CSS width/height is
       ratio-only even when CSS aspect-ratio, preserveAspectRatio="none", or
       an overridden HTML width/height attribute is present, so it fills its
       container rather than collapsing to raw viewBox units or overflowing. */
    if (tag == LXB_TAG_SVG && !nothing && !sides
        && !style->has_width && !style->has_height
        && (from_view_box
            || (available
                && (image->svg_box == IMAGE_SVG_BOX_RATIO
                    || (image->svg_box == IMAGE_SVG_BOX_STRETCHED
                        && document_attribute(node, "viewBox", &length) != NULL)))))
        ratio_only = true;
    if (ratio_only && width > 0 && width < PAST_ANY_CONTAINER) {
        int factor = PAST_ANY_CONTAINER / width + 1;
        if (height <= LAYOUT_COORDINATE_LIMIT / factor) {
            width *= factor;
            height *= factor;
        }
    }
    *info = (LayoutReplacedInfo) {
        .image = image,
        .natural_width = width,
        .natural_height = height,
        .available = available,
        .canvas = canvas,
        .audio_controls = audio_controls,
        .ratio_only = ratio_only,
        .fallback_dimensions = (sides || (!natural && default_lengths))
            && !(style->aspect_width > 0 && style->aspect_height > 0)
    };
}

bool layout_replaced_overflows(const lxb_dom_node_t *node,
                               const ComputedStyle *style,
                               const LayoutReplacedInfo *info)
{
    return node->local_name == LXB_TAG_SVG
        && (!info->ratio_only || style->has_width || style->has_height);
}

void layout_place_inline_svg(DrawCommand *command, const ComputedStyle *style)
{
    const ImageResource *image = command->image;
    if (image == NULL || image->svg_box == IMAGE_SVG_BOX_STRETCHED) return;
    int width = image_resource_intrinsic_width(image);
    int height = image_resource_intrinsic_height(image);
    if (image->svg_box == IMAGE_SVG_BOX_CUT) {
        if (image->svg_overflows) {
            command->x = layout_add_coordinate(command->x, -image->svg_left);
            command->y = layout_add_coordinate(command->y, -image->svg_above);
            command->width = image->full_width;
            command->height = image->full_height;
            return;
        }
        if (width == command->width && height == command->height) return;
        command->image_fit = LAYOUT_IMAGE_FIT_SPRITE;
        draw_command_set_image_offset(command, 0, 0);
        draw_command_set_image_sprite_size(command, width, height);
        return;
    }
    /* A picture of a size of its own, or without its markup to draw it
       again from, is scaled as it is. */
    int64_t apart = (int64_t) width * command->height
        - (int64_t) height * command->width;
    if (apart < 0) apart = -apart;
    bool sized = style->has_width && !style->width_percent
        && style->has_height && !style->height_percent;
    if (image->svg_box == IMAGE_SVG_BOX_RATIO
        && (sized || image->encoded == NULL)) {
        if (apart > width && apart > height)
            command->image_fit = LAYOUT_IMAGE_FIT_CONTAIN;
        return;
    }
    /* The CSS size of the box, for the raster (RetargetNeed.box). */
    draw_command_set_image_sprite_size(command, command->width,
                                       command->height);
}

void layout_replaced_note_unresolved(LayoutContext *context,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *style,
                                     const LayoutReplacedInfo *info)
{
    if (info->available) return;
    if (style->generated_image)
        layout_note_unresolved_external_visual(context, node,
            style->generated_text, IMAGE_PRIORITY_KIND_BACKGROUND, PSEUDO_NONE);
    if (node->local_name != LXB_TAG_IMG) return;
    size_t source_length = 0;
    const char *source = document_attribute(node, "src", &source_length);
    if (source == NULL || source_length == 0) {
        source = document_attribute(node, "srcset", &source_length);
    }
    if (source != NULL && source_length != 0) {
        layout_note_unresolved_external_visual(
            context, node, NULL, IMAGE_PRIORITY_KIND_DOCUMENT, PSEUDO_NONE);
    }
}
