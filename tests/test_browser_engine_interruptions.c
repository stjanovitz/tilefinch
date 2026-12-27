#include "browser_engine_test_support.h"
#include "tilefinch/psp_ui.h"

/* One owner, immutable incumbent pixels. This exercises the actual chrome
   receiver/compositor, not PSP scheduling or physical scanout timing. */
typedef struct {
    PspUiState ui;
    uint16_t *base, *before, *presented;
    unsigned input, checkpoints, request_checkpoint;
    uint8_t queued_page_inputs;
    bool font_work, script_work, publication, received, handled, visible;
    uint64_t requested_us, acknowledged_us, visible_us, returned_us;
    uint64_t last_us, max_gap_us;
    char gap_phase[48];
} InterruptionProbe;

static uint64_t interruption_retry_clock(void *opaque)
{
    return *(uint64_t *) opaque;
}

static void interruption_sync_focus(BrowserEngine *engine, PspUiState *ui)
{
    NavigationSession *nav = browser_engine_navigation(engine);
    int x = 0, y = 0, w = 0, h = 0;
    bool visible = browser_engine_focus_indicator_rect(engine, &x, &y, &w, &h);
    int scroll = navigation_current(nav)->scroll_y;
    psp_ui_set_focus(ui, visible,
        viewport_css_to_device(&nav->viewport, x),
        viewport_css_to_device(&nav->viewport, y - scroll),
        viewport_css_to_device(&nav->viewport, w),
        viewport_css_to_device(&nav->viewport, h));
}

typedef struct {
    BrowserEngine *engine;
    PspUiState ui;
    const uint16_t *base;
    uint16_t *shown;
    bool feedback, before_handler, visible, menu_visible;
} FocusFeedbackProbe;

static bool focus_feedback_checkpoint(void *opaque, const char *phase, size_t work)
{
    FocusFeedbackProbe *probe = opaque;
    if (strcmp(phase, "page-focus-feedback") != 0 || work == 0) return true;
    NavigationSession *nav = browser_engine_navigation(probe->engine);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    probe->before_handler = test_reader_find_id(root, "changed") == NULL;
    interruption_sync_focus(probe->engine, &probe->ui);
    memcpy(probe->shown, probe->base, 480u * 272u * sizeof(uint16_t));
    psp_ui_composite(&probe->ui, probe->shown, 480, 272, 480);
    probe->visible = probe->ui.has_focus
        && memcmp(probe->base, probe->shown, 480u * 272u * sizeof(uint16_t)) != 0;
    /* Native controls can respond without running another author task at
       this boundary. The focus handler below still runs exactly once. */
    PspUiInput input = { .pressed = PSP_UI_BUTTON_MENU, .analog_x = 128, .analog_y = 128 };
    probe->menu_visible = psp_ui_update_priority(&probe->ui, &input)
        && probe->ui.screen != PSP_UI_SCREEN_PAGE;
    probe->feedback = true;
    return true;
}

static int test_focus_feedback_before_author_work(bool javascript)
{
    static uint16_t base[480u * 272u], shown[480u * 272u];
    static const char html[] =
        "<!doctype html><style>a{display:block;height:40px}"
        "a:focus{padding-top:12px;box-shadow:0 0 0 3px blue}</style>"
        "<body><a id=first href='/one'>First</a>"
        "<a id=second href='/two'>Second</a></body>";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = config.javascript.document_scripts_enabled = javascript;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://focus-feedback.test/page", html, sizeof(html) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    CHECK((nav->page.runtime != NULL) == javascript
        && browser_engine_focus_node(engine, test_reader_find_id(root, "first"))
        && browser_engine_render_frame(engine, NULL));
    if (javascript) CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.getElementById('second').addEventListener('focus',function(){"
        "this.setAttribute('data-count',String(Number(this.getAttribute('data-count')||0)+1));"
        "document.body.insertAdjacentHTML('beforeend','<p id=changed>Changed</p>');});",
        "<focus-feedback-listener>", &nav->page.script_result));
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame != NULL && pixels == 480u * 272u);
    memcpy(base, frame, sizeof(base));
    FocusFeedbackProbe probe = { .engine = engine, .base = base, .shown = shown };
    psp_ui_init(&probe.ui);
    psp_ui_set_page(&probe.ui, "Page", "https://focus-feedback.test/page", true);
    probe.ui.chrome_visible = false;
    TilefinchPlatformServices services = { .context = &probe, .cooperate = focus_feedback_checkpoint };
    tilefinch_platform_set_services(&services);
    bool moved = browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN);
    tilefinch_platform_set_services(NULL);
    CHECK(moved && probe.feedback && probe.before_handler && probe.visible && probe.menu_visible);
    root = lxb_dom_interface_node(nav->page.document.html);
    CHECK((test_reader_find_id(root, "changed") != NULL) == javascript);
    if (javascript) {
        size_t count_length = 0;
        const char *count = document_attribute(test_reader_find_id(root, "second"), "data-count", &count_length);
        CHECK(count != NULL && count_length == 1u && count[0] == '1');
    }
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics) && metrics.budget_current == 0);
    browser_engine_destroy(engine);
    return 0;
}

typedef struct {
    BrowserEngine *engine;
    const uint16_t *frame, *before;
    size_t pixels, preparations;
    bool composing, changed_early, nested_preparation, defer_tiles;
    bool nested_rendered;
} PaintPreparationProbe;

static bool paint_preparation_checkpoint(void *opaque, const char *phase, size_t work)
{
    PaintPreparationProbe *probe = opaque;
    if (strcmp(phase, "render-compose") == 0) {
        probe->composing = work != 0;
    } else if (strcmp(phase, "render-prepare") == 0) {
        probe->preparations++;
        probe->nested_rendered |= browser_engine_render_frame(probe->engine, NULL);
        probe->nested_preparation |= probe->composing;
        probe->changed_early |= memcmp(probe->frame, probe->before,
                                      probe->pixels * sizeof(uint16_t)) != 0;
    } else if (strcmp(phase, "render-input-boundary") == 0) {
        return !probe->defer_tiles;
    }
    return true;
}

static bool style_preparation_checkpoint(void *opaque, const char *phase, size_t work)
{
    size_t *visits = opaque;
    if (strcmp(phase, "style-prepare") == 0) *visits = work;
    return true;
}

static int test_paint_preparation_preserves_incumbent(void)
{
    static uint16_t before[480u * 272u], reference[480u * 272u];
    static char html[32768];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}section{height:230px;overflow:hidden}"
        "p{height:12px;margin:0}aside{position:fixed;top:0;right:0;background:red}"
        "</style><body><aside>Fixed panel</aside><section>");
    for (unsigned i = 0; i < 400u; i++) {
        int n = snprintf(html + used, sizeof(html) - used, "<p>Row %u</p>", i);
        CHECK(n > 0 && (size_t) n < sizeof(html) - used);
        used += (size_t) n;
    }
    used += (size_t) snprintf(html + used, sizeof(html) - used, "</section></body>");
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = config.javascript.document_scripts_enabled = false;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://paint-preparation.test/", html, used, true)
        && browser_engine_render_frame(engine, NULL));
    NavigationSession *nav = browser_engine_navigation(engine);
    size_t style_visits = 0;
    TilefinchPlatformServices style_services = { .context = &style_visits,
                                               .cooperate = style_preparation_checkpoint };
    Stylesheet sheet = {0};
    CHECK(stylesheet_build_context_deferred(&sheet, nav->budget,
        &nav->page.document, &nav->viewport));
    static const char css[] = "body:has(.not-present){color:red}";
    CHECK(stylesheet_add_css(&sheet, css, sizeof(css) - 1u));
    tilefinch_platform_set_services(&style_services);
    ComputedStyle absent = style_for_node(&sheet,
        document_body_node(&nav->page.document), NULL);
    tilefinch_platform_set_services(NULL);
    CHECK(absent.color == 0 && style_visits >= 128u);
    stylesheet_destroy(&sheet);
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame != NULL && pixels == 480u * 272u);
    memcpy(reference, frame, sizeof(reference));
    CHECK(browser_engine_refresh_render_shell(engine));
    frame = browser_engine_framebuffer(engine, &pixels);
    memcpy(before, frame, sizeof(before));
    const TileCache *cache = browser_engine_render_metrics_view(engine);
    size_t rasterized = cache->rasterized;
    CHECK(browser_engine_render_frame_bounded(engine, 8000u, 0u)
              == BROWSER_RENDER_JOB_PENDING
        && browser_engine_render_frame_pending(engine)
        && cache->rasterized == rasterized
        && memcmp(frame, before, sizeof(before)) == 0);
    PaintPreparationProbe probe = { .engine = engine, .frame = frame, .before = before, .pixels = pixels,
                                   .defer_tiles = true };
    TilefinchPlatformServices services = { .context = &probe,
                                           .cooperate = paint_preparation_checkpoint };
    tilefinch_platform_set_services(&services);
    BrowserRenderJobStatus status = browser_engine_render_frame_bounded(engine, 8000u, 64u);
    CHECK(status == BROWSER_RENDER_JOB_PENDING
        && memcmp(frame, before, sizeof(before)) == 0);
    probe.defer_tiles = false;
    for (unsigned i = 0; i < 128u && status == BROWSER_RENDER_JOB_PENDING; i++)
        status = browser_engine_render_frame_bounded(engine, 8000u, 64u);
    tilefinch_platform_set_services(NULL);
    CHECK(status == BROWSER_RENDER_JOB_COMPLETE && probe.preparations != 0
        && !probe.composing && !probe.changed_early && !probe.nested_preparation
        && !probe.nested_rendered
        && memcmp(frame, reference, sizeof(reference)) == 0);
    browser_engine_cancel_render_job(engine);
    rasterized = cache->rasterized;
    CHECK(browser_engine_render_frame_bounded(engine, 8000u, 0u)
              == BROWSER_RENDER_JOB_COMPLETE
        && !browser_engine_render_frame_pending(engine)
        && cache->rasterized == rasterized
        && memcmp(frame, reference, sizeof(reference)) == 0);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics) && metrics.budget_current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_idle_publication_retirement_clears_shell(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = config.javascript.document_scripts_enabled = true;
    config.resources.enabled = true;
    config.resources.web_fonts_enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin(TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-interactive-images", error, sizeof(error)));
    CHECK(browser_engine_load_url(engine, "https://interactive-images.test/page", true)
        && browser_engine_render_frame(engine, NULL));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.runtime != NULL && nav->page.image_continuation_pending);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.getElementById('next').remove()", "<publication-mutation>", &nav->page.script_result));
    navigation_test_refuse_next_same_document_relayout();
    for (unsigned turn = 0; turn < 128 && nav->page.loaded; turn++) {
        bool changed = false;
        (void) browser_engine_run_idle_work(engine, &changed);
    }
    CHECK(!nav->page.loaded && nav->page.document.html == NULL
        && browser_engine_render_metrics_view(engine) == NULL
        && strstr(browser_engine_last_error(engine), "page update") != NULL);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics) && metrics.budget_current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static bool interruption_checkpoint(void *opaque, const char *phase, size_t work)
{
    InterruptionProbe *p = opaque;
    uint64_t now = tilefinch_platform_monotonic_time_us();
    if (p->last_us && now >= p->last_us && now - p->last_us > p->max_gap_us) {
        p->max_gap_us = now - p->last_us;
        snprintf(p->gap_phase, sizeof(p->gap_phase), "%s", phase);
    }
    p->last_us = now;
    if (strcmp(phase, "optional-font-publication") == 0)
        p->publication = work != 0;
    if (p->received || (p->font_work && !p->publication)
        || (p->script_work ? strcmp(phase, "script") != 0
            : strncmp(phase, "layout", 6) != 0)) return true;
    if (++p->checkpoints < p->request_checkpoint) return true;
    if (!p->requested_us) {
        /* Input arrives just after a safe point, not at its receiver. */
        p->requested_us = now;
        return true;
    }
    p->received = true;
    PspUiInput input = { .analog_x = 128, .analog_y = 128, .elapsed_ms = 16 };
    if (p->input == 0) input.pressed = PSP_UI_BUTTON_MENU;
    else if (p->input == 1) input.analog_x = 255;
    else if (p->input == 2) {
        PspUiToolbarInputState toolbar = {0};
        input.pressed = input.held = PSP_UI_BUTTON_TOOLBAR;
        (void) psp_ui_filter_toolbar_input(&toolbar, &input, true, 1000);
        (void) psp_ui_update_priority(&p->ui, &input);
        input.pressed = input.held = 0;
        (void) psp_ui_filter_toolbar_input(&toolbar, &input, true, 1100);
    }
    if (p->input >= 3) {
        /* Scroll is queued until the owner releases its borrowed document.
           Queue admission is not a claim that scroll pixels are visible. */
        p->handled = true;
    } else p->handled = psp_ui_update_priority_with_page_queue(
        &p->ui, &input, &p->queued_page_inputs);
    p->acknowledged_us = tilefinch_platform_monotonic_time_us();
    memcpy(p->presented, p->base, 480u * 272u * sizeof(uint16_t));
    psp_ui_composite(&p->ui, p->presented, 480, 272, 480);
    p->visible = memcmp(p->before, p->presented, 480u * 272u * sizeof(uint16_t)) != 0;
    p->visible_us = tilefinch_platform_monotonic_time_us();
    /* Match the existing optional-font transaction's input-yield contract.
       Required section/image work continues; native chrome is already shown. */
    return !p->font_work;
}

/* A held direction and its reversal arrive at the native feedback boundary.
   Drain each queued step only after the previous author handler returns. */
typedef struct { unsigned count; int queued; } FocusBurst;

static bool queue_focus_step(void *opaque, const char *phase, size_t work)
{
    FocusBurst *burst = opaque;
    if (work && !strcmp(phase, "page-focus-feedback")) {
        burst->count++;
        burst->queued = burst->count == 1 ? 1 : burst->count < 4 ? -1 : 0;
    }
    return true;
}

static int test_focus_burst(void)
{
    char html[16384] = "<!doctype html><style>a{display:block;height:32px}"
        "a:focus .child{width:100px}.panel\\/list:focus-within p{height:40px}"
        "</style><a href='/1' id=a>A</a><a href='/2' id=b>B</a><a href='/3' id=c>C</a>"
        "<div hidden>";
    size_t len = strlen(html);
    for (unsigned i = 0; i < 1100; i++, len += 7) memcpy(html + len, "<i></i>", 7);
    memcpy(html + len, "</div>", 7);
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = config.javascript.document_scripts_enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine && browser_engine_commit_html(engine, "https://burst.test/", html, len + 6, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(browser_engine_focus_node(engine,
        test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "a"))
        && browser_engine_render_frame(engine, NULL));
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "var moves='';document.querySelectorAll('a').forEach(function(a){"
        "a.addEventListener('focus',function(){moves+=this.id;void this.offsetWidth;});});"
        "void document.body.offsetWidth;", "<burst>", &result) && result.success);
    size_t builds = result.geometry_snapshot_builds, layouts = nav->incremental_relayouts;
    size_t pixels = 0;
    static uint16_t initial[480 * 272];
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame && pixels == 480 * 272);
    memcpy(initial, frame, sizeof(initial));
    FocusBurst burst = { .queued = 1 };
    TilefinchPlatformServices services = { .context = &burst, .cooperate = queue_focus_step };
    for (unsigned i = 0; i < 4; i++) {
        CHECK(burst.queued != 0);
        int dir = burst.queued;
        burst.queued = 0;
        tilefinch_platform_set_services(&services);
        bool moved = browser_engine_focus_direction(engine,
            dir > 0 ? CONTROLLER_FOCUS_DOWN : CONTROLLER_FOCUS_UP);
        tilefinch_platform_set_services(NULL);
        CHECK(moved && burst.count == i + 1 && browser_engine_render_frame(engine, NULL));
        CHECK(navigation_current(nav)->scroll_y == 0);
    }
    CHECK(!burst.queued && script_runtime_evaluate_diagnostic(nav->page.runtime,
        "if(moves!=='bcba')throw Error(moves)", "<burst-order>", &result) && result.success);
    CHECK(result.geometry_snapshot_builds == builds && nav->incremental_relayouts == layouts);
    CHECK(!memcmp(initial, browser_engine_framebuffer(engine, &pixels), sizeof(initial)));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

int test_background_interruption_journey(void)
{
    CHECK(test_focus_burst() == 0);
    CHECK(test_paint_preparation_preserves_incumbent() == 0);
    CHECK(test_focus_feedback_before_author_work(true) == 0);
    CHECK(test_focus_feedback_before_author_work(false) == 0);
    CHECK(test_idle_publication_retirement_clears_shell() == 0);
    static uint16_t base[480u * 272u], before[480u * 272u], shown[480u * 272u];
    static char html[32768];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:8px}p{font:700 18px serif;height:32px}"
        "summary,a{display:block;height:36px}</style><body>"
        "<a href='/next' style='font:700 18px serif'>Next article</a>"
        "<a href='/other' style='font:700 18px serif'>Other article</a><details id=section open>"
        "<summary id=toggle>History</summary>");
    for (unsigned row = 0; row < 400; row++) {
        int n = snprintf(html + used, sizeof(html) - used,
            "<p>Article history row %u with readable text.</p>", row);
        CHECK(n > 0 && (size_t) n < sizeof(html) - used);
        used += (size_t) n;
    }
    used += (size_t) snprintf(html + used, sizeof(html) - used, "</details><p>End of article.</p></body>");
    for (unsigned work = 0; work < 4; work++) {
        for (unsigned input = 0; input < 5; input++) {
            BrowserDeviceProfile profile;
            browser_device_profile_psp3000(&profile);
            BrowserConfig config;
            browser_config_init(&config, &profile);
            config.memory_limit = 24u * MIB;
            config.javascript.enabled = work >= 2;
            config.javascript.document_scripts_enabled = work >= 2;
            config.resources.enabled = work == 2;
            config.resources.web_fonts_enabled = false;
            /* Exercise the cancellable transaction even above the default
               optional-publication policy threshold. */
            config.fonts.maximum_publication_work_units = 0;
            /* Relayout synchronously. With the default threshold, a page
               whose commit layout took 150 ms of wall time relayouts as a
               preview of the screens near the reader; a loaded host crossed
               it, the font publication then made 14 layout checkpoints
               instead of 149, and the input planned for checkpoint 19, 35
               or 51 never arrived. Preview relayouts are not this test's
               subject. */
            config.relayout_preview_threshold_us = UINT64_MAX;
            CHECK(browser_config_set_font_paths(&config,
                TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Latin.ttf",
                TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Latin.ttf",
                TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Oblique-Latin.ttf",
                TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Bold-Latin.ttf",
                TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Bold-Latin.ttf",
                TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Regular.ttf",
                TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Bold.ttf", 1536u * 1024u));
            browser_config_set_staged_font_loading(&config, true);
            char error[256] = {0};
            BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
            CHECK(engine != NULL);
            for (unsigned i = 0; i < 8 && !browser_engine_baseline_fonts_ready(engine); i++)
                CHECK(browser_engine_pump_baseline_fonts(engine));
            CHECK(browser_engine_baseline_fonts_ready(engine));
            if (work == 2) {
                CHECK(fetch_trace_replay_begin(TILEFINCH_TEST_SOURCE_DIR
                    "/tests/fixtures/http-interactive-images", error, sizeof(error))
                    && browser_engine_load_url(engine, "https://interactive-images.test/page", true));
            } else CHECK(browser_engine_commit_html(engine,
                "https://interruption.test/article", html, used, true));
            NavigationSession *nav = browser_engine_navigation(engine);
            lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
            ControllerAction action = {0};
            if (work == 1) CHECK(browser_engine_focus_node(engine, test_reader_find_id(root, "toggle"))
                && browser_engine_activate(engine, &action));
            if (work == 1) CHECK(nav->page.layout.height < 1000);
            CHECK(browser_engine_focus_move(engine, true) && browser_engine_render_frame(engine, NULL));
            size_t pixels = 0;
            memcpy(base, browser_engine_framebuffer(engine, &pixels), sizeof(base));
            CHECK(pixels == 480u * 272u);
            InterruptionProbe probe = { .base = base, .before = before, .presented = shown,
                .input = input, .request_checkpoint = work >= 2 ? 1 : 3 + 16 * input,
                .queued_page_inputs = 1,
                .font_work = work == 0, .script_work = work == 3 };
            psp_ui_init(&probe.ui);
            psp_ui_set_page(&probe.ui, "Article", "https://interruption.test/article", true);
            probe.ui.chrome_visible = true;
            probe.ui.analog_cursor_enabled = true;
            interruption_sync_focus(engine, &probe.ui);
            /* Compare with the same chrome before input, not a bare page. */
            memcpy(before, base, sizeof(base));
            psp_ui_composite(&probe.ui, before, 480, 272, 480);
            size_t fonts_before = font_set_loaded_bytes(browser_engine_fonts(engine));
            size_t relayouts = nav->incremental_relayouts;
            if (work == 3) CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "setTimeout(()=>{let n=0;for(let i=0;i<200000;i++)n+=(i&7);"
                "globalThis.backgroundWork=n;},0)",
                "<background-script>", &nav->page.script_result));
            TilefinchPlatformServices services = { .context = &probe, .cooperate = interruption_checkpoint };
            tilefinch_platform_set_services(&services);
            probe.last_us = tilefinch_platform_monotonic_time_us();
            if (work == 1) {
                CHECK(browser_engine_focus_node(engine, test_reader_find_id(root, "toggle"))
                    && browser_engine_activate(engine, &action));
                CHECK(nav->page.layout.height > 10000);
            } else {
                for (unsigned pump = 0; pump < 512 && !probe.received; pump++) {
                    bool changed = false;
                    if (work == 0) (void) browser_engine_run_idle_work(engine, &changed);
                    else if (work == 3) CHECK(browser_engine_advance_runtime(engine, 16, 4, NULL));
                    else (void) browser_engine_run_deferred_image_work(engine, &changed);
                    (void) interruption_checkpoint(&probe, "pump-return", 0);
                }
            }
            probe.returned_us = tilefinch_platform_monotonic_time_us();
            (void) interruption_checkpoint(&probe, "owner-return", 0);
            tilefinch_platform_set_services(NULL);
            if (!probe.received || !probe.handled || (!probe.visible && input < 3))
                fprintf(stderr, "interruption work=%u input=%u received=%d handled=%d visible=%d checkpoints=%u publication=%d\n",
                    work, input, probe.received, probe.handled, probe.visible, probe.checkpoints, probe.publication);
            CHECK(probe.received && probe.handled && (probe.visible || input >= 3) && nav->page.loaded);
            if (work == 0) CHECK(font_set_loaded_bytes(browser_engine_fonts(engine)) == fonts_before
                && nav->incremental_relayouts == relayouts && nav->layout_build_cancelled);
            if (input == 0) {
                CHECK(probe.ui.screen == PSP_UI_SCREEN_MENU && probe.queued_page_inputs == 0);
                PspUiInput down = { .pressed = PSP_UI_BUTTON_DOWN, .analog_x = 128, .analog_y = 128 };
                CHECK(psp_ui_update_priority(&probe.ui, &down) && probe.ui.menu_selection == 1);
            }
            if (input == 1 || input == 2) CHECK(probe.queued_page_inputs == 1);
            if (input == 3) {
                CHECK(browser_engine_scroll_by(engine, 100));
            }
            if (input == 4) CHECK(browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN));
            CHECK(browser_engine_render_frame(engine, NULL));
            if (input == 3) {
                CHECK(memcmp(base, browser_engine_framebuffer(engine, NULL), sizeof(base)) != 0);
                probe.visible_us = tilefinch_platform_monotonic_time_us();
            }
            if (input == 4) {
                memcpy(shown, browser_engine_framebuffer(engine, NULL), sizeof(shown));
                interruption_sync_focus(engine, &probe.ui);
                psp_ui_composite(&probe.ui, shown, 480, 272, 480);
                CHECK(memcmp(before, shown, sizeof(shown)) != 0);
                probe.visible_us = tilefinch_platform_monotonic_time_us();
            }
            printf("background-interruption work=%s input=%u acknowledgement-us=%llu "
                "visible-us=%llu owner-return-us=%llu max-gap-us=%llu phase=%s\n",
                work == 0 ? "font" : work == 1 ? "section" : work == 2 ? "image" : "script", input,
                (unsigned long long)(probe.acknowledged_us - probe.requested_us),
                (unsigned long long)(probe.visible_us - probe.requested_us),
                (unsigned long long)(probe.returned_us - probe.requested_us),
                (unsigned long long)probe.max_gap_us, probe.gap_phase);
            /* Deterministic admission/visible-pixel checks above are the gate.
               These CPU/host latency samples are not PSP timing promises. */
            if (work == 0) {
                bool published = false;
                uint64_t retry_now = tilefinch_platform_monotonic_time_us() + UINT64_C(500000);
                TilefinchPlatformServices retry = { .context = &retry_now,
                    .monotonic_time_us = interruption_retry_clock };
                tilefinch_platform_set_services(&retry);
                for (unsigned pump = 0; pump < 512 && !published; pump++) {
                    bool changed = false;
                    (void) browser_engine_run_idle_work(engine, &changed);
                    published = changed;
                }
                tilefinch_platform_set_services(NULL);
                CHECK(published && nav->page.loaded);
            }
            fetch_trace_end();
            CHECK(browser_engine_shutdown(engine));
            BrowserEngineMetrics final = {0};
            CHECK(browser_engine_metrics(engine, &final) && final.budget_current == 0
                && final.budget_active_allocations == 0);
            browser_engine_destroy(engine);
        }
    }
    return 0;
}
