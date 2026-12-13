#ifndef TILEFINCH_BROWSER_NAVIGATION_WATCHDOG_H
#define TILEFINCH_BROWSER_NAVIGATION_WATCHDOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tilefinch/turn.h"

/*
 * The navigation watchdog measures lack of progress, not just load time.
 * The load expires after
 * BROWSER_NAVIGATION_STALL_US without its progress counter moving (a stalled
 * module fetch was seen waiting 15 s), or at the absolute cap. The counter
 * is the load's progress_units plus its parser_progress_units: a parser
 * working through bytes the transport already delivered (its scripts and
 * their style checkpoints) is progress too. Input still
 * cancels at any time. Time the user spends answering a page's alert(),
 * confirm() or prompt(), or typing in the keyboard opened over the loading
 * page, is paused out: the load waits on the reader, not the network.
 */
#define BROWSER_NAVIGATION_STALL_US UINT64_C(30000000)
#define BROWSER_NAVIGATION_CAP_US UINT64_C(180000000)

typedef TilefinchNavigationClock BrowserWatchdog;

static inline void browser_watchdog_start(
    BrowserWatchdog *watchdog, uint64_t now_us, size_t units)
{
    watchdog->started_us = now_us;
    watchdog->progress_us = now_us;
    watchdog->paused_us = 0;
    watchdog->progress_units = units;
}

/* Leave PAUSED_US out of both the stall and the cap. */
static inline void browser_watchdog_pause(
    BrowserWatchdog *watchdog, uint64_t paused_us)
{
    watchdog->paused_us += paused_us;
}

/* Record the current progress counter; true once the load should be
   cancelled. Clocks are compared by elapsed time. */
static inline bool browser_watchdog_expired(
    BrowserWatchdog *watchdog, uint64_t now_us, size_t units)
{
    now_us = now_us - watchdog->started_us > watchdog->paused_us
        ? now_us - watchdog->paused_us : watchdog->started_us;
    if (units != watchdog->progress_units) {
        watchdog->progress_units = units;
        watchdog->progress_us = now_us;
    }
    return (now_us > watchdog->progress_us
            && now_us - watchdog->progress_us >= BROWSER_NAVIGATION_STALL_US)
        || now_us - watchdog->started_us >= BROWSER_NAVIGATION_CAP_US;
}

#endif
