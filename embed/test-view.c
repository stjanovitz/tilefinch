#include "view_internal.h"
#include "tilefinch/fetch.h"
#include "tilefinch/browser_services.h"
#include "tilefinch/browser_turn.h"
#include "../tests/script_replay_fixture.h"

#include <stdio.h>
#include <string.h>

static const char old_url[] = "https://embedder.test/";
static const char next_url[] = "https://async-engine.test/page";
static const char redirect_url[] = "https://async-engine.test/redirect";
static const char redirected_url[] = "https://destination.test/page";
static const char fragment_url[] = "https://destination.test/page#there";
static const char html[] = "<!doctype html><body style='background:red'>Incumbent</body>";
static const char script[] =
    "<!doctype html><body>Incumbent<script>"
    "setTimeout(function(){location.href='https://async-engine.test/page'},0)"
    "</script></body>";
static const char refresh[] =
    "<!doctype html><meta http-equiv=refresh content='0;url=https://async-engine.test/page'>"
    "<body>Incumbent</body>";
static const char form[] =
    "<!doctype html><form id=f action='https://async-engine.test/page'></form>"
    "<script>setTimeout(function(){document.getElementById('f').submit()},0)</script>";

static bool location_is(TilefinchView *view, const char *expected)
{
    char url[128];
    return tilefinch_view_location(view, url, sizeof(url)) && strcmp(url, expected) == 0;
}

typedef struct { unsigned ticks, yields; } BatchProbe;

static uint64_t probe_now(void *user)
{
    return ++((BatchProbe *)user)->ticks;
}

static bool probe_yield(void *user)
{
    ((BatchProbe *)user)->yields++;
    return true;
}

static bool await_navigation_at(TilefinchView *view, const char *expected)
{
    bool loaded = false;
    for (unsigned i = 0; i < 128; i++) {
        TilefinchStep step = tilefinch_view_step(view, 16);
        if (step.navigation == TILEFINCH_NAV_FAILED ||
            step.navigation == TILEFINCH_NAV_CANCELLED ||
            step.paint == TILEFINCH_PAINT_FAILED) return false;
        loaded |= step.navigation == TILEFINCH_NAV_LOADING;
        if (loaded && step.navigation == TILEFINCH_NAV_SUCCEEDED)
            return step.navigation_changed && location_is(view, expected)
                && !tilefinch_view_step(view, 0).navigation_changed;
    }
    return false;
}

static bool await_navigation(TilefinchView *view)
{
    return await_navigation_at(view, next_url);
}

/* Exercise both orders of departure from the shared curl allocator without
   making a request. A failed join must not strand either reservation. */
static bool independent_transports(unsigned first)
{
    TilefinchContext *ctx[2];
    TilefinchView *v[2];
    FetchScheduler *scheduler[2];
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    size_t reserved[2];
    for (unsigned i = 0; i < 2; ++i) {
        cfg.context = ctx[i] = tilefinch_context_create(16u << 20, NULL);
        if (!ctx[i] || !(v[i] = tilefinch_view_create(&cfg, NULL, 0))) return false;
        Budget *b = browser_engine_budget(tilefinch_view_engine(v[i]));
        reserved[i] = b->external_reserved;
        if (i) {
            BudgetReservation fence = {0};
            size_t left = budget_remaining(b);
            if (left <= (768u << 10) || !budget_reservation_acquire(
                    &fence, b, BUDGET_CATEGORY_RESOURCE, left - (768u << 10))) return false;
            if (fetch_scheduler_create(b, 1, 65536)) return false;
            budget_reservation_release(&fence);
        }
        scheduler[i] = fetch_scheduler_create(b, 1, 65536);
        if (!scheduler[i] || b->external_reserved <= reserved[i]) return false;
    }
    for (unsigned j = 0; j < 2; ++j) {
        unsigned i = first ^ j;
        Budget *b = browser_engine_budget(tilefinch_view_engine(v[i]));
        fetch_scheduler_destroy(scheduler[i]);
        if (b->external_reserved != reserved[i] || !tilefinch_view_destroy(v[i])
            || !tilefinch_context_destroy(ctx[i])) return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 4) return 2;
    if (argc == 3 &&
        (!independent_transports(0) || !independent_transports(1))) {
        fprintf(stderr, "independent transport ownership failed\n");
        return 1;
    }
    TilefinchViewConfig config;
    tilefinch_view_config_init(&config);
    char error[256] = {0};
    TilefinchView *view = tilefinch_view_create(&config, error, sizeof(error));
    if (view == NULL) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    const char *failed = NULL;
    bool replay = false;
    char script_dir[128] = {0};
#define CHECK(condition) do { if (!(condition)) { failed = #condition; goto cleanup; } } while (0)
    const BrowserConfig *defaults = browser_engine_config(tilefinch_view_engine(view));
    CHECK(defaults && defaults->device.framebuffer_width == 800
          && defaults->device.framebuffer_height == 480
          && defaults->memory_limit == 32u * 1024u * 1024u
          && defaults->tile_capacity == 42 && defaults->resources.enabled
          && defaults->javascript.document_scripts_enabled
          && defaults->javascript.maximum_file_bytes == 512u * 1024u
          && defaults->canvas_2d.maximum_width == 480
          && defaults->maximum_document_bytes == 2u * 1024u * 1024u
          && defaults->navigation_timeout_ms == 10000);
    if (argc == 4 && !strcmp(argv[3], "tab-parity")) {
        const char page[] = "<a href='https://async-engine.test/page'>Read this</a><input>";
        CHECK(tilefinch_view_load_html(view, old_url, page, sizeof(page)-1));
        CHECK(tilefinch_view_focus(view, true));
        TilefinchTarget target;
        TilefinchTab tabs[2];
        size_t at = 0;
        CHECK(tilefinch_view_tabs(view, tabs, 2) == 1 && tabs[0].active);
        CHECK(tilefinch_view_inspect(view, TILEFINCH_AT_FOCUS, 0, 0, &target)
              && target.kind == TILEFINCH_LINK && !strcmp(target.url, next_url)
              && (target.actions & TILEFINCH_ACTION_TAB));
        uint64_t ticket = target.ticket;
        TilefinchSnapshot snap;
        CHECK(tilefinch_view_snapshot(view, &snap) && snap.focused_link && snap.has_focus
              && snap.document && !strcmp(snap.location, old_url) && !snap.pending_url[0]);
        CHECK(tilefinch_view_queue_target(view, ticket, &at) && at == 1);
        CHECK(location_is(view, old_url) && tilefinch_view_tabs(view, tabs, 2) == 2
              && tabs[0].active && tabs[1].queued && !strcmp(tabs[1].title, "Read this"));
        CHECK(tilefinch_view_focus(view, true));
        CHECK(!tilefinch_view_resolve_target(view, ticket, &target) && !target.url[0]);
        CHECK(tilefinch_view_inspect(view, TILEFINCH_AT_FOCUS, 0, 0, &target)
              && target.kind == TILEFINCH_FIELD && tilefinch_view_edit_target(view, target.ticket));
        replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
        CHECK(replay && tilefinch_view_switch_tab(view, 1));
        CHECK(tilefinch_view_snapshot(view, &snap) && snap.can_cancel
              && snap.navigation == TILEFINCH_NAV_LOADING && !strcmp(snap.location, old_url)
              && !strcmp(snap.pending_url, next_url));
        CHECK(tilefinch_view_tabs(view, tabs, 2) == 2 && tabs[0].active && tabs[1].pending);
        CHECK(!tilefinch_view_close_tab(view, 1) && tilefinch_view_cancel(view));
        CHECK(tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED);
        CHECK(tilefinch_view_snapshot(view, &snap) && !snap.can_cancel && !snap.can_retry
              && snap.navigation == TILEFINCH_NAV_CANCELLED && !snap.pending_url[0]);
        CHECK(tilefinch_view_tabs(view, tabs, 2) == 2 && tabs[0].active && tabs[1].queued);
        CHECK(location_is(view, old_url));
        /* The host can retire a job during suspend before the view gets
           its next step. Settle a provisional close exactly once. */
        CHECK(tilefinch_view_close_tab(view, 0));
        CHECK(browser_turn_cancel(tilefinch_view_engine(view), "suspend")
              == BROWSER_NAVIGATION_JOB_CANCELLED);
        CHECK(tilefinch_view_cancel(view) && !tilefinch_view_cancel(view));
        CHECK(tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED);
        CHECK(tilefinch_view_tabs(view, tabs, 2) == 2 && tabs[0].active
              && tabs[1].queued && !tabs[1].pending && location_is(view, old_url));
        fetch_trace_end();
        replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
        CHECK(replay && tilefinch_view_switch_tab(view, 1) && await_navigation(view));
        CHECK(tilefinch_view_tabs(view, tabs, 2) == 2 && tabs[1].active && !tabs[1].queued);
        CHECK(tilefinch_view_close_tab(view, 0) && !tilefinch_view_close_tab(view, 0));
        goto cleanup;
    }
    if (argc == 4 && strcmp(argv[3], "controller-parity") == 0) {
        static const char article[] = "<title>Article</title><body style='margin:0'>"
            "First second third<p style='height:1800px'>More</p>";
        CHECK(tilefinch_view_load_html(view, old_url, article, sizeof(article)-1));
        BrowserEngine *e = tilefinch_view_engine(view);
        Budget *b = browser_engine_budget(e);
        NavigationSession *nav = browser_engine_navigation(e);
        /* Compare SDK copies to the same operations used by PSP chrome. */
        PageSelection native;
        CHECK(browser_engine_selection_begin(e, &native, 1, 1));
        budget_inject_failure_after(b, 0);
        bool began = tilefinch_view_selection_begin(view, 1, 1);
        budget_clear_failure_injection(b);
        TilefinchFailure failure;
        CHECK(!began && tilefinch_view_failure(view, &failure)
            && failure.code == TILEFINCH_FAILURE_MEMORY && failure.page_loaded && !failure.can_retry);
        CHECK(tilefinch_view_selection_begin(view, 1, 1) && !tilefinch_view_failure(view, &failure));
        CHECK(browser_engine_selection_move(e, &native, SELECT_ANCHOR)
           && browser_engine_selection_move(e, &native, SELECT_NEXT_WORD));
        CHECK(tilefinch_view_selection_move(view, TILEFINCH_SET_ANCHOR)
           && tilefinch_view_selection_move(view, TILEFINCH_NEXT_WORD));
        TilefinchFrame frame;
        TilefinchSelection copy;
        CHECK(tilefinch_view_selection_preview(view, &copy, &frame) && frame.pixels
           && copy.count == native.preview.count && copy.count && !strcmp(copy.text, native.preview.text)
           && !strcmp(copy.text, "First second") && copy.extending);
        for (unsigned i = 0; i < copy.count; i++)
            CHECK(copy.rects[i].x == native.preview.rects[i].x && copy.rects[i].y == native.preview.rects[i].y
               && copy.rects[i].width == native.preview.rects[i].width
               && copy.rects[i].height == native.preview.rects[i].height);
        tilefinch_view_selection_end(view);
        CHECK(!tilefinch_view_selection_preview(view, &copy, NULL));
        CHECK(navigation_set_scroll(nav, 310));
        ReadingPosition current = browser_engine_reading_position(e);
        TilefinchReadingPosition saved;
        CHECK(tilefinch_view_reading_position(view, &saved) && saved.key == current.key
           && saved.maximum == current.maximum && saved.y == 310);
        CHECK(navigation_commit_same_document_url(nav, "https://embedder.test/#two")
           && navigation_set_scroll(nav, 610)
           && navigation_commit_same_document_url(nav, "https://embedder.test/#three")
           && navigation_set_scroll(nav, 910));
        CHECK(tilefinch_view_resume_reading(view, saved) && navigation_current(nav)->scroll_y == 310
           && tilefinch_view_jump_back(view) && navigation_current(nav)->scroll_y == 910);
        const PageOutline *menu = browser_engine_page_tools(e, false)->history;
        CHECK(menu && menu->current == 2 && menu->count == 3);
        TilefinchHistory list;
        TilefinchHistoryRow rows[3];
        char target[128];
        CHECK(tilefinch_view_history_list(view, rows, 3, &list)
           && list.current == 2 && list.count == 3 && !strcmp(rows[0].title, "Article"));
        uint64_t stale = list.ticket;
        BrowserNativeRequest prompt = browser_native_request(e, 42);
        CHECK(!browser_native_consume(e, &prompt, 43) && browser_native_current(e, &prompt));
        CHECK(browser_turn_history_local(e, -2) && !browser_turn_history_local(e, -3)
            && !browser_turn_history_local(e, 0));
        CHECK(tilefinch_view_history_list(view, rows, 1, &list)
           && !tilefinch_view_history_go(view, stale, 0)
           && !tilefinch_view_history_go(view, list.ticket, 2)
           && !tilefinch_view_history_go(view, list.ticket, 3)
           && tilefinch_view_history_destination(view, list.ticket, 0, target, sizeof(target))
           && !strcmp(target, old_url) && tilefinch_view_history_go(view, list.ticket, 0));
        CHECK(browser_turn_cancel(e, NULL) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
        /* Like a late Circle press, a late timer cannot undo a commit. */
        BrowserWatchdog timer;
        browser_watchdog_start(&timer, 0, 0);
        CHECK(browser_turn_supervise(e, BROWSER_NAVIGATION_JOB_PENDING, &timer,
            BROWSER_NAVIGATION_STALL_US, 0) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
        CHECK(!browser_native_consume(e, &prompt, 42) && !prompt.id);
        prompt = browser_native_request(e, 44);
        CHECK(browser_native_consume(e, &prompt, 44) && !browser_native_consume(e, &prompt, 44));
        CHECK(tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_SUCCEEDED
           && navigation_current(nav)->scroll_y == 310 && !nav->history_index);
        CHECK(!tilefinch_view_history_go(view, list.ticket, 2));
        CHECK(navigation_set_scroll(nav, 0) && tilefinch_view_selection_begin(view, 1, 1));
        CHECK(tilefinch_view_load_html(view, next_url, html, sizeof(html)-1)
           && !tilefinch_view_resume_reading(view, saved)
           && !tilefinch_view_selection_preview(view, &copy, NULL));
        CHECK(tilefinch_view_load_html(view, redirect_url, html, sizeof(html)-1)
           && tilefinch_view_history_list(view, rows, 3, &list)
           && !tilefinch_view_history_go_html(view, list.ticket, 0, next_url, article, sizeof(article)-1)
           && location_is(view, redirect_url)
           && tilefinch_view_history_go_html(view, list.ticket, 0, old_url, article, sizeof(article)-1)
           && location_is(view, old_url));
        /* A refused candidate must not invalidate actions on the incumbent.
           A successful switch replaces the controller without a navigation. */
        static const char reading[] = "<title>Walk</title><script>window.live=1</script>"
            "<main><h1>River walk</h1>"
            "<p>Start at the first bridge and follow the river to the park. "
            "Look for a narrow trail on the other side of the square.</p>"
            "<p>The walk takes around an hour, with plenty of time to stop "
            "for lunch at the old station on the way back.</p></main>";
        CHECK(tilefinch_view_load_html(view, next_url, reading, sizeof(reading)-1)
           && tilefinch_view_zoom(view, 125) && nav->page.runtime);
        TilefinchTarget page;
        CHECK(tilefinch_view_inspect(view, TILEFINCH_AT_PAGE, 0, 0, &page));
        uint64_t page_ticket = page.ticket;
        prompt = browser_native_request(e, 45);
        browser_engine_test_refuse_next_render_shell_init();
        CHECK(!tilefinch_view_set_mode(view, TILEFINCH_PAGE_BASIC)
           && tilefinch_view_mode(view) == TILEFINCH_PAGE_NORMAL
           && tilefinch_view_zoom_percent(view) == 125 && nav->page.runtime
           && browser_native_current(e, &prompt)
           && tilefinch_view_resolve_target(view, page_ticket, &page));
        CHECK(tilefinch_view_set_mode(view, TILEFINCH_PAGE_BASIC)
           && browser_engine_basic_view_active(e) && tilefinch_view_zoom_percent(view) == 100
           && !nav->page.runtime);
        CHECK(!browser_native_current(e, &prompt)
           && !tilefinch_view_resolve_target(view, page_ticket, &page));
        prompt = browser_native_request(e, 46);
        CHECK(!tilefinch_view_set_mode(view, TILEFINCH_PAGE_READER)
           && browser_native_current(e, &prompt) && browser_engine_basic_view_active(e));
        browser_engine_test_refuse_next_render_shell_init();
        CHECK(!tilefinch_view_set_mode(view, TILEFINCH_PAGE_NORMAL)
           && browser_engine_basic_view_active(e) && browser_native_current(e, &prompt));
        CHECK(tilefinch_view_set_mode(view, TILEFINCH_PAGE_NORMAL)
           && !browser_engine_basic_view_active(e) && tilefinch_view_zoom_percent(view) == 125
           && !browser_native_current(e, &prompt));
        goto cleanup;
    }
    if (argc == 4 && strcmp(argv[3], "permission") == 0) {
        CHECK(tilefinch_view_destroy(view));
        view = NULL;
        /* Each response fits the ordinary 512 KiB limit. Together they
           cross the startup estimate and hold the fourth script. */
        static char padded[426000];
        const char prefix[] = "if(++window.parts===4)document.title='Allowed';/*";
        memset(padded, 'x', sizeof(padded));
        memcpy(padded, prefix, sizeof(prefix) - 1);
        memcpy(padded + sizeof(padded) - 3, "*/", 3);
        ScriptReplayRecord records[] = {
            {.url = "https://embedder.test/held0.js", .source = padded},
            {.url = "https://embedder.test/held1.js", .source = padded},
            {.url = "https://embedder.test/held2.js", .source = padded},
            {.url = "https://embedder.test/held3.js", .source = padded},
        };
        CHECK(write_replay_fixture(script_dir, records, 4));
        config.ask_large_scripts = true;
        config.replay_directory = script_dir;
        const char page[] = "<!doctype html><title>Waiting</title><body>Ready"
            "<script>window.parts=0;for(let i=0;i<4;i++){const s=document.createElement('script');"
            "s.src='/held'+i+'.js';document.head.appendChild(s)}</script>";
        for (unsigned run = 0; run < 2; run++) {
            view = tilefinch_view_create(&config, error, sizeof(error));
            CHECK(view && tilefinch_view_load_html(view, old_url, page, sizeof(page) - 1));
            TilefinchEvent event;
            bool asked = false;
            for (unsigned i = 0; i < 128 && !asked; i++) {
                (void)tilefinch_view_step(view, 16);
                asked = tilefinch_view_poll_event(view, &event);
            }
            ScriptHeavyState state;
            CHECK(browser_engine_heavy_page(tilefinch_view_engine(view), &state)
                  && state.waiting_scripts == 1 && state.refused_scripts == 0);
            CHECK(asked && event.kind == TILEFINCH_EVENT_PAGE_SCRIPTS && event.request_id);
            uint64_t id = event.request_id;
            CHECK(!tilefinch_view_poll_event(view, &event));
            CHECK(tilefinch_view_answer_request(view, id, run != 0));
            CHECK(!tilefinch_view_answer_request(view, id, false));
            for (unsigned i = 0; i < 32; i++) (void)tilefinch_view_step(view, 16);
            char title[64];
            CHECK(tilefinch_view_title(view, title, sizeof(title)));
            CHECK(strcmp(title, run ? "Allowed" : "Waiting") == 0);
            CHECK(!tilefinch_view_poll_event(view, &event));
            CHECK(tilefinch_view_destroy(view));
            view = NULL;
        }
        goto cleanup;
    }
    if (argc == 4 && strcmp(argv[3], "shared-pressure") == 0) {
        CHECK(tilefinch_view_destroy(view));
        view = NULL;
        TilefinchContext *ctx = tilefinch_context_create(16u * 1024u * 1024u, NULL);
        CHECK(ctx);
        config.context = ctx;
        view = tilefinch_view_create(&config, error, sizeof(error));
        CHECK(view && tilefinch_view_load_html(view, old_url, html, sizeof(html)-1));
        Budget *pool = browser_engine_budget(tilefinch_view_engine(view));
        browser_engine_test_refuse_next_render_shell_init();
        CHECK(!tilefinch_view_resize(view, 240, 320));
        CHECK(location_is(view, old_url) &&
              browser_engine_config(tilefinch_view_engine(view))->device.framebuffer_width == 800);
        BudgetReservation pressure = {0};
        CHECK(budget_remaining(pool) > 1024 && budget_reservation_acquire(
            &pressure, pool, BUDGET_CATEGORY_RESOURCE, budget_remaining(pool) - 1024));
        CHECK(!tilefinch_view_resize(view, 1920, 1080));
        size_t refusals = pool->failure_count;
        TilefinchView *other = tilefinch_view_create(&config, error, sizeof(error));
        budget_reservation_release(&pressure);
        CHECK(!other && pool->failure_count > refusals && location_is(view, old_url));
        CHECK(tilefinch_view_load_html(view, next_url, html, sizeof(html)-1));
        other = tilefinch_view_create(&config, error, sizeof(error));
        CHECK(other && browser_engine_budget(tilefinch_view_engine(other)) == pool);
        CHECK(tilefinch_view_destroy(view));
        view = other;
        CHECK(tilefinch_view_load_html(view, old_url, html, sizeof(html)-1));
        CHECK(tilefinch_view_destroy(view));
        view = NULL;
        CHECK(tilefinch_context_destroy(ctx));
        goto cleanup;
    }
    if (argc == 4 && strcmp(argv[3], "desktop") == 0) {
        CHECK(tilefinch_view_destroy(view));
        view = NULL;
        config.desktop = true;
        config.defer_links = true;
        config.width++;
        CHECK(!tilefinch_view_create(&config, error, sizeof(error)));
        config.width--;
        config.replay_directory = "no-such-directory/invalid-trace";
        CHECK(!tilefinch_view_create(&config, error, sizeof(error)) && !fetch_trace_active());
        config.replay_directory = argv[1];
        view = tilefinch_view_create(&config, error, sizeof(error));
        CHECK(view && fetch_trace_replay_active());
        defaults = browser_engine_config(tilefinch_view_engine(view));
        CHECK(defaults && defaults->tile_capacity == 40 && defaults->canvas_2d.maximum_width == 800);
        const char page[] = "<title>Welcome</title><a href='https://async-engine.test/page'>Open</a>";
        char out[TILEFINCH_URL_CAPACITY];
        CHECK(tilefinch_view_load_html(view, old_url, page, sizeof(page) - 1));
        CHECK(!tilefinch_view_title(view, out, 3) && !out[0]);
        CHECK(tilefinch_view_title(view, out, sizeof(out)) && !strcmp(out, "Welcome"));
        CHECK(tilefinch_view_focus(view, true));
        CHECK(tilefinch_view_focused_link(view, out, sizeof(out)) && !strcmp(out, next_url));
        TilefinchEvent event;
        CHECK(location_is(view, old_url) && tilefinch_view_activate(view));
        CHECK(tilefinch_view_poll_event(view, &event) && event.kind == TILEFINCH_EVENT_LINK
              && !strcmp(event.url, next_url) && location_is(view, old_url));
        CHECK(tilefinch_view_answer_link(view, event.request_id, true) && await_navigation(view));
        CHECK(!tilefinch_view_answer_link(view, event.request_id, true));
        CHECK(!tilefinch_view_history_html_file(view, false, old_url, "no-such-directory/page"));
        CHECK(location_is(view, next_url) && tilefinch_view_history_target(view, false, out, sizeof(out))
              && !strcmp(out, old_url));
        CHECK(tilefinch_view_destroy(view));
        view = NULL;
        CHECK(!fetch_trace_active());
        goto cleanup;
    }
    if (argc == 4) {
        replay = fetch_trace_replay_begin_response_keyed(argv[2], error, sizeof(error));
        CHECK(replay);
        if (strcmp(argv[3], "distinct-document") == 0) {
            const char first[] = "https://destination.test/page#first";
            BrowserEngine *history_engine = tilefinch_view_engine(view);
            char back_target[TILEFINCH_URL_CAPACITY];
            CHECK(tilefinch_view_load_html(view, first, html, sizeof(html) - 1u));
            CHECK(tilefinch_view_load_html(view, redirect_url, html, sizeof(html) - 1u));
            CHECK(tilefinch_view_load_html(view, old_url, html, sizeof(html) - 1u));
            CHECK(tilefinch_view_history(view, false) && await_navigation_at(view, redirected_url));
            CHECK(tilefinch_view_history(view, false) && location_is(view, redirected_url));
            CHECK(tilefinch_view_cancel(view));
            CHECK(tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED
                && location_is(view, redirected_url));
            CHECK(tilefinch_view_focus(view, true) && tilefinch_view_activate(view)
                && location_is(view, fragment_url));
            CHECK(tilefinch_view_history_target(view, false, back_target, sizeof(back_target))
                && !strcmp(back_target, redirect_url)
                && browser_turn_history_local(history_engine, -1));
            CHECK(tilefinch_view_history(view, false) && location_is(view, redirected_url));
            CHECK(tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_SUCCEEDED);
            CHECK(tilefinch_view_history_target(view, false, back_target, sizeof(back_target))
                && !strcmp(back_target, first)
                && !browser_turn_history_local(history_engine, -1));
            CHECK(tilefinch_view_history(view, false) && await_navigation_at(view, first));
            /* That distinct document has no link. Retaining the redirect's
               DOM would leave a focusable link even with the correct URL. */
            CHECK(!tilefinch_view_focus(view, true));
            CHECK(tilefinch_view_history(view, true) && await_navigation_at(view, redirected_url));
            /* Reloading the root at its original effective URL reconnects
               its genuine fragment siblings without another fetch. */
            CHECK(tilefinch_view_history(view, true) && location_is(view, fragment_url));
            CHECK(!tilefinch_view_cancel(view)
                && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_SUCCEEDED);
        } else if (strcmp(argv[3], "draft-ownership") == 0) {
            static const char recorded[] = "<!doctype html><input name=draft value=Recorded>";
            static const char other[] = "<!doctype html><input name=draft value=Unrecorded>";
            BrowserEngine *engine = tilefinch_view_engine(view);
            NavigationSession *navigation = browser_engine_navigation(engine);
            CHECK(tilefinch_view_load_html(view, old_url, recorded, sizeof(recorded) - 1u));
            const NavigationEntry *entry = navigation_current(navigation);
            CHECK(navigation_entry_is_same_document(navigation, entry));
            CHECK(browser_engine_focus_move(engine, true)
                && browser_engine_insert_text(engine, "!", 1)
                && browser_engine_capture_history_controls(engine));
            CHECK(entry->control_count == 1u && strcmp(entry->controls[0].value, "Recorded!") == 0);
            CHECK(browser_engine_commit_html(engine, old_url, other, sizeof(other) - 1u, false));
            CHECK(navigation_current(navigation) == entry
                && !navigation_entry_is_same_document(navigation, entry));
            CHECK(browser_engine_capture_history_controls(engine));
            CHECK(browser_engine_focus_move(engine, true) && browser_engine_insert_text(engine, "?", 1));
            CHECK(!browser_engine_capture_history_controls(engine));
            CHECK(entry->control_count == 1u && strcmp(entry->controls[0].value, "Recorded!") == 0);
        } else if (strcmp(argv[3], "redirect-reload") == 0
                   || strcmp(argv[3], "redirect-reload-sync") == 0) {
            CHECK(tilefinch_view_load_html(view, redirect_url, html, sizeof(html) - 1u));
            CHECK(tilefinch_view_load_html(view, old_url, html, sizeof(html) - 1u));
            CHECK(tilefinch_view_history(view, false) && await_navigation_at(view, redirected_url));
            BrowserEngine *engine = tilefinch_view_engine(view);
            NavigationSession *nav = browser_engine_navigation(engine);
            const NavigationEntry *entry = navigation_current(nav);
            CHECK(navigation_entry_is_same_document(nav, entry));
            /* The PSP Reload action uses the entry's original address. This
               time it responds directly instead of redirecting. */
            char url[128];
            CHECK(browser_engine_current_entry(engine, url, sizeof(url), NULL)
                && strcmp(url, redirect_url) == 0);
            fetch_trace_end();
            replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
            CHECK(replay);
            if (strcmp(argv[3], "redirect-reload-sync") == 0) {
                CHECK(browser_engine_load_url(engine, url, false));
            } else {
                CHECK(browser_engine_begin_navigation_url(engine, url, 1024u * 1024u, 1000, false));
                BrowserWatchdog timer;
                browser_watchdog_start(&timer, 0, 0);
                /* Parser progress renews the stall window even with no
                   network bytes. A stall retires the candidate as a
                   timeout, unlike the user cancelling it with Circle. */
                CHECK(browser_turn_supervise(engine, BROWSER_NAVIGATION_JOB_PENDING,
                        &timer, BROWSER_NAVIGATION_STALL_US, 1) == BROWSER_NAVIGATION_JOB_PENDING);
                CHECK(browser_turn_supervise(engine, BROWSER_NAVIGATION_JOB_PENDING,
                        &timer, 2 * BROWSER_NAVIGATION_STALL_US, 1) == BROWSER_NAVIGATION_JOB_FAILED);
                CHECK(browser_engine_navigation_status(engine) == BROWSER_NAVIGATION_JOB_FAILED
                    && browser_view_outcome(engine, BROWSER_NAVIGATION_JOB_FAILED).code
                         == TILEFINCH_DIAGNOSTIC_TIMEOUT
                    && navigation_current(nav) == entry
                    && navigation_entry_is_same_document(nav, entry)
                    && location_is(view, redirected_url));
                CHECK(browser_engine_begin_navigation_url(engine, url, 1024u * 1024u, 1000, false));
                BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
                for (unsigned i = 0; i < 128u && status == BROWSER_NAVIGATION_JOB_PENDING; i++)
                    status = browser_engine_pump_navigation(engine, NULL);
                CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED);
            }
            CHECK(location_is(view, redirect_url) && navigation_current(nav) == entry
                && navigation_entry_is_same_document(nav, entry));
            CHECK(browser_engine_focus_move(engine, true)
                && browser_engine_insert_text(engine, "!", 1)
                && browser_engine_capture_history_controls(engine));
            CHECK(entry->control_count == 1u && strcmp(entry->controls[0].value, "Reloaded!") == 0);
        } else {
            CHECK(strcmp(argv[3], "redirect-fragment") == 0);
            const char request[] = "https://fragment.test/page#old";
            const char effective[] = "https://fragment.test/page#new";
            const char anchor[] = "https://fragment.test/page#there";
            CHECK(tilefinch_view_load_html(view, request, html, sizeof(html) - 1u));
            CHECK(tilefinch_view_load_html(view, old_url, html, sizeof(html) - 1u));
            CHECK(tilefinch_view_history(view, false) && await_navigation_at(view, effective));
            CHECK(tilefinch_view_focus(view, true) && tilefinch_view_activate(view));
            CHECK(location_is(view, anchor));
            char target[128];
            CHECK(tilefinch_view_history_target(view, false, target, sizeof(target))
                && strcmp(target, request) == 0);
            CHECK(tilefinch_view_history(view, false) && location_is(view, effective));
            CHECK(!tilefinch_view_cancel(view)
                && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_SUCCEEDED);
            CHECK(tilefinch_view_history(view, true) && location_is(view, anchor));
            CHECK(tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_SUCCEEDED);

            /* Refuse just the optional history URL copy after publication.
               Location must still come from the committed document. */
            BrowserEngine *engine = tilefinch_view_engine(view);
            NavigationSession *navigation = browser_engine_navigation(engine);
            Budget *budget = browser_engine_budget(engine);
            CHECK(tilefinch_view_load_html(view, request, html, sizeof(html) - 1u)
                && browser_engine_commit_html(engine, effective, html, sizeof(html) - 1u, false));
            budget_inject_failure_after(budget, 0);
            navigation_bind_history_document(navigation);
            budget_clear_failure_injection(budget);
            const NavigationEntry *entry = navigation_current(navigation);
            CHECK(entry != NULL && strcmp(entry->url, request) == 0
                && !navigation_entry_is_same_document(navigation, entry)
                && location_is(view, effective));
        }
        goto cleanup;
    }
    replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
    CHECK(replay);
    char url[128];
    CHECK(tilefinch_view_navigate(view, next_url));
    CHECK(!tilefinch_view_location(view, url, sizeof(url)) && url[0] == '\0');
    CHECK(tilefinch_view_cancel(view) && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_load_html(view, old_url, html, sizeof(html) - 1u));
    CHECK(tilefinch_view_navigate(view, next_url));
    CHECK(!tilefinch_view_navigate(view, old_url));
    CHECK(!tilefinch_view_load_html(view, old_url, html, sizeof(html) - 1u));
    CHECK(location_is(view, old_url));
    /* A replacement pauses an owed frame. Do not spend the candidate's
       budget rasterizing the incumbent or lose its paint on cancellation. */
    const TileCache *incumbent = browser_engine_render_metrics_view(tilefinch_view_engine(view));
    CHECK(incumbent != NULL);
    size_t slices = incumbent->frame_job_slices;
    TilefinchStep pending = tilefinch_view_step(view, 0);
    CHECK(pending.navigation_changed && pending.navigation == TILEFINCH_NAV_LOADING);
    CHECK(pending.paint == TILEFINCH_PAINT_PENDING && pending.frame.pixels == NULL);
    CHECK(incumbent->frame_job_slices == slices);
    CHECK(tilefinch_view_cancel(view) && !tilefinch_view_cancel(view));
    CHECK(!tilefinch_view_navigate(view, next_url));
    TilefinchStep cancelled = tilefinch_view_step(view, 0);
    CHECK(cancelled.navigation_changed && cancelled.navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(location_is(view, old_url));
    TilefinchStep resumed = cancelled;
    for (unsigned n = 0; n < 64 && resumed.paint == TILEFINCH_PAINT_PENDING; ++n) {
        resumed = tilefinch_view_step(view, 0);
        CHECK(!resumed.navigation_changed);
    }
    CHECK(resumed.paint == TILEFINCH_PAINT_READY && resumed.frame.pixels != NULL);
    CHECK(!tilefinch_view_step(view, 0).navigation_changed);
    CHECK(tilefinch_view_load_html(view, "https://embedder.test/other", html, sizeof(html) - 1u));
    BrowserEngine *busy = tilefinch_view_engine(view);
    CHECK(tilefinch_view_history_target(view, false, url, sizeof(url)) && !strcmp(url, old_url));
    CHECK(tilefinch_view_navigate(view, next_url));
    CHECK(!browser_engine_history_step(busy, false, NULL, NULL));
    CHECK(!browser_engine_history_move(busy, false));
    CHECK(browser_engine_history_peek(busy, false, url, sizeof(url)) && !strcmp(url, old_url));
    ControllerAction fragment = { .type = CONTROLLER_ACTION_NAVIGATE };
    strcpy(fragment.url, "https://embedder.test/other#section");
    CHECK(!browser_engine_begin_navigation_action(busy, &fragment, 4096, 1000));
    CHECK(browser_engine_navigation_pending(busy) && tilefinch_view_cancel(view)
        && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(!tilefinch_view_history_html(view, false, next_url, html, sizeof(html) - 1u));
    CHECK(location_is(view, "https://embedder.test/other"));
    Budget *budget = browser_engine_budget(busy);
    NavigationSession *live = browser_engine_navigation(busy);
    CHECK(browser_engine_set_mixed_content_site_allowed(busy, old_url, true));
    CHECK(browser_engine_set_insecure_audio_site(busy, old_url, BROWSER_INSECURE_AUDIO_DECLINED));
    BrowserSitePolicy policy = browser_engine_site_policy(busy, old_url);
    CHECK(policy.mixed_content && policy.insecure_audio == BROWSER_INSECURE_AUDIO_DECLINED);
    CHECK(browser_engine_reset_site_permissions(busy, old_url));
    CHECK(!browser_engine_site_policy(busy, old_url).mixed_content
        && browser_engine_site_policy(busy, old_url).insecure_audio == BROWSER_INSECURE_AUDIO_UNASKED
        && policy.mixed_content);
    CHECK(browser_engine_captive_portal_begin(busy, "http://portal.test/"));
    CHECK(browser_engine_captive_portal_active(busy)
        && browser_engine_portal_accept_target(busy, "http://portal.test/", "http://portal.test/login"));
    browser_engine_captive_portal_end(busy);
    CHECK(!browser_engine_captive_portal_active(busy));

    /* Even with reclaimable cache, do not resubmit a form. */
    ControllerAction post = {.type = CONTROLLER_ACTION_FORM_SUBMIT, .method = "POST"};
    strcpy(post.url, next_url);
    CHECK(browser_session_cache_put(browser_engine_session(busy),
        "https://embedder.test/cache", (const unsigned char *)html, sizeof(html) - 1));
    budget_inject_failure_after(budget, 0);
    bool submitted = browser_engine_begin_navigation_action(busy, &post, 4096, 1000);
    budget_clear_failure_injection(budget);
    CHECK(!submitted && browser_engine_navigation_failure_code(busy)
        == TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED);
    size_t starts = live->loads_started;
    CHECK(browser_session_cache_put(browser_engine_session(busy),
        "https://embedder.test/cache", (const unsigned char *)html, sizeof(html) - 1));
    budget_inject_failure_after(budget, 0);
    bool retry = tilefinch_view_navigate(view, next_url);
    budget_clear_failure_injection(budget);
    CHECK(retry && live->loads_started == starts + 1);
    CHECK(browser_engine_navigation_failure_code(busy) == TILEFINCH_DIAGNOSTIC_OK);
    CHECK(tilefinch_view_cancel(view)
        && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(browser_session_cache_put(browser_engine_session(busy),
        "https://embedder.test/cache", (const unsigned char *)html, sizeof(html) - 1));
    budget_inject_failure_after(budget, 0);
    bool provider = tilefinch_view_navigate(view, "https://m.youtube.com/");
    budget_clear_failure_injection(budget);
    CHECK(provider && tilefinch_view_cancel(view)
        && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED);
    budget_inject_failure_after(budget, 0);
    bool restored = tilefinch_view_history_html(view, false, old_url, html, sizeof(html) - 1u);
    budget_clear_failure_injection(budget);
    CHECK(!restored && location_is(view, "https://embedder.test/other"));
    CHECK(tilefinch_view_history_html(view, false, old_url, html, sizeof(html) - 1u)
        && location_is(view, old_url));

    budget_inject_failure_after(budget, 0);
    restored = tilefinch_view_history_html(view, true,
        "https://embedder.test/other", html, sizeof(html) - 1u);
    budget_clear_failure_injection(budget);
    CHECK(!restored && location_is(view, old_url));
    CHECK(tilefinch_view_history_target(view, true, url, sizeof(url))
        && !strcmp(url, "https://embedder.test/other"));
    fetch_trace_end();
    replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
    CHECK(replay && tilefinch_view_navigate(view, next_url) && await_navigation(view));
    fetch_trace_end();
    replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
    CHECK(replay && tilefinch_view_load_html(view, old_url, script, sizeof(script) - 1u)
        && await_navigation(view));
    fetch_trace_end();
    replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
    CHECK(replay && tilefinch_view_load_html(view, old_url, refresh, sizeof(refresh) - 1u)
        && await_navigation(view));
    fetch_trace_end();
    replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
    CHECK(replay && tilefinch_view_load_html(view, old_url, form, sizeof(form) - 1u));
    /* A GET form with no fields still appends '?'. Observe the action
       before a pump can ask the bare-URL replay for a different request. */
    for (unsigned i = 0; i < 32; i++) {
        TilefinchStep step = tilefinch_view_step(view, 16);
        if (step.navigation == TILEFINCH_NAV_LOADING) break;
        CHECK(step.navigation != TILEFINCH_NAV_FAILED);
    }
    const char *pending_url = browser_engine_pending_navigation_url(tilefinch_view_engine(view));
    CHECK(pending_url != NULL && strcmp(pending_url, "https://async-engine.test/page?") == 0);
    CHECK(tilefinch_view_cancel(view) && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(tilefinch_view_navigate(view, next_url) && tilefinch_view_cancel(view)
        && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED
        && location_is(view, old_url));

    /* Independent pumping must settle once, even if a late native stop is
       sampled after commit. Restoring the original page uses the same view. */
    CHECK(tilefinch_view_navigate(view, next_url));
    size_t boundaries = 0;
    BatchProbe probe = {0};
    TilefinchNavigationServices host = {.user = &probe, .now_us = probe_now, .should_yield = probe_yield};
    for (unsigned i = 0; i < 128 && tilefinch_view_work(view, TILEFINCH_WORK_LOADING); i++) {
        TilefinchLoadProgress progress;
        CHECK(tilefinch_view_navigation_progress(view, &progress) && progress.per_mille <= 1000);
        size_t before = boundaries;
        TilefinchNavigation status = tilefinch_view_navigation_slice(view, &host, &boundaries);
        CHECK(status == TILEFINCH_NAV_LOADING || status == TILEFINCH_NAV_SUCCEEDED);
        CHECK(boundaries == before + 1 && probe.ticks == boundaries);
        CHECK(probe.yields == before + (status == TILEFINCH_NAV_LOADING));
    }
    CHECK(boundaries && location_is(view, next_url));
    CHECK(tilefinch_view_stop_navigation(view, "late") == TILEFINCH_NAV_SUCCEEDED);
    CHECK(tilefinch_view_step(view, 0).navigation_changed);
    CHECK(!tilefinch_view_step(view, 0).navigation_changed);
    CHECK(tilefinch_view_history_html(view, false, old_url, html, sizeof(html) - 1u));

    fetch_trace_end();
    replay = fetch_trace_replay_begin_response_keyed(argv[2], error, sizeof(error));
    /* A previously visited URL now redirects when traversing Back. The
       requested history URL stays distinct from the new document URL. */
    CHECK(replay && tilefinch_view_load_html(view, redirect_url, html, sizeof(html) - 1u)
        && tilefinch_view_load_html(view, old_url, html, sizeof(html) - 1u)
        && tilefinch_view_history(view, false)
        && await_navigation_at(view, redirected_url));
    CHECK(tilefinch_view_focus(view, true) && tilefinch_view_activate(view));
    CHECK(location_is(view, fragment_url));
    CHECK(!tilefinch_view_location(view, url, 8) && url[0] == '\0');
    CHECK(tilefinch_view_navigate(view, next_url) && location_is(view, fragment_url));
    CHECK(tilefinch_view_cancel(view) && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_CANCELLED
        && location_is(view, fragment_url));
    /* The requested URL stays in history, but the root and its fragment
       were created from the same document; this Back needs no transport. */
    CHECK(tilefinch_view_history_target(view, false, url, sizeof(url))
        && strcmp(url, redirect_url) == 0);
    CHECK(tilefinch_view_history(view, false) && location_is(view, redirected_url));
    CHECK(!tilefinch_view_cancel(view)
        && tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_SUCCEEDED);
    CHECK(tilefinch_view_history(view, true) && location_is(view, fragment_url));
    CHECK(tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_SUCCEEDED);
    /* Absent from the redirect trace. The incumbent survives; retry the
       same request after transport is back, without adding an extra entry. */
    (void)tilefinch_view_navigate(view, next_url);
    for (int i = 0; i < 128 && !tilefinch_view_can_retry(view); ++i)
        (void)tilefinch_view_step(view, 16);
    CHECK(tilefinch_view_can_retry(view) && location_is(view, fragment_url));
    TilefinchFailure failure;
    CHECK(tilefinch_view_failure(view, &failure) && failure.can_retry && failure.retained_document
        && failure.page_loaded && failure.operation == TILEFINCH_OPERATION_NAVIGATION
        && failure.code != TILEFINCH_FAILURE_NONE);
    fetch_trace_end();
    replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
    CHECK(replay && tilefinch_view_retry(view) && !tilefinch_view_retry(view));
    CHECK(!tilefinch_view_failure(view, &failure));
    CHECK(await_navigation(view) && !tilefinch_view_can_retry(view));
    CHECK(tilefinch_view_history_target(view, false, url, sizeof(url)) && !strcmp(url, fragment_url));
    fetch_trace_end();
    replay = fetch_trace_replay_begin_response_keyed(argv[1], error, sizeof(error));
    CHECK(replay && tilefinch_view_reload(view) && await_navigation(view));
    CHECK(tilefinch_view_history_target(view, false, url, sizeof(url)) && !strcmp(url, fragment_url));
    CHECK(tilefinch_view_load_html(view, old_url, html, sizeof(html)-1));
    CHECK(!tilefinch_view_reload(view) && !tilefinch_view_can_retry(view));
    BrowserEngine *engine = tilefinch_view_engine(view);
    browser_engine_navigation(engine)->page.refresh.stop_notice = true;
    (void)tilefinch_view_step(view, 16);
    for (int i = 0; i < 48; ++i) (void)tilefinch_view_step(view, 16);
    TilefinchEvent notice;
    CHECK(tilefinch_view_poll_event(view, &notice) && notice.kind == TILEFINCH_EVENT_REFRESH_STOPPED);
    CHECK(!tilefinch_view_poll_event(view, &notice));

    /* A script-created cycle is the only large optional owner here. Leave
       too little room for the next candidate, then follow a plain link. */
    const char heavy[] = "<a href='/next'>Go</a><script>window.ready=true</script>";
    CHECK(tilefinch_view_load_html(view, old_url, heavy, sizeof(heavy)-1));
    CHECK(live->page.runtime && tilefinch_view_focus(view, true));
    ScriptResult cycle = {0};
    CHECK(script_runtime_evaluate_probe(live->page.runtime,
        "(()=>{let a={bytes:new Uint8Array(768*1024)};a.self=a})()", old_url, &cycle));
    size_t heap = script_runtime_heap_used(live->page.runtime);
    size_t spare = budget_remaining(budget);
    BudgetReservation fence = {0};
    CHECK(spare > 8192 && budget_reservation_acquire(
        &fence, budget, BUDGET_CATEGORY_RESOURCE, spare - 8192));
    size_t refusals = budget->failure_count;
    starts = live->loads_started;
    bool admitted = tilefinch_view_navigate(view, next_url);
    budget_reservation_release(&fence);
    CHECK(script_runtime_heap_used(live->page.runtime) + 700*1024 < heap);
    CHECK(budget->failure_count > refusals && admitted && live->loads_started == starts + 1);
    CHECK(tilefinch_view_cancel(view) && location_is(view, old_url));

cleanup:
    if (failed != NULL) fprintf(stderr, "%s: %s\n", failed, tilefinch_view_error(view));
    if (!tilefinch_view_destroy(view)) failed = "not released";
    if (replay) fetch_trace_end();
    remove_replay_fixture(script_dir, 4);
    return failed != NULL;
#undef CHECK
}
