#ifndef TILEFINCH_EMBED_H
#define TILEFINCH_EMBED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Experimental source API, not a stable binary interface. Call all methods
   on the creating thread, without reentry. One view per host for now. */
#define TILEFINCH_EMBED_API_VERSION 1
typedef struct TilefinchView TilefinchView;

typedef struct {
    int width;
    int height;
    size_t memory_bytes;
    bool javascript;
    /* Optional local TrueType/OpenType fallback. The path only has to live
       through create; the font bytes are charged to the view's budget. */
    const char *sans_font_path;
} TilefinchViewConfig;

/* Defaults: 800x480, 32 MiB, JavaScript enabled. */
void tilefinch_view_config_init(TilefinchViewConfig *config);
TilefinchView *tilefinch_view_create(const TilefinchViewConfig *config,
                                   char *error, size_t error_capacity);
/* On success destroys the view. On failure it still owns resources; only
   error inspection and retrying destroy are valid after that. */
bool tilefinch_view_destroy(TilefinchView *view);
/* Borrowed until the next call that mutates the view. */
const char *tilefinch_view_error(const TilefinchView *view);

typedef enum {
    TILEFINCH_NAV_IDLE,
    TILEFINCH_NAV_LOADING,
    TILEFINCH_NAV_SUCCEEDED,
    TILEFINCH_NAV_FAILED,
    TILEFINCH_NAV_CANCELLED
} TilefinchNavigation;

typedef enum {
    TILEFINCH_PAINT_IDLE,
    TILEFINCH_PAINT_PENDING,
    TILEFINCH_PAINT_READY,
    TILEFINCH_PAINT_FAILED
} TilefinchPaint;

typedef struct {
    /* Native-endian RGB565. Copy/upload READY pixels before another mutating
       call. Keep your last presented copy on PENDING or FAILED. */
    const uint16_t *pixels;
    int width;
    int height;
    size_t stride_pixels;
} TilefinchFrame;

typedef struct {
    TilefinchNavigation navigation;
    bool navigation_changed;
    TilefinchPaint paint;
    TilefinchFrame frame;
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

/* Start HTTP(S) navigation, or commit caller-provided HTML synchronously.
   The byte buffer is borrowed for the call only. A second navigation is
   refused while one is pending; call cancel then step to settle it. */
bool tilefinch_view_navigate(TilefinchView *view, const char *url);
bool tilefinch_view_load_html(TilefinchView *view, const char *url,
                             const char *html, size_t length);
bool tilefinch_view_cancel(TilefinchView *view);

/* Back/Forward normally fetch their target. For your own local documents,
   peek then resupply the HTML for that exact URL. Failed restoration
   leaves the previous page and history cursor intact. */
bool tilefinch_view_history(TilefinchView *view, bool forward);
bool tilefinch_view_history_target(const TilefinchView *view, bool forward,
                                  char *url, size_t capacity);
bool tilefinch_view_history_html(TilefinchView *view, bool forward,
                                const char *expected_url,
                                const char *html, size_t length);

typedef enum {
    TILEFINCH_POINTER_MOVE,
    TILEFINCH_POINTER_DOWN,
    TILEFINCH_POINTER_UP,
    TILEFINCH_POINTER_CANCEL
} TilefinchPointer;
/* Coordinates are relative to the content area, excluding native chrome. */
bool tilefinch_view_pointer(TilefinchView *view, TilefinchPointer phase, int x, int y);
bool tilefinch_view_scroll(TilefinchView *view, int dy);
bool tilefinch_view_focus(TilefinchView *view, bool forward);
bool tilefinch_view_activate(TilefinchView *view);
bool tilefinch_view_insert_text(TilefinchView *view, const char *utf8, size_t length);
bool tilefinch_view_backspace(TilefinchView *view);

#ifdef __cplusplus
}
#endif
#endif
