#ifndef TILEFINCH_PSP_IMAGE_DECODE_H
#define TILEFINCH_PSP_IMAGE_DECODE_H

#include "tilefinch/resources.h"
#include "tilefinch/page_services.h"

/* An owned RGBA raster, independent of the input. Release the pixels using
 * image_resource_free_decoded. Never replaces an earlier output on failure. */
bool psp_image_decode(Budget *budget, const uint8_t *data, size_t length,
                      size_t pixel_limit_bytes, ImageResource *out);
bool psp_image_file_decode(Budget *budget, const char *path, size_t file_limit,
                           size_t pixel_limit_bytes, ImageResource *out);
bool psp_image_download_candidate(const char *path);
/* Never discard the preview or perform network I/O. Only a strictly
 * sharper result with matching natural dimensions is published. */
bool psp_image_upgrade(Budget *budget, const ImageResource *preview,
                       size_t pixel_limit_bytes, ImageResource *out);

/* Returning false stops at the next file/decoder checkpoint. The callback
   runs synchronously; it must not dispatch page work or nested decodes. */
typedef bool (*PspImagePoll)(void *context);
bool psp_image_read(Budget *budget, const char *path, size_t file_limit,
    size_t pixel_limit_bytes, ImageResource *out, PspImagePoll poll, void *context);
bool psp_image_refine_preview(Budget *budget, const TilefinchImagePreview *preview,
    ImageResource *out, PspImagePoll poll, void *context);
bool psp_image_refine(Budget *budget, const ImageResource *preview,
    size_t pixel_limit_bytes, ImageResource *out, PspImagePoll poll, void *context);

#endif
