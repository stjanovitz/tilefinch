#ifndef TILEFINCH_PSP_OFFLINE_STORE_H
#define TILEFINCH_PSP_OFFLINE_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/embed.h"
#include "tilefinch/preferences.h"
#include "tilefinch/downloads.h"
#include "tilefinch/offline_library.h"
#include "tilefinch/psp_media_session.h"
#include "tilefinch/psp_ui.h"


typedef enum {
    PSP_OFFLINE_ROUTE_NONE = 0,
    PSP_OFFLINE_ROUTE_PAGE,
    PSP_OFFLINE_ROUTE_STATE_CHANGED,
    PSP_OFFLINE_ROUTE_ERROR,
    PSP_OFFLINE_ROUTE_ZIP_PREVIEW
} PspOfflineRouteResult;

typedef struct {
    OfflineLibrary *library;
    TilefinchView *view;
    unsigned char *app_icon_cache;
    uint32_t app_icon_ids[OFFLINE_LIBRARY_ITEM_LIMIT];
    PspUiOfflineAppPreview *recompile_preview;
    const PspUiFileDownloadPreview *file_offer;
    ZipInstall *zip_install;
    const char *game_directory; /* Trusted frontend path; borrowed lifetime. */
    uint32_t last_active_id;
    char status[80];
    /* Optional: shows progress text (install, preview, recompile) while
       that work runs, e.g. on the PSP's busy-work status line. */
    void (*show_progress)(void *context, const char *status);
    void *show_progress_context;
    /* Optional: called with a preview's view (the app preparation's, the
       file offer's or the ZIP install's) just before that view is freed.
       A frontend that draws a copy of its UI state from another thread
       drops the copy's pointer here (the PSP's loading supervisor); the
       live UI has already closed the overlay or never showed it. */
    void (*release_view)(const void *view);
    /* Library row activation of an app with stale bytecode: the app the
       recompile offer is shown for, and one the user chose to open anyway. */
    uint32_t recompile_offer_id;
    uint32_t open_anyway_id;
} PspOfflineStore;

bool psp_offline_store_init_view(
    PspOfflineStore *store, TilefinchView *view, const char *directory);
bool psp_offline_store_attach(PspOfflineStore *store, TilefinchView *view);
bool psp_offline_store_save_current(
    PspOfflineStore *store);
bool psp_offline_store_install_current_app(
    PspOfflineStore *store);
bool psp_offline_store_prepare_current_app(
    PspOfflineStore *store);
void psp_offline_store_discard_app_preparation(PspOfflineStore *store);
const PspUiOfflineAppPreview *psp_offline_store_app_preview(
    const PspOfflineStore *store);
bool psp_offline_store_open_library(
    PspOfflineStore *store, bool record_history);
bool psp_offline_store_remove_item(PspOfflineStore *store, uint32_t id);
/* No filesystem or network access until the native confirmation is accepted. */
bool psp_offline_store_offer_file(PspOfflineStore *store, const char *url);
bool psp_offline_store_take_download_offer(PspOfflineStore *store);
bool psp_offline_store_open_startup_download(PspOfflineStore *store);
const PspUiFileDownloadPreview *psp_offline_store_file_preview(const PspOfflineStore *store);
bool psp_offline_store_accept_file(PspOfflineStore *store);
void psp_offline_store_discard_file(PspOfflineStore *store);
bool psp_offline_store_install_prepared_zip(PspOfflineStore *store);
void psp_offline_store_discard_zip(PspOfflineStore *store);
/* The toast for cancelling an offline route that reads the Memory Stick's
   game folder or a ZIP (installed-homebrew list, ZIP install or removal
   preview), which the caller runs under a cancellable supervisor scope;
   NULL for every other route. Parsed exactly as handle_url parses it. */
const char *psp_offline_store_route_cancel_status(const char *url);
PspOfflineRouteResult psp_offline_store_handle_url(
    PspOfflineStore *store,
    const TilefinchSettings *profile, const char *url, const char *source_title,
    bool record_history);
bool psp_offline_store_resolve_media(
    void *context, const char *url, PspMediaOfflineSource *source);
bool psp_offline_store_pump(PspOfflineStore *store);
void psp_offline_store_destroy(PspOfflineStore *store);
const char *psp_offline_store_status(const PspOfflineStore *store);
/* The toast for what handle_url just did: the status that route set; for an
   error that set none, psp_offline_store_status()'s fallback; NULL for a
   route that opened a page or a question and has nothing to report, so an
   earlier status ("FILE SAVED") is never shown again over it. */
const char *psp_offline_store_route_toast(const PspOfflineStore *store,
                                          PspOfflineRouteResult result);
/* The result of a Back or Forward step to an offline page that could not
   move, so never reached handle_url: an error whose toast is
   "PAGE UNAVAILABLE", not the status an earlier route left behind. */
PspOfflineRouteResult psp_offline_store_history_unavailable(
    PspOfflineStore *store);
const unsigned char *psp_offline_store_app_icon(
    PspOfflineStore *store, uint32_t id);
/* Opening `id` from the Library: true when its bytecode is stale and the
   recompile offer (psp_offline_store_app_preview, operation
   PSP_UI_OFFLINE_APP_RECOMPILE) was prepared instead. False once the user
   chose to open it anyway. */
bool psp_offline_store_offer_recompile(PspOfflineStore *store, uint32_t id);
/* The offer's answers. Recompile publishes a new generation (new id). */
bool psp_offline_store_recompile_app(PspOfflineStore *store, uint32_t id,
                                     uint32_t *new_id);
uint32_t psp_offline_store_take_offer(PspOfflineStore *store,
                                      bool open_anyway);

#endif
