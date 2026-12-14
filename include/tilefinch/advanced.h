/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_ADVANCED_H
#define TILEFINCH_ADVANCED_H

/* Optional, experimental split scheduling and native keyboard integration.
   Use embed.h alone for the ordinary step-based loop. */
#include "tilefinch/embed.h"
#include "tilefinch/view_tabs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* All nonzero; reductions from the default slices only. */
typedef struct {
    unsigned fetch_bytes, parser_bytes, callbacks, paint_tiles, network_us, paint_us;
} TilefinchWorkLimits;
void tilefinch_work_limits_init(TilefinchWorkLimits *limits);
bool tilefinch_view_set_work_limits(TilefinchView *view, const TilefinchWorkLimits *limits);

/* Split scheduling for owner threads that must service native events between
   browser phases. Do not also call step for the same unit of work. */
enum {
    TILEFINCH_WORK_LOADING = 1, TILEFINCH_WORK_PAINT = 2,
    TILEFINCH_WORK_CANVAS = 4, TILEFINCH_WORK_RASTER = 8,
    TILEFINCH_WORK_TASK = 16, TILEFINCH_WORK_BACKGROUND = 32
};
/* Query only the requested flags. PAINT includes scheduled but not yet
   started work; RASTER means finish that frame before advancing animation. */
unsigned tilefinch_view_work(const TilefinchView *view, unsigned mask);
/* Current history entry (including local documents), distinct from the
   committed web address. Returns NULL if the caller buffer is too short. */
const char *tilefinch_view_current_url(const TilefinchView *, char *url, size_t capacity);
size_t tilefinch_view_free_bytes(const TilefinchView *);
/* Error reporting for split hosts. Do not consume the completion notice. */
typedef struct {
    TilefinchNavigation status;
    unsigned reason;
    long http_status, tls_result;
    bool tls_available, tls_failed;
} TilefinchLoadOutcome;
TilefinchLoadOutcome tilefinch_view_load_outcome(const TilefinchView *);
/* For hosts that supply their own navigation loop instead of step().
   Supply exactly one URL or nonzero history offset. Limits can only
   tighten the view configuration; zero uses the configured limit.
   LOADING acknowledges acceptance, even for a synchronous local move.
   WORK_LOADING remains set until the host pumps or stops it to obtain
   its terminal result. A regular step does not take over a split load.
   Cancel stops the load but the host still settles any staged tab once.
   A rejected request reports a failure without replacing the incumbent. */
typedef struct {
    const char *url;
    int history_delta;
    size_t maximum_bytes;
    long timeout_ms;
    bool record_history;
} TilefinchLoad;
bool tilefinch_view_history_local(const TilefinchView *view, int delta);
TilefinchNavigation tilefinch_view_begin_load(TilefinchView *view, TilefinchLoad load);
/* One bounded pump. With a counter, cooperate after every pump, even the
   last. Stop reports the actual outcome, including an already committed load.
   Check the clock once per batch, adding native dialog time to paused_us.
   Initialize started_us and progress_us to the same monotonic timestamp.
   Progress units include parser work (see navigation_progress). */
TilefinchNavigation tilefinch_view_pump_navigation(TilefinchView *view, size_t *boundaries);
/* Batch bounded pumps while local work advances (12 ms or 64 pumps).
   Callbacks are synchronous, borrowed and must not re-enter the view.
   should_yield stops the batch, not the navigation. Without a clock the
   batch is one pump. transport_only excludes parser work for diagnostics. */
typedef struct {
    void *user;
    uint64_t (*now_us)(void *user);
    bool (*should_yield)(void *user);
    bool transport_only;
} TilefinchNavigationServices;
TilefinchNavigation tilefinch_view_navigation_slice(TilefinchView *view,
    const TilefinchNavigationServices *services, size_t *boundaries);
TilefinchNavigation tilefinch_view_stop_navigation(TilefinchView *view, const char *reason);
TilefinchNavigation tilefinch_view_supervise_navigation(TilefinchView *view,
    TilefinchNavigationClock *clock, uint64_t now_us, size_t progress_units);
typedef struct {
    size_t transport_units, parser_units, downloaded_bytes;
    unsigned per_mille;
    bool preview_presented;
    unsigned phase; /* TilefinchNavigationPhase */
} TilefinchLoadProgress;
bool tilefinch_view_navigation_progress(const TilefinchView *view, TilefinchLoadProgress *progress);
/* Suspension retry: only a pending explicit GET, never a form or traversal. */
bool tilefinch_view_retry_address(const TilefinchView *view, char *url, size_t capacity);

TilefinchSchedule tilefinch_view_schedule(TilefinchView *view, bool visible, bool changed);
bool tilefinch_view_idle(TilefinchView *view, bool *changed);
typedef struct {
    uint64_t time_us, canvas_time_us;
    size_t tiles, canvas_tiles;
} TilefinchPaintSlice;
struct TilefinchCancellation;
enum { TILEFINCH_MAX_CANVAS_US = 12000, TILEFINCH_MAX_CANVAS_TILES = 48 };
/* Nonzero reductions from the ordinary work limits. A canvas slice can
   spend up to 12000 us / 48 tiles on a completed animation. Pass NULL for
   defaults. Optional C11-only cancellation latch: <tilefinch/cancellation.h>.
   Only READY publishes pixels. The frame output may be NULL. */
TilefinchPaint tilefinch_view_paint(TilefinchView *view, const TilefinchPaintSlice *slice,
    const struct TilefinchCancellation *cancel, TilefinchFrame *frame);
void tilefinch_view_discard_paint(TilefinchView *view);

/* Snapshot of committed backing storage, not a presentation notification.
   Reacquire after mutation. A usable owner can have no pixels during boot.
   Only publish a successful composition, not a pending backing surface. */
typedef struct {
    const uint16_t *frame;
    size_t frame_pixels;
    bool navigation_ready;
    int width, height, stride;
} TilefinchDisplayBuffer;
bool tilefinch_view_surface(const TilefinchView *view, TilefinchDisplayBuffer *surface);
typedef struct {
    size_t units;
    bool scrolled;
} TilefinchPaintProgress;
TilefinchPaintProgress tilefinch_view_paint_progress(const TilefinchView *view);
/* Immediate input-priority work, independent of scheduled idle painting.
   Moving canvas content gets a small tile cap; ordinary input is time-bound. */
TilefinchPaint tilefinch_view_paint_input(TilefinchView *view, bool canvas,
    const struct TilefinchCancellation *cancel, TilefinchFrame *out);
/* Compose resident tiles, using explicit placeholders only at the host's
   request. Does not consume a pending raster job. */
bool tilefinch_view_compose_resident(TilefinchView *view, size_t *missing, TilefinchFrame *out);

/* Optional streaming preview. The borrowed pixels are valid only until
   the next mutation. A preview is not a commit or an authoritative frame.
   Scroll by signed CSS pixels or one page (sign of delta). Raster once per
   display tick; true means more tiles remain. On the owner thread only. */
bool tilefinch_view_preview(const TilefinchView *view, TilefinchPreview *out);
bool tilefinch_view_preview_scroll(TilefinchView *view, int delta, bool page);
bool tilefinch_view_preview_focus(TilefinchView *view, TilefinchDirection direction);
bool tilefinch_view_preview_raster(TilefinchView *view);
bool tilefinch_view_parser_time(const TilefinchView *view, uint64_t *used_us, uint64_t *limit_us);

/* CURRENT only inspects. POINTER commits the pending click first. SCRIPT
 * adopts script focus after a control action; LATE requires a newly
 * adopted text focus and can be polled while awaiting a deferred focus. */
typedef enum {
    TILEFINCH_FIELD_CURRENT, TILEFINCH_FIELD_POINTER,
    TILEFINCH_FIELD_SCRIPT, TILEFINCH_FIELD_LATE
} TilefinchFieldSource;
typedef struct {
    bool voice_allowed, keyboard_url_mode, multiline;
    /* Opaque focus ticket for synchronous native keyboards. */
    const TilefinchView *owner;
    uint64_t document;
    uint32_t serial;
} TilefinchField;
bool tilefinch_view_field(TilefinchView *view, TilefinchFieldSource source,
                          TilefinchField *field);
/* The initial value is private to the keyboard, never for logging.
 * Discard the ticket on cancel. Commit consumes it even on failure.
 * If submit is non-null, activate only when *submit is true: the field
 * is still current and Done (or explicit Enter) submits its form. */
bool tilefinch_view_field_value(TilefinchView *view, const TilefinchField *field,
                                char *value, size_t capacity);
bool tilefinch_view_commit_field(TilefinchView *view, TilefinchField *field,
                                 const char *value, size_t length,
                                 bool enter, bool *submit);

#ifdef __cplusplus
}
#endif
#endif
