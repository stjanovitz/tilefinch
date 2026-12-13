/* Compare only against storage supplied by the host. Never retain another
   framebuffer just to report damage. Returned coordinates are in pixels. */
bool tilefinch_frame_copy(const TilefinchFrame *frame, TilefinchPixelFormat format,
                          void *pixels, size_t pitch, size_t capacity,
                          bool retained, TilefinchRect *changed)
{
    if (!frame || !frame->pixels || !pixels || !changed ||
        (format != TILEFINCH_RGB565 && format != TILEFINCH_RGBA8888) ||
        frame->width < 1 || frame->width > 1920 || frame->height < 1 ||
        frame->height > 1080 || frame->stride_pixels < (size_t)frame->width ||
        frame->stride_pixels > SIZE_MAX / 2u / (size_t)frame->height) return false;
    size_t bpp = format == TILEFINCH_RGB565 ? 2u : 4u;
    size_t bytes = (size_t)frame->width * bpp;
    if (pitch < bytes || capacity < bytes ||
        (size_t)(frame->height - 1) > (capacity - bytes) / pitch) return false;
    int left = frame->width, right = 0, top = frame->height, bottom = 0;
    for (int y = 0; y < frame->height; ++y) {
        const uint16_t *src = frame->pixels + y * frame->stride_pixels;
        unsigned char *dst = (unsigned char *)pixels + y * pitch;
        int x0 = 0, x1 = frame->width;
        if (format == TILEFINCH_RGB565) {
            if (retained) {
                if (!memcmp(src, dst, bytes)) continue;
                while (!memcmp(src + x0, dst + x0 * 2, 2)) ++x0;
                while (!memcmp(src + x1 - 1, dst + (x1 - 1) * 2, 2)) --x1;
            }
            memcpy(dst + x0 * 2, src + x0, (size_t)(x1 - x0) * 2);
        } else {
            x0 = frame->width;
            x1 = 0;
            for (int x = 0; x < frame->width; ++x, dst += 4) {
                unsigned r = src[x] >> 11, g = (src[x] >> 5) & 63, b = src[x] & 31;
                unsigned char rgba[] = { (r << 3) | (r >> 2), (g << 2) | (g >> 4),
                                         (b << 3) | (b >> 2), 255 };
                if (retained && !memcmp(dst, rgba, 4)) continue;
                memcpy(dst, rgba, 4);
                if (x < x0) x0 = x;
                x1 = x + 1;
            }
            if (!x1) continue;
        }
        if (x0 < left) left = x0;
        if (x1 > right) right = x1;
        if (y < top) top = y;
        bottom = y + 1;
    }
    *changed = right ? (TilefinchRect){left, top, right - left, bottom - top}
                     : (TilefinchRect){0};
    return true;
}

/* Keep the clock quantum as a ceiling: a longer wait would lose virtual
   time. Frames have their own wheels and need a conservative fallback. */
static unsigned next_wakeup(TilefinchView *view, const TilefinchStep *step, bool idle)
{
    BrowserEngine *engine = view->engine;
    if (step->paint == TILEFINCH_PAINT_PENDING || browser_engine_page_task_runnable(engine))
        return 1;
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (step->navigation == TILEFINCH_NAV_LOADING || idle || (nav && nav->page.frame_count)
        || browser_engine_background_pending(engine)) return 16;
    ScriptRunnableState js;
    if (browser_engine_runnable_state(engine, &js)) {
        if (js.jobs_pending || js.cleanup_pending || js.continuation_pending ||
            js.responses_ready) return 1;
        if (js.requests_in_flight || (js.timers && !js.timer_known)) return 16;
        if (js.timer_known && js.timer_due_in_us < 100000) {
            if (js.timer_frame_callback) return 16;
            return js.timer_due_in_us <= 0 ? 1u : (unsigned)(js.timer_due_in_us + 999) / 1000;
        }
    }
    return 100;
}

static void report_changes(TilefinchView *view, TilefinchStep *step)
{
    if (view->tabs_changed) step->changes |= TILEFINCH_CHANGE_TABS;
    view->tabs_changed = false;
    uint64_t document = browser_engine_document_id(view->engine);
    if (document != view->reported_document) step->changes |= TILEFINCH_CHANGE_DOCUMENT;
    view->reported_document = document;
    if (view->request.id) (void)current_request(view);
    if (view->request_changed) step->changes |= TILEFINCH_CHANGE_REQUEST;
    view->request_changed = false;
    /* Preserve notifications for engine diagnostics outside of the
       navigation/paint lifecycle as well as typed failures. */
    const char *message = tilefinch_view_error(view);
    bool error = message && *message && view->navigation != TILEFINCH_NAV_CANCELLED;
    if (error != view->reported_error || view->failure.code != view->reported_code ||
        view->failure.operation != view->reported_operation ||
        (view->failure.code && step->navigation_changed)) step->changes |= TILEFINCH_CHANGE_ERROR;
    view->reported_code = view->failure.code;
    view->reported_error = error;
    view->reported_operation = view->failure.operation;
    BrowserViewSnapshot now;
    if (!browser_engine_view_snapshot(view->engine, &now)) return;
    char url[TILEFINCH_URL_CAPACITY];
    (void)tilefinch_view_location(view, url, sizeof(url));
    if (strcmp(view->location, url)) {
        strcpy(view->location, url);
        step->changes |= TILEFINCH_CHANGE_LOCATION;
    }
    if (strcmp(view->title, now.title)) {
        strcpy(view->title, now.title);
        step->changes |= TILEFINCH_CHANGE_TITLE;
    }
    TilefinchViewState state;
    if (tilefinch_view_state(view, &state)) {
        if (state.can_back != view->previous.can_back || state.can_forward != view->previous.can_forward)
            step->changes |= TILEFINCH_CHANGE_HISTORY;
        if (now.focus_serial != view->focus_serial || state.editable != view->previous.editable)
            step->changes |= TILEFINCH_CHANGE_FOCUS;
        if (state.scroll_y != view->previous.scroll_y) step->changes |= TILEFINCH_CHANGE_SCROLL;
        view->previous = state;
        view->focus_serial = now.focus_serial;
    }
    step->cursor = (TilefinchCursor)browser_engine_pointer_cursor(view->engine);
    if (step->cursor != view->cursor) step->changes |= TILEFINCH_CHANGE_CURSOR;
    view->cursor = step->cursor;
    if (step->navigation != TILEFINCH_NAV_LOADING || step->navigation_changed)
        step->progress_per_mille = view_progress(view, NULL);
    if (view->progress != step->progress_per_mille) step->changes |= TILEFINCH_CHANGE_PROGRESS;
    view->progress = step->progress_per_mille;
}
