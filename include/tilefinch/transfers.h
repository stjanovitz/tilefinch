/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_TRANSFERS_H
#define TILEFINCH_TRANSFERS_H

/* Optional media playback, downloads, captions and file requests. */
#include "tilefinch/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Optional alternative to answering an approved audio/video request.
   Both callbacks run on the owner thread; do not reenter the SDK. The
   command and URL are borrowed. A nonzero previous ID continues the same
   source; replace it with request_id for all subsequent player_state calls.
   False consumes and rejects the request (clean up any new work yourself).
   The table is copied; keep context alive through stop, called once with
   the latest accepted ID on completion, replacement or teardown. */
typedef struct {
    void *context;
    bool (*command)(void *context, const TilefinchEvent *event, uint64_t previous);
    void (*stop)(void *context, uint64_t player);
} TilefinchMediaBackend;
bool tilefinch_view_dispatch_media(TilefinchView *view, uint64_t request_id,
                                   const TilefinchMediaBackend *backend);

/* Explicit, host-chosen private directory per view. One writer and one
   transfer per directory. IDs belong to that directory and survive
   reopening. Cancel removes partials, never a ready file. */
typedef enum {
    TILEFINCH_DOWNLOAD_QUEUED, TILEFINCH_DOWNLOAD_ACTIVE, TILEFINCH_DOWNLOAD_PAUSED,
    TILEFINCH_DOWNLOAD_READY, TILEFINCH_DOWNLOAD_FAILED
} TilefinchDownloadState;
typedef struct {
    uint32_t id, bytes_per_second;
    TilefinchDownloadState state;
    uint64_t received, total;
    char name[128], failure[128];
} TilefinchDownload;
bool tilefinch_view_open_downloads(TilefinchView *view, const char *directory);
size_t tilefinch_view_downloads(TilefinchView *view, TilefinchDownload *rows, size_t capacity);
bool tilefinch_view_queue_download(TilefinchView *view, uint64_t request_id, uint32_t *id);
/* After explicit user approval, save a direct HTTPS play request instead of
   dispatching playback. Consumes only a successfully queued request. */
bool tilefinch_view_queue_media_download(TilefinchView *view, uint64_t request_id, uint32_t *id);
/* For split scheduling. An inactive view has id zero. Pump performs one
   bounded step; do not also pump via step. The mixed device queue can start
   the next item after success; the desktop queue requires explicit start. */
uint32_t tilefinch_view_active_download(const TilefinchView *view);
TilefinchTransfer tilefinch_view_pump_download(TilefinchView *view);
bool tilefinch_view_start_download(TilefinchView *view, uint32_t id);
bool tilefinch_view_pause_download(TilefinchView *view, uint32_t id);
bool tilefinch_view_cancel_download(TilefinchView *view, uint32_t id);
/* Destructive: remove a completed file and its entry only after confirmation. */
bool tilefinch_view_delete_download(TilefinchView *view, uint32_t id);
bool tilefinch_view_download_path(TilefinchView *view, uint32_t id, char *path, size_t capacity);

/* HTML video text tracks. Default is a suggestion, not consent to fetch.
   Selecting -1 stops loading. Times are on the media clock in microseconds. */
typedef struct { char label[64], language[16]; bool preferred; } TilefinchTrack;
typedef enum {
    TILEFINCH_CAPTIONS_OFF, TILEFINCH_CAPTIONS_LOADING,
    TILEFINCH_CAPTIONS_READY, TILEFINCH_CAPTIONS_FAILED
} TilefinchCaptionState;
size_t tilefinch_view_tracks(TilefinchView *view, uint64_t player, TilefinchTrack *out, size_t capacity);
bool tilefinch_view_select_track(TilefinchView *view, uint64_t player, int index, uint64_t time_us);
TilefinchCaptionState tilefinch_view_caption(TilefinchView *view, uint64_t player,
    uint64_t time_us, char *text, size_t capacity);
bool tilefinch_view_player_state(TilefinchView *view, uint64_t id, TilefinchPlayerState state,
                                 double seconds, double duration);
/* Only for FILE_INPUT. Decline via answer_request(false); on success
   the view has copied the bytes. Pass a basename, never a local path. */
#define TILEFINCH_FILE_LIMIT (256u * 1024u)
bool tilefinch_view_answer_file(TilefinchView *view, uint64_t id, const char *name,
                                const char *mime, const void *bytes, size_t length);

#ifdef __cplusplus
}
#endif

#endif
