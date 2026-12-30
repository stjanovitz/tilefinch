/* Airlock LibFuzzer target: HTML parse -> stylesheet build -> layout build ->
   64x64 tile render + extreme focus-outline paint. Asserts zero budget leaks
   after every input. */
#include "fuzz_airlock.h"

#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/layout.h"
#include "tilefinch/render.h"
#include "tilefinch/style.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int tilefinch_fuzz_html_layout_render_one_input(const uint8_t *data,
                                                size_t size)
{
    if (size > 24u * 1024u) size = 24u * 1024u;
    Budget budget;
    budget_init(&budget, 6u * 1024u * 1024u);
    if (!budget_install_lexbor(&budget)) abort();

    PocDocument doc = {0};
    if (document_parse(&doc, &budget, (const char *) data, size, 64)) {
        Stylesheet sheet = {0};
        if (stylesheet_build(&sheet, &budget, &doc, 240)) {
            LayoutDocument layout = {0};
            if (layout_build(&layout, &budget, &doc, &sheet, NULL, NULL, 240)) {
                uint16_t pixels[64 * 64];
                memset(pixels, 0, sizeof(pixels));
                TileCache cache = {0};
                if (tile_cache_init(&cache, &budget, &layout, 4)
                    && tile_cache_set_frame(&cache, pixels, 64u * 64u)) {
                    (void) tile_cache_render_frame(&cache, 0, 64, 64, NULL);
                }
                tile_cache_destroy(&cache);
                if (size >= 8u) {
                    int x = (int) (int16_t) ((uint16_t) data[0]
                                             | ((uint16_t) data[1] << 8));
                    int y = (int) (int16_t) ((uint16_t) data[2]
                                             | ((uint16_t) data[3] << 8));
                    int w = (int) (int16_t) ((uint16_t) data[4]
                                             | ((uint16_t) data[5] << 8));
                    int h = (int) (int16_t) ((uint16_t) data[6]
                                             | ((uint16_t) data[7] << 8));
                    render_paint_focus_outline(pixels, 64u * 64u, 64, 64,
                                               x, y, w, h);
                    render_paint_authored_focus_outline(
                        pixels, 64u * 64u, 64, 64, x, y, w, h,
                        3, 1, 1u, 0x3366ffu, 200u);
                }
            }
            layout_destroy(&layout);
        }
        stylesheet_destroy(&sheet);
    }
    document_destroy(&doc);

    if (!budget_uninstall_lexbor(&budget) || budget.current != 0) {
        fprintf(stderr, "fuzz_html_layout_render leak: budget.current=%zu\n",
                budget.current);
        abort();
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_html_layout_render_one_input(data, size);
}
#endif
