#include "psp_app_internal.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "tilefinch/update.h"
#include "tilefinch/url.h"

/*
 * Site storage on the PSP frontend. The core keeps every site in RAM and
 * raises one offer when a site outgrows it; this file shows that offer,
 * records the answer, applies the per-site and global settings, and fills
 * the site list of Settings > Device & storage > Site data & storage.
 */

static void script_cache_show_size(PspUiState *ui, TilefinchView *owner);

void psp_app_site_storage_boot(PspProcessResources *process,
                               PspBrowserResources *browser)
{
    /* Traced and replayed runs keep everything in RAM. */
    if (!process->persistent_site_data_available) return;
    const char *directory = process->storage.site_storage;
    if (mkdir(directory, 0777) != 0 && errno != EEXIST) {
        printf("tilefinch-site-storage: directory unavailable errno=%d\n",
               errno);
        return;
    }
    size_t skipped;
    if (!tilefinch_view_start_storage(browser->view, directory, &skipped))
        printf("tilefinch-site-storage: configure failed\n");
    else if (skipped)
        printf("tilefinch-site-storage: %zu policies not applied\n", skipped);
}

void psp_app_site_storage_sync_ui(PspUiState *ui,
                                  BrowserSiteStorageTier tier,
                                  const TilefinchSettings *profile,
                                  const char *url)
{
    unsigned state = tilefinch_settings_site_storage_policy(profile, url);
    if (tier == BROWSER_SITE_STORAGE_STICK_SESSION) state = 3u;
    ui->site_storage_state = state & 3u;
    ui->site_storage_offers = tilefinch_settings_site_storage_offers(profile);
}

bool psp_app_site_storage_poll(PspApp *app)
{
    PspPresentationResources *presentation = &app->process->presentation;
    if (presentation->ui.screen != PSP_UI_SCREEN_PAGE) return false;
    BrowserSiteStorageRequest request;
    if (!tilefinch_view_take_storage_offer(
            app->browser->view, &request)) return false;
    snprintf(presentation->site_storage_offer_origin,
             sizeof(presentation->site_storage_offer_origin), "%s",
             request.origin);
    uint64_t free_bytes = 0;
    bool free_known = tilefinch_update_query_free_space(
        app->process->storage.site_storage, &free_bytes);
    psp_ui_show_storage_offer(
        &presentation->ui, request.origin, request.current_bytes,
        request.needed_bytes, request.stick_limit_bytes, free_known,
        free_bytes);
    return true;
}

/* https origins drop their scheme; anything else keeps it visible. */
static void site_storage_label(const char *origin, char *out,
                               size_t capacity)
{
    const char *shown = strncmp(origin, "https://", 8) == 0
        ? origin + 8 : origin;
    /* A long origin keeps its end, where its registrable domain is. */
    psp_ui_host_label(shown, out, capacity);
}

static void site_storage_fill(PspApp *app)
{
    PspPresentationResources *presentation = &app->process->presentation;
    PspUiSiteStorageView *view = &presentation->site_storage_view;
    const TilefinchView *owner = app->browser->view;
    memset(view, 0, sizeof(*view));
    size_t total = tilefinch_view_storage_count(owner);
    for (size_t i = 0;
         i < total && view->count < PSP_UI_SITE_STORAGE_ROW_LIMIT; i++) {
        BrowserSiteStorageInfo info;
        if (!tilefinch_view_storage_entry(owner, i, &info)) break;
        PspUiSiteStorageRow *row = &view->rows[view->count];
        snprintf(presentation->site_storage_origins[view->count],
                 sizeof(presentation->site_storage_origins[0]), "%s",
                 info.origin);
        site_storage_label(info.origin, row->origin, sizeof(row->origin));
        /* Where it is kept, in the words of the storage choice the
           painter shows (ui_site_storage_states). "RAM" is the same in
           every language. */
        char size[16];
        const char *where;
        if (info.tier == BROWSER_SITE_STORAGE_STICK_ALWAYS) {
            psp_ui_format_bytes(size, sizeof(size), info.file_bytes);
            where = tilefinch_ui_text("Memory Stick");
        } else if (info.tier == BROWSER_SITE_STORAGE_STICK_SESSION) {
            psp_ui_format_bytes(size, sizeof(size), info.file_bytes);
            where = tilefinch_ui_text("This session");
        } else {
            psp_ui_format_bytes(size, sizeof(size), info.bytes);
            where = info.policy == BROWSER_SITE_STORAGE_MEMORY_ONLY
                ? tilefinch_ui_text("RAM only") : "RAM";
        }
        const char *pieces[] = {size, "  ", where};
        psp_ui_join_reading_order(row->detail, sizeof(row->detail), pieces,
                                  3u);
        row->state = info.tier == BROWSER_SITE_STORAGE_STICK_SESSION
            ? 3u : (uint8_t) info.policy;
        view->count++;
    }
    uint64_t free_bytes = 0;
    if (app->process->persistent_site_data_available
        && tilefinch_update_query_free_space(
               app->process->storage.site_storage, &free_bytes)) {
        char size[16];
        psp_ui_format_bytes(size, sizeof(size), free_bytes);
        const char *pieces[] = {tilefinch_ui_text("Free space:"), " ", size};
        psp_ui_join_reading_order(view->stick_free, sizeof(view->stick_free),
                                  pieces, 3u);
    }
    /* From Site information, start on this site's row. */
    char origin[BROWSER_ORIGIN_LIMIT];
    if (presentation->ui.site_storage_from_site_info
        && tilefinch_url_origin(presentation->ui.url, origin,
                                sizeof(origin))) {
        for (size_t row = 0; row < view->count; row++) {
            if (strcmp(presentation->site_storage_origins[row], origin)
                == 0) {
                presentation->ui.data_options_selection = (uint8_t) row;
                break;
            }
        }
    }
    script_cache_show_size(&presentation->ui, app->browser->view);
    psp_ui_set_site_storage(&presentation->ui, view);
}

static void site_storage_answer(PspApp *app, PspAppFrameState *frame,
                                PspUiAction action)
{
    PspPresentationResources *presentation = &app->process->presentation;
    bool always = action == PSP_UI_ACTION_STORAGE_OFFER_ALWAYS;
    TilefinchStorageResult result = tilefinch_view_answer_storage(
        app->browser->view, presentation->site_storage_offer_origin,
        action == PSP_UI_ACTION_STORAGE_OFFER_DECLINE ? BROWSER_SITE_STORAGE_MEMORY
            : always ? BROWSER_SITE_STORAGE_STICK_ALWAYS : BROWSER_SITE_STORAGE_STICK_SESSION);
    if (result == TILEFINCH_STORAGE_DECLINED) {
        psp_ui_show_status(&presentation->ui, "SITE STORAGE STAYS IN MEMORY", 150);
        return;
    }
    bool remembered = result == TILEFINCH_STORAGE_CHANGED;
    bool granted = remembered || result == TILEFINCH_STORAGE_TEMPORARY;
    if (remembered) {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
    }
    psp_ui_show_status(
        &presentation->ui,
        !granted ? "MEMORY STICK STORAGE FAILED"
            : remembered ? "SITE STORAGE ON MEMORY STICK"
            : always ? "SITE LIST FULL - THIS SESSION ONLY"
                     : "MEMORY STICK FOR THIS SESSION",
        240);
}

static void site_storage_delete(PspApp *app, PspAppFrameState *frame,
                                size_t row)
{
    PspPresentationResources *presentation = &app->process->presentation;
    if (row >= presentation->site_storage_view.count) return;
    const char *origin = presentation->site_storage_origins[row];
    bool deleted = psp_profile_store_forget_site_storage(
        &app->browser->profile_store, app->browser->view,
        origin, frame->ui_sample_us);
    site_storage_fill(app);
    psp_ui_show_status(&presentation->ui,
                       deleted ? "SITE STORAGE DELETED"
                               : "SITE STORAGE NOT DELETED",
                       180);
}

void psp_app_site_storage_action(PspApp *app, PspAppFrameState *frame,
                                 const PspUiIntent *intent)
{
    switch (intent->action) {
        case PSP_UI_ACTION_SHOW_SITE_STORAGE:
            site_storage_fill(app);
            break;
        case PSP_UI_ACTION_SITE_STORAGE_DELETE:
            site_storage_delete(app, frame, intent->list_index);
            break;
        case PSP_UI_ACTION_STORAGE_OFFER_SESSION:
        case PSP_UI_ACTION_STORAGE_OFFER_ALWAYS:
        case PSP_UI_ACTION_STORAGE_OFFER_DECLINE:
            site_storage_answer(app, frame, intent->action);
            break;
        default:
            break;
    }
}

/*
 * Keep compiled scripts (off by default): the persistent compiled-script
 * tier in data/script-cache. Writes happen in idle slices only; turning the
 * option off empties the directory. boot.cfg's module_cache_dir, a
 * development override applied with the owner, takes precedence: the
 * menu then leaves that directory alone.
 */
static bool script_cache_overridden(const PspProcessResources *process)
{
    return process->config.module_cache_dir[0] != '\0';
}

static void script_cache_show_size(PspUiState *ui, TilefinchView *owner)
{
    uint64_t bytes = 0;
    (void) tilefinch_view_script_cache_usage(owner, &bytes);
    uint64_t kib = (bytes + 1023u) / 1024u;
    ui->compiled_scripts_kib = kib > 0x7fffffu ? 0x7fffffu : (unsigned) kib;
}

void psp_app_script_cache_boot(PspProcessResources *process,
                               PspBrowserResources *browser)
{
    /* Traced and replayed runs keep compiled scripts in RAM. */
    if (script_cache_overridden(process)
        || !process->persistent_site_data_available
        || !tilefinch_settings_keep_compiled_scripts(browser->profile)) {
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        printf("tilefinch-script-cache: boot overridden=%d site-data=%d "
               "option=%d enabled=%d\n",
               script_cache_overridden(process) ? 1 : 0,
               process->persistent_site_data_available ? 1 : 0,
               tilefinch_settings_keep_compiled_scripts(browser->profile)
                   ? 1 : 0,
               tilefinch_view_script_cache_enabled(browser->view)
                   ? 1 : 0);
#endif
        return;
    }
    bool configured = tilefinch_view_script_cache(browser->view, process->storage.script_cache);
    printf("tilefinch-script-cache: configured source=profile dir=%s "
           "ok=%d\n", process->storage.script_cache, configured ? 1 : 0);
}

static void script_cache_setting(PspApp *app, PspAppFrameState *frame,
                                 bool keep)
{
    PspUiState *ui = &app->process->presentation.ui;
    TilefinchView *owner = app->browser->view;
    TilefinchSettings *profile = app->browser->profile;
    const char *status;
    if (script_cache_overridden(app->process)) {
        ui->keep_compiled_scripts = tilefinch_settings_keep_compiled_scripts(
            profile);
        status = "SCRIPT CACHE SET BY BOOT.CFG";
    } else if (keep && !app->process->persistent_site_data_available) {
        ui->keep_compiled_scripts = false;
        status = "MEMORY STICK UNAVAILABLE";
    } else {
        bool applied = tilefinch_view_script_cache(
            owner, keep ? app->process->storage.script_cache : NULL);
        tilefinch_settings_set_keep_compiled_scripts(profile, keep);
        psp_profile_store_mark_dirty(&app->browser->profile_store,
                                     frame->ui_sample_us);
        status = !applied
            ? (keep ? "SCRIPT CACHE UNAVAILABLE"
                    : "SOME FILES COULD NOT BE CLEARED")
            : keep ? "COMPILED SCRIPTS KEPT ON MEMORY STICK"
                   : "COMPILED SCRIPTS OFF - FILES REMOVED";
        ui->keep_compiled_scripts = keep;
    }
    script_cache_show_size(ui, owner);
    psp_ui_show_status(ui, status, 180);
}

bool psp_app_site_storage_setting(PspApp *app, PspAppFrameState *frame,
                                  const PspUiIntent *intent)
{
    PspUiState *ui = &app->process->presentation.ui;
    TilefinchView *owner = app->browser->view;
    TilefinchSettings *profile = app->browser->profile;
    if (intent->setting.id == PSP_UI_SETTING_KEEP_COMPILED_SCRIPTS) {
        script_cache_setting(app, frame, intent->setting.value.boolean);
        return true;
    }
    if (intent->setting.id == PSP_UI_SETTING_SITE_STORAGE_OFFERS) {
        bool enabled = intent->setting.value.boolean;
        tilefinch_view_storage_offers(owner, enabled);
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        psp_ui_show_status(ui, enabled ? "MEMORY STICK OFFERS ON"
                                       : "MEMORY STICK OFFERS OFF", 150);
        return true;
    }
    const char *url;
    if (intent->setting.id == PSP_UI_SETTING_SITE_STORAGE_SITE) {
        url = ui->url;
    } else if (intent->setting.id == PSP_UI_SETTING_SITE_STORAGE_LISTED) {
        if (intent->list_index
            >= app->process->presentation.site_storage_view.count)
            return true;
        url = app->process->presentation.site_storage_origins[
            intent->list_index];
    } else {
        return false;
    }
    BrowserSiteStoragePolicy policy =
        (BrowserSiteStoragePolicy) intent->setting.value.unsigned_value;
    BrowserSiteStorageTier previous_tier =
        tilefinch_view_site_summary(owner, url, false).storage_tier;
    const char *status;
    TilefinchStorageResult result = tilefinch_view_change_storage(owner, url, policy);
    if (result == TILEFINCH_STORAGE_FULL) {
        status = "SITE LIST FULL";
    } else if (result != TILEFINCH_STORAGE_CHANGED) {
        status = policy == BROWSER_SITE_STORAGE_STICK
            ? "MEMORY STICK UNAVAILABLE" : "SITE STORAGE NOT CHANGED";
    } else {
        psp_profile_store_mark_dirty(
            &app->browser->profile_store, frame->ui_sample_us);
        status = policy == BROWSER_SITE_STORAGE_STICK
            ? "SITE STORAGE ON MEMORY STICK"
            : previous_tier == BROWSER_SITE_STORAGE_STICK_ALWAYS
                ? "STICK DATA KEPT UNTIL EXIT"
            : policy == BROWSER_SITE_STORAGE_MEMORY_ONLY
                ? "SITE STORAGE IN RAM ONLY"
                : "ASK BEFORE USING MEMORY STICK";
    }
    psp_app_site_storage_sync_ui(ui, tilefinch_view_site_summary(owner, ui->url, false).storage_tier,
                                 profile, ui->url);
    if (intent->setting.id == PSP_UI_SETTING_SITE_STORAGE_LISTED)
        site_storage_fill(app);
    psp_ui_show_status(ui, status, 180);
    return true;
}
