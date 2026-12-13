void provider_initialize(BrowserEngine *engine)
{
    provider_state(engine)->topics = true;
    provider_state(engine)->compact_results = true;
    provider_state(engine)->channel_banners = true;
}
void provider_attach(BrowserSession *session)
{
    youtube_lite_session_register_credentials(session);
}
bool provider_home(const char *url)
{
    return youtube_lite_route(url) == YOUTUBE_LITE_ROUTE_HOME;
}
bool provider_search(const char *url)
{
    return youtube_lite_route(url) == YOUTUBE_LITE_ROUTE_SEARCH;
}
const char *provider_commit_destination(const SiteAdapterDocument *document, const char *url)
{
    return document->provider_channel.login ? "https://www.youtube.com/" : provider_commit_url(url);
}
void provider_commit_selection(BrowserEngine *engine, const SiteAdapterDocument *document)
{
    if (youtube_lite_commit_channel(site_host_session(engine), &document->provider_channel))
        provider_clear_work(engine);
}
bool provider_media_supported(const char *url) { return youtube_watch_url_supported(url); }
bool provider_playback_url(const char *url, char *out, size_t capacity)
{
    return youtube_lite_watch_playback_url(url, out, capacity);
}

void provider_preferences(const BrowserEngine *engine, SiteAdapterPreferences *out)
{
    out->compact_results = provider_state(engine)->compact_results;
    out->hide_channel_banners = !provider_state(engine)->channel_banners;
}

bool provider_recover(BrowserEngine *engine, bool *started)
{
    BrowserEngineNavigationIntent intent = {0};
    BrowserYoutubeRecovery result = browser_engine_youtube_idle_recovery(engine, &intent);
    if (result == BROWSER_YOUTUBE_RECOVERY_NONE) return false;
    if (result == BROWSER_YOUTUBE_RECOVERY_NAVIGATE) {
        *started = site_host_navigate(engine, intent.url, intent.record_history, intent.signin_recovery);
        browser_engine_youtube_recovery_started(engine, *started);
    }
    return true;
}
