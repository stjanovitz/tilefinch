#include "tilefinch/psp_tabs.h"
#include "tilefinch/captive_portal.h"
#include "tilefinch/platform.h"
#include "tilefinch/site_adapter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(value) do { if (!(value)) { \
    fprintf(stderr, "tab lifecycle: %d: %s\n", __LINE__, #value); return 1; \
} } while (0)

static int test_native_surface_capture(void)
{
    PspUiState ui;
    psp_ui_init(&ui);
    CHECK(psp_tabs_document_visible(&ui));
    psp_ui_show_home(&ui);
    CHECK(!psp_tabs_document_visible(&ui));
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    CHECK(!psp_tabs_document_visible(&ui));
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_BOOKMARKS);
    CHECK(!psp_tabs_document_visible(&ui));
    psp_ui_leave_native_surface(&ui);
    CHECK(psp_tabs_document_visible(&ui));
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    CHECK(psp_tabs_document_visible(&ui));
    ui.captive_portal_active = true;
    CHECK(!psp_tabs_document_visible(&ui));
    CHECK(!psp_tabs_document_visible(NULL));
    return 0;
}

static int test_retained_tab_selection_and_failure(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = false;
    config.resources.enabled = false;
    config.fonts.enabled = false;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    if (!engine) fprintf(stderr, "tab engine: %s\n", error);
    CHECK(engine != NULL);
    static const char original[] = "https://ordinary.example/article";
    static const char html[] = "<!doctype html><title>Article</title>"
        "<a href='/next'>Next</a><div style='height:1600px'>Readable page</div>";
    CHECK(browser_engine_commit_html(engine, original, html, sizeof(html) - 1u, true));
    CHECK(browser_engine_focus_move(engine, true));
    CHECK(browser_engine_restore_view(engine, 120, CONTROLLER_FOCUS_LINK, 0));
    BrowserFrontendSnapshot view;
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, view.navigation);
    CHECK(tabs != NULL && browser_tabs_count(tabs) == 1);
    CHECK(browser_tabs_set_active_find_query(tabs, "Readable"));
    static const char closed[] = "<!doctype html><title>Closed</title>";
    CHECK(browser_engine_commit_html(engine, TILEFINCH_HOMEPAGE_URL,
        closed, sizeof(closed) - 1u, false));
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    PspUiState ui;
    psp_ui_init(&ui);
    /* A failed return retires the ephemeral tab but leaves its closing
       document live. Home and its menus must not capture it on exit. */
    size_t portal = 0;
    CHECK(browser_tabs_add(tabs, "http://portal.example/sign-in", "Temporary", &portal));
    CHECK(!tilefinch_captive_portal_restore_tabs(tabs,
        PSP_CAPTIVE_PORTAL_RETURNING, portal, 0));
    psp_ui_show_home(&ui);
    ui.screen = PSP_UI_SCREEN_OPTIONS;
    if (psp_tabs_document_visible(&ui))
        CHECK(browser_tabs_capture_active(tabs, view.navigation));
    CHECK(browser_tabs_count(tabs) == 1
        && !strcmp(browser_tabs_active(tabs)->history[0].url, original));
    char destination[NAVIGATION_URL_LIMIT] = {0};
    PspTabTransition transition = {0};
    /* Home displays retained facts, not the engine's empty backing document.
       Opening its already-selected tab must navigate, not report a no-op. */
    CHECK(psp_tabs_request(tabs, engine, false, PSP_UI_ACTION_SWITCH_TAB,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == PSP_TAB_REQUEST_LOAD);
    CHECK(transition.pending && !strcmp(destination, original));
    PspTabTransition retained = transition;
    CHECK(psp_tabs_request(tabs, engine, false, PSP_UI_ACTION_NEW_TAB,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == PSP_TAB_REQUEST_BUSY);
    CHECK(!memcmp(&transition, &retained, sizeof(transition)));
    CHECK(psp_tabs_finish(tabs, engine, &transition, false, false, NULL));
    CHECK(!transition.pending && browser_tabs_count(tabs) == 1
          && !strcmp(browser_tabs_active(tabs)->history[0].url, original));
    CHECK(!psp_tabs_finish(tabs, engine, &transition, false, false, NULL));
    CHECK(psp_tabs_request(tabs, engine, false, PSP_UI_ACTION_SWITCH_TAB,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == PSP_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, original, html, sizeof(html) - 1u, false));
    CHECK(psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    int scroll_y = 0;
    BrowserHistoryEntryText current;
    CHECK(browser_engine_current_entry_text(engine, &current, &scroll_y));
    CHECK(!transition.pending && scroll_y == 120
          && view.controller->focus_kind == CONTROLLER_FOCUS_LINK
          && view.controller->focus_index == 0
          && !strcmp(browser_tabs_active_find_query(tabs), "Readable"));
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == PSP_TAB_REQUEST_COMPLETE && !transition.pending);
    /* The refreshed page can be shorter and insert a link before the one
       the user selected. Keep semantic focus and do not leave hit testing
       below the page the renderer can actually display. */
    CHECK(browser_tabs_active(tabs)->history[0].focus_identity != 0);
    CHECK(psp_tabs_request(tabs, engine, false, PSP_UI_ACTION_SWITCH_TAB,
        0, TILEFINCH_HOMEPAGE_URL, NULL, &transition, destination)
        == PSP_TAB_REQUEST_LOAD);
    static const char changed[] = "<!doctype html><a href='/new'>New</a><br>"
        "<a href='/next'>Next</a>";
    CHECK(browser_engine_commit_html(engine, original, changed, sizeof(changed) - 1u, false));
    CHECK(psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_engine_frontend_snapshot(engine, &view)
          && browser_engine_current_entry_text(engine, &current, &scroll_y)
          && scroll_y == 0 && view.controller->focus_kind == CONTROLLER_FOCUS_LINK
          && view.controller->focus_index == 1);
    const LinkRegion *first = &view.navigation->page.layout.links[0];
    const ViewportContext *viewport = &view.navigation->viewport;
    CHECK(browser_engine_focus_at(engine,
        viewport_css_to_device(viewport, first->x + 1),
        viewport_css_to_device(viewport, first->y + 1)));
    /* The controller can move after the last engine input checkpoint.
       Capture its current target at departure, not the last input's. */
    CHECK(controller_focus_node(browser_engine_controller(engine),
                               view.navigation->page.layout.links[1].node)
          && browser_engine_prepare_tab_departure(engine)
          && browser_tabs_capture_active(tabs, view.navigation)
          && browser_tabs_active(tabs)->history[0].view.focus_index == 1);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_session_storage_follows_tab_identity(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 32u * 1024u * 1024u;
    config.javascript.enabled = true;
    config.resources.enabled = false;
    config.fonts.enabled = false;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char url[] = "https://tabs.test/first";
    static const char first[] = "<!doctype html><script>"
        "sessionStorage.setItem('tab','first');localStorage.setItem('shared','yes')"
        "</script><input id=untouched value=default>"
        "<select id=choice><option>First</option><option>Second</option></select>"
        "<details><summary>More</summary><p>Untouched</p></details>";
    static const char next[] = "<!doctype html><title>Second</title>";
    CHECK(browser_engine_commit_html(engine, url, first, sizeof(first)-1, true));
    BrowserFrontendSnapshot view;
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, view.navigation);
    CHECK(tabs != NULL);
    char hibernation[128];
    snprintf(hibernation, sizeof(hibernation),
             "/tmp/tilefinch-tab-storage-%ld", (long) getpid());
    (void) unlink(hibernation);
    char destination[NAVIGATION_URL_LIMIT] = {0};
    PspTabTransition transition = {0};
    for (unsigned pass = 0; pass < 3; pass++) {
        CHECK(browser_engine_frontend_snapshot(engine, &view));
        CHECK(psp_tabs_request(tabs, engine, true,
              pass == 1 ? PSP_UI_ACTION_CLOSE_TAB : PSP_UI_ACTION_NEW_TAB,
              1, "https://tabs.test/next", hibernation, &transition, destination)
              == PSP_TAB_REQUEST_LOAD);
        if (pass == 0) {
            NavigationSession *incumbent = browser_engine_navigation(engine);
            CHECK(script_runtime_evaluate_diagnostic(
                incumbent->page.runtime, "pocSummary=sessionStorage.getItem('tab')",
                "<incumbent-tab-storage>", &incumbent->page.script_result)
                && strcmp(incumbent->page.script_result.summary, "first") == 0);
        }
        CHECK(browser_engine_commit_html(engine, destination, next, sizeof(next)-1, false)
              && psp_tabs_finish(tabs, engine, &transition, true, pass == 0, hibernation));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(nav->page.runtime && script_runtime_evaluate_diagnostic(
            nav->page.runtime, pass == 1
              ? "pocSummary=sessionStorage.getItem('tab')+':'+sessionStorage.length"
              : "pocSummary=sessionStorage.getItem('tab')+':'+sessionStorage.length"
                "+':'+localStorage.getItem('shared');sessionStorage.clear();"
                "sessionStorage.setItem('tab','second')",
            "<tab-storage>", &nav->page.script_result));
        CHECK(strcmp(nav->page.script_result.summary,
                     pass == 1 ? "first:1" : "null:0:yes") == 0);
        CHECK(browser_tabs_hibernated(tabs, 0) == (pass == 0));
    }
    (void) unlink(hibernation);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_committed_tab_restore_boundaries(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char html[] = "<title>Test</title><p>Readable</p>";
    static const char first[] = "https://tabs.example/a";
    static const char second[] = "https://tabs.example/b";
    static const char redirected[] = "https://tabs.example/after-redirect";
    CHECK(browser_engine_commit_html(engine, first, html, sizeof(html) - 1u, true));
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/a2",
                                     html, sizeof(html) - 1u, true));
    BrowserFrontendSnapshot view;
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, view.navigation);
    CHECK(tabs != NULL);
    PspTabTransition transition = {0};
    char destination[NAVIGATION_URL_LIMIT];
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_NEW_TAB,
          0, second, NULL, &transition, destination) == PSP_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, second, html, sizeof(html) - 1u, false));
    budget_inject_failure_after(budget, 0);
    CHECK(!psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    CHECK(!transition.pending && !browser_engine_history_step(engine, false, NULL, NULL)
          && browser_tabs_capture_active(tabs, view.navigation)
          && !strcmp(browser_tabs_active(tabs)->history[0].url, second)
          && browser_tabs_tab(tabs, 0)->history_count == 2);

    char session[160];
    snprintf(session, sizeof(session), "/tmp/tilefinch-tab-startup-%ld.bin", (long) getpid());
    CHECK(browser_tabs_save_session(tabs, session, NULL));
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_commit_html(engine, redirected, html, sizeof(html) - 1u, true));
    CHECK(browser_engine_frontend_snapshot(engine, &view));
    tabs = browser_tabs_create(budget, view.navigation);
    CHECK(tabs != NULL && psp_tabs_unread_notice(NULL, tabs) == NULL);
    /* An unreadable session gets the one boot notice. */
    CHECK(chmod(session, 0) == 0);
    bool unread_restored = psp_tabs_restore_startup(tabs, engine, session);
    CHECK(chmod(session, 0600) == 0);
    CHECK(!unread_restored
          && !strcmp(psp_tabs_unread_notice(NULL, tabs),
                     PSP_TABS_SESSION_UNREAD_NOTICE));
    CHECK(psp_tabs_restore_startup(tabs, engine, session)
          && psp_tabs_unread_notice(NULL, tabs) == NULL);
    CHECK(browser_tabs_count(tabs) == 2 && browser_tabs_active_index(tabs) == 1
        && browser_tabs_tab(tabs, 0)->history_count == 2
        && !strcmp(browser_tabs_tab(tabs, 0)->history[0].url, first)
        && !strcmp(browser_tabs_active(tabs)->history[0].url, second));
    CHECK(browser_engine_frontend_snapshot(engine, &view)
          && view.navigation->history_count == 1
          && !strcmp(navigation_current(view.navigation)->url, second)
          && !strcmp(navigation_entry_effective_url(navigation_current(view.navigation)),
                     redirected));
    CHECK(unlink(session) == 0);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static bool focus_control_id(BrowserEngine *engine, const char *id)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    size_t length = strlen(id);
    for (size_t i = 0; i < layout->control_count; i++) {
        lxb_dom_node_t *node = layout->controls[i].node;
        size_t actual_length = 0;
        const char *actual = document_attribute(node, "id", &actual_length);
        if (actual != NULL && length == actual_length && !memcmp(actual, id, length))
            return browser_engine_focus_node(engine, node);
    }
    return false;
}

static bool focus_note_form(BrowserEngine *engine, const char *action)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    size_t length = strlen(action);
    for (size_t i = 0; i < layout->control_count; i++) {
        lxb_dom_node_t *node = layout->controls[i].node;
        size_t name_length = 0, action_length = 0;
        const char *name = document_attribute(node, "name", &name_length);
        if (name == NULL || name_length != 4u || memcmp(name, "note", 4u)) continue;
        const char *actual = document_attribute(
            controller_control_form_owner(node), "action", &action_length);
        if (actual != NULL && action_length == length && !memcmp(actual, action, length))
            return browser_engine_focus_node(engine, node);
    }
    return false;
}

static bool draft_replay_begin(char directory[], const char *method,
                               const char *url, const char *sent, const char *html)
{
    if (!mkdtemp(directory)) return false;
    char path[128];
    size_t html_length = strlen(html), sent_length = strlen(sent);
    uint64_t sent_hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < sent_length; i++)
        sent_hash = (sent_hash ^ (unsigned char) sent[i]) * UINT64_C(1099511628211);
    snprintf(path, sizeof(path), "%s/0000.body", directory);
    FILE *file = fopen(path, "wb");
    if (file == NULL || fwrite(html, 1, html_length, file) != html_length
        || fclose(file) != 0) return false;
    snprintf(path, sizeof(path), "%s/0000.meta", directory);
    file = fopen(path, "wb");
    if (file == NULL || fprintf(file,
        "psp-http-trace=1\nmethod=%s\nurl=%s\nsuccess=1\n"
        "request-body-length=%zu\nrequest-body-hash=%016llx\n"
        "async-delay-pumps=0\nexternal-cancel=0\ntransport-timeout=0\n"
        "error=\nstatus=200\nlength=%zu\neffective-url=%s\n"
        "content-type=text/html\netag=\nlast-modified=\ncf-mitigated=\n"
        "accept-ch=\ncritical-ch=\nserver=fixture\ncf-ray=\nset-cookie-count=0\n",
        method, url, sent_length, (unsigned long long) sent_hash, html_length, url) <= 0
        || fclose(file) != 0) return false;
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    file = fopen(path, "wb");
    char error[128] = {0};
    return file != NULL && fputs("psp-http-trace-clock=1\norigin-ms=1700000000000\n"
        "capture-complete=yes\nrecord-count=1\n", file) >= 0 && fclose(file) == 0
        && fetch_trace_replay_begin_response_keyed(directory, error, sizeof(error));
}

static bool draft_replay_end(const char *directory)
{
    FetchTraceReplayStats stats = {0};
    bool once = fetch_trace_replay_stats(&stats) && stats.request_count == 1u
        && stats.matched_request_count == 1u && stats.served_request_count == 1u;
    fetch_trace_end();
    char path[128];
    static const char *const files[] = {"0000.body", "0000.meta", "trace.meta"};
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
        (void) unlink(path);
    }
    (void) rmdir(directory);
    return once;
}

static bool draft_navigation_succeeds(BrowserEngine *engine)
{
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t i = 0; i < 1000u && status == BROWSER_NAVIGATION_JOB_PENDING; i++)
        status = browser_engine_pump_navigation(engine, NULL);
    return status == BROWSER_NAVIGATION_JOB_SUCCEEDED;
}

typedef struct { Budget *budget; bool reached; } DraftPressure;

static bool draft_pressure(void *opaque, const char *phase, size_t work)
{
    (void) work;
    DraftPressure *pressure = opaque;
    if (!pressure->reached && !strcmp(phase, "navigation-eof")) {
        pressure->reached = true;
        pressure->budget->limit = pressure->budget->current;
        budget_inject_failure_after(pressure->budget, 0);
    }
    return true;
}

typedef struct { unsigned asks; bool leave; } DraftDecision;
static bool confirm_loss(void *context)
{
    DraftDecision *choice = context;
    choice->asks++;
    return choice->leave;
}

static int test_tab_draft_stays_with_its_form(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    config.navigation_replacement_mode = NAVIGATION_REPLACEMENT_LOW_MEMORY;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char first[] = "https://tabs.example/draft";
    static const char second[] = "https://tabs.example/second";
    static const char form[] = "<form method=post action='/send'>"
        "<input name=note><input id=secret type=password>"
        "<button id=send>Send</button></form>"
        "<form method=post action='/other-form'><input name=note value=untouched></form>"
        "<a href='/next'>Next chapter</a>";
    static const char updated[] = "<form method=post action='/other-form'>"
        "<input name=note value=untouched></form>"
        "<form method=post action='/send'><input name=note>"
        "<input id=secret type=password><button id=send>Send</button></form>"
        "<a href='/next'>Next chapter</a>";
    static const char other[] = "<title>Other tab</title><p>Other tab</p>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/start",
              other, sizeof(other) - 1u, true)
          && browser_engine_commit_html(engine, first, form, sizeof(form) - 1u, true));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, browser_engine_navigation(engine));
    CHECK(tabs != NULL && focus_control_id(engine, "secret")
          && browser_engine_replace_text(engine, "private", 7u)
          && focus_note_form(engine, "/send"));
    PspTabTransition transition = {0};
    char destination[NAVIGATION_URL_LIMIT], value[160], oversized[141];
    memset(oversized, 'x', sizeof(oversized) - 1u);
    oversized[sizeof(oversized) - 1u] = '\0';
    CHECK(browser_engine_replace_text(engine, oversized, sizeof(oversized) - 1u)
          && psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_NEW_TAB, 0, second,
                NULL, &transition, destination) == PSP_TAB_REQUEST_CAPTURE_FAILED
          && !transition.pending && browser_tabs_count(tabs) == 1u
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, oversized));
    CHECK(!browser_engine_begin_navigation_history(engine, false, 4096, 1000)
          && strstr(browser_engine_last_error(engine), "page kept open") != NULL
          && !strcmp(navigation_current(browser_engine_navigation(engine))->url, first));
    ControllerAction action = {0};
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    CHECK(layout->link_count != 0u
          && browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action)
          && !browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && strstr(browser_engine_last_error(engine), "page kept open") != NULL
          && focus_note_form(engine, "/send")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, oversized)
          && browser_engine_replace_text(engine, "long draft", 10u));
    budget_inject_failure_after(budget, 0);
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_NEW_TAB, 0,
          second, NULL, &transition, destination) == PSP_TAB_REQUEST_CAPTURE_FAILED);
    budget_clear_failure_injection(budget);
    CHECK(!transition.pending && browser_tabs_count(tabs) == 1u
          && browser_tabs_active_index(tabs) == 0u
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "long draft"));

    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_NEW_TAB, 0,
          second, NULL, &transition, destination) == PSP_TAB_REQUEST_LOAD
          && !strcmp(destination, second)
          && browser_engine_commit_html(engine, destination, other, sizeof(other) - 1u, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 0,
          second, NULL, &transition, destination) == PSP_TAB_REQUEST_LOAD);
    budget_inject_failure_after(budget, 0);
    CHECK(!browser_engine_commit_html(engine, destination, updated, sizeof(updated) - 1u, false));
    budget_clear_failure_injection(budget);
    CHECK(psp_tabs_finish(tabs, engine, &transition, false, false, NULL)
          && browser_tabs_active_index(tabs) == 1u
          && !strcmp(browser_engine_navigation(engine)->page.document_url, second));

    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 0,
          second, NULL, &transition, destination) == PSP_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, destination, updated, sizeof(updated) - 1u, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL)
          && focus_note_form(engine, "/other-form")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "untouched")
          && focus_control_id(engine, "secret")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "")
          && focus_note_form(engine, "/send")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "long draft"));
    layout = &browser_engine_navigation(engine)->page.layout;
    CHECK(layout->link_count > 0u);
    CHECK(browser_engine_focus_node(engine, layout->links[0].node));
    CHECK(browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_NAVIGATE);
    char refused_replay[] = "/tmp/tilefinch-draft-pressure-XXXXXX";
    CHECK(draft_replay_begin(refused_replay, "GET", "https://tabs.example/next", "", other));
    NavigationSession *nav = browser_engine_navigation(engine);
    size_t retirements = nav->performance.low_memory_replacements_started;
    size_t original_limit = budget->limit;
    DraftPressure pressure = {.budget = budget};
    TilefinchPlatformServices services = {.context = &pressure, .cooperate = draft_pressure};
    tilefinch_platform_set_services(&services);
    CHECK(browser_engine_begin_navigation_action(engine, &action, 4096, 1000));
    bool loaded = draft_navigation_succeeds(engine);
    budget->limit = original_limit;
    budget_clear_failure_injection(budget);
    tilefinch_platform_set_services(NULL);
    CHECK(pressure.reached && !loaded && draft_replay_end(refused_replay)
          && nav->performance.low_memory_replacements_started == retirements
          && !strcmp(nav->page.document_url, first)
          && focus_note_form(engine, "/send")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "long draft"));
    layout = &nav->page.layout;
    CHECK(browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_NAVIGATE);
    char link_replay[] = "/tmp/tilefinch-draft-link-XXXXXX";
    CHECK(draft_replay_begin(link_replay, "GET", "https://tabs.example/next", "", other)
          && browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && draft_navigation_succeeds(engine) && draft_replay_end(link_replay));
    char back_replay[] = "/tmp/tilefinch-draft-back-XXXXXX";
    CHECK(draft_replay_begin(back_replay, "GET", first, "", updated)
          && browser_engine_begin_navigation_history(engine, false, 4096, 1000)
          && draft_navigation_succeeds(engine) && draft_replay_end(back_replay)
          && focus_note_form(engine, "/send")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "long draft"));
    CHECK(focus_control_id(engine, "send") && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && !strcmp(action.method, "POST") && !strcmp(action.url, "https://tabs.example/send")
          && !strcmp(controller_action_body(&action), "note=long+draft"));
    char post_replay[] = "/tmp/tilefinch-draft-post-XXXXXX";
    CHECK(draft_replay_begin(post_replay, "POST", "https://tabs.example/send",
          "note=long+draft", "<title>Sent</title><p>Sent once</p>"));
    budget_inject_failure_after(budget, 0);
    CHECK(!browser_engine_begin_navigation_action(engine, &action, 4096, 1000));
    budget_clear_failure_injection(budget);
    FetchTraceReplayStats before_send = {0};
    CHECK(fetch_trace_replay_stats(&before_send) && before_send.request_count == 0u
          && !strcmp(nav->page.document_url, first)
          /* A bounded pre-transport retry uses the existing action rather
             than dispatching another click or another submit event. */
          && browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && draft_navigation_succeeds(engine)
          && !strcmp(browser_engine_navigation(engine)->page.document.title, "Sent")
          && draft_replay_end(post_replay));

    static const char many[] = "<input id=a><input id=b><input id=c>"
        "<input id=d><input id=e><input id=f><input id=g><input id=h><input id=i>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/many",
          many, sizeof(many) - 1u, true));
    for (char ch = 'a'; ch <= 'i'; ch++) {
        char id[] = {ch, '\0'};
        CHECK(focus_control_id(engine, id) && browser_engine_replace_text(engine, "edit", 4u));
    }
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 1,
          second, NULL, &transition, destination) == PSP_TAB_REQUEST_CAPTURE_FAILED
          && browser_tabs_active_index(tabs) == 0u && !transition.pending
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "edit"));
    DraftDecision choice = {0};
    TilefinchPlatformServices dialog = {.context = &choice, .confirm_draft_loss = confirm_loss};
    tilefinch_platform_set_services(&dialog);
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 1,
          second, NULL, &transition, destination) == PSP_TAB_REQUEST_CAPTURE_FAILED
          && choice.asks == 1 && !transition.pending);
    choice.leave = true;
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 1,
          second, NULL, &transition, destination) == PSP_TAB_REQUEST_LOAD
          && choice.asks == 2 && transition.pending);
    /* Consent applies to this attempt, not to the incumbent: a failed load
       keeps the full draft live and asks again on a new departure. */
    CHECK(psp_tabs_finish(tabs, engine, &transition, false, false, NULL)
          && browser_tabs_active_index(tabs) == 0
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "edit"));
    choice.leave = false;
    CHECK(!browser_engine_begin_navigation_history(engine, false, 4096, 1000)
          && choice.asks == 3 && !strcmp(navigation_current(nav)->url, "https://tabs.example/many"));
    choice.leave = true;
    char leave_replay[] = "/tmp/tilefinch-draft-leave-XXXXXX";
    CHECK(draft_replay_begin(leave_replay, "GET", "https://tabs.example/send", "", other)
          && browser_engine_begin_navigation_history(engine, false, 4096, 1000)
          && choice.asks == 4 && draft_navigation_succeeds(engine) && draft_replay_end(leave_replay));
    CHECK(browser_engine_commit_html(engine, first, form, sizeof(form) - 1u, true)
          && focus_note_form(engine, "/send")
          && browser_engine_replace_text(engine, oversized, sizeof(oversized)-1u));
    CHECK(!browser_engine_capture_history_controls(engine) && choice.asks == 4);
    choice.leave = false;
    CHECK(!browser_engine_history_step(engine, false, NULL, NULL)
          && choice.asks == 5 && !strcmp(navigation_current(nav)->url, first));
    layout = &browser_engine_navigation(engine)->page.layout;
    CHECK(layout->link_count && browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action) && action.type == CONTROLLER_ACTION_NAVIGATE);
    char agreed_link[] = "/tmp/tilefinch-draft-confirm-link-XXXXXX";
    CHECK(draft_replay_begin(agreed_link, "GET", "https://tabs.example/next", "", other));
    choice.leave = false;
    CHECK(!browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && choice.asks == 6 && !browser_engine_navigation_pending(engine));
    FetchTraceReplayStats before_leave = {0};
    CHECK(fetch_trace_replay_stats(&before_leave) && before_leave.request_count == 0u);
    choice.leave = true;
    CHECK(browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && choice.asks == 7 && draft_navigation_succeeds(engine)
          && draft_replay_end(agreed_link) && !strcmp(navigation_current(nav)->url, action.url));
    tilefinch_platform_set_services(NULL);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* Text a page script put in a field is not a draft: leaving asks nothing
   and keeps low-memory replacement, though the value is too long to
   record. (Before, any value that differed from the HTML one counted, so
   this page asked on every link and replaced transactionally.) Text the
   user typed still asks. */
static int test_script_filled_field_is_not_a_draft(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * 1024u * 1024u;
    config.resources.enabled = config.fonts.enabled = false;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.navigation_replacement_mode = NAVIGATION_REPLACEMENT_LOW_MEMORY;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char page[] = "<title>Filled</title>"
        "<input id=filled><input id=typed><a href='/next'>Next</a>"
        "<script>document.getElementById('filled').value="
        "'s'.repeat(200)</script>";
    static const char other[] = "<title>Next</title><p>Next page</p>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/filled",
                                     page, sizeof(page) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    char value[256];
    CHECK(focus_control_id(engine, "filled")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && strlen(value) == 200u);
    DraftDecision choice = {0};
    TilefinchPlatformServices dialog = {.context = &choice, .confirm_draft_loss = confirm_loss};
    tilefinch_platform_set_services(&dialog);
    ControllerAction action = {0};
    const LayoutDocument *layout = &nav->page.layout;
    CHECK(layout->link_count != 0u
          && browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE);
    size_t fallbacks = nav->performance.low_memory_transactional_fallbacks;
    char replay[] = "/tmp/tilefinch-draft-script-XXXXXX";
    CHECK(draft_replay_begin(replay, "GET", "https://tabs.example/next", "", other));
    bool began = browser_engine_begin_navigation_action(engine, &action, 4096, 1000);
    if (!began || choice.asks != 0
        || nav->performance.low_memory_transactional_fallbacks != fallbacks)
        fprintf(stderr, "script-filled field: began=%d asks=%u fallbacks=%zu/%zu\n",
                began, choice.asks,
                nav->performance.low_memory_transactional_fallbacks, fallbacks);
    CHECK(began && choice.asks == 0
          && nav->performance.low_memory_transactional_fallbacks == fallbacks
          && draft_navigation_succeeds(engine) && draft_replay_end(replay));
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/filled",
                                     page, sizeof(page) - 1u, true));
    char typed[200];
    memset(typed, 't', sizeof(typed) - 1u);
    typed[sizeof(typed) - 1u] = '\0';
    layout = &nav->page.layout;
    CHECK(focus_control_id(engine, "typed")
          && browser_engine_replace_text(engine, typed, sizeof(typed) - 1u)
          && layout->link_count != 0u
          && browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE
          && !browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && choice.asks == 1);
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static bool control_id_draft(BrowserEngine *engine, const char *id)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    size_t length = strlen(id);
    for (size_t i = 0; i < layout->control_count; i++) {
        lxb_dom_node_t *node = layout->controls[i].node;
        size_t actual_length = 0;
        const char *actual = document_attribute(node, "id", &actual_length);
        if (actual != NULL && length == actual_length && !memcmp(actual, id, length))
            return document_control_user_draft(node);
    }
    return false;
}

static bool leave_by_link(BrowserEngine *engine, const char *replay_name,
                          const char *url, const char *html)
{
    const LayoutDocument *layout = &browser_engine_navigation(engine)->page.layout;
    ControllerAction action = {0};
    char replay[64];
    snprintf(replay, sizeof(replay), "/tmp/tilefinch-%s-XXXXXX", replay_name);
    return layout->link_count != 0u
        && browser_engine_focus_node(engine, layout->links[0].node)
        && browser_engine_activate(engine, &action)
        && action.type == CONTROLLER_ACTION_NAVIGATE
        && draft_replay_begin(replay, "GET", url, "", html)
        && browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
        && draft_navigation_succeeds(engine) && draft_replay_end(replay);
}

static bool go_back(BrowserEngine *engine, const char *url, const char *html)
{
    char replay[] = "/tmp/tilefinch-draft-slots-back-XXXXXX";
    return draft_replay_begin(replay, "GET", url, "", html)
        && browser_engine_begin_navigation_history(engine, false, 4096, 1000)
        && draft_navigation_succeeds(engine) && draft_replay_end(replay);
}

/* The user's draft takes a history slot before values only a page script
   set, and Back restores those script values as the page's, not as drafts.
   (Before, nine script-filled fields ahead of the typed one took all eight
   slots, so leaving asked "Leave without saving?" and Back lost the draft;
   and every value restored on Back counted as a draft, so the page could no
   longer be replaced to save memory when left again.) */
static int test_user_drafts_take_history_slots_first(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * 1024u * 1024u;
    config.resources.enabled = config.fonts.enabled = false;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.navigation_replacement_mode = NAVIGATION_REPLACEMENT_LOW_MEMORY;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char first[] = "https://tabs.example/filled-form";
    static const char next[] = "https://tabs.example/next";
    static const char page[] = "<title>Filled form</title>"
        "<input id=s0><input id=s1><input id=s2><input id=s3><input id=s4>"
        "<input id=s5><input id=s6><input id=s7><input id=s8>"
        "<input id=typed><a href='/next'>Next</a>"
        "<script>for (var i = 0; i < 9; i++)"
        " document.getElementById('s' + i).value = 'filled ' + i</script>";
    static const char other[] = "<title>Next</title><p>Next page</p>";
    CHECK(browser_engine_commit_html(engine, first, page, sizeof(page) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    DraftDecision choice = {0};
    TilefinchPlatformServices dialog = {.context = &choice, .confirm_draft_loss = confirm_loss};
    tilefinch_platform_set_services(&dialog);
    char value[64];
    CHECK(focus_control_id(engine, "typed")
          && browser_engine_replace_text(engine, "my draft", 8u)
          && control_id_draft(engine, "typed") && !control_id_draft(engine, "s0"));
    /* The typed field is recorded, so leaving asks nothing. */
    bool left = leave_by_link(engine, "draft-slots-link", next, other);
    if (!left || choice.asks != 0)
        fprintf(stderr, "draft behind script values: left=%d asks=%u\n", left, choice.asks);
    CHECK(left && choice.asks == 0);
    CHECK(go_back(engine, first, page)
          && focus_control_id(engine, "typed")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "my draft") && control_id_draft(engine, "typed")
          && focus_control_id(engine, "s0")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "filled 0"));
    /* A restored script value is the page's; the restored typed one is still
       the user's, so leaving keeps the incumbent page. */
    for (char ch = '0'; ch <= '8'; ch++) {
        char id[] = {'s', ch, '\0'};
        if (control_id_draft(engine, id)) fprintf(stderr, "restored %s counts as a draft\n", id);
        CHECK(!control_id_draft(engine, id));
    }
    size_t fallbacks = nav->performance.low_memory_transactional_fallbacks;
    CHECK(leave_by_link(engine, "draft-slots-kept", next, other)
          && choice.asks == 0
          && nav->performance.low_memory_transactional_fallbacks == fallbacks + 1u);
    /* With the draft cleared, only script values remain after Back, and the
       page may be replaced to save memory when left again. */
    CHECK(go_back(engine, first, page)
          && focus_control_id(engine, "typed")
          && browser_engine_replace_text(engine, "", 0u)
          && !control_id_draft(engine, "typed"));
    CHECK(leave_by_link(engine, "draft-slots-clear", next, other)
          && go_back(engine, first, page)
          && focus_control_id(engine, "s0")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "filled 0"));
    fallbacks = nav->performance.low_memory_transactional_fallbacks;
    CHECK(leave_by_link(engine, "draft-slots-script", next, other) && choice.asks == 0);
    if (nav->performance.low_memory_transactional_fallbacks != fallbacks)
        fprintf(stderr, "script-only page after Back kept as a draft\n");
    CHECK(nav->performance.low_memory_transactional_fallbacks == fallbacks);
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A request that cannot be met is refused before the draft question, and
   one made while a page loads says so. (Before, five tabs and a long draft
   asked "Leave without saving?" and then refused with FIVE TAB LIMIT; a
   request during a load reported KEEP ONE TAB OPEN.) */
static int test_tab_refusals_precede_the_draft_question(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char page[] = "<title>Draft</title>"
        "<input id=note name=note><a href='/next'>Next</a>";
    static const char other[] = "<title>Next</title><p>Next page</p>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/draft",
                                     page, sizeof(page) - 1u, true));
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, browser_engine_navigation(engine));
    CHECK(tabs != NULL);
    char draft[200];
    memset(draft, 'n', sizeof(draft) - 1u);
    draft[sizeof(draft) - 1u] = '\0';
    CHECK(focus_control_id(engine, "note")
          && browser_engine_replace_text(engine, draft, sizeof(draft) - 1u));
    DraftDecision choice = {.leave = true};
    TilefinchPlatformServices dialog = {.context = &choice, .confirm_draft_loss = confirm_loss};
    tilefinch_platform_set_services(&dialog);
    PspTabTransition transition = {0};
    char destination[NAVIGATION_URL_LIMIT];
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 3,
              "https://tabs.example/", NULL, &transition, destination)
              == PSP_TAB_REQUEST_REFUSED
          && choice.asks == 0);
    while (browser_tabs_count(tabs) < BROWSER_TAB_LIMIT) {
        size_t index = 0;
        CHECK(browser_tabs_add(tabs, "https://tabs.example/", "Tab", &index));
    }
    CHECK(browser_tabs_select(tabs, 0));
    PspTabRequestResult full = psp_tabs_request(
        tabs, engine, true, PSP_UI_ACTION_NEW_TAB, 0, "https://tabs.example/",
        NULL, &transition, destination);
    if (full != PSP_TAB_REQUEST_REFUSED || choice.asks != 0)
        fprintf(stderr, "five tabs: result=%d asks=%u\n", (int) full, choice.asks);
    CHECK(full == PSP_TAB_REQUEST_REFUSED && choice.asks == 0 && !transition.pending
          && !strcmp(psp_tabs_refusal_status(full, tabs, PSP_UI_ACTION_NEW_TAB),
                     "FIVE TAB LIMIT"));
    ControllerAction action = {0};
    NavigationSession *nav = browser_engine_navigation(engine);
    char replay[] = "/tmp/tilefinch-tab-busy-XXXXXX";
    CHECK(nav->page.layout.link_count != 0u
          && browser_engine_focus_node(engine, nav->page.layout.links[0].node)
          && browser_engine_activate(engine, &action)
          && draft_replay_begin(replay, "GET", "https://tabs.example/next", "", other)
          && browser_engine_begin_navigation_action(engine, &action, 4096, 1000)
          && browser_engine_navigation_pending(engine) && choice.asks == 1);
    PspTabRequestResult loading = psp_tabs_request(
        tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 1, "https://tabs.example/",
        NULL, &transition, destination);
    const char *status = psp_tabs_refusal_status(
        loading, tabs, PSP_UI_ACTION_SWITCH_TAB);
    if (status == NULL || strcmp(status, "WAIT FOR THE PAGE TO FINISH, THEN RETRY"))
        fprintf(stderr, "tab during load: result=%d status=%s\n", (int) loading,
                status == NULL ? "(none)" : status);
    CHECK(status != NULL
          && !strcmp(status, "WAIT FOR THE PAGE TO FINISH, THEN RETRY")
          && choice.asks == 1 && !transition.pending
          && draft_navigation_succeeds(engine) && draft_replay_end(replay));
    tilefinch_platform_set_services(NULL);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* A refused allocation while replacing the other tab's history with the
   committed page must not leave the engine with no history entry. */
static int test_recovered_history_keeps_an_entry(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char html[] = "<title>Test</title><p>Readable</p>";
    CHECK(browser_engine_commit_html(engine, "https://tabs.example/a",
                                     html, sizeof(html) - 1u, true)
          && browser_engine_commit_html(engine, "https://tabs.example/b",
                                        html, sizeof(html) - 1u, true)
          && browser_engine_commit_html(engine, "https://tabs.example/new",
                                        html, sizeof(html) - 1u, false));
    BrowserFrontendSnapshot view;
    CHECK(browser_engine_frontend_snapshot(engine, &view)
          && view.navigation->history_count >= 2);
    Budget *budget = browser_engine_budget(engine);
    budget_inject_failure_after(budget, 0);
    browser_engine_recover_tab_history(engine);
    budget_clear_failure_injection(budget);
    CHECK(browser_engine_frontend_snapshot(engine, &view)
          && view.navigation->history_count == 1
          && view.navigation->history_index == 0
          && !strcmp(navigation_current(view.navigation)->url,
                     "https://tabs.example/new"));
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_basic_tab_restores_its_own_view(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 8u * 1024u * 1024u;
    config.javascript.enabled = config.resources.enabled = config.fonts.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, NULL, 0);
    CHECK(engine != NULL);
    static const char url[] = "https://tabs.example/basic";
    static const char other_url[] = "https://tabs.example/other";
    static const char redirect_url[] = "https://tabs.example/redirect";
    static const char other[] = "<title>Other tab</title><p>Other page</p>";
    static const char opening[] = "<!doctype html><main><h1>Article</h1>"
        "<p>A readable article with an ordinary search form and a related link.</p>"
        "<form role=search action='/search'><input id=note type=search name=q value=original></form>";
    char html[4096];
    size_t bytes = sizeof(opening) - 1u;
    memcpy(html, opening, bytes);
    for (size_t p = 0; p < 28u; p++) {
        static const char paragraph[] = "<p>One more paragraph on this article.</p>";
        memcpy(html + bytes, paragraph, sizeof(paragraph) - 1u);
        bytes += sizeof(paragraph) - 1u;
    }
    static const char ending[] = "<a id=chapter href='/next'>Next chapter</a></main>";
    memcpy(html + bytes, ending, sizeof(ending));
    bytes += sizeof(ending) - 1u;
    CHECK(browser_engine_commit_html(engine, url, html, bytes, true));
    char css[SITE_ADAPTER_READER_CSS_LIMIT], adapter[32];
    CHECK(site_adapter_reader_css(url, SITE_ADAPTER_READER_FONT_SANS, 100u,
          css, sizeof(css), adapter, sizeof(adapter))
          && browser_engine_prepare_basic_view(engine, NULL)
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine));
    NavigationSession *navigation = browser_engine_navigation(engine);
    const LayoutDocument *layout = &navigation->page.layout;
    size_t input = 0;
    while (input < layout->control_count
          && !document_node_is_tag(layout->controls[input].node, LXB_TAG_INPUT)) input++;
    CHECK(input < layout->control_count
          && browser_engine_focus_node(engine, layout->controls[input].node)
          && browser_engine_replace_text(engine, "retained", 8u)
          && layout->link_count > 0u
          && browser_engine_focus_node(engine, layout->links[0].node));
    int saved_scroll = navigation_current(navigation)->scroll_y;
    CHECK(saved_scroll > 0);
    Budget *budget = browser_engine_budget(engine);
    BrowserTabs *tabs = browser_tabs_create(budget, navigation);
    CHECK(tabs != NULL);
    PspTabTransition transition = {0};
    char target[NAVIGATION_URL_LIMIT];
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_NEW_TAB, 0,
          other_url, NULL, &transition, target) == PSP_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 0,
          other_url, NULL, &transition, target) == PSP_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, html, bytes, false)
          && !navigation->page.basic_presentation
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(navigation->page.basic_presentation);
    BrowserFrontendSnapshot snapshot;
    CHECK(browser_engine_frontend_snapshot(engine, &snapshot)
          && navigation_current(navigation)->scroll_y == saved_scroll
          && snapshot.controller->focus_kind == CONTROLLER_FOCUS_LINK
          && !strcmp(layout->links[snapshot.controller->focus_index].url, "/next"));
    CHECK(input < layout->control_count
          && browser_engine_focus_node(engine, layout->controls[input].node));
    char value[32];
    CHECK(browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "retained"));
    CHECK(browser_engine_focus_node(engine, layout->links[0].node)
          && browser_engine_history_restore_scroll(engine, saved_scroll));
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 1,
          other_url, NULL, &transition, target) == PSP_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 0,
          other_url, NULL, &transition, target) == PSP_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, redirect_url, html, bytes, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL)
          && !navigation->page.basic_presentation
          && focus_control_id(engine, "note")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "original"));
    /* Leave the changed landing in the history and reload both tabs.
       Back in this tab must still request the original address and resume
       its saved Basic article, focus, viewport and private draft. */
    CHECK(browser_engine_commit_html(engine, other_url, other, sizeof(other) - 1u, true));
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 1,
        other_url, NULL, &transition, target) == PSP_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 0,
        other_url, NULL, &transition, target) == PSP_TAB_REQUEST_LOAD);
    CHECK(browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL));
    CHECK(go_back(engine, url, html));
    CHECK(navigation->page.basic_presentation);
    CHECK(browser_engine_frontend_snapshot(engine, &snapshot)
          && snapshot.controller->focus_kind == CONTROLLER_FOCUS_LINK);
    CHECK(navigation_current(navigation)->scroll_y == saved_scroll);
    CHECK(focus_control_id(engine, READER_EXTRACTED_ANCHOR_PREFIX "note")
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && !strcmp(value, "retained"));
    CHECK(browser_engine_commit_html(engine, redirect_url, html, bytes, true));
    /* A Basic tab with no edits has no allocated control records. It still
       owns its focused link and the viewport of the extracted article. */
    CHECK(browser_engine_prepare_basic_view(engine, NULL)
          && browser_engine_apply_basic_presentation(engine, css, strlen(css))
          && browser_engine_activate_basic_view(engine)
          && layout->link_count > 0u
          && browser_engine_focus_node(engine, layout->links[0].node));
    saved_scroll = navigation_current(navigation)->scroll_y;
    CHECK(saved_scroll > 0
          && psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 1,
             other_url, NULL, &transition, target) == PSP_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, other, sizeof(other) - 1u, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL)
          && psp_tabs_request(tabs, engine, true, PSP_UI_ACTION_SWITCH_TAB, 0,
             other_url, NULL, &transition, target) == PSP_TAB_REQUEST_LOAD
          && browser_engine_commit_html(engine, target, html, bytes, false)
          && psp_tabs_finish(tabs, engine, &transition, true, false, NULL)
          && browser_engine_frontend_snapshot(engine, &snapshot)
          && snapshot.controller->focus_kind == CONTROLLER_FOCUS_LINK
          && navigation_current(navigation)->scroll_y == saved_scroll);
    browser_tabs_destroy(tabs);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0);
    browser_engine_destroy(engine);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--selection-only"))
        return test_retained_tab_selection_and_failure();
    if (argc == 2 && !strcmp(argv[1], "--draft-only"))
        return test_tab_draft_stays_with_its_form();
    if (argc == 2 && !strcmp(argv[1], "--tab-refusals-only"))
        return test_tab_refusals_precede_the_draft_question();
    if (argc == 2 && !strcmp(argv[1], "--script-draft-only"))
        return test_script_filled_field_is_not_a_draft();
    if (argc == 2 && !strcmp(argv[1], "--draft-slots-only"))
        return test_user_drafts_take_history_slots_first();
    if (argc == 2 && !strcmp(argv[1], "--basic-only"))
        return test_basic_tab_restores_its_own_view();
    if (test_native_surface_capture() || test_retained_tab_selection_and_failure()
        || test_session_storage_follows_tab_identity()
        || test_committed_tab_restore_boundaries()
        || test_tab_draft_stays_with_its_form()
        || test_script_filled_field_is_not_a_draft()
        || test_user_drafts_take_history_slots_first()
        || test_tab_refusals_precede_the_draft_question()
        || test_recovered_history_keeps_an_entry()
        || test_basic_tab_restores_its_own_view()) return 1;
    puts("tab lifecycle tests passed");
    return 0;
}
