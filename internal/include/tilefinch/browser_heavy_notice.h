#ifndef TILEFINCH_BROWSER_HEAVY_NOTICE_H
#define TILEFINCH_BROWSER_HEAVY_NOTICE_H

#include <stdbool.h>

#include "tilefinch/js_runtime.h"
#include "tilefinch/runtime_types.h"

/*
 * Which heavy-page notice a frontend shows next
 * (src/psp_app/psp_app_heavy.c, docs/USER_GUIDE.md "Heavy pages"), kept
 * free of firmware state so the order is a host test. The poll weighs the
 * page (ScriptHeavyState, the top-level realm's) and its frames
 * (NavigationHeavyFrames) and passes what it has already said for this
 * page; the caller does what the answer names and records it.
 */
typedef struct {
    /* The page's own notice (offer, OVER explanation or Heavy pages
       status) has been shown for this page. */
    bool offer_shown;
    /* The page-scripts status, and its low-memory follow-up. */
    bool status_shown;
    bool low_memory_shown;
    /* The frame offer has been shown for this page. */
    bool frame_offer_shown;
    /* The screen: the page, or the heavy offer's own screen (open for the
       page, or for its frames). Any other screen gets no notice. */
    bool on_page;
    bool on_offer;
    bool offer_is_frames;
    /* The site's own heavy policy is Run (session or Always allowance). */
    bool site_runs;
    /* An app shell's grace period is over. */
    bool shell_settled;
    /* The scripts-off offer is standing. */
    bool scripts_off_offer_open;
} BrowserHeavyNoticeInput;

typedef enum {
    BROWSER_HEAVY_NOTICE_NONE = 0,
    /* Answer the page's held scripts Run without asking (site allowed). */
    BROWSER_HEAVY_NOTICE_RUN_SILENTLY,
    /* Open the page's offer. */
    BROWSER_HEAVY_NOTICE_OFFER,
    /* Answer the page's held scripts No and explain why they cannot fit;
       REPLACE_OFFER does so over the page's open offer. */
    BROWSER_HEAVY_NOTICE_OVER_REFUSE,
    BROWSER_HEAVY_NOTICE_OVER_REPLACES_OFFER,
    /* Explain the page's refused oversized scripts (nothing held). */
    BROWSER_HEAVY_NOTICE_OVER,
    /* Heavy pages = Basic view refused the page's big scripts. */
    BROWSER_HEAVY_NOTICE_SETTING_REFUSED,
    /* Open the frame offer: a frame on the page holds a large script. */
    BROWSER_HEAVY_NOTICE_FRAME_OFFER,
    /* The page-scripts status, and its low-memory follow-up. */
    BROWSER_HEAVY_NOTICE_SCRIPTS_STATUS,
    BROWSER_HEAVY_NOTICE_LOW_MEMORY
} BrowserHeavyNotice;

/* Nothing is left to say for this page, so the poll need not weigh it:
   the page's notice and the frame offer have both been shown, and the
   status either was not or its follow-up was too. */
bool browser_heavy_notice_done(const BrowserHeavyNoticeInput *input);

/* The next notice. `frames` may be NULL (no frame is asked about). The
   page's own notice comes first; the frame offer follows once the page is
   showing again, so a page whose own scripts were refused (OVER) still
   offers its held frames. */
BrowserHeavyNotice browser_heavy_notice_next(const BrowserHeavyNoticeInput *input,
                                     const ScriptHeavyState *page,
                                     const NavigationHeavyFrames *frames);

#endif
