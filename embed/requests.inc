#include "tilefinch/browser_heavy_notice.h"

/* The sole pending native action belongs to the page that generated it.
   Keep a ControllerAction only when an actual link may need to be followed. */
static bool current_request(TilefinchView *view)
{
    if (!view->request.id) return false;
    if (browser_native_current(view->engine, &view->request) &&
        (view->kind != TILEFINCH_EVENT_FILE_INPUT ||
         view->target == browser_engine_file_target(view->engine))) return true;
    forget_request(view);
    return false;
}

uint64_t tilefinch_view_pending_request(TilefinchView *view)
{
    return active(view) && current_request(view) && view->offered ? view->request.id : 0;
}

static bool hold_request(TilefinchView *view, TilefinchEventKind kind,
                         const ControllerAction *action, int64_t target)
{
    if (view->navigation == TILEFINCH_NAV_LOADING || current_request(view)
        || (view->navigation == TILEFINCH_NAV_CANCELLED && view->navigation_changed)
        || next_request == UINT64_MAX)
        return false;
    BrowserNativeRequest request = browser_native_request(view->engine, ++next_request);
    if (!request.id) return false;
    if (action) {
        if (strlen(action->url) >= TILEFINCH_URL_CAPACITY) return false;
        size_t bytes = kind == TILEFINCH_EVENT_LINK ? sizeof(*action) : strlen(action->url) + 1;
        view->payload = budget_malloc_category(browser_engine_budget(view->engine),
                                                BUDGET_CATEGORY_NAVIGATION, bytes);
        if (!view->payload) {
            return view_failure(view, TILEFINCH_OPERATION_NATIVE, TILEFINCH_FAILURE_MEMORY,
                                "not enough memory to hold a native request");
        }
        if (kind == TILEFINCH_EVENT_LINK) *(ControllerAction *)view->payload = *action;
        else memcpy(view->payload, action->url, bytes);
    }
    view->kind = kind;
    view->request = request;
    view->request_changed = true;
    view->target = target;
    return true;
}

static bool dispatch_action(TilefinchView *view, const ControllerAction *action)
{
    BrowserNativeAction native = browser_native_action(action);
    if (native.media) {
        if (native.protected_media)
            view->media_unavailable = media_failure_headline(MEDIA_FAILURE_COPY_PROTECTED);
        else if (view->handle_media && action->url[0])
            return hold_request(view, native.audio ? TILEFINCH_EVENT_AUDIO : TILEFINCH_EVENT_VIDEO,
                                action, action->media_node_handle);
        else view->media_unavailable = "Native media playback unavailable";
        return view_failure(view, TILEFINCH_OPERATION_NATIVE, TILEFINCH_FAILURE_UNAVAILABLE,
                            view->media_unavailable);
    }
    if (!native.navigates) return true;
    if (action->type == CONTROLLER_ACTION_NAVIGATE &&
        action->navigation_source == CONTROLLER_NAVIGATION_USER &&
        !action->feed_more && !action->external_body && !action->body_length) {
        if (native.download && view->handle_downloads)
            return hold_request(view, TILEFINCH_EVENT_DOWNLOAD, action, 0);
        if (view->defer_links) return hold_request(view, TILEFINCH_EVENT_LINK, action, 0);
    }
    return idle_navigation(view) && start_request(view, NULL, false, action);
}

const char *tilefinch_view_take_unsupported_media(TilefinchView *view)
{
    if (!active(view)) return NULL;
    const char *result = view->media_unavailable;
    view->media_unavailable = NULL;
    return result;
}

static bool script_question(TilefinchView *view, TilefinchEvent *event)
{
    ScriptHeavyState page;
    NavigationHeavyFrames frames;
    if (!browser_engine_heavy_page(view->engine, &page)) return false;
    bool known = browser_engine_heavy_frames(view->engine, &frames);
    BrowserHeavyNotice notice = browser_heavy_notice_next(
        &(BrowserHeavyNoticeInput){.on_page = true, .offer_shown = !page.waiting},
        &page, known ? &frames : NULL);
    if (notice == BROWSER_HEAVY_NOTICE_OVER_REFUSE) {
        (void)changed_page(view, browser_engine_answer_heavy_page(view->engine, false));
        return false;
    }
    if (notice == BROWSER_HEAVY_NOTICE_OFFER) event->kind = TILEFINCH_EVENT_PAGE_SCRIPTS;
    else if (notice == BROWSER_HEAVY_NOTICE_FRAME_OFFER) event->kind = TILEFINCH_EVENT_FRAME_SCRIPTS;
    else return false;
    return tilefinch_view_location(view, event->url, sizeof(event->url));
}

static bool media_command(TilefinchView *view, TilefinchEvent *event)
{
    ScriptMediaRequest request;
    if (!browser_engine_consume_media_request(view->engine, &request) || !request.source[0])
        return false;
    event->kind = request.audio_only ? TILEFINCH_EVENT_AUDIO : TILEFINCH_EVENT_VIDEO;
    event->command = request.command == SCRIPT_MEDIA_COMMAND_LOAD ? TILEFINCH_MEDIA_LOAD :
        request.command == SCRIPT_MEDIA_COMMAND_PAUSE ? TILEFINCH_MEDIA_PAUSE :
        request.command == SCRIPT_MEDIA_COMMAND_SEEK ? TILEFINCH_MEDIA_SEEK : TILEFINCH_MEDIA_PLAY;
    event->seconds = request.value;
    _Static_assert(sizeof(request.source) <= sizeof(event->url), "media URL capacity");
    strcpy(event->url, request.source);
    return hold_request(view, event->kind, NULL, request.node_handle);
}

bool tilefinch_view_poll_event(TilefinchView *view, TilefinchEvent *event)
{
    if (!active(view) || !event) return false;
    event->message = NULL;
    event->request_id = 0;
    event->url[0] = event->filename[0] = 0;
    event->seconds = 0;
    event->command = TILEFINCH_MEDIA_PLAY;
    if (current_request(view) && !view->offered) {
        event->kind = view->kind;
        if (view->payload && view->kind != TILEFINCH_EVENT_DRAFT_LOSS) {
            const ControllerAction *link = view->payload;
            strcpy(event->url, view->kind == TILEFINCH_EVENT_LINK ? link->url : view->payload);
        }
    } else if (view->refresh) {
        event->kind = view->refresh == BROWSER_DEFERRED_REFRESH_OFFERED
            ? TILEFINCH_EVENT_REFRESH_OFFERED : TILEFINCH_EVENT_REFRESH_STOPPED;
        view->refresh = BROWSER_DEFERRED_NONE;
        return true;
    } else if (view->media_unavailable) {
        event->kind = TILEFINCH_EVENT_MEDIA_UNAVAILABLE;
        event->message = tilefinch_view_take_unsupported_media(view);
        return true;
    } else if (view->request.id || view->navigation == TILEFINCH_NAV_LOADING ||
               (view->navigation == TILEFINCH_NAV_CANCELLED && view->navigation_changed)) {
        return false;
    } else if (browser_engine_take_download_offer(view->engine, event->url, sizeof(event->url),
                                                 event->filename, sizeof(event->filename))) {
        event->kind = TILEFINCH_EVENT_DOWNLOAD;
        if (!view->handle_downloads) return true;
    } else if (browser_engine_take_media_audio_offer(view->engine, event->url, sizeof(event->url))) {
        event->kind = TILEFINCH_EVENT_AUDIO;
        if (!view->handle_media) return true;
    } else if (!(view->handle_media && media_command(view, event))
               && !(view->ask_large_scripts && script_question(view, event))) return false;
    if (!view->request.id && !hold_request(view, event->kind, NULL, 0)) return false;
    bool media = event->kind == TILEFINCH_EVENT_VIDEO || event->kind == TILEFINCH_EVENT_AUDIO;
    if ((event->kind == TILEFINCH_EVENT_DOWNLOAD || media) && !view->payload) {
        size_t bytes = strlen(event->url) + 1;
        view->payload = budget_malloc_category(browser_engine_budget(view->engine),
                                                BUDGET_CATEGORY_NAVIGATION, bytes);
        if (!view->payload) {
            forget_request(view);
            return view_failure(view, TILEFINCH_OPERATION_NATIVE, TILEFINCH_FAILURE_MEMORY,
                                "cannot hold native request address");
        }
        memcpy(view->payload, event->url, bytes);
    }
    view->command = event->command;
    view->seek = event->seconds;
    view->offered = true;
    event->request_id = view->request.id;
    return true;
}

static bool start_player(TilefinchView *v, uint64_t id, const TilefinchMediaBackend *backend)
{
    bool same = v->target && v->target == v->player_target &&
        current_player(v, v->player) && v->command != TILEFINCH_MEDIA_LOAD;
    if (backend) {
        if (!same || v->backend.context != backend->context ||
            v->backend.command != backend->command || v->backend.stop != backend->stop ||
            !v->player_source || strcmp(v->player_source, v->payload)) forget_player(v);
        TilefinchEvent event = { .kind = v->kind, .request_id = id,
                                 .command = v->command, .seconds = v->seek };
        strcpy(event.url, v->payload);
        if (!backend->command(backend->context, &event, v->player)) return false;
        v->backend = *backend;
        if (v->player_source) budget_free(browser_engine_budget(v->engine), v->player_source);
        v->player_source = v->payload;
        v->payload = NULL;
    } else if (!same || v->backend.stop) forget_player(v);
    v->player = id;
    v->player_target = v->target;
    v->player_document = browser_engine_document_id(v->engine);
    if (v->kind == TILEFINCH_EVENT_VIDEO && !v->tracks)
        v->tracks = page_captions_collect(v->engine, v->target);
    return true;
}

static bool answer_departure(TilefinchView *v, bool accept)
{
    if (!accept) return decline_departure(v);
    DraftDeparture *d = v->payload;
    v->payload = NULL;
    forget_request(v);
    /* Only the resumed preflight may consume this approval. Never leave
       it armed across a network step, error, or subsequent navigation. */
    browser_engine_confirmed_departure(v->engine, true);
    bool ok = false;
    switch (d->kind) {
    case DRAFT_REQUEST: ok = start_request(v, d->url, d->record, d->link); break;
    case DRAFT_HISTORY: ok = history_by(v, d->delta); break;
    case DRAFT_HTML:
        ok = d->delta ? history_html_by(v, d->delta, d->url, d->html, d->length)
                      : tilefinch_view_load_html(v, d->url, d->html, d->length);
        break;
    case DRAFT_TAB: ok = change_tab(v, d->index, d->tab, d->url); break;
    }
    browser_engine_confirmed_departure(v->engine, false);
    budget_free(browser_engine_budget(v->engine), d);
    return ok;
}

static bool answer_request(TilefinchView *view, uint64_t id, bool accept,
                           const TilefinchMediaBackend *backend)
{
    if (!active(view) || !current_request(view) || !view->offered || view->request.id != id)
        return false;
    TilefinchEventKind kind = view->kind;
    bool media = kind == TILEFINCH_EVENT_AUDIO || kind == TILEFINCH_EVENT_VIDEO;
    if (backend && !media) return false;
    if (kind == TILEFINCH_EVENT_FILE_INPUT && accept) return false;
    if (kind == TILEFINCH_EVENT_PAGE_SCRIPTS || kind == TILEFINCH_EVENT_FRAME_SCRIPTS) {
        BrowserNativeRequest request = view->request;
        forget_request(view);
        return changed_page(view, browser_native_scripts(view->engine, &request, id,
            kind == TILEFINCH_EVENT_FRAME_SCRIPTS, accept));
    }
    if (!browser_native_consume(view->engine, &view->request, id)) return false;
    if (kind == TILEFINCH_EVENT_DRAFT_LOSS) return answer_departure(view, accept);
    if (kind == TILEFINCH_EVENT_LINK && accept)
        return start_request(view, NULL, false, view->payload);
    int64_t target = view->target;
    if (media && accept) accept = start_player(view, id, backend);
    forget_request(view);
    if (media && !accept && target) {
        if (view->player_target == target) forget_player(view);
        (void)changed_page(view, browser_engine_update_media_state(
            view->engine, target, SCRIPT_MEDIA_STATE_ERROR, 0, 0));
    }
    return !backend || accept;
}

bool tilefinch_view_answer_request(TilefinchView *view, uint64_t id, bool accept)
{
    return answer_request(view, id, accept, NULL);
}

bool tilefinch_view_dispatch_media(TilefinchView *view, uint64_t id,
                                   const TilefinchMediaBackend *backend)
{
    return backend && backend->command && backend->stop && answer_request(view, id, true, backend);
}

bool tilefinch_view_answer_link(TilefinchView *view, uint64_t id, bool follow)
{
    return active(view) && view->kind == TILEFINCH_EVENT_LINK
        && tilefinch_view_answer_request(view, id, follow);
}

bool tilefinch_view_answer_file(TilefinchView *view, uint64_t id, const char *name,
                                const char *mime, const void *bytes, size_t length)
{
    if (!active(view) || !current_request(view) || view->kind != TILEFINCH_EVENT_FILE_INPUT
        || !view->offered || id != view->request.id || !name || !*name || strlen(name) > 255
        || strpbrk(name, "/\\:\r\n") || !mime || strlen(mime) > 127 || strpbrk(mime, "\r\n")
        || length > TILEFINCH_FILE_LIMIT || (length && !bytes)) return false;
    if (!browser_native_consume(view->engine, &view->request, id)) return false;
    long handle = (long)view->target;
    forget_request(view);
    return changed_page(view, browser_engine_selected_file(view->engine,
        handle, name, mime, bytes ? bytes : "", length));
}

bool tilefinch_view_player_state(TilefinchView *view, uint64_t id, TilefinchPlayerState state,
                                 double seconds, double duration)
{
    static const ScriptMediaState states[] = { SCRIPT_MEDIA_STATE_LOADING,
        SCRIPT_MEDIA_STATE_PLAYING, SCRIPT_MEDIA_STATE_PAUSED, SCRIPT_MEDIA_STATE_ENDED,
        SCRIPT_MEDIA_STATE_ERROR };
    if (!active(view) || !current_player(view, id) ||
        (unsigned)state > TILEFINCH_PLAYER_FAILED || !isfinite(seconds) || seconds < 0 ||
        !isfinite(duration) || duration < 0) return false;
    bool ok = !view->player_target || changed_page(view, browser_native_player(view->engine,
        view->player_document, view->player_target, states[state], seconds, duration));
    if (state == TILEFINCH_PLAYER_ENDED || state == TILEFINCH_PLAYER_FAILED) forget_player(view);
    return ok;
}
