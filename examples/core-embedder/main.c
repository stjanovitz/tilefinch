#include "tilefinch/browser_engine.h"
#include "tilefinch/fetch.h"
#include "tilefinch/platform.h"

#include <stdio.h>
#include <string.h>

enum {
    WIDTH = 800, HEIGHT = 480,
    INPUT_X = 752, INPUT_Y = 408,
    STATUS_X = 16, STATUS_Y = 36,
    TILE_CAPACITY = 40,
    MAX_HTML_BYTES = 64 * 1024,
    CONTENT_BYTES = 16 * 1024 * 1024
};
static const char demo_url[] = "https://embedder.test/";

typedef struct {
    unsigned frames;
    uint16_t sampled_status;
    const char *snapshot_path;
} FrameSink;

/* Presentation consumes a borrowed frame synchronously. A host with async
   scanout has to copy or own its buffer; don't keep this pointer. */
static bool present(void *context, const uint16_t *pixels, size_t width,
                    size_t height, size_t stride)
{
    FrameSink *sink = context;
    if (pixels == NULL || width != WIDTH || height != HEIGHT
        || stride != WIDTH) return false;
    /* Probe authored background in every visible tile before and after
       scrolling, including the partial tile beyond both PSP dimensions. */
    static const unsigned probe_x[] = {64, 192, 320, 448, 576, 704, 785};
    static const unsigned probe_y[] = {8, 88, 216, 344, 472};
    for (size_t y = 0; y < sizeof(probe_y) / sizeof(*probe_y); y++)
        for (size_t x = 0; x < sizeof(probe_x) / sizeof(*probe_x); x++)
            if (pixels[probe_y[y] * stride + probe_x[x]] != 0x10c6u)
                return false;
    if (sink->snapshot_path != NULL
        && !render_write_frame_ppm(sink->snapshot_path, pixels, width * height,
                                  (int) width, (int) height)) return false;
    sink->sampled_status = pixels[STATUS_Y * stride + STATUS_X];
    sink->frames++;
    return true;
}

static bool render_and_present(BrowserEngine *engine)
{
    for (unsigned step = 0; step < 128; step++) {
        BrowserRenderJobStatus status =
            browser_engine_render_frame_bounded(engine, 4000, 8);
        if (status == BROWSER_RENDER_JOB_PENDING) continue;
        if (status != BROWSER_RENDER_JOB_COMPLETE) return false;
        size_t count = 0;
        const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
        return pixels != NULL && count == (size_t) WIDTH * HEIGHT
            && tilefinch_platform_present_rgb565(pixels, WIDTH, HEIGHT, WIDTH);
    }
    return false;
}

static bool load_demo_html(BrowserEngine *engine, const char *path,
                           bool from_history)
{
    Budget *budget = browser_engine_budget(engine);
    unsigned char *html = NULL;
    size_t length = 0;
    if (!tilefinch_platform_read_asset(budget, path, MAX_HTML_BYTES,
                                      &html, &length)) return false;
    bool ok = from_history
        ? browser_engine_commit_history_html(engine, demo_url,
                                             (const char *) html, length)
        : browser_engine_commit_html(engine, demo_url, (const char *) html,
                                      length, true);
    budget_free(budget, html);
    return ok;
}

static bool click_toggle(BrowserEngine *engine)
{
    bool activate = false, changed = false;
    return browser_engine_pointer_event(engine, CONTROLLER_POINTER_DOWN,
                INPUT_X, INPUT_Y, &activate, &changed)
        && browser_engine_pointer_event(engine, CONTROLLER_POINTER_UP,
                INPUT_X, INPUT_Y, &activate, &changed)
        && activate && browser_engine_pointer_commit_click(engine)
        && browser_engine_advance_runtime(engine, 16, 8, &changed);
}

static bool cancel_replayed_navigation(BrowserEngine *engine, const char *dir)
{
    char error[256] = {0};
    if (!fetch_trace_replay_begin(dir, error, sizeof(error))) {
        fprintf(stderr, "could not open the offline navigation fixture: %s\n",
                error);
        return false;
    }
    const BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {.maximum_body_bytes = 17, .maximum_body_callbacks = 1,
                      .maximum_time_us = 1000},
            .maximum_parser_body_bytes = 17,
            .maximum_parser_time_us = 1000
        }
    };
    bool pending = browser_engine_begin_navigation_url(
        engine, "https://async-engine.test/page", MAX_HTML_BYTES, 1000, true)
        && browser_engine_pump_navigation(engine, &quota)
            == BROWSER_NAVIGATION_JOB_PENDING;
    browser_engine_cancel_navigation(engine, "embedder cancelled");
    bool cancelled = pending && browser_engine_pump_navigation(engine, &quota)
        == BROWSER_NAVIGATION_JOB_CANCELLED;
    fetch_trace_end();
    return cancelled;
}

int main(int argc, char **argv)
{
    const char *snapshot_path = NULL, *replay_dir = NULL;
    if (argc < 2 || (argc - 2) % 2 != 0) goto usage;
    for (int i = 2; i < argc; i += 2) {
        if (strcmp(argv[i], "--snapshot") == 0 && snapshot_path == NULL)
            snapshot_path = argv[i + 1];
        else if (strcmp(argv[i], "--replay") == 0 && replay_dir == NULL)
            replay_dir = argv[i + 1];
        else goto usage;
    }

    /* This profile is an embedder choice, not an adjustment to PSP limits. */
    const BrowserDeviceProfile profile = {
        .name = "Headless 800x480", .framebuffer_width = WIDTH,
        .framebuffer_height = HEIGHT, .navigation_viewport_width = WIDTH,
        .recommended_memory_limit = CONTENT_BYTES,
        .maximum_tile_capacity = TILE_CAPACITY
    };
    BrowserConfig config;
    browser_config_init(&config, &profile);
    /* Up to 7×5 128px tiles at an unaligned scroll, plus a few ahead. */
    config.tile_capacity = TILE_CAPACITY;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.maximum_document_bytes = MAX_HTML_BYTES;
    FrameSink sink = {0};
    TilefinchPlatformServices services = {.context = &sink, .present_rgb565 = present};
    tilefinch_platform_set_services(&services);
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    if (engine == NULL) {
        fprintf(stderr, "engine creation failed: %s\n", error);
        tilefinch_platform_set_services(NULL);
        return 1;
    }

    const char *failure = NULL;
    Budget *budget = browser_engine_budget(engine);
    BrowserEngineMetrics live = {0}, retired = {0};
#define REQUIRE(condition, message) do { \
    if (!(condition)) { failure = message; goto cleanup; } \
} while (0)
    REQUIRE(load_demo_html(engine, argv[1], false), "load the local fixture");
    REQUIRE(render_and_present(engine), "publish the initial RGB565 frame");
    REQUIRE(browser_engine_scroll_by(engine, HEIGHT)
            && render_and_present(engine) && sink.sampled_status == 0x001fu,
            "scroll to the blue status tile");

    REQUIRE(click_toggle(engine)
            && render_and_present(engine) && sink.sampled_status == 0x07e0u,
            "click the lower-right button and paint the green status tile");

    if (replay_dir != NULL) {
        REQUIRE(cancel_replayed_navigation(engine, replay_dir)
                && render_and_present(engine) && sink.sampled_status == 0x07e0u,
                "cancel a pending navigation without replacing the frame");
    }

    /* Refuse the first allocation of a different document, then prove the
       incumbent surface and scroll remain usable. Never alter the ceiling. */
    static const char replacement[] = "<!doctype html><p>New document</p>";
    budget_inject_failure_after(budget, 0);
    bool admitted = browser_engine_commit_html(engine, "https://embedder.test/next",
                                               replacement,
                                               sizeof(replacement) - 1, true);
    budget_clear_failure_injection(budget);
    REQUIRE(!admitted && render_and_present(engine)
            && sink.sampled_status == 0x07e0u,
            "refuse a candidate allocation and keep the incumbent frame");

    REQUIRE(browser_engine_commit_html(engine, "https://embedder.test/next",
                                       replacement, sizeof(replacement) - 1, true)
            && browser_engine_history_step(engine, false, NULL, NULL)
            && load_demo_html(engine, argv[1], true)
            && render_and_present(engine) && sink.sampled_status == 0x001fu,
            "reload the local Back target at its saved scroll position");
    REQUIRE(click_toggle(engine)
            && render_and_present(engine) && sink.sampled_status == 0x07e0u,
            "click the same button after Back");

    if (snapshot_path != NULL) {
        sink.snapshot_path = snapshot_path;
        REQUIRE(render_and_present(engine), "write the final snapshot");
    }
    REQUIRE(browser_engine_metrics(engine, &live) && live.page_loaded
            && live.framebuffer_bytes == (size_t) WIDTH * HEIGHT * sizeof(uint16_t)
            && live.budget_peak <= live.budget_limit
            && live.allocation_failures > 0,
            "verify surface and budget accounting");
cleanup:
    if (failure != NULL)
        fprintf(stderr, "could not %s: %s\n", failure,
                browser_engine_last_error(engine));
    bool clean = browser_engine_shutdown(engine)
        && browser_engine_metrics(engine, &retired)
        && retired.budget_current == 0 && retired.budget_active_allocations == 0;
    browser_engine_destroy(engine);
    tilefinch_platform_set_services(NULL);
    if (!clean) {
        fprintf(stderr, "the engine did not release its budget\n");
        return 1;
    }
    if (failure != NULL) return 1;
    printf("%dx%d RGB565; %u frames; %zu/%zu bytes peak; "
           "pointer/Back/pressure passed; cancellation %s; zero bytes after shutdown\n",
           WIDTH, HEIGHT, sink.frames, live.budget_peak, live.budget_limit,
           replay_dir == NULL ? "not requested" : "passed");
    return 0;
usage:
    fprintf(stderr, "usage: %s DEMO_HTML [--snapshot FINAL_PPM] "
                    "[--replay ASYNC_TEST_TRACE]\n", argv[0]);
    return 2;
#undef REQUIRE
}
