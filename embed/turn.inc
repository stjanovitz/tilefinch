/* Split phases and the all-in-one step share the same engine job, quota
   and framebuffer. The device uses smaller deliveries so tokenizer and
   script callbacks cannot monopolize the controller loop. */
static BrowserNavigationJobQuota navigation_quota(const TilefinchWorkLimits *v)
{
    BrowserNavigationJobQuota quota = {.load = {
        .fetch = {.maximum_body_bytes = v->fetch_bytes, .maximum_body_callbacks = 4,
                  .maximum_time_us = v->network_us},
        .maximum_parser_body_bytes = v->parser_bytes, .maximum_parser_time_us = v->network_us}};
#ifdef TILEFINCH_DEVICE_VIEW
    if (quota.load.fetch.maximum_body_bytes > 16384) quota.load.fetch.maximum_body_bytes = 16384;
    quota.load.fetch.maximum_body_callbacks = 1;
    if (quota.load.maximum_parser_body_bytes > 2048) quota.load.maximum_parser_body_bytes = 2048;
    quota.load.maximum_finalize_work_units = 2048;
    quota.load.maximum_finalize_time_us = v->network_us;
#endif
    return quota;
}

const char *tilefinch_view_current_url(const TilefinchView *v, char *url, size_t capacity)
{
    if (!url || !capacity) return NULL;
    url[0] = 0;
    return active(v) && browser_engine_current_entry(v->engine, url, capacity, NULL) ? url : NULL;
}

size_t tilefinch_view_free_bytes(const TilefinchView *v)
{
    return active(v) ? budget_remaining(browser_engine_budget(v->engine)) : 0;
}

TilefinchLoadOutcome tilefinch_view_load_outcome(const TilefinchView *v)
{
    if (!active(v)) return (TilefinchLoadOutcome){0};
    BrowserEngine *e = v->engine;
    return (TilefinchLoadOutcome){
        .status = browser_engine_navigation_status(e),
        .reason = browser_engine_navigation_failure_code(e),
        .http_status = browser_engine_last_http_status(e),
        .tls_result = browser_engine_last_tls_verify_result(e),
        .tls_available = browser_engine_last_tls_verify_result_available(e),
        .tls_failed = browser_engine_last_tls_verification_failed(e)};
}

unsigned tilefinch_view_work(const TilefinchView *v, unsigned mask)
{
    if (!active(v)) return 0;
    unsigned flags = 0;
    /* A local traversal can already be committed when begin_load returns.
       The host still needs one pump to observe and settle its result. */
    if ((mask & TILEFINCH_WORK_LOADING) &&
        (v->load.split_load || browser_engine_navigation_pending(v->engine)))
        flags |= TILEFINCH_WORK_LOADING;
    if ((mask & TILEFINCH_WORK_PAINT) && browser_engine_page_paint_pending(v->engine))
        flags |= TILEFINCH_WORK_PAINT;
    if ((mask & TILEFINCH_WORK_CANVAS) && browser_engine_canvas_frame_pending(v->engine))
        flags |= TILEFINCH_WORK_CANVAS;
    if ((mask & TILEFINCH_WORK_RASTER) && !browser_turn_runtime_ready(v->engine))
        flags |= TILEFINCH_WORK_RASTER;
    if ((mask & TILEFINCH_WORK_TASK) && browser_engine_page_task_runnable(v->engine))
        flags |= TILEFINCH_WORK_TASK;
    if ((mask & TILEFINCH_WORK_BACKGROUND) && browser_engine_background_pending(v->engine))
        flags |= TILEFINCH_WORK_BACKGROUND;
    return flags;
}

bool tilefinch_view_preview(const TilefinchView *v, TilefinchPreview *out)
{
    return browser_engine_provisional_viewport(active(v) ? v->engine : NULL, out);
}

bool tilefinch_view_preview_scroll(TilefinchView *v, int delta, bool page)
{
    if (!delta || !active(v)) return false;
    return page ? browser_engine_scroll_provisional_page(v->engine, delta > 0 ? 1 : -1)
                : browser_engine_scroll_provisional_by(v->engine, delta);
}

bool tilefinch_view_preview_focus(TilefinchView *v, TilefinchDirection direction)
{
    static const ControllerFocusDirection directions[] = {
        [TILEFINCH_UP] = CONTROLLER_FOCUS_UP, [TILEFINCH_DOWN] = CONTROLLER_FOCUS_DOWN,
        [TILEFINCH_LEFT] = CONTROLLER_FOCUS_LEFT, [TILEFINCH_RIGHT] = CONTROLLER_FOCUS_RIGHT};
    return active(v) && (unsigned)direction <= TILEFINCH_RIGHT
        && browser_engine_provisional_focus_direction(v->engine, directions[direction]);
}

bool tilefinch_view_preview_raster(TilefinchView *v)
{
    return active(v) && browser_engine_provisional_raster_step(v->engine);
}

bool tilefinch_view_parser_time(const TilefinchView *v, uint64_t *used_us, uint64_t *limit_us)
{
    if (used_us) *used_us = 0;
    if (limit_us) *limit_us = 0;
    return active(v) && used_us && limit_us
        && browser_engine_parser_script_time(v->engine, used_us, limit_us);
}

bool tilefinch_view_navigation_progress(const TilefinchView *v, TilefinchLoadProgress *out)
{
    if (!active(v) || !out) return false;
    BrowserNavigationJobMetrics m;
    if (!browser_engine_navigation_job_metrics(v->engine, &m)) return false;
    *out = (TilefinchLoadProgress){m.load.progress_units, m.load.parser_progress_units,
        m.load.stream.downloaded_bytes, (unsigned)m.completion_per_mille,
        m.provisional_first_present_us != 0, (unsigned)browser_navigation_job_phase(&m)};
    return true;
}

/* A regular SDK departure owns draft/style and tab settlement. Native
   departures still settle in the PSP loop, including local and portal
   transitions. Never settle an SDK departure twice on a late stop. */
static TilefinchNavigation finish_slice(TilefinchView *v, TilefinchNavigation status)
{
    if (v->load.status == TILEFINCH_NAV_LOADING && status != TILEFINCH_NAV_LOADING
        && status != TILEFINCH_NAV_IDLE) {
        if (v->load.split_load) {
            v->load.split_load = false;
            v->load.status = status;
            record_load_result(v, status, browser_view_outcome(v->engine, status));
            return status;
        }
        if (status == TILEFINCH_NAV_SUCCEEDED && !v->tabs.transition.pending)
            (void)browser_engine_schedule_page_paint(v->engine, true, true);
        set_job_status(v, status);
    }
    return status;
}

TilefinchNavigation tilefinch_view_pump_navigation(TilefinchView *v, size_t *boundaries)
{
    if (!active(v) || draft_waiting(v)) return TILEFINCH_NAV_IDLE;
    if (!browser_engine_navigation_pending(v->engine))
        return finish_slice(v, browser_engine_navigation_status(v->engine));
    BrowserNavigationJobQuota quota = navigation_quota(&v->limits);
    return finish_slice(v, browser_turn_pump(v->engine, &quota, boundaries));
}

typedef struct {
    TilefinchView *view;
    const TilefinchNavigationServices *host;
    size_t *boundaries;
    TilefinchNavigation status;
} NavigationBatch;

static bool navigation_batch_sample(void *context, FrameNavigationSliceSample *sample)
{
    NavigationBatch *batch = context;
    TilefinchLoadProgress p;
    if (!tilefinch_view_navigation_progress(batch->view, &p)) return false;
    *sample = (FrameNavigationSliceSample){p.transport_units, p.downloaded_bytes, p.parser_units};
    return true;
}

static bool navigation_batch_pump(void *context)
{
    NavigationBatch *batch = context;
    const TilefinchNavigationServices *host = batch->host;
    batch->status = tilefinch_view_pump_navigation(batch->view, batch->boundaries);
    return batch->status == TILEFINCH_NAV_LOADING
        && !(host->should_yield && host->should_yield(host->user));
}

static uint64_t navigation_batch_time(void *context)
{
    const TilefinchNavigationServices *host = ((NavigationBatch *)context)->host;
    return host->now_us(host->user);
}

TilefinchNavigation tilefinch_view_navigation_slice(TilefinchView *v,
    const TilefinchNavigationServices *host, size_t *boundaries)
{
    if (!host || !host->now_us || !active(v) || !browser_engine_navigation_pending(v->engine))
        return tilefinch_view_pump_navigation(v, boundaries);
    NavigationBatch batch = {v, host, boundaries, TILEFINCH_NAV_IDLE};
    (void)frame_navigation_slice_run(&(FrameNavigationSlice){
        .context = &batch, .sample = navigation_batch_sample, .pump = navigation_batch_pump,
        .now_us = navigation_batch_time, .count_parser_progress = !host->transport_only});
    return batch.status;
}

TilefinchNavigation tilefinch_view_stop_navigation(TilefinchView *v, const char *reason)
{
    if (!active(v) || draft_waiting(v)) return TILEFINCH_NAV_IDLE;
    return finish_slice(v, browser_turn_cancel(v->engine, reason));
}

TilefinchNavigation tilefinch_view_supervise_navigation(TilefinchView *v,
    TilefinchNavigationClock *clock, uint64_t now_us, size_t units)
{
    if (!active(v) || draft_waiting(v)) return TILEFINCH_NAV_IDLE;
    TilefinchNavigation status = browser_engine_navigation_status(v->engine);
    if (clock && now_us >= clock->started_us)
        status = browser_turn_supervise(v->engine, status, clock, now_us, units);
    return finish_slice(v, status);
}

bool tilefinch_view_retry_address(const TilefinchView *v, char *url, size_t capacity)
{
    if (!url || !capacity) return false;
    *url = 0;
    if (!active(v) || v->tabs.transition.pending || !browser_engine_navigation_pending(v->engine)) return false;
    const char *target = browser_turn_retry_target(v->engine);
    if (!target || !*target || strlen(target) >= capacity) return false;
    strcpy(url, target);
    return true;
}

TilefinchSchedule tilefinch_view_schedule(TilefinchView *v, bool visible, bool changed)
{
    return active(v) ? browser_engine_schedule_page_paint(v->engine, visible, changed)
                     : TILEFINCH_SCHEDULE_UNAVAILABLE;
}

bool tilefinch_view_idle(TilefinchView *v, bool *changed)
{
    if (changed) *changed = false;
    return active(v) && !draft_waiting(v) &&
        tilefinch_view_schedule(v, true, false) == TILEFINCH_SCHEDULE_CLEAN &&
        browser_turn_idle(v->engine, changed);
}

bool tilefinch_view_surface(const TilefinchView *v, TilefinchDisplayBuffer *out)
{
    if (!out) return false;
    *out = (TilefinchDisplayBuffer){0};
    BrowserFrontendSnapshot snapshot;
    if (!active(v) || !browser_engine_frontend_snapshot(v->engine, &snapshot)) return false;
    *out = (TilefinchDisplayBuffer){snapshot.frame.pixels, snapshot.frame.pixel_count,
        snapshot.navigation != NULL, snapshot.frame.width, snapshot.frame.height,
        snapshot.frame.stride};
    return true;
}

TilefinchPaintProgress tilefinch_view_paint_progress(const TilefinchView *v)
{
    const TileCache *cache = active(v) ? browser_engine_render_metrics_view(v->engine) : NULL;
    if (!cache) return (TilefinchPaintProgress){0};
    return (TilefinchPaintProgress){cache->frame_job_units,
        cache->frame_work.pending && (!cache->presented_scroll_valid ||
            cache->frame_work.scroll_y != cache->presented_scroll_y)};
}

static TilefinchPaint paint_result(TilefinchView *v, BrowserRenderJobStatus status,
                                   TilefinchFrame *out)
{
    if (status == BROWSER_RENDER_JOB_CANCELLED) return TILEFINCH_PAINT_CANCELLED;
    if (status == BROWSER_RENDER_JOB_PENDING) return TILEFINCH_PAINT_PENDING;
    if (status != BROWSER_RENDER_JOB_COMPLETE) return TILEFINCH_PAINT_FAILED;
    if (out) {
        size_t count = 0;
        const uint16_t *pixels = browser_engine_framebuffer(v->engine, &count);
        if (!pixels || count != (size_t)v->display.width * v->display.height) return TILEFINCH_PAINT_FAILED;
        *out = (TilefinchFrame){pixels, v->display.width, v->display.height, (size_t)v->display.width};
    }
    return TILEFINCH_PAINT_READY;
}

TilefinchPaint tilefinch_view_paint(TilefinchView *v, const TilefinchPaintSlice *slice,
    const TilefinchCancellation *cancel, TilefinchFrame *out)
{
    if (out) *out = (TilefinchFrame){0};
    if (!active(v)) return TILEFINCH_PAINT_FAILED;
    if (draft_waiting(v) || !browser_engine_page_paint_pending(v->engine)) return TILEFINCH_PAINT_IDLE;
    const TilefinchWorkLimits *limits = &v->limits;
    TilefinchPaintSlice s = slice ? *slice : (TilefinchPaintSlice){
        limits->paint_us, limits->paint_us, limits->paint_tiles, limits->paint_tiles};
    if (!s.time_us || s.time_us > limits->paint_us || !s.tiles || s.tiles > limits->paint_tiles
        || !s.canvas_time_us || s.canvas_time_us > TILEFINCH_MAX_CANVAS_US
        || !s.canvas_tiles || s.canvas_tiles > TILEFINCH_MAX_CANVAS_TILES)
        return TILEFINCH_PAINT_FAILED;
    return paint_result(v, browser_turn_paint(v->engine, (BrowserPaintSlice){
        s.time_us, s.canvas_time_us, s.tiles, s.canvas_tiles}, cancel), out);
}

TilefinchPaint tilefinch_view_paint_input(TilefinchView *v, bool canvas,
    const TilefinchCancellation *cancel, TilefinchFrame *out)
{
    if (out) *out = (TilefinchFrame){0};
    if (!active(v) || draft_waiting(v)) return TILEFINCH_PAINT_IDLE;
    unsigned us = v->limits.paint_us < 2000 ? v->limits.paint_us : 2000;
    return paint_result(v, browser_engine_render_frame_bounded_cancelable(
        v->engine, us, canvas ? v->limits.paint_tiles : 0, cancel), out);
}

bool tilefinch_view_compose_resident(TilefinchView *v, size_t *missing, TilefinchFrame *out)
{
    if (out) *out = (TilefinchFrame){0};
    if (missing) *missing = 0;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (active(v) && browser_engine_frame_held(v->engine)) return false;
#endif
    return active(v) && !draft_waiting(v) && !browser_engine_navigation_pending(v->engine)
        && browser_engine_render_placeholder_frame(v->engine, missing)
        && paint_result(v, BROWSER_RENDER_JOB_COMPLETE, out) == TILEFINCH_PAINT_READY;
}

void tilefinch_view_discard_paint(TilefinchView *v)
{
    if (active(v)) browser_engine_cancel_render_job(v->engine);
}
