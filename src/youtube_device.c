/* PSP provider extension. Keep view operations out of the standalone
 * resolver and out of the shared, provider-independent library. */
#include "tilefinch/youtube_adapter.h"
#include "tilefinch/app_provider.h"
#include "tilefinch/youtube_login.h"
#include "media_access_internal.h"
#include "tilefinch/youtube_lite.h"

static bool browser_engine_youtube_restore(BrowserEngine *engine, const char *path,
    int64_t now, YoutubeLoginLoadStatus *status, uint64_t *identity)
{
    BrowserSession *session = browser_engine_session(engine);
    if (identity) *identity = 0;
    if (!session || !youtube_login_load(session, path, now, status)) return false;
    if (identity) *identity = youtube_lite_session_login_identity(session);
    return true;
}

static bool browser_engine_youtube_signed_in(BrowserEngine *engine)
{
    BrowserSession *session = browser_engine_session(engine);
    return session && youtube_lite_session_signed_in(session);
}

static bool browser_engine_youtube_save(BrowserEngine *engine, const char *path, int64_t now)
{
    BrowserSession *session = browser_engine_session(engine);
    return session && youtube_login_save(session, path, now);
}

static YoutubeResolveJob *browser_engine_youtube_preresolve(
    BrowserEngine *engine, const char *url, int height, long timeout_ms,
    const YoutubeResolveJobLimits *limits)
{
    BrowserSession *session = browser_engine_session(engine);
    return session ? youtube_resolve_job_begin_bounded(browser_engine_budget(engine),
        session, url, height, timeout_ms, limits, NULL, NULL) : NULL;
}

TilefinchLoginRestore tilefinch_view_restore_login(YoutubeLoginBinding *binding, TilefinchView *v, const char *path, int64_t now)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    YoutubeLoginLoadStatus status = YOUTUBE_LOGIN_NOT_LOADED;
    if (access && binding && path && !binding->login_offered && !binding->login_restored &&
        browser_engine_youtube_restore(access->engine, path, now, &status, &binding->login_restored))
        return TILEFINCH_LOGIN_RESTORED;
    if (status == YOUTUBE_LOGIN_COOKIE_TOO_LARGE) return TILEFINCH_LOGIN_UNUSABLE;
    if (status == YOUTUBE_LOGIN_COOKIE_TOO_LARGE_CLEANUP_FAILED)
        return TILEFINCH_LOGIN_REMOVE_FAILED;
    return TILEFINCH_LOGIN_NOT_RESTORED;
}

bool tilefinch_view_forget_login(YoutubeLoginBinding *binding, TilefinchView *v, const char *path)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    if (!access || !binding) return false;
    binding->login_offered = binding->login_restored = 0;
    return path && youtube_login_remove(path);
}

unsigned tilefinch_view_login_events(YoutubeLoginBinding *binding, TilefinchView *v)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    if (!access || !binding) return 0;
    unsigned events = browser_engine_take_youtube_login_events(access->engine);
    if (events & TILEFINCH_LOGIN_STARTED) binding->login_restored = 0;
    /* Dismiss stale consent before processing a new verification receipt. */
    if ((events & TILEFINCH_LOGIN_STARTED) ||
        (binding->login_offered && binding->login_offered != browser_engine_youtube_login_identity(access->engine))) {
        binding->login_offered = 0;
        events |= TILEFINCH_LOGIN_DISMISS;
    }
    return events;
}

bool tilefinch_view_login_offer(YoutubeLoginBinding *binding, TilefinchView *v, TilefinchLoginOffer operation)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    if (!access || !binding) return false;
    switch (operation) {
    case TILEFINCH_OFFER_BOUND: return binding->login_offered != 0;
    case TILEFINCH_OFFER_SETTINGS:
        binding->login_offered = browser_engine_youtube_login_identity(access->engine);
        return true;
    case TILEFINCH_OFFER_VERIFIED: {
        uint64_t restored = binding->login_restored;
        binding->login_restored = 0;
        binding->login_offered = browser_engine_youtube_login_identity(access->engine);
        return binding->login_offered && binding->login_offered != restored;
    }
    case TILEFINCH_OFFER_DISMISS:
        binding->login_offered = 0;
        return true;
    default: return false;
    }
}

bool tilefinch_view_save_login(YoutubeLoginBinding *binding, TilefinchView *v, const char *path, int64_t now, bool persistent)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    return access && binding && path && persistent && youtube_login_save_allowed(
        persistent, binding->login_offered, browser_engine_youtube_login_identity(access->engine),
        browser_engine_youtube_signed_in(access->engine))
        && browser_engine_youtube_save(access->engine, path, now);
}

void tilefinch_view_login_diagnostics(TilefinchView *v, bool enabled)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    if (access) browser_engine_set_youtube_signin_diagnostics(access->engine, enabled);
}

bool tilefinch_view_login_report(TilefinchView *v, char *out, size_t capacity)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    if (!out || !capacity) return false;
    out[0] = 0;
    return access && browser_engine_youtube_signin_report(access->engine, out, capacity);
}

const char *tilefinch_view_login_continuation(TilefinchView *v)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    return access ? browser_engine_youtube_signin_continue_target(access->engine) : NULL;
}

bool tilefinch_view_login_available(TilefinchView *v)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    return access && browser_engine_youtube_signin_continue_available(access->engine);
}

bool tilefinch_view_video_summary(TilefinchView *v, const TilefinchAction *action,
    char *title, size_t title_size, char *channel, size_t channel_size)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    return access && action && title && title_size && channel && channel_size &&
        browser_engine_youtube_details_summary(access->engine, action,
                                                title, title_size, channel, channel_size);
}

bool tilefinch_view_video_preview_play(TilefinchView *v, TilefinchAction *action)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    return access && action && browser_engine_navigation_pending(access->engine)
        && browser_engine_youtube_preview_play(access->engine, action);
}

bool tilefinch_view_video_focus(TilefinchView *v, TilefinchVideoFocus *cache,
    bool retry_thumbnail, bool *settled, bool *eligible)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    if (!access || !cache || !settled || !eligible) return false;
    bool changed = youtube_observe_focus(access, cache);
    *settled = !cache->video_id[0] || (!changed && !retry_thumbnail)
        || browser_engine_prepare_focused_provider_media_thumbnail(access->engine);
    *eligible = cache->video_id[0] && !browser_engine_navigation_pending(access->engine)
        && browser_engine_current_entry(access->engine, NULL, 0, NULL);
    return changed;
}

YoutubeResolveJob *tilefinch_view_prepare_video(TilefinchView *v, const char *url,
    int height, size_t watch_bytes, size_t player_bytes)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    if (!access || !url || !watch_bytes || !player_bytes ||
        browser_engine_navigation_pending(access->engine)) return NULL;
    YoutubeResolveJobLimits limits = {watch_bytes, player_bytes};
    return browser_engine_youtube_preresolve(access->engine, url, height, 30000, &limits);
}

bool tilefinch_view_set_option(TilefinchView *v, TilefinchPageOption option, bool enabled)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    if (!access) return false;
    switch (option) {
    case TILEFINCH_POLICY_DARK: return browser_engine_set_forced_dark(access->engine, enabled);
    case TILEFINCH_POLICY_COMPACT: return browser_engine_set_youtube_compact_results(access->engine, enabled);
    case TILEFINCH_POLICY_BANNERS: return browser_engine_set_youtube_channel_banners(access->engine, enabled);
    case TILEFINCH_POLICY_CHANNELS: return browser_engine_set_youtube_channel_switching(access->engine, enabled);
    case TILEFINCH_POLICY_SYSTEM_LANGUAGE: {
        BrowserSession *session = browser_engine_session(access->engine);
        if (!session) return false;
        session->provider_system_language = enabled;
        return true;
    }
    case TILEFINCH_POLICY_TOPICS: return browser_engine_set_youtube_topics(access->engine, enabled);
    default: return false;
    }
}

bool tilefinch_view_option(TilefinchView *v, TilefinchPageOption option)
{
    TilefinchMediaAccess *access = tilefinch_view_media_access(v);
    /* During failed boot, mirror the provider's own null-view defaults. */
    BrowserEngine *engine = access ? access->engine : NULL;
    switch (option) {
    case TILEFINCH_POLICY_DARK: return browser_engine_forced_dark(engine);
    case TILEFINCH_POLICY_COMPACT: return browser_engine_youtube_compact_results(engine);
    case TILEFINCH_POLICY_BANNERS: return browser_engine_youtube_channel_banners(engine);
    case TILEFINCH_POLICY_CHANNELS: return browser_engine_youtube_channel_switching(engine);
    case TILEFINCH_POLICY_SYSTEM_LANGUAGE: {
        BrowserSession *session = engine ? browser_engine_session(engine) : NULL;
        return session && session->provider_system_language;
    }
    case TILEFINCH_POLICY_TOPICS: return browser_engine_youtube_topics(engine);
    default: return false;
    }
}
