static int test_canvas_setup_publication(void)
{
    enum { W = 480, H = 272, GUARD = 16, SOURCE_STRIDE = 2048 };
    static _Alignas(16) unsigned char packed[320 * 180 * 4 + 16];
    static _Alignas(16) unsigned char native_pixels[SOURCE_STRIDE * 180 + 16];
    static _Alignas(16) uint16_t frame[W * H + 2 * GUARD];
    static uint16_t expected[W * H + 2 * GUARD];
    static unsigned char packed_before[sizeof(packed)];
    static unsigned char native_before[sizeof(native_pixels)];
    for (size_t i = 0; i < sizeof(packed); i++) packed[i] = (unsigned char) (i * 37u + 11u);
    for (size_t i = 0; i < sizeof(native_pixels); i++)
        native_pixels[i] = (unsigned char) (i * 53u + 29u);
    memcpy(packed_before, packed, sizeof(packed));
    memcpy(native_before, native_pixels, sizeof(native_pixels));
    const int widths[] = {4, 12, 40, 320};
    const int heights[] = {2, 8, 16, 180};
    size_t admitted = 0, fallback = 0;
    Budget budget;
    budget_init(&budget, 4 * MIB);
    for (unsigned fixture = 0; fixture < 128; fixture++) {
        bool linear = (fixture & 64u) != 0;
        int sw = widths[fixture & 3u], sh = heights[fixture & 3u];
        if (linear && (fixture & 4u)) sw--;
        int dw = linear ? sw : sw / 2 * 3;
        int dh = linear && !(fixture & 16u) ? sh : sh == 180 ? H : sh + sh / 2;
        int x = fixture & 4u ? 1 : 0;
        int scroll = fixture & 8u ? 7 : 0;
        int y = scroll + (fixture & 16u ? 1 : 0);
        bool use_native = (fixture & 32u) != 0;
        bool unaligned = (fixture & 12u) == 12u;
        const unsigned char *source = use_native ? native_pixels : packed;
        size_t source_stride = use_native ? SOURCE_STRIDE : (size_t) sw * 4u;
        source += unaligned ? 1u : 0u;
        ImageCanvasNativeSurface native = {
            .pixels = source, .stride = source_stride, .authoritative = false
        };
        ImageResource image = {
            .pixels = packed + (unaligned && !use_native ? 1u : 0u),
            .width = sw, .height = sh, .source_width = sw, .source_height = sh,
            .is_canvas = true, .canvas_opaque = true,
            .canvas_native = use_native ? native
                                        : (ImageCanvasNativeSurface) {0}
        };
        DrawCommand command = {
            .image = &image, .x = x, .y = y, .width = dw, .height = dh,
            .opacity_scale = 256, .type = DRAW_IMAGE,
            .image_fit = LAYOUT_IMAGE_FIT_STRETCH
        };
        uint32_t order = 0;
        uint8_t flags = 0;
        LayoutDocument layout = {
            .budget = &budget, .commands = &command, .count = 1,
            .paint_order = &order, .paint_order_count = 1,
            .command_flags = &flags, .width = W, .scroll_width = W, .height = H + scroll
        };
        TileCache cache;
        for (size_t i = 0; i < sizeof(frame) / sizeof(frame[0]); i++) frame[i] = 0x5a5au;
        CHECK(tile_cache_init(&cache, &budget, &layout, 1)
              && tile_cache_set_frame(&cache, frame + GUARD, W * H)
              && tile_cache_render_frame(&cache, scroll, W, H, NULL));
        /* Admit the borrowed surface only after the initial generic paint:
           that path deliberately materializes native canvases into RAM. */
        image.canvas_native.authoritative = use_native;
        memcpy(expected, frame, sizeof(frame));
        for (int dy = 0; dy < H; dy++) {
            int local_y = scroll + dy - y;
            if (local_y < 0 || local_y >= dh) continue;
            int sy = local_y * sh / dh;
            for (int dx = 0; dx < W; dx++) {
                int local_x = dx - x;
                if (local_x < 0 || local_x >= dw) continue;
                int sx = local_x * sw / dw;
                const unsigned char *pixel = source + (size_t) sy * source_stride + (size_t) sx * 4u;
                expected[GUARD + (size_t) dy * W + (size_t) dx] = (uint16_t)
                    (((unsigned) (pixel[0] >> 3) << 11)
                     | ((unsigned) (pixel[1] >> 2) << 5) | (pixel[2] >> 3));
            }
        }
        /* Publication retains the browser's scroll thumb over the canvas. */
        if (scroll > 0) {
            int thumb_height = H * H / layout.height;
            int thumb_y = scroll * (H - thumb_height) / (layout.height - H);
            for (int py = 0; py < thumb_height; py++) {
                for (int px = 0; px < 7; px++) {
                    if ((py == 0 || py == thumb_height - 1) && (px < 2 || px > 4))
                        continue;
                    expected[GUARD + (size_t) (thumb_y + py) * W + W - 8u + px]
                        = (uint16_t) ((17u << 11) | (34u << 5) | 17u);
                }
            }
        }
        unsigned linear_before = tilefinch_test_faults()->canvas_linear_rows;
        CHECK(tile_cache_sync_canvas_paint(&cache, x, y, x + dw, y + dh));
        CHECK(tile_cache_render_canvas_frame_fast(&cache, scroll, W, H)
              == RENDER_CANVAS_FRAME_COMPLETE);
        if (memcmp(frame, expected, sizeof(frame)) != 0) {
            fprintf(stderr, "canvas publication pixel mismatch: fixture=%u\n", fixture);
            fprintf(stderr, "scroll=%d last=%d setup=%zu command=%d,%d %dx%d source=%dx%d\n",
                    scroll, cache.last_frame_scroll_y, cache.canvas_setup_frames,
                    cache.layout->commands[0].x, cache.layout->commands[0].y,
                    cache.layout->commands[0].width, cache.layout->commands[0].height,
                    cache.layout->commands[0].image->width, cache.layout->commands[0].image->height);
            for (size_t at = 0; at < sizeof(frame) / sizeof(frame[0]); at++) {
                if (frame[at] != expected[at]) {
                    fprintf(stderr, "first word=%zu actual=%04x expected=%04x\n",
                            at, frame[at], expected[at]);
                    break;
                }
            }
            return 1;
        }
        bool setup = !linear && !unaligned && x % 2 == 0
            && x + dw <= W && y - scroll + dh <= H;
        CHECK(cache.canvas_setup_frames == (setup ? 1u : 0u));
        CHECK((tilefinch_test_faults()->canvas_linear_rows > linear_before) == linear);
        if (linear) {
            /* Compare the old scaler and direct rows over identical data,
               including canaries, clipping, offsets and padded input. */
            tile_cache_validation_canvas_linear(false);
            bool painted = tile_cache_sync_canvas_paint(&cache, x, y, x + dw, y + dh)
                && tile_cache_render_canvas_frame_fast(&cache, scroll, W, H)
                    == RENDER_CANVAS_FRAME_COMPLETE;
            tile_cache_validation_canvas_linear(true);
            CHECK(painted && memcmp(frame, expected, sizeof(frame)) == 0);
        }
        admitted += setup; fallback += !setup;
        /* Revoking native authority selects the canonical packed source,
           without retaining or materializing the borrowed native pointer. */
        if (use_native) {
            image.canvas_native.authoritative = false;
            CHECK(tile_cache_sync_canvas_paint(&cache, x, y, x + dw, y + dh)
                  && tile_cache_render_canvas_frame_fast(&cache, scroll, W, H)
                     == RENDER_CANVAS_FRAME_COMPLETE);
            int top = y - scroll;
            if (frame[GUARD + (size_t) top * W + (size_t) x]
                  != (uint16_t) (((unsigned) (packed[0] >> 3) << 11)
                                 | ((unsigned) (packed[1] >> 2) << 5) | (packed[2] >> 3)))
                fprintf(stderr, "revoked native fixture=%u pixel=%04x packed=%04x\n",
                        fixture, frame[GUARD + (size_t) top * W + (size_t) x],
                        (unsigned) (((unsigned) (packed[0] >> 3) << 11)
                                    | ((unsigned) (packed[1] >> 2) << 5) | (packed[2] >> 3)));
            CHECK(frame[GUARD + (size_t) top * W + (size_t) x]
                  == (uint16_t) (((unsigned) (packed[0] >> 3) << 11)
                                 | ((unsigned) (packed[1] >> 2) << 5) | (packed[2] >> 3))
                  && image.canvas_native.pixels == native.pixels);
        }
        tile_cache_destroy(&cache);
        CHECK(budget.current == 0);
    }
    CHECK(admitted != 0 && fallback != 0
          && memcmp(packed, packed_before, sizeof(packed)) == 0
          && memcmp(native_pixels, native_before, sizeof(native_pixels)) == 0);
    return 0;
}


/* Deferred canvas publication: an eligible full-viewport native canvas frame
   leaves the RAM canvas rectangle untouched and records exactly what the GE
   presenter needs; materializing then yields the pixels the CPU path would
   have written. Anything painted above the canvas, a newer surface, or a
   disabled switch keeps the ordinary path. */
static int test_canvas_deferred_publication(void)
{
    enum { W = 480, H = 272, SOURCE_STRIDE = 2048 };
    static _Alignas(16) unsigned char native_pixels[SOURCE_STRIDE * 180];
    static _Alignas(16) unsigned char packed[320 * 180 * 4];
    static _Alignas(16) uint16_t frame[W * H];
    static uint16_t expected[W * H];
    for (size_t i = 0; i < sizeof(native_pixels); i++)
        native_pixels[i] = (unsigned char) (i * 53u + 29u);
    for (size_t i = 0; i < sizeof(packed); i++)
        packed[i] = (unsigned char) (i * 37u + 11u);
    for (int dy = 0; dy < H; dy++) {
        int sy = dy * 180 / H;
        for (int dx = 0; dx < W; dx++) {
            const unsigned char *pixel = native_pixels
                + (size_t) sy * SOURCE_STRIDE + (size_t) (dx * 320 / W) * 4u;
            expected[(size_t) dy * W + (size_t) dx] = (uint16_t)
                (((unsigned) (pixel[0] >> 3) << 11)
                 | ((unsigned) (pixel[1] >> 2) << 5) | (pixel[2] >> 3));
        }
    }
    Budget budget;
    budget_init(&budget, 4 * MIB);
    /* 0 eligible, 1 engine refused (decoration), 2 overlay above the canvas,
       3 switch off, 4 eligible then the surface moves on. */
    for (unsigned scenario = 0; scenario < 5u; scenario++) {
        ImageCanvasNativeSurface native = {
            .pixels = native_pixels, .stride = SOURCE_STRIDE,
            .authoritative = false
        };
        ImageResource image = {
            .pixels = packed, .width = 320, .height = 180,
            .source_width = 320, .source_height = 180,
            .is_canvas = true, .canvas_opaque = true,
            .canvas_native = native
        };
        DrawCommand commands[2] = {
            { .image = &image, .x = 0, .y = 0, .width = W, .height = H,
              .opacity_scale = 256, .type = DRAW_IMAGE,
              .image_fit = LAYOUT_IMAGE_FIT_STRETCH },
            { .x = 8, .y = 8, .width = 32, .height = 8,
              .color = 0xffffffu, .opacity_scale = 256, .type = DRAW_FILL_RECT }
        };
        uint32_t order[2] = {0, 1};
        uint8_t flags[2] = {0, 0};
        size_t count = scenario == 2u ? 2u : 1u;
        LayoutDocument layout = {
            .budget = &budget, .commands = commands, .count = count,
            .paint_order = order, .paint_order_count = count,
            .command_flags = flags, .width = W, .scroll_width = W, .height = H
        };
        TileCache cache;
        CHECK(tile_cache_init(&cache, &budget, &layout, 1)
              && tile_cache_set_frame(&cache, frame, W * H)
              && tile_cache_render_frame(&cache, 0, W, H, NULL));
        image.canvas_native.authoritative = true;
        /* Poison the canvas rectangle: a deferred frame must not touch it. */
        for (size_t i = 0; i < (size_t) W * H; i++) frame[i] = 0x5a5au;
        tile_cache_set_canvas_defer(scenario != 3u);
        cache.canvas_defer_allowed = scenario != 1u;
        uint32_t serial = image_canvas_native_serial();
        CHECK(tile_cache_sync_canvas_paint(&cache, 0, 0, W, H)
              && tile_cache_render_canvas_frame_fast(&cache, 0, W, H)
                 == RENDER_CANVAS_FRAME_COMPLETE);
        const RenderCanvasDeferral *deferral =
            tile_cache_canvas_deferral(&cache);
        bool expect_deferred = scenario == 0u || scenario == 4u;
        if ((deferral != NULL) != expect_deferred) {
            fprintf(stderr, "deferral scenario=%u deferred=%d\n", scenario,
                    deferral != NULL);
            return 1;
        }
        if (!expect_deferred) {
            /* The ordinary path converted the canvas (an overlay rectangle
               may sit on top in scenario 2). */
            CHECK(frame[(size_t) 100 * W + 100] == expected[(size_t) 100 * W + 100]
                  && tile_cache_canvas_materialize(&cache));
            if (scenario != 2u)
                CHECK(memcmp(frame, expected, sizeof(frame)) == 0);
        } else {
            CHECK(deferral->source == native_pixels
                  && deferral->source_stride == SOURCE_STRIDE
                  && deferral->source_width == 320
                  && deferral->source_height == 180
                  && deferral->x == 0 && deferral->y == 0
                  && deferral->width == W && deferral->height == H
                  && deferral->serial == serial
                  && frame[0] == 0x5a5au && frame[W * H - 1] == 0x5a5au
                  && cache.canvas_deferrals == 1u);
            if (scenario == 0u) {
                CHECK(tile_cache_canvas_materialize(&cache)
                      && tile_cache_canvas_deferral(&cache) == NULL
                      && cache.canvas_materializations == 1u
                      && memcmp(frame, expected, sizeof(frame)) == 0
                      && tile_cache_canvas_materialize(&cache));
            } else {
                image_canvas_native_serial_advance();
                CHECK(!tile_cache_canvas_materialize(&cache)
                      && tile_cache_canvas_deferral(&cache) == NULL
                      && cache.canvas_materialize_failures == 1u
                      && !cache.last_frame_scroll_valid
                      && cache.canvas_paint_pending
                      && frame[0] == 0x5a5au);
                /* The forced repaint (generic tile path) covers the frame
                   again. */
                CHECK(tile_cache_render_frame(&cache, 0, W, H, NULL)
                      && frame[0] != 0x5a5au
                      && frame[(size_t) 100 * W + 100] != 0x5a5au
                      && frame[W * H - 1] != 0x5a5au);
            }
        }
        tile_cache_set_canvas_defer(false);
        tile_cache_destroy(&cache);
        CHECK(budget.current == 0);
    }
    return 0;
}


#include "tilefinch/canvas_ge_presenter.h"

/* Fake GE backend: reproduces the CPU kernel into the back buffer the way
   the PSP GE list does, and lets each case choose the outcome. */
typedef struct {
    int result;            /* forced scale() result when nonzero sentinel */
    bool use_result;
    bool busy;
    bool release_refused;
    unsigned scale_calls, busy_calls, fail_calls, release_calls;
    const char *fail_reason;
    uint16_t expected[480 * 272];
} FakeCanvasGe;

static int fake_canvas_ge_scale(void *context, uint16_t *back,
                                const RenderCanvasDeferral *d,
                                unsigned top, unsigned end,
                                uint64_t *elapsed_us)
{
    FakeCanvasGe *fake = context;
    fake->scale_calls++;
    if (elapsed_us != NULL) *elapsed_us = 700u;
    if (fake->use_result) return fake->result;
    /* Like the device backend: a moved-on surface is refused untouched. */
    if (d->serial != image_canvas_native_serial()) return 0;
    for (unsigned y = top; y < end; y++)
        memcpy(back + (size_t) y * 512u, fake->expected + (size_t) y * 480u,
               480u * sizeof(*back));
    return 1;
}

static bool fake_canvas_ge_busy(void *context)
{
    FakeCanvasGe *fake = context;
    fake->busy_calls++;
    return fake->busy;
}

static void fake_canvas_ge_fail(void *context, const char *reason)
{
    FakeCanvasGe *fake = context;
    fake->fail_calls++;
    fake->fail_reason = reason;
}

static bool fake_canvas_ge_release(void *context)
{
    FakeCanvasGe *fake = context;
    fake->release_calls++;
    return !fake->release_refused;
}

/* Builds one deferred full-viewport canvas frame (poisoned RAM rectangle). */
static bool canvas_presenter_frame(TileCache *cache, Budget *budget,
                                   LayoutDocument *layout, DrawCommand *command,
                                   uint32_t *order, uint8_t *flags,
                                   ImageResource *image,
                                   ImageCanvasNativeSurface *native,
                                   unsigned char *native_pixels,
                                   unsigned char *packed, uint16_t *frame)
{
    *native = (ImageCanvasNativeSurface) {
        .pixels = native_pixels, .stride = 2048, .authoritative = false };
    *image = (ImageResource) {
        .pixels = packed, .width = 320, .height = 180,
        .source_width = 320, .source_height = 180,
        .is_canvas = true, .canvas_opaque = true,
        .canvas_native = *native };
    *command = (DrawCommand) {
        .image = image, .x = 0, .y = 0, .width = 480, .height = 272,
        .opacity_scale = 256, .type = DRAW_IMAGE,
        .image_fit = LAYOUT_IMAGE_FIT_STRETCH };
    *order = 0;
    *flags = 0;
    *layout = (LayoutDocument) {
        .budget = budget, .commands = command, .count = 1,
        .paint_order = order, .paint_order_count = 1, .command_flags = flags,
        .width = 480, .scroll_width = 480, .height = 272 };
    if (!tile_cache_init(cache, budget, layout, 1)
        || !tile_cache_set_frame(cache, frame, 480u * 272u)
        || !tile_cache_render_frame(cache, 0, 480, 272, NULL)) return false;
    image->canvas_native.authoritative = true;
    for (size_t i = 0; i < 480u * 272u; i++) frame[i] = 0x5a5au;
    cache->canvas_defer_allowed = true;
    return tile_cache_sync_canvas_paint(cache, 0, 0, 480, 272)
        && tile_cache_render_canvas_frame_fast(cache, 0, 480, 272)
               == RENDER_CANVAS_FRAME_COMPLETE;
}

/* A WebGL frame still being drawn (images_canvas_frame_hold) is never
   shown: the generic, fast and deferred canvas paths show the held last
   complete frame, or the page beneath before the first one, never the
   drawing buffer (RAM or the PSP's EDRAM surface). */
static int test_canvas_frame_in_progress(void)
{
    enum { W = 480, H = 272, SOURCE_STRIDE = 2048 };
    static _Alignas(16) unsigned char live[320 * 180 * 4];
    static _Alignas(16) unsigned char held[320 * 180 * 4];
    static _Alignas(16) unsigned char native_pixels[SOURCE_STRIDE * 180];
    static _Alignas(16) uint16_t frame[W * H];
    for (size_t i = 0; i < sizeof(live); i += 4) {
        live[i] = 255; live[i + 1] = 0; live[i + 2] = 0; live[i + 3] = 255;
        held[i] = 0; held[i + 1] = 255; held[i + 2] = 0; held[i + 3] = 255;
    }
    for (size_t i = 0; i < sizeof(native_pixels); i += 4) {
        native_pixels[i] = 0; native_pixels[i + 1] = 0;
        native_pixels[i + 2] = 255; native_pixels[i + 3] = 255;
    }
    const uint16_t red = 0xf800u, green = 0x07e0u, blue = 0x001fu;
    Budget budget;
    budget_init(&budget, 4 * MIB);
    /* 0 open with a held frame, 1 open before any complete frame,
       2 published (the drawing buffer is shown). */
    for (unsigned scenario = 0; scenario < 3u; scenario++) {
        ImageCanvasNativeSurface native = {
            .pixels = native_pixels, .stride = SOURCE_STRIDE,
            .authoritative = false
        };
        ImageResource image = {
            .pixels = live, .width = 320, .height = 180,
            .source_width = 320, .source_height = 180,
            .is_canvas = true, .canvas_opaque = true,
            .canvas_native = native,
            .canvas_frame_open = scenario != 2u,
            .canvas_frame_published = scenario != 1u,
            .canvas_held_frame = scenario == 0u ? held : NULL
        };
        DrawCommand command = {
            .image = &image, .x = 0, .y = 0, .width = W, .height = H,
            .opacity_scale = 256, .type = DRAW_IMAGE,
            .image_fit = LAYOUT_IMAGE_FIT_STRETCH
        };
        uint32_t order = 0;
        uint8_t flags = 0;
        LayoutDocument layout = {
            .budget = &budget, .commands = &command, .count = 1,
            .paint_order = &order, .paint_order_count = 1,
            .command_flags = &flags, .width = W, .scroll_width = W, .height = H
        };
        TileCache cache;
        for (size_t i = 0; i < (size_t) W * H; i++) frame[i] = 0x5a5au;
        CHECK(tile_cache_init(&cache, &budget, &layout, 1)
              && tile_cache_set_frame(&cache, frame, W * H)
              && tile_cache_render_frame(&cache, 0, W, H, NULL));
        uint16_t generic = frame[(size_t) 100 * W + 100];
        if (scenario == 0u) CHECK(generic == green);
        else if (scenario == 1u)
            CHECK(generic != red && generic != green && generic != blue
                  && generic != 0x5a5au);
        else CHECK(generic == red);
        /* The GE has drawn into the EDRAM surface since. */
        image.canvas_native.authoritative = true;
        tile_cache_set_canvas_defer(true);
        cache.canvas_defer_allowed = true;
        RenderCanvasFrameResult fast = RENDER_CANVAS_FRAME_FAILED;
        CHECK(tile_cache_sync_canvas_paint(&cache, 0, 0, W, H));
        fast = tile_cache_render_canvas_frame_fast(&cache, 0, W, H);
        const RenderCanvasDeferral *deferral =
            tile_cache_canvas_deferral(&cache);
        if (scenario == 0u) {
            CHECK(fast == RENDER_CANVAS_FRAME_COMPLETE && deferral == NULL
                  && frame[(size_t) 100 * W + 100] == green
                  && frame[0] == green && frame[W * H - 1] == green);
        } else if (scenario == 1u) {
            CHECK(fast == RENDER_CANVAS_FRAME_NOT_APPLICABLE
                  && deferral == NULL
                  && tile_cache_render_frame(&cache, 0, W, H, NULL)
                  && frame[(size_t) 100 * W + 100] == generic);
        } else {
            CHECK(fast == RENDER_CANVAS_FRAME_COMPLETE && deferral != NULL
                  && deferral->source == native_pixels);
        }
        /* The live surface itself is never touched by a painter. */
        CHECK(live[0] == 255 && live[1] == 0 && held[1] == 255);
        tile_cache_set_canvas_defer(false);
        tile_cache_destroy(&cache);
        CHECK(budget.current == 0);
    }
    return 0;
}

static int test_canvas_ge_presenter(void)
{
    static _Alignas(16) unsigned char native_pixels[2048 * 180];
    static _Alignas(16) unsigned char packed[320 * 180 * 4];
    static _Alignas(16) uint16_t frame[480 * 272];
    static uint16_t back[512 * 272];
    static FakeCanvasGe fake;
    for (size_t i = 0; i < sizeof(native_pixels); i++)
        native_pixels[i] = (unsigned char) (i * 53u + 29u);
    memset(packed, 0x11, sizeof(packed));
    memset(&fake, 0, sizeof(fake));
    for (int dy = 0; dy < 272; dy++)
        for (int dx = 0; dx < 480; dx++) {
            const unsigned char *pixel = native_pixels
                + (size_t) (dy * 180 / 272) * 2048 + (size_t) (dx * 2 / 3) * 4;
            fake.expected[(size_t) dy * 480 + (size_t) dx] = (uint16_t)
                (((unsigned) (pixel[0] >> 3) << 11)
                 | ((unsigned) (pixel[1] >> 2) << 5) | (pixel[2] >> 3));
        }
    CanvasGeBackend backend = {
        .scale = fake_canvas_ge_scale, .busy = fake_canvas_ge_busy,
        .fail = fake_canvas_ge_fail, .release = fake_canvas_ge_release,
        .context = &fake };
    Budget budget;
    budget_init(&budget, 4 * MIB);
    TileCache cache;
    LayoutDocument layout;
    DrawCommand command;
    uint32_t order;
    uint8_t flags;
    ImageResource image;
    ImageCanvasNativeSurface native;
#define PRESENTER_FRAME() canvas_presenter_frame( \
        &cache, &budget, &layout, &command, &order, &flags, &image, &native, \
        native_pixels, packed, frame)
#define PUBLISH(owner, top, end) canvas_ge_presenter_publish( \
        &presenter, &cache, frame, back, 512u, 480u, (top), (end), (owner))
    CanvasGePresenter presenter;

    puts("test: GE presenter publishes a deferred frame and verifies it");
    canvas_ge_presenter_init(&presenter, &backend);
    canvas_ge_presenter_enable(&presenter, true, true);
    CHECK(tile_cache_canvas_defer_enabled() && PRESENTER_FRAME()
          && tile_cache_canvas_deferral(&cache) != NULL);
    memset(back, 0, sizeof(back));
    CHECK(PUBLISH(true, 20u, 272u) == CANVAS_GE_PRESENT_PUBLISHED
          && fake.scale_calls == 1u && presenter.stats.presents == 1u
          && presenter.stats.verify_frames == 1u
          && presenter.stats.verify_mismatches == 0u
          && presenter.stats.verify_pixels == 252u * 480u
          && back[0] == 0u /* rows above row_top stay the caller's */
          && back[(size_t) 100 * 512 + 7] == fake.expected[100 * 480 + 7]
          && memcmp(frame, fake.expected, sizeof(frame)) == 0);
    tile_cache_destroy(&cache);

    puts("test: GE presenter refuses a deferred frame off the owner thread");
    canvas_ge_presenter_init(&presenter, &backend);
    canvas_ge_presenter_enable(&presenter, true, false);
    fake.scale_calls = 0;
    CHECK(PRESENTER_FRAME()
          && PUBLISH(false, 0u, 272u) == CANVAS_GE_PRESENT_REFUSE
          && fake.scale_calls == 0u && presenter.stats.foreign_refusals == 1u
          && frame[0] == 0x5a5au
          && tile_cache_canvas_deferral(&cache) != NULL);
    /* Readback (thumbnail, PPM, generic render) materializes it exactly. */
    CHECK(tile_cache_canvas_materialize(&cache)
          && memcmp(frame, fake.expected, sizeof(frame)) == 0
          && PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.scale_calls == 0u);
    tile_cache_destroy(&cache);

    puts("test: GE presenter falls back to the CPU frame when refused");
    canvas_ge_presenter_init(&presenter, &backend);
    canvas_ge_presenter_enable(&presenter, true, false);
    fake.use_result = true;
    fake.result = 0;
    CHECK(PRESENTER_FRAME()
          && PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && presenter.stats.ge_refusals == 1u
          && presenter.stats.materializations == 1u
          && memcmp(frame, fake.expected, sizeof(frame)) == 0
          && !presenter.failed);
    tile_cache_destroy(&cache);

    puts("test: GE presenter latches a failed submit and holds the buffer");
    canvas_ge_presenter_init(&presenter, &backend);
    canvas_ge_presenter_enable(&presenter, true, false);
    fake.result = -1;
    fake.busy = true;
    fake.fail_calls = 0;
    CHECK(PRESENTER_FRAME()
          && PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_REFUSE
          && presenter.failed && presenter.stats.failures == 1u
          && fake.fail_calls == 1u && fake.fail_reason != NULL
          && !tile_cache_canvas_defer_enabled());
    /* While the old submission may still run, nothing is published, not
       even an ordinary (non-deferred) frame. */
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_REFUSE
          && presenter.stats.busy_refusals == 1u);
    fake.busy = false;
    unsigned calls = fake.scale_calls;
    /* Once it is gone the deferred frame takes the CPU path; re-enabling
       cannot clear the latch. */
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.scale_calls == calls
          && memcmp(frame, fake.expected, sizeof(frame)) == 0);
    canvas_ge_presenter_enable(&presenter, true, false);
    CHECK(!tile_cache_canvas_defer_enabled());
    tile_cache_destroy(&cache);

    puts("test: GE presenter repaints when the surface moved on");
    canvas_ge_presenter_init(&presenter, &backend);
    canvas_ge_presenter_enable(&presenter, true, false);
    fake.use_result = false;
    CHECK(PRESENTER_FRAME());
    image_canvas_native_serial_advance();
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_REFUSE
          && presenter.stats.ge_refusals == 1u
          && presenter.stats.materialize_failures == 1u
          && !cache.last_frame_scroll_valid && cache.canvas_paint_pending
          && tile_cache_canvas_deferral(&cache) == NULL
          && frame[0] == 0x5a5au);
    tile_cache_destroy(&cache);

    puts("test: GE presenter disabled leaves frames on the CPU path");
    canvas_ge_presenter_init(&presenter, &backend);
    canvas_ge_presenter_enable(&presenter, false, false);
    fake.scale_calls = 0;
    CHECK(!tile_cache_canvas_defer_enabled() && PRESENTER_FRAME()
          && tile_cache_canvas_deferral(&cache) == NULL
          && memcmp(frame, fake.expected, sizeof(frame)) == 0
          && PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.scale_calls == 0u);
    tile_cache_destroy(&cache);
    puts("test: GE presenter releases backend scratch after its page is gone");
    canvas_ge_presenter_init(&presenter, &backend);
    canvas_ge_presenter_enable(&presenter, true, false);
    fake.use_result = false;
    fake.busy = false;
    fake.scale_calls = 0;
    fake.release_calls = 0;
    canvas_ge_presenter_set_page(&presenter, 7u);
    /* A page that never deferred a canvas has nothing to release. */
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.release_calls == 0u && !presenter.scratch_held);
    CHECK(PRESENTER_FRAME()
          && PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_PUBLISHED
          && fake.scale_calls == 1u && presenter.scratch_held);
    tile_cache_destroy(&cache);
    /* Same page, no deferral (the canvas left the viewport): kept, so a
       page that comes back to its canvas does not allocate again. */
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.release_calls == 0u && presenter.scratch_held);
    /* A navigation began, but the old page's canvas is still presented. */
    canvas_ge_presenter_set_page(&presenter, 8u);
    CHECK(PRESENTER_FRAME()
          && PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_PUBLISHED
          && fake.release_calls == 0u && presenter.scratch_page == 7u);
    tile_cache_destroy(&cache);
    /* Off the owner thread nothing is released. */
    CHECK(PUBLISH(false, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.release_calls == 0u && presenter.scratch_held);
    /* A backend that still reports a submission running keeps it, and is
       asked again on the next present. */
    fake.release_refused = true;
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.release_calls == 1u && presenter.scratch_held
          && presenter.stats.scratch_releases == 0u);
    fake.release_refused = false;
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.release_calls == 2u && !presenter.scratch_held
          && presenter.stats.scratch_releases == 1u);
    /* Released once: later presents of the new page do not ask again. */
    for (int i = 0; i < 8; i++)
        CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY);
    CHECK(fake.release_calls == 2u);
    /* The next page that defers allocates on its own first frame. */
    CHECK(PRESENTER_FRAME()
          && PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_PUBLISHED
          && presenter.scratch_held && presenter.scratch_page == 8u);
    tile_cache_destroy(&cache);

    puts("test: GE presenter never releases under an outstanding submission");
    canvas_ge_presenter_init(&presenter, &backend);
    canvas_ge_presenter_enable(&presenter, true, false);
    fake.release_calls = 0;
    canvas_ge_presenter_set_page(&presenter, 1u);
    fake.use_result = true;
    fake.result = -1;
    fake.busy = true;
    CHECK(PRESENTER_FRAME()
          && PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_REFUSE
          && presenter.failed && presenter.outstanding
          && presenter.scratch_held);
    tile_cache_destroy(&cache);
    canvas_ge_presenter_set_page(&presenter, 2u);
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_REFUSE
          && fake.release_calls == 0u && presenter.scratch_held);
    fake.busy = false;
    CHECK(PUBLISH(true, 0u, 272u) == CANVAS_GE_PRESENT_COPY
          && fake.release_calls == 1u && !presenter.scratch_held);
    fake.use_result = false;
    tile_cache_set_canvas_defer(false);
#undef PRESENTER_FRAME
#undef PUBLISH
    CHECK(budget.current == 0);
    return 0;
}

#include "tilefinch/ge_scratch.h"

typedef struct {
    bool fail, busy;
    unsigned allocations, releases;
    size_t last_bytes;
    _Alignas(64) unsigned char block[256];
} FakeGeScratch;

static void *fake_ge_scratch_allocate(void *context, size_t bytes)
{
    FakeGeScratch *fake = context;
    fake->allocations++;
    fake->last_bytes = bytes;
    return fake->fail || bytes > sizeof(fake->block) ? NULL : fake->block;
}

static void fake_ge_scratch_release(void *context, void *block, size_t bytes)
{
    FakeGeScratch *fake = context;
    if (block == fake->block && bytes == fake->last_bytes) fake->releases++;
}

static bool fake_ge_scratch_busy(void *context)
{
    return ((FakeGeScratch *) context)->busy;
}

static int test_ge_scratch(void)
{
    static FakeGeScratch fake;
    GeScratchOps ops = {
        .allocate = fake_ge_scratch_allocate,
        .release = fake_ge_scratch_release,
        .busy = fake_ge_scratch_busy, .context = &fake };

    puts("test: GE scratch is not resident before the first frame");
    GeScratch scratch = {0};
    CHECK(!ge_scratch_resident(&scratch) && fake.allocations == 0u);
    CHECK(ge_scratch_release(&scratch, &ops) && fake.releases == 0u);

    puts("test: GE scratch allocates once and every later frame reuses it");
    void *first = ge_scratch_acquire(&scratch, &ops, 100u);
    CHECK(first == fake.block && fake.last_bytes == 128u
          && ge_scratch_resident(&scratch) && scratch.bytes == 128u);
    for (int frame = 0; frame < 600; frame++)
        CHECK(ge_scratch_acquire(&scratch, &ops, 100u) == first);
    CHECK(fake.allocations == 1u && scratch.allocations == 1u);

    puts("test: GE scratch waits for the GE before it is freed");
    fake.busy = true;
    CHECK(!ge_scratch_release(&scratch, &ops)
          && ge_scratch_resident(&scratch) && fake.releases == 0u
          && scratch.deferred_releases == 1u);
    /* Still the same block for a frame that runs meanwhile. */
    CHECK(ge_scratch_acquire(&scratch, &ops, 100u) == first
          && fake.allocations == 1u);
    fake.busy = false;
    CHECK(ge_scratch_release(&scratch, &ops) && !ge_scratch_resident(&scratch)
          && fake.releases == 1u && scratch.releases == 1u);
    CHECK(ge_scratch_release(&scratch, &ops) && fake.releases == 1u);

    puts("test: GE scratch reports a failed first allocation");
    fake.fail = true;
    fake.allocations = 0;
    CHECK(ge_scratch_acquire(&scratch, &ops, 64u) == NULL
          && !ge_scratch_resident(&scratch) && scratch.failures == 1u
          && fake.allocations == 1u);
    /* Without a held failure the next frame tries again. */
    fake.fail = false;
    CHECK(ge_scratch_acquire(&scratch, &ops, 64u) == fake.block
          && fake.allocations == 2u);
    CHECK(ge_scratch_release(&scratch, &ops));

    puts("test: GE scratch holds a failure until its release point");
    ops.hold_failure = true;
    fake.fail = true;
    fake.allocations = 0;
    CHECK(ge_scratch_acquire(&scratch, &ops, 64u) == NULL
          && fake.allocations == 1u);
    fake.fail = false;
    for (int frame = 0; frame < 60; frame++)
        CHECK(ge_scratch_acquire(&scratch, &ops, 64u) == NULL);
    CHECK(fake.allocations == 1u);
    CHECK(ge_scratch_release(&scratch, &ops)
          && ge_scratch_acquire(&scratch, &ops, 64u) == fake.block
          && fake.allocations == 2u);
    CHECK(ge_scratch_release(&scratch, &ops));
    CHECK(ge_scratch_acquire(&scratch, &ops, 0u) == NULL
          && ge_scratch_acquire(&scratch, NULL, 64u) == NULL);
    ops.hold_failure = false;

    puts("test: GE scratch heap blocks own whole cache lines");
    GeScratchOps heap = {
        .allocate = ge_scratch_heap_allocate,
        .release = ge_scratch_heap_release };
    GeScratch list = {0};
    unsigned char *block = ge_scratch_acquire(&list, &heap, 65537u);
    CHECK(block != NULL
          && (uintptr_t) block % GE_SCRATCH_ALIGNMENT == 0u
          && list.bytes == 65600u && list.bytes % GE_SCRATCH_ALIGNMENT == 0u);
    memset(block, 0xa5, list.bytes);
    CHECK(ge_scratch_release(&list, &heap) && !ge_scratch_resident(&list));
    return 0;
}

static int test_web_runtime(void)
{
    puts("test: tile paint-ahead serves one Page Down from the cache");
    if (test_tile_paint_ahead() != 0) return 1;
    puts("test: placeholder frames checker unpainted tiles without raster");
    if (test_tile_placeholder_frame() != 0) return 1;
    if (test_stroke_interior_work() != 0) return 1;
    puts("test: canvas setup admission preserves production pixels, guards and borrowed sources");
    if (test_canvas_setup_publication() != 0) return 1;
    if (test_canvas_deferred_publication() != 0) return 1;
    puts("test: a WebGL frame still being drawn shows its last complete frame");
    if (test_canvas_frame_in_progress() != 0) return 1;
    if (test_canvas_ge_presenter() != 0) return 1;
    if (test_ge_scratch() != 0) return 1;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    budget_install_lexbor(&budget);
    if (test_stroke_rounded_clip(&budget) != 0) return 1;
    puts("test: fixed overlays stack by z-index across fixed elements");
    if (test_fixed_overlays_follow_z_index(&budget) != 0) return 1;
    puts("test: overflow accelerator covers a long page clipped at the root");
    if (test_overflow_cache_long_clipped_page(&budget) != 0) return 1;
    puts("test: fixed and sticky passes visit only their own commands");
    if (test_overlay_passes_skip_unrelated_commands(&budget) != 0) return 1;
    if (test_faded_layer_raises_nothing(&budget) != 0) return 1;
    puts("test: a stuck sticky header clips its overflow from the cache");
    if (test_stuck_sticky_overflow_uses_cache(&budget) != 0) return 1;
    puts("test: a long text run stops past the tile it paints");
    if (test_long_text_run_stops_past_target(&budget) != 0) return 1;
    puts("test: moved copies of bidi text find their source directly");
    if (test_bidi_copies_find_their_source(&budget) != 0) return 1;

    puts("test: native wrappers share methods and stay small");
    static const char wrapper_page[] =
        "<!doctype html><body><div id=state-target>initial</div></body>";
    PocDocument wrapper_document = {0};
    ScriptResult wrapper_result = {0};
    CHECK(document_parse(&wrapper_document, &budget,
                         wrapper_page,
                         sizeof(wrapper_page) - 1, 17));
    /* The realm must hold the bootstrap (about 1.96 MiB resident) plus the
       64-wrapper probe below (about 58 KiB); 2 MiB left too little headroom
       once WebIDL-correct function names and Document.prototype members
       added ~25 KiB to the bootstrap. */
    ScriptRuntime *wrapper_runtime = script_runtime_create_deferred(
        &wrapper_document, &budget, 2 * MIB + MIB / 4, 1000,
        "https://wrapper-methods.test/", NULL, &wrapper_result);
    CHECK(wrapper_runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(wrapper_runtime,
        "(()=>{const a=document.createElement('div'),b=document.createElement('div');"
        "const datasetDescriptor=node=>{for(let p=Object.getPrototypeOf(node);p;"
        "p=Object.getPrototypeOf(p)){const d=Object.getOwnPropertyDescriptor(p,'dataset');"
        "if(d)return d;}throw Error('dataset descriptor missing')};"
        "if(a.getBoundingClientRect!==b.getBoundingClientRect||"
        "a.scrollIntoView!==b.scrollIntoView||a.dispatchEvent!==b.dispatchEvent||"
        "datasetDescriptor(a).get!==datasetDescriptor(b).get)throw Error('wrapper closures');"
        /* style and classList are Element.prototype accessors, not a
           slot per wrapper. */
        "if(Object.getOwnPropertyDescriptor(a,'style')||"
        "Object.getOwnPropertyDescriptor(b,'classList'))throw Error('own accessor slots');"
        "const savedStyle=a.style;a.style='color:red';b.style='color:blue';"
        "if(a.style!==savedStyle||a.style===b.style||a.style.color!=='red'||"
        "b.style.color!=='blue')throw Error('style identity');"
        "a.append.call(b,'receiver');b.dataset.label='second';"
        "if(a.textContent!==''||b.textContent!=='receiver'||a.dataset.label!==undefined||"
        "b.getAttribute('data-label')!=='second')throw Error('wrapper receiver');"
        "let calls=0;a.addEventListener('probe',()=>calls++);"
        "a.dispatchEvent.call(b,new Event('probe'));"
        "if(calls!==0)throw Error('listener isolation');a.dispatchEvent(new Event('probe'));"
        "if(calls!==1)throw Error('listener dispatch')})()",
        "<shared-native-wrapper-methods>", &wrapper_result));
    (void) script_runtime_collect_and_trim(wrapper_runtime);
    size_t wrapper_headroom_before = script_runtime_heap_remaining(wrapper_runtime);
    bool wrapper_memory_ok = script_runtime_evaluate_diagnostic(wrapper_runtime,
        "globalThis.wrapperMemoryProbe=[];for(let i=0;i<64;i++)"
        "wrapperMemoryProbe.push(document.createElement('div'))",
        "<wrapper-memory>", &wrapper_result);
    if (!wrapper_memory_ok) fprintf(stderr,"wrapper headroom=%zu error=%s\n",
        wrapper_headroom_before, wrapper_result.error);
    CHECK(wrapper_memory_ok);
    (void) script_runtime_collect_and_trim(wrapper_runtime);
    size_t wrapper_headroom_after = script_runtime_heap_remaining(wrapper_runtime);
    printf("native wrapper memory: 64 nodes=%zu bytes\n",
           wrapper_headroom_before - wrapper_headroom_after);
    CHECK(wrapper_headroom_before >= wrapper_headroom_after
          && wrapper_headroom_before - wrapper_headroom_after < 48u * 1024u);
    CHECK(script_runtime_evaluate_diagnostic(wrapper_runtime,
        "delete globalThis.wrapperMemoryProbe", "<wrapper-memory-release>",
        &wrapper_result));
    script_runtime_destroy(wrapper_runtime);
    document_destroy(&wrapper_document);
    CHECK(budget.current == 0);

    puts("test: bounded lazy raster downsampling");
    static const unsigned char tiny_bmp[] = {
        0x42,0x4d,0x46,0,0,0,0,0,0,0,0x36,0,0,0,
        0x28,0,0,0,2,0,0,0,2,0,0,0,1,0,0x18,0,
        0,0,0,0,0x10,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,
        0xff,0,0,0xff,0xff,0xff,0,0,
        0,0,0xff,0,0xff,0,0,0
    };
    ImageResource downsample_image = {
        .encoded = (unsigned char *) tiny_bmp,
        .encoded_length = sizeof(tiny_bmp),
        .source_width = 2,
        .source_height = 2,
        .width = 1,
        .height = 1
    };
    unsigned char *downsampled = image_resource_decode(&downsample_image,
                                                        &budget);
    CHECK(downsampled != NULL && budget_usable_size(downsampled) == 4
          && downsampled[0] == 255 && downsampled[1] == 0
          && downsampled[2] == 0 && downsampled[3] == 255);
    image_resource_free_decoded(&budget, downsampled);
    CHECK(budget.current == 0);

    puts("test: bounded decode-only WebP raster downsampling");
    /* Project-generated 2x2 lossless blue raster. Keeping the encoded sample
       tiny makes the test independent of external corpora and also exercises
       the PSP path's caller-owned, viewport-sized output buffer. */
    static const unsigned char tiny_webp[] = {
        0x52,0x49,0x46,0x46,0x1e,0,0,0,0x57,0x45,0x42,0x50,
        0x56,0x50,0x38,0x4c,0x11,0,0,0,0x2f,0x01,0x40,0,
        0,0x07,0xd0,0xb2,0xc2,0x34,0xb9,0xff,0x81,0x88,0xe8,0x7f,
        0,0
    };
    ImageResource webp_image = {
        .encoded = (unsigned char *) tiny_webp,
        .encoded_length = sizeof(tiny_webp),
        .source_width = 2,
        .source_height = 2,
        .width = 1,
        .height = 1
    };
    unsigned char *webp_pixel = image_resource_decode(&webp_image, &budget);
    CHECK(webp_pixel != NULL && budget_usable_size(webp_pixel) == 4
          && webp_pixel[2] > webp_pixel[1]
          && webp_pixel[1] > webp_pixel[0]
          && webp_pixel[3] == 255);
    image_resource_free_decoded(&budget, webp_pixel);
    CHECK(budget.current == 0);

#if !defined(TILEFINCH_DISABLE_GIF)
    puts("test: bounded heap-backed GIF first-frame decode");
    static const unsigned char tiny_gif[] = {
        0x47,0x49,0x46,0x38,0x39,0x61,0x01,0x00,0x01,0x00,0x80,0x00,
        0x00,0x00,0x00,0x00,0xff,0xff,0xff,0x2c,0x00,0x00,0x00,0x00,
        0x01,0x00,0x01,0x00,0x00,0x02,0x01,0x4c,0x00,0x3b
    };
    ImageResource gif_image = {
        .encoded = (unsigned char *) tiny_gif,
        .encoded_length = sizeof(tiny_gif),
        .source_width = 1,
        .source_height = 1,
        .width = 1,
        .height = 1
    };
    unsigned char *gif_pixel = image_resource_decode(&gif_image, &budget);
    CHECK(gif_pixel != NULL && budget_usable_size(gif_pixel) == 4
          && gif_pixel[3] == 255);
    image_resource_free_decoded(&budget, gif_pixel);
    CHECK(budget.current == 0);
#endif

    puts("test: pending reservations do not truncate otherwise affordable images");
    static const char reserved_image_page[] =
        "<!doctype html><body><img src='https://interactive-images.test/hero.svg'>"
        "<img src='https://interactive-images.test/tail.svg'>";
    PocDocument reserved_document = {0};
    Stylesheet reserved_sheet = {0};
    char reserved_error[256] = {0};
    CHECK(document_parse(&reserved_document, &budget, reserved_image_page,
                         sizeof(reserved_image_page) - 1u, 17)
          && stylesheet_build(&reserved_sheet, &budget, &reserved_document, 480));
    /* The 107- and 109-byte responses fit together. Reserving the first
       request's 160-byte ceiling must not give the second an 80-byte cap.
       Exact-fit admission succeeds too; a genuinely insufficient total
       still refuses the second response and releases every reservation. */
    const size_t reserved_limits[] = {240, 216, 215};
    const size_t reserved_retained = budget.current;
    for (size_t at = 0; at < sizeof(reserved_limits) / sizeof(reserved_limits[0]); at++) {
        ImageResources reserved_images = {0};
        bool fits = reserved_limits[at] >= 216;
        CHECK(fetch_trace_replay_begin_response_keyed(
                  TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-images",
                  reserved_error, sizeof(reserved_error))
              && images_load_external(&reserved_document, &reserved_sheet,
                  &reserved_images, &budget, "https://interactive-images.test/page",
                  "https://interactive-images.test/page", NULL,
                  2, reserved_limits[at], 160, 4096, 1000, NULL, NULL));
        FetchTraceReplayStats reserved_ledger = {0};
        CHECK(fetch_trace_replay_stats(&reserved_ledger)
              && reserved_images.stats.loaded == (fits ? 2u : 1u)
              && reserved_images.stats.encoded_bytes == (fits ? 216u : 107u)
              && reserved_ledger.invalid_route_request_count == (fits ? 0u : 1u)
              && reserved_ledger.unmatched_request_count == 0);
        fetch_trace_end();
        images_destroy(&reserved_images);
        CHECK(budget.current == reserved_retained);
    }
    stylesheet_destroy(&reserved_sheet);
    document_destroy(&reserved_document);
    CHECK(budget.current == 0);

    puts("test: layout-sized priority raster decode");
    static const char layout_sized_page[] =
        "<!doctype html><body><img id=thumb width=1 height=1 "
        "src='data:image/webp;base64,"
        "UklGRh4AAABXRUJQVlA4TBEAAAAvAUAAAAfQssI0uf+BiOh/AAA='>";
    PocDocument layout_sized_document = {0};
    Stylesheet layout_sized_stylesheet = {0};
    ImageResources layout_sized_images = {0};
    CHECK(document_parse(
              &layout_sized_document, &budget, layout_sized_page,
              sizeof(layout_sized_page) - 1, 17)
          && stylesheet_build(
              &layout_sized_stylesheet, &budget,
              &layout_sized_document, 480));
    lxb_dom_node_t *layout_sized_node = find_id(
        lxb_dom_interface_node(layout_sized_document.html), "thumb");
    ImagePriorityTarget layout_sized_target = {
        .node = layout_sized_node,
        .display_width = 1,
        .display_height = 1,
        .kind = IMAGE_PRIORITY_KIND_DOCUMENT,
        .pseudo = (uint8_t) PSEUDO_NONE
    };
    CHECK(layout_sized_node != NULL
          && images_load_external_priority_targets(
              &layout_sized_document, &layout_sized_stylesheet,
              &layout_sized_images, &layout_sized_target, 1, &budget,
              "https://layout-sized.test/",
              "https://layout-sized.test/", NULL,
              4, 64 * 1024, 32 * 1024, 128 * 1024,
              1000, NULL, NULL));
    const ImageResource *layout_sized_resource = images_find_node(
        &layout_sized_images, layout_sized_node);
    CHECK(layout_sized_resource != NULL
          && image_resource_available(layout_sized_resource)
          && layout_sized_resource->source_width == 2
          && layout_sized_resource->source_height == 2
          && layout_sized_resource->width == 1
          && layout_sized_resource->height == 1
          && layout_sized_images.stats.decoded_bytes == 4);
    images_destroy(&layout_sized_images);
    stylesheet_destroy(&layout_sized_stylesheet);
    document_destroy(&layout_sized_document);
    CHECK(budget.current == 0);

    puts("test: layout width selects the bounded srcset candidate");
    static const char layout_srcset_page[] =
        "<!doctype html><body><img id=responsive width=1 height=1 "
        "srcset=\"data:image/svg+xml,%3Csvg%20xmlns='http://www.w3.org/"
        "2000/svg'%20width='1'%20height='1'%3E%3Crect%20width='1'"
        "%20height='1'/%3E%3C/svg%3E 1w, "
        "data:image/svg+xml,%3Csvg%20xmlns='http://www.w3.org/2000/svg'"
        "%20width='2'%20height='2'%3E%3Crect%20width='2'%20height='2'"
        "/%3E%3C/svg%3E 2w\">";
    PocDocument layout_srcset_document = {0};
    Stylesheet layout_srcset_stylesheet = {0};
    ImageResources layout_srcset_images = {0};
    CHECK(document_parse(
              &layout_srcset_document, &budget, layout_srcset_page,
              sizeof(layout_srcset_page) - 1, 17)
          && stylesheet_build(
              &layout_srcset_stylesheet, &budget,
              &layout_srcset_document, 480));
    lxb_dom_node_t *layout_srcset_node = find_id(
        lxb_dom_interface_node(layout_srcset_document.html), "responsive");
    ImagePriorityTarget layout_srcset_target = {
        .node = layout_srcset_node,
        .display_width = 1,
        .display_height = 1,
        .kind = IMAGE_PRIORITY_KIND_DOCUMENT,
        .pseudo = (uint8_t) PSEUDO_NONE
    };
    CHECK(layout_srcset_node != NULL
          && images_load_external_priority_targets(
              &layout_srcset_document, &layout_srcset_stylesheet,
              &layout_srcset_images, &layout_srcset_target, 1, &budget,
              "https://layout-srcset.test/",
              "https://layout-srcset.test/", NULL,
              4, 64 * 1024, 32 * 1024, 128 * 1024,
              1000, NULL, NULL)
          && images_load_external(
              &layout_srcset_document, &layout_srcset_stylesheet,
              &layout_srcset_images, &budget,
              "https://layout-srcset.test/",
              "https://layout-srcset.test/", NULL,
              4, 64 * 1024, 32 * 1024, 128 * 1024,
              1000, NULL, NULL));
    const ImageResource *layout_srcset_resource = images_find_node(
        &layout_srcset_images, layout_srcset_node);
    CHECK(layout_srcset_resource != NULL
          && image_resource_available(layout_srcset_resource)
          && layout_srcset_resource->source_width == 1
          && layout_srcset_resource->source_height == 1);
    images_destroy(&layout_srcset_images);
    stylesheet_destroy(&layout_srcset_stylesheet);
    document_destroy(&layout_srcset_document);
    CHECK(budget.current == 0);

    puts("test: forced dark remaps page paint without touching images");
    static unsigned char forced_dark_image_pixels[] = {
        0xf0, 0x40, 0x20, 0xff, 0x20, 0xc0, 0x60, 0xff,
        0x30, 0x60, 0xe0, 0xff, 0xe0, 0xc0, 0x30, 0xff
    };
    ImageResource forced_dark_image = {
        .pixels = forced_dark_image_pixels,
        .source_width = 2, .source_height = 2,
        .width = 2, .height = 2
    };
    static const char forced_dark_text[] = "A";
    DrawCommand forced_dark_commands[] = {
        {.color=0xf5f5f5, .x=0, .y=0, .width=4, .height=4,
         .opacity_scale=256, .type=DRAW_FILL_RECT},
        {.color=0x101820, .x=0, .y=4, .width=4, .height=4,
         .opacity_scale=256, .type=DRAW_FILL_RECT},
        {.text=forced_dark_text, .text_length=1, .color=0x000000,
         .x=4, .y=0, .width=5, .height=7, .scale=1,
         .opacity_scale=256, .type=DRAW_TEXT},
        {.image=&forced_dark_image, .x=10, .y=0, .width=2, .height=2,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH}
    };
    LayoutDocument forced_dark_layout = {
        .budget = &budget,
        .commands = forced_dark_commands,
        .count = sizeof(forced_dark_commands)
                 / sizeof(forced_dark_commands[0]),
        .width = 16, .scroll_width = 16, .height = 8,
        .page_background = 0xffffff
    };
    uint16_t forced_dark_frame[16 * 8] = {0};
    uint16_t light_frame[16 * 8] = {0};
    TileCache forced_dark_cache = {0};
    CHECK(tile_cache_init(
              &forced_dark_cache, &budget, &forced_dark_layout, 1)
          && tile_cache_set_frame(
              &forced_dark_cache, forced_dark_frame,
              sizeof(forced_dark_frame) / sizeof(forced_dark_frame[0]))
          && tile_cache_render_frame(
              &forced_dark_cache, 0, 16, 8, NULL));
    memcpy(light_frame, forced_dark_frame, sizeof(light_frame));
    tile_cache_set_forced_dark(&forced_dark_cache, true);
    CHECK(tile_cache_render_frame(
        &forced_dark_cache, 0, 16, 8, NULL));
    /* Light page surfaces become genuinely dark, while already-dark
       authored surfaces remain stable. */
    CHECK(forced_dark_frame[0] != light_frame[0]
          && forced_dark_frame[15 + 7 * 16] != light_frame[15 + 7 * 16]
          && forced_dark_frame[15 + 7 * 16] == UINT16_C(0x1082)
          && forced_dark_frame[0 + 6 * 16] == light_frame[0 + 6 * 16]);
    /* The black A pixel at row zero/column one is lifted for contrast. */
    CHECK(light_frame[5] == 0 && forced_dark_frame[5] != 0);
    /* All four opaque authored image pixels survive byte-for-byte. */
    CHECK(forced_dark_frame[10] == light_frame[10]
          && forced_dark_frame[11] == light_frame[11]
          && forced_dark_frame[10 + 16] == light_frame[10 + 16]
          && forced_dark_frame[11 + 16] == light_frame[11 + 16]);
    tile_cache_set_forced_dark(&forced_dark_cache, false);
    CHECK(tile_cache_render_frame(
              &forced_dark_cache, 0, 16, 8, NULL)
          && memcmp(forced_dark_frame, light_frame,
                    sizeof(light_frame)) == 0);
    tile_cache_destroy(&forced_dark_cache);
    CHECK(budget.current == 0);

    puts("test: backing-keyed bounded decoded and scaled image caches");
    static const unsigned char invalid_image[] = {0x00, 0x01, 0x02, 0x03};
    unsigned char *cached_body_bytes = budget_malloc(&budget, sizeof(tiny_bmp));
    CHECK(cached_body_bytes != NULL);
    memcpy(cached_body_bytes, tiny_bmp, sizeof(tiny_bmp));
    BrowserSharedBody *cached_body = browser_shared_body_take(
        &budget, cached_body_bytes, sizeof(tiny_bmp));
    CHECK(cached_body != NULL);
    ImageResource cache_image_a = {
        .encoded = cached_body->data,
        .encoded_body = cached_body,
        .encoded_length = sizeof(tiny_bmp),
        .source_width = 2, .source_height = 2, .width = 2, .height = 2
    };
    ImageResource cache_image_alias = cache_image_a;
    ImageResource invalid_cache_image = {
        .encoded = (unsigned char *) invalid_image,
        .encoded_length = sizeof(invalid_image),
        .source_width = 2, .source_height = 2, .width = 2, .height = 2
    };
    DrawCommand image_cache_commands[] = {
        {.image=&cache_image_a, .x=0, .y=0, .width=4, .height=4,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
        {.image=&cache_image_alias, .x=5, .y=0, .width=4, .height=4,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
        {.image=&cache_image_a, .x=0, .y=5, .width=6, .height=6,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
        {.image=&cache_image_alias, .x=7, .y=5, .width=6, .height=6,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
        {.image=&invalid_cache_image, .x=0, .y=12, .width=2, .height=2,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
        {.image=&invalid_cache_image, .x=3, .y=12, .width=2, .height=2,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH}
    };
    LayoutDocument image_cache_layout = {
        .budget = &budget,
        .commands = image_cache_commands,
        .count = sizeof(image_cache_commands)
                 / sizeof(image_cache_commands[0]),
        .width = 16,
        .scroll_width = 16,
        .height = 16,
        .page_background = 0xffffff
    };
    TileCache image_cache;
    uint16_t *image_cache_frame = budget_malloc(
        &budget, 16u * 16u * sizeof(*image_cache_frame));
    CHECK(image_cache_frame != NULL
          && tile_cache_init(&image_cache, &budget, &image_cache_layout, 1)
          && tile_cache_set_frame(&image_cache, image_cache_frame, 16u * 16u)
          && tile_cache_render_frame(&image_cache, 0, 16, 16, NULL)
          && image_cache.decoded_image_builds == 1
          && image_cache.decoded_image_hits == 1
          && image_cache.decoded_image_failures == 1
          && image_cache.scaled_image_builds == 2
          && image_cache.scaled_image_hits == 2
          && image_cache.decoded_image_cache_bytes
             <= TILEFINCH_DECODED_IMAGE_CACHE_BYTES
          && image_cache.scaled_image_cache_bytes
             <= TILEFINCH_SCALED_IMAGE_CACHE_BYTES
          && image_cache_frame[0] != test_rgb565(0xffffff));
    size_t corrupt_negative_entries = 0;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (image_cache.decoded_images[i].valid
            && image_cache.decoded_images[i].failed) {
            corrupt_negative_entries++;
        }
    }
    size_t corrupt_decode_failures = image_cache.decoded_image_failures;
    tile_cache_invalidate_rect(&image_cache, 0, 0, 16, 16);
    CHECK(corrupt_negative_entries == 1
          && tile_cache_render_frame(&image_cache, 0, 16, 16, NULL)
          && image_cache.decoded_image_failures == corrupt_decode_failures
          && image_cache_frame[12u * 16u] == test_rgb565(0xffffff)
          && image_cache_frame[12u * 16u + 3u]
             == test_rgb565(0xffffff));
    uint16_t retained_frame[16u * 16u];
    memcpy(retained_frame, image_cache_frame, sizeof(retained_frame));
    size_t retained_builds = image_cache.scaled_image_builds;
    CHECK(tile_cache_replace_layout(&image_cache, &image_cache_layout)
          && tile_cache_render_frame(&image_cache, 0, 16, 16, NULL)
          && image_cache.scaled_image_builds == retained_builds
          && memcmp(retained_frame, image_cache_frame, sizeof(retained_frame)) == 0);
    /* Model a different immutable body allocated at the same address: a
       pointer match alone must not reuse its decoded/scaled cache entries. */
    cached_body->serial++;
    CHECK(tile_cache_replace_layout(&image_cache, &image_cache_layout)
          && tile_cache_render_frame(&image_cache, 0, 16, 16, NULL)
          && image_cache.scaled_image_builds == retained_builds + 2u
          && memcmp(retained_frame, image_cache_frame, sizeof(retained_frame)) == 0);
    tile_cache_destroy(&image_cache);
    browser_shared_body_release(cached_body);
    cache_image_a.encoded = (unsigned char *) tiny_bmp;
    cache_image_a.encoded_body = NULL;
    budget_free(&budget, image_cache_frame);
    CHECK(budget.current == 0);

    puts("test: mutable canvases scale directly without transient RGBA copies");
    static unsigned char canvas_scale_pixels[] = {
        255, 0, 0, 255,    0, 255, 0, 255,
        0, 0, 255, 255,    255, 255, 255, 255
    };
    ImageResource canvas_scale_image = {
        .pixels = canvas_scale_pixels,
        .source_width = 2, .source_height = 2,
        .width = 2, .height = 2,
        .is_canvas = true
    };
    DrawCommand canvas_scale_command = {
        .image = &canvas_scale_image,
        .x = 0, .y = 0, .width = 4, .height = 4,
        .opacity_scale = 256,
        .type = DRAW_IMAGE,
        .image_fit = LAYOUT_IMAGE_FIT_STRETCH
    };
    LayoutDocument canvas_scale_layout = {
        .budget = &budget,
        .commands = &canvas_scale_command,
        .count = 1,
        .width = 4, .scroll_width = 4, .height = 4,
        .page_background = 0
    };
    TileCache canvas_scale_cache;
    uint16_t canvas_scale_frame[16] = {0};
    CHECK(tile_cache_init(
              &canvas_scale_cache, &budget, &canvas_scale_layout, 1)
          && tile_cache_set_frame(
              &canvas_scale_cache, canvas_scale_frame,
              sizeof(canvas_scale_frame) / sizeof(canvas_scale_frame[0]))
          && tile_cache_render_frame(
              &canvas_scale_cache, 0, 4, 4, NULL)
          && canvas_scale_cache.scaled_image_builds == 0
          && canvas_scale_cache.scaled_image_cache_bytes == 0
          && canvas_scale_frame[0] == test_image_rgb565(0xff0000)
          && canvas_scale_frame[3] == test_image_rgb565(0x00ff00)
          && canvas_scale_frame[12] == test_image_rgb565(0x0000ff)
          && canvas_scale_frame[15] == test_image_rgb565(0xffffff));
    CHECK(tile_cache_sync_layout_paint(
              &canvas_scale_cache, 0, 0, 4, 4)
          && tile_cache_canvas_frame_work_pending(&canvas_scale_cache)
          && tile_cache_prepare_frame_bounded(
                 &canvas_scale_cache, 0, 4, 4, UINT64_MAX / 2u, 1)
                 == RENDER_FRAME_WORK_READY
          && tile_cache_canvas_frame_work_pending(&canvas_scale_cache)
          && tile_cache_render_frame(
              &canvas_scale_cache, 0, 4, 4, NULL)
          && !tile_cache_canvas_frame_work_pending(&canvas_scale_cache));
    tile_cache_destroy(&canvas_scale_cache);
    CHECK(budget.current == 0);

    puts("test: opaque viewport canvas publishes without viewport tile rebuild");
    {
        puts("test: retained inset ring paint synchronizes scaled visual commands");
        DrawCommand ring = {.type = DRAW_STROKE_RECT, .x = 0, .y = 0,
            .width = 16, .height = 16, .radius = 2, .scale = 1,
            .opacity_scale = 0, .image_fit = LAYOUT_STROKE_FOCUS_INSET};
        LayoutDocument layout = {.budget = &budget, .commands = &ring,
            .count = 1, .width = 16, .scroll_width = 16, .height = 16,
            .page_background = 0xffffff};
        CHECK(viewport_context_init(&layout.viewport, 16, 16, 8, 8));
        TileCache retained = {0}, fresh = {0};
        uint16_t retained_pixels[64] = {0}, fresh_pixels[64] = {0};
        CHECK(tile_cache_init(&retained, &budget, &layout, 1)
              && retained.owns_visual_layout
              && tile_cache_set_frame(&retained, retained_pixels, 64)
              && tile_cache_render_frame(&retained, 0, 8, 8, NULL));
        ring.color = 0x3366cc;
        ring.opacity_scale = 256;
        ring.scale = 3;
        CHECK(tile_cache_sync_layout_paint(&retained, 0, 0, 16, 16)
              && retained.layout->commands[0].scale == 2
              && tile_cache_render_frame(&retained, 0, 8, 8, NULL)
              && tile_cache_init(&fresh, &budget, &layout, 1)
              && tile_cache_set_frame(&fresh, fresh_pixels, 64)
              && tile_cache_render_frame(&fresh, 0, 8, 8, NULL)
              && memcmp(retained_pixels, fresh_pixels, sizeof(fresh_pixels)) == 0);
        tile_cache_destroy(&fresh);
        ring.opacity_scale = 0;
        CHECK(tile_cache_sync_layout_paint(&retained, 0, 0, 16, 16)
              && tile_cache_render_frame(&retained, 0, 8, 8, NULL)
              && tile_cache_init(&fresh, &budget, &layout, 1)
              && tile_cache_set_frame(&fresh, fresh_pixels, 64)
              && tile_cache_render_frame(&fresh, 0, 8, 8, NULL)
              && memcmp(retained_pixels, fresh_pixels, sizeof(fresh_pixels)) == 0);
        tile_cache_destroy(&fresh);
        tile_cache_destroy(&retained);
        CHECK(budget.current == 0);
    }
    static unsigned char canvas_fast_pixels[2 * 2 * 4];
    for (size_t pixel = 0; pixel < 2u * 2u; pixel++) {
        canvas_fast_pixels[pixel * 4u] = 0x18;
        canvas_fast_pixels[pixel * 4u + 1u] = 0x38;
        canvas_fast_pixels[pixel * 4u + 2u] = 0x78;
        canvas_fast_pixels[pixel * 4u + 3u] = 0xff;
    }
    ImageResource canvas_fast_image = {
        .pixels = canvas_fast_pixels,
        .source_width = 2, .source_height = 2,
        .width = 2, .height = 2,
        .is_canvas = true,
        .canvas_opaque = true
    };
    DrawCommand canvas_fast_commands[] = {
        {.image=&canvas_fast_image, .x=0, .y=0, .width=4, .height=4,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
        {.color=0xf0c040, .x=3, .y=3, .width=1, .height=1,
         .opacity_scale=256, .type=DRAW_FILL_RECT}
    };
    uint32_t canvas_fast_order[] = {0, 1};
    uint8_t canvas_fast_flags[] = {0, 0};
    LayoutDocument canvas_fast_layout = {
        .budget = &budget,
        .commands = canvas_fast_commands,
        .count = 2,
        .paint_order = canvas_fast_order,
        .paint_order_count = 2,
        .command_flags = canvas_fast_flags,
        .width = 4, .scroll_width = 4, .height = 4,
        .page_background = 0
    };
    TileCache canvas_fast_cache;
    uint16_t canvas_fast_frame[16] = {0};
    uint16_t canvas_ordinary_frame[16] = {0};
    CHECK(tile_cache_init(
              &canvas_fast_cache, &budget, &canvas_fast_layout, 1)
          && tile_cache_set_frame(
              &canvas_fast_cache, canvas_fast_frame,
              sizeof(canvas_fast_frame) / sizeof(canvas_fast_frame[0]))
          && tile_cache_render_frame(
              &canvas_fast_cache, 0, 4, 4, NULL));
    for (size_t pixel = 0; pixel < 2u * 2u; pixel++) {
        canvas_fast_pixels[pixel * 4u] = 0x80;
        canvas_fast_pixels[pixel * 4u + 1u] = 0x20;
        canvas_fast_pixels[pixel * 4u + 2u] = 0x30;
    }
    CHECK(tile_cache_sync_canvas_paint(&canvas_fast_cache, 0, 0, 4, 4)
          && tile_cache_canvas_frame_fast_eligible(
              &canvas_fast_cache, 0, 4, 4)
          && tile_cache_render_canvas_frame_fast(
              &canvas_fast_cache, 0, 4, 4)
                 == RENDER_CANVAS_FRAME_COMPLETE
          && canvas_fast_cache.canvas_fast_frames == 1
          && !canvas_fast_cache.canvas_paint_pending
          && canvas_fast_frame[0] == test_image_rgb565(0x802030)
          && canvas_fast_frame[15] == test_rgb565(0xf0c040));
    memcpy(canvas_ordinary_frame, canvas_fast_frame,
           sizeof(canvas_ordinary_frame));
    CHECK(tile_cache_render_frame(&canvas_fast_cache, 0, 4, 4, NULL)
          && memcmp(canvas_fast_frame, canvas_ordinary_frame,
                    sizeof(canvas_fast_frame)) == 0);
    static unsigned char canvas_native_pixels[2 * 12] = {
        0xf8, 0x00, 0x00, 0xff, 0xf8, 0x00, 0x00, 0xff, 0, 0, 0, 0,
        0x00, 0xfc, 0x00, 0xff, 0x00, 0xfc, 0x00, 0xff, 0, 0, 0, 0
    };
    ImageCanvasNativeSurface canvas_native = {
        .pixels = canvas_native_pixels,
        .stride = 12u,
        .epoch = 1u,
        .authoritative = true
    };
    canvas_fast_image.canvas_native = canvas_native;
    CHECK(tile_cache_sync_canvas_paint(&canvas_fast_cache, 0, 0, 4, 4)
          && tile_cache_render_canvas_frame_fast(
              &canvas_fast_cache, 0, 4, 4)
                 == RENDER_CANVAS_FRAME_COMPLETE
          && canvas_fast_frame[0] == test_image_rgb565(0xf80000)
          && canvas_fast_frame[12] == test_image_rgb565(0x00fc00)
          && image_resource_materialize_native_canvas(&canvas_fast_image)
          && canvas_fast_image.canvas_native.pixels == NULL
          && canvas_fast_pixels[0] == 0xf8
          && canvas_fast_pixels[2u * 4u] == 0x00
          && canvas_fast_pixels[2u * 4u + 1u] == 0xfc);
    canvas_fast_image.canvas_opaque = false;
    canvas_fast_pixels[3] = 0xfe;
    CHECK(tile_cache_sync_canvas_paint(&canvas_fast_cache, 0, 0, 4, 4)
          && !tile_cache_canvas_frame_fast_eligible(
              &canvas_fast_cache, 0, 4, 4)
          && tile_cache_render_canvas_frame_fast(
              &canvas_fast_cache, 0, 4, 4)
                 == RENDER_CANVAS_FRAME_NOT_APPLICABLE
          && canvas_fast_cache.canvas_fast_refusals == 1);
    tile_cache_destroy(&canvas_fast_cache);
    CHECK(budget.current == 0);

    puts("test: opaque canvas fast path preserves exact three-to-two scaling");
    static unsigned char canvas_ratio_pixels[] = {
        0xf8, 0x00, 0x00, 0xff,  0x00, 0xfc, 0x00, 0xff,
        0x00, 0x00, 0xf8, 0xff,  0xf8, 0xfc, 0x00, 0xff,
        0x18, 0x38, 0x78, 0xff,  0x80, 0x20, 0x30, 0xff,
        0x30, 0xa0, 0xd0, 0xff,  0xe0, 0x48, 0x88, 0xff
    };
    ImageResource canvas_ratio_image = {
        .pixels = canvas_ratio_pixels,
        .source_width = 4, .source_height = 2,
        .width = 4, .height = 2,
        .is_canvas = true, .canvas_opaque = true
    };
    DrawCommand canvas_ratio_command = {
        .image = &canvas_ratio_image,
        .x = 0, .y = 0, .width = 6, .height = 3,
        .opacity_scale = 256, .type = DRAW_IMAGE,
        .image_fit = LAYOUT_IMAGE_FIT_STRETCH
    };
    uint32_t canvas_ratio_order[] = {0};
    uint8_t canvas_ratio_flags[] = {0};
    LayoutDocument canvas_ratio_layout = {
        .budget = &budget,
        .commands = &canvas_ratio_command, .count = 1,
        .paint_order = canvas_ratio_order, .paint_order_count = 1,
        .command_flags = canvas_ratio_flags,
        .width = 6, .scroll_width = 6, .height = 3,
        .page_background = 0
    };
    TileCache canvas_ratio_cache;
    uint16_t canvas_ratio_frame[18] = {0};
    CHECK(tile_cache_init(
              &canvas_ratio_cache, &budget, &canvas_ratio_layout, 1)
          && tile_cache_set_frame(
              &canvas_ratio_cache, canvas_ratio_frame,
              sizeof(canvas_ratio_frame) / sizeof(canvas_ratio_frame[0]))
          && tile_cache_render_frame(
              &canvas_ratio_cache, 0, 6, 3, NULL));
    CHECK(tile_cache_sync_canvas_paint(
              &canvas_ratio_cache, 0, 0, 6, 3)
          && tile_cache_render_canvas_frame_fast(
              &canvas_ratio_cache, 0, 6, 3)
                 == RENDER_CANVAS_FRAME_COMPLETE
          && canvas_ratio_frame[0] == test_image_rgb565(0xf80000)
          && canvas_ratio_frame[1] == test_image_rgb565(0xf80000)
          && canvas_ratio_frame[2] == test_image_rgb565(0x00fc00)
          && canvas_ratio_frame[3] == test_image_rgb565(0x0000f8)
          && canvas_ratio_frame[4] == test_image_rgb565(0x0000f8)
          && canvas_ratio_frame[5] == test_image_rgb565(0xf8fc00)
          && canvas_ratio_frame[6] == canvas_ratio_frame[0]
          && canvas_ratio_frame[12] == test_image_rgb565(0x183878)
          && canvas_ratio_frame[17] == test_image_rgb565(0xe04888));
    tile_cache_destroy(&canvas_ratio_cache);
    CHECK(budget.current == 0);

    puts("test: canvas overlay score updates patch one retained region");
    static unsigned char overlay_canvas_pixels[4 * 2 * 4];
    for (size_t pixel = 0; pixel < 4u * 2u; pixel++) {
        overlay_canvas_pixels[pixel * 4u] = 0x18;
        overlay_canvas_pixels[pixel * 4u + 1u] = 0x38;
        overlay_canvas_pixels[pixel * 4u + 2u] = 0x78;
        overlay_canvas_pixels[pixel * 4u + 3u] = 0xff;
    }
    ImageResource overlay_canvas_image = {
        .pixels = overlay_canvas_pixels,
        .source_width = 4, .source_height = 2,
        .width = 4, .height = 2,
        .is_canvas = true, .canvas_opaque = true
    };
    DrawCommand overlay_commands[] = {
        {.image=&overlay_canvas_image, .x=0, .y=0, .width=16, .height=8,
         .opacity_scale=256, .type=DRAW_IMAGE,
         .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
        {.color=0xf0c040, .x=1, .y=1, .width=3, .height=2,
         .opacity_scale=256, .type=DRAW_FILL_RECT},
        {.color=0x40e0a0, .x=12, .y=1, .width=3, .height=2,
         .opacity_scale=256, .type=DRAW_FILL_RECT}
    };
    uint32_t overlay_order[] = {0, 1, 2};
    uint8_t overlay_flags[] = {0, 0, 0};
    LayoutDocument overlay_layout = {
        .budget = &budget, .commands = overlay_commands, .count = 3,
        .paint_order = overlay_order, .paint_order_count = 3,
        .command_flags = overlay_flags,
        .width = 16, .scroll_width = 16, .height = 8,
        .page_background = 0
    };
    TileCache overlay_cache;
    uint16_t overlay_frame[16 * 8] = {0};
    CHECK(tile_cache_init(&overlay_cache, &budget, &overlay_layout, 2)
          && tile_cache_set_frame(
              &overlay_cache, overlay_frame,
              sizeof(overlay_frame) / sizeof(overlay_frame[0]))
          && tile_cache_render_frame(&overlay_cache, 0, 16, 8, NULL)
          && tile_cache_sync_canvas_paint(&overlay_cache, 0, 0, 16, 8)
          && tile_cache_render_canvas_frame_fast(
              &overlay_cache, 0, 16, 8) == RENDER_CANVAS_FRAME_COMPLETE
          && overlay_cache.canvas_overlay_ready
          && overlay_cache.canvas_overlay_region_count == 2
          && overlay_cache.canvas_overlay_builds == 1
          && overlay_frame[1u * 16u + 1u] == test_rgb565(0xf0c040)
          && overlay_frame[1u * 16u + 12u] == test_rgb565(0x40e0a0));

    DrawCommand updated_overlay_commands[3];
    memcpy(updated_overlay_commands, overlay_commands,
           sizeof(updated_overlay_commands));
    updated_overlay_commands[1].color = 0xff7040;
    LayoutDocument updated_overlay_layout = overlay_layout;
    updated_overlay_layout.commands = updated_overlay_commands;
    CHECK(tile_cache_replace_layout_damage(
              &overlay_cache, &updated_overlay_layout, 1, 1, 4, 3)
          && overlay_cache.canvas_overlay_ready
          && overlay_cache.canvas_overlay_builds == 1
          && overlay_cache.canvas_overlay_patches == 1
          && overlay_cache.canvas_overlay_patch_regions == 1
          && tile_cache_canvas_frame_work_pending(&overlay_cache));
    for (size_t pixel = 0; pixel < 4u * 2u; pixel++) {
        overlay_canvas_pixels[pixel * 4u] = 0x20;
        overlay_canvas_pixels[pixel * 4u + 1u] = 0x50;
        overlay_canvas_pixels[pixel * 4u + 2u] = 0x90;
    }
    CHECK(tile_cache_render_canvas_frame_fast(
              &overlay_cache, 0, 16, 8) == RENDER_CANVAS_FRAME_COMPLETE
          && overlay_cache.canvas_overlay_builds == 1
          && overlay_cache.canvas_fast_frames == 2
          && overlay_frame[1u * 16u + 1u] == test_rgb565(0xff7040)
          && overlay_frame[1u * 16u + 12u] == test_rgb565(0x40e0a0)
          && overlay_frame[7u * 16u + 7u] == test_rgb565(0x205090));
    tile_cache_destroy(&overlay_cache);
    CHECK(budget.current == 0);

    puts("test: a viewport-sized menu panel over a live canvas is retained");
    {
        enum { MW = 480, MH = 272 };
        static uint16_t menu_frame[MW * MH];
        static uint16_t menu_expected[MW * MH];
        static unsigned char menu_canvas_pixels[4 * 2 * 4];
        for (size_t pixel = 0; pixel < 8u; pixel++) {
            menu_canvas_pixels[pixel * 4u] = 0x18;
            menu_canvas_pixels[pixel * 4u + 1u] = 0x38;
            menu_canvas_pixels[pixel * 4u + 2u] = 0x78;
            menu_canvas_pixels[pixel * 4u + 3u] = 0xff;
        }
        ImageResource menu_canvas = {
            .pixels = menu_canvas_pixels, .source_width = 4,
            .source_height = 2, .width = 4, .height = 2,
            .is_canvas = true, .canvas_opaque = true
        };
        /* 440x200 = 88,000 pixels: above the former 32,768 cap, plus
           twelve disjoint HUD labels: more than the eight retained
           regions, which used to send every frame down the slow path. */
        enum { MENU_COMMANDS = 3 + 12 };
        DrawCommand menu_commands[MENU_COMMANDS] = {
            {.image=&menu_canvas, .x=0, .y=0, .width=MW, .height=MH,
             .opacity_scale=256, .type=DRAW_IMAGE,
             .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
            {.color=0x102b38, .x=20, .y=40, .width=440, .height=200,
             .opacity_scale=256, .type=DRAW_FILL_RECT},
            {.color=0x3ad7b6, .x=40, .y=60, .width=120, .height=24,
             .opacity_scale=256, .type=DRAW_FILL_RECT}
        };
        for (int label = 0; label < 12; label++)
            menu_commands[3 + label] = (DrawCommand) {
                .color = 0xe0e0e0, .x = 4 + (label % 6) * 78,
                .y = label < 6 ? 6 : 252, .width = 40, .height = 12,
                .opacity_scale = 256, .type = DRAW_FILL_RECT};
        uint32_t menu_order[MENU_COMMANDS];
        uint8_t menu_flags[MENU_COMMANDS] = {0};
        for (uint32_t at = 0; at < MENU_COMMANDS; at++) menu_order[at] = at;
        LayoutDocument menu_layout = {
            .budget = &budget, .commands = menu_commands,
            .count = MENU_COMMANDS,
            .paint_order = menu_order, .paint_order_count = MENU_COMMANDS,
            .command_flags = menu_flags, .width = MW, .scroll_width = MW,
            .height = MH, .page_background = 0
        };
        TileCache menu_cache;
        CHECK(tile_cache_init(&menu_cache, &budget, &menu_layout, 2)
              && tile_cache_set_frame(&menu_cache, menu_frame, MW * MH)
              && tile_cache_render_frame(&menu_cache, 0, MW, MH, NULL));
        memcpy(menu_expected, menu_frame, sizeof(menu_frame));
        for (int frame = 0; frame < 3; frame++) {
            CHECK(tile_cache_sync_canvas_paint(&menu_cache, 0, 0, MW, MH)
                  && tile_cache_render_canvas_frame_fast(
                         &menu_cache, 0, MW, MH)
                         == RENDER_CANVAS_FRAME_COMPLETE
                  && menu_cache.canvas_overlay_ready
                  && menu_cache.canvas_overlay_region_count
                         <= TILEFINCH_CANVAS_OVERLAY_REGION_LIMIT
                  && menu_cache.canvas_overlay_pixel_count <= (size_t) MW * MH
                  && menu_cache.canvas_overlay_builds == 1u
                  && memcmp(menu_frame, menu_expected,
                            sizeof(menu_frame)) == 0);
        }
        CHECK(menu_frame[(size_t) 100 * MW + 100] == test_rgb565(0x102b38)
              && menu_frame[(size_t) 70 * MW + 50] == test_rgb565(0x3ad7b6)
              && menu_frame[(size_t) 10 * MW + 10] != test_rgb565(0x183878)
              && menu_frame[(size_t) 30 * MW + 10] == test_rgb565(0x183878));
        tile_cache_destroy(&menu_cache);
        CHECK(budget.current == 0);
    }

    puts("test: box-shadow edge and core runs match the per-pixel distance field");
    {
        /* Glows of many sizes, blurs and radii (including the clamped
           pill and a shadow narrower than its blur), partly off screen,
           rasterized into tiles (opaque target) and into a retained canvas
           overlay (alpha target), with and without the separable runs. */
        enum { SW = 200, SH = 120, SHADOWS = 9 };
        static uint16_t fast_frame[SW * SH], reference_frame[SW * SH];
        static unsigned char shadow_canvas_pixels[4 * 2 * 4];
        for (size_t pixel = 0; pixel < 8u; pixel++) {
            shadow_canvas_pixels[pixel * 4u] = 0x30;
            shadow_canvas_pixels[pixel * 4u + 1u] = 0x18;
            shadow_canvas_pixels[pixel * 4u + 2u] = 0x60;
            shadow_canvas_pixels[pixel * 4u + 3u] = 0xff;
        }
        ImageResource shadow_canvas = {
            .pixels = shadow_canvas_pixels, .source_width = 4,
            .source_height = 2, .width = 4, .height = 2,
            .is_canvas = true, .canvas_opaque = true
        };
        static const int geometry[SHADOWS][6] = {
            /* x, y, width, height, blur, radius */
            {10, 8, 90, 50, 9, 0}, {120, 6, 70, 40, 18, 10},
            {-20, 70, 80, 60, 6, 30}, {150, 80, 70, 60, 3, 2},
            {60, 30, 100, 64, 18, 100}, {20, 90, 40, 20, 12, 4},
            {100, 100, 36, 30, 17, 0}, {170, -10, 60, 30, 1, 8},
            {40, 40, 120, 50, 31, 12}
        };
        for (int layer = 0; layer < 2; layer++) {
            DrawCommand commands[1 + SHADOWS];
            commands[0] = (DrawCommand) {
                .image = &shadow_canvas, .x = 0, .y = 0, .width = SW,
                .height = SH, .opacity_scale = 256, .type = DRAW_IMAGE,
                .image_fit = LAYOUT_IMAGE_FIT_STRETCH};
            for (int at = 0; at < SHADOWS; at++) {
                int blur = geometry[at][4];
                commands[1 + at] = (DrawCommand) {
                    .color = at % 2 == 0 ? 0x3ad7b6u : 0xffd76fu,
                    .x = geometry[at][0] - 2 * blur,
                    .y = geometry[at][1] - 2 * blur,
                    .width = geometry[at][2] + 4 * blur,
                    .height = geometry[at][3] + 4 * blur,
                    .scale = blur, .radius = geometry[at][5],
                    .opacity_scale = (uint16_t) (at % 3 == 0 ? 256 : 72),
                    .type = DRAW_SHADOW_RECT,
                    /* Every other glow is clipped to outside its box: the
                       reference then tests coverage at every pixel instead
                       of skipping the box interior and its core. */
                    .image_fit = at % 2 == 1 ? LAYOUT_SHADOW_OUTSIDE_BOX
                                             : 0};
            }
            uint32_t order[1 + SHADOWS];
            uint8_t flags[1 + SHADOWS] = {0};
            for (uint32_t at = 0; at < 1 + SHADOWS; at++) order[at] = at;
            /* layer 0: tiles over a solid page; 1: the canvas overlay. */
            size_t first = layer == 0 ? 1u : 0u;
            LayoutDocument shadow_layout = {
                .budget = &budget, .commands = commands + first,
                .count = 1 + SHADOWS - first, .paint_order = order,
                .paint_order_count = 1 + SHADOWS - first,
                .command_flags = flags, .width = SW, .scroll_width = SW,
                .height = SH, .page_background = 0x102030
            };
            for (int reference = 0; reference < 2; reference++) {
                tilefinch_test_faults()->shadow_reference_raster =
                    reference != 0;
                uint16_t *frame = reference ? reference_frame : fast_frame;
                memset(frame, 0, sizeof(fast_frame));
                TileCache shadow_cache;
                CHECK(tile_cache_init(&shadow_cache, &budget,
                                      &shadow_layout, 8)
                      && tile_cache_set_frame(&shadow_cache, frame, SW * SH)
                      && tile_cache_render_frame(&shadow_cache, 0, SW, SH,
                                                 NULL));
                if (layer == 1) {
                    CHECK(tile_cache_sync_canvas_paint(
                              &shadow_cache, 0, 0, SW, SH)
                          && tile_cache_render_canvas_frame_fast(
                                 &shadow_cache, 0, SW, SH)
                                 == RENDER_CANVAS_FRAME_COMPLETE
                          && shadow_cache.canvas_overlay_ready);
                }
                tile_cache_destroy(&shadow_cache);
            }
            tilefinch_test_faults()->shadow_reference_raster = false;
            size_t differing = 0;
            for (size_t at = 0; at < (size_t) SW * SH; at++)
                differing += fast_frame[at] != reference_frame[at];
            if (differing != 0)
                fprintf(stderr, "shadow layer %d: %zu pixels differ\n",
                        layer, differing);
            CHECK(differing == 0 && budget.current == 0);
        }
        /* A clipped glow leaves its box's interior untouched and still
           paints outside it, over tiles and into the retained overlay. */
        for (int layer = 0; layer < 2; layer++) {
            DrawCommand commands[2];
            commands[0] = (DrawCommand) {
                .image = &shadow_canvas, .x = 0, .y = 0, .width = SW,
                .height = SH, .opacity_scale = 256, .type = DRAW_IMAGE,
                .image_fit = LAYOUT_IMAGE_FIT_STRETCH};
            commands[1] = (DrawCommand) {
                /* The box is 40,30 120x60; the command box is it
                   inflated by the blur. */
                .color = 0x3ad7b6u, .x = 40 - 18, .y = 30 - 18,
                .width = 120 + 36, .height = 60 + 36, .scale = 18,
                .radius = 10, .opacity_scale = 256, .type = DRAW_SHADOW_RECT,
                .image_fit = LAYOUT_SHADOW_OUTSIDE_BOX};
            uint32_t order[2] = {0, 1};
            uint8_t flags[2] = {0};
            size_t first = layer == 0 ? 1u : 0u;
            LayoutDocument clipped_layout = {
                .budget = &budget, .commands = commands + first,
                .count = 2 - first, .paint_order = order,
                .paint_order_count = 2 - first, .command_flags = flags,
                .width = SW, .scroll_width = SW, .height = SH,
                .page_background = 0x102030
            };
            memset(fast_frame, 0, sizeof(fast_frame));
            TileCache clipped_cache;
            CHECK(tile_cache_init(&clipped_cache, &budget, &clipped_layout, 8)
                  && tile_cache_set_frame(&clipped_cache, fast_frame, SW * SH)
                  && tile_cache_render_frame(&clipped_cache, 0, SW, SH, NULL));
            if (layer == 1) {
                CHECK(tile_cache_sync_canvas_paint(
                          &clipped_cache, 0, 0, SW, SH)
                      && tile_cache_render_canvas_frame_fast(
                             &clipped_cache, 0, SW, SH)
                             == RENDER_CANVAS_FRAME_COMPLETE);
            }
            uint16_t ground = layer == 0 ? test_rgb565(0x102030)
                                         : test_rgb565(0x301860);
            /* Inside the box (centre, its first row, within a rounded
               corner) and just outside it (above, left, past the corner). */
            CHECK(fast_frame[(size_t) 60 * SW + 100] == ground
                  && fast_frame[(size_t) 30 * SW + 100] == ground
                  && fast_frame[(size_t) 34 * SW + 46] == ground
                  && fast_frame[(size_t) 31 * SW + 41] != ground
                  && fast_frame[(size_t) 29 * SW + 100] != ground
                  && fast_frame[(size_t) 60 * SW + 39] != ground);
            tile_cache_destroy(&clipped_cache);
        }
        CHECK(budget.current == 0);
    }

    puts("test: translucent overlay blit matches the reference blend for every RGB565 code");
    {
        /* A 256x256 canvas holds every RGB565 code once; translucent
           panels of several colours/opacities are blitted over it. The
           expected pixel is the reference source-over formula on the
           retained overlay colour and alpha. */
        enum { BW = 256, BH = 256 };
        static uint16_t blit_frame[BW * BH];
        static unsigned char blit_canvas_pixels[BW * BH * 4];
        for (unsigned code = 0; code < 65536u; code++) {
            unsigned r = (code >> 11) & 31u, g = (code >> 5) & 63u, b = code & 31u;
            blit_canvas_pixels[code * 4u] = (unsigned char) (r << 3);
            blit_canvas_pixels[code * 4u + 1u] = (unsigned char) (g << 2);
            blit_canvas_pixels[code * 4u + 2u] = (unsigned char) (b << 3);
            blit_canvas_pixels[code * 4u + 3u] = 0xff;
        }
        ImageResource blit_canvas = {
            .pixels = blit_canvas_pixels, .source_width = BW,
            .source_height = BH, .width = BW, .height = BH,
            .is_canvas = true, .canvas_opaque = true
        };
        static const uint32_t colors[] = {0x04121e, 0xffd76f, 0x3ad7b6};
        static const unsigned opacities[] = {238, 128, 51, 3};
        for (size_t c = 0; c < 3u; c++) {
            for (size_t o = 0; o < 4u; o++) {
                DrawCommand blit_commands[] = {
                    {.image=&blit_canvas, .x=0, .y=0, .width=BW, .height=BH,
                     .opacity_scale=256, .type=DRAW_IMAGE,
                     .image_fit=LAYOUT_IMAGE_FIT_STRETCH},
                    {.color=colors[c], .x=0, .y=0, .width=BW, .height=BH,
                     .opacity_scale=(uint16_t) opacities[o],
                     .type=DRAW_FILL_RECT}
                };
                uint32_t blit_order[] = {0, 1};
                uint8_t blit_flags[] = {0, 0};
                LayoutDocument blit_layout = {
                    .budget = &budget, .commands = blit_commands, .count = 2,
                    .paint_order = blit_order, .paint_order_count = 2,
                    .command_flags = blit_flags, .width = BW,
                    .scroll_width = BW, .height = BH, .page_background = 0
                };
                TileCache blit_cache;
                CHECK(tile_cache_init(&blit_cache, &budget, &blit_layout, 2)
                      && tile_cache_set_frame(&blit_cache, blit_frame, BW * BH)
                      && tile_cache_render_frame(&blit_cache, 0, BW, BH, NULL)
                      && tile_cache_sync_canvas_paint(&blit_cache, 0, 0, BW, BH)
                      && tile_cache_render_canvas_frame_fast(
                             &blit_cache, 0, BW, BH)
                             == RENDER_CANVAS_FRAME_COMPLETE
                      && blit_cache.canvas_overlay_ready
                      && blit_cache.canvas_overlay_region_count == 1u);
                size_t checked = 0;
                for (unsigned code = 0; code < 65536u; code++) {
                    unsigned alpha = blit_cache.canvas_overlay_alpha[code];
                    uint16_t over = blit_cache.canvas_overlay_pixels[code];
                    uint16_t expected = (uint16_t) code;
                    if (alpha == 255u) expected = over;
                    else if (alpha != 0u) {
                        unsigned inverse = 255u - alpha;
                        unsigned sr = tilefinch_rgb5_to_u8(over >> 11);
                        unsigned sg = tilefinch_rgb6_to_u8((over >> 5) & 63u);
                        unsigned sb = tilefinch_rgb5_to_u8(over & 31u);
                        unsigned dr = tilefinch_rgb5_to_u8(code >> 11);
                        unsigned dg = tilefinch_rgb6_to_u8((code >> 5) & 63u);
                        unsigned db = tilefinch_rgb5_to_u8(code & 31u);
                        expected = tilefinch_rgb565_round_u8(
                            tilefinch_div255_u16(sr * alpha + dr * inverse + 127u),
                            tilefinch_div255_u16(sg * alpha + dg * inverse + 127u),
                            tilefinch_div255_u16(sb * alpha + db * inverse + 127u));
                        checked++;
                    }
                    if (blit_frame[code] != expected) {
                        fprintf(stderr, "overlay blit code=%04x alpha=%u over=%04x "
                                "got=%04x expected=%04x\n", code, alpha, over,
                                blit_frame[code], expected);
                        return 1;
                    }
                }
                CHECK(checked == 65536u);
                tile_cache_destroy(&blit_cache);
                CHECK(budget.current == 0);
            }
        }
    }

    puts("test: transient decoded-image OOM retries after tile pressure");
    DrawCommand retry_image_command = {
        .image = &cache_image_a,
        .x = 0, .y = 0, .width = 2, .height = 2,
        .opacity_scale = 256,
        .type = DRAW_IMAGE,
        .image_fit = LAYOUT_IMAGE_FIT_STRETCH
    };
    LayoutDocument retry_image_layout = {
        .budget = &budget,
        .commands = &retry_image_command,
        .count = 1,
        .width = 4,
        .scroll_width = 4,
        .height = 4,
        .page_background = 0xffffff
    };
    TileCache retry_image_cache;
    uint16_t *retry_image_frame = budget_malloc(
        &budget, 4u * 4u * sizeof(*retry_image_frame));
    CHECK(retry_image_frame != NULL
          && tile_cache_init(&retry_image_cache, &budget,
                             &retry_image_layout, 1)
          && tile_cache_set_frame(&retry_image_cache,
                                  retry_image_frame, 4u * 4u));
    budget_inject_failure_after(&budget, 0);
    CHECK(tile_cache_render_frame(&retry_image_cache, 0, 4, 4, NULL)
          && retry_image_cache.decoded_image_failures == 1
          && retry_image_cache.decoded_image_builds == 0
          && retry_image_frame[0] == test_rgb565(0xffffff));
    size_t retry_negative_entries = 0;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (retry_image_cache.decoded_images[i].valid
            && retry_image_cache.decoded_images[i].failed) {
            retry_negative_entries++;
        }
    }
    budget_clear_failure_injection(&budget);
    tile_cache_invalidate_rect(&retry_image_cache, 0, 0, 4, 4);
    CHECK(retry_negative_entries == 0
          && tile_cache_render_frame(&retry_image_cache, 0, 4, 4, NULL)
          && retry_image_cache.decoded_image_failures == 1
          && retry_image_cache.decoded_image_builds == 1
          && retry_image_frame[0] != test_rgb565(0xffffff));
    tile_cache_invalidate_rect(&retry_image_cache, 0, 0, 4, 4);
    CHECK(tile_cache_render_frame(&retry_image_cache, 0, 4, 4, NULL)
          && retry_image_cache.decoded_image_hits >= 1);
    tile_cache_destroy(&retry_image_cache);
    budget_free(&budget, retry_image_frame);
    CHECK(budget.current == 0);

    puts("test: transient scaled-image OOM retries without a negative entry");
    static unsigned char scaled_retry_pixels[] = {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 255, 255
    };
    ImageResource scaled_retry_image = {
        .pixels = scaled_retry_pixels,
        .width = 2,
        .height = 2
    };
    DrawCommand scaled_retry_command = {
        .image = &scaled_retry_image,
        .x = 0, .y = 0, .width = 4, .height = 4,
        .opacity_scale = 256,
        .type = DRAW_IMAGE,
        .image_fit = LAYOUT_IMAGE_FIT_STRETCH
    };
    LayoutDocument scaled_retry_layout = {
        .budget = &budget,
        .commands = &scaled_retry_command,
        .count = 1,
        .width = 4,
        .scroll_width = 4,
        .height = 4,
        .page_background = 0xffffff
    };
    TileCache scaled_retry_cache;
    uint16_t *scaled_retry_frame = budget_malloc(
        &budget, 4u * 4u * sizeof(*scaled_retry_frame));
    CHECK(scaled_retry_frame != NULL
          && tile_cache_init(&scaled_retry_cache, &budget,
                             &scaled_retry_layout, 1)
          && tile_cache_set_frame(&scaled_retry_cache,
                                  scaled_retry_frame, 4u * 4u));
    budget_inject_failure_after(&budget, 0);
    CHECK(tile_cache_render_frame(&scaled_retry_cache, 0, 4, 4, NULL)
          && scaled_retry_cache.scaled_image_builds == 0
          && scaled_retry_frame[0] != test_rgb565(0xffffff));
    size_t scaled_negative_entries = 0;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (scaled_retry_cache.scaled_images[i].valid
            && scaled_retry_cache.scaled_images[i].failed) {
            scaled_negative_entries++;
        }
    }
    budget_clear_failure_injection(&budget);
    tile_cache_invalidate_rect(&scaled_retry_cache, 0, 0, 4, 4);
    CHECK(scaled_negative_entries == 0
          && tile_cache_render_frame(&scaled_retry_cache, 0, 4, 4, NULL)
          && scaled_retry_cache.scaled_image_builds == 1
          && scaled_retry_cache.scaled_image_cache_bytes <=
             TILEFINCH_SCALED_IMAGE_CACHE_BYTES);
    tile_cache_destroy(&scaled_retry_cache);
    budget_free(&budget, scaled_retry_frame);
    CHECK(budget.current == 0);

    puts("test: oversized decodes are command-scoped, not cache residents");
    enum { OVERSIZED_IMAGE_WIDTH = 400, OVERSIZED_IMAGE_HEIGHT = 400 };
    size_t oversized_row_bytes = OVERSIZED_IMAGE_WIDTH * 3u;
    size_t oversized_pixel_bytes = oversized_row_bytes
                                   * OVERSIZED_IMAGE_HEIGHT;
    size_t oversized_bmp_bytes = 54u + oversized_pixel_bytes;
    unsigned char *oversized_bmp = budget_malloc(&budget,
                                                  oversized_bmp_bytes);
    CHECK(oversized_bmp != NULL && oversized_bmp_bytes <= UINT32_MAX);
    memset(oversized_bmp, 0, oversized_bmp_bytes);
    oversized_bmp[0] = 'B';
    oversized_bmp[1] = 'M';
    test_store_le32(oversized_bmp + 2, (uint32_t) oversized_bmp_bytes);
    test_store_le32(oversized_bmp + 10, 54);
    test_store_le32(oversized_bmp + 14, 40);
    test_store_le32(oversized_bmp + 18, OVERSIZED_IMAGE_WIDTH);
    test_store_le32(oversized_bmp + 22, OVERSIZED_IMAGE_HEIGHT);
    oversized_bmp[26] = 1;
    oversized_bmp[28] = 24;
    test_store_le32(oversized_bmp + 34,
                    (uint32_t) oversized_pixel_bytes);
    for (size_t at = 54; at < oversized_bmp_bytes; at += 3u) {
        oversized_bmp[at + 2u] = 255;
    }
    ImageResource oversized_image = {
        .encoded = oversized_bmp,
        .encoded_length = oversized_bmp_bytes,
        .source_width = OVERSIZED_IMAGE_WIDTH,
        .source_height = OVERSIZED_IMAGE_HEIGHT,
        .width = OVERSIZED_IMAGE_WIDTH,
        .height = OVERSIZED_IMAGE_HEIGHT
    };
    DrawCommand oversized_image_command = {
        .image = &oversized_image,
        .x = 0, .y = 0,
        .width = OVERSIZED_IMAGE_WIDTH,
        .height = OVERSIZED_IMAGE_HEIGHT,
        .opacity_scale = 256,
        .type = DRAW_IMAGE,
        .image_fit = LAYOUT_IMAGE_FIT_STRETCH
    };
    LayoutDocument oversized_image_layout = {
        .budget = &budget,
        .commands = &oversized_image_command,
        .count = 1,
        .width = 16,
        .scroll_width = 16,
        .height = 16,
        .page_background = 0xffffff
    };
    TileCache oversized_image_cache;
    uint16_t *oversized_image_frame = budget_malloc(
        &budget, 16u * 16u * sizeof(*oversized_image_frame));
    CHECK(oversized_image_frame != NULL
          && tile_cache_init(&oversized_image_cache, &budget,
                             &oversized_image_layout, 1)
          && tile_cache_set_frame(&oversized_image_cache,
                                  oversized_image_frame, 16u * 16u)
          && tile_cache_render_frame(&oversized_image_cache, 0, 16, 16,
                                     NULL)
          && oversized_image_cache.decoded_image_builds == 1
          && oversized_image_cache.decoded_image_cache_bytes == 0
          && oversized_image_cache.scaled_image_cache_bytes == 0
          && oversized_image_frame[0] == test_rgb565(0xff0000));
    tile_cache_destroy(&oversized_image_cache);
    budget_free(&budget, oversized_image_frame);
    budget_free(&budget, oversized_bmp);
    CHECK(budget.current == 0);

    puts("test: sprite tiling maps device pixels without per-pixel division");
    /* The tiled sprite blit walks its source mapping with a Bresenham
       stepper rather than two 64-bit divisions per output pixel. The walk is
       only correct if it advances on every output pixel, including the ones
       the loop skips, and if the tile reduction stays in step with it. A
       2x2 source with four distinguishable pixels makes both observable:
       the painted box has to be exactly periodic in the source dimensions,
       so any lost or extra step shows up as a shifted or smeared row. */
    enum { TILE_PROBE_W = 13, TILE_PROBE_H = 9 };
    ImageResource tile_probe_image = {
        .encoded = (unsigned char *) tiny_bmp,
        .encoded_length = sizeof(tiny_bmp),
        .source_width = 2, .source_height = 2, .width = 2, .height = 2
    };
    DrawCommand tile_probe_command = {
        .image = &tile_probe_image,
        .x = 0, .y = 0,
        .width = TILE_PROBE_W, .height = TILE_PROBE_H,
        .opacity_scale = 256,
        .type = DRAW_IMAGE,
        .image_fit = LAYOUT_IMAGE_FIT_SPRITE_TILE_XY
    };
    LayoutDocument tile_probe_layout = {
        .budget = &budget,
        .commands = &tile_probe_command,
        .count = 1,
        .width = TILE_PROBE_W,
        .scroll_width = TILE_PROBE_W,
        .height = TILE_PROBE_H,
        .page_background = 0xffffff
    };
    TileCache tile_probe_cache;
    uint16_t *tile_probe_frame = budget_malloc(
        &budget, TILE_PROBE_W * TILE_PROBE_H * sizeof(*tile_probe_frame));
    CHECK(tile_probe_frame != NULL
          && tile_cache_init(&tile_probe_cache, &budget, &tile_probe_layout, 1)
          && tile_cache_set_frame(&tile_probe_cache, tile_probe_frame,
                                  TILE_PROBE_W * TILE_PROBE_H)
          && tile_cache_render_frame(&tile_probe_cache, 0, TILE_PROBE_W,
                                     TILE_PROBE_H, NULL));
    /* Periodicity is only evidence if the tile's own pixels differ. */
    uint16_t tile_00 = tile_probe_frame[0];
    uint16_t tile_10 = tile_probe_frame[1];
    uint16_t tile_01 = tile_probe_frame[TILE_PROBE_W];
    uint16_t tile_11 = tile_probe_frame[TILE_PROBE_W + 1];
    CHECK(tile_00 != tile_10 && tile_00 != tile_01 && tile_00 != tile_11
          && tile_10 != tile_01 && tile_10 != tile_11 && tile_01 != tile_11);
    size_t tile_probe_mismatches = 0;
    for (int y = 0; y < TILE_PROBE_H; y++) {
        for (int x = 0; x < TILE_PROBE_W; x++) {
            uint16_t expected =
                tile_probe_frame[(size_t) (y % 2) * TILE_PROBE_W
                                 + (size_t) (x % 2)];
            if (tile_probe_frame[(size_t) y * TILE_PROBE_W + (size_t) x]
                != expected) tile_probe_mismatches++;
        }
    }
    CHECK(tile_probe_mismatches == 0);
    tile_cache_destroy(&tile_probe_cache);

    /* Same box with a source-pixel offset: the offset shifts the phase of
       the walk without changing its period. */
    draw_command_set_image_offset(&tile_probe_command, 3, 1);
    TileCache tile_offset_cache;
    uint16_t *tile_offset_frame = budget_malloc(
        &budget, TILE_PROBE_W * TILE_PROBE_H * sizeof(*tile_offset_frame));
    CHECK(tile_offset_frame != NULL
          && tile_cache_init(&tile_offset_cache, &budget, &tile_probe_layout,
                             1)
          && tile_cache_set_frame(&tile_offset_cache, tile_offset_frame,
                                  TILE_PROBE_W * TILE_PROBE_H)
          && tile_cache_render_frame(&tile_offset_cache, 0, TILE_PROBE_W,
                                     TILE_PROBE_H, NULL));
    size_t tile_offset_mismatches = 0;
    for (int y = 0; y < TILE_PROBE_H; y++) {
        for (int x = 0; x < TILE_PROBE_W; x++) {
            /* natural = device - offset, so -3 and -1 are +1 modulo 2. */
            uint16_t expected =
                tile_probe_frame[(size_t) ((y + 1) % 2) * TILE_PROBE_W
                                 + (size_t) ((x + 1) % 2)];
            if (tile_offset_frame[(size_t) y * TILE_PROBE_W + (size_t) x]
                != expected) tile_offset_mismatches++;
        }
    }
    CHECK(tile_offset_mismatches == 0);
    tile_cache_destroy(&tile_offset_cache);
    draw_command_set_image_offset(&tile_probe_command, 0, 0);

    /* An explicit CSS background-size scales the sheet inside the command's
       paint box; it must not replace that box and leak the rest of an icon
       atlas over neighboring content.  A 4x4 authored sheet backed by the
       2x2 probe makes every source pixel occupy a 2x2 CSS block. */
    draw_command_set_image_sprite_size(&tile_probe_command, 4, 4);
    tile_probe_command.image_fit = LAYOUT_IMAGE_FIT_SPRITE;
    TileCache sized_sprite_cache;
    uint16_t *sized_sprite_frame = budget_malloc(
        &budget, TILE_PROBE_W * TILE_PROBE_H * sizeof(*sized_sprite_frame));
    CHECK(sized_sprite_frame != NULL
          && tile_cache_init(&sized_sprite_cache, &budget,
                             &tile_probe_layout, 1)
          && tile_cache_set_frame(&sized_sprite_cache, sized_sprite_frame,
                                  TILE_PROBE_W * TILE_PROBE_H)
          && tile_cache_render_frame(&sized_sprite_cache, 0, TILE_PROBE_W,
                                     TILE_PROBE_H, NULL));
    size_t sized_sprite_mismatches = 0;
    for (int y = 0; y < TILE_PROBE_H; y++) {
        for (int x = 0; x < TILE_PROBE_W; x++) {
            uint16_t expected = x < 4 && y < 4
                ? tile_probe_frame[(size_t) (y / 2) * TILE_PROBE_W
                                   + (size_t) (x / 2)]
                : test_rgb565(0xffffff);
            if (sized_sprite_frame[(size_t) y * TILE_PROBE_W + (size_t) x]
                != expected) sized_sprite_mismatches++;
        }
    }
    CHECK(sized_sprite_mismatches == 0);
    tile_cache_destroy(&sized_sprite_cache);
    tile_probe_command.text_length = 0;

    /* Repeat-x only: rows past the source height fall outside the sheet and
       must stay unpainted, which exercises the skip path the stepper has to
       advance across. */
    tile_probe_command.image_fit = LAYOUT_IMAGE_FIT_SPRITE_TILE_X;
    TileCache tile_row_cache;
    uint16_t *tile_row_frame = budget_malloc(
        &budget, TILE_PROBE_W * TILE_PROBE_H * sizeof(*tile_row_frame));
    CHECK(tile_row_frame != NULL
          && tile_cache_init(&tile_row_cache, &budget, &tile_probe_layout, 1)
          && tile_cache_set_frame(&tile_row_cache, tile_row_frame,
                                  TILE_PROBE_W * TILE_PROBE_H)
          && tile_cache_render_frame(&tile_row_cache, 0, TILE_PROBE_W,
                                     TILE_PROBE_H, NULL));
    size_t tile_row_mismatches = 0;
    for (int y = 0; y < TILE_PROBE_H; y++) {
        for (int x = 0; x < TILE_PROBE_W; x++) {
            uint16_t expected = y < 2
                ? tile_probe_frame[(size_t) y * TILE_PROBE_W
                                   + (size_t) (x % 2)]
                : test_rgb565(0xffffff);
            if (tile_row_frame[(size_t) y * TILE_PROBE_W + (size_t) x]
                != expected) tile_row_mismatches++;
        }
    }
    CHECK(tile_row_mismatches == 0);
    tile_cache_destroy(&tile_row_cache);
    tile_probe_command.image_fit = LAYOUT_IMAGE_FIT_SPRITE_TILE_XY;

    /* Under viewport visual scaling the box is in device pixels while the
       crop is in CSS pixels, so the walk advances by denominator/numerator
       per output pixel. At 1:2 each source pixel covers two device columns
       and rows, which doubles the period. */
    LayoutDocument tile_scaled_layout = tile_probe_layout;
    CHECK(viewport_context_init(&tile_scaled_layout.viewport,
                                TILE_PROBE_W, TILE_PROBE_H,
                                TILE_PROBE_W, TILE_PROBE_H));
    tile_scaled_layout.viewport.scale_numerator = 2;
    tile_scaled_layout.viewport.scale_denominator = 1;
    TileCache tile_scaled_cache;
    uint16_t *tile_scaled_frame = budget_malloc(
        &budget, TILE_PROBE_W * TILE_PROBE_H * sizeof(*tile_scaled_frame));
    CHECK(tile_scaled_frame != NULL
          && tile_cache_init(&tile_scaled_cache, &budget,
                             &tile_scaled_layout, 1)
          && tile_cache_set_frame(&tile_scaled_cache, tile_scaled_frame,
                                  TILE_PROBE_W * TILE_PROBE_H)
          && tile_cache_render_frame(&tile_scaled_cache, 0, TILE_PROBE_W,
                                     TILE_PROBE_H, NULL));
    size_t tile_scaled_mismatches = 0;
    for (int y = 0; y < TILE_PROBE_H; y++) {
        for (int x = 0; x < TILE_PROBE_W; x++) {
            uint16_t expected =
                tile_probe_frame[(size_t) ((y / 2) % 2) * TILE_PROBE_W
                                 + (size_t) ((x / 2) % 2)];
            if (tile_scaled_frame[(size_t) y * TILE_PROBE_W + (size_t) x]
                != expected) tile_scaled_mismatches++;
        }
    }
    CHECK(tile_scaled_mismatches == 0);
    tile_cache_destroy(&tile_scaled_cache);
    budget_free(&budget, tile_scaled_frame);
    budget_free(&budget, tile_row_frame);
    budget_free(&budget, sized_sprite_frame);
    budget_free(&budget, tile_offset_frame);
    budget_free(&budget, tile_probe_frame);
    CHECK(budget.current == 0);

    puts("test: adversarial scale dimensions bypass the bounded cache");
    DrawCommand adversarial_scale_command = {
        .image = &cache_image_a,
        .x = 1, .y = 1,
        .width = INT_MAX,
        .height = INT_MAX,
        .opacity_scale = 256,
        .type = DRAW_IMAGE,
        .image_fit = LAYOUT_IMAGE_FIT_STRETCH
    };
    LayoutDocument adversarial_scale_layout = {
        .budget = &budget,
        .commands = &adversarial_scale_command,
        .count = 1,
        .width = 16,
        .scroll_width = 16,
        .height = 16,
        .page_background = 0xffffff
    };
    TileCache adversarial_scale_cache;
    uint16_t *adversarial_scale_frame = budget_malloc(
        &budget, 16u * 16u * sizeof(*adversarial_scale_frame));
    CHECK(adversarial_scale_frame != NULL
          && tile_cache_init(&adversarial_scale_cache, &budget,
                             &adversarial_scale_layout, 1)
          && tile_cache_set_frame(&adversarial_scale_cache,
                                  adversarial_scale_frame, 16u * 16u)
          && tile_cache_render_frame(&adversarial_scale_cache, 0, 16, 16,
                                     NULL)
          && adversarial_scale_cache.scaled_image_builds == 0
          && adversarial_scale_cache.scaled_image_cache_bytes == 0
          && adversarial_scale_cache.decoded_image_cache_bytes
             <= TILEFINCH_DECODED_IMAGE_CACHE_BYTES
          && adversarial_scale_frame[1u * 16u + 1u]
             != test_rgb565(0xffffff));
    tile_cache_destroy(&adversarial_scale_cache);
    budget_free(&budget, adversarial_scale_frame);
    CHECK(budget.current == 0);

    puts("test: legacy presentational HTML hints");
    static const char legacy_page[] =
        "<!doctype html><body id=legacy bgcolor='#f6f6ef' text='#010203'>"
        "<center id=legacy-center>"
        "<table id=legacy-table bgcolor='#ff6600' width='85%' cellpadding=2>"
        "<tr id=legacy-row height=7><td id=legacy-cell width=12 align=right>"
        "LEGACY</td></tr><tr><td>SECOND</td><td class=plain>THIRD</td></tr>"
        "</table></center></body>";
    PocDocument legacy_document;
    Stylesheet legacy_sheet;
    LayoutDocument legacy_layout;
    CHECK(document_parse(&legacy_document, &budget, legacy_page,
                         strlen(legacy_page), 17)
          && stylesheet_build(&legacy_sheet, &budget, &legacy_document, 480));
    lxb_dom_node_t *legacy_body = find_id(
        lxb_dom_interface_node(legacy_document.html), "legacy");
    lxb_dom_node_t *legacy_table = find_id(
        lxb_dom_interface_node(legacy_document.html), "legacy-table");
    lxb_dom_node_t *legacy_center = find_id(
        lxb_dom_interface_node(legacy_document.html), "legacy-center");
    lxb_dom_node_t *legacy_row = find_id(
        lxb_dom_interface_node(legacy_document.html), "legacy-row");
    lxb_dom_node_t *legacy_cell = find_id(
        lxb_dom_interface_node(legacy_document.html), "legacy-cell");
    CHECK(legacy_body != NULL && legacy_center != NULL
          && legacy_table != NULL && legacy_row != NULL
          && legacy_cell != NULL);
    ComputedStyle legacy_body_style = style_for_node(
        &legacy_sheet, legacy_body, NULL);
    ComputedStyle legacy_center_style = style_for_node(
        &legacy_sheet, legacy_center, &legacy_body_style);
    ComputedStyle legacy_table_style = style_for_node(
        &legacy_sheet, legacy_table, &legacy_center_style);
    ComputedStyle legacy_row_style = style_for_node(
        &legacy_sheet, legacy_row, &legacy_table_style);
    ComputedStyle legacy_cell_style = style_for_node(
        &legacy_sheet, legacy_cell, &legacy_row_style);
    /* Both cells lack local presentation hints, but their table still
       supplies padding. Do not skip it for empty or class-only cells. */
    CHECK(legacy_row->next && legacy_row->next->first_child
          && legacy_row->next->first_child->next);
    for (lxb_dom_node_t *cell = legacy_row->next->first_child;
         cell; cell = cell->next) {
        ComputedStyle plain = style_for_node(&legacy_sheet, cell, &legacy_row_style);
        CHECK(plain.display == DISPLAY_TABLE_CELL
              && plain.padding.left == 2 && plain.padding.top == 2);
    }
    CHECK(legacy_body_style.has_background
          && legacy_body_style.background == 0xf6f6ef
          && legacy_body_style.color == 0x010203
          && legacy_center_style.display == DISPLAY_BLOCK
          && legacy_center_style.text_align
                 == (TEXT_ALIGN_CENTER | TEXT_ALIGN_BLOCKS)
          && legacy_table_style.has_background
          && legacy_table_style.background == 0xff6600
          && legacy_table_style.has_width
          && legacy_table_style.width_percent
          && legacy_table_style.width == 85
          && legacy_row_style.has_height && legacy_row_style.height == 7
          && legacy_cell_style.has_width && legacy_cell_style.width == 12
          && legacy_cell_style.padding.top == 2
          && legacy_cell_style.padding.right == 2
          && legacy_cell_style.padding.bottom == 2
          && legacy_cell_style.padding.left == 2
          && legacy_cell_style.text_align
                 == (TEXT_ALIGN_RIGHT | TEXT_ALIGN_BLOCKS)
          && layout_build(&legacy_layout, &budget, &legacy_document,
                          &legacy_sheet, NULL, NULL, 480)
          && legacy_layout.page_background == 0xf6f6ef);
    const DrawCommand *legacy_first = text_command(&legacy_layout, "LEGACY");
    const DrawCommand *legacy_second = text_command(&legacy_layout, "SECOND");
    CHECK(legacy_first != NULL && legacy_second != NULL
          && legacy_second->y >= legacy_first->y + legacy_first->height);
    layout_destroy(&legacy_layout);
    stylesheet_destroy(&legacy_sheet);
    document_destroy(&legacy_document);
    CHECK(budget.current == 0);

    puts("test: lightningcss light-dark, oklch none, and calc opacity");
    /* ChatGPT's stylesheet (lightningcss output): every colour is
       var(--lightningcss-light,A)var(--lightningcss-dark,B) with the light
       switch set to "initial", achromatic oklch() hues are "none", and its
       drawer scrim is opacity:calc(1 - var(--progress)) at progress 1. */
    static const char modern_page[] =
        "<!doctype html><style>:root{--l:initial;--d: ;"
        "--c:var(--l,#ff0000)var(--d,#0000ff)}"
        "#switch{background-color:var(--c)}"
        "#none-hue{background-color:oklch(50% 0 none)}"
        "#scrim{--p:1;opacity:calc(1 - var(--p))}"
        "#quarter{opacity:calc(1 - 0.25)}</style><body>"
        "<div id=switch>A</div><div id=none-hue>B</div>"
        "<div id=scrim>C</div><div id=quarter>D</div></body>";
    PocDocument modern_document;
    Stylesheet modern_sheet;
    CHECK(document_parse(&modern_document, &budget, modern_page,
                         strlen(modern_page), 19)
          && stylesheet_build(&modern_sheet, &budget, &modern_document, 480));
    lxb_dom_node_t *modern_root =
        lxb_dom_interface_node(modern_document.html);
    ComputedStyle modern_html_style = style_for_node(
        &modern_sheet, modern_root, NULL);
    ComputedStyle modern_switch = style_for_node(
        &modern_sheet, find_id(modern_root, "switch"), &modern_html_style);
    ComputedStyle modern_none = style_for_node(
        &modern_sheet, find_id(modern_root, "none-hue"), &modern_html_style);
    ComputedStyle modern_scrim = style_for_node(
        &modern_sheet, find_id(modern_root, "scrim"), &modern_html_style);
    ComputedStyle modern_quarter = style_for_node(
        &modern_sheet, find_id(modern_root, "quarter"), &modern_html_style);
    unsigned none_red = (modern_none.background >> 16) & 0xffu;
    unsigned none_green = (modern_none.background >> 8) & 0xffu;
    unsigned none_blue = modern_none.background & 0xffu;
    CHECK(modern_switch.has_background
          && modern_switch.background == 0xff0000
          && modern_none.has_background
          && none_red > 0x50 && none_red < 0x70
          && none_red == none_green && none_green == none_blue
          && modern_scrim.opacity == 0
          && modern_quarter.opacity >= 190 && modern_quarter.opacity <= 192);
    stylesheet_destroy(&modern_sheet);
    document_destroy(&modern_document);
    CHECK(budget.current == 0);

    puts("test: width/height hints map only on replaced and table elements");
    /* Turnstile's <div height="10 em"> once became a 140px flex container
       and pushed its checkbox out of the widget frame. */
    static const char dimension_page[] =
        "<!doctype html><body><div id=dim-div height='10 em' width=40>x</div>"
        "<img id=dim-img height='10 em' width='50%'></body>";
    PocDocument dimension_document;
    Stylesheet dimension_sheet;
    CHECK(document_parse(&dimension_document, &budget, dimension_page,
                         strlen(dimension_page), 18)
          && stylesheet_build(&dimension_sheet, &budget,
                              &dimension_document, 480));
    lxb_dom_node_t *dimension_div = find_id(
        lxb_dom_interface_node(dimension_document.html), "dim-div");
    lxb_dom_node_t *dimension_img = find_id(
        lxb_dom_interface_node(dimension_document.html), "dim-img");
    CHECK(dimension_div != NULL && dimension_img != NULL);
    ComputedStyle dimension_div_style = style_for_node(
        &dimension_sheet, dimension_div, NULL);
    ComputedStyle dimension_img_style = style_for_node(
        &dimension_sheet, dimension_img, NULL);
    CHECK(!dimension_div_style.has_height && !dimension_div_style.has_width
          && dimension_img_style.has_height
          && dimension_img_style.height == 10
          && !dimension_img_style.height_percent
          && dimension_img_style.has_width
          && dimension_img_style.width == 50
          && dimension_img_style.width_percent);
    stylesheet_destroy(&dimension_sheet);
    document_destroy(&dimension_document);
    CHECK(budget.current == 0);

    puts("test: SVG metadata remains non-rendered under author CSS");
    static const char svg_metadata_page[] =
        "<!doctype html><style>svg,title,desc{display:block}</style><body>"
        "<p>VISIBLE</p><svg><title>SVG TITLE</title>"
        "<desc>SVG DESCRIPTION</desc></svg></body>";
    PocDocument svg_metadata_document;
    Stylesheet svg_metadata_sheet;
    LayoutDocument svg_metadata_layout;
    CHECK(document_parse(&svg_metadata_document, &budget, svg_metadata_page,
                         strlen(svg_metadata_page), 31));
    CHECK(stylesheet_build(&svg_metadata_sheet, &budget,
                           &svg_metadata_document, 480)
          && layout_build(&svg_metadata_layout, &budget,
                          &svg_metadata_document, &svg_metadata_sheet,
                          NULL, NULL, 480)
          && command_x(&svg_metadata_layout, "VISIBLE") >= 0
          && command_x(&svg_metadata_layout, "SVG TITLE") == -1
          && command_x(&svg_metadata_layout, "SVG DESCRIPTION") == -1);
    layout_destroy(&svg_metadata_layout);
    stylesheet_destroy(&svg_metadata_sheet);
    document_destroy(&svg_metadata_document);
    CHECK(budget.current == 0);

    puts("test: affine percentage lengths retain pixel offsets");
    static const char affine_width_page[] =
        "<!doctype html><style>body{margin:0;padding:0}#affine-width{"
        "width:100%;max-width:calc(100% - 32px);margin:0 16px}"
        "#affine-bleed{margin:0 -16px}</style><body>"
        "<div id=affine-width><div id=affine-bleed>BLEED</div></div></body>";
    PocDocument affine_width_document;
    Stylesheet affine_width_sheet;
    LayoutDocument affine_width_layout;
    CHECK(document_parse(&affine_width_document, &budget, affine_width_page,
                         strlen(affine_width_page), 31)
          && stylesheet_build(&affine_width_sheet, &budget,
                              &affine_width_document, 480)
          && layout_build(&affine_width_layout, &budget,
                          &affine_width_document, &affine_width_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *affine_width_node = find_id(
        lxb_dom_interface_node(affine_width_document.html), "affine-width");
    lxb_dom_node_t *affine_bleed_node = find_id(
        lxb_dom_interface_node(affine_width_document.html), "affine-bleed");
    const LayoutNodeBox *affine_width_box = layout_box_for_node(
        &affine_width_layout, affine_width_node);
    const LayoutNodeBox *affine_bleed_box = layout_box_for_node(
        &affine_width_layout, affine_bleed_node);
    CHECK(affine_width_box != NULL && affine_width_box->x == 16
          && affine_width_box->width == 448
          && affine_bleed_box != NULL && affine_bleed_box->x == 0
          && affine_bleed_box->width == 480
          && affine_width_layout.scroll_width == 480);
    layout_destroy(&affine_width_layout);
    stylesheet_destroy(&affine_width_sheet);
    document_destroy(&affine_width_document);
    CHECK(budget.current == 0);

    puts("test: flex placement uses assigned size, not painted overflow");
    static const char flex_overflow_page[] =
        "<!doctype html><style>body{margin:0;padding:0}.row{display:flex;"
        "width:100px}.item{display:block;flex:1 1 80px;min-width:0}"
        ".wide{white-space:nowrap}</style><body><div class=row>"
        "<div id=flex-overflow-a class='item wide'>UNBREAKABLEOVERFLOW</div>"
        "<div id=flex-overflow-b class=item>B</div></div></body>";
    PocDocument flex_overflow_document;
    Stylesheet flex_overflow_sheet;
    LayoutDocument flex_overflow_layout;
    CHECK(document_parse(&flex_overflow_document, &budget,
                         flex_overflow_page, strlen(flex_overflow_page), 31)
          && stylesheet_build(&flex_overflow_sheet, &budget,
                              &flex_overflow_document, 480)
          && layout_build(&flex_overflow_layout, &budget,
                          &flex_overflow_document, &flex_overflow_sheet,
                          NULL, NULL, 480));
    lxb_dom_node_t *flex_overflow_a = find_id(
        lxb_dom_interface_node(flex_overflow_document.html),
        "flex-overflow-a");
    lxb_dom_node_t *flex_overflow_b = find_id(
        lxb_dom_interface_node(flex_overflow_document.html),
        "flex-overflow-b");
    const LayoutNodeBox *flex_overflow_a_box = layout_box_for_node(
        &flex_overflow_layout, flex_overflow_a);
    const LayoutNodeBox *flex_overflow_b_box = layout_box_for_node(
        &flex_overflow_layout, flex_overflow_b);
    CHECK(flex_overflow_a_box != NULL && flex_overflow_b_box != NULL
          && flex_overflow_a_box->width == 50
          && flex_overflow_b_box->x == flex_overflow_a_box->x + 50);
    layout_destroy(&flex_overflow_layout);
    stylesheet_destroy(&flex_overflow_sheet);
    document_destroy(&flex_overflow_document);
    CHECK(budget.current == 0);

    puts("test: generated content preserves overflow clip ranges");
    static const char generated_clip_page[] =
        "<!doctype html><style>body{margin:0;padding:0}#generated-clip{"
        "display:block;width:8px;height:14px;overflow:hidden;"
        "white-space:nowrap}#generated-clip::before{content:' '}</style>"
        "<body><span id=generated-clip>SEARCH GOV.UK</span></body>";
    PocDocument generated_clip_document;
    Stylesheet generated_clip_sheet;
    LayoutDocument generated_clip_layout;
    CHECK(document_parse(&generated_clip_document, &budget,
                         generated_clip_page,
                         strlen(generated_clip_page), 31)
          && stylesheet_build(&generated_clip_sheet, &budget,
                              &generated_clip_document, 480)
          && layout_build(&generated_clip_layout, &budget,
                          &generated_clip_document, &generated_clip_sheet,
                          NULL, NULL, 480)
          && generated_clip_layout.scroll_width == 480);
    layout_destroy(&generated_clip_layout);
    stylesheet_destroy(&generated_clip_sheet);
    document_destroy(&generated_clip_document);
    CHECK(budget.current == 0);

    puts("test: layout-backed geometry and nested overflow state");
    static const char geometry_page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}.shell{width:240px;"
        "height:90px;overflow:auto;padding:4px;border-radius:20px}"
        ".item{display:block;height:70px}"
        "#first{background:#aa0000}#second{background:#0000aa}"
        "#sized{width:100px;max-width:80px;height:100px;max-height:60px;"
        "padding:10px;border:2px solid;box-sizing:border-box}"
        "#clip-only{width:40px;height:20px;overflow:clip}"
        "#clip-child{height:60px}"
        "#wide-clip{width:50px;overflow:hidden}"
        "#wide-descendant{width:900px;height:10px}"
        "#center-owner{text-align:center}"
        "#center-block{width:100%;height:10px}"
        "#position-host{position:relative;width:100%;height:20px}"
        "#position-affected{width:100%;height:10px}"
        "#position-source{position:absolute;right:0;top:0;width:40px;"
        "height:10px}"
        "#clip-root{position:relative;width:40px;height:40px;overflow:hidden}"
        "#non-containing-clip{height:0;overflow:hidden}"
        "#escaping-positioned{position:absolute;left:0;top:0;width:10px;"
        "height:10px;background:#008000}"
        "#sibling-clip-row{position:relative;height:20px}"
        "#sibling-clip{width:100%;overflow:hidden}"
        "#sibling-positioned{position:absolute;right:0;top:0;width:20px;"
        "height:20px;background:#ff8800;z-index:1}"
        "#sibling-hit{position:absolute;inset:0;width:100%;height:100%;"
        "z-index:10;border:0;background:transparent}"
        "#sibling-mark{position:absolute;left:2px;top:2px;width:4px;"
        "height:4px;background:#00ff00;z-index:20}"
        "</style><body><main id=shell class=shell>"
        "<a id=first class=item href=/rounded>FIRST</a>"
        "<section id=second class=item>SECOND</section>"
        "</main><div id=sized></div><div id=clip-only>"
        "<div id=clip-child>CLIPPED</div></div>"
        "<div id=wide-clip><div id=wide-descendant></div></div>"
        "<div id=center-owner><div id=center-block></div>CENTERED</div>"
        "<div id=position-host><div id=position-affected></div>"
        "<div id=position-source></div></div>"
        "<div id=clip-root><div id=non-containing-clip>"
        "<div id=escaping-positioned></div></div></div>"
        "<div id=sibling-clip-row><div id=sibling-clip>FIELD</div>"
        "<div id=sibling-positioned><input id=sibling-hit type=submit value=''>"
        "<span id=sibling-mark></span></div></div>"
        "<div id=scroll-border style='width:80px;height:60px;padding:0;"
        "border:2px solid;box-sizing:border-box;overflow:auto'>"
        "<div style='width:100px;height:100px;overflow:hidden;background:#123456'></div></div></body>";
    static NavigationSession geometry_navigation;
    CHECK(navigation_init(&geometry_navigation, &budget, 4));
    navigation_enable_scripts(&geometry_navigation, 3 * MIB, 1000);
    uint64_t geometry_generation = navigation_begin(&geometry_navigation);
    CHECK(navigation_commit_html(&geometry_navigation, geometry_generation,
                                 "https://geometry.test/", geometry_page,
                                 strlen(geometry_page), 480, NULL, NULL,
                                 true));
    lxb_dom_node_t *shell = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "shell");
    lxb_dom_node_t *second = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "second");
    lxb_dom_node_t *sized = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "sized");
    lxb_dom_node_t *clip_only = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "clip-only");
    lxb_dom_node_t *center_block = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "center-block");
    lxb_dom_node_t *center_owner = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "center-owner");
    lxb_dom_node_t *position_host = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "position-host");
    lxb_dom_node_t *position_affected = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "position-affected");
    lxb_dom_node_t *position_source = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "position-source");
    lxb_dom_node_t *clip_root = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "clip-root");
    lxb_dom_node_t *non_containing_clip = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "non-containing-clip");
    lxb_dom_node_t *escaping_positioned = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "escaping-positioned");
    lxb_dom_node_t *sibling_clip = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "sibling-clip");
    lxb_dom_node_t *sibling_positioned = find_id(
        lxb_dom_interface_node(geometry_navigation.page.document.html),
        "sibling-positioned");
    const LayoutNodeBox *shell_box = layout_box_for_node(
        &geometry_navigation.page.layout, shell);
    const LayoutNodeBox *second_box = layout_box_for_node(
        &geometry_navigation.page.layout, second);
    const LayoutNodeBox *sized_box = layout_box_for_node(
        &geometry_navigation.page.layout, sized);
    const LayoutNodeBox *clip_only_box = layout_box_for_node(
        &geometry_navigation.page.layout, clip_only);
    const LayoutNodeBox *center_block_box = layout_box_for_node(
        &geometry_navigation.page.layout, center_block);
    const LayoutNodeBox *center_owner_box = layout_box_for_node(
        &geometry_navigation.page.layout, center_owner);
    const LayoutNodeBox *position_host_box = layout_box_for_node(
        &geometry_navigation.page.layout, position_host);
    const LayoutNodeBox *position_affected_box = layout_box_for_node(
        &geometry_navigation.page.layout, position_affected);
    const LayoutNodeBox *position_source_box = layout_box_for_node(
        &geometry_navigation.page.layout, position_source);
    const LayoutNodeBox *clip_root_box = layout_box_for_node(
        &geometry_navigation.page.layout, clip_root);
    const LayoutNodeBox *non_containing_clip_box = layout_box_for_node(
        &geometry_navigation.page.layout, non_containing_clip);
    const LayoutNodeBox *escaping_positioned_box = layout_box_for_node(
        &geometry_navigation.page.layout, escaping_positioned);
    const LayoutNodeBox *sibling_clip_box = layout_box_for_node(
        &geometry_navigation.page.layout, sibling_clip);
    const LayoutNodeBox *sibling_positioned_box = layout_box_for_node(
        &geometry_navigation.page.layout, sibling_positioned);
    bool inherited_root_text_opaque = false;
    for (size_t i = 0; i < geometry_navigation.page.layout.count; i++) {
        const DrawCommand *command = &geometry_navigation.page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->opacity_scale == 256) {
            inherited_root_text_opaque = true;
            break;
        }
    }
    CHECK(center_owner_box != NULL && center_block_box != NULL
          && center_block_box->x == center_owner_box->x
          && center_block_box->width == center_owner_box->client_width);
    CHECK(position_host_box != NULL && position_affected_box != NULL
          && position_affected_box->x == position_host_box->x
          && position_affected_box->width == position_host_box->client_width);
    CHECK(position_source_box != NULL && position_source_box->width == 40
          && position_source_box->x
             == position_host_box->x + position_host_box->client_width - 40);
    CHECK(clip_root_box != NULL && non_containing_clip_box != NULL
          && escaping_positioned_box != NULL
          && escaping_positioned_box->positioned_ancestor_distance == 2);
    bool escapes_intermediate_clip = false;
    bool escapes_containing_clip = false;
    for (size_t i = escaping_positioned_box->command_start;
         i < escaping_positioned_box->command_end; i++) {
        escapes_intermediate_clip |= layout_positioned_command_escapes_clip(
            &geometry_navigation.page.layout, i, non_containing_clip_box);
        escapes_containing_clip |= layout_positioned_command_escapes_clip(
            &geometry_navigation.page.layout, i, clip_root_box);
    }
    CHECK(escapes_intermediate_clip && !escapes_containing_clip);
    bool sibling_escapes_clip = true;
    size_t sibling_command_count = 0;
    CHECK(sibling_clip_box != NULL && sibling_positioned_box != NULL);
    for (size_t i = sibling_positioned_box->command_start;
         i < sibling_positioned_box->command_end; i++) {
        sibling_command_count++;
        sibling_escapes_clip &= layout_positioned_command_escapes_clip(
            &geometry_navigation.page.layout, i, sibling_clip_box);
    }
    CHECK(sibling_command_count != 0 && sibling_escapes_clip);
    LayoutPositionedClipIndex clip_index;
    layout_positioned_clip_index_prepare(
        &geometry_navigation.page.layout, &clip_index);
    CHECK(clip_index.complete && clip_index.count != 0
          && clip_index.count < geometry_navigation.page.layout.node_box_count);
    const LayoutNodeBox *clip_probes[] = {
        non_containing_clip_box, clip_root_box, sibling_clip_box
    };
    for (size_t i = 0; i < geometry_navigation.page.layout.count; i++) {
        for (size_t p = 0; p < sizeof(clip_probes) / sizeof(clip_probes[0]); p++) {
            CHECK(layout_positioned_command_escapes_clip_indexed(
                      &geometry_navigation.page.layout, i, clip_probes[p],
                      &clip_index)
                  == layout_positioned_command_escapes_clip(
                      &geometry_navigation.page.layout, i, clip_probes[p]));
        }
    }
    /* A command's positioned owner is independent of which clipping ancestor
       asks: at most one search per command, not once per command/clip pair. */
    CHECK(clip_index.candidates_visited
          <= clip_index.count * geometry_navigation.page.layout.count);
    LayoutNodeBox interval_boxes[] = {
        {.node = sibling_clip_box->node, .command_start = 0,
         .command_end = 80, .positioned_ancestor_distance = 1},
        {.node = sibling_positioned_box->node, .command_start = 32,
         .command_end = 40, .positioned_ancestor_distance = 1},
    };
    LayoutDocument interval_layout = {.node_boxes = interval_boxes,
        .node_box_count = sizeof(interval_boxes) / sizeof(*interval_boxes)};
    layout_positioned_clip_index_prepare(&interval_layout, &clip_index);
    for (size_t i = 0; i < 120u; i++)
        CHECK(layout_positioned_command_escapes_clip_indexed(
            &interval_layout, i, sibling_clip_box, &clip_index)
            == (i >= 32u && i < 40u));
    CHECK(clip_index.candidates_visited <= 8u);
    /* A new range may resume earlier in the command list. */
    CHECK(layout_positioned_command_escapes_clip_indexed(
        &interval_layout, 33u, sibling_clip_box, &clip_index));
    CHECK(!layout_positioned_command_escapes_clip_indexed(
        &interval_layout, 1u, sibling_clip_box, &clip_index));
    LayoutNodeBox excess_positioned[LAYOUT_POSITIONED_CLIP_INDEX_LIMIT + 1u];
    for (size_t i = 0; i < LAYOUT_POSITIONED_CLIP_INDEX_LIMIT + 1u; i++) {
        excess_positioned[i] = (LayoutNodeBox) {
            .node = sibling_clip_box->node, .command_start = 0,
            .command_end = 4, .positioned_ancestor_distance = 1
        };
    }
    /* The winning disjoint owner is beyond the index cap. A partial index
       would incorrectly clip it; overflow must preserve exhaustive lookup. */
    excess_positioned[LAYOUT_POSITIONED_CLIP_INDEX_LIMIT] = (LayoutNodeBox) {
        .node = sibling_positioned_box->node, .command_start = 0,
        .command_end = 1, .positioned_ancestor_distance = 1
    };
    LayoutDocument excess_layout = {
        .node_boxes = excess_positioned,
        .node_box_count = LAYOUT_POSITIONED_CLIP_INDEX_LIMIT + 1u
    };
    layout_positioned_clip_index_prepare(&excess_layout, &clip_index);
    CHECK(!clip_index.complete
          && layout_positioned_command_escapes_clip_indexed(
              &excess_layout, 0, sibling_clip_box, &clip_index));
    size_t exhaustive_visits = clip_index.candidates_visited;
    for (size_t p = 0; p < sizeof(clip_probes) / sizeof(clip_probes[0]); p++) {
        CHECK(layout_positioned_command_escapes_clip_indexed(
                  &excess_layout, 0, clip_probes[p], &clip_index)
              == layout_positioned_command_escapes_clip(
                  &excess_layout, 0, clip_probes[p]));
    }
    CHECK(clip_index.candidates_visited == exhaustive_visits);
    excess_layout.node_box_count--;
    layout_positioned_clip_index_prepare(&excess_layout, &clip_index);
    CHECK(clip_index.complete
          && clip_index.count == LAYOUT_POSITIONED_CLIP_INDEX_LIMIT
          && !layout_positioned_command_escapes_clip_indexed(
              &excess_layout, 0, sibling_clip_box, &clip_index));
    excess_layout.node_box_count++;
    CHECK(layout_positioned_command_escapes_clip_indexed(
        &excess_layout, 0, sibling_clip_box, &clip_index));
    /* The last partial group must be covered without walking hundreds of
       ordinary boxes in the gap. Compare both outcomes to a full scan. */
    const size_t tail_count = 2601u;
    LayoutNodeBox *tail_boxes = budget_calloc(&budget, tail_count, sizeof(*tail_boxes));
    CHECK(tail_boxes != NULL);
    for (size_t i = 0; i < LAYOUT_POSITIONED_CLIP_INDEX_LIMIT + 1u; i++) {
        tail_boxes[i] = (LayoutNodeBox) {.node = sibling_clip_box->node,
            .command_start = 0, .command_end = 4, .positioned_ancestor_distance = 1};
    }
    tail_boxes[tail_count - 1u] = excess_positioned[LAYOUT_POSITIONED_CLIP_INDEX_LIMIT];
    LayoutDocument tail_layout = {.node_boxes = tail_boxes, .node_box_count = tail_count};
    layout_positioned_clip_index_prepare(&tail_layout, &clip_index);
    CHECK(!clip_index.complete && clip_index.group_shift == 1u
        && layout_positioned_command_escapes_clip_indexed(
            &tail_layout, 0, sibling_clip_box, &clip_index)
        && layout_positioned_command_escapes_clip(&tail_layout, 0, sibling_clip_box)
        && clip_index.candidates_visited <= LAYOUT_POSITIONED_CLIP_INDEX_LIMIT + 3u);
    tail_boxes[tail_count - 1u].positioned_ancestor_distance = 0;
    layout_positioned_clip_index_prepare(&tail_layout, &clip_index);
    CHECK(!layout_positioned_command_escapes_clip_indexed(
        &tail_layout, 0, sibling_clip_box, &clip_index)
        && !layout_positioned_command_escapes_clip(&tail_layout, 0, sibling_clip_box));
    budget_free(&budget, tail_boxes);
    CHECK(shell_box != NULL && second_box != NULL
          && shell_box->width == 248 && shell_box->height >= 90
          && shell_box->content_height > shell_box->height
          && shell_box->clips_x && shell_box->clips_y
          && shell_box->clip_radius == 20 && sized_box != NULL
          && sized_box->width == 80 && sized_box->height == 60
          && sized_box->client_width == 76
          && sized_box->client_height == 56
          && clip_only_box != NULL && clip_only_box->clips_x
          && clip_only_box->clips_y && clip_only_box->clip_only_x
          && clip_only_box->clip_only_y
          && geometry_navigation.page.layout.scroll_width == 480
          && inherited_root_text_opaque
          && layout_scroll_node(&geometry_navigation.page.layout,
                                clip_only, 0, 999)
          && clip_only_box->scroll_y == 0);
    puts("test: client dimensions use the retained padding box exactly once");
    bool client_probe_ok = script_runtime_evaluate_diagnostic(
        geometry_navigation.page.runtime,
        "(()=>{const e=document.querySelector('#sized');"
        "globalThis.pocSummary=[e.clientWidth,e.clientHeight,"
        "e.scrollHeight,document.firstElementChild===document.documentElement,"
        "document.getElementById('scroll-border').scrollHeight].join(':');})();",
        "<client-box-probe>", &geometry_navigation.page.script_result);
    if (!client_probe_ok || strcmp(geometry_navigation.page.script_result.summary,
                                  "76:56:56:true:100") != 0)
        fprintf(stderr, "client box probe: %s error=%s\n",
            geometry_navigation.page.script_result.summary,
            geometry_navigation.page.script_result.error);
    CHECK(client_probe_ok && strcmp(geometry_navigation.page.script_result.summary,
                                   "76:56:56:true:100") == 0);
    TileCache overflow_cache;
    uint16_t *overflow_frame = budget_malloc(
        &budget, 480u * 272u * sizeof(*overflow_frame));
    CHECK(overflow_frame != NULL
          && tile_cache_init(&overflow_cache, &budget,
                             &geometry_navigation.page.layout, 4)
          && tile_cache_set_frame(&overflow_cache, overflow_frame,
                                  480u * 272u)
          && layout_scroll_node(&geometry_navigation.page.layout, shell, 0, 0)
          && tile_cache_render_frame(&overflow_cache, 0, 480, 272, NULL));
    CHECK(overflow_frame[4u * 480u + 4u]
              == test_rgb565(geometry_navigation.page.layout.page_background)
          && overflow_frame[20u * 480u + 20u]
              == test_rgb565(0xaa0000)
          && layout_link_at(&geometry_navigation.page.layout, 4, 4) == NULL
          && layout_link_at(&geometry_navigation.page.layout, 20, 20)
              != NULL);
    /* Nothing is scrolled: the overflow stream is baked into tiles, so a
       repeated frame rasterizes none of it directly. Scrolling the shell
       below returns it to the per-frame path. */
    size_t direct_unscrolled = overflow_cache.overflow_direct_commands;
    CHECK(tile_cache_render_frame(&overflow_cache, 0, 480, 272, NULL)
          && overflow_cache.overflow_direct_commands == direct_unscrolled
          && overflow_cache.overflow_tile_commands > 0
          && overflow_cache.overflow_prepare_skips > 0);
    int sibling_scroll = sibling_positioned_box->y;
    int maximum_document_scroll = geometry_navigation.page.layout.height - 272;
    if (maximum_document_scroll < 0) maximum_document_scroll = 0;
    if (sibling_scroll > maximum_document_scroll) {
        sibling_scroll = maximum_document_scroll;
    }
    if (sibling_scroll < 0) sibling_scroll = 0;
    int sibling_sample_x = sibling_positioned_box->x + 2;
    int sibling_sample_y = sibling_positioned_box->y - sibling_scroll + 2;
    CHECK(sibling_sample_x >= 0 && sibling_sample_x < 480
          && sibling_sample_y >= 0 && sibling_sample_y < 272
          && tile_cache_render_frame(
              &overflow_cache, sibling_scroll, 480, 272, NULL)
          && overflow_frame[(size_t) sibling_sample_y * 480u
                            + (size_t) sibling_sample_x]
             == test_rgb565(0x00ff00)
          && overflow_frame[(size_t) (sibling_sample_y + 8) * 480u
                            + (size_t) (sibling_sample_x + 8)]
             == test_rgb565(0xff8800)
          && tile_cache_render_frame(&overflow_cache, 0, 480, 272, NULL));
    uint16_t overflow_before = overflow_frame[70u * 480u + 20u];
    int nested_maximum = shell_box->content_height - shell_box->height;
    CHECK(layout_scroll_node(&geometry_navigation.page.layout, shell, 0,
                             nested_maximum)
          && tile_cache_render_frame(&overflow_cache, 0, 480, 272, NULL));
    uint16_t overflow_after = overflow_frame[70u * 480u + 20u];
    CHECK(overflow_before == test_rgb565(0xaa0000)
          && overflow_after == test_rgb565(0x0000aa)
          && overflow_cache.overflow_cache_builds == 1
          && overflow_cache.overflow_cache_fallbacks == 0
          && overflow_cache.overflow_cache_bytes > 0
          && overflow_cache.overflow_cache_bytes
             <= TILEFINCH_OVERFLOW_CACHE_BYTES
          && overflow_cache.overflow_direct_commands > 0);
    puts("test: overflow geometry acceleration has an exact OOM fallback");
    TileCache overflow_fallback_cache;
    uint16_t *overflow_fallback_frame = budget_malloc(
        &budget, 480u * 272u * sizeof(*overflow_fallback_frame));
    CHECK(overflow_fallback_frame != NULL
          && tile_cache_init(&overflow_fallback_cache, &budget,
                             &geometry_navigation.page.layout, 4)
          && tile_cache_set_frame(&overflow_fallback_cache,
                                  overflow_fallback_frame, 480u * 272u));
    budget_inject_failure_after(&budget, 0);
    CHECK(tile_cache_render_frame(&overflow_fallback_cache, 0, 480, 272,
                                  NULL)
          && overflow_fallback_cache.overflow_cache_builds == 0
          && overflow_fallback_cache.overflow_cache_fallbacks == 1
          && overflow_fallback_cache.overflow_direct_commands > 0
          && memcmp(overflow_fallback_frame, overflow_frame,
                    480u * 272u * sizeof(*overflow_frame)) == 0);
    budget_clear_failure_injection(&budget);
    /* Stationary boxes must not affect fallback origins; scrolled ancestors
       still must. Compare both paths as nested scroll offsets change and
       return to zero, rather than checking only the final offset. */
    const int fallback_offsets[] = {0, nested_maximum / 2, nested_maximum, 0};
    for (size_t i = 0; i < sizeof(fallback_offsets) / sizeof(fallback_offsets[0]); i++) {
        CHECK(layout_scroll_node(&geometry_navigation.page.layout, shell, 0,
                                  fallback_offsets[i])
            && tile_cache_render_frame(&overflow_cache, 0, 480, 272, NULL)
            && tile_cache_render_frame(&overflow_fallback_cache, 0, 480, 272, NULL)
            && memcmp(overflow_fallback_frame, overflow_frame,
                      480u * 272u * sizeof(*overflow_frame)) == 0);
    }
    /* Once a box is scrolled the tiles hold none of the clipped content,
       so a further scroll step re-rasterizes no tile; only going back to
       no scroll at all (the stream bakes into tiles again) does. */
    puts("test: a further nested scroll step keeps every tile");
    TileCache step_cache;
    uint16_t *step_frame = budget_malloc(
        &budget, 480u * 272u * sizeof(*step_frame));
    CHECK(step_frame != NULL
          && tile_cache_init(&step_cache, &budget,
                             &geometry_navigation.page.layout, 24)
          && tile_cache_set_frame(&step_cache, step_frame, 480u * 272u)
          && layout_scroll_node(&geometry_navigation.page.layout, shell, 0,
                                nested_maximum / 3)
          && tile_cache_render_frame(&step_cache, 0, 480, 272, NULL)
          && tile_cache_render_frame(&step_cache, 0, 480, 272, NULL));
    size_t rasterized_scrolled = step_cache.rasterized;
    CHECK(layout_scroll_node(&geometry_navigation.page.layout, shell, 0,
                             nested_maximum * 2 / 3)
          && tile_cache_render_frame(&step_cache, 0, 480, 272, NULL)
          && tile_cache_render_frame(&overflow_fallback_cache, 0, 480, 272,
                                     NULL));
    if (step_cache.rasterized != rasterized_scrolled)
        fprintf(stderr, "nested scroll step: rasterized %zu -> %zu\n",
                rasterized_scrolled, step_cache.rasterized);
    CHECK(step_cache.rasterized == rasterized_scrolled
          && memcmp(overflow_fallback_frame, step_frame,
                    480u * 272u * sizeof(*step_frame)) == 0);
    CHECK(layout_scroll_node(&geometry_navigation.page.layout, shell, 0, 0)
          && tile_cache_render_frame(&step_cache, 0, 480, 272, NULL)
          && tile_cache_render_frame(&overflow_fallback_cache, 0, 480, 272,
                                     NULL)
          && step_cache.rasterized > rasterized_scrolled
          && memcmp(overflow_fallback_frame, step_frame,
                    480u * 272u * sizeof(*step_frame)) == 0);
    tile_cache_destroy(&step_cache);
    budget_free(&budget, step_frame);
    tile_cache_destroy(&overflow_fallback_cache);
    budget_free(&budget, overflow_fallback_frame);
    tile_cache_destroy(&overflow_cache);
    budget_free(&budget, overflow_frame);
    puts("test: overflow accelerator obeys its persistent byte cap");
    /* Past the largest allowance on node boxes alone (12 bytes each). */
    const size_t oversized_node_box_count =
        TILEFINCH_OVERFLOW_CACHE_MAX_BYTES / (3u * sizeof(uint32_t)) + 1024u;
    LayoutNodeBox *oversized_node_boxes = budget_calloc(
        &budget, oversized_node_box_count, sizeof(*oversized_node_boxes));
    uint8_t oversized_overflow_flags[2] = {
        LAYOUT_COMMAND_OVERFLOW, LAYOUT_COMMAND_OVERFLOW};
    DrawCommand oversized_overflow_command = {
        .x = 0, .y = 0, .width = 16, .height = 16,
        .color = 0x00aa00, .opacity_scale = 256,
        .type = DRAW_FILL_RECT
    };
    DrawCommand oversized_overflow_commands[2] = {
        oversized_overflow_command, oversized_overflow_command};
    oversized_overflow_commands[0].color = 0xaa0000;
    CHECK(oversized_node_boxes != NULL);
    /* More clip origins than the frame-local hint retains must recompute
       exactly on eviction, without allocating a larger fallback table. */
    for (size_t i = 0; i < 65u; i++) {
        int x = (int) (i % 3u), y = (int) (i % 2u);
        oversized_node_boxes[i] = (LayoutNodeBox) {
            .x = x, .y = y, .width = 16 - x, .height = 16 - y,
            .client_width = 16 - x, .client_height = 16 - y,
            .clips_x = true, .clips_y = true,
            .scroll_command_start = 0, .scroll_command_end = 2
        };
    }
    oversized_node_boxes[oversized_node_box_count - 1u] = (LayoutNodeBox) {
        .x = 3, .y = 2, .width = 13, .height = 14,
        .client_width = 13, .client_height = 14,
        .clips_x = true, .clips_y = true,
        .scroll_command_start = 0, .scroll_command_end = 2
    };
    LayoutDocument oversized_overflow_layout = {
        .budget = &budget,
        .commands = oversized_overflow_commands,
        .count = 2,
        .width = 16,
        .scroll_width = 16,
        .height = 16,
        .page_background = 0xffffff,
        .node_boxes = oversized_node_boxes,
        .node_box_count = oversized_node_box_count,
        .command_flags = oversized_overflow_flags
    };
    TileCache oversized_overflow_cache;
    uint16_t *oversized_overflow_frame = budget_malloc(
        &budget, 16u * 16u * sizeof(*oversized_overflow_frame));
    CHECK(oversized_overflow_frame != NULL
          && tile_cache_init(&oversized_overflow_cache, &budget,
                             &oversized_overflow_layout, 1)
          && tile_cache_set_frame(&oversized_overflow_cache,
                                  oversized_overflow_frame, 16u * 16u)
          && tile_cache_render_frame(&oversized_overflow_cache, 0, 16, 16,
                                     NULL)
          && oversized_overflow_cache.overflow_cache == NULL
          && oversized_overflow_cache.overflow_cache_bytes == 0
          && oversized_overflow_cache.overflow_cache_builds == 0
          && oversized_overflow_cache.overflow_cache_fallbacks == 1
          && oversized_overflow_cache.overflow_direct_commands == 2
          && oversized_overflow_frame[0] == test_rgb565(0xffffff)
          && oversized_overflow_frame[16u + 1u] == test_rgb565(0xffffff)
          && oversized_overflow_frame[16u + 3u] == test_rgb565(0xffffff)
          && oversized_overflow_frame[32u + 2u] == test_rgb565(0xffffff)
          && oversized_overflow_frame[32u + 3u] == test_rgb565(0x00aa00));
    tile_cache_destroy(&oversized_overflow_cache);
    budget_free(&budget, oversized_overflow_frame);
    budget_free(&budget, oversized_node_boxes);
    CHECK(layout_scroll_node(&geometry_navigation.page.layout, shell, 0, 0));
    static const char geometry_probe[] =
        "(()=>{const shell=document.querySelector('#shell'),"
        "second=document.querySelector('#second'),before=second."
        "getBoundingClientRect().top;shell.scrollTop=999;const after=second."
        "getBoundingClientRect().top;globalThis.pocSummary=[shell.clientWidth,"
        "shell.clientHeight,shell.scrollHeight,shell.scrollTop,before-after]"
        ".join(':');})();";
    size_t geometry_queries_before =
        geometry_navigation.page.script_result.geometry_queries;
    size_t geometry_fast_paths_before =
        geometry_navigation.page.script_result.geometry_retained_fast_paths;
    CHECK(script_runtime_evaluate_diagnostic(
        geometry_navigation.page.runtime, geometry_probe,
        "<geometry-probe>", &geometry_navigation.page.script_result));
    int client_width = 0, client_height = 0, scroll_height = 0;
    int scroll_top = 0, displacement = 0;
    int geometry_fields = sscanf(
        geometry_navigation.page.script_result.summary,
        "%d:%d:%d:%d:%d", &client_width, &client_height,
        &scroll_height, &scroll_top, &displacement);
    if (geometry_fields != 5
        || client_width != shell_box->width
        || client_height != shell_box->height
        || scroll_height != shell_box->content_height
        || scroll_top != shell_box->content_height - shell_box->height
        || displacement != scroll_top) {
        fprintf(stderr, "overflow geometry summary=\"%s\" parsed=%d "
                "expected=%d:%d:%d:%d:%d\n",
                geometry_navigation.page.script_result.summary,
                geometry_fields, shell_box->width, shell_box->height,
                shell_box->content_height,
                shell_box->content_height - shell_box->height,
                shell_box->content_height - shell_box->height);
    }
    CHECK(geometry_fields == 5
          && client_width == shell_box->width
          && client_height == shell_box->height
          && scroll_height == shell_box->content_height
          && scroll_top == shell_box->content_height - shell_box->height
          && displacement == scroll_top
          && geometry_navigation.page.script_result.geometry_queries
                 >= geometry_queries_before + 2
          && geometry_navigation.page.script_result
                 .geometry_retained_fast_paths
                 >= geometry_fast_paths_before + 2);
    navigation_destroy(&geometry_navigation);
    CHECK(budget.current == 0);

    puts("test: deferred capture-free function table semantics");
    static const char deferred_function_page[] =
        "<!doctype html><body><script>(()=>{"
        "function fill(source,key,table){"
        "table[key(source.a)]=function plus(value){return value+1};"
        "table[key(source.b)]=function times(value){return value*2};}"
        "const source={a:7,b:9},key=value=>value,observed={};"
        "fill(source,key,observed);const first=observed[7];"
        "const descriptor=Object.getOwnPropertyDescriptor(observed,'7');"
        "if(typeof first!=='function'||first!==observed[7]||"
        "descriptor.value!==first||first.name!=='plus'||first.length!==1||"
        "first(4)!==5||observed[9](4)!==8)throw new Error('observed table');"
        "const direct={};fill(source,key,direct);"
        "if(direct[7](10)!==11||direct[9](10)!==20)"
        "throw new Error('direct table');"
        "globalThis.pocSummary='deferred:ok';})();</script></body>";
    PocDocument deferred_function_document;
    ScriptResult deferred_function_result;
    CHECK(document_parse(&deferred_function_document, &budget,
                         deferred_function_page,
                         strlen(deferred_function_page), 16));
    CHECK(scripts_run_document(&deferred_function_document, &budget,
                               4 * MIB, 1000,
                               &deferred_function_result));
    CHECK(deferred_function_result.success &&
          strcmp(deferred_function_result.summary, "deferred:ok") == 0);
    document_destroy(&deferred_function_document);
    CHECK(budget.current == 0);

    puts("test: cached integer object literal semantics");
    static const char object_literal_page[] =
        "<!doctype html><body><script>(()=>{"
        "function make(){return {a:1000,b:-2000,c:3000,d:4000,e:5000,"
        "f:6000,g:7000,h:8000,i:9000,j:10000,k:11000,l:12000}}"
        "function mixed(){return {a:true,b:false,c:null,d:undefined,"
        "e:1.5,f:-1,g:0,h:7,i:40000}}"
        "const first=make(),second=make();"
        "if(first===second||first.a!==1000||first.b!==-2000||"
        "Object.keys(first).join(',')!=='a,b,c,d,e,f,g,h,i,j,k,l'||"
        "Object.getOwnPropertyDescriptor(first,'h').writable!==true)"
        "throw new Error('literal layout');"
        "first.a=77;if(second.a!==1000)throw new Error('literal alias');"
        "const mixedA=mixed(),mixedB=mixed();mixedA.a=false;"
        "if(mixedA===mixedB||mixedB.a!==true||mixedB.b!==false||"
        "mixedB.c!==null||mixedB.d!==undefined||mixedB.e!==1.5||"
        "mixedB.f!==-1||mixedB.i!==40000)throw new Error('mixed literal');"
        "let sum=0;for(let n=0;n<1000;n++)sum+=make().l;"
        "const duplicate={a:1,b:2,c:3,d:4,e:5,f:6,g:7,h:8,a:9};"
        "if(sum!==12000000||duplicate.a!==9||"
        "Object.keys(duplicate).join(',')!=='a,b,c,d,e,f,g,h')"
        "throw new Error('literal values');"
        "globalThis.pocSummary='literal:ok';})();</script></body>";
    PocDocument object_literal_document;
    ScriptResult object_literal_result;
    CHECK(document_parse(&object_literal_document, &budget,
                         object_literal_page,
                         strlen(object_literal_page), 16));
    CHECK(scripts_run_document(&object_literal_document, &budget,
                               4 * MIB, 1000,
                               &object_literal_result));
    CHECK(object_literal_result.success &&
          strcmp(object_literal_result.summary, "literal:ok") == 0);
    document_destroy(&object_literal_document);
    CHECK(budget.current == 0);

    puts("test: cached named-function object literal semantics");
    static const char named_function_literal_page[] =
        "<!doctype html><body><script>(()=>{"
        "function make(){return {add:(a,b)=>a+b,sub:(a,b)=>a-b,"
        "mul:(a,b)=>a*b,xor:(a,b)=>a^b,and:(a,b)=>a&b,or:(a,b)=>a|b,"
        "lt:(a,b)=>a<b,gt:(a,b)=>a>b,eq:(a,b)=>a===b,inc:a=>a+1}}"
        "const first=make(),second=make();"
        "if(first===second||first.add(4,5)!==9||first.mul(6,7)!==42||"
        "first.xor(10,3)!==9||first.lt(1,2)!==true||first.eq(3,3)!==true)"
        "throw Error('direct calls');"
        "const observed=first.add;"
        "const descriptor=Object.getOwnPropertyDescriptor(first,'add');"
        "if(typeof observed!=='function'||observed!==first.add||"
        "descriptor.value!==observed||observed.name!=='add'||"
        "observed.length!==2||observed(8,9)!==17)"
        "throw Error('materialization');"
        "first.sub=17;if(typeof second.sub!=='function'||second.sub(9,4)!==5)"
        "throw Error('fresh storage');"
        "if(Object.keys(second).join(',')!=="
        "'add,sub,mul,xor,and,or,lt,gt,eq,inc')throw Error('order');"
        "for(let i=0;i<1000;i++)if(make().inc(i)!==i+1)"
        "throw Error('repeat');"
        "globalThis.pocSummary='named-literal:ok';})();</script></body>";
    PocDocument named_function_literal_document;
    ScriptResult named_function_literal_result;
    CHECK(document_parse(&named_function_literal_document, &budget,
                         named_function_literal_page,
                         strlen(named_function_literal_page), 16));
    CHECK(scripts_run_document(&named_function_literal_document, &budget,
                               4 * MIB, 1000,
                               &named_function_literal_result));
    CHECK(named_function_literal_result.success &&
          strcmp(named_function_literal_result.summary,
                 "named-literal:ok") == 0);
    document_destroy(&named_function_literal_document);
    CHECK(budget.current == 0);

    puts("test: cached primitive string switch semantics");
    static const char string_switch_page[] =
        "<!doctype html><body><script>(()=>{"
        "function dispatch(value){switch(value){"
        "case '0':return 3;case '1':return 5;case '2':return 7;"
        "case '3':return 11;case '4':return 13;case '5':return 17;"
        "default:return 19}}"
        "let sum=0;for(let i=0;i<100000;i++){"
        "const value=String.fromCharCode(48+i%8);sum+=dispatch(value)}"
        "if(sum!==1175000||dispatch(1)!==19||dispatch('1')!==5)"
        "throw Error('string switch');"
        "globalThis.pocSummary='string-switch:ok';})();</script></body>";
    PocDocument string_switch_document;
    ScriptResult string_switch_result;
    CHECK(document_parse(&string_switch_document, &budget,
                         string_switch_page,
                         strlen(string_switch_page), 16));
    bool switch_ran = scripts_run_document(&string_switch_document, &budget,
                               4 * MIB, 1000,
                               &string_switch_result);
    if (!switch_ran) {
        fprintf(stderr, "switch error=%s\n", string_switch_result.error);
    }
    CHECK(switch_ran);
    CHECK(string_switch_result.success &&
          strcmp(string_switch_result.summary,
                 "string-switch:ok") == 0);
    document_destroy(&string_switch_document);
    CHECK(budget.current == 0);

    puts("test: portable integer region guards and fallback semantics");
    static const char portable_region_page[] =
        "<!doctype html><body><script>(()=>{"
        "function mix(a,b){let x=(a^85)+b;if(x<0)x=-x;"
        "if((a&1)===0)x=x*3+7;else x=(x<<1)-5;return x>>>1}"
        "function sum(a,b){let x=a+b;return x}"
        "function neg(a){let x=-a;return x}"
        "function product(a,b){let x=a*b;return x}"
        "function unsigned(a,b){let x=a>>>b;return x}"
        "function compare(a,b){let strict=a===b;if(strict)return 7;"
        "if(a==b)return 9;return 11}"
        "let total=0;for(let i=0;i<300;i++){"
        "total+=mix(10,3)+mix(11,3)+mix(-10,3);sum(i,1);"
        "neg(i+1);product(i+1,2);unsigned(i,1);"
        "compare(i,i)}"
        "if(total!==114600||mix(10,3)!==150||mix(11,3)!==94||"
        "mix(-10,3)!==138)throw Error('portable values');"
        "if(sum(2147483647,1)!==2147483648||sum('PSP',1)!=='PSP1'||"
        "sum(true,1)!==2)throw Error('portable guard');"
        "if(!Object.is(neg(0),-0)||!Object.is(product(0,-1),-0)||"
        "unsigned(-1,0)!==4294967295)throw Error('portable number edge');"
        "if(compare(true,true)!==7||compare(true,1)!==9||"
        "compare(false,1)!==11)throw Error('portable equality');"
        "globalThis.pocSummary='portable-region:ok';})();</script></body>";
    PocDocument portable_region_document;
    ScriptResult portable_region_result;
    CHECK(document_parse(&portable_region_document, &budget,
                         portable_region_page,
                         strlen(portable_region_page), 16));
    CHECK(scripts_run_document(&portable_region_document, &budget,
                               4 * MIB, 1000,
                               &portable_region_result));
    CHECK(portable_region_result.success &&
          strcmp(portable_region_result.summary,
                 "portable-region:ok") == 0);
    document_destroy(&portable_region_document);
    CHECK(budget.current == 0);

    puts("test: portable integer loop differential semantics");
    static const char portable_loop_page[] =
        "<!doctype html><body><script>(()=>{"
        "function loop(n,seed){let x=seed;for(let i=0;i<n;i++){"
        "if((i&1)===0)x=x^i;else x=x+i}return x}"
        "const inputs=[[0,7],[1,7],[7,19],[31,12345]];"
        "const expected=inputs.map(pair=>loop(pair[0],pair[1]));"
        "for(let warm=0;warm<160;warm++)loop(24,warm&31);"
        "for(let i=0;i<inputs.length;i++){const pair=inputs[i];"
        "if(loop(pair[0],pair[1])!==expected[i])throw Error('loop diff')}"
        "if(loop(2,2147483647)!==2147483648)"
        "throw Error('loop overflow fallback');"
        "globalThis.pocSummary='portable-loop:ok';})();"
        "</script></body>";
    PocDocument portable_loop_document;
    ScriptResult portable_loop_result;
    CHECK(document_parse(&portable_loop_document, &budget,
                         portable_loop_page,
                         strlen(portable_loop_page), 16));
    CHECK(scripts_run_document(&portable_loop_document, &budget,
                               4 * MIB, 1000,
                               &portable_loop_result));
    if (!portable_loop_result.success ||
        strcmp(portable_loop_result.summary, "portable-loop:ok") != 0) {
        fprintf(stderr, "portable loop failed: error=%s summary=%s\n",
                portable_loop_result.error,
                portable_loop_result.summary);
    }
    CHECK(portable_loop_result.success &&
          strcmp(portable_loop_result.summary,
                 "portable-loop:ok") == 0);
    document_destroy(&portable_loop_document);
    CHECK(budget.current == 0);

    puts("test: portable integer loop preserves watchdog interrupts");
    static const char portable_loop_timeout_page[] =
        "<!doctype html><body><script>(()=>{"
        "function spin(n){let i=0;while(i<n)i++;return i}"
        "for(let warm=0;warm<80;warm++)spin(8);"
        "spin(2147483647);"
        "globalThis.pocSummary='watchdog-missed';})();"
        "</script></body>";
    PocDocument portable_loop_timeout_document;
    ScriptResult portable_loop_timeout_result;
    CHECK(document_parse(&portable_loop_timeout_document, &budget,
                         portable_loop_timeout_page,
                         strlen(portable_loop_timeout_page), 16));
    CHECK(!scripts_run_document(&portable_loop_timeout_document, &budget,
                                4 * MIB, 20,
                                &portable_loop_timeout_result));
    CHECK(portable_loop_timeout_result.interrupted &&
          strstr(portable_loop_timeout_result.error,
                 "interrupted") != NULL);
    document_destroy(&portable_loop_timeout_document);
    CHECK(budget.current == 0);

    puts("test: portable dense and typed array differential semantics");
    static const char portable_array_page[] =
        "<!doctype html><body><script>(()=>{"
        "function checksum(a,n){let x=0;for(let i=0;i<n;i++)"
        "x=(x+a[i])|0;return x}"
        "function mutate(a,n,seed){for(let i=0;i<n;i++)"
        "a[i]=(a[i]+seed+i)&255;return a[0]+a[n-1]}"
        "function writeOne(a,v){a[0]=v;return a[0]}"
        "function lateGuard(a,v){a[0]=a[0]+1;return v+1}"
        "function lateBounds(a){a[0]=a[0]+1;a[99]=5;return a[0]}"
        "const dense=[3,5,7,11,13,17,19,23];"
        "const bytes=new Uint8Array(dense);"
        "for(let warm=0;warm<100;warm++){checksum(dense,8);"
        "checksum(bytes,8)}"
        "if(checksum(dense,8)!==98||checksum(bytes,8)!==98)"
        "throw Error('array read');"
        "for(let warm=0;warm<100;warm++){const a=[1,2,3,4];"
        "mutate(a,4,warm&3)}"
        "const changed=[250,2,3,4];"
        "if(mutate(changed,4,10)!==21||changed.join(',')!=="
        "'4,13,15,17')throw Error('array write');"
        "const u8=new Uint8Array([250]);"
        "for(let warm=0;warm<100;warm++)writeOne(u8,warm&255);"
        "if(writeOne(u8,260)!==4||u8[0]!==4)throw Error('u8 write');"
        "const i8=new Int8Array([0]);"
        "if(writeOne(i8,128)!==-128||i8[0]!==-128)"
        "throw Error('i8 write');"
        "const clamped=new Uint8ClampedArray([0]);"
        "if(writeOne(clamped,300)!==255||clamped[0]!==255)"
        "throw Error('clamped write');"
        "const rollback=[10];"
        "for(let warm=0;warm<100;warm++)lateGuard([1],warm);"
        "if(lateGuard(rollback,'x')!=='x1'||rollback[0]!==11)"
        "throw Error('late type guard');"
        "const large=new Array(100).fill(1);"
        "for(let warm=0;warm<100;warm++)lateBounds(large);"
        "const short=[10];"
        "if(lateBounds(short)!==11||short[0]!==11||short[99]!==5||"
        "short.length!==100)throw Error('late bounds guard');"
        "const upper=new Uint32Array([4294967295]);"
        "if(checksum(upper,1)!==-1)throw Error('uint32 fallback');"
        "globalThis.pocSummary='portable-array:ok';})();"
        "</script></body>";
    PocDocument portable_array_document;
    ScriptResult portable_array_result;
    CHECK(document_parse(&portable_array_document, &budget,
                         portable_array_page,
                         strlen(portable_array_page), 16));
    CHECK(scripts_run_document(&portable_array_document, &budget,
                               4 * MIB, 1000,
                               &portable_array_result));
    if (!portable_array_result.success) {
        fprintf(stderr, "portable array failed: %s\n",
                portable_array_result.error);
    }
    CHECK(portable_array_result.success &&
          strcmp(portable_array_result.summary,
                 "portable-array:ok") == 0);
    document_destroy(&portable_array_document);
    CHECK(budget.current == 0);

    puts("test: decoder memoization invalidation semantics");
    static const char decoder_cache_page[] =
        "<!doctype html><body><script>(()=>{"
        "const data=['alpha','beta','gamma'];"
        "function E(){return data}"
        "function D(V,m,C,L){return V=V-1,C=E(),L=C[V],L}"
        "for(let i=0;i<1000;i++)if(D(1)!=='alpha')throw Error('warm');"
        "data[0]='changed';if(D(1)!=='changed')throw Error('set');"
        "data.splice(1,1,'spliced');if(D(2)!=='spliced')throw Error('splice');"
        "data.copyWithin(0,1,2);if(D(1)!=='spliced')throw Error('copy');"
        "data.push('tail');if(D(4)!=='tail')throw Error('push');"
        "globalThis.pocSummary='decoder-cache:ok';})();</script></body>";
    PocDocument decoder_cache_document;
    ScriptResult decoder_cache_result;
    CHECK(document_parse(&decoder_cache_document, &budget,
                         decoder_cache_page,
                         strlen(decoder_cache_page), 16));
    CHECK(scripts_run_document(&decoder_cache_document, &budget,
                               4 * MIB, 1000,
                               &decoder_cache_result));
    CHECK(decoder_cache_result.success &&
          strcmp(decoder_cache_result.summary, "decoder-cache:ok") == 0);
    document_destroy(&decoder_cache_document);
    CHECK(budget.current == 0);
