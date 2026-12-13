/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_EMBED_H
#define TILEFINCH_EMBED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tilefinch/host.h"
#include "tilefinch/turn.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Experimental source API, not a stable binary interface. Call all methods
   on a single owner thread, without reentry. Use explicit contexts or one
   standalone view, not both. Replay is process-exclusive. */
#define TILEFINCH_EMBED_API_VERSION 14
#define TILEFINCH_HOST_CONTEXT_LIMIT 2u
unsigned tilefinch_api_version(void);
bool tilefinch_check_api(unsigned version, unsigned required_features,
                         size_t config, size_t services, size_t step, size_t event);
enum {
    TILEFINCH_FEATURE_WASM = 1, TILEFINCH_FEATURE_WEBGL = 2,
    TILEFINCH_FEATURE_MEDIA_CAPTURE = 4, /* Bit 3 retired. */
    TILEFINCH_FEATURE_GIF = 16, TILEFINCH_FEATURE_REPLAY = 32,
    TILEFINCH_FEATURE_BUILTIN_HTTP = 64
};
/* Compiled modules, not a guarantee of hardware or host permissions. */
unsigned tilefinch_features(void);
#define TILEFINCH_TAB_LIMIT 5
enum {
    TILEFINCH_DEFAULT_WIDTH = 800, TILEFINCH_DEFAULT_HEIGHT = 480,
    TILEFINCH_MIN_MIB = 16, TILEFINCH_DEFAULT_MIB = 32, TILEFINCH_MAX_MIB = 512
};
typedef struct TilefinchView TilefinchView;
typedef struct TilefinchContext TilefinchContext;

/* A context owns the platform services and ONE content budget for up to
   two cooperative views (isolated sessions by default). Fixed control blocks are separate.
   The callback table is copied. Destroy all views before their context. */
TilefinchContext *tilefinch_context_create(size_t memory_bytes,
                                           const TilefinchHostServices *host);
bool tilefinch_context_destroy(TilefinchContext *context);
typedef struct {
    size_t current_bytes, peak_bytes, limit_bytes;
    unsigned views;
} TilefinchMemory;
bool tilefinch_context_memory(const TilefinchContext *context, TilefinchMemory *memory);

/* Configure before creating views. Paths name host-owned directories and
   are copied. NULL paths leave disk storage off. Sharing ends at last close. */
typedef struct {
    bool shared;
    const char *site_directory;
    const char *script_cache_directory;
    bool write_script_cache;
} TilefinchProfile;
bool tilefinch_context_set_profile(TilefinchContext *context, const TilefinchProfile *profile);
bool tilefinch_view_load_images(TilefinchView *view);
bool tilefinch_view_persist_site(TilefinchView *view, const char *url, bool persist);

/* Optional tab reload policy, called synchronously on new, switch or close
   (during the answer call when a draft-loss question deferred the change).
   Return NETWORK for normal URLs, REFUSE to abort, HTML with data and byte
   length, or FILE with a trusted local path in data. Data must live through
   the tab call. Do not reenter, or derive a path from a page URL. */
typedef enum {
    TILEFINCH_TAB_NETWORK, TILEFINCH_TAB_REFUSE, TILEFINCH_TAB_HTML, TILEFINCH_TAB_FILE
} TilefinchTabSource;
typedef TilefinchTabSource (*TilefinchTabResolver)(
    void *user, const char *url, const char **data, size_t *length);

typedef struct {
    size_t struct_size; /* Set by tilefinch_view_config_init. Append fields only. */
    int width;
    int height;
    size_t memory_bytes;
    bool javascript;
    /* Optional local TrueType/OpenType fallback. The path only has to live
       through create; the font bytes are charged to the view's budget. */
    const char *sans_font_path;
    const char *serif_font_path;
    const char *sans_italic_font_path;
    const char *sans_bold_font_path;
    const char *serif_bold_font_path;
    const char *metric_sans_font_path;
    const char *metric_sans_bold_font_path;
    /* Opt into desktop resource quotas at the fixed default viewport. */
    bool desktop;
    /* Optional offline, response-keyed replay. Creation fails if unavailable.
       The view owns replay until destruction; do not run concurrent views. */
    const char *replay_directory;
    /* Optional: use this context's budget in place of memory_bytes.
       Offline replay remains exclusive to one view. */
    TilefinchContext *context;
    bool defer_links;
    /* Zero timeout uses the default. Resource admission is separate from
       explicit top-level navigation and JavaScript networking. */
    unsigned timeout_ms;
    bool disable_subresources;
    bool disable_web_fonts;
    bool defer_images;
    /* Native capabilities are opt-in. An unimplemented handler must not
       leave a page waiting on an invisible prompt. */
    bool handle_downloads, handle_media, handle_file_inputs, ask_large_scripts;
    TilefinchTabResolver tab_source;
    void *tab_user;
    /* Hold a user departure that would discard a draft. A successful
       navigation, local load or tab call can then mean "awaiting an
       answer" instead of immediate dispatch. Poll and answer DRAFT_LOSS.
       The host's synchronous JavaScript dialogs are unaffected. */
    bool defer_draft_loss;
    /* An isolated view may override the context's storage directories.
       NULL inherits; an empty profile opts out. Both must be unshared.
       The settings and paths are copied during creation. */
    const TilefinchProfile *profile;
} TilefinchViewConfig;

/* Defaults: 800x480, 32 MiB, JavaScript enabled. */
bool tilefinch_view_config_init_sized(TilefinchViewConfig *config, size_t size);
static inline void tilefinch_view_config_init(TilefinchViewConfig *config)
{
    (void)tilefinch_view_config_init_sized(config, sizeof(*config));
}
TilefinchView *tilefinch_view_create(const TilefinchViewConfig *config,
                                   char *error, size_t error_capacity);
/* On success destroys the view. On failure it still owns resources; only
   error inspection and retrying destroy are valid after that. */
bool tilefinch_view_destroy(TilefinchView *view);
/* Borrowed until the next call that mutates the view. */
const char *tilefinch_view_error(const TilefinchView *view);

/* Machine-readable failure, independent of diagnostic text. A cancelled
   load is a navigation outcome, not a failure. No URLs or page text. */
typedef enum {
    TILEFINCH_FAILURE_NONE, TILEFINCH_FAILURE_INVALID, TILEFINCH_FAILURE_BUSY,
    TILEFINCH_FAILURE_MEMORY, TILEFINCH_FAILURE_LIMIT, TILEFINCH_FAILURE_TIMEOUT,
    TILEFINCH_FAILURE_NETWORK, TILEFINCH_FAILURE_PARSE, TILEFINCH_FAILURE_SCRIPT,
    TILEFINCH_FAILURE_LAYOUT, TILEFINCH_FAILURE_RENDER, TILEFINCH_FAILURE_UNAVAILABLE,
    TILEFINCH_FAILURE_OTHER, TILEFINCH_FAILURE_REQUEST_PENDING
} TilefinchFailureCode;
typedef enum {
    TILEFINCH_OPERATION_NONE, TILEFINCH_OPERATION_NAVIGATION, TILEFINCH_OPERATION_LOCAL,
    TILEFINCH_OPERATION_VIEW, TILEFINCH_OPERATION_NATIVE, TILEFINCH_OPERATION_PAINT,
    TILEFINCH_OPERATION_SCRIPT
} TilefinchOperation;
typedef struct {
    TilefinchFailureCode code;
    TilefinchOperation operation;
    bool page_loaded, retained_document, can_retry;
} TilefinchFailure;
bool tilefinch_view_failure(const TilefinchView *view, TilefinchFailure *failure);


typedef enum {
    TILEFINCH_PAINT_IDLE,
    TILEFINCH_PAINT_PENDING,
    TILEFINCH_PAINT_READY,
    TILEFINCH_PAINT_FAILED,
    TILEFINCH_PAINT_CANCELLED
} TilefinchPaint;

typedef struct {
    /* Native-endian RGB565. Copy/upload READY pixels before another mutating
       call. Keep your last presented copy on PENDING or FAILED. */
    const uint16_t *pixels;
    int width;
    int height;
    size_t stride_pixels;
} TilefinchFrame;

/* Supply a writable surface, disjoint from the frame. RGBA is in byte
   order, with opaque alpha. Set retained only when the destination already
   holds the previous image. A zero-area change requires no upload. */
typedef enum { TILEFINCH_RGB565, TILEFINCH_RGBA8888 } TilefinchPixelFormat;
typedef struct { int x, y, width, height; } TilefinchRect;
bool tilefinch_frame_copy(const TilefinchFrame *frame, TilefinchPixelFormat format,
                          void *pixels, size_t pitch_bytes, size_t capacity,
                          bool retained, TilefinchRect *changed);

enum {
    TILEFINCH_CHANGE_LOCATION = 1, TILEFINCH_CHANGE_TITLE = 2,
    TILEFINCH_CHANGE_HISTORY = 4, TILEFINCH_CHANGE_FOCUS = 8,
    TILEFINCH_CHANGE_CURSOR = 16, TILEFINCH_CHANGE_PROGRESS = 32,
    TILEFINCH_CHANGE_ERROR = 64, TILEFINCH_CHANGE_SCROLL = 128,
    TILEFINCH_CHANGE_DOCUMENT = 256, TILEFINCH_CHANGE_REQUEST = 512,
    TILEFINCH_CHANGE_TABS = 1024, TILEFINCH_CHANGE_DOWNLOAD = 2048,
    TILEFINCH_CHANGE_CAPTIONS = 4096
};
typedef enum {
    TILEFINCH_CURSOR_AUTO, TILEFINCH_CURSOR_POINTER, TILEFINCH_CURSOR_TEXT,
    TILEFINCH_CURSOR_CROSSHAIR, TILEFINCH_CURSOR_MOVE, TILEFINCH_CURSOR_WAIT,
    TILEFINCH_CURSOR_NOT_ALLOWED, TILEFINCH_CURSOR_HORIZONTAL,
    TILEFINCH_CURSOR_VERTICAL, TILEFINCH_CURSOR_HIDDEN
} TilefinchCursor;

typedef struct {
    TilefinchNavigation navigation;
    bool navigation_changed;
    TilefinchPaint paint;
    TilefinchFrame frame;
    unsigned changes; /* Coalesced since the previous step. */
    unsigned next_wakeup_ms; /* Maximum sleep, interrupt on input or wake. */
    unsigned progress_per_mille;
    TilefinchCursor cursor;
} TilefinchStep;

typedef struct {
    bool page_loaded;
    bool editable;
    bool can_back;
    bool can_forward;
    int scroll_y;
} TilefinchViewState;

/* One cooperative tick, not a hard wall-clock deadline. Pass elapsed
   monotonic milliseconds (zero is valid); each tick admits at most 100 ms
   of virtual time. A READY frame is the only output with a pixel pointer. */
TilefinchStep tilefinch_view_step(TilefinchView *view, unsigned elapsed_ms);
bool tilefinch_view_state(const TilefinchView *view, TilefinchViewState *state);
/* Copy the committed location; false and an empty buffer if unavailable. */
bool tilefinch_view_location(const TilefinchView *view, char *url, size_t capacity);

/* Copy the displayed title or focused link, without activating it. */
bool tilefinch_view_title(const TilefinchView *view, char *title, size_t capacity);
bool tilefinch_view_focused_link(const TilefinchView *view, char *url, size_t capacity);

/* Inspect a content pixel, keyboard focus, or the current page. Only the
   most recent ticket is valid. Re-resolve before using a menu choice. */
typedef enum { TILEFINCH_AT_POINT, TILEFINCH_AT_FOCUS, TILEFINCH_AT_PAGE } TilefinchHit;
typedef enum { TILEFINCH_PAGE, TILEFINCH_LINK, TILEFINCH_IMAGE,
               TILEFINCH_TEXT, TILEFINCH_FIELD } TilefinchTargetKind;
enum {
    TILEFINCH_ACTION_SHARE = 1, TILEFINCH_ACTION_COPY = 2, TILEFINCH_ACTION_TAB = 4,
    TILEFINCH_ACTION_SAVE = 8, TILEFINCH_ACTION_BOOKMARK = 16,
    TILEFINCH_ACTION_SELECT = 32, TILEFINCH_ACTION_EDIT = 64
};
typedef struct {
    uint64_t ticket;
    TilefinchTargetKind kind;
    unsigned actions;
    char url[TILEFINCH_URL_CAPACITY];
} TilefinchTarget;
/* Menu eligibility for a resolved address (e.g. selected text); this does
 * not grant permission to act on a stale target or bypass a live ticket. */
unsigned tilefinch_address_actions(TilefinchTargetKind kind, const char *url);
bool tilefinch_view_inspect(TilefinchView *view, TilefinchHit hit, int x, int y,
                            TilefinchTarget *target);
bool tilefinch_view_resolve_target(TilefinchView *view, uint64_t ticket,
                                   TilefinchTarget *target);
bool tilefinch_view_edit_target(TilefinchView *view, uint64_t ticket);
bool tilefinch_view_select_target(TilefinchView *view, uint64_t ticket);

/* Optional snapshot tabs within one isolated view. Load only the selected
   tab. Indices are zero-based and may change on close. */
typedef struct { char title[256]; bool active, queued, pending; } TilefinchTab;
size_t tilefinch_view_tabs(TilefinchView *view, TilefinchTab *rows, size_t capacity);
/* Refresh the active tab's in-memory snapshot, not a disk checkpoint. */
bool tilefinch_view_capture_tab(TilefinchView *view);
bool tilefinch_view_queue_target(TilefinchView *view, uint64_t ticket, size_t *index);
bool tilefinch_view_queue_url(TilefinchView *view, const char *url, size_t *index);
/* Select a fresh tab, rolling back the addition on failure. A reserved
   local address requires a tab_source resolver and is never fetched. */
bool tilefinch_view_new_tab(TilefinchView *view, const char *url);
bool tilefinch_view_switch_tab(TilefinchView *view, size_t index);
bool tilefinch_view_close_tab(TilefinchView *view, size_t index);
/* Resolve a web address, optionally searching plain text via DuckDuckGo.
   Without search, a single-label host is treated as an address. */
bool tilefinch_resolve_address(const char *input, bool allow_search,
                               char *url, size_t capacity);

/* Start HTTP(S) navigation, or commit caller-provided HTML synchronously.
   The byte buffer is borrowed for the call only. A second navigation is
   refused while one is pending; call cancel then step to settle it. */
bool tilefinch_view_navigate(TilefinchView *view, const char *url);
bool tilefinch_view_load_html(TilefinchView *view, const char *url,
                             const char *html, size_t length);
bool tilefinch_view_cancel(TilefinchView *view);
/* Reload the committed network location without adding a history entry.
   Retry is only available for an unsuccessful explicit address or reload,
   never a form body, local document, or script request. */
bool tilefinch_view_reload(TilefinchView *view);
bool tilefinch_view_retry(TilefinchView *view);
bool tilefinch_view_can_retry(const TilefinchView *view);
/* Device pixels, 1..1920 by 1..1080. Keep presenting the old copy until
   READY. Navigation in progress or a refused candidate leaves the old size. */
bool tilefinch_view_resize(TilefinchView *view, int width, int height);
bool tilefinch_view_zoom(TilefinchView *view, unsigned percent);

/* Presentation belongs to the committed document. Return to Normal before
   selecting another extraction. Extraction retires this document's scripts;
   reload to restart them. Normal zoom is restored when leaving extraction. */
typedef enum {
    TILEFINCH_PAGE_NORMAL, TILEFINCH_PAGE_BASIC, TILEFINCH_PAGE_READER
} TilefinchPageMode;
TilefinchPageMode tilefinch_view_mode(const TilefinchView *view);
bool tilefinch_view_set_mode(TilefinchView *view, TilefinchPageMode mode);
bool tilefinch_view_images_deferred(const TilefinchView *view);
unsigned tilefinch_view_zoom_percent(const TilefinchView *view);

/* Caller-owned, synchronous copy. Location is committed; pending_url
   belongs to the in-flight candidate. Does not consume events. */
typedef struct {
    TilefinchViewState state;
    TilefinchNavigation navigation;
    TilefinchPageMode mode;
    TilefinchFailure failure;
    uint64_t document;
    unsigned progress_per_mille, zoom_percent;
    int maximum_scroll_y;
    bool has_focus, focused_link, can_cancel, can_retry;
    TilefinchRect focus;
    char location[TILEFINCH_URL_CAPACITY], pending_url[TILEFINCH_URL_CAPACITY];
    char title[256], focus_label[64];
} TilefinchSnapshot;
bool tilefinch_view_snapshot(const TilefinchView *view, TilefinchSnapshot *snapshot);

typedef struct {
    size_t count, selected; /* zero-based index when count != 0 */
    bool truncated, wrapped;
    char query[97]; /* current query, including when restoring a tab */
} TilefinchFindResult;
/* Non-NULL: start a query (up to 96 bytes), or "" to clear. With NULL,
   direction -1/+1 moves, 0 reports the current selection. */
bool tilefinch_view_find(TilefinchView *view, const char *query, int direction,
                         TilefinchFindResult *result);

typedef struct { char text[72]; unsigned level; } TilefinchHeading;
typedef struct { unsigned count, current; bool partial; } TilefinchOutline;
/* Copies up to capacity headings; count reports the available total. Pass
   NULL, 0 for just the summary. Jump uses the most recent snapshot. */
bool tilefinch_view_outline(TilefinchView *view, TilefinchHeading *rows, size_t capacity,
                            TilefinchOutline *outline);
bool tilefinch_view_jump(TilefinchView *view, unsigned index);
bool tilefinch_view_jump_back(TilefinchView *view);

/* Resident history only. A new list replaces the previous ticket; query
   the destination before deciding whether to supply local HTML. */
typedef struct { char title[72]; } TilefinchHistoryRow;
typedef struct { uint64_t ticket; unsigned count, current; bool partial; } TilefinchHistory;
bool tilefinch_view_history_list(TilefinchView *view, TilefinchHistoryRow *rows,
                                 size_t capacity, TilefinchHistory *list);
bool tilefinch_view_history_destination(TilefinchView *view, uint64_t ticket, unsigned row,
                                        char *url, size_t capacity);
bool tilefinch_view_history_go(TilefinchView *view, uint64_t ticket, unsigned row);
bool tilefinch_view_history_go_html(TilefinchView *view, uint64_t ticket, unsigned row,
                                    const char *expected_url, const char *html, size_t length);

/* Persistence is host opt-in. The opaque key identifies the URL and
   presentation mode, not a particular layout. Jump Back undoes a resume. */
typedef struct { uint64_t key; int y, maximum; } TilefinchReadingPosition;
bool tilefinch_view_reading_position(const TilefinchView *view, TilefinchReadingPosition *position);
bool tilefinch_view_resume_reading(TilefinchView *view, TilefinchReadingPosition position);

/* Opt-in portable browser data, separate from cookies and site storage.
   NULL opens an empty in-memory profile. Saving is always explicit. */
typedef struct {
    char url[1024], title[128], group[40];
    unsigned visits;
} TilefinchPageRecord;
typedef struct {
    bool history, reading;
    unsigned zoom_percent, font_percent;
} TilefinchPreferences;
bool tilefinch_view_open_profile(TilefinchView *view, const char *path);
bool tilefinch_view_save_profile(TilefinchView *view, const char *path);
bool tilefinch_view_preferences(TilefinchView *view, TilefinchPreferences *preferences);
bool tilefinch_view_set_preferences(TilefinchView *view, const TilefinchPreferences *preferences);
size_t tilefinch_view_bookmarks(TilefinchView *view, TilefinchPageRecord *out, size_t capacity);
size_t tilefinch_view_visits(TilefinchView *view, TilefinchPageRecord *out, size_t capacity);
bool tilefinch_view_bookmark(TilefinchView *view, const char *url, const char *title);
bool tilefinch_view_edit_bookmark(TilefinchView *view, size_t index, const char *title, const char *group);
bool tilefinch_view_forget_page(TilefinchView *view, const char *url, bool bookmark);
bool tilefinch_view_record_visit(TilefinchView *view);
bool tilefinch_view_mark_reading(TilefinchView *view);
bool tilefinch_view_resume_mark(TilefinchView *view);
bool tilefinch_view_save_tabs(TilefinchView *view, const char *path);
/* Read the saved active URL before loading any page. No network or writes.
   True with empty URL means no session exists. Otherwise load that exact
   URL and call restore_tabs; saving stays blocked until successful restore. */
bool tilefinch_view_session_target(TilefinchView *view, const char *path, char *url, size_t capacity);
bool tilefinch_view_restore_tabs(TilefinchView *view, const char *path);

/* Page text, not an editable field. Begin in device pixels. Preview returns
   borrowed RGB565 pixels and copied highlight geometry, never a DOM handle.
   End restores the real viewport; the host owns clipboard and overlay. */
typedef enum {
    TILEFINCH_PREVIOUS_WORD, TILEFINCH_NEXT_WORD, TILEFINCH_PREVIOUS_LINE, TILEFINCH_NEXT_LINE,
    TILEFINCH_PREVIOUS_CLUSTER, TILEFINCH_NEXT_CLUSTER, TILEFINCH_SET_ANCHOR
} TilefinchSelectionMove;
typedef struct {
    char text[513];
    TilefinchRect rects[64];
    unsigned count;
    bool extending, limit;
    int start_scroll, scroll, tip_y;
} TilefinchSelection;
bool tilefinch_view_selection_begin(TilefinchView *view, int x, int y);
bool tilefinch_view_selection_move(TilefinchView *view, TilefinchSelectionMove move);
/* Borrow the current highlight without copying it. Moves update the same
   storage; end, a new selection or navigation invalidates it. Pass frame
   only when the preview scroll changes. Recheck before acting on text. */
const TilefinchSelection *tilefinch_view_selection(TilefinchView *view, TilefinchFrame *frame);
bool tilefinch_view_selection_preview(TilefinchView *view, TilefinchSelection *copy,
                                      TilefinchFrame *frame);
void tilefinch_view_selection_end(TilefinchView *view);

/* One answerable request per view. A nonzero ID requires an answer on
   the owner thread. Navigation, cancellation or document replacement
   invalidates it. A zero ID is a one-shot informational notice.
   No form bodies, cookies, paths or borrowed page objects. */
typedef enum {
    TILEFINCH_EVENT_LINK,
    TILEFINCH_EVENT_DOWNLOAD,
    TILEFINCH_EVENT_AUDIO,
    TILEFINCH_EVENT_MEDIA_UNAVAILABLE,
    TILEFINCH_EVENT_REFRESH_OFFERED,
    TILEFINCH_EVENT_REFRESH_STOPPED,
    TILEFINCH_EVENT_VIDEO,
    TILEFINCH_EVENT_FILE_INPUT,
    TILEFINCH_EVENT_PAGE_SCRIPTS,
    TILEFINCH_EVENT_FRAME_SCRIPTS,
    TILEFINCH_EVENT_DRAFT_LOSS
} TilefinchEventKind;
typedef enum {
    TILEFINCH_MEDIA_PLAY, TILEFINCH_MEDIA_LOAD, TILEFINCH_MEDIA_PAUSE, TILEFINCH_MEDIA_SEEK
} TilefinchMediaCommand;
typedef enum {
    TILEFINCH_PLAYER_LOADING, TILEFINCH_PLAYER_PLAYING, TILEFINCH_PLAYER_PAUSED,
    TILEFINCH_PLAYER_ENDED, TILEFINCH_PLAYER_FAILED
} TilefinchPlayerState;
typedef struct {
    TilefinchEventKind kind;
    uint64_t request_id;
    const char *message; /* static, only for MEDIA_UNAVAILABLE */
    char url[TILEFINCH_URL_CAPACITY];
    char filename[128]; /* untrusted suggestion, not a path */
    TilefinchMediaCommand command;
    double seconds; /* media seek */
} TilefinchEvent;
bool tilefinch_view_poll_event(TilefinchView *view, TilefinchEvent *event);
/* Zero once an offered request has expired, been cancelled or answered. */
uint64_t tilefinch_view_pending_request(TilefinchView *view);
bool tilefinch_view_answer_link(TilefinchView *view, uint64_t request_id, bool follow);

/* Accept only when the frontend owns the action; this does not itself
   write a download or play media. Media URLs are untrusted, never forward
   browser credentials. Script answers apply only to the current load.
   DRAFT_LOSS has no page data. Accept resumes only the held operation;
   decline keeps the page. A failed resume also consumes the answer. */
bool tilefinch_view_answer_request(TilefinchView *view, uint64_t id, bool accept);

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

/* Back/Forward normally fetch their target. For your own local documents,
   peek then resupply the HTML for that exact URL. Failed restoration
   leaves the previous page and history cursor intact. */
bool tilefinch_view_history(TilefinchView *view, bool forward);
bool tilefinch_view_history_target(const TilefinchView *view, bool forward,
                                  char *url, size_t capacity);
bool tilefinch_view_history_html(TilefinchView *view, bool forward,
                                const char *expected_url,
                                const char *html, size_t length);

/* Local HTML read under the same byte and memory limits as the view.
   Pass a trusted host file path, never a page-supplied path. */
bool tilefinch_view_load_html_file(TilefinchView *view, const char *url, const char *path);
bool tilefinch_view_history_html_file(TilefinchView *view, bool forward,
                                     const char *expected_url, const char *path);

/* Draw single-line UI text with the view's local sans font, without borrowing
   engine glyphs. UTF-8 byte length up to 16 KiB; pixel size 1..128.
   Width returns zero for invalid input. Drawing clips to the supplied writable
   RGB565 rectangle. Origin and baseline are relative to its top left. */
typedef struct {
    uint16_t *pixels;
    int width, height;
    size_t stride_pixels;
} TilefinchSurface;
int tilefinch_view_text_width(TilefinchView *view, const char *text,
                              size_t length, unsigned size_px);
bool tilefinch_view_draw_text(TilefinchView *view, TilefinchSurface surface,
                              int x, int baseline, uint16_t color,
                              const char *text, size_t length, unsigned size_px);

/* Notify interaction with native controls. Consume a pending media notice
   once (static storage), or NULL if there is none. */
void tilefinch_view_note_user_input(TilefinchView *view);
const char *tilefinch_view_take_unsupported_media(TilefinchView *view);

typedef enum {
    TILEFINCH_POINTER_MOVE,
    TILEFINCH_POINTER_DOWN,
    TILEFINCH_POINTER_UP,
    TILEFINCH_POINTER_CANCEL
} TilefinchPointer;
/* Device-independent input for controllers, pointing devices and scroll
   wheels. Directional focus is spatial; ARROW offers a key to the page
   before applying the same fallback. Coordinates are content pixels. */
typedef enum {
    TILEFINCH_INPUT_POINTER = 1, TILEFINCH_INPUT_FOCUS_AT,
    TILEFINCH_INPUT_NEXT, TILEFINCH_INPUT_PREVIOUS,
    TILEFINCH_INPUT_SPATIAL, TILEFINCH_INPUT_ARROW, TILEFINCH_INPUT_SCROLL
} TilefinchInputKind;
typedef enum {
    TILEFINCH_UP, TILEFINCH_DOWN, TILEFINCH_LEFT, TILEFINCH_RIGHT
} TilefinchDirection;

typedef struct {
    TilefinchInputKind kind;
    TilefinchPointer phase;
    TilefinchDirection direction;
    int x, y; /* SCROLL uses y for the signed vertical delta. */
} TilefinchPageInput;
/* Split dispatch for native frontends that own activation prompts and
   schedule painting separately. Outputs are optional. */
bool tilefinch_view_dispatch_input(TilefinchView *view, const TilefinchPageInput *input,
                                   bool *activate, bool *changed);
bool tilefinch_view_input(TilefinchView *view, const TilefinchPageInput *input);
/* Coordinates are relative to the content area, excluding native chrome. */
bool tilefinch_view_pointer(TilefinchView *view, TilefinchPointer phase, int x, int y);
/* One primary contact in content pixels; a vertical drag cancels the tap. */
bool tilefinch_view_touch(TilefinchView *view, TilefinchPointer phase, int x, int y);
typedef enum {
    TILEFINCH_KEY_TAB, TILEFINCH_KEY_ENTER, TILEFINCH_KEY_BACKSPACE, TILEFINCH_KEY_DELETE,
    TILEFINCH_KEY_UP, TILEFINCH_KEY_DOWN, TILEFINCH_KEY_LEFT, TILEFINCH_KEY_RIGHT,
    TILEFINCH_KEY_PAGE_UP, TILEFINCH_KEY_PAGE_DOWN, TILEFINCH_KEY_HOME, TILEFINCH_KEY_END,
    TILEFINCH_KEY_SELECT_ALL, TILEFINCH_KEY_ESCAPE
} TilefinchKey;
bool tilefinch_view_key(TilefinchView *view, TilefinchKey key, bool shift);
/* Standalone SDK editing limit, including the existing value, excluding NUL. */
#define TILEFINCH_FIELD_BYTE_LIMIT 4096u
/* Selection in the focused field, UTF-8 byte offsets. The host owns
   clipboard I/O. Copy refuses sensitive fields; paste via insert_text. */
bool tilefinch_view_select(TilefinchView *view, size_t anchor, size_t caret);
bool tilefinch_view_copy_selection(TilefinchView *view, char *output, size_t capacity);
/* Host shows preedit; commit targets only the original field. */
bool tilefinch_view_begin_composition(TilefinchView *view);
bool tilefinch_view_end_composition(TilefinchView *view, const char *commit, size_t length);
bool tilefinch_view_scroll(TilefinchView *view, int dy);
bool tilefinch_view_focus(TilefinchView *view, bool forward);
bool tilefinch_view_activate(TilefinchView *view);
bool tilefinch_view_insert_text(TilefinchView *view, const char *utf8, size_t length);
bool tilefinch_view_backspace(TilefinchView *view);

/* Check before passing the library any structures. Exact version and
   representative sizes are a mismatch guard, not an ABI guarantee. */
#define TILEFINCH_COMPATIBLE(required) \
    tilefinch_check_api(TILEFINCH_EMBED_API_VERSION, (required), \
        sizeof(TilefinchViewConfig), sizeof(TilefinchHostServices), \
        sizeof(TilefinchStep), sizeof(TilefinchEvent))

#ifdef __cplusplus
}
#endif
#endif
