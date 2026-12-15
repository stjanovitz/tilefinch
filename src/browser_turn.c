#include "tilefinch/browser_turn.h"
#include "tilefinch/platform.h"
#include "sdk_turn.h"
#ifdef TILEFINCH_LIBRARY_DISPLAY
#include "frame_damage.h"
#endif
#include <math.h>

BrowserNativeRequest browser_native_request(const BrowserEngine *engine, uint64_t id)
{
    if (!engine || !id || browser_engine_navigation_pending(engine))
        return (BrowserNativeRequest){0};
    /* An initial download can have no previously committed document. */
    return (BrowserNativeRequest){id, browser_engine_document_id(engine),
                                  browser_engine_page_generation(engine), browser_engine_turn_id(engine),
                                  engine};
}

bool browser_native_current(const BrowserEngine *engine, const BrowserNativeRequest *request)
{
    return engine && request && request->owner == engine && request->id
        && !browser_engine_navigation_pending(engine)
        && request->document == browser_engine_document_id(engine)
        && request->generation == browser_engine_page_generation(engine)
        && request->turn == browser_engine_turn_id(engine);
}

bool browser_native_consume(const BrowserEngine *engine, BrowserNativeRequest *request, uint64_t id)
{
    if (!request || !id || request->id != id) return false;
    bool current = browser_native_current(engine, request);
    request->id = 0; /* retire before dispatch, including on a stale answer */
    return current;
}

static bool waiting_frames(BrowserEngine *engine)
{
    NavigationHeavyFrames frames;
    return browser_engine_heavy_frames(engine, &frames) && frames.asks && frames.waiting_scripts;
}

bool browser_native_scripts(BrowserEngine *engine, BrowserNativeRequest *request,
                            uint64_t id, bool frames, bool allow)
{
    if (!browser_native_consume(engine, request, id)) return false;
    /* The low-level answer changes policy even if the last held script
       was removed while the prompt was displayed. Check before answering. */
    if (frames) return waiting_frames(engine) && browser_engine_answer_heavy_frames(engine, allow);
    ScriptHeavyState state;
    return browser_engine_heavy_page(engine, &state) && state.waiting
        && browser_engine_answer_heavy_page(engine, allow);
}

bool browser_native_player(BrowserEngine *engine, uint64_t document, int64_t target,
                           ScriptMediaState state, double seconds, double duration)
{
    /* An accepted player belongs to the document, not to an unsuccessful
       navigation that left the same player running. */
    return document && document == browser_engine_document_id(engine)
        && isfinite(seconds) && seconds >= 0 && isfinite(duration) && duration >= 0
        && browser_engine_update_media_state(engine, target, state, seconds, duration);
}

BrowserNavigationJobStatus browser_turn_cancel(BrowserEngine *engine, const char *reason)
{
    if (!engine) return BROWSER_NAVIGATION_JOB_IDLE;
    if (browser_engine_navigation_pending(engine)) browser_engine_cancel_navigation(engine, reason);
    return browser_engine_navigation_status(engine);
}

BrowserNavigationJobStatus browser_turn_pump(BrowserEngine *engine,
    const BrowserNavigationJobQuota *quota, size_t *boundaries)
{
#ifdef TILEFINCH_LIBRARY
    BrowserNavigationJobQuota limited;
    if (tf_turn && quota) {
        if (!tf_turn_admit(TILEFINCH_PHASE_NAVIGATION)) return BROWSER_NAVIGATION_JOB_PENDING;
        unsigned us = tf_turn_remaining();
        limited = *quota;
        if (!limited.load.fetch.maximum_time_us || limited.load.fetch.maximum_time_us > us)
            limited.load.fetch.maximum_time_us = us;
        if (!limited.load.maximum_parser_time_us || limited.load.maximum_parser_time_us > us)
            limited.load.maximum_parser_time_us = us;
        if (!limited.load.maximum_finalize_time_us || limited.load.maximum_finalize_time_us > us)
            limited.load.maximum_finalize_time_us = us;
        quota = &limited;
    }
#endif
    BrowserNavigationJobStatus status = browser_engine_pump_navigation(engine, quota);
    /* Even yielding downloads must sample HOME. A cancellation arriving
       after the commit point cannot turn that commit into a failed load. */
    if (boundaries && !tilefinch_platform_cooperate("navigation-pump", ++*boundaries)
        && status == BROWSER_NAVIGATION_JOB_PENDING) {
        status = browser_turn_cancel(engine, "cancelled by host");
    }
    return status;
}

bool browser_turn_idle(BrowserEngine *engine, bool *changed)
{
#ifdef TILEFINCH_LIBRARY
    if (tf_turn && !tf_turn_admit(TILEFINCH_PHASE_IDLE)) return false;
#endif
    bool visual = false;
    bool work = browser_engine_run_idle_work(engine, &visual);
    if (browser_engine_take_press_preview(engine)) visual = true;
    if (visual || browser_engine_canvas_frame_pending(engine))
        (void)browser_engine_schedule_page_paint(engine, true, true);
    if (changed) *changed = visual;
    return work;
}

BrowserRenderJobStatus browser_turn_paint(BrowserEngine *engine,
    BrowserPaintSlice slice, const TilefinchCancellation *cancel)
{
    bool canvas = browser_engine_canvas_frame_pending(engine);
#ifdef TILEFINCH_LIBRARY
    if (tf_turn) {
        if (!tf_turn_admit(TILEFINCH_PHASE_PAINT)) return BROWSER_RENDER_JOB_PENDING;
        unsigned us = tf_turn_remaining();
        if (!slice.time_us || slice.time_us > us) slice.time_us = us;
        if (!slice.canvas_time_us || slice.canvas_time_us > us) slice.canvas_time_us = us;
    }
#endif
    return browser_engine_paint_scheduled_page(engine,
        canvas ? slice.canvas_time_us : slice.time_us,
        canvas ? slice.canvas_tiles : slice.tiles, cancel);
}

BrowserDeferredKind browser_turn_take_request(BrowserEngine *engine,
    BrowserDeferredNavigation *storage, BrowserTurnRequest *request,
    size_t maximum_bytes, long timeout_ms)
{
    *request = (BrowserTurnRequest){.maximum_bytes = maximum_bytes, .timeout_ms = timeout_ms};
    BrowserDeferredKind kind = browser_engine_take_deferred_navigation(engine, storage);
    if (kind == BROWSER_DEFERRED_FORM) request->action = &storage->form;
    else if (kind == BROWSER_DEFERRED_URL) {
        request->url = storage->destination.url;
        request->record_history = storage->destination.record_history;
    }
    return kind;
}

static void dispatch_next(BrowserEngine *engine, BrowserTurnResult *result,
                          size_t maximum_bytes, long timeout_ms,
                          BrowserSuspendedStyle *style, unsigned normal_zoom)
{
    BrowserDeferredNavigation next;
    BrowserTurnRequest request;
    BrowserDeferredKind kind = browser_turn_take_request(
        engine, &next, &request, maximum_bytes, timeout_ms);
    if (!request.action && !request.url) {
        result->notice = kind;
        return;
    }
    browser_engine_suspend_style(engine, style, normal_zoom);
    result->navigation = browser_turn_begin(engine, request);
    if (result->navigation != BROWSER_NAVIGATION_JOB_PENDING)
        browser_engine_finish_style(engine, style);
}

BrowserTurnResult browser_turn_run(BrowserEngine *engine,
    bool loading, bool terminal_notice, size_t maximum_bytes, long timeout_ms,
    unsigned elapsed_ms, unsigned callbacks, const BrowserNavigationJobQuota *quota,
    BrowserPaintSlice paint, BrowserSuspendedStyle *style, unsigned normal_zoom)
{
    BrowserTurnResult result = {0};
    if (loading) {
        result.navigation = browser_turn_pump(engine, quota, NULL);
        if (result.navigation != BROWSER_NAVIGATION_JOB_PENDING)
            browser_engine_finish_style(engine, style);
        if (result.navigation == BROWSER_NAVIGATION_JOB_SUCCEEDED)
            (void)browser_engine_schedule_page_paint(engine, true, true);
    }
    if (!browser_engine_page_loaded(engine)) return result;
    bool changed = false;
    /* Like the PSP, finish an in-flight frame before another animation can
       invalidate its tiles. Never accumulate elapsed time behind a paint. */
    if (browser_turn_runtime_ready(engine)
#ifdef TILEFINCH_LIBRARY
#ifdef TILEFINCH_LIBRARY_DISPLAY
        /* A paint that waits for a held frame does not hold back scripts. */
        && (!tf_turn || ((!browser_engine_page_paint_pending(engine) || loading
                          || browser_engine_frame_held(engine))
#else
        && (!tf_turn || ((!browser_engine_page_paint_pending(engine) || loading)
#endif
                         && tf_turn_admit(TILEFINCH_PHASE_RUNTIME)))
#endif
    ) {
        result.runtime_failed = !browser_engine_advance_runtime(
            engine, elapsed_ms, callbacks, &changed);
        /* Consume the task's deferred action even on overrun. Retrying the
           author task first could replace it. The load pump is separate. */
        if (!terminal_notice && !loading && browser_engine_page_loaded(engine))
            dispatch_next(engine, &result, maximum_bytes, timeout_ms, style, normal_zoom);
    }
    BrowserPaintState state = browser_engine_schedule_page_paint(
        engine, true, changed || browser_engine_canvas_frame_pending(engine));
    if (state == BROWSER_PAINT_CLEAN)
        result.idle_work = browser_turn_idle(engine, NULL);
    if (browser_engine_page_paint_pending(engine)) {
        result.painted = true;
        result.paint = browser_turn_paint(engine, paint, NULL);
    }
    return result;
}
