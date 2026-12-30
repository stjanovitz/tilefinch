#include "tilefinch/browser_profile.h"
#include "../src/fnv1a.h"
#include "../device_view_fixture.h"
static bool test_navigation_fragment_visible(BrowserEngine *engine, const char *id)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *target = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html), id);
    const LayoutNodeBox *box = target == NULL ? NULL
        : layout_box_for_node(&navigation->page.layout, target);
    const NavigationEntry *entry = navigation_current(navigation);
    return box != NULL && entry != NULL && entry->scroll_y > 0
        && box->y >= entry->scroll_y
        && box->y - entry->scroll_y < navigation->viewport.css_height;
}

static void report_provider_navigation(const char *phase,
    const BrowserNavigationJobMetrics *metrics)
{
    printf("provider-navigation phase=%s elapsed-us=%llu max-transform-us=%llu "
        "max-transform-bytes=%zu "
        "max-unit-us=%llu commit-us=%llu parse-us=%llu style-us=%llu "
        "resource-us=%llu layout-us=%llu runtime-us=%llu\n", phase,
        (unsigned long long) metrics->elapsed_us,
        (unsigned long long) metrics->maximum_transform_slice_us,
        metrics->maximum_transform_slice_bytes,
        (unsigned long long) metrics->maximum_irreducible_unit_us,
        (unsigned long long) metrics->adapter_commit_us,
        (unsigned long long) metrics->adapter_parse_us,
        (unsigned long long) metrics->adapter_style_us,
        (unsigned long long) metrics->adapter_resource_us,
        (unsigned long long) metrics->adapter_layout_us,
        (unsigned long long) metrics->adapter_runtime_us);
}

/* The most bytes one transform slice of a provider navigation may advance
   or emit (BrowserNavigationJobMetrics.maximum_transform_slice_bytes): one
   48 KiB renderer window (a 16 KiB step plus a 32 KiB object overlap)
   beside one 16 KiB comments scan, with room for the HTML of one emission
   step. Decoding or walking the 768 KiB search fixture in one slice is
   nearly ten times this. */
#define TEST_PROVIDER_SLICE_BYTES (80u * 1024u)

/* Pump a provider navigation whose slice and unit times are checked against
   ceilings (50 ms per transform slice, 100 ms for the irreducible commit).
   The ceilings are about the work in one slice, but a real clock also
   counts the time a loaded host spends running other processes in the
   middle of it: at load averages near 140, slices of about 19 us of work
   measured 34-100 ms and failed 5-11 of 120 runs. On the CPU-paced clock
   (tilefinch_test_clocks.h) the engine's own slice and unit timers count
   only this process's CPU time. The ceilings are far too loose to show
   whether a slice is bounded (decoding the whole 768 KiB search response
   at once takes under 1 ms), so maximum_transform_slice_bytes checks the
   slicing itself. */
static BrowserNavigationJobStatus test_pump_provider_navigation_cpu_paced(
    BrowserEngine *engine, const BrowserNavigationJobQuota *quota,
    size_t pump_limit)
{
    TestCpuPacedClock clock;
    test_cpu_paced_clock_install(&clock);
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < pump_limit && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, quota);
    }
    tilefinch_platform_set_services(NULL);
    return status;
}

static int test_watch_reuse_load(Budget *budget, BrowserSession *session,
    const char *url, bool fail_comments, YoutubeLiteDocument *document,
    YoutubeLiteLoadMetrics *metrics, const char *label)
{
    char error[256] = {0};
    CHECK(fetch_trace_replay_begin(TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-site-adapter-youtube", error, sizeof(error)));
    size_t owned_before = budget->current;
    budget->peak = owned_before;
    uint64_t started = tilefinch_platform_monotonic_time_us();
    YoutubeLiteLoadJob *job = youtube_lite_load_begin(budget, session, url,
        1u * MIB, 2000, error, sizeof(error));
    CHECK(job != NULL);
    if (fail_comments) fetch_inject_failure_once(FETCH_INJECT_TIMEOUT);
    YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
    for (size_t pump = 0; pump < 4096 && status == YOUTUBE_LITE_LOAD_PENDING; pump++)
        status = youtube_lite_load_pump(job, NULL);
    CHECK(status == YOUTUBE_LITE_LOAD_SUCCEEDED
        && youtube_lite_load_metrics(job, metrics)
        && youtube_lite_load_take_document(job, document));
    printf("watch-reuse phase=%s elapsed-us=%llu build-us=%llu requests=%zu bytes=%zu steps=%zu peak-extra=%zu\n",
        label, (unsigned long long) (tilefinch_platform_monotonic_time_us() - started),
        (unsigned long long) metrics->build_us, metrics->requests_started,
        metrics->body_bytes, metrics->build_slices, budget->peak - owned_before);
    youtube_lite_load_destroy(job);
    fetch_trace_end();
    return 0;
}

static TilefinchDateFormat test_watch_reuse_date(void *context)
{
    (void)context;
    return TILEFINCH_DATE_FORMAT_DAY_MONTH_YEAR;
}

typedef struct { uint64_t ns; unsigned checkpoints; } ReadyPhaseProbe;
static uint64_t test_ready_phase_clock(void *context)
{
    ReadyPhaseProbe *probe = context;
    probe->ns += UINT64_C(20000);
    return probe->ns;
}
static bool test_ready_phase_cancel(void *context, const char *phase, size_t work)
{
    (void) work;
    ReadyPhaseProbe *probe = context;
    if (strcmp(phase, "youtube-ready-phase") != 0) return true;
    probe->checkpoints++;
    return false;
}

static int test_watch_metadata_reuse(void)
{
    static const char watch[] = "https://www.youtube.com/watch?v=TFTEST00001";
    static const char *const urls[] = {
        "https://www.youtube.com/watch?v=TFTEST00001&tilefinch_view=description#description",
        "https://www.youtube.com/watch?v=TFTEST00001&tilefinch_view=comments#comments"
    };
    Budget budget;
    budget_init(&budget, 16u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 512u * 1024u));
    YoutubeLiteDocument cold[2] = {{0}};
    YoutubeLiteLoadMetrics metrics = {0};
    YoutubeLiteDocument document = {0};
    CHECK(test_watch_reuse_load(&budget, &session, watch, false, &document,
        &metrics, "transport-warmup") == 0);
    youtube_lite_document_destroy(&document);
    for (size_t i = 0; i < 2; i++) {
        browser_session_site_adapter_document_cache_clear(&session);
        CHECK(test_watch_reuse_load(&budget, &session, urls[i], false, &cold[i],
            &metrics, i ? "cold-comments" : "cold-description") == 0
            && metrics.requests_started == i + 1u);
    }
    browser_session_site_adapter_document_cache_clear(&session);
    CHECK(test_watch_reuse_load(&budget, &session, watch, false, &document,
        &metrics, "cold-watch") == 0 && metrics.requests_started == 1);
    YoutubeLiteDocument reused_watch = {0};
    TestCpuPacedClock ready_clock;
    test_cpu_paced_clock_install(&ready_clock);
    CHECK(test_watch_reuse_load(&budget, &session, watch, false, &reused_watch,
        &metrics, "warm-watch") == 0 && metrics.requests_started == 0
        && metrics.body_bytes == 0 && metrics.document_cache_hits == 1
        /* Ready emission phases share a bounded pump instead of paying a
           frame between every header, intro and footer transition. */
        && metrics.pump_calls <= 2u
        && reused_watch.html_length == document.html_length
        && !memcmp(reused_watch.html, document.html, document.html_length));
    tilefinch_platform_set_services(NULL);
    youtube_lite_document_destroy(&reused_watch);
    youtube_lite_document_destroy(&document);
    /* Ready work still obeys its caller's deadline and interruption. A tiny
       deterministic clock budget permits one unit per turn, not eight. */
    for (unsigned cancel = 0; cancel < 2; cancel++) {
        char ready_error[256] = {0};
        size_t owned = budget.current;
        YoutubeLiteLoadJob *ready = youtube_lite_load_begin(&budget, &session,
            watch, 1u * MIB, 2000, ready_error, sizeof(ready_error));
        CHECK(ready != NULL);
        ReadyPhaseProbe probe = {.ns = tilefinch_platform_monotonic_time_ns()};
        TilefinchPlatformServices services = {.context = &probe};
        if (cancel) services.cooperate = test_ready_phase_cancel;
        else services.monotonic_time_ns = test_ready_phase_clock;
        tilefinch_platform_set_services(&services);
        FetchPumpQuota quota = {.maximum_time_us = cancel ? 10000u : 1u};
        YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
        unsigned turns = 0;
        while (status == YOUTUBE_LITE_LOAD_PENDING && turns++ < 32u)
            status = youtube_lite_load_pump(ready, &quota);
        tilefinch_platform_set_services(NULL);
        if (cancel) CHECK(status == YOUTUBE_LITE_LOAD_CANCELLED && probe.checkpoints == 1u);
        else CHECK(status == YOUTUBE_LITE_LOAD_SUCCEEDED && turns >= 6u);
        youtube_lite_load_destroy(ready);
        CHECK(budget.current == owned);
    }
    size_t retained = 0;
    for (size_t i = 0; i < BROWSER_SITE_ADAPTER_DOCUMENT_CACHE_ENTRIES; i++)
        if (session.site_adapter_document_cache[i].valid)
            retained += session.site_adapter_document_cache[i].length;
    CHECK(retained > 0 && retained <= 28u * 1024u);
    printf("watch-reuse retained-bytes=%zu\n", retained);
    for (size_t i = 0; i < 2; i++) {
        CHECK(test_watch_reuse_load(&budget, &session, urls[i], false, &document,
            &metrics, i ? "warm-comments" : "warm-description") == 0
            && metrics.requests_started == i && metrics.document_cache_hits == 1
            && metrics.body_bytes == (i ? 345u : 0u)
            && document.html_length == cold[i].html_length
            && memcmp(document.html, cold[i].html, document.html_length) == 0);
        youtube_lite_document_destroy(&document);
    }
    /* A stale continuation gets exactly one ordinary watch+comments retry. */
    CHECK(test_watch_reuse_load(&budget, &session, urls[1], true, &document,
        &metrics, "rejected-token") == 0 && metrics.requests_started == 3
        && document.html_length == cold[1].html_length
        && memcmp(document.html, cold[1].html, document.html_length) == 0);
    youtube_lite_document_destroy(&document);
    /* Refusing an optional cached-build allocation must retain the ordinary
       network path. Cookie replacement allocations precede build admission. */
    size_t refusals = budget.injected_failure_count;
    budget_inject_failure_after(&budget, 3);
    CHECK(test_watch_reuse_load(&budget, &session, urls[0], false, &document,
        &metrics, "refused-reuse") == 0
        && budget.injected_failure_count == refusals + 1
        && metrics.requests_started == 1);
    budget_clear_failure_injection(&budget);
    youtube_lite_document_destroy(&document);
    for (unsigned invalidation = 0; invalidation < 5; invalidation++) {
        CHECK(test_watch_reuse_load(&budget, &session, watch, false, &document,
            &metrics, "refresh-watch") == 0);
        youtube_lite_document_destroy(&document);
        if (invalidation == 0)
            CHECK(browser_session_cookie_set(&session, "https://m.youtube.com/",
                "SESSION=changed; Secure; Path=/"));
        else if (invalidation == 1) {
            for (size_t i = 0; i < BROWSER_SITE_ADAPTER_DOCUMENT_CACHE_ENTRIES; i++)
                session.site_adapter_document_cache[i].stored_at_ns = 1;
        } else if (invalidation == 2)
            CHECK(browser_session_clear_site_data(&session, "https://m.youtube.com/"));
        else if (invalidation == 3)
            CHECK(browser_session_cache_reclaim(&session, 1) > 0);
        else {
            TilefinchPlatformServices services = {
                .preferred_date_format = test_watch_reuse_date
            };
            tilefinch_platform_set_services(&services);
        }
        CHECK(test_watch_reuse_load(&budget, &session, urls[0], false, &document,
            &metrics, "invalidated-description") == 0
            && metrics.document_cache_hits == 0 && metrics.requests_started == 1);
        youtube_lite_document_destroy(&document);
        tilefinch_platform_set_services(NULL);
    }
    /* Another video cannot borrow the snapshot; cancellation releases its job. */
    CHECK(test_watch_reuse_load(&budget, &session, watch, false, &document,
        &metrics, "refresh-watch") == 0);
    youtube_lite_document_destroy(&document);
    size_t baseline = budget.current;
    char error[256] = {0};
    for (unsigned same = 0; same < 2; same++) {
        CHECK(fetch_trace_replay_begin(TILEFINCH_TEST_SOURCE_DIR
            "/tests/fixtures/http-site-adapter-youtube", error, sizeof(error)));
        YoutubeLiteLoadJob *job = youtube_lite_load_begin(&budget, &session,
            same ? urls[1] : "https://www.youtube.com/watch?v=TFTEST00002&tilefinch_view=description",
            1u * MIB, 2000, error, sizeof(error));
        CHECK(job != NULL && youtube_lite_load_metrics(job, &metrics)
            && metrics.document_cache_hits == same);
        youtube_lite_load_cancel(job, "cancel expansion");
        youtube_lite_load_destroy(job);
        fetch_trace_end();
        CHECK(budget.current == baseline);
    }
    for (size_t i = 0; i < 2; i++) youtube_lite_document_destroy(&cold[i]);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static int test_cooperative_lockup_cards(void)
{
    static const char url[] = "https://www.youtube.com/results?search_query=fixture";
    static const char source[] =
        "<script>var ytInitialData='{\"contents\":[{\"lockupViewModel\":{"
        "\"contentId\":\"LOCKUP00001\",\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\","
        "\"metadata\":{\"lockupMetadataViewModel\":{"
        "\"title\":{\"content\":\"Cooperative card\"}}}}}]}';</script>";
    Budget budget;
    budget_init(&budget, 16u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 512u * 1024u));
    char fixture[128], error[256] = {0};
    CHECK(write_document_replay(fixture,
        "https://m.youtube.com/results?search_query=fixture", source,
        sizeof(source) - 1u, 200, "")
        && fetch_trace_replay_begin(fixture, error, sizeof(error)));
    YoutubeLiteDocument actual = {0}, expected = {0};
    CHECK(youtube_lite_build_document(&budget, url, source, sizeof(source) - 1u,
        &expected, error, sizeof(error)));
    YoutubeLiteLoadJob *job = youtube_lite_load_begin(&budget, &session, url,
        1u * MIB, 1000, error, sizeof(error));
    CHECK(job != NULL);
    YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
    for (unsigned pumps = 0; pumps < 256u && status == YOUTUBE_LITE_LOAD_PENDING;
         pumps++) status = youtube_lite_load_pump(job, NULL);
    if (status != YOUTUBE_LITE_LOAD_SUCCEEDED)
        fprintf(stderr, "cooperative lockup status=%d error=%s\n", status,
                youtube_lite_load_error(job));
    CHECK(status == YOUTUBE_LITE_LOAD_SUCCEEDED
        && youtube_lite_load_take_document(job, &actual)
        && actual.result_count == 1u && expected.result_count == 1u
        && actual.html_length == expected.html_length
        && memcmp(actual.html, expected.html, actual.html_length) == 0);
    youtube_lite_document_destroy(&actual);
    youtube_lite_document_destroy(&expected);
    youtube_lite_load_destroy(job);
    fetch_trace_end();
    remove_large_youtube_replay(fixture);
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && budget.external_reserved == 0);
    return 0;
}

static lxb_dom_node_t *test_journey_link(BrowserEngine *engine, const char *needle,
                                        bool native_media)
{
    LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    for (size_t i = 0; i < layout->link_count; i++) {
        LinkRegion *link = &layout->links[i];
        if (link->node == NULL || link->url == NULL || strstr(link->url, needle) == NULL)
            continue;
        bool marked = lxb_dom_element_has_attribute(lxb_dom_interface_element(link->node),
            (const lxb_char_t *) "data-tilefinch-provider-media", 29);
        if (marked == native_media) return link->node;
    }
    return NULL;
}

static int test_journey_complete(BrowserEngine *engine)
{
    BrowserNavigationJobStatus status = browser_engine_navigation_status(engine);
    for (unsigned i = 0; i < 512 && status == BROWSER_NAVIGATION_JOB_PENDING; i++)
        status = browser_engine_pump_navigation(engine, NULL);
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED)
        fprintf(stderr, "video journey: status=%d error=%s\n", status, browser_engine_last_error(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED && browser_engine_render_frame(engine, NULL));
    return 0;
}

/* The native decoder is covered separately by the offline hardware journey.
   This host lane joins real provider transactions and native control intents:
   it never treats a synthetic media clock as proof that decoding succeeded. */
static bool test_journey_player_button(PspUiMediaState *media, unsigned button,
                                      PspUiMediaAction expected, bool pixels)
{
    static uint16_t before[480 * 272], after[480 * 272];
    memset(before, 0, sizeof(before));
    psp_ui_media_composite(media, before, 480, 272, 480);
    PspUiInput input = {.pressed = button, .analog_x = 128, .analog_y = 128};
    PspUiMediaIntent intent = psp_ui_media_update(media, &input);
    memset(after, 0, sizeof(after));
    psp_ui_media_composite(media, after, 480, 272, 480);
    return intent.action == expected
        && (!pixels || (intent.visual_changed && memcmp(before, after, sizeof(before))));
}

static int test_search_video_journey(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = false;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_begin_navigation_url(engine,
        "https://www.youtube.com/", 1u * MIB, 1000, true)
        && test_journey_complete(engine) == 0);
    NavigationSession *nav = browser_engine_navigation(engine);
    lxb_dom_node_t *search = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "yt-search");
    CHECK(search != NULL && browser_engine_focus_node(engine, search)
        && browser_engine_insert_text(engine, "journey", 7));
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_FORM_SUBMIT);
    static const char results[] = TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-video-journey";
    static const char watch[] = TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-site-adapter-youtube";
    CHECK(fetch_trace_replay_begin_response_keyed(results, error, sizeof(error)));
    lxb_html_document_t *home_document = nav->page.document.html;
    size_t home_history = nav->history_count;
    CHECK(browser_engine_begin_navigation_action(engine, &action, 1u * MIB, 1000));
    browser_engine_cancel_navigation(engine, "cancel first search");
    CHECK(browser_engine_navigation_status(engine) == BROWSER_NAVIGATION_JOB_CANCELLED
        && nav->page.document.html == home_document && nav->history_count == home_history
        && controller_focused_node(browser_engine_controller(engine)) == search
        && browser_engine_render_frame(engine, NULL));
    fetch_inject_failure_once(FETCH_INJECT_TIMEOUT);
    CHECK(browser_engine_begin_navigation_action(engine, &action, 1u * MIB, 1000));
    BrowserNavigationJobStatus first_search = BROWSER_NAVIGATION_JOB_PENDING;
    for (unsigned i = 0; i < 512 && first_search == BROWSER_NAVIGATION_JOB_PENDING; i++)
        first_search = browser_engine_pump_navigation(engine, NULL);
    size_t typed_length = 0;
    const char *typed = document_control_value(search, &typed_length);
    CHECK(first_search == BROWSER_NAVIGATION_JOB_FAILED
        && browser_engine_last_error(engine)[0] != '\0'
        && nav->page.loaded && nav->page.document.html == home_document
        && nav->history_count == home_history && typed != NULL
        && typed_length == 7 && !memcmp(typed, "journey", 7)
        && controller_focused_node(browser_engine_controller(engine)) == search);
    CHECK(browser_engine_begin_navigation_action(engine, &action, 1u * MIB, 1000)
        && test_journey_complete(engine) == 0);
    search = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "yt-search");
    CHECK(search != NULL && browser_engine_focus_node(engine, search)
        && browser_engine_insert_text(engine, " draft", 6));
    lxb_dom_node_t *details = test_journey_link(engine, "watch?v=TFTEST00001", false);
    CHECK(details != NULL && browser_engine_focus_node(engine, details)
        && browser_engine_scroll_by(engine, 80) && browser_engine_scroll_by(engine, -80)
        && browser_engine_render_frame(engine, NULL));
    int result_scroll = navigation_current(nav)->scroll_y;
    CHECK(result_scroll > 0);
    ControllerAction selected = {0};
    CHECK(browser_engine_activate(engine, &selected) && !selected.prefer_native_media
        && strstr(selected.url, "TFTEST00001") != NULL);
    fetch_trace_end();
    CHECK(fetch_trace_replay_begin_response_keyed(watch, error, sizeof(error)));
    /* A real provider transport failure exposes a cause and leaves the
       selected result available for both cancel and an ordinary retry. */
    fetch_inject_failure_once(FETCH_INJECT_TIMEOUT);
    CHECK(browser_engine_begin_navigation_action(engine, &selected, 1u * MIB, 1000));
    BrowserNavigationJobStatus failed = BROWSER_NAVIGATION_JOB_PENDING;
    for (unsigned i = 0; i < 512 && failed == BROWSER_NAVIGATION_JOB_PENDING; i++)
        failed = browser_engine_pump_navigation(engine, NULL);
    CHECK(failed == BROWSER_NAVIGATION_JOB_FAILED && browser_engine_last_error(engine)[0] != '\0'
        && nav->page.loaded && navigation_current(nav)->scroll_y == result_scroll
        && browser_engine_activate(engine, &action) && strcmp(action.url, selected.url) == 0);
    CHECK(browser_engine_begin_navigation_action(engine, &selected, 1u * MIB, 1000));
    browser_engine_cancel_navigation(engine, "user cancelled video details");
    CHECK(browser_engine_navigation_status(engine) == BROWSER_NAVIGATION_JOB_CANCELLED
        && nav->page.loaded && navigation_current(nav)->scroll_y == result_scroll
        && browser_engine_render_frame(engine, NULL));
    CHECK(browser_engine_begin_navigation_action(engine, &selected, 1u * MIB, 1000)
        && test_journey_complete(engine) == 0);
    lxb_dom_node_t *comments = test_journey_link(engine, "tilefinch_view=comments", false);
    CHECK(comments != NULL && browser_engine_focus_node(engine, comments)
        && browser_engine_activate(engine, &action)
        && browser_engine_begin_navigation_action(engine, &action, 1u * MIB, 1000)
        && test_journey_complete(engine) == 0 && test_navigation_fragment_visible(engine, "comments"));
    CHECK(strstr(document_body_text(&nav->page.document), "Cooperative comment") != NULL);
    lxb_dom_node_t *play = test_journey_link(engine, "watch?v=TFTEST00001", true);
    CHECK(play != NULL && browser_engine_focus_node(engine, play)
        && browser_engine_activate(engine, &action) && action.prefer_native_media
        && strcmp(action.url, "https://www.youtube.com/watch?v=TFTEST00001") == 0);
    int player_scroll = navigation_current(nav)->scroll_y;
    uint64_t generation = nav->generation;
    CHECK(browser_engine_set_page_visibility(engine, false));
    browser_engine_suspend_page_presentations(engine);
    PspUiMediaState media = {0};
    PspUiMediaPresentation presentation;
    psp_ui_media_bind_presentation(&media, &presentation);
    psp_ui_media_set_resolving(&media, "Fixture video");
    PspUiInput buttons = { .pressed = PSP_UI_BUTTON_CANCEL, .analog_x = 128, .analog_y = 128 };
    CHECK(psp_ui_media_update(&media, &buttons).action == PSP_UI_MEDIA_ACTION_CLOSE);
    psp_ui_media_set_error_reason(&media, "VIDEO LOAD FAILED", "The connection timed out. Retry or close.");
    CHECK(media.failed && media.status[0] != '\0');
    buttons.pressed = PSP_UI_BUTTON_CONFIRM;
    CHECK(psp_ui_media_update(&media, &buttons).action == PSP_UI_MEDIA_ACTION_RETRY);
    psp_ui_media_set(&media, true, true, false, 1000000, 20000000, "Fixture video");
    MediaChapter chapters[] = {{0, "Intro"}, {8, "Second chapter"}};
    PspUiMediaTrack audio[] = {{"Original"}, {"Alternate"}}, subtitles[] = {{"English"}};
    psp_ui_media_set_chapters(&media, chapters, 2);
    psp_ui_media_set_tracks(&media, audio, 2, 0, subtitles, 1, -1);
    presentation.rotation_available = true;
    for (unsigned lap = 0; lap < 8; lap++) {
        psp_ui_media_set(&media, true, true, false, 1000000, 20000000, NULL);
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_TOOLBAR,
            PSP_UI_MEDIA_ACTION_NONE, true) && presentation.track_menu_tab == 2);
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_DOWN,
            PSP_UI_MEDIA_ACTION_NONE, true) && presentation.track_menu_selection == 1);
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_CONFIRM,
            PSP_UI_MEDIA_ACTION_SEEK, true) && media.seek_preview_time_us == 8000000);
        psp_ui_media_commit_seek(&media, 8000000);
        CHECK(media.seek_in_progress && media.current_time_us == 8000000);
        /* Menu/cancel feedback must not wait for seek preparation or caption
           loading. The compositor changes on the very next publication. */
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_TOOLBAR,
            PSP_UI_MEDIA_ACTION_NONE, true));
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_CANCEL,
            PSP_UI_MEDIA_ACTION_NONE, true));
        psp_ui_media_set(&media, true, true, false, 8000000, 20000000, NULL);
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_MENU,
            PSP_UI_MEDIA_ACTION_ROTATE, false));
        presentation.clockwise = true;
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_MENU,
            PSP_UI_MEDIA_ACTION_ROTATE, false));
        presentation.portrait_crop = true;
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_TOOLBAR,
            PSP_UI_MEDIA_ACTION_NONE, true));
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_PAGE_DOWN,
            PSP_UI_MEDIA_ACTION_NONE, true) && presentation.track_menu_tab == 0);
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_CONFIRM,
            PSP_UI_MEDIA_ACTION_SELECT_AUDIO_TRACK, true));
        psp_ui_media_set(&media, true, true, false, 8100000, 20000000, NULL);
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_TOOLBAR,
            PSP_UI_MEDIA_ACTION_NONE, true));
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_PAGE_DOWN,
            PSP_UI_MEDIA_ACTION_NONE, true));
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_PAGE_DOWN,
            PSP_UI_MEDIA_ACTION_NONE, true) && presentation.track_menu_tab == 1);
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_LEFT,
            PSP_UI_MEDIA_ACTION_NONE, true));
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_CONFIRM,
            PSP_UI_MEDIA_ACTION_SELECT_SUBTITLE_TRACK, true));
        psp_ui_media_set_subtitle(&media, "Caption after seek");
        CHECK(test_journey_player_button(&media, PSP_UI_BUTTON_MENU,
            PSP_UI_MEDIA_ACTION_ROTATE, false));
        presentation.clockwise = presentation.portrait_crop = false;
    }
    buttons.pressed = PSP_UI_BUTTON_CANCEL;
    CHECK(psp_ui_media_update(&media, &buttons).action == PSP_UI_MEDIA_ACTION_CLOSE);
    CHECK(browser_engine_set_page_visibility(engine, true) && browser_engine_render_frame(engine, NULL)
        && nav->generation == generation && navigation_current(nav)->scroll_y == player_scroll
        && browser_engine_activate(engine, &action) && action.prefer_native_media
        && strcmp(action.url, "https://www.youtube.com/watch?v=TFTEST00001") == 0);
    CHECK(browser_engine_begin_navigation_history(engine, false, 1u * MIB, 1000)
        && test_journey_complete(engine) == 0);
    fetch_trace_end();
    CHECK(fetch_trace_replay_begin_response_keyed(results, error, sizeof(error))
        && browser_engine_begin_navigation_history(engine, false, 1u * MIB, 1000)
        && test_journey_complete(engine) == 0 && navigation_current(nav)->scroll_y == result_scroll
        && browser_engine_activate(engine, &action) && strcmp(action.url, selected.url) == 0);
    search = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "yt-search");
    size_t length = 0;
    const char *value = document_control_value(search, &length);
    CHECK(value != NULL && length == 13 && memcmp(value, "journey draft", 13) == 0);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics) && metrics.budget_current == 0);
    browser_engine_destroy(engine);
    return 0;
}

#include "tilefinch/screenshot_png.h"

typedef struct {
    NavigationSession *navigation;
    unsigned mode, begins;
} VisualPublicationProbe;

static bool test_visual_publication_cooperate(void *opaque,
                                              const char *phase, size_t work)
{
    VisualPublicationProbe *probe = opaque;
    if (strcmp(phase, "optional-image-publication") != 0) return true;
    if (work == 0) {
        budget_clear_failure_injection(probe->navigation->budget);
        return true;
    }
    probe->begins++;
    if (probe->mode == 0) return false;
    if (probe->mode == 1)
        tilefinch_test_faults()->cancel_next_layout_cooperate = true;
    else if (probe->mode == 2) budget_inject_failure_after(probe->navigation->budget, 0);
    return true;
}

static size_t test_drawn_pictures(const LayoutDocument *layout)
{
    size_t drawn = 0;
    for (size_t i = 0; i < layout->count; i++)
        if (layout->commands[i].type == DRAW_IMAGE
            && layout->commands[i].image != NULL) drawn++;
    return drawn;
}

static int test_fixed_image_publication(void)
{
    ImageResource previous[3] = {{0}}, replacement[2] = {{0}};
    DrawCommand rebound_commands[3] = {
        {.type = DRAW_IMAGE, .image = &previous[0]},
        {.type = DRAW_IMAGE, .image = &previous[1]},
        {.type = DRAW_IMAGE, .image = &previous[2]}};
    LayoutDocument rebound_layout = {.commands = rebound_commands, .count = 3};
    ImageResources rebound_images = {.items = replacement, .count = 2};
    CHECK(layout_rebind_image_resources(&rebound_layout,
        (uintptr_t) previous, 3, &rebound_images) == 3
        && rebound_commands[0].image == &replacement[0]
        && rebound_commands[1].image == &replacement[1]
        && rebound_commands[2].image == NULL
        && layout_rebind_image_resources(&rebound_layout, (uintptr_t) previous,
            SIZE_MAX, &rebound_images) == 0);
    rebound_commands[0].image = &previous[0];
    rebound_images.items = NULL;
    rebound_images.count = 0;
    CHECK(layout_rebind_image_resources(&rebound_layout, (uintptr_t) previous,
        3, &rebound_images) == 1 && rebound_commands[0].image == NULL);
    /* A compacted table: entries keep their order, an evicted one has none. */
    static const uint8_t compacted[3] = {IMAGE_EVICTED, 0, 1};
    ImageResource compacted_items[3] = {{0}};
    rebound_commands[0].image = &compacted_items[0];
    rebound_commands[1].image = &compacted_items[1];
    rebound_commands[2].image = &compacted_items[2];
    rebound_images.items = compacted_items;
    rebound_images.count = 2;
    CHECK(layout_remap_image_resources(&rebound_layout, compacted, 3,
                                       &rebound_images) == 3
        && rebound_commands[0].image == NULL
        && rebound_commands[1].image == &compacted_items[0]
        && rebound_commands[2].image == &compacted_items[1]);
    char path[] = "/tmp/tilefinch-fixed-png-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0 && close(fd) == 0);
    uint16_t pixels[16];
    for (size_t i = 0; i < 16; i++) pixels[i] = i & 1u ? 0xf800u : 0x001fu;
    ScreenshotPngWriter writer = {0};
    CHECK(screenshot_png_begin(&writer, path, pixels, 4, 4, 4)
        && screenshot_png_pump(&writer, 4) == SCREENSHOT_PNG_COMPLETE);
    size_t bytes = 0;
    char *png = read_test_file(path, &bytes);
    CHECK(png != NULL && unlink(path) == 0);
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.declared_css_width = 720;
    config.declared_css_height = 408;
    config.javascript.enabled = false;
    config.resources.enabled = false;
    config.resources.web_fonts_enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(fetch_trace_replay_begin_response_keyed(TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-video-journey", error, sizeof(error))
        && browser_engine_load_url(engine,
            "https://www.youtube.com/results?search_query=journey", true));
    NavigationSession *nav = browser_engine_navigation(engine);
    for (size_t i = 0; i < nav->page.layout.count; i++) {
        const DrawCommand *command = &nav->page.layout.commands[i];
        if (command->type == DRAW_IMAGE && command->text != NULL)
            CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(
                (lxb_dom_node_t *) command->text), (const lxb_char_t *) "alt", 3,
                (const lxb_char_t *) "Thumbnail fallback", 18) != NULL);
    }
    static const char layer_css[] =
        "img[src*='TFTEST00001']{position:fixed;top:16px;left:28px;width:60px;height:40px}"
        "img[src*='TFTEST00002']{position:sticky;top:0;width:60px;height:40px}";
    CHECK(browser_engine_apply_user_css(engine, layer_css, sizeof(layer_css) - 1u));
    CHECK(nav->page.runtime == NULL && browser_engine_render_frame(engine, NULL));
    CHECK(nav->page.layout.fixed_count > 0 && nav->page.layout.sticky_count > 0);
    const DrawCommand *retained_visual_commands = browser_engine_render_metrics_view(engine)->layout->commands;
    navigation_enable_external_resources(nav, 16, 2u * MIB, 512u * 1024u,
        24, 4u * MIB, MIB, 4u * MIB, 1000);
    nav->page.resource_scheduler = fetch_scheduler_create_in_domain(
        nav->page.fetch_domain, 4, 4u * MIB);
    CHECK(nav->page.resource_scheduler != NULL);
    nav->page.deferred_image_targets = budget_calloc_category(nav->budget,
        BUDGET_CATEGORY_RESOURCE, 4, sizeof(ImagePriorityTarget));
    CHECK(nav->page.deferred_image_targets != NULL);
    for (size_t i = 0; i < nav->page.layout.count; i++) {
        const DrawCommand *command = &nav->page.layout.commands[i];
        if (command->type != DRAW_IMAGE || command->text == NULL) continue;
        CHECK(nav->page.deferred_image_count < 4);
        nav->page.deferred_image_targets[nav->page.deferred_image_count++] =
            (ImagePriorityTarget) {.node = (lxb_dom_node_t *)command->text,
                .kind = IMAGE_PRIORITY_KIND_DOCUMENT};
    }
    CHECK(nav->page.deferred_image_count == 4);
    nav->page.image_continuation_pending = true;
    static const char *const ids[] = {"TFTEST00001", "TFTEST00002", "TFTEST00003", "TFTEST00004"};
    fetch_trace_end();
    char replay[] = "/tmp/tilefinch-fixed-images-XXXXXX";
    CHECK(mkdtemp(replay) != NULL);
    for (size_t i = 0; i < 4; i++) {
        char url[128], file[256];
        snprintf(url, sizeof(url), "https://i.ytimg.com/vi/%s/default.jpg", ids[i]);
        snprintf(file, sizeof(file), "%s/%04zu.body", replay, i);
        FILE *body = fopen(file, "wb");
        CHECK(body != NULL && fwrite(png, 1, bytes, body) == bytes && fclose(body) == 0);
        snprintf(file, sizeof(file), "%s/%04zu.meta", replay, i);
        FILE *meta = fopen(file, "w");
        uint64_t hash = UINT64_C(14695981039346656037);
        for (size_t b = 0; b < bytes; b++)
            hash = (hash ^ (unsigned char) png[b]) * UINT64_C(1099511628211);
        CHECK(meta != NULL && fprintf(meta,
            "psp-http-trace=10\n"
            "cookie-values=redacted\n"
            "method=GET\n"
            "url=%s\n"
            "logical-request-url=%s\n"
            "success=1\n"
            "async-delay-pumps=0\n"
            "external-cancel=0\n"
            "transport-timeout=0\n"
            "redirect-origin-tainted=0\n"
            "error=\n"
            "request-body-length=0\n"
            "request-body-hash=cbf29ce484222325\n"
            "request-content-type=\n"
            "request-cookie-bytes=0\n"
            "request-has-cf-clearance=0\n"
            "request-extra-header-bytes=0\n"
            "request-extra-header-shape=\n"
            "request-allow-http-errors=0\n"
            "request-enforce-cors=0\n"
            "request-redirect-same-origin-only=0\n"
            "request-cors-cached-response-validated=0\n"
            "request-if-none-match=\n"
            "request-if-modified-since=\n"
            "request-referer=\n"
            "request-origin=\n"
            "request-accept=\n"
            "request-sec-fetch-dest=\n"
            "request-sec-fetch-mode=\n"
            "request-sec-fetch-site=\n"
            "request-send-client-hints=0\n"
            "request-client-hint-tokens=\n"
            "request-client-hint-origin=\n"
            "request-send-low-client-hints=1\n"
            "request-sec-fetch-user=0\n"
            "request-upgrade-insecure=0\n"
            "request-user-agent=Tilefinch test fixture\n"
            "request-diagnostic-mobile-safari=0\n"
            "request-credentials=0\n"
            "request-credential-origin=\n"
            "request-initiator-url=\n"
            "request-referrer-source=\n"
            "request-referrer-policy=\n"
            "status=200\n"
            "length=%zu\n"
            "response-body-hash=%016llx\n"
            "effective-url=%s\n"
            "content-type=image/png\n"
            "etag=\n"
            "last-modified=\n"
            "cf-mitigated=\n"
            "accept-ch=\n"
            "critical-ch=\n"
            "server=fixture-performance\n"
            "cf-ray=\n"
            "response-referrer-policy-metadata-valid=1\n"
            "response-referrer-policy-present=0\n"
            "response-referrer-policy=\n"
            "response-security-headers-truncated=0\n"
            "response-header-count=1\n"
            "set-cookie-count=0\n"
            "response-header-0=content-type: image/png\n",
            url, url, bytes, (unsigned long long) hash, url) > 0 && fclose(meta) == 0);
    }
    free(png);
    char trace_path[256];
    snprintf(trace_path, sizeof(trace_path), "%s/trace.meta", replay);
    FILE *trace = fopen(trace_path, "w");
    CHECK(trace != NULL && fprintf(trace, "psp-http-trace-clock=1\norigin-ms=1700000000000\ncapture-complete=yes\nrecord-count=4\n") > 0 && fclose(trace) == 0
        && fetch_trace_replay_begin_response_keyed(replay, error, sizeof(error)));
    int height = nav->page.layout.height;
    for (unsigned i = 0; nav->page.image_continuation_pending && i < 512; i++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
        CHECK(browser_engine_last_error(engine)[0] == '\0');
    }
    CHECK(nav->performance.background_images_loaded > 0);
    CHECK(nav->performance.background_image_relayouts == 0);
    /* Alt text may take several lines: count each picture once. */
    size_t retired_alt = 0;
    const void *retired_node = NULL;
    for (size_t i = 0; i < nav->page.layout.count; i++) {
        const DrawCommand *command = &nav->page.layout.commands[i];
        if (command->type == DRAW_TEXT && (command->radius & LAYOUT_TEXT_IMAGE_ALT) != 0) {
            if (image_resource_available(images_find_node(&nav->page.images,
                    (lxb_dom_node_t *) command->image))) {
                CHECK(command->opacity_scale == 0
                    && (command->radius & LAYOUT_TEXT_FIND_EXCLUDED) != 0);
                if (command->image != retired_node) retired_alt++;
                retired_node = command->image;
            } else CHECK(command->opacity_scale != 0);
        }
    }
    CHECK(retired_alt == nav->page.images.count && retired_alt != 0);
    nav->page.visual_image_publication_pending = true;
    CHECK(navigation_run_background_resources(nav) == NAVIGATION_BACKGROUND_WORK_SUCCESS
        && !nav->page.visual_image_publication_pending
        && nav->performance.background_image_relayouts == 0);
    CHECK(browser_engine_render_metrics_view(engine)->layout->commands == retained_visual_commands);
    CHECK(nav->page.layout.height == height);
    CHECK(browser_engine_render_frame(engine, NULL));
    size_t count = 0;
    const uint16_t *actual_pixels = browser_engine_framebuffer(engine, &count);
    uint64_t actual = frame_checksum(actual_pixels, count);
    CHECK(navigation_relayout(nav) && browser_engine_render_frame(engine, NULL));
    size_t reference_count = 0;
    const uint16_t *reference = browser_engine_framebuffer(engine, &reference_count);
    CHECK(reference_count == count && actual == frame_checksum(reference, reference_count));
    /* A further element of a picture the page already holds loads nothing,
       yet has to be drawn: queued pictures in turn, then masks. */
    static const char repeated_html[] =
        "<!doctype html><title>Repeated picture</title>"
        "<img id=r1 width=32 height=32 src='https://i.ytimg.com/vi/TFTEST00001/default.jpg'>"
        "<img id=r2 width=32 height=32 src='https://i.ytimg.com/vi/TFTEST00001/default.jpg'>"
        "<img id=r3 width=32 height=32 src='https://i.ytimg.com/vi/TFTEST00001/default.jpg'>"
        "<div id=m1 style='width:24px;height:24px;background:red;mask-image:url(https://i.ytimg.com/vi/TFTEST00002/default.jpg)'></div>"
        "<div id=m2 style='width:24px;height:24px;background:blue;mask-image:url(https://i.ytimg.com/vi/TFTEST00002/default.jpg)'></div>";
    fetch_trace_end();
    CHECK(fetch_trace_replay_begin_response_keyed(replay, error, sizeof(error)));
    nav->external_resources_enabled = false;
    CHECK(browser_engine_commit_html(engine, "https://i.ytimg.com/fixture/",
        repeated_html, sizeof(repeated_html) - 1u, true));
    nav = browser_engine_navigation(engine);
    navigation_enable_external_resources(nav, 16, 2u * MIB, 512u * 1024u,
        24, 4u * MIB, MIB, 4u * MIB, 1000);
    nav->page.resource_scheduler = fetch_scheduler_create_in_domain(nav->page.fetch_domain, 4, 4u * MIB);
    nav->page.deferred_image_targets = budget_calloc_category(nav->budget,
        BUDGET_CATEGORY_RESOURCE, 3, sizeof(ImagePriorityTarget));
    CHECK(nav->page.resource_scheduler != NULL && nav->page.deferred_image_targets != NULL);
    for (size_t i = 0; i < 3; i++) {
        char id[3] = {'r', (char) ('1' + i), '\0'};
        nav->page.deferred_image_targets[i] = (ImagePriorityTarget) {
            .node = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), id),
            .kind = IMAGE_PRIORITY_KIND_DOCUMENT};
        CHECK(nav->page.deferred_image_targets[i].node != NULL);
    }
    nav->page.deferred_image_count = 3;
    nav->page.image_continuation_pending = true;
    for (unsigned tick = 0; nav->page.image_continuation_pending && tick < 256; tick++)
        CHECK(navigation_run_deferred_image_work(nav));
    CHECK(!nav->page.image_continuation_pending && nav->page.images.count == 3
        && nav->page.images.stats.loaded == 1);
    CHECK(test_drawn_pictures(&nav->page.layout) == 3);
    for (size_t batch = 0; batch < 2; batch++) {
        char id[3] = {'m', (char) ('1' + batch), '\0'};
        lxb_dom_node_t *node = test_reader_find_id(
            lxb_dom_interface_node(nav->page.document.html), id);
        CHECK(node != NULL);
        ComputedStyle mask_style = style_for_node(&nav->page.stylesheet, node, NULL);
        nav->page.visual_batch_targets = budget_calloc(nav->budget, 1, sizeof(ImagePriorityTarget));
        CHECK(mask_style.mask_image != NULL && nav->page.visual_batch_targets != NULL);
        nav->page.visual_batch_targets[0] = (ImagePriorityTarget) {
            .node = node, .source = mask_style.mask_image,
            .kind = IMAGE_PRIORITY_KIND_MASK};
        nav->page.visual_batch_count = 1;
        nav->page.visual_batch_sheet_generation =
            nav->page.stylesheet.build_generation;
        for (unsigned tick = 0; tick < 4 && (nav->page.visual_batch_targets != NULL
                 || nav->page.visual_image_publication_pending); tick++)
            CHECK(navigation_run_background_resources(nav) == NAVIGATION_BACKGROUND_WORK_SUCCESS);
    }
    CHECK(nav->page.images.count == 5 && nav->page.images.stats.loaded == 2);
    CHECK(test_drawn_pictures(&nav->page.layout) == 5);
    CHECK(browser_engine_render_frame(engine, NULL));
    /* Intrinsic/block masks still need flow. Interrupt their
       publication before and during flow, including table growth with an
       already-retained image, and prove a later idle retry paints exactly. */
    static const char visual_html[] =
        "<!doctype html><title>Visual publication</title><h1>Icons</h1>"
        "<img id=kept width=32 height=32 src='https://i.ytimg.com/vi/TFTEST00001/default.jpg'>"
        "<img id=next width=32 height=32 alt='Next image' src='https://i.ytimg.com/vi/TFTEST00004/default.jpg'>"
        "<div id=m1 style='width:24px;height:24px;background:red;mask-image:url(https://i.ytimg.com/vi/TFTEST00002/default.jpg)'></div>"
        "<div id=m2 style='width:24px;height:24px;background:blue;mask-image:url(https://i.ytimg.com/vi/TFTEST00003/default.jpg)'></div>"
        "<div id=m3 style='width:24px;height:24px;background:green;mask-image:url(https://i.ytimg.com/vi/TFTEST00004/default.jpg)'></div>";
    for (unsigned mode = 0; mode < 4; mode++) {
        fetch_trace_end();
        CHECK(fetch_trace_replay_begin_response_keyed(replay, error, sizeof(error)));
        /* This fixture seeds one incumbent resource itself; only its later
           idle mask batch may use the replay transport. */
        nav->external_resources_enabled = false;
        CHECK(browser_engine_commit_html(engine, "https://i.ytimg.com/fixture/",
            visual_html, sizeof(visual_html) - 1u, true));
        nav = browser_engine_navigation(engine);
        CHECK(nav->page.images.count == 0);
        lxb_dom_node_t *kept = test_reader_find_id(
            lxb_dom_interface_node(nav->page.document.html), "kept");
        CHECK(kept != NULL && images_reserve_capacity(&nav->page.images, nav->budget, 1));
        unsigned char *rgba = budget_malloc(nav->budget, 4u * 4u * 4u);
        CHECK(rgba != NULL);
        memset(rgba, 255, 4u * 4u * 4u);
        nav->page.images.items[0] = (ImageResource) {
            .node = kept, .pixels = rgba, .width = 4, .height = 4,
            .source_width = 4, .source_height = 4, .owns_pixels = true};
        nav->page.images.count = 1;
        nav->page.images.stats.loaded = 1;
        CHECK(navigation_relayout(nav) && browser_engine_render_frame(engine, NULL));
        const DrawCommand *retained_commands = nav->page.layout.commands;
        navigation_enable_external_resources(nav, 16, 2u * MIB, 512u * 1024u,
            24, 4u * MIB, MIB, 4u * MIB, 1000);
        nav->page.resource_scheduler = fetch_scheduler_create_in_domain(nav->page.fetch_domain, 4, 4u * MIB);
        CHECK(nav->page.resource_scheduler != NULL);
        nav->page.visual_batch_targets = budget_calloc(nav->budget, 3, sizeof(ImagePriorityTarget));
        CHECK(nav->page.visual_batch_targets != NULL);
        for (size_t i = 0; i < 3; i++) {
            char id[3] = {'m', (char) ('1' + i), '\0'};
            lxb_dom_node_t *node = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), id);
            CHECK(node != NULL);
            ComputedStyle mask_style = style_for_node(&nav->page.stylesheet, node, NULL);
            CHECK(mask_style.mask_image != NULL);
            nav->page.visual_batch_targets[i] = (ImagePriorityTarget) {
                .node = node, .source = mask_style.mask_image,
                .kind = IMAGE_PRIORITY_KIND_MASK};
        }
        nav->page.visual_batch_count = 3;
        nav->page.visual_batch_sheet_generation =
            nav->page.stylesheet.build_generation;
        size_t before_image_relayouts = nav->performance.background_image_relayouts;
        if (mode == 3) {
            nav->page.deferred_image_targets = budget_calloc(nav->budget, 1, sizeof(ImagePriorityTarget));
            CHECK(nav->page.deferred_image_targets != NULL);
            nav->page.deferred_image_targets[0] = (ImagePriorityTarget) {
                .node = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "next"),
                .kind = IMAGE_PRIORITY_KIND_DOCUMENT, .retry_delay = 1};
            CHECK(nav->page.deferred_image_targets[0].node != NULL);
            nav->page.deferred_image_count = 1;
            nav->page.image_continuation_pending = true;
        }
        VisualPublicationProbe probe = {.navigation = nav, .mode = mode};
        TilefinchPlatformServices services = {.context = &probe, .cooperate = test_visual_publication_cooperate};
        tilefinch_platform_set_services(&services);
        NavigationBackgroundWorkOutcome outcome = navigation_run_background_resources(nav);
        tilefinch_platform_set_services(NULL);
        fprintf(stderr, "visual-publication mode=%u begins=%u loaded=%d retained=%d images=%zu targets=%p outcome=%d pending=%d cancelled=%d\n",
            mode, probe.begins, nav->page.loaded, nav->page.layout.commands == retained_commands,
            nav->page.images.count, (void *) nav->page.visual_batch_targets, outcome,
            nav->page.visual_image_publication_pending, nav->layout_build_cancelled);
        CHECK(probe.begins == 1 && nav->page.loaded
            && nav->page.layout.commands == retained_commands
            && nav->page.images.count == 4 && nav->page.visual_batch_targets == NULL);
        CHECK(outcome == (mode == 2 ? NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL : NAVIGATION_BACKGROUND_WORK_SUCCESS));
        CHECK(nav->page.visual_image_publication_pending == (mode != 2));
        const LayoutDocument *shown = browser_engine_render_metrics_view(engine)->layout;
        for (size_t i = 0; i < shown->count; i++)
            if (shown->commands[i].type == DRAW_IMAGE && shown->commands[i].image != NULL)
                CHECK(shown->commands[i].image == &nav->page.images.items[0]);
        CHECK(browser_engine_render_frame(engine, NULL));
        if (mode == 3) {
            CHECK(nav->performance.background_image_relayouts == before_image_relayouts
                && nav->page.visual_image_publication_age == 1);
            for (unsigned tick = 0; nav->page.visual_image_publication_pending && tick < 4; tick++)
                CHECK(navigation_run_background_resources(nav) == NAVIGATION_BACKGROUND_WORK_SUCCESS);
            CHECK(!nav->page.visual_image_publication_pending
                && nav->performance.background_image_relayouts == before_image_relayouts + 1);
            for (unsigned tick = 0; nav->page.image_continuation_pending && tick < 128; tick++)
                CHECK(navigation_run_deferred_image_work(nav));
            CHECK(!nav->page.image_continuation_pending && nav->page.images.count == 5
                && nav->performance.background_image_relayouts == before_image_relayouts + 1);
        }
        if (mode != 2) {
            if (mode != 3)
                CHECK(navigation_background_resources_pending(nav)
                    && navigation_run_background_resources(nav) == NAVIGATION_BACKGROUND_WORK_SUCCESS
                    && !nav->page.visual_image_publication_pending);
        } else CHECK(navigation_relayout(nav));
        CHECK(browser_engine_render_frame(engine, NULL));
        actual_pixels = browser_engine_framebuffer(engine, &count);
        actual = frame_checksum(actual_pixels, count);
        CHECK(navigation_relayout(nav) && browser_engine_render_frame(engine, NULL));
        reference = browser_engine_framebuffer(engine, &reference_count);
        CHECK(reference_count == count && actual == frame_checksum(reference, reference_count));
    }
    /* Fixed empty inline masks reserve their final paint geometry before
       download. Arrival (including a cancelled/retried publication) must
       keep the incumbent commands and match a fresh full-flow raster. */
    static const char fixed_mask_html[] =
        "<!doctype html><title>Fixed inline icons</title><p>Before "
        "<span id=m1 style='display:inline-block;width:24px;height:24px;background:red;mask-size:100% 100%;mask-image:url(https://i.ytimg.com/vi/TFTEST00002/default.jpg)'></span>"
        "<span id=m2 style='display:inline-block;width:24px;height:24px;background:blue;mask-image:url(https://i.ytimg.com/vi/TFTEST00003/default.jpg)'></span>"
        "<span id=m3 style='display:inline-block;width:24px;height:24px;background:green;mask-size:100% 100%;mask-image:url(https://i.ytimg.com/vi/TFTEST00004/default.jpg)'></span> after</p>";
    for (unsigned cancel = 0; cancel < 2; cancel++) {
        fetch_trace_end();
        CHECK(fetch_trace_replay_begin_response_keyed(replay, error, sizeof(error)));
        nav->external_resources_enabled = false;
        CHECK(browser_engine_commit_html(engine, "https://i.ytimg.com/fixture/",
            fixed_mask_html, sizeof(fixed_mask_html) - 1u, true));
        nav = browser_engine_navigation(engine);
        CHECK(nav->page.images.count == 0);
        size_t slots = 0;
        for (size_t i = 0; i < nav->page.layout.count; i++) {
            const DrawCommand *command = &nav->page.layout.commands[i];
            if (command->type == DRAW_IMAGE
                && (command->font_family & LAYOUT_IMAGE_SLOT_MASK) != 0) {
                CHECK(command->text != NULL && command->image == NULL
                    && command->width == 24 && command->height == 24);
                slots++;
            }
        }
        CHECK(slots == 3);
        const DrawCommand *commands = nav->page.layout.commands;
        int retained_height = nav->page.layout.height;
        size_t before_relayouts = nav->performance.background_image_relayouts;
        navigation_enable_external_resources(nav, 16, 2u * MIB, 512u * 1024u,
            24, 4u * MIB, MIB, 4u * MIB, 1000);
        nav->page.resource_scheduler = fetch_scheduler_create_in_domain(nav->page.fetch_domain, 4, 4u * MIB);
        CHECK(nav->page.resource_scheduler != NULL);
        nav->page.visual_batch_targets = budget_calloc(nav->budget, 3, sizeof(ImagePriorityTarget));
        CHECK(nav->page.visual_batch_targets != NULL);
        for (size_t i = 0; i < 3; i++) {
            char id[3] = {'m', (char) ('1' + i), '\0'};
            lxb_dom_node_t *node = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), id);
            ComputedStyle style = style_for_node(&nav->page.stylesheet, node, NULL);
            CHECK(node != NULL && style.mask_image != NULL);
            nav->page.visual_batch_targets[i] = (ImagePriorityTarget) {
                .node = node, .source = style.mask_image, .kind = IMAGE_PRIORITY_KIND_MASK};
        }
        nav->page.visual_batch_count = 3;
        nav->page.visual_batch_sheet_generation =
            nav->page.stylesheet.build_generation;
        VisualPublicationProbe probe = {.navigation = nav, .mode = 0};
        TilefinchPlatformServices services = {.context = &probe, .cooperate = test_visual_publication_cooperate};
        if (cancel) tilefinch_platform_set_services(&services);
        CHECK(navigation_run_background_resources(nav) == NAVIGATION_BACKGROUND_WORK_SUCCESS);
        tilefinch_platform_set_services(NULL);
        CHECK(nav->page.images.count == 3 && nav->page.layout.commands == commands
            && nav->page.visual_image_publication_pending == (cancel != 0));
        if (cancel)
            CHECK(probe.begins == 1
                && navigation_run_background_resources(nav) == NAVIGATION_BACKGROUND_WORK_SUCCESS);
        CHECK(!nav->page.visual_image_publication_pending
            && nav->page.layout.commands == commands
            && nav->page.layout.height == retained_height
            && nav->performance.background_image_relayouts == before_relayouts);
        for (size_t i = 0; i < nav->page.layout.count; i++) {
            const DrawCommand *command = &nav->page.layout.commands[i];
            if (command->type == DRAW_IMAGE
                && (command->font_family & LAYOUT_IMAGE_SLOT_MASK) != 0)
                CHECK(image_resource_available(command->image));
        }
        CHECK(browser_engine_render_frame(engine, NULL));
        actual_pixels = browser_engine_framebuffer(engine, &count);
        actual = frame_checksum(actual_pixels, count);
        CHECK(navigation_relayout(nav) && browser_engine_render_frame(engine, NULL));
        reference = browser_engine_framebuffer(engine, &reference_count);
        CHECK(reference_count == count && actual == frame_checksum(reference, reference_count)
            && nav->page.layout.height == retained_height);
    }
    /* The discovered single background behind an inline link can bind
       a square sprite in place. Exercise cancellation, stale resources and
       geometry that must still take the full-flow fallback. */
    enum {
        ICON_OK, ICON_FILTER, ICON_RATIO, ICON_SOURCE, ICON_STALE, ICON_REPEAT,
        ICON_LAYERS, ICON_CLONE
    };
    for (unsigned lane = ICON_OK; lane <= ICON_CLONE; lane++) {
        fetch_trace_end();
        CHECK(fetch_trace_replay_begin_response_keyed(replay, error, sizeof(error)));
        nav->external_resources_enabled = false;
        char html[768];
        int length = snprintf(html, sizeof(html),
            "<!doctype html><title>Link icon</title><p style='%s'>Before "
            "<a id=icon href='#end' style='background-image:"
            "url(https://i.ytimg.com/vi/TFTEST00002/default.jpg)%s;"
            "background-size:12px auto;background-position:75%% 50%%;"
            "background-repeat:%s;border:1px solid green;padding-right:16px;"
            "background-clip:padding-box;%s'>%s</a> after</p>",
            lane == ICON_FILTER ? "filter:invert(1)" : "width:160px",
            lane == ICON_LAYERS ? ",linear-gradient(red,blue)" : "",
            lane == ICON_REPEAT ? "repeat" : "no-repeat",
            lane == ICON_CLONE ? "box-decoration-break:clone" : "",
            lane == ICON_CLONE
                ? "one two three four five six seven eight nine ten eleven twelve"
                : "Sample");
        CHECK(length > 0 && (size_t) length < sizeof(html)
            && browser_engine_commit_html(engine, "https://i.ytimg.com/fixture/",
                html, (size_t) length, true));
        nav = browser_engine_navigation(engine);
        if (nav->page.layout_reuse == NULL)
            nav->page.layout_reuse = layout_reuse_cache_create(nav->budget);
        CHECK(nav->page.layout_reuse != NULL);
        layout_reuse_cache_record_unresolved_visuals(nav->page.layout_reuse, true);
        CHECK(navigation_relayout(nav));
        layout_reuse_cache_record_unresolved_visuals(nav->page.layout_reuse, false);
        CHECK(nav->page.images.count == 0
            && nav->page.layout.visual_priority_count == 1);
        if (lane == ICON_OK) {
            /* What a first complete layout finds is a batch the next pass
               loads as it stands. */
            nav->page.layout_provisional = true;
            nav->page.visual_discovery_pending = true;
            CHECK(navigation_complete_layout_sync(nav)
                && nav->page.visual_batch_count == 1);
        }
        const DrawCommand *commands = nav->page.layout.commands;
        size_t before_relayouts = nav->performance.background_image_relayouts;
        CHECK(browser_engine_render_frame(engine, NULL));
        const uint16_t *empty = browser_engine_framebuffer(engine, &count);
        uint64_t pending_hash = frame_checksum(empty, count);
        navigation_enable_external_resources(nav, 16, 2u * MIB, 512u * 1024u,
            24, 4u * MIB, MIB, 4u * MIB, 1000);
        nav->page.resource_scheduler = fetch_scheduler_create_in_domain(
            nav->page.fetch_domain, 4, 4u * MIB);
        if (lane == ICON_OK) {
            /* A stylesheet change drops the queued batch: the next look must
               search for what was revealed again. */
            uint64_t stamped = nav->page.visual_batch_sheet_generation;
            nav->page.visual_batch_sheet_generation = stamped + 1u;
            nav->page.viewport_images_pending = false;
            nav->page.image_reveal_look = false;
            nav->page.viewport_look_witness.valid = true;
            CHECK(navigation_run_background_resources(nav)
                    == NAVIGATION_BACKGROUND_WORK_SUCCESS
                && nav->page.visual_batch_count == 0
                && nav->page.images.count == 0
                && nav->page.viewport_images_pending
                && nav->page.image_reveal_look
                && !nav->page.viewport_look_witness.valid);
            nav->page.visual_batch_sheet_generation = stamped;
        }
        if (nav->page.visual_batch_targets == NULL)
            nav->page.visual_batch_targets = budget_malloc(
                nav->budget, sizeof(ImagePriorityTarget));
        CHECK(nav->page.resource_scheduler != NULL
            && nav->page.visual_batch_targets != NULL);
        nav->page.visual_batch_targets[0] = nav->page.layout.visual_priority_targets[0];
        nav->page.visual_batch_count = 1;
        if (lane != ICON_OK)
            nav->page.visual_batch_sheet_generation =
                nav->page.stylesheet.build_generation;
        VisualPublicationProbe probe = {.navigation = nav, .mode = 0};
        TilefinchPlatformServices services = {
            .context = &probe, .cooperate = test_visual_publication_cooperate};
        tilefinch_platform_set_services(&services);
        NavigationBackgroundWorkOutcome result = navigation_run_background_resources(nav);
        tilefinch_platform_set_services(NULL);
        CHECK(result == NAVIGATION_BACKGROUND_WORK_SUCCESS
            && nav->page.visual_image_publication_pending
            && nav->page.images.count == 1 && nav->page.layout.commands == commands);
        CHECK(browser_engine_render_frame(engine, NULL));
        empty = browser_engine_framebuffer(engine, &count);
        CHECK(frame_checksum(empty, count) == pending_hash);
        if (lane == ICON_RATIO) nav->page.images.items[0].source_width = 8;
        if (lane == ICON_SOURCE) nav->page.images.items[0].source_hash ^= 1u;
        if (lane == ICON_STALE) nav->page.layout.image_content_generation++;
        CHECK(navigation_run_background_resources(nav) == NAVIGATION_BACKGROUND_WORK_SUCCESS);
        CHECK(!nav->page.visual_image_publication_pending
            && nav->performance.background_image_relayouts
                == before_relayouts + (lane > ICON_FILTER));
        if (lane <= ICON_FILTER) CHECK(nav->page.layout.commands == commands);
        if (lane == ICON_FILTER) {
            bool filtered = false;
            for (size_t k = 0; k < nav->page.layout.count; k++)
                if (commands[k].type == DRAW_IMAGE && commands[k].image != NULL
                    && draw_command_filter_code(&commands[k]) != 0) filtered = true;
            CHECK(filtered);
        }
        CHECK(browser_engine_render_frame(engine, NULL));
        actual_pixels = browser_engine_framebuffer(engine, &count);
        actual = frame_checksum(actual_pixels, count);
        if (lane == ICON_OK) CHECK(actual != pending_hash);
        CHECK(navigation_relayout(nav) && browser_engine_render_frame(engine, NULL));
        reference = browser_engine_framebuffer(engine, &reference_count);
        CHECK(reference_count == count && actual == frame_checksum(reference, reference_count));
    }
    fetch_trace_end();
    for (size_t i = 0; i < 4; i++) {
        char file[256];
        snprintf(file, sizeof(file), "%s/%04zu.body", replay, i); unlink(file);
        snprintf(file, sizeof(file), "%s/%04zu.meta", replay, i); unlink(file);
    }
    unlink(trace_path); rmdir(replay);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_provider_scan_turns(void)
{
    char fixture[128], error[256] = {0};
    size_t source_length = 0, turns[2] = {0};
    CHECK(write_large_youtube_replay(fixture, &source_length));
    char path[256];
    snprintf(path, sizeof(path), "%s/0000.body", fixture);
    char *source = read_test_file(path, &source_length);
    CHECK(source != NULL);
    for (unsigned lane = 0; lane < 3; lane++) {
        Budget budget; budget_init(&budget, 16u * MIB);
        BrowserSession session;
        CHECK(browser_session_init(&session, &budget, 512u * 1024u)
            && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        static const char url[] = "https://www.youtube.com/results?search_query=ratchet";
        YoutubeLiteLoadJob *job = youtube_lite_load_begin(&budget, &session,
            url, 1u * MIB, 2000, error, sizeof(error));
        CHECK(job != NULL);
        ReadyPhaseProbe clock = {.ns = tilefinch_platform_monotonic_time_ns()};
        TilefinchPlatformServices services = {.context = &clock,
            .monotonic_time_ns = test_ready_phase_clock};
        if (lane == 2) services.cooperate = test_ready_phase_cancel;
        tilefinch_platform_set_services(&services);
        FetchPumpQuota quota = {.maximum_time_us = 10000u};
        YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
        for (size_t pump = 0; pump < 4096 && status == YOUTUBE_LITE_LOAD_PENDING; pump++) {
            YoutubeLiteLoadMetrics progress = {0};
            CHECK(youtube_lite_load_metrics(job, &progress));
            quota.maximum_time_us = lane == 0 && progress.requests_completed != 0 ? 1u : 10000u;
            status = youtube_lite_load_pump(job, &quota);
        }
        tilefinch_platform_set_services(NULL);
        YoutubeLiteLoadMetrics metrics = {0};
        CHECK(youtube_lite_load_metrics(job, &metrics)
            && metrics.maximum_transform_slice_bytes <= TEST_PROVIDER_SLICE_BYTES);
        if (lane == 2) {
            CHECK(status == YOUTUBE_LITE_LOAD_CANCELLED && clock.checkpoints == 1);
        } else {
            YoutubeLiteDocument actual = {0}, expected = {0};
            if (status != YOUTUBE_LITE_LOAD_SUCCEEDED)
                fprintf(stderr, "scan lane=%u status=%d error=%s\n", lane, status, youtube_lite_load_error(job));
            CHECK(status == YOUTUBE_LITE_LOAD_SUCCEEDED
                && youtube_lite_load_take_document(job, &actual)
                && youtube_lite_build_document(&budget, url, source, source_length,
                    &expected, error, sizeof(error)));
            CHECK(actual.html_length == expected.html_length
                && !memcmp(actual.html, expected.html, actual.html_length));
            turns[lane] = metrics.pump_calls - metrics.network_pumps;
            youtube_lite_document_destroy(&actual);
            youtube_lite_document_destroy(&expected);
        }
        youtube_lite_load_destroy(job);
        fetch_trace_end(); browser_session_destroy(&session);
        CHECK(budget.current == 0);
    }
    free(source); remove_large_youtube_replay(fixture);
    printf("provider-scan-turns single=%zu coalesced=%zu\n", turns[0], turns[1]);
    CHECK(turns[1] * 4u <= turns[0] * 3u);
    return 0;
}

static int test_cooperative_site_adapter_navigation(void)
{
    CHECK(test_provider_scan_turns() == 0);
    CHECK(test_cooperative_lockup_cards() == 0);
    CHECK(test_watch_metadata_reuse() == 0);
    /* A large watch response may put a useful description header before a
       long recommendation tail. Description does not display that tail. */
    for (unsigned description = 0; description < 2; description++) {
        Budget budget;
        budget_init(&budget, 16u * MIB);
        BrowserSession session;
        CHECK(browser_session_init(&session, &budget, 512u * 1024u));
        char fixture[128], error[256] = {0};
        size_t source_length = 0;
        CHECK(write_large_youtube_replay_configured(fixture, &source_length,
            "https://m.youtube.com/watch?v=TFTEST00001&bpctr=9999999999&has_verified=1", true)
            && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        const char *url = description
            ? "https://www.youtube.com/watch?v=TFTEST00001&tilefinch_view=description#description"
            : "https://www.youtube.com/watch?v=TFTEST00001";
        YoutubeLiteLoadJob *job = youtube_lite_load_begin(&budget, &session, url,
            1u * MIB, 2000, error, sizeof(error));
        CHECK(job != NULL);
        YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
        for (size_t pump = 0; pump < 4096 && status == YOUTUBE_LITE_LOAD_PENDING; pump++)
            status = youtube_lite_load_pump(job, NULL);
        if (status != YOUTUBE_LITE_LOAD_SUCCEEDED)
            fprintf(stderr, "large watch status=%d error=%s\n", status,
                youtube_lite_load_error(job));
        YoutubeLiteLoadMetrics metrics = {0};
        YoutubeLiteDocument actual = {0}, expected = {0};
        CHECK(status == YOUTUBE_LITE_LOAD_SUCCEEDED
            && youtube_lite_load_metrics(job, &metrics)
            && youtube_lite_load_take_document(job, &actual));
        char body_path[256];
        snprintf(body_path, sizeof(body_path), "%s/0000.body", fixture);
        char *source = read_test_file(body_path, &source_length);
        CHECK(source != NULL && youtube_lite_build_document(&budget, url, source,
            source_length, &expected, error, sizeof(error))
            && actual.html_length == expected.html_length
            && memcmp(actual.html, expected.html, actual.html_length) == 0
            && actual.result_count == expected.result_count);
        printf("provider-large-watch description=%u build-us=%llu slices=%zu bytes=%zu\n",
            description, (unsigned long long) metrics.build_us,
            metrics.build_slices, source_length);
        /* Chapter discovery adds one cooperatively sliced metadata pass.
           Retain the prior phase bounds rather than permitting unbounded work. */
        size_t chapter_slices = (source_length + 16u * 1024u - 1u)
            / (16u * 1024u) + 1u;
        CHECK(!description || metrics.build_slices < 80u + chapter_slices);
        CHECK(description || metrics.build_slices <= 114u + chapter_slices);
        if (!description) {
            youtube_lite_load_destroy(job);
            job = NULL;
            YoutubeLiteDocument warm = {0}, reference = {0};
            const char *expanded = "https://www.youtube.com/watch?v=TFTEST00001&tilefinch_view=description#description";
            uint64_t started = tilefinch_platform_monotonic_time_us();
            YoutubeLiteLoadJob *reuse = youtube_lite_load_begin(&budget, &session,
                expanded, 1u * MIB, 2000, error, sizeof(error));
            CHECK(reuse != NULL);
            status = YOUTUBE_LITE_LOAD_PENDING;
            for (size_t pump = 0; pump < 128 && status == YOUTUBE_LITE_LOAD_PENDING; pump++)
                status = youtube_lite_load_pump(reuse, NULL);
            CHECK(status == YOUTUBE_LITE_LOAD_SUCCEEDED
                && youtube_lite_load_metrics(reuse, &metrics)
                && youtube_lite_load_take_document(reuse, &warm)
                && metrics.document_cache_hits == 1 && metrics.requests_started == 0
                && metrics.body_bytes == 0 && metrics.build_slices < 10);
            printf("watch-reuse phase=large-warm-description elapsed-us=%llu build-us=%llu requests=%zu bytes=%zu steps=%zu\n",
                (unsigned long long) (tilefinch_platform_monotonic_time_us() - started),
                (unsigned long long) metrics.build_us, metrics.requests_started,
                metrics.body_bytes, metrics.build_slices);
            CHECK(youtube_lite_build_document(&budget, expanded, source, source_length,
                &reference, error, sizeof(error))
                && warm.html_length == reference.html_length
                && memcmp(warm.html, reference.html, warm.html_length) == 0);
            youtube_lite_document_destroy(&reference);
            youtube_lite_document_destroy(&warm);
            youtube_lite_load_destroy(reuse);
            reuse = youtube_lite_load_begin(&budget, &session, url,
                1u * MIB, 2000, error, sizeof(error));
            CHECK(reuse != NULL);
            status = YOUTUBE_LITE_LOAD_PENDING;
            for (size_t pump = 0; pump < 128 && status == YOUTUBE_LITE_LOAD_PENDING; pump++)
                status = youtube_lite_load_pump(reuse, NULL);
            CHECK(status == YOUTUBE_LITE_LOAD_SUCCEEDED
                && youtube_lite_load_metrics(reuse, &metrics)
                && youtube_lite_load_take_document(reuse, &warm)
                && metrics.document_cache_hits == 1 && metrics.requests_started == 0
                && warm.html_length == actual.html_length
                && !memcmp(warm.html, actual.html, actual.html_length));
            youtube_lite_document_destroy(&warm);
            youtube_lite_load_destroy(reuse);
        }
        free(source);
        youtube_lite_document_destroy(&expected);
        youtube_lite_document_destroy(&actual);
        youtube_lite_load_destroy(job);
        fetch_trace_end();
        browser_session_destroy(&session);
        remove_large_youtube_replay(fixture);
        CHECK(budget.current == 0);
    }
    /* Home must remain usable without fetching or inspecting a response,
       including when a replay contains a large identity-bearing response.
       Optional discovery is a separate idle job, not part of navigation. */
    for (unsigned has_identity = 0; has_identity < 2; has_identity++) {
        Budget identity_budget;
        budget_init(&identity_budget, 8u * MIB);
        BrowserSession identity_session;
        char fixture_path[128], identity_error[256] = {0};
        size_t source_bytes = 0;
        CHECK(write_large_youtube_replay_configured(fixture_path, &source_bytes,
            "https://m.youtube.com/", has_identity != 0));
        CHECK(browser_session_init(&identity_session, &identity_budget, 512u * 1024u)
            && fetch_trace_replay_begin(fixture_path, identity_error, sizeof(identity_error)));
        YoutubeLiteLoadJob *job = youtube_lite_load_begin(&identity_budget,
            &identity_session, "https://m.youtube.com/", 1u * MIB, 2000,
            identity_error, sizeof(identity_error));
        CHECK(job != NULL);
        YoutubeLiteLoadStatus job_status = YOUTUBE_LITE_LOAD_PENDING;
        for (size_t i = 0; i < 512 && job_status == YOUTUBE_LITE_LOAD_PENDING; i++) {
            job_status = youtube_lite_load_pump(job, NULL);
        }
        YoutubeLiteLoadMetrics identity_metrics = {0};
        YoutubeLiteDocument home = {0};
        CHECK(job_status == YOUTUBE_LITE_LOAD_SUCCEEDED
            && youtube_lite_load_metrics(job, &identity_metrics)
            && youtube_lite_load_take_document(job, &home)
            && strstr(home.html, "yt-search") != NULL);
        CHECK(identity_metrics.requests_started == 0u
            && identity_metrics.build_slices == 0u);
        YoutubeLiteResolverIdentity identity_result = {0};
        CHECK(!youtube_lite_resolver_identity_get(
            &identity_session, &identity_result));
        youtube_lite_document_destroy(&home);
        youtube_lite_load_destroy(job);
        fetch_trace_end();
        browser_session_destroy(&identity_session);
        remove_large_youtube_replay(fixture_path);
        CHECK(identity_budget.current == 0 && identity_budget.external_reserved == 0);
    }
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 512u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 8;
    config.resources.enabled = true;
    config.resources.web_fonts_enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char incumbent[] =
        "<!doctype html><title>Stable incumbent</title><body>old";
    static const char url[] =
        "https://www.youtube.com/watch?v=TFTEST00001"
        "&tilefinch_view=comments#comments";
    static const char fixture[] =
        TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-site-adapter-youtube";
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 37,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 1000
            },
            .maximum_parser_time_us = 1000
        }
    };
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://incumbent.test/", incumbent,
                 sizeof(incumbent) - 1, true)
          && fetch_trace_replay_begin(
                 fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, url, 1u * MIB, 1000, true)
          && browser_engine_pump_navigation(engine, &quota)
                 == BROWSER_NAVIGATION_JOB_PENDING);
    browser_engine_cancel_navigation(engine, "adapter cancellation test");
    CHECK(browser_engine_navigation_status(engine)
              == BROWSER_NAVIGATION_JOB_CANCELLED
          && strcmp(
                 browser_engine_navigation(engine)->page.document.title,
                 "Stable incumbent") == 0);
    fetch_trace_end();

    /* Rapid route changes must retire the candidate adapter completely and
       leave the incumbent usable. Vary the cancellation point across the
       transport and transform phases; this is the host equivalent of Back or
       a new search arriving while a watch page is still being assembled. */
    for (size_t cycle = 0; cycle < 24u; cycle++) {
        CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
              && browser_engine_begin_navigation_url(
                     engine, url, 1u * MIB, 1000, false));
        BrowserNavigationJobStatus cancelled_status =
            BROWSER_NAVIGATION_JOB_PENDING;
        size_t slices = 1u + cycle % 6u;
        for (size_t at = 0;
             at < slices
             && cancelled_status == BROWSER_NAVIGATION_JOB_PENDING;
             at++) {
            cancelled_status = browser_engine_pump_navigation(
                engine, &quota);
        }
        CHECK(cancelled_status == BROWSER_NAVIGATION_JOB_PENDING);
        browser_engine_cancel_navigation(
            engine, "rapid YouTube route cancellation test");
        BrowserEngineMetrics cancelled_metrics = {0};
        CHECK(browser_engine_navigation_status(engine)
                  == BROWSER_NAVIGATION_JOB_CANCELLED
              && browser_engine_metrics(engine, &cancelled_metrics)
              && cancelled_metrics.allocation_failures == 0
              && strcmp(
                     browser_engine_navigation(engine)->page.document.title,
                     "Stable incumbent") == 0);
        fetch_trace_end();
    }

    /* Optional continuation failure degrades to the watch page rather than
       discarding a valid primary response. Inject after begin so the already
       enqueued primary request is unaffected and the second enqueue consumes
       the deterministic failure. */
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, url, 1u * MIB, 1000, true));
    fetch_inject_failure_once(FETCH_INJECT_TIMEOUT);
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && strstr(
                 browser_engine_navigation(engine)->page.document.title,
                 "Cooperative fixture video") != NULL);
    fetch_trace_end();

    /* This assertion measures a cold fetch, not reuse from the failure case. */
    browser_session_site_adapter_document_cache_clear(browser_engine_session(engine));
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, url, 1u * MIB, 1000, true));
    status = test_pump_provider_navigation_cpu_paced(engine, &quota, 128);
    BrowserNavigationJobMetrics metrics = {0};
    CHECK(browser_engine_navigation_job_metrics(engine, &metrics));
    report_provider_navigation("watch", &metrics);
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED) {
        fprintf(stderr,
                "cooperative adapter failed: status=%d error=%s "
                "pumps=%zu body=%zu\n",
                (int) status, browser_engine_last_error(engine),
                metrics.pump_calls, metrics.load.body_bytes);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && metrics.pump_calls > 6
          && metrics.load.pump_calls > 4
          && metrics.load.body_bytes == 1190
          && metrics.maximum_transform_slice_bytes > 0
          && metrics.maximum_transform_slice_bytes
                 <= TEST_PROVIDER_SLICE_BYTES
          && metrics.maximum_transform_slice_us < UINT64_C(50000)
          && metrics.transform_slices > 6
          && metrics.maximum_irreducible_unit_us < UINT64_C(100000)
          && metrics.adapter_commit_us > 0
          && metrics.adapter_parse_us <= metrics.adapter_commit_us
          && metrics.adapter_style_us <= metrics.adapter_commit_us
          && metrics.adapter_resource_us <= metrics.adapter_commit_us
          && metrics.adapter_layout_us <= metrics.adapter_commit_us
          && metrics.adapter_runtime_us == 0
          && strstr(
                 browser_engine_navigation(engine)->page.document.title,
                 "Cooperative fixture video") != NULL
          && browser_engine_navigation(engine)->page.runtime == NULL
          && browser_engine_navigation(engine)->page.document.node_count > 20);
    const char *body_text = document_body_text(
        &browser_engine_navigation(engine)->page.document);
    CHECK(body_text != NULL
          && strstr(body_text, "Cooperative comment") != NULL
          && strstr(body_text, "Load more comments") == NULL);
    CHECK(test_navigation_fragment_visible(engine, "comments"));
    fetch_trace_end();

    /* Returning to details reuses parsed facts; an explicit Reload still
       fetches fresh metadata through both frontend and synchronous APIs. */
    static const char details_url[] =
        "https://www.youtube.com/watch?v=TFTEST00001&tilefinch_view=details";
    for (unsigned reload = 0; reload < 3; reload++) {
        CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
        if (reload == 2) {
            CHECK(browser_engine_load_url_with_limits(engine, details_url,
                1u * MIB, 1000, false));
        } else {
            CHECK(browser_engine_begin_navigation_url(engine, details_url,
                1u * MIB, 1000, reload == 0)
                && test_pump_provider_navigation_cpu_paced(engine, &quota, 128)
                    == BROWSER_NAVIGATION_JOB_SUCCEEDED);
            CHECK(browser_engine_navigation_job_metrics(engine, &metrics)
                && metrics.load.body_bytes == (reload ? 845u : 0u));
        }
        fetch_trace_end();
    }

    /* Exercise the provider's user-facing watch subroutes through complete
       BrowserEngine transactions. Description is primary-only, an ordinary
       watch exposes both optional views, and neither may inherit comments
       from the prior document. */
    static const char description_url[] =
        "https://www.youtube.com/watch?v=TFTEST00001"
        "&tilefinch_view=description#description";
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, description_url, 1u * MIB, 1000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    body_text = document_body_text(
        &browser_engine_navigation(engine)->page.document);
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && body_text != NULL
          && strstr(body_text, "A bounded fixture.") != NULL
          && strstr(body_text, "View full description") == NULL
          && strstr(body_text, "Cooperative comment") == NULL);
    CHECK(test_navigation_fragment_visible(engine, "description"));
    fetch_trace_end();

    /* The synchronous embedder's Back is history, not an explicit Reload. */
    CHECK(fetch_trace_replay_begin_response_keyed(fixture, error, sizeof(error))
        && browser_engine_history_move(engine, false));
    FetchTraceReplayStats history_replay = {0};
    CHECK(fetch_trace_replay_stats(&history_replay)
        && history_replay.request_count == 0
        && strcmp(browser_engine_navigation(engine)->page.document_url,
            details_url) == 0);
    fetch_trace_end();

    static const char watch_url[] =
        "https://www.youtube.com/watch?v=TFTEST00001";
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, watch_url, 1u * MIB, 1000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    body_text = document_body_text(
        &browser_engine_navigation(engine)->page.document);
    BrowserEngineMetrics route_metrics = {0};
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && browser_engine_metrics(engine, &route_metrics)
          && route_metrics.allocation_failures == 0
          && route_metrics.budget_peak < route_metrics.budget_limit
          && body_text != NULL
          && strstr(body_text, "View full description") != NULL
          && strstr(body_text, "View comments") != NULL
          && strstr(body_text, "Cooperative comment") == NULL);
    /* The play card is usable before its nonessential poster is fetched.
       Tiny inline action icons are ready without admitting that request. */
    CHECK(browser_engine_navigation(engine)->page.deferred_image_count > 0
          && browser_engine_navigation(engine)->performance.progressive_image_priority_nodes == 0
          && browser_engine_navigation(engine)->performance.progressive_image_priority_loaded
              == browser_engine_navigation(engine)->performance.markup_image_priority_nodes);
    for (size_t image = 0; image < browser_engine_navigation(engine)->page.images.count; image++)
        CHECK(browser_engine_navigation(engine)->page.images.items[image].node->local_name == LXB_TAG_SVG);
    ControllerAction watch_play = {0};
    CHECK(browser_engine_activate(engine, &watch_play)
          && watch_play.type == CONTROLLER_ACTION_NAVIGATE
          && watch_play.prefer_native_media
          && strcmp(watch_play.url, watch_url) == 0);
    fetch_trace_end();

    /* Activate the actual rendered links, including their fragments, rather
       than navigating to a hand-written subroute that omits the scroll target.
       Back must restore the clicked row, not re-apply the subroute's anchor. */
    static const char *const expansion_ids[] = { "description", "comments" };
    for (size_t expansion = 0; expansion < 2; expansion++) {
        NavigationSession *navigation = browser_engine_navigation(engine);
        lxb_dom_node_t *link = NULL;
        for (size_t at = 0; at < navigation->page.layout.link_count; at++) {
            const LinkRegion *region = &navigation->page.layout.links[at];
            if (region->url != NULL && strstr(region->url, "tilefinch_view=") != NULL
                && strstr(region->url, expansion_ids[expansion]) != NULL) {
                link = region->node;
                break;
            }
        }
        CHECK(link != NULL && browser_engine_focus_node(engine, link));
        int clicked_scroll = navigation_current(navigation)->scroll_y;
        ControllerAction expand = {0};
        CHECK(browser_engine_activate(engine, &expand)
            && expand.type == CONTROLLER_ACTION_NAVIGATE
            && !expand.prefer_native_media && strchr(expand.url, '#') != NULL
            && fetch_trace_replay_begin(fixture, error, sizeof(error))
            && browser_engine_begin_navigation_action(engine, &expand,
                                                      1u * MIB, 1000));
        status = BROWSER_NAVIGATION_JOB_PENDING;
        for (size_t pumps = 0; pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING; pumps++)
            status = browser_engine_pump_navigation(engine, &quota);
        BrowserNavigationJobMetrics expansion_metrics = {0};
        CHECK(browser_engine_navigation_job_metrics(engine, &expansion_metrics));
        report_provider_navigation(expansion_ids[expansion], &expansion_metrics);
        CHECK(expansion_metrics.adapter_document_cache_hits == 1);
        CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
            && test_navigation_fragment_visible(engine, expansion_ids[expansion])
            && browser_engine_render_frame(engine, NULL)
            && browser_engine_refresh_render_shell(engine)
            && test_navigation_fragment_visible(engine, expansion_ids[expansion]));
        /* Play from the expanded document, not just from the initial watch
           page. Its backing URL contains view/fragment state, but the native
           player must receive the canonical video and leave that document
           available as its rollback surface. */
        lxb_dom_node_t *expanded_play = NULL;
        for (size_t at = 0; at < navigation->page.layout.link_count; at++) {
            const LinkRegion *region = &navigation->page.layout.links[at];
            if (region->url != NULL && strcmp(region->url, watch_url) == 0
                && region->node != NULL
                && lxb_dom_element_has_attribute(
                       lxb_dom_interface_element(region->node),
                       (const lxb_char_t *) "data-tilefinch-provider-media",
                       sizeof("data-tilefinch-provider-media") - 1u)) {
                expanded_play = region->node;
                break;
            }
        }
        CHECK(expanded_play != NULL
            && browser_engine_focus_node(engine, expanded_play));
        uint64_t play_generation = navigation->generation;
        ControllerAction expanded_action = {0};
        CHECK(browser_engine_activate(engine, &expanded_action)
            && expanded_action.type == CONTROLLER_ACTION_NAVIGATE
            && expanded_action.prefer_native_media
            && strcmp(expanded_action.url, watch_url) == 0
            && navigation->generation == play_generation
            && !browser_engine_navigation_pending(engine));
        fetch_trace_end();
        CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
            && browser_engine_begin_navigation_history(engine, false, 1u * MIB, 1000));
        status = BROWSER_NAVIGATION_JOB_PENDING;
        for (size_t pumps = 0; pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING; pumps++)
            status = browser_engine_pump_navigation(engine, &quota);
        CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
            && navigation_current(navigation)->scroll_y == clicked_scroll);
        fetch_trace_end();
    }

    /* Same-site repeat navigation should reach the same result with bounded
       logical work and no accumulating page allocations. Wall-clock timing is
       deliberately not asserted: pump counts and transform slices are stable
       across noisy host runners and correspond to work on the PSP. */
    BrowserEngineMetrics repeat_baseline = {0};
    CHECK(browser_engine_metrics(engine, &repeat_baseline));
    size_t repeat_pump_ceiling = 0;
    size_t repeat_transform_ceiling = 0;
    for (size_t cycle = 0; cycle < 16u; cycle++) {
        CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
              && browser_engine_begin_navigation_url(
                     engine, watch_url, 1u * MIB, 1000, false));
        status = BROWSER_NAVIGATION_JOB_PENDING;
        for (size_t pumps = 0;
             pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING;
             pumps++) {
            status = browser_engine_pump_navigation(engine, &quota);
        }
        BrowserNavigationJobMetrics repeat_job = {0};
        BrowserEngineMetrics repeat_engine = {0};
        CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
              && navigation_entry_is_same_document(browser_engine_navigation(engine),
                     navigation_current(browser_engine_navigation(engine)))
              && browser_engine_navigation_job_metrics(engine, &repeat_job)
              && browser_engine_metrics(engine, &repeat_engine)
              && repeat_engine.allocation_failures == 0
              && repeat_engine.budget_current
                     <= repeat_baseline.budget_current + 8u * 1024u
              && repeat_engine.budget_active_allocations
                     <= repeat_baseline.budget_active_allocations + 8u);
        if (cycle == 0) {
            repeat_pump_ceiling = repeat_job.pump_calls + 2u;
            repeat_transform_ceiling = repeat_job.transform_slices + 2u;
        } else {
            CHECK(repeat_job.pump_calls <= repeat_pump_ceiling
                  && repeat_job.transform_slices
                         <= repeat_transform_ceiling);
        }
        fetch_trace_end();
    }

    /* Provider cards contain several LinkRegions per semantic anchor. Focus
       traversal and history store the anchor ordinal, not a text fragment. */
    BrowserController *youtube_controller =
        browser_engine_controller(engine);
    lxb_dom_node_t *youtube_play =
        youtube_controller == NULL ? NULL : youtube_controller->focus_node;
    CHECK(youtube_play != NULL
          && youtube_controller->focus_kind == CONTROLLER_FOCUS_LINK
          && lxb_dom_element_has_attribute(
                 lxb_dom_interface_element(youtube_play),
                 (const lxb_char_t *) "autofocus", 9));
    lxb_dom_node_t *youtube_search = NULL;
    for (size_t i = 0;
         youtube_controller != NULL
         && i < browser_engine_navigation(
                    engine)->page.layout.control_count; i++) {
        lxb_dom_node_t *node = browser_engine_navigation(
            engine)->page.layout.controls[i].node;
        size_t id_length = 0;
        const char *id = document_attribute(node, "id", &id_length);
        if (id != NULL && id_length == 9
            && memcmp(id, "yt-search", 9) == 0) {
            youtube_search = node;
            break;
        }
    }
    CHECK(youtube_search != NULL
          && browser_engine_focus_node(engine, youtube_search)
          && browser_engine_focus_node(engine, youtube_play));
    const LayoutNodeBox *youtube_play_box = layout_box_for_node(
        &browser_engine_navigation(engine)->page.layout, youtube_play);
    int youtube_focus_x = 0, youtube_focus_y = 0;
    int youtube_focus_width = 0, youtube_focus_height = 0;
    CHECK(youtube_play_box != NULL
          && controller_focused_rect(
                 youtube_controller, &youtube_focus_x, &youtube_focus_y,
                 &youtube_focus_width, &youtube_focus_height)
          && youtube_focus_x == youtube_play_box->x
          && youtube_focus_y == youtube_play_box->y
          && youtube_focus_width == youtube_play_box->width
          && youtube_focus_height == youtube_play_box->height);
    size_t play_fragments = 0;
    for (size_t i = 0;
         i < browser_engine_navigation(engine)->page.layout.link_count; i++) {
        if (browser_engine_navigation(engine)->page.layout.links[i].node
                == youtube_play) {
            play_fragments++;
        }
    }
    size_t raw_play_index = youtube_controller->focus_index;
    CHECK(play_fragments > 0
          && browser_engine_focus_move(engine, true)
          && youtube_controller->focus_node != youtube_play
          && browser_engine_focus_move(engine, false)
          && youtube_controller->focus_node == youtube_play);
    CHECK(browser_engine_scroll_by(engine, 83));
    const NavigationEntry *focused_watch =
        navigation_current(browser_engine_navigation(engine));
    CHECK(raw_play_index < browser_engine_navigation(engine)->page.layout.link_count
          && focused_watch != NULL
          && focused_watch->focus_kind == CONTROLLER_FOCUS_LINK
          && focused_watch->focus_index == raw_play_index
          && focused_watch->scroll_y > 0);
    int focused_watch_scroll = focused_watch->scroll_y;

    static const char away[] =
        "<!doctype html><title>Away</title><p>Temporary page";
    CHECK(browser_engine_commit_html(
              engine, "https://away.test/", away, sizeof(away) - 1u, true)
          && fetch_trace_replay_begin(fixture, error, sizeof(error))
          && browser_engine_begin_navigation_history(
                 engine, false, 1u * MIB, 1000));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    youtube_controller = browser_engine_controller(engine);
    focused_watch = navigation_current(browser_engine_navigation(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && browser_engine_last_navigation_return_target(engine)
                 == BROWSER_NAVIGATION_RETURN_FORWARD
          && focused_watch != NULL
          && focused_watch->scroll_y == focused_watch_scroll
          && youtube_controller->focus_kind == CONTROLLER_FOCUS_LINK
          && youtube_controller->focus_node != NULL
          && youtube_controller->focus_index
                 < browser_engine_navigation(engine)->page.layout.link_count
          && strstr(
                 browser_engine_navigation(engine)->page.layout.links[
                     youtube_controller->focus_index].url,
                 "watch?v=TFTEST00001") != NULL);
    fetch_trace_end();

    /* Once a normal provider page has supplied a validated API identity,
       search continuation should issue only the small POST.  This replay has
       no primary GET record, so any regression to re-fetching/re-decoding the
       mobile search page fails deterministically. */
    static const char continuation_fixture[] =
        TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-site-adapter-youtube-continuation";
    static const char continuation_url[] =
        "https://www.youtube.com/results?search_query=fixture"
        "&tilefinch_token=NEXT";
    CHECK(fetch_trace_replay_begin(
              continuation_fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, continuation_url, 1u * MIB, 1000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 64 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    metrics = (BrowserNavigationJobMetrics) {0};
    youtube_controller = browser_engine_controller(engine);
    CHECK(browser_engine_navigation_job_metrics(engine, &metrics)
          && status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && metrics.load.body_bytes == 317
          && metrics.transform_slices > 6
          && strstr(
              browser_engine_navigation(engine)->page.document.title,
              "fixture - YouTube") != NULL
          && browser_engine_navigation(engine)->page.document.node_count
                 > 10
          && youtube_controller != NULL
          && youtube_controller->focus_kind == CONTROLLER_FOCUS_LINK
          && youtube_controller->focus_node != NULL
          && lxb_dom_element_has_attribute(
                 lxb_dom_interface_element(youtube_controller->focus_node),
                 (const lxb_char_t *) "autofocus", 9));
    fetch_trace_end();

    /* Rejection invalidates the cached provider configuration and retries
       exactly once through the ordinary primary-page route. */
    static const char continuation_fallback_fixture[] =
        TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-site-adapter-youtube-continuation-fallback";
    CHECK(fetch_trace_replay_begin(
              continuation_fallback_fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, continuation_url, 1u * MIB, 1000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 96 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    metrics = (BrowserNavigationJobMetrics) {0};
    CHECK(browser_engine_navigation_job_metrics(engine, &metrics)
          && status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && metrics.load.body_bytes == 621
          && strstr(
              browser_engine_navigation(engine)->page.document.title,
              "fixture - YouTube") != NULL);
    fetch_trace_end();

    /* The home surface declares the search box as its entry point. Its
       `autofocus` has to survive markup generation intact, or the engine
       falls through to the first focusable node, which is the brand link
       above the box. */
    static const char home_fixture[] =
        TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-site-adapter-youtube-home";
    CHECK(fetch_trace_replay_begin(home_fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://www.youtube.com/", 1u * MIB, 1000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    youtube_controller = browser_engine_controller(engine);
    size_t home_focus_id_length = 0;
    const char *home_focus_id =
        youtube_controller == NULL || youtube_controller->focus_node == NULL
            ? NULL
            : document_attribute(
                  youtube_controller->focus_node, "id",
                  &home_focus_id_length);
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && youtube_controller != NULL
          && youtube_controller->focus_kind == CONTROLLER_FOCUS_CONTROL
          && home_focus_id != NULL
          && home_focus_id_length == 9
          && memcmp(home_focus_id, "yt-search", 9) == 0);
    fetch_trace_end();

    /* A realistically page-sized response must expose transport and CPU
       progress in separate bounded pumps. Repetitive padding keeps the
       fixture cheap on disk while forcing the same 768 KiB decode walk. */
    char large_fixture[128];
    size_t large_body_length = 0;
    CHECK(write_large_youtube_replay(
              large_fixture, &large_body_length));
    BrowserNavigationJobQuota large_quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 16u * 1024u,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 2000
            },
            .maximum_parser_time_us = 50000
        }
    };
    BrowserNavigationJobQuota build_cancel_quota = large_quota;
    build_cancel_quota.load.fetch.maximum_time_us = 1;
    char build_incumbent_title[256];
    snprintf(
        build_incumbent_title, sizeof(build_incumbent_title), "%s",
        browser_engine_navigation(engine)->page.document.title);
    CHECK(fetch_trace_replay_begin(
              large_fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
              engine,
              "https://www.youtube.com/results?search_query=ratchet",
              1u * MIB, 2000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 256 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(
            engine, &build_cancel_quota);
        BrowserNavigationJobMetrics progress = {0};
        if (browser_engine_navigation_job_metrics(engine, &progress)
            && progress.transform_slices >= 3u) break;
    }
    BrowserNavigationJobMetrics cancelled_build = {0};
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING
          && browser_engine_navigation_job_metrics(
              engine, &cancelled_build)
          && cancelled_build.transform_slices >= 3u
          && cancelled_build.transform_quota_overruns != 0);
    browser_engine_cancel_navigation(
        engine, "cooperative build cancellation test");
    CHECK(browser_engine_navigation_status(engine)
              == BROWSER_NAVIGATION_JOB_CANCELLED
          && strcmp(
              browser_engine_navigation(engine)->page.document.title,
              build_incumbent_title) == 0);
    fetch_trace_end();

    /* The result density is a browser preference, not a page-local link or
       query parameter. The adapter must apply it to an ordinary search URL. */
    CHECK(browser_engine_set_youtube_compact_results(engine, true));
    CHECK(fetch_trace_replay_begin(
              large_fixture, error, sizeof(error))
          && browser_engine_begin_navigation_url(
              engine,
              "https://www.youtube.com/results?search_query=ratchet",
              1u * MIB, 2000, true));
    status = test_pump_provider_navigation_cpu_paced(
        engine, &large_quota, 256);
    metrics = (BrowserNavigationJobMetrics) {0};
    lxb_dom_node_t *compact_body = document_body_node(
        &browser_engine_navigation(engine)->page.document);
    size_t compact_class_length = 0;
    const char *compact_class = compact_body == NULL ? NULL
        : document_attribute(
              compact_body, "class", &compact_class_length);
    CHECK(browser_engine_navigation_job_metrics(engine, &metrics));
    report_provider_navigation("search", &metrics);
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && metrics.load.body_bytes == large_body_length
          && metrics.pump_calls > 80
          && metrics.maximum_transform_slice_bytes > 0
          && metrics.maximum_transform_slice_bytes
                 <= TEST_PROVIDER_SLICE_BYTES
          && metrics.maximum_transform_slice_us < UINT64_C(50000)
          && metrics.transform_slices > 12
          && metrics.maximum_irreducible_unit_us < UINT64_C(100000)
          && compact_class != NULL
          && compact_class_length == strlen("compact-results")
          && memcmp(compact_class, "compact-results",
                    compact_class_length) == 0
          && strstr(
              browser_engine_navigation(engine)->page.document.title,
              "ratchet") != NULL);
    char focused_provider_url[NAVIGATION_URL_LIMIT] = {0};
    CHECK(browser_engine_focused_provider_media_url(
              engine, focused_provider_url,
              sizeof(focused_provider_url)));
    TilefinchVideoFocus observed = {0};
    TilefinchMediaAccess focus_access = {.engine = engine};
    char expected_id[YOUTUBE_VIDEO_ID_CAPACITY];
    CHECK(youtube_watch_url_video_id(focused_provider_url, expected_id));
    CHECK(youtube_observe_focus(&focus_access, &observed)
          && !strcmp(observed.video_id, expected_id)
          && !youtube_observe_focus(&focus_access, &observed));
    /* In-place link changes and repaired focus can reuse a region index. */
    observed.content_generation++;
    CHECK(youtube_observe_focus(&focus_access, &observed)
          && !strcmp(observed.video_id, expected_id));
    observed.focus_index++;
    CHECK(youtube_observe_focus(&focus_access, &observed));
    observed.focus_kind = CONTROLLER_FOCUS_NONE;
    CHECK(youtube_observe_focus(&focus_access, &observed));
    observed.focus_moves++;
    CHECK(youtube_observe_focus(&focus_access, &observed));
    ControllerAction compact_play = {0};
    CHECK(browser_engine_activate(engine, &compact_play)
          && compact_play.prefer_native_media
          && strcmp(focused_provider_url, compact_play.url) == 0
          && browser_engine_focus_direction(
                 engine, CONTROLLER_FOCUS_RIGHT));
    CHECK(!browser_engine_focused_provider_media_url(
              engine, focused_provider_url,
              sizeof(focused_provider_url))
          && focused_provider_url[0] == '\0');
    CHECK(youtube_observe_focus(&focus_access, &observed)
          && !observed.video_id[0]
          && !youtube_observe_focus(&focus_access, &observed));
    ControllerAction compact_details = {0};
    CHECK(browser_engine_activate(engine, &compact_details)
          && !compact_details.prefer_native_media
          && strstr(compact_play.url, "search_query=") == NULL
          && strstr(compact_details.url, "search_query=") != NULL
          && strlen(compact_play.url)
                 == (size_t) (strstr(
                         compact_details.url, "&search_query=")
                     - compact_details.url)
          && memcmp(compact_play.url, compact_details.url,
                    strlen(compact_play.url)) == 0
          && browser_engine_focus_direction(
                 engine, CONTROLLER_FOCUS_LEFT));
    ControllerAction compact_play_again = {0};
    CHECK(browser_engine_activate(engine, &compact_play_again)
          && compact_play_again.prefer_native_media
          && strcmp(compact_play_again.url, compact_play.url) == 0
          && browser_engine_focus_direction(
                 engine, CONTROLLER_FOCUS_DOWN));
    ControllerAction compact_next_play = {0};
    bool compact_next_activated = browser_engine_activate(
        engine, &compact_next_play);
    CHECK(compact_next_activated
          && compact_next_play.prefer_native_media
          && strcmp(compact_next_play.url, compact_play.url) != 0);
    /* The reported down/up/Cross journey must preserve the exact Play URL
       across scrolling and a render-shell replacement. No decoder/audio is
       started here: this pins the browser-to-native-player handoff. */
    for (unsigned round = 0; round < 12; round++) {
        CHECK(browser_engine_scroll_by(engine, 240));
        CHECK(navigation_current(browser_engine_navigation(engine))->scroll_y > 0);
        CHECK(browser_engine_render_frame(engine, NULL));
        CHECK(browser_engine_scroll_by(engine, -240));
        CHECK(browser_engine_render_frame(engine, NULL));
        size_t result_pixels_count = 0;
        const uint16_t *result_pixels = browser_engine_framebuffer(engine, &result_pixels_count);
        uint64_t before_focus_pixels = frame_checksum(result_pixels, result_pixels_count);
        CHECK(browser_engine_focus_direction(engine, CONTROLLER_FOCUS_UP));
        CHECK(browser_engine_render_frame(engine, NULL));
        result_pixels = browser_engine_framebuffer(engine, &result_pixels_count);
        CHECK(frame_checksum(result_pixels, result_pixels_count) != before_focus_pixels);
        if (round == 6) CHECK(browser_engine_refresh_render_shell(engine)
            && browser_engine_render_frame(engine, NULL));
        ControllerAction selected = {0};
        CHECK(browser_engine_activate(engine, &selected)
            && selected.type == CONTROLLER_ACTION_NAVIGATE
            && selected.prefer_native_media
            && strcmp(selected.url, compact_play.url) == 0
            && browser_engine_focused_provider_media_url(engine,
                focused_provider_url, sizeof(focused_provider_url))
            && strcmp(selected.url, focused_provider_url) == 0
            && browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
            && browser_engine_render_frame(engine, NULL));
        CHECK(browser_engine_activate(engine, &selected)
            && selected.prefer_native_media
            && strcmp(selected.url, compact_next_play.url) == 0);
    }
    fetch_trace_end();

    /* The exact repeated search is rebuilt from the two-entry, cookie-bound
       RAM cache. It must not consume another trace response or report any
       network work; the compact preference is part of the cache variant. */
    CHECK(browser_engine_begin_navigation_url(
              engine,
              "https://www.youtube.com/results?search_query=ratchet",
              1u * MIB, 2000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 32 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &large_quota);
    }
    BrowserNavigationJobMetrics cached_metrics = {0};
    CHECK(browser_engine_navigation_job_metrics(engine, &cached_metrics)
          && status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && cached_metrics.adapter_document_cache_hits == 1
          && cached_metrics.adapter_document_cache_stores == 0
          && cached_metrics.adapter_transport_samples == 0
          && cached_metrics.load.body_bytes == 0
          && strstr(
              browser_engine_navigation(engine)->page.document.title,
              "ratchet") != NULL);
    remove_large_youtube_replay(large_fixture);

    /* The provider's primary result action remains a canonical navigation URL
       with an explicit native-media preference. A frontend without the native
       route can ignore the hint and navigate; the adjacent Details action is
       deliberately unmarked. */
    static const char provider_actions[] =
        "<!doctype html><title>Provider results</title>"
        "<a autofocus data-tilefinch-provider-media "
        "href='https://www.youtube.com/watch?v=TFTEST00001'>"
        "<span><img alt='Preview'><span>Play</span></span></a>"
        "<a href='https://www.youtube.com/watch?v=TFTEST00001'>Details</a>";
    CHECK(browser_engine_commit_html(
        engine, "https://www.youtube.com/results?search_query=fixture",
        provider_actions, sizeof(provider_actions) - 1u, true));
    /* Untrusted commit_html documents must not be able to forge
       data-tilefinch-provider-media or trigger focus-dwell preresolve. */
    char untrusted_provider_url[NAVIGATION_URL_LIMIT] = {0};
    CHECK(!browser_engine_focused_provider_media_url(
        engine, untrusted_provider_url, sizeof(untrusted_provider_url)));
    /* Now mark the fixture as a trusted static provider adapter document
       (as navigation_commit_static_html does in production) to test
       autofocus and stale-region activation repair. */
    browser_engine_navigation(engine)->page.network_document = false;
    /* An incremental provider relayout may invalidate the controller's
       region index between autofocus and the user's first Cross press. The
       authored target is still unambiguous, so restoring it must allow that
       same press to activate Play instead of consuming a focus-only press. */
    BrowserController *provider_controller =
        browser_engine_controller(engine);
    CHECK(provider_controller != NULL);
    provider_controller->focus_kind = CONTROLLER_FOCUS_NONE;
    provider_controller->focus_index = 0;
    provider_controller->focus_node = NULL;
    provider_controller->focus_handle = 0;
    provider_controller->focus_link_url[0] = '\0';
    provider_controller->focus_link_url_length = 0;
    CHECK(browser_engine_restore_autofocus(engine));
    ControllerAction restored_provider_action = {0};
    CHECK(browser_engine_activate(engine, &restored_provider_action)
          && restored_provider_action.type == CONTROLLER_ACTION_NAVIGATE
          && restored_provider_action.prefer_native_media
          && strcmp(
                 restored_provider_action.url,
                 "https://www.youtube.com/watch?v=TFTEST00001") == 0);
    /* Also cover the narrower race: the press arrives with a stale region
       owner, activation discovers that it is gone, and the facade repairs
       authored autofocus before returning from that same call. */
    lxb_dom_node_t *retained_provider_node = provider_controller->focus_node;
    CHECK(retained_provider_node != NULL);
    provider_controller->focus_kind = CONTROLLER_FOCUS_LINK;
    provider_controller->focus_index = SIZE_MAX;
    provider_controller->focus_node = retained_provider_node;
    provider_controller->focus_handle = 0;
    provider_controller->focus_link_url[0] = '\0';
    provider_controller->focus_link_url_length = 0;
    char stale_focused_url[NAVIGATION_URL_LIMIT] = {0};
    CHECK(browser_engine_focused_provider_media_url(
              engine, stale_focused_url, sizeof(stale_focused_url))
          && strcmp(
                 stale_focused_url,
                 "https://www.youtube.com/watch?v=TFTEST00001") == 0);
    provider_controller->focus_node = NULL;
    ControllerAction stale_provider_action = {0};
    bool stale_provider_activated =
        browser_engine_activate(engine, &stale_provider_action);
    if (!stale_provider_activated
        || stale_provider_action.type != CONTROLLER_ACTION_NAVIGATE
        || !stale_provider_action.prefer_native_media) {
        fprintf(stderr,
                "stale provider activation: accepted=%d focus=%d index=%zu "
                "type=%d native=%d url=%s\n",
                stale_provider_activated ? 1 : 0,
                (int) provider_controller->focus_kind,
                provider_controller->focus_index,
                (int) stale_provider_action.type,
                stale_provider_action.prefer_native_media ? 1 : 0,
                stale_provider_action.url);
    }
    CHECK(stale_provider_activated
          && stale_provider_action.type == CONTROLLER_ACTION_NAVIGATE
          && stale_provider_action.prefer_native_media
          && strcmp(
                 stale_provider_action.url,
                 "https://www.youtube.com/watch?v=TFTEST00001") == 0);
    const LayoutDocument *provider_layout =
        &browser_engine_navigation(engine)->page.layout;
    lxb_dom_node_t *provider_node = NULL;
    for (size_t at = 0; at < provider_layout->link_count; at++) {
        lxb_dom_node_t *node = provider_layout->links[at].node;
        if (lxb_dom_element_has_attribute(
                lxb_dom_interface_element(node),
                (const lxb_char_t *) "data-tilefinch-provider-media",
                sizeof("data-tilefinch-provider-media") - 1u)) {
            provider_node = node;
            break;
        }
    }
    CHECK(provider_node != NULL
          && browser_engine_focus_node(engine, provider_node));
    ControllerAction provider_action = {0};
    bool provider_activated = browser_engine_activate(engine, &provider_action);
    if (!provider_activated
        || provider_action.type != CONTROLLER_ACTION_NAVIGATE
        || !provider_action.prefer_native_media
        || strcmp(
               provider_action.url,
               "https://www.youtube.com/watch?v=TFTEST00001") != 0) {
        fprintf(stderr,
                "provider action: activated=%d type=%d native=%d url=%s\n",
                provider_activated ? 1 : 0, (int) provider_action.type,
                provider_action.prefer_native_media ? 1 : 0,
                provider_action.url);
    }
    CHECK(provider_activated
          && provider_action.type == CONTROLLER_ACTION_NAVIGATE
          && provider_action.prefer_native_media
          && strcmp(
                 provider_action.url,
                 "https://www.youtube.com/watch?v=TFTEST00001") == 0);
    CHECK(browser_engine_focus_move(engine, true));
    ControllerAction details_action = {0};
    CHECK(browser_engine_activate(engine, &details_action)
          && details_action.type == CONTROLLER_ACTION_NAVIGATE
          && !details_action.prefer_native_media
          && strcmp(details_action.url, provider_action.url) == 0);

    /* Rapid Play/Details alternation must never turn the primary action into
       a document navigation, and cancelling a Details navigation must leave
       the result document and its controls immediately usable. Vary the
       cancellation point across transport and adapter transformation. */
    for (size_t cycle = 0; cycle < 16u; cycle++) {
        CHECK(browser_engine_focus_node(engine, provider_node));
        ControllerAction rapid_play = {0};
        CHECK(browser_engine_activate(engine, &rapid_play)
              && rapid_play.prefer_native_media
              && strcmp(rapid_play.url, provider_action.url) == 0
              && strcmp(browser_engine_navigation(engine)->page.document.title,
                        "Provider results") == 0
              && browser_engine_focus_move(engine, true));
        ControllerAction rapid_details = {0};
        CHECK(browser_engine_activate(engine, &rapid_details)
              && !rapid_details.prefer_native_media
              && strcmp(rapid_details.url, rapid_play.url) == 0
              && fetch_trace_replay_begin(fixture, error, sizeof(error))
              && browser_engine_begin_navigation_url(
                     engine, rapid_details.url, 1u * MIB, 1000, false));
        BrowserNavigationJobStatus rapid_status =
            BROWSER_NAVIGATION_JOB_PENDING;
        size_t slices = 1u + cycle % 6u;
        for (size_t at = 0;
             at < slices
             && rapid_status == BROWSER_NAVIGATION_JOB_PENDING; at++) {
            rapid_status = browser_engine_pump_navigation(engine, &quota);
        }
        CHECK(rapid_status == BROWSER_NAVIGATION_JOB_PENDING);
        browser_engine_cancel_navigation(
            engine, "rapid provider Details cancellation test");
        CHECK(browser_engine_navigation_status(engine)
                  == BROWSER_NAVIGATION_JOB_CANCELLED
              && strcmp(browser_engine_navigation(engine)->page.document.title,
                        "Provider results") == 0
              && browser_engine_focus_node(engine, provider_node));
        fetch_trace_end();
    }

    /* Ordinary documents use the same fragment rule, including a fragment
       inherited across a redirect. An autofocus header must not undo it on
       an idle turn. Exercise both synchronous and cooperative load APIs. */
    static const char anchored_html[] =
        "<!doctype html><title>Anchored destination</title>"
        "<input autofocus><div style='height:600px'>Introduction</div>"
        "<h2 id=target>Requested section</h2><div style='height:800px'>Body</div>";
    char anchor_fixture[128];
    CHECK(write_history_form_replay(anchor_fixture, anchored_html,
        sizeof(anchored_html) - 1u, "https://history-form.test/destination"));
    for (unsigned synchronous = 0; synchronous < 2; synchronous++) {
        CHECK(fetch_trace_replay_begin(anchor_fixture, error, sizeof(error)));
        const char *anchor_url = "https://history-form.test/search#target";
        if (synchronous) {
            CHECK(browser_engine_load_url_with_limits(engine, anchor_url,
                                                      1u * MIB, 1000, true));
        } else {
            CHECK(browser_engine_begin_navigation_url(engine, anchor_url,
                                                       1u * MIB, 1000, true));
            status = BROWSER_NAVIGATION_JOB_PENDING;
            for (size_t pumps = 0; pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING; pumps++)
                status = browser_engine_pump_navigation(engine, &quota);
            CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED);
        }
        CHECK(test_navigation_fragment_visible(engine, "target")
            && browser_engine_render_frame(engine, NULL));
        int anchor_scroll = navigation_current(browser_engine_navigation(engine))->scroll_y;
        for (unsigned idle = 0; idle < 8; idle++) {
            bool changed = false;
            (void) browser_engine_run_idle_work(engine, &changed);
        }
        CHECK(navigation_current(browser_engine_navigation(engine))->scroll_y == anchor_scroll);
        fetch_trace_end();
    }
    remove_large_youtube_replay(anchor_fixture);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static lxb_dom_node_t *test_reader_root_node(PocDocument *document);

static int test_google_search_compatibility_adapter(void)
{
    static const char url[] =
        "https://www.google.com/search?q=PSP%20%26%20games%22%3E";
    site_identity_reset();
    /* Live Google is tried first by default across Google domains. */
    CHECK(!site_adapter_handles_navigation("GET", url)
          && !site_adapter_handles_navigation(
                 "GET", "https://www.google.co.uk/search?q=PSP"));
    /* Once Google refuses a search, the compatibility adapter steps in. */
    site_identity_google_refused(NULL);
    (void) site_identity_take_google_refusal_note();
    CHECK(site_adapter_handles_navigation("GET", url)
          && site_adapter_handles_navigation(
                 "GET", "https://www.google.co.uk/search?q=PSP")
          && !site_adapter_navigation_requires_network("GET", url)
          && !site_adapter_handles_navigation(
                 "GET", "https://www.google.com/search?q=PSP&tilefinch_raw=1")
          && !site_adapter_handles_navigation(
                 "GET", "https://notgoogle.test/search?q=PSP"));

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL
          && browser_engine_begin_navigation_url(
                 engine, url, 64u * 1024u, 1000, true));
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0u;
         pumps < 32u && status == BROWSER_NAVIGATION_JOB_PENDING; pumps++) {
        status = browser_engine_pump_navigation(engine, NULL);
    }
    NavigationSession *navigation = browser_engine_navigation(engine);
    const char *body = navigation == NULL ? NULL
        : document_body_text(&navigation->page.document);
    lxb_dom_node_t *search = navigation == NULL ? NULL
        : actionable_find_id(&navigation->page.document, "compat-search");
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && navigation != NULL
          && strcmp(navigation->page.document.title, "Web search") == 0
          && navigation->page.runtime == NULL
          && body != NULL
          && strstr(body, "Google needs JavaScript") != NULL
          && strstr(body, "Search with DuckDuckGo") != NULL
          && strstr(body, "PSP & games\">") == NULL
          && search != NULL
          && browser_engine_focus_node(engine, search));
    ControllerAction action = {0};
    bool activated = browser_engine_activate(engine, &action);
    if (!activated || action.type != CONTROLLER_ACTION_FORM_SUBMIT
        || strstr(action.url, "duckduckgo") == NULL) {
        fprintf(stderr, "google compat activation=%d type=%d url=%s\n",
                activated ? 1 : 0, (int) action.type, action.url);
    }
    CHECK(activated
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strncmp(action.url, "https://lite.duckduckgo.com/lite/?q=",
                     sizeof("https://lite.duckduckgo.com/lite/?q=") - 1u) == 0
          && strstr(action.url, "PSP") != NULL
          && strstr(action.url, "games") != NULL);
    /* The keyboard's Done in its query field is Enter (Q7): the form's
       only text field, sent through its default button. */
    lxb_dom_node_t *query = actionable_find_id(
        &navigation->page.document, "compat-query");
    CHECK(query != NULL && browser_engine_focus_node(engine, query)
          && browser_engine_replace_text(engine, "psp", 3u)
          && browser_engine_keyboard_done_submits(engine));
    action = (ControllerAction) {0};
    CHECK(browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.url, "https://lite.duckduckgo.com/lite/?q=psp")
                 == 0);

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    site_identity_reset();
    return 0;
}

/* "Try Google anyway" (site_identity.h): the Google document presents one
   honest identity in its requests and realms, the opt-in marker never
   reaches the network, the opt-in persists, and refusals fall back. */
typedef struct {
    const char *url;
    const char *effective_url;
    long status;
    const char *content_type;
    const char *body;
    bool failed;
    const char *method;
    /* The response's Accept-CH value; NULL: none. */
    const char *accept_ch;
    const char *set_cookie;
    const char *request_body;
} GoogleIdentityRecord;

static bool write_google_identity_replay(
    char directory[128], const GoogleIdentityRecord *records, size_t count)
{
    snprintf(directory, 128, "/tmp/tilefinch-google-identity-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    char path[256];
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++) {
        const GoogleIdentityRecord *record = &records[i];
        size_t length = strlen(record->body);
        snprintf(path, sizeof(path), "%s/%04zu.body", directory, i);
        FILE *body = fopen(path, "wb");
        ok = body != NULL && fwrite(record->body, 1, length, body) == length;
        ok = body != NULL && fclose(body) == 0 && ok;
        snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i);
        FILE *meta = ok ? fopen(path, "wb") : NULL;
        ok = meta != NULL && fprintf(
            meta,
            "psp-http-trace=1\nmethod=%s\nurl=%s\n"
            "success=%d\nasync-delay-pumps=0\nexternal-cancel=0\n"
            "transport-timeout=0\nerror=%s\nstatus=%ld\nlength=%zu\n"
            "redirect-origin-tainted=0\n"
            "effective-url=%s\ncontent-type=%s\netag=\nlast-modified=\n"
            "cf-mitigated=\naccept-ch=%s\ncritical-ch=\nserver=gws\n"
            "cf-ray=\nset-cookie-count=%u\n",
            record->method == NULL ? "GET" : record->method,
            record->url, record->failed ? 0 : 1,
            record->failed ? "Invalid HTTP header field was received" : "",
            record->status, record->failed ? 0u : length,
            record->effective_url == NULL ? record->url
                                          : record->effective_url,
            record->content_type,
            record->accept_ch == NULL ? "" : record->accept_ch,
            record->set_cookie == NULL ? 0u : 1u) > 0;
        if (ok && record->set_cookie != NULL)
            ok = fprintf(meta, "set-cookie-0=%s\n", record->set_cookie) > 0;
        if (ok && record->request_body) {
            size_t bytes = strlen(record->request_body);
            /* Version 1 traces use the original nonstandard FNV offset. */
            uint64_t hash = fnv1a64(UINT64_C(1469598103934665603), record->request_body, bytes);
            ok = fprintf(meta, "request-body-length=%zu\nrequest-body-hash=%016llx\n",
                         bytes, (unsigned long long)hash) > 0;
        }
        ok = meta != NULL && fclose(meta) == 0 && ok;
    }
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    FILE *trace = ok ? fopen(path, "wb") : NULL;
    return trace != NULL && fprintf(
        trace, "psp-http-trace-clock=1\norigin-ms=1700000000000\n"
               "capture-complete=yes\nrecord-count=%zu\n", count) > 0
        && fclose(trace) == 0;
}

static void remove_records_replay(const char *directory, size_t count)
{
    char path[256];
    for (size_t i = 0; i < count; i++) {
        snprintf(path, sizeof(path), "%s/%04zu.body", directory, i);
        (void) unlink(path);
        snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i);
        (void) unlink(path);
    }
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    (void) unlink(path);
    (void) rmdir(directory);
}

/* The User-Agent replay saw for the latest request whose key is url, or
   NULL when no such request reached the transport. */
static const char *google_identity_replayed_user_agent(const char *url)
{
    TilefinchTestFaults *faults = tilefinch_test_faults();
    size_t capacity = sizeof(faults->replayed_requests)
        / sizeof(faults->replayed_requests[0]);
    unsigned count = faults->replayed_request_count;
    for (unsigned back = 0; back < count && back < capacity; back++) {
        size_t slot = (count - 1u - back) % capacity;
        if (strcmp(faults->replayed_requests[slot].url, url) == 0)
            return faults->replayed_requests[slot].user_agent;
    }
    return NULL;
}

static bool google_identity_replay_saw_marker(void)
{
    TilefinchTestFaults *faults = tilefinch_test_faults();
    size_t capacity = sizeof(faults->replayed_requests)
        / sizeof(faults->replayed_requests[0]);
    unsigned count = faults->replayed_request_count;
    for (unsigned back = 0; back < count && back < capacity; back++) {
        size_t slot = (count - 1u - back) % capacity;
        if (strstr(faults->replayed_requests[slot].url, "tilefinch_raw"))
            return true;
    }
    return false;
}

static BrowserNavigationJobStatus google_identity_pump(BrowserEngine *engine)
{
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0u;
         pumps < 4096u && status == BROWSER_NAVIGATION_JOB_PENDING; pumps++)
        status = browser_engine_pump_navigation(engine, NULL);
    return status;
}

static const char *google_identity_prepared_user_agent(
    const char *document_url, const char *target_url, bool navigation)
{
    static FetchPreparedPageRequest prepared;
    FetchPageSecurityContext security = {
        .document_url = document_url,
        .top_level_url = document_url
    };
    FetchPageRequestDescriptor descriptor = {
        .target_url = target_url,
        .method = "GET",
        .mode = navigation ? TILEFINCH_REQUEST_MODE_NAVIGATE
                           : TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = navigation ? TILEFINCH_DESTINATION_DOCUMENT
                                  : TILEFINCH_DESTINATION_SCRIPT,
        .top_level_navigation = navigation
    };
    if (!fetch_prepare_page_request(&security, &descriptor, &prepared, NULL))
        return "<refused>";
    const FetchRequest *request = fetch_prepared_page_request(&prepared);
    return request == NULL ? "<refused>" : request->user_agent;
}

static bool google_identity_same(const char *left, const char *right)
{
    return left == right
        || (left != NULL && right != NULL && strcmp(left, right) == 0);
}

static int test_google_search_identity(void)
{
    static const char google_ua[] = TILEFINCH_GOOGLE_USER_AGENT;
    site_identity_reset();

    /* Host scope, marker stripping, and the refusal classifier. */
    char stripped[256];
    CHECK(site_identity_google_host("https://www.google.com/search?q=a")
          && site_identity_google_host("https://google.com/")
          && site_identity_google_host("http://WWW.Google.com/x")
          && site_identity_google_host("https://www.google.co.uk/")
          && site_identity_google_host("https://google.de/search?q=a")
          && site_identity_google_host("https://www.google.com.au/")
          && !site_identity_google_host("https://www.google.com.evil.test/")
          && !site_identity_google_host("https://maps.google.com/")
          && !site_identity_google_host("https://www.google.com:8443/")
          && !site_identity_google_host("https://notgoogle.com/"));
    /* Live Google is tried first by default across Google domains. */
    CHECK(!site_identity_take_google_opt_in_marker(
              "https://www.google.com/search?q=PSP", stripped,
              sizeof(stripped))
          && !site_identity_take_google_opt_in_marker(
              "https://example.test/search?q=PSP&tilefinch_raw=1",
              stripped, sizeof(stripped))
          && site_identity_google_opted_in()
          && google_identity_same(site_identity_user_agent_override(
                 "https://www.google.com/search?q=PSP"), google_ua)
          && google_identity_same(site_identity_user_agent_override(
                 "https://www.google.co.uk/search?q=PSP"), google_ua));
    CHECK(site_identity_take_google_opt_in_marker(
              "https://www.google.com/search?tilefinch_raw=1&q=PSP&hl=en#top",
              stripped, sizeof(stripped))
          && strcmp(stripped, "https://www.google.com/search?q=PSP&hl=en#top")
                 == 0
          && site_identity_google_opted_in());
    CHECK(site_identity_take_google_opt_in_marker(
              "https://google.com/search?q=a&tilefinch_raw=1", stripped,
              sizeof(stripped))
          && strcmp(stripped, "https://google.com/search?q=a") == 0);
    CHECK(site_identity_take_google_opt_in_marker(
              "https://www.google.co.uk/search?q=a&tilefinch_raw=1", stripped,
              sizeof(stripped))
          && strcmp(stripped, "https://www.google.co.uk/search?q=a") == 0);
    CHECK(google_identity_same(site_identity_user_agent_override(
              "https://www.google.com/search?q=PSP"), google_ua)
          && site_identity_user_agent_override(
              "https://en.m.wikipedia.org/wiki/PSP") == NULL
          && strcmp(google_ua,
                    "Mozilla/5.0 (PlayStation Portable) Tilefinch/0.1") == 0);
    static const char search[] = "https://www.google.com/search?q=PSP";
    CHECK(!site_identity_google_refusal(search, search, 200,
                                        "text/html; charset=UTF-8", false)
          && site_identity_google_refusal(search, search, 429,
                                          "text/html", false)
          && site_identity_google_refusal(
                 search, "https://www.google.com/sorry/index?continue=x",
                 200, "text/html", false)
          && site_identity_google_refusal(
                 search, search, 200, "application/xhtml+xml; charset=UTF-8",
                 false)
          && site_identity_google_refusal(search, NULL, 0, NULL, true)
          && site_identity_google_refusal(
                 "https://www.google.com/sorry/index?continue=x", NULL, 200,
                 "text/html", false)
          && !site_identity_google_refusal(
                 "https://www.google.com/maps", NULL, 0, NULL, true)
          && !site_identity_google_refusal(
                 "https://example.test/search?q=a", NULL, 429, NULL, false));

    /* Request identity follows the top-level document; a top-level
       navigation follows its target. */
    CHECK(google_identity_same(google_identity_prepared_user_agent(
              "https://en.m.wikipedia.org/wiki/PSP", search, true),
              google_ua)
          && google_identity_prepared_user_agent(
              search, "https://en.m.wikipedia.org/wiki/PSP", true) == NULL
          && google_identity_same(google_identity_prepared_user_agent(
              search, "https://www.gstatic.com/og/probe.js", false),
              google_ua)
          && google_identity_same(google_identity_prepared_user_agent(
              search, "https://www.google.com/xjs/probe.js", false),
              google_ua)
          && google_identity_prepared_user_agent(
              "https://en.m.wikipedia.org/wiki/PSP",
              "https://www.google.com/xjs/probe.js", false) == NULL);
    site_identity_google_refused(search);
    char fallback[256];
    CHECK(!site_identity_google_opted_in()
          && google_identity_prepared_user_agent(
              "https://en.m.wikipedia.org/", search, true) == NULL
          && site_identity_take_google_fallback(fallback, sizeof(fallback))
          && strcmp(fallback, search) == 0
          && !site_identity_take_google_fallback(fallback, sizeof(fallback))
          && site_identity_take_google_refusal_note()
          && !site_identity_take_google_refusal_note());
    site_identity_reset();

    static const char google_page[] =
        "<!doctype html><title>Google probe</title><p>results</p><script>"
        "globalThis.workerIdentity='';"
        "try{const w=new Worker(URL.createObjectURL(new Blob(["
        "\"postMessage(navigator.userAgent+'|'+navigator.appVersion)\"])));"
        "w.onmessage=e=>{globalThis.workerIdentity=e.data};}catch(e){"
        "globalThis.workerIdentity='error:'+e;}"
        "fetch('https://www.google.com/gen_204?probe=fetch');"
        "fetch('https://www.gstatic.com/og/probe.js');"
        "</script>";
    static const char other_page[] =
        "<!doctype html><title>Other</title><p>elsewhere</p>"
        "<script>globalThis.other=1</script>";
    static const char wap_page[] =
        "<?xml version=\"1.0\"?><html><body>Update your browser</body></html>";
    static const char refusal_page[] =
        "<!doctype html><title>Sorry</title><p>unusual traffic</p>";
    const GoogleIdentityRecord records[] = {
        {.url = search, .status = 200, .content_type = "text/html",
         .body = google_page},
        {.url = "https://www.google.com/search?q=PSP&sei=abc",
         .status = 200, .content_type = "text/html", .body = google_page},
        {.url = "https://www.google.com/gen_204?probe=fetch", .status = 204,
         .content_type = "text/html", .body = ""},
        {.url = "https://www.google.com/gen_204?probe=beacon", .status = 204,
         .content_type = "text/html", .body = ""},
        {.url = "https://www.gstatic.com/og/probe.js", .status = 200,
         .content_type = "text/javascript", .body = "void 0;"},
        {.url = "https://other.test/", .status = 200,
         .content_type = "text/html", .body = other_page},
        {.url = "https://www.google.com/search?q=limited", .status = 429,
         .content_type = "text/html", .body = refusal_page},
        {.url = "https://www.google.com/search?q=wap", .status = 200,
         .content_type = "application/xhtml+xml; charset=UTF-8",
         .body = wap_page},
        {.url = "https://www.google.com/search?q=sorry",
         .effective_url =
             "https://www.google.com/sorry/index?continue=x&q=token",
         .status = 200, .content_type = "text/html", .body = refusal_page},
        {.url = "https://www.google.com/search?q=broken", .status = 429,
         .content_type = "", .body = "", .failed = true},
        {.url = "https://www.google.com/sorry/index?continue=y",
         .status = 200, .content_type = "text/html", .body = refusal_page}
    };
    size_t record_count = sizeof(records) / sizeof(records[0]);
    char replay[128];
    char error[256] = {0};
    CHECK(write_google_identity_replay(replay, records, record_count)
          && fetch_trace_replay_begin_response_keyed(
                 replay, error, sizeof(error)));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    memset(faults->replayed_requests, 0, sizeof(faults->replayed_requests));
    faults->replayed_request_count = 0;

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_set_defer_script_navigation(engine, true);
    NavigationSession *navigation = browser_engine_navigation(engine);

    /* Live Google is tried first by default; refusal switches to the
       compatibility page (DuckDuckGo first, Google with its warning), and
       "Try Google anyway" re-enables live Google with the marker stripped. */
    site_identity_google_refused(NULL);
    (void) site_identity_take_google_refusal_note();
    CHECK(browser_engine_begin_navigation_url(engine, search, 1u * MIB, 1000,
                                              true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    const char *body = document_body_text(&navigation->page.document);
    const char *duck = body == NULL ? NULL
        : strstr(body, "Search with DuckDuckGo");
    const char *google = body == NULL ? NULL
        : strstr(body, "Try Google anyway");
    CHECK(strcmp(navigation->page.document.title, "Web search") == 0
          && duck != NULL && google != NULL && duck < google
          && strstr(google, "Slower: Google runs a browser check first "
                    "(several seconds on the PSP), and Google may still "
                    "refuse.") != NULL
          && strstr(body, "didn't accept") == NULL
          && faults->replayed_request_count == 0);
    lxb_dom_node_t *try_google =
        actionable_find_id(&navigation->page.document, "compat-google");
    ControllerAction action = {0};
    CHECK(try_google != NULL && browser_engine_focus_node(engine, try_google)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strstr(action.url, "tilefinch_raw=1") != NULL);

    /* Choosing Google: the marker stays local, the session opts in, and
       the navigation, fetch, third-party script, beacon, and realms all
       present the Google identity. */
    CHECK(browser_engine_begin_navigation_action(engine, &action, 1u * MIB,
                                                 1000)
          && google_identity_pump(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    const NavigationEntry *entry = navigation_current(navigation);
    if (entry == NULL || strcmp(entry->url, search) != 0)
        fprintf(stderr, "google identity entry=%s error=%s\n",
                entry == NULL ? "(none)" : entry->url,
                browser_engine_last_error(engine));
    CHECK(site_identity_google_opted_in()
          && entry != NULL && strcmp(entry->url, search) == 0
          && strcmp(navigation->page.document_url, search) == 0
          && strcmp(navigation->page.document.title, "Google probe") == 0
          && !google_identity_replay_saw_marker()
          && google_identity_same(
                 google_identity_replayed_user_agent(search), google_ua)
          && navigation->page.runtime != NULL);
    for (unsigned tick = 0; tick < 16; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
              "if(!navigator.sendBeacon("
              "'https://www.google.com/gen_204?probe=beacon'))"
              "throw Error('beacon refused')",
              "<google-beacon>", &navigation->page.script_result));
    for (unsigned tick = 0; tick < 64
         && google_identity_replayed_user_agent(
                "https://www.google.com/gen_204?probe=beacon") == NULL;
         tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    const char *fetch_ua = google_identity_replayed_user_agent(
        "https://www.google.com/gen_204?probe=fetch");
    const char *script_ua = google_identity_replayed_user_agent(
        "https://www.gstatic.com/og/probe.js");
    const char *beacon_ua = google_identity_replayed_user_agent(
        "https://www.google.com/gen_204?probe=beacon");
    if (!google_identity_same(fetch_ua, google_ua)
        || !google_identity_same(script_ua, google_ua)
        || !google_identity_same(beacon_ua, google_ua))
        fprintf(stderr, "google identity fetch=%s script=%s beacon=%s\n",
                fetch_ua == NULL ? "(none)" : fetch_ua,
                script_ua == NULL ? "(none)" : script_ua,
                beacon_ua == NULL ? "(none)" : beacon_ua);
    CHECK(google_identity_same(fetch_ua, google_ua)
          && google_identity_same(script_ua, google_ua)
          && google_identity_same(beacon_ua, google_ua));
    if (!script_runtime_evaluate_diagnostic(navigation->page.runtime,
            "(()=>{const ua='" TILEFINCH_GOOGLE_USER_AGENT "';"
            "const app=ua.slice(8);"
            "if(navigator.userAgent!==ua)throw Error('ua '+navigator.userAgent);"
            "if(navigator.appVersion!==app)"
            "throw Error('app '+navigator.appVersion);"
            "if(workerIdentity!==ua+'|'+app)"
            "throw Error('worker '+workerIdentity);"
            "const d=navigator.userAgentData;"
            "if(d&&(d.platform!=='PlayStation Portable'"
            "||d.brands[0].brand!=='Tilefinch'))"
            "throw Error('uad '+JSON.stringify(d));})()",
            "<google-identity>", &navigation->page.script_result))
        fprintf(stderr, "google identity realm: %s\n",
                navigation->page.script_result.error);
    CHECK(navigation->page.script_result.error[0] == '\0');

    /* Google's own location.replace(...&sei=) reload keeps the identity. */
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
              "location.replace(location.href+'&sei=abc')",
              "<google-sei>", &navigation->page.script_result));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    char script_url[NAVIGATION_URL_LIMIT] = {0};
    bool record_history = true;
    CHECK(browser_engine_take_script_navigation(
              engine, script_url, sizeof(script_url), &record_history)
          && strcmp(script_url,
                    "https://www.google.com/search?q=PSP&sei=abc") == 0
          && browser_engine_begin_navigation_url(engine, script_url,
                                                 1u * MIB, 1000,
                                                 record_history)
          && google_identity_pump(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && google_identity_same(google_identity_replayed_user_agent(
                 script_url), google_ua)
          && script_runtime_evaluate_diagnostic(navigation->page.runtime,
              "if(navigator.userAgent!=='" TILEFINCH_GOOGLE_USER_AGENT "')"
              "throw Error(navigator.userAgent)",
              "<google-sei-realm>", &navigation->page.script_result));

    /* Other sites keep the shipping identity in requests and realms. */
    CHECK(browser_engine_begin_navigation_url(engine, "https://other.test/",
                                              1u * MIB, 1000, true));
    BrowserNavigationJobStatus other_status = google_identity_pump(engine);
    const char *other_ua =
        google_identity_replayed_user_agent("https://other.test/");
    if (other_status != BROWSER_NAVIGATION_JOB_SUCCEEDED
        || !google_identity_same(other_ua, TILEFINCH_BROWSER_USER_AGENT))
        fprintf(stderr, "other status=%d ua=%s error=%s\n", (int) other_status,
                other_ua == NULL ? "(none)" : other_ua,
                browser_engine_last_error(engine));
    CHECK(other_status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && google_identity_same(other_ua, TILEFINCH_BROWSER_USER_AGENT)
          && navigation->page.runtime != NULL
          && script_runtime_evaluate_diagnostic(navigation->page.runtime,
              "if(navigator.userAgent!=='" TILEFINCH_BROWSER_USER_AGENT "')"
              "throw Error(navigator.userAgent)",
              "<other-realm>", &navigation->page.script_result));

    /* Back to Google re-requests it with the Google identity. */
    unsigned before_back = faults->replayed_request_count;
    CHECK(browser_engine_begin_navigation_history(engine, false, 1u * MIB,
                                                  1000)
          && google_identity_pump(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && strncmp(navigation->page.document_url,
                     "https://www.google.com/search?q=PSP", 35) == 0);
    CHECK(faults->replayed_request_count != before_back
          && google_identity_same(google_identity_replayed_user_agent(
                 navigation->page.document_url), google_ua));
    CHECK(navigation->page.runtime == NULL
          || script_runtime_evaluate_diagnostic(navigation->page.runtime,
              "if(navigator.userAgent!=='" TILEFINCH_GOOGLE_USER_AGENT "')"
              "throw Error(navigator.userAgent)",
              "<google-back-realm>", &navigation->page.script_result));

    /* The opt-in persists: further searches go straight to Google. */
    CHECK(!site_adapter_handles_navigation(
              "GET", "https://www.google.com/search?q=limited"));

    /* Each refusal shape falls back to the compatibility page with its
       note and clears the opt-in. */
    static const char *const refused[] = {
        "https://www.google.com/search?q=limited",
        "https://www.google.com/search?q=wap",
        "https://www.google.com/search?q=sorry",
        "https://www.google.com/search?q=broken"
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        site_identity_google_opt_in();
        BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_FAILED;
        CHECK(browser_engine_begin_navigation_url(engine, refused[i],
                                                  1u * MIB, 1000, true));
        status = google_identity_pump(engine);
        body = document_body_text(&navigation->page.document);
        if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED || body == NULL
            || strstr(body, "Google didn't accept this search") == NULL)
            fprintf(stderr, "google refusal %s status=%d title=%s "
                    "error=%s\n", refused[i], (int) status,
                    navigation->page.document.title,
                    browser_engine_last_error(engine));
        CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
              && !site_identity_google_opted_in()
              && google_identity_same(google_identity_replayed_user_agent(
                     refused[i]), google_ua)
              && strcmp(navigation->page.document.title, "Web search") == 0
              && strcmp(navigation->page.document_url, refused[i]) == 0
              && body != NULL
              && strstr(body, "Google didn't accept this search") != NULL
              && strstr(body, "unusual traffic") == NULL
              && strstr(body, "Update your browser") == NULL);
    }
    /* A Google page navigating to the /sorry/ interstitial itself falls
       back to that page's search. */
    site_identity_google_opt_in();
    CHECK(browser_engine_begin_navigation_url(engine, search, 1u * MIB, 1000,
                                              true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && navigation->page.runtime != NULL
          && script_runtime_evaluate_diagnostic(navigation->page.runtime,
              "location.href='/sorry/index?continue=y'",
              "<google-sorry>", &navigation->page.script_result));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    CHECK(browser_engine_take_script_navigation(
              engine, script_url, sizeof(script_url), &record_history)
          && browser_engine_begin_navigation_url(engine, script_url,
                                                 1u * MIB, 1000,
                                                 record_history)
          && google_identity_pump(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    body = document_body_text(&navigation->page.document);
    CHECK(!site_identity_google_opted_in()
          && strcmp(navigation->page.document_url, search) == 0
          && body != NULL
          && strstr(body, "Google didn't accept this search") != NULL
          && strstr(body, "unusual traffic") == NULL);
    /* The note is shown once; the next search is the plain page. */
    CHECK(browser_engine_begin_navigation_url(
              engine, "https://www.google.com/search?q=again", 1u * MIB,
              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    body = document_body_text(&navigation->page.document);
    CHECK(body != NULL && strstr(body, "Try Google anyway") != NULL
          && strstr(body, "didn't accept") == NULL);

    /* The longest admitted query still fits the bounded page with the
       refusal note. */
    char worst[sizeof("https://www.google.com/search?q=") + 384];
    int used = snprintf(worst, sizeof(worst), "%s",
                        "https://www.google.com/search?q=");
    memset(worst + used, '"', 384u);
    worst[used + 384] = '\0';
    site_identity_google_refused(NULL);
    CHECK(browser_engine_begin_navigation_url(engine, worst, 1u * MIB, 1000,
                                              true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    body = document_body_text(&navigation->page.document);
    CHECK(strcmp(navigation->page.document.title, "Web search") == 0
          && body != NULL
          && strstr(body, "Google didn't accept this search") != NULL);

    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    remove_records_replay(replay, record_count);
    site_identity_reset();
    return 0;
}

/* accounts.google.com (site_identity.h): always the honest identity, for the
   navigation (decided per redirect hop), its subresources, its frames and
   its realms; every other host keeps the shipping one; Google refusing it
   returns accounts.google.com to the shipping identity and reloads once. */
static const char *accounts_identity_prepared(
    const char *top_level_url, const char *document_url,
    const char *target_url, TilefinchRequestDestination destination)
{
    static FetchPreparedPageRequest prepared;
    FetchPageSecurityContext security = {
        .document_url = document_url,
        .top_level_url = top_level_url
    };
    FetchPageRequestDescriptor descriptor = {
        .target_url = target_url,
        .method = "GET",
        .mode = destination == TILEFINCH_DESTINATION_FRAME
            ? TILEFINCH_REQUEST_MODE_NAVIGATE
            : TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = destination
    };
    if (!fetch_prepare_page_request(&security, &descriptor, &prepared, NULL))
        return "<refused>";
    const FetchRequest *request = fetch_prepared_page_request(&prepared);
    return request == NULL ? "<refused>" : request->user_agent;
}

/* The User-Agents replay saw for url, oldest first; returns their count. */
static unsigned accounts_identity_requests(const char *url,
                                           const char *agents[4])
{
    TilefinchTestFaults *faults = tilefinch_test_faults();
    size_t capacity = sizeof(faults->replayed_requests)
        / sizeof(faults->replayed_requests[0]);
    unsigned count = faults->replayed_request_count, found = 0;
    unsigned first = count > capacity ? count - (unsigned) capacity : 0u;
    for (unsigned i = first; i < count; i++) {
        size_t slot = i % capacity;
        if (strcmp(faults->replayed_requests[slot].url, url) != 0) continue;
        if (found < 4u) agents[found] = faults->replayed_requests[slot].user_agent;
        found++;
    }
    return found;
}

static void accounts_identity_clear_requests(void)
{
    TilefinchTestFaults *faults = tilefinch_test_faults();
    memset(faults->replayed_requests, 0, sizeof(faults->replayed_requests));
    faults->replayed_request_count = 0;
}

static bool accounts_identity_realm(ScriptRuntime *runtime, const char *ua,
                                    ScriptResult *result)
{
    char source[256];
    snprintf(source, sizeof(source),
             "if(navigator.userAgent!=='%s')throw Error(navigator.userAgent)",
             ua);
    bool ok = runtime != NULL && script_runtime_evaluate_diagnostic(
        runtime, source, "<accounts-identity>", result)
        && result->error[0] == '\0';
    if (!ok)
        fprintf(stderr, "accounts identity realm: %s\n",
                runtime == NULL ? "(no runtime)" : result->error);
    return ok;
}

static int test_google_accounts_identity(void)
{
    static const char google_ua[] = TILEFINCH_GOOGLE_USER_AGENT;
    static const char shipping_ua[] = TILEFINCH_BROWSER_USER_AGENT;
    static const char accounts[] =
        "https://accounts.google.com/v3/signin/identifier?flowName=Test";
    static const char youtube[] = "https://www.youtube.com/";
    static const char set_sid[] =
        "https://accounts.youtube.com/accounts/SetSID?ssdc=1";
    static const char sorry[] =
        "https://www.google.com/sorry/index?continue=z";
    site_identity_reset();

    /* Exact host, no opt-in. */
    CHECK(site_identity_accounts_host(accounts)
          && site_identity_accounts_host("http://ACCOUNTS.google.com/x")
          && !site_identity_accounts_host("https://accounts.google.com:8443/")
          && !site_identity_accounts_host(
                 "https://accounts.google.com.evil.test/")
          && !site_identity_accounts_host(set_sid)
          && !site_identity_accounts_host("https://myaccount.google.com/")
          && !site_identity_accounts_host("https://www.google.com/"));
    CHECK(site_identity_google_opted_in()
          && google_identity_same(site_identity_user_agent_override(accounts),
                                  google_ua)
          && site_identity_user_agent_override(set_sid) == NULL
          && site_identity_user_agent_override(youtube) == NULL
          && google_identity_same(site_identity_user_agent_override(
                 "https://www.google.com/search?q=PSP"), google_ua)
          && site_identity_user_agent_override(
                 "https://www.gstatic.com/_/probe.js") == NULL
          && site_identity_user_agent_derived(NULL)
          && site_identity_user_agent_derived(google_ua)
          && !site_identity_user_agent_derived(shipping_ua));

    /* A navigation follows its target; subresources and frames, and the
       requests a frame makes, follow the top-level document. */
    CHECK(google_identity_same(google_identity_prepared_user_agent(
              youtube, accounts, true), google_ua)
          && google_identity_prepared_user_agent(accounts, youtube, true)
                 == NULL
          && google_identity_prepared_user_agent(accounts, set_sid, true)
                 == NULL
          && google_identity_same(google_identity_prepared_user_agent(
              accounts, "https://www.gstatic.com/_/probe.js", false),
              google_ua)
          && google_identity_prepared_user_agent(
              youtube, "https://accounts.google.com/_/probe.js", false)
                 == NULL);
    CHECK(google_identity_same(accounts_identity_prepared(
              accounts, accounts, "https://accounts.google.com/_/bscframe",
              TILEFINCH_DESTINATION_FRAME), google_ua)
          && google_identity_same(accounts_identity_prepared(
              accounts, "https://accounts.google.com/_/bscframe",
              "https://www.gstatic.com/_/frame.js",
              TILEFINCH_DESTINATION_SCRIPT), google_ua)
          && accounts_identity_prepared(
              youtube, youtube, "https://accounts.google.com/_/bscframe",
              TILEFINCH_DESTINATION_FRAME) == NULL);

    /* The refusal classifier: stable signals only, by where the response
       landed. Only the rejection page carries a reason number. */
    unsigned reason = 99u;
    CHECK(site_identity_accounts_request(accounts, NULL)
          && !site_identity_accounts_request(youtube, accounts)
          && site_identity_accounts_request(sorry, accounts)
          && !site_identity_accounts_request(sorry, youtube)
          && !site_identity_accounts_request(
                 "https://www.google.com/search?q=a", accounts));
    CHECK(site_identity_accounts_refusal(true, accounts, 200, &reason)
              == SITE_IDENTITY_ACCOUNTS_ACCEPTED && reason == 0u
          && site_identity_accounts_refusal(true, accounts, 429, NULL)
              == SITE_IDENTITY_ACCOUNTS_RATE_LIMITED
          && site_identity_accounts_refusal(false, accounts, 429, NULL)
              == SITE_IDENTITY_ACCOUNTS_RATE_LIMITED
          && site_identity_accounts_refusal(true, set_sid, 429, NULL)
              == SITE_IDENTITY_ACCOUNTS_ACCEPTED
          && site_identity_accounts_refusal(false, youtube, 429, NULL)
              == SITE_IDENTITY_ACCOUNTS_ACCEPTED
          && site_identity_accounts_refusal(true, sorry, 200, &reason)
              == SITE_IDENTITY_ACCOUNTS_INTERSTITIAL && reason == 0u
          && site_identity_accounts_refusal(false, sorry, 200, NULL)
              == SITE_IDENTITY_ACCOUNTS_ACCEPTED
          && site_identity_accounts_refusal(
                 false, "https://accounts.google.com/sorry/index", 200, NULL)
              == SITE_IDENTITY_ACCOUNTS_INTERSTITIAL
          && site_identity_accounts_refusal(
                 true, "https://accounts.google.com/v3/signin/challenge/pwd",
                 200, NULL) == SITE_IDENTITY_ACCOUNTS_ACCEPTED);
    CHECK(site_identity_accounts_refusal(
              true, "https://accounts.google.com/v3/signin/rejected"
                    "?continue=https://www.youtube.com/&idnf=a@b.test"
                    "&rhlk=le&rrk=46&service=youtube", 200, &reason)
              == SITE_IDENTITY_ACCOUNTS_REJECTED && reason == 46u
          && site_identity_accounts_refusal(
                 false, "https://accounts.google.com/signin/rejected", 200,
                 &reason) == SITE_IDENTITY_ACCOUNTS_REJECTED && reason == 0u
          && site_identity_accounts_refusal(
                 true, "https://accounts.google.com/v3/signin/rejected"
                       "?xrrk=7&rrk=12345", 200, &reason)
              == SITE_IDENTITY_ACCOUNTS_REJECTED && reason == 0u
          && site_identity_accounts_refusal(
                 true, "https://accounts.google.com/v3/signin/rejected"
                       "?rrk=4a", 200, &reason)
              == SITE_IDENTITY_ACCOUNTS_REJECTED && reason == 0u
          && site_identity_accounts_refusal(
                 true, "https://accounts.google.com/v3/signin/rejected"
                       "?rrk=9999#rrk=1", 200, &reason)
              == SITE_IDENTITY_ACCOUNTS_REJECTED && reason == 9999u);

    /* A refusal never changes the identity: accounts.google.com keeps the
       honest one, and nothing is queued to load again. */
    char fallback[256];
    CHECK(google_identity_same(site_identity_user_agent_override(accounts),
                               google_ua)
          && !site_identity_take_google_fallback(fallback, sizeof(fallback))
          && !site_identity_take_google_refusal_note()
          && site_identity_google_opted_in());
    site_identity_google_opt_in();
    CHECK(google_identity_same(site_identity_user_agent_override(
              "https://www.google.com/search?q=PSP"), google_ua)
          && google_identity_same(
                 site_identity_user_agent_override(accounts), google_ua));
    site_identity_reset();

    /* Through the engine, with every redirect hop on the replay lane as the
       PSP's worker runs them. */
    static const char accounts_page[] =
        "<!doctype html><title>Sign in probe</title><p>identifier</p>"
        "<iframe src='https://accounts.google.com/_/bscframe'></iframe>"
        "<script>fetch('https://www.gstatic.com/_/probe.js');</script>";
    static const char frame_page[] =
        "<!doctype html><title>frame</title><script>"
        "fetch('https://accounts.google.com/_/frame-probe');</script>";
    static const char youtube_page[] =
        "<!doctype html><title>Set SID probe</title><p>handoff</p>"
        "<script>fetch('https://accounts.youtube.com/_/probe');</script>";
    static const char refusal_page[] =
        "<!doctype html><title>Refused</title><p>refused</p>";
    static const char limited[] =
        "https://accounts.google.com/v3/signin/identifier?flowName=Limited";
    static const char sorried[] =
        "https://accounts.google.com/v3/signin/identifier?flowName=Sorry";
    static const char identifier_post[] =
        "https://accounts.google.com/v3/signin/identifier?flowName=Post";
    static const char rejected[] =
        "https://accounts.google.com/v3/signin/rejected"
        "?continue=https://www.youtube.com/&idnf=someone@example.test"
        "&rhlk=le&rrk=46&service=youtube";
    const GoogleIdentityRecord records[] = {
        {.url = "https://redirect.test/signin", .effective_url = accounts,
         .status = 200, .content_type = "text/html", .body = accounts_page},
        {.url = accounts, .status = 200, .content_type = "text/html",
         .body = accounts_page},
        {.url = "https://www.gstatic.com/_/probe.js", .status = 200,
         .content_type = "text/javascript", .body = "void 0;"},
        {.url = "https://accounts.google.com/_/bscframe", .status = 200,
         .content_type = "text/html", .body = frame_page},
        {.url = "https://accounts.google.com/_/frame-probe", .status = 204,
         .content_type = "text/html", .body = ""},
        {.url = "https://accounts.google.com/ServiceLogin?service=test",
         .effective_url = set_sid, .status = 200,
         .content_type = "text/html", .body = youtube_page},
        {.url = set_sid, .status = 200, .content_type = "text/html",
         .body = youtube_page},
        {.url = "https://accounts.youtube.com/_/probe", .status = 204,
         .content_type = "text/html", .body = ""},
        {.url = limited, .status = 429, .content_type = "text/html",
         .body = refusal_page},
        {.url = sorried, .effective_url = sorry, .status = 200,
         .content_type = "text/html", .body = refusal_page},
        {.url = sorry, .status = 200, .content_type = "text/html",
         .body = refusal_page},
        {.url = identifier_post, .method = "POST",
         .effective_url = rejected, .status = 200,
         .content_type = "text/html", .body = refusal_page},
        {.url = identifier_post, .method = "POST",
         .effective_url = rejected, .status = 200,
         .content_type = "text/html", .body = refusal_page},
        {.url = rejected, .status = 200, .content_type = "text/html",
         .body = refusal_page}
    };
    size_t record_count = sizeof(records) / sizeof(records[0]);
    char replay[128];
    char error[256] = {0};
    CHECK(write_google_identity_replay(replay, records, record_count)
          && fetch_trace_replay_begin_response_keyed(
                 replay, error, sizeof(error)));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replay_lane_runs_page_hops = true;
    accounts_identity_clear_requests();

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_set_defer_script_navigation(engine, true);
    NavigationSession *navigation = browser_engine_navigation(engine);
    ScriptResult *result = &navigation->page.script_result;

    /* Into accounts.google.com from another host: the first hop keeps the
       shipping identity, the accounts hop and everything its document,
       frame and realms request use the honest one. */
    CHECK(browser_engine_begin_navigation_url(
              engine, "https://redirect.test/signin", 1u * MIB, 1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    for (unsigned tick = 0; tick < 64
         && (google_identity_replayed_user_agent(
                 "https://accounts.google.com/_/frame-probe") == NULL
             || google_identity_replayed_user_agent(
                 "https://www.gstatic.com/_/probe.js") == NULL);
         tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    const char *agents[4] = {0};
    const char *start_ua = google_identity_replayed_user_agent(
        "https://redirect.test/signin");
    const char *hop_ua = google_identity_replayed_user_agent(accounts);
    const char *script_ua = google_identity_replayed_user_agent(
        "https://www.gstatic.com/_/probe.js");
    const char *frame_ua = google_identity_replayed_user_agent(
        "https://accounts.google.com/_/bscframe");
    const char *frame_fetch_ua = google_identity_replayed_user_agent(
        "https://accounts.google.com/_/frame-probe");
    if (!google_identity_same(start_ua, shipping_ua)
        || !google_identity_same(hop_ua, google_ua)
        || !google_identity_same(script_ua, google_ua)
        || !google_identity_same(frame_ua, google_ua)
        || !google_identity_same(frame_fetch_ua, google_ua))
        fprintf(stderr, "accounts identity start=%s hop=%s script=%s "
                "frame=%s frame-fetch=%s url=%s error=%s\n",
                start_ua == NULL ? "(none)" : start_ua,
                hop_ua == NULL ? "(none)" : hop_ua,
                script_ua == NULL ? "(none)" : script_ua,
                frame_ua == NULL ? "(none)" : frame_ua,
                frame_fetch_ua == NULL ? "(none)" : frame_fetch_ua,
                navigation->page.document_url,
                browser_engine_last_error(engine));
    CHECK(strcmp(navigation->page.document_url, accounts) == 0
          && strcmp(navigation->page.document.title, "Sign in probe") == 0
          && google_identity_same(start_ua, shipping_ua)
          && google_identity_same(hop_ua, google_ua)
          && google_identity_same(script_ua, google_ua)
          && google_identity_same(frame_ua, google_ua)
          && google_identity_same(frame_fetch_ua, google_ua)
          && accounts_identity_realm(navigation->page.runtime, google_ua,
                                     result)
          && navigation->page.frame_count == 1u
          && accounts_identity_realm(navigation->page.frames[0]->runtime,
                                     google_ua, result));

    /* Out of accounts.google.com (YouTube's sign-in hands off through
       accounts.youtube.com): each hop takes its own host's identity. */
    accounts_identity_clear_requests();
    CHECK(browser_engine_begin_navigation_url(
              engine, "https://accounts.google.com/ServiceLogin?service=test",
              1u * MIB, 1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    for (unsigned tick = 0; tick < 64
         && google_identity_replayed_user_agent(
                "https://accounts.youtube.com/_/probe") == NULL; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    CHECK(strcmp(navigation->page.document_url, set_sid) == 0
          && google_identity_same(google_identity_replayed_user_agent(
                 "https://accounts.google.com/ServiceLogin?service=test"),
                 google_ua)
          && google_identity_same(google_identity_replayed_user_agent(
                 set_sid), shipping_ua)
          && google_identity_same(google_identity_replayed_user_agent(
                 "https://accounts.youtube.com/_/probe"), shipping_ua)
          && accounts_identity_realm(navigation->page.runtime, shipping_ua,
                                     result));

    /* HTTP 429 commits as Google sent it, asked for once with the honest
       identity, which accounts.google.com keeps. It is counted, with no
       notice: Google's page says what to do. */
    char report[2304];
    browser_engine_set_youtube_signin_diagnostics(engine, true);
    (void) browser_engine_take_youtube_login_events(engine);
    accounts_identity_clear_requests();
    CHECK(browser_engine_begin_navigation_url(engine, limited, 1u * MIB,
                                              1000, true));
    BrowserNavigationJobStatus status = google_identity_pump(engine);
    unsigned limited_count = accounts_identity_requests(limited, agents);
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED || limited_count != 1u)
        fprintf(stderr, "accounts 429 status=%d requests=%u error=%s\n",
                (int) status, limited_count,
                browser_engine_last_error(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED && limited_count == 1u
          && google_identity_same(agents[0], google_ua)
          && strcmp(navigation->page.document_url, limited) == 0
          && strcmp(navigation->page.document.title, "Refused") == 0
          && google_identity_same(
                 site_identity_user_agent_override(accounts), google_ua)
          && browser_engine_take_youtube_login_events(engine) == 0u
          && browser_engine_youtube_signin_report(engine, report,
                                                  sizeof(report))
          && strstr(report, "diagnostics v5\n") != NULL
          && strstr(report, "\naccounts-refusals=1 refusal-class=3 "
                            "refusal-reason=0\n") != NULL);

    /* A redirect to /sorry/: the same. */
    accounts_identity_clear_requests();
    CHECK(browser_engine_begin_navigation_url(engine, sorried, 1u * MIB,
                                              1000, true));
    status = google_identity_pump(engine);
    unsigned sorried_count = accounts_identity_requests(sorried, agents);
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED || sorried_count != 1u)
        fprintf(stderr, "accounts sorry status=%d requests=%u error=%s\n",
                (int) status, sorried_count,
                browser_engine_last_error(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED && sorried_count == 1u
          && google_identity_same(agents[0], google_ua)
          && accounts_identity_requests(sorry, agents) == 1u
          && strcmp(navigation->page.document_url, sorry) == 0
          && browser_engine_take_youtube_login_events(engine) == 0u
          && browser_engine_youtube_signin_report(engine, report,
                                                  sizeof(report))
          && strstr(report, "\naccounts-refusals=2 refusal-class=2 "
                            "refusal-reason=0\n") != NULL);

    /* Google's sign-in rejection after the identifier form is posted: the
       form goes once, Google's page commits, the engine raises the refusal
       notice, and the report carries the class and Google's reason number
       but nothing else from the address. Nothing is loaded again. */
    CHECK(browser_engine_begin_navigation_url(engine, accounts, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    (void) browser_engine_take_youtube_login_events(engine);
    accounts_identity_clear_requests();
    ControllerAction submit = {0};
    submit.type = CONTROLLER_ACTION_FORM_SUBMIT;
    snprintf(submit.url, sizeof(submit.url), "%s", identifier_post);
    snprintf(submit.method, sizeof(submit.method), "POST");
    snprintf(submit.content_type, sizeof(submit.content_type),
             "application/x-www-form-urlencoded");
    static const char submit_body[] =
        "identifier=someone%40example.test&bgresponse=!synthetic&at=1";
    submit.body_length = sizeof(submit_body) - 1u;
    memcpy(submit.body, submit_body, submit.body_length);
    CHECK(browser_engine_begin_navigation_action(engine, &submit, 1u * MIB,
                                                 1000));
    status = google_identity_pump(engine);
    unsigned post_count = accounts_identity_requests(identifier_post, agents);
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED || post_count != 1u)
        fprintf(stderr, "accounts rejected status=%d requests=%u error=%s\n",
                (int) status, post_count, browser_engine_last_error(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED && post_count == 1u
          && google_identity_same(agents[0], google_ua)
          && accounts_identity_requests(accounts, agents) == 0u
          && strcmp(navigation->page.document_url, rejected) == 0
          && strcmp(navigation->page.document.title, "Refused") == 0
          && google_identity_same(
                 site_identity_user_agent_override(accounts), google_ua)
          && browser_engine_take_youtube_login_events(engine)
                 == BROWSER_YOUTUBE_LOGIN_REFUSED
          && browser_engine_take_youtube_login_events(engine) == 0u
          && browser_engine_youtube_signin_report(engine, report,
                                                  sizeof(report))
          && strstr(report, "form-posts=1 token-kind=4 token-length=10 "
                            "post-target=3 ") != NULL
          && strstr(report, " post-landing=1\n") != NULL
          && strstr(report, "\naccounts-refusals=3 refusal-class=1 "
                            "refusal-reason=46\n") != NULL
          && strstr(report, "example.test") == NULL
          && strstr(report, "rhlk") == NULL
          && strstr(report, "youtube.com") == NULL);

    /* The lab's synchronous submission feeds the same counters and raises
       the same notice. */
    CHECK(browser_engine_load_url_with_limits(engine, accounts, 1u * MIB,
                                              1000, true));
    accounts_identity_clear_requests();
    CHECK(browser_engine_execute_action(engine, &submit, 1u * MIB, 1000)
          && accounts_identity_requests(identifier_post, agents) == 1u
          && google_identity_same(agents[0], google_ua)
          && strcmp(navigation->page.document_url, rejected) == 0
          && browser_engine_take_youtube_login_events(engine)
                 == BROWSER_YOUTUBE_LOGIN_REFUSED
          && browser_engine_youtube_signin_report(engine, report,
                                                  sizeof(report))
          && strstr(report, "form-posts=2 token-kind=4 token-length=10 "
                            "post-target=3 post-outcome=2 ") != NULL
          && strstr(report, " post-landing=1\n") != NULL
          && strstr(report, "\naccounts-refusals=4 refusal-class=1 "
                            "refusal-reason=46\n") != NULL);

    /* With the diagnostics off the notice is still raised, and there is no
       report to read. */
    browser_engine_set_youtube_signin_diagnostics(engine, false);
    CHECK(browser_engine_begin_navigation_url(engine, rejected, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && browser_engine_take_youtube_login_events(engine)
                 == BROWSER_YOUTUBE_LOGIN_REFUSED
          && !browser_engine_youtube_signin_report(engine, report,
                                                   sizeof(report)));

    fetch_trace_end();
    faults->replay_lane_runs_page_hops = false;
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    remove_records_replay(replay, record_count);
    site_identity_reset();
    return 0;
}

/* The redirect after the password form (issue 7, 0.1.51). The account site
   asks for client hints, so the password POST carries them; its redirect
   leaves for another origin, where the hints may not follow. The PSP worker
   refused that hop's request (hint names without the permission to send
   them), the hop waited out the whole request deadline and the load ended as
   "The site took too long to answer" with no HTTP status. The hop now runs,
   and the sign-in report says where a chain ended. */
static int test_accounts_password_redirect_chain(void)
{
    site_identity_reset();
    static const char password[] =
        "https://accounts.google.com/v3/signin/challenge/pwd?flowName=Chain";
    static const char password_post[] =
        "https://accounts.google.com/v3/signin/challenge/pwd"
        "?flowName=Chain&TL=synthetic";
    static const char set_sid[] =
        "https://accounts.youtube.com/accounts/SetSID?ssdc=1&sidt=synthetic";
    static const char refused_post[] =
        "https://accounts.google.com/v3/signin/challenge/pwd"
        "?flowName=Refused&TL=synthetic";
    static const char refused_step[] =
        "https://accounts.youtube.com/accounts/SetSID?ssdc=1&step=2";
    /* The worker refuses the hop after the redirect for good. */
    static const char unsupported_post[] =
        "https://accounts.google.com/v3/signin/challenge/pwd"
        "?flowName=Unsupported&TL=synthetic";
    static const char unsupported_step[] =
        "https://accounts.youtube.com/accounts/SetSID?ssdc=1&step=3";
    /* A redirect with cookies to a hop that never answers, on a host too
       long for the report to keep. */
    static const char unanswered_post[] =
        "https://accounts.google.com/v3/signin/challenge/pwd"
        "?flowName=Unanswered&TL=synthetic";
    static const char unanswered_step[] =
        "https://a-long-landing-host-name-for-the-sign-in-report"
        ".example.test/landed";
    static const char password_page[] =
        "<!doctype html><title>Password probe</title><p>Welcome</p>";
    static const char landed_page[] =
        "<!doctype html><title>Signed in probe</title><p>handoff</p>";
    static const char hints[] = "Sec-CH-UA-Arch, Sec-CH-UA-Model";
    const GoogleIdentityRecord records[] = {
        {.url = password, .status = 200, .content_type = "text/html",
         .body = password_page, .accept_ch = hints},
        {.url = password_post, .method = "POST", .effective_url = set_sid,
         .status = 200, .content_type = "text/html", .body = landed_page},
        {.url = set_sid, .status = 200, .content_type = "text/html",
         .body = landed_page},
        /* A chain whose second redirect leaves HTTPS: refused. */
        {.url = refused_post, .method = "POST",
         .effective_url = refused_step, .status = 200,
         .content_type = "text/html", .body = landed_page},
        {.url = refused_step,
         .effective_url = "http://plain.example.test/landed",
         .status = 200, .content_type = "text/html", .body = landed_page},
        {.url = unsupported_post, .method = "POST",
         .effective_url = unsupported_step, .status = 200,
         .content_type = "text/html", .body = landed_page},
        {.url = unsupported_step, .status = 200, .content_type = "text/html",
         .body = landed_page},
        {.url = unanswered_post, .method = "POST",
         .effective_url = unanswered_step, .status = 200,
         .content_type = "text/html", .body = landed_page},
        {.url = unanswered_step, .status = 0, .content_type = "",
         .body = "", .failed = true}
    };
    size_t record_count = sizeof(records) / sizeof(records[0]);
    char replay[128];
    char error[256] = {0};
    CHECK(write_google_identity_replay(replay, records, record_count)
          && fetch_trace_replay_begin_response_keyed(
                 replay, error, sizeof(error)));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replay_lane_runs_page_hops = true;

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    browser_engine_set_youtube_signin_diagnostics(engine, true);

    /* The password page: the account site's Accept-CH is remembered. */
    CHECK(browser_engine_begin_navigation_url(engine, password, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && strcmp(navigation->page.document.title, "Password probe") == 0);

    ControllerAction submit = {0};
    submit.type = CONTROLLER_ACTION_FORM_SUBMIT;
    snprintf(submit.url, sizeof(submit.url), "%s", password_post);
    snprintf(submit.method, sizeof(submit.method), "POST");
    snprintf(submit.content_type, sizeof(submit.content_type),
             "application/x-www-form-urlencoded");
    static const char submit_body[] =
        "identifier=someone%40example.test&Passwd=synthetic"
        "&bgresponse=!synthetic&at=1";
    submit.body_length = sizeof(submit_body) - 1u;
    memcpy(submit.body, submit_body, submit.body_length);
    const long timeout_ms = 1500;
    CHECK(browser_engine_begin_navigation_action(engine, &submit, 1u * MIB,
                                                 timeout_ms));
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    while (status == BROWSER_NAVIGATION_JOB_PENDING
           && tilefinch_platform_monotonic_time_us() - started_us
                  < UINT64_C(6000000))
        status = browser_engine_pump_navigation(engine, NULL);
    uint64_t elapsed_us = tilefinch_platform_monotonic_time_us() - started_us;
    char report[2560];
    bool reported = browser_engine_youtube_signin_report(
        engine, report, sizeof(report));
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED)
        fprintf(stderr, "password chain status=%d code=%s after %llu ms "
                        "error=%s\n", (int) status,
                tilefinch_diagnostic_code_name(
                    browser_engine_navigation_failure_code(engine)),
                (unsigned long long) (elapsed_us / 1000u),
                browser_engine_last_error(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          /* Not by waiting out the deadline. */
          && elapsed_us < (uint64_t) timeout_ms * 1000u
          && strcmp(navigation->page.document_url, set_sid) == 0
          && strcmp(navigation->page.document.title, "Signed in probe") == 0);
    CHECK(reported && strstr(report, "diagnostics v5\n") != NULL
          && strstr(report, "form-posts=1 token-kind=4 token-length=10 "
                            "post-target=2 post-outcome=2 ") != NULL
          /* No failure, one redirect followed, no failing hop or limit. */
          && strstr(report, "\npost-chain=0,1,0,0,0,") != NULL
          && strstr(report, ",1500\n") != NULL
          && strstr(report, "Passwd") == NULL
          && strstr(report, "synthetic") == NULL
          && strstr(report, "youtube.com") == NULL);

    /* A chain a redirect rule ends fails at once with that rule's own
       reason, never as a timeout, and the report names the hop, its host
       class and the rule. The form is posted once. */
    CHECK(browser_engine_begin_navigation_url(engine, password, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    accounts_identity_clear_requests();
    snprintf(submit.url, sizeof(submit.url), "%s", refused_post);
    CHECK(browser_engine_begin_navigation_action(engine, &submit, 1u * MIB,
                                                 timeout_ms));
    started_us = tilefinch_platform_monotonic_time_us();
    status = BROWSER_NAVIGATION_JOB_PENDING;
    while (status == BROWSER_NAVIGATION_JOB_PENDING
           && tilefinch_platform_monotonic_time_us() - started_us
                  < UINT64_C(6000000))
        status = browser_engine_pump_navigation(engine, NULL);
    elapsed_us = tilefinch_platform_monotonic_time_us() - started_us;
    const char *agents[4];
    unsigned posts = accounts_identity_requests(refused_post, agents);
    reported = browser_engine_youtube_signin_report(engine, report,
                                                    sizeof(report));
    if (status != BROWSER_NAVIGATION_JOB_FAILED || posts != 1u)
        fprintf(stderr, "refused chain status=%d posts=%u error=%s\n%s",
                (int) status, posts, browser_engine_last_error(engine),
                reported ? report : "");
    CHECK(status == BROWSER_NAVIGATION_JOB_FAILED && posts == 1u
          && elapsed_us < (uint64_t) timeout_ms * 1000u
          && browser_engine_navigation_failure_code(engine)
                 == TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED
          && strcmp(navigation->page.document_url, password) == 0);
    CHECK(reported
          /* The status is the refused redirect's own. */
          && strstr(report, "post-target=2 post-outcome=3 "
                            "post-http-status=302 post-landing=2\n") != NULL
          /* Class 7: a redirect rule. One redirect was followed; the
             response that ended the chain came from hop 1 (the POST is hop
             0), on accounts.youtube.com (host class 3); limit 4: a target
             the redirect rules refuse. */
          && strstr(report, "\npost-chain=7,1,1,3,4,") != NULL
          && strstr(report, ",1500\n") != NULL);

    /* A hop the worker can never carry fails at once, never by waiting out
       the deadline, and it is not a network failure: the page reads
       "Something went wrong", not "Check Wi-Fi". */
    faults->replay_lane_unsupported_url = unsupported_step;
    unsigned chain[12] = {0};
    CHECK(browser_engine_begin_navigation_url(engine, password, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    accounts_identity_clear_requests();
    snprintf(submit.url, sizeof(submit.url), "%s", unsupported_post);
    CHECK(browser_engine_begin_navigation_action(engine, &submit, 1u * MIB,
                                                 timeout_ms));
    started_us = tilefinch_platform_monotonic_time_us();
    status = BROWSER_NAVIGATION_JOB_PENDING;
    while (status == BROWSER_NAVIGATION_JOB_PENDING
           && tilefinch_platform_monotonic_time_us() - started_us
                  < UINT64_C(6000000))
        status = browser_engine_pump_navigation(engine, NULL);
    elapsed_us = tilefinch_platform_monotonic_time_us() - started_us;
    faults->replay_lane_unsupported_url = NULL;
    posts = accounts_identity_requests(unsupported_post, agents);
    reported = browser_engine_youtube_signin_report(engine, report,
                                                    sizeof(report));
    const char *line = reported ? strstr(report, "\npost-chain=") : NULL;
    bool parsed = line != NULL && sscanf(
        line, "\npost-chain=%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u",
        &chain[0], &chain[1], &chain[2], &chain[3], &chain[4], &chain[5],
        &chain[6], &chain[7], &chain[8], &chain[9], &chain[10],
        &chain[11]) == 12;
    if (status != BROWSER_NAVIGATION_JOB_FAILED || posts != 1u
        || browser_engine_navigation_failure_code(engine)
               != TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED)
        fprintf(stderr, "unsupported hop status=%d posts=%u code=%s after "
                        "%llu ms error=%s\n%s", (int) status, posts,
                tilefinch_diagnostic_code_name(
                    browser_engine_navigation_failure_code(engine)),
                (unsigned long long) (elapsed_us / 1000u),
                browser_engine_last_error(engine), reported ? report : "");
    CHECK(status == BROWSER_NAVIGATION_JOB_FAILED && posts == 1u
          && elapsed_us < (uint64_t) timeout_ms * 1000u / 2u
          && browser_engine_navigation_failure_code(engine)
                 == TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED);
    /* Class 7, limit 6 (a request the transport cannot carry), on hop 1 at
       accounts.youtube.com, which never answered. */
    CHECK(parsed && strstr(report, "post-http-status=0 ") != NULL
          && chain[0] == 7u && chain[1] == 1u && chain[2] == 1u
          && chain[3] == 3u && chain[4] == 6u && chain[5] == 0u
          && chain[6] == 0u && chain[9] == 0u && chain[11] == 1500u);

    /* A redirect that set cookies, then a hop that never answered: that
       hop's numbers are zero, not the redirect's, and a host too long to
       keep reads as any other host (class 5). */
    faults->replay_lane_redirect_cookies = 3u;
    CHECK(browser_engine_begin_navigation_url(engine, password, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    snprintf(submit.url, sizeof(submit.url), "%s", unanswered_post);
    CHECK(browser_engine_begin_navigation_action(engine, &submit, 1u * MIB,
                                                 timeout_ms));
    started_us = tilefinch_platform_monotonic_time_us();
    status = BROWSER_NAVIGATION_JOB_PENDING;
    while (status == BROWSER_NAVIGATION_JOB_PENDING
           && tilefinch_platform_monotonic_time_us() - started_us
                  < UINT64_C(6000000))
        status = browser_engine_pump_navigation(engine, NULL);
    faults->replay_lane_redirect_cookies = 0u;
    reported = browser_engine_youtube_signin_report(engine, report,
                                                    sizeof(report));
    line = reported ? strstr(report, "\npost-chain=") : NULL;
    parsed = line != NULL && sscanf(
        line, "\npost-chain=%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u",
        &chain[0], &chain[1], &chain[2], &chain[3], &chain[4], &chain[5],
        &chain[6], &chain[7], &chain[8], &chain[9], &chain[10],
        &chain[11]) == 12;
    if (!parsed || chain[3] != 5u || chain[5] != 0u || chain[6] != 0u)
        fprintf(stderr, "unanswered hop status=%d error=%s\n%s",
                (int) status, browser_engine_last_error(engine),
                reported ? report : "");
    CHECK(status == BROWSER_NAVIGATION_JOB_FAILED && parsed
          && chain[0] != 0u && chain[0] != 7u
          && chain[1] == 1u && chain[2] == 1u && chain[3] == 5u
          /* The hop's own header bytes, Set-Cookie fields and first byte. */
          && chain[5] == 0u && chain[6] == 0u && chain[9] == 0u
          /* The chain's: the redirect's three cookies. */
          && chain[7] > 0u && chain[8] == 3u);

    /* A redirect whose cookies would take the chain past the transport's
       capacity is not followed with some of them dropped: the chain ends
       there, on the redirect's own hop, under the cookie rule. */
    faults->replay_lane_redirect_cookies = FETCH_RESPONSE_COOKIE_CAPACITY + 1u;
    CHECK(browser_engine_begin_navigation_url(engine, password, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    accounts_identity_clear_requests();
    CHECK(browser_engine_begin_navigation_action(engine, &submit, 1u * MIB,
                                                 timeout_ms));
    started_us = tilefinch_platform_monotonic_time_us();
    status = BROWSER_NAVIGATION_JOB_PENDING;
    while (status == BROWSER_NAVIGATION_JOB_PENDING
           && tilefinch_platform_monotonic_time_us() - started_us
                  < UINT64_C(6000000))
        status = browser_engine_pump_navigation(engine, NULL);
    faults->replay_lane_redirect_cookies = 0u;
    reported = browser_engine_youtube_signin_report(engine, report,
                                                    sizeof(report));
    line = reported ? strstr(report, "\npost-chain=") : NULL;
    parsed = line != NULL && sscanf(
        line, "\npost-chain=%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u",
        &chain[0], &chain[1], &chain[2], &chain[3], &chain[4], &chain[5],
        &chain[6], &chain[7], &chain[8], &chain[9], &chain[10],
        &chain[11]) == 12;
    if (!parsed || chain[0] != 7u || chain[4] != 5u)
        fprintf(stderr, "cookie overflow status=%d error=%s\n%s",
                (int) status, browser_engine_last_error(engine),
                reported ? report : "");
    CHECK(status == BROWSER_NAVIGATION_JOB_FAILED && parsed
          && accounts_identity_requests(unanswered_step, agents) == 0u
          && chain[0] == 7u && chain[1] == 0u && chain[2] == 0u
          && chain[3] == 1u && chain[4] == 5u
          && chain[8] == FETCH_RESPONSE_COOKIE_CAPACITY);

    fetch_trace_end();
    faults->replay_lane_runs_page_hops = false;
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    remove_records_replay(replay, record_count);
    site_identity_reset();
    return 0;
}

/* The Cookie header of the latest replayed request for url, copied to
   `copy`, or NULL when the replay answered none. */
static const char *worker_cookie_request(const char *url, char copy[192])
{
    TilefinchTestFaults *faults = tilefinch_test_faults();
    size_t capacity = sizeof(faults->replayed_requests)
        / sizeof(faults->replayed_requests[0]);
    unsigned count = faults->replayed_request_count;
    unsigned first = count > capacity ? count - (unsigned) capacity : 0u;
    const char *cookie = NULL;
    for (unsigned i = first; i < count; i++) {
        size_t slot = i % capacity;
        if (strcmp(faults->replayed_requests[slot].url, url) == 0)
            cookie = faults->replayed_requests[slot].cookie;
    }
    if (cookie == NULL) return NULL;
    snprintf(copy, 192, "%s", cookie);
    return copy;
}

/* A sign-in hand-over's redirect to an address of several kilobytes (issue
   7: after the password, Google answered 302 with a Location Tilefinch
   refused as over 2,047 bytes, and the page stayed on the password form).
   On the PSP's hop machine a navigation's chain passes through such an
   address: the worker hands the Location over whole beside its header
   snapshot, the hop is requested with the whole address, its cookies are
   kept under its own host, and the chain lands. It may not end on one. */
static int test_long_redirect_hop_chain(void)
{
    static const char form[] = "https://long-chain.example.test/form";
    static const char submit_url[] =
        "https://long-chain.example.test/submit?step=1";
    static const char landed[] = "https://long-chain.example.test/landed";
    /* One hop host per length, so each run's cookie is its own. */
    static const char *const hop_after[] = {
        "https://hop-a.long-chain.example.test/after",
        "https://hop-b.long-chain.example.test/after",
        "https://hop-c.long-chain.example.test/after"
    };
    static const char *const hop_prefixes[] = {
        "https://hop-a.long-chain.example.test/setsid?ssdc=1&sidt=",
        "https://hop-b.long-chain.example.test/setsid?ssdc=1&sidt=",
        "https://hop-c.long-chain.example.test/setsid?ssdc=1&sidt="
    };
    const char *hop_prefix = hop_prefixes[0];
    const size_t hop_prefix_length = strlen(hop_prefix);
    static const char plain_body[] =
        "<!doctype html><title>Long chain probe</title><p>probe</p>";
    const GoogleIdentityRecord records[] = {
        {.url = form, .status = 200, .content_type = "text/html",
         .body = plain_body},
        {.url = landed, .status = 200, .content_type = "text/html",
         .body = "<!doctype html><title>Landed probe</title><p>landed</p>"},
        {.url = hop_after[0], .status = 200, .content_type = "text/html",
         .body = plain_body},
        {.url = hop_after[1], .status = 200, .content_type = "text/html",
         .body = plain_body},
        {.url = hop_after[2], .status = 200, .content_type = "text/html",
         .body = plain_body}
    };
    size_t record_count = sizeof(records) / sizeof(records[0]);
    char replay[128];
    char error[256] = {0};
    CHECK(write_google_identity_replay(replay, records, record_count)
          && fetch_trace_replay_begin_response_keyed(
                 replay, error, sizeof(error)));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replay_lane_runs_page_hops = true;

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);

    ControllerAction submit = {0};
    submit.type = CONTROLLER_ACTION_FORM_SUBMIT;
    snprintf(submit.url, sizeof(submit.url), "%s", submit_url);
    snprintf(submit.method, sizeof(submit.method), "POST");
    snprintf(submit.content_type, sizeof(submit.content_type),
             "application/x-www-form-urlencoded");
    static const char submit_body[] = "field=synthetic&at=1";
    submit.body_length = sizeof(submit_body) - 1u;
    memcpy(submit.body, submit_body, submit.body_length);
    const long timeout_ms = 1500;
    static char through[TILEFINCH_URL_LONG_LIMIT];
    static const size_t lengths[] = {
        3000u, 7000u, TILEFINCH_URL_LONG_LIMIT - 1u
    };
    char landed_copy[192], after_copy[192];
    for (size_t at = 0; at < sizeof(lengths) / sizeof(lengths[0]); at++) {
        size_t prefix_length = hop_prefix_length;
        memcpy(through, hop_prefixes[at], prefix_length);
        memset(through + prefix_length, 't', lengths[at] - prefix_length);
        through[lengths[at]] = '\0';
        CHECK(browser_engine_begin_navigation_url(engine, form, 1u * MIB,
                                                  1000, true)
              && google_identity_pump(engine)
                     == BROWSER_NAVIGATION_JOB_SUCCEEDED);
        accounts_identity_clear_requests();
        faults->replay_lane_detour_from = submit_url;
        faults->replay_lane_detour_through = through;
        faults->replay_lane_detour_to = landed;
        /* Each redirect sets "lane0=1" for its own host. */
        faults->replay_lane_redirect_cookies = 1u;
        CHECK(browser_engine_begin_navigation_action(engine, &submit,
                                                     1u * MIB, timeout_ms));
        uint64_t started_us = tilefinch_platform_monotonic_time_us();
        BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
        while (status == BROWSER_NAVIGATION_JOB_PENDING
               && tilefinch_platform_monotonic_time_us() - started_us
                      < UINT64_C(6000000))
            status = browser_engine_pump_navigation(engine, NULL);
        faults->replay_lane_redirect_cookies = 0u;
        if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED)
            fprintf(stderr, "long hop (%zu bytes) status=%d code=%s "
                            "limit=%u error=%s\n", lengths[at], (int) status,
                    tilefinch_diagnostic_code_name(
                        browser_engine_navigation_failure_code(engine)),
                    (unsigned) navigation->last_chain.limit,
                    browser_engine_last_error(engine));
        CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
              && strcmp(navigation->page.document_url, landed) == 0
              && strcmp(navigation->page.document.title, "Landed probe") == 0
              && navigation->last_chain.redirects == 2u
              && navigation->last_chain.limit == FETCH_CHAIN_LIMIT_NONE);
        /* The landing request carried the first host's cookie; a later
           page on the long hop's host gets the one that hop set (host-only
           cookies: neither host sees the other's). */
        const char *landed_cookie = worker_cookie_request(landed, landed_copy);
        CHECK(landed_cookie != NULL
              && strstr(landed_cookie, "lane0=1") != NULL);
        CHECK(browser_engine_begin_navigation_url(engine, hop_after[at],
                                                  1u * MIB, 1000, true)
              && google_identity_pump(engine)
                     == BROWSER_NAVIGATION_JOB_SUCCEEDED);
        const char *after_cookie =
            worker_cookie_request(hop_after[at], after_copy);
        if (after_cookie == NULL || strstr(after_cookie, "lane0=1") == NULL)
            fprintf(stderr, "long hop (%zu bytes) cookies: after=%s\n",
                    lengths[at],
                    after_cookie == NULL ? "(no request)" : after_cookie);
        CHECK(after_cookie != NULL
              && strstr(after_cookie, "lane0=1") != NULL);
    }

    /* A long hop on the account site still presents that site's identity
       (a top-level navigation's hop takes its target's User-Agent). */
    static char long_accounts[7000];
    static const char accounts_prefix[] =
        "https://accounts.google.com/CheckCookie?continue=";
    memcpy(long_accounts, accounts_prefix, sizeof(accounts_prefix) - 1u);
    memset(long_accounts + sizeof(accounts_prefix) - 1u, 't',
           sizeof(long_accounts) - sizeof(accounts_prefix));
    long_accounts[sizeof(long_accounts) - 1u] = '\0';
    CHECK(site_identity_user_agent_override(long_accounts) != NULL
          && site_identity_user_agent_override(long_accounts)
                 == site_identity_user_agent_override(
                        "https://accounts.google.com/ServiceLogin"));

    /* A chain that ends on the long address fails under its own rule, at
       once, and the page stays where it was. */
    memcpy(through, hop_prefix, hop_prefix_length);
    memset(through + hop_prefix_length, 't', 3000u - hop_prefix_length);
    through[3000] = '\0';
    CHECK(browser_engine_begin_navigation_url(engine, form, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    faults->replay_lane_detour_to = NULL;
    CHECK(browser_engine_begin_navigation_action(engine, &submit, 1u * MIB,
                                                 timeout_ms));
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    while (status == BROWSER_NAVIGATION_JOB_PENDING
           && tilefinch_platform_monotonic_time_us() - started_us
                  < UINT64_C(6000000))
        status = browser_engine_pump_navigation(engine, NULL);
    uint64_t elapsed_us = tilefinch_platform_monotonic_time_us() - started_us;
    if (status != BROWSER_NAVIGATION_JOB_FAILED
        || navigation->last_chain.limit != FETCH_CHAIN_LIMIT_DOCUMENT_LENGTH)
        fprintf(stderr, "long final address status=%d limit=%u error=%s\n",
                (int) status, (unsigned) navigation->last_chain.limit,
                browser_engine_last_error(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_FAILED
          && elapsed_us < (uint64_t) timeout_ms * 1000u / 2u
          && navigation->last_chain.failure == FETCH_CHAIN_FAILURE_RULE
          && navigation->last_chain.limit == FETCH_CHAIN_LIMIT_DOCUMENT_LENGTH
          && navigation->last_chain.redirects == 1u
          && browser_engine_navigation_failure_code(engine)
                 == TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED
          && strcmp(navigation->page.document_url, form) == 0);

    /* One byte past a hop's bound: the Location is refused, the hop never
       made. */
    static char oversize[TILEFINCH_URL_LONG_LIMIT + 1u];
    memcpy(oversize, hop_prefix, hop_prefix_length);
    memset(oversize + hop_prefix_length, 't',
           TILEFINCH_URL_LONG_LIMIT - hop_prefix_length);
    oversize[TILEFINCH_URL_LONG_LIMIT] = '\0';
    faults->replay_lane_detour_through = oversize;
    faults->replay_lane_detour_to = landed;
    CHECK(browser_engine_begin_navigation_action(engine, &submit, 1u * MIB,
                                                 timeout_ms));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    started_us = tilefinch_platform_monotonic_time_us();
    while (status == BROWSER_NAVIGATION_JOB_PENDING
           && tilefinch_platform_monotonic_time_us() - started_us
                  < UINT64_C(6000000))
        status = browser_engine_pump_navigation(engine, NULL);
    CHECK(status == BROWSER_NAVIGATION_JOB_FAILED
          && navigation->last_chain.limit == FETCH_CHAIN_LIMIT_TARGET_LENGTH
          && navigation->last_chain.redirects == 0u
          && strcmp(navigation->page.document_url, form) == 0);

    faults->replay_lane_detour_from = NULL;
    faults->replay_lane_detour_through = NULL;
    faults->replay_lane_detour_to = NULL;
    fetch_trace_end();
    faults->replay_lane_runs_page_hops = false;
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    remove_records_replay(replay, record_count);
    return 0;
}

/* The twelve post-chain= numbers of the sign-in report. */
static bool handoff_report_chain(BrowserEngine *engine, unsigned long out[12],
                                 long *post_http_status)
{
    static char report[2560];
    if (!browser_engine_youtube_signin_report(engine, report, sizeof(report)))
        return false;
    const char *status = strstr(report, " post-http-status=");
    const char *line = strstr(report, "\npost-chain=");
    return status != NULL && line != NULL
        && sscanf(status, " post-http-status=%ld", post_http_status) == 1
        && sscanf(line, "\npost-chain=%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,"
                        "%lu,%lu,%lu", &out[0], &out[1], &out[2], &out[3],
                  &out[4], &out[5], &out[6], &out[7], &out[8], &out[9],
                  &out[10], &out[11]) == 12;
}

/* A sign-in chain that lands on YouTube hands over to the native page: the
   load is dropped at the YouTube response's headers and the adapter's page
   opened instead. The sign-in trail still reports the chain the POST
   followed, counted by the hop machine (two redirects, one cookie each,
   through a long hop), not the zeros the adapter's load leaves in the
   session, on the host lab's synchronous action and on the PSP's job. */
static int test_handoff_chain_facts(void)
{
    static const char form[] =
        "https://accounts.google.com/v3/signin/challenge/pwd?tf=form";
    static const char submit_url[] =
        "https://accounts.google.com/v3/signin/challenge/pwd?tf=submit";
    static const char landed[] =
        "https://www.youtube.com/signin?token=synthetic-chain";
    static const char bootstrap[] =
        "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\","
        "\"INNERTUBE_CLIENT_NAME\":\"MWEB\",\"VISITOR_DATA\":\"fixture\","
        "\"LOGGED_IN\":true});</script>";
    const GoogleIdentityRecord records[] = {
        {.url = form, .status = 200, .content_type = "text/html",
         .body = "<!doctype html><title>Password</title><p>pwd</p>"},
        {.url = landed, .status = 200, .content_type = "text/html",
         .body = "<!doctype html><p>full YouTube</p>"},
        {.url = "https://m.youtube.com/", .status = 200,
         .content_type = "text/html", .body = bootstrap}
    };
    size_t record_count = sizeof(records) / sizeof(records[0]);
    char replay[128];
    char error[256] = {0};
    CHECK(write_google_identity_replay(replay, records, record_count)
          && fetch_trace_replay_begin_response_keyed(
                 replay, error, sizeof(error)));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replay_lane_runs_page_hops = true;

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_set_youtube_signin_diagnostics(engine, true);
    NavigationSession *navigation = browser_engine_navigation(engine);

    ControllerAction submit = {0};
    submit.type = CONTROLLER_ACTION_FORM_SUBMIT;
    submit.navigation_source = CONTROLLER_NAVIGATION_USER;
    snprintf(submit.url, sizeof(submit.url), "%s", submit_url);
    snprintf(submit.method, sizeof(submit.method), "POST");
    snprintf(submit.content_type, sizeof(submit.content_type),
             "application/x-www-form-urlencoded");
    static const char submit_body[] = "password=synthetic&bgresponse=x";
    submit.body_length = sizeof(submit_body) - 1u;
    memcpy(submit.body, submit_body, submit.body_length);
    const long timeout_ms = 1500;
    /* A long hop between the POST and YouTube, as Google's is. */
    static char through[3000];
    static const char through_prefix[] =
        "https://accounts.google.com/CheckCookie?continue=";
    memcpy(through, through_prefix, sizeof(through_prefix) - 1u);
    memset(through + sizeof(through_prefix) - 1u, 't',
           sizeof(through) - sizeof(through_prefix));
    through[sizeof(through) - 1u] = '\0';
    faults->replay_lane_detour_from = submit_url;
    faults->replay_lane_detour_through = through;
    faults->replay_lane_detour_to = landed;
    for (unsigned lane = 0; lane < 2u; lane++) {
        CHECK(browser_engine_begin_navigation_url(engine, form, 1u * MIB,
                                                  1000, true)
              && google_identity_pump(engine)
                     == BROWSER_NAVIGATION_JOB_SUCCEEDED);
        faults->replay_lane_redirect_cookies = 1u;
        bool opened;
        if (lane == 0u) {
            /* The host lab's synchronous form submission. */
            opened = browser_engine_execute_action(engine, &submit,
                                                   1u * MIB, timeout_ms);
        } else {
            /* The PSP's navigation job. */
            CHECK(browser_engine_begin_navigation_action(
                engine, &submit, 1u * MIB, timeout_ms));
            opened = google_identity_pump(engine)
                         == BROWSER_NAVIGATION_JOB_SUCCEEDED;
        }
        faults->replay_lane_redirect_cookies = 0u;
        unsigned long chain[12] = {0};
        long post_status = -1;
        bool reported = handoff_report_chain(engine, chain, &post_status);
        if (!opened || !reported || chain[1] != 2u)
            fprintf(stderr, "hand-over chain lane %u: opened=%d document=%s "
                            "error=%s post-http-status=%ld post-chain=%lu,"
                            "%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\n",
                    lane, opened, navigation->page.document_url,
                    browser_engine_last_error(engine), post_status,
                    chain[0], chain[1], chain[2], chain[3], chain[4],
                    chain[5], chain[6], chain[7], chain[8], chain[9],
                    chain[10], chain[11]);
        CHECK(opened && reported
              && strcmp(navigation->page.document_url,
                        "https://www.youtube.com/") == 0);
        /* Finished (class 0, no failed hop, host or limit), two redirects
           followed, the YouTube response's headers counted, one cookie per
           redirect, and the times against the POST's deadline. */
        CHECK(chain[0] == 0u && chain[1] == 2u && chain[2] == 0u
              && chain[3] == 0u && chain[4] == 0u
              && chain[5] > 0u && chain[6] == 0u && chain[7] >= chain[5]
              && chain[8] == 2u && chain[9] > 0u && chain[10] <= chain[11]
              && chain[11] == (unsigned long) timeout_ms
              && post_status == 200);
        /* The trail's copy is not written back: after the synchronous
           hand-over the session keeps what the adapter's load left
           (browser_engine_navigation.c reads it to classify that load's
           failures). */
        CHECK(lane != 0u || navigation->last_chain.redirects == 0u);
    }
    faults->replay_lane_detour_from = NULL;
    faults->replay_lane_detour_through = NULL;
    faults->replay_lane_detour_to = NULL;
    fetch_trace_end();
    faults->replay_lane_runs_page_hops = false;
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    remove_records_replay(replay, record_count);
    return 0;
}

/* A worker-path page's own Set-Cookie fields reach the jar at its header
   boundary, as on the browser-thread path: the page's stylesheet request
   and the next page carry them, both for a page answered at once and for
   the final response of a redirect chain. On the PSP the header take used
   to hand over no cookies, and the navigation's commit at completion was
   then skipped as already done. */
static int test_worker_path_response_cookies(void)
{
    static const char page[] = "https://cookie-page.example.test/page";
    static const char style[] = "https://cookie-page.example.test/style.css";
    static const char page_after[] = "https://cookie-page.example.test/after";
    static const char start[] = "https://cookie-chain.example.test/start";
    static const char landed[] = "https://cookie-chain.example.test/landed";
    static const char chain_after[] =
        "https://cookie-chain.example.test/after";
    static const char page_body[] =
        "<!doctype html><title>Cookie page</title>"
        "<link rel=stylesheet href=\"/style.css\"><p>page</p>";
    static const char plain_body[] =
        "<!doctype html><title>Cookie probe</title><p>probe</p>";
    const GoogleIdentityRecord records[] = {
        {.url = page, .status = 200, .content_type = "text/html",
         .body = page_body},
        {.url = style, .status = 200, .content_type = "text/css",
         .body = "p{color:#123456}"},
        {.url = page_after, .status = 200, .content_type = "text/html",
         .body = plain_body},
        {.url = start, .effective_url = landed, .status = 200,
         .content_type = "text/html", .body = plain_body},
        {.url = landed, .status = 200, .content_type = "text/html",
         .body = plain_body},
        {.url = chain_after, .status = 200, .content_type = "text/html",
         .body = plain_body}
    };
    size_t record_count = sizeof(records) / sizeof(records[0]);
    char replay[128];
    char error[256] = {0};
    CHECK(write_google_identity_replay(replay, records, record_count)
          && fetch_trace_replay_begin_response_keyed(
                 replay, error, sizeof(error)));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replay_lane_runs_page_hops = true;

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    config.resources.enabled = true;
    config.resources.web_fonts_enabled = false;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);

    /* A page answered at once sets two cookies. */
    accounts_identity_clear_requests();
    faults->replay_lane_cookie_url = page;
    faults->replay_lane_url_cookies = 2u;
    CHECK(browser_engine_begin_navigation_url(engine, page, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && strcmp(navigation->page.document.title, "Cookie page") == 0);
    char style_copy[192], after_copy[192], landed_copy[192];
    const char *style_cookie = worker_cookie_request(style, style_copy);
    CHECK(browser_engine_begin_navigation_url(engine, page_after, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    const char *after_cookie = worker_cookie_request(page_after, after_copy);
    if (after_cookie == NULL || strstr(after_cookie, "page1=1") == NULL
        || style_cookie == NULL || strstr(style_cookie, "page0=1") == NULL)
        fprintf(stderr, "worker page cookies: style=%s after=%s\n",
                style_cookie == NULL ? "(no request)" : style_cookie,
                after_cookie == NULL ? "(no request)" : after_cookie);
    /* The page's subresource went out after its cookies were set. */
    CHECK(style_cookie != NULL && strstr(style_cookie, "page0=1") != NULL
          && strstr(style_cookie, "page1=1") != NULL);
    CHECK(after_cookie != NULL && strstr(after_cookie, "page0=1") != NULL
          && strstr(after_cookie, "page1=1") != NULL);

    /* A redirect with its own cookie to a page that sets two. */
    accounts_identity_clear_requests();
    faults->replay_lane_cookie_url = landed;
    faults->replay_lane_redirect_cookies = 1u;
    CHECK(browser_engine_begin_navigation_url(engine, start, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && strcmp(navigation->page.document_url, landed) == 0);
    faults->replay_lane_redirect_cookies = 0u;
    const char *landed_cookie = worker_cookie_request(landed, landed_copy);
    CHECK(browser_engine_begin_navigation_url(engine, chain_after, 1u * MIB,
                                              1000, true)
          && google_identity_pump(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    after_cookie = worker_cookie_request(chain_after, after_copy);
    if (after_cookie == NULL || strstr(after_cookie, "page1=1") == NULL)
        fprintf(stderr, "worker chain cookies: landed=%s after=%s\n",
                landed_cookie == NULL ? "(no request)" : landed_cookie,
                after_cookie == NULL ? "(no request)" : after_cookie);
    CHECK(landed_cookie != NULL && strstr(landed_cookie, "lane0=1") != NULL
          && strstr(landed_cookie, "page0=1") == NULL);
    CHECK(after_cookie != NULL && strstr(after_cookie, "lane0=1") != NULL
          && strstr(after_cookie, "page0=1") != NULL
          && strstr(after_cookie, "page1=1") != NULL);

    faults->replay_lane_cookie_url = NULL;
    faults->replay_lane_url_cookies = 0u;
    fetch_trace_end();
    faults->replay_lane_runs_page_hops = false;
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    remove_records_replay(replay, record_count);
    return 0;
}

static const DrawCommand *test_reader_text_command(
    const LayoutDocument *layout, const char *text)
{
    if (layout == NULL || text == NULL) return NULL;
    size_t length = strlen(text);
    for (size_t at = 0; at < layout->count; at++) {
        const DrawCommand *command = &layout->commands[at];
        if (command->type == DRAW_TEXT && command->text != NULL
            && command->text_length == length
            && memcmp(command->text, text, length) == 0) return command;
    }
    return NULL;
}

static int test_reader_switch_reuses_page_stylesheet_responses(bool basic)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 4u;
    config.resources.enabled = false;
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char html[] =
        "<!doctype html><title>Retained presentation</title>"
        "<link rel=stylesheet href='/style.css'><body>"
        "<script>globalThis.readerTestReady=true;</script>"
        "<article class=external><h1>Retained presentation</h1>"
        "<p>EXTERNAL_MARKER introduces a substantial complete story with "
        "enough semantic prose to remain readable without page scripts.</p>"
        "<p>A second explanatory paragraph continues the report with "
        "ordinary prose rather than application chrome or navigation.</p>"
        "<p>A third paragraph provides useful context and keeps the "
        "article dominant over the surrounding page interface.</p>"
        "<p>The fourth paragraph explains the result without relying "
        "on script hydration or a subsequently downloaded resource.</p>"
        "<p>The final paragraph preserves a coherent narrative and "
        "provides enough evidence for the bounded article classifier.</p>"
        "<p>A closing note supplies practical next steps for the reader "
        "while keeping every extracted paragraph independently useful.</p>"
        "</article></body>";
    CHECK(engine != NULL && browser_engine_commit_html(
        engine, "https://presentation.test/article", html, sizeof(html) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.runtime != NULL);
    static const char external_css[] = ".external{color:#123456}";
    unsigned char *bytes = budget_malloc(
        browser_engine_budget(engine), sizeof(external_css) - 1u);
    CHECK(bytes != NULL);
    memcpy(bytes, external_css, sizeof(external_css) - 1u);
    BrowserSharedBody *body = browser_shared_body_take(
        browser_engine_budget(engine), bytes, sizeof(external_css) - 1u);
    CHECK(body != NULL);
    navigation->page.stylesheet_resources.budget = browser_engine_budget(engine);
    CHECK(stylesheet_document_resources_retain(
        &navigation->page.stylesheet_resources,
        "https://presentation.test/style.css",
        "https://presentation.test/cdn/style.css", "no-referrer", body,
        sizeof(external_css) - 1u, false, TILEFINCH_CREDENTIALS_INCLUDE,
        NULL));
    browser_shared_body_release(body);
    navigation->page.stylesheet_resources.items[0].rules_applied = true;
    navigation_enable_external_resources(navigation, 4u, 4096u, 4096u,
        4u, 4096u, 4096u, 4096u, 1000);
    /* The response ledger, not the optional HTTP cache, owns the page's CSS.
       Strict offline transport must see no requests during either toggle. */
    browser_session_cache_clear(navigation->browser_session);
    CHECK(fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-browser-engine-async",
        error, sizeof(error)));
    char css[SITE_ADAPTER_READER_CSS_LIMIT], adapter[32];
    ReaderDocumentAnalysis analysis = {0};
    CHECK(basic ? browser_engine_prepare_basic_view(engine, &analysis)
                : browser_engine_prepare_reader(engine, &analysis));
    CHECK(site_adapter_reader_css("https://presentation.test/article",
            SITE_ADAPTER_READER_FONT_SANS, 100u, css, sizeof(css),
            adapter, sizeof(adapter)));
    if (basic) {
        StylesheetDocumentResource *items = navigation->page.stylesheet_resources.items;
        DrawCommand *command = navigation->page.layout.commands;
        browser_engine_test_refuse_next_render_shell_init();
        CHECK(!browser_engine_apply_basic_presentation(engine, css, strlen(css))
              && navigation->page.stylesheet_resources.items == items
              && navigation->page.layout.commands == command
              && !navigation->page.basic_presentation
              && navigation->page.runtime != NULL);
        CHECK(browser_engine_apply_basic_presentation(engine, css, strlen(css))
              && navigation->page.stylesheet_resources.items == items
              && navigation->page.external_stylesheets.retained_body_hits == 0u
              && browser_engine_activate_basic_view(engine));
    } else {
        CHECK(browser_engine_apply_user_css(engine, css, strlen(css))
              && navigation->page.external_stylesheets.retained_body_hits == 1u
              && browser_engine_activate_reader_view(engine));
    }
    CHECK(browser_engine_render_frame(engine, NULL));
    BrowserSharedBody *retained = navigation->page.stylesheet_resources.items[0].body;
    size_t owned = browser_engine_budget(engine)->current;
    browser_engine_test_refuse_next_render_shell_init();
    CHECK(!browser_engine_apply_user_css(engine, "", 0u)
        && browser_engine_budget(engine)->current == owned
        && navigation->page.stylesheet_resources.items[0].body == retained
        && navigation->page.stylesheet_resources.items[0].rules_applied);
    CHECK(browser_engine_apply_user_css(engine, "", 0u)
        && navigation->page.external_stylesheets.retained_body_hits == (basic ? 1u : 2u)
        && navigation->page.stylesheet_resources.items[0].body == retained
        && strcmp(navigation->page.stylesheet_resources.items[0].response_url,
                  "https://presentation.test/cdn/style.css") == 0);
    const DrawCommand *text = test_reader_text_command(
        &navigation->page.layout, "EXTERNAL_MARKER");
    FetchTraceReplayStats stats = {0};
    CHECK(text != NULL && text->color == 0x123456
        && fetch_trace_replay_stats(&stats) && stats.request_count == 0u
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics final = {0};
    CHECK(browser_engine_metrics(engine, &final)
        && final.budget_current == 0u && final.budget_active_allocations == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_reader_presentation_adapter(void)
{
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(!site_adapter_handles_navigation(
              "GET", TILEFINCH_HOMEPAGE_URL)
          && !site_adapter_reader_css(
              TILEFINCH_HOMEPAGE_URL, SITE_ADAPTER_READER_FONT_SANS,
              100, css, sizeof(css), adapter, sizeof(adapter))
          && site_adapter_reader_css(
              "https://en.m.wikipedia.org/wiki/PSP",
              SITE_ADAPTER_READER_FONT_SERIF, 125,
              css, sizeof(css), adapter, sizeof(adapter))
          && strcmp(adapter, "reader-content-shape") == 0
          && strstr(css, "font-size:125%") != NULL
          && strstr(css, "font-family:Georgia,serif") != NULL
          && strstr(css, "data-tilefinch-reader-root") != NULL
          && strstr(css, "body:not([data-tilefinch-reader-kind])") == NULL
          && strstr(css, "background:#f7f3ea!important") != NULL
          && strstr(css, "color:#292724!important") != NULL
          && strstr(css, "table-layout:fixed!important") != NULL
          && strstr(css, "overflow:hidden!important") != NULL
          && strlen(css) < SITE_ADAPTER_READER_CSS_LIMIT
          && site_adapter_reader_css(
              "https://news.example.test/article",
              SITE_ADAPTER_READER_FONT_SANS, 100,
              css, sizeof(css), adapter, sizeof(adapter))
          && strcmp(adapter, "reader-content-shape") == 0);

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 4;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    /* Child selectors cannot hide anonymous boxes created by direct body
       text. Exercise the actual layout/paint list: the active Basic root
       must restore readable inherited metrics while the authored body text
       contributes no text command. */
    static const char direct_body_text[] =
        "<!doctype html><title>Basic inherited text</title>"
        "<body data-tilefinch-reader-kind=basic>RAW_DIRECT_MARKER"
        "<main data-tilefinch-reader-root=basic>"
        "<p>EXTRACTED_MARKER</p></main>RAW_TRAILING_MARKER</body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://basic-text.example.test/", direct_body_text,
                 sizeof(direct_body_text) - 1u, true)
          && browser_engine_apply_user_css(engine, css, strlen(css)));
    const LayoutDocument *basic_text_layout =
        &browser_engine_navigation(engine)->page.layout;
    const DrawCommand *extracted_text = test_reader_text_command(
        basic_text_layout, "EXTRACTED_MARKER");
    const DrawCommand *raw_direct = test_reader_text_command(
        basic_text_layout, "RAW_DIRECT_MARKER");
    const DrawCommand *raw_trailing = test_reader_text_command(
        basic_text_layout, "RAW_TRAILING_MARKER");
    bool raw_direct_paints = raw_direct != NULL
        && raw_direct->opacity_scale != 0u;
    bool raw_trailing_paints = raw_trailing != NULL
        && raw_trailing->opacity_scale != 0u;
    if (raw_direct_paints || raw_trailing_paints
        || extracted_text == NULL || extracted_text->opacity_scale == 0u
        || extracted_text->font_size <= 0 || extracted_text->height <= 0) {
        fprintf(stderr,
                "reader inherited text raw-direct=%p font=%d y=%d height=%d "
                "opacity=%u color=%08x raw-trailing=%p font=%d y=%d height=%d "
                "opacity=%u color=%08x extracted=%p font=%d height=%d "
                "opacity=%u color=%08x commands=%zu\n",
                (const void *) raw_direct,
                raw_direct == NULL ? -1 : raw_direct->font_size,
                raw_direct == NULL ? -1 : raw_direct->y,
                raw_direct == NULL ? -1 : raw_direct->height,
                raw_direct == NULL ? 0u : raw_direct->opacity_scale,
                raw_direct == NULL ? 0u : raw_direct->color,
                (const void *) raw_trailing,
                raw_trailing == NULL ? -1 : raw_trailing->font_size,
                raw_trailing == NULL ? -1 : raw_trailing->y,
                raw_trailing == NULL ? -1 : raw_trailing->height,
                raw_trailing == NULL ? 0u : raw_trailing->opacity_scale,
                raw_trailing == NULL ? 0u : raw_trailing->color,
                (const void *) extracted_text,
                extracted_text == NULL ? -1 : extracted_text->font_size,
                extracted_text == NULL ? -1 : extracted_text->height,
                extracted_text == NULL ? 0u : extracted_text->opacity_scale,
                extracted_text == NULL ? 0u : extracted_text->color,
                basic_text_layout->count);
    }
    CHECK(!raw_direct_paints && !raw_trailing_paints
          && extracted_text != NULL && extracted_text->font_size > 0
          && extracted_text->height > 0 && extracted_text->opacity_scale != 0u
          && browser_engine_render_frame(engine, NULL));
    static const char hostile_presentation[] =
        "<!doctype html><title>Projection isolation</title><style>"
        "main,article{display:flex;min-height:700px}"
        "p{display:inline;line-height:0;min-height:300px;padding:80px}"
        "a{font-size:40px;letter-spacing:8px;white-space:nowrap}"
        "a::after{content:'AUTHOR DECORATION'}"
        "</style><body data-tilefinch-reader-kind=basic>"
        "<main data-tilefinch-reader-root=basic>"
        "<details id=fold><summary>Browse</summary><nav>"
        "<a href='/navigation'>HIDDEN_NAVIGATION</a></nav></details><article>"
        "<p>FIRST_PARAGRAPH <a href='/one'>FIRST_LINK</a></p>"
        "<p>SECOND_PARAGRAPH <a href='/two'>SECOND_LINK</a></p>"
        "<a href='/story'><h2>STORY_TITLE</h2><span>STORY_CAPTION</span></a>"
        "</article></main></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://projection.example.test/", hostile_presentation,
              sizeof(hostile_presentation) - 1u, true)
          && browser_engine_apply_user_css(engine, css, strlen(css)));
    const LayoutDocument *isolated = &browser_engine_navigation(engine)->page.layout;
    const DrawCommand *first_paragraph = test_reader_text_command(isolated, "FIRST_PARAGRAPH");
    const DrawCommand *second_paragraph = test_reader_text_command(isolated, "SECOND_PARAGRAPH");
    const DrawCommand *first_link = test_reader_text_command(isolated, "FIRST_LINK");
    const DrawCommand *story_title = test_reader_text_command(isolated, "STORY_TITLE");
    const DrawCommand *story_caption = test_reader_text_command(isolated, "STORY_CAPTION");
    CHECK(first_paragraph != NULL && second_paragraph != NULL && first_link != NULL
          && first_link->font_size < 24 && first_link->height > 0
          && second_paragraph->y >= first_paragraph->y + first_paragraph->height
          && second_paragraph->y < 200
          && test_reader_text_command(isolated, "AUTHOR DECORATION") == NULL
          && test_reader_text_command(isolated, "HIDDEN_NAVIGATION") == NULL
          && story_title != NULL && story_caption != NULL
          && story_caption->y >= story_title->y + story_title->height
          && browser_engine_render_frame(engine, NULL));
    NavigationSession *projection_navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *fold = test_reader_find_id(
        lxb_dom_interface_node(projection_navigation->page.document.html), "fold");
    CHECK(fold != NULL
          && lxb_dom_element_set_attribute(lxb_dom_interface_element(fold),
                 (const lxb_char_t *) "open", 4u, (const lxb_char_t *) "", 0u) != NULL
          && browser_engine_apply_user_css(engine, css, strlen(css))
          && test_reader_text_command(&projection_navigation->page.layout,
                 "HIDDEN_NAVIGATION") != NULL);
    static const char html[] =
        "<!doctype html><title>Reader</title>"
        "<header><nav><a href='/menu'>Menu</a></nav></header>"
        "<main><article><h1>Readable story</h1>"
        "<p>This first substantial paragraph introduces the complete report "
        "with enough readable prose to establish a useful article.</p>"
        "<p>The second paragraph continues the explanation without relying "
        "on page navigation, application chrome, or hidden controls.</p>"
        "<p>A third paragraph preserves a coherent narrative and gives the "
        "bounded classifier strong semantic evidence.</p>"
        "<p>The final paragraph concludes the story and keeps its extracted "
        "Reader tree independently useful.</p>"
        "<p>Additional supporting detail explains the result in plain "
        "language and keeps the article dominant over surrounding chrome.</p>"
        "<p>A closing note records the source context, implications, and "
        "practical next steps for readers using a compact display.</p>"
        "<a href='/next'>Next</a></article></main>"
        "<footer>Footer</footer>";
    ReaderDocumentAnalysis article_reader = {0};
    bool article_committed = engine != NULL && browser_engine_commit_html(
        engine, "https://news.example.test/article",
        html, sizeof(html) - 1u, true);
    size_t raw_links = article_committed
        ? browser_engine_navigation(engine)->page.layout.link_count : 0u;
    bool article_prepared = article_committed
        && browser_engine_prepare_reader(engine, &article_reader);
    bool article_applied = article_prepared
        && browser_engine_apply_user_css(engine, css, strlen(css));
    size_t reader_links = article_applied
        ? browser_engine_navigation(engine)->page.layout.link_count : 0u;
    if (!(article_committed && raw_links == 2u && article_prepared
          && article_reader.kind == READER_PAGE_ARTICLE
          && article_applied && reader_links == 1u)) {
        fprintf(stderr,
                "reader adapter committed=%d raw-links=%zu prepared=%d "
                "kind=%d text=%u extracted=%u applied=%d links=%zu\n",
                article_committed, raw_links, article_prepared,
                (int) article_reader.kind,
                article_reader.visible_text_bytes,
                article_reader.extracted_bytes, article_applied,
                reader_links);
    }
    CHECK(article_committed && raw_links == 2u && article_prepared
          && article_reader.kind == READER_PAGE_ARTICLE
          && article_applied && reader_links == 1u
          && strstr(
                 browser_engine_navigation(engine)->page.layout.links[0].url,
                 "/next") != NULL);
    ControllerAction reader_link = {0};
    CHECK(browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &reader_link)
          && reader_link.type == CONTROLLER_ACTION_NAVIGATE
          && strstr(reader_link.url, "/next") != NULL);

    /* Reader CSS configured before a candidate commit applies to that
       document's first authoritative layout; it need not build and discard
       the author presentation before simplifying the page. */
    static const char next_html[] =
        "<!doctype html><title>Next reader page</title>"
        "<header><a href='/hidden'>Hidden chrome</a></header>"
        "<article><h1>Next story</h1>"
        "<p>The next complete story begins with substantial server-rendered "
        "prose that remains useful without application hydration.</p>"
        "<p>Its second paragraph supplies enough coherent explanation for a "
        "bounded semantic Reader tree.</p>"
        "<p>The third paragraph keeps navigation chrome outside the selected "
        "article while preserving the destination link.</p>"
        "<p>The final paragraph closes the report with predictable readable "
        "content for the small-screen presentation.</p>"
        "<p>Further context preserves a substantial narrative and explains "
        "why the destination remains useful without application code.</p>"
        "<p>A concluding note records the outcome and practical next steps "
        "for readers following this link.</p>"
        "<a href='/third'>Third</a></article>";
    browser_engine_set_reader_candidate_mode(engine, true);
    CHECK(browser_engine_set_user_css(engine, css, strlen(css))
          && browser_engine_commit_html(
                 engine, "https://news.example.test/next",
                 next_html, sizeof(next_html) - 1u, true)
          && browser_engine_navigation(engine)->page.layout.link_count == 1
          && strstr(
                 browser_engine_navigation(engine)->page.layout.links[0].url,
                 "/third") != NULL);
    ReaderDocumentAnalysis candidate_reader = {0};
    CHECK(browser_engine_reader_analysis(engine, &candidate_reader)
          && candidate_reader.prepared);
    DrawCommand *reader_commands =
        browser_engine_navigation(engine)->page.layout.commands;
    budget_inject_failure_after(browser_engine_budget(engine), 0);
    CHECK(!browser_engine_apply_user_css(engine, "", 0));
    budget_clear_failure_injection(browser_engine_budget(engine));
    CHECK(browser_engine_navigation(engine)->page.loaded
          && browser_engine_navigation(engine)->page.layout.commands
                 == reader_commands
          && browser_engine_navigation(engine)->page.layout.link_count == 1);
    CHECK(browser_engine_apply_user_css(engine, "", 0));
    bool restored_hidden_link = false;
    for (size_t index = 0;
         index < browser_engine_navigation(engine)->page.layout.link_count;
         index++) {
        const char *url = browser_engine_navigation(
            engine)->page.layout.links[index].url;
        if (url != NULL && strstr(url, "/hidden") != NULL) {
            restored_hidden_link = true;
            break;
        }
    }
    CHECK(restored_hidden_link);

    /* Applying CSS and publishing its render shell is one transaction. A
       shell refusal after layout adoption must restore the previous sheet,
       layout, scroll position and usable shell rather than leaving the raw
       body hidden under an unactivated extracted view. */
    static const char baseline_css[] =
        "body{color:#203040} header{display:block}";
    CHECK(browser_engine_apply_user_css(
        engine, baseline_css, sizeof(baseline_css) - 1u));
    NavigationSession *css_transaction_navigation =
        browser_engine_navigation(engine);
    CHECK(navigation_set_scroll(css_transaction_navigation, 7));
    size_t css_transaction_owned =
        browser_engine_budget(engine)->current;
    browser_engine_test_refuse_next_render_shell_init();
    CHECK(!browser_engine_apply_user_css(engine, css, strlen(css))
          && css_transaction_navigation->user_css_length
                 == sizeof(baseline_css) - 1u
          && memcmp(css_transaction_navigation->user_css, baseline_css,
                    sizeof(baseline_css) - 1u) == 0
          && navigation_current(css_transaction_navigation)->scroll_y == 7
          && browser_engine_render_shell(engine) != NULL
          && browser_engine_budget(engine)->current
                 == css_transaction_owned);
    bool transaction_hidden_link = false;
    for (size_t index = 0;
         index < css_transaction_navigation->page.layout.link_count;
         index++) {
        const char *url =
            css_transaction_navigation->page.layout.links[index].url;
        if (url != NULL && strstr(url, "/hidden") != NULL) {
            transaction_hidden_link = true;
            break;
        }
    }
    CHECK(transaction_hidden_link);

    /* A manual Reader request on an application/login-shaped RAW document
       must decline before CSS or relayout. Preserve the exact layout owner,
       scroll, focused node, and already-rendered pixels. */
    static const char raw_shell[] =
        "<!doctype html><style>.spacer{height:700px}</style><body>"
        "<header>Account application</header><div id=app>"
        "<a id=account-link href=/account>Account</a><div class=spacer></div>"
        "<form><label>Email <input name=email></label>"
        "<button>Continue</button></form></div></body>";
    browser_engine_set_reader_candidate_mode(engine, false);
    CHECK(browser_engine_commit_html(
              engine, "https://app.example.test/login", raw_shell,
              sizeof(raw_shell) - 1u, true));
    NavigationSession *raw_navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *raw_link = test_reader_find_id(
        lxb_dom_interface_node(raw_navigation->page.document.html),
        "account-link");
    CHECK(raw_link != NULL);
    bool raw_rendered = browser_engine_render_frame(engine, NULL);
    if (!raw_rendered) {
        fprintf(stderr, "reader raw render failed: %s\n",
                browser_engine_last_error(engine));
    }
    CHECK(raw_rendered);
    CHECK(browser_engine_focus_node(engine, raw_link));
    DrawCommand *raw_commands = raw_navigation->page.layout.commands;
    size_t raw_command_count = raw_navigation->page.layout.count;
    int raw_scroll = navigation_current(raw_navigation)->scroll_y;
    lxb_dom_node_t *raw_focus = controller_focused_node(
        browser_engine_controller(engine));
    size_t raw_pixels = 0;
    const uint16_t *raw_frame = browser_engine_framebuffer(
        engine, &raw_pixels);
    uint64_t raw_checksum = frame_checksum(raw_frame, raw_pixels);
    ReaderDocumentAnalysis raw_reader = {0};
    CHECK(!browser_engine_prepare_reader(engine, &raw_reader)
          && raw_reader.prepared && raw_reader.kind == READER_PAGE_RAW
          && raw_navigation->page.layout.commands == raw_commands
          && raw_navigation->page.layout.count == raw_command_count
          && navigation_current(raw_navigation)->scroll_y == raw_scroll
          && controller_focused_node(browser_engine_controller(engine))
                 == raw_focus
          && browser_engine_framebuffer(engine, NULL) == raw_frame
          && frame_checksum(raw_frame, raw_pixels) == raw_checksum);

    /* A media page with a related rail makes its primary root both the
       preserved article and an ancestor of the listing. Path pruning must
       never hide the player inside that preserved root. */
    static const char media_html[] =
        "<!doctype html><head><meta property=og:type content=video.other>"
        "<script type=application/ld+json>{\"@type\":\"VideoObject\","
        "\"contentUrl\":\"/primary.mp4\"}</script></head><body>"
        "<main><div><video controls poster=/poster.png "
        "src=/primary.mp4></video></div>"
        "<h1>Primary media</h1><section>"
        "<article><a href=/video-0><img src=/0.png alt=Zero></a><span>1:20 10 views</span></article>"
        "<article><a href=/video-1><img src=/1.png alt=One></a><span>1:21 10 views</span></article>"
        "<article><a href=/video-2><img src=/2.png alt=Two></a><span>1:22 10 views</span></article>"
        "<article><a href=/video-3><img src=/3.png alt=Three></a><span>1:23 10 views</span></article>"
        "<article><a href=/video-4><img src=/4.png alt=Four></a><span>1:24 10 views</span></article>"
        "<article><a href=/video-5><img src=/5.png alt=Five></a><span>1:25 10 views</span></article>"
        "<article><a href=/video-6><img src=/6.png alt=Six></a><span>1:26 10 views</span></article>"
        "<article><a href=/video-7><img src=/7.png alt=Seven></a><span>1:27 10 views</span></article>"
        "</section></main></body>";
    browser_engine_set_reader_candidate_mode(engine, true);
    CHECK(browser_engine_set_user_css(engine, css, strlen(css))
          && browser_engine_commit_html(
                 engine, "https://media.example.test/watch", media_html,
                 sizeof(media_html) - 1u, true));
    ReaderDocumentAnalysis media_reader = {0};
    CHECK(browser_engine_reader_analysis(engine, &media_reader)
          && media_reader.kind == READER_PAGE_WATCH
          && media_reader.listing_entries == 8u);
    lxb_dom_node_t *media_node = NULL;
    for (size_t index = 0;
         index < browser_engine_navigation(engine)->page.layout.control_count;
         index++) {
        lxb_dom_node_t *node = browser_engine_navigation(
            engine)->page.layout.controls[index].node;
        size_t name_length = 0;
        const char *name = document_element_name(node, &name_length);
        if (name != NULL && name_length == 5u
            && memcmp(name, "video", 5u) == 0) {
            media_node = node;
            break;
        }
    }
    ControllerAction media_action = {0};
    CHECK(media_node != NULL
          && browser_engine_focus_node(engine, media_node)
          && browser_engine_activate(engine, &media_action)
          && media_action.type == CONTROLLER_ACTION_MEDIA
          && !media_action.media_audio_only
          && strcmp(media_action.url,
                    "https://media.example.test/primary.mp4") == 0);

    static const char audio_html[] =
        "<!doctype html><head><script type=application/ld+json>"
        "{\"@type\":\"MusicRecording\",\"name\":\"Field notes\","
        "\"audio\":{\"@type\":\"AudioObject\","
        "\"contentUrl\":\"/episode.m4a\"}}</script></head><body>"
        "<main><h1>Field notes</h1>"
        "<button aria-label='Play Field notes'>Play episode</button>"
        "<p>Episode notes remain readable.</p></main></body>";
    browser_engine_set_reader_candidate_mode(engine, true);
    CHECK(browser_engine_set_user_css(engine, css, strlen(css))
          && browser_engine_commit_html(
                 engine, "https://media.example.test/episode", audio_html,
                 sizeof(audio_html) - 1u, true));
    ReaderDocumentAnalysis audio_reader = {0};
    CHECK(browser_engine_reader_analysis(engine, &audio_reader)
          && audio_reader.kind == READER_PAGE_RAW
          && browser_engine_navigation(engine)->page.layout.control_count
                 == 1u);
    lxb_dom_node_t *audio_button = browser_engine_navigation(
        engine)->page.layout.controls[0].node;
    ControllerAction audio_action = {0};
    CHECK(browser_engine_focus_node(engine, audio_button)
          && browser_engine_activate(engine, &audio_action)
          && audio_action.type == CONTROLLER_ACTION_MEDIA
          && audio_action.media_audio_only
          && strcmp(audio_action.url,
                    "https://media.example.test/episode.m4a") == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_blank_reader_frontend_recovery(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 4u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 8u;
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_test_set_recovery_time_us(UINT64_MAX);

#define RECOVERY_BODY_PROSE                                               \
    "<p>This first complete paragraph explains the server-rendered report " \
    "and gives the small-screen reader a coherent introduction.</p>"     \
    "<p>The second paragraph preserves useful evidence even when optional " \
    "application hydration cannot complete inside its device budget.</p>" \
    "<p>A third paragraph records practical details, relevant context, and " \
    "a clear result without depending on author script execution.</p>"   \
    "<p>The fourth paragraph keeps navigation separate from the article "  \
    "while retaining stable semantic text in source document order.</p>" \
    "<p>Further explanation makes the bounded semantic extraction useful " \
    "on its own rather than exposing an empty application shell.</p>"     \
    "<p>The closing paragraph summarizes the outcome and provides a "      \
    "predictable next step for readers on a compact display.</p>"
#define RECOVERY_PROSE                                                    \
    "<h1>Bounded trust report</h1>" RECOVERY_BODY_PROSE

    /* Authored hidden state alone is not degradation evidence. The cheap
       refusal must happen before Reader preparation mutates the DOM. */
    static const char healthy_hidden[] =
        "<!doctype html><style>body{display:none}</style><body><main>"
        RECOVERY_PROSE "</main></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://healthy-hidden.test/", healthy_hidden,
              sizeof(healthy_hidden) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    ReaderDocumentAnalysis analysis = {0};
    CHECK(navigation != NULL && navigation->page.layout.link_count == 0u
          && navigation->page.layout.control_count == 0u
          && browser_engine_page_is_visually_blank(engine)
          && browser_engine_prepare_blank_reader_recovery(
                 engine, &analysis)
                 == BROWSER_BLANK_READER_RECOVERY_NONE
          && !analysis.prepared);

    /* A blocked optional fetch rejects its promise, but that gauge is not
       hard evidence that page hydration failed. Even after more than the old
       twelve-tick threshold, automatic recovery must leave the opacity shell
       to its scheduled reveal. */
    static const char blocked_delayed_reveal[] =
        "<!doctype html><style>body{opacity:0}</style><body><article>"
        RECOVERY_PROSE "</article><script>"
        "setTimeout(()=>document.body.style.opacity='1',100);"
        "fetch('https://doubleclick.net/optional-widget')"
        "</script></body>";
    CHECK(browser_engine_content_blocker_configure(
              engine, CONTENT_BLOCKER_BASIC, NULL)
          && browser_engine_commit_html(
              engine, "https://blocked-reveal.test/",
              blocked_delayed_reveal,
              sizeof(blocked_delayed_reveal) - 1u, true));
    for (size_t tick = 0; tick < 16u; tick++) {
        CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
        analysis = (ReaderDocumentAnalysis) {0};
        CHECK(browser_engine_prepare_blank_reader_recovery(engine, &analysis)
                  == BROWSER_BLANK_READER_RECOVERY_NONE
              && !analysis.prepared);
    }
    navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL
          && navigation->page.script_result.promise_rejections != 0u
          && browser_engine_content_blocker_configure(
                 engine, CONTENT_BLOCKER_OFF, NULL));

    /* Commit-time Reader candidates remain private while delayed author work
       settles. A public lookalike appended in that interval must never become
       the native root; activation connects only the exact pre-author tree. */
    static const char deferred_reader_lookalike[] =
        "<!doctype html><style>article{opacity:0}</style><body><article>"
        RECOVERY_PROSE "</article><script>"
        "setTimeout(()=>{let fake=document.createElement('main');"
        "fake.id='author-reader-fake';"
        "fake.hidden=true;"
        "fake.setAttribute('data-tilefinch-reader-root','article');"
        "fake.textContent='AUTHOR LOOKALIKE';document.body.appendChild(fake)},0);"
        "throw new Error('hydration failed')</script></body>";
    browser_engine_set_reader_candidate_mode(engine, true);
    static const char staged_reader_css[] =
        "body[data-tilefinch-reader-kind=article]>"
        "[data-tilefinch-reader-root=article]{display:block!important}";
    CHECK(browser_engine_set_user_css(
              engine, staged_reader_css, sizeof(staged_reader_css) - 1u)
          && browser_engine_commit_html(
              engine, "https://reader-provenance.test/",
              deferred_reader_lookalike,
              sizeof(deferred_reader_lookalike) - 1u, true));
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *native_reader_root = navigation->page.reader_root;
    CHECK(navigation->page.reader_analysis.prepared
          && navigation->page.reader_analysis.kind == READER_PAGE_ARTICLE
          && native_reader_root != NULL && native_reader_root->parent == NULL
          && navigation->page.reader_root_handle != 0
          && test_reader_root_node(&navigation->page.document) == NULL);
    CHECK(navigation->page.script_result.pending_tasks != 0u
          && browser_engine_advance_runtime(engine, 1u, 4u, NULL));
    lxb_dom_node_t *author_fake = actionable_find_id(
        &navigation->page.document, "author-reader-fake");
    CHECK(author_fake != NULL && author_fake != native_reader_root);
    navigation_retire_current_page_scripts(navigation);
    CHECK(navigation->page.runtime == NULL
          && navigation->page.reader_root == native_reader_root
          && navigation->page.reader_root_handle == 0
          && native_reader_root->parent == NULL);
    analysis = (ReaderDocumentAnalysis) {0};
    CHECK(browser_engine_prepare_reader(engine, &analysis)
          && navigation->page.reader_root == native_reader_root
          && native_reader_root->parent
                 == document_body_node(&navigation->page.document)
          && author_fake != navigation->page.reader_root);
    browser_engine_set_reader_candidate_mode(engine, false);
    CHECK(browser_engine_set_user_css(engine, "", 0u));

    /* A full-viewport gradient can share the resolved page-background base
       color while still being the page's entire visible presentation. */
    static const char gradient_only[] =
        "<!doctype html><style>html,body{margin:0;width:100%;height:100%;"
        "background:#fff}body{background-image:linear-gradient(#fff,#ccddee)}"
        "</style><body></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://gradient-only.test/", gradient_only,
              sizeof(gradient_only) - 1u, true)
          && !browser_engine_page_is_visually_blank(engine));

    static const char opacity_hidden_failed[] =
        "<!doctype html><style>article{opacity:0}</style><body><article>"
        RECOVERY_BODY_PROSE
        "<p><a href=/opacity-evidence>Retained evidence link</a></p>"
        "</article><script>throw new Error('bundle failed')"
        "</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://opacity-hidden.test/", opacity_hidden_failed,
              sizeof(opacity_hidden_failed) - 1u, true));
    navigation = browser_engine_navigation(engine);
    browser_engine_test_set_recovery_time_us(
        navigation->page.committed_us);
    analysis = (ReaderDocumentAnalysis) {0};
    CHECK(browser_engine_page_is_visually_blank(engine)
          && browser_engine_prepare_blank_reader_recovery(engine, &analysis)
                 == BROWSER_BLANK_READER_RECOVERY_DEFERRED
          && !analysis.prepared);
    browser_engine_test_set_recovery_time_us(UINT64_MAX);
    CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
    analysis = (ReaderDocumentAnalysis) {0};
    navigation = browser_engine_navigation(engine);
    bool opacity_link_blank = browser_engine_page_is_visually_blank(engine);
    BrowserBlankReaderRecovery opacity_link_recovery =
        browser_engine_prepare_blank_reader_recovery(engine, &analysis);
    if (!(navigation->page.layout.link_count != 0u && opacity_link_blank
          && opacity_link_recovery == BROWSER_BLANK_READER_RECOVERY_AVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_ARTICLE)) {
        fprintf(stderr,
                "opacity-link links=%zu blank=%d recovery=%d prepared=%d "
                "kind=%d commands=%zu first-opacity=%u\n",
                navigation->page.layout.link_count, opacity_link_blank,
                (int) opacity_link_recovery, analysis.prepared,
                (int) analysis.kind, navigation->page.layout.count,
                navigation->page.layout.count == 0u ? 0u
                  : navigation->page.layout.commands[0].opacity_scale);
    }
    CHECK(navigation->page.layout.link_count != 0u && opacity_link_blank
          && opacity_link_recovery == BROWSER_BLANK_READER_RECOVERY_AVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_ARTICLE);

    static const char visibility_hidden_failed[] =
        "<!doctype html><style>article{visibility:hidden}</style>"
        "<body><article>" RECOVERY_BODY_PROSE
        "<p><a href=/visibility-evidence>Retained evidence link</a></p>"
        "</article><script>throw new Error('bundle failed')"
        "</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://visibility-hidden.test/",
              visibility_hidden_failed,
              sizeof(visibility_hidden_failed) - 1u, true));
    CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
    analysis = (ReaderDocumentAnalysis) {0};
    navigation = browser_engine_navigation(engine);
    bool hidden_link_geometry = navigation->page.layout.link_count != 0u;
    for (size_t link = 0u; link < navigation->page.layout.link_count; link++) {
        if (navigation->page.layout.links[link].width != 0
            || navigation->page.layout.links[link].height != 0) {
            hidden_link_geometry = false;
        }
    }
    bool visibility_link_blank = browser_engine_page_is_visually_blank(engine);
    BrowserBlankReaderRecovery visibility_link_recovery =
        browser_engine_prepare_blank_reader_recovery(engine, &analysis);
    if (!(hidden_link_geometry && visibility_link_blank
          && visibility_link_recovery
                 == BROWSER_BLANK_READER_RECOVERY_AVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_ARTICLE)) {
        fprintf(stderr,
                "visibility-link links=%zu hidden=%d blank=%d recovery=%d "
                "prepared=%d kind=%d first=%d,%d commands=%zu opacity=%u\n",
                navigation->page.layout.link_count, hidden_link_geometry,
                visibility_link_blank, (int) visibility_link_recovery,
                analysis.prepared, (int) analysis.kind,
                navigation->page.layout.link_count == 0u ? -1
                  : navigation->page.layout.links[0].width,
                navigation->page.layout.link_count == 0u ? -1
                  : navigation->page.layout.links[0].height,
                navigation->page.layout.count,
                navigation->page.layout.count == 0u ? 0u
                  : navigation->page.layout.commands[0].opacity_scale);
    }
    CHECK(hidden_link_geometry && visibility_link_blank
          && visibility_link_recovery
                 == BROWSER_BLANK_READER_RECOVERY_AVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_ARTICLE);

    /* A failed login/application shell is genuinely degraded and blank but
       has no extracted semantic Reader tree, so it remains unavailable. */
    static const char failed_form_shell[] =
        "<!doctype html><style>body{display:none}</style><body>"
        "<div id=app><form><label>Account <input name=account></label>"
        "<button>Continue</button></form></div>"
        "<script>throw new Error('hydration failed')</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://failed-form.test/", failed_form_shell,
              sizeof(failed_form_shell) - 1u, true));
    CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
    navigation = browser_engine_navigation(engine);
    analysis = (ReaderDocumentAnalysis) {0};
    BrowserBlankReaderRecovery form_recovery =
        browser_engine_prepare_blank_reader_recovery(engine, &analysis);
    if (!(navigation->page.script_degradation_observed
          && navigation->page.layout.link_count == 0u
          && navigation->page.layout.control_count == 0u
          && form_recovery == BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_RAW)) {
        fprintf(stderr,
                "blank form recovery scripts-failed=%zu degraded=%d "
                "commands=%zu links=%zu controls=%zu status=%d "
                "prepared=%d kind=%d confidence=%d bounded=%d pending=%zu\n",
                navigation->page.script_result.scripts_failed,
                navigation->page.script_degradation_observed,
                navigation->page.layout.count,
                navigation->page.layout.link_count,
                navigation->page.layout.control_count, (int) form_recovery,
                analysis.prepared, (int) analysis.kind,
                analysis.high_confidence, analysis.bounded_out,
                navigation->page.script_result.pending_tasks);
    }
    CHECK(navigation->page.script_degradation_observed
          && navigation->page.layout.link_count == 0u
          && navigation->page.layout.control_count == 0u
          && form_recovery == BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_RAW);

    /* NavigationSession's aggregate counters retain diagnostic history. A
       subsequent clean document must use its page-local degradation fact. */
    CHECK(browser_engine_commit_html(
              engine, "https://clean-after-failure.test/", healthy_hidden,
              sizeof(healthy_hidden) - 1u, true));
    navigation = browser_engine_navigation(engine);
    analysis = (ReaderDocumentAnalysis) {0};
    CHECK(!navigation->page.script_degradation_observed
          && navigation->page.layout.count == 0u
          && !navigation->page.stylesheet.static_custom_element_fallback
          && browser_engine_prepare_blank_reader_recovery(
                 engine, &analysis)
                 == BROWSER_BLANK_READER_RECOVERY_NONE
          && !analysis.prepared);

    /* A semantic prefix is useful for a manual Reader request but must not
       become an automatic failure surface when the bounded extractor could
       not inspect or retain the complete document. */
    static const char bounded_prefix[] =
        "<!doctype html><style>.staged{position:absolute;clip:rect(0,0,0,0)}</style><body>"
        "<article class=staged><h1>Oversized report</h1>";
    static const char bounded_unit[] =
        "<p>Bounded semantic paragraph with useful retained evidence.</p>";
    static const char bounded_suffix[] =
        "</article><script>throw new Error('bundle failed')</script>"
        "</body>";
    /* More paragraphs than the largest (8,192-node) extraction bound. */
    const size_t bounded_units = 8300u;
    size_t bounded_length = sizeof(bounded_prefix) - 1u
        + bounded_units * (sizeof(bounded_unit) - 1u)
        + sizeof(bounded_suffix) - 1u;
    char *bounded_html = malloc(bounded_length + 1u);
    CHECK(bounded_html != NULL);
    size_t bounded_at = 0u;
    memcpy(bounded_html + bounded_at, bounded_prefix,
           sizeof(bounded_prefix) - 1u);
    bounded_at += sizeof(bounded_prefix) - 1u;
    for (size_t unit = 0; unit < bounded_units; unit++) {
        memcpy(bounded_html + bounded_at, bounded_unit,
               sizeof(bounded_unit) - 1u);
        bounded_at += sizeof(bounded_unit) - 1u;
    }
    memcpy(bounded_html + bounded_at, bounded_suffix,
           sizeof(bounded_suffix));
    CHECK(bounded_at + sizeof(bounded_suffix) - 1u == bounded_length
          && browser_engine_commit_html(
              engine, "https://bounded-reader.test/", bounded_html,
              bounded_length, true));
    free(bounded_html);
    CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
    navigation = browser_engine_navigation(engine);
    PocDocument *bounded_document = &navigation->page.document;
    lxb_dom_node_t *bounded_body = document_body_node(bounded_document);
    size_t bounded_marker_length = 0u;
    CHECK(bounded_body != NULL
          && document_attribute(
                 bounded_body, "data-tilefinch-reader-kind",
                 &bounded_marker_length) == NULL
          && test_reader_root_node(bounded_document) == NULL);
    const size_t bounded_nodes_before = bounded_document->node_count;
    const size_t bounded_elements_before = bounded_document->element_count;
    const size_t bounded_attributes_before = bounded_document->attribute_count;
    const size_t bounded_text_before = bounded_document->text_bytes;
    const DrawCommand *bounded_commands_before =
        navigation->page.layout.commands;
    const size_t bounded_command_count_before =
        navigation->page.layout.count;
    const NavigationEntry *bounded_entry = navigation_current(navigation);
    const int bounded_scroll_before = bounded_entry == NULL
        ? 0 : bounded_entry->scroll_y;
    BrowserController *bounded_controller =
        browser_engine_controller(engine);
    const ControllerFocusKind bounded_focus_before =
        bounded_controller == NULL ? CONTROLLER_FOCUS_NONE
                                   : bounded_controller->focus_kind;
    const size_t bounded_focus_index_before = bounded_controller == NULL
        ? 0u : bounded_controller->focus_index;
    Budget *bounded_budget = browser_engine_budget(engine);
    const size_t bounded_budget_before = bounded_budget == NULL
        ? 0u : bounded_budget->current;
    analysis = (ReaderDocumentAnalysis) {0};
    BrowserBlankReaderRecovery bounded_recovery =
        browser_engine_prepare_blank_reader_recovery(engine, &analysis);
    if (!(navigation->page.script_degradation_observed
          && bounded_recovery == BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_ARTICLE
          && analysis.bounded_out && analysis.extraction_truncated)) {
        fprintf(stderr,
                "bounded recovery degraded=%d commands=%zu status=%d "
                "prepared=%d kind=%d confidence=%d bounded=%d truncated=%d "
                "visible=%u extracted=%u\n",
                navigation->page.script_degradation_observed,
                navigation->page.layout.count, (int) bounded_recovery,
                analysis.prepared, (int) analysis.kind,
                analysis.high_confidence, analysis.bounded_out,
                analysis.extraction_truncated, analysis.visible_text_bytes,
                analysis.extracted_bytes);
    }
    if (!(document_attribute(
              bounded_body, "data-tilefinch-reader-kind",
              &bounded_marker_length) == NULL
          && test_reader_root_node(bounded_document) == NULL
          && bounded_document->node_count == bounded_nodes_before
          && bounded_document->element_count == bounded_elements_before
          && bounded_document->attribute_count == bounded_attributes_before
          && bounded_document->text_bytes == bounded_text_before
          && navigation->page.layout.commands == bounded_commands_before
          && navigation->page.layout.count == bounded_command_count_before
          && (navigation_current(navigation) == NULL
                ? 0 : navigation_current(navigation)->scroll_y)
                 == bounded_scroll_before
          && (bounded_controller == NULL
                ? CONTROLLER_FOCUS_NONE : bounded_controller->focus_kind)
                 == bounded_focus_before
          && (bounded_controller == NULL
                ? 0u : bounded_controller->focus_index)
                 == bounded_focus_index_before
          && bounded_budget != NULL
          && bounded_budget->current == bounded_budget_before)) {
        fprintf(stderr,
                "bounded rollback marker=%s root=%p nodes=%zu/%zu "
                "elements=%zu/%zu attrs=%zu/%zu text=%zu/%zu "
                "commands=%p/%p count=%zu/%zu scroll=%d/%d "
                "focus=%d/%d index=%zu/%zu budget=%zu/%zu\n",
                document_attribute(
                    bounded_body, "data-tilefinch-reader-kind",
                    &bounded_marker_length) == NULL ? "none" : "present",
                (void *) test_reader_root_node(bounded_document),
                bounded_document->node_count, bounded_nodes_before,
                bounded_document->element_count, bounded_elements_before,
                bounded_document->attribute_count, bounded_attributes_before,
                bounded_document->text_bytes, bounded_text_before,
                (void *) navigation->page.layout.commands,
                (void *) bounded_commands_before,
                navigation->page.layout.count, bounded_command_count_before,
                navigation_current(navigation) == NULL
                    ? 0 : navigation_current(navigation)->scroll_y,
                bounded_scroll_before,
                bounded_controller == NULL
                    ? (int) CONTROLLER_FOCUS_NONE
                    : (int) bounded_controller->focus_kind,
                (int) bounded_focus_before,
                bounded_controller == NULL
                    ? 0u : bounded_controller->focus_index,
                bounded_focus_index_before,
                bounded_budget == NULL ? 0u : bounded_budget->current,
                bounded_budget_before);
    }
    CHECK(navigation->page.script_degradation_observed
          && bounded_recovery == BROWSER_BLANK_READER_RECOVERY_UNAVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_ARTICLE
          && analysis.bounded_out && analysis.extraction_truncated
          && document_attribute(
                 bounded_body, "data-tilefinch-reader-kind",
                 &bounded_marker_length) == NULL
          && test_reader_root_node(bounded_document) == NULL
          && bounded_document->node_count == bounded_nodes_before
          && bounded_document->element_count == bounded_elements_before
          && bounded_document->attribute_count == bounded_attributes_before
          && bounded_document->text_bytes == bounded_text_before
          && navigation->page.layout.commands == bounded_commands_before
          && navigation->page.layout.count == bounded_command_count_before
          && (navigation_current(navigation) == NULL
                ? 0 : navigation_current(navigation)->scroll_y)
                 == bounded_scroll_before
          && (bounded_controller == NULL
                ? CONTROLLER_FOCUS_NONE : bounded_controller->focus_kind)
                 == bounded_focus_before
          && (bounded_controller == NULL
                ? 0u : bounded_controller->focus_index)
                 == bounded_focus_index_before
          && bounded_budget != NULL
          && bounded_budget->current == bounded_budget_before);
    ReaderDocumentAnalysis bounded_manual = {0};
    CHECK(browser_engine_prepare_reader(engine, &bounded_manual)
          && bounded_manual.prepared && bounded_manual.bounded_out
          && bounded_manual.extraction_truncated
          && test_reader_root_node(bounded_document) != NULL);

    /* An unrelated author rejection is degradation evidence, but a live
       timer still owns the first chance to reveal the server-rendered body.
       Recovery must not install its semantic clone ahead of that task. */
    static const char delayed_reveal[] =
        "<!doctype html><style>.staged{display:none}</style>"
        "<body class=staged><article>" RECOVERY_PROSE "</article>"
        "<script>Promise.reject(new Error('optional widget failed'));"
        "setTimeout(()=>document.body.className='',1)</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://delayed-reveal.test/", delayed_reveal,
              sizeof(delayed_reveal) - 1u, true));
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *delayed_body =
        document_body_node(&navigation->page.document);
    analysis = (ReaderDocumentAnalysis) {0};
    CHECK(browser_engine_page_is_visually_blank(engine)
          && navigation->page.script_result.pending_tasks != 0u
          && browser_engine_prepare_blank_reader_recovery(
                 engine, &analysis)
                 == BROWSER_BLANK_READER_RECOVERY_NONE
          && !analysis.prepared
          && test_reader_root_node(&navigation->page.document) == NULL
          && document_attribute(
                 delayed_body, "data-tilefinch-reader-kind",
                 &bounded_marker_length) == NULL);
    bool delayed_layout_changed = false;
    CHECK(browser_engine_advance_runtime(
              engine, 2u, 4u, &delayed_layout_changed)
          && delayed_layout_changed
          && !browser_engine_page_is_visually_blank(engine)
          && browser_engine_prepare_blank_reader_recovery(
                 engine, &analysis)
                 == BROWSER_BLANK_READER_RECOVERY_NONE
          && test_reader_root_node(&navigation->page.document) == NULL
          && document_attribute(
                 delayed_body, "data-tilefinch-reader-kind",
                 &bounded_marker_length) == NULL);

    /* If the last author task settles without revealing pixels, retrying the
       same generation may then admit the complete semantic Reader tree. */
    static const char delayed_still_blank[] =
        "<!doctype html><style>article{visibility:hidden}</style>"
        "<body><article>" RECOVERY_BODY_PROSE
        "<p><a href=/settled-evidence>Retained evidence link</a></p>"
        "</article>"
        "<script>setTimeout(()=>document.querySelector('article')"
        ".setAttribute('data-settled','1'),1);"
        "throw new Error('bundle failed')"
        "</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://delayed-blank.test/", delayed_still_blank,
              sizeof(delayed_still_blank) - 1u, true));
    navigation = browser_engine_navigation(engine);
    analysis = (ReaderDocumentAnalysis) {0};
    BrowserBlankReaderRecovery delayed_blank_recovery =
        browser_engine_prepare_blank_reader_recovery(engine, &analysis);
    if (delayed_blank_recovery != BROWSER_BLANK_READER_RECOVERY_DEFERRED) {
        fprintf(stderr,
                "delayed blank recovery=%d blank=%d degraded=%d pending=%zu "
                "runtime=%p prepared=%d kind=%d\n",
                (int) delayed_blank_recovery,
                browser_engine_page_is_visually_blank(engine),
                navigation->page.script_degradation_observed,
                navigation->page.script_result.pending_tasks,
                (void *) navigation->page.runtime,
                analysis.prepared, (int) analysis.kind);
    }
    CHECK(delayed_blank_recovery == BROWSER_BLANK_READER_RECOVERY_DEFERRED);
    CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
    BrowserBlankReaderRecovery settled_recovery =
        browser_engine_prepare_blank_reader_recovery(engine, &analysis);
    if (settled_recovery == BROWSER_BLANK_READER_RECOVERY_DEFERRED) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        settled_recovery = browser_engine_prepare_blank_reader_recovery(
            engine, &analysis);
    }
    CHECK(settled_recovery == BROWSER_BLANK_READER_RECOVERY_AVAILABLE
          && analysis.prepared && analysis.kind != READER_PAGE_RAW);

    /* A recurring timer has no natural quiescent point. Delayed hydration
       keeps the first bounded window, then the same committed generation
       must expose recovery instead of deferring forever. */
    static const char recurring_still_blank[] =
        "<!doctype html><style>article{visibility:hidden}</style>"
        "<body><article>" RECOVERY_BODY_PROSE
        "<p><a href=/recurring-evidence>Retained evidence link</a></p>"
        "</article>"
        "<script>setInterval(()=>document.body.dataset.heartbeat='1',1);"
        "throw new Error('bundle failed')"
        "</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://recurring-blank.test/",
              recurring_still_blank, sizeof(recurring_still_blank) - 1u,
              true));
    navigation = browser_engine_navigation(engine);
    analysis = (ReaderDocumentAnalysis) {0};
    BrowserBlankReaderRecovery recurring_recovery =
        browser_engine_prepare_blank_reader_recovery(engine, &analysis);
    CHECK(recurring_recovery == BROWSER_BLANK_READER_RECOVERY_DEFERRED);
    for (size_t turn = 0;
         turn < 16u
             && recurring_recovery == BROWSER_BLANK_READER_RECOVERY_DEFERRED;
         turn++) {
        CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
        recurring_recovery = browser_engine_prepare_blank_reader_recovery(
            engine, &analysis);
    }
    CHECK(recurring_recovery == BROWSER_BLANK_READER_RECOVERY_AVAILABLE
          && script_runtime_has_pending_author_work(
                 navigation->page.runtime)
          && analysis.prepared && analysis.kind == READER_PAGE_ARTICLE);

    /* Script failure never overrides already useful author pixels. */
    static const char visible_failed[] =
        "<!doctype html><body><main>" RECOVERY_PROSE
        "<a href=/visible-evidence>Read visible evidence</a>"
        "</main><script>throw new Error('late enhancement failed')"
        "</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://visible-failed.test/", visible_failed,
              sizeof(visible_failed) - 1u, true));
    navigation = browser_engine_navigation(engine);
    analysis = (ReaderDocumentAnalysis) {0};
    CHECK(navigation->page.script_degradation_observed
          && navigation->page.layout.count != 0u
          && navigation->page.layout.link_count != 0u
          && !browser_engine_page_is_visually_blank(engine)
          && browser_engine_prepare_blank_reader_recovery(
                 engine, &analysis)
                 == BROWSER_BLANK_READER_RECOVERY_NONE
          && !analysis.prepared);

    /* Blank-page recovery does not depend on optional auto-Reader's
       confidence: proven blank output plus a real script failure admits the
       independently useful extracted semantic tree of this main-root
       article whatever its confidence. */
    static const char degraded_article[] =
        "<!doctype html><style>.staged{position:absolute;clip:rect(0,0,0,0)}</style><body>"
        "<main class=staged>" RECOVERY_PROSE
        "<a href=/details>Read details</a></main>"
        "<script>throw new Error('bundle initialization failed')"
        "</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://degraded-article.test/", degraded_article,
              sizeof(degraded_article) - 1u, true));
    CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
    navigation = browser_engine_navigation(engine);
    char cookie_css[CONTENT_BLOCKER_COOKIE_CSS_LIMIT];
    size_t cookie_css_length = 0u;
    CHECK(content_blocker_cookie_banner_css(
              cookie_css, sizeof(cookie_css), &cookie_css_length)
          && browser_engine_apply_user_css(
                 engine, cookie_css, cookie_css_length)
          && navigation->page.layout.count == 0u);
    CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
    analysis = (ReaderDocumentAnalysis) {0};
    CHECK(navigation->page.script_degradation_observed
          && navigation->page.layout.link_count == 0u
          && navigation->page.layout.control_count == 0u
          && browser_engine_prepare_blank_reader_recovery(
                 engine, &analysis)
                 == BROWSER_BLANK_READER_RECOVERY_AVAILABLE
          && analysis.prepared && analysis.kind == READER_PAGE_ARTICLE);
    char css[SITE_ADAPTER_READER_CSS_LIMIT
             + CONTENT_BLOCKER_COOKIE_CSS_LIMIT];
    char adapter[32];
    CHECK(site_adapter_reader_css(
              "https://degraded-article.test/",
              SITE_ADAPTER_READER_FONT_SANS, 100u,
              css, SITE_ADAPTER_READER_CSS_LIMIT,
              adapter, sizeof(adapter)));
    size_t css_length = strlen(css);
    CHECK(cookie_css_length
              <= sizeof(css) - css_length - 1u);
    memcpy(css + css_length, cookie_css, cookie_css_length + 1u);
    css_length += cookie_css_length;
    CHECK(browser_engine_apply_user_css(engine, css, css_length));
    navigation = browser_engine_navigation(engine);
    bool recovered_details_link = false;
    for (size_t link = 0; link < navigation->page.layout.link_count; link++) {
        if (navigation->page.layout.links[link].url != NULL
            && strstr(navigation->page.layout.links[link].url,
                      "/details") != NULL) {
            recovered_details_link = true;
            break;
        }
    }
    CHECK(navigation->page.layout.count != 0u
          && recovered_details_link
          && browser_engine_render_frame(engine, NULL));

#undef RECOVERY_PROSE
#undef RECOVERY_BODY_PROSE
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_test_set_recovery_time_us(0u);
    browser_engine_destroy(engine);
    return 0;
}

static lxb_dom_node_t *test_declared_media_card_node(PocDocument *document)
{
    if (document == NULL || document->html == NULL) return NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    size_t visited = 0u;
    for (lxb_dom_node_t *node = root;
         node != NULL && visited++ < 16384u;) {
        size_t length = 0u;
        if (document_attribute(
                node, "data-tilefinch-declared-media-card", &length)
            != NULL) return node;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != root && node->next == NULL)
            node = node->parent;
        node = node == NULL || node == root ? NULL : node->next;
    }
    return NULL;
}

/* A transient insertion refusal is asked again after another settle
   window, at most twice: the second retry refused answers UNAVAILABLE. */
static bool test_declared_media_card_refusals_exhaust(BrowserEngine *engine)
{
    for (unsigned attempt = 0u; attempt < 2u; attempt++) {
        for (size_t tick = 0u; tick < 13u; tick++) {
            if (!browser_engine_advance_runtime(engine, 2u, 4u, NULL))
                return false;
        }
        navigation_test_refuse_next_same_document_relayout();
        BrowserDeclaredMediaCard card =
            browser_engine_prepare_declared_media_card(engine);
        if (card != (attempt == 0u ? BROWSER_DECLARED_MEDIA_CARD_DEFERRED
                                    : BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE))
            return false;
    }
    return strcmp(browser_engine_declared_media_card_reason(engine),
                  "refused") == 0;
}

/* focus-page-media (validation input scripts): focus what Play acts on. */
static int test_focus_page_media(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 4u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    TilefinchMediaAccess access = {.engine = engine};
    browser_engine_test_set_recovery_time_us(UINT64_MAX);
    BrowserController *controller = NULL;

    /* A skip link first, then the page's playable video. */
    static const char author[] =
        "<!doctype html><body><a href=#main>Skip to main content</a>"
        "<video id=v controls src=/movie-240.mp4></video>"
        "<video id=w controls src=/other.mp4></video>"
        "<script>document.getElementById('v').addEventListener('click',"
        "function(e){e.preventDefault()})</script>";
    CHECK(browser_engine_commit_html(
              engine, "https://focus.example.test/a", author,
              sizeof(author) - 1u, true)
          && tilefinch_media_focus(&access) == TILEFINCH_PAGE_MEDIA_AUTHOR
          && (controller = browser_engine_controller(engine)) != NULL
          && controller->focus_kind == CONTROLLER_FOCUS_CONTROL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    size_t length = 0u;
    const char *id = document_attribute(
        navigation->page.layout.controls[controller->focus_index].node,
        "id", &length);
    CHECK(id != NULL && length == 1u && id[0] == 'v');
    /* Cross on the focused author video opens its media natively even
       though the page's handler cancels the click, and that focus counts
       as page media (Cross beats the page-scripts notice there). The skip
       link does not. */
    ControllerAction media_action = {0};
    CHECK(browser_engine_focus_on_page_media(engine)
          && browser_engine_activate(engine, &media_action)
          && media_action.type == CONTROLLER_ACTION_MEDIA
          && strcmp(media_action.url,
                    "https://focus.example.test/movie-240.mp4") == 0);
    navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.layout.link_count != 0u
          && browser_engine_focus_node(
                 engine, navigation->page.layout.links[0].node)
          && !browser_engine_focus_on_page_media(engine));

    /* A blob-only player before a sourceless one: neither can open, the
       first laid-out one is the element Play would build from. */
    static const char element[] =
        "<!doctype html><body><a href=/>Home</a>"
        "<video id=b src='blob:https://focus.example.test/1'></video>"
        "<video id=n></video>";
    CHECK(browser_engine_commit_html(
              engine, "https://focus.example.test/e", element,
              sizeof(element) - 1u, true)
          && tilefinch_media_focus(&access)
                 == TILEFINCH_PAGE_MEDIA_ELEMENT);
    navigation = browser_engine_navigation(engine);
    id = document_attribute(
        navigation->page.layout.controls[controller->focus_index].node,
        "id", &length);
    CHECK(id != NULL && length == 1u && id[0] == 'b');

    /* The declared media card wins over any author media. */
    static const char card_page[] =
        "<!doctype html><body><a href=/>Home</a>"
        "<video id=b src='blob:https://focus.example.test/2'></video>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\",\"contentUrl\":\"/movie-240.mp4\"}"
        "</script><script>0</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://focus.example.test/c", card_page,
        sizeof(card_page) - 1u, true));
    BrowserDeclaredMediaCard card =
        browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    navigation = browser_engine_navigation(engine);
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && tilefinch_media_focus(&access) == TILEFINCH_PAGE_MEDIA_CARD
          && browser_engine_focus_on_page_media(engine)
          && navigation->page.layout.controls[controller->focus_index].node
                 == navigation->page.document.declared_video_card_node);

    /* A player: a non-focusable wrapper whose <video> has only <source>
       children and is not laid out (hidden, as players hide the bare
       element behind their chrome until playback), plus a separate play
       button. Play's
       author media is the video; the step must reach it through the
       player's own focus target, since the video is not one. */
    static const char wrapped[] =
        "<!doctype html><body><a href=#main>Skip to main content</a>"
        "<div class=player style=\"position:relative;width:320px;"
        "height:180px\"><video id=pv style=\"display:none\">"
        "<source type=video/mp4 src=/clip-360.mp4>"
        "<source type=video/webm src=/clip-360.webm></video>"
        "<div class=chrome><button id=pb>Play</button></div></div>"
        "<a href=/next>Next</a>";
    CHECK(browser_engine_commit_html(
        engine, "https://focus.example.test/w", wrapped,
        sizeof(wrapped) - 1u, true));
    TilefinchMediaFocusTarget wrapped_target = tilefinch_media_focus(&access);
    navigation = browser_engine_navigation(engine);
    CHECK(wrapped_target == TILEFINCH_PAGE_MEDIA_AUTHOR_PLAYER
          && strcmp(psp_input_page_media_target_name(wrapped_target),
                    "author-player") == 0
          && controller->focus_kind == CONTROLLER_FOCUS_CONTROL);
    id = document_attribute(
        navigation->page.layout.controls[controller->focus_index].node,
        "id", &length);
    CHECK(id != NULL && length == 2u && memcmp(id, "pb", 2u) == 0);
    CHECK(browser_engine_focus_on_page_media(engine));
    navigation = browser_engine_navigation(engine);
    CHECK(browser_engine_focus_node(
              engine, navigation->page.layout.links[0].node)
          && !browser_engine_focus_on_page_media(engine));

    static const char plain[] =
        "<!doctype html><body><a href=/>Home</a><p>No media.</p>";
    CHECK(browser_engine_commit_html(
              engine, "https://focus.example.test/p", plain,
              sizeof(plain) - 1u, true)
          && tilefinch_media_focus(&access) == TILEFINCH_PAGE_MEDIA_NONE
          && strcmp(psp_input_page_media_target_name(
                        TILEFINCH_PAGE_MEDIA_NONE), "none") == 0
          && !browser_engine_focus_on_page_media(engine));

    browser_engine_test_set_recovery_time_us(0u);
    Budget *budget = browser_engine_budget(engine);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_declared_media_card_recovery(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 4u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 8u;
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_test_set_recovery_time_us(UINT64_MAX);
    /* Past the wall settle, inside the never-quiet cap: the tick window
       decides, as these cases expect. */
    browser_engine_test_set_recovery_elapsed_us(1000000u);

    /* A healthy page that declares nothing pays no walk and no deferral. */
    static const char undeclared[] =
        "<!doctype html><body><img width=320 height=180 src=/poster.jpg>"
        "<a href=/next>Next</a><script>0</script>";
    CHECK(browser_engine_commit_html(
              engine, "https://card.example.test/plain", undeclared,
              sizeof(undeclared) - 1u, true)
          && browser_engine_prepare_declared_media_card(engine)
                 == BROWSER_DECLARED_MEDIA_CARD_NONE
          && media_declared_video_discovery_count(
                 &browser_engine_navigation(engine)->page.document) == 0u
          && test_declared_media_card_node(
                 &browser_engine_navigation(engine)->page.document) == NULL);

    /* A healthy page with its own playable video keeps it alone. */
    static const char healthy_playable[] =
        "<!doctype html><body><a href=/next>Next</a>"
        "<video controls src=/movie-240.mp4></video>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\",\"contentUrl\":\"/movie-240.mp4\","
        "\"thumbnailUrl\":\"/poster.jpg\"}</script><script>0</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/watch", healthy_playable,
        sizeof(healthy_playable) - 1u, true));
    BrowserDeclaredMediaCard card =
        browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_NONE
          && test_declared_media_card_node(
                 &browser_engine_navigation(engine)->page.document) == NULL);

    /* A healthy page whose player only feeds Media Source (blob:) and which
       declares an HLS stream: the card is offered at body top, the first
       forward d-pad press from no focus lands on it ahead of link 0, and
       Play opens the declared stream. The author element, activated, also
       skips its blob: source for the declared stream. */
    static const char healthy_mse[] =
        "<!doctype html><meta property=video:duration content=3661>"
        "<style>body{margin:0}header{position:fixed;"
        "inset:0 0 auto;height:64px;background:#101830;z-index:10}</style>"
        "<body><header></header><a href=/home>Home</a>"
        "<div class=player><video id=author "
        "src='blob:https://card.example.test/0f3c'></video></div>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\",\"name\":\"Stream fixture\","
        "\"contentUrl\":\"https://media.card.example.test/master.m3u8\","
        "\"thumbnailUrl\":\"/poster.jpg\"}</script>"
        "<script>window.playerReady=1</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/stream", healthy_mse,
        sizeof(healthy_mse) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(!navigation->page.script_degradation_observed
          && navigation->page.script_result.scripts_failed == 0u);
    card = browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *node = test_declared_media_card_node(
        &navigation->page.document);
    size_t marker_length = 0u;
    const char *marker = node == NULL ? NULL : document_attribute(
        node, "data-tilefinch-declared-media-card", &marker_length);
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && node == document_body_node(&navigation->page.document)->first_child
          && marker != NULL && marker_length == sizeof("synthetic") - 1u
          && memcmp(marker, "synthetic", marker_length) == 0);
    const LayoutNodeBox *card_box = layout_box_for_node(
        &navigation->page.layout, node);
    CHECK(card_box != NULL && card_box->y >= 72
          && card_box->height <= navigation->viewport.css_height / 2);
    uint64_t attempt = navigation_begin(navigation);
    navigation_cancel(navigation, attempt);
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && navigation->page.document.declared_video_card_node == node);
    ComputedStyle card_style = style_for_node(
        &navigation->page.stylesheet, node, NULL);
    CHECK(card_style.object_fit == LAYOUT_IMAGE_FIT_CONTAIN);
    size_t duration_length = 0u;
    const char *duration = document_attribute(
        node, "data-tilefinch-media-duration", &duration_length);
    CHECK(duration != NULL && duration_length == 7u
          && memcmp(duration, "1:01:01", duration_length) == 0);
    ControllerAction action = {0};
    BrowserController *card_controller = browser_engine_controller(engine);
    CHECK(card_controller->focus_kind == CONTROLLER_FOCUS_NONE
          && browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
          && card_controller->focus_kind == CONTROLLER_FOCUS_CONTROL
          && navigation->page.layout.controls[card_controller->focus_index]
                     .node == node
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && action.media_kind == MEDIA_DISCOVERY_HLS
          && strcmp(action.url,
                    "https://media.card.example.test/master.m3u8") == 0);
    lxb_dom_node_t *author = NULL;
    for (size_t i = 0u; i < navigation->page.layout.control_count; i++) {
        lxb_dom_node_t *candidate = navigation->page.layout.controls[i].node;
        size_t id_length = 0u;
        const char *id = document_attribute(candidate, "id", &id_length);
        if (id != NULL && id_length == 6u && memcmp(id, "author", 6u) == 0)
            author = candidate;
    }
    action = (ControllerAction) {0};
    CHECK(author != NULL
          && browser_engine_focus_node(engine, author)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && strcmp(action.url,
                    "https://media.card.example.test/master.m3u8") == 0);

    /* A player that never attaches a source counts as nothing to play; a
       page declaring only its player page gets the card, and Play takes
       the embed hop. */
    static const char healthy_embed[] =
        "<!doctype html><head><meta property=og:type content=video.other>"
        "<meta name=twitter:player "
        "content='https://player.card.example.test/embed/7'></head>"
        "<body><h1>Episode</h1><div class=player><video></video></div>"
        "<script>0</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/episode", healthy_embed,
        sizeof(healthy_embed) - 1u, true));
    card = browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    navigation = browser_engine_navigation(engine);
    node = test_declared_media_card_node(&navigation->page.document);
    action = (ControllerAction) {0};
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED && node != NULL
          && browser_engine_focus_node(engine, node)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE && action.embed_hop
          && strcmp(action.url,
                    "https://player.card.example.test/embed/7") == 0);

    static const char exact[] =
        "<!doctype html><style>img{display:block;width:320px;height:180px}"
        "</style><body><img id=poster src='/poster.jpg?exact=1'>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\",\"name\":\"Fixture video\","
        "\"duration\":\"PT1M\",\"thumbnailUrl\":"
        "\"/poster.jpg?exact=1\",\"contentUrl\":\"/movie-240.mp4\"}"
        "</script><script>document.body.addEventListener('click',function(e){"
        "e.preventDefault()});throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/watch", exact,
        sizeof(exact) - 1u, true));
    card = browser_engine_prepare_declared_media_card(engine);
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED
          && media_declared_video_discovery_count(
                 &browser_engine_navigation(engine)->page.document) == 0u);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
        if (card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED) {
            CHECK(media_declared_video_discovery_count(
                      &browser_engine_navigation(engine)->page.document)
                  == 0u);
        }
    }
    navigation = browser_engine_navigation(engine);
    node = test_declared_media_card_node(&navigation->page.document);
    marker = node == NULL ? NULL : document_attribute(
        node, "data-tilefinch-declared-media-card", &marker_length);
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && media_declared_video_discovery_count(
                 &navigation->page.document) == 1u
          && marker != NULL && marker_length == sizeof("thumbnail") - 1u
          && memcmp(marker, "thumbnail", marker_length) == 0);
    action = (ControllerAction) {0};
    CHECK(browser_engine_focus_node(engine, node)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && action.media_node_handle == 0
          && strcmp(action.url,
                    "https://card.example.test/movie-240.mp4") == 0);
    BrowserFindSnapshot find = {0};
    CHECK(browser_engine_find_begin(engine, "Fixture video", &find)
          && find.match_count == 0u);
    browser_engine_find_clear(engine);

    static const char near_miss[] =
        "<!doctype html><style>img{display:block;width:320px;height:180px}"
        "</style><body><img src='/poster.jpg?exact=2'>"
        "<meta property=og:video content=/movie-360.mp4>"
        "<meta property=og:image content='/poster.jpg?exact=1'>"
        "<script>throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/near", near_miss,
        sizeof(near_miss) - 1u, true));
    card = browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    navigation = browser_engine_navigation(engine);
    node = test_declared_media_card_node(&navigation->page.document);
    marker = node == NULL ? NULL : document_attribute(
        node, "data-tilefinch-declared-media-card", &marker_length);
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && node == document_body_node(&navigation->page.document)->first_child
          && marker != NULL && marker_length == sizeof("synthetic") - 1u
          && memcmp(marker, "synthetic", marker_length) == 0);

    static const char divergent[] =
        "<!doctype html><meta property=og:video content=/declared-360.mp4>"
        "<script type=application/json>"
        "{\"download\":\"/unrelated-240.mp4\"}</script>"
        "<script>throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/divergent", divergent,
        sizeof(divergent) - 1u, true));
    card = browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    navigation = browser_engine_navigation(engine);
    node = test_declared_media_card_node(&navigation->page.document);
    action = (ControllerAction) {0};
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && node != NULL
          && browser_engine_focus_node(engine, node)
          && browser_engine_activate(engine, &action)
          && strcmp(action.url,
                    "https://card.example.test/declared-360.mp4") == 0);

    static const char thumbnail_rollback[] =
        "<!doctype html><style>img{display:block;width:320px;height:180px}"
        "</style><body><img src=/rollback-poster.jpg>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\","
        "\"thumbnailUrl\":\"/rollback-poster.jpg\","
        "\"contentUrl\":\"/rollback-240.mp4\"}</script>"
        "<script>throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/thumbnail-rollback",
        thumbnail_rollback, sizeof(thumbnail_rollback) - 1u, true));
    navigation = browser_engine_navigation(engine);
    PocDocument *thumbnail_document = &navigation->page.document;
    lxb_dom_node_t *thumbnail_body = document_body_node(thumbnail_document);
    lxb_dom_node_t *thumbnail_image = thumbnail_body->first_child;
    size_t thumbnail_nodes = thumbnail_document->node_count;
    size_t thumbnail_elements = thumbnail_document->element_count;
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED);
    for (size_t tick = 0u; tick < 12u; tick++)
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
    navigation_test_refuse_next_same_document_relayout();
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED
          && test_declared_media_card_node(thumbnail_document) == NULL
          && thumbnail_body->first_child == thumbnail_image
          && thumbnail_image->parent == thumbnail_body
          && thumbnail_document->node_count == thumbnail_nodes
          && thumbnail_document->element_count == thumbnail_elements);
    CHECK(test_declared_media_card_refusals_exhaust(engine)
          && test_declared_media_card_node(thumbnail_document) == NULL
          && thumbnail_body->first_child == thumbnail_image);

    static const char rollback[] =
        "<!doctype html><body><article id=original>Stable source</article>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\","
        "\"contentUrl\":\"/movie-240.mp4\"}</script>"
        "<script>throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/rollback", rollback,
        sizeof(rollback) - 1u, true));
    navigation = browser_engine_navigation(engine);
    PocDocument *rollback_document = &navigation->page.document;
    lxb_dom_node_t *rollback_body = document_body_node(rollback_document);
    lxb_dom_node_t *original_first = rollback_body->first_child;
    size_t original_nodes = rollback_document->node_count;
    size_t original_elements = rollback_document->element_count;
    size_t original_attributes = rollback_document->attribute_count;
    size_t original_text = rollback_document->text_bytes;
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED);
    for (size_t tick = 0u; tick < 12u; tick++)
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
    navigation_test_refuse_next_same_document_relayout();
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED
          && test_declared_media_card_node(rollback_document) == NULL
          && navigation->page.loaded
          && rollback_body->first_child == original_first
          && rollback_document->node_count == original_nodes
          && rollback_document->element_count == original_elements
          && rollback_document->attribute_count == original_attributes
          && rollback_document->text_bytes == original_text);
    CHECK(test_declared_media_card_refusals_exhaust(engine)
          && test_declared_media_card_node(rollback_document) == NULL
          && rollback_body->first_child == original_first);

    /* Repeated author invalidation must not block other recovery forever.
       A dirty sheet cannot be accepted as part of our reversible edit. */
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/unsettled", rollback,
        sizeof(rollback) - 1u, true));
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED);
    for (unsigned window = 0; window < 3; window++) {
        for (unsigned tick = 0; tick < 13; tick++)
            CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        navigation->style_rebuild_required = true;
        card = browser_engine_prepare_declared_media_card(engine);
        CHECK(card == (window < 2 ? BROWSER_DECLARED_MEDIA_CARD_DEFERRED
                                  : BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE));
        CHECK(navigation->style_rebuild_required && navigation->page.loaded
              && test_declared_media_card_node(&navigation->page.document) == NULL);
        navigation->style_rebuild_required = false;
    }

    static const char independent_settle[] =
        "<!doctype html><body><main><h1>Retained page</h1>"
        "<p>Useful server text remains available when the application bundle "
        "does not start on this device.</p></main>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\","
        "\"contentUrl\":\"/settle-240.mp4\"}</script>"
        "<script>setInterval(function(){},1000);"
        "throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/independent-settle",
        independent_settle, sizeof(independent_settle) - 1u, true));
    ReaderDocumentAnalysis settle_analysis = {0};
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED
          && browser_engine_prepare_basic_view_recovery(
                 engine, &settle_analysis)
                 == BROWSER_BASIC_VIEW_RECOVERY_DEFERRED);
    for (size_t tick = 0u; tick < 12u; tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        if (tick + 1u < 12u) {
            CHECK(browser_engine_prepare_declared_media_card(engine)
                      == BROWSER_DECLARED_MEDIA_CARD_DEFERRED
                  && browser_engine_prepare_basic_view_recovery(
                         engine, &settle_analysis)
                         == BROWSER_BASIC_VIEW_RECOVERY_DEFERRED);
        }
    }
    navigation_test_refuse_next_same_document_relayout();
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED
          && browser_engine_prepare_basic_view_recovery(
                 engine, &settle_analysis)
                 == BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE);
    CHECK(test_declared_media_card_refusals_exhaust(engine));

    static const char uncorroborated[] =
        "<!doctype html><body><div data-src=/lazy-240.mp4>Lazy shell</div>"
        "<script>throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/uncorroborated",
        uncorroborated, sizeof(uncorroborated) - 1u, true));
    card = browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_NONE
          && test_declared_media_card_node(
                 &browser_engine_navigation(engine)->page.document) == NULL);
    PocDocument *uncorroborated_document =
        &browser_engine_navigation(engine)->page.document;
    size_t uncorroborated_scans =
        media_declared_video_discovery_count(uncorroborated_document);
    CHECK(uncorroborated_scans == 1u
          && browser_engine_prepare_declared_media_card(engine)
                 == BROWSER_DECLARED_MEDIA_CARD_NONE
          && media_declared_video_discovery_count(uncorroborated_document)
                 == uncorroborated_scans);

    static const char spoofed_marker[] =
        "<!doctype html><body><button "
        "data-tilefinch-declared-media-card=synthetic>Author button</button>"
        "<script>throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/spoof", spoofed_marker,
        sizeof(spoofed_marker) - 1u, true));
    card = browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    navigation = browser_engine_navigation(engine);
    node = document_body_node(&navigation->page.document)->first_child;
    action = (ControllerAction) {0};
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_NONE
          && !document_is_declared_video_card(
                 &navigation->page.document, node)
          && browser_engine_focus_node(engine, node)
          && browser_engine_activate(engine, &action)
          && action.type != CONTROLLER_ACTION_MEDIA);

    static const char author_video[] =
        "<!doctype html><body><video controls></video>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\",\"name\":\"Fixture title\","
        "\"duration\":\"PT1M\","
        "\"contentUrl\":\"/movie-240.mp4\"}</script>"
        "<script>throw new Error('bundle failed')</script>";
    bool rung1_committed = browser_engine_commit_html(
        engine, "https://card.example.test/rung1", author_video,
        sizeof(author_video) - 1u, true);
    BrowserDeclaredMediaCard rung1_card = rung1_committed
        ? browser_engine_prepare_declared_media_card(engine)
        : BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE;
    for (size_t tick = 0u;
         rung1_card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 16u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        rung1_card = browser_engine_prepare_declared_media_card(engine);
    }
    CHECK(rung1_committed
          && rung1_card == BROWSER_DECLARED_MEDIA_CARD_NONE
          && test_declared_media_card_node(
                 &browser_engine_navigation(engine)->page.document) == NULL);
    navigation = browser_engine_navigation(engine);
    CHECK(test_reader_text_command(
              &navigation->page.layout, "Fixture title") != NULL
          && test_reader_text_command(
                 &navigation->page.layout, "1:00") != NULL);
    static const char blocked_csp[] =
        "content-security-policy: media-src 'none'\n";
    navigation = browser_engine_navigation(engine);
    CHECK(tilefinch_csp_parse_response_headers(
              &navigation->page.document.content_security_policy,
              "https://card.example.test/rung1", blocked_csp,
              sizeof(blocked_csp) - 1u, false));
    action = (ControllerAction) {0};
    CHECK(!controller_build_document_media_action(
        browser_engine_controller(engine), &action));

    static const char basic_video[] =
        "<!doctype html><head><script type=application/ld+json>"
        "{\"@context\":\"https://schema.org\","
        "\"@type\":\"VideoObject\",\"name\":\"Basic fixture\","
        "\"contentUrl\":\"/basic-240.mp4\"}</script></head><body>"
        "<main><h1>Basic fixture</h1>"
        "<p>Useful retained description for the declared video.</p>"
        "<p>Another bounded paragraph remains available after scripts retire."
        "</p></main></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/basic", basic_video,
        sizeof(basic_video) - 1u, true));
    ReaderDocumentAnalysis basic_analysis = {0};
    CHECK(browser_engine_prepare_basic_view(engine, &basic_analysis)
          && basic_analysis.kind == READER_PAGE_BASIC);
    char basic_css[SITE_ADAPTER_READER_CSS_LIMIT];
    char basic_adapter[32];
    CHECK(site_adapter_reader_css(
              "https://card.example.test/basic",
              SITE_ADAPTER_READER_FONT_SANS, 100u,
              basic_css, sizeof(basic_css), basic_adapter,
              sizeof(basic_adapter))
          && browser_engine_apply_user_css(
                 engine, basic_css, strlen(basic_css))
          && browser_engine_activate_basic_view(engine));
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *basic_media = NULL;
    for (size_t i = 0u; i < navigation->page.layout.control_count; i++) {
        lxb_dom_node_t *candidate = navigation->page.layout.controls[i].node;
        size_t candidate_marker_length = 0u;
        if (document_attribute(
                candidate, "data-tilefinch-declared-media-card",
                &candidate_marker_length) != NULL) {
            basic_media = candidate;
            break;
        }
    }
    action = (ControllerAction) {0};
    CHECK(basic_media != NULL
          && browser_engine_focus_node(engine, basic_media)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && action.media_node_handle == 0
          && strcmp(action.url,
                    "https://card.example.test/basic-240.mp4") == 0);

    static const char shell_refusal[] =
        "<!doctype html><body><article>Stable source</article>"
        "<input id=draft><div style='height:800px'></div>"
        "<script type=application/ld+json>"
        "{\"@type\":\"VideoObject\","
        "\"contentUrl\":\"/shell-refusal-240.mp4\"}</script>"
        "<script>throw new Error('bundle failed')</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://card.example.test/shell-refusal", shell_refusal,
        sizeof(shell_refusal) - 1u, true));
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED);
    for (size_t tick = 0u; tick < 12u; tick++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
    }
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *draft = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html), "draft");
    CHECK(draft && browser_engine_focus_node(engine, draft)
          && browser_engine_insert_text(engine, "river", 5)
          && browser_engine_scroll_by(engine, 56)
          && browser_engine_render_frame(engine, NULL));
    int saved_y = navigation_current(navigation)->scroll_y;
    size_t relayouts = navigation->incremental_relayouts, pixel_count;
    const uint16_t *pixels = browser_engine_framebuffer(engine, &pixel_count);
    CHECK(pixels && pixel_count && saved_y > 0);
    uint64_t checksum = frame_checksum(pixels, pixel_count);
    browser_engine_test_refuse_next_render_shell_init();
    card = browser_engine_prepare_declared_media_card(engine);
    char value[16];
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED
          && navigation->page.loaded
          && navigation->incremental_relayouts == relayouts
          && test_declared_media_card_node(&navigation->page.document) == NULL
          && navigation_current(navigation)->scroll_y == saved_y
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && strcmp(value, "river") == 0
          && browser_engine_render_frame(engine, NULL)
          && frame_checksum(browser_engine_framebuffer(engine, NULL), pixel_count) == checksum);
    for (unsigned i = 0; i < 16 && card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED; i++) {
        CHECK(browser_engine_advance_runtime(engine, 2u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && navigation->incremental_relayouts == relayouts + 1u
          && browser_engine_render_frame(engine, NULL)
          && controller_focused_node(browser_engine_controller(engine)) == draft
          && browser_engine_insert_text(engine, "!", 1));

    Budget *budget = browser_engine_budget(engine);
    browser_engine_test_set_recovery_elapsed_us(0u);
    CHECK(browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    browser_engine_test_set_recovery_time_us(0u);
    return 0;
}

static int test_basic_view_admission_and_presentation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 4u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    /* Presentation semantics, not bootstrap allocation exhaustion. */
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 8u;
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_test_set_recovery_time_us(UINT64_MAX);

    static const char page[] =
        "<!doctype html><head><base href='https://search.example.test/catalog/'>"
        "</head><body><header><h1 id=top>Catalog</h1>"
        "<a id=details-jump href='https://catalog.example.test/#details'>"
        "Details</a></header>"
        "<nav><a id=legacy-jump "
        "href='https://catalog.example.test/#legacy'>Legacy section</a></nav>"
        "<main><p>Useful server-rendered catalog content.</p>"
        "<form role=search method=get action='find'>"
        "<label for=query>Search</label>"
        "<input id=query type=search name=q>"
        "<button id=search-submit type=submit>Go</button></form>"
        "<form method=post action='/signin'><label>Account"
        "<input name=account></label><button>Sign in</button></form>"
        "<p>Catalog background paragraph one.</p>"
        "<p>Catalog background paragraph two.</p>"
        "<p>Catalog background paragraph three.</p>"
        "<p>Catalog background paragraph four.</p>"
        "<p>Catalog background paragraph five.</p>"
        "<p>Catalog background paragraph six.</p>"
        "<p>Catalog background paragraph seven.</p>"
        "<p>Catalog background paragraph eight.</p>"
        "<div id=details><h2>Details</h2><p>Item details.</p>"
        "<figure><img src='/item.png' alt=Item>"
        "<figcaption>Item caption</figcaption></figure></div>"
        "<a name=legacy></a><p>Content after the legacy anchor.</p>"
        "</main></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://catalog.example.test/", page,
        sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    size_t raw_links = navigation->page.layout.link_count;
    size_t raw_controls = navigation->page.layout.control_count;
    ReaderDocumentAnalysis basic = {0};
    CHECK(raw_links >= 2u && raw_controls >= 4u);
    CHECK(browser_engine_prepare_basic_view(engine, &basic));
    CHECK(basic.prepared && basic.kind == READER_PAGE_BASIC
          && basic.retained_forms == 1u && !basic.bounded_out);
    CHECK(browser_engine_prepare_basic_view(engine, NULL));
    CHECK(!browser_engine_prepare_reader(engine, NULL));
    lxb_dom_node_t *body = document_body_node(&navigation->page.document);
    size_t kind_length = 0u;
    const char *kind = document_attribute(
        body, "data-tilefinch-reader-kind", &kind_length);
    CHECK(kind != NULL && kind_length == 5u
          && memcmp(kind, "basic", 5u) == 0);
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(site_adapter_reader_css(
              "https://catalog.example.test/",
              SITE_ADAPTER_READER_FONT_SANS, 100u,
              css, sizeof(css), adapter, sizeof(adapter))
          && strstr(css, "reader-root=basic") != NULL
          && browser_engine_apply_user_css(engine, css, strlen(css)));
    navigation = browser_engine_navigation(engine);
    bool authored_fragment = false;
    size_t authored_link_regions = 0;
    for (size_t i = 0; i < navigation->page.layout.link_count; i++) {
        const char *url = navigation->page.layout.links[i].url;
        if (url != NULL && strcmp(url, "#" READER_BASIC_MAIN_FRAGMENT) != 0)
            authored_link_regions++;
        if (url != NULL && strstr(url, "#details") != NULL
            && strstr(url, "tilefinch-extracted-") == NULL) {
            authored_fragment = true;
        }
    }
    CHECK(authored_link_regions >= 1u && authored_link_regions <= raw_links);
    CHECK(navigation->page.layout.control_count >= 2u
          && navigation->page.layout.control_count < raw_controls);
    CHECK(authored_fragment);
    /* Basic is specifically the script-independent recovery surface. Retire
       the otherwise idle realm before exercising its actions so the test
       pins native fragment and form behavior rather than QuickJS headroom. */
    CHECK(browser_engine_set_javascript_enabled(engine, false));
    navigation = browser_engine_navigation(engine);
    size_t loads_before = navigation->loads_started;
    uint64_t generation_before = navigation->generation;
    ControllerAction basic_action = {0};
    lxb_dom_node_t *fold_summary = NULL;
    for (size_t i = 0; i < navigation->page.layout.control_count; i++) {
        lxb_dom_node_t *candidate = navigation->page.layout.controls[i].node;
        size_t name_length = 0;
        const char *name = document_element_name(candidate, &name_length);
        if (name != NULL && name_length == 7u && memcmp(name, "summary", 7u) == 0)
            fold_summary = candidate;
    }
    CHECK(fold_summary != NULL && browser_engine_focus_node(engine, fold_summary)
          && browser_engine_activate(engine, &basic_action)
          && basic_action.type == CONTROLLER_ACTION_CONTROL
          && navigation->page.layout.link_count >= 2u
          && navigation->loads_started == loads_before);
    lxb_dom_node_t *details_jump = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html),
        "tilefinch-extracted-details-jump");
    lxb_dom_node_t *legacy_jump = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html),
        "tilefinch-extracted-legacy-jump");
    CHECK(details_jump != NULL && legacy_jump != NULL
          && browser_engine_focus_node(engine, details_jump)
          && browser_engine_activate(engine, &basic_action)
          && basic_action.type == CONTROLLER_ACTION_CONTROL
          && strcmp(navigation_current(navigation)->url,
                    "https://catalog.example.test/#details") == 0
          && navigation_current(navigation)->scroll_y > 0
          && navigation->loads_started == loads_before
          && navigation->generation == generation_before);
    int details_scroll = navigation_current(navigation)->scroll_y;
    bool legacy_focused = browser_engine_focus_node(engine, legacy_jump);
    bool legacy_activated = legacy_focused
        && browser_engine_activate(engine, &basic_action);
    bool legacy_ok = legacy_activated
        && basic_action.type == CONTROLLER_ACTION_CONTROL
        && strcmp(navigation_current(navigation)->url,
                  "https://catalog.example.test/#legacy") == 0
        && navigation_current(navigation)->scroll_y >= details_scroll
        && navigation->loads_started == loads_before
        && navigation->generation == generation_before;
    if (!legacy_ok) {
        fprintf(stderr,
                "basic legacy fragment node=%p focus=%d activate=%d type=%d "
                "outcome=%d url=%s scroll=%d details=%d loads=%zu/%zu generation=%llu/%llu "
                "error=%s script-error=%s\n",
                (void *) legacy_jump, legacy_focused ? 1 : 0,
                legacy_activated ? 1 : 0, (int) basic_action.type,
                (int) basic_action.activation_outcome,
                navigation_current(navigation)->url,
                navigation_current(navigation)->scroll_y, details_scroll,
                navigation->loads_started, loads_before,
                (unsigned long long) navigation->generation,
                (unsigned long long) generation_before,
                browser_engine_last_error(engine),
                navigation->page.script_result.error);
    }
    CHECK(legacy_ok);
    /* Basic view keeps the authored form action, including <base> URL
       semantics. The extracted ID is namespaced, but submission remains
       relative to the source document's computed resource base. */
    lxb_dom_node_t *basic_submit = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html),
        "tilefinch-extracted-search-submit");
    basic_action = (ControllerAction) {0};
    CHECK(basic_submit != NULL
          && browser_engine_focus_node(engine, basic_submit)
          && browser_engine_activate(engine, &basic_action)
          && basic_action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(basic_action.method, "GET") == 0
          && strcmp(basic_action.url,
                    "https://search.example.test/catalog/find?q=") == 0);
    /* Switching presentation CSS back off restores the authored tree. The
       hidden clone remains bounded and reusable; it never replaces raw DOM. */
    CHECK(browser_engine_apply_user_css(engine, "", 0u));
    navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.layout.link_count == raw_links
          && navigation->page.layout.control_count == raw_controls);
    CHECK(browser_engine_set_javascript_enabled(engine, true));

    /* A useful raw page with an authored action stays raw: preparation is an
       offer only for a blank/no-target degraded result. */
    static const char degraded_with_target[] =
        "<!doctype html><body><p>Useful body.</p><a href=/next>Next</a>"
        "<script>throw new Error('widget failed')</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://action.example.test/",
              degraded_with_target, sizeof(degraded_with_target) - 1u,
              true));
    basic = (ReaderDocumentAnalysis) {0};
    CHECK(browser_engine_prepare_basic_view_recovery(engine, &basic)
              == BROWSER_BASIC_VIEW_RECOVERY_NONE
          && !basic.prepared);

    /* A failed enhancement left useful text but no rendered action. Prepare
       a hidden Basic clone without touching the current layout; presentation
       remains an explicit frontend choice. */
    static const char degraded_no_target[] =
        "<!doctype html><style>form{display:none}</style><body>"
        "<h1>Search the archive</h1><p>The retained archive introduction is "
        "already useful while its search enhancement has failed.</p>"
        "<form role=search action='/find'><label>Search"
        "<input name=q></label><button>Go</button></form>"
        "<script>throw new Error('enhancement failed')</script></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://archive.example.test/",
              degraded_no_target, sizeof(degraded_no_target) - 1u, true));
    navigation = browser_engine_navigation(engine);
    const DrawCommand *commands_before = navigation->page.layout.commands;
    const size_t command_count_before = navigation->page.layout.count;
    basic = (ReaderDocumentAnalysis) {0};
    CHECK(navigation->page.script_degradation_observed);
    CHECK(navigation->page.layout.control_count == 0u);
    BrowserBasicViewRecovery basic_recovery =
        browser_engine_prepare_basic_view_recovery(engine, &basic);
    for (size_t turn = 0;
         turn < 16u
             && basic_recovery == BROWSER_BASIC_VIEW_RECOVERY_DEFERRED;
         turn++) {
        CHECK(browser_engine_advance_runtime(engine, 1u, 4u, NULL));
        basic_recovery = browser_engine_prepare_basic_view_recovery(
            engine, &basic);
    }
    CHECK(basic_recovery == BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE);
    CHECK(basic.kind == READER_PAGE_BASIC && basic.retained_forms == 1u);
    CHECK(navigation->page.layout.commands == commands_before
          && navigation->page.layout.count == command_count_before);

    /* A page being left is not offered recovery: with a navigation away
       from it pending (the embed hop retires its realm on purpose), a
       recovery sheet would cover the page that commits. Cancelling the
       navigation makes the page eligible again. */
    CHECK(browser_engine_begin_navigation_url(
              engine, "https://next.example.test/", 64u * 1024u, 5000,
              true));
    CHECK(browser_engine_navigation_pending(engine));
    basic = (ReaderDocumentAnalysis) {0};
    CHECK(browser_engine_prepare_basic_view_recovery(engine, &basic)
              == BROWSER_BASIC_VIEW_RECOVERY_NONE
          && !browser_engine_page_memory_recovery_due(engine));
    browser_engine_cancel_navigation(engine, "test");
    CHECK(!browser_engine_navigation_pending(engine));
    basic = (ReaderDocumentAnalysis) {0};
    CHECK(browser_engine_prepare_basic_view_recovery(engine, &basic)
              == BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE);
    navigation = browser_engine_navigation(engine);

    static const char healthy_no_target[] =
        "<!doctype html><body><h1>Plain document</h1>"
        "<p>No action is needed on this healthy page.</p></body>";
    CHECK(browser_engine_commit_html(
              engine, "https://healthy.example.test/", healthy_no_target,
              sizeof(healthy_no_target) - 1u, true));
    basic = (ReaderDocumentAnalysis) {0};
    CHECK(browser_engine_prepare_basic_view_recovery(engine, &basic)
              == BROWSER_BASIC_VIEW_RECOVERY_NONE
          && !basic.prepared);

    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_test_set_recovery_time_us(0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_recovery_memory_limited_case(bool late, bool shell)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 4u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    navigation_set_fixed_script_memory_limits(
        browser_engine_navigation(engine), true);
    browser_engine_test_set_recovery_time_us(UINT64_MAX);
    static const char page_format[] =
        "<!doctype html>%s<header><a href='/'>Home</a></header>"
        "<main><h1>Retained catalog</h1><p>The useful server response "
        "survives an application that cannot initialize on this device.</p>"
        "%s<p><a id=next href='/next'>Next entry</a></p>"
        "<p><a id=jump href='#end'>Jump to final entry</a></p>%s"
        "<form role=search action='/find'><label>Search<input name=q></label>"
        "<button id=submit>Go</button></form>"
        "<p>First retained catalog paragraph.</p>"
        "<p>Second retained catalog paragraph.</p>"
        "<p>Third retained catalog paragraph.</p>"
        "<p>Fourth retained catalog paragraph.</p>"
        "<p>Fifth retained catalog paragraph.</p>"
        "<p>Sixth retained catalog paragraph.</p>"
        "<p>Seventh retained catalog paragraph.</p>"
        "<p>Eighth retained catalog paragraph.</p>"
        "<p>Ninth retained catalog paragraph.</p>"
        "<p>Tenth retained catalog paragraph.</p>"
        "<h2 id=end>Final retained entry</h2></main>"
        "<script>setTimeout(function(){document.body.textContent="
        "'LATE AUTHOR REPLACEMENT';},60000);"
        "function exhaust(){globalThis.hold=[];for(let i=0;i<50000;i++)"
        "hold.push({value:i,text:'stored-'+i});}%s</script>";
    char page[sizeof(page_format) + 192u];
    int length = snprintf(page, sizeof(page), page_format,
        shell ? "<a href='#'>Open</a><a href='javascript:void(0)'>Menu</a>" : "",
        shell ? "<header>" : "", shell ? "</header>" : "",
        late ? "setTimeout(exhaust,1000);" : "exhaust();");
    CHECK(length > 0 && (size_t)length < sizeof(page));
    CHECK(browser_engine_commit_html(engine, "https://catalog.example.test/",
                                    page, (size_t)length, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    if (late) {
        CHECK(navigation->page.runtime != NULL
              && !navigation->page.script_memory_limited);
        for (unsigned turn = 0; turn < 16u
             && !navigation->page.script_memory_limited; turn++)
            CHECK(browser_engine_advance_runtime(engine, 1100u, 4u, NULL));
    }
    CHECK(navigation->page.loaded && navigation->page.script_degradation_observed
          && navigation->page.script_memory_limited
          && navigation->page.layout.link_count > 0u
          && !browser_engine_page_is_visually_blank(engine));
    ReaderDocumentAnalysis basic = {0};
    BrowserBasicViewRecovery recovery =
        browser_engine_prepare_basic_view_recovery(engine, &basic);
    for (unsigned turn = 0; turn < 16u
         && recovery == BROWSER_BASIC_VIEW_RECOVERY_DEFERRED; turn++) {
        (void) browser_engine_advance_runtime(engine, 1u, 4u, NULL);
        recovery = browser_engine_prepare_basic_view_recovery(engine, &basic);
    }
    if (shell) {
        CHECK(recovery == BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE);
    } else {
        CHECK(recovery == BROWSER_BASIC_VIEW_RECOVERY_NONE && !basic.prepared
              && !navigation->page.reader_root && !navigation->page.runtime);
        lxb_dom_node_t *raw = test_reader_find_id(
            lxb_dom_interface_node(navigation->page.document.html), "next");
        ControllerAction follow = {0};
        CHECK(raw && browser_engine_focus_node(engine, raw)
              && browser_engine_activate(engine, &follow)
              && follow.type == CONTROLLER_ACTION_NAVIGATE
              && !strcmp(follow.url, "https://catalog.example.test/next"));
        /* A hit region is not enough: an invisible link under a page of
           unrelated text or a short loading label still needs recovery. */
        static const char prose[] =
            "This paragraph survives the failed script and is long enough "
            "to be useful to someone reading the page.";
        DrawCommand painted[] = {
            {.type = DRAW_TEXT, .text = prose, .text_length = sizeof(prose)-1,
             .width = 400, .height = 24, .opacity_scale = 256},
            {.type = DRAW_TEXT, .text = "Next", .text_length = 4,
             .width = 30, .height = 12, .y = 28}
        };
        LinkRegion region = {.node = raw, .url = "/next", .url_length = 5,
                             .y = 28, .width = 30, .height = 12};
        LayoutDocument sample = {.links = &region, .link_count = 1,
            .commands = painted, .count = 2, .height = 48,
            .viewport = navigation->page.layout.viewport};
        CHECK(!reader_layout_has_static_content(&sample));
        painted[1].opacity_scale = 256;
        CHECK(reader_layout_has_static_content(&sample));
        region.pointer_transparent = true;
        CHECK(!reader_layout_has_static_content(&sample));
        region.pointer_transparent = false;
        painted[0].opacity_scale = 0;
        CHECK(!reader_layout_has_static_content(&sample));
        /* The manual switch must still work on the very same document. */
        CHECK(browser_engine_prepare_basic_view(engine, &basic));
    }
    CHECK(basic.kind == READER_PAGE_BASIC && basic.retained_forms == 1u);
    char css[SITE_ADAPTER_READER_CSS_LIMIT], adapter[32];
    CHECK(site_adapter_reader_css("https://catalog.example.test/",
              SITE_ADAPTER_READER_FONT_SANS, 100u, css, sizeof(css),
              adapter, sizeof(adapter))
          && browser_engine_apply_user_css(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *end = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html),
        "tilefinch-extracted-end");
    CHECK(navigation->page.runtime == NULL
          && browser_engine_budget(engine)->current < config.memory_limit
          && end != NULL && end->first_child != NULL);
    size_t end_length = 0;
    const char *end_text = document_text_data(end->first_child, &end_length);
    CHECK(end_text != NULL && end_length == strlen("Final retained entry")
          && memcmp(end_text, "Final retained entry", end_length) == 0);
    /* Recovery must preserve real link actions, not merely paint anchor
       labels. Neither focus nor scrolling may restart the failed realm. */
    lxb_dom_node_t *next = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html),
        "tilefinch-extracted-next");
    lxb_dom_node_t *jump = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html),
        "tilefinch-extracted-jump");
    ControllerAction action = {0};
    size_t loads_before = navigation->loads_started;
    uint64_t generation_before = navigation->generation;
    CHECK(next != NULL && browser_engine_focus_node(engine, next)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(action.url, "https://catalog.example.test/next") == 0);
    CHECK(jump != NULL && browser_engine_focus_node(engine, jump)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL
          && strcmp(navigation_current(navigation)->url,
                    "https://catalog.example.test/#end") == 0
          && navigation_current(navigation)->scroll_y > 0);
    CHECK(browser_engine_scroll_to_edge(engine, false)
          && navigation_current(navigation)->scroll_y == 0
          && browser_engine_scroll_page(engine, 1)
          && navigation_current(navigation)->scroll_y > 0
          && browser_engine_scroll_to_edge(engine, false)
          && navigation_current(navigation)->scroll_y == 0
          && browser_engine_focus_node(engine, next)
          && browser_engine_focus_move(engine, true)
          && browser_engine_focus_move(engine, false)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(action.url, "https://catalog.example.test/next") == 0
          && navigation->loads_started == loads_before
          && navigation->generation == generation_before
          && navigation->page.runtime == NULL);
    CHECK(browser_engine_advance_runtime(engine, 2000u, 4u, NULL)
          && test_reader_find_id(
                 lxb_dom_interface_node(navigation->page.document.html),
                 "tilefinch-extracted-end") == end
          && navigation->page.runtime == NULL);
    lxb_dom_node_t *submit = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html),
        "tilefinch-extracted-submit");
    CHECK(submit != NULL && browser_engine_focus_node(engine, submit)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.url, "https://catalog.example.test/find?q=") == 0);
    static const char healthy[] =
        "<!doctype html><h1>Healthy page</h1><a href='/next'>Next</a>"
        "<script>throw new Error('out of memory');</script>";
    CHECK(browser_engine_apply_user_css(engine, "", 0u)
          && browser_engine_commit_html(engine, "https://healthy.example.test/",
                                       healthy, sizeof(healthy) - 1u, true));
    CHECK(browser_engine_prepare_basic_view_recovery(engine, &basic)
              == BROWSER_BASIC_VIEW_RECOVERY_NONE
          && !browser_engine_navigation(engine)->page.script_memory_limited);
    Budget *budget = browser_engine_budget(engine);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_test_set_recovery_time_us(0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_recovery_memory_limited_with_navigation(void)
{
    CHECK(test_basic_view_recovery_memory_limited_case(false, false) == 0);
    CHECK(test_basic_view_recovery_memory_limited_case(true, false) == 0);
    CHECK(test_basic_view_recovery_memory_limited_case(false, true) == 0);
    return 0;
}

/* A script that runs out of JavaScript heap after the page was shown,
   while its realm stays live (the page catches the error), is a
   memory failure only the frontend's post-commit recheck can see: the realm
   is not retired, so browser_engine_page_script_memory_failed stays false.
   The page whose content never appeared is due for another look and is
   offered Basic with its links and declared video; the page that kept its
   content after the same error is left alone. */
/* An image button submits its form and sends the pressed place. */
static int test_image_button_submits_place(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = false;
    char error[128] = {0};
    BrowserEngine *engine =
        browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char page[] =
        "<!doctype html><form action=/find><input name=q value=tea>"
        "<input id=named type=image name=go alt=Go>"
        "<input id=plain type=image alt=Go></form>";
    CHECK(browser_engine_commit_html(engine, "https://shop.test/", page,
                                     sizeof(page) - 1, true));
    lxb_dom_node_t *root = lxb_dom_interface_node(
        browser_engine_navigation(engine)->page.document.html);
    static const char *const presses[][2] = {
        {"named", "https://shop.test/find?q=tea&go.x=0&go.y=0"},
        {"plain", "https://shop.test/find?q=tea&x=0&y=0"}
    };
    for (size_t i = 0; i < 2; i++) {
        ControllerAction action = {0};
        CHECK(browser_engine_focus_node(
                  engine, test_reader_find_id(root, presses[i][0]))
              && browser_engine_activate(engine, &action)
              && action.type == CONTROLLER_ACTION_FORM_SUBMIT
              && strcmp(action.url, presses[i][1]) == 0);
    }
    Budget *budget = browser_engine_budget(engine);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_recovery_live_realm_oom_case(bool content_shown)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 4u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_test_set_recovery_time_us(UINT64_MAX);
    static const char page_format[] =
        "<!doctype html><head><title>Clip one</title>"
        "<meta property=og:video "
        "content='https://media.test/clips/one-240p.mp4'>"
        "<style>.pending main{display:none}</style></head>"
        "<body class=%s><main><h1>Clip one</h1>"
        "<video controls width=320 height=180></video>"
        "<ul><li><a id=two href='/clips/two'>Clip two</a></li>"
        "<li><a href='/clips/three'>Clip three</a></li>"
        "<li><a href='/clips/four'>Clip four</a></li></ul></main>"
        "<script>setTimeout(function(){try{var hold=[];"
        "for(var i=0;;i++)hold.push(new Array(4096).fill(i));"
        "document.body.className='';}catch(e){"
        "window.loadError=String(e);}},50);</script></body>";
    char page[sizeof(page_format) + 16u];
    int length = snprintf(page, sizeof(page), page_format,
                          content_shown ? "shown" : "pending");
    CHECK(length > 0 && (size_t) length < sizeof(page));
    CHECK(browser_engine_commit_html(engine, "https://clips.example.test/",
                                    page, (size_t) length, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.runtime != NULL
          && !browser_engine_page_memory_recovery_due(engine));
    for (unsigned turn = 0; turn < 16u
         && script_runtime_heap_rejections(navigation->page.runtime) == 0u;
         turn++)
        CHECK(browser_engine_advance_runtime(engine, 100u, 4u, NULL));
    /* The realm ran out of heap and lives on: nothing retired it. */
    CHECK(navigation->page.runtime != NULL
          && script_runtime_heap_rejections(navigation->page.runtime) != 0u
          && !navigation->page.script_memory_limited
          && !browser_engine_page_script_memory_failed(engine));
    ReaderDocumentAnalysis basic = {0};
    if (content_shown) {
        CHECK(!browser_engine_page_is_visually_blank(engine)
              && navigation->page.layout.link_count > 0u);
        CHECK(!browser_engine_page_memory_recovery_due(engine));
        CHECK(browser_engine_prepare_basic_view_recovery(engine, &basic)
                  == BROWSER_BASIC_VIEW_RECOVERY_NONE
              && !basic.prepared);
    } else {
        CHECK(browser_engine_page_is_visually_blank(engine));
        CHECK(browser_engine_page_memory_recovery_due(engine));
        BrowserBasicViewRecovery recovery =
            browser_engine_prepare_basic_view_recovery(engine, &basic);
        for (unsigned turn = 0; turn < 16u
             && recovery == BROWSER_BASIC_VIEW_RECOVERY_DEFERRED; turn++) {
            (void) browser_engine_advance_runtime(engine, 1u, 4u, NULL);
            recovery = browser_engine_prepare_basic_view_recovery(
                engine, &basic);
        }
            CHECK(recovery == BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE
              && basic.kind == READER_PAGE_BASIC);
        char css[SITE_ADAPTER_READER_CSS_LIMIT], adapter[32];
        CHECK(site_adapter_reader_css("https://clips.example.test/",
                  SITE_ADAPTER_READER_FONT_SANS, 100u, css, sizeof(css),
                  adapter, sizeof(adapter))
              && browser_engine_apply_user_css(engine, css, strlen(css))
              && browser_engine_activate_basic_view(engine));
        navigation = browser_engine_navigation(engine);
        CHECK(navigation->page.runtime == NULL
              && navigation->page.layout.link_count >= 3u);
        lxb_dom_node_t *two = test_reader_find_id(
            lxb_dom_interface_node(navigation->page.document.html),
            "tilefinch-extracted-two");
        ControllerAction action = {0};
        CHECK(two != NULL && browser_engine_focus_node(engine, two)
              && browser_engine_activate(engine, &action)
              && action.type == CONTROLLER_ACTION_NAVIGATE
              && strcmp(action.url,
                        "https://clips.example.test/clips/two") == 0);
    }
    /* Either way the page's declared video stays playable: discovery reads
       the markup, which Basic keeps. */
    const MediaDeclaredVideo *declared = media_declared_video_cached(
        &browser_engine_navigation(engine)->page.document);
    CHECK(declared != NULL
          && strcmp(declared->media_url,
                    "https://media.test/clips/one-240p.mp4") == 0);
    Budget *budget = browser_engine_budget(engine);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_test_set_recovery_time_us(0u);
    browser_engine_destroy(engine);
    return 0;
}

/* Test what a reader can actually do, not just that the renderer still
   has commands. Fail a late enhancement with a draft already on screen. */
static int test_readable_update_oom(bool refuse_static_layout)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    char error[128];
    BrowserEngine *e = browser_engine_create(&config, error, sizeof(error));
    CHECK(e);
    NavigationSession *n = browser_engine_navigation(e);
    navigation_set_fixed_script_memory_limits(n, true);
    static const char page[] =
        "<!doctype html><title>Field notes</title><article><h1>Field notes</h1>"
        "<div id=tools style='height:32px'></div><p style='height:560px'>Introduction</p><h2>Second chapter</h2>"
        "<p>Field observations and an unfinished draft.</p>"
        "<form action='/find'><input id=q name=q><button id=send>Find</button></form>"
        "<a id=next href='/next'>Next chapter</a>"
        "<p style='height:640px'>Appendix</p></article>"
        "<script>setTimeout(()=>{document.getElementById('tools').innerHTML="
        "\"<input id='filter'><a href='/tools'>Tools</a>\";"
        "globalThis.hold=[];for(let i=0;i<64;i++)hold.push(new ArrayBuffer(128*1024))},3000)</script>";
    CHECK(browser_engine_commit_html(e, "https://notes.test/read", page, sizeof(page)-1, true));
    CHECK(n->page.runtime != NULL);
    lxb_dom_node_t *root = lxb_dom_interface_node(n->page.document.html);
    CHECK(browser_engine_focus_node(e, test_reader_find_id(root,"q")));
    CHECK(browser_engine_replace_text(e,"draft",5) && browser_engine_render_frame(e,NULL));
    int scroll = navigation_current(n)->scroll_y;
    CHECK(scroll > 0);
    size_t count = 0;
    const uint16_t *pixels = browser_engine_framebuffer(e,&count);
    CHECK(pixels && count > 0);
    uint64_t painted = frame_checksum(pixels,count);
    Budget *budget = browser_engine_budget(e);
    size_t refused = budget->injected_failure_count;
    if (refuse_static_layout) navigation_test_refuse_next_static_fallback_layout();
    for (unsigned k=0; k<8 && n->page.runtime; k++)
        CHECK(browser_engine_advance_runtime(e,1000,4,NULL));
    CHECK(!n->page.runtime && n->page.script_memory_limited && n->page.loaded);
    ReaderDocumentAnalysis recovery = {0};
    size_t retained = budget->current;
    CHECK(browser_engine_prepare_basic_view_recovery(e, &recovery)
              == BROWSER_BASIC_VIEW_RECOVERY_NONE
          && !recovery.prepared && budget->current == retained);
    CHECK(test_reader_find_id(lxb_dom_interface_node(n->page.document.html), "filter") != NULL);
    CHECK(budget->injected_failure_count == refused + (refuse_static_layout ? 1u : 0u));
    CHECK(navigation_current(n)->scroll_y == scroll && browser_engine_render_frame(e,NULL));
    pixels = browser_engine_framebuffer(e,&count);
    CHECK(frame_checksum(pixels,count) == painted);
    char value[32];
    size_t length;
    CHECK(browser_engine_text_value(e,value,sizeof(value),&length) && !strcmp(value,"draft"));
    CHECK(browser_engine_insert_text(e,"2",1));
    ControllerAction action = {0};
    CHECK(browser_engine_focus_node(e,test_reader_find_id(root,"send"))
          && browser_engine_activate(e,&action) && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && !strcmp(action.url,"https://notes.test/find?q=draft2"));
    CHECK(browser_engine_scroll_by(e,96) && browser_engine_render_frame(e,NULL)
          && navigation_current(n)->scroll_y > scroll);
    CHECK(browser_engine_focus_node(e,test_reader_find_id(root,"next"))
          && browser_engine_activate(e,&action) && action.type == CONTROLLER_ACTION_NAVIGATE
          && !strcmp(action.url,"https://notes.test/next"));
    CHECK(browser_engine_shutdown(e) && budget->current == 0 && !budget->accounting_repair_count);
    browser_engine_destroy(e);
    return 0;
}

static int test_basic_view_recovery_live_realm_oom(void)
{
    CHECK(test_readable_update_oom(false) == 0);
    CHECK(test_readable_update_oom(true) == 0);
    CHECK(test_basic_view_recovery_live_realm_oom_case(false) == 0);
    CHECK(test_basic_view_recovery_live_realm_oom_case(true) == 0);
    return 0;
}

/* A script refused its compile for memory after the page committed with its
   content (as cnn.com's ima3.js ad SDK is) leaves the page and its partly-run
   scripts alone; the same refusal while the page was being built still makes
   it a memory-limited page that Basic view recovers. */
static int test_basic_view_recovery_compile_refusal_case(bool late)
{
    /* A literal table of small objects compiles at about eleven times its
       source (tests/suites/dynamic_script_quota.inc): admitted on the
       planned working set, its compile then runs out of the realm's heap
       and is refused with the realm intact, as ima3.js is on cnn.com. It
       stays under SCRIPT_HEAVY_UNIT_BYTES, so an inserted copy is not held
       to the memory stop rule's headroom before its compile. */
    size_t entries = 15000u, capacity = entries * 24u + 64u, used = 0;
    char *source = malloc(capacity);
    CHECK(source != NULL);
    used = (size_t) snprintf(source, capacity, "window.adTable=[");
    for (size_t i = 0; i < entries && used < capacity; i++)
        used += (size_t) snprintf(source + used, capacity - used,
                                  "%s{a:%zu,b:\"x\"}", i == 0 ? "" : ",", i);
    if (used < capacity)
        used += (size_t) snprintf(source + used, capacity - used,
                                  "];window.adRan=1;");
    CHECK(used < capacity);
    size_t source_length = used;
    char fixture[128], error[256] = {0};
    CHECK(write_script_replay(fixture, "https://ads.example.test/sdk.js",
                              source, source_length));
    free(source);
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 4u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 4u * MIB;
    config.javascript.maximum_total_bytes = 4u * MIB;
    config.javascript.maximum_file_bytes = 4u * MIB;
    config.resources.enabled = true;
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL
          && fetch_trace_replay_begin_response_keyed(
                 fixture, error, sizeof(error)));
    navigation_set_fixed_script_memory_limits(
        browser_engine_navigation(engine), true);
    browser_engine_test_set_recovery_time_us(UINT64_MAX);
    /* Late: the page's own script appends the ad script after the page is
       shown. Early: the page itself waits on it in its head. */
    static const char page_format[] =
        "<!doctype html><head>%s</head><header><a href='/'>Home</a></header>"
        "<main><h1>Retained catalog</h1><p>The page's own scripts ran and "
        "its content is here whether or not the ad script runs.</p>"
        "<p><a id=next href='/next'>Next entry</a></p>"
        "<form role=search action='/find'><label>Search<input name=q></label>"
        "<button id=submit>Go</button></form>"
        "<p>First retained catalog paragraph.</p>"
        "<p>Second retained catalog paragraph.</p>"
        "<p>Third retained catalog paragraph.</p></main>"
        "<script>window.pageReady=1;%s</script>";
    char page[sizeof(page_format) + 256u];
    int length = snprintf(page, sizeof(page), page_format,
        late ? "" : "<script src='https://ads.example.test/sdk.js'></script>",
        late ? "setTimeout(function(){var s=document.createElement('script');"
               "s.src='https://ads.example.test/sdk.js';"
               "document.head.appendChild(s);},1000);" : "");
    CHECK(length > 0 && (size_t) length < sizeof(page));
    CHECK(browser_engine_commit_html(engine, "https://catalog.example.test/",
                                    page, (size_t) length, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.loaded && navigation->page.runtime != NULL);
    if (late) {
        CHECK(navigation->page.script_result.host_compile_memory_refusals
                  == 0u
              && !browser_engine_page_memory_recovery_due(engine));
    }
    for (unsigned turn = 0; turn < 400u
         && navigation->page.script_result.host_compile_memory_refusals
                == 0u; turn++) {
        bool changed = false;
        CHECK(browser_engine_advance_runtime(engine, 50u, 4u, NULL));
        (void) browser_engine_run_idle_work(engine, &changed);
    }
    CHECK(navigation->page.script_result.host_compile_memory_refusals == 1u
          && strstr(navigation->page.script_result.error,
                    "rejected while compiling") != NULL
          && navigation->page.runtime != NULL
          && !navigation->page.script_memory_limited
          && navigation->page.layout.link_count > 0u
          && !browser_engine_page_is_visually_blank(engine));
    CHECK(navigation_page_late_compile_memory_refusals(&navigation->page)
          == (late ? 1u : 0u));
    /* The page's scripts ran; the refused one did not, and the realm lives. */
    ScriptResult probe = {0};
    CHECK(script_runtime_evaluate_diagnostic(
        navigation->page.runtime,
        "if(window.pageReady!==1||window.adRan)"
        "throw Error('unexpected script state')",
        "<compile-refusal-probe>", &probe));
    ReaderDocumentAnalysis basic = {0};
    if (late) {
        CHECK(!browser_engine_page_script_memory_failed(engine)
              && !browser_engine_page_memory_recovery_due(engine));
        CHECK(browser_engine_prepare_basic_view_recovery(engine, &basic)
                  == BROWSER_BASIC_VIEW_RECOVERY_NONE
              && !basic.prepared && navigation->page.runtime != NULL);
    } else {
        CHECK(browser_engine_page_script_memory_failed(engine)
              && browser_engine_page_memory_recovery_due(engine));
        BrowserBasicViewRecovery recovery =
            browser_engine_prepare_basic_view_recovery(engine, &basic);
        for (unsigned turn = 0; turn < 16u
             && recovery == BROWSER_BASIC_VIEW_RECOVERY_DEFERRED; turn++) {
            (void) browser_engine_advance_runtime(engine, 1u, 4u, NULL);
            recovery = browser_engine_prepare_basic_view_recovery(
                engine, &basic);
        }
        CHECK(recovery == BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE
              && basic.kind == READER_PAGE_BASIC);
    }
    Budget *budget = browser_engine_budget(engine);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_test_set_recovery_time_us(0u);
    browser_engine_destroy(engine);
    fetch_trace_end();
    remove_large_youtube_replay(fixture);
    return 0;
}

static int test_basic_view_recovery_compile_refusal(void)
{
    CHECK(test_basic_view_recovery_compile_refusal_case(true) == 0);
    CHECK(test_basic_view_recovery_compile_refusal_case(false) == 0);
    return 0;
}

static int test_basic_view_recovery_large_and_hidden_pages(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 4u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 8u;
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_test_set_recovery_time_us(UINT64_MAX);

    size_t capacity = 256u * 1024u;
    char *page = malloc(capacity);
    CHECK(page != NULL);
    size_t used = (size_t) snprintf(
        page, capacity,
        "<!doctype html><head><style id=antiflicker>"
        ".app{visibility:hidden!important}</style><script>"
        "setTimeout(function(){"
        "var hide=document.getElementById('antiflicker');"
        "hide.parentNode.removeChild(hide);},60000);</script>"
        "<script>throw new Error('vendor bundle failed');</script>"
        "</head><body><div class=app><h1>Front page</h1><p>The first story "
        "is server rendered.</p>");
    /* Two emitted nodes per story: more than the 8,192-node ceiling. */
    for (size_t i = 0; i < 4200u && used + 64u < capacity; i++)
        used += (size_t) snprintf(page + used, capacity - used,
                                  "<p><a href='/s/%zu'>Story %zu</a></p>",
                                  i, i);
    used += (size_t) snprintf(page + used, capacity - used, "</div></body>");
    CHECK(browser_engine_commit_html(
              engine, "https://news.example.test/", page, used, true));
    free(page);
    const NavigationSession *navigation = browser_engine_navigation(engine);
    ReaderDocumentAnalysis basic = {0};
    BrowserBasicViewRecovery recovery =
        browser_engine_prepare_basic_view_recovery(engine, &basic);
    for (size_t turn = 0;
         turn < 16u && recovery == BROWSER_BASIC_VIEW_RECOVERY_DEFERRED;
         turn++) {
        (void) browser_engine_advance_runtime(engine, 1u, 4u, NULL);
        recovery = browser_engine_prepare_basic_view_recovery(
            engine, &basic);
    }
    bool ok = navigation->page.layout.link_count != 0u
        && browser_engine_page_is_visually_blank(engine)
        && recovery == BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE
        && basic.kind == READER_PAGE_BASIC && basic.extraction_truncated
        && !basic.bounded_out && basic.extracted_nodes > 512u
        && basic.extracted_nodes <= 8192u;
    if (!ok) {
        fprintf(stderr, "basic large/hidden: links=%zu blank=%d recovery=%d "
                "kind=%d truncated=%d bounded=%d nodes=%u summary=%s\n",
                navigation->page.layout.link_count,
                (int) browser_engine_page_is_visually_blank(engine),
                (int) recovery, (int) basic.kind,
                (int) basic.extraction_truncated, (int) basic.bounded_out,
                (unsigned) basic.extracted_nodes,
                navigation->page.script_result.summary);
    }
    CHECK(ok);
    CHECK(browser_engine_set_javascript_enabled(engine, true));
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_test_set_recovery_time_us(0u);
    browser_engine_destroy(engine);
    return 0;
}

/* A Basic view requested on a script-heavy page used to be cut at the
   512-node floor because the page's live scripts held the memory its bound
   scales with (npr.org and washingtonpost.com, 0.1.51 census). Basic view
   retires those scripts when it is shown anyway, so a view shortened that
   way stops them first and is prepared again with the room they held. */
static int test_basic_view_reclaims_script_heap(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 10u * MIB;
    config.javascript.maximum_scripts = 8u;
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    enum { PARAGRAPHS = 2400 };
    size_t capacity = 256u + PARAGRAPHS * 40u + 512u;
    char *page = malloc(capacity);
    CHECK(page != NULL);
    size_t length = (size_t) snprintf(
        page, capacity, "<!doctype html><style>.small{width:32px;height:24px}"
        "</style><body><h1>Front page</h1>"
        "<img id=icon class=small src='icon.png' width=240 height=180>");
    for (unsigned i = 0; i < PARAGRAPHS; i++)
        length += (size_t) snprintf(page + length, capacity - length,
                                    "<p>Story summary %u.</p>", i);
    /* About 5 MB held, short of any refusal: a page refused with under
       2 MiB left would stop for memory at commit instead. */
    length += (size_t) snprintf(
        page + length, capacity - length,
        "<script>window.keep = [];"
        "for (let i = 0; i < 6; i++) {"
        "  const block = new Array(8192);"
        "  for (let j = 0; j < 8192; j++) block[j] = {i: i, j: j};"
        "  window.keep.push(block);"
        "}</script></body>");
    CHECK(length < capacity
          && browser_engine_commit_html(
                 engine, "https://reclaim.example.test/", page, length, true));
    free(page);
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.runtime != NULL);
    size_t held = script_runtime_heap_used(navigation->page.runtime);
    size_t bound_before =
        reader_extract_node_bound(navigation->page.document.budget);
    if (held < 2u * MIB || bound_before >= PARAGRAPHS) {
        fprintf(stderr, "reclaim setup: heap=%zu bound=%zu\n",
                held, bound_before);
        CHECK(false);
    }
    ReaderDocumentAnalysis analysis = {0};
    /* A recovery offer may inspect a shortened view, but should not install
       or stop scripts until the switch is accepted. */
    bool originally_limited = navigation->page.script_memory_limited;
    bool originally_degraded = navigation->page.script_degradation_observed;
    navigation->page.script_memory_limited = true;
    navigation->page.script_degradation_observed = true;
    browser_engine_test_set_recovery_elapsed_us(UINT64_MAX);
    uint64_t document_before = navigation->page.document.content_generation;
    BrowserBasicViewRecovery recovery =
        browser_engine_prepare_basic_view_recovery(engine, &analysis);
    for (unsigned i = 0; i < 16u && recovery == BROWSER_BASIC_VIEW_RECOVERY_DEFERRED; i++) {
        (void) browser_engine_advance_runtime(engine, 1u, 4u, NULL);
        navigation->page.script_memory_limited = true;
        document_before = navigation->page.document.content_generation;
        recovery = browser_engine_prepare_basic_view_recovery(engine, &analysis);
    }
    browser_engine_test_set_recovery_elapsed_us(0u);
    navigation->page.script_memory_limited = originally_limited;
    navigation->page.script_degradation_observed = originally_degraded;
    if (recovery != BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE)
        fprintf(stderr, "deferred Basic fixture: recovery=%d kind=%d nodes=%u\n",
                (int) recovery, (int) analysis.kind, analysis.extracted_nodes);
    CHECK(recovery == BROWSER_BASIC_VIEW_RECOVERY_AVAILABLE
          && analysis.extraction_truncated && navigation->page.reader_root == NULL
          && navigation->page.document.content_generation == document_before
          && navigation->page.runtime != NULL);
    CHECK(browser_engine_prepare_basic_view(engine, &analysis)
          && analysis.kind == READER_PAGE_BASIC);
    if (analysis.extraction_truncated
        || analysis.extracted_nodes <= bound_before) {
        fprintf(stderr, "reclaim: nodes=%u truncated=%d bound=%zu\n",
                (unsigned) analysis.extracted_nodes,
                (int) analysis.extraction_truncated, bound_before);
        CHECK(false);
    }
    /* The scripts were stopped for the view, by the browser, not for
       memory: no "ran out of memory" note follows the site. */
    CHECK(navigation->page.runtime == NULL
          && !browser_engine_page_scripts_stopped_for_memory(engine));
    /* The truncated first pass must not invalidate the source geometry
       before retrying. A late/missing compact thumbnail stays compact. */
    lxb_dom_node_t *root = navigation->page.reader_root;
    CHECK(root != NULL);
    lxb_dom_node_t *image = root->first_child;
    while (image != NULL && !document_node_is_tag(image, LXB_TAG_IMG))
        image = image->next;
    size_t style_length = 0;
    const char *style = document_attribute(image, "style", &style_length);
    CHECK(style != NULL && style_length == sizeof("width:32px!important") - 1u
          && memcmp(style, "width:32px!important", style_length) == 0);
    /* The caller is told, so the reader hears the scripts stopped
       (psp_basic_view_toggle_status); a later preparation of the stored
       view stopped nothing. */
    CHECK(analysis.scripts_stopped);
    CHECK(strcmp(psp_basic_view_toggle_status(true, &analysis),
                 "BASIC VIEW ON\nPAGE SCRIPTS STOPPED") == 0);
    ReaderDocumentAnalysis again = {0};
    CHECK(browser_engine_prepare_basic_view(engine, &again)
          && !again.scripts_stopped);
    CHECK(strcmp(psp_basic_view_toggle_status(true, &again),
                 "BASIC VIEW ON") == 0);
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_publishes_exact_first_band(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 32u * MIB;
    config.tile_capacity = 8u;
    config.resources.enabled = false;
    char error[128] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], adapter[32];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char url[] = "https://reading.example.test/long";
    const size_t capacity = 128u * 1024u;
    char *html = malloc(capacity);
    CHECK(engine != NULL && html != NULL);
    size_t used = (size_t) snprintf(html, capacity,
        "<!doctype html><body><article><h1>Visible opening</h1>");
    for (unsigned i = 0; i < 1850u; i++)
        used += (size_t) snprintf(html + used, capacity - used,
                                  "<p>Paragraph %u in the article.</p>", i);
    used += (size_t) snprintf(html + used, capacity - used,
                              "<p>ENDING_MARKER</p></article></body>");
    CHECK(used < capacity && browser_engine_commit_html(engine, url, html, used, true));
    free(html);
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(browser_engine_prepare_basic_view(engine, NULL)
          && site_adapter_reader_css(url, SITE_ADAPTER_READER_FONT_SANS, 100u,
                                     css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine)
          && nav->page.layout_provisional
          && nav->page.layout.height == nav->page.layout.content_limit_y
          && test_reader_text_command(&nav->page.layout, "ENDING_MARKER") == NULL
          && browser_engine_render_frame(engine, NULL));
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame != NULL && pixels != 0);
    uint64_t first = frame_checksum(frame, pixels);
    for (unsigned step = 0; step < 16u && nav->page.layout_provisional; step++) {
        bool changed = false;
        CHECK(browser_engine_run_idle_work(engine, &changed));
    }
    CHECK(!nav->page.layout_provisional
          && test_reader_text_command(&nav->page.layout, "ENDING_MARKER") != NULL
          && browser_engine_render_frame(engine, NULL));
    frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame != NULL && frame_checksum(frame, pixels) == first);
    CHECK(browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && nav->page.layout_provisional
          && browser_engine_scroll_to_edge(engine, true)
          && !nav->page.layout_provisional
          && navigation_current(nav)->scroll_y > 0
          && test_reader_text_command(&nav->page.layout, "ENDING_MARKER") != NULL);
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_focus_reads_visible_controls_in_order(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = false;
    config.tile_capacity = 0u;
    char error[128] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], name[32];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char url[] = "https://reading.example.test/focus";
    static const char page[] =
        "<!doctype html><nav><a id=sections href=/sections>Sections</a></nav>"
        "<form role=search action=/find><input id=query type=search name=q "
        "aria-label='Search'></form>"
        "<p><a id=first href=/article>First story</a></p>"
        "<p><a id=wrapped href=/more>A long link that wraps around the screen "
        "and is still only one stop when moving in either direction</a></p>"
        "<p><a id=last href=/last>Last story</a></p>";
    CHECK(engine != NULL && browser_engine_commit_html(engine, url, page,
              sizeof(page) - 1u, true) && browser_engine_prepare_basic_view(engine, NULL)
          && site_adapter_reader_css(url, SITE_ADAPTER_READER_FONT_SANS, 100u,
                                     css, sizeof(css), name, sizeof(name))
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    BrowserController *controller = browser_engine_controller(engine);
    CHECK(browser_engine_focus_move(engine, true));
    lxb_dom_node_t *summary = controller_focused_node(controller);
    CHECK(summary != NULL && document_node_is_tag(summary, LXB_TAG_SUMMARY));
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_CONTROL
          && document_attribute(summary->parent, "open", NULL) != NULL
          && controller_focused_node(controller) == summary);
    static const char *const ids[] = {
        READER_EXTRACTED_ANCHOR_PREFIX "sections",
        READER_EXTRACTED_ANCHOR_PREFIX "query",
        READER_EXTRACTED_ANCHOR_PREFIX "first",
        READER_EXTRACTED_ANCHOR_PREFIX "wrapped",
        READER_EXTRACTED_ANCHOR_PREFIX "last",
        READER_EXTRACTED_ANCHOR_PREFIX "wrapped",
        READER_EXTRACTED_ANCHOR_PREFIX "first",
        READER_EXTRACTED_ANCHOR_PREFIX "query"
    };
    for (size_t i = 0; i < sizeof(ids) / sizeof(*ids); i++) {
        CHECK(browser_engine_focus_move(engine, i < 5u));
        const char *id = document_attribute(
            controller_focused_node(controller), "id", NULL);
        CHECK(id != NULL && strcmp(id, ids[i]) == 0);
    }
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_skip_to_retained_main(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = false;
    config.tile_capacity = 0u;
    char error[128] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], name[32];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char url[] = "https://reading.example.test/main";
    static const char page[] =
        "<!doctype html><head><base href='https://other.example.test/'></head>"
        "<nav><a href=/menu>Contact</a></nav>"
        "<p>Newsdesk introduction.</p><p>Links to other sections.</p>"
        "<p>Other related pages.</p><p>Other regions.</p>"
        "<div role=main id=story><h1>Main story</h1>"
        "<p>Lead reporting and supporting context.</p>"
        "<p>Details that remain long enough to scroll through.</p>"
        "<p>Another paragraph of details.</p>"
        "<p>Third paragraph with a few more words.</p>"
        "<p>Fourth paragraph with additional information.</p>"
        "<p>Fifth paragraph with more news context.</p>"
        "<p>Sixth paragraph with the end of the report.</p>"
        "<a href=#story>Author section link</a></div>";
    CHECK(engine != NULL && browser_engine_commit_html(engine, url, page,
              sizeof(page) - 1u, true) && browser_engine_prepare_basic_view(engine, NULL)
          && site_adapter_reader_css(url, SITE_ADAPTER_READER_FONT_SANS, 100u,
                                     css, sizeof(css), name, sizeof(name))
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine)
          && browser_engine_focus_move(engine, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    BrowserController *controller = browser_engine_controller(engine);
    lxb_dom_node_t *skip = controller_focused_node(controller);
    ControllerAction action = {0};
    CHECK(skip != NULL && document_node_is_tag(skip, LXB_TAG_A));
    const char *href = document_attribute(skip, "href", NULL);
    CHECK(href != NULL && strcmp(href, "#" READER_BASIC_MAIN_FRAGMENT) == 0);
    lxb_dom_node_t *main = test_reader_find_id(
        nav->page.reader_root, READER_EXTRACTED_ANCHOR_PREFIX "story");
    CHECK(main != NULL && document_attribute(main, READER_BASIC_MAIN_MARKER, NULL) != NULL);
    const LayoutNodeBox *box = layout_box_for_node(&nav->page.layout, main);
    CHECK(box != NULL && box->y > 100);
    int limit = viewport_max_scroll_css(&nav->viewport, nav->page.layout.height);
    int expected = box->y < limit ? box->y : limit;
    CHECK(browser_engine_activate(engine, &action));
    CHECK(action.type == CONTROLLER_ACTION_CONTROL
          && !browser_engine_navigation_pending(engine));
    CHECK(expected > 0 && navigation_current(nav)->scroll_y == expected);
    int main_scroll = navigation_current(nav)->scroll_y;
    CHECK(navigation_scroll_to_fragment(nav, "https://reading.example.test/main#story")
          && navigation_current(nav)->scroll_y == main_scroll);
    CHECK(browser_engine_begin_navigation_history(engine, false, 1u * MIB, 1000)
          && !browser_engine_navigation_pending(engine)
          && navigation_current(nav)->scroll_y == 0
          && controller_focused_node(controller) == skip);
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_shows_only_working_labelled_actions(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = false;
    config.tile_capacity = 0u;
    char error[128] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], name[32];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char url[] = "https://reading.example.test/actions";
    static const char page[] =
        "<!doctype html><p><a id=dead href=' # '>Scripted category</a> "
        "<a id=real href=#story>Jump to story</a></p>"
        "<form role=search action=/find>"
        "<input type=search name=q aria-label=Search value=news>"
        "<button type=submit name=which value=author title=Locate></button>"
        "<input type=submit name=which value='' aria-label=Discover>"
        "</form><p id=story>Article text.</p>";
    CHECK(engine != NULL && browser_engine_commit_html(engine, url, page,
              sizeof(page) - 1u, true) && browser_engine_prepare_basic_view(engine, NULL)
          && site_adapter_reader_css(url, SITE_ADAPTER_READER_FONT_SANS, 100u,
                                     css, sizeof(css), name, sizeof(name))
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    NavigationSession *nav = browser_engine_navigation(engine);
    BrowserController *controller = browser_engine_controller(engine);
    CHECK(test_reader_text_command(&nav->page.layout, "Scripted") != NULL
          && test_reader_text_command(&nav->page.layout, "Locate") != NULL
          && test_reader_text_command(&nav->page.layout, "Discover") != NULL);
    CHECK(browser_engine_focus_move(engine, true));
    const char *href = document_attribute(controller_focused_node(controller), "href", NULL);
    CHECK(href != NULL && strcmp(href, "#story") == 0);
    CHECK(browser_engine_focus_move(engine, true) && browser_engine_focus_move(engine, true));
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.url,
                   "https://reading.example.test/find?q=news&which=author") == 0);
    CHECK(browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.url, "https://reading.example.test/find?q=news&which=") == 0);
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_matches_nearest_nonfixed_reading_anchor(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><body style='height:3300px'>"
        "<div style='position:fixed;top:320px'>Nearby report</div>"
        "<p style='position:absolute;top:300px'>Nearby report</p>"
        "<p style='position:absolute;top:800px'>Nearby report</p>"
        "<p style='position:absolute;top:2900px'>Footer section</p></body>";
    CHECK(engine != NULL && browser_engine_commit_html(
              engine, "https://reading.example.test/", page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation_set_scroll(navigation, 215)
          && browser_engine_restore_text_anchor(engine, "Nearby report", 325));
    const NavigationEntry *entry = navigation_current(navigation);
    CHECK(entry != NULL && entry->scroll_y >= 300 && entry->scroll_y < 320);
    int scroll = entry->scroll_y;
    CHECK(!browser_engine_restore_text_anchor(engine, "Footer section", 325)
          && entry->scroll_y == scroll);
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_restores_only_matching_focus(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    char error[128] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], name[32];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char url[] = "https://reading.example.test/";
    static const char page[] =
        "<!doctype html><body><p><a id=target href=/article>Read article</a></p>"
        "<a href=/duplicate>First</a> <a href=/duplicate>Second</a> "
        "<a href=/duplicate>Second</a></body>";
    CHECK(engine != NULL && browser_engine_commit_html(
              engine, url, page, sizeof(page) - 1u, true));
    BrowserController *controller = browser_engine_controller(engine);
    CHECK(browser_engine_focus_move(engine, true));
    lxb_dom_node_t *original = controller_focused_node(controller);
    CHECK(original != NULL);
    BrowserBasicViewFocus saved = browser_engine_capture_basic_focus(engine, false);
    CHECK(saved.identity != 0 && browser_engine_prepare_basic_view(engine, NULL)
          && site_adapter_reader_css(url, SITE_ADAPTER_READER_FONT_SANS, 100u,
                                     css, sizeof(css), name, sizeof(name))
          && browser_engine_apply_user_css(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    CHECK(browser_engine_restore_basic_focus(engine, true, saved));
    lxb_dom_node_t *copy = controller_focused_node(controller);
    CHECK(copy != NULL && copy != original
          && strcmp(document_attribute(copy, "id", NULL),
                    READER_EXTRACTED_ANCHOR_PREFIX "target") == 0);
    BrowserBasicViewFocus back_focus = browser_engine_capture_basic_focus(engine, true);
    CHECK(browser_engine_focus_move(engine, true));
    BrowserBasicViewFocus repeated = browser_engine_capture_basic_focus(engine, true);
    CHECK(browser_engine_focus_move(engine, true));
    BrowserBasicViewFocus ambiguous = browser_engine_capture_basic_focus(engine, true);
    CHECK(ambiguous.action != 0 && browser_engine_apply_user_css(engine, "", 0u)
          && browser_engine_restore_basic_focus(engine, false, repeated)
          && !browser_engine_restore_basic_focus(engine, false, ambiguous)
          && browser_engine_restore_basic_focus(engine, false, back_focus)
          && controller_focused_node(controller) == original);
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_keeps_both_positions(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 8u;
    char error[128] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], name[32];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char url[] = "https://reading.example.test/";
    static const char page[] =
        "<!doctype html><style>body{margin:0} nav{margin-top:380px}"
        "body>article:last-child{margin-top:1200px}"
        "main[hidden]{display:block!important;position:fixed;top:0}</style>"
        "<nav aria-label='Site sections'><a id=folded href=/sections>Site sections</a></nav>"
        "<article><h1>A narrative kept in both views</h1>"
        "<p>Readable story text and supporting details of the article.</p>"
        "<form role=search action=/lookup>"
        "<input type=search name=q aria-label='Search stories'></form></article>";
    CHECK(engine != NULL && browser_engine_commit_html(
              engine, url, page, sizeof(page) - 1u, true));
    CHECK(site_adapter_reader_css(url, SITE_ADAPTER_READER_FONT_SANS, 100u,
                                  css, sizeof(css), name, sizeof(name)));
    NavigationSession *nav = browser_engine_navigation(engine);
    BrowserController *controller = browser_engine_controller(engine);
    CHECK(browser_engine_focus_move(engine, true));
    lxb_dom_node_t *raw = controller_focused_node(controller);
    CHECK(raw != NULL && navigation_set_scroll(nav, 347)
          && browser_engine_render_frame(engine, NULL));
    size_t pixels;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame != NULL);
    uint64_t raw_frame = frame_checksum(frame, pixels);
    CHECK(browser_engine_prepare_basic_view(engine, NULL));
    BrowserNativeRequest raw_prompt = browser_native_request(engine, 1);
    nav->page.visual_image_publication_pending = true;
    nav->page.viewport_images_pending = false;
    browser_engine_test_refuse_next_render_shell_init();
    CHECK(!browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && navigation_current(nav)->scroll_y == 347
          && controller_focused_node(controller) == raw);
    CHECK(nav->page.visual_image_publication_pending && !nav->page.viewport_images_pending);
    CHECK(browser_native_current(engine, &raw_prompt));
    CHECK(browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    CHECK(!browser_native_current(engine, &raw_prompt));
    BrowserNativeRequest basic_prompt = browser_native_request(engine, 2);
    lxb_dom_node_t *root = nav->page.reader_root;
    CHECK(root != NULL && root->parent != NULL);
    browser_engine_test_refuse_next_render_shell_init();
    CHECK(!browser_engine_apply_user_css(engine, "", 0u)
          && nav->page.basic_presentation && root->parent != NULL);
    CHECK(browser_native_current(engine, &basic_prompt));
    uint64_t attempt = navigation_begin(nav);
    navigation_cancel(nav, attempt);
    basic_prompt = browser_native_request(engine, 3);
    CHECK(browser_native_current(engine, &basic_prompt));
    /* The link is inside a closed disclosure in Basic. Do not substitute
       its summary or activate anything. Returning unchanged gets it back. */
    CHECK(controller_focused_node(controller) == NULL
          && browser_engine_apply_user_css(engine, "", 0u)
          && navigation_current(nav)->scroll_y == 347
          && controller_focused_node(controller) == raw
          && root->parent == NULL
          && browser_engine_render_frame(engine, NULL));
    frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame != NULL && frame_checksum(frame, pixels) == raw_frame);
    CHECK(!browser_native_current(engine, &basic_prompt));
    CHECK(browser_engine_prepare_basic_view(engine, NULL) && root->parent == NULL);
    browser_engine_test_refuse_next_render_shell_init();
    CHECK(!browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && root->parent == NULL && controller_focused_node(controller) == raw);
    /* A new document must not recover a prior page's checkpoint. */
    uint64_t old_generation = nav->generation;
    CHECK(browser_engine_commit_html(engine, url, page, sizeof(page) - 1u, false)
          && nav->generation != old_generation && navigation_set_scroll(nav, 0));
    CHECK(browser_engine_prepare_basic_view(engine, NULL)
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine)
          && browser_engine_apply_user_css(engine, "", 0u)
          && navigation_current(nav)->scroll_y == 0
          && controller_focused_node(controller) == NULL);
    /* The same field without an ID survives a projection that rewrites
       form markup. A named field plus its GET form action is sufficient
       only when it identifies one laid-out control. */
    CHECK(nav->page.layout.control_count == 1u);
    lxb_dom_node_t *search = nav->page.layout.controls[0].node;
    CHECK(browser_engine_focus_node(engine, search)
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    lxb_dom_node_t *projected = controller_focused_node(controller);
    CHECK(projected != NULL && projected != search
          && document_attribute(projected, "id", NULL) == NULL
          && strcmp(document_attribute(projected, "name", NULL), "q") == 0
          && browser_engine_apply_user_css(engine, "", 0u)
          && controller_focused_node(controller) == search);
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

/* Cross-document release journeys, using the same URL and method for every
   replayed response. Neither needs live Wi-Fi or an account. */
static bool test_basic_history_pump(BrowserEngine *engine, bool forward);

static int test_basic_view_cross_document(bool form, bool cooperative, bool has_visual)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.progressive_first_paint = cooperative;
    config.resources.enabled = cooperative;
    char error[256] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], name[32];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char home[] = "https://history-form.test/search";
    static const char headline[] = "https://history-form.test/article";
    static const char results[] = "https://history-form.test/results?q=portable";
#define BASIC_JOURNEY_PARAGRAPH "<p>More local reporting and background from the newsroom.</p>"
#define BASIC_JOURNEY_BLOCK BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH \
    BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH \
    BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH
    static const char text[] =
        "<!doctype html><html><head><title>Stories</title></head><body>"
        "<main><h1>Today's stories</h1>"
        "<p>Local headlines, interviews, and background from the newsroom.</p>"
        "<p>Reporters share the context behind the news today.</p>"
        "<p>Our latest reporting includes interviews and eyewitness accounts.</p>"
        "<p>Read more from the newsroom in the feature below.</p>"
        BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH
        BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH BASIC_JOURNEY_PARAGRAPH
        "<article><h2>In the news</h2><a id=story href=/article>Read the story</a>"
        "<p>Updates from the newsroom appear throughout the day.</p></article>"
        "<form role=search action=/results><label for=query>Search stories</label>"
        "<input id=query type=search name=q><button id=submit>Find stories</button></form>"
        "<h2>Earlier stories</h2><p>News from the local area and beyond.</p>"
        BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK
        BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK
        BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK
        BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK
        BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK
        BASIC_JOURNEY_BLOCK BASIC_JOURNEY_BLOCK
        "</main></body></html>";
#undef BASIC_JOURNEY_BLOCK
#undef BASIC_JOURNEY_PARAGRAPH
    static const char destination[] =
        "<!doctype html><main><h1>Destination document</h1>"
        "<p>The destination has its own page and navigation.</p></main>";
    static const char visual[] = "<svg width='32' height='32' viewBox='0 0 32 32'>"
        "<rect width='32' height='32' fill='red'/></svg>";
    char source[sizeof(text) + sizeof(visual)];
    size_t source_length = sizeof(text) - 1u;
    memcpy(source, text, sizeof(text));
    if (has_visual) {
        /* A deeply placed image-producing element must invalidate the
           prefix proof, even though it cannot appear on the first screen. */
        const char *end = "</main></body></html>";
        size_t at = source_length - strlen(end);
        memcpy(source + at, visual, sizeof(visual) - 1u);
        memcpy(source + at + sizeof(visual) - 1u, end, strlen(end) + 1u);
        source_length += sizeof(visual) - 1u;
    }
    CHECK(engine != NULL && browser_engine_commit_html(
        engine, home, source, source_length, true));
    CHECK(site_adapter_reader_css(home, SITE_ADAPTER_READER_FONT_SANS, 100u,
                                  css, sizeof(css), name, sizeof(name)));
    CHECK(browser_engine_prepare_basic_view(engine, NULL)
        && browser_engine_apply_basic_presentation(engine, css, strlen(css))
        && browser_engine_activate_basic_view(engine));
    NavigationSession *nav = browser_engine_navigation(engine);
    BrowserController *controller = browser_engine_controller(engine);
    lxb_dom_node_t *focus = NULL;
    if (form) {
        lxb_dom_node_t *query = actionable_find_id(&nav->page.document, READER_EXTRACTED_ANCHOR_PREFIX "query");
        CHECK(query != NULL && browser_engine_focus_node(engine, query)
            && browser_engine_replace_text(engine, "portable", 8u));
        focus = actionable_find_id(&nav->page.document, READER_EXTRACTED_ANCHOR_PREFIX "submit");
    } else {
        focus = actionable_find_id(&nav->page.document, READER_EXTRACTED_ANCHOR_PREFIX "story");
    }
    CHECK(focus != NULL && browser_engine_focus_node(engine, focus));
    CHECK(navigation_set_scroll(nav, 70));
    const int scroll = navigation_current(nav)->scroll_y;
    CHECK(scroll > 0);
    size_t pixel_count = 0;
    CHECK(browser_engine_render_frame(engine, NULL));
    const uint16_t *pixels = browser_engine_framebuffer(engine, &pixel_count);
    CHECK(pixels != NULL && pixel_count != 0);
    const uint64_t before = frame_checksum(pixels, pixel_count);
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action)
        && action.type == (form ? CONTROLLER_ACTION_FORM_SUBMIT : CONTROLLER_ACTION_NAVIGATE)
        && strcmp(action.url, form ? results : headline) == 0);

    char fixture[128];
    CHECK(write_document_replay(fixture, action.url, destination,
        sizeof(destination) - 1u, 200, ""));
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
    CHECK(browser_engine_execute_action(engine, &action, 256u * 1024u, 2000));
    fetch_trace_end();
    remove_large_youtube_replay(fixture);
    CHECK(!nav->page.basic_presentation && strcmp(nav->page.document_url, action.url) == 0);
    /* Like PSP chrome, supply ordinary user layout rules without images.
       Their presence alone must not defeat the text-only proof. */
    static const char normal_css[] = "body{margin:12px;color:#252525}";
    CHECK(browser_engine_apply_user_css(engine, normal_css, sizeof(normal_css) - 1u));
    CHECK(write_history_form_replay(fixture, source, source_length, home)
        && fetch_trace_replay_begin(fixture, error, sizeof(error)));
    if (cooperative) {
        size_t old_bands = nav->performance.provisional_relayouts;
        navigation_set_stream_delivery(nav, 512, 0, 0, 0, 0, 0);
        CHECK(browser_engine_begin_navigation_history(engine, false, 256u * 1024u, 2000));
        for (unsigned i = 0; i < 1000u && browser_engine_navigation_pending(engine); i++)
            (void) browser_engine_pump_navigation(engine, NULL);
        BrowserNavigationJobMetrics metrics = {0};
        CHECK(browser_engine_navigation_status(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED
            && browser_engine_navigation_job_metrics(engine, &metrics)
            && metrics.provisional_first_present_us == 0u);
        /* The stream is large enough to build raw previews. None can be
           published when the restored viewport belongs to Basic view. */
        CHECK(nav->performance.streaming_preview_attempts == 0u);
        /* This plain text source needs no settled image widths. It can
           rebuild just a usable raw prefix before extracting all of Basic. */
        if (has_visual) {
            CHECK(nav->performance.provisional_relayouts == old_bands);
            CHECK(nav->page.images.stats.work_units != 0u);
        } else {
            CHECK(nav->performance.provisional_relayouts > old_bands);
            CHECK(nav->page.images.stats.work_units == 0u);
        }
    } else {
        CHECK(browser_engine_history_move(engine, false));
    }
    fetch_trace_end();
    remove_large_youtube_replay(fixture);
    CHECK(nav->page.basic_presentation && strcmp(nav->page.document_url, home) == 0);
    focus = actionable_find_id(&nav->page.document,
        form ? READER_EXTRACTED_ANCHOR_PREFIX "submit" : READER_EXTRACTED_ANCHOR_PREFIX "story");
    CHECK(focus != NULL && controller_focused_node(controller) == focus
        && navigation_current(nav)->scroll_y == scroll);
    CHECK(browser_engine_render_frame(engine, NULL));
    pixels = browser_engine_framebuffer(engine, &pixel_count);
    CHECK(pixels != NULL && frame_checksum(pixels, pixel_count) == before);
    if (form) {
        size_t length = 0;
        lxb_dom_node_t *query = actionable_find_id(&nav->page.document, READER_EXTRACTED_ANCHOR_PREFIX "query");
        const char *value = query == NULL ? NULL : document_control_value(query, &length);
        CHECK(value != NULL && length == 8u && memcmp(value, "portable", 8u) == 0
            && document_control_user_draft(query));
    }
    if (!has_visual) {
        if (!form) {
            char *start = strstr(source, "<form"), *end = strstr(source, "</form>");
            CHECK(start != NULL && end != NULL && start < end);
            end += sizeof("</form>") - 1u;
            memmove(start, end, strlen(end) + 1u);
            source_length -= (size_t)(end - start);
        }

        /* A new response at a different URL must not inherit Basic mode
           or its private draft, even if its markup is an exact match. */
        CHECK(browser_engine_commit_html(engine, results, destination,
            sizeof(destination) - 1u, true));
        CHECK(write_history_form_replay(fixture, source, source_length,
            "https://other-origin.test/search")
            && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        CHECK(browser_engine_history_move(engine, false));
        fetch_trace_end();
        remove_large_youtube_replay(fixture);
        lxb_dom_node_t *query = actionable_find_id(&nav->page.document, "query");
        CHECK(!nav->page.basic_presentation && (!form
            || (query != NULL && !document_control_user_draft(query))));

        /* The history request still names home, but this document now owns
           the entry. A second visit to the same destination must restore
           its view; a third destination with identical markup must not. */
        static const char same[] = "https://other-origin.test/search";
        CHECK(browser_engine_prepare_basic_view(engine, NULL)
            && browser_engine_apply_basic_presentation(engine, css, strlen(css))
            && browser_engine_activate_basic_view(engine));
        const char *target_id = form ? READER_EXTRACTED_ANCHOR_PREFIX "query"
            : READER_EXTRACTED_ANCHOR_PREFIX "story";
        lxb_dom_node_t *target = actionable_find_id(&nav->page.document, target_id);
        CHECK(target != NULL && browser_engine_focus_node(engine, target));
        if (form) CHECK(browser_engine_replace_text(engine, "redirect draft", 14u));
        for (unsigned visit = 0; visit < 3u; ++visit) {
            bool original_owner = visit != 1;
            CHECK(browser_engine_commit_html(engine, results, destination,
                sizeof(destination) - 1u, true));
            CHECK(write_history_form_replay(fixture, source, source_length,
                original_owner ? same : "https://other-origin.test/another")
                && fetch_trace_replay_begin(fixture, error, sizeof(error)));
            bool returned = visit == 2 ? browser_engine_history_move(engine, false)
                : test_basic_history_pump(engine, false);
            fetch_trace_end();
            remove_large_youtube_replay(fixture);
            CHECK(returned);
            const NavigationEntry *entry = navigation_current(nav);
            CHECK(entry != NULL && strcmp(entry->url, home) == 0
                && entry->effective_url != NULL
                && !strcmp(entry->effective_url, nav->page.document_url));
            CHECK(nav->page.basic_presentation == original_owner);
            target = actionable_find_id(&nav->page.document,
                original_owner ? target_id : form ? "query" : "story");
            CHECK(target != NULL);
            if (form) CHECK(document_control_user_draft(target) == original_owner);
            if (original_owner) {
                CHECK(controller_focused_node(controller) == target);
                if (form) {
                    size_t length = 0;
                    const char *value = document_control_value(target, &length);
                    CHECK(value != NULL && length == 14u && !memcmp(value, "redirect draft", 14u));
                } else CHECK(!entry->control_count);
            } else {
                CHECK(entry->view_detached && !strcmp(navigation_entry_view_url(entry), same)
                    && entry->scroll_y == 0 && controller_focused_node(controller) == NULL);
                CHECK(browser_engine_focus_node(engine, target));
            }
        }
    }
    Budget *budget = browser_engine_budget(engine);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static bool test_basic_history_pump(BrowserEngine *engine, bool forward)
{
    if (!browser_engine_begin_navigation_history(engine, forward,
            256u * 1024u, 2000)) return false;
    for (unsigned step = 0; step < 1000u
         && browser_engine_navigation_pending(engine); step++)
        (void) browser_engine_pump_navigation(engine, NULL);
    return browser_engine_navigation_status(engine)
        == BROWSER_NAVIGATION_JOB_SUCCEEDED;
}

static uint64_t basic_history_content_checksum(const uint16_t *pixels)
{
    /* The scrollbar occupies the last eight columns and intentionally
       reflects the shorter extent until the rest of the page is ready. */
    uint64_t checksum = 0;
    for (size_t row = 0; row < 272u; ++row)
        checksum = checksum * 31u + frame_checksum(pixels + row * 480u, 472u);
    return checksum;
}

static int test_basic_history_publishes_exact_band(void)
{
    static const char home[] = "https://reading.example.test/images";
    static const char article[] = "https://reading.example.test/article";
    static const char start[] = "<!doctype html><main><h1>Headlines</h1>";
    static const char head[] =
        "<style>.illustration { width:32px; height:20px }</style>";
    static const char changed_head[] =
        "<style>.illustration { width:64px; height:20px }</style>";
    static const char story[] = "<p><a id=story href=/article>Selected story</a></p>";
    static const char paragraph[] =
        "<p>One more headline and its summary for the reading layout.</p>";
    static const char picture[] =
        "<div style='height:30px'>Illustration follows</div>"
        "<svg width=15 height=15><rect width=15 height=15 fill='blue'/></svg>"
        "<img class=illustration src='data:image/svg+xml,%3Csvg%20xmlns=%22http://www.w3.org/2000/svg%22"
        "%20width=%2220%22%20height=%2210%22%3E%3Crect%20width=%2220%22%20height=%2210%22"
        "%20fill=%22red%22/%3E%3C/svg%3E' alt='Headline photo' width=180 height=90>";
    static const char end[] = "<p>ENDING_MARKER</p></main>";
    static const char destination[] = "<!doctype html><title>Article</title><p>Article</p>";
    char html[72 * 1024];
    for (unsigned moved = 0; moved < 2u; moved++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = false;
        config.resources.enabled = true;
        config.tile_capacity = 8u;
        config.memory_limit = 16u * MIB;
        char error[128] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], adapter[32];
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && site_adapter_reader_css(home,
            SITE_ADAPTER_READER_FONT_SANS, 100u, css, sizeof(css), adapter, sizeof(adapter)));
        size_t bytes = 0;
        for (unsigned fresh = 0; fresh < 2u; fresh++) {
            bytes = (size_t) snprintf(html, sizeof(html), "%s%s%s%s", start,
                fresh && moved ? changed_head : head, fresh && moved ? "" : story, picture);
            for (unsigned i = 0; i < 600u; i++) {
                memcpy(html + bytes, paragraph, sizeof(paragraph) - 1u);
                bytes += sizeof(paragraph) - 1u;
                if (i == 120u && fresh && moved) {
                    memcpy(html + bytes, story, sizeof(story) - 1u);
                    bytes += sizeof(story) - 1u;
                }
            }
            memcpy(html + bytes, end, sizeof(end));
            bytes += sizeof(end) - 1u;
            if (fresh) break;
            char first_trace[128];
            CHECK(write_document_replay(first_trace, home, html, bytes, 200, "")
                  && fetch_trace_replay_begin(first_trace, error, sizeof(error)));
            bool loaded = browser_engine_load_url(engine, home, true);
            fetch_trace_end();
            remove_large_youtube_replay(first_trace);
            NavigationSession *nav = browser_engine_navigation(engine);
            CHECK(loaded && nav->page.compiled_stylesheet_cacheable
                  && browser_engine_prepare_basic_view(engine, NULL)
                  && browser_engine_apply_basic_presentation(engine, css, strlen(css))
                  && browser_engine_activate_basic_view(engine));
            CHECK(nav->compiled_stylesheet_cache_ready
                  && !nav->page.compiled_stylesheet_cacheable);
            lxb_dom_node_t *target = actionable_find_id(&nav->page.document,
                READER_EXTRACTED_ANCHOR_PREFIX "story");
            CHECK(target != NULL && browser_engine_focus_node(engine, target)
                  && browser_engine_set_user_css(engine, "", 0u)
                  && browser_engine_commit_html(engine, article, destination,
                      sizeof(destination) - 1u, true));
        }
        char fixture[128];
        CHECK(write_document_replay(fixture, home, html, bytes, 200, "")
              && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        bool returned = test_basic_history_pump(engine, false);
        fetch_trace_end();
        remove_large_youtube_replay(fixture);
        NavigationSession *nav = browser_engine_navigation(engine);
        lxb_dom_node_t *target = actionable_find_id(&nav->page.document,
            READER_EXTRACTED_ANCHOR_PREFIX "story");
        CHECK(returned && nav->page.basic_presentation && target != NULL);
        CHECK(controller_focused_node(browser_engine_controller(engine)) == target);
        CHECK(nav->page.layout_provisional == (moved == 0u));
        CHECK(nav->page.images.stats.loaded >= 2u);
        CHECK(nav->performance.compiled_stylesheet_cache_hits == (moved ? 0u : 1u));
        bool illustration_sized = false;
        for (size_t i = 0; i < nav->page.layout.count; i++) {
            const DrawCommand *draw = &nav->page.layout.commands[i];
            if (draw->type == DRAW_IMAGE && draw->image != NULL
                && draw->image->source_width == 20) {
                CHECK(draw->width == (moved ? 64 : 32));
                illustration_sized = true;
            }
        }
        CHECK(illustration_sized);
        if (!moved) {
            CHECK(browser_engine_render_frame(engine, NULL));
            size_t count = 0;
            const uint16_t *frame = browser_engine_framebuffer(engine, &count);
            CHECK(frame != NULL && count == 480u * 272u);
            CHECK(nav->page.layout_completion_retry_us != 0);
            uint64_t first = basic_history_content_checksum(frame);
            int top = navigation_current(nav)->scroll_y;
            CHECK(browser_engine_scroll_page(engine, 1)
                  && navigation_current(nav)->scroll_y > top
                  && nav->page.layout_provisional
                  && browser_engine_render_frame(engine, NULL));
            uint64_t down = basic_history_content_checksum(frame);
            CHECK(down != first);
            int next = navigation_current(nav)->scroll_y;
            /* Force completion via a native action, not an idle turn that
               could also publish a new image and invalidate the comparison. */
            CHECK(browser_engine_scroll_to_edge(engine, true)
                  && !nav->page.layout_provisional);
            CHECK(navigation_set_scroll(nav, next)
                  && browser_engine_render_frame(engine, NULL));
            CHECK(basic_history_content_checksum(frame) == down);
            CHECK(navigation_set_scroll(nav, top)
                  && browser_engine_render_frame(engine, NULL));
            CHECK(basic_history_content_checksum(frame) == first);
        }
        Budget *budget = browser_engine_budget(engine);
        CHECK(browser_engine_shutdown(engine) && budget->current == 0u);
        browser_engine_destroy(engine);
    }
    return 0;
}

static int test_basic_history_changed_document(void)
{
    static const char home[] = "https://history-form.test/search";
    static const char article[] = "https://history-form.test/article";
#define BASIC_CHANGED_HEAD "<!doctype html><main><h1>Local stories</h1>" \
    "<p>The newsroom covers local issues, interviews, announcements and events.</p>"
#define BASIC_CHANGED_SEARCH "<form role=search action=/results><label for=query>Search</label>" \
    "<input id=query type=search name=q>"
#define BASIC_CHANGED_SELECT "<label for=area>Area</label><select id=area name=area>"
#define BASIC_CHANGED_FIND "</select><button type=submit>Find</button></form>"
#define BASIC_CHANGED_PAD "<p>More local coverage with reporting from the newsroom and later updates.</p>"
    static const char original[] = BASIC_CHANGED_HEAD BASIC_CHANGED_SEARCH
        BASIC_CHANGED_SELECT "<option value=local selected>Local</option>"
        "<option value=national>National</option>" BASIC_CHANGED_FIND
        "<p><a id=target href=/article>Selected story</a></p>"
        "<p><a id=another href=/other>Another story</a></p></main>";
    static const char moved[] = BASIC_CHANGED_HEAD
        "<p><a id=another href=/other>Another story</a></p>"
        BASIC_CHANGED_PAD BASIC_CHANGED_PAD BASIC_CHANGED_PAD BASIC_CHANGED_PAD
        BASIC_CHANGED_PAD BASIC_CHANGED_PAD BASIC_CHANGED_PAD BASIC_CHANGED_PAD
        BASIC_CHANGED_PAD BASIC_CHANGED_PAD BASIC_CHANGED_PAD BASIC_CHANGED_PAD
        BASIC_CHANGED_PAD BASIC_CHANGED_PAD BASIC_CHANGED_PAD BASIC_CHANGED_PAD
        "<p><a id=target href=/article>Selected story moved down</a></p>"
        BASIC_CHANGED_SEARCH BASIC_CHANGED_SELECT "<option>national</option>"
        "<option value=local selected>Local</option>" BASIC_CHANGED_FIND "</main>";
    static const char removed[] = BASIC_CHANGED_HEAD
        "<p><a id=unrelated href=/different>Different story</a></p>"
        "<p><a id=another href=/other>Another story</a></p>"
        BASIC_CHANGED_SEARCH BASIC_CHANGED_SELECT "<option value=local selected>Local</option>"
        "<option value=unrelated>Different area</option>" BASIC_CHANGED_FIND "</main>";
    static const char replaced[] = BASIC_CHANGED_HEAD
        "<p><a id=target href=/different>Different story</a></p>"
        "<p><a id=another href=/other>Another story</a></p>"
        "<form role=search action=/different-results><label for=query>Search</label>"
        "<input id=query type=search name=q value=authored>"
        "<button type=submit>Find</button></form></main>";
    static const char ambiguous[] = BASIC_CHANGED_HEAD
        "<p><a id=another href=/other>Another story</a></p>"
        BASIC_CHANGED_SEARCH BASIC_CHANGED_SELECT "<option value=local selected>Local</option>"
        "<option value=national>National by name</option>"
        "<option>national</option>" BASIC_CHANGED_FIND "</main>";
    static const char destination[] = BASIC_CHANGED_HEAD
        "<p><a id=readmore href=/more>Read more reports</a></p>"
        BASIC_CHANGED_PAD BASIC_CHANGED_PAD "</main>";
#undef BASIC_CHANGED_PAD
#undef BASIC_CHANGED_FIND
#undef BASIC_CHANGED_SELECT
#undef BASIC_CHANGED_SEARCH
#undef BASIC_CHANGED_HEAD
    const char *const responses[] = {moved, removed, replaced, ambiguous};
    for (size_t c = 0; c < sizeof(responses) / sizeof(*responses); c++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.memory_limit = 16u * MIB;
        char error[256] = {0}, css[SITE_ADAPTER_READER_CSS_LIMIT], name[32];
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && site_adapter_reader_css(home,
            SITE_ADAPTER_READER_FONT_SANS, 100u, css, sizeof(css), name, sizeof(name)));
        CHECK(browser_engine_commit_html(engine, home, original, sizeof(original) - 1u, true)
            && browser_engine_prepare_basic_view(engine, NULL)
            && browser_engine_apply_basic_presentation(engine, css, strlen(css))
            && browser_engine_activate_basic_view(engine));
        NavigationSession *nav = browser_engine_navigation(engine);
        BrowserController *controller = browser_engine_controller(engine);
        lxb_dom_node_t *query = actionable_find_id(&nav->page.document,
            READER_EXTRACTED_ANCHOR_PREFIX "query");
        lxb_dom_node_t *target = actionable_find_id(&nav->page.document,
            READER_EXTRACTED_ANCHOR_PREFIX "target");
        lxb_dom_node_t *area = actionable_find_id(&nav->page.document,
            READER_EXTRACTED_ANCHOR_PREFIX "area");
        char edited[] = "01";
        CHECK(area != NULL && controller_select_history(area, edited, 2u, true) == 2u);
        CHECK(query != NULL && target != NULL && browser_engine_focus_node(engine, query)
            && browser_engine_replace_text(engine, "portable", 8u)
            && browser_engine_focus_node(engine, target));
        int old_scroll = navigation_current(nav)->scroll_y;
        CHECK(browser_engine_commit_html(engine, article,
            destination, sizeof(destination) - 1u, true)
            && browser_engine_prepare_basic_view(engine, NULL)
            && browser_engine_apply_basic_presentation(engine, css, strlen(css))
            && browser_engine_activate_basic_view(engine));
        lxb_dom_node_t *more = actionable_find_id(&nav->page.document,
            READER_EXTRACTED_ANCHOR_PREFIX "readmore");
        CHECK(more != NULL && browser_engine_focus_node(engine, more));
        char fixture[128];
        CHECK(write_history_form_replay(fixture, responses[c], strlen(responses[c]), home)
            && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        bool returned = test_basic_history_pump(engine, false);
        fetch_trace_end();
        remove_large_youtube_replay(fixture);
        CHECK(returned && nav->page.basic_presentation);
        if (c == 0u) {
            target = actionable_find_id(&nav->page.document,
                READER_EXTRACTED_ANCHOR_PREFIX "target");
            int y = 0, height = 0;
            const NavigationEntry *entry = navigation_current(nav);
            CHECK(target != NULL && controller_focused_node(controller) == target
                && controller_focused_rect(controller, NULL, &y, NULL, &height)
                && y >= old_scroll + nav->viewport.css_height
                && y < entry->scroll_y + nav->viewport.css_height
                && y + height > entry->scroll_y);
        } else {
            /* Do not arm a different target at the old ordinal or ID. The
               next deliberate focus action starts from the reading view. */
            CHECK(controller_focused_node(controller) == NULL
                && browser_engine_focus_move(engine, true));
        }
        query = actionable_find_id(&nav->page.document,
            READER_EXTRACTED_ANCHOR_PREFIX "query");
        CHECK(query != NULL);
        size_t length = 0;
        const char *value = c == 2u ? document_attribute(query, "value", &length)
                                   : document_control_value(query, &length);
        const char *expected = c == 2u ? "authored" : "portable";
        CHECK(value != NULL && length == 8u && !memcmp(value, expected, length)
            && document_control_user_draft(query) == (c != 2u));
        if (c != 2u) {
            area = actionable_find_id(&nav->page.document,
                READER_EXTRACTED_ANCHOR_PREFIX "area");
            char options[3];
            size_t option_count = c == 3u ? 3u : 2u;
            /* Reordering keeps National by value. Removing it leaves the
               new authored default rather than selecting an unrelated item. */
            CHECK(area != NULL
                && controller_select_history(area, options, option_count, false) == option_count
                && options[0] == '1' && options[1] == '0'
                && (option_count == 2u || options[2] == '0'));
        }
        CHECK(write_document_replay(fixture, article, destination,
                sizeof(destination) - 1u, 200, "")
            && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        bool went_forward = test_basic_history_pump(engine, true);
        fetch_trace_end();
        remove_large_youtube_replay(fixture);
        more = actionable_find_id(&nav->page.document,
            READER_EXTRACTED_ANCHOR_PREFIX "readmore");
        CHECK(went_forward && nav->page.basic_presentation && more != NULL
            && controller_focused_node(controller) == more);
        Budget *budget = browser_engine_budget(engine);
        CHECK(browser_engine_shutdown(engine) && budget->current == 0u);
        browser_engine_destroy(engine);
    }
    return 0;
}

static int test_basic_view_script_shell_notice(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    char error[128];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char shell[] =
        "<!doctype html><main><h1>Browse articles</h1>"
        "<p>Start from the topic index.</p><a href=/index>Topic index</a></main>";
    static const char failure[] = "<script>throw Error('fixture setup failed');</script>";
    char failed[sizeof(shell) + sizeof(failure)];
    snprintf(failed, sizeof(failed), "%s%s", shell, failure);
    const char *pages[] = {shell, failed};
    for (unsigned i = 0; i < 2u; ++i) {
        ReaderDocumentAnalysis analysis = {0};
        CHECK(browser_engine_commit_html(engine, "https://shell.test/", pages[i],
            strlen(pages[i]), true)
            && browser_engine_prepare_basic_view(engine, &analysis)
            && analysis.script_shell == (i == 1u));
    }
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_native_root_provenance(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 8u;
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><body><main id=author-lookalike "
        "data-tilefinch-reader-root=basic><a href=/attacker>"
        "Authored lookalike</a></main><h1>Retained catalog</h1>"
        "<p>Useful server-rendered catalog copy remains available when its "
        "enhancement cannot finish on this device.</p>"
        "<a id=source-link href=#target>Jump to target</a>"
        "<p id=target>Target paragraph.</p><script>0</script></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://provenance.example.test/", page,
                 sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *document_root = lxb_dom_interface_node(
        navigation->page.document.html);
    lxb_dom_node_t *author_lookalike = test_reader_find_id(
        document_root, "author-lookalike");
    ReaderDocumentAnalysis analysis = {0};
    CHECK(navigation != NULL && navigation->page.runtime != NULL
          && author_lookalike != NULL
          && browser_engine_prepare_basic_view(engine, &analysis)
          && analysis.kind == READER_PAGE_BASIC
          /* Preparation remains transactional: a frontend still has a live raw
             page to restore when its CSS/layout admission fails. */
          && navigation->page.runtime != NULL
          && navigation->page.reader_root_handle != 0
          && navigation->page.reader_root != NULL
          && navigation->page.reader_root != author_lookalike
          && navigation->page.reader_root->parent
                 == document_body_node(&navigation->page.document));
    lxb_dom_node_t *native_root = navigation->page.reader_root;
    CHECK(test_reader_find_id(
              native_root, "tilefinch-extracted-source-link") != NULL);

    /* Reusing an already-prepared Basic tree must retain the exact native root,
       not rediscover the earlier author-controlled marker. */
    ReaderDocumentAnalysis repeated = {0};
    CHECK(browser_engine_prepare_basic_view(engine, &repeated)
          && repeated.prepared && repeated.kind == READER_PAGE_BASIC
          && navigation->page.reader_root == native_root
          && navigation->page.reader_root != author_lookalike);
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(site_adapter_reader_css(
              "https://provenance.example.test/",
              SITE_ADAPTER_READER_FONT_SANS, 100u,
              css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_apply_user_css(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine)
          /* Activation freezes the exact native root only after presentation
             succeeds. The authored lookalike must never become authoritative. */
          && navigation->page.runtime == NULL
          && navigation->page.reader_root_handle == 0
          && navigation->page.reader_root == native_root
          && navigation->page.reader_root != author_lookalike);
    lxb_dom_node_t *native_link = test_reader_find_id(
        native_root, "tilefinch-extracted-source-link");
    ControllerAction action = {0};
    CHECK(native_link != NULL
          && browser_engine_focus_node(engine, native_link)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL);
    const NavigationEntry *current = navigation_current(navigation);
    CHECK(current != NULL
          && strcmp(current->url,
                    "https://provenance.example.test/#target") == 0);

    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_handle_capacity_is_transactional(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 8u;
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><body><h1>Bounded catalog</h1>"
        "<p>Useful server-rendered catalog copy remains available while the "
        "native node-handle table is deliberately exhausted.</p>"
        "<form role=search action=/find><label>Search<input name=q></label>"
        "<button>Go</button></form><script>0</script></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://capacity.example.test/", page,
                 sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.runtime != NULL);
    BudgetAllocationOwner previous = document_allocation_owner_enter(
        &navigation->page.document);
    size_t admitted = 0u;
    static const lxb_char_t name[] = "i";
    while (script_runtime_node_handle_capacity_available(
               navigation->page.runtime)) {
        lxb_dom_element_t *element = lxb_dom_document_create_element(
            &navigation->page.document.html->dom_document,
            name, sizeof(name) - 1u, NULL);
        CHECK(element != NULL);
        long handle = script_runtime_node_weak_handle(
            navigation->page.runtime, lxb_dom_interface_node(element));
        CHECK(handle != 0);
        admitted++;
    }
    document_allocation_owner_leave(
        &navigation->page.document, previous);
    CHECK(admitted != 0u
          && !script_runtime_node_handle_capacity_available(
                 navigation->page.runtime));
    Budget *budget = browser_engine_budget(engine);
    size_t before = budget->current;
    lxb_dom_node_t *body = document_body_node(&navigation->page.document);
    size_t root_count_before = 0u;
    for (lxb_dom_node_t *node = body->first_child;
         node != NULL; node = node->next) {
        size_t length = 0u;
        if (document_attribute(
                node, "data-tilefinch-reader-root", &length) != NULL) {
            root_count_before++;
        }
    }
    ReaderDocumentAnalysis reader = {0};
    CHECK(!browser_engine_prepare_reader(engine, &reader)
          && reader.prepared && reader.bounded_out
          && budget->current == before
          && navigation->page.reader_root == NULL
          && navigation->page.reader_root_handle == 0
          && navigation->page.reader_root_kind == READER_PAGE_RAW);
    ReaderDocumentAnalysis analysis = {0};
    CHECK(!browser_engine_prepare_basic_view(engine, &analysis)
          && analysis.prepared && analysis.bounded_out
          && budget->current == before);
    size_t marker_length = 0u;
    CHECK(document_attribute(
              body, "data-tilefinch-reader-kind", &marker_length) == NULL);
    size_t root_count_after = 0u;
    for (lxb_dom_node_t *node = body->first_child;
         node != NULL; node = node->next) {
        size_t length = 0u;
        if (document_attribute(
                node, "data-tilefinch-reader-root", &length) != NULL) {
            root_count_after++;
        }
    }
    CHECK(root_count_after == root_count_before);

    CHECK(browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_bypasses_author_delegated_actions(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 8u;
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><body><h1>Delegated action catalog</h1>"
        "<a id=jump href=#target>Jump to target</a>"
        "<p id=target>Target paragraph.</p>"
        "<form role=search action=/find><label>Search"
        "<input id=query name=q></label><button id=submit>Go</button></form>"
        "<script>document.addEventListener('click',e=>{"
        "document.body.setAttribute('data-author-click','yes');"
        "e.preventDefault()});document.addEventListener('submit',e=>{"
        "document.body.setAttribute('data-author-submit','yes');"
        "e.preventDefault()})</script></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://delegated.example.test/", page,
                 sizeof(page) - 1u, true));
    ReaderDocumentAnalysis analysis = {0};
    CHECK(browser_engine_prepare_basic_view(engine, &analysis));
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(site_adapter_reader_css(
              "https://delegated.example.test/",
              SITE_ADAPTER_READER_FONT_SANS, 100u,
              css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_apply_user_css(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.runtime == NULL
          && navigation->page.reader_root_handle == 0);
    lxb_dom_node_t *document_root = lxb_dom_interface_node(
        navigation->page.document.html);
    lxb_dom_node_t *jump = test_reader_find_id(
        document_root, "tilefinch-extracted-jump");
    lxb_dom_node_t *submit = test_reader_find_id(
        document_root, "tilefinch-extracted-submit");
    ControllerAction action = {0};
    CHECK(jump != NULL && submit != NULL
          && browser_engine_focus_node(engine, jump)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL);
    lxb_dom_node_t *body = document_body_node(&navigation->page.document);
    size_t value_length = 0u;
    CHECK(document_attribute(
              body, "data-author-click", &value_length) == NULL);
    action = (ControllerAction) {0};
    CHECK(browser_engine_focus_node(engine, submit)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.method, "GET") == 0
          && document_attribute(
                 body, "data-author-submit", &value_length) == NULL);

    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_form_safety_edges(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 4u;
    config.javascript.maximum_total_bytes = 32u * 1024u;
    config.javascript.maximum_file_bytes = 16u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><base href='https://forms.example.test/base/'>"
        "<body><h1>Search retained records</h1>"
        "<p>This useful server-rendered form remains available in the "
        "bounded native Basic presentation.</p>"
        "<form role=search method=get action='find#results'>"
        "<label>Query<input id=ro-input name=q value=locked readonly></label>"
        "<label>Memo<textarea id=ro-textarea name=memo readonly>"
        "unchanged</textarea></label>"
        "<label>Live query<input id=live-input name=live "
        "value=authored></label>"
        "<label>Live note<textarea id=live-textarea name=notes>"
        "authored note</textarea></label>"
        "<label>Scope<select id=live-select name=scope>"
        "<option id=live-first value=all selected>All</option>"
        "<option id=live-second value=recent>Recent</option>"
        "</select></label>"
        "<button id=send type=submit>Search</button></form>"
        "<script>0</script></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://forms.example.test/base/index", page,
                 sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    PocDocument *document = &navigation->page.document;
    lxb_dom_node_t *document_root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *live_input = test_reader_find_id(
        document_root, "live-input");
    lxb_dom_node_t *live_textarea = test_reader_find_id(
        document_root, "live-textarea");
    lxb_dom_node_t *live_first = test_reader_find_id(
        document_root, "live-first");
    lxb_dom_node_t *live_second = test_reader_find_id(
        document_root, "live-second");
    static const char live_input_value[] = "snow & \"ice\"";
    static const char live_textarea_value[] = "memo <today> & later";
    CHECK(live_input != NULL && live_textarea != NULL
          && live_first != NULL && live_second != NULL
          && document_control_value_set(
                 document, live_input, live_input_value,
                 sizeof(live_input_value) - 1u)
          && document_control_value_set(
                 document, live_textarea, live_textarea_value,
                 sizeof(live_textarea_value) - 1u));
    BudgetAllocationOwner previous = document_allocation_owner_enter(document);
    lxb_dom_attr_t *first_marker = lxb_dom_element_set_attribute(
        lxb_dom_interface_element(live_first),
        (const lxb_char_t *) "data-tilefinch-option-selected",
        sizeof("data-tilefinch-option-selected") - 1u,
        (const lxb_char_t *) "false", sizeof("false") - 1u);
    lxb_dom_attr_t *second_marker = lxb_dom_element_set_attribute(
        lxb_dom_interface_element(live_second),
        (const lxb_char_t *) "data-tilefinch-option-selected",
        sizeof("data-tilefinch-option-selected") - 1u,
        (const lxb_char_t *) "true", sizeof("true") - 1u);
    document_allocation_owner_leave(document, previous);
    CHECK(first_marker != NULL && second_marker != NULL);
    ReaderDocumentAnalysis analysis = {0};
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(browser_engine_prepare_basic_view(engine, &analysis)
          && site_adapter_reader_css(
                 "https://forms.example.test/base/index",
                 SITE_ADAPTER_READER_FONT_SANS, 100u,
                 css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_apply_user_css(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *root = navigation->page.reader_root;
    lxb_dom_node_t *input = test_reader_find_id(
        root, "tilefinch-extracted-ro-input");
    lxb_dom_node_t *textarea = test_reader_find_id(
        root, "tilefinch-extracted-ro-textarea");
    lxb_dom_node_t *submit = test_reader_find_id(
        root, "tilefinch-extracted-send");
    ControllerTextInputInfo info = {0};
    char value[64];
    size_t value_length = 0u;
    CHECK(input != NULL && textarea != NULL && submit != NULL
          && browser_engine_focus_node(engine, input)
          && browser_engine_text_input_info(engine, &info)
          && !info.editable && !info.multiline
          && browser_engine_text_value(
                 engine, value, sizeof(value), &value_length)
          && value_length == 6u && memcmp(value, "locked", 6u) == 0
          && !browser_engine_replace_text(engine, "changed", 7u));
    info = (ControllerTextInputInfo) {0};
    value_length = 0u;
    CHECK(browser_engine_focus_node(engine, textarea)
          && browser_engine_text_input_info(engine, &info)
          && !info.editable && info.multiline
          && browser_engine_text_value(
                 engine, value, sizeof(value), &value_length)
          && value_length == 9u && memcmp(value, "unchanged", 9u) == 0
          && !browser_engine_replace_text(engine, "changed", 7u));
    ControllerAction action = {0};
    CHECK(browser_engine_focus_node(engine, submit)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.method, "GET") == 0
          && strcmp(action.url,
                    "https://forms.example.test/base/find?"
                    "q=locked&memo=unchanged&"
                    "live=snow+%26+%22ice%22&"
                    "notes=memo+%3Ctoday%3E+%26+later&"
                    "scope=recent#results") == 0);

    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_view_multiple_select_refuses_transactionally(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><body><h1>Filter records</h1>"
        "<p>Choose any number of categories from this authored form.</p>"
        "<form role=search action=/find><label>Query"
        "<input name=q></label><label>Categories"
        "<select name=tag multiple><option selected>one</option>"
        "<option selected>two</option></select></label>"
        "<button>Search</button></form></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://multi.example.test/", page,
                 sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    Budget *budget = browser_engine_budget(engine);
    lxb_dom_node_t *body = document_body_node(&navigation->page.document);
    size_t before = budget->current;
    ReaderDocumentAnalysis analysis = {0};
    bool prepared = browser_engine_prepare_basic_view(engine, &analysis);
    CHECK(!prepared
          && analysis.prepared && analysis.bounded_out
          && budget->current == before
          && navigation->page.reader_root == NULL
          && navigation->page.reader_root_handle == 0
          && navigation->page.reader_root_kind == READER_PAGE_RAW);
    size_t marker_length = 0u;
    CHECK(document_attribute(
              body, "data-tilefinch-reader-kind", &marker_length) == NULL);
    for (lxb_dom_node_t *node = body->first_child;
         node != NULL; node = node->next) {
        CHECK(document_attribute(
                  node, "data-tilefinch-reader-root",
                  &marker_length) == NULL);
    }
    CHECK(browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_reader_activation_freezes_exact_native_root(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 4u;
    config.javascript.maximum_total_bytes = 32u * 1024u;
    config.javascript.maximum_file_bytes = 16u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><body><main id=author-lookalike "
        "data-tilefinch-reader-root=article>Authored marker</main>"
        "<article><h1>Exact native Reader root</h1>"
        "<p>A sufficiently detailed server-rendered article gives the "
        "bounded semantic extractor a stable primary subtree. The native "
        "projection remains useful even when enhancement code is retired.</p>"
        "<p>Reader keeps headings, paragraphs, and links while hiding the "
        "author source tree through its conservative presentation sheet.</p>"
        "<p>A third paragraph preserves a coherent narrative and gives the "
        "bounded classifier strong semantic evidence for this article.</p>"
        "<p>Additional supporting detail records the source context, its "
        "implications, and practical next steps on a compact display.</p>"
        "<p>The final paragraph concludes the report without relying on "
        "application chrome, hidden controls, or author navigation code.</p>"
        "<a id=source href=#target>Jump to target</a>"
        "<h2 id=target>Target section</h2>"
        "<p>The target text supplies another meaningful paragraph and pins "
        "fragment routing inside the exact extracted tree.</p></article>"
        "<script>document.addEventListener('click',e=>{"
        "document.body.setAttribute('data-author-click','yes');"
        "e.preventDefault()})</script></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://reader-provenance.example.test/", page,
                 sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *document_root = lxb_dom_interface_node(
        navigation->page.document.html);
    lxb_dom_node_t *lookalike = test_reader_find_id(
        document_root, "author-lookalike");
    ReaderDocumentAnalysis analysis = {0};
    CHECK(lookalike != NULL && navigation->page.runtime != NULL
          && browser_engine_prepare_reader(engine, &analysis)
          && analysis.kind == READER_PAGE_ARTICLE
          && navigation->page.reader_root != NULL
          && navigation->page.reader_root != lookalike
          && navigation->page.reader_root_handle != 0);
    lxb_dom_node_t *native_root = navigation->page.reader_root;
    CHECK(native_root == document_body_node(
              &navigation->page.document)->last_child
          && browser_engine_prepare_reader(engine, NULL)
          && navigation->page.reader_root == native_root);
    BrowserNativeRequest prompt = browser_native_request(engine, 1);
    CHECK(browser_native_current(engine, &prompt));
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(site_adapter_reader_css(
              "https://reader-provenance.example.test/",
              SITE_ADAPTER_READER_FONT_SANS, 100u,
              css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_apply_user_css(engine, css, strlen(css))
          && browser_engine_activate_reader_view(engine)
          && navigation->page.runtime == NULL
          && navigation->page.reader_root_handle == 0
          && navigation->page.reader_root == native_root
          && navigation->page.reader_root != lookalike);
    CHECK(!browser_native_current(engine, &prompt));
    const PageOutline *outline = browser_engine_page_outline(engine);
    CHECK(outline && outline->count == 2
          && !strcmp(outline->rows[0].text, "Exact native Reader root"));
    PageSelection selection;
    CHECK(browser_engine_selection_begin(engine, &selection, 0, 0) && selection.preview.count);
    for (int i = 0; i < 16 && strcmp(selection.preview.text, "Exact"); ++i)
        CHECK(browser_engine_selection_move(engine, &selection, SELECT_NEXT_WORD));
    CHECK(!strcmp(selection.preview.text, "Exact"));
    /* This headless reader has no tile cache. Selection still works, but
       attempting a visual preview must report that it cannot render. */
    CHECK(browser_engine_selection_move(engine, &selection, SELECT_ANCHOR)
          && browser_engine_selection_move(engine, &selection, SELECT_NEXT_WORD)
          && !strcmp(selection.preview.text, "Exact native")
          && !browser_engine_selection_render(engine, &selection));
    lxb_dom_node_t *link = test_reader_find_id(
        native_root, "tilefinch-extracted-source");
    ControllerAction action = {0};
    CHECK(link != NULL && browser_engine_focus_node(engine, link)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL);
    lxb_dom_node_t *body = document_body_node(&navigation->page.document);
    size_t value_length = 0u;
    CHECK(document_attribute(
              body, "data-author-click", &value_length) == NULL
          /* Raw restores retained author pixels but intentionally does not
             resurrect the page realm; a reload is required for script. */
          && browser_engine_apply_user_css(engine, "", 0u)
          && navigation->page.runtime == NULL
          && navigation->page.reader_root == native_root);
    outline = browser_engine_page_outline(engine);
    CHECK(outline && outline->count == 2
          && !strcmp(outline->rows[0].text, "Exact native Reader root"));

    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_reader_activation_retires_frame_without_main_runtime(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0u;
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><body><article><h1>Frame retirement article</h1>"
        "<p>This substantial server-rendered article supplies enough useful "
        "prose for the bounded semantic Reader extraction on the device.</p>"
        "<p>The second paragraph preserves a coherent explanation while "
        "the lifecycle test attaches an independently owned child realm.</p>"
        "<p>A third paragraph keeps the article dominant over surrounding "
        "chrome and makes the native presentation independently useful.</p>"
        "<p>Additional detail records the context, implications, and next "
        "steps without relying on author-side application behavior.</p>"
        "<p>The closing paragraph gives the classifier a stable article "
        "shape and completes the bounded test document.</p></article></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://frame-retire.example.test/", page,
                 sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    ReaderDocumentAnalysis analysis = {0};
    CHECK(navigation != NULL && navigation->page.runtime == NULL
          && browser_engine_prepare_reader(engine, &analysis)
          && analysis.kind == READER_PAGE_ARTICLE
          && navigation->page.reader_root != NULL
          && navigation->page.reader_root_handle == 0);
    NavigationFrame *frame = navigation_test_add_frame(navigation);
    CHECK(frame != NULL);
    static const char child[] =
        "<!doctype html><body><p>Independent child realm</p></body>";
    Budget *budget = browser_engine_budget(engine);
    CHECK(document_parse(
              &frame->document, budget, child, sizeof(child) - 1u, 16u));
    frame->runtime = script_runtime_create_deferred(
        &frame->document, budget,
        test_small_realm_bytes(budget, TEST_SMALL_REALM_MARGIN_BYTES), 1000u,
        "https://frame-retire.example.test/child", NULL,
        &frame->script_result);
    frame->loaded = true;
    CHECK(frame->runtime != NULL);
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(site_adapter_reader_css(
              "https://frame-retire.example.test/",
              SITE_ADAPTER_READER_FONT_SANS, 100u,
              css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_apply_user_css(engine, css, strlen(css))
          && browser_engine_activate_reader_view(engine)
          && navigation->page.runtime == NULL
          && navigation->page.frames[0]->runtime == NULL);

    CHECK(browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static lxb_dom_node_t *test_reader_root_node(PocDocument *document)
{
    lxb_dom_node_t *body = document_body_node(document);
    for (lxb_dom_node_t *node = body == NULL ? NULL : body->first_child;
         node != NULL; node = node->next) {
        size_t length = 0;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_attribute(
                   node, "data-tilefinch-reader-root", &length) != NULL) {
            return node;
        }
    }
    return NULL;
}

static lxb_dom_node_t *test_reader_first_image(lxb_dom_node_t *root)
{
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited++ < 2048u;) {
        size_t length = 0;
        const char *name = document_element_name(node, &length);
        if (name != NULL && length == 3u && memcmp(name, "img", 3u) == 0)
            return node;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != root && node->next == NULL)
            node = node->parent;
        if (node == NULL || node == root) break;
        node = node->next;
    }
    return NULL;
}

lxb_dom_node_t *test_reader_find_id(lxb_dom_node_t *root,
                                           const char *wanted)
{
    lxb_dom_node_t *node = root;
    size_t wanted_length = strlen(wanted);
    for (size_t visited = 0; node != NULL && visited++ < 4096u;) {
        size_t length = 0;
        const char *id = document_attribute(node, "id", &length);
        if (id != NULL && length == wanted_length
            && memcmp(id, wanted, length) == 0) return node;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != root && node->next == NULL)
            node = node->parent;
        if (node == NULL || node == root) break;
        node = node->next;
    }
    return NULL;
}

static bool test_reader_drain_images(BrowserEngine *engine)
{
    for (size_t pumps = 0; pumps < 64u; pumps++) {
        NavigationSession *navigation = browser_engine_navigation(engine);
        if (navigation == NULL
            || !navigation_background_resources_pending(navigation)) {
            return navigation != NULL;
        }
        bool changed = false;
        if (!browser_engine_run_idle_work(engine, &changed)) return false;
    }
    return false;
}

static bool test_reader_image_pointer_is_current(
    const ImageResources *images, const ImageResource *image)
{
    if (images == NULL || image == NULL) return false;
    for (size_t i = 0; i < images->count; i++)
        if (image == &images->items[i]) return true;
    return false;
}

static int test_reader_manual_image_aliases(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 0;
    config.resources.enabled = true;
    config.resources.web_fonts_enabled = false;
    config.resources.maximum_images = 8u;
    config.resources.maximum_image_bytes = 128u * 1024u;
    config.resources.maximum_image_file_bytes = 64u * 1024u;
    config.resources.maximum_decoded_image_bytes = 128u * 1024u;
    config.resources.timeout_ms = 1000;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char html[] =
        "<!doctype html><title>Reader image aliases</title>"
        "<style>html,body,main{opacity:0!important;visibility:hidden!important;"
        "transform:translateX(2048px)!important}</style><body>"
        "<article><h1>Reader image aliases</h1>"
        "<p>This long article introduction provides enough semantic text "
        "for a stable extracted reader document on a small device.</p>"
        "<img id=hero src=/hero.svg alt=Hero width=24 height=24>"
        "<p>The middle paragraph surrounds the retained illustration with "
        "ordinary readable prose and a useful descriptive caption.</p>"
        "<img id=tail src=/tail.svg alt=Tail width=24 height=24>"
        "<p>The final paragraph proves the complete article stays present "
        "after the bounded semantic tree is installed.</p>"
        "<p>Reader presentation keeps headings, paragraphs, links, images, "
        "captions, lists, tables, and code in predictable document order.</p>"
        "<p>The retained source page remains available when the user returns "
        "to raw presentation, without rebuilding its authored content.</p>"
        "<p>Small-screen reading benefits from stable margins, useful line "
        "lengths, clear contrast, and illustrations that do not disappear.</p>"
        "<p>This final semantic paragraph deliberately carries enough prose "
        "to qualify the fixture as a dominant long-form article.</p>"
        "</article></body>";
    static const char fixture[] =
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-deferred-document-images";
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(engine != NULL
          && site_adapter_reader_css(
                 "https://deferred-images.test/page",
                 SITE_ADAPTER_READER_FONT_SERIF, 100,
                 css, sizeof(css), adapter, sizeof(adapter))
          && fetch_trace_replay_begin(fixture, error, sizeof(error))
          && browser_engine_commit_html(
                 engine, "https://deferred-images.test/page",
                 html, sizeof(html) - 1u, true)
          && test_reader_drain_images(engine));
    fetch_trace_end();

    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *document_root = lxb_dom_interface_node(
        navigation->page.document.html);
    lxb_dom_node_t *hero = test_reader_find_id(document_root, "hero");
    const ImageResource *hero_image = images_find_node(
        &navigation->page.images, hero);
    size_t before_prepare = navigation->page.images.count;
    ReaderDocumentAnalysis manual = {0};
    CHECK(hero_image != NULL && image_resource_available(hero_image)
          && browser_engine_prepare_reader(engine, &manual));
    /* Alias-table growth may move ImageResources.items; resolve the owner
       again rather than retaining a borrowed entry pointer across prepare. */
    hero_image = images_find_node(&navigation->page.images, hero);
    lxb_dom_node_t *reader_root = test_reader_root_node(
        &navigation->page.document);
    lxb_dom_node_t *reader_image = test_reader_first_image(reader_root);
    const ImageResource *manual_image = images_find_node(
        &navigation->page.images, reader_image);
    if (!(reader_root != NULL && reader_image != NULL
          && manual_image != NULL && image_resource_available(manual_image)
          && image_resource_backing_identity(manual_image)
                 == image_resource_backing_identity(hero_image)
          && !manual_image->owns_pixels && !manual_image->owns_encoded
          && navigation->page.images.count == before_prepare + 2u)) {
        fprintf(stderr,
                "reader-alias manual root=%d clone=%d resource=%d "
                "available=%d same=%d owns=%d/%d count=%zu before=%zu "
                "duplicates=%zu reader=%d high=%d text=%u extracted=%u\n",
                reader_root != NULL, reader_image != NULL,
                manual_image != NULL,
                image_resource_available(manual_image),
                manual_image != NULL && hero_image != NULL
                    && image_resource_backing_identity(manual_image)
                       == image_resource_backing_identity(hero_image),
                manual_image != NULL && manual_image->owns_pixels,
                manual_image != NULL && manual_image->owns_encoded,
                navigation->page.images.count, before_prepare,
                navigation->page.images.stats.duplicate,
                (int) manual.kind, manual.high_confidence,
                manual.visible_text_bytes, manual.extracted_bytes);
    }
    CHECK(reader_root != NULL && reader_image != NULL
          && manual_image != NULL && image_resource_available(manual_image)
          && image_resource_backing_identity(manual_image)
                 == image_resource_backing_identity(hero_image)
          && !manual_image->owns_pixels && !manual_image->owns_encoded
          && navigation->page.images.count == before_prepare + 2u);
    size_t after_prepare = navigation->page.images.count;
    CHECK(browser_engine_prepare_reader(engine, NULL)
          && navigation->page.images.count == after_prepare
          && browser_engine_apply_user_css(engine, css, strlen(css)));
    lxb_dom_node_t *html_node = lxb_dom_interface_node(
        navigation->page.document.html);
    lxb_dom_node_t *body_node = document_body_node(
        &navigation->page.document);
    ComputedStyle html_style = style_for_node(
        &navigation->page.stylesheet, html_node, NULL);
    ComputedStyle body_style = style_for_node(
        &navigation->page.stylesheet, body_node, &html_style);
    ComputedStyle reader_style = style_for_node(
        &navigation->page.stylesheet, reader_root, &body_style);
    CHECK(html_style.opacity == UINT8_MAX
          && !html_style.visibility_hidden && !html_style.has_transform
          && body_style.opacity == UINT8_MAX
          && body_style.visibility_hidden && !body_style.has_transform
          && reader_style.opacity == UINT8_MAX
          && !reader_style.visibility_hidden && !reader_style.has_transform);

    /* Candidate Reader prepares before image loading. Its clone should reach
       the same shared-backing result through ordinary loader deduplication;
       manual preparation above must be visually/resource-equivalent. */
    browser_engine_set_reader_candidate_mode(engine, true);
    CHECK(browser_engine_set_user_css(engine, css, strlen(css))
          && fetch_trace_replay_begin(fixture, error, sizeof(error))
          && browser_engine_commit_html(
                 engine, "https://deferred-images.test/candidate",
                 html, sizeof(html) - 1u, true)
          && test_reader_drain_images(engine));
    fetch_trace_end();
    navigation = browser_engine_navigation(engine);
    document_root = lxb_dom_interface_node(navigation->page.document.html);
    hero = test_reader_find_id(document_root, "hero");
    reader_root = test_reader_root_node(&navigation->page.document);
    reader_image = test_reader_first_image(reader_root);
    hero_image = images_find_node(&navigation->page.images, hero);
    const ImageResource *candidate_image = images_find_node(
        &navigation->page.images, reader_image);
    ReaderDocumentAnalysis candidate = {0};
    CHECK(browser_engine_reader_analysis(engine, &candidate)
          && candidate.prepared && reader_root != NULL
          && hero_image != NULL && candidate_image != NULL
          && image_resource_available(candidate_image)
          && image_resource_backing_identity(candidate_image)
                 == image_resource_backing_identity(hero_image));

    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0
          && budget_active_allocations(budget, NULL) == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_reader_alias_relocation_rebinds_declined_auto_layout(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = true;
    config.resources.web_fonts_enabled = false;
    config.resources.maximum_images = 16u;
    config.resources.maximum_image_bytes = 128u * 1024u;
    config.resources.maximum_image_file_bytes = 64u * 1024u;
    config.resources.maximum_decoded_image_bytes = 128u * 1024u;
    config.resources.timeout_ms = 1000;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);

    char html[16384];
    int prefix = snprintf(
        html, sizeof(html),
        "<!doctype html><title>Declined automatic Reader</title><body><main>"
        "<h2>Declined automatic Reader</h2>"
        "<p>This substantial first paragraph creates a useful manual Reader "
        "candidate without an article element or a page title (h1), so "
        "automatic engagement must conservatively decline it while "
        "retaining the raw display list.</p>");
    CHECK(prefix > 0 && (size_t) prefix < sizeof(html));
    size_t used = (size_t) prefix;
    static const char image[] =
        "<img width=1 height=1 alt='Retained illustration' "
        "src='/hero.svg'>";
    for (size_t i = 0; i < 16u; i++) {
        size_t length = sizeof(image) - 1u;
        CHECK(length < sizeof(html) - used);
        memcpy(html + used, image, length);
        used += length;
    }
    int suffix = snprintf(
        html + used, sizeof(html) - used,
        "<p>This second substantial paragraph surrounds the bounded image "
        "set with ordinary prose and preserves stable raw image commands.</p>"
        "<p>This third substantial paragraph keeps classification deterministic "
        "without granting the high confidence required by automatic Reader.</p>"
        "<p>This fourth substantial paragraph completes the useful long-form "
        "shape and leaves rendering safe after the alias table moves.</p>"
        "<p>This fifth substantial paragraph adds concentrated readable text "
        "without changing the intentionally non-article semantic wrapper.</p>"
        "<p>This final substantial paragraph ensures the main subtree exceeds "
        "the deterministic density threshold while automatic Reader still "
        "declines the lower-confidence structural classification.</p>"
        "</main></body>");
    CHECK(suffix > 0 && (size_t) suffix < sizeof(html) - used);
    used += (size_t) suffix;

    static const char fixture[] =
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-deferred-document-images";
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
          && browser_engine_commit_html(
                 engine, "https://deferred-images.test/relocation",
                 html, used, true)
          && test_reader_drain_images(engine));
    fetch_trace_end();
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.images.count == 16u
          && navigation->page.images.capacity
                 == 16u + NAVIGATION_FRAME_UNASKED);
    TileCache *render = browser_engine_render_shell(engine);
    CHECK(render != NULL && render->owns_visual_layout
          && render->source_layout == &navigation->page.layout
          && render->layout == &render->visual_layout);
    ImageResource *previous_items = navigation->page.images.items;
    size_t image_commands = 0;
    for (size_t i = 0; i < navigation->page.layout.count; i++) {
        const DrawCommand *command = &navigation->page.layout.commands[i];
        if (command->type != DRAW_IMAGE || command->image == NULL) continue;
        CHECK(test_reader_image_pointer_is_current(
            &navigation->page.images, command->image));
        image_commands++;
    }
    CHECK(image_commands >= 16u);
    size_t relayouts_before = navigation->incremental_relayouts;
    ReaderDocumentAnalysis automatic = {0};
    bool prepared = browser_engine_prepare_reader(engine, &automatic);
    if (!(prepared && automatic.kind == READER_PAGE_ARTICLE
          && !automatic.high_confidence
          && navigation->incremental_relayouts == relayouts_before
          && navigation->page.images.items != previous_items
          && navigation->page.images.count == 32u)) {
        fprintf(stderr,
                "reader relocation prepared=%d kind=%d high=%d "
                "relayouts=%zu/%zu moved=%d images=%zu/%zu capacity=%zu "
                "text=%u extracted=%u\n",
                prepared, (int) automatic.kind, automatic.high_confidence,
                navigation->incremental_relayouts, relayouts_before,
                navigation->page.images.items != previous_items,
                navigation->page.images.count, (size_t) 32u,
                navigation->page.images.capacity,
                automatic.visible_text_bytes, automatic.extracted_bytes);
    }
    CHECK(prepared && automatic.kind == READER_PAGE_ARTICLE
          && !automatic.high_confidence
          && navigation->incremental_relayouts == relayouts_before
          && navigation->page.images.items != previous_items
          && navigation->page.images.count == 32u);
    image_commands = 0;
    for (size_t i = 0; i < navigation->page.layout.count; i++) {
        const DrawCommand *command = &navigation->page.layout.commands[i];
        if (command->type != DRAW_IMAGE || command->image == NULL) continue;
        CHECK(test_reader_image_pointer_is_current(
            &navigation->page.images, command->image));
        image_commands++;
    }
    CHECK(image_commands >= 16u);
    size_t visual_image_commands = 0;
    for (size_t i = 0; i < render->visual_layout.count; i++) {
        const DrawCommand *command = &render->visual_layout.commands[i];
        if (command->type != DRAW_IMAGE || command->image == NULL) continue;
        CHECK(test_reader_image_pointer_is_current(
            &navigation->page.images, command->image));
        visual_image_commands++;
    }
    CHECK(visual_image_commands >= 16u
          && browser_engine_render_frame(engine, NULL));

    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static int test_reader_deferred_images_alias_before_relayout(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 4u;
    config.progressive_first_paint = false;
    config.resources.enabled = true;
    config.resources.web_fonts_enabled = false;
    config.resources.maximum_images = 8u;
    config.resources.maximum_image_bytes = 128u * 1024u;
    config.resources.maximum_image_file_bytes = 64u * 1024u;
    config.resources.maximum_decoded_image_bytes = 128u * 1024u;
    config.resources.timeout_ms = 1000;
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char html[] =
        "<!doctype html><title>Deferred Reader illustrations</title><body>"
        "<article><h1>Deferred Reader illustrations</h1>"
        "<img id=hero loading=lazy src='data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==' data-src=/hero.svg alt='Hero illustration' "
        "width=48 height=48>"
        "<img id=tail loading=lazy src=/tail.svg alt='Tail illustration' "
        "width=48 height=48>"
        "<p>This long article introduction provides enough semantic text "
        "for a stable extracted reader document on a small device.</p>"
        "<p>The middle paragraph surrounds the deferred illustrations with "
        "ordinary readable prose and useful descriptive captions.</p>"
        "<p>The final paragraph proves the complete article stays present "
        "after the bounded semantic tree is installed.</p>"
        "<p>Reader presentation keeps headings, paragraphs, links, images, "
        "captions, lists, tables, and code in predictable document order.</p>"
        "<p>The retained source page remains available when the user returns "
        "to raw presentation, without rebuilding its authored content.</p>"
        "<p>Small-screen reading benefits from stable margins, useful line "
        "lengths, clear contrast, and illustrations that do not disappear.</p>"
        "<p>This final semantic paragraph deliberately carries enough prose "
        "to qualify the fixture as a dominant long-form article.</p>"
        "</article></body>";
    static const char fixture[] =
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-deferred-document-images";
    static const char blank[] =
        "<!doctype html><title>Blank</title><body>Blank";
    char css[SITE_ADAPTER_READER_CSS_LIMIT];
    char adapter[32];
    CHECK(engine != NULL
          && site_adapter_reader_css(
                 "https://deferred-images.test/reader",
                 SITE_ADAPTER_READER_FONT_SERIF, 100,
                 css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_commit_html(
                 engine, "https://blank.test/", blank,
                 sizeof(blank) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    uint64_t generation = navigation == NULL ? 0u
        : navigation_begin(navigation);
    CHECK(navigation != NULL
          && fetch_trace_replay_begin(fixture, error, sizeof(error))
          && navigation_commit_static_html(
                 navigation, generation,
                 "https://deferred-images.test/reader",
                 html, sizeof(html) - 1u,
                 config.device.navigation_viewport_width,
                 NULL, NULL, true)
          && browser_engine_refresh_shell(engine));
    lxb_dom_node_t *document_root = lxb_dom_interface_node(
        navigation->page.document.html);
    lxb_dom_node_t *original_image = test_reader_find_id(
        document_root, "hero");
    if (!(navigation != NULL && original_image != NULL
          && navigation->page.images.stats.loaded == 0u
          && navigation->page.deferred_image_count == 2u
          && navigation->page.deferred_image_cursor == 0u)) {
        fprintf(stderr,
                "deferred reader setup navigation=%d original=%d "
                "loaded=%zu images=%zu deferred=%zu cursor=%zu pending=%d\n",
                navigation != NULL, original_image != NULL,
                navigation == NULL ? 0u
                    : navigation->page.images.stats.loaded,
                navigation == NULL ? 0u : navigation->page.images.count,
                navigation == NULL ? 0u
                    : navigation->page.deferred_image_count,
                navigation == NULL ? 0u
                    : navigation->page.deferred_image_cursor,
                navigation != NULL
                    && navigation->page.image_continuation_pending);
    }
    CHECK(navigation != NULL && original_image != NULL
          && navigation->page.images.stats.loaded == 0u
          && navigation->page.deferred_image_count == 2u
          && navigation->page.deferred_image_cursor == 0u);

    ReaderDocumentAnalysis reader = {0};
    CHECK(browser_engine_prepare_reader(engine, &reader)
          && reader.kind == READER_PAGE_ARTICLE
          && browser_engine_apply_user_css(engine, css, strlen(css)));
    lxb_dom_node_t *reader_root = test_reader_root_node(
        &navigation->page.document);
    lxb_dom_node_t *reader_image = test_reader_first_image(reader_root);
    CHECK(reader_root != NULL && reader_image != NULL
          && images_find_node(&navigation->page.images, reader_image) == NULL
          && browser_engine_render_frame(engine, NULL));
    size_t frame_pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(
        engine, &frame_pixels);
    uint64_t placeholder = frame_checksum(frame, frame_pixels);

    size_t visual_changes = 0;
    for (size_t pumps = 0; pumps < 32u; pumps++) {
        bool visual_changed = false;
        bool pending = browser_engine_run_deferred_image_work(
            engine, &visual_changed);
        if (visual_changed) {
            visual_changes++;
            CHECK(browser_engine_render_frame(engine, NULL));
        }
        if (!pending) break;
    }
    fetch_trace_end();

    const ImageResource *original_resource = images_find_node(
        &navigation->page.images, original_image);
    const ImageResource *reader_resource = images_find_node(
        &navigation->page.images, reader_image);
    size_t reader_paints = 0;
    for (size_t i = 0; i < navigation->page.layout.count; i++) {
        const DrawCommand *command = &navigation->page.layout.commands[i];
        if (command->type == DRAW_IMAGE
            && command->image == reader_resource
            && command->width > 0 && command->height > 0) {
            reader_paints++;
        }
    }
    frame = browser_engine_framebuffer(engine, &frame_pixels);
    uint64_t painted = frame_checksum(frame, frame_pixels);
    CHECK(visual_changes != 0u
          && navigation->page.images.stats.loaded == 2u
          && original_resource != NULL && reader_resource != NULL
          && image_resource_available(original_resource)
          && image_resource_available(reader_resource)
          && image_resource_backing_identity(reader_resource)
                 == image_resource_backing_identity(original_resource)
          && !reader_resource->owns_pixels
          && !reader_resource->owns_encoded
          && reader_paints != 0u
          && painted != placeholder);

    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL && browser_engine_shutdown(engine)
          && budget->current == 0u
          && budget_active_allocations(budget, NULL) == 0u);
    browser_engine_destroy(engine);
    return 0;
}

static const char *test_youtube_preferred_language(void *opaque)
{
    (void) opaque;
    return "fr";
}

static TilefinchDateFormat test_youtube_date_format_value;

static TilefinchDateFormat test_youtube_preferred_date_format(void *opaque)
{
    (void) opaque;
    return test_youtube_date_format_value;
}

static bool test_youtube_watch_metadata_case(
    Budget *budget, const char *initial_data, const char *machine_date, const char *count,
    const char *expected_date, const char *expected_views,
    const char *forbidden)
{
    char source[4096];
    int length = snprintf(
        source, sizeof(source),
        "<script>var ytInitialData = '%s';</script>"
        "<script>var ytInitialPlayerResponse={"
        "\"videoDetails\":{\"videoId\":\"TFTEST00001\","
        "\"title\":\"Fixture video\",\"author\":\"Fixture channel\","
        "\"lengthSeconds\":\"19\",\"viewCount\":\"%s\"},"
        "\"microformat\":{\"playerMicroformatRenderer\":{"
        "\"publishDate\":\"%s\"}}};</script>",
        initial_data, count, machine_date);
    if (length <= 0 || (size_t) length >= sizeof(source)) return false;
    YoutubeLiteDocument document = {0};
    char error[256] = {0};
    bool built = youtube_lite_build_document(
        budget, "https://www.youtube.com/watch?v=TFTEST00001",
        source, (size_t) length, &document, error, sizeof(error));
    bool matched = built
        && strstr(document.html, expected_date) != NULL
        && (expected_views == NULL
            || strstr(document.html, expected_views) != NULL)
        && (forbidden == NULL || strstr(document.html, forbidden) == NULL);
    youtube_lite_document_destroy(&document);
    return matched;
}

/* JSON escapes in provider data become valid UTF-8: a surrogate pair joins,
   and a lone low surrogate (which has no UTF-8 form) shows as U+FFFD rather
   than as invalid bytes. */
static int test_youtube_lite_escaped_title_is_valid_utf8(void)
{
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    static const char source[] =
        "<script>var ytInitialPlayerResponse={"
        "\"videoDetails\":{\"videoId\":\"TFTEST00001\","
        "\"title\":\"Lone\\udc00 pair\\ud83d\\ude00 end\","
        "\"author\":\"Fixture channel\","
        "\"lengthSeconds\":\"19\",\"viewCount\":\"23\"}};</script>";
    YoutubeLiteDocument document = {0};
    char error[256] = {0};
    bool built = youtube_lite_build_document(
        &budget, "https://www.youtube.com/watch?v=TFTEST00001",
        source, sizeof(source) - 1, &document, error, sizeof(error));
    if (!built) fprintf(stderr, "lite escape build: %s\n", error);
    CHECK(built);
    CHECK(strstr(document.html,
                 "Lone\xef\xbf\xbd pair\xf0\x9f\x98\x80 end") != NULL);
    CHECK(strstr(document.html, "\xf0\x8d") == NULL);
    youtube_lite_document_destroy(&document);
    return 0;
}

static int test_youtube_localized_watch_metadata(void)
{
    static const char english[] =
        "{\"videoDescriptionHeaderRenderer\":{"
        "\"views\":{\"runs\":[{\"text\":\"23 views\"}]},"
        "\"publishDate\":{\"runs\":[{\"text\":\"Nov 10, \"},"
        "{\"text\":\"2014\"}]}}}";
    static const char japanese[] =
        "{\"videoDescriptionHeaderRenderer\":{"
        "\"views\":{\"runs\":[{\"text\":\"23\xe5\x9b\x9e\xe8\xa6\x96\xe8\x81\xb4\"}]},"
        "\"publishDate\":{\"runs\":[{\"text\":\"2014/11/10\"}]}}}";
    Budget budget;
    budget_init(&budget, 4u * MIB);
    TilefinchPlatformServices services = {
        .preferred_date_format = test_youtube_preferred_date_format
    };
    tilefinch_platform_set_services(&services);
    test_youtube_date_format_value = TILEFINCH_DATE_FORMAT_YEAR_MONTH_DAY;
    CHECK(test_youtube_watch_metadata_case(
              &budget, english, "2014-11-10T06:05:55-08:00", "99999",
              "23 views &middot; Nov 10, 2014", "23 views", "23 views views")
          && test_youtube_watch_metadata_case(
              &budget, japanese, "2014-11-10T06:05:55-08:00", "99999",
              " &middot; 2014/11/10", "23\xe5\x9b\x9e\xe8\xa6\x96\xe8\x81\xb4", "23 views"));
    static const struct {
        TilefinchDateFormat format;
        const char *expected;
    } numeric[] = {
        {TILEFINCH_DATE_FORMAT_YEAR_MONTH_DAY, "23 views &middot; 2005/04/23"},
        {TILEFINCH_DATE_FORMAT_MONTH_DAY_YEAR, "23 views &middot; 04/23/2005"},
        {TILEFINCH_DATE_FORMAT_DAY_MONTH_YEAR, "23 views &middot; 23/04/2005"}
    };
    for (size_t i = 0; i < sizeof(numeric) / sizeof(numeric[0]); i++) {
        test_youtube_date_format_value = numeric[i].format;
        CHECK(test_youtube_watch_metadata_case(
            &budget, "{}", "2005-04-23", "23", numeric[i].expected,
            "23 views", "23 views views"));
    }
    CHECK(test_youtube_watch_metadata_case(
        &budget, "{}", "not-a-date", "23", "23 views &middot; not-a-date",
        "23 views", "23 views views"));
    CHECK(test_youtube_watch_metadata_case(
        &budget, "{}", "2024-02-29", "1", "1 view &middot; 29/02/2024", NULL, "1 views"));
    CHECK(test_youtube_watch_metadata_case(
        &budget, "{}", "2023-02-29", "1000", "1K views &middot; 2023-02-29", NULL, NULL));
    CHECK(test_youtube_watch_metadata_case(
        &budget, "{}", "2024-02-09", "5123456789", "5.1B views &middot; 09/02/2024", NULL, NULL));
    tilefinch_platform_set_services(NULL);
    CHECK(budget.current == 0 && budget.external_reserved == 0);
    return 0;
}

static int test_youtube_cooperative_build_convergence(void)
{
    static const char url[] =
        "https://www.youtube.com/watch?v=TFTEST00001"
        "&tilefinch_view=comments";
    static const char fixture[] =
        TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-site-adapter-youtube";
    char primary_path[1024];
    char supplemental_path[1024];
    snprintf(primary_path, sizeof(primary_path), "%s/0000.body", fixture);
    snprintf(
        supplemental_path, sizeof(supplemental_path),
        "%s/0001.body", fixture);
    size_t primary_length = 0, supplemental_length = 0;
    char *primary = read_test_file(primary_path, &primary_length);
    char *supplemental =
        read_test_file(supplemental_path, &supplemental_length);
    CHECK(primary != NULL && supplemental != NULL);

    Budget budget;
    budget_init(&budget, 16u * MIB);
    BrowserSession session;
    char error[256] = {0};
    YoutubeLiteDocument expected = {0}, actual = {0};
    YoutubeLiteResolverIdentity resolver_identity = {0};
    char cookie_header[256] = {0};
    TilefinchPlatformServices services = {
        .preferred_language = test_youtube_preferred_language,
        .preferred_date_format = test_youtube_preferred_date_format
    };
    test_youtube_date_format_value =
        TILEFINCH_DATE_FORMAT_YEAR_MONTH_DAY;
    tilefinch_platform_set_services(&services);
    CHECK(browser_session_init(&session, &budget, 512u * 1024u)
          && youtube_lite_build_document_with_comments(
              &budget, url, primary, primary_length,
              supplemental, supplemental_length,
              &expected, error, sizeof(error))
          && fetch_trace_replay_begin(fixture, error, sizeof(error))
          && youtube_lite_load(
              &budget, &session, url, 1u * MIB, 1000,
              &actual, error, sizeof(error))
          && youtube_lite_resolver_identity_get(
              &session, &resolver_identity)
          && resolver_identity.api_key[0] != '\0'
          && resolver_identity.visitor[0] != '\0'
          && browser_session_cookie_header(
              &session, "https://m.youtube.com/", cookie_header,
              sizeof(cookie_header))
          /* English UI overrides the French device preference; localized
             metadata actually supplied by the service still wins. */
          && strstr(cookie_header, "PREF=hl=en&tz=UTC") != NULL
          && actual.html_length == expected.html_length
          && actual.result_count == expected.result_count
          && actual.route == expected.route
          && strstr(actual.html, "1 234 vues &middot; 23 avr. 2005") != NULL
          && strstr(actual.html, "1 234 vues") != NULL
          && strstr(actual.html, "1 234 vues views") == NULL
          && memcmp(
              actual.html, expected.html, expected.html_length) == 0);
    fetch_trace_end();
    tilefinch_platform_set_services(NULL);
    youtube_lite_document_destroy(&actual);
    youtube_lite_document_destroy(&expected);
    browser_session_destroy(&session);
    free(supplemental);
    free(primary);
    CHECK(budget.current == 0 && budget.external_reserved == 0);
    return 0;
}

static int test_youtube_home_topics_are_lazy(void)
{
    CHECK(site_adapter_quiet_ready("https://m.youtube.com/")
        && site_adapter_quiet_ready("https://www.youtube.com/results?search_query=fixture")
        && !site_adapter_quiet_ready("https://example.test/")
        && !site_adapter_quiet_ready(NULL));
    CHECK(!site_adapter_navigation_requires_network("GET", "https://m.youtube.com/")
          && !site_adapter_navigation_requires_network("GET", "https://www.youtube.com/feed/subscriptions")
          && site_adapter_navigation_requires_network("POST", "https://www.youtube.com/")
          && site_adapter_navigation_requires_network("GET", "https://www.youtube.com/?tilefinch_topics=1")
          && site_adapter_navigation_requires_network("GET", "https://www.youtube.com/signin?token=synthetic")
          && site_adapter_navigation_requires_network("GET", "https://www.youtube.com/results?search_query=fixture")
          && site_adapter_navigation_requires_network("GET", "https://www.youtube.com/watch?v=TFTEST00001"));
    static const char fixture[] = TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-youtube-home-topics";
    char body_path[1024], pure_error[128] = {0};
    snprintf(body_path, sizeof(body_path), "%s/0000.body", fixture);
    size_t body_length = 0;
    char *body = read_test_file(body_path, &body_length);
    Budget pure_budget;
    budget_init(&pure_budget, 4u * MIB);
    YoutubeLiteDocument pure = {0};
    CHECK(body != NULL && youtube_lite_build_document(&pure_budget,
        "https://www.youtube.com/?tilefinch_topics=1", body, body_length,
        &pure, pure_error, sizeof(pure_error)) && pure.result_count == 2
        && strstr(pure.html, "Watch YouTube on this device") == NULL);
    char *incumbent = pure.html;
    budget_inject_failure_after(&pure_budget, 0);
    CHECK(!youtube_lite_home_set_search_value(&pure, "query", 5)
        && pure.html == incumbent);
    budget_clear_failure_injection(&pure_budget);
    CHECK(!youtube_lite_home_set_search_value(&pure, "a\0b", 3)
        && pure.html == incumbent);
    CHECK(youtube_lite_home_set_search_value(&pure, "<&\"", 3)
        && strstr(pure.html, "value=\"&lt;&amp;&quot;\"") != NULL);
    youtube_lite_document_destroy(&pure);
    free(body);
    CHECK(pure_budget.current == 0);
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 8;
    config.resources.web_fonts_enabled = false;
    char error[256] = {0};
    for (unsigned lane = 0; lane < 4; lane++) {
        bool enabled = lane != 0;
        bool refuse = lane == 2;
        CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && browser_engine_set_youtube_topics(engine, enabled != 0)
            && browser_engine_load_url(engine, "https://www.youtube.com/", true)
            && browser_engine_render_frame(engine, NULL));
        NavigationSession *navigation = browser_engine_navigation(engine);
        /* Signed out, Home is the header and its search box. */
        CHECK(strstr(document_body_text(&navigation->page.document),
            "Watch YouTube on this device") == NULL);
        CHECK(navigation->page.layout.control_count != 0);
        size_t base_links = navigation->page.layout.link_count;
        CHECK(document_control_value_set(&navigation->page.document,
            navigation->page.layout.controls[0].node, "still <&\"ing", 12));
        CHECK(controller_restore_focus_node(browser_engine_controller(engine),
            navigation->page.layout.controls[0].node));
        if (refuse) browser_engine_test_refuse_next_render_shell_init();
        size_t history = navigation->history_count;
        uint64_t generation = navigation->generation;
        bool changed = false;
        if (enabled) {
            bool visual = false;
            (void) browser_engine_run_idle_work(engine, &visual);
            /* Reapplying a preference must not replace/leak a live job. */
            CHECK(browser_engine_set_youtube_topics(engine, true));
        }
        if (lane == 3) {
            CHECK(browser_engine_youtube_feed_state(engine) == BROWSER_YOUTUBE_FEED_LOADING);
            CHECK(browser_engine_set_youtube_topics(engine, false));
            FetchTraceReplayStats cancelled, after;
            CHECK(fetch_trace_replay_stats(&cancelled));
            for (unsigned turn = 0; turn < 8; turn++) {
                bool visual = false;
                (void) browser_engine_run_idle_work(engine, &visual);
            }
            CHECK(!browser_engine_youtube_topics(engine)
                && navigation->page.layout.link_count == base_links
                && fetch_trace_replay_stats(&after)
                && after.request_count == cancelled.request_count);
            /* The strict trace has one response occurrence, already claimed
               by the cancelled request. Replay it for the new request. */
            fetch_trace_end();
            CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
            CHECK(browser_engine_set_youtube_topics(engine, true));
        }
        for (unsigned turn = 0; turn < 256; turn++) {
            bool visual = false;
            (void) browser_engine_run_idle_work(engine, &visual);
            changed |= visual;
            if (navigation->page.layout.link_count > base_links) break;
        }
        size_t value_length;
        const char *value = document_control_value(
            navigation->page.layout.controls[0].node, &value_length);
        if (value == NULL) value = document_attribute(
            navigation->page.layout.controls[0].node, "value", &value_length);
        CHECK(value != NULL && value_length == 12
            && memcmp(value, "still <&\"ing", 12) == 0
            && navigation->history_count == history
            && navigation->generation == generation
            && controller_focused_node(browser_engine_controller(engine))
               == navigation->page.layout.controls[0].node);
        if (enabled && !refuse) {
            CHECK(changed && navigation->page.layout.link_count == base_links + 2);
            CHECK(strstr(document_body_text(&navigation->page.document),
                "Watch YouTube on this device") == NULL);
            CHECK(strstr(navigation->page.layout.links[base_links].url, "UCfixturemusic") != NULL);
            bool painted_value = false;
            for (size_t at = 0; at < navigation->page.layout.count; at++) {
                const DrawCommand *command = &navigation->page.layout.commands[at];
                if (command->type == DRAW_TEXT && command->text != NULL
                    && command->text_length == 12
                    && memcmp(command->text, "still <&\"ing", 12) == 0)
                    painted_value = true;
            }
            CHECK(painted_value);
        } else CHECK(navigation->page.layout.link_count == base_links);
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
        fetch_trace_end();
    }
    return 0;
}

/* The settings failure policy (psp_ui_settings.h) against a real engine:
   both halves take an accepted value, and a refusal by either leaves the
   engine and the profile agreeing. A shut-down engine is the engine's own
   refusal of the YouTube and Night mode setters. */
static int test_settings_failure_policy_with_engine(void)
{
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 8;
    config.resources.web_fonts_enabled = false;
    char error[256] = {0};
    TilefinchView *view = tilefinch_device_create(&config, error, sizeof(error));
    BrowserEngine *engine = tilefinch_view_engine(view);
    CHECK(engine != NULL);
    Budget budget;
    budget_init(&budget, 256u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    static PspUiState ui;
    memset(&ui, 0, sizeof(ui));

    /* Website fonts: a profile that refuses must not leave the engine on
       the new mode. Only a missing profile refuses a valid mode. */
    CHECK(browser_engine_set_web_font_mode(engine, WEB_FONTS_ON));
    CHECK(psp_web_font_setting_apply(NULL, view, &ui, WEB_FONTS_OFF)
          == PSP_SETTING_PROFILE_REFUSED);
    CHECK(browser_engine_config(engine)->resources.web_font_mode == WEB_FONTS_ON);
    CHECK(tilefinch_settings_set_web_font_mode(profile, WEB_FONTS_ON));
    CHECK(psp_web_font_setting_apply(profile, view, &ui, WEB_FONTS_OFF)
          == PSP_SETTING_APPLIED);
    CHECK(browser_engine_config(engine)->resources.web_font_mode == WEB_FONTS_OFF
          && tilefinch_settings_web_font_mode(profile) == WEB_FONTS_OFF
          && ui.web_font_mode == WEB_FONTS_OFF
          && strcmp(ui.status, "WEBSITE FONTS OFF") == 0);

    static const PspUiSettingId engine_rows[] = {
        PSP_UI_SETTING_YOUTUBE_TOPICS, PSP_UI_SETTING_YOUTUBE_COMPACT_RESULTS,
        PSP_UI_SETTING_YOUTUBE_SYSTEM_LANGUAGE
    };
    for (size_t row = 0; row < sizeof(engine_rows) / sizeof(*engine_rows); row++) {
        const PspBoolSetting *setting = psp_bool_setting_find(engine_rows[row]);
        CHECK(setting != NULL && setting->engine_set != NULL);
        bool wanted = !setting->profile_get(profile);
        CHECK(psp_bool_setting_apply(setting, profile, view, &ui, wanted)
              == PSP_SETTING_APPLIED);
        CHECK(setting->profile_get(profile) == wanted
              && strcmp(ui.status, wanted ? setting->on_status
                                          : setting->off_status) == 0);
    }
    ui.color_mode = BROWSER_COLOR_MODE_DARK;
    ui.page_dark = true;
    CHECK(psp_color_mode_setting_apply(
              profile, view, &ui, BROWSER_COLOR_MODE_DARK, false)
          == PSP_SETTING_APPLIED);
    CHECK(tilefinch_settings_color_mode(profile) == BROWSER_COLOR_MODE_DARK
          && ui.color_mode == BROWSER_COLOR_MODE_DARK && ui.page_dark
          && strcmp(ui.status, "NIGHT MODE DARK") == 0);

    CHECK(browser_engine_shutdown(engine));
    for (size_t row = 0; row < sizeof(engine_rows) / sizeof(*engine_rows); row++) {
        const PspBoolSetting *setting = psp_bool_setting_find(engine_rows[row]);
        bool before = setting->profile_get(profile);
        setting->ui_set(&ui, !before);
        CHECK(psp_bool_setting_apply(setting, profile, view, &ui, !before)
              == PSP_SETTING_ENGINE_REFUSED);
        CHECK(setting->profile_get(profile) == before
              && strcmp(ui.status, before ? setting->on_status
                                          : setting->off_status) == 0);
        static PspUiState expected;
        expected = ui;
        setting->ui_set(&expected, before);
        CHECK(memcmp(&expected, &ui, sizeof(ui)) == 0);
    }
    ui.color_mode = BROWSER_COLOR_MODE_LIGHT;
    ui.page_dark = false;
    CHECK(psp_color_mode_setting_apply(
              profile, view, &ui, BROWSER_COLOR_MODE_LIGHT, true)
          == PSP_SETTING_ENGINE_REFUSED);
    CHECK(tilefinch_settings_color_mode(profile) == BROWSER_COLOR_MODE_DARK
          && ui.color_mode == BROWSER_COLOR_MODE_DARK && ui.page_dark
          && strcmp(ui.status, "NIGHT MODE DARK") == 0);
    CHECK(tilefinch_view_destroy(view));
    browser_profile_destroy(profile);
    CHECK(budget.current == 0u);
    return 0;
}

/* Boot, Night mode's clock refresh and the site JavaScript switch against a
   live engine: accepted values reach it, and once it is shut down (its own
   refusal) the profile and the chrome take the values it kept. */
static int test_settings_boot_and_refresh_with_engine(void)
{
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 8;
    config.resources.web_fonts_enabled = false;
    char error[256] = {0};
    TilefinchView *view = tilefinch_device_create(&config, error, sizeof(error));
    BrowserEngine *engine = tilefinch_view_engine(view);
    CHECK(engine != NULL);
    Budget budget;
    budget_init(&budget, 256u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    static PspUiState ui;

    /* Accepted at boot: the engine takes the profile's values. */
    CHECK(tilefinch_settings_set_web_font_mode(profile, WEB_FONTS_OFF));
    CHECK(psp_web_font_setting_boot(profile, view) == PSP_SETTING_APPLIED);
    CHECK(browser_engine_config(engine)->resources.web_font_mode == WEB_FONTS_OFF);
    /* A new engine shows compact results and channel banners. */
    CHECK(browser_engine_youtube_compact_results(engine)
          && browser_engine_youtube_channel_banners(engine));
    tilefinch_settings_set_youtube_compact_results(profile, true);
    tilefinch_settings_set_youtube_topics(profile, false);
    tilefinch_settings_set_youtube_channel_banners(profile, false);
    tilefinch_settings_set_color_mode(profile, BROWSER_COLOR_MODE_DARK);
    memset(&ui, 0, sizeof(ui));
    psp_app_ui_sync_from_profile(&ui, profile);
    ui.page_dark = true;
    CHECK(psp_engine_settings_boot(profile, view, &ui) == 0u);
    CHECK(browser_engine_forced_dark(engine)
          && browser_engine_youtube_compact_results(engine)
          && !browser_engine_youtube_topics(engine)
          && !browser_engine_youtube_channel_banners(engine)
          && !ui.youtube_channel_banners
          && ui.page_dark && ui.status[0] == '\0');
    tilefinch_settings_set_youtube_channel_switching(profile, true);
    tilefinch_settings_set_youtube_system_language(profile, true);
    psp_app_ui_sync_from_profile(&ui, profile);
    CHECK(psp_engine_settings_boot(profile, view, &ui) == 0u
          && ui.youtube_system_language && browser_engine_session(engine)->provider_system_language
          && browser_engine_youtube_channel_switching(engine)
          && ui.youtube_channel_switching);

    /* The clock refresh: an accepted change repaints. */
    ui.page_dark = false;
    CHECK(psp_color_mode_refresh_apply(view, &ui, true));
    CHECK(!browser_engine_forced_dark(engine) && !ui.page_dark);
    ui.page_dark = true;
    CHECK(psp_color_mode_refresh_apply(view, &ui, false));
    CHECK(browser_engine_forced_dark(engine));

    /* Site JavaScript: a change both halves take. */
    snprintf(ui.url, sizeof(ui.url), "%s", "https://example.com/");
    ui.site_javascript_enabled = false;
    CHECK(psp_site_javascript_setting_apply(profile, view, &ui, false)
          == PSP_SETTING_APPLIED);
    CHECK(!tilefinch_settings_site_javascript_enabled(profile, ui.url)
          && !browser_engine_config(engine)->javascript.enabled);
    /* During a load: a value already in effect leaves the load running
       (it used to be cancelled first and then nothing reloaded), and a
       change cancels it, since the engine takes no policy mid-load, and
       the caller reloads. */
    CHECK(browser_engine_begin_navigation_url(
              engine, "https://example.com/next", 64u * 1024u, 1000, true)
          && browser_engine_navigation_pending(engine));
    CHECK(psp_site_javascript_setting_apply(profile, view, &ui, false)
          == PSP_SETTING_UNCHANGED);
    CHECK(browser_engine_navigation_pending(engine));
    CHECK(psp_site_javascript_setting_apply(profile, view, &ui, true)
          == PSP_SETTING_APPLIED);
    CHECK(!browser_engine_navigation_pending(engine)
          && tilefinch_settings_site_javascript_enabled(profile, ui.url)
          && browser_engine_config(engine)->javascript.enabled);

    /* Shut down, the engine refuses and keeps dark, compact and no topics.
       A profile asking for the opposite is brought back to them. */
    CHECK(browser_engine_shutdown(engine));
    tilefinch_settings_set_youtube_compact_results(profile, false);
    tilefinch_settings_set_youtube_topics(profile, true);
    tilefinch_settings_set_youtube_channel_switching(profile, true);
    tilefinch_settings_set_color_mode(profile, BROWSER_COLOR_MODE_LIGHT);
    memset(&ui, 0, sizeof(ui));
    psp_app_ui_sync_from_profile(&ui, profile);
    ui.page_dark = false;
    size_t count;
    const PspBoolSetting *settings = psp_bool_settings(&count);
    unsigned refusals = 1u;
    for (size_t i = 0; i < count; i++) refusals += settings[i].engine_set != NULL;
    CHECK(psp_engine_settings_boot(profile, view, &ui) == refusals);
    CHECK(tilefinch_settings_youtube_compact_results(profile)
          && !tilefinch_settings_youtube_topics(profile)
          && ui.youtube_compact_results && !ui.youtube_topics
          && !tilefinch_settings_youtube_channel_switching(profile)
          && !ui.youtube_channel_switching
          && tilefinch_settings_color_mode(profile) == BROWSER_COLOR_MODE_DARK
          && ui.color_mode == BROWSER_COLOR_MODE_DARK && ui.page_dark
          && ui.status[0] == '\0');
    /* The refresh's refusal keeps the dark page the engine still paints. */
    ui.page_dark = false;
    CHECK(!psp_color_mode_refresh_apply(view, &ui, true) && ui.page_dark);
    CHECK(tilefinch_view_destroy(view));
    browser_profile_destroy(profile);
    CHECK(budget.current == 0u);
    return 0;
}

/* A response whose body carries no initial-data marker (consent
   interstitial, error page, size-truncated capture) leaves the decode with
   nothing to hand forward.  The phase machine never consults timeout_ms, so
   if PREPARE can route such a job back to DECODE the pair spins forever and
   the synchronous entry point never returns.  Bound the pumps and require a
   terminal status; which terminal status the marker-less body reaches is the
   builder's business, only non-termination is the defect. */
static bool youtube_notice_is_single_run(const LayoutDocument *layout,
                                         const char *id, const char *label)
{
    for (size_t i = 0; i < layout->node_box_count; i++) {
        const LayoutNodeBox *box = &layout->node_boxes[i];
        size_t length = 0;
        const char *name = document_attribute(box->node, "id", &length);
        if (name == NULL || strlen(id) != length || memcmp(name, id, length) != 0) continue;
        size_t painted = 0;
        for (size_t at = box->command_start; at < box->command_end && at < layout->count; at++) {
            const DrawCommand *command = &layout->commands[at];
            if (command->type != DRAW_TEXT || command->text_length == 0) continue;
            if (command->text_length != strlen(label)
                || memcmp(command->text, label, command->text_length) != 0) return false;
            painted++;
        }
        return painted == (*label ? 1u : 0u);
    }
    return false;
}

static bool youtube_header_baselines_match(BrowserEngine *engine)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    int baseline = -1;
    size_t count = 0;
    for (size_t i = 0; i < layout->node_box_count; i++) {
        size_t length = 0;
        const char *name = document_attribute(layout->node_boxes[i].node, "class", &length);
        if (name == NULL || !((length == 5 && memcmp(name,"brand",5) == 0)
            || (length == 7 && memcmp(name,"account",7) == 0))) continue;
        const LayoutNodeBox *box = &layout->node_boxes[i];
        for (size_t at=box->command_start;at<box->command_end && at<layout->count;at++) {
            const DrawCommand *command=&layout->commands[at];
            if(command->type != DRAW_TEXT || command->text_length == 0) continue;
            const FontFace *face=font_context_face_at_weight(browser_engine_fonts(engine),NULL,
                draw_command_font_family(command),draw_command_font_italic(command),
                draw_uses_bold_face(command),draw_command_font_weight(command));
            int current=command->y+font_line_baseline_at_size(face,
                draw_command_text_font_size_fixed(command),command->height);
            if(baseline>=0 && abs(baseline-current)>1)return false;
            baseline=current;count++;break;
        }
    }
    /* YouTube, Account and Subscriptions; Sign out is in the panel. */
    return count == 3u;
}

static bool youtube_picker_activate(BrowserEngine *engine, const char *id,
                                    ControllerAction *action)
{
    PocDocument *document = &browser_engine_navigation(engine)->page.document;
    lxb_dom_node_t *node = test_reader_find_id(lxb_dom_interface_node(document->html), id);
    return node != NULL && browser_engine_focus_node(engine, node)
        && browser_engine_activate(engine, action);
}

static int test_youtube_channel_picker(void)
{
    static const char bootstrap[] = "<script>ytcfg.set({"
        "\"INNERTUBE_API_KEY\":\"fixture-key\",\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\","
        "\"INNERTUBE_CLIENT_NAME\":\"MWEB\",\"VISITOR_DATA\":\"fixture-visitor\","
        "\"SESSION_INDEX\":2,\"DATASYNC_ID\":\"222||999\",\"LOGGED_IN\":true});</script>";
    static const char list_url[] = "https://m.youtube.com/youtubei/v1/account/accounts_list"
        "?key=fixture-key&prettyPrint=false";
    static const char browse[] = "https://m.youtube.com/youtubei/v1/browse"
        "?key=fixture-key&prettyPrint=false";
#define PICKER_RESPONSE "{\"responseContext\":{\"mainAppWebResponseContext\":{\"loggedOut\":false}},\"items\":["
#define PICKER_ORIGIN_ROW(origin, name, user, page, selected, disabled) \
    "{\"accountItem\":{\"accountName\":{\"simpleText\":\"" name "\"}," \
    "\"channelHandle\":{\"simpleText\":\"@test-" page "\"},\"isSelected\":" selected \
    ",\"isDisabled\":" disabled ",\"serviceEndpoint\":{\"selectActiveIdentityEndpoint\":{\"supportedTokens\":[" \
    "{\"accountSigninToken\":{\"signinUrl\":\"" origin "/signin?authuser=" user "&pageid=" page "\"}}]}}}}"
#define PICKER_ROW(name, user, page, selected, disabled) \
    PICKER_ORIGIN_ROW("", name, user, page, selected, disabled)
    static const char mobile[] = PICKER_RESPONSE
        PICKER_ROW("First channel", "2", "111", "false", "false") ","
        PICKER_ORIGIN_ROW("https://m.youtube.com", "Default channel", "2", "222", "true", "false") ","
        PICKER_ORIGIN_ROW("https://m.youtube.com:444", "Other port", "2", "987", "true", "false") ","
        PICKER_ORIGIN_ROW("https://m.youtube.com.example.org", "Other site", "2", "988", "true", "false") ","
        PICKER_ORIGIN_ROW("http://m.youtube.com", "Insecure", "2", "989", "true", "false") ","
        PICKER_ORIGIN_ROW("https://www.youtube.com", "Third <channel>", "2", "333", "false", "false") "]}";
    static const char full_request[] =
        "{\"context\":{\"client\":{\"clientName\":\"MWEB\",\"clientVersion\":\"fixture-version\","
        "\"hl\":\"en\",\"gl\":\"US\",\"visitorData\":\"fixture-visitor\"},"
        "\"user\":{\"onBehalfOfUser\":\"222\"}},"
        "\"requestType\":\"ACCOUNTS_LIST_REQUEST_TYPE_CHANNEL_SWITCHER\","
        "\"callCircumstance\":\"SWITCHING_USERS_FULL\"}";
    static const char ambiguous[] = PICKER_RESPONSE
        PICKER_ROW("First channel", "2", "111", "true", "false") ","
        PICKER_ROW("Default channel", "2", "222", "true", "false") "]}";
    static const char before[] = ")]}'\n{\"code\":\"SUCCESS\",\"data\":" PICKER_RESPONSE
        PICKER_ROW("First channel", "2", "111", "false", "false") ","
        PICKER_ROW("Default channel", "2", "222", "true", "false") ","
        PICKER_ROW("Third <channel>", "2", "333", "false", "false") ","
        PICKER_ROW("Other login", "9", "444", "true", "false") ","
        PICKER_ROW("Disabled channel", "2", "555", "false", "true") "]}}";
    static const char after[] = PICKER_RESPONSE
        PICKER_ROW("Default channel", "2", "222", "false", "false") ","
        PICKER_ROW("Third <channel>", "2", "333", "true", "false") "]}";
#undef PICKER_ROW
#undef PICKER_ORIGIN_ROW
#undef PICKER_RESPONSE
    static const char playlist[] = "{\"contents\":[{\"playlistVideoRenderer\":{"
        "\"videoId\":\"TFTEST00001\",\"title\":{\"simpleText\":\"Scoped Watch Later\"}}}]}";
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 8u;
    config.resources.web_fonts_enabled = false;
    for (unsigned lane = 0; lane < 9; lane++) {
        char directory[128], error[256] = "";
        GoogleIdentityRecord records[] = {
            {"https://m.youtube.com/", NULL, 200, "text/html", bootstrap, false, NULL},
            {list_url, NULL, 200, "application/json", lane == 6 ? mobile : before, false, "POST",
             .request_body = lane == 7 ? full_request : NULL},
            {list_url, NULL, 200, "application/json", lane == 1 ? before : after, false, "POST"},
            {browse, NULL, 200, "application/json", playlist, false, "POST"},
        };
        if (lane == 8) {
            /* An indeterminate active channel must not be guessed. Retry
               should refresh bootstrap facts rather than repeat a stale POST. */
            records[2] = records[0];
            records[3] = records[1];
            records[1].body = ambiguous;
        }
        size_t count = sizeof(records) / sizeof(records[0]);
        CHECK(write_google_identity_replay(directory, records, count)
              && fetch_trace_replay_begin(directory, error, sizeof(error)));
        TilefinchTestFaults *faults = tilefinch_test_faults();
        faults->provider_header_prefix = "\nX-Goog-PageId: ";
        faults->replayed_request_count = 0u;
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL);
        BrowserSession *session = browser_engine_session(engine);
        CHECK(!browser_engine_youtube_channel_switching(engine));
        if (lane != 4) CHECK(browser_engine_set_youtube_channel_switching(engine, true));
        CHECK(browser_session_cookie_set_http(session, "https://m.youtube.com/",
            "SAPISID=mock-session; Secure; HttpOnly; Path=/"));
        CHECK(browser_engine_load_url(engine, "https://www.youtube.com/", true)
              && browser_engine_render_frame(engine, NULL));
        ControllerAction action = {0};
        CHECK(youtube_picker_activate(engine, "yt-account-action", &action)
              && browser_engine_render_frame(engine, NULL)
              && youtube_picker_activate(engine, "yt-channel-picker-open", &action)
              && strcmp(action.url, lane == 4
                    ? YOUTUBE_LITE_ACCOUNT_CHOOSER_URL : YOUTUBE_LITE_CHANNELS_URL) == 0);
        if (lane == 4) {
            CHECK(browser_engine_load_url(engine, YOUTUBE_LITE_CHANNELS_URL "&pick=1.2", true)
                  && session->provider_channel.login == 0 && faults->replayed_request_count == 0u);
            browser_engine_destroy(engine);
            fetch_trace_end();
            remove_records_replay(directory, count);
            continue;
        }
        CHECK(browser_engine_begin_navigation_action(engine, &action, MIB, 8000)
              && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
        NavigationSession *navigation = browser_engine_navigation(engine);
        const char *html = document_body_text(&navigation->page.document);
        if (lane == 8) {
            CHECK(html && strstr(html, "(C5)") && !strstr(html, "More results") && !strstr(html, "First channel")
                  && !session->provider_channel.login && faults->replayed_request_count == 2);
            CHECK(browser_engine_render_frame(engine, NULL)
                  && youtube_picker_activate(engine, "yt-channel-retry", &action)
                  && browser_engine_begin_navigation_action(engine, &action, MIB, 8000)
                  && google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
            html = document_body_text(&navigation->page.document);
            CHECK(html && strstr(html, "Active: Default channel") && strstr(html, "Third <channel>")
                  && !session->provider_channel.login && faults->replayed_request_count == 4);
            faults->provider_header_prefix = NULL;
            browser_engine_destroy(engine);
            fetch_trace_end();
            remove_records_replay(directory, count);
            continue;
        }
        CHECK(html != NULL && strstr(html, "Active: Default channel (@test-222)")
              && strstr(html, "Third <channel> (@test-333)") && !strstr(html, "Other login")
              && !strstr(html, "Disabled channel") && !strstr(html, "pageid="));
        CHECK(faults->replayed_request_count == 2u
              && faults->replayed_requests[1].provider_page_id_hash == UINT64_C(0x6045b61827939035));
        CHECK(browser_engine_render_frame(engine, NULL)
              && youtube_picker_activate(engine, "yt-channel-2", &action)
              && strstr(action.url, "&pick=") && !strstr(action.url, "pageid="));
        if (lane == 2) {
            CHECK(browser_engine_load_url(engine, action.url, true));
            CHECK(session->provider_channel.login == 0 && faults->replayed_request_count == 2u);
        } else {
            CHECK(browser_engine_begin_navigation_action(engine, &action, MIB, 8000));
            if (lane == 3 || lane == 5) {
                if (lane == 3) browser_engine_cancel_navigation(engine, "Test canceled selection");
                else CHECK(browser_engine_set_youtube_channel_switching(engine, false));
                /* Request admission may already have hit transport. Its
                   read-only result must not be able to change the channel. */
                CHECK(google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_CANCELLED
                      && session->provider_channel.login == 0);
            } else {
                CHECK(google_identity_pump(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
                CHECK(faults->replayed_request_count == 3u
                      && faults->replayed_requests[2].provider_page_id_hash == UINT64_C(0x5725041822460db0));
                if (lane == 1) {
                    CHECK(session->provider_channel.login == 0
                          && strstr(document_body_text(&navigation->page.document),
                                    "Not confirmed."));
                } else {
                    CHECK(session->provider_channel.login && session->provider_channel.auth_user == 2
                          && strcmp(session->provider_channel.page_id, "333") == 0
                          && strcmp(navigation->page.document_url, "https://www.youtube.com/") == 0);
                    CHECK(browser_engine_load_url(engine, "https://www.youtube.com/playlist?list=WL", true));
                    CHECK(strstr(document_body_text(&navigation->page.document), "Scoped Watch Later")
                          && faults->replayed_request_count == 4u
                          && faults->replayed_requests[3].provider_page_id_hash == UINT64_C(0x5725041822460db0));
                    CHECK(browser_engine_set_youtube_channel_switching(engine, false)
                          && !browser_engine_youtube_channel_switching(engine)
                          && session->provider_channel.login == 0
                          && youtube_lite_session_signed_in(session));
                    CHECK(browser_engine_load_url(engine, "https://www.youtube.com/", true)
                          && browser_engine_render_frame(engine, NULL)
                          && youtube_picker_activate(engine, "yt-account-action", &action)
                          && browser_engine_render_frame(engine, NULL)
                          && youtube_picker_activate(engine, "yt-channel-picker-open", &action)
                          && strcmp(action.url, YOUTUBE_LITE_ACCOUNT_CHOOSER_URL) == 0);
                }
            }
        }
        faults->provider_header_prefix = NULL;
        browser_engine_destroy(engine);
        fetch_trace_end();
        remove_records_replay(directory, count);
    }
    return 0;
}

static int test_youtube_personalized_home(void)
{
    static const char fixture[] = TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-youtube-personalized";
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 8;
    config.resources.web_fonts_enabled = false;
    CHECK(browser_config_set_font_paths(&config,
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Latin.ttf", NULL, NULL,
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Bold-Latin.ttf", NULL, NULL, NULL,
        1536u * 1024u));
    char error[256] = {0};
    size_t control_requests = 0;
    for (unsigned lane = 0; lane < 9; lane++) {
        bool browsing = lane == 1 || lane == 6 || lane == 7;
        bool refuse = lane == 2;
        bool subscriptions = lane == 3 || lane == 5;
        CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL);
        if (lane != 5) CHECK(browser_session_cookie_set_http(browser_engine_session(engine),
            "https://m.youtube.com/", "SAPISID=mock-session; Secure; HttpOnly; Path=/"));
        CHECK(browser_engine_set_youtube_topics(engine, false));
        CHECK(browser_engine_load_url(engine, subscriptions
            ? "https://www.youtube.com/feed/subscriptions" : "https://www.youtube.com/", true));
        if (lane == 7) {
            static const char early_card[] = "<a href='https://www.youtube.com/'>YouTube</a>"
                "<a href='https://www.youtube.com/signin?next=%2F'>Account</a>"
                "<a href='https://www.youtube.com/feed/subscriptions'>Subscriptions</a>"
                "<input id=yt-search><div class=result-row><a id=first class=card href='https://www.youtube.com/watch?v=TFTEST00001'>First result</a></div>"
                "<p id=yt-feed-status>Suggestions will load in the background.</p>"
                "<a id=yt-feed-refresh href='#tilefinch-refresh'>Refresh suggestions</a>";
            CHECK(browser_engine_commit_html(engine, "https://www.youtube.com/",
                early_card, sizeof(early_card) - 1u, true));
        }
        CHECK(browser_engine_render_frame(engine, NULL));
        NavigationSession *navigation = browser_engine_navigation(engine);
        lxb_dom_node_t *search = test_reader_find_id(
            lxb_dom_interface_node(navigation->page.document.html), "yt-search");
        CHECK(search != NULL);
        CHECK(document_control_value_set(&navigation->page.document, search, "typed <&", 8));
        size_t base_links = navigation->page.layout.link_count;
        uint64_t generation = navigation->generation;
        size_t history = navigation->history_count;
        CHECK(base_links >= (lane == 5 ? 3u : 4u));
        if (lane == 5) {
            lxb_dom_node_t *root = lxb_dom_interface_node(navigation->page.document.html);
            CHECK(test_reader_find_id(root, "yt-feed-status") == NULL
                && test_reader_find_id(root, "yt-feed-refresh") == NULL);
        }
        if (lane == 5 || lane == 7) {
            CHECK(strstr(navigation->page.layout.links[1].url, lane == 7
                ? "/signin?" : "accounts.google.com/ServiceLogin?") != NULL);
        } else {
            lxb_dom_node_t *root = lxb_dom_interface_node(navigation->page.document.html);
            CHECK(test_reader_find_id(root, "yt-account-panel") != NULL
                && test_reader_find_id(root, "yt-signout-open") != NULL
                && test_reader_find_id(root, "yt-signout-action") == NULL);
        }
        CHECK(strstr(navigation->page.layout.links[lane == 5 || lane == 7 ? 2u : 1u].url,
            "/feed/subscriptions") != NULL);
        if (lane == 1) CHECK(browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN));
        if (lane == 6) {
            bool activate = false, changed = false;
            CHECK(browser_engine_pointer_event(engine, CONTROLLER_POINTER_MOVE,
                100, 150, &activate, &changed));
        }
        if (lane == 7) CHECK(browser_engine_focus_node(engine,
            test_reader_find_id(lxb_dom_interface_node(navigation->page.document.html), "first")));
        if (refuse) browser_engine_test_refuse_next_render_shell_init();
        bool saw_loading = false;
        unsigned preference_toggles = 0;
        for (unsigned turn = 0; turn < 256; turn++) {
            bool visual = false;
            (void) browser_engine_run_idle_work(engine, &visual);
            BrowserYoutubeFeedState state = browser_engine_youtube_feed_state(engine);
            saw_loading |= state == BROWSER_YOUTUBE_FEED_LOADING;
            if (state == BROWSER_YOUTUBE_FEED_LOADING) {
                if (lane == 8 && preference_toggles < 3u) {
                    /* Pump between preference changes while the personalized
                       feed still owns the work slot. */
                    bool enabled = !browser_engine_youtube_topics(engine);
                    CHECK(browser_engine_set_youtube_topics(engine, enabled)
                        && browser_engine_youtube_topics(engine) == enabled);
                    preference_toggles++;
                }
                CHECK(test_reader_text_command(&navigation->page.layout,
                    "Reloading suggestions...") != NULL);
                CHECK(youtube_notice_is_single_run(&navigation->page.layout,
                    "yt-feed-status", "Reloading suggestions..."));
                CHECK(browser_engine_render_frame(engine, NULL));
                CHECK(controller_focus_node(browser_engine_controller(engine), search));
                if (lane == 4) {
                    CHECK(browser_engine_cancel_network_work(engine, "test search priority") == 1u);
                    static const char next[] = "<p>Search navigation owns the page</p>";
                    CHECK(browser_engine_commit_html(engine, "https://search.test/",
                        next, sizeof(next) - 1u, true));
                    break;
                }
            }
            if (state == BROWSER_YOUTUBE_FEED_CURRENT || state == BROWSER_YOUTUBE_FEED_FAILED
                || state == BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED
                || (browsing && state == BROWSER_YOUTUBE_FEED_READY)) break;
        }
        if (lane == 4 || lane == 5) {
            CHECK(browser_engine_youtube_feed_state(engine) == (lane == 4
                ? BROWSER_YOUTUBE_FEED_FAILED : BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED));
            CHECK(browser_engine_shutdown(engine));
            browser_engine_destroy(engine);
            fetch_trace_end();
            continue;
        }
        CHECK(saw_loading);
        CHECK(browser_engine_take_youtube_login_events(engine) == BROWSER_YOUTUBE_LOGIN_VERIFIED);
        CHECK(browser_engine_take_youtube_login_events(engine) == 0u);
        if (browsing) {
            CHECK(browser_engine_youtube_feed_state(engine) == BROWSER_YOUTUBE_FEED_READY);
            CHECK(test_reader_text_command(&navigation->page.layout,
                "New suggestions ready - select Refresh.") != NULL);
            CHECK(navigation->page.layout.link_count == base_links);
            lxb_dom_node_t *focused = controller_focused_node(browser_engine_controller(engine));
            for (unsigned i = 0; i < 8; i++) {
                bool visual = false;
                (void) browser_engine_run_idle_work(engine, &visual);
                CHECK(controller_focused_node(browser_engine_controller(engine)) == focused);
                CHECK(navigation->page.layout.link_count == base_links);
            }
            CHECK(browser_engine_focus_node(engine, navigation->page.layout.links[base_links - 1].node));
            ControllerAction action;
            CHECK(browser_engine_activate(engine, &action));
            CHECK(action.type == CONTROLLER_ACTION_CONTROL);
            bool visual = false;
            (void) browser_engine_run_idle_work(engine, &visual);
        }
        CHECK(browser_engine_youtube_feed_state(engine) == (refuse
            ? BROWSER_YOUTUBE_FEED_FAILED : BROWSER_YOUTUBE_FEED_CURRENT));
        CHECK(navigation->page.layout.link_count == (refuse ? base_links : 9u));
        if (lane == 0 || lane == 8) {
            FetchTraceReplayStats stats;
            CHECK(fetch_trace_replay_stats(&stats));
            if (lane == 0) control_requests = stats.request_count;
            else {
                CHECK(preference_toggles >= 2u && stats.request_count == control_requests);
                for (unsigned turn = 0; turn < 8; turn++) {
                    bool visual = false;
                    CHECK(browser_engine_set_youtube_topics(engine,
                        !browser_engine_youtube_topics(engine)));
                    (void) browser_engine_run_idle_work(engine, &visual);
                    CHECK(browser_engine_youtube_feed_state(engine) == BROWSER_YOUTUBE_FEED_CURRENT);
                }
                CHECK(fetch_trace_replay_stats(&stats) && stats.request_count == control_requests);
            }
        }
        CHECK(youtube_notice_is_single_run(&navigation->page.layout, "yt-feed-status",
            refuse ? "Suggestions unavailable - try Refresh." : ""));
        size_t length = 0;
        lxb_dom_node_t *retained_search = test_reader_find_id(
            lxb_dom_interface_node(navigation->page.document.html), "yt-search");
        const char *value = document_control_value(retained_search, &length);
        if (value == NULL) value = document_attribute(retained_search, "value", &length);
        CHECK(value != NULL && length == 8 && memcmp(value, "typed <&", 8) == 0);
        CHECK(navigation->history_count == history && navigation->generation == generation);
        if (lane == 0) {
            CHECK(youtube_header_baselines_match(engine));
            const LayoutDocument *layout = &navigation->page.layout;
            lxb_dom_node_t *refresh = test_reader_find_id(
                lxb_dom_interface_node(navigation->page.document.html), "yt-feed-refresh");
            /* The header ends at Subscriptions: Sign out is in the panel. */
            CHECK(strstr(layout->links[1].url, "/feed/subscriptions") != NULL);
            CHECK(test_reader_find_id(lxb_dom_interface_node(navigation->page.document.html),
                "yt-signout-action") == NULL);
            CHECK(layout->links[layout->link_count - 1u].node == refresh);
            const LayoutNodeBox *refresh_box = layout_box_for_node(layout, refresh);
            const LayoutNodeBox *first_box = layout_box_for_node(layout, layout->links[2].node);
            CHECK(refresh_box != NULL && first_box != NULL
                && refresh_box->x > 300 && refresh_box->y < first_box->y);
            CHECK(browser_engine_focus_node(engine, layout->links[1].node));
            CHECK(browser_engine_focus_move(engine, true));
            CHECK(controller_focused_node(browser_engine_controller(engine)) == layout->links[2].node);
            CHECK(browser_engine_render_frame(engine, NULL));
            CHECK(browser_engine_focus_node(engine, test_reader_find_id(
                lxb_dom_interface_node(navigation->page.document.html), "yt-account-action")));
            ControllerAction account_action;
            CHECK(browser_engine_activate(engine, &account_action)
                && account_action.type == CONTROLLER_ACTION_CONTROL);
            CHECK(navigation->generation == generation);
            const LayoutNodeBox *panel_box = layout_box_for_node(&navigation->page.layout,
                test_reader_find_id(lxb_dom_interface_node(navigation->page.document.html), "yt-account-panel"));
            CHECK(panel_box != NULL && panel_box->height > 40
                && panel_box->y >= 30 && panel_box->y <= 40
                && panel_box->y + panel_box->height <= 272);
            CHECK(browser_engine_render_frame(engine, NULL));
            CHECK(browser_engine_focus_node(engine, test_reader_find_id(
                lxb_dom_interface_node(navigation->page.document.html), "yt-account-action")));
            CHECK(browser_engine_activate(engine, &account_action)
                && account_action.type == CONTROLLER_ACTION_CONTROL);
            panel_box = layout_box_for_node(&navigation->page.layout,
                test_reader_find_id(lxb_dom_interface_node(navigation->page.document.html), "yt-account-panel"));
            CHECK(panel_box == NULL || panel_box->height == 0);
            CHECK(browser_session_cookie_set_http(browser_engine_session(engine),
                "https://www.youtube.com/", "local=fixture; Secure; HttpOnly; Path=/"));
            CHECK(browser_session_cookie_set_http(browser_engine_session(engine),
                "https://accounts.google.com/", "unrelated=fixture; Secure; HttpOnly; Path=/"));
            CHECK(browser_session_cookie_set_http(browser_engine_session(engine),
                "https://notyoutube.com/", "unrelated=fixture; Secure; HttpOnly; Path=/"));
            /* The Google account sign-in goes too, or the next Sign in
               would reuse it silently; Google preferences stay. */
            static const char *const google_cookies[] = {
                "LSID=fixture; Secure; HttpOnly; Path=/",
                "__Host-GAPS=fixture; Secure; HttpOnly; Path=/",
                "SID=fixture; Domain=google.com; Secure; Path=/",
                "__Secure-3PSID=fixture; Domain=google.com; Secure; HttpOnly; Path=/",
                "NID=fixture; Domain=google.com; Secure; HttpOnly; Path=/"
            };
            for (size_t i = 0; i < sizeof(google_cookies) / sizeof(google_cookies[0]); i++)
                CHECK(browser_session_cookie_set_http(browser_engine_session(engine),
                    "https://accounts.google.com/", google_cookies[i]));
            /* The panel's Sign out opens the page that asks first; nothing
               is cleared, and Home's feed work does not run there. */
            lxb_dom_node_t *signout_open = test_reader_find_id(
                lxb_dom_interface_node(navigation->page.document.html), "yt-signout-open");
            size_t href_length = 0;
            const char *href = document_attribute(signout_open, "href", &href_length);
            CHECK(href != NULL && href_length == strlen(YOUTUBE_LITE_SIGNOUT_CONFIRM_URL)
                && memcmp(href, YOUTUBE_LITE_SIGNOUT_CONFIRM_URL, href_length) == 0);
            for (unsigned answer = 0; answer < 2u; answer++) {
                CHECK(browser_engine_load_url(engine, YOUTUBE_LITE_SIGNOUT_CONFIRM_URL, true));
                CHECK(browser_engine_render_frame(engine, NULL));
                bool visual = false;
                (void) browser_engine_run_idle_work(engine, &visual);
                CHECK(browser_engine_youtube_feed_state(engine) == BROWSER_YOUTUBE_FEED_IDLE);
                lxb_dom_node_t *cancel = test_reader_find_id(
                    lxb_dom_interface_node(navigation->page.document.html), "yt-signout-cancel");
                CHECK(cancel != NULL
                    && controller_focused_node(browser_engine_controller(engine)) == cancel);
                if (answer == 1u) break;
                /* Cancel goes Home and keeps the account. */
                ControllerAction cancelled;
                CHECK(browser_engine_activate(engine, &cancelled)
                    && cancelled.type == CONTROLLER_ACTION_NAVIGATE
                    && strcmp(cancelled.url, "https://www.youtube.com/") == 0);
                CHECK(youtube_lite_session_signed_in(browser_engine_session(engine)));
                CHECK(browser_engine_take_youtube_login_events(engine) == 0u);
            }
            lxb_dom_node_t *signout = test_reader_find_id(
                lxb_dom_interface_node(navigation->page.document.html), "yt-signout-action");
            CHECK(signout != NULL && browser_engine_focus_node(engine, signout));
            ControllerAction action;
            CHECK(browser_engine_activate(engine, &action)
                && action.type == CONTROLLER_ACTION_NAVIGATE
                && strcmp(action.url, "https://www.youtube.com/") == 0);
            CHECK(!youtube_lite_session_signed_in(browser_engine_session(engine)));
            CHECK(browser_engine_take_youtube_login_events(engine) == BROWSER_YOUTUBE_LOGIN_SIGNED_OUT);
            BrowserSiteDataUsage usage;
            CHECK(browser_session_site_data_usage(browser_engine_session(engine),
                "https://www.youtube.com/", &usage) && usage.cookie_count == 0);
            char google_header[BROWSER_COOKIE_HEADER_CAPACITY];
            CHECK(browser_session_cookie_header(browser_engine_session(engine),
                "https://accounts.google.com/", google_header, sizeof(google_header)));
            CHECK(strstr(google_header, "unrelated=fixture") != NULL
                && strstr(google_header, "NID=fixture") != NULL
                && strstr(google_header, "SID=") == NULL
                && strstr(google_header, "GAPS=") == NULL);
            CHECK(browser_session_site_data_usage(browser_engine_session(engine),
                "https://notyoutube.com/", &usage) && usage.cookie_count == 1);
            CHECK(browser_engine_load_url(engine, action.url, true));
            CHECK(test_reader_find_id(lxb_dom_interface_node(navigation->page.document.html),
                "yt-signout-open") == NULL);
        }
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
        fetch_trace_end();
    }
    return 0;
}

static int test_youtube_resume_metadata(void)
{
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=125") == UINT64_C(125000000));
    CHECK(youtube_watch_url_start_time_us("https://youtu.be/TFTEST00001?start=9") == UINT64_C(9000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=-1") == 0);
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=604801") == 0);
    CHECK(youtube_watch_url_start_time_us("https://evil.test/watch?v=TFTEST00001&t=125") == 0);
    /* Desktop share links carry units; a fragment is the older share form. */
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=90s") == UINT64_C(90000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=1m30s") == UINT64_C(90000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=1h2m3s") == UINT64_C(3723000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=12m") == UINT64_C(720000000));
    CHECK(youtube_watch_url_start_time_us("https://youtu.be/TFTEST00001?t=2h") == UINT64_C(7200000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001#t=1m30s") == UINT64_C(90000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001#t=45") == UINT64_C(45000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=20#t=45") == UINT64_C(20000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=168h") == UINT64_C(604800000000));
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=168h1s") == 0);
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=30s1m") == 0);
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=1m1m") == 0);
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=1m30") == 0);
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=1x") == 0);
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=s") == 0);
    CHECK(youtube_watch_url_start_time_us("https://www.youtube.com/watch?v=TFTEST00001&t=1234567s") == 0);
    Budget budget;
    budget_init(&budget, 2u * MIB);
    char source[2048], error[256];
    for (unsigned lane = 0; lane < 9u; lane++) {
        const char *endpoint = lane == 1 ? "" : lane == 2
            ? ",\"navigationEndpoint\":{\"watchEndpoint\":{\"videoId\":\"TFTEST00002\",\"startTimeSeconds\":125}}"
            : lane == 3
            ? ",\"navigationEndpoint\":{\"watchEndpoint\":{\"videoId\":\"TFTEST00001\",\"startTimeSeconds\":\"125\\uFFFF\"}}"
            : ",\"navigationEndpoint\":{\"watchEndpoint\":{\"videoId\":\"TFTEST00001\",\"startTimeSeconds\":125}}";
        int size = snprintf(source, sizeof(source),
            "<script>var ytInitialData='{\"contents\":[{\"videoRenderer\":{"
            "\"videoId\":\"TFTEST00001\",\"title\":{\"simpleText\":\"Resume fixture\"},"
            "\"thumbnailOverlays\":[{\"thumbnailOverlayResumePlaybackProgressRenderer\":{"
            "\"percentDurationWatched\":%u}}]%s}}]}';</script>",
            lane == 4 ? 101u : 37u, endpoint);
        if (lane >= 5) size = snprintf(source, sizeof(source),
            "<script>var ytInitialData='{\"contents\":[{\"videoWithContextRenderer\":{"
            "\"videoId\":\"TFTEST00001\",\"headline\":{\"simpleText\":\"Direct progress\"},"
            "\"percentDurationWatched\":%u}}]}';</script>", lane == 5 ? 37u : 101u);
        if (lane >= 7) size = snprintf(source, sizeof(source),
            "<script>var ytInitialData='{\"contents\":[{\"videoWithContextRenderer\":{"
            "\"videoId\":\"TFTEST00001\",\"headline\":{\"simpleText\":\"Overlay progress\"},"
            "\"%s\":[{\"progressRenderer\":{\"percentDurationWatched\":37}}]}}]}';</script>",
            lane == 7 ? "thumbnailOverlays" : "unrelated");
        CHECK(size > 0 && (size_t) size < sizeof(source));
        YoutubeLiteDocument document = {0};
        CHECK(youtube_lite_build_document(&budget,
            "https://www.youtube.com/results?search_query=fixture", source,
            (size_t) size, &document, error, sizeof(error)));
        CHECK(document.result_count == 1u);
        CHECK((strstr(document.html, "aria-label=\"37 percent watched\"") != NULL) == (lane != 4 && lane != 6 && lane != 8));
        CHECK((strstr(document.html, "&amp;t=125") != NULL) == (lane == 0 || lane == 4));
        if (lane == 0) {
            BrowserDeviceProfile device;
            browser_device_profile_psp3000(&device);
            BrowserConfig config;
            browser_config_init(&config, &device);
            config.memory_limit = 16u * MIB;
            config.resources.maximum_images = 0;
            config.resources.web_fonts_enabled = false;
            BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
            CHECK(engine != NULL && browser_engine_commit_html(engine,
                "https://www.youtube.com/results?search_query=fixture",
                document.html, document.html_length, true));
            CHECK(browser_engine_render_frame(engine, NULL));
            LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
            const LayoutNodeBox *track = NULL, *fill = NULL;
            for (size_t i = 0; i < layout->node_box_count; i++) {
                size_t length = 0;
                const char *name = document_attribute(layout->node_boxes[i].node, "class", &length);
                if (name != NULL && length == 14u && memcmp(name, "watch-progress", length) == 0)
                    track = &layout->node_boxes[i];
                if (name != NULL && length == 19u && memcmp(name, "watch-progress-fill", length) == 0)
                    fill = &layout->node_boxes[i];
            }
            CHECK(track != NULL && fill != NULL && track->width > 0
                && track->height == 3 && fill->height == 3
                && fill->x == track->x && fill->y == track->y
                && abs(fill->width * 100 - track->width * 37) <= 100);
            CHECK(browser_engine_shutdown(engine));
            browser_engine_destroy(engine);
        }
        youtube_lite_document_destroy(&document);
        CHECK(budget.current == 0);
    }
    static const char watch[] = "<script>var ytInitialData='{}';</script>"
        "<script>var ytInitialPlayerResponse={\"videoDetails\":{\"videoId\":\"TFTEST00001\","
        "\"title\":\"Resume fixture\",\"shortDescription\":\"Description\",\"lengthSeconds\":\"200\"}};</script>";
    YoutubeLiteDocument document = {0};
    CHECK(youtube_lite_build_document(&budget,
        "https://www.youtube.com/watch?v=TFTEST00001&t=125&tilefinch_view=details",
        watch, sizeof(watch) - 1u, &document, error, sizeof(error)));
    CHECK(strstr(document.html, "watch?v=TFTEST00001&amp;t=125\"") != NULL);
    CHECK(strstr(document.html, "watch?v=TFTEST00001&amp;t=125&amp;tilefinch_view=comments") != NULL);
    youtube_lite_document_destroy(&document);
    CHECK(budget.current == 0);
    return 0;
}

static int test_youtube_recent_history(void)
{
    static const char bootstrap[] = "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\",\"INNERTUBE_CLIENT_NAME\":\"MWEB\","
        "\"VISITOR_DATA\":\"fixture-visitor\",\"LOGGED_IN\":true});</script>";
    static const char recommendations[] = "{\"responseContext\":{\"mainAppWebResponseContext\":{\"loggedOut\":false}},"
        "\"contents\":[{\"videoRenderer\":{\"videoId\":\"TFTEST00001\",\"title\":{\"simpleText\":\"Suggestion\"},"
        "\"navigationEndpoint\":{\"watchEndpoint\":{\"videoId\":\"TFTEST00001\",\"startTimeSeconds\":40}}}}]}";
    for (unsigned lane = 0; lane < 10u; lane++) {
        char history[4096];
        int written = snprintf(history, sizeof(history),
            "{\"responseContext\":{\"mainAppWebResponseContext\":{\"loggedOut\":%s}},"
            "\"unrelated\":{\"videoRenderer\":{\"videoId\":\"TFTEST00003\",\"title\":{\"simpleText\":\"Not history\"}}},"
            "\"contents\":[{\"videoRenderer\":{\"videoId\":\"%s\",\"title\":{\"simpleText\":\"Recent video\"},"
            "\"navigationEndpoint\":{\"watchEndpoint\":{\"videoId\":\"%s\",\"startTimeSeconds\":%s}},"
            "\"thumbnailOverlays\":[{\"thumbnailOverlayResumePlaybackProgressRenderer\":{\"percentDurationWatched\":%u}}]}},"
            "{\"videoRenderer\":{\"videoId\":\"TFTEST00004\",\"title\":{\"simpleText\":\"Older video\"}}}]}",
            lane == 6 ? "true" : "false", lane == 1 || lane == 9 ? "TFTEST00001" : "TFTEST00002",
            lane == 1 || lane == 9 ? "TFTEST00001" : "TFTEST00002",
            lane == 9 ? "0" : lane == 4 || lane == 7 ? "\"invalid\"" : lane == 0 ? "4530" : "75",
            lane == 9 ? 0u : lane == 4 ? 101u : 30u);
        CHECK(written > 0 && (size_t) written < sizeof(history));
        const char *body = lane == 2 ? "{\"responseContext\":{\"mainAppWebResponseContext\":{\"loggedOut\":false}},\"contents\":[]}"
            : lane == 3 ? "{\"error\":{\"code\":403}}"
            : lane == 8 ? "{\"contents\":[" : history;
        GoogleIdentityRecord records[] = {
            {.url="https://m.youtube.com/", .status=200, .content_type="text/html", .body=bootstrap},
            {.url="https://m.youtube.com/youtubei/v1/browse?key=fixture-key&prettyPrint=false",
             .status=200, .content_type="application/json", .body=recommendations, .method="POST"},
            {.url="https://m.youtube.com/youtubei/v1/browse?key=fixture-key&prettyPrint=false",
             .status=lane == 5 ? 503 : 200, .content_type="application/json", .body=body, .method="POST"}
        };
        char fixture[128], error[256] = {0};
        CHECK(write_google_identity_replay(fixture, records, 3u));
        CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
        Budget budget;
        budget_init(&budget, 4u * MIB);
        BrowserSession session;
        CHECK(browser_session_init(&session, &budget, 1024));
        CHECK(browser_session_cookie_set_http(&session, "https://m.youtube.com/",
            "SAPISID=mock-session; Secure; HttpOnly; Path=/"));
        YoutubeLiteFeedJob *job = youtube_lite_feed_begin(&budget, &session, false, false, 1000);
        CHECK(job != NULL);
        FetchPumpQuota quota = {.maximum_body_callbacks=1, .maximum_body_bytes=4096, .maximum_time_us=1000};
        YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
        for (unsigned turn = 0; turn < 256u && status == YOUTUBE_LITE_LOAD_PENDING; turn++)
            status = youtube_lite_feed_pump(job, &quota);
        CHECK(status == YOUTUBE_LITE_LOAD_SUCCEEDED);
        unsigned history_metadata = youtube_lite_feed_history_metadata(job) & 65535u;
        if (lane == 0 || lane == 1 || lane == 9) CHECK(history_metadata == 49167u);
        else if (lane == 4) CHECK(history_metadata == 15u);
        else if (lane == 7) CHECK(history_metadata == 32783u);
        else CHECK(history_metadata == 0u);
        YoutubeLiteDocument document = {0};
        CHECK(youtube_lite_feed_take_document(job, &document));
        CHECK(strstr(document.html, "Suggestion") != NULL
            && strstr(document.html, "Not history") == NULL
            && strstr(document.html, "Older video") == NULL);
        bool extra = lane == 0 || lane == 4 || lane == 7;
        CHECK(document.result_count == (extra ? 2u : 1u));
        CHECK((strstr(document.html, "id=yt-recent-video") != NULL) == extra);
        if (lane == 0) {
            CHECK(strstr(document.html, "Continue from 1:15:30") != NULL);
            CHECK(strstr(document.html, "watch?v=TFTEST00002&amp;t=4530") != NULL);
            CHECK(strstr(document.html, "30 percent watched") != NULL);
        } else if (lane == 7) {
            CHECK(strstr(document.html, "30% watched") != NULL
                && strstr(document.html, "watch?v=TFTEST00002&amp;t=") == NULL);
        } else if (lane == 1) {
            CHECK(strstr(document.html, "watch?v=TFTEST00001&amp;t=75") != NULL);
            CHECK(strstr(document.html, "30 percent watched") != NULL);
        } else if (lane == 4) {
            CHECK(strstr(document.html, "Playback position unavailable.") == NULL
                && strstr(document.html, "Continue from") == NULL
                && strstr(document.html, "class=hint>") == NULL);
            CHECK(strstr(document.html, "watch?v=TFTEST00002&amp;t=") == NULL);
        } else if (lane == 9) {
            CHECK(strstr(document.html, "watch?v=TFTEST00001&amp;t=") == NULL);
            CHECK(strstr(document.html, "0 percent watched") != NULL);
        }
        youtube_lite_document_destroy(&document);
        youtube_lite_feed_destroy(job);
        browser_session_destroy(&session);
        CHECK(budget.current == 0 && budget.external_reserved == 0);
        fetch_trace_end();
        remove_records_replay(fixture, 3u);
    }
    return 0;
}

static int test_youtube_rating_session_owner(void)
{
    static const char home[] = "https://m.youtube.com/";
    static const char like[] = "https://m.youtube.com/youtubei/v1/like/like?key=fixture-key&prettyPrint=false";
    static const char unlike[] = "https://m.youtube.com/youtubei/v1/like/removelike?key=fixture-key&prettyPrint=false";
    static const char bootstrap[] = "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\",\"INNERTUBE_CLIENT_NAME\":\"MWEB\","
        "\"VISITOR_DATA\":\"fixture-visitor\",\"LOGGED_IN\":true});</script>";
    static const char original[] = "SAPISID=fixture-original; Secure; HttpOnly; Path=/";
    static const char replacement[] = "SAPISID=fixture-replacement; Secure; HttpOnly; Path=/";
    static const char rotated_again[] = "SAPISID=fixture-rotated-again; Secure; HttpOnly; Path=/";
    static const char like_body[] = "{\"responseContext\":{},\"likeStatus\":\"LIKE\"}";
    static const char unlike_body[] = "{\"responseContext\":{},\"likeStatus\":\"INDIFFERENT\"}";
    enum { COLD_QUEUED, BOOTSTRAP_TAKEN, CACHED_QUEUED, POST_TAKEN, OWN_ROTATION, CACHED_CONTROL };
    for (unsigned lane = COLD_QUEUED; lane <= CACHED_CONTROL; lane++) {
        bool cached = lane == CACHED_QUEUED || lane == CACHED_CONTROL;
        bool rotated = lane == OWN_ROTATION;
        GoogleIdentityRecord records[] = {
            {.url=home, .status=200, .content_type="text/html", .body=bootstrap,
             .set_cookie=rotated ? replacement : NULL},
            {.url=like, .method="POST", .status=200, .content_type="application/json", .body=like_body,
             .set_cookie=rotated ? rotated_again : NULL},
            {.url=unlike, .method="POST", .status=200, .content_type="application/json", .body=unlike_body}
        };
        size_t record_count = cached ? 3u : 2u;
        char fixture[128], error[256] = {0};
        CHECK(write_google_identity_replay(fixture, records, record_count)
            && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        Budget budget;
        budget_init(&budget, 4u * MIB);
        BrowserSession session;
        CHECK(browser_session_init(&session, &budget, 512u * 1024u)
            && browser_session_cookie_set_http(&session, home, original));
        uint64_t original_identity = youtube_lite_session_login_identity(&session);
        FetchPumpQuota quota = {.maximum_body_bytes=4096,
            .maximum_body_callbacks=4, .maximum_time_us=1000};
        tilefinch_test_faults()->replayed_request_count = 0;
        for (unsigned run = 0; run < (cached ? 2u : 1u); run++) {
            YoutubeLiteFeedJob *job = youtube_lite_rating_begin(&budget, &session,
                "TFTEST00001", run == 0, 1000);
            CHECK(job != NULL);
            bool warmup = cached && run == 0;
            bool change = !warmup && lane <= POST_TAKEN;
            YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
            YoutubeLiteRatingDiagnostics rating = {0};
            if (lane == BOOTSTRAP_TAKEN || lane == POST_TAKEN || rotated) {
                for (unsigned turn = 0; turn < 256u && status == YOUTUBE_LITE_LOAD_PENDING; turn++) {
                    status = youtube_lite_feed_pump(job, &quota);
                    CHECK(youtube_lite_rating_diagnostics(job, &rating));
                    if (lane == POST_TAKEN ? rating.api_status == 200 : rating.bootstrap_status == 200)
                        break;
                }
                CHECK(status == YOUTUBE_LITE_LOAD_PENDING
                    && (lane == POST_TAKEN ? rating.api_status == 200 : rating.bootstrap_status == 200));
            }
            unsigned before = tilefinch_test_faults()->replayed_request_count;
            if (lane == COLD_QUEUED || (lane == CACHED_QUEUED && !warmup))
                CHECK(before == (cached ? 2u : 0u));
            uint64_t before_api_identity = youtube_lite_session_login_identity(&session);
            if (rotated) CHECK(before_api_identity != 0 && before_api_identity != original_identity);
            if (change) CHECK(browser_session_cookie_set_http(&session, home, replacement));
            for (unsigned turn = 0; turn < 256u && status == YOUTUBE_LITE_LOAD_PENDING; turn++)
                status = youtube_lite_feed_pump(job, &quota);
            CHECK(status == (change ? YOUTUBE_LITE_LOAD_CANCELLED : YOUTUBE_LITE_LOAD_SUCCEEDED));
            if (rotated) {
                uint64_t final_identity = youtube_lite_session_login_identity(&session);
                CHECK(final_identity != 0 && final_identity != before_api_identity);
            }
            if (change) {
                YoutubeLiteFeedDiagnostics feed;
                CHECK(youtube_lite_feed_diagnostics(job, &feed)
                    && feed.failure == YOUTUBE_FEED_FAILURE_SESSION_CHANGED);
                CHECK(tilefinch_test_faults()->replayed_request_count == before);
            }
            if (warmup || (cached && !change)) {
                CHECK(youtube_lite_rating_diagnostics(job, &rating)
                    && rating.bootstrap_status == (warmup ? 200 : 0)
                    && rating.api_status == 200);
            }
            youtube_lite_feed_destroy(job);
        }
        browser_session_destroy(&session);
        fetch_trace_end();
        remove_records_replay(fixture, record_count);
        CHECK(budget.current == 0 && budget.external_reserved == 0);
    }
    return 0;
}

static int test_youtube_rating_status_confirmation(void)
{
    CHECK(test_youtube_rating_session_owner() == 0);
    static const char bootstrap[] = "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\",\"INNERTUBE_CLIENT_NAME\":\"MWEB\","
        "\"VISITOR_DATA\":\"fixture-visitor\",\"LOGGED_IN\":true});</script>";
#define TEST_RATING_ENTITY(KEY, STATUS) \
    "{\"frameworkUpdates\":{\"entityBatchUpdate\":{\"mutations\":[{\"entityKey\":\"" KEY \
    "\",\"type\":\"ENTITY_MUTATION_TYPE_REPLACE\",\"payload\":{\"likeStatusEntity\":{\"key\":\"" KEY \
    "\",\"likeStatus\":\"" STATUS "\"}}}]}}}"
    static const struct { const char *body; bool liked, confirmed; } cases[] = {
        {"{\"responseContext\":{},\"likeStatus\":\"LIKE\"}", true, true},
        {"{\"responseContext\":{},\"likeStatus\":\"INDIFFERENT\"}", false, true},
        {"{\"likeStatus\":\"INDIFFERENT\"}", true, false},
        {"{\"likeStatus\":\"LIKE\"}", false, false},
        {"{\"likeStatus\":\"DISLIKE\"}", false, false},
        {"{\"likeStatus\":\"UNKNOWN\"}", true, false},
        {"{\"likeStatus\":true}", true, false},
        {"{\"renderer\":{\"likeStatus\":\"LIKE\"}}", true, false},
        {"{\"likeStatus\":\"LIKE\",\"error\":{\"code\":403}}", true, false},
        {"{\"likeStatus\":\"INDIFFERENT\",\"actions\":[{\"updateToggleButtonStateCommand\":{"
            "\"buttonId\":\"like-button\",\"toggled\":true}}]}", true, false},
        {"{\"likeStatus\":\"LIKE\",\"actions\":[{\"updateToggleButtonStateCommand\":{"
            "\"buttonId\":\"like-button\",\"toggled\":false}}]}", true, false},
        {"{\"likeStatus\":\"LIKE\",\"actions\":[{\"updateToggleButtonStateCommand\":{"
            "\"buttonId\":\"like-button\",\"toggled\":true}}]}", true, true},
        {"{\"likeStatus\":\"INDIFFERENT\",\"actions\":[]}", false, true},
        {"{}", false, false},
        {TEST_RATING_ENTITY("EgtURlRFU1QwMDAwMSA-KAE%3D", "LIKE"), true, true},
        {TEST_RATING_ENTITY("EgtURlRFU1QwMDAwMSA+KAE=", "INDIFFERENT"), false, true},
        {TEST_RATING_ENTITY("EgtURlRFU1QwMDAwMSA-KAE", "LIKE"), true, true},
        {TEST_RATING_ENTITY("EgtPVEhFUjAwMDAwMSA-KAE=", "LIKE"), true, false},
        {TEST_RATING_ENTITY("EgtURlRFU1QwMDAwMSA-KAE=", "INDIFFERENT"), true, false},
        {TEST_RATING_ENTITY("EgtURlRFU1QwMDAwMSA-KAE=", "DISLIKE"), false, false},
        {TEST_RATING_ENTITY("EgtURlRFU1QwMDAwMSA-KAE%3Z", "LIKE"), true, false},
        {TEST_RATING_ENTITY("EgtURlRFU1QwMDAwMSA-KAF=", "LIKE"), true, false},
        {TEST_RATING_ENTITY("EgtURlRFU1QwMDAwMSA-KAE==", "LIKE"), true, false},
        {TEST_RATING_ENTITY("short", "LIKE"), true, false},
        {"{\"frameworkUpdates\":{\"entityBatchUpdate\":{\"mutations\":[{"
            "\"entityKey\":\"EgtPVEhFUjAwMDAwMSA-KAE=\",\"payload\":{\"likeStatusEntity\":{"
            "\"key\":\"EgtURlRFU1QwMDAwMSA-KAE=\",\"likeStatus\":\"LIKE\"}}}]}}}", true, false},
        {"{\"frameworkUpdates\":{\"entityBatchUpdate\":{\"mutations\":[{"
            "\"type\":\"ENTITY_MUTATION_TYPE_DELETE\",\"payload\":{\"likeStatusEntity\":{"
            "\"key\":\"EgtURlRFU1QwMDAwMSA-KAE=\",\"likeStatus\":\"LIKE\"}}}]}}}", true, false},
        {"{\"likeStatus\":\"LIKE\",\"frameworkUpdates\":{\"entityBatchUpdate\":{\"mutations\":[{"
            "\"payload\":{\"likeStatusEntity\":{\"key\":\"EgtURlRFU1QwMDAwMSA-KAE=\","
            "\"likeStatus\":\"INDIFFERENT\"}}}]}}}", true, false}
    };
#undef TEST_RATING_ENTITY
    for (size_t lane = 0; lane < sizeof(cases) / sizeof(cases[0]); lane++) {
        GoogleIdentityRecord records[] = {
            {.url="https://m.youtube.com/", .status=200, .content_type="text/html", .body=bootstrap},
            {.url=cases[lane].liked
                ? "https://m.youtube.com/youtubei/v1/like/like?key=fixture-key&prettyPrint=false"
                : "https://m.youtube.com/youtubei/v1/like/removelike?key=fixture-key&prettyPrint=false",
             .status=200, .content_type="application/json", .body=cases[lane].body, .method="POST"}
        };
        char fixture[128], error[256] = {0};
        CHECK(write_google_identity_replay(fixture, records, 2u)
            && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        Budget budget;
        budget_init(&budget, 4u * MIB);
        BrowserSession session;
        CHECK(browser_session_init(&session, &budget, 512u * 1024u)
            && browser_session_cookie_set_http(&session, "https://m.youtube.com/",
                "SAPISID=mock-session; Secure; HttpOnly; Path=/"));
        YoutubeLiteFeedJob *job = youtube_lite_rating_begin(&budget, &session,
            "TFTEST00001", cases[lane].liked, 1000);
        CHECK(job != NULL);
        FetchPumpQuota quota = {.maximum_body_bytes=4096,
            .maximum_body_callbacks=4, .maximum_time_us=1000};
        YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
        for (unsigned turn = 0; turn < 256u && status == YOUTUBE_LITE_LOAD_PENDING; turn++)
            status = youtube_lite_feed_pump(job, &quota);
        CHECK(status == (cases[lane].confirmed
            ? YOUTUBE_LITE_LOAD_SUCCEEDED : YOUTUBE_LITE_LOAD_FAILED));
        youtube_lite_feed_destroy(job);
        browser_session_destroy(&session);
        fetch_trace_end();
        remove_records_replay(fixture, 2u);
        CHECK(budget.current == 0 && budget.external_reserved == 0);
    }
    return 0;
}

static uint64_t test_youtube_account_clock(void *context)
{
    return *(uint64_t *) context;
}

static int test_youtube_initial_tiles_are_coalesced(void)
{
    static const char html[] = "<!doctype html><style>body{margin:0}"
        "a{display:block;height:80px}</style><a href='/a'>First</a>"
        "<a href='/b'>Second</a><div style='height:1200px'>Body</div>";
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    config.memory_limit = 16u * MIB;
    config.resources.web_fonts_enabled = false;
    config.progressive_first_paint = false;
    for (unsigned lane = 0; lane < 6; lane++) {
        uint64_t clock = 1000000u;
        TilefinchPlatformServices services = {.context = &clock,
            .monotonic_time_us = test_youtube_account_clock};
        tilefinch_platform_set_services(&services);
        char error[256] = {0};
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && browser_engine_commit_html(engine,
            lane == 4 ? "https://example.test/" : "https://www.youtube.com/",
            html, sizeof(html) - 1, true));
        CHECK(browser_engine_render_frame_bounded(engine, 0, 0) == BROWSER_RENDER_JOB_PENDING);
        const TileCache *cache = browser_engine_render_metrics_view(engine);
        size_t prepared = cache->frame_job_units;
        size_t placeholders = 99;
        if (lane != 4) {
            CHECK(!browser_engine_render_placeholder_frame(engine, &placeholders)
                && placeholders == 0 && cache->frame_job_units == prepared);
            clock += 999999u;
            CHECK(!browser_engine_render_placeholder_frame(engine, &placeholders));
        }
        if (lane == 0) clock++;
        else if (lane == 1) CHECK(browser_engine_focus_move(engine, true));
        else if (lane == 2) CHECK(browser_engine_scroll_by(engine, 40));
        else if (lane == 5) clock = 999999u;
        if (lane != 3) {
            CHECK(browser_engine_render_placeholder_frame(engine, &placeholders)
                && placeholders != 0);
        }
        BrowserRenderJobStatus status = BROWSER_RENDER_JOB_PENDING;
        for (unsigned pump = 0; pump < 256 && status == BROWSER_RENDER_JOB_PENDING; pump++)
            status = browser_engine_render_frame_bounded(engine, 10000, 2);
        CHECK(status == BROWSER_RENDER_JOB_COMPLETE && cache->placeholder_tiles == 0);
        uint64_t hash = frame_checksum(browser_engine_framebuffer(engine, NULL),
            (size_t) device.framebuffer_width * device.framebuffer_height);
        CHECK(browser_engine_render_frame(engine, NULL)
            && hash == frame_checksum(browser_engine_framebuffer(engine, NULL),
                (size_t) device.framebuffer_width * device.framebuffer_height));
        CHECK(browser_engine_shutdown(engine));
        BrowserEngineMetrics memory;
        CHECK(browser_engine_metrics(engine, &memory) && memory.budget_current == 0);
        browser_engine_destroy(engine);
        tilefinch_platform_set_services(NULL);
    }
    return 0;
}

static int test_youtube_library_actions(void)
{
    static const char library[] = "<script>var ytInitialData='{\"contents\":["
        "{\"playlistRenderer\":{\"playlistId\":\"PLfixture\",\"title\":{\"simpleText\":\"One & two\"}}},"
        "{\"lockupViewModel\":{\"contentType\":\"LOCKUP_CONTENT_TYPE_PLAYLIST\",\"contentId\":\"PLmodern\","
        "\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"Modern list\"}}}}},"
        "{\"playlistRenderer\":{\"playlistId\":\"bad/id\",\"title\":{\"simpleText\":\"Rejected list\"}}}]}';</script>";
    static const char playlist[] = "<script>var ytInitialData='{\"playlistVideoListRenderer\":{"
        "\"playlistId\":\"WL\",\"isEditable\":true,\"contents\":[{\"playlistVideoRenderer\":{"
        "\"videoId\":\"TFTEST00001\",\"title\":{\"simpleText\":\"Saved video\"}}}]},"
        "\"recommendations\":[{\"videoRenderer\":{\"videoId\":\"TFTEST00002\","
        "\"title\":{\"simpleText\":\"Unrelated recommendation\"}}}]}';</script>";
    Budget render_budget; budget_init(&render_budget, 4u * MIB);
    YoutubeLiteDocument document = {0}; char build_error[128];
    CHECK(youtube_lite_route("https://www.youtube.com/feed/playlists") == YOUTUBE_LITE_ROUTE_PLAYLISTS
        && youtube_lite_route("https://www.youtube.com/playlist?list=WL") == YOUTUBE_LITE_ROUTE_PLAYLIST);
    CHECK(youtube_lite_build_document(&render_budget,
        "https://www.youtube.com/feed/playlists?tilefinch_save=TFTEST00001", library, strlen(library),
        &document, build_error, sizeof(build_error)) && document.result_count == 2u
        && strstr(document.html, "One &amp; two") && strstr(document.html, "Modern list")
        && strstr(document.html, "Add to this playlist") && !strstr(document.html, "Rejected list"));
    youtube_lite_document_destroy(&document);
    CHECK(youtube_lite_build_document(&render_budget, "https://www.youtube.com/playlist?list=WL",
        playlist, strlen(playlist), &document, build_error, sizeof(build_error))
        && document.result_count == 1u && strstr(document.html, "Saved video")
        && !strstr(document.html, "Unrelated recommendation")
        && !strstr(document.html, "id=\"yt-watch-later-remove\"")
        && strstr(document.html, "data-yt-action=2"));
    youtube_lite_document_destroy(&document);
    char *large = malloc(80u * 1024u);
    CHECK(large != NULL);
    const char *prefix = "<script>var ytInitialData='{\"playlistVideoListRenderer\":{\"contents\":["
        "{\"playlistVideoRenderer\":{\"videoId\":\"TFTEST00001\",\"title\":{\"simpleText\":\"Saved video\"}}}],\"padding\":\"";
    size_t length = strlen(prefix);
    memcpy(large, prefix, length);
    memset(large + length, 'x', 64u * 1024u); length += 64u * 1024u;
    const char *suffix = "\",\"playlistId\":\"WL\",\"isEditable\":true}}';</script>";
    memcpy(large + length, suffix, strlen(suffix) + 1u); length += strlen(suffix);
    CHECK(youtube_lite_build_document(&render_budget, "https://www.youtube.com/playlist?list=WL",
        large, length, &document, build_error, sizeof(build_error))
        && document.result_count == 1u && strstr(document.html, "data-yt-action=2"));
    youtube_lite_document_destroy(&document); free(large);
    CHECK(!youtube_lite_build_document(&render_budget, "https://www.youtube.com/playlist?list=bad%2Fid",
        playlist, strlen(playlist), &document, build_error, sizeof(build_error)));
    CHECK(render_budget.current == 0);
    static const char config[] = "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\",\"INNERTUBE_CLIENT_NAME\":\"MWEB\","
        "\"VISITOR_DATA\":\"fixture-visitor\",\"SESSION_INDEX\":\"2\",\"LOGGED_IN\":";
    static const char auth[] = "\"responseContext\":{\"mainAppWebResponseContext\":{\"loggedOut\":false}}";
    static const char channel[] = "UCabcdefghijklmnopqrstuv";
    for (unsigned action = 1u; action <= 4u; action++) {
        bool subscription = action >= 3u;
        bool desired = action == 1u || action == 3u;
        for (unsigned lane = 0; lane < 16u; lane++) {
            bool rotate_channel = lane == 15u;
            if (subscription && lane > 12u && !rotate_channel) continue;
            uint64_t clock = 1000000u;
            TilefinchPlatformServices services = {
                .context = &clock, .monotonic_time_us = test_youtube_account_clock
            };
            tilefinch_platform_set_services(&services);
            tilefinch_test_faults()->replayed_request_count = 0;
            char bootstrap[1024], before[512], after[512], stale[512], endpoint[256], mutation[256];
            snprintf(before, sizeof(before), subscription
                ? "{\"subscribeButtonRenderer\":{\"channelId\":\"%s\",\"subscribed\":%s}}"
                : "{%s,\"playlistAddToOptionRenderer\":{\"playlistId\":\"%s\",\"containsSelectedVideos\":\"%s\"}}",
                subscription ? channel : auth, subscription ? ((lane == 2u ? desired : !desired) ? "true" : "false") : "WL",
                (lane == 2u ? desired : !desired) ? "ALL" : "NONE");
            snprintf(after, sizeof(after), subscription
                ? "{\"subscribeButtonRenderer\":{\"channelId\":\"%s\",\"subscribed\":%s}}"
                : "{%s,\"playlistAddToOptionRenderer\":{\"playlistId\":\"%s\",\"containsSelectedVideos\":\"%s\"}}",
                subscription ? channel : auth, subscription ? ((lane == 1u ? !desired : desired) ? "true" : "false") : "WL",
                (lane == 1u ? !desired : desired) ? "ALL" : "NONE");
            snprintf(bootstrap, sizeof(bootstrap), "%s%s});</script><script>var ytInitialData=%s;</script>",
                config, lane == 4u ? "false" : "true", subscription ? before : "{}");
            snprintf(endpoint, sizeof(endpoint), "https://m.youtube.com/");
            snprintf(mutation, sizeof(mutation), "https://m.youtube.com/youtubei/v1/%s?key=fixture-key&prettyPrint=false",
                subscription ? desired ? "subscription/subscribe" : "subscription/unsubscribe" : "browse/edit_playlist");
            if (subscription) {
                snprintf(bootstrap, sizeof(bootstrap), "%s%s});</script>", config, lane == 4u ? "false" : "true");
                const char *format = lane == 6u
                    ? "{%s,\"subscribeButtonViewModel\":{\"isSubscribed\":%s,\"serviceEndpoints\":[{\"subscribeEndpoint\":{\"channelIds\":[\"%s\"]}}]}}"
                    : "{%s,\"subscribeButtonRenderer\":{\"subscribed\":%s,\"channelId\":\"%s\"}}";
                snprintf(before, sizeof(before), format, auth,
                    (lane == 2u ? desired : !desired) ? "true" : "false", channel);
                snprintf(after, sizeof(after), format, auth,
                    (lane == 1u ? !desired : desired) ? "true" : "false", channel);
                if (lane == 7u)
                    snprintf(before, sizeof(before),
                        "{%s,\"subscribeButtonRenderer\":{\"subscribed\":%s,"
                        "\"channelId\":\"UCdifferentabcdefghijkl\",\"serviceEndpoints\":[{"
                        "\"subscribeEndpoint\":{\"channelIds\":[\"%s\"]}}]}}",
                        auth, desired ? "true" : "false", channel);
                if (lane == 8u)
                    snprintf(before, sizeof(before),
                        "{%s,\"subscribeButtonRenderer\":{\"subscribed\":%s,\"serviceEndpoints\":[{"
                        "\"subscribeEndpoint\":{\"channelIds\":[\"%s\",\"UCdifferentabcdefghijkl\"]}}]}}",
                        auth, desired ? "true" : "false", channel);
                if (lane >= 9u)
                    snprintf(before, sizeof(before),
                        "{%s,\"subscribeButtonViewModel\":{\"channelId\":\"%s\",\"buttonText\":\"fixture\"}}",
                        auth, channel);
                if (lane == 10u)
                    snprintf(after, sizeof(after), "%s", before);
                if (lane == 11u)
                    snprintf(after, sizeof(after),
                        "{%s,\"subscribeButtonRenderer\":{\"channelId\":\"%s\",\"subscribed\":%s}}",
                        auth, channel, desired ? "false" : "true");
            }
            char mutation_state[512] = "{}";
            if (subscription && lane >= 9u && lane != 10u)
                snprintf(mutation_state, sizeof(mutation_state),
                    "{\"actions\":[{\"updateSubscribeButtonAction\":{\"channelId\":\"%s\",\"subscribed\":%s}}]}",
                    lane == 11u ? "UCdifferentabcdefghijkl" : channel,
                    (lane == 12u ? !desired : desired) ? "true" : "false");
            snprintf(stale, sizeof(stale), "%s", lane == 7u || lane == 9u || lane == 10u
                ? "{\"responseContext\":{\"mainAppWebResponseContext\":{\"loggedOut\":false}}}"
                : lane == 13u ? "{\"responseContext\":{\"mainAppWebResponseContext\":{\"loggedOut\":true}}}"
                : before);
            GoogleIdentityRecord records[] = {
                {.url=endpoint, .status=200, .content_type="text/html", .body=bootstrap},
                {.url=subscription ? "https://m.youtube.com/youtubei/v1/browse?key=fixture-key&prettyPrint=false"
                    : "https://m.youtube.com/youtubei/v1/playlist/get_add_to_playlist?key=fixture-key&prettyPrint=false",
                 .status=200, .content_type="application/json", .body=lane == 3u ? "{}" : before, .method="POST",
                 .set_cookie=rotate_channel ? "SAPISID=new-session; Secure; HttpOnly; Path=/" : NULL},
                {.url=mutation, .status=200, .content_type="application/json", .body=mutation_state, .method="POST"},
                {.url=subscription ? "https://m.youtube.com/youtubei/v1/browse?key=fixture-key&prettyPrint=false"
                    : "https://m.youtube.com/youtubei/v1/playlist/get_add_to_playlist?key=fixture-key&prettyPrint=false",
                 .status=200, .content_type="application/json",
                 .body=!subscription && lane >= 7u ? stale : after, .method="POST",
                 .failed=!subscription && lane == 14u},
                {.url="https://m.youtube.com/youtubei/v1/playlist/get_add_to_playlist?key=fixture-key&prettyPrint=false",
                 .status=200, .content_type="application/json", .body=lane == 9u || lane == 10u ? stale : after, .method="POST"},
                {.url="https://m.youtube.com/youtubei/v1/playlist/get_add_to_playlist?key=fixture-key&prettyPrint=false",
                 .status=200, .content_type="application/json", .body=lane == 10u ? stale : after, .method="POST"},
                {.url="https://m.youtube.com/youtubei/v1/playlist/get_add_to_playlist?key=fixture-key&prettyPrint=false",
                 .status=200, .content_type="application/json", .body=lane == 10u ? stale : after, .method="POST"}
            };
            /* A transport success without matching state must never confirm. */
            char fixture[128], error[256] = {0};
            size_t record_count = subscription ? 4u : 7u;
            CHECK(write_google_identity_replay(fixture, records, record_count)
                && fetch_trace_replay_begin(fixture, error, sizeof(error)));
            Budget budget; budget_init(&budget, 4u * MIB);
            BrowserSession session;
            CHECK(browser_session_init(&session, &budget, 512u * 1024u)
                && browser_session_cookie_set_http(&session, "https://m.youtube.com/",
                    "SAPISID=mock-session; Secure; HttpOnly; Path=/"));
            if (rotate_channel) {
                youtube_lite_set_channel_switching(&session, true);
                BrowserProviderChannel chosen = {.login = youtube_lite_session_login_identity(&session),
                    .auth_user = 2, .page_id = "333"};
                CHECK(youtube_lite_commit_channel(&session, &chosen));
            }
            YoutubeLiteFeedJob *job = youtube_lite_account_action_begin(&budget, &session,
                (YoutubeLiteAccountAction) action, subscription ? channel : "WL", "TFTEST00001",
                !subscription && lane == 12u ? 600 : 20000);
            CHECK(job != NULL);
            if (lane == 5u) browser_session_clear_site_data(&session, "https://m.youtube.com/");
            FetchPumpQuota quota = {.maximum_body_bytes=4096, .maximum_body_callbacks=4, .maximum_time_us=1000};
            YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
            bool waited = false;
            for (unsigned turn = 0; turn < 256u && status == YOUTUBE_LITE_LOAD_PENDING; turn++) {
                status = youtube_lite_feed_pump(job, &quota);
                YoutubeLiteAccountDiagnostics probe;
                CHECK(youtube_lite_account_diagnostics(job, &probe));
                if (!waited && probe.phase == 8u) {
                    waited = true;
                    unsigned requests = tilefinch_test_faults()->replayed_request_count;
                    for (unsigned idle = 0; idle < 10u; idle++)
                        CHECK(youtube_lite_feed_pump(job, &quota) == YOUTUBE_LITE_LOAD_PENDING);
                    CHECK(tilefinch_test_faults()->replayed_request_count == requests);
                    if (lane == 11u) browser_session_clear_site_data(&session, "https://m.youtube.com/");
                }
                clock += probe.phase == 8u ? 1000000u : 50000u;
            }
            bool success = lane == 0u || lane == 2u || lane == 6u || lane == 9u
                || (!subscription && (lane == 7u || lane == 8u));
            CHECK(status == (rotate_channel || lane == 5u || (!subscription && lane == 11u) ? YOUTUBE_LITE_LOAD_CANCELLED
                : success ? YOUTUBE_LITE_LOAD_SUCCEEDED : YOUTUBE_LITE_LOAD_FAILED));
            if (rotate_channel) CHECK(tilefinch_test_faults()->replayed_request_count == 2u);
            if (!rotate_channel && !subscription && lane >= 7u) {
                CHECK(waited == (lane <= 12u));
                CHECK(tilefinch_test_faults()->replayed_request_count == (lane == 7u || lane == 8u ? 5u
                    : lane == 9u ? 6u : lane == 10u ? 7u : 4u));
                unsigned edits = 0;
                for (unsigned i = 0; i < tilefinch_test_faults()->replayed_request_count; i++)
                    if (strstr(tilefinch_test_faults()->replayed_requests[i].url, "/browse/edit_playlist?")) edits++;
                CHECK(edits == 1u);
            }
            YoutubeLiteAccountDiagnostics diagnostics = {0};
            CHECK(youtube_lite_account_diagnostics(job, &diagnostics));
            if (!rotate_channel && !subscription && lane >= 7u)
                CHECK(diagnostics.rechecks == (lane == 7u || lane == 8u || lane == 11u || lane == 12u ? 1u
                    : lane == 9u ? 2u : lane == 10u ? 3u : 0u));
            if (success) {
                CHECK(diagnostics.status == 200 && diagnostics.bytes > 0
                    && diagnostics.phase == 9u
                    && diagnostics.submitted == (lane != 2u)
                    && (diagnostics.flags & (subscription
                        ? lane == 9u ? 1u << 27 : lane == 6u ? 32u : 16u : 4u)) != 0);
                CHECK(diagnostics.selection == (desired ? 1u : 2u));
            }
            youtube_lite_feed_destroy(job); browser_session_destroy(&session); fetch_trace_end();
            remove_records_replay(fixture, record_count);
            tilefinch_platform_set_services(NULL);
            CHECK(budget.current == 0 && budget.external_reserved == 0);
        }
    }
    return 0;
}

static int test_youtube_library_native_action(void)
{
    static const char watch[] = "<script>var ytInitialData='{}';</script>"
        "<script>var ytInitialPlayerResponse={\"videoDetails\":{\"videoId\":\"TFTEST00001\","
        "\"channelId\":\"UCabcdefghijklmnopqrstuv\",\"title\":\"Saved fixture\"}};</script>";
    static const char bootstrap[] = "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\",\"INNERTUBE_CLIENT_NAME\":\"MWEB\","
        "\"VISITOR_DATA\":\"fixture-visitor\",\"SESSION_INDEX\":0,\"LOGGED_IN\":true});</script>";
    static const char state[] = "{\"responseContext\":{\"mainAppWebResponseContext\":{\"loggedOut\":false}},"
        "\"playlistAddToOptionRenderer\":{\"playlistId\":\"WL\",\"containsSelectedVideos\":\"ALL\"}}";
    for (unsigned lane = 0; lane < 3u; lane++) {
        GoogleIdentityRecord records[] = {
            {.url="https://m.youtube.com/watch?v=TFTEST00001&bpctr=9999999999&has_verified=1",
             .status=200, .content_type="text/html", .body=watch},
            {.url="https://m.youtube.com/", .status=200, .content_type="text/html", .body=bootstrap},
            {.url="https://m.youtube.com/youtubei/v1/playlist/get_add_to_playlist?key=fixture-key&prettyPrint=false",
             .status=200, .content_type="application/json", .method="POST", .body=state}
        };
        char fixture[128], error[256] = {0};
        CHECK(write_google_identity_replay(fixture, records, 3u)
            && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        BrowserDeviceProfile device; browser_device_profile_psp3000(&device);
        BrowserConfig config; browser_config_init(&config, &device);
        config.memory_limit = 16u * MIB; config.resources.enabled = false;
        config.resources.web_fonts_enabled = false;
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine && browser_session_cookie_set_http(browser_engine_session(engine),
            "https://m.youtube.com/", "SAPISID=mock-session; Secure; HttpOnly; Path=/"));
        const char *url = "https://www.youtube.com/watch?v=TFTEST00001&tilefinch_view=details";
        if (lane == 2u) {
            static const char forged[] = "<a id=yt-watch-later-add data-yt-action=1 data-yt-target=WL "
                "data-yt-video=TFTEST00001 href='#tilefinch-account-action'>Add</a>";
            CHECK(browser_engine_commit_html(engine, url, forged, sizeof(forged) - 1u, true));
        } else CHECK(browser_engine_load_url(engine, url, true));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(browser_engine_render_frame(engine, NULL));
        lxb_dom_node_t *node = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "yt-watch-later-add");
        CHECK(node && browser_engine_focus_node(engine, node));
        uint64_t generation = nav->generation;
        int scroll = navigation_current(nav)->scroll_y;
        ControllerAction action;
        CHECK(browser_engine_activate(engine, &action));
        if (lane == 2u) CHECK(browser_engine_youtube_account_state(engine) == BROWSER_YOUTUBE_FEED_IDLE);
        else {
            CHECK(action.type == CONTROLLER_ACTION_CONTROL);
            if (lane == 1u) CHECK(browser_engine_cancel_network_work(engine, "fixture cancel") == 1u);
            for (unsigned turn = 0; turn < 256u && browser_engine_youtube_account_state(engine) == BROWSER_YOUTUBE_FEED_LOADING; turn++) {
                bool changed = false; (void) browser_engine_run_idle_work(engine, &changed);
            }
            CHECK(browser_engine_youtube_account_state(engine) == (lane == 0u
                ? BROWSER_YOUTUBE_FEED_CURRENT : BROWSER_YOUTUBE_FEED_FAILED));
            CHECK(nav->generation == generation && navigation_current(nav)->scroll_y == scroll
                && controller_focused_node(browser_engine_controller(engine)) == node);
        }
        Budget *budget = browser_engine_budget(engine);
        CHECK(browser_engine_shutdown(engine) && budget->current == 0);
        browser_engine_destroy(engine); fetch_trace_end(); remove_records_replay(fixture, 3u);
    }
    return 0;
}

static int test_youtube_like_action(void)
{
    static const char watch_url[] = "https://www.youtube.com/watch?v=TFTEST00001&tilefinch_view=details";
    static const char watch[] = "<script>var ytInitialData='{}';</script>"
        "<script>var ytInitialPlayerResponse={\"videoDetails\":{\"videoId\":\"TFTEST00001\","
        "\"title\":\"Like fixture\",\"lengthSeconds\":\"200\"}};</script>";
    static const char bootstrap[] = "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\",\"INNERTUBE_CLIENT_NAME\":\"MWEB\","
        "\"VISITOR_DATA\":\"fixture-visitor\",\"LOGGED_IN\":true});</script>";
    static const char *const responses[] = {
        "{\"actions\":[{\"updateToggleButtonStateCommand\":{\"buttonId\":\"like-button\",\"toggled\":true}}]}",
        "{\"actions\":[{\"updateToggleButtonStateCommand\":{\"buttonId\":\"like-button\",\"toggled\":false}}]}",
        "{\"error\":{\"code\":403}}", "{}"
    };
    for (unsigned lane = 0; lane < 11u; lane++) {
        bool replaced_session = lane >= 9u;
        GoogleIdentityRecord records[] = {
            {.url="https://m.youtube.com/watch?v=TFTEST00001&bpctr=9999999999&has_verified=1", .status=200, .content_type="text/html", .body=watch},
            {.url="https://m.youtube.com/", .status=200, .content_type="text/html", .body=bootstrap},
            {.url="https://m.youtube.com/youtubei/v1/like/like?key=fixture-key&prettyPrint=false",
             .status=200, .content_type="application/json", .body=responses[lane < 4 ? lane : 0], .method="POST"},
            {.url="https://m.youtube.com/", .status=200, .content_type="text/html", .body=bootstrap},
            {.url=replaced_session
                ? "https://m.youtube.com/youtubei/v1/like/like?key=fixture-key&prettyPrint=false"
                : "https://m.youtube.com/youtubei/v1/like/removelike?key=fixture-key&prettyPrint=false",
             .status=200, .content_type="application/json",
             .body=responses[lane == 8 || replaced_session ? 0 : 1], .method="POST"}
        };
        char fixture[128], error[256] = {0};
        CHECK(write_google_identity_replay(fixture, records, 5u));
        CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
        BrowserDeviceProfile device;
        browser_device_profile_psp3000(&device);
        BrowserConfig config;
        browser_config_init(&config, &device);
        config.memory_limit = 16u * MIB;
        config.resources.web_fonts_enabled = false;
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL);
        CHECK(browser_session_cookie_set_http(browser_engine_session(engine),
            "https://m.youtube.com/", "SAPISID=mock-session; Secure; HttpOnly; Path=/"));
        if (lane == 6) {
            static const char forged[] = "<a id=yt-like-action href='#tilefinch-like'>Like</a>"
                "<a id=yt-signout-action href='#tilefinch-signout'>Sign out</a>";
            CHECK(browser_engine_commit_html(engine, watch_url, forged, sizeof(forged)-1u, true));
        } else CHECK(browser_engine_load_url(engine, watch_url, true));
        /* A session can expire after the signed-in controls were built. */
        if (lane == 5) CHECK(browser_session_cookie_clear_domain(
            browser_engine_session(engine), "https://youtube.com/"));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(browser_engine_render_frame(engine, NULL));
        lxb_dom_node_t *like = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "yt-like-action");
        CHECK(like != NULL && browser_engine_focus_node(engine, like));
        if (lane == 0) {
            /* A failed departure does not replace the native controls. */
            uint64_t attempt = navigation_begin(nav);
            navigation_cancel(nav, attempt);
        }
        uint64_t generation = nav->generation;
        for (unsigned i = 0; i < 4u; i++) { bool changed = false; (void) browser_engine_run_idle_work(engine, &changed); }
        CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_IDLE);
        CHECK(browser_engine_focus_node(engine, like));
        ControllerAction action;
        CHECK(browser_engine_activate(engine, &action));
        if (lane == 6) {
            CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_IDLE);
            lxb_dom_node_t *signout = test_reader_find_id(
                lxb_dom_interface_node(nav->page.document.html), "yt-signout-action");
            CHECK(signout != NULL && browser_engine_focus_node(engine, signout)
                && browser_engine_activate(engine, &action));
            CHECK(youtube_lite_session_signed_in(browser_engine_session(engine)));
        }
        else {
            if (action.type != CONTROLLER_ACTION_CONTROL)
                fprintf(stderr, "like fixture lane=%u action=%d url=%s state=%d\n", lane,
                    action.type, action.url, browser_engine_youtube_like_state(engine));
            CHECK(action.type == CONTROLLER_ACTION_CONTROL);
            if (lane == 4) CHECK(browser_engine_cancel_network_work(engine, "test cancellation") == 1u);
            for (unsigned i = 0; i < 256u && browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_LOADING; i++) {
                bool changed = false; (void) browser_engine_run_idle_work(engine, &changed);
            }
            BrowserYoutubeFeedState expected = lane == 0 || lane >= 7 ? BROWSER_YOUTUBE_FEED_CURRENT
                : lane == 5 ? BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED : BROWSER_YOUTUBE_FEED_FAILED;
            if (browser_engine_youtube_like_state(engine) != expected)
                fprintf(stderr, "like fixture lane=%u state=%d expected=%d error=%s\n", lane,
                    browser_engine_youtube_like_state(engine), expected, nav->last_error);
            CHECK(browser_engine_youtube_like_state(engine) == expected);
            {bool changed=false;(void)browser_engine_run_idle_work(engine,&changed);}
            YoutubeLiteRatingDiagnostics rating = {0};
            CHECK(browser_engine_youtube_rating_diagnostics(engine, &rating));
            if (lane < 4u || lane >= 7u) {
                CHECK(rating.bootstrap_status == 200 && rating.api_status == 200
                    && rating.api_bytes == strlen(responses[lane < 4u ? lane : 0u])
                    && rating.phase == 4u);
                CHECK(((rating.response_flags & 1u) != 0u) == (lane != 2u));
                CHECK(((rating.response_flags & 8u) != 0u) == (lane == 2u));
            }
            CHECK(youtube_notice_is_single_run(&nav->page.layout, "yt-like-status",
                expected == BROWSER_YOUTUBE_FEED_CURRENT ? "Video liked."
                : expected == BROWSER_YOUTUBE_FEED_SIGN_IN_REQUIRED ? "Sign in to like this video."
                : "Like failed - select Like to retry."));
            CHECK(nav->generation == generation);
            if (lane == 0 || lane >= 7) {
                CHECK(browser_engine_youtube_like_selected(engine));
                CHECK(browser_engine_focus_node(engine, like) && browser_engine_activate(engine, &action));
                CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_CURRENT);
            }
            if (replaced_session) {
                CHECK(browser_session_cookie_set_http(browser_engine_session(engine),
                    "https://m.youtube.com/", "SAPISID=mock-replacement; Secure; HttpOnly; Path=/"));
                if (lane == 10u) {
                    bool changed = false;
                    (void) browser_engine_run_idle_work(engine, &changed);
                    CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_IDLE);
                }
                CHECK(browser_engine_focus_node(engine, like) && browser_engine_activate(engine, &action));
                CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_LOADING);
                for (unsigned i = 0; i < 256u && browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_LOADING; i++) {
                    bool changed = false; (void) browser_engine_run_idle_work(engine, &changed);
                }
                CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_CURRENT
                    && nav->generation == generation);
            } else if (lane == 0 || lane >= 7) {
                lxb_dom_node_t *account = test_reader_find_id(
                    lxb_dom_interface_node(nav->page.document.html), "yt-watch-account");
                CHECK(account && browser_engine_focus_node(engine, account->first_child)
                    && browser_engine_activate(engine, &action));
                lxb_dom_node_t *unlike = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "yt-unlike-action");
                CHECK(unlike != NULL && browser_engine_focus_node(engine, unlike));
                CHECK(browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_CONTROL);
                CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_LOADING);
                CHECK(!browser_engine_youtube_like_selected(engine));
                if (lane == 7) CHECK(browser_engine_cancel_network_work(engine, "unlike cancellation") == 1u);
                for (unsigned i = 0; i < 256u && browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_LOADING; i++) {
                    bool changed = false; (void) browser_engine_run_idle_work(engine, &changed);
                }
                CHECK(browser_engine_youtube_like_state(engine) == (lane == 0
                    ? BROWSER_YOUTUBE_FEED_CURRENT : BROWSER_YOUTUBE_FEED_FAILED));
                CHECK(nav->generation == generation);
            }
        }
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
        fetch_trace_end();
        remove_records_replay(fixture, 5u);
    }
    return 0;
}

/* A /live/ID page is built from watch?v=ID, and Like rates that video:
   the confirmation is an entity update keyed to TFTEST00001 alone. */
static int test_youtube_like_canonical_link(void)
{
    static const char live_url[] = "https://www.youtube.com/live/TFTEST00001?tilefinch_view=details";
    static const char watch[] = "<script>var ytInitialData='{}';</script>"
        "<script>var ytInitialPlayerResponse={\"videoDetails\":{\"videoId\":\"TFTEST00001\","
        "\"title\":\"Like fixture\",\"lengthSeconds\":\"200\"}};</script>";
    static const char bootstrap[] = "<script>ytcfg.set({\"INNERTUBE_API_KEY\":\"fixture-key\","
        "\"INNERTUBE_CONTEXT_CLIENT_VERSION\":\"fixture-version\",\"INNERTUBE_CLIENT_NAME\":\"MWEB\","
        "\"VISITOR_DATA\":\"fixture-visitor\",\"LOGGED_IN\":true});</script>";
    /* likeStatusEntity key: protobuf field 2 holding "TFTEST00001". */
    static const char liked[] = "{\"frameworkUpdates\":{\"entityBatchUpdate\":{\"mutations\":[{"
        "\"payload\":{\"likeStatusEntity\":{\"key\":\"EgtURlRFU1QwMDAwMQ==\","
        "\"likeStatus\":\"LIKE\"}}}]}}}";
    GoogleIdentityRecord records[] = {
        {.url="https://m.youtube.com/watch?v=TFTEST00001&bpctr=9999999999&has_verified=1", .status=200, .content_type="text/html", .body=watch},
        {.url="https://m.youtube.com/", .status=200, .content_type="text/html", .body=bootstrap},
        {.url="https://m.youtube.com/youtubei/v1/like/like?key=fixture-key&prettyPrint=false",
         .status=200, .content_type="application/json", .body=liked, .method="POST"}
    };
    char id[YOUTUBE_VIDEO_ID_CAPACITY];
    CHECK(youtube_lite_watch_video_id(live_url, id) && strcmp(id, "TFTEST00001") == 0);
    CHECK(youtube_lite_watch_video_id("https://www.youtube.com/embed/TFTEST00002", id)
        && strcmp(id, "TFTEST00002") == 0);
    CHECK(youtube_lite_watch_video_id("http://www.youtube.com/watch?v=TFTEST00003", id)
        && strcmp(id, "TFTEST00003") == 0);
    CHECK(!youtube_lite_watch_video_id("https://www.youtube.com/live/", id));
    char fixture[128], error[256] = {0};
    CHECK(write_google_identity_replay(fixture, records, 3u));
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    config.memory_limit = 16u * MIB;
    config.resources.web_fonts_enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_session_cookie_set_http(browser_engine_session(engine),
        "https://m.youtube.com/", "SAPISID=mock-session; Secure; HttpOnly; Path=/"));
    CHECK(browser_engine_load_url(engine, live_url, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(browser_engine_render_frame(engine, NULL));
    lxb_dom_node_t *like = test_reader_find_id(lxb_dom_interface_node(nav->page.document.html), "yt-like-action");
    CHECK(like != NULL && browser_engine_focus_node(engine, like));
    ControllerAction action;
    CHECK(browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_CONTROL);
    CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_LOADING);
    for (unsigned i = 0; i < 256u && browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_LOADING; i++) {
        bool changed = false; (void) browser_engine_run_idle_work(engine, &changed);
    }
    CHECK(browser_engine_youtube_like_state(engine) == BROWSER_YOUTUBE_FEED_CURRENT);
    CHECK(browser_engine_youtube_like_selected(engine));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    fetch_trace_end();
    remove_records_replay(fixture, 3u);
    return 0;
}

static int test_youtube_missing_initial_data_terminates(void)
{
    static const char url[] =
        "https://www.youtube.com/watch?v=TFTEST00001";
    static const char fixture[] =
        TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-site-adapter-youtube-no-initial-data";
    Budget budget;
    budget_init(&budget, 16u * MIB);
    BrowserSession session;
    char error[256] = {0};
    CHECK(browser_session_init(&session, &budget, 512u * 1024u)
          && fetch_trace_replay_begin(fixture, error, sizeof(error)));
    YoutubeLiteLoadJob *job = youtube_lite_load_begin(
        &budget, &session, url, 1u * MIB, 1000, error, sizeof(error));
    CHECK(job != NULL);
    FetchPumpQuota quota = {
        .maximum_body_bytes = 4096,
        .maximum_body_callbacks = 4,
        .maximum_time_us = 1000
    };
    /* Generous relative to the work actually required: the body is a single
       sub-slice read, so a correct job settles in a handful of pumps.  The
       livelock reproduces as this loop running out. */
    enum { PUMP_LIMIT = 256 };
    YoutubeLiteLoadStatus status = YOUTUBE_LITE_LOAD_PENDING;
    size_t pumps = 0;
    for (; pumps < PUMP_LIMIT; pumps++) {
        status = youtube_lite_load_pump(job, &quota);
        if (status != YOUTUBE_LITE_LOAD_PENDING) break;
    }
    CHECK(pumps < PUMP_LIMIT
          && status != YOUTUBE_LITE_LOAD_PENDING
          && youtube_lite_load_status(job) == status);
    youtube_lite_load_destroy(job);
    fetch_trace_end();
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && budget.external_reserved == 0);
    return 0;
}
