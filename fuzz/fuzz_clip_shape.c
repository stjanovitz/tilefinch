/* Airlock LibFuzzer target: CSS clip-path parsing, outline rasterization,
   and polygon row-span queries. Asserts zero budget leaks after every input. */
#include "fuzz_airlock.h"

#include "clip_shape.h"
#include "tilefinch/budget.h"
#include "tilefinch/style.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int32_t fuzz_read_i32(const uint8_t *data, size_t size, size_t offset,
                             int32_t fallback)
{
    if (offset + 4u > size) return fallback;
    uint32_t raw = (uint32_t) data[offset]
        | ((uint32_t) data[offset + 1u] << 8)
        | ((uint32_t) data[offset + 2u] << 16)
        | ((uint32_t) data[offset + 3u] << 24);
    int32_t out = 0;
    memcpy(&out, &raw, sizeof(out));
    return out;
}

int tilefinch_fuzz_clip_shape_one_input(const uint8_t *data, size_t size)
{
    if (size > 8u * 1024u) size = 8u * 1024u;
    Budget budget;
    budget_init(&budget, 1u * 1024u * 1024u);

    Stylesheet sheet = {0};
    sheet.budget = &budget;
    ClipShape shape = {0};
    char text_buf[1024];
    size_t copy = size < sizeof(text_buf) - 1u ? size : sizeof(text_buf) - 1u;
    if (copy != 0) memcpy(text_buf, data, copy);
    text_buf[copy] = '\0';
    if (copy > 0 && clip_shape_parse(&sheet, text_buf, &shape)) {
        (void) clip_shape_always_empty(&shape);
        int width = fuzz_read_i32(data, size, 0u, 64);
        int height = fuzz_read_i32(data, size, 4u, 64);
        int box[4] = {0, 0, 0, 0};
        ClipShapeRegion region = {0};
        clip_shape_resolve(&sheet, &shape, width, height, box, 16.0f,
                           &budget, &region);
        int left = 0, right = 0;
        for (int y = -2; y < 8; y++) {
            (void) clip_shape_row_span(region.code, width, height, y,
                                       &left, &right);
        }
        (void) clip_shape_scale_code(region.code, 3, 2);
        (void) clip_shape_rotate_code(region.code, 1u, width, height);
        clip_shape_polygon_free(&budget, &region.polygon);
    }

    /* Directly exercise polygon outline construction & span scanning. */
    int w = (size >= 2u) ? (int) (int8_t) data[0] : 32;
    int h = (size >= 2u) ? (int) (int8_t) data[1] : 32;
    ClipShapeOutline outline = {0};
    clip_shape_outline_begin(&outline, &budget, w, h);
    for (size_t i = 2u; i + 5u <= size && i < 200u; i += 5u) {
        float x = (float) (int16_t) ((uint16_t) data[i]
                                     | ((uint16_t) data[i + 1u] << 8));
        float y = (float) (int16_t) ((uint16_t) data[i + 2u]
                                     | ((uint16_t) data[i + 3u] << 8));
        bool starts = (data[i + 4u] & 1u) != 0;
        clip_shape_outline_point(&outline, x, y, starts);
    }
    ClipShapePolygon polygon = {0};
    if (clip_shape_outline_end(&outline, &polygon)) {
        int left = 0, right = 0;
        for (int y = -2; y < 12; y++) {
            (void) clip_shape_polygon_span(&polygon, 0, w, h, y, 0u,
                                           &left, &right);
        }
        clip_shape_polygon_free(&budget, &polygon);
    }
    if (budget.current != 0) {
        fprintf(stderr, "fuzz_clip_shape leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_clip_shape_one_input(data, size);
}
#endif
