#include "view_internal.h"
#include "tilefinch/fetch.h"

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

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 4) return 2;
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
#define CHECK(condition) do { if (!(condition)) { failed = #condition; goto cleanup; } } while (0)
    if (argc == 4) {
        replay = fetch_trace_replay_begin_response_keyed(argv[2], error, sizeof(error));
        CHECK(replay);
        if (strcmp(argv[3], "distinct-document") == 0) {
            const char first[] = "https://destination.test/page#first";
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
            CHECK(tilefinch_view_history(view, false) && location_is(view, redirected_url));
            CHECK(tilefinch_view_step(view, 0).navigation == TILEFINCH_NAV_SUCCEEDED);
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
                browser_engine_cancel_navigation(engine, "test cancel");
                CHECK(browser_engine_navigation_status(engine) == BROWSER_NAVIGATION_JOB_CANCELLED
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
    TilefinchStep pending = tilefinch_view_step(view, 0);
    CHECK(pending.navigation_changed && pending.navigation == TILEFINCH_NAV_LOADING);
    CHECK(pending.paint == TILEFINCH_PAINT_PENDING && pending.frame.pixels == NULL);
    CHECK(tilefinch_view_cancel(view) && !tilefinch_view_cancel(view));
    CHECK(!tilefinch_view_navigate(view, next_url));
    TilefinchStep cancelled = tilefinch_view_step(view, 0);
    CHECK(cancelled.navigation_changed && cancelled.navigation == TILEFINCH_NAV_CANCELLED);
    CHECK(location_is(view, old_url) && !tilefinch_view_step(view, 0).navigation_changed);
    CHECK(tilefinch_view_load_html(view, "https://embedder.test/other", html, sizeof(html) - 1u));
    Budget *budget = browser_engine_budget(tilefinch_view_engine(view));
    budget_inject_failure_after(budget, 0);
    bool restored = tilefinch_view_history_html(view, false, old_url, html, sizeof(html) - 1u);
    budget_clear_failure_injection(budget);
    CHECK(!restored && location_is(view, "https://embedder.test/other"));
    CHECK(tilefinch_view_history_html(view, false, old_url, html, sizeof(html) - 1u)
        && location_is(view, old_url));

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

cleanup:
    if (failed != NULL) fprintf(stderr, "%s: %s\n", failed, tilefinch_view_error(view));
    if (!tilefinch_view_destroy(view)) failed = "not released";
    if (replay) fetch_trace_end();
    return failed != NULL;
#undef CHECK
}
