#ifndef TILEFINCH_CONTROLLER_H
#define TILEFINCH_CONTROLLER_H

#include <stdbool.h>
#include <stddef.h>

#include "tilefinch/navigation.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/request_context.h"

typedef enum {
    CONTROLLER_FOCUS_NONE,
    CONTROLLER_FOCUS_LINK,
    CONTROLLER_FOCUS_CONTROL,
    /* A pointer/touch hit on an ordinary rendered element. It is not added
       to sequential keyboard focus, but script-delegated click handlers must
       still be reachable on coarse-pointer devices. */
    CONTROLLER_FOCUS_POINTER
} ControllerFocusKind;

typedef enum {
    CONTROLLER_FOCUS_UP,
    CONTROLLER_FOCUS_DOWN,
    CONTROLLER_FOCUS_LEFT,
    CONTROLLER_FOCUS_RIGHT
} ControllerFocusDirection;

typedef enum {
    CONTROLLER_POINTER_MOVE = 1,
    CONTROLLER_POINTER_DOWN,
    CONTROLLER_POINTER_UP,
    CONTROLLER_POINTER_CANCEL
} ControllerPointerPhase;

#include "tilefinch/action_types.h"
typedef TilefinchAction ControllerAction;
typedef struct {
    uint32_t color;
    int offset;
    uint8_t alpha;
    uint8_t width;
    uint8_t style;
} ControllerFocusOutline;

typedef struct {
    NavigationSession *navigation;
    ControllerFocusKind focus_kind;
    size_t focus_index;
    size_t focus_moves;
    uint32_t focus_serial;
    size_t activations;
    size_t text_edits;
    /* The focused field's selection where no page script keeps one, in
       bytes, valid while edit_serial is focus_serial. */
    size_t edit_anchor;
    size_t edit_caret;
    uint32_t edit_serial;
    /* Always present: TILEFINCH_NO_TRACE is private to tilefinch_core, so a
       field it removed would shift every later field for the frontends that
       read this struct. Without tracing it simply stays zero. Public struct
       layouts must not depend on private defines; the PSP builds check this
       (src/abi_layout_probe.c). */
    uint64_t focus_outline_us;
    /* Indices are layout-generation local. Retain the DOM identity so a
       relayout between focus and activation cannot silently retarget input. */
    lxb_dom_node_t *focus_node;
    long focus_handle;
    char focus_link_url[NAVIGATION_URL_LIMIT];
    size_t focus_link_url_length;
    lxb_dom_node_t *pointer_hover_node;
    lxb_dom_node_t *pointer_down_node;
    long pointer_hover_handle;
    long pointer_down_handle;
    /* The innermost elements a press started on and its click goes to: the
       icon in a button, where the focus is the button. */
    long pointer_down_target;
    long pointer_click_target;
    /* The last shape a press found in an <svg>, which its release asks for
       again: valid for that point and content generation. */
    lxb_dom_node_t *shape_svg, *shape_node;
    int shape_x, shape_y;
    uint64_t shape_generation;
    int pointer_x;
    int pointer_y;
    int pointer_width;
    int pointer_height;
    int pointer_click_x;
    int pointer_click_y;
    int pointer_click_offset_x;
    int pointer_click_offset_y;
    /* Page time until the element under the pointer takes :hover (it rests)
       or :active (a press is held), 0 when neither is due, and the device
       point it rests at. */
    uint16_t pointer_state_ms;
    int pointer_rest_x, pointer_rest_y;
    bool pointer_down_active;
    bool pointer_click_pending;
#ifdef TILEFINCH_MULTITOUCH
    bool touch_click;
#endif
    bool pointer_resize_active;
    /* An Enter press whose keyup is still owed: X's keydown went to the
       page and its keyup follows the press's defaults (a form's submit).
       The realm is kept so a keyup is never sent to another page. */
    bool enter_release_pending;
    long enter_release_handle;
    const void *enter_release_runtime;
    uint8_t pointer_resize_mode;
    int pointer_resize_start_x;
    int pointer_resize_start_y;
    int pointer_resize_start_width;
    int pointer_resize_start_height;
    bool has_authored_focus_outline;
    /* The page moved or dropped the document's focus in a way that shows no
       indicator (:focus-visible). The next move still starts here. */
    bool focus_indicator_hidden;
    /* The last press was the cursor's, so script focus shows no indicator
       except in a text field. */
    bool pointer_modality;
    ControllerFocusOutline authored_focus_outline;
    uint64_t authored_focus_stylesheet_generation;
    size_t authored_focus_relayout_generation;
    int viewport_height;
    int focus_margin;
    /* Activation scratch, rebuilt immediately before every structured-media
       fallback. Candidate spans point into live DOM text and are never reused
       across activations because author script may destroy that storage. */
    MediaStructuredAudioIndex structured_audio;
    size_t structured_audio_matched_activations;
    size_t structured_audio_ambiguous_rejections;
} BrowserController;

typedef struct {
    bool editable;
    bool voice_allowed;
    bool keyboard_url_mode;
    bool multiline;
} ControllerTextInputInfo;

bool controller_init(BrowserController *controller,
                     NavigationSession *navigation);
bool controller_configure_viewport(BrowserController *controller,
                                   int viewport_height, int focus_margin);
bool controller_focus_next(BrowserController *controller);
bool controller_focus_previous(BrowserController *controller);
#ifdef TILEFINCH_LIBRARY_BRIDGE
bool controller_focus_dial(BrowserController *controller, bool forward, bool groups);
#endif
/* Moves through the retained, rendered focus map. Directional geometry is
   preferred; sequential focus order is the deterministic edge fallback. */
bool controller_focus_direction(BrowserController *controller,
                                ControllerFocusDirection direction);
/* Image command index or SIZE_MAX; never changes focus or scroll. */
size_t controller_image_target(const BrowserController *controller,
                               bool pointing, int device_x, int device_y);
const ImageResource *controller_inspectable_image(const DrawCommand *draw);
bool controller_focus_at(BrowserController *controller, int x, int y);
lxb_dom_node_t *controller_pointer_target(const BrowserController *controller);
/* Follow the document's focus after the page moved it to NODE (NULL: it
   dropped it), without events; REVEAL scrolls it into view as focus() does.
   Returns whether anything on screen may differ. */
bool controller_follow_page_focus(BrowserController *controller,
                                  lxb_dom_node_t *node, bool reveal);
ControllerFocusKind controller_inspect_at(const BrowserController *controller,
                                          int x, int y, size_t *index);
bool controller_link_url_at(const BrowserController *controller, size_t index,
                            char *url, size_t capacity);
bool controller_control_input_info(const ControlRegion *control, ControllerTextInputInfo *info);
/* Whether a sequential (forward or backward) or directional focus move
   reads only the page above region_end of a provisional layout, so the
   provisional layout gives it the complete layout's answer: every entry it
   can choose among lies in the layout's traversal prefix, nothing it could
   prefer lies past the region, and revealing the target stays inside it.
   relative selects controller_focus_next/previous (by forward), otherwise
   controller_focus_direction(direction). Reads only; moves nothing. */
bool controller_focus_move_within(const BrowserController *controller,
                                  bool relative, bool forward,
                                  ControllerFocusDirection direction,
                                  int region_end);
#ifdef TILEFINCH_MULTITOUCH
bool controller_contact(BrowserController *controller, unsigned id, ControllerPointerPhase phase,
                        int x, int y, bool tap, bool *claimed, bool *activate);
#endif
bool controller_pointer_event(BrowserController *controller,
                              ControllerPointerPhase phase,
                              int x, int y, bool *activate);
/* Page time passes: a pointer that has rested, or a press that is held, gives
   the element under it :hover or :active. Costs nothing while neither is
   due (pointer_state_ms). */
bool controller_advance_pointer(BrowserController *controller,
                                unsigned elapsed_ms);
/* Dispatch the click synthesized by a completed pointer down/up pair without
   applying keyboard/controller default actions such as form submission. */
bool controller_commit_pointer_click(BrowserController *controller);
void controller_pointer_discard_click(BrowserController *controller);
bool controller_focus_node(BrowserController *controller,
                           lxb_dom_node_t *node);
/* Resolve the retained semantic focus while its document is unchanged. */
long controller_file_target(const BrowserController *controller);
bool controller_is_file_input(lxb_dom_node_t *node);
lxb_dom_node_t *controller_focused_node(
    const BrowserController *controller);
/* Restore focus after controller-side state is rebuilt without dispatching a
   duplicate DOM focus event or counting a user move. */
bool controller_restore_focus_node(BrowserController *controller,
                                   lxb_dom_node_t *node);
/* Rebind the retained semantic focus to the current layout generation without
   dispatching DOM events, revealing the target, or counting a user move. */
bool controller_rebind_focus(BrowserController *controller);
/* Resolve a retained link focus against the current layout generation without
   firing DOM focus events or counting a user focus move. */
bool controller_focused_link_region(
    const BrowserController *controller, const LinkRegion **link);
/* The focused element's rect where the reader sees it, in document
   coordinates: moved by the scroll containers around it, and pinned to the
   viewport when it is viewport-fixed. */
bool controller_focused_rect(const BrowserController *controller,
                             int *x, int *y, int *width, int *height);
/* The overflow clips around the focused element (those it does not escape
   as positioned content), in controller_focused_rect's coordinates. Only
   the axes reported in clipped_x/clipped_y are bounded. */
bool controller_focused_clip(const BrowserController *controller,
                             int *left, int *top, int *right, int *bottom,
                             bool *clipped_x, bool *clipped_y);
/*
 * Returns the live authored focus outline only when focus can be represented
 * as a compositor overlay without changing any retained layout/paint field.
 */
bool controller_focused_outline_style(
    BrowserController *controller, ControllerFocusOutline *outline);
bool controller_activate(BrowserController *controller,
                         ControllerAction *action);
/* Inspect a focused link without dispatching a page click or starting I/O. */
bool controller_focused_link_url(const BrowserController *controller,
                                 char *url, size_t capacity);
bool controller_focused_download_url(BrowserController *controller,
                                     char *url, size_t capacity);
/* Bounded selectedness snapshot, by option ordinal rather than value (values
   may be duplicated). Neither mode dispatches input. Zero means inapplicable
   or a successful unchanged restore; a changed restore returns the count.
   SIZE_MAX means write refusal: the unpublished candidate must be discarded. */
size_t controller_select_history(lxb_dom_node_t *select, char *state,
                                 size_t length, bool restore);
/* Read only an explicitly modified selection, not authored defaults. */
size_t controller_select_history_edited(lxb_dom_node_t *select, char *state,
                                       size_t length);
/* Basic retains single-select forms. Remember the edited option's value,
   not its position; ambiguous or removed values leave authored selection. */
uint64_t controller_select_history_choice(lxb_dom_node_t *select);
uint64_t controller_select_history_order(lxb_dom_node_t *select);
size_t controller_select_restore_choice(lxb_dom_node_t *select, uint64_t choice);
/* The same current owning form used for native submission. */
lxb_dom_node_t *controller_control_form_owner(lxb_dom_node_t *node);
const char *controller_form_explicit_owner_id(lxb_dom_node_t *form,
                                              lxb_dom_node_t *root,
                                              size_t *length);
bool controller_form_control_has_owner(lxb_dom_node_t *control,
                                       lxb_dom_node_t *form,
                                       const char *explicit_id,
                                       size_t id_length);
bool controller_form_any_control(lxb_dom_node_t *form, const Stylesheet *sheet,
                                 bool (*predicate)(const Stylesheet *, lxb_dom_node_t *));
/* Once, when parsing ends: of the radio buttons of a group that markup
   checks, only the last stays checked. */
void controller_settle_parsed_radios(PocDocument *document);

/* User-activated playback for a page-level explicit declaration. This is the
   same resolution/CSP/probe-bound action as a src-less <video>, but carries
   no author media-node handle. */
/* The embed hop's media action: the current page's remembered own stream
   references (media_json_own_candidate), best first, resolved and checked
   against its CSP media-src as any page video is. False when there is
   none yet. */
bool controller_build_embed_media_action(
    BrowserController *controller, ControllerAction *action);
bool controller_build_document_media_action(
    BrowserController *controller, ControllerAction *action);
/* Build the HTML form default action. Set dispatch_submit_event only for a
   user activation; script requestSubmit() has already dispatched it. */
bool controller_build_form_action(
    BrowserController *controller, lxb_dom_node_t *form,
    lxb_dom_node_t *submitter, bool dispatch_submit_event,
    ControllerAction *action);
/* Edits of the focused field at its caret, over its selection. */
bool controller_insert_text(BrowserController *controller,
                            const char *utf8, size_t length);
bool controller_backspace(BrowserController *controller);
#ifdef TILEFINCH_HOST_VIEWS
/* For hosts with a physical keyboard or an IME. Offsets are UTF-8 bytes of
   the field's text; ANCHOR is where the selection began. */
typedef enum {
    CONTROLLER_CARET_LEFT,
    CONTROLLER_CARET_RIGHT,
    CONTROLLER_CARET_START,
    CONTROLLER_CARET_END,
    CONTROLLER_CARET_ALL /* selects the whole text */
} ControllerCaretMove;
bool controller_insert_composed(BrowserController *controller,
                                const char *utf8, size_t length);
bool controller_delete_forward(BrowserController *controller);
bool controller_select_text(BrowserController *controller, size_t anchor,
                            size_t caret);
bool controller_move_caret(BrowserController *controller,
                           ControllerCaretMove move, bool extend);
/* False, with an empty OUTPUT, when nothing is selected or it does not fit. */
bool controller_selected_text(BrowserController *controller, char *output,
                              size_t capacity);
#endif
bool controller_replace_text(BrowserController *controller,
                             const char *utf8, size_t length);
bool controller_text_value(const BrowserController *controller,
                           char *output, size_t capacity, size_t *length);
bool controller_text_input_info(
    const BrowserController *controller, ControllerTextInputInfo *info);
/* Whether the keyboard's Done on the focused field is Enter: the field is
   a single-line input that is the only field of its form blocking HTML
   implicit submission, and Enter would submit that form (the form's
   default button, if it has one, is not disabled). With two or more such
   fields Done only commits the text. Walks the form, so it is asked once,
   after Done, not on every refresh. */
bool controller_keyboard_done_submits(const BrowserController *controller);
bool controller_reveal_focus(BrowserController *controller);
bool controller_scroll_by(BrowserController *controller, int delta_y,
                          int viewport_height);
bool controller_scroll_settle(BrowserController *controller);
LayoutCursor controller_pointer_cursor(const BrowserController *controller);
LayoutScrollbarWidth controller_root_scrollbar_width(
    const BrowserController *controller);
bool controller_scroll_step(BrowserController *controller, int direction,
                            unsigned held_frames, int viewport_height);
/* Viewport height hidden behind fixed bars and stuck sticky bars at the top
   and bottom edges at scroll_y (CSS pixels); page steps subtract it. */
void controller_page_obstructions(const LayoutDocument *layout,
                                  int scroll_y, int viewport_width,
                                  int viewport_height, int *covered_top,
                                  int *covered_bottom);
/* The Page Up/Down step in CSS pixels from scroll_y: the viewport minus an
   eighth of overlap, shortened so content never passes unseen under pinned
   bars (never below a quarter of the viewport). Shared by loaded pages and
   the provisional preview. */
int controller_page_step(const LayoutDocument *layout,
                         const ViewportContext *viewport, int scroll_y,
                         int direction);
bool controller_scroll_page(BrowserController *controller, int direction,
                            int viewport_height);
/* The CSS pixels controller_scroll_page would move the document, read without
   the layout, so before pinned bars shorten it. Zero when a focused or hovered
   element could take the press instead. */
int controller_page_press_preview_step(const BrowserController *controller);
bool controller_scroll_to_top(BrowserController *controller,
                              int viewport_height);
bool controller_scroll_to_bottom(BrowserController *controller,
                                 int viewport_height);
/* Execute a controller action, reporting a chain that landed on a site
   adapter's address (navigation_load_request_handoff): the caller opens
   `adapter_redirect` when it comes back non-empty. */
bool controller_execute_action_handoff(
    BrowserController *controller, const ControllerAction *action,
    size_t maximum_bytes, long timeout_ms, char *adapter_redirect,
    size_t redirect_capacity);

#endif
