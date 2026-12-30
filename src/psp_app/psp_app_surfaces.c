/* Native chrome surfaces for the PSP browser: tab rows and thumbnails plus
 * the HOME and COLLECTIONS row backings. Their shared domain formatter stays
 * private to this translation unit.
 */
#include "psp_app_internal.h"
#include "tilefinch/downloads.h"
#include "tilefinch/psp_image_decode.h"

#include "tilefinch/pixel_math.h"
#include "tilefinch/ui_language.h"




static void psp_tabs_domain(
    const char *url, char *domain, size_t capacity)
{
    if (domain == NULL || capacity == 0) return;
    domain[0] = '\0';
    if (url == NULL) return;
    const char *at = url;
    if (strncmp(at, "https://", 8u) == 0) at += 8;
    else if (strncmp(at, "http://", 7u) == 0) at += 7;
    else if (strncmp(at, "tilefinch://", 12u) == 0) {
        snprintf(domain, capacity, "%s", "Tilefinch");
        return;
    }
    /* A long host keeps its end, where its registrable domain is. */
    psp_ui_host_label(at, domain, capacity);
}

void psp_tabs_sync_ui(
    PspUiState *ui, const TilefinchView *tabs, PspUiTabsView *view)
{
    if (ui == NULL || view == NULL) return;
    view->count = 0;
    view->active_index = 0;
    view->hibernated_mask = 0;
    view->queued_mask = 0;
    view->can_create = false;
    memset(view->titles, 0, sizeof(view->titles));
    memset(view->domains, 0, sizeof(view->domains));
    TilefinchTabList list = tilefinch_view_tab_list(tabs);
    if (!list.count) {
        view->count = 1;
        snprintf(view->titles[0], sizeof(view->titles[0]), "%.*s",
                 (int) sizeof(view->titles[0]) - 1,
                 ui->title[0] == '\0'
                     ? tilefinch_ui_logical_text("CURRENT PAGE") : ui->title);
        psp_tabs_domain(ui->url, view->domains[0], sizeof(view->domains[0]));
    } else {
        size_t count = list.count;
        if (count > PSP_UI_TAB_LIMIT) count = PSP_UI_TAB_LIMIT;
        view->count = (uint8_t) count;
        view->active_index = (uint8_t) list.selected;
        view->can_create = count < TILEFINCH_TAB_LIMIT;
        for (size_t index = 0; index < count; index++) {
            TilefinchTabInfo row = tilefinch_view_tab_info(tabs, index);
            if (row.hibernated)
                view->hibernated_mask |= (uint8_t) (1u << index);
            if (row.queued)
                view->queued_mask |= (uint8_t) (1u << index);
            const char *title = row.title;
            const char *url = row.url;
            snprintf(view->titles[index], sizeof(view->titles[index]),
                     "%s", title == NULL || title[0] == '\0'
                                ? "UNTITLED" : title);
            psp_tabs_domain(
                url, view->domains[index], sizeof(view->domains[index]));
        }
    }
    psp_ui_set_tabs(ui, view);
}

void psp_tabs_capture_thumbnail(
    PspUiTabsView *view, size_t index, const uint16_t *frame,
    int width, int height, int stride)
{
    if (view == NULL || index >= PSP_UI_TAB_LIMIT || frame == NULL
        || width <= 0 || height <= 0 || stride < width) return;
    uint16_t *thumbnail = view->thumbnails[index];
    for (int y = 0; y < PSP_UI_TAB_THUMBNAIL_HEIGHT; y++) {
        int source_y = y * height / PSP_UI_TAB_THUMBNAIL_HEIGHT;
        for (int x = 0; x < PSP_UI_TAB_THUMBNAIL_WIDTH; x++) {
            int source_x = x * width / PSP_UI_TAB_THUMBNAIL_WIDTH;
            thumbnail[(size_t) y * PSP_UI_TAB_THUMBNAIL_WIDTH
                      + (size_t) x] =
                frame[(size_t) source_y * (size_t) stride
                      + (size_t) source_x];
        }
    }
    view->thumbnail_valid_mask |= (uint8_t) (1u << index);
}

void psp_tabs_invalidate_thumbnail(
    PspUiTabsView *view, size_t index)
{
    if (view == NULL || index >= PSP_UI_TAB_LIMIT) return;
    view->thumbnail_valid_mask &= (uint8_t) ~(1u << index);
}


/*
 * Frontend backing for the native chrome surfaces.
 *
 * The UI layer holds only presentation strings; every row here also records
 * where it came from, so activating one resolves against live profile, tab,
 * and library state instead of a URL copied at refresh time. Nothing in this
 * file allocates, and none of it runs per frame: the views are rebuilt only
 * when the data behind them changes.
 */




static const struct {
    const char *label;
    const char *detail;
    const char *url;
} psp_home_builtin[] = {
    {"YOUTUBE", "Browse and play video", "https://m.youtube.com/"},
    {"WIKIPEDIA", "Articles and search", "https://en.wikipedia.org/"}
};

#define PSP_HOME_BUILTIN_COUNT \
    (sizeof(psp_home_builtin) / sizeof(psp_home_builtin[0]))

_Static_assert(BROWSER_PROFILE_HOME_LIMIT == PSP_UI_HOME_TILE_LIMIT,
               "All pinned bookmarks must fit on Home");

static void psp_home_set_row(
    PspHomeSurface *surface, size_t row, PspHomeTargetKind kind,
    size_t target)
{
    if (surface == NULL || row >= PSP_HOME_ROW_LIMIT) return;
    surface->kind[row] = (uint8_t) kind;
    surface->index[row] = (uint8_t) target;
}

static bool psp_home_local_url(const char *url)
{
    return url == NULL || url[0] == '\0'
        || psp_local_route_classify(url).kind != PSP_LOCAL_ROUTE_WEB;
}

/*
 * Rebuild both halves of HOME. Prefer user-ordered pins, then recent
 * bookmarks, then the two built-in cards. There is deliberately no
 * SEARCH tile: Start already opens the omnibox and the hint line says so, so
 * a tile would spend one of six slots on an affordance the surface already
 * advertises. CONTINUE mirrors the open tabs, skipping chrome pages, which
 * are not documents a user asked for.
 */
void psp_home_sync_ui(
    PspUiState *ui, PspHomeSurface *surface, const TilefinchSettings *profile,
    const TilefinchView *tabs, bool engine_ready)
{
    if (ui == NULL || surface == NULL) return;
    /* A supervised HOME draws this view from the callback thread; the
       rebuild reads only memory, so all of it runs under the fence. */
    bool held = psp_presentation_fence_acquire();
    memset(surface, 0, sizeof(*surface));
    surface->view.engine_ready = engine_ready;

    size_t bookmarks = profile == NULL
        ? 0u : tilefinch_settings_bookmark_count(profile);
    size_t tile = 0;
    if (bookmarks == 0) {
        for (size_t at = 0;
             at < PSP_HOME_BUILTIN_COUNT && tile < PSP_UI_HOME_TILE_LIMIT;
             at++) {
            snprintf(surface->view.tiles[tile].label,
                     sizeof(surface->view.tiles[tile].label), "%s",
                     psp_home_builtin[at].label);
            snprintf(surface->view.tiles[tile].detail,
                     sizeof(surface->view.tiles[tile].detail), "%s",
                     psp_home_builtin[at].detail);
            psp_home_set_row(surface, tile, PSP_HOME_TARGET_BUILTIN, at);
            tile++;
        }
    } else {
        uint8_t order[BROWSER_PROFILE_BOOKMARK_LIMIT];
        size_t visible = tilefinch_settings_home_order(profile, order);
        for (size_t i = 0; i < visible && tile < PSP_UI_HOME_TILE_LIMIT; i++) {
            size_t at = order[i];
            const TilefinchSettingsPage *page =
                tilefinch_settings_bookmark(profile, at);
            if (page == NULL || page->url[0] == '\0') continue;
            char domain[PSP_UI_HOME_DETAIL_CAPACITY];
            psp_tabs_domain(page->url, domain, sizeof(domain));
            snprintf(surface->view.tiles[tile].label,
                     sizeof(surface->view.tiles[tile].label), "%.*s",
                     (int) sizeof(surface->view.tiles[tile].label) - 1,
                     page->title[0] == '\0' ? domain : page->title);
            snprintf(surface->view.tiles[tile].detail,
                     sizeof(surface->view.tiles[tile].detail), "%s", domain);
            surface->view.tiles[tile].detail_is_host = true;
            psp_home_set_row(surface, tile, PSP_HOME_TARGET_BOOKMARK, at);
            tile++;
        }
    }
    surface->view.tile_count = (uint8_t) tile;

    size_t entries = 0;
    size_t tab_count = tilefinch_view_tab_list(tabs).count;
    for (size_t at = 0;
         at < tab_count && entries < PSP_UI_HOME_CONTINUE_LIMIT; at++) {
        TilefinchTabInfo row = tilefinch_view_tab_info(tabs, at);
        const char *url = row.url;
        if (psp_home_local_url(url)) continue;
        const char *title = row.label;
        char domain[PSP_UI_HOME_DETAIL_CAPACITY];
        psp_tabs_domain(url, domain, sizeof(domain));
        snprintf(surface->view.continues[entries].label,
                 sizeof(surface->view.continues[entries].label), "%.*s",
                 (int) sizeof(surface->view.continues[entries].label) - 1,
                 title == NULL || title[0] == '\0' ? domain : title);
        snprintf(surface->view.continues[entries].detail,
                 sizeof(surface->view.continues[entries].detail), "%s",
                 domain);
        surface->view.continues[entries].detail_is_host = true;
        psp_home_set_row(
            surface, PSP_UI_HOME_TILE_LIMIT + entries,
            PSP_HOME_TARGET_TAB, at);
        entries++;
    }
    surface->view.continue_count = (uint8_t) entries;
    psp_ui_set_home(ui, &surface->view);
    psp_presentation_fence_release(held);
}

/*
 * Show native HOME, refreshed against live profile and tab state.
 *
 * Every arrival at HOME from a navigation does the same three things in the
 * same order, and getting one of them wrong is invisible until a stale tile
 * or an out-of-date tab strip shows up on screen. Naming the sequence once
 * is what lets psp_route_native_home below be a one-liner at seven call
 * sites.
 *
 * Deliberately not included: evicting the voice model. Only the submit arm
 * does that, because only there is HOME reached from a path that may have
 * just run the on-screen keyboard; the other arrivals keep the model
 * resident exactly as they did before.
 */
void psp_show_native_home(PspApp *app)
{
    if (app == NULL) return;
    if (app->browser != NULL && app->browser->view != NULL
        && tilefinch_view_in_portal(app->browser->view)) {
        tilefinch_view_end_portal(app->browser->view);
    }
    app->process->presentation.ui.captive_portal_active = false;
    psp_home_sync_ui(&app->process->presentation.ui, &app->process->presentation.home_surface, app->browser->profile, app->browser->view, true);
    psp_ui_show_home(&app->process->presentation.ui);
    psp_tabs_sync_ui(&app->process->presentation.ui, app->browser->view, &app->process->presentation.tab_view);
}

/*
 * The single gate between "a navigation names the built-in start page" and
 * "the native HOME surface is showing".
 *
 * The engine's start-page generator is gone, so psp_begin_page_load() on
 * that URL resolves a host nothing serves and lands the user on an error
 * page. Seven sites can hand it one: a submitted form or link, history
 * back/forward, reload, a tab open/switch/close destination, a typed
 * address, a bookmark or history row, and the network gate. Two of them
 * used to classify nothing and loaded the URL. Pairing the test with the
 * routing here means an eighth site gets both by calling one function
 * instead of by remembering a rule.
 *
 * Returns true when the surface is now showing, in which case the caller
 * must not start a page load.
 */
void psp_open_native_collections(
    PspApp *app, PspUiCollectionSection section, bool reopen)
{
    if (app == NULL) return;
    PspUiState *ui = &app->process->presentation.ui;
    if (section == PSP_UI_COLLECTION_OFFLINE)
        (void) offline_library_load(app->browser->offline_store.library);
    if (reopen || ui->screen != PSP_UI_SCREEN_COLLECTIONS)
        psp_ui_show_collections(ui, section);
    psp_collections_sync_ui(
        ui, &app->process->presentation.collections_surface,
        app->browser->profile, &app->browser->offline_store, section);
}

bool psp_route_native_home(PspApp *app, const char *url)
{
    if (app == NULL
        || psp_local_route_classify(url).kind != PSP_LOCAL_ROUTE_NATIVE_HOME)
        return false;
    psp_show_native_home(app);
    return true;
}

/*
 * Rows are indexed tiles-then-CONTINUE, but the parallel target arrays are
 * indexed by slot so a short tile list does not shift the CONTINUE targets.
 */
static size_t psp_home_target_slot(
    const PspHomeSurface *surface, size_t row)
{
    if (surface == NULL) return PSP_HOME_ROW_LIMIT;
    size_t tiles = surface->view.tile_count;
    if (row < tiles) return row;
    size_t entry = row - tiles;
    if (entry >= surface->view.continue_count) return PSP_HOME_ROW_LIMIT;
    return PSP_UI_HOME_TILE_LIMIT + entry;
}

PspHomeTargetKind psp_home_target_kind(
    const PspHomeSurface *surface, size_t row, size_t *target)
{
    size_t slot = psp_home_target_slot(surface, row);
    if (slot >= PSP_HOME_ROW_LIMIT) return PSP_HOME_TARGET_NONE;
    if (target != NULL) *target = surface->index[slot];
    return (PspHomeTargetKind) surface->kind[slot];
}

/*
 * COLLECTIONS. Row strings are borrowed straight from the profile and the
 * offline index, so the surface always shows what those actually hold; only
 * the trailing detail is formatted, and it is formatted into the row.
 */

static const char *psp_collections_offline_state(OfflineItemState state)
{
    switch (state) {
        case OFFLINE_ITEM_QUEUED: return "QUEUED";
        case OFFLINE_ITEM_DOWNLOADING: return "SAVING";
        case OFFLINE_ITEM_PAUSED: return "PAUSED";
        case OFFLINE_ITEM_FAILED: return "FAILED";
        case OFFLINE_ITEM_READY:
        default: return "";
    }
}

void psp_collections_sync_ui(
    PspUiState *ui, PspCollectionsSurface *surface,
    const TilefinchSettings *profile, PspOfflineStore *offline_store,
    PspUiCollectionSection section)
{
    if (ui == NULL || surface == NULL) return;
    /* A supervised Library screen draws this view from the callback thread,
       so the rebuild runs under the fence. Its only I/O (an icon read, an
       older build's fingerprint probe) comes first, outside it. */
    const unsigned char *icons[OFFLINE_LIBRARY_ITEM_LIMIT] = {0};
    uint32_t stale = 0;
    for (size_t at = 0; section == PSP_UI_COLLECTION_SAVED
             && offline_store != NULL && offline_store->library != NULL
             && at < offline_store->library->count;
         at++) {
        const OfflineLibraryItem *item = &offline_store->library->items[at];
        if (item->type != OFFLINE_ITEM_WEB_APP) continue;
        icons[at] = psp_offline_store_app_icon(offline_store, item->id);
        if (offline_library_app_needs_recompile(
                offline_store->library, item->id, NULL))
            stale |= UINT32_C(1) << at;
    }
    bool held = psp_presentation_fence_acquire();
    uint32_t armed_id = ui->collections_section == (unsigned) section
        ? psp_ui_collections_armed_offline_id(ui) : 0;
    memset(surface, 0, sizeof(*surface));
    surface->view.section = (uint8_t) section;
    size_t rows = 0;
    if (section == PSP_UI_COLLECTION_SAVED
        || section == PSP_UI_COLLECTION_DOWNLOADS) {
        bool is_downloads = section == PSP_UI_COLLECTION_DOWNLOADS;
        surface->view.empty_message = is_downloads
            ? "NO DOWNLOADS YET" : "NOTHING SAVED YET";
        const OfflineLibrary *library = offline_store == NULL
            ? NULL : offline_store->library;
        size_t count = library == NULL ? 0u : library->count;
        for (size_t at = 0;
             at < count && rows < PSP_UI_COLLECTIONS_ROW_LIMIT; at++) {
            const OfflineLibraryItem *item = &library->items[at];
            if (is_downloads != (item->type == OFFLINE_ITEM_YOUTUBE
                                || item->type == OFFLINE_ITEM_FILE)) continue;
            surface->view.rows[rows].title = item->title;
            surface->view.rows[rows].detail = item->source_url;
            surface->view.rows[rows].is_file = item->type == OFFLINE_ITEM_FILE;
            if (item->type == OFFLINE_ITEM_FILE)
                surface->view.rows[rows].detail = tilefinch_ui_text("Memory Stick file");
            surface->view.rows[rows].icon_rgba = icons[at];
            surface->view.rows[rows].is_web_app =
                item->type == OFFLINE_ITEM_WEB_APP;
            if (item->type == OFFLINE_ITEM_WEB_APP) {
                surface->view.rows[rows].app_theme_valid =
                    item->app_theme_color_valid;
                surface->view.rows[rows].app_theme_rgb565 =
                    tilefinch_rgb565_pack_u8(
                        (item->app_theme_color >> 16) & 0xffu,
                        (item->app_theme_color >> 8) & 0xffu,
                        item->app_theme_color & 0xffu);
                snprintf(surface->download_detail[rows],
                         sizeof(surface->download_detail[rows]),
                         "%s  |  %s",
                         tilefinch_web_app_display_mode_name(
                             (TilefinchWebAppDisplayMode)
                                 item->app_display_mode),
                         item->source_url);
                surface->view.rows[rows].detail =
                    surface->download_detail[rows];
            }
            surface->view.rows[rows].deletable = true;
            surface->view.rows[rows].offline_id = item->id;
            surface->view.rows[rows].offline_state = (uint8_t) item->state;
            const char *state = psp_collections_offline_state(item->state);
            if (item->state == OFFLINE_ITEM_DOWNLOADING) {
                TilefinchDownloadProgress snapshot = {0};
                (void)tilefinch_view_download_progress(offline_store->view, item->id, &snapshot);
                psp_ui_collection_download_progress(&surface->view.rows[rows],
                    snapshot.downloaded_bytes, snapshot.total_bytes);
                if (snapshot.bytes_per_second != 0
                    && snapshot.available_bytes != 0) {
                    char speed[24], free_mb[24];
                    snprintf(speed, sizeof(speed), "%lu KB/s",
                             (unsigned long)
                                 (snapshot.bytes_per_second / 1024u));
                    snprintf(free_mb, sizeof(free_mb), "%llu",
                             (unsigned long long)
                                 (snapshot.available_bytes / UINT64_C(1048576)));
                    const char *pieces[] = {
                        speed, "  |  ", free_mb, " ",
                        tilefinch_ui_text("MB free")};
                    psp_ui_join_reading_order(
                        surface->download_detail[rows],
                        sizeof(surface->download_detail[rows]), pieces, 5u);
                    surface->view.rows[rows].detail =
                        surface->download_detail[rows];
                } else {
                    surface->view.rows[rows].detail = snapshot.downloaded_bytes
                        ? tilefinch_ui_text("Downloading")
                        : tilefinch_ui_text("Preparing resumable download");
                }
            } else if ((item->state == OFFLINE_ITEM_PAUSED
                        || item->state == OFFLINE_ITEM_FAILED)
                       && item->failure_reason[0] != '\0') {
                surface->view.rows[rows].detail = item->failure_reason;
                snprintf(surface->view.rows[rows].trailing,
                         sizeof(surface->view.rows[rows].trailing), "%s",
                         state);
            } else if (state[0] != '\0') {
                snprintf(surface->view.rows[rows].trailing,
                         sizeof(surface->view.rows[rows].trailing), "%s",
                         state);
            } else if (((stale >> at) & 1u) != 0) {
                /* Bytecode from an older engine: checked before the fence
                   (an older build's entry needs one header probe). */
                surface->view.rows[rows].needs_recompile = true;
                snprintf(surface->view.rows[rows].trailing,
                         sizeof(surface->view.rows[rows].trailing),
                         "RECOMPILE");
                snprintf(surface->download_detail[rows],
                         sizeof(surface->download_detail[rows]),
                         "Needs recompile for this browser  |  %s",
                         item->source_url);
                surface->view.rows[rows].detail =
                    surface->download_detail[rows];
            } else {
                psp_ui_collection_format_bytes(
                    &surface->view.rows[rows],
                    item->content_bytes + item->audio_bytes);
            }
            rows++;
        }
        if (is_downloads && offline_store != NULL && offline_store->game_directory != NULL
            && rows < PSP_UI_COLLECTIONS_ROW_LIMIT) {
            /* Titles are drawn as page text, which puts them in display
               order itself: the catalog's own display copy would be
               turned around a second time. */
            surface->view.rows[rows].title = tilefinch_ui_logical_text("Installed homebrew");
            surface->view.rows[rows].detail = tilefinch_ui_text("Manage apps installed by Tilefinch");
            surface->view.rows[rows].offline_state = UINT8_MAX; /* Navigation, not a transfer. */
            rows++;
        }
    } else if (section == PSP_UI_COLLECTION_BOOKMARKS) {
        psp_bookmarks_start(&surface->bookmarks, profile, ui, &surface->view);
        psp_presentation_fence_release(held);
        return;
    } else if (section == PSP_UI_COLLECTION_HISTORY) {
        surface->view.empty_message = "NO HISTORY YET";
        size_t count = profile == NULL
            ? 0u : tilefinch_settings_history_count(profile);
        for (size_t at = 0;
             at < count && rows < PSP_UI_COLLECTIONS_ROW_LIMIT; at++) {
            const TilefinchSettingsPage *page =
                tilefinch_settings_history(profile, at);
            if (page == NULL || page->url[0] == '\0') continue;
            surface->view.rows[rows].title =
                page->title[0] == '\0' ? page->url : page->title;
            surface->view.rows[rows].detail = page->url;
            surface->view.rows[rows].deletable = true;
            if (page->visits > 1u)
                snprintf(surface->view.rows[rows].trailing,
                         sizeof(surface->view.rows[rows].trailing),
                         "%u VISITS", (unsigned) page->visits);
            rows++;
        }
    } else {
        /* Screenshot enumeration remains in the existing lazy local page,
           avoiding a directory scan whenever the Library strip is opened.
           The native section is a stable one-row route into that page. */
        surface->view.empty_message = "NO SCREENSHOT LIST AVAILABLE";
        surface->view.rows[0].title = "Open screenshot list";
        surface->view.rows[0].detail =
            "https://tilefinch.local/screenshots";
        surface->view.rows[0].deletable = false;
        rows = 1u;
    }
    surface->view.count = (uint16_t) rows;
    psp_ui_refresh_collections(ui, &surface->view, armed_id);
    psp_presentation_fence_release(held);
}

const char *psp_collections_row_url(
    const PspCollectionsSurface *surface, size_t row)
{
    if (surface == NULL || row >= surface->view.count) return NULL;
    return surface->view.rows[row].detail;
}

/* Actions outside the Library leave the current section selected. */
PspUiCollectionSection psp_collections_action_section(
    PspUiAction action, PspUiCollectionSection current)
{
    switch (action) {
        case PSP_UI_ACTION_SHOW_BOOKMARKS: return PSP_UI_COLLECTION_BOOKMARKS;
        case PSP_UI_ACTION_SHOW_HISTORY: return PSP_UI_COLLECTION_HISTORY;
        case PSP_UI_ACTION_SHOW_DOWNLOADS:
            return PSP_UI_COLLECTION_DOWNLOADS;
        case PSP_UI_ACTION_SHOW_SCREENSHOTS:
            return PSP_UI_COLLECTION_SCREENSHOTS;
        case PSP_UI_ACTION_SHOW_OFFLINE: return PSP_UI_COLLECTION_OFFLINE;
        default: return current;
    }
}

/* Resolves a tile to a live URL, or NULL when the row is not a navigation. */
const char *psp_home_target_url(
    const PspHomeSurface *surface, size_t row,
    const TilefinchSettings *profile)
{
    size_t target = 0;
    switch (psp_home_target_kind(surface, row, &target)) {
        case PSP_HOME_TARGET_BUILTIN:
            return target < PSP_HOME_BUILTIN_COUNT
                ? psp_home_builtin[target].url : NULL;
        case PSP_HOME_TARGET_BOOKMARK: {
            const TilefinchSettingsPage *page =
                tilefinch_settings_bookmark(profile, target);
            return page == NULL || page->url[0] == '\0' ? NULL : page->url;
        }
        case PSP_HOME_TARGET_SEARCH:
        case PSP_HOME_TARGET_TAB:
        case PSP_HOME_TARGET_NONE:
        default:
            return NULL;
    }
}

/* Opens the selected COLLECTIONS row (bookmark, history entry, saved page, download or offline app). */
__attribute__((noinline))
void psp_app_collection_activate(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent, const uint16_t *engine_frame)
{
    TilefinchSettings *profile = app->browser->profile;
    TilefinchView *tabs = app->browser->view;
    /* The pre-dispatch present has now published the pressed row.
       Clear that transient bit in this cold receiver before package
       I/O; a failed open must return to an ordinary selected row. */
    app->process->presentation.ui.collections_delete_confirmation = 0;
    if (app->process->presentation.ui.collections_section
            == PSP_UI_COLLECTION_SCREENSHOTS) {
        psp_text_input_before_navigation(&app->process->text_input);
        psp_leave_reader_for_navigation(
            app->browser->view, &app->process->presentation.ui, profile,
            "https://tilefinch.local/screenshots");
        bool opened = psp_open_screenshot_list(
            app->browser, app->process->install_paths.data_dir, true);
        if (opened)
            psp_ui_leave_native_surface(
                &app->process->presentation.ui);
        (void) psp_engine_views_refresh(app->views, app->browser->view);
        psp_sync_ui(&app->process->presentation.ui, app->browser->view, profile);
        if (opened && tilefinch_view_tab_list(tabs).count)
            (void) tilefinch_view_capture_tab(app->browser->view);
        psp_tabs_sync_ui(
            &app->process->presentation.ui, tabs,
            &app->process->presentation.tab_view);
        frame->page_dirty = opened || frame->page_dirty;
        psp_ui_show_status(
            &app->process->presentation.ui,
            opened ? "SCREENSHOTS" : "SCREENSHOTS UNAVAILABLE",
            180);
        return;
    }
    const char *destination = psp_collections_row_url(
        &app->process->presentation.collections_surface, intent->list_index);
    if (destination == NULL) {
        psp_ui_show_status(&app->process->presentation.ui, "NOTHING TO OPEN", 120);
        return;
    }
    if (app->process->presentation.ui.collections_section
            == PSP_UI_COLLECTION_SAVED
        || app->process->presentation.ui.collections_section
            == PSP_UI_COLLECTION_DOWNLOADS) {
        uint32_t selected_id =
            app->process->presentation.collections_surface.view.rows[
                intent->list_index].offline_id;
        const OfflineLibraryItem *selected_item =
            offline_library_find(
                app->browser->offline_store.library, selected_id);
        if (app->process->presentation.ui.collections_section
                == PSP_UI_COLLECTION_DOWNLOADS
            && selected_item != NULL
            && selected_item->state != OFFLINE_ITEM_READY) {
            TilefinchView *view = app->browser->view;
            bool active = tilefinch_view_active_download(view) == selected_id;
            bool changed = active ? tilefinch_view_pause_download(view, selected_id)
                                  : tilefinch_view_start_download(view, selected_id);
            psp_collections_sync_ui(
                &app->process->presentation.ui,
                &app->process->presentation.collections_surface,
                profile, &app->browser->offline_store,
                PSP_UI_COLLECTION_DOWNLOADS);
            psp_ui_show_status(
                &app->process->presentation.ui,
                changed ? (active ? "DOWNLOAD PAUSED"
                                  : "DOWNLOAD RESUMED")
                        : "DOWNLOAD STATE DID NOT CHANGE",
                180);
            return;
        }
        /* Open in place so Circle goes back to the selected Library row.
           Other files keep the ordinary details page. */
        if (selected_item && selected_item->type == OFFLINE_ITEM_FILE
            && selected_item->state == OFFLINE_ITEM_READY) {
            char path[TILEFINCH_DOWNLOAD_PATH];
            if (tilefinch_view_download_path(app->browser->view,
                    selected_id, path, sizeof(path))
                && psp_image_download_candidate(path)
                && psp_app_image_file(app, path)) {
                frame->page_dirty = true;
                return;
            }
        }
        /* Bytecode from an older engine: offer to recompile it
           (with Open anyway) rather than a silent slow start. */
        if (selected_item != NULL
            && selected_item->type == OFFLINE_ITEM_WEB_APP
            && psp_offline_store_offer_recompile(
                   &app->browser->offline_store, selected_id)) {
            psp_ui_show_offline_app_offer(
                &app->process->presentation.ui,
                psp_offline_store_app_preview(
                    &app->browser->offline_store));
            return;
        }
        char offline_url[TILEFINCH_URL_CAPACITY];
        bool fullscreen_offline_app = selected_item != NULL
            && selected_item->type == OFFLINE_ITEM_WEB_APP
            && selected_item->app_display_mode
               == TILEFINCH_WEB_APP_DISPLAY_FULLSCREEN;
        snprintf(
            offline_url, sizeof(offline_url),
            "https://tilefinch.local/offline/%s?id=%u",
            selected_item != NULL
                    && selected_item->type == OFFLINE_ITEM_YOUTUBE
                ? "video"
                : selected_item != NULL
                      && selected_item->type == OFFLINE_ITEM_WEB_APP
                    ? "app" : selected_item != NULL
                        && selected_item->type == OFFLINE_ITEM_FILE ? "file" : "article",
            (unsigned) selected_id);
        if (selected_id == 0)
            snprintf(offline_url, sizeof(offline_url), "https://tilefinch.local/offline/homebrew");
        psp_text_input_before_navigation(&app->process->text_input);
        psp_ui_leave_native_surface(&app->process->presentation.ui);
        psp_leave_reader_for_navigation(
            app->browser->view, &app->process->presentation.ui, profile, offline_url);
        PspOfflineRouteResult offline_result =
            psp_offline_store_handle_url(
                &app->browser->offline_store, profile,
                offline_url, NULL,
                true);
        (void) psp_engine_views_refresh(app->views, app->browser->view);
        psp_sync_ui(&app->process->presentation.ui, app->browser->view, profile);
        bool offline_opened =
            offline_result == PSP_OFFLINE_ROUTE_PAGE;
#ifdef TILEFINCH_PSP_LIVE_NETWORK
        if (offline_opened) {
            /* Native Home speculatively owns a BOOT request so the
               first online navigation can reuse association work.
               An offline item must not inherit that work or let the
               warmup monopolize the idle lane needed by its local
               dynamic scripts. Releasing only BOOT preserves any
               explicit navigation or multiplayer owner. */
            psp_network_lifecycle_request(
                app->network_lifecycle, PSP_NETWORK_REQUEST_BOOT,
                false, (int) app->process->config.network_profile,
                app->network, PSP_NETWORK_SUPERVISOR_STATE_COUNT,
                "offline-open");
        }
#endif
        if (offline_opened && tilefinch_view_tab_list(tabs).count)
            (void) tilefinch_view_capture_tab(app->browser->view);
        psp_tabs_sync_ui(&app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
        frame->page_dirty = offline_opened || frame->page_dirty;
        if (offline_opened) {
            /* OPENING OFFLINE LIBRARY belongs to the native surface.
               Once its selected page is committed, carrying that
               toast over the app's menu obscures the user's next
               interaction and makes a completed handoff look busy. */
            app->process->presentation.ui.status[0] = '\0';
            app->process->presentation.ui.toast_frames = 0u;
            app->process->presentation.ui.toast_entry_frames = 0u;
            /* A fullscreen installed app was selected from trusted
               native Library chrome, so honor its captured manifest
               presentation immediately. This only retracts browser
               chrome: Triangle remains available, while page input
               capture and DOM fullscreen still require activation. */
            if (fullscreen_offline_app) {
                app->process->presentation.ui.chrome_visible = false;
                app->process->presentation.ui.cursor_visible = false;
            }
        } else
            psp_ui_show_collections(
                &app->process->presentation.ui, (PspUiCollectionSection)
                         app->process->presentation.ui.collections_section);
        /* A successful Saved launch is its own acknowledgement: the
           selected page replaces Collections immediately.  Do not
           cover the game's first useful frame with a generic type
           label.  Failures retain the store's actionable detail. */
        if (!offline_opened)
            psp_ui_show_status(
                &app->process->presentation.ui,
                psp_offline_store_status(
                    &app->browser->offline_store),
                180);
        return;
    }
    char destination_copy[TILEFINCH_URL_CAPACITY];
    snprintf(destination_copy, sizeof(destination_copy),
             "%s", destination);
    /* A bookmark or history row saved before the start page became
       native chrome still holds its URL. Route it to the surface
       instead of fetching a host that no longer answers. The copy
       is made first because showing HOME rebuilds the surfaces the
       row pointer came from. */
    if (psp_route_native_home(app, destination_copy)) return;
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    if (!psp_action_network_ready(
            app, "GET", destination_copy, engine_frame))
        return;
#endif
    psp_ui_leave_native_surface(&app->process->presentation.ui);
    if (psp_begin_page_load(
            app->browser, &app->process->presentation.ui, profile, engine_frame, &app->process->text_input,
            destination_copy, true, PSP_NAVIGATION_DOCUMENT_BYTES, PSP_NAVIGATION_TIMEOUT_MS)) {
        app->interactive->navigation_job_started_us =
            (uint64_t) sceKernelGetSystemTimeWide();
    } else {
        psp_ui_show_collections(
            &app->process->presentation.ui, (PspUiCollectionSection)
                     app->process->presentation.ui.collections_section);
    }
}

/* Opens, switches to or closes a tab and lands on its destination. */
__attribute__((noinline))
void psp_app_tab_request(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent,
    const uint16_t *engine_frame, const char *new_tab_url)
{
    TilefinchSettings *profile = app->browser->profile;
    TilefinchView *tabs = app->browser->view;
    const char *tab_hibernation_path = app->process->storage.tab_hibernation;
    if (tilefinch_view_in_portal(app->browser->view)) {
        psp_ui_show_status(
            &app->process->presentation.ui,
            "FINISH OR CANCEL WI-FI SIGN-IN FIRST", 180);
        return;
    }
    if (new_tab_url != NULL && !psp_link_supported(new_tab_url)) {
        psp_ui_show_status(&app->process->presentation.ui, "TAB COULD NOT OPEN", 180);
        return;
    }
    const char *homepage_url = new_tab_url != NULL ? new_tab_url
        : tilefinch_settings_custom_homepage_enabled(profile)
        ? BROWSER_PROFILE_HOMEPAGE_URL
        : TILEFINCH_HOMEPAGE_URL;
    char destination[TILEFINCH_URL_CAPACITY] = {0};
    unsigned before_draft = psp_draft_stays();
    TilefinchTabRequest result = psp_tabs_request(
        tabs,
        psp_tabs_document_visible(&app->process->presentation.ui),
        intent->action,
        intent->tab_index, homepage_url,
        tab_hibernation_path, destination);
    if (result == TILEFINCH_TAB_COMPLETE && intent->action == PSP_UI_ACTION_CLOSE_TAB)
        psp_tabs_remove_thumbnail(&app->process->presentation.tab_view, intent->tab_index);
    if (result == TILEFINCH_TAB_LOAD && intent->action == PSP_UI_ACTION_NEW_TAB)
        psp_tabs_invalidate_thumbnail(&app->process->presentation.tab_view,
                                      tilefinch_view_tab_list(tabs).selected);
    if (result == TILEFINCH_TAB_CAPTURE_FAILED) {
        psp_ui_show_status(&app->process->presentation.ui,
                           psp_draft_stays() != before_draft ? "CANCELLED" : "TAB COULD NOT OPEN", 240);
    } else if (result == TILEFINCH_TAB_HIBERNATION_FAILED) {
        psp_tabs_sync_ui(&app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
        psp_ui_show_status(
            &app->process->presentation.ui, "HIBERNATED TAB COULD NOT OPEN", 240);
    } else if (result == TILEFINCH_TAB_REFUSED
               || result == TILEFINCH_TAB_BUSY) {
        psp_ui_show_status(
            &app->process->presentation.ui,
            psp_tabs_refusal_status(result, tilefinch_view_tab_list(tabs).count, intent->action), 180);
    } else if (result == TILEFINCH_TAB_COMPLETE) {
        psp_tabs_sync_ui(&app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
        psp_ui_show_status(
            &app->process->presentation.ui,
            intent->action == PSP_UI_ACTION_CLOSE_TAB
                ? "TAB CLOSED" : "TAB ALREADY OPEN",
            120);
    } else {
        PspLocalRoute tab_route = psp_local_route_classify(destination);
        PspLocalOpen tab_open = psp_local_route_open(
            &tab_route, PSP_ROUTE_ORIGIN_TAB);
        /* COLLECTIONS answers a legacy address or the /offline
           root; the classifier names the section for both. */
        PspUiCollectionSection legacy_section = tab_route.section;
        if (tab_open == PSP_LOCAL_OPEN_NATIVE_HOME) {
            bool opened = tilefinch_view_commit_native_tab(
                tabs, TILEFINCH_HOMEPAGE_URL, "Home",
                tilefinch_settings_tab_hibernation_enabled(profile),
                tab_hibernation_path);
            /* The tab transition has to settle first, so this arm
               shows HOME only on success and syncs the strip either
               way; psp_show_native_home covers the success half. */
            if (opened) {
                if (intent->action == PSP_UI_ACTION_CLOSE_TAB)
                    psp_tabs_remove_thumbnail(&app->process->presentation.tab_view, intent->tab_index);
                psp_show_native_home(app);
            }
            else psp_tabs_sync_ui(&app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
            psp_ui_show_status(
                &app->process->presentation.ui, opened ? "HOME" : "TAB COULD NOT OPEN",
                120);
        } else if (tab_open == PSP_LOCAL_OPEN_COLLECTIONS) {
            /* A restored tab still pointing at a pre-upgrade
               collections URL opens the native surface, not
               the retired HTML generator. Settle the tab
               transition as a non-load and show COLLECTIONS
               on the section with its rows synced, the same
               show/sync pair the menu's SHOW_* actions use. */
            (void)tilefinch_view_finish_tabs(tabs, TILEFINCH_NAV_CANCELLED, false, NULL);
            psp_open_native_collections(app, legacy_section, false);
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            psp_tabs_sync_ui(&app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
        } else if (tab_open == PSP_LOCAL_OPEN_PROFILE_PAGE
                   || tab_open == PSP_LOCAL_OPEN_SCREENSHOTS
                   || tab_open == PSP_LOCAL_OPEN_OFFLINE) {
            psp_text_input_before_navigation(&app->process->text_input);
            bool opened;
            if (tab_open == PSP_LOCAL_OPEN_PROFILE_PAGE) {
                opened = psp_profile_open_page(
                    app->browser, &app->process->presentation.ui, profile, tab_route.profile_page);
            } else if (tab_open == PSP_LOCAL_OPEN_SCREENSHOTS) {
                opened = psp_open_screenshot_list(
                    app->browser, app->process->install_paths.data_dir, false);
            } else {
                psp_leave_reader_for_navigation(
                    app->browser->view, &app->process->presentation.ui, profile, destination);
                opened = psp_offline_store_handle_url(
                    &app->browser->offline_store, profile, destination, NULL, false)
                    == PSP_OFFLINE_ROUTE_PAGE;
            }
            if (opened) psp_ui_leave_native_surface(&app->process->presentation.ui);
            TilefinchTabCompletion completion = tilefinch_view_finish_tabs(
                tabs, opened ? TILEFINCH_NAV_SUCCEEDED : TILEFINCH_NAV_FAILED,
                tilefinch_settings_tab_hibernation_enabled(profile), tab_hibernation_path);
            psp_tabs_remove_thumbnail(&app->process->presentation.tab_view, completion.closed_index);
            (void) psp_engine_views_refresh(app->views, app->browser->view);
            psp_sync_ui(&app->process->presentation.ui, app->browser->view, profile);
            frame->page_dirty = opened || frame->page_dirty;
            psp_tabs_sync_ui(&app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
            psp_ui_show_status(&app->process->presentation.ui,
                !opened ? "TAB COULD NOT OPEN" : completion.restored
                    ? "TAB READY" : "PAGE READY - TAB STATE LIMITED", 180);
        } else {
#ifdef TILEFINCH_PSP_LIVE_NETWORK
            if (strcmp(app->process->config.trace, "none") == 0
                && !psp_ensure_network_for_navigation(
                       app->network, app->network_lifecycle,
                       (int) app->process->config.network_profile,
                       "GET", destination, true,
                       engine_frame, &app->process->presentation.ui)) {
                (void)tilefinch_view_finish_tabs(tabs, TILEFINCH_NAV_CANCELLED, false, NULL);
                psp_tabs_sync_ui(
                    &app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
                app->interactive->previous_buttons = psp_ui_buttons(
                    psp_navigation_observed_buttons());
                return;
            }
#endif
            bool started = psp_begin_page_load(
                app->browser, &app->process->presentation.ui, profile, engine_frame, &app->process->text_input,
                destination, false, PSP_NAVIGATION_DOCUMENT_BYTES, PSP_NAVIGATION_TIMEOUT_MS);
            if (started) {
                /* Leave a native incumbent at commit, not on a provisional
                   selection: its backing document may belong to another tab. */
                app->interactive->navigation_job_started_us =
                    (uint64_t) sceKernelGetSystemTimeWide();
            } else {
                (void)tilefinch_view_finish_tabs(tabs, TILEFINCH_NAV_CANCELLED, false, NULL);
                psp_tabs_sync_ui(
                    &app->process->presentation.ui, tabs, &app->process->presentation.tab_view);
            }
        }
    }
}
