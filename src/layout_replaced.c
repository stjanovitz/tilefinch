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
    float scale = (float) LONGER_SIDE / fmaxf(across, down);
    *width = (int) fmaxf(1.0f, roundf(across * scale));
    *height = (int) fmaxf(1.0f, roundf(down * scale));
    return true;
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
    int width = available ? image_resource_intrinsic_width(image) : 0;
    int height = available ? image_resource_intrinsic_height(image) : 0;
    if ((default_lengths || canvas) && (width <= 0 || height <= 0)) {
        width = 300;
        height = audio_controls ? 54 : 150;
    }
    enum { PAST_ANY_CONTAINER = 8192 };
    bool ratio_only = (available
            || (tag == LXB_TAG_SVG
                && layout_svg_view_box_size(node, &width, &height)))
        && !(style->aspect_width > 0 && style->aspect_height > 0)
        && layout_replaced_ratio_only(node, image);
    if (ratio_only && width < PAST_ANY_CONTAINER) {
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
        .fallback_dimensions = !available && default_lengths
            && !(style->aspect_width > 0 && style->aspect_height > 0)
    };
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
