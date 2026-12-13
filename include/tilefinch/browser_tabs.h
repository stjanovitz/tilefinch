#ifndef TILEFINCH_BROWSER_TABS_H
#define TILEFINCH_BROWSER_TABS_H

#include <stdbool.h>
#include <stddef.h>

#include "tilefinch/budget.h"
#include "tilefinch/navigation.h"

#define BROWSER_TAB_LIMIT 5u
#define BROWSER_TAB_HISTORY_LIMIT 4u
#define BROWSER_TAB_LABEL_LIMIT 64u
#define BROWSER_TAB_HIBERNATION_FILE_LIMIT (16u * 1024u)
#define BROWSER_TAB_SESSION_FILE_LIMIT \
    (BROWSER_TAB_LIMIT * (BROWSER_TAB_HIBERNATION_FILE_LIMIT + 32u) + 16u)
#define BROWSER_TAB_FIND_QUERY_LIMIT 96u

typedef struct {
    char url[NAVIGATION_URL_LIMIT];
    char title[NAVIGATION_TITLE_LIMIT];
    union { PageViewState view; struct { TILEFINCH_PAGE_VIEW_FIELDS; }; };
    bool view_detached;
    int detached_scroll_y;
} BrowserTabHistoryEntry;

typedef struct BrowserTabControls BrowserTabControls;

typedef struct {
    BrowserTabHistoryEntry history[BROWSER_TAB_HISTORY_LIMIT];
    size_t history_count;
    size_t history_index;
    /* Optional budgeted, RAM-only controls and redirect aliases. */
    BrowserTabControls *controls;
} BrowserTabSnapshot;

typedef struct BrowserTabs BrowserTabs;

/*
 * Tabs deliberately retain navigation facts, not page graphs. Exactly one
 * BrowserEngine remains live; switching reloads through its shared HTTP cache,
 * cookies, and storage, then restores this bounded history/viewport snapshot.
 */
BrowserTabs *browser_tabs_create(
    Budget *budget, const NavigationSession *initial_navigation);
void browser_tabs_destroy(BrowserTabs *tabs);

size_t browser_tabs_count(const BrowserTabs *tabs);
size_t browser_tabs_active_index(const BrowserTabs *tabs);
const BrowserTabSnapshot *browser_tabs_tab(
    const BrowserTabs *tabs, size_t index);
const BrowserTabSnapshot *browser_tabs_active(const BrowserTabs *tabs);
const char *browser_tabs_title(const BrowserTabs *tabs, size_t index);
bool browser_tabs_hibernated(const BrowserTabs *tabs, size_t index);
/* Session-only: selecting a queued tab is provisional until its page commits. */
bool browser_tabs_queued(const BrowserTabs *tabs, size_t index);
void browser_tabs_mark_loaded(BrowserTabs *tabs);

bool browser_tabs_capture_active(
    BrowserTabs *tabs, const NavigationSession *navigation);
bool browser_tabs_select(BrowserTabs *tabs, size_t index);
/* Record a destination without changing the live document or its storage
   scope. The ordinary switch path will load this entry on first use. */
bool browser_tabs_add_background(BrowserTabs *tabs, const char *url, const char *title,
                                 size_t *created_index);
bool browser_tabs_add(
    BrowserTabs *tabs, const char *url, const char *title,
    size_t *created_index);
bool browser_tabs_remove(BrowserTabs *tabs, size_t index);
bool browser_tabs_reset(
    BrowserTabs *tabs, size_t index, const char *url, const char *title);
bool browser_tabs_update_active_document(
    BrowserTabs *tabs, const char *url, const char *title);
const char *browser_tabs_active_find_query(const BrowserTabs *tabs);
bool browser_tabs_set_active_find_query(BrowserTabs *tabs,
                                        const char *query);

/* Exactly one inactive tab may occupy the transactional disk slot. The
   in-memory snapshot is released only after a complete file is durable; a
   failed rehydrate leaves the hibernated slot untouched. */
bool browser_tabs_hibernate(
    BrowserTabs *tabs, size_t index, const char *path);
bool browser_tabs_rehydrate(
    BrowserTabs *tabs, size_t index, const char *path);
/* Session snapshots contain only bounded navigation facts. They are written
   transactionally on controlled persistence points and never read unless the
   user's existing restore-last-page option is enabled. A temporarily refused
   restore prevents saving over that unread session until a later restore
   succeeds or establishes that no readable session exists. Each refused
   save reads the unread files again: absent or invalid ones stop blocking;
   one that reads intact keeps saves refused for the run (the next boot
   restores it). */
bool browser_tabs_save_session(
    BrowserTabs *tabs, const char *path, const char *hibernation_path);
bool browser_tabs_restore_session(BrowserTabs *tabs, const char *path);
/* Validate the full saved session without adopting it or repairing files.
   An absent session is success with an empty destination. */
bool browser_tabs_session_target(Budget *budget, const char *path, char url[NAVIGATION_URL_LIMIT]);
/* Remove the session and its save/recovery sidecars, not live tabs or the
   active hibernation file. tabs may be NULL. Missing files are success. */
bool browser_tabs_clear_session(BrowserTabs *tabs, const char *path);
bool browser_tabs_session_save_blocked(const BrowserTabs *tabs);
size_t browser_tabs_resident_bytes(const BrowserTabs *tabs);

bool browser_tab_history_records(
    const BrowserTabSnapshot *tab,
    NavigationHistoryRecord records[BROWSER_TAB_HISTORY_LIMIT],
    size_t *count, size_t *current_index);
size_t browser_tabs_owned_bytes(void);

#endif
