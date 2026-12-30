/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_VIEW_H
#define TILEFINCH_VIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tilefinch/host.h"
#include "tilefinch/turn.h"
#include "tilefinch/view_limits.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Experimental source API, not a stable binary interface. Except for
   tilefinch_wake and documented worker ticket operations, call on one owner
   thread without reentry. Use explicit contexts or one
   standalone view, not both. Replay is process-exclusive. */
#define TILEFINCH_EMBED_API_VERSION 16
unsigned tilefinch_api_version(void);
bool tilefinch_check_api(unsigned version, unsigned required_features,
                         size_t config, size_t services, size_t step, size_t event);
enum {
    TILEFINCH_FEATURE_WASM = 1, TILEFINCH_FEATURE_WEBGL = 2,
    TILEFINCH_FEATURE_MEDIA_CAPTURE = 4, /* Bit 3 retired. */
    TILEFINCH_FEATURE_GIF = 16, TILEFINCH_FEATURE_REPLAY = 32,
    TILEFINCH_FEATURE_BUILTIN_HTTP = 64,
    TILEFINCH_FEATURE_DRAG_AND_DROP = 128,
    TILEFINCH_FEATURE_MULTITOUCH = 256,
    TILEFINCH_FEATURE_WINDOW_ACTIONS = 512,
    TILEFINCH_FEATURE_LOCAL_PAYLOADS = 1024,
    TILEFINCH_FEATURE_EXTENDED_CANVAS = 2048,
    TILEFINCH_FEATURE_LARGE_IMAGE_PRELOADS = 4096,
    TILEFINCH_FEATURE_BRIDGE = 8192,
    TILEFINCH_FEATURE_STREAMS = 16384,
    TILEFINCH_FEATURE_APPLICATION = 32768,
    TILEFINCH_FEATURE_SCHEDULING = 65536,
    TILEFINCH_FEATURE_APP_LIFECYCLE = 131072,
    TILEFINCH_FEATURE_DISPLAY = 262144,
    TILEFINCH_FEATURE_WEBP = 524288
};
/* Compiled modules, not a guarantee of hardware or host permissions. */
unsigned tilefinch_features(void);

typedef struct TilefinchView TilefinchView;
typedef struct TilefinchContext TilefinchContext;

/* A context owns the platform services and ONE content budget for up to
   two cooperative views (isolated sessions by default). Fixed control blocks are separate.
   The callback table is copied. Destroy all views before their context. */
TilefinchContext *tilefinch_context_create(size_t memory_bytes,
                                           const TilefinchHostServices *host);
bool tilefinch_context_destroy(TilefinchContext *context);
/* Optional, before first use. Like realloc, except that size zero always
   frees. Return max_align_t-aligned blocks and preserve the old block on
   refusal. Applies to context ledger allocations, not independent worker
   pools, host control blocks or allocations reserved as external bytes. */
bool tilefinch_context_set_allocator(TilefinchContext *context, void *arena,
    void *(*resize)(void *arena, void *block, size_t bytes));
/* Capture on the owner thread. A worker may copy and signal this value
   without retaining the context. No effect after destruction. Never
   signal from inside a host callback. Stop workers before unloading the
   library. */
typedef struct { uint64_t id; } TilefinchWaker;
TilefinchWaker tilefinch_context_waker(const TilefinchContext *context);
bool tilefinch_wake(TilefinchWaker waker);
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
   the enclosing view call. Do not reenter, or derive a path from a page URL. */
typedef enum {
    TILEFINCH_TAB_NETWORK, TILEFINCH_TAB_REFUSE, TILEFINCH_TAB_HTML, TILEFINCH_TAB_FILE
} TilefinchTabSource;
typedef TilefinchTabSource (*TilefinchTabResolver)(
    void *user, const char *url, const char **data, size_t *length);

enum {
    TILEFINCH_DOWNLOAD_NETWORK = 1,
    TILEFINCH_DOWNLOAD_GENERATED = 2
};

/* CSS media and matchMedia preferences, fixed for one view. No flags:
   coarse pointer, no hover, reduced motion, no contrast preference. */
enum {
    TILEFINCH_MEDIA_POINTER_FINE = 1,
    TILEFINCH_MEDIA_POINTER_NONE = 2,
    TILEFINCH_MEDIA_HOVER = 4,
    TILEFINCH_MEDIA_ADDITIONAL_COARSE = 8,
    TILEFINCH_MEDIA_ADDITIONAL_FINE = 16,
    TILEFINCH_MEDIA_ADDITIONAL_HOVER = 32,
    TILEFINCH_MEDIA_ALLOW_MOTION = 64,
    TILEFINCH_MEDIA_CONTRAST_MORE = 128,
    TILEFINCH_MEDIA_CONTRAST_LESS = 256,
    TILEFINCH_MEDIA_INVERTED_COLORS = 512
};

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
    /* Select desktop quotas independently of the initial dimensions. */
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
    /* Optional resource sizing hint, not a reservation or a second pool.
       Zero uses available memory at creation. Otherwise use at most this
       many bytes (16 MiB through the view/context budget) to size quotas. */
    size_t resource_budget_bytes;
    /* Opt in only on a touch-capable host. Requires FEATURE_MULTITOUCH. */
    bool multitouch;
    /* Leave the previous revision's tail padding alone. */
    unsigned char reserved[sizeof(size_t) - sizeof(bool)];
    /* Report user-activated HTTP(S) window.open as independent URLs.
       Requires TILEFINCH_FEATURE_WINDOW_ACTIONS. */
    bool handle_new_windows;
    /* Optional TILEFINCH_DOWNLOAD_* mask. Zero preserves handle_downloads
       (both or neither). Generated files require FEATURE_LOCAL_PAYLOADS. */
    size_t download_actions;
    /* Extend tab_source to explicit loads, ordinary link activations,
       reload and history. Only map exact trusted URLs. Never use a page
       URL as a path. NETWORK delegates, REFUSE never falls through. */
    bool resolve_pages;
    /* size_t alignment keeps this beyond the preceding version's padding. */
    size_t media_preferences;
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

/* Effective view policy, not remaining memory, a reservation or a guarantee
   that a particular page can use a facility. See tilefinch_context_memory
   for shared pool usage and tilefinch_features for build capabilities. */
typedef struct {
    int width, height;
    size_t memory_bytes, maximum_document_bytes;
    size_t maximum_images, maximum_image_bytes, maximum_decoded_image_bytes;
    size_t maximum_stylesheet_bytes, maximum_font_bytes;
    size_t maximum_scripts, maximum_script_bytes, maximum_script_file_bytes;
    unsigned canvas_width, canvas_height;
    size_t canvas_surface_bytes, canvas_publication_bytes;
    size_t download_actions;
    unsigned max_contacts;
    bool desktop, javascript, subresources, web_fonts;
    bool drag_and_drop, new_windows, confirm_departure, media, file_inputs;
} TilefinchViewInfo;
bool tilefinch_view_info_sized(const TilefinchView *view, TilefinchViewInfo *info, size_t size);
static inline bool tilefinch_view_info(const TilefinchView *view, TilefinchViewInfo *info)
{
    return tilefinch_view_info_sized(view, info, sizeof(*info));
}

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
    TILEFINCH_CHANGE_CAPTIONS = 4096,
    TILEFINCH_CHANGE_BRIDGE = 8192 /* poll, and re-check tilefinch_bridge_document */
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
   monotonic milliseconds (zero is valid); each tick admits at most TILEFINCH_MAX_STEP_MS
   of virtual time. A READY frame is the only output with a pixel pointer. */
TilefinchStep tilefinch_view_step(TilefinchView *view, unsigned elapsed_ms);
bool tilefinch_view_state(const TilefinchView *view, TilefinchViewState *state);
/* Copy the committed location; false and an empty buffer if unavailable. */
bool tilefinch_view_location(const TilefinchView *view, char *url, size_t capacity);

/* Copy the displayed title or focused link, without activating it. */
bool tilefinch_view_title(const TilefinchView *view, char *title, size_t capacity);
bool tilefinch_view_focused_link(const TilefinchView *view, char *url, size_t capacity);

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
/* Call once per attempted window close, not on each frame. With
   defer_draft_loss, ask the user before discarding edits or leaving a
   page that cancelled beforeunload after interaction. No ticket is held. */
bool tilefinch_view_should_confirm_close(TilefinchView *view);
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
    TILEFINCH_EVENT_DRAFT_LOSS,
    TILEFINCH_EVENT_NEW_WINDOW /* url only, no request ID or opener */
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
/* Generated downloads and Blob audio only. Borrowed until the next view
   mutation, including answering the request. Never interpret bytes as a path. */
bool tilefinch_view_request_bytes(TilefinchView *view, uint64_t id,
                                  const void **bytes, size_t *length);
bool tilefinch_view_answer_link(TilefinchView *view, uint64_t request_id, bool follow);

/* Accept only when the frontend owns the action; this does not itself
   write a download or play media. Media URLs are untrusted, never forward
   browser credentials. Script answers apply only to the current load.
   DRAFT_LOSS has no page data. Accept resumes only the held operation;
   decline keeps the page. A failed resume also consumes the answer. */
bool tilefinch_view_answer_request(TilefinchView *view, uint64_t id, bool accept);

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
/* Coordinates are relative to the content area, excluding native chrome.
   Send every MOVE: a pointer that rests while the view is stepped opens the
   menus the page shows under :hover. */
bool tilefinch_view_pointer(TilefinchView *view, TilefinchPointer phase, int x, int y);
/* One primary contact in content pixels; a vertical drag cancels the tap. */
bool tilefinch_view_touch(TilefinchView *view, TilefinchPointer phase, int x, int y);
/* Use instead of synthetic mouse events. Stable host IDs may include zero.
   Send one phase per changed contact. Cancel all when the surface loses focus. */
#define TILEFINCH_MAX_CONTACTS 5
bool tilefinch_view_contact(TilefinchView *view, uint64_t id, TilefinchPointer phase, int x, int y);
void tilefinch_view_cancel_contacts(TilefinchView *view);
/* Cancel any held mouse, primary touch and multi-contact gestures on focus loss. */
void tilefinch_view_cancel_input(TilefinchView *view);
typedef enum {
    TILEFINCH_KEY_TAB, TILEFINCH_KEY_ENTER, TILEFINCH_KEY_BACKSPACE, TILEFINCH_KEY_DELETE,
    TILEFINCH_KEY_UP, TILEFINCH_KEY_DOWN, TILEFINCH_KEY_LEFT, TILEFINCH_KEY_RIGHT,
    TILEFINCH_KEY_PAGE_UP, TILEFINCH_KEY_PAGE_DOWN, TILEFINCH_KEY_HOME, TILEFINCH_KEY_END,
    TILEFINCH_KEY_SELECT_ALL, TILEFINCH_KEY_ESCAPE
} TilefinchKey;
bool tilefinch_view_key(TilefinchView *view, TilefinchKey key, bool shift);
/* The longest text a field can hold, excluding NUL. The page's memory may
   allow less. Too long for an array on the stack. */
#define TILEFINCH_FIELD_BYTE_LIMIT 1048576u
/* Selection in the focused field, UTF-8 byte offsets; the page's scripts
   read and set the same one. The host owns clipboard I/O. Copy refuses
   sensitive fields and a buffer too small; paste via insert_text. */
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
