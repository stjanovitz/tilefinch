#include "tilefinch/view_tabs.h"

typedef struct { TilefinchReopen open; void *user; } LocalReopen;

static bool reopen_local(BrowserEngine *engine, const char *url, const char *title, void *context)
{
    (void)engine;
    LocalReopen *request = context;
    return request->open(url, title, request->user);
}

TilefinchLocalResult tilefinch_view_reopen_history(TilefinchView *v, int delta,
    const char *expected_url, bool restore_scroll, TilefinchReopen open, void *user)
{
    if (!active(v) || !open || !expected_url || !delta || v->tabs.transition.pending || draft_waiting(v)
        || v->load.status == TILEFINCH_NAV_LOADING)
        return TILEFINCH_HISTORY_UNAVAILABLE;
    if (v->defer_draft_loss && browser_engine_draft_at_risk(v->engine, NULL, delta, false))
        return TILEFINCH_HISTORY_DECLINED;
    LocalReopen request = {open, user};
    switch (browser_engine_open_local_by(v->engine, delta, expected_url, restore_scroll,
                                         reopen_local, &request)) {
    case BROWSER_HISTORY_DECLINED: return TILEFINCH_HISTORY_DECLINED;
    case BROWSER_HISTORY_OPEN_FAILED: return TILEFINCH_HISTORY_OPEN_FAILED;
    case BROWSER_HISTORY_OPENED:
        invalidate_page_handles(v);
        return TILEFINCH_HISTORY_OPENED;
    default: return TILEFINCH_HISTORY_UNAVAILABLE;
    }
}

int tilefinch_view_return_direction(const TilefinchView *v)
{
    if (!active(v)) return 0;
    switch (browser_engine_last_navigation_return_target(v->engine)) {
    case BROWSER_NAVIGATION_RETURN_BACK: return -1;
    case BROWSER_NAVIGATION_RETURN_FORWARD: return 1;
    default: return 0;
    }
}

bool tilefinch_view_document_url(const TilefinchView *v, char *url, size_t capacity)
{
    if (!url || !capacity) return false;
    url[0] = 0;
    return active(v) && browser_engine_page_document_url(v->engine, url, capacity);
}

TilefinchTabStartup tilefinch_view_start_tabs(TilefinchView *v, const char *path)
{
    if (!idle_navigation(v) || v->storage.scope || v->tabs.model || browser_engine_navigation_pending(v->engine))
        return TILEFINCH_TABS_UNAVAILABLE;
    v->tabs.model = browser_engine_create_tabs(v->engine);
    if (!v->tabs.model) return TILEFINCH_TABS_UNAVAILABLE;
    v->tabs.changed = true;
    if (!path || !browser_tabs_restore_session(v->tabs.model, path)) return TILEFINCH_TABS_CREATED;
    /* The host has already followed the saved target. Preserve the reached
       URL on redirect, and retain even a partially restored history. */
    (void)browser_tabs_bind_startup(v->tabs.model, v->engine);
    v->tabs.save_blocked = false;
    return TILEFINCH_TABS_RESTORED;
}

TilefinchTabList tilefinch_view_tab_list(const TilefinchView *v)
{
    if (!active(v)) return (TilefinchTabList){0};
    return (TilefinchTabList){browser_tabs_count(v->tabs.model), browser_tabs_active_index(v->tabs.model),
        v->tabs.transition.pending, v->tabs.save_blocked || browser_tabs_session_save_blocked(v->tabs.model)};
}

TilefinchTabInfo tilefinch_view_tab_info(const TilefinchView *v, size_t i)
{
    TilefinchTabInfo row = {.query = ""};
    if (!active(v) || i >= browser_tabs_count(v->tabs.model)) return row;
    const BrowserTabSnapshot *tab = browser_tabs_tab(v->tabs.model, i);
    row.title = row.label = browser_tabs_title(v->tabs.model, i);
    row.queued = browser_tabs_queued(v->tabs.model, i);
    row.hibernated = browser_tabs_hibernated(v->tabs.model, i);
    if (i == browser_tabs_active_index(v->tabs.model)) row.query = browser_tabs_active_find_query(v->tabs.model);
    if (tab && tab->history_index < tab->history_count) {
        const BrowserTabHistoryEntry *entry = &tab->history[tab->history_index];
        row.url = entry->url;
        if (*entry->title) row.title = entry->title;
    }
    return row;
}

TilefinchTabRequest tilefinch_view_begin_tab(TilefinchView *v, bool capture,
    TilefinchTabAction action, size_t index, const char *home, const char *hibernation,
    char destination[TILEFINCH_URL_CAPACITY])
{
    if (!active(v) || !v->tabs.model || (unsigned)action > TILEFINCH_TAB_CLOSE)
        return TILEFINCH_TAB_REFUSED;
    if (!idle_navigation(v) || v->tabs.temporary) return TILEFINCH_TAB_BUSY;
    BrowserTabAction op = action == TILEFINCH_TAB_SWITCH ? BROWSER_TAB_SWITCH
        : action == TILEFINCH_TAB_CLOSE ? BROWSER_TAB_CLOSE : BROWSER_TAB_NEW;
    switch (browser_tabs_request(v->tabs.model, v->engine, capture, op, index,
                                 home, hibernation, &v->tabs.transition, destination)) {
    case BROWSER_TAB_REQUEST_CAPTURE_FAILED: return TILEFINCH_TAB_CAPTURE_FAILED;
    case BROWSER_TAB_REQUEST_HIBERNATION_FAILED: return TILEFINCH_TAB_HIBERNATION_FAILED;
    case BROWSER_TAB_REQUEST_BUSY: return TILEFINCH_TAB_BUSY;
    case BROWSER_TAB_REQUEST_LOAD:
    case BROWSER_TAB_REQUEST_COMPLETE:
        v->tabs.changed = true;
        return v->tabs.transition.pending ? TILEFINCH_TAB_LOAD : TILEFINCH_TAB_COMPLETE;
    default: return TILEFINCH_TAB_REFUSED;
    }
}

bool tilefinch_view_commit_native_tab(TilefinchView *v, const char *url, const char *title,
    bool hibernate, const char *path)
{
    if (!active(v) || v->tabs.temporary || v->load.status == TILEFINCH_NAV_LOADING
        || !v->tabs.transition.pending || browser_engine_navigation_pending(v->engine)) return false;
    v->tabs.changed = true;
    return browser_tabs_finish_native(v->tabs.model, v->engine, &v->tabs.transition, url, title, hibernate, path);
}

TilefinchTabCompletion tilefinch_view_finish_tabs(TilefinchView *v, TilefinchNavigation status,
    bool hibernate, const char *path)
{
    if (!active(v) || v->load.status == TILEFINCH_NAV_LOADING
        || browser_engine_navigation_pending(v->engine)
        || (status != TILEFINCH_NAV_SUCCEEDED && status != TILEFINCH_NAV_FAILED
            && status != TILEFINCH_NAV_CANCELLED))
        return (TilefinchTabCompletion){.closed_index = SIZE_MAX};
    bool opening = v->tabs.transition.pending && v->tabs.transition.added_target;
    BrowserTabCompletion result = browser_tabs_settle(v->tabs.model, v->engine, &v->tabs.transition, status,
                                                       hibernate && !v->tabs.temporary, path);
    if (v->tabs.temporary && result.switching &&
        ((opening && status != TILEFINCH_NAV_SUCCEEDED) || result.closed_index != SIZE_MAX))
        v->tabs.temporary = v->tabs.origin = 0;
    if (result.switching || status == TILEFINCH_NAV_SUCCEEDED) v->tabs.changed = true;
    return (TilefinchTabCompletion){result.switching, result.restored, result.outcome.explicit_retry,
                                    result.closed_index, (unsigned)result.outcome.code};
}

bool tilefinch_view_checkpoint_tabs(TilefinchView *v, bool capture, const char *path,
    const char *hibernation)
{
    return active(v) && !v->tabs.temporary && !v->tabs.save_blocked && path && *path
        && browser_tabs_checkpoint(v->tabs.model, v->engine, &v->tabs.transition, capture, path, hibernation);
}

bool tilefinch_view_clear_tab_session(TilefinchView *v, const char *path)
{
    if (!active(v) || !path || !*path || !browser_tabs_clear_session(v->tabs.model, path)) return false;
    v->tabs.save_blocked = false;
    return true;
}

bool tilefinch_view_wake_tabs(TilefinchView *v, const char *path)
{
    if (!active(v)) return false;
    for (size_t i = 0; i < browser_tabs_count(v->tabs.model); ++i) {
        if (!browser_tabs_hibernated(v->tabs.model, i)) continue;
        if (!path || !browser_tabs_rehydrate(v->tabs.model, i, path)) return false;
        v->tabs.changed = true;
    }
    return true;
}

bool tilefinch_view_begin_temporary_tab(TilefinchView *v, const char *url, const char *title)
{
    if (!idle_navigation(v) || !v->tabs.model || v->tabs.temporary || !url || !title
        || browser_tabs_count(v->tabs.model) >= TILEFINCH_TAB_LIMIT || !tilefinch_view_capture_tab(v))
        return false;
    size_t previous = browser_tabs_active_index(v->tabs.model), index;
    if (!browser_tabs_add(v->tabs.model, url, title, &index)) return false;
    v->tabs.temporary = (uint8_t)(index + 1);
    v->tabs.origin = (uint8_t)(previous + 1);
    v->tabs.transition = (BrowserTabTransition){.pending = true, .added_target = true,
        .previous_index = previous, .target_index = index, .close_after_success = SIZE_MAX};
    return true;
}

bool tilefinch_view_return_temporary_tab(TilefinchView *v)
{
    if (!active(v) || !v->tabs.temporary || v->tabs.transition.pending
        || !browser_tabs_select(v->tabs.model, v->tabs.origin - 1u)) return false;
    v->tabs.transition = (BrowserTabTransition){.pending = true, .previous_index = v->tabs.temporary - 1u,
        .target_index = v->tabs.origin - 1u, .close_after_success = v->tabs.temporary - 1u};
    v->tabs.changed = true;
    return true;
}

void tilefinch_view_drop_temporary_tab(TilefinchView *v)
{
    if (!active(v) || !v->tabs.temporary) return;
    (void)browser_tabs_remove(v->tabs.model, v->tabs.temporary - 1u);
    (void)browser_tabs_select(v->tabs.model, v->tabs.origin - 1u);
    v->tabs.transition = (BrowserTabTransition){0};
    v->tabs.temporary = v->tabs.origin = 0;
    v->tabs.changed = true;
}
