#include "tilefinch/browser_heavy_notice.h"

/* The sole pending native action belongs to the page that generated it.
   Keep a ControllerAction only when an actual link may need to be followed. */
static bool current_request(TilefinchView *view)
{
    if (!view->native.ticket.id) return false;
    if (browser_native_current(view->engine, &view->native.ticket)) {
        if (view->native.kind != TILEFINCH_EVENT_FILE_INPUT) return true;
#ifdef TILEFINCH_LOCAL_PAYLOADS
        if (view->native.local) {
            if (browser_engine_file_connected(view->engine, view->native.target)) return true;
        } else
#endif
        if (view->native.target == browser_engine_file_target(view->engine)) return true;
    }
    forget_request(view);
    return false;
}

uint64_t tilefinch_view_pending_request(TilefinchView *view)
{
    return active(view) && current_request(view) && view->native.stage == REQUEST_OFFERED
        ? view->native.ticket.id : 0;
}

static bool offered_request(TilefinchView *view, uint64_t id)
{
    return id && tilefinch_view_pending_request(view) == id;
}

static bool hold_request(TilefinchView *view, TilefinchEventKind kind,
                         const ControllerAction *action, int64_t target)
{
    if (view->load.status == TILEFINCH_NAV_LOADING || current_request(view)
        || (view->load.status == TILEFINCH_NAV_CANCELLED && view->load.changed)
        || next_request == UINT64_MAX)
        return false;
    BrowserNativeRequest request = browser_native_request(view->engine, ++next_request);
    if (!request.id) return false;
    if (action) {
        if (strlen(action->url) >= TILEFINCH_URL_CAPACITY) return false;
        size_t bytes = kind == TILEFINCH_EVENT_LINK ? sizeof(*action) : strlen(action->url) + 1;
        void *copy = budget_malloc_category(browser_engine_budget(view->engine),
                                                BUDGET_CATEGORY_NAVIGATION, bytes);
        if (!copy) {
            return view_failure(view, TILEFINCH_OPERATION_NATIVE, TILEFINCH_FAILURE_MEMORY,
                                "not enough memory to hold a native request");
        }
        if (kind == TILEFINCH_EVENT_LINK) view->native.link = memcpy(copy, action, bytes);
        else view->native.url = memcpy(copy, action->url, bytes);
    }
    view->native.stage = REQUEST_HELD;
    view->native.kind = kind;
    view->native.ticket = request;
    view->request_changed = true;
    view->native.target = target;
    return true;
}

static bool dispatch_action(TilefinchView *view, const ControllerAction *action)
{
    BrowserNativeAction native = browser_native_action(action);
    if (native.media) {
        if (native.protected_media)
            view->media.unavailable = media_failure_headline(MEDIA_FAILURE_COPY_PROTECTED);
        else if (view->handle_media && action->url[0])
            return hold_request(view, native.audio ? TILEFINCH_EVENT_AUDIO : TILEFINCH_EVENT_VIDEO,
                                action, action->media_node_handle);
        else view->media.unavailable = "Native media playback unavailable";
        return view_failure(view, TILEFINCH_OPERATION_NATIVE, TILEFINCH_FAILURE_UNAVAILABLE,
                            view->media.unavailable);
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
    const char *result = view->media.unavailable;
    view->media.unavailable = NULL;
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

bool tilefinch_view_request_bytes(TilefinchView *view, uint64_t id,
                                  const void **bytes, size_t *length)
{
#ifdef TILEFINCH_LOCAL_PAYLOADS
    if (bytes && length && offered_request(view, id) && view->native.local &&
        view->native.kind != TILEFINCH_EVENT_FILE_INPUT) {
        *bytes = view->native.local->bytes;
        *length = view->native.local->length;
        return true;
    }
#else
    (void)view; (void)id; (void)bytes; (void)length;
#endif
    return false;
}

#ifdef TILEFINCH_LOCAL_PAYLOADS
static bool local_offer(TilefinchView *view, TilefinchEvent *event)
{
    ScriptLocalPayload *p = browser_engine_take_local(view->engine, false);
    if (!p) return false;
    bool download = p->filename[0] != 0;
    event->kind = download ? TILEFINCH_EVENT_DOWNLOAD : TILEFINCH_EVENT_FILE_INPUT;
    if ((download ? view->handle_generated : view->handle_file_inputs &&
         browser_engine_file_connected(view->engine, p->handle)) &&
        hold_request(view, event->kind, NULL, p->handle)) {
        view->native.local = p;
        strcpy(event->filename, p->filename);
        return true;
    }
    budget_free(browser_engine_budget(view->engine), p);
    return false;
}
#endif

bool tilefinch_view_poll_event(TilefinchView *view, TilefinchEvent *event)
{
    if (!active(view) || !event) return false;
    event->message = NULL;
    event->request_id = 0;
    event->url[0] = event->filename[0] = 0;
    event->seconds = 0;
    event->command = TILEFINCH_MEDIA_PLAY;
    if (current_request(view) && view->native.stage == REQUEST_HELD) {
        event->kind = view->native.kind;
        if (event->kind == TILEFINCH_EVENT_LINK) strcpy(event->url, view->native.link->url);
        else if (event->kind != TILEFINCH_EVENT_DRAFT_LOSS && view->native.url)
            strcpy(event->url, view->native.url);
    } else if (view->load.refresh) {
        event->kind = view->load.refresh == BROWSER_DEFERRED_REFRESH_OFFERED
            ? TILEFINCH_EVENT_REFRESH_OFFERED : TILEFINCH_EVENT_REFRESH_STOPPED;
        view->load.refresh = BROWSER_DEFERRED_NONE;
        return true;
    } else if (view->media.unavailable) {
        event->kind = TILEFINCH_EVENT_MEDIA_UNAVAILABLE;
        event->message = tilefinch_view_take_unsupported_media(view);
        return true;
    } else if (view->native.ticket.id || view->load.status == TILEFINCH_NAV_LOADING ||
               (view->load.status == TILEFINCH_NAV_CANCELLED && view->load.changed)) {
        return false;
#ifdef TILEFINCH_WINDOW_ACTIONS
    } else if (script_runtime_take_window(browser_engine_navigation(view->engine)->page.runtime,
                                          event->url, sizeof(event->url))) {
        event->kind = TILEFINCH_EVENT_NEW_WINDOW;
        return true;
#endif
#ifdef TILEFINCH_LOCAL_PAYLOADS
    } else if (local_offer(view, event)) {
        /* Already held for this document. */
#endif
    } else if (browser_engine_take_download_offer(view->engine, event->url, sizeof(event->url),
                                                 event->filename, sizeof(event->filename))) {
        event->kind = TILEFINCH_EVENT_DOWNLOAD;
        if (!view->handle_downloads) return true;
    } else if (browser_engine_take_media_audio_offer(view->engine, event->url, sizeof(event->url))) {
        event->kind = TILEFINCH_EVENT_AUDIO;
        if (!view->handle_media) return true;
    } else if (!(view->handle_media && media_command(view, event))
               && !(view->ask_large_scripts && script_question(view, event))) return false;
    if (!view->native.ticket.id && !hold_request(view, event->kind, NULL, 0)) return false;
    bool media = event->kind == TILEFINCH_EVENT_VIDEO || event->kind == TILEFINCH_EVENT_AUDIO;
#ifdef TILEFINCH_LOCAL_PAYLOADS
    if (media && !strncmp(event->url, "blob:", 5)) {
        view->native.local = browser_engine_take_local(view->engine, true);
        if (!view->native.local || view->native.local->handle != view->native.target) {
            forget_request(view);
            return false;
        }
    }
#endif
    if ((event->kind == TILEFINCH_EVENT_DOWNLOAD || media) && !view->native.url) {
        size_t bytes = strlen(event->url) + 1;
        view->native.url = budget_malloc_category(browser_engine_budget(view->engine),
                                                BUDGET_CATEGORY_NAVIGATION, bytes);
        if (!view->native.url) {
            forget_request(view);
            return view_failure(view, TILEFINCH_OPERATION_NATIVE, TILEFINCH_FAILURE_MEMORY,
                                "cannot hold native request address");
        }
        memcpy(view->native.url, event->url, bytes);
    }
    view->native.command = event->command;
    view->native.seek = event->seconds;
    view->native.stage = REQUEST_OFFERED;
    event->request_id = view->native.ticket.id;
    return true;
}

static bool start_player(TilefinchView *v, uint64_t id, const TilefinchMediaBackend *backend)
{
    bool same = v->native.target && v->native.target == v->media.player_target &&
        current_player(v, v->media.player) && v->native.command != TILEFINCH_MEDIA_LOAD;
    if (backend) {
        if (!same || v->media.backend.context != backend->context ||
            v->media.backend.command != backend->command || v->media.backend.stop != backend->stop ||
            !v->media.player_source || strcmp(v->media.player_source, v->native.url)) forget_player(v);
        TilefinchEvent event = { .kind = v->native.kind, .request_id = id,
                                 .command = v->native.command, .seconds = v->native.seek };
        strcpy(event.url, v->native.url);
        if (!backend->command(backend->context, &event, v->media.player)) return false;
        v->media.backend = *backend;
        if (v->media.player_source) budget_free(browser_engine_budget(v->engine), v->media.player_source);
        v->media.player_source = v->native.url;
        v->native.url = NULL;
    } else if (!same || v->media.backend.stop) forget_player(v);
    v->media.player = id;
    v->media.player_target = v->native.target;
    v->media.player_document = browser_engine_document_id(v->engine);
    if (v->native.kind == TILEFINCH_EVENT_VIDEO && !v->media.tracks)
        v->media.tracks = page_captions_collect(v->engine, v->native.target);
    return true;
}

static bool answer_departure(TilefinchView *v, bool accept)
{
    if (!accept) return decline_departure(v);
    DraftDeparture *d = v->native.draft;
    v->native.draft = NULL;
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
    if (!offered_request(view, id)) return false;
    TilefinchEventKind kind = view->native.kind;
    bool media = kind == TILEFINCH_EVENT_AUDIO || kind == TILEFINCH_EVENT_VIDEO;
    if (backend && !media) return false;
    if (kind == TILEFINCH_EVENT_FILE_INPUT && accept) return false;
    if (kind == TILEFINCH_EVENT_PAGE_SCRIPTS || kind == TILEFINCH_EVENT_FRAME_SCRIPTS) {
        BrowserNativeRequest request = view->native.ticket;
        forget_request(view);
        return changed_page(view, browser_native_scripts(view->engine, &request, id,
            kind == TILEFINCH_EVENT_FRAME_SCRIPTS, accept));
    }
    if (!browser_native_consume(view->engine, &view->native.ticket, id)) return false;
    if (kind == TILEFINCH_EVENT_DRAFT_LOSS) return answer_departure(view, accept);
    if (kind == TILEFINCH_EVENT_LINK && accept) {
        /* Retire the offer before starting its successor (possibly another
           request), but keep its resolved action alive through dispatch. */
        ControllerAction *link = view->native.link;
        view->native.link = NULL;
        forget_request(view);
        bool started = start_request(view, NULL, false, link);
        budget_free(browser_engine_budget(view->engine), link);
        return started;
    }
    int64_t target = view->native.target;
    if (media && accept) accept = start_player(view, id, backend);
    forget_request(view);
    if (media && !accept && target) {
        if (view->media.player_target == target) forget_player(view);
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
    return active(view) && view->native.kind == TILEFINCH_EVENT_LINK
        && tilefinch_view_answer_request(view, id, follow);
}

bool tilefinch_view_answer_file(TilefinchView *view, uint64_t id, const char *name,
                                const char *mime, const void *bytes, size_t length)
{
    if (!offered_request(view, id) || view->native.kind != TILEFINCH_EVENT_FILE_INPUT
        || !name || !*name || strlen(name) > 255
        || strpbrk(name, "/\\:\r\n") || !mime || strlen(mime) > 127 || strpbrk(mime, "\r\n")
        || length > TILEFINCH_FILE_LIMIT || (length && !bytes)) return false;
    if (!browser_native_consume(view->engine, &view->native.ticket, id)) return false;
    long handle = (long)view->native.target;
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
    bool ok = !view->media.player_target || changed_page(view, browser_native_player(view->engine,
        view->media.player_document, view->media.player_target, states[state], seconds, duration));
    if (state == TILEFINCH_PLAYER_ENDED || state == TILEFINCH_PLAYER_FAILED) forget_player(view);
    return ok;
}
