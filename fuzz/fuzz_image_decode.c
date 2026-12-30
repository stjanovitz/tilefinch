/* Airlock LibFuzzer target: PNG/JPEG/WebP/GIF/SVG image decoding through
   image_resource_decode_checked(). Asserts zero budget leaks on every input. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/resources.h"
#include "../src/image_decode_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int tilefinch_fuzz_image_decode_one_input(const uint8_t *data, size_t size)
{
    if (size == 0) return 0;
    if (size > 64u * 1024u) size = 64u * 1024u;
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);

    unsigned char *encoded = budget_malloc(&budget, size);
    if (encoded == NULL) return 0;
    memcpy(encoded, data, size);

    /* Probe real container dimensions first so scaling/mismatch paths are
       exercised; fall back to input-derived fuzzed dimensions otherwise. */
    int probed_w = 0, probed_h = 0, components = 0;
    bool is_webp = false;
    int width = (int) (data[0] & 63u) + 1;
    int height = (int) (data[size - 1u] & 63u) + 1;
    int source_width = width;
    int source_height = height;
    if (image_decode_probe_info(&budget, encoded, size, &probed_w, &probed_h,
                                &components, &is_webp) == IMAGE_DECODE_PROBE_SUPPORTED
        && probed_w > 0 && probed_h > 0) {
        source_width = probed_w;
        source_height = probed_h;
        width = probed_w > 256 ? 256 : probed_w;
        height = probed_h > 256 ? 256 : probed_h;
    }

    /* Try decoding as an ordinary raster (PNG/JPEG/WebP/GIF). */
    ImageResource resource = {0};
    resource.encoded = encoded;
    resource.encoded_length = size;
    resource.width = width;
    resource.height = height;
    resource.source_width = source_width;
    resource.source_height = source_height;

    unsigned char *pixels = NULL;
    if (image_resource_decode_checked(&resource, &budget, &pixels)
            == IMAGE_DECODE_SUCCEEDED
        && pixels != NULL) {
        image_resource_free_decoded(&budget, pixels);
    }

    /* Also try vector/SVG raster path when the bytes look like markup or
       when the first byte selects vector mode. */
    if (data[0] == '<' || (data[0] & 0x0fu) == 0x0fu) {
        resource.retarget_flags = IMAGE_RETARGET_VECTOR;
        pixels = NULL;
        if (image_resource_decode_checked(&resource, &budget, &pixels)
                == IMAGE_DECODE_SUCCEEDED
            && pixels != NULL) {
            image_resource_free_decoded(&budget, pixels);
        }
    }

    budget_free(&budget, encoded);
    if (budget.current != 0) {
        fprintf(stderr, "fuzz_image_decode leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_image_decode_one_input(data, size);
}
#endif
