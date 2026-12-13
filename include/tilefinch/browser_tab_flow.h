#ifndef TILEFINCH_BROWSER_TAB_FLOW_H
#define TILEFINCH_BROWSER_TAB_FLOW_H

#include "tilefinch/browser_engine.h"
#include "tilefinch/browser_tabs.h"
#include "tilefinch/browser_turn.h"

typedef enum { BROWSER_TAB_NEW, BROWSER_TAB_SWITCH, BROWSER_TAB_CLOSE } BrowserTabAction;

/* A pending selection owns facts about the previous and target tabs, not
   the live document. Native Home may show a retained tab with no matching
   document loaded, so selecting that same tab can still require navigation. */
typedef struct {
    bool pending;
    bool added_target;
    bool hibernate_previous_after_success;
    size_t previous_index;
    size_t target_index;
    size_t close_after_success;
} BrowserTabTransition;

bool browser_tabs_queue_link(BrowserTabs *tabs, BrowserEngine *engine,
    const BrowserTabTransition *transition, const BrowserPageTarget *target, size_t *index);

typedef enum {
    BROWSER_TAB_REQUEST_REFUSED = 0,
    BROWSER_TAB_REQUEST_CAPTURE_FAILED,
    BROWSER_TAB_REQUEST_HIBERNATION_FAILED,
    BROWSER_TAB_REQUEST_COMPLETE,
    BROWSER_TAB_REQUEST_LOAD,
    /* A page load or another tab change is still in progress. */
    BROWSER_TAB_REQUEST_BUSY
} BrowserTabRequestResult;

BrowserTabRequestResult browser_tabs_request(
    BrowserTabs *tabs, BrowserEngine *engine,
    bool capture_current_document, BrowserTabAction action, size_t requested_index,
    const char *homepage_url, const char *hibernation_path,
    BrowserTabTransition *transition, char destination[NAVIGATION_URL_LIMIT]);
bool browser_tabs_finish(
    BrowserTabs *tabs, BrowserEngine *engine, BrowserTabTransition *transition,
    bool succeeded, bool hibernation_enabled, const char *hibernation_path);
/* A committed page remains authoritative if its history is only partially
   restored. Only a committed close may remove its associated frontend row. */
typedef struct {
    BrowserViewOutcome outcome;
    bool switching, restored;
    size_t closed_index;
} BrowserTabCompletion;
BrowserTabCompletion browser_tabs_settle(BrowserTabs *tabs, BrowserEngine *engine,
    BrowserTabTransition *transition, BrowserNavigationJobStatus status,
    bool hibernate, const char *path);
bool browser_tabs_finish_native(BrowserTabs *tabs, BrowserEngine *engine,
    BrowserTabTransition *transition, const char *url, const char *title,
    bool hibernate, const char *path);
/* Attach the restored session to the already committed startup document. */
bool browser_tabs_bind_startup(BrowserTabs *tabs, BrowserEngine *engine);
/* Persist a stable selection only. Native surfaces may cover a backing page
   that is not the selected tab, so never copy it over that tab. */
bool browser_tabs_checkpoint(BrowserTabs *tabs, BrowserEngine *engine,
    const BrowserTabTransition *transition, bool capture, const char *path,
    const char *hibernation_path);
#endif
