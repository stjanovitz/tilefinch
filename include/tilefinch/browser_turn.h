#ifndef TILEFINCH_BROWSER_TURN_H
#define TILEFINCH_BROWSER_TURN_H

#include "tilefinch/browser_engine.h"
#include "tilefinch/browser_watchdog.h"

/* The view controller borrows one engine. The SDK owns an asynchronous
   request ID; a modal device can use its fixed prompt kind instead. Never
   keep a DOM node or assume an unchanged URL means an unchanged page. */
typedef struct {
    uint64_t id, document, generation, turn;
    const BrowserEngine *owner;
} BrowserNativeRequest;
uint64_t browser_engine_turn_id(const BrowserEngine *engine);
/* A traversal within this live document needs no transport or loading UI. */
bool browser_turn_history_local(const BrowserEngine *engine, int delta);
/* Borrowed until mutation. NULL for invalid or same-document steps. */
const char *browser_turn_history_url(const BrowserEngine *engine, int delta);
BrowserNativeRequest browser_native_request(const BrowserEngine *engine, uint64_t id);
bool browser_native_current(const BrowserEngine *engine, const BrowserNativeRequest *request);
bool browser_native_consume(const BrowserEngine *engine, BrowserNativeRequest *request, uint64_t id);
bool browser_native_scripts(BrowserEngine *engine, BrowserNativeRequest *request,
                            uint64_t id, bool frames, bool allow);
bool browser_native_player(BrowserEngine *engine, uint64_t document, int64_t target,
                           ScriptMediaState state, double seconds, double duration);

typedef TilefinchActionInfo BrowserNativeAction;
#define browser_native_action tilefinch_action_info

/* One owner-thread turn. A device can run the phases separately around its
   input checkpoints; an SDK host normally uses the complete turn. No phase
   waits for a frame, publishes pixels, or owns a second queue. */
typedef struct {
    const char *url;
    const ControllerAction *action;
    size_t maximum_bytes;
    long timeout_ms;
    bool record_history;
    int history_delta; /* exactly one of url, action or a nonzero history delta */
} BrowserTurnRequest;

/* Dequeue once. A URL or form request borrows storage until dispatched;
   refresh notices never produce a dispatchable request. */
BrowserDeferredKind browser_turn_take_request(BrowserEngine *engine,
    BrowserDeferredNavigation *storage, BrowserTurnRequest *request,
    size_t maximum_bytes, long timeout_ms);

/* Terminal facts shared by the device recovery sheet and library. Never
   reconstruct a form submission or history traversal from a display URL. */
typedef struct {
    TilefinchDiagnosticCode code;
    bool retained_document, explicit_retry;
} BrowserViewOutcome;
BrowserViewOutcome browser_view_outcome(const BrowserEngine *engine,
                                         BrowserNavigationJobStatus status);
/* Before cancelling for suspension, copy only a plain address that can
   be offered again as a GET. Never retry a tab selection as navigation. */
const char *browser_turn_retry_target(const BrowserEngine *engine);

typedef struct {
    uint64_t time_us, canvas_time_us;
    size_t tiles, canvas_tiles;
} BrowserPaintSlice;

BrowserNavigationJobStatus browser_turn_begin(BrowserEngine *engine,
                                               BrowserTurnRequest request);
/* A cancel racing a completed navigation must report the actual outcome. */
BrowserNavigationJobStatus browser_turn_cancel(BrowserEngine *engine, const char *reason);
BrowserNavigationJobStatus browser_turn_supervise(BrowserEngine *engine,
    BrowserNavigationJobStatus status, BrowserWatchdog *watchdog,
    uint64_t now_us, size_t progress_units);
BrowserNavigationJobStatus browser_turn_pump(BrowserEngine *engine,
    const BrowserNavigationJobQuota *quota, size_t *boundaries);
/* Prevent a second animation from invalidating a partial frame. Check
   before sampling a device clock: skipped turns must not debit a tick. */
static inline bool browser_turn_runtime_ready(const BrowserEngine *engine)
{
    return !browser_engine_render_frame_pending(engine);
}
bool browser_turn_idle(BrowserEngine *engine, bool *changed);
BrowserRenderJobStatus browser_turn_paint(BrowserEngine *engine,
    BrowserPaintSlice slice, const TilefinchCancellation *cancel);

typedef struct {
    BrowserNavigationJobStatus navigation;
    BrowserDeferredKind notice;
    BrowserRenderJobStatus paint;
    bool painted, idle_work, runtime_failed;
} BrowserTurnResult;

BrowserTurnResult browser_turn_run(BrowserEngine *engine,
    bool loading, bool terminal_notice, size_t maximum_bytes, long timeout_ms,
    unsigned elapsed_ms, unsigned callbacks, const BrowserNavigationJobQuota *quota,
    BrowserPaintSlice paint, BrowserSuspendedStyle *style, unsigned normal_zoom);

#endif
