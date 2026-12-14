/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_PAGE_TOOLS_H
#define TILEFINCH_PAGE_TOOLS_H

/* Optional page inspection, tabs, history, reading, selection and UI text. */
#include "tilefinch/view.h"

#ifdef __cplusplus
extern "C" {
#endif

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

#define TILEFINCH_TAB_LIMIT 5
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

typedef struct {
    size_t count, selected; /* zero-based index when count != 0 */
    bool truncated, wrapped;
    char query[TILEFINCH_FIND_QUERY_LIMIT + 1]; /* current query, including when restoring a tab */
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

#ifdef __cplusplus
}
#endif

#endif
