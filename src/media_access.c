#include "media_access_internal.h"
#include "page_captions.h"
#include "tilefinch/browser_turn.h"

TilefinchMediaFocusTarget tilefinch_media_focus(TilefinchMediaAccess *access)
{
    if (!access || !access->engine) return TILEFINCH_PAGE_MEDIA_NONE;
    lxb_dom_node_t *node = NULL;
    BrowserPageMediaTarget target = browser_engine_page_media_target(access->engine, &node);
    if (target == BROWSER_PAGE_MEDIA_NONE || !node ||
        !browser_engine_focus_node(access->engine, node)) return TILEFINCH_PAGE_MEDIA_NONE;
    switch (target) {
    case BROWSER_PAGE_MEDIA_CARD: return TILEFINCH_PAGE_MEDIA_CARD;
    case BROWSER_PAGE_MEDIA_AUTHOR: return TILEFINCH_PAGE_MEDIA_AUTHOR;
    case BROWSER_PAGE_MEDIA_AUTHOR_PLAYER: return TILEFINCH_PAGE_MEDIA_AUTHOR_PLAYER;
    case BROWSER_PAGE_MEDIA_ELEMENT: return TILEFINCH_PAGE_MEDIA_ELEMENT;
    case BROWSER_PAGE_MEDIA_ELEMENT_PLAYER: return TILEFINCH_PAGE_MEDIA_ELEMENT_PLAYER;
    default: return TILEFINCH_PAGE_MEDIA_NONE;
    }
}

TilefinchMediaRoom tilefinch_media_make_room(TilefinchMediaAccess *access,
    size_t needed, unsigned *stage)
{
    if (!access || !access->engine || !stage) return TILEFINCH_MEDIA_ROOM_NONE;
    switch (browser_engine_make_media_room(access->engine, needed, stage)) {
    case BROWSER_MEDIA_ROOM_OPTIONAL: return TILEFINCH_MEDIA_ROOM_OPTIONAL;
    case BROWSER_MEDIA_ROOM_SCRIPTS_STOPPED: return TILEFINCH_MEDIA_ROOM_SCRIPTS_STOPPED;
    default: return TILEFINCH_MEDIA_ROOM_NONE;
    }
}

TilefinchMediaCard tilefinch_media_card(TilefinchMediaAccess *access, const char **reason)
{
    if (reason) *reason = "no-declaration";
    if (!access || !access->engine) return TILEFINCH_CARD_NONE;
    BrowserDeclaredMediaCard card = browser_engine_prepare_declared_media_card(access->engine);
    if (reason) *reason = browser_engine_declared_media_card_reason(access->engine);
    switch (card) {
    case BROWSER_DECLARED_MEDIA_CARD_INSTALLED: return TILEFINCH_CARD_INSTALLED;
    case BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE: return TILEFINCH_CARD_UNAVAILABLE;
    case BROWSER_DECLARED_MEDIA_CARD_DEFERRED: return TILEFINCH_CARD_DEFERRED;
    default: return TILEFINCH_CARD_NONE;
    }
}

bool tilefinch_media_take_audio(TilefinchMediaAccess *access, char *url, size_t capacity)
{
    return access && browser_engine_take_media_audio_offer(access->engine, url, capacity);
}

bool tilefinch_media_take_command(TilefinchMediaAccess *access, ScriptMediaRequest *request)
{
    return access && browser_engine_consume_media_request(access->engine, request);
}

bool tilefinch_media_publish(TilefinchMediaAccess *access, uint64_t document,
    int64_t target, ScriptMediaState state, double seconds, double duration)
{
    return access && browser_native_player(access->engine, document, target,
                                            state, seconds, duration);
}

const TilefinchContentSecurityPolicy *tilefinch_media_policy(TilefinchMediaAccess *access)
{
    return access ? browser_engine_page_content_security_policy(access->engine) : NULL;
}

const char *tilefinch_media_next_page(TilefinchMediaAccess *access)
{
    return access ? browser_engine_pending_navigation_url(access->engine) : NULL;
}

void tilefinch_media_network(TilefinchMediaAccess *access, const char *reason)
{
    if (!access || !access->engine) return;
    if (reason) (void) browser_engine_hold_page_network(access->engine, reason);
    else browser_engine_release_page_network(access->engine);
}

Budget *tilefinch_media_budget(TilefinchMediaAccess *access)
{
    return access && access->session ? access->budget : NULL;
}

/* Both a probe and each worker redirect must use the page's request policy,
 * including a redirected request's updated referrer policy. */
bool tilefinch_media_prepare(TilefinchMediaAccess *access,
    const TilefinchRequestContext *context, const char *referrer_policy,
    const TilefinchContentSecurityPolicy *policy, const FetchRequest *transport,
    FetchPreparedPageRequest *prepared, FetchRequestValidationError *error)
{
    return access && access->session && context
        && fetch_prepare_page_request_context(context, context->initiator_url,
            referrer_policy, access->session, policy,
            access->session->content_blocker, transport, prepared, error);
}

void tilefinch_media_complete(TilefinchMediaAccess *access,
    TilefinchRequestContext context, const FetchResult *result)
{
    if (!access || !access->session || !result) return;
    for (size_t i = 0; i < result->set_cookie_count; ++i) {
        context.target_url = fetch_set_cookie_url(result, i, result->effective_url);
        (void) browser_session_cookie_set_http_context(
            access->session, &context, result->set_cookies[i]);
    }
}

MediaHttpProbeRoute tilefinch_media_route_probe(TilefinchMediaAccess *access,
    const TilefinchRequestContext *context, const FetchResult *result,
    bool fetched, uint64_t *length, bool *mp3_seekable)
{
    if (mp3_seekable) *mp3_seekable = false;
    if (!access || !context) return MEDIA_HTTP_PROBE_UNAVAILABLE;
    return context->destination == TILEFINCH_DESTINATION_AUDIO
        ? media_http_probe_route_audio(access->session, context, result, fetched,
                                       length, mp3_seekable)
        : media_http_probe_route(access->session, context, true, result, fetched, length);
}

MediaInsecureAudioStep tilefinch_media_audio_step(TilefinchMediaAccess *access,
    const char *url, const char *page, MediaHttpProbeRoute route)
{
    return access ? media_http_insecure_audio_step(access->session, url, page, route)
                  : MEDIA_INSECURE_AUDIO_NONE;
}

bool tilefinch_media_answer_audio(TilefinchMediaAccess *access,
    const char *page, bool allowed)
{
    return access && browser_session_set_insecure_audio_site(access->session, page,
        allowed ? BROWSER_INSECURE_AUDIO_ALLOWED : BROWSER_INSECURE_AUDIO_DECLINED);
}

MediaHttpRange *tilefinch_media_open_range(TilefinchMediaAccess *access,
    const char *url, uint64_t length, const MediaHttpRangeOptions *options,
    char *error, size_t error_size)
{
    return access ? media_http_range_create(access->budget, access->session,
        url, length, options, error, error_size) : NULL;
}



PageCaptions *tilefinch_media_collect_captions(TilefinchMediaAccess *access,
    int64_t handle)
{
    return access && access->engine ? page_captions_collect(access->engine, handle) : NULL;
}

uint64_t tilefinch_media_start_captions(TilefinchMediaAccess *access,
    PageCaptions *captions, const char *document_url,
    const TilefinchContentSecurityPolicy *policy, WebVttBuilder *builder)
{
    return access ? page_captions_start(captions, access->session,
                                        document_url, policy, builder) : 0;
}
