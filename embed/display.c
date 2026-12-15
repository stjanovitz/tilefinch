/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
/* Partial reads of a frame for display transfer. Pure functions: no view
   state, no allocation. Compiled only into the standalone library. */
#include "tilefinch/display.h"

#include <stdint.h>
#include <string.h>

/* Byte positions of the channels inside one output pixel; alpha < 0 means
   the format has no fourth byte. The two 16 bit formats are handled apart. */
typedef struct { unsigned char bytes; signed char red, green, blue, alpha; } DisplayLayoutRow;
static const DisplayLayoutRow display_formats[] = {
    [TILEFINCH_DISPLAY_RGB565] = {2, -1, -1, -1, -1},
    [TILEFINCH_DISPLAY_RGB565_BE] = {2, -1, -1, -1, -1},
    [TILEFINCH_DISPLAY_RGB888] = {3, 0, 1, 2, -1},
    [TILEFINCH_DISPLAY_BGR888] = {3, 2, 1, 0, -1},
    [TILEFINCH_DISPLAY_RGBA8888] = {4, 0, 1, 2, 3},
    [TILEFINCH_DISPLAY_BGRX8888] = {4, 2, 1, 0, 3},
};
enum { DISPLAY_FORMAT_COUNT = sizeof display_formats / sizeof display_formats[0] };

size_t tilefinch_display_pixel_bytes(TilefinchDisplayFormat format)
{
    return (unsigned)format < DISPLAY_FORMAT_COUNT ? display_formats[format].bytes : 0;
}

static bool frame_valid(const TilefinchFrame *frame)
{
    return frame && frame->pixels && frame->width >= 1 && frame->width <= TILEFINCH_MAX_WIDTH &&
        frame->height >= 1 && frame->height <= TILEFINCH_MAX_HEIGHT &&
        frame->stride_pixels >= (size_t)frame->width &&
        frame->stride_pixels <= SIZE_MAX / 2u / (size_t)frame->height;
}

static bool layout_valid(const TilefinchDisplayLayout *layout)
{
    return layout && layout->struct_size == sizeof(*layout) &&
        tilefinch_display_pixel_bytes(layout->format) != 0 &&
        (unsigned)layout->rotation <= TILEFINCH_ROTATE_270;
}

static bool turned(const TilefinchDisplayLayout *layout)
{
    return layout->rotation == TILEFINCH_ROTATE_90 || layout->rotation == TILEFINCH_ROTATE_270;
}

bool tilefinch_display_map(const TilefinchFrame *frame, const TilefinchDisplayLayout *layout,
    TilefinchRect frame_rect, TilefinchRect *panel_rect)
{
    if (!panel_rect) return false;
    *panel_rect = (TilefinchRect){0};
    if (!frame_valid(frame) || !layout_valid(layout)) return false;
    int64_t left = frame_rect.x > 0 ? frame_rect.x : 0;
    int64_t top = frame_rect.y > 0 ? frame_rect.y : 0;
    int64_t right = (int64_t)frame_rect.x + frame_rect.width;
    int64_t bottom = (int64_t)frame_rect.y + frame_rect.height;
    if (frame_rect.width <= 0 || frame_rect.height <= 0) return false;
    if (right > frame->width) right = frame->width;
    if (bottom > frame->height) bottom = frame->height;
    if (right <= left || bottom <= top) return false;
    int x = (int)left, y = (int)top, w = (int)(right - left), h = (int)(bottom - top);
    int W = frame->width, H = frame->height;
    switch (layout->rotation) {
    case TILEFINCH_ROTATE_0: *panel_rect = (TilefinchRect){x, y, w, h}; break;
    case TILEFINCH_ROTATE_90: *panel_rect = (TilefinchRect){H - y - h, x, h, w}; break;
    case TILEFINCH_ROTATE_180: *panel_rect = (TilefinchRect){W - x - w, H - y - h, w, h}; break;
    default: *panel_rect = (TilefinchRect){y, W - x - w, h, w}; break;
    }
    return true;
}

bool tilefinch_display_read(const TilefinchFrame *frame, const TilefinchDisplayLayout *layout,
    TilefinchRect panel_rect, void *pixels, size_t pitch_bytes, size_t capacity)
{
    if (!frame_valid(frame) || !layout_valid(layout) || !pixels) return false;
    int panel_width = turned(layout) ? frame->height : frame->width;
    int panel_height = turned(layout) ? frame->width : frame->height;
    if (panel_rect.x < 0 || panel_rect.y < 0 || panel_rect.width < 1 || panel_rect.height < 1 ||
        panel_rect.width > panel_width - panel_rect.x ||
        panel_rect.height > panel_height - panel_rect.y) return false;
    const DisplayLayoutRow *format = &display_formats[layout->format];
    size_t row_bytes = (size_t)panel_rect.width * format->bytes;
    if (pitch_bytes < row_bytes || capacity < row_bytes ||
        (size_t)(panel_rect.height - 1) > (capacity - row_bytes) / pitch_bytes) return false;
    size_t extent = (size_t)(panel_rect.height - 1) * pitch_bytes + row_bytes;
    uintptr_t out_start = (uintptr_t)pixels, out_end = out_start + extent;
    uintptr_t frame_start = (uintptr_t)frame->pixels;
    uintptr_t frame_end = frame_start +
        ((size_t)(frame->height - 1) * frame->stride_pixels + (size_t)frame->width) * 2u;
    if (out_start < frame_end && frame_start < out_end) return false;

    /* Every pointer formed below addresses a pixel of the rectangle or a
       byte of a written row: the first frame pixel of a panel row, and
       pixel i of that row by indexing, never by stepping past the end. */
    ptrdiff_t stride = (ptrdiff_t)frame->stride_pixels;
    int W = frame->width, H = frame->height;
    for (int r = 0; r < panel_rect.height; ++r) {
        int py = panel_rect.y + r, px = panel_rect.x;
        int fx, fy;
        ptrdiff_t step;
        switch (layout->rotation) {
        case TILEFINCH_ROTATE_0: fx = px; fy = py; step = 1; break;
        case TILEFINCH_ROTATE_90: fx = py; fy = H - 1 - px; step = -stride; break;
        case TILEFINCH_ROTATE_180: fx = W - 1 - px; fy = H - 1 - py; step = -1; break;
        default: fx = W - 1 - py; fy = px; step = stride; break;
        }
        const uint16_t *src = frame->pixels + (size_t)fy * frame->stride_pixels + (size_t)fx;
        unsigned char *dst = (unsigned char *)pixels + (size_t)r * pitch_bytes;
        if (layout->format == TILEFINCH_DISPLAY_RGB565 && step == 1) {
            memcpy(dst, src, row_bytes);
            continue;
        }
        for (int i = 0; i < panel_rect.width; ++i) {
            uint16_t value = src[i * step];
            unsigned char *out = dst + (size_t)i * format->bytes;
            if (layout->format == TILEFINCH_DISPLAY_RGB565) {
                memcpy(out, &value, 2);
                continue;
            }
            if (layout->format == TILEFINCH_DISPLAY_RGB565_BE) {
                out[0] = (unsigned char)(value >> 8);
                out[1] = (unsigned char)value;
                continue;
            }
            unsigned red = value >> 11, green = (value >> 5) & 63u, blue = value & 31u;
            out[format->red] = (unsigned char)((red << 3) | (red >> 2));
            out[format->green] = (unsigned char)((green << 2) | (green >> 4));
            out[format->blue] = (unsigned char)((blue << 3) | (blue >> 2));
            if (format->alpha >= 0) out[format->alpha] = 255;
        }
    }
    return true;
}
