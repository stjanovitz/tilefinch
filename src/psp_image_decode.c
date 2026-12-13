#include "tilefinch/psp_image_decode.h"
#include "image_decode_internal.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

bool psp_image_download_candidate(const char *path)
{
    const char *ext = path ? strrchr(path, '.') : NULL;
    return ext && (!strcasecmp(ext, ".png") || !strcasecmp(ext, ".webp")
        || !strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg")
        || !strcasecmp(ext, ".bmp") || !strcasecmp(ext, ".gif"));
}

static bool decode(Budget *budget, const uint8_t *data, size_t length,
                   size_t pixel_limit_bytes, const TilefinchImagePreview *preview,
                   ImageResource *out, PspImagePoll poll, void *context)
{
    int w, h, components;
    if (!budget || !out || !data || !length || length > INT32_MAX
        || image_decode_probe_info(budget, data, length, &w, &h, &components, NULL)
            != IMAGE_DECODE_PROBE_SUPPORTED
        || w <= 0 || h <= 0 || w > 65535 || h > 65535) return false;
    size_t pixels = budget_remaining(budget);
    if (pixels > pixel_limit_bytes) pixels = pixel_limit_bytes;
    pixels /= 4u;
    if (!pixels) return false;
    /* Match the row decoders' reduced sampling steps. Refuse an enormous
       source even if the thumbnail would fit: the decoder must visit it. */
    if ((size_t) w > 32u * 1024u * 1024u / (unsigned) h) return false;
    ImageResource source = {
        .encoded = (uint8_t *) data, .encoded_length = length,
        .source_width = w, .source_height = h
    };
    while ((size_t) w > pixels / (unsigned) h) {
        w = (w + 1) / 2;
        h = (h + 1) / 2;
    }
    if (preview && (source.source_width != preview->source_width
        || source.source_height != preview->source_height
        || w < preview->width || h < preview->height
        || (w == preview->width && h == preview->height))) return false;
    source.width = w;
    source.height = h;
    if (poll && !poll(context)) return false;
    if (image_decode_with_poll(&source, budget, &source.pixels, poll, context)
            != IMAGE_DECODE_SUCCEEDED) return false;
    if (poll && !poll(context)) {
        image_resource_free_decoded(budget, source.pixels);
        return false;
    }
    source.encoded = NULL;
    source.encoded_length = 0;
    source.owns_pixels = true;
    *out = source;
    return true;
}

bool psp_image_decode(Budget *budget, const uint8_t *data, size_t length,
                      size_t pixel_limit_bytes, ImageResource *out)
{
    return decode(budget, data, length, pixel_limit_bytes, NULL, out, NULL, NULL);
}

bool psp_image_upgrade(Budget *budget, const ImageResource *preview,
                       size_t pixel_limit_bytes, ImageResource *out)
{
    return psp_image_refine(budget, preview, pixel_limit_bytes, out, NULL, NULL);
}

bool psp_image_refine(Budget *budget, const ImageResource *preview,
    size_t pixel_limit_bytes, ImageResource *out, PspImagePoll poll, void *context)
{
    if (!preview || preview == out) return false;
    TilefinchImagePreview image = {
        .rgba = preview->pixels, .width = preview->width, .height = preview->height,
        .source_width = preview->source_width, .source_height = preview->source_height,
        .encoded = preview->encoded, .encoded_length = preview->encoded_length,
        .refine_bytes = pixel_limit_bytes
    };
    return psp_image_refine_preview(budget, &image, out, poll, context);
}

bool psp_image_refine_preview(Budget *budget, const TilefinchImagePreview *preview,
    ImageResource *out, PspImagePoll poll, void *context)
{
    if (!preview || !preview->rgba || preview->refine_bytes < 4
        || (preview->width >= preview->source_width
            && preview->height >= preview->source_height)) return false;
    return decode(budget, preview->encoded, preview->encoded_length,
                  preview->refine_bytes, preview, out, poll, context);
}

bool psp_image_file_decode(Budget *budget, const char *path, size_t file_limit,
                           size_t pixel_limit_bytes, ImageResource *out)
{
    return psp_image_read(budget, path, file_limit, pixel_limit_bytes, out, NULL, NULL);
}

bool psp_image_read(Budget *budget, const char *path, size_t file_limit,
    size_t pixel_limit_bytes, ImageResource *out, PspImagePoll poll, void *context)
{
    if (!budget || !path || !out || !file_limit || pixel_limit_bytes < 4) return false;
    if (poll && !poll(context)) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    uint8_t *data = NULL;
    if (size > 0 && size <= INT32_MAX && (size_t) size <= file_limit
        && fseek(file, 0, SEEK_SET) == 0)
        data = budget_malloc_category(budget, BUDGET_CATEGORY_RESOURCE, (size_t) size);
    size_t read_bytes = 0;
    while (data && read_bytes < (size_t) size) {
        size_t chunk = (size_t) size - read_bytes;
        if (chunk > 16384u) chunk = 16384u;
        if ((poll && !poll(context)) || fread(data + read_bytes, 1, chunk, file) != chunk)
            break;
        read_bytes += chunk;
    }
    bool read = data && read_bytes == (size_t) size
        && fgetc(file) == EOF && !ferror(file);
    bool ok = fclose(file) == 0 && read
        && decode(budget, data, (size_t) size, pixel_limit_bytes, NULL, out, poll, context);
    budget_free(budget, data);
    return ok;
}
