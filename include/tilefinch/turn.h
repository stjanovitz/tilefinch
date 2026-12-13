/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_TURN_H
#define TILEFINCH_TURN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TILEFINCH_URL_CAPACITY 2048
#define TILEFINCH_FIND_QUERY_LIMIT 96u

/* Common values for the complete step and independently scheduled phases. */
typedef enum {
    TILEFINCH_NAV_IDLE,
    TILEFINCH_NAV_LOADING,
    TILEFINCH_NAV_SUCCEEDED,
    TILEFINCH_NAV_FAILED,
    TILEFINCH_NAV_CANCELLED
} TilefinchNavigation;

/* What a pending navigation is doing, for the frontend's loading status:
   no response yet; the document arriving; the page's scripts running once
   it has arrived (or while the parser waits on them after the last byte);
   the rest of the load (building, laying out, committing). Over one load
   it goes CONNECTING, RECEIVING, then RUNNING_SCRIPTS once a script has
   run; a load whose first script runs after its last byte shows
   FINISHING before RUNNING_SCRIPTS. It never goes back to an earlier
   network phase. */
typedef enum {
    TILEFINCH_NAVIGATION_PHASE_CONNECTING = 0,
    TILEFINCH_NAVIGATION_PHASE_RECEIVING,
    TILEFINCH_NAVIGATION_PHASE_RUNNING_SCRIPTS,
    TILEFINCH_NAVIGATION_PHASE_FINISHING
} TilefinchNavigationPhase;

typedef enum {
    TILEFINCH_SCHEDULE_UNAVAILABLE, TILEFINCH_SCHEDULE_CLEAN,
    TILEFINCH_SCHEDULE_SUSPENDED, TILEFINCH_SCHEDULE_RUNNABLE
} TilefinchSchedule;
typedef struct {
    uint64_t started_us;
    /* In paused-out time: the clock less paused_us. */
    uint64_t progress_us;
    uint64_t paused_us;
    size_t progress_units;
} TilefinchNavigationClock;

/* Only the call that retires a transfer publishes its id. */
typedef enum {
    TILEFINCH_TRANSFER_NONE, TILEFINCH_TRANSFER_STOPPED,
    TILEFINCH_TRANSFER_FILE, TILEFINCH_TRANSFER_VIDEO
} TilefinchTransferResult;
typedef struct {
    TilefinchTransferResult result;
    uint32_t id, next_id;
} TilefinchTransfer;

/* Read-only RGB565 snapshot of a streaming destination. */
typedef struct {
    const uint16_t *pixels;
    size_t pixel_count;
    int scroll_y;
    int maximum_scroll_y;
    /* Where the preview's laid-out content ends; below it, and in tiles
       not yet rasterized, the frame shows a checkerboard. */
    int content_end_y;
    /* The pending document's viewport height in CSS pixels. */
    int viewport_height;
    /* Every visible tile is rasterized. */
    bool complete;
    bool ready;
    /* The reader's screen of the preview shows no text or decoded image
       but the preview holds some further down, and the reader has not
       paged since: a frontend may say that a page press reaches it. */
    bool reading_hint;
} TilefinchPreview;

#endif
