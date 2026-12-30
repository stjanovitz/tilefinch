/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_STORAGE_H
#define TILEFINCH_STORAGE_H
#include "tilefinch/embed.h"
#include "tilefinch/site_storage.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Live site overrides. Persistent choices are stored separately in settings. */
typedef enum {
    TILEFINCH_SITE_COOKIES, TILEFINCH_SITE_MIXED_CONTENT
} TilefinchSiteOption;
bool tilefinch_view_site_option(TilefinchView *, const char *, TilefinchSiteOption, bool);
bool tilefinch_view_audio_policy(TilefinchView *, const char *, BrowserInsecureAudioAnswer);
void tilefinch_view_allow_site_data(TilefinchView *, bool allowed);
void tilefinch_view_clear_cookies(TilefinchView *);
bool tilefinch_view_clear_site(TilefinchView *, const char *url, bool permissions_only);
size_t tilefinch_view_cancel_network(TilefinchView *, const char *reason);
bool tilefinch_view_open_portal(TilefinchView *, const char *url);
void tilefinch_view_end_portal(TilefinchView *);
bool tilefinch_view_in_portal(const TilefinchView *);
bool tilefinch_view_is_network_document(const TilefinchView *);
bool tilefinch_view_portal_redirect(TilefinchView *, const char *from, const char *to);

/* Call once on an opened profile with an exclusive, writable directory.
   The host creates the directory. Old session-only files are discarded.
   skipped reports preferences that could not be applied. */
bool tilefinch_view_start_storage(TilefinchView *, const char *directory, size_t *skipped);
void tilefinch_view_storage_offers(TilefinchView *, bool enabled);
bool tilefinch_view_take_storage_offer(TilefinchView *, BrowserSiteStorageRequest *offer);
size_t tilefinch_view_storage_count(const TilefinchView *);
bool tilefinch_view_storage_entry(const TilefinchView *, size_t index, BrowserSiteStorageInfo *);
typedef enum {
    TILEFINCH_STORAGE_FAILED, TILEFINCH_STORAGE_FULL, TILEFINCH_STORAGE_CHANGED,
    TILEFINCH_STORAGE_TEMPORARY, TILEFINCH_STORAGE_DECLINED
} TilefinchStorageResult;
/* A permanent offer falls back to this session if the preference table
   is full. Only CHANGED needs a profile checkpoint. */
TilefinchStorageResult tilefinch_view_answer_storage(TilefinchView *, const char *origin,
                                                    BrowserSiteStorageTier choice);
TilefinchStorageResult tilefinch_view_change_storage(TilefinchView *, const char *url,
                                                    BrowserSiteStoragePolicy policy);

/* A NULL directory switches off persistent compiled scripts and attempts
   to clear their files. Clearing alone keeps the current configuration. */
bool tilefinch_view_script_cache(TilefinchView *, const char *directory);
bool tilefinch_view_clear_script_cache(TilefinchView *);
bool tilefinch_view_script_cache_enabled(const TilefinchView *);
bool tilefinch_view_script_cache_usage(TilefinchView *, uint64_t *bytes);

/* Persist each kind separately. cache_bytes is the desired on-disk cache
   ceiling, or zero for defaults; it does not change live memory limits.
   If a restore leaves a file unread, check can_save before replacing it. */
typedef enum {
    TILEFINCH_SNAPSHOT_CACHE = 1,
    TILEFINCH_SNAPSHOT_LOCAL = 2
} TilefinchSnapshotKind;
#define TILEFINCH_SNAPSHOT_MAX_BYTES (5u * 1024u * 1024u)
typedef struct {
    const char *message; /* static non-localized diagnostic */
    bool ok, missing, unread, pending;
} TilefinchSnapshotResult;
bool tilefinch_view_cache_limit(TilefinchView *, size_t live_bytes);
bool tilefinch_view_clear_session_storage(TilefinchView *);
bool tilefinch_view_snapshot_can_save(TilefinchView *, const char *path, bool unread);
bool tilefinch_view_snapshot_size(TilefinchView *, TilefinchSnapshotKind, size_t cache_bytes,
                                  uint64_t *bytes);
TilefinchSnapshotResult tilefinch_view_save_snapshot(
    TilefinchView *, const char *path, TilefinchSnapshotKind, size_t cache_bytes);
TilefinchSnapshotResult tilefinch_view_load_snapshot(
    TilefinchView *, const char *path, TilefinchSnapshotKind, size_t cache_bytes);
/* One incremental restore per view. Pump before navigating until !pending,
   or cancel to discard staging. Closing the view also cancels the restore. */
bool tilefinch_view_restore_begin(TilefinchView *, const char *path, TilefinchSnapshotKind,
                                  size_t cache_bytes);
TilefinchSnapshotResult tilefinch_view_restore_step(TilefinchView *, size_t maximum_bytes);
void tilefinch_view_cancel_restore(TilefinchView *);
bool tilefinch_view_clear_snapshot(TilefinchView *, TilefinchSnapshotKind);
bool tilefinch_view_remove_snapshot(TilefinchView *, const char *path);

#ifdef __cplusplus
}
#endif
#endif
