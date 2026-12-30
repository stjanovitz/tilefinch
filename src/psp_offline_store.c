#include "tilefinch/psp_offline_store.h"
#include "tilefinch/platform.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define OFFLINE_ROOT "https://tilefinch.local/offline"

static void offline_status(PspOfflineStore *store, const char *text)
{
    if (store == NULL) return;
    snprintf(store->status, sizeof(store->status), "%s",
             text == NULL ? "OFFLINE LIBRARY ERROR" : text);
}

static void offline_unavailable(PspOfflineStore *store)
{
    offline_status(store,
        store != NULL && store->library != NULL && store->library->newer_format
        ? "OFFLINE LIBRARY UNAVAILABLE - UPDATE TILEFINCH"
        : "OFFLINE LIBRARY UNAVAILABLE");
}

static const char offline_homebrew_route[] = OFFLINE_ROOT "/homebrew";
static const char offline_remove_homebrew_prefix[] =
    OFFLINE_ROOT "/remove-homebrew?name=";

static bool offline_route_id(
    const char *url, const char *route, uint32_t *id)
{
    if (url == NULL || route == NULL || id == NULL) return false;
    char prefix[128];
    int written = snprintf(prefix, sizeof(prefix), "%s/%s?id=", OFFLINE_ROOT,
                           route);
    if (written < 0 || (size_t) written >= sizeof(prefix)
        || strncmp(url, prefix, (size_t) written) != 0) return false;
    const unsigned char *at = (const unsigned char *) url + written;
    if (!isdigit(*at)) return false;
    uint32_t parsed = 0;
    while (isdigit(*at)) {
        unsigned digit = *at++ - '0';
        if (parsed > (UINT32_MAX - digit) / 10u) return false;
        parsed = parsed * 10u + digit;
    }
    if (*at != 0 || parsed == 0) return false;
    *id = parsed;
    return true;
}

static bool offline_commit(PspOfflineStore *store, const char *url, char *html,
                           size_t length, bool record_history)
{
    return offline_library_commit(store->view, url, html, length, record_history);
}

static void offline_store_progress(void *context, unsigned done,
                                   unsigned total)
{
    PspOfflineStore *store = context;
    snprintf(store->status, sizeof(store->status),
             "PREPARING %u OF %u SCRIPTS  O STOP", done, total);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    printf("tilefinch-offline-app-progress: status=\"%s\"\n", store->status);
#endif
    if (store->show_progress != NULL)
        store->show_progress(store->show_progress_context, store->status);
}

/* Claim before resetting UI state. A second open must leave an existing
   owner's offers, progress callbacks and teardown link undisturbed. */
bool psp_offline_store_attach(PspOfflineStore *store, TilefinchView *view)
{
    if (!view || !store) return false;
    OfflineLibrary *library = offline_library_attached(view);
    if (!library || library->progress_context) return false;
    memset(store, 0, sizeof(*store));
    store->view = view;
    store->library = library;
    library->progress = offline_store_progress;
    library->progress_context = store;
#ifdef __PSP__
    store->game_directory = !strncmp(library->directory, "ef0:", 4)
        ? "ef0:/PSP/GAME" : "ms0:/PSP/GAME";
#endif
    return true;
}

bool psp_offline_store_init_view(
    PspOfflineStore *store, TilefinchView *view, const char *directory)
{
    if (!store || !tilefinch_view_open_downloads(view, directory)) return false;
    if (psp_offline_store_attach(store, view)) return true;
    (void)tilefinch_view_close_downloads(view);
    return false;
}

/* A supervised UI copy may still show the preview being freed (AU-05). */
static void offline_release_view(const PspOfflineStore *store,
                                 const void *view)
{
    if (store->release_view != NULL) store->release_view(view);
}

const PspUiOfflineAppPreview *psp_offline_store_app_preview(const PspOfflineStore *store)
{
    if (!store) return NULL;
    return store->recompile_preview ? store->recompile_preview
                                    : tilefinch_view_app_preview(store->view);
}

void psp_offline_store_discard_app_preparation(PspOfflineStore *store)
{
    if (!store || !store->library) return;
    const PspUiOfflineAppPreview *preview = psp_offline_store_app_preview(store);
    if (preview) offline_release_view(store, preview);
    budget_free(store->library->budget, store->recompile_preview);
    store->recompile_preview = NULL;
    tilefinch_view_discard_app(store->view);
}

static void offline_fetch_progress(void *user, unsigned done, unsigned total)
{
    PspOfflineStore *store = user;
    snprintf(store->status, sizeof(store->status),
             "DOWNLOADING %u OF %u APP FILES  O STOP", done, total);
    if (store->show_progress) store->show_progress(store->show_progress_context, store->status);
}

bool psp_offline_store_prepare_current_app(PspOfflineStore *store)
{
    if (!store) return false;
    psp_offline_store_discard_app_preparation(store);
    return tilefinch_view_prepare_app(store->view, offline_fetch_progress, store,
                                      store->status, sizeof(store->status));
}

bool psp_offline_store_install_current_app(PspOfflineStore *store)
{
    if (!store || store->recompile_preview) return false;
    const TilefinchAppPreview *preview = tilefinch_view_app_preview(store->view);
    if (preview) offline_release_view(store, preview);
    uint32_t id = tilefinch_view_install_app(store->view, store->status, sizeof(store->status));
    if (id)
        for (size_t at = 0; at < OFFLINE_LIBRARY_ITEM_LIMIT; at++)
            if (store->app_icon_ids[at] == id) store->app_icon_ids[at] = 0;
    return id != 0;
}

const unsigned char *psp_offline_store_app_icon(
    PspOfflineStore *store, uint32_t id)
{
    if (store == NULL || id == 0) return NULL;
    if (store->app_icon_cache == NULL) {
        store->app_icon_cache = budget_calloc_category(
            store->library->budget, BUDGET_CATEGORY_SESSION,
            OFFLINE_LIBRARY_ITEM_LIMIT, OFFLINE_LIBRARY_APP_ICON_LIMIT);
        if (store->app_icon_cache == NULL) return NULL;
    }
    for (size_t at = 0; at < OFFLINE_LIBRARY_ITEM_LIMIT; at++)
        if (store->app_icon_ids[at] == id)
            return store->app_icon_cache
                + at * OFFLINE_LIBRARY_APP_ICON_LIMIT;
    size_t slot = 0;
    while (slot < OFFLINE_LIBRARY_ITEM_LIMIT
           && store->app_icon_ids[slot] != 0) slot++;
    /* All taken: reuse the slot of an app no longer in the Library. A
       listed app's slot may already back a row of the list being built, so
       overwriting it would show this icon on that row too. With one slot
       per item, one such slot exists whenever `id` itself is listed. */
    for (size_t at = 0; slot == OFFLINE_LIBRARY_ITEM_LIMIT
             && at < OFFLINE_LIBRARY_ITEM_LIMIT; at++)
        if (offline_library_find(store->library,
                                 store->app_icon_ids[at]) == NULL)
            slot = at;
    if (slot == OFFLINE_LIBRARY_ITEM_LIMIT) slot = id % OFFLINE_LIBRARY_ITEM_LIMIT;
    unsigned char *pixels = store->app_icon_cache
        + slot * OFFLINE_LIBRARY_APP_ICON_LIMIT;
    /* A short/torn read may have overwritten part of an evicted cache line.
       Retire its old identity before I/O so it can never be returned as a
       valid but corrupted icon after the failed fill. */
    store->app_icon_ids[slot] = 0;
    if (!offline_library_read_web_app_icon(store->library, id, pixels))
        return NULL;
    store->app_icon_ids[slot] = id;
    return pixels;
}

bool psp_offline_store_offer_recompile(PspOfflineStore *store, uint32_t id)
{
    unsigned scripts = 0;
    if (store == NULL) return false;
    if (store->open_anyway_id == id && id != 0) {
        store->open_anyway_id = 0;
        return false;
    }
    const OfflineLibraryItem *item = offline_library_find(store->library, id);
    if (item == NULL || !offline_library_app_needs_recompile(
            store->library, id, &scripts)) return false;
    psp_offline_store_discard_app_preparation(store);
    PspUiOfflineAppPreview *view = budget_calloc_category(
        store->library->budget, BUDGET_CATEGORY_SESSION, 1u,
        sizeof(*view));
    if (view == NULL) return false;
    snprintf(view->name, sizeof(view->name), "%s", item->title);
    view->estimated_bytes =
        item->content_bytes + item->audio_bytes + item->icon_bytes;
    view->captured_resources = (uint16_t) scripts;
    view->theme_color = item->app_theme_color;
    view->theme_alpha = item->app_theme_alpha;
    view->theme_color_valid = item->app_theme_color_valid;
    view->display_mode = item->app_display_mode;
    view->operation = PSP_UI_OFFLINE_APP_RECOMPILE;
    store->recompile_preview = view;
    store->recompile_offer_id = id;
    return true;
}

uint32_t psp_offline_store_take_offer(PspOfflineStore *store,
                                      bool open_anyway)
{
    if (store == NULL) return 0;
    uint32_t id = store->recompile_offer_id;
    store->recompile_offer_id = 0;
    psp_offline_store_discard_app_preparation(store);
    if (open_anyway) store->open_anyway_id = id;
    return id;
}

bool psp_offline_store_recompile_app(PspOfflineStore *store, uint32_t id,
                                     uint32_t *new_id)
{
    if (new_id != NULL) *new_id = 0;
    if (store == NULL) return false;
    char error[160] = {0};
    uint32_t fresh = 0;
    bool recompiled = offline_library_recompile_web_app(
        store->library, id, &fresh, error, sizeof(error));
    if (recompiled)
        for (size_t at = 0; at < OFFLINE_LIBRARY_ITEM_LIMIT; at++)
            if (store->app_icon_ids[at] == id) store->app_icon_ids[at] = 0;
    offline_status(store, recompiled ? "OFFLINE APP RECOMPILED"
                   : (error[0] == '\0' ? "OFFLINE APP COULD NOT BE RECOMPILED"
                                       : error));
    if (new_id != NULL) *new_id = fresh;
    return recompiled;
}

bool psp_offline_store_save_current(PspOfflineStore *store)
{
    return store && tilefinch_view_save_article(store->view, store->status, sizeof(store->status));
}

bool psp_offline_store_offer_file(PspOfflineStore *store, const char *url)
{
    if (!store || !url) return false;
    psp_offline_store_discard_file(store);
    store->file_offer = tilefinch_view_offer_file(store->view, url);
    return store->file_offer != NULL;
}

const PspUiFileDownloadPreview *psp_offline_store_file_preview(const PspOfflineStore *store)
{
    return store ? store->file_offer : NULL;
}

bool psp_offline_store_take_download_offer(PspOfflineStore *store)
{
    if (!store || store->file_offer) return false;
    store->file_offer = tilefinch_view_offer_file(store->view, NULL);
    return store->file_offer != NULL;
}

bool psp_offline_store_open_startup_download(PspOfflineStore *store)
{
    /* The confirmation belongs to the document underneath it. */
    return store && !store->file_offer && tilefinch_view_has_file_offer(store->view)
        && psp_offline_store_open_library(store, true)
        && psp_offline_store_take_download_offer(store);
}

void psp_offline_store_discard_file(PspOfflineStore *store)
{
    if (!store || !store->file_offer) return;
    offline_release_view(store, store->file_offer);
    store->file_offer = NULL;
    tilefinch_view_discard_file(store->view);
}

bool psp_offline_store_accept_file(PspOfflineStore *store)
{
    if (!store || !store->file_offer) return false;
    offline_release_view(store, store->file_offer);
    store->file_offer = NULL;
    char error[128] = {0};
    TilefinchQueueResult result = tilefinch_view_accept_file(store->view, error, sizeof(error));
    if (result == TILEFINCH_QUEUE_REFUSED) {
        offline_status(store, *error ? error : "DOWNLOAD FAILED");
        return false;
    }
    offline_status(store, result == TILEFINCH_QUEUE_STARTED ? "FILE DOWNLOAD STARTED"
        : result == TILEFINCH_QUEUE_WAITING
        ? "FILE ADDED TO DOWNLOAD QUEUE" : "FILE QUEUED - OPEN DOWNLOADS TO RETRY");
    return true;
}

void psp_offline_store_discard_zip(PspOfflineStore *store)
{
    if (store == NULL) return;
    /* Before the destroy, whose cleanup touches the Memory Stick. */
    if (store->zip_install != NULL)
        offline_release_view(store, zip_install_preview(store->zip_install));
    zip_install_destroy(store->zip_install);
    store->zip_install = NULL;
}

bool psp_offline_store_install_prepared_zip(PspOfflineStore *store)
{
    if (store == NULL || store->zip_install == NULL) return false;
    bool removing = zip_install_preview(store->zip_install)->removing;
    bool okay = zip_install_begin(store->zip_install);
    ZipInstallStatus status = okay ? ZIP_INSTALL_PENDING : ZIP_INSTALL_FAILED;
    for (size_t turns = 0; okay && status == ZIP_INSTALL_PENDING && turns < 131072u; turns++) {
        status = zip_install_pump(store->zip_install);
        if (status == ZIP_INSTALL_PENDING
            && !tilefinch_platform_cooperate("zip-install", turns+1)) {
            zip_install_cancel(store->zip_install);
            status = ZIP_INSTALL_CANCELLED;
        }
    }
    if (status == ZIP_INSTALL_PENDING) {
        zip_install_cancel(store->zip_install);
        status = ZIP_INSTALL_CANCELLED;
    }
    okay = status == ZIP_INSTALL_DONE;
    offline_status(store, okay ? (removing ? "HOMEBREW REMOVED - DOWNLOADS UNCHANGED" : "INSTALLED TO PSP/GAME - ARCHIVE KEPT")
        : status == ZIP_INSTALL_CANCELLED ? (removing ? "REMOVAL STOPPED - RETRY TO FINISH" : "INSTALLATION CANCELLED - ARCHIVE KEPT")
        : zip_install_error(store->zip_install));
    psp_offline_store_discard_zip(store);
    return okay;
}

bool psp_offline_store_remove_item(PspOfflineStore *store, uint32_t id)
{
    if (store == NULL || id == 0) return false;
    if (tilefinch_view_active_download(store->view) == id) {
        /* Pause detaches the request before saving its progress. Even if
           that save fails, only the active lane can still write its files. */
        (void) tilefinch_view_pause_download(store->view, id);
        if (tilefinch_view_active_download(store->view) == id) return false;
        if (store->last_active_id == id) store->last_active_id = 0;
    }
    return offline_library_remove(store->library, id);
}

bool psp_offline_store_open_library(
    PspOfflineStore *store, bool record_history)
{
    if (store == NULL || !store->view
        || !offline_library_load(store->library)) {
        offline_unavailable(store);
        return false;
    }
    for (size_t at = 0; at < store->library->count; at++)
        (void) offline_library_app_needs_recompile(
            store->library, store->library->items[at].id, NULL);
    char *html = NULL;
    size_t length = 0;
    if (!offline_library_build_page(
            store->library, store->library->budget,
            &html, &length)) {
        offline_status(store, "OFFLINE LIBRARY UNAVAILABLE");
        return false;
    }
    bool opened = offline_commit(
        store, OFFLINE_ROOT, html, length, record_history);
    offline_status(store, opened ? "OFFLINE LIBRARY" : "LIBRARY PAGE FAILED");
    return opened;
}

static bool offline_open_article(
    PspOfflineStore *store, uint32_t id,
    bool record_history)
{
    char *html = NULL;
    size_t length = 0;
    char error[160] = {0};
    if (!offline_library_read_article(
            store->library, store->library->budget, id,
            &html, &length, error, sizeof(error))) {
        offline_status(store, error);
        return false;
    }
    char url[96];
    snprintf(url, sizeof(url), OFFLINE_ROOT "/article?id=%u", (unsigned) id);
    bool opened = offline_commit(
        store, url, html, length, record_history);
    offline_status(store, opened ? "SAVED ARTICLE" : "ARTICLE PAGE FAILED");
    return opened;
}

static bool offline_open_video_page(
    PspOfflineStore *store, uint32_t id,
    bool record_history)
{
    const OfflineLibraryItem *item = offline_library_find(store->library, id);
    if (item == NULL || item->type != OFFLINE_ITEM_YOUTUBE
        || item->state != OFFLINE_ITEM_READY) {
        offline_status(store, "SAVED VIDEO IS NOT READY");
        return false;
    }
    char *html = budget_malloc_category(
        store->library->budget, BUDGET_CATEGORY_SESSION, 1024u);
    if (html == NULL) return false;
    int length = snprintf(
        html, 1024u,
        "<!doctype html><meta name=viewport content=\"width=device-width\">"
        "<style>body{font:17px/1.5 sans-serif;padding:18px;background:#111;"
        "color:#eee}</style><h1>Saved video</h1>"
        "<p>The native player is opening the verified local copy.</p>");
    if (length < 0 || length >= 1024) {
        budget_free(store->library->budget, html);
        return false;
    }
    char url[96];
    snprintf(url, sizeof(url), OFFLINE_ROOT "/video?id=%u", (unsigned) id);
    bool opened = offline_commit(
        store, url, html, (size_t) length, record_history);
    offline_status(store, opened ? "OPENING SAVED VIDEO"
                                 : "SAVED VIDEO PAGE FAILED");
    return opened;
}

static PspOfflineRouteResult offline_enqueue_video(
    PspOfflineStore *store,
    const char *video_id, const char *title, bool record_history)
{
    char watch_url[128];
    int length = snprintf(
        watch_url, sizeof(watch_url),
        "https://www.youtube.com/watch?v=%s", video_id);
    uint32_t id = 0;
    char error[160] = {0};
    if (length < 0 || (size_t) length >= sizeof(watch_url)
        || !youtube_watch_url_supported(watch_url)
        || !offline_library_enqueue_youtube(
            store->library, watch_url, title, &id, error, sizeof(error))) {
        offline_status(store, error[0] == 0 ? "VIDEO CANNOT BE SAVED" : error);
        return PSP_OFFLINE_ROUTE_ERROR;
    }
    const OfflineLibraryItem *item = offline_library_find(store->library, id);
    bool ready = item != NULL && item->state == OFFLINE_ITEM_READY;
    uint32_t active_id = tilefinch_view_active_download(store->view);
    bool another_active = active_id && active_id != id;
    if (!ready && !another_active
        && !tilefinch_view_start_download(store->view, id)) {
        offline_status(store, "VIDEO DOWNLOAD COULD NOT START");
        return PSP_OFFLINE_ROUTE_ERROR;
    }
    store->last_active_id = ready ? 0 : id;
    (void) psp_offline_store_open_library(
        store, record_history);
    offline_status(store, ready ? "VIDEO IS ALREADY SAVED"
        : (another_active ? "VIDEO ADDED TO DOWNLOAD QUEUE"
                          : "VIDEO DOWNLOAD STARTED"));
    return PSP_OFFLINE_ROUTE_STATE_CHANGED;
}

const char *psp_offline_store_route_cancel_status(const char *url)
{
    uint32_t id;
    if (url == NULL) return NULL;
    if (!strcmp(url, offline_homebrew_route)) return "STOPPING...";
    if (!strncmp(url, offline_remove_homebrew_prefix,
                 sizeof(offline_remove_homebrew_prefix) - 1u)
        || offline_route_id(url, "extract", &id))
        return "STOPPING ZIP CHECK...";
    return NULL;
}

PspOfflineRouteResult psp_offline_store_handle_url(
    PspOfflineStore *store,
    const TilefinchSettings *profile, const char *url, const char *source_title,
    bool record_history)
{
    size_t root_length = strlen(OFFLINE_ROOT);
    /* Each route reports its own outcome; none inherits the last one. */
    if (store != NULL) store->status[0] = '\0';
    if (store == NULL || !store->view || url == NULL
        || strncmp(url, OFFLINE_ROOT, root_length) != 0
        || (url[root_length] != '\0' && url[root_length] != '/'))
        return PSP_OFFLINE_ROUTE_NONE;
    if (!offline_library_load(store->library)) {
        offline_unavailable(store);
        return PSP_OFFLINE_ROUTE_ERROR;
    }
    if (strcmp(url, OFFLINE_ROOT) == 0)
        return psp_offline_store_open_library(
            store, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    if (strcmp(url, OFFLINE_ROOT "/start-queue") == 0) {
        uint32_t id = tilefinch_view_start_next_download(store->view);
        bool started = id != 0;
        store->last_active_id = started ? id : 0;
        (void) psp_offline_store_open_library(
            store, record_history);
        offline_status(store, started ? "DOWNLOAD QUEUE STARTED"
                                      : "NO QUEUED DOWNLOADS");
        return started ? PSP_OFFLINE_ROUTE_STATE_CHANGED
                       : PSP_OFFLINE_ROUTE_PAGE;
    }
    static const char youtube_prefix[] = OFFLINE_ROOT "/youtube?id=";
    if (strncmp(url, youtube_prefix, sizeof(youtube_prefix) - 1u) == 0) {
        const char *video_id = url + sizeof(youtube_prefix) - 1u;
        return offline_enqueue_video(
            store, video_id, source_title, record_history);
    }
    uint32_t id = 0;
    if (!strcmp(url, offline_homebrew_route)) {
        char *html = NULL; size_t length = 0;
        bool okay = offline_library_build_homebrew_page(store->library->budget, store->game_directory, &html, &length)
            && offline_commit(store, url, html, length, record_history);
        offline_status(store, okay ? "INSTALLED HOMEBREW" : "HOMEBREW LIST UNAVAILABLE OR TOO LARGE");
        return okay ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    }
    if (!strncmp(url, offline_remove_homebrew_prefix,
                 sizeof(offline_remove_homebrew_prefix) - 1u)) {
        char name[ZIP_INSTALL_FOLDER_NAME_LIMIT];
        if (!zip_install_decode_folder_name(url + sizeof(offline_remove_homebrew_prefix) - 1u, name))
            return PSP_OFFLINE_ROUTE_ERROR;
        psp_offline_store_discard_zip(store);
        char error[128] = {0};
        store->zip_install = zip_install_prepare_removal(store->library->budget,
            store->game_directory, name, error, sizeof(error));
        if (!store->zip_install) { offline_status(store, error); return PSP_OFFLINE_ROUTE_ERROR; }
        return PSP_OFFLINE_ROUTE_ZIP_PREVIEW;
    }
    if (offline_route_id(url, "extract", &id)) {
        const OfflineLibraryItem *item = offline_library_find(store->library, id);
        char path[TILEFINCH_DOWNLOAD_PATH];
        psp_offline_store_discard_zip(store);
        if (item == NULL || item->state != OFFLINE_ITEM_READY || store->game_directory == NULL
            || !tilefinch_view_download_path(store->view, id, path, sizeof(path))) {
            offline_status(store, "COMPLETED ZIP OR INSTALL DIRECTORY UNAVAILABLE");
            return PSP_OFFLINE_ROUTE_ERROR;
        }
        /* A ZIP with EBOOT.PBP at its top level installs to a folder named
           after the download (zip_install_prepare). */
        char error[128] = {0};
        store->zip_install = zip_install_prepare(store->library->budget, path,
            store->game_directory, item->title, id, error, sizeof(error));
        if (!store->zip_install) { offline_status(store, error); return PSP_OFFLINE_ROUTE_ERROR; }
        return PSP_OFFLINE_ROUTE_ZIP_PREVIEW;
    }
    if (offline_route_id(url, "file", &id)) {
        char *html = NULL;
        size_t length = 0;
        return offline_library_build_file_page(store->library,
                store->library->budget, id, &html, &length)
            && offline_commit(store, url, html, length, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    }
    if (offline_route_id(url, "article", &id))
        return offline_open_article(store, id, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    if (offline_route_id(url, "app", &id))
        return tilefinch_view_open_app(store->view, profile, id, record_history, store->status, sizeof(store->status))
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    if (offline_route_id(url, "recompile", &id)) {
        bool recompiled = psp_offline_store_recompile_app(store, id, NULL);
        char status[sizeof(store->status)];
        snprintf(status, sizeof(status), "%s", store->status);
        (void) psp_offline_store_open_library(store, record_history);
        offline_status(store, status);
        return recompiled ? PSP_OFFLINE_ROUTE_STATE_CHANGED
                          : PSP_OFFLINE_ROUTE_ERROR;
    }
    if (offline_route_id(url, "video", &id))
        return offline_open_video_page(store, id, record_history)
            ? PSP_OFFLINE_ROUTE_PAGE : PSP_OFFLINE_ROUTE_ERROR;
    if (offline_route_id(url, "delete", &id)) {
        bool removed = psp_offline_store_remove_item(store, id);
        (void) psp_offline_store_open_library(
            store, record_history);
        offline_status(store, removed ? "SAVED ITEM DELETED"
                                      : "ITEM COULD NOT BE DELETED");
        return removed ? PSP_OFFLINE_ROUTE_STATE_CHANGED
                       : PSP_OFFLINE_ROUTE_ERROR;
    }
    if (offline_route_id(url, "resume", &id)) {
        bool is_active = tilefinch_view_active_download(store->view) == id;
        bool changed = is_active
            ? tilefinch_view_pause_download(store->view, id)
            : tilefinch_view_start_download(store->view, id);
        if (changed) store->last_active_id = is_active ? 0 : id;
        (void) psp_offline_store_open_library(
            store, record_history);
        offline_status(store, changed
            ? (is_active ? "DOWNLOAD PAUSED" : "DOWNLOAD RESUMED")
            : "DOWNLOAD STATE DID NOT CHANGE");
        return changed ? PSP_OFFLINE_ROUTE_STATE_CHANGED
                       : PSP_OFFLINE_ROUTE_ERROR;
    }
    offline_status(store, "OFFLINE LINK IS INVALID");
    return PSP_OFFLINE_ROUTE_ERROR;
}

bool psp_offline_store_resolve_media(
    void *context, const char *url, PspMediaOfflineSource *source)
{
    PspOfflineStore *store = context;
    uint32_t id = 0;
    if (store == NULL || source == NULL
        || !offline_library_load(store->library)
        || !offline_route_id(url, "video", &id)) return false;
    const OfflineLibraryItem *item = offline_library_find(store->library, id);
    if (item == NULL || item->type != OFFLINE_ITEM_YOUTUBE
        || item->state != OFFLINE_ITEM_READY
        || !offline_library_item_path(
               store->library, id, ".video.mp4",
               source->video_path, sizeof(source->video_path))
        || (item->split_streams
            && !offline_library_item_path(
                   store->library, id, ".audio.mp4",
                   source->audio_path, sizeof(source->audio_path)))) return false;
    source->stream = (YoutubeStream) {
        .itag = item->itag,
        .audio_itag = item->audio_itag,
        .width = item->width,
        .height = item->height,
        .duration_ms = item->duration_ms,
        .content_length = item->content_bytes,
        .audio_content_length = item->audio_bytes,
        .split_streams = item->split_streams,
        .player_status = 200
    };
    snprintf(source->stream.video_id, sizeof(source->stream.video_id), "%s",
             item->video_id);
    snprintf(source->stream.title, sizeof(source->stream.title), "%s",
             item->title);
    snprintf(source->stream.mime_type, sizeof(source->stream.mime_type),
             "video/mp4; codecs=avc1");
    snprintf(source->stream.audio_mime_type,
             sizeof(source->stream.audio_mime_type),
             "audio/mp4; codecs=mp4a");
    snprintf(source->stream.client_name,
             sizeof(source->stream.client_name), "OFFLINE");
    return true;
}

bool psp_offline_store_pump(PspOfflineStore *store)
{
    if (!store) return false;
    TilefinchTransfer turn = tilefinch_view_pump_download(store->view);
    if (!turn.id) return false;
    const char *error = tilefinch_view_download_error(store->view);
    store->last_active_id = turn.next_id;
    offline_status(store,
        turn.next_id ? "SAVED - NEXT DOWNLOAD STARTED"
        : turn.result == TILEFINCH_TRANSFER_FILE ? "FILE SAVED"
        : turn.result == TILEFINCH_TRANSFER_VIDEO ? "VIDEO SAVED OFFLINE"
        : *error ? error : "DOWNLOAD PAUSED");
    return true;
}
void psp_offline_store_destroy(PspOfflineStore *store)
{
    if (store == NULL || !store->view) return;
    psp_offline_store_discard_app_preparation(store);
    psp_offline_store_discard_file(store);
    psp_offline_store_discard_zip(store);
    budget_free(store->library->budget, store->app_icon_cache);
    store->app_icon_cache = NULL;
    (void)tilefinch_view_close_downloads(store->view);
    store->view = NULL;
    store->library = NULL;
}

const char *psp_offline_store_status(const PspOfflineStore *store)
{
    return store == NULL || store->status[0] == 0
        ? "OFFLINE LIBRARY" : store->status;
}

const char *psp_offline_store_route_toast(const PspOfflineStore *store,
                                          PspOfflineRouteResult result)
{
    if (store != NULL && store->status[0] != 0) return store->status;
    return result == PSP_OFFLINE_ROUTE_ERROR
        ? psp_offline_store_status(store) : NULL;
}

PspOfflineRouteResult psp_offline_store_history_unavailable(
    PspOfflineStore *store)
{
    offline_status(store, "PAGE UNAVAILABLE");
    return PSP_OFFLINE_ROUTE_ERROR;
}
