/* Storage decisions belong to the profile that owns the current view.
   Native dialogs and free-space probes remain in the frontend. */
#include "tilefinch/storage.h"

bool tilefinch_view_site_option(TilefinchView *v, const char *url, TilefinchSiteOption option, bool on)
{
    if (!active(v) || !url) return false;
    switch (option) {
        case TILEFINCH_SITE_COOKIES:
            return browser_engine_set_third_party_cookie_site_allowed(v->engine, url, on);
        case TILEFINCH_SITE_MIXED_CONTENT:
            return browser_engine_set_mixed_content_site_allowed(v->engine, url, on);
    }
    return false;
}

bool tilefinch_view_audio_policy(TilefinchView *v, const char *url, BrowserInsecureAudioAnswer answer)
{
    return active(v) && url && (unsigned)answer <= BROWSER_INSECURE_AUDIO_DECLINED &&
        browser_engine_set_insecure_audio_site(v->engine, url, answer);
}

void tilefinch_view_allow_site_data(TilefinchView *v, bool allowed)
{
    if (active(v)) browser_engine_set_site_data_allowed(v->engine, allowed);
}

void tilefinch_view_clear_cookies(TilefinchView *v)
{
    if (active(v)) browser_engine_cookie_clear(v->engine);
}

bool tilefinch_view_clear_site(TilefinchView *v, const char *url, bool permissions_only)
{
    if (!active(v) || !url || !*url) return false;
    return permissions_only ? browser_engine_reset_site_permissions(v->engine, url)
                            : browser_engine_clear_site_data(v->engine, url);
}

size_t tilefinch_view_cancel_network(TilefinchView *v, const char *reason)
{
    return active(v) ? browser_engine_cancel_network_work(v->engine, reason ? reason : "stopped") : 0;
}

bool tilefinch_view_open_portal(TilefinchView *v, const char *url)
{
    if (!active(v) || !url || !*url || tilefinch_view_in_portal(v)) return false;
    tilefinch_view_cancel_network(v, "entering isolated captive portal");
    return browser_engine_captive_portal_begin(v->engine, url);
}

void tilefinch_view_end_portal(TilefinchView *v)
{
    if (active(v)) browser_engine_captive_portal_end(v->engine);
}

bool tilefinch_view_in_portal(const TilefinchView *v)
{
    return active(v) && browser_engine_captive_portal_active(v->engine);
}

bool tilefinch_view_is_network_document(const TilefinchView *v)
{
    return active(v) && browser_engine_is_network_document(v->engine);
}

bool tilefinch_view_portal_redirect(TilefinchView *v, const char *from, const char *to)
{
    return active(v) && from && to && browser_engine_portal_accept_target(v->engine, from, to);
}

#ifdef TILEFINCH_DEVICE_VIEW
bool tilefinch_view_start_storage(TilefinchView *v, const char *path, size_t *skipped)
{
    if (skipped) *skipped = 0;
    TilefinchSettings *p = tilefinch_view_settings(v);
    if (!p || !path || !*path) return false;
    browser_site_storage_remove_session_files(path);
    if (!browser_engine_site_storage_configure(v->engine, path)) return false;
    browser_engine_site_storage_set_offers(v->engine, tilefinch_settings_site_storage_offers(p));
    size_t count = tilefinch_settings_site_storage_count(p);
    for (size_t i = 0; i < count; ++i) {
        const char *origin;
        BrowserSiteStoragePolicy policy;
        if ((!tilefinch_settings_site_storage_entry(p, i, &origin, &policy) ||
             !browser_engine_site_storage_set_policy(v->engine, origin, policy)) && skipped)
            ++*skipped;
    }
    return true;
}

#endif

void tilefinch_view_storage_offers(TilefinchView *v, bool enabled)
{
    TilefinchSettings *p = tilefinch_view_settings(v);
    if (!p) return;
    browser_engine_site_storage_set_offers(v->engine, enabled);
    tilefinch_settings_set_site_storage_offers(p, enabled);
}

bool tilefinch_view_take_storage_offer(TilefinchView *v, BrowserSiteStorageRequest *offer)
{
    return active(v) && offer && browser_engine_site_storage_take_request(v->engine, offer);
}

size_t tilefinch_view_storage_count(const TilefinchView *v)
{
    return active(v) ? browser_engine_site_storage_count(v->engine) : 0;
}

bool tilefinch_view_storage_entry(const TilefinchView *v, size_t index, BrowserSiteStorageInfo *info)
{
    return active(v) && info && browser_engine_site_storage_info(v->engine, index, info);
}

static bool storage_has_room(const TilefinchSettings *p, const char *origin)
{
    return tilefinch_settings_site_storage_policy(p, origin) != BROWSER_SITE_STORAGE_ASK ||
        tilefinch_settings_site_storage_count(p) < BROWSER_PROFILE_STORAGE_SITE_LIMIT;
}

TilefinchStorageResult tilefinch_view_answer_storage(TilefinchView *v, const char *origin,
                                                     BrowserSiteStorageTier choice)
{
    TilefinchSettings *p = tilefinch_view_settings(v);
    if (!p || !origin || !*origin || (unsigned)choice > BROWSER_SITE_STORAGE_STICK_ALWAYS)
        return TILEFINCH_STORAGE_FAILED;
    if (choice == BROWSER_SITE_STORAGE_MEMORY) {
        browser_engine_site_storage_decline(v->engine, origin);
        return TILEFINCH_STORAGE_DECLINED;
    }
    bool keep = choice == BROWSER_SITE_STORAGE_STICK_ALWAYS && storage_has_room(p, origin);
    if (!browser_engine_site_storage_grant(v->engine, origin, keep)) return TILEFINCH_STORAGE_FAILED;
    if (!keep) return TILEFINCH_STORAGE_TEMPORARY;
    return tilefinch_settings_set_site_storage_policy(p, origin, BROWSER_SITE_STORAGE_STICK)
        ? TILEFINCH_STORAGE_CHANGED : TILEFINCH_STORAGE_FAILED;
}

TilefinchStorageResult tilefinch_view_change_storage(TilefinchView *v, const char *url,
                                                     BrowserSiteStoragePolicy policy)
{
    TilefinchSettings *p = tilefinch_view_settings(v);
    if (!p || !url || !*url || (unsigned)policy > BROWSER_SITE_STORAGE_MEMORY_ONLY)
        return TILEFINCH_STORAGE_FAILED;
    if (policy != BROWSER_SITE_STORAGE_ASK && !storage_has_room(p, url))
        return TILEFINCH_STORAGE_FULL;
    return browser_engine_site_storage_set_policy(v->engine, url, policy) &&
        tilefinch_settings_set_site_storage_policy(p, url, policy)
        ? TILEFINCH_STORAGE_CHANGED : TILEFINCH_STORAGE_FAILED;
}

#ifdef TILEFINCH_DEVICE_VIEW
bool tilefinch_view_script_cache(TilefinchView *v, const char *path)
{
    if (!active(v) || (path && !*path)) return false;
    bool cleared = path || browser_engine_script_disk_clear(v->engine);
    return browser_engine_script_disk_configure(v->engine, path, path != NULL, 0) && cleared;
}

#endif

bool tilefinch_view_clear_script_cache(TilefinchView *v)
{
    return active(v) && browser_engine_script_disk_clear(v->engine);
}

bool tilefinch_view_script_cache_enabled(const TilefinchView *v)
{
    return active(v) && browser_engine_script_disk_enabled(v->engine);
}

bool tilefinch_view_script_cache_usage(TilefinchView *v, uint64_t *bytes)
{
    if (!bytes) return false;
    *bytes = 0;
    return active(v) && browser_engine_script_disk_usage(v->engine, bytes, NULL);
}

#ifndef TILEFINCH_LIBRARY
_Static_assert(TILEFINCH_SNAPSHOT_MAX_BYTES == BROWSER_SESSION_PERSIST_MAX_FILE_BYTES &&
               TILEFINCH_SNAPSHOT_CACHE == BROWSER_SESSION_PERSIST_CACHE &&
               TILEFINCH_SNAPSHOT_LOCAL == BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
               "snapshot limits or selectors changed");

static bool snapshot_ready(TilefinchView *v, TilefinchSnapshotKind kind)
{
    return (kind == TILEFINCH_SNAPSHOT_CACHE || kind == TILEFINCH_SNAPSHOT_LOCAL)
        && active(v) && !v->storage.restore && !tilefinch_view_in_portal(v);
}

static BrowserSessionPersistenceLimits snapshot_limits(size_t cache_bytes)
{
    BrowserSessionPersistenceLimits limits;
    browser_session_persistence_limits_default(&limits);
    if (cache_bytes) limits.maximum_cache_bytes = cache_bytes;
    return limits;
}

static TilefinchSnapshotResult snapshot_result(BrowserSessionPersistenceStatus s)
{
    return (TilefinchSnapshotResult){
        .message = browser_session_persistence_status_name(s),
        .ok = s == BROWSER_SESSION_PERSISTENCE_OK,
        .missing = s == BROWSER_SESSION_PERSISTENCE_NOT_FOUND,
        .unread = browser_session_persistence_load_left_unread(s)
    };
}

bool tilefinch_view_cache_limit(TilefinchView *v, size_t bytes)
{
    return active(v) && browser_engine_cache_set_maximum_bytes(v->engine, bytes);
}

bool tilefinch_view_clear_session_storage(TilefinchView *v)
{
    return active(v) && browser_engine_clear_session_storage(v->engine);
}

bool tilefinch_view_snapshot_can_save(TilefinchView *v, const char *path, bool unread)
{
    return active(v) && path && *path && !v->storage.restore && !tilefinch_view_in_portal(v)
        && browser_session_persistence_can_save(path, unread);
}

bool tilefinch_view_snapshot_size(TilefinchView *v, TilefinchSnapshotKind kind, size_t cache_bytes,
                                  uint64_t *bytes)
{
    BrowserSessionPersistenceLimits limits = snapshot_limits(cache_bytes);
    return bytes && snapshot_ready(v, kind)
        && browser_engine_persistence_planned_bytes(v->engine, kind, &limits, bytes)
            == BROWSER_SESSION_PERSISTENCE_OK;
}

TilefinchSnapshotResult tilefinch_view_save_snapshot(
    TilefinchView *v, const char *path, TilefinchSnapshotKind kind, size_t cache_bytes)
{
    BrowserSessionPersistenceLimits limits = snapshot_limits(cache_bytes);
    return snapshot_result(path && *path && snapshot_ready(v, kind)
        ? browser_engine_persistence_save(v->engine, path, kind, &limits)
        : BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT);
}

TilefinchSnapshotResult tilefinch_view_load_snapshot(
    TilefinchView *v, const char *path, TilefinchSnapshotKind kind, size_t cache_bytes)
{
    BrowserSessionPersistenceLimits limits = snapshot_limits(cache_bytes);
    return snapshot_result(path && *path && snapshot_ready(v, kind)
        ? browser_engine_persistence_load(v->engine, path, kind, &limits)
        : BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT);
}

bool tilefinch_view_restore_begin(TilefinchView *v, const char *path, TilefinchSnapshotKind kind,
                                  size_t cache_bytes)
{
    if (!path || !*path || !snapshot_ready(v, kind)) return false;
    BrowserSessionPersistenceLimits limits = snapshot_limits(cache_bytes);
    v->storage.restore = browser_engine_persistence_load_begin(v->engine, path, kind, &limits);
    return v->storage.restore != NULL;
}

TilefinchSnapshotResult tilefinch_view_restore_step(TilefinchView *v, size_t bytes)
{
    if (!active(v) || !v->storage.restore)
        return snapshot_result(BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT);
    BrowserSessionPersistenceStatus status = BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT;
    if (browser_session_persistence_load_pump(v->storage.restore, bytes, &status)
            == BROWSER_SESSION_PERSISTENCE_LOAD_PENDING)
        return (TilefinchSnapshotResult){.message = "pending", .pending = true, .unread = true};
    tilefinch_view_cancel_restore(v);
    return snapshot_result(status);
}

void tilefinch_view_cancel_restore(TilefinchView *v)
{
    if (!active(v) || !v->storage.restore) return;
    browser_session_persistence_load_destroy(v->storage.restore);
    v->storage.restore = NULL;
}

bool tilefinch_view_clear_snapshot(TilefinchView *v, TilefinchSnapshotKind kind)
{
    return snapshot_ready(v, kind) &&
        browser_engine_persistence_clear(v->engine, kind) == BROWSER_SESSION_PERSISTENCE_OK;
}

bool tilefinch_view_remove_snapshot(TilefinchView *v, const char *path)
{
    return active(v) && path && *path && !v->storage.restore && !tilefinch_view_in_portal(v)
        && browser_session_persistence_remove(path) == BROWSER_SESSION_PERSISTENCE_OK;
}
#endif
