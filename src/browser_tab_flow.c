#include "tilefinch/browser_tab_flow.h"
#include "tilefinch/media_capture.h"
#include "store_io.h"
#include <stdio.h>
#include <string.h>

#define BROWSER_TAB_INDEX_NONE ((size_t)-1)

bool browser_tabs_queue_link(BrowserTabs *tabs, BrowserEngine *engine,
    const BrowserTabTransition *transition, const BrowserPageTarget *target, size_t *index)
{
    if (!tabs || !engine || !transition || transition->pending || !target
        || target->kind != BROWSER_TARGET_LINK
        || browser_session_captive_portal_active(browser_engine_session_view(engine)))
        return false;
    char url[NAVIGATION_URL_LIMIT];
    PageHeading label;
    return (browser_engine_target_url(engine, target, url, sizeof(url)) & BROWSER_ACTION_OPEN_TAB)
        && browser_tabs_add_background(tabs, url,
            browser_engine_link_label(engine, target, &label) ? label.text : url, index);
}

BrowserTabRequestResult browser_tabs_request(
    BrowserTabs *tabs, BrowserEngine *engine,
    bool capture_current_document,
    BrowserTabAction action, size_t requested_index, const char *homepage_url,
    const char *hibernation_path, BrowserTabTransition *transition,
    char destination[NAVIGATION_URL_LIMIT])
{
    if (tabs == NULL || engine == NULL || transition == NULL
        || destination == NULL) return BROWSER_TAB_REQUEST_REFUSED;
    if (transition->pending || browser_engine_navigation_pending(engine))
        return BROWSER_TAB_REQUEST_BUSY;
    size_t previous = browser_tabs_active_index(tabs);
    size_t count = browser_tabs_count(tabs);
    if (action == BROWSER_TAB_SWITCH && requested_index == previous
        && capture_current_document) return BROWSER_TAB_REQUEST_COMPLETE;
    /* Refuse what cannot be done before the departure below can ask
       whether to leave a draft. */
    if ((action == BROWSER_TAB_SWITCH && requested_index >= count)
        || (action == BROWSER_TAB_NEW && count >= BROWSER_TAB_LIMIT)
        || (action != BROWSER_TAB_SWITCH
            && action != BROWSER_TAB_NEW
            && action != BROWSER_TAB_CLOSE))
        return BROWSER_TAB_REQUEST_REFUSED;
    if (capture_current_document
        && action != BROWSER_TAB_CLOSE) {
        if (!browser_engine_prepare_tab_departure(engine)
            || !browser_engine_capture_tab(engine, tabs))
            return BROWSER_TAB_REQUEST_CAPTURE_FAILED;
    }

    size_t target = previous;
    size_t close_after = BROWSER_TAB_INDEX_NONE;
    bool added = false;
    if (action == BROWSER_TAB_SWITCH) {
        if (requested_index >= browser_tabs_count(tabs))
            return BROWSER_TAB_REQUEST_REFUSED;
        target = requested_index;
        if (browser_tabs_hibernated(tabs, target)
            && !browser_tabs_rehydrate(
                   tabs, target, hibernation_path))
            return BROWSER_TAB_REQUEST_HIBERNATION_FAILED;
        if (!browser_tabs_select(tabs, target))
            return BROWSER_TAB_REQUEST_REFUSED;
    } else if (action == BROWSER_TAB_NEW) {
        if (!browser_tabs_add(
                tabs, homepage_url, "New Tab", &target))
            return BROWSER_TAB_REQUEST_REFUSED;
        added = true;
    } else if (action == BROWSER_TAB_CLOSE) {
        if (requested_index >= count || count <= 1u)
            return BROWSER_TAB_REQUEST_REFUSED;
        if (requested_index != previous) {
            bool hibernated = browser_tabs_hibernated(
                tabs, requested_index);
            bool removed = browser_tabs_remove(tabs, requested_index);
            if (removed && hibernated && hibernation_path)
                (void) store_remove(hibernation_path);
            return removed ? BROWSER_TAB_REQUEST_COMPLETE
                           : BROWSER_TAB_REQUEST_REFUSED;
        }
        target = previous + 1u < count ? previous + 1u : previous - 1u;
        close_after = previous;
        if (browser_tabs_hibernated(tabs, target)
            && !browser_tabs_rehydrate(
                   tabs, target, hibernation_path))
            return BROWSER_TAB_REQUEST_HIBERNATION_FAILED;
        if (!browser_tabs_select(tabs, target))
            return BROWSER_TAB_REQUEST_REFUSED;
    } else {
        return BROWSER_TAB_REQUEST_REFUSED;
    }

    NavigationHistoryRecord records[BROWSER_TAB_HISTORY_LIMIT];
    size_t current;
    if (!browser_tab_history_records(browser_tabs_active(tabs), records, NULL, &current)) {
        if (added) (void) browser_tabs_remove(tabs, target);
        (void) browser_tabs_select(tabs, previous);
        return BROWSER_TAB_REQUEST_REFUSED;
    }
    const NavigationHistoryRecord *entry = &records[current];
    snprintf(destination, NAVIGATION_URL_LIMIT, "%s",
             entry->effective_url == NULL ? entry->url : entry->effective_url);
    *transition = (BrowserTabTransition) {
        .pending = true,
        .added_target = added,
        .hibernate_previous_after_success = added,
        .previous_index = previous,
        .target_index = target,
        .close_after_success = close_after
    };
    if (!browser_engine_set_tab_restore(engine, entry)) {
        (void) browser_tabs_finish(tabs, engine, transition, false, false, NULL);
        return BROWSER_TAB_REQUEST_CAPTURE_FAILED;
    }
    /* Never keep hardware microphone capture running across a tab switch or
       new-tab navigation while the incumbent runtime waits for commit. */
    tilefinch_media_capture_stop(MEDIA_CAPTURE_END_NAVIGATION);
    return BROWSER_TAB_REQUEST_LOAD;
}

BrowserTabCompletion browser_tabs_settle(BrowserTabs *tabs, BrowserEngine *engine,
    BrowserTabTransition *transition, BrowserNavigationJobStatus status,
    bool hibernate, const char *path)
{
    BrowserTabCompletion result = {
        .outcome = browser_view_outcome(engine, status),
        .closed_index = BROWSER_TAB_INDEX_NONE
    };
    if (!transition || status == BROWSER_NAVIGATION_JOB_PENDING ||
        status == BROWSER_NAVIGATION_JOB_IDLE) return result;
    bool committed = status == BROWSER_NAVIGATION_JOB_SUCCEEDED;
    result.switching = transition->pending;
    if (result.switching) {
        /* Selecting the tab again retries the transaction. Reissuing the
           URL alone would replace whichever tab we just rolled back to. */
        result.outcome.explicit_retry = false;
        if (committed) result.closed_index = transition->close_after_success;
        result.restored = browser_tabs_finish(tabs, engine, transition, committed, hibernate, path);
    } else result.restored = !committed || !tabs || browser_engine_capture_tab(engine, tabs);
    return result;
}

static void finish_selection(BrowserTabs *tabs, BrowserTabTransition *transition,
    bool committed, bool hibernate, const char *path)
{
    if (!committed) {
        if (transition->added_target)
            (void) browser_tabs_remove(tabs, transition->target_index);
        (void) browser_tabs_select(tabs, transition->previous_index);
    } else {
        browser_tabs_mark_loaded(tabs);
        if (transition->close_after_success != BROWSER_TAB_INDEX_NONE)
            (void) browser_tabs_remove(tabs, transition->close_after_success);
        if (hibernate && transition->hibernate_previous_after_success
            && transition->previous_index < browser_tabs_count(tabs)
            && transition->previous_index != browser_tabs_active_index(tabs))
            (void) browser_tabs_hibernate(tabs, transition->previous_index, path);
    }
    memset(transition, 0, sizeof(*transition));
}

bool browser_tabs_finish_native(BrowserTabs *tabs, BrowserEngine *engine,
    BrowserTabTransition *transition, const char *url, const char *title,
    bool hibernate, const char *path)
{
    if (!tabs || !engine || !transition || !transition->pending) return false;
    (void) browser_engine_set_tab_restore(engine, NULL);
    bool committed = browser_tabs_update_active_document(tabs, url, title);
    finish_selection(tabs, transition, committed, hibernate, path);
    return committed;
}

bool browser_tabs_finish(
    BrowserTabs *tabs, BrowserEngine *engine,
    BrowserTabTransition *transition, bool succeeded,
    bool hibernation_enabled, const char *hibernation_path)
{
    if (tabs == NULL || engine == NULL || transition == NULL
        || !transition->pending) return false;
    (void) browser_engine_set_tab_restore(engine, NULL);
    if (!succeeded) {
        finish_selection(tabs, transition, false, false, NULL);
        return true;
    }

    const BrowserTabSnapshot *tab = browser_tabs_active(tabs);
    NavigationHistoryRecord records[BROWSER_TAB_HISTORY_LIMIT];
    size_t count = 0, current = 0;
    bool restored = browser_tab_history_records(tab, records, &count, &current)
        && browser_engine_restore_tab_entries(engine, records, count, current);
    if (restored) {
        (void) browser_engine_restore_tab_view(engine, &records[current]);
    } else {
        /* The page itself committed. Retain its truthful one-entry history,
           even if the bounded history copy was refused. */
        browser_engine_recover_tab_history(engine);
        (void) browser_engine_capture_history_controls(engine);
    }
    finish_selection(tabs, transition, true, restored && hibernation_enabled, hibernation_path);
    return browser_engine_capture_tab(engine, tabs) && restored;
}

bool browser_tabs_bind_startup(BrowserTabs *tabs, BrowserEngine *engine)
{
    BrowserTabTransition startup = {.pending = true, .close_after_success = BROWSER_TAB_INDEX_NONE};
    return browser_tabs_finish(tabs, engine, &startup, true, false, NULL);
}

bool browser_tabs_checkpoint(BrowserTabs *tabs, BrowserEngine *engine,
    const BrowserTabTransition *transition, bool capture, const char *path,
    const char *hibernation_path)
{
    return tabs && engine && transition && !transition->pending
        && !browser_engine_navigation_pending(engine)
        && !browser_session_captive_portal_active(browser_engine_session_view(engine))
        && (!capture || browser_engine_capture_tab(engine, tabs))
        && browser_tabs_save_session(tabs, path, hibernation_path);
}
