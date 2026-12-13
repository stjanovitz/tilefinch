#include "tilefinch/browser_services.h"
#include "tilefinch/fetch.h"

BrowserSitePolicy browser_engine_site_policy(const BrowserEngine *engine, const char *url)
{
    const BrowserSession *session = browser_engine_session_view(engine);
    if (!session || !url) return (BrowserSitePolicy){0};
    return (BrowserSitePolicy) {
        .mixed_content = browser_session_mixed_content_site_allowed(session, url),
        .insecure_audio = browser_session_insecure_audio_site(session, url),
        .storage_tier = browser_session_site_storage_tier(session, url)
    };
}

bool browser_engine_site_data_usage(
    const BrowserEngine *engine, const char *url, BrowserSiteDataUsage *usage)
{
    const BrowserSession *session = browser_engine_session_view(engine);
    if (!session) return false;
    return browser_session_site_data_usage(session, url, usage);
}

bool browser_engine_set_mixed_content_site_allowed(
    BrowserEngine *engine, const char *url, bool allowed)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_set_mixed_content_site_allowed(session, url, allowed);
}

bool browser_engine_set_insecure_audio_site(
    BrowserEngine *engine, const char *url, BrowserInsecureAudioAnswer answer)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_set_insecure_audio_site(session, url, answer);
}

bool browser_engine_set_third_party_cookie_site_allowed(
    BrowserEngine *engine, const char *url, bool allowed)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_set_third_party_cookie_site_allowed(session, url, allowed);
}

void browser_engine_set_site_data_allowed(BrowserEngine *engine, bool allowed)
{
    BrowserSession *session = browser_engine_session(engine);
    if (session) browser_session_set_site_data_allowed(session, allowed);
}

bool browser_engine_clear_site_data(BrowserEngine *engine, const char *url)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_clear_site_data(session, url);
}

void browser_engine_cookie_clear(BrowserEngine *engine)
{
    BrowserSession *session = browser_engine_session(engine);
    if (session) browser_session_cookie_clear(session);
}

bool browser_engine_reset_site_permissions(BrowserEngine *engine, const char *url)
{
    BrowserSession *session = browser_engine_session(engine);
    return session && browser_session_set_mixed_content_site_allowed(session, url, false)
        && browser_session_set_insecure_audio_site(session, url, BROWSER_INSECURE_AUDIO_UNASKED)
        && browser_session_set_third_party_cookie_site_allowed(session, url, false);
}

bool browser_engine_clear_session_storage(BrowserEngine *engine)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    bool cleared = browser_session_storage_clear_all(session, false);
    return browser_session_opfs_clear_all(session) && cleared;
}

bool browser_engine_captive_portal_begin(BrowserEngine *engine, const char *portal_url)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_captive_portal_begin(session, portal_url);
}

void browser_engine_captive_portal_end(BrowserEngine *engine)
{
    BrowserSession *session = browser_engine_session(engine);
    if (session) browser_session_captive_portal_end(session);
}

bool browser_engine_captive_portal_active(const BrowserEngine *engine)
{
    const BrowserSession *session = browser_engine_session_view(engine);
    if (!session) return false;
    return browser_session_captive_portal_active(session);
}

bool browser_engine_portal_accept_target(
    BrowserEngine *engine, const char *from, const char *to)
{
    BrowserSession *session = browser_engine_session(engine);
    return session && (browser_session_captive_portal_url_allowed(session, to)
        || browser_session_captive_portal_authorize_navigation(session, from, to));
}

bool browser_engine_site_storage_configure(BrowserEngine *engine, const char *directory)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_site_storage_configure(session, directory);
}

void browser_engine_site_storage_set_offers(BrowserEngine *engine, bool enabled)
{
    BrowserSession *session = browser_engine_session(engine);
    if (session) browser_session_site_storage_set_offers(session, enabled);
}

bool browser_engine_site_storage_set_policy(
    BrowserEngine *engine, const char *url, BrowserSiteStoragePolicy policy)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_site_storage_set_policy(session, url, policy);
}

bool browser_engine_site_storage_take_request(
    BrowserEngine *engine, BrowserSiteStorageRequest *request)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_site_storage_take_request(session, request);
}

bool browser_engine_site_storage_grant(BrowserEngine *engine, const char *url, bool always)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_site_storage_grant(session, url, always);
}

void browser_engine_site_storage_decline(BrowserEngine *engine, const char *url)
{
    BrowserSession *session = browser_engine_session(engine);
    if (session) browser_session_site_storage_decline(session, url);
}

size_t browser_engine_site_storage_count(const BrowserEngine *engine)
{
    const BrowserSession *session = browser_engine_session_view(engine);
    if (!session) return 0;
    return browser_session_site_storage_count(session);
}

bool browser_engine_site_storage_info(
    const BrowserEngine *engine, size_t index, BrowserSiteStorageInfo *info)
{
    const BrowserSession *session = browser_engine_session_view(engine);
    if (!session) return false;
    return browser_session_site_storage_info(session, index, info);
}

bool browser_engine_cache_set_maximum_bytes(BrowserEngine *engine, size_t maximum_bytes)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_cache_set_maximum_bytes(session, maximum_bytes);
}

bool browser_engine_script_disk_enabled(const BrowserEngine *engine)
{
    const BrowserSession *session = browser_engine_session_view(engine);
    if (!session) return false;
    return browser_session_script_disk_enabled(session);
}

bool browser_engine_script_disk_configure(
    BrowserEngine *engine, const char *directory, bool write,
    size_t maximum_bytes)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_script_disk_configure(session, directory, write, maximum_bytes);
}

bool browser_engine_script_disk_clear(BrowserEngine *engine)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_script_disk_clear(session);
}

bool browser_engine_script_disk_usage(BrowserEngine *engine, uint64_t *bytes, size_t *files)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return false;
    return browser_session_script_disk_usage(session, bytes, files);
}

BrowserSessionPersistenceStatus browser_engine_persistence_save(
    const BrowserEngine *engine, const char *path, BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits)
{
    const BrowserSession *session = browser_engine_session_view(engine);
    if (!session) return BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT;
    return browser_session_persistence_save(session, path, mask, limits);
}

BrowserSessionPersistenceStatus browser_engine_persistence_load(
    BrowserEngine *engine, const char *path, BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT;
    return browser_session_persistence_load(session, path, mask, limits);
}

BrowserSessionPersistenceLoad *browser_engine_persistence_load_begin(
    BrowserEngine *engine, const char *path, BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return NULL;
    return browser_session_persistence_load_begin(session, path, mask, limits);
}

BrowserSessionPersistenceStatus browser_engine_persistence_planned_bytes(
    const BrowserEngine *engine, BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits, uint64_t *bytes)
{
    const BrowserSession *session = browser_engine_session_view(engine);
    if (!session) return BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT;
    return browser_session_persistence_planned_bytes(session, mask, limits, bytes);
}

BrowserSessionPersistenceStatus browser_engine_persistence_clear(
    BrowserEngine *engine, BrowserSessionPersistenceMask mask)
{
    BrowserSession *session = browser_engine_session(engine);
    if (!session) return BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT;
    return browser_session_persistence_clear(session, mask);
}

bool browser_engine_replay_seed(BrowserEngine *engine, char *error, size_t capacity)
{
    BrowserSession *session = browser_engine_session(engine);
    return session && fetch_trace_replay_seed_session(session, error, capacity);
}
