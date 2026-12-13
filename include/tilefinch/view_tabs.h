/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_VIEW_TABS_H
#define TILEFINCH_VIEW_TABS_H

#include "tilefinch/embed.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Reopen a local history entry in place. The callback is synchronous. It
   must not push history, destroy the view or initiate another traversal.
   Returning false rolls back the cursor; do not publish on failure.
   Ask for scroll restoration only for a document, not a native overlay. */
typedef enum {
    TILEFINCH_HISTORY_UNAVAILABLE, TILEFINCH_HISTORY_DECLINED,
    TILEFINCH_HISTORY_OPEN_FAILED, TILEFINCH_HISTORY_OPENED
} TilefinchLocalResult;
typedef bool (*TilefinchReopen)(const char *url, const char *title, void *user);
TilefinchLocalResult tilefinch_view_reopen_history(TilefinchView *, int delta,
    const char *expected_url, bool restore_scroll, TilefinchReopen open, void *user);
/* Direction back to the origin of the last successful traversal. A Back
   traversal returns +1. Zero means no history target is available. */
int tilefinch_view_return_direction(const TilefinchView *);
/* The loaded document, which can differ from an overlay's history URL. */
bool tilefinch_view_document_url(const TilefinchView *, char *url, size_t capacity);

/* Split-phase tabs for hosts with native surfaces, a custom loading loop
   and optional disk hibernation. Use instead of the automatic tab methods.
   The view owns the history and any provisional selection. */
typedef enum {
    TILEFINCH_TABS_UNAVAILABLE, TILEFINCH_TABS_CREATED, TILEFINCH_TABS_RESTORED
} TilefinchTabStartup;
typedef struct {
    size_t count, selected;
    bool pending, save_blocked;
} TilefinchTabList;
typedef struct {
    const char *title, *label, *url, *query; /* query is for the selected tab only */
    bool queued, hibernated;
} TilefinchTabInfo;
typedef enum {
    TILEFINCH_TAB_NEW, TILEFINCH_TAB_SWITCH, TILEFINCH_TAB_CLOSE
} TilefinchTabAction;
typedef enum {
    TILEFINCH_TAB_REFUSED, TILEFINCH_TAB_CAPTURE_FAILED, TILEFINCH_TAB_HIBERNATION_FAILED,
    TILEFINCH_TAB_COMPLETE, TILEFINCH_TAB_LOAD, TILEFINCH_TAB_BUSY
} TilefinchTabRequest;
typedef struct {
    bool switching, restored, explicit_retry;
    size_t closed_index; /* SIZE_MAX unless the tab was actually removed */
    unsigned code;
} TilefinchTabCompletion;

/* Call once after committing the startup target (including a redirect).
   A NULL path starts a fresh session. An unread file blocks replacement. */
TilefinchTabStartup tilefinch_view_start_tabs(TilefinchView *, const char *path);
TilefinchTabList tilefinch_view_tab_list(const TilefinchView *);
/* Strings borrowed until the next mutation. A hibernated tab has no URL. */
TilefinchTabInfo tilefinch_view_tab_info(const TilefinchView *, size_t index);

/* Capture only when the document, not native chrome, owns the current tab.
   LOAD requires either a native commit or a terminal finish (including if
   starting the host's load fails). Other results leave no work to do. */
TilefinchTabRequest tilefinch_view_begin_tab(TilefinchView *, bool capture,
    TilefinchTabAction, size_t index, const char *home, const char *hibernation,
    char destination[TILEFINCH_URL_CAPACITY]);
bool tilefinch_view_commit_native_tab(TilefinchView *, const char *url, const char *title,
    bool hibernate, const char *hibernation);
/* Also call after ordinary split-phase navigation, to capture the live tab. */
TilefinchTabCompletion tilefinch_view_finish_tabs(TilefinchView *, TilefinchNavigation,
    bool hibernate, const char *hibernation);
bool tilefinch_view_checkpoint_tabs(TilefinchView *, bool capture, const char *path,
    const char *hibernation);
bool tilefinch_view_clear_tab_session(TilefinchView *, const char *path);
bool tilefinch_view_wake_tabs(TilefinchView *, const char *hibernation);

/* Temporary modal navigation is never checkpointed. Return selects the
   origin provisionally. Drop abandons either leg without capturing the
   temporary page or any closing placeholder over the originating tab. */
bool tilefinch_view_begin_temporary_tab(TilefinchView *, const char *url, const char *title);
bool tilefinch_view_return_temporary_tab(TilefinchView *);
void tilefinch_view_drop_temporary_tab(TilefinchView *);

#ifdef __cplusplus
}
#endif

#endif
