/* Link the static device adapter, not the shared desktop library. Drive
   public operations against synthetic documents and staged boot options. */
#include "device_view_fixture.h"
#include "tilefinch/device.h"
#include "tilefinch/browser_watchdog.h"
#include "tilefinch/platform.h"
#include "tilefinch/page_services.h"
#include "tilefinch/youtube_adapter.h"
#include "tilefinch/runtime_services.h"
#include "tilefinch/storage.h"
#include "tilefinch/display_device.h"
#include "tilefinch/view_tabs.h"
#include <stdio.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { fprintf(stderr, "line %d: %s\n", __LINE__, #e); return 1; } } while (0)

static int device_boot(void)
{
    TilefinchDeviceSetup *setup = NULL;
    size_t file_limit = 42;
    TilefinchDeviceOptions o = {
        .policy = (TilefinchDevicePolicy)99, .memory_bytes = 32u << 20,
        .heap_bytes = 5u << 20, .app_heap_bytes = 9u << 20,
        .scripts = 8, .script_bytes = 65536, .script_file_bytes = 131072,
        .script_timeout_ms = 1000
    };
    CHECK(tilefinch_prepare_device(&o, &setup, &file_limit) == TILEFINCH_SETUP_POLICY);
    CHECK(!setup && !file_limit);
    o.policy = TILEFINCH_DEVICE_REALISTIC;
    CHECK(tilefinch_prepare_device(&o, &setup, NULL) == TILEFINCH_SETUP_FONTS && !setup);
    char cache[2048];
    memset(cache, 'x', sizeof(cache) - 1);
    cache[sizeof(cache) - 1] = 0;
    o.cache_directory = cache;
    CHECK(tilefinch_prepare_device(&o, &setup, NULL) == TILEFINCH_SETUP_POLICY && !setup);
    strcpy(cache, "test-cache");
    o.sans = "staged.ttf";
    CHECK(tilefinch_prepare_device(&o, &setup, &file_limit) == TILEFINCH_SETUP_OK);
    CHECK(setup && file_limit == o.script_bytes);
    tilefinch_discard_device(setup);
    CHECK(tilefinch_prepare_device(&o, &setup, &file_limit) == TILEFINCH_SETUP_OK);
    cache[0] = 0;
    TilefinchView *v = tilefinch_open_device(setup, NULL, 0);
    CHECK(v && tilefinch_view_allocator(v)->limit == o.memory_bytes);
    const BrowserConfig *c = browser_engine_config(tilefinch_view_engine(v));
    CHECK(!strcmp(c->script_cache_dir, "test-cache") && c->javascript.maximum_file_bytes == file_limit);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static int page_services(void)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_STRICT));
    TilefinchView *v = tilefinch_device_create(&config, NULL, 0);
    CHECK(v);
    const char html[] = "<title>Form</title><h1>Form</h1><input value=first>"
        "<input value=second><div style='height:1000px'></div><h2>End</h2>";
    CHECK(tilefinch_view_load_html(v, "https://example.test/form", html, sizeof(html)-1));
    TilefinchPageSnapshot page;
    TilefinchInteraction info;
    CHECK(tilefinch_view_page_snapshot(v, &page, &info));
    CHECK(info.document && !strcmp(page.title, "Form") && page.maximum_scroll_y > 0);
    TilefinchEntryText entry;
    CHECK(tilefinch_view_entry_text(v, &entry) && !strcmp(entry.url, page.url));
    CHECK(tilefinch_view_document_matches(v, entry.url));
    CHECK(tilefinch_view_document_entry(v, entry.url, sizeof(entry.url)) == info.document);
    CHECK(!tilefinch_view_embed_active(v));
    TilefinchMediaAccess *media = tilefinch_view_media_access(v);
    CHECK(media && tilefinch_media_budget(media) == browser_engine_budget(tilefinch_view_engine(v)));
    CHECK(tilefinch_media_policy(media));
    CHECK(tilefinch_media_focus(media) == TILEFINCH_PAGE_MEDIA_NONE);
    CHECK(!tilefinch_media_publish(media, info.document + 1, 1, SCRIPT_MEDIA_STATE_PLAYING, 1, 2));
    tilefinch_media_network(media, "native media");
    CHECK(browser_engine_page_network_held(tilefinch_view_engine(v)));
    tilefinch_media_network(media, NULL);
    CHECK(!browser_engine_page_network_held(tilefinch_view_engine(v)));
    TilefinchAction action;
    CHECK(tilefinch_view_embed_step(v, false, NULL, &action) == TILEFINCH_EMBED_IDLE);
    CHECK(!tilefinch_view_video_preview_play(v, &action));
    YoutubeLoginBinding binding = {0};
    CHECK(!tilefinch_view_login_events(&binding, v));
    CHECK(tilefinch_view_login_offer(&binding, v, TILEFINCH_OFFER_SETTINGS));
    CHECK(!tilefinch_view_login_offer(&binding, v, TILEFINCH_OFFER_BOUND));
    CHECK(tilefinch_view_login_offer(&binding, v, TILEFINCH_OFFER_DISMISS));
    CHECK(!tilefinch_view_login_continuation(v));
    CHECK(!tilefinch_view_login_report(v, entry.url, sizeof(entry.url)) && !entry.url[0]);
    CHECK(tilefinch_view_prepare_press(v) == TILEFINCH_PRESS_FOCUSED);
    CHECK(tilefinch_view_prepare_press(v) == TILEFINCH_PRESS_READY);
    TilefinchFocusRect focus;
    CHECK(tilefinch_view_visible_focus(v, &focus) && focus.width > 0 && focus.height > 0);
    TilefinchField original, second;
    char value[64];
    CHECK(tilefinch_view_field(v, TILEFINCH_FIELD_CURRENT, &original));
    CHECK(tilefinch_view_field_value(v, &original, value, sizeof(value)));
    CHECK(!strcmp(value, "first"));
    CHECK(browser_engine_focus_move(tilefinch_view_engine(v), true));
    bool submit = true;
    CHECK(!tilefinch_view_commit_field(v, &original, "stale", 5, true, &submit) && !submit);
    CHECK(tilefinch_view_field(v, TILEFINCH_FIELD_CURRENT, &second));
    CHECK(tilefinch_view_field_value(v, &second, value, sizeof(value)) && !strcmp(value, "second"));
    CHECK(tilefinch_view_commit_field(v, &second, "edited", 6, true, &submit) && submit);
    CHECK(!tilefinch_view_commit_field(v, &second, "twice", 5, true, &submit) && !submit);
    CHECK(tilefinch_view_field(v, TILEFINCH_FIELD_CURRENT, &second));
    CHECK(tilefinch_view_field_value(v, &second, value, sizeof(value)) && !strcmp(value, "edited"));
    CHECK(tilefinch_view_resize(v, 272, 480));
    CHECK(tilefinch_view_visible_focus(v, &focus));
    CHECK(tilefinch_view_field(v, TILEFINCH_FIELD_CURRENT, &second));
    CHECK(tilefinch_view_field_value(v, &second, value, sizeof(value)) && !strcmp(value, "edited"));
    CHECK(tilefinch_view_resize(v, 480, 272));
    CHECK(tilefinch_view_visible_focus(v, &focus));
    bool changed;
    CHECK(tilefinch_view_request_scroll(v, TILEFINCH_SCROLL_EDGE, 1, &changed) && changed);
    CHECK(tilefinch_view_page_snapshot(v, &page, NULL) && page.scroll_y == page.maximum_scroll_y);
    CHECK(!tilefinch_view_visible_focus(v, &focus));
    CHECK(tilefinch_view_request_scroll(v, TILEFINCH_SCROLL_PAGE, -1, &changed) && changed);
    unsigned percent = 99;
    const PageToolsView *tools = tilefinch_view_tools(v, false, &percent);
    CHECK(tools && tools->outline && tools->outline->count == 2 && !percent);
    tilefinch_view_dismiss_tools(v);
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static bool reopen_native(const char *url, const char *title, void *context)
{
    unsigned *calls = context;
    return ++*calls > 1 && url && title;
}

static int journey(BrowserPspMemoryProfile profile)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, profile));
    config.resources.enabled = false;
    char error[256] = {0};
    TilefinchView *v = tilefinch_device_create(&config, error, sizeof(error));
    CHECK(v);
    BrowserEngine *e = tilefinch_view_engine(v);
    CHECK(e && browser_engine_budget(e)->limit == config.memory_limit);
    CHECK(!tilefinch_device_create(&config, error, sizeof(error)));
    CHECK(tilefinch_view_engine(v) == e);
    CHECK(!tilefinch_view_settings(v));
    CHECK(!tilefinch_view_use_image_preferences(v));
    CHECK(tilefinch_view_open_profile(v, NULL) && !tilefinch_view_open_profile(v, NULL));
    const char *missing = "missing-device-view-snapshot.dat";
    size_t idle_bytes = browser_engine_budget(e)->current;
    CHECK(!tilefinch_view_restore_begin(v, missing, (TilefinchSnapshotKind)3, 0));
    CHECK(tilefinch_view_restore_begin(v, missing, TILEFINCH_SNAPSHOT_LOCAL, 0));
    CHECK(browser_engine_budget(e)->current > idle_bytes);
    CHECK(!tilefinch_view_restore_begin(v, missing, TILEFINCH_SNAPSHOT_CACHE, 0));
    CHECK(!tilefinch_view_snapshot_can_save(v, missing, false));
    tilefinch_view_cancel_restore(v);
    CHECK(browser_engine_budget(e)->current == idle_bytes);
    CHECK(tilefinch_view_restore_step(v, 4096).unread);
    CHECK(tilefinch_view_restore_begin(v, missing, TILEFINCH_SNAPSHOT_CACHE, 0));
    TilefinchSnapshotResult snapshot = tilefinch_view_restore_step(v, 4096);
    CHECK(snapshot.missing && !snapshot.ok && !snapshot.pending && !snapshot.unread);
    CHECK(browser_engine_budget(e)->current == idle_bytes);
    const char *url = "https://example.test/story";
    const char html[] = "<title>Story</title><h1>Article</h1><p>apple apple</p>"
        "<div style='height:900px'></div><h2>Part two</h2>";
    CHECK(browser_engine_commit_html(e, url, html, sizeof(html)-1, true));
    CHECK(tilefinch_view_bookmark(v, url, "Story"));
    TilefinchSettings *settings = tilefinch_view_settings(v);
    CHECK(settings && tilefinch_settings_has_bookmark(settings, url));
    CHECK(tilefinch_view_use_image_preferences(v));
    CHECK(tilefinch_view_set_blocker(v, CONTENT_BLOCKER_OFF, NULL));
    CHECK(!tilefinch_view_set_blocker(v, CONTENT_BLOCKER_CUSTOM, missing));
    ContentBlockerMetrics blocker;
    CHECK(tilefinch_settings_content_blocker_mode(settings) == CONTENT_BLOCKER_OFF &&
          tilefinch_view_blocker_stats(v, &blocker) && blocker.mode == CONTENT_BLOCKER_OFF);
    tilefinch_settings_set_content_blocker_mode(settings, CONTENT_BLOCKER_CUSTOM);
    CHECK(tilefinch_view_start_blocker(v, missing) == CONTENT_BLOCKER_BASIC);
    CHECK(tilefinch_settings_content_blocker_mode(settings) == CONTENT_BLOCKER_CUSTOM);
    CHECK(tilefinch_view_set_blocker(v, CONTENT_BLOCKER_BASIC, NULL));
    CHECK(tilefinch_view_set_paywall_scripts(v, false));
    CHECK(!tilefinch_settings_content_blocker_paywall_scripts(settings));
    CHECK(tilefinch_settings_edit_bookmark(settings, 0, "An article", "News"));
    TilefinchPageRecord bookmark;
    CHECK(tilefinch_view_bookmarks(v, &bookmark, 1) == 1
          && !strcmp(bookmark.title, "An article") && !strcmp(bookmark.group, "News"));
    TilefinchSettingsDocument document;
    CHECK(!tilefinch_settings_document(settings, (TilefinchSettingsCollection)99, &document)
          && !document.html && !document.length);
    size_t before = browser_engine_budget(e)->current;
    CHECK(tilefinch_settings_document(settings, TILEFINCH_SETTINGS_BOOKMARKS, &document)
          && document.length && strstr(document.html, "An article")
          && browser_engine_budget(e)->current > before);
    tilefinch_settings_release_document(settings, &document);
    CHECK(!document.html && !document.length && browser_engine_budget(e)->current == before);
    CHECK(tilefinch_view_forget_page(v, url, true));
    CHECK(settings == tilefinch_view_settings(v) && !tilefinch_settings_has_bookmark(settings, url));
    CHECK(tilefinch_view_start_tabs(v, NULL) == TILEFINCH_TABS_CREATED);
    CHECK(tilefinch_view_start_tabs(v, NULL) == TILEFINCH_TABS_UNAVAILABLE);
    CHECK(tilefinch_view_queue_url(v, "https://example.test/later", NULL));
    CHECK(tilefinch_view_tab_list(v).count == 2 && tilefinch_view_tab_info(v, 1).queued);
    CHECK(tilefinch_view_capture_tab(v) && tilefinch_view_tabs(v, NULL, 0) == 2);
    CHECK(!tilefinch_view_dispatch_input(v, &(TilefinchPageInput){
        .kind = TILEFINCH_INPUT_FOCUS_AT, .x = 480}, NULL, NULL));
    TilefinchFindResult result;
    CHECK(tilefinch_view_find(v, "apple", 0, &result) && result.count == 2);
    CHECK(tilefinch_view_find(v, NULL, 1, &result) && result.selected == 1);
    CHECK(tilefinch_view_find(v, NULL, 0, &result) && !strcmp(result.query, "apple"));
    CHECK(tilefinch_view_find(v, "", 0, &result) && !result.count && !result.query[0]);
    CHECK(!strcmp(tilefinch_view_tab_info(v, 0).query, "apple"));
    TilefinchOutline outline;
    CHECK(tilefinch_view_outline(v, NULL, 0, &outline) && outline.count == 2);
    CHECK(tilefinch_view_jump(v, 1) && tilefinch_view_jump_back(v));
    CHECK(tilefinch_view_zoom(v, 125) && browser_engine_page_zoom(e) == 125);
    uint64_t serial = browser_engine_render_shell_serial(e);
    bool changed;
    CHECK(tilefinch_view_update_zoom(v, 100, &changed) && browser_engine_page_zoom(e) == 100);
    CHECK(changed == (serial != browser_engine_render_shell_serial(e)));
    CHECK(tilefinch_view_load_html(v, "https://example.test/next", html, sizeof(html)-1));
    TilefinchLoadReport report;
    TilefinchBlockNotice notice;
    CHECK(tilefinch_view_load_report(v, &report) && !report.cancelled && !report.images_loaded);
    CHECK(!tilefinch_view_block_notice(v, &notice) && !notice.site[0]);
    char previous[128];
    CHECK(tilefinch_view_history_target(v, false, previous, sizeof(previous)));
    CHECK(!strcmp(previous, url));
    unsigned calls = 0;
    CHECK(tilefinch_view_reopen_history(v, -1, "https://example.test/mismatch", false,
          reopen_native, &calls) == TILEFINCH_HISTORY_UNAVAILABLE && !calls);
    CHECK(tilefinch_view_reopen_history(v, -1, url, false, reopen_native, &calls)
          == TILEFINCH_HISTORY_OPEN_FAILED && calls == 1);
    CHECK(tilefinch_view_history_target(v, false, previous, sizeof(previous)) && !strcmp(previous, url));
    CHECK(tilefinch_view_reopen_history(v, -1, url, false, reopen_native, &calls)
          == TILEFINCH_HISTORY_OPENED);
    CHECK(tilefinch_view_current_url(v, previous, sizeof(previous)) && !strcmp(previous, url));
    CHECK(tilefinch_view_document_url(v, previous, sizeof(previous))
          && !strcmp(previous, "https://example.test/next"));
    CHECK(tilefinch_view_reopen_history(v, 1, "https://example.test/next", false,
          reopen_native, &calls) == TILEFINCH_HISTORY_OPENED);
    CHECK(tilefinch_view_history_html(v, false, url, html, sizeof(html)-1));
    CHECK(tilefinch_view_selection_begin(v, 0, 0));
    CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){0}) == TILEFINCH_NAV_FAILED);
    CHECK(tilefinch_view_selection(v, NULL)); /* Rejected departure keeps the incumbent. */
    CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){
        .url = "https://example.test/cancel", .maximum_bytes = 65536,
        .timeout_ms = 10000, .record_history = true}) == TILEFINCH_NAV_LOADING);
    CHECK(!tilefinch_view_selection(v, NULL));
    CHECK(tilefinch_view_work(v, TILEFINCH_WORK_LOADING));
    CHECK(!tilefinch_view_resize(v, 272, 480));
    CHECK(!tilefinch_view_retry_address(v, previous, 5) && !previous[0]);
    CHECK(tilefinch_view_retry_address(v, previous, sizeof(previous))
          && !strcmp(previous, "https://example.test/cancel"));
    CHECK(tilefinch_view_schedule(v, true, true) == TILEFINCH_SCHEDULE_SUSPENDED);
    TilefinchFrame frame = {0};
    CHECK(tilefinch_view_paint(v, NULL, NULL, &frame) == TILEFINCH_PAINT_PENDING && !frame.pixels);
    size_t absent = 1;
    CHECK(!tilefinch_view_compose_resident(v, &absent, &frame) && !absent && !frame.pixels);
    CHECK(tilefinch_view_stop_navigation(v, "cancel") == TILEFINCH_NAV_CANCELLED);
    CHECK(!tilefinch_view_retry_address(v, previous, sizeof(previous)));
    CHECK(tilefinch_view_work(v, TILEFINCH_WORK_PAINT));
    TilefinchCancellation latch;
    tilefinch_cancellation_init(&latch);
    tilefinch_cancellation_request(&latch);
    CHECK(tilefinch_view_paint(v, NULL, &latch, &frame) == TILEFINCH_PAINT_CANCELLED);
    CHECK(!frame.pixels && !tilefinch_view_work(v, TILEFINCH_WORK_PAINT));
    CHECK(tilefinch_view_schedule(v, true, true) == TILEFINCH_SCHEDULE_RUNNABLE);
    TilefinchPaintSlice slice = {2000, 12000, 1, 48};
    TilefinchPaint status = TILEFINCH_PAINT_PENDING;
    for (unsigned i = 0; i < 128 && status == TILEFINCH_PAINT_PENDING; ++i) {
        status = tilefinch_view_paint(v, &slice, NULL, &frame);
        CHECK((frame.pixels != NULL) == (status == TILEFINCH_PAINT_READY));
    }
    CHECK(status == TILEFINCH_PAINT_READY && frame.width == 480 && frame.height == 272);
    CHECK(tilefinch_view_schedule(v, true, true) == TILEFINCH_SCHEDULE_RUNNABLE);
    tilefinch_view_discard_paint(v);
    CHECK(tilefinch_view_paint(v, NULL, NULL, &frame) == TILEFINCH_PAINT_IDLE && !frame.pixels);
    CHECK(tilefinch_view_begin_load(v, (TilefinchLoad){
        .url = "https://example.test/watch", .maximum_bytes = 65536,
        .timeout_ms = 10000, .record_history = true}) == TILEFINCH_NAV_LOADING);
    TilefinchNavigationClock clock = {.paused_us = BROWSER_NAVIGATION_STALL_US};
    CHECK(tilefinch_view_supervise_navigation(v, &clock, BROWSER_NAVIGATION_STALL_US, 0)
          == TILEFINCH_NAV_LOADING);
    CHECK(tilefinch_view_supervise_navigation(v, &clock, 2 * BROWSER_NAVIGATION_STALL_US, 0)
          == TILEFINCH_NAV_FAILED);
    CHECK(tilefinch_view_stop_navigation(v, "late") == TILEFINCH_NAV_FAILED);
    CHECK(tilefinch_view_location(v, previous, sizeof(previous)) && !strcmp(previous, url));
    CHECK(tilefinch_view_find(v, "apple", 0, &result) && result.count == 2);
    BrowserBasicDefault fallback = {0};
    CHECK(tilefinch_view_begin_policy(v, &fallback, url, "GET"));
    tilefinch_view_abandon_policy(v, &fallback);
    uint64_t prompt = tilefinch_view_script_prompt(v, false);
    CHECK(prompt && !tilefinch_view_answer_scripts(v, prompt, true, true));
    uint64_t next = tilefinch_view_script_prompt(v, true);
    CHECK(next && next != prompt && !tilefinch_view_answer_scripts(v, prompt, false, true));
    CHECK(!tilefinch_view_prepare_reclaim(v, 0));
    CHECK(tilefinch_view_prepare_reclaim(v, SIZE_MAX));
    bool mutated = true;
    CHECK(!tilefinch_view_run_scripts(v, 1, 1, &mutated) && !mutated);
    for (unsigned i = 0; i < 16 && tilefinch_view_reclaim_pending(v); ++i) {
        TilefinchReclaimProgress progress;
        bool done = tilefinch_view_pump_reclaim(v, &progress);
        CHECK(done != tilefinch_view_reclaim_pending(v) && progress.target == SIZE_MAX);
    }
    CHECK(!tilefinch_view_reclaim_pending(v));
    CHECK(tilefinch_view_location(v, previous, sizeof(previous)) && !strcmp(previous, url));
    CHECK(tilefinch_view_find(v, "apple", 0, &result) && result.count == 2);
    CHECK(!tilefinch_view_completion(v, TILEFINCH_COMPLETION_SCROLL, 0));
    CHECK(!tilefinch_view_completion(v, TILEFINCH_COMPLETION_RUNNING, 0));
    CHECK(!tilefinch_view_prepare_fonts(v, TILEFINCH_FONT_NAVIGATION, url));
    CHECK(!tilefinch_view_publish_gamepad(v, NULL));
    BrowserReadingStyle style = {.url = url, .mode = BROWSER_READING_NORMAL,
        .font_percent = 100, .normal_zoom = 100};
    CHECK(tilefinch_view_reading_style(v, TILEFINCH_STYLE_STAGE, &style, NULL));
    CHECK(!tilefinch_view_reading_style(v, TILEFINCH_STYLE_ACTIVATE, NULL, NULL));
    CHECK(tilefinch_view_reading_style(v, TILEFINCH_STYLE_STAGE, NULL, NULL));
    CHECK(tilefinch_view_clear_display(v, 0) && tilefinch_view_render_initial(v));
    TilefinchDisplayBuffer surface;
    CHECK(tilefinch_view_surface(v, &surface) && surface.frame && surface.width == 480 &&
          surface.height == 272 && surface.stride == 480 && surface.frame_pixels >= 480 * 272);
    CHECK(tilefinch_view_set_mode(v, TILEFINCH_PAGE_BASIC));
    const uint16_t *base = surface.frame;
    CHECK(!tilefinch_view_resize(v, 272, 481));
    browser_engine_test_refuse_next_render_shell_init();
    CHECK(!tilefinch_view_resize(v, 272, 480));
    CHECK(tilefinch_view_surface(v, &surface) && surface.width == 480 &&
          surface.height == 272 && surface.frame == base);
    CHECK(tilefinch_view_resize(v, 272, 480));
    CHECK(tilefinch_view_surface(v, &surface) && surface.width == 272 &&
          surface.height == 480 && surface.stride == 272 && surface.frame == base);
    CHECK(tilefinch_view_render_initial(v));
    CHECK(tilefinch_view_mode(v) == TILEFINCH_PAGE_BASIC);
    CHECK(tilefinch_view_resize(v, 480, 272) && tilefinch_view_render_initial(v));
    CHECK(tilefinch_view_surface(v, &surface) && surface.frame == base && surface.stride == 480);
    CHECK(tilefinch_view_restore_begin(v, missing, TILEFINCH_SNAPSHOT_LOCAL, 0));
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static int portrait_article(void)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_STRICT));
    config.resources.enabled = false;
    TilefinchView *v = tilefinch_device_create(&config, NULL, 0);
    CHECK(v);
    const char *url = "https://example.test/walk";
    char html[8192] = "<meta name=viewport content='width=device-width'>"
        "<title>A walk along the river</title><main><article><h1>A walk along the river</h1>";
    for (int i = 0; i < 32; ++i)
        snprintf(html + strlen(html), sizeof(html) - strlen(html),
            "<p>At crossing %d, follow the footpath past the small bridge. "
            "Take the narrow trail on the other side, keeping the river on your left.</p>", i);
    strcat(html, "</article></main>");
    CHECK(tilefinch_view_load_html(v, url, html, strlen(html)));
    NavigationSession *nav = browser_engine_navigation(tilefinch_view_engine(v));
    for (int reader = 0; reader <= 1; ++reader) {
        if (reader) CHECK(tilefinch_view_set_mode(v, TILEFINCH_PAGE_READER));
        int original = nav->page.layout.height;
        CHECK(navigation_set_scroll(nav, original / 2));
        CHECK(tilefinch_view_resize(v, 272, 480));
        CHECK(nav->viewport.css_width == 272 && nav->viewport.css_height == 480);
        CHECK(nav->page.layout.height > original && navigation_current(nav)->scroll_y > original / 2);
        CHECK(tilefinch_view_render_initial(v));
        CHECK(tilefinch_view_resize(v, 480, 272));
        CHECK(tilefinch_view_mode(v) == (reader ? TILEFINCH_PAGE_READER : TILEFINCH_PAGE_NORMAL));
        CHECK(abs(navigation_current(nav)->scroll_y - original / 2) < 60);
    }
    CHECK(tilefinch_view_destroy(v));
    return 0;
}

static bool present(void *user, const uint16_t *pixels, size_t w, size_t h, size_t stride)
{
    if (!pixels || w != 480 || h != 272 || stride != w) return false;
    ++*(unsigned *)user;
    return true;
}

static int streaming(const char *fixture)
{
    BrowserConfig config;
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_STRICT));
    config.javascript.enabled = false;
    config.resources.enabled = true;
    char error[256] = {0};
    TilefinchView *v = tilefinch_device_create(&config, error, sizeof(error));
    CHECK(v);
    unsigned presented = 0;
    TilefinchPlatformServices services = {.context = &presented, .present_rgb565 = present};
    tilefinch_platform_set_services(&services);
    NavigationSession *nav = browser_engine_navigation(tilefinch_view_engine(v));
    navigation_set_stream_delivery(nav, 512, 0, 0, 0, 0, 0);
    TilefinchWorkLimits limits;
    tilefinch_work_limits_init(&limits);
    limits.fetch_bytes = limits.parser_bytes = 512;
    CHECK(tilefinch_view_set_work_limits(v, &limits));
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error)));
    CHECK(tilefinch_view_navigate(v, "https://preview-scroll-ahead.test/document"));
    TilefinchPreview preview = {0};
    for (unsigned i = 0; i < 4096 && !tilefinch_view_preview(v, &preview); ++i)
        if (tilefinch_view_pump_navigation(v, NULL) != TILEFINCH_NAV_LOADING) {
            fprintf(stderr, "early end at %u, presents %u: %s\n", i, presented,
                    browser_engine_last_error(tilefinch_view_engine(v)));
            return 1;
        }
    CHECK(presented && preview.ready && preview.pixels && preview.pixel_count == 480 * 272);
    CHECK(!tilefinch_view_preview_focus(v, (TilefinchDirection)-1));
    CHECK(!tilefinch_view_preview_scroll(v, 0, true));
    CHECK(tilefinch_view_preview_scroll(v, 1, true));
    CHECK(tilefinch_view_preview_scroll(v, -1, false));
    for (unsigned i = 0; i < 64 && tilefinch_view_preview_raster(v); ++i) {}
    CHECK(tilefinch_view_preview(v, &preview) && preview.scroll_y > 0 && preview.complete);
    int y = preview.scroll_y;
    TilefinchNavigation status = TILEFINCH_NAV_LOADING;
    for (unsigned i = 0; i < 4096 && status == TILEFINCH_NAV_LOADING; ++i)
        status = tilefinch_view_pump_navigation(v, NULL);
    CHECK(status == TILEFINCH_NAV_SUCCEEDED && navigation_current(nav)->scroll_y == y);
    CHECK(!tilefinch_view_preview(v, &preview) && !preview.pixels && !preview.ready);
    CHECK(!tilefinch_view_preview_scroll(v, 1, true) && !tilefinch_view_preview_raster(v));
    fetch_trace_end();
    CHECK(tilefinch_view_destroy(v));
    tilefinch_platform_set_services(NULL);
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(!device_boot());
    CHECK(!tilefinch_device_create(NULL, NULL, 0));
    CHECK(!page_services());
    CHECK(!journey(BROWSER_PSP_MEMORY_STRICT));
    CHECK(!journey(BROWSER_PSP_MEMORY_REALISTIC));
    CHECK(!portrait_article());
    CHECK(argc == 2 && !streaming(argv[1]));
    return 0;
}
