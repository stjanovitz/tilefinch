/* Grant access only to an explicitly named file and only to the synthetic
   player document. A later navigation to the same URL has no such grant. */
static bool media_start(Desktop *app, const char *path)
{
    static const char html[] = "<!doctype html><title>Local playback</title>"
        "<h2>Local media</h2><video controls src='https://local.invalid/clip.mp4'></video>"
        "<p>Activate the video to play again.</p>";
    TilefinchSnapshot page;
    if (!tilefinch_view_load_html(app->view, "https://local.invalid/player", html, sizeof(html)-1)
        || !tilefinch_view_snapshot(app->view, &page) || !page.document ||
        !tilefinch_view_focus(app->view, true) || !tilefinch_view_activate(app->view)) return false;
    app->local_media = path;
    app->media_document = page.document;
    sync_page(app);
    return true;
}

static bool media_offer(Desktop *app, TilefinchEvent *event)
{
    if (!event->request_id) return false;
    TilefinchSnapshot page;
    DesktopPlayer *p = &app->player;
    const void *bytes;
    size_t size;
    if (event->kind == TILEFINCH_EVENT_AUDIO &&
        tilefinch_view_request_bytes(app->view, event->request_id, &bytes, &size)) {
        if (!size || (p->decoder && !p->inline_audio)) return false;
        TilefinchMediaBackend backend = {p, player_command, player_stop};
        p->pending = bytes;
        p->pending_size = size;
        if (!tilefinch_view_dispatch_media(app->view, event->request_id, &backend)) {
            if (p->inline_audio && !p->request) player_stop(p, 0);
            app->notice = "Cannot play sound";
        }
        p->pending = NULL;
        p->pending_size = 0;
        app->media_report = 0;
        return true;
    }
    if (app->local_media && !strcmp(event->url, "https://local.invalid/clip.mp4") &&
        tilefinch_view_snapshot(app->view, &page) && page.document == app->media_document) {
        TilefinchMediaBackend backend = {p, player_command, player_stop};
        bool opened = p->request || player_open(p, app->local_media);
        if (!opened || !tilefinch_view_dispatch_media(app->view, event->request_id, &backend)) {
            if (tilefinch_view_pending_request(app->view) == event->request_id)
                (void)tilefinch_view_answer_request(app->view, event->request_id, false);
            if (opened) player_stop(p, 0);
            app->notice = "Cannot play this file";
        } else {
            app->notice = NULL;
            app->media_report = 0;
            app->media_ended = false;
        }
        app->display_dirty = true;
        return true;
    }
    if (!app->downloads || event->command != TILEFINCH_MEDIA_PLAY ||
        SDL_strncasecmp(event->url, "https://", 8)) return false;
    ask(app, event->request_id, SAVE_MEDIA, 0, "Cancel", "Save media to Downloads");
    return true;
}

static void media_report(Desktop *app, TilefinchPlayerState state)
{
    DesktopPlayer *p = &app->player;
    uint64_t request = p->request;
    app->media_report = p->position_ms;
    bool done = state == TILEFINCH_PLAYER_ENDED || state == TILEFINCH_PLAYER_FAILED;
    if (request && !tilefinch_view_player_state(app->view, request, state,
            p->position_ms / 1000.0, p->duration_ms / 1000.0)) done = true;
    if (done) {
        player_stop(p, request); /* Standalone download or retired SDK request. */
        app->notice = state == TILEFINCH_PLAYER_FAILED ? "Cannot play this file" : NULL;
        app->media_ended = state == TILEFINCH_PLAYER_ENDED;
    }
    app->display_dirty = true;
}

static void media_key(Desktop *app, SDL_Keycode key)
{
    DesktopPlayer *p = &app->player;
    bool ok = true;
    if (key == SDLK_ESCAPE) {
        media_report(app, TILEFINCH_PLAYER_ENDED);
        return;
    }
    if (key == SDLK_SPACE) ok = player_pause(p, !p->paused);
    if (key == SDLK_RIGHT) ok = player_seek(p, p->position_ms + 5000);
    if (key == SDLK_LEFT) ok = player_seek(p, p->position_ms > 5000 ? p->position_ms - 5000 : 0);
    if (!ok) media_report(app, TILEFINCH_PLAYER_FAILED);
}

static void media_step(Desktop *app)
{
    DesktopPlayer *p = &app->player;
    if (p->decoder) {
        bool changed = p->dirty;
        p->dirty = false;
        TilefinchPlayerState state = player_tick(p, app->renderer);
        if (changed || state == TILEFINCH_PLAYER_ENDED || state == TILEFINCH_PLAYER_FAILED ||
            p->position_ms >= app->media_report + 200)
            media_report(app, state);
        if (p->decoder && !p->paused) app->sleep_ms = SDL_min(8u, app->sleep_ms);
    }
    if (p->dirty) {
        p->dirty = false;
        app->display_dirty = true;
    }
}

static bool smoke_media(Desktop *app)
{
    DesktopPlayer *p = &app->player;
    if (!p->decoder) {
        if (app->smoke_phase == 3 && app->media_ended) {
            app->smoke_phase++;
            app->running = false;
            return true;
        }
        return false;
    }
    if (!p->request) return false;
    if (app->smoke_phase == 0 && p->frames >= 2 && p->audio_blocks >= 2) {
        media_key(app, SDLK_SPACE);
        if (!p->paused) return false;
        media_key(app, SDLK_LEFT);
        if (!p->decoder || p->position_ms) return false;
        app->smoke_phase++;
    } else if (app->smoke_phase == 1) {
        if (!p->paused || p->position_ms) return false;
        media_key(app, SDLK_SPACE);
        app->smoke_phase++;
    } else if (app->smoke_phase == 2 && p->position_ms > 300) {
        media_key(app, SDLK_ESCAPE);
        if (p->decoder || !tilefinch_view_activate(app->view)) return false;
        app->smoke_phase++;
    } else if (app->smoke_phase == 3 && app->media_report > p->position_ms) {
        return false;
    }
    return true;
}
