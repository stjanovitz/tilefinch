/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_APPLICATION_H
#define TILEFINCH_APPLICATION_H

#include "tilefinch/bridge.h"
#include "tilefinch/scheduling.h"
#include <limits.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TILEFINCH_APP_ORIGIN "https://app.invalid"
#define TILEFINCH_APP_MAX_ASSETS 256u
#define TILEFINCH_APP_MAX_BYTES (16u * 1024u * 1024u)

/* Borrowed, immutable until context destruction. Paths are absolute inside
   the bundle, not filesystem names. MIME types have no parameters. A fixed
   record without struct_size: the packer generates arrays of it, and it
   will not grow. */
typedef struct {
    const char *path, *type;
    const void *data;
    size_t size;
} TilefinchAppAsset;

typedef enum {
    TILEFINCH_APP_LOG, TILEFINCH_APP_WARNING, TILEFINCH_APP_ERROR,
    TILEFINCH_APP_MISSING, TILEFINCH_APP_BLOCKED, TILEFINCH_APP_LIMIT
} TilefinchAppDiagnostic;

/* Optional owner-thread callback. Do not reenter the SDK. Text is borrowed
   for the call only and may contain private application data. Reports are
   rate limited per context: each class starts with BURST reports and
   regains one per REFILL_MS of stepped time. ERROR and later kinds have
   their own allowance, so logs and warnings cannot starve them. After a
   gap, one report of the same class (WARNING or ERROR) gives the number
   skipped before the next report that gets through. */
#define TILEFINCH_APP_LOG_BURST 64u
#define TILEFINCH_APP_LOG_REFILL_MS 250u
#define TILEFINCH_APP_ERROR_BURST 16u
#define TILEFINCH_APP_ERROR_REFILL_MS 1000u
typedef void (*TilefinchAppReport)(void *user, TilefinchAppDiagnostic kind, const char *text);

typedef struct {
    size_t struct_size;
    const TilefinchAppAsset *assets;
    size_t count;
    TilefinchAppReport report;
    void *user;
} TilefinchAppConfig;

/* Copies config, not assets. Requires /index.html. No external HTTP driver
   or replay; user link activations are offered to the host. */
TilefinchContext *tilefinch_app_context_create(size_t memory_bytes,
    const TilefinchHostServices *host, const TilefinchAppConfig *config);

/* Managed runner only. POSIX, private host-owned directory, not the page
   storage driver. Stage only trusted packages; checksums detect damage,
   not authorship. Promotion requires ready + paint and any probation.
   Keep the compiled fallback valid for the lifetime of the context. */
TilefinchContext *tilefinch_app_store_create(size_t memory_bytes,
    const TilefinchHostServices *host, const TilefinchAppConfig *fallback,
    const char *directory);
/* Alternative to the POSIX directory. Operations are synchronous, exclusive,
   non-reentrant and durable. read(NULL,0) queries size; a data read must
   fill the exact requested size. move replaces its target atomically. */
typedef enum {
    TILEFINCH_SLOT_PENDING, TILEFINCH_SLOT_TRIAL, TILEFINCH_SLOT_ACTIVE, TILEFINCH_SLOT_STATE
} TilefinchAppSlot;
typedef enum {
    TILEFINCH_APP_STORE_OK, TILEFINCH_APP_STORE_MISSING, TILEFINCH_APP_STORE_ERROR,
    TILEFINCH_APP_STORE_UNSYNCED /* mutation committed but durability uncertain */
} TilefinchAppStoreResult;
typedef struct {
    size_t struct_size;
    void *user;
    bool (*acquire)(void *);
    void (*release)(void *);
    TilefinchAppStoreResult (*read)(void *, TilefinchAppSlot, void *, size_t, size_t *);
    TilefinchAppStoreResult (*move)(void *, TilefinchAppSlot, TilefinchAppSlot);
    TilefinchAppStoreResult (*discard)(void *, TilefinchAppSlot);
    TilefinchAppStoreResult (*replace_state)(void *, const void *, size_t);
} TilefinchAppStore;
TilefinchContext *tilefinch_app_store_open(size_t memory_bytes,
    const TilefinchHostServices *host, const TilefinchAppConfig *fallback,
    const TilefinchAppStore *store);
/* Set before runner creation. Unversioned bundles are always accepted;
   versioned ones require a matching nonzero contract. A trial must stay
   healthy in foreground for probation_ms (0..3600000) after ready + paint. */
bool tilefinch_app_update_policy(TilefinchContext *context, uint32_t contract,
                                 unsigned probation_ms);
typedef enum {
    TILEFINCH_BUNDLE_BUILTIN, TILEFINCH_BUNDLE_ACTIVE, TILEFINCH_BUNDLE_TRIAL
} TilefinchBundleSource;
typedef enum {
    TILEFINCH_UPDATE_NONE, TILEFINCH_UPDATE_PENDING, TILEFINCH_UPDATE_CONFIRMED,
    TILEFINCH_UPDATE_INTERRUPTED, TILEFINCH_UPDATE_INVALID, TILEFINCH_UPDATE_IO,
    TILEFINCH_UPDATE_MEMORY, TILEFINCH_UPDATE_START_FAILED, TILEFINCH_UPDATE_INCOMPATIBLE
} TilefinchUpdateResult;

/* Start or restart at /. Only this explicit load can install an optional
   native bridge. Cross-document navigations do not inherit it. */
bool tilefinch_view_launch_app(TilefinchView *view, const TilefinchBridgeConfig *bridge);

/* Optional managed runner for single-document packaged apps. */
typedef struct TilefinchApp TilefinchApp;
typedef enum {
    TILEFINCH_APP_LOADING, TILEFINCH_APP_WAITING, TILEFINCH_APP_RUNNING,
    TILEFINCH_APP_FAILED
} TilefinchAppPhase;
typedef enum {
    TILEFINCH_APP_FOREGROUND, TILEFINCH_APP_BACKGROUND, TILEFINCH_APP_SUSPENDED
} TilefinchAppActivity;
typedef enum {
    TILEFINCH_APP_OK, TILEFINCH_APP_CREATE_FAILED, TILEFINCH_APP_LOAD_FAILED,
    /* Any uncaught exception, including one from a bridge listener, and any
       promise rejection with no handler, including a tilefinch.invoke()
       that times out or is rejected with no .catch. Cancelling the error
       or unhandledrejection event doesn't prevent it. */
    TILEFINCH_APP_SCRIPT_FAILED,
    TILEFINCH_APP_MEMORY, TILEFINCH_APP_RENDER_FAILED,
    TILEFINCH_APP_READY_TIMEOUT, TILEFINCH_APP_REPORTED_FAILURE, TILEFINCH_APP_DEPARTED,
    TILEFINCH_APP_WATCHDOG
} TilefinchAppFault;
typedef struct {
    TilefinchAppPhase phase;
    TilefinchAppActivity activity;
    TilefinchAppFault fault;
    uint64_t generation; /* Changes on restart. Scope all frame IDs to this attempt. */
    uint64_t document; /* Bridge document, zero before commit. */
} TilefinchAppStatus;

/* Create an empty view and start a cooperative load. No author code until
   step. Requires a packaged context and JS. One runner per context: NULL
   if the context already has one, or for invalid arguments. Otherwise a
   handle is returned even when the first start failed; check status and
   always destroy it. Keep the pointed-to settings (paths, profile, names
   and stream sources) valid and immutable until destroy, including across
   restarts. NULL bridge grants no host services. ready_timeout_ms must be
   positive. Call tilefinch.ready() from JS. */
TilefinchApp *tilefinch_app_create(const TilefinchViewConfig *config,
    const TilefinchBridgeConfig *bridge, unsigned ready_timeout_ms);
TilefinchAppStatus tilefinch_app_status(const TilefinchApp *app);
/* Explicit developer reload. False if no pending package, busy or failed
   to start; check status and update_result. Retire borrowed frames first. */
bool tilefinch_app_reload_pending(TilefinchApp *app);
/* Numeric snapshot only. Memory and diagnostic counts are context lifetime;
   timings and bridge counters describe the current document/generation. */
typedef struct {
    size_t struct_size;
    TilefinchAppStatus status;
    TilefinchMemory memory;
    size_t dom, javascript, style, resources, layout, render, other;
    size_t allocation_failures, pressure_decisions;
    uint64_t missing, blocked, limited, errors;
    uint64_t layout_us, relayout_us, longest_script_slice_us;
    TilefinchBridgeStats bridge;
    TilefinchTurnReport last_turn;
    uint64_t turns, over_budget, worst_overrun_us;
} TilefinchAppDiagnostics;
bool tilefinch_app_diagnostics(const TilefinchApp *app, TilefinchAppDiagnostics *out);
/* Additional per-JS-entry wall limit, checked at VM polls including
   synchronous input. Zero disables this extra limit. Expiry faults the
   generation at the next advanced step; restart never resumes a JS stack. */
void tilefinch_app_set_watchdog(TilefinchApp *app, unsigned milliseconds);

/* One opaque, versioned checkpoint in the exclusive application store.
   Save only while RUNNING and not on a TRIAL bundle. Restore before or
   after readiness. A failed load leaves the caller's output untouched.
   Calls are synchronous. */
#define TILEFINCH_APP_STATE_MAX 65536u
typedef enum {
    TILEFINCH_STATE_OK, TILEFINCH_STATE_MISSING, TILEFINCH_STATE_INVALID,
    TILEFINCH_STATE_VERSION, TILEFINCH_STATE_REFUSED, TILEFINCH_STATE_IO,
    /* Rename succeeded but syncing the directory failed. */
    TILEFINCH_STATE_UNSYNCED
} TilefinchStateResult;
TilefinchStateResult tilefinch_app_state_save(TilefinchApp *app, uint32_t version,
    const void *data, size_t bytes);
TilefinchStateResult tilefinch_app_state_load(TilefinchApp *app, uint32_t version,
    void *data, size_t capacity, size_t *bytes);
/* Snapshot for this runner, including a rejected attempt's startup fault. */
TilefinchUpdateResult tilefinch_app_update_result(const TilefinchApp *app,
    TilefinchBundleSource *source, TilefinchAppFault *rejected_fault);
/* Borrow for bridge replies, input and inspection only; do not navigate,
   step or destroy. NULL until commit, on failure and while suspended.
   Send input only when RUNNING in the foreground. Reacquire each turn. */
TilefinchView *tilefinch_app_view(TilefinchApp *app);
/* Signed detents, positive forward. Wrap inside the nearest data-tf-group
   container, or jump between groups. Returns number of detents consumed
   (at most 16 per call). Use tilefinch_view_activate for the push switch. */
unsigned tilefinch_view_dial(TilefinchView *view, int detents, bool groups);
/* NULL options means no extra time limit. Report optional. A READY frame
   is borrowed until mutation. Keep your last complete copy on all other
   outcomes, including failure and restart. UINT_MAX means sleep until an
   external event. Interrupt waits on input, worker wakes and host updates. */
TilefinchStep tilefinch_app_step(TilefinchApp *app, unsigned elapsed_ms,
    const TilefinchTurnOptions *options, TilefinchTurnReport *report);
bool tilefinch_app_set_activity(TilefinchApp *app, TilefinchAppActivity activity);
/* Explicitly discard unsaved state, retire all old handles and retry.
   On shutdown refusal retain the handle and retry restart or destroy. */
bool tilefinch_app_restart(TilefinchApp *app);
bool tilefinch_app_destroy(TilefinchApp *app);

#ifdef __cplusplus
}
#endif
#endif
