/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_DOWNLOADS_H
#define TILEFINCH_DOWNLOADS_H

#include "tilefinch/embed.h"
#include "tilefinch/preferences.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Native download controls. Preview is local; the frontend must obtain
   explicit consent before enqueuing the exact address shown. */
enum { TILEFINCH_DOWNLOAD_NAME = 128, TILEFINCH_DOWNLOAD_PATH = 920 };
typedef struct {
    char name[TILEFINCH_DOWNLOAD_NAME];
    char origin[320];
} TilefinchDownloadPreview;

typedef struct {
    uint64_t downloaded_bytes, total_bytes, available_bytes;
    uint32_t bytes_per_second;
} TilefinchDownloadProgress;

bool tilefinch_download_preview(const char *url, TilefinchDownloadPreview *preview);
/* Queue an approved URL. Start immediately only when no other item is
   active. A failed start leaves the saved item available for retry. */
typedef enum {
    TILEFINCH_QUEUE_REFUSED, TILEFINCH_QUEUE_STARTED,
    TILEFINCH_QUEUE_WAITING, TILEFINCH_QUEUE_RETRY
} TilefinchQueueResult;
TilefinchQueueResult tilefinch_view_download_file(TilefinchView *view, const char *url,
    const char *name, char *error, size_t capacity);
bool tilefinch_view_download_progress(TilefinchView *view, uint32_t id,
                                      TilefinchDownloadProgress *progress);
uint32_t tilefinch_view_start_next_download(TilefinchView *view);
/* Device mixed queue: optional interruption check during video resolution,
   max video height 240 or 360. Desktop file-only views return false. */
bool tilefinch_view_download_policy(TilefinchView *view, int height,
                                    bool (*cancel)(void *), void *user);
/* Borrowed until the next download operation. */
const char *tilefinch_view_download_error(TilefinchView *view);
/* Quiesce active workers before releasing their session. */
bool tilefinch_view_close_downloads(TilefinchView *view);

/* Installed web apps and articles share the view's opened download
   directory and page budget. Preview is borrowed until discard/install or
   close. Release any references held by another drawing thread first. */
typedef struct {
    char name[128];
    uint64_t estimated_bytes;
    uint32_t theme_color;
    uint16_t captured_resources;
    uint16_t unavailable_resources;
    uint8_t theme_alpha;
    uint8_t display_mode;
    uint8_t operation;
    bool theme_color_valid;
} TilefinchAppPreview;
typedef void (*TilefinchAppProgress)(void *user, unsigned done, unsigned total);
bool tilefinch_view_prepare_app(TilefinchView *, TilefinchAppProgress progress, void *user,
                                char *status, size_t capacity);
const TilefinchAppPreview *tilefinch_view_app_preview(TilefinchView *);
void tilefinch_view_discard_app(TilefinchView *);
uint32_t tilefinch_view_install_app(TilefinchView *, char *status, size_t capacity);
bool tilefinch_view_open_app(TilefinchView *, const TilefinchSettings *, uint32_t id,
                             bool record, char *status, size_t capacity);
bool tilefinch_view_save_article(TilefinchView *, char *status, size_t capacity);

/* A native file sheet is tied to the document and navigation turn. NULL
   URL takes the pending server offer. Confirmation consumes the sheet even
   on failure. Discard or confirm before closing the queue. */
bool tilefinch_view_has_file_offer(TilefinchView *);
const TilefinchDownloadPreview *tilefinch_view_offer_file(TilefinchView *, const char *url);
TilefinchQueueResult tilefinch_view_accept_file(TilefinchView *, char *error, size_t capacity);
void tilefinch_view_discard_file(TilefinchView *);

#ifdef __cplusplus
}
#endif
#endif
