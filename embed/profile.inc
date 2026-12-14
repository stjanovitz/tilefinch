#ifndef TILEFINCH_DEVICE_VIEW
static bool activate_settings(void *owner)
{
    return active(owner);
}
#endif

bool tilefinch_view_forget_site_storage(TilefinchView *v, const char *origin)
{
    return active(v) && origin && *origin &&
           browser_session_site_storage_forget(browser_engine_session(v->engine), origin);
}

TilefinchSettings *tilefinch_view_settings(TilefinchView *v)
{
    return active(v) ? v->storage.records : NULL;
}

bool tilefinch_view_use_image_preferences(TilefinchView *v)
{
    if (!active(v) || !v->storage.records) return false;
    browser_engine_set_image_policy(v->engine, tilefinch_settings_images_automatic, v->storage.records);
    return true;
}

ContentBlockerMode tilefinch_view_start_blocker(TilefinchView *v, const char *custom_path)
{
    if (!active(v) || !v->storage.records) return CONTENT_BLOCKER_OFF;
    ContentBlockerMode mode = tilefinch_settings_content_blocker_mode(v->storage.records);
    if (!browser_engine_content_blocker_configure(v->engine, mode, custom_path)) {
        mode = CONTENT_BLOCKER_BASIC;
        (void) browser_engine_content_blocker_configure(v->engine, mode, NULL);
    }
    (void) browser_engine_content_blocker_set_paywall_scripts(v->engine,
        tilefinch_settings_content_blocker_paywall_scripts(v->storage.records));
    return mode;
}

bool tilefinch_view_set_blocker(TilefinchView *v, ContentBlockerMode mode, const char *path)
{
    if (!active(v) || !v->storage.records || (unsigned)mode > CONTENT_BLOCKER_CUSTOM ||
        !browser_engine_content_blocker_configure(v->engine, mode, path)) return false;
    tilefinch_settings_set_content_blocker_mode(v->storage.records, mode);
    return true;
}

bool tilefinch_view_blocker_stats(const TilefinchView *v, ContentBlockerMetrics *out)
{
    if (!out) return false;
    *out = (ContentBlockerMetrics){0};
    return active(v) && browser_engine_content_blocker_metrics(v->engine, out);
}

bool tilefinch_view_set_paywall_scripts(TilefinchView *v, bool blocked)
{
    if (!active(v) || !v->storage.records ||
        !browser_engine_content_blocker_set_paywall_scripts(v->engine, blocked)) return false;
    tilefinch_settings_set_content_blocker_paywall_scripts(v->storage.records, blocked);
    return true;
}

bool tilefinch_view_read_recovery(TilefinchView *v, const char *path,
                                 TilefinchRecoveryCheckpoint *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    return active(v) && v->storage.records && tilefinch_settings_restore_last_page(v->storage.records)
        && path && *path && browser_recovery_load(path, out);
}

void tilefinch_view_track_recovery(TilefinchView *v, uint64_t now_us)
{
    if (active(v)) browser_recovery_observe(&v->storage.recovery, v->engine, now_us);
}

bool tilefinch_view_poll_recovery(TilefinchView *v, const char *path, uint64_t now_us)
{
    return active(v) && v->storage.records
        && browser_recovery_poll(&v->storage.recovery, v->storage.records, path, v->engine, now_us);
}

bool tilefinch_view_checkpoint_recovery(TilefinchView *v, const char *path, uint64_t now_us)
{
    if (!active(v) || !v->storage.records ||
        !browser_recovery_record_current(v->storage.records, path, v->engine)) return false;
    browser_recovery_observe(&v->storage.recovery, v->engine, now_us);
    return true;
}

bool tilefinch_view_clear_recovery(TilefinchView *v, const char *path)
{
    if (!active(v)) return false;
    v->storage.recovery = (BrowserRecoveryTracker){0};
    return path && *path && browser_recovery_clear(path);
}

bool tilefinch_view_open_profile(TilefinchView *v, const char *path)
{
    if (!active(v) || v->storage.records || (path && !*path)) return false;
    TilefinchSettings *profile = browser_profile_create(browser_engine_budget(v->engine));
    if (!profile) return false;
#ifndef TILEFINCH_DEVICE_VIEW
    browser_profile_bind(profile, v, activate_settings);
#endif
    if (path && !tilefinch_settings_load(profile, path)) {
        browser_profile_destroy(profile);
        return false;
    }
    v->storage.records = profile;
    return true;
}

bool tilefinch_view_save_profile(TilefinchView *v, const char *path)
{
    return active(v) && v->storage.records && path && *path
        && !tilefinch_settings_save_blocked(v->storage.records) && tilefinch_settings_save(v->storage.records, path);
}

bool tilefinch_view_preferences(TilefinchView *v, TilefinchPreferences *p)
{
    if (!active(v) || !v->storage.records || !p) return false;
    *p = (TilefinchPreferences){tilefinch_settings_history_enabled(v->storage.records),
        tilefinch_settings_reading_enabled(v->storage.records), tilefinch_settings_page_zoom_percent(v->storage.records),
        tilefinch_settings_page_font_percent(v->storage.records)};
    return true;
}

bool tilefinch_view_set_preferences(TilefinchView *v, const TilefinchPreferences *p)
{
    if (!active(v) || !v->storage.records || !p || !viewport_page_zoom_valid(p->zoom_percent) ||
        !tilefinch_settings_page_font_percent_valid(p->font_percent)) return false;
    tilefinch_settings_set_page_zoom_percent(v->storage.records, p->zoom_percent);
    tilefinch_settings_set_page_font_percent(v->storage.records, p->font_percent);
    tilefinch_settings_set_history_enabled(v->storage.records, p->history);
    tilefinch_settings_set_reading_enabled(v->storage.records, p->reading);
    return true;
}

static size_t records(TilefinchView *v, TilefinchPageRecord *out, size_t capacity, bool bookmarks)
{
    if (!active(v) || !v->storage.records || (!out && capacity)) return 0;
    TilefinchSettings *p = v->storage.records;
    size_t n = bookmarks ? tilefinch_settings_bookmark_count(p) : tilefinch_settings_history_count(p);
    for (size_t i = 0; i < n && i < capacity; i++) {
        const TilefinchSettingsPage *page = bookmarks ? tilefinch_settings_bookmark(p, i)
                                                  : tilefinch_settings_history(p, i);
        snprintf(out[i].url, sizeof(out[i].url), "%s", page->url);
        snprintf(out[i].title, sizeof(out[i].title), "%s", page->title);
        snprintf(out[i].group, sizeof(out[i].group), "%s",
                 bookmarks ? tilefinch_settings_bookmark_group(p, i) : "");
        out[i].visits = page->visits;
    }
    return n;
}

size_t tilefinch_view_bookmarks(TilefinchView *v, TilefinchPageRecord *out, size_t n)
{
    return records(v, out, n, true);
}

size_t tilefinch_view_visits(TilefinchView *v, TilefinchPageRecord *out, size_t n)
{
    return records(v, out, n, false);
}

bool tilefinch_view_bookmark(TilefinchView *v, const char *url, const char *title)
{
    return active(v) && v->storage.records && url && title
        && (tilefinch_address_actions(TILEFINCH_LINK, url) & BROWSER_ACTION_BOOKMARK)
        && tilefinch_settings_add_bookmark(v->storage.records, url, title);
}

bool tilefinch_view_edit_bookmark(TilefinchView *v, size_t index, const char *title, const char *group)
{
    return active(v) && v->storage.records && tilefinch_settings_edit_bookmark(v->storage.records, index, title, group);
}

bool tilefinch_view_forget_page(TilefinchView *v, const char *url, bool bookmark)
{
    return active(v) && v->storage.records && url && (bookmark
        ? tilefinch_settings_remove_bookmark(v->storage.records, url)
        : tilefinch_settings_forget_history(v->storage.records, url));
}

bool tilefinch_view_record_visit(TilefinchView *v)
{
    char url[BROWSER_PROFILE_URL_LIMIT], title[256];
    return active(v) && v->storage.records && !browser_engine_navigation_pending(v->engine)
        && tilefinch_view_location(v, url, sizeof(url)) && tilefinch_view_title(v, title, sizeof(title))
        && tilefinch_settings_record_history(v->storage.records, url, title);
}

bool tilefinch_view_mark_reading(TilefinchView *v)
{
    return active(v) && v->storage.records && !browser_engine_navigation_pending(v->engine)
        && tilefinch_settings_record_reading(v->storage.records, browser_engine_reading_position(v->engine));
}

bool tilefinch_view_resume_mark(TilefinchView *v)
{
    if (!active(v) || !v->storage.records) return false;
    uint64_t key = browser_engine_reading_position(v->engine).key;
    ReadingPosition p = tilefinch_settings_reading(v->storage.records, key);
    return p.key && tilefinch_view_resume_reading(v, (TilefinchReadingPosition){p.key, p.y, p.maximum});
}

bool tilefinch_view_save_tabs(TilefinchView *v, const char *path)
{
    return path && *path && idle_navigation(v) && !v->tabs.temporary && !v->tabs.save_blocked && ensure_tabs(v)
        && browser_tabs_checkpoint(v->tabs.model, v->engine, &v->tabs.transition, true, path, NULL);
}

bool tilefinch_view_session_target(TilefinchView *v, const char *path, char *url, size_t capacity)
{
    if (!url || !capacity) return false;
    url[0] = 0;
    if (!path || !*path || !idle_navigation(v) || v->storage.scope || v->tabs.model) return false;
    char target[NAVIGATION_URL_LIMIT];
    if (!browser_tabs_session_target(browser_engine_budget(v->engine), path, target)
        || strlen(target) >= capacity) {
        v->tabs.save_blocked = true;
        return false;
    }
    if (*target) v->tabs.save_blocked = true;
    strcpy(url, target);
    return true;
}

bool tilefinch_view_restore_tabs(TilefinchView *v, const char *path)
{
    /* Bind a startup session only to the matching, already loaded page.
       Do not silently replace an existing set or fetch a stored URL. */
    if (!path || !*path || !idle_navigation(v) || v->storage.scope || v->tabs.model) return false;
    /* Don't let the next autosave replace unread or mismatched tabs
       with just the startup document. */
    bool protected_session = v->tabs.save_blocked;
    v->tabs.save_blocked = true;
    BrowserTabs *tabs = browser_engine_create_tabs(v->engine);
    if (!tabs) return false;
    if (!browser_tabs_restore_session(tabs, path)) {
        v->tabs.save_blocked = protected_session || browser_tabs_session_save_blocked(tabs);
        browser_tabs_destroy(tabs);
        return false;
    }
    char url[NAVIGATION_URL_LIMIT];
    NavigationHistoryRecord entries[BROWSER_TAB_HISTORY_LIMIT];
    size_t index;
    if (!tilefinch_view_location(v, url, sizeof(url))
        || !browser_tab_history_records(browser_tabs_active(tabs), entries, NULL, &index)
        || strcmp(url, entries[index].effective_url ? entries[index].effective_url : entries[index].url)) {
        browser_tabs_destroy(tabs);
        return false;
    }
    v->tabs.changed = true;
    bool restored = browser_tabs_bind_startup(tabs, v->engine);
    if (restored) {
        v->tabs.model = tabs;
        v->tabs.save_blocked = false;
    } else browser_tabs_destroy(tabs);
    (void)browser_engine_schedule_page_paint(v->engine, true, true);
    return restored;
}
