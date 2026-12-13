static bool current_player(TilefinchView *v, uint64_t id)
{
    return id && id == v->player &&
        v->player_document == browser_engine_document_id(v->engine);
}

static void stop_captions(TilefinchView *v)
{
    if (v->builder) {
        page_captions_cancel(v->tracks);
        webvtt_builder_destroy(v->builder);
        v->builder = NULL;
    }
    if (v->captions) webvtt_destroy(v->captions);
    v->captions = NULL;
    v->cue = 0;
    if (v->caption_state != TILEFINCH_CAPTIONS_OFF) v->captions_changed = true;
    v->caption_state = TILEFINCH_CAPTIONS_OFF;
}

static void forget_player(TilefinchView *v)
{
    if (v->backend.stop) v->backend.stop(v->backend.context, v->player);
    v->backend = (TilefinchMediaBackend){0};
    if (v->player_source) budget_free(browser_engine_budget(v->engine), v->player_source);
    v->player_source = NULL;
    stop_captions(v);
    page_captions_destroy(v->tracks);
    v->tracks = NULL;
    v->player = 0;
    v->player_document = 0;
    v->player_target = 0;
}

static void pump_captions(TilefinchView *v)
{
    size_t received = 0;
    bool ok = false;
    if (!page_captions_pump(v->tracks, 16384, &received, &ok)) return;
    if (ok) v->captions = webvtt_builder_finish(v->builder);
    else webvtt_builder_destroy(v->builder);
    v->builder = NULL;
    v->caption_state = v->captions ? TILEFINCH_CAPTIONS_READY : TILEFINCH_CAPTIONS_FAILED;
    v->captions_changed = true;
}

size_t tilefinch_view_tracks(TilefinchView *v, uint64_t player, TilefinchTrack *out, size_t capacity)
{
    if (!active(v) || !current_player(v, player) || !v->tracks || (!out && capacity)) return 0;
    MediaCaptionSelection list;
    char id[MEDIA_TRACK_ID_CAPACITY];
    page_captions_publish(v->tracks, &list, id);
    for (size_t i = 0; i < capacity && i < list.count; ++i) {
        memcpy(out[i].label, list.tracks[i].label, sizeof(out[i].label));
        memcpy(out[i].language, list.tracks[i].language, sizeof(out[i].language));
        out[i].preferred = list.tracks[i].authored_default;
    }
    return list.count;
}

bool tilefinch_view_select_track(TilefinchView *v, uint64_t player, int index, uint64_t time_us)
{
    if (!active(v) || !current_player(v, player) || !v->tracks ||
        !page_captions_select(v->tracks, index)) return false;
    stop_captions(v);
    if (index == -1) return true;
    v->captions_changed = true;
    char url[NAVIGATION_URL_LIMIT];
    if (browser_engine_page_document_url(v->engine, url, sizeof(url))) {
        v->builder = webvtt_builder_create(browser_engine_budget(v->engine), time_us);
        if (v->builder && page_captions_start(v->tracks, browser_engine_session(v->engine), url,
                browser_engine_page_content_security_policy(v->engine), v->builder)) {
            v->caption_state = TILEFINCH_CAPTIONS_LOADING;
            return true;
        }
    }
    stop_captions(v);
    v->caption_state = TILEFINCH_CAPTIONS_FAILED;
    return false;
}

TilefinchCaptionState tilefinch_view_caption(TilefinchView *v, uint64_t player,
    uint64_t time_us, char *text, size_t capacity)
{
    if (capacity && !text) return TILEFINCH_CAPTIONS_FAILED;
    if (capacity) text[0] = 0;
    if (!active(v) || !current_player(v, player)) return TILEFINCH_CAPTIONS_OFF;
    if (capacity && v->captions) {
        const char *cue = webvtt_text_at(v->captions, time_us, &v->cue);
        if (cue && strlen(cue) >= capacity) return TILEFINCH_CAPTIONS_FAILED;
        if (cue) strcpy(text, cue);
    }
    return v->caption_state;
}
