#include "tilefinch/psp_profile_store.h"
#include "tilefinch/page_services.h"

#include <string.h>

void psp_profile_store_init(
    PspProfileStore *store, TilefinchSettings *profile, const char *path)
{
    if (store == NULL) return;
    memset(store, 0, sizeof(*store));
    store->profile = profile;
    store->path = path;
}

void psp_profile_store_mark_dirty(
    PspProfileStore *store, uint64_t now_us)
{
    if (store == NULL) return;
    /* Debounce from the latest edit. Rapid menu changes should become one
       Memory Stick transaction, not one write while the user is still
       stepping through values and another after they finish. */
    store->dirty_since_us = now_us;
    if (!store->dirty) store->first_dirty_us = now_us;
    store->dirty = true;
}

bool psp_profile_store_forget_site_storage(
    PspProfileStore *store, TilefinchView *view,
    const char *origin, uint64_t now_us)
{
    if (store == NULL || store->profile == NULL || view == NULL
        || origin == NULL) return false;
    bool deleted = tilefinch_view_forget_site_storage(view, origin);
    if (deleted && tilefinch_settings_site_storage_policy(store->profile, origin)
            != BROWSER_SITE_STORAGE_ASK
        && tilefinch_settings_set_site_storage_policy(
               store->profile, origin, BROWSER_SITE_STORAGE_ASK))
        psp_profile_store_mark_dirty(store, now_us);
    return deleted;
}

/* Coalesce scrolling entirely in RAM. Only a page change or an existing
   profile flush (including suspend and exit) checkpoints the last position. */
static void checkpoint_reading(PspProfileStore *store, uint64_t now_us)
{
    if (tilefinch_settings_record_reading(store->profile, store->pending_reading))
        psp_profile_store_mark_dirty(store, now_us);
    store->pending_reading = (ReadingPosition){0};
}

void psp_profile_store_track_reading(PspProfileStore *store,
    TilefinchView *view, int scroll_y, bool user_input, uint64_t now_us)
{
    if (!tilefinch_settings_reading_enabled(store->profile)) {
        store->reading_document = 0;
        store->pending_reading = (ReadingPosition){0};
        store->reading_moved = false;
        return;
    }
    uint64_t id = tilefinch_view_document_id(view);
    if (id != store->reading_document) {
        checkpoint_reading(store, now_us);
        store->reading_document = id;
        store->reading_scroll = scroll_y;
        store->reading_moved = false;
        return;
    }
    if (!id || tilefinch_view_work(view, TILEFINCH_WORK_LOADING)) return;
    bool moved = scroll_y != store->reading_scroll;
    store->reading_scroll = scroll_y;
    if (moved && user_input) store->reading_moved = true;
    if (!store->reading_moved) return;
    TilefinchReadingPosition p;
    if (!tilefinch_view_reading_position(view, &p) || p.maximum <= 0) return;
    store->reading_moved = false;
    if (store->pending_reading.key && p.key != store->pending_reading.key)
        checkpoint_reading(store, now_us);
    store->pending_reading = (ReadingPosition){p.key, p.y, p.maximum};
}

static void profile_store_clean(PspProfileStore *store)
{
    store->dirty = false;
    store->dirty_since_us = 0;
    store->first_dirty_us = 0;
    store->retry_at_us = 0;
    store->retry_delay_us = 0;
}

bool psp_profile_store_flush(PspProfileStore *store)
{
    if (store == NULL || store->profile == NULL || store->path == NULL)
        return false;
    checkpoint_reading(store, store->dirty_since_us);
    if (!store->dirty) return true;
    if (!tilefinch_settings_checkpoint(store->profile, store->path,
                                       &store->checkpoint)) return false;
    profile_store_clean(store);
    return true;
}

bool psp_profile_store_commit_edit(PspProfileStore *store, uint64_t now_us)
{
    psp_profile_store_mark_dirty(store, now_us);
    return psp_profile_store_flush(store);
}

bool psp_profile_store_flush_due(
    PspProfileStore *store, uint64_t now_us, uint64_t delay_us, bool busy,
    bool *attempted)
{
    if (attempted != NULL) *attempted = false;
    if (store == NULL || !store->dirty
        || now_us < store->dirty_since_us
        || now_us - store->dirty_since_us < delay_us
        || now_us < store->retry_at_us)
        return true;
    if (busy && now_us >= store->first_dirty_us
        && now_us - store->first_dirty_us
               < PSP_PROFILE_STORE_MAXIMUM_HOLD_US)
        return true;
    if (attempted != NULL) *attempted = true;
    if (psp_profile_store_flush(store)) return true;
    /* A full, removed or write-protected stick fails every attempt; each
       one writes until it fails. Back off instead of retrying every
       debounce period for the rest of the session. */
    uint64_t base = delay_us > UINT64_MAX / 2u ? UINT64_MAX : delay_us * 2u;
    uint64_t next = store->retry_delay_us == 0 ? base
        : store->retry_delay_us > UINT64_MAX / 2u ? UINT64_MAX
        : store->retry_delay_us * 2u;
    if (next > PSP_PROFILE_STORE_MAXIMUM_RETRY_US)
        next = PSP_PROFILE_STORE_MAXIMUM_RETRY_US;
    if (next == 0) next = 1u;
    store->retry_delay_us = next;
    store->retry_at_us = now_us > UINT64_MAX - next ? UINT64_MAX
                                                    : now_us + next;
    return false;
}
