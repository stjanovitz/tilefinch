#ifndef TILEFINCH_BROWSER_SERVICES_H
#define TILEFINCH_BROWSER_SERVICES_H

#include "tilefinch/browser_engine.h"
#include "tilefinch/session_persistence.h"

/* Owner-thread operations. The caller supplies paths and policy decisions;
   no operation hands the frontend the mutable browsing session. */

/* Site controls. Reading the policy does not scan cookies or storage. */
typedef struct {
    bool mixed_content;
    BrowserInsecureAudioAnswer insecure_audio;
    BrowserSiteStorageTier storage_tier;
} BrowserSitePolicy;
BrowserSitePolicy browser_engine_site_policy(const BrowserEngine *engine, const char *url);
bool browser_engine_site_data_usage(
    const BrowserEngine *engine, const char *url, BrowserSiteDataUsage *usage);
bool browser_engine_set_mixed_content_site_allowed(
    BrowserEngine *engine, const char *url, bool allowed);
bool browser_engine_set_insecure_audio_site(
    BrowserEngine *engine, const char *url, BrowserInsecureAudioAnswer answer);
bool browser_engine_set_third_party_cookie_site_allowed(
    BrowserEngine *engine, const char *url, bool allowed);
void browser_engine_set_site_data_allowed(BrowserEngine *engine, bool allowed);
bool browser_engine_clear_site_data(BrowserEngine *engine, const char *url);
void browser_engine_cookie_clear(BrowserEngine *engine);
bool browser_engine_reset_site_permissions(BrowserEngine *engine, const char *url);
bool browser_engine_clear_session_storage(BrowserEngine *engine);

/* Captive portal partition and its bounded redirect policy. */
bool browser_engine_captive_portal_begin(BrowserEngine *engine, const char *portal_url);
void browser_engine_captive_portal_end(BrowserEngine *engine);
bool browser_engine_captive_portal_active(const BrowserEngine *engine);
bool browser_engine_is_network_document(const BrowserEngine *engine);
bool browser_engine_portal_accept_target(
    BrowserEngine *engine, const char *from, const char *to);

/* Storage offers, policy and copied list entries. */
bool browser_engine_site_storage_configure(BrowserEngine *engine, const char *directory);
void browser_engine_site_storage_set_offers(BrowserEngine *engine, bool enabled);
bool browser_engine_site_storage_set_policy(
    BrowserEngine *engine, const char *url, BrowserSiteStoragePolicy policy);
bool browser_engine_site_storage_take_request(
    BrowserEngine *engine, BrowserSiteStorageRequest *request);
bool browser_engine_site_storage_grant(BrowserEngine *engine, const char *url, bool always);
void browser_engine_site_storage_decline(BrowserEngine *engine, const char *url);
size_t browser_engine_site_storage_count(const BrowserEngine *engine);
bool browser_engine_site_storage_info(
    const BrowserEngine *engine, size_t index, BrowserSiteStorageInfo *info);

/* HTTP and compiled-script cache controls. */
bool browser_engine_cache_set_maximum_bytes(BrowserEngine *engine, size_t maximum_bytes);
bool browser_engine_script_disk_enabled(const BrowserEngine *engine);
bool browser_engine_script_disk_configure(
    BrowserEngine *engine, const char *directory, bool write,
    size_t maximum_bytes);
bool browser_engine_script_disk_clear(BrowserEngine *engine);
bool browser_engine_script_disk_usage(BrowserEngine *engine, uint64_t *bytes, size_t *files);

/* Finish or destroy incremental restores before shutting down the engine. */
BrowserSessionPersistenceStatus browser_engine_persistence_save(
    const BrowserEngine *engine, const char *path, BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits);
BrowserSessionPersistenceStatus browser_engine_persistence_load(
    BrowserEngine *engine, const char *path, BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits);
BrowserSessionPersistenceLoad *browser_engine_persistence_load_begin(
    BrowserEngine *engine, const char *path, BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits);
BrowserSessionPersistenceStatus browser_engine_persistence_planned_bytes(
    const BrowserEngine *engine, BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits, uint64_t *bytes);
BrowserSessionPersistenceStatus browser_engine_persistence_clear(
    BrowserEngine *engine, BrowserSessionPersistenceMask mask);

bool browser_engine_replay_seed(BrowserEngine *engine, char *error, size_t capacity);

#endif
