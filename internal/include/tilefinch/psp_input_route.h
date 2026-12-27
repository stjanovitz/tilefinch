#ifndef TILEFINCH_PSP_INPUT_ROUTE_H
#define TILEFINCH_PSP_INPUT_ROUTE_H

#include <stdbool.h>
#include <stdint.h>

#include "tilefinch/psp_ui.h"

/*
 * Where one button press goes while the browser thread is inside bounded
 * work and the input supervisor (the callback thread, or an owner-thread
 * checkpoint) receives it. Pure: the supervisor gathers its context, asks
 * for a route, and performs it.
 *
 * Who owns input is the supervisor's state:
 *  - a loading page: a navigation is pending. The browser loop stays live
 *    between pumps and acts on forwarded presses; the supervisor itself
 *    scrolls the preview and cancels the load. While the loop shows a menu,
 *    or has presses it has not taken yet, it gets every press (Circle
 *    included) so their order holds.
 *  - a page service: the committed page is borrowed by bounded work
 *    (runtime turn, raster). Native menus and the cursor may be handled
 *    first (priority); other presses queue for the page.
 *  - media: the native player's controls.
 * Optional work (a font batch, the rest of a provisional layout) yields to
 * input and reruns, with two exceptions for the rest of a provisional
 * layout: scrolling down while the reader waits at the bottom for that very
 * layout queues for the page, and other page scrolling is served by the
 * supervisor from the page already shown, so the layout keeps its progress.
 * Precedence below is the order of the checks in psp_input_route().
 */

typedef enum {
    PSP_INPUT_OWNER_PAGE_SERVICE = 0,
    PSP_INPUT_OWNER_LOADING_PAGE,
    PSP_INPUT_OWNER_MEDIA
} PspInputOwner;

typedef enum {
    /* The browser loop shows the page and has taken every forwarded press. */
    PSP_INPUT_LOOP_ON_PAGE = 0,
    /* It shows a menu or another native screen over the loading page. */
    PSP_INPUT_LOOP_IN_MENU,
    /* It has forwarded presses it has not taken yet. */
    PSP_INPUT_LOOP_BEHIND
} PspInputLoopState;

typedef struct {
    PspInputOwner owner;
    PspInputLoopState loop;
    uint32_t pressed;
    bool analog_active;
    /* The supervisor runs on the browser thread (a checkpoint). */
    bool owner_thread;
    /* The work in progress yields to any input and reruns. */
    bool optional_preemptible;
    /* That work lays out the screens the reader is waiting for at the
       bottom of the page: scrolling further down cannot move the page, so
       those presses wait for it rather than cancel it. */
    bool forward_awaited;
    /* The work lets the supervisor page the committed page while it runs
       (a provisional layout's completion, or a provisional relayout's
       build, which is not optional). */
    bool scroll_served;
    /* A native menu or cursor already took this press. */
    bool priority_handled;
    /* A cancellation is already in flight. */
    bool cancelling;
    bool acknowledge_busy;
    /* The player shows a highlighted scrub time (for example one chosen
       while a rewind rebuilds the decoder): Circle drops the highlight
       rather than stopping the video. */
    bool media_preview_active;
    /* Circle dismisses the chapter/track picker, not the media operation. */
    bool media_menu_open;
    /* Gamepad polling owns page buttons/nub even during a raster slice.
       HOME is handled independently; the held escape chord is consumed by
       the owner loop on its next pass. */
    bool page_gamepad_capture;
} PspInputRouteContext;

typedef enum {
    PSP_INPUT_ROUTE_NONE = 0,
    /* Cancel the optional work; queue the press for the page. */
    PSP_INPUT_ROUTE_YIELD,
    /* Already applied by the native menu or cursor. */
    PSP_INPUT_ROUTE_PRIORITY_DONE,
    /* To the browser loop's queue. */
    PSP_INPUT_ROUTE_FORWARD,
    /* Stop the work (Circle). */
    PSP_INPUT_ROUTE_CANCEL,
    /* The player's controls. */
    PSP_INPUT_ROUTE_MEDIA,
    /* Page the loading preview, or the committed page while its layout
       completes (L/R). D-pad Up/Down retains its ordinary focus intent. */
    PSP_INPUT_ROUTE_SCROLL,
    /* A cancellation is in flight: say it is still stopping. */
    PSP_INPUT_ROUTE_STILL_STOPPING,
    /* Hold for the committed page's controller. */
    PSP_INPUT_ROUTE_QUEUE_PAGE,
    /* Acknowledge as busy (Circle cancels). */
    PSP_INPUT_ROUTE_BUSY
} PspInputRoute;

#define PSP_INPUT_ROUTE_SCROLL_BUTTONS \
    (PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN)
#define PSP_INPUT_ROUTE_FORWARD_BUTTONS \
    (PSP_UI_BUTTON_PAGE_DOWN)
#define PSP_INPUT_ROUTE_MEDIA_BUTTONS \
    (PSP_UI_BUTTON_UP | PSP_UI_BUTTON_DOWN | PSP_UI_BUTTON_LEFT \
     | PSP_UI_BUTTON_RIGHT | PSP_UI_BUTTON_PAGE_UP | PSP_UI_BUTTON_PAGE_DOWN \
     | PSP_UI_BUTTON_CONFIRM | PSP_UI_BUTTON_MENU | PSP_UI_BUTTON_TOOLBAR)

/* Pages from here that the queue's leading page presses ask for (signed): a
   press of any other kind holds its place, and what follows it depends on it. */
static inline int psp_input_queued_page_presses(const uint32_t *queued,
                                                unsigned count)
{
    int pages = 0;
    for (unsigned i = 0; i < count; i++) {
        if (queued[i] == 0
            || (queued[i] & ~PSP_INPUT_ROUTE_SCROLL_BUTTONS) != 0) break;
        pages += (queued[i] & PSP_UI_BUTTON_PAGE_DOWN) != 0 ? 1 : -1;
    }
    return pages;
}

/* A light focus move can otherwise launch an arbitrarily expensive timer
   before the next direction is sampled. Reserve one short burst, not a
   sliding timeout: a held key must leave turns for the page. */
static inline bool psp_input_focus_burst(uint64_t *until, uint64_t now,
                                         PspUiAction action, bool bypass)
{
    bool move = action >= PSP_UI_ACTION_FOCUS_PREVIOUS
        && action <= PSP_UI_ACTION_FOCUS_RIGHT;
    if (bypass || (!move && action != PSP_UI_ACTION_NONE)) {
        *until = 0;
        return false;
    }
    if (*until == 0 && move) *until = now + 160000u;
    if (now < *until) return true;
    *until = 0;
    return false;
}

static inline PspInputRoute psp_input_route(const PspInputRouteContext *c)
{
    if (c == NULL) return PSP_INPUT_ROUTE_NONE;
    if (c->page_gamepad_capture && c->owner != PSP_INPUT_OWNER_MEDIA)
        return PSP_INPUT_ROUTE_NONE;
    bool scroll_only = c->loop != PSP_INPUT_LOOP_BEHIND
        && !c->analog_active && c->pressed != 0
        && (c->pressed & ~PSP_INPUT_ROUTE_SCROLL_BUTTONS) == 0;
    bool forward_queued = c->forward_awaited && !c->analog_active
        && (c->pressed & ~PSP_INPUT_ROUTE_FORWARD_BUTTONS) == 0;
    if (c->owner_thread && c->optional_preemptible
        && (c->pressed != 0 || c->analog_active)
        && !forward_queued && !(c->scroll_served && scroll_only))
        return PSP_INPUT_ROUTE_YIELD;
    if (c->priority_handled) return PSP_INPUT_ROUTE_PRIORITY_DONE;
    if (c->pressed == 0) return PSP_INPUT_ROUTE_NONE;
    bool loading = c->owner == PSP_INPUT_OWNER_LOADING_PAGE;
    bool media = c->owner == PSP_INPUT_OWNER_MEDIA;
    if (loading && c->loop != PSP_INPUT_LOOP_ON_PAGE)
        return PSP_INPUT_ROUTE_FORWARD;
    if (media && (c->media_preview_active || c->media_menu_open) && !c->cancelling
        && (c->pressed & PSP_UI_BUTTON_CANCEL) != 0)
        return PSP_INPUT_ROUTE_MEDIA;
    if ((c->pressed & PSP_UI_BUTTON_CANCEL) != 0 && !c->cancelling)
        return PSP_INPUT_ROUTE_CANCEL;
    /* Square belongs to the modal chooser, not the page's reload or the
       failed player's lower-quality recovery. Keep it live during decode. */
    if (media && c->media_menu_open && !c->cancelling
        && (c->pressed & PSP_UI_BUTTON_RELOAD) != 0)
        return PSP_INPUT_ROUTE_MEDIA;
    if (media && (c->pressed & PSP_INPUT_ROUTE_MEDIA_BUTTONS) != 0
        && !c->cancelling)
        return PSP_INPUT_ROUTE_MEDIA;
    if (loading && (c->pressed & PSP_INPUT_ROUTE_SCROLL_BUTTONS) != 0
        && !c->cancelling)
        return PSP_INPUT_ROUTE_SCROLL;
    if (c->scroll_served && scroll_only && !forward_queued && !c->cancelling)
        return PSP_INPUT_ROUTE_SCROLL;
    if (c->cancelling) return PSP_INPUT_ROUTE_STILL_STOPPING;
    if (c->owner == PSP_INPUT_OWNER_PAGE_SERVICE)
        return PSP_INPUT_ROUTE_QUEUE_PAGE;
    if (loading) return PSP_INPUT_ROUTE_FORWARD;
    return c->acknowledge_busy ? PSP_INPUT_ROUTE_BUSY : PSP_INPUT_ROUTE_NONE;
}

/*
 * Where the browser loop's button edges come from on one of its frames. A
 * supervised scope's callback-thread supervisor samples the same pad, so
 * each press must have one receiver:
 *  - PAD: no supervisor runs; the loop's own sample (and the latch).
 *  - FORWARDED: a supervised load; only what the supervisor forwarded
 *    (psp_navigation_cooperate_owner_frame).
 *  - REPLAYED: a supervised scope over the visible player that spans loop
 *    frames (a media open, including a long rewind's reopen and a queue
 *    entry's open). The supervisor takes every edge into its player copy
 *    and queues it (psp_ui_media_supervisor_press); the loop applies that
 *    queue to the player at the copy's refresh and at the scope's end. Its
 *    own sample keeps the stick and the held buttons only.
 */
typedef enum {
    PSP_INPUT_EDGES_PAD = 0,
    PSP_INPUT_EDGES_FORWARDED,
    PSP_INPUT_EDGES_REPLAYED
} PspInputLoopEdges;

static inline PspInputLoopEdges psp_input_loop_edges(
    bool supervised, bool navigation_pending, bool media_scope)
{
    if (!supervised) return PSP_INPUT_EDGES_PAD;
    if (navigation_pending) return PSP_INPUT_EDGES_FORWARDED;
    return media_scope ? PSP_INPUT_EDGES_REPLAYED : PSP_INPUT_EDGES_PAD;
}

#endif
