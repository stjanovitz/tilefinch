/* Compare only against storage supplied by the host. Never retain another
   framebuffer just to report damage. Returned coordinates are in pixels. */
static bool frame_copy_region(const TilefinchFrame *frame, TilefinchPixelFormat format,
                          void *pixels, size_t pitch, size_t capacity,
                          bool retained, int first, int count, TilefinchRect *changed)
{
    if (!frame || !frame->pixels || !pixels || !changed ||
        (format != TILEFINCH_RGB565 && format != TILEFINCH_RGBA8888) ||
        frame->width < 1 || frame->width > TILEFINCH_MAX_WIDTH || frame->height < 1 ||
        frame->height > TILEFINCH_MAX_HEIGHT || frame->stride_pixels < (size_t)frame->width ||
        frame->stride_pixels > SIZE_MAX / 2u / (size_t)frame->height) return false;
    size_t bpp = format == TILEFINCH_RGB565 ? 2u : 4u;
    size_t bytes = (size_t)frame->width * bpp;
    if (pitch < bytes || capacity < bytes ||
        (size_t)(frame->height - 1) > (capacity - bytes) / pitch) return false;
    int left = frame->width, right = 0, top = frame->height, bottom = 0;
    for (int y = first; y < first + count; ++y) {
        const uint16_t *src = frame->pixels + y * frame->stride_pixels;
        unsigned char *dst = (unsigned char *)pixels + y * pitch;
        int x0 = 0, x1 = frame->width;
        if (format == TILEFINCH_RGB565) {
            if (retained) {
                if (!memcmp(src, dst, bytes)) continue;
                /* Skip unchanged margins in bulk, then refine to the exact
                   first and last changed pixels. A mismatch is guaranteed. */
                enum { BLOCK = 64 };
                while (x1 - x0 >= BLOCK &&
                       !memcmp(src + x0, dst + x0 * 2, BLOCK * 2)) x0 += BLOCK;
                while (!memcmp(src + x0, dst + x0 * 2, 2)) ++x0;
                while (x1 - x0 >= BLOCK &&
                       !memcmp(src + x1 - BLOCK, dst + (x1 - BLOCK) * 2, BLOCK * 2)) x1 -= BLOCK;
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

bool tilefinch_frame_copy(const TilefinchFrame *frame, TilefinchPixelFormat format,
                          void *pixels, size_t pitch, size_t capacity,
                          bool retained, TilefinchRect *changed)
{
    return frame_copy_region(frame, format, pixels, pitch, capacity, retained,
                             0, frame ? frame->height : 0, changed);
}

#ifdef TILEFINCH_LIBRARY
bool tilefinch_frame_copy_rows(const TilefinchFrame *frame, TilefinchPixelFormat format,
    void *pixels, size_t pitch, size_t capacity, bool retained,
    int first, int count, TilefinchRect *changed)
{
    if (!frame || first < 0 || count < 1 || first >= frame->height ||
        count > frame->height - first) return false;
    return frame_copy_region(frame, format, pixels, pitch, capacity, retained,
                             first, count, changed);
}
#endif

/* Keep the clock quantum as a ceiling: a longer wait would lose virtual
   time. Frames have their own wheels and need a conservative fallback. */
enum { READY_WAKE_MS = 1, ACTIVE_WAKE_MS = 16 };
static unsigned next_wakeup(TilefinchView *view, const TilefinchStep *step, bool idle)
{
    BrowserEngine *engine = view->engine;
    if (step->paint == TILEFINCH_PAINT_PENDING || browser_engine_page_task_runnable(engine))
        return READY_WAKE_MS;
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (step->navigation == TILEFINCH_NAV_LOADING || idle || (nav && nav->page.frame_count)
        || browser_engine_background_pending(engine)) return ACTIVE_WAKE_MS;
    ScriptRunnableState js;
    if (browser_engine_runnable_state(engine, &js)) {
        if (js.jobs_pending || js.cleanup_pending || js.continuation_pending ||
            js.responses_ready) return READY_WAKE_MS;
        if (js.requests_in_flight || (js.timers && !js.timer_known)) return ACTIVE_WAKE_MS;
        if (js.timer_known && js.timer_due_in_us < TILEFINCH_MAX_STEP_MS * 1000) {
            if (js.timer_frame_callback) return ACTIVE_WAKE_MS;
            return js.timer_due_in_us <= 0 ? READY_WAKE_MS : (unsigned)(js.timer_due_in_us + 999) / 1000;
        }
    }
    return TILEFINCH_MAX_STEP_MS;
}

static void report_changes(TilefinchView *view, TilefinchStep *step)
{
    if (view->tabs.changed) step->changes |= TILEFINCH_CHANGE_TABS;
    view->tabs.changed = false;
    uint64_t document = browser_engine_document_id(view->engine);
    if (document != view->display.reported_document) step->changes |= TILEFINCH_CHANGE_DOCUMENT;
    view->display.reported_document = document;
    if (view->native.ticket.id) (void)current_request(view);
    if (view->request_changed) step->changes |= TILEFINCH_CHANGE_REQUEST;
    view->request_changed = false;
    /* Preserve notifications for engine diagnostics outside of the
       navigation/paint lifecycle as well as typed failures. */
    const char *message = tilefinch_view_error(view);
    bool error = message && *message && view->load.status != TILEFINCH_NAV_CANCELLED;
    if (error != view->display.reported_error || view->failure.code != view->display.reported_code ||
        view->failure.operation != view->display.reported_operation ||
        (view->failure.code && step->navigation_changed)) step->changes |= TILEFINCH_CHANGE_ERROR;
    view->display.reported_code = view->failure.code;
    view->display.reported_error = error;
    view->display.reported_operation = view->failure.operation;
    BrowserViewSnapshot now;
    if (!browser_engine_view_snapshot(view->engine, &now)) return;
    char url[TILEFINCH_URL_CAPACITY];
    (void)tilefinch_view_location(view, url, sizeof(url));
    if (strcmp(view->display.location, url)) {
        strcpy(view->display.location, url);
        step->changes |= TILEFINCH_CHANGE_LOCATION;
    }
    if (strcmp(view->display.title, now.title)) {
        strcpy(view->display.title, now.title);
        step->changes |= TILEFINCH_CHANGE_TITLE;
    }
    TilefinchViewState state;
    if (tilefinch_view_state(view, &state)) {
        if (state.can_back != view->display.previous.can_back || state.can_forward != view->display.previous.can_forward)
            step->changes |= TILEFINCH_CHANGE_HISTORY;
        if (now.focus_serial != view->display.focus_serial || state.editable != view->display.previous.editable)
            step->changes |= TILEFINCH_CHANGE_FOCUS;
        if (state.scroll_y != view->display.previous.scroll_y) step->changes |= TILEFINCH_CHANGE_SCROLL;
        view->display.previous = state;
        view->display.focus_serial = now.focus_serial;
    }
    step->cursor = (TilefinchCursor)browser_engine_pointer_cursor(view->engine);
    if (step->cursor != view->display.cursor) step->changes |= TILEFINCH_CHANGE_CURSOR;
    view->display.cursor = step->cursor;
    if (step->navigation != TILEFINCH_NAV_LOADING || step->navigation_changed)
        step->progress_per_mille = view_progress(view, NULL);
    if (view->display.progress != step->progress_per_mille) step->changes |= TILEFINCH_CHANGE_PROGRESS;
    view->display.progress = step->progress_per_mille;
}
