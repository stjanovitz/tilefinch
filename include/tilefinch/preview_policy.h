#ifndef TILEFINCH_PREVIEW_POLICY_H
#define TILEFINCH_PREVIEW_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * When a streaming document's load preview is (re)built, and how deep.
 *
 * Pure state machine: the document stream feeds it what has arrived and
 * where the reader is, asks for a decision at each parser checkpoint, and
 * reports how each attempt ended. The stream keeps the DOM and stylesheet
 * gates (a usable prefix, a current stylesheet, visible pixels, memory);
 * this decides only whether a layout is worth spending.
 *
 *   NONE -------- painted --------> FIRST_SCREEN  (first screen not filled)
 *     |                                  | painted and filled, or out of
 *     |                                  v refreshes
 *     +--------- painted, filled ---> SETTLED
 *   FIRST_SCREEN, SETTLED --- reader scrolled ---> FOLLOWING
 *   any ------------------- given up (memory) ---> ABANDONED
 *
 * A failed attempt leaves the phase unchanged. An attempt that laid out
 * but showed nothing in the viewport (empty) also leaves it unchanged, and
 * backs the next first-screen attempt off (see below).
 */

/* Rebuilds of a first screen that is still filling in. */
#define PREVIEW_POLICY_REFRESH_LIMIT 3u
/* Body growth that makes such a rebuild worthwhile. */
#define PREVIEW_POLICY_REFRESH_BYTES (16u * 1024u)
/* Previews built to follow a reader, per navigation: each lays the document
   out from the top again. */
#define PREVIEW_POLICY_EXTENSION_LIMIT 24u
/* A preview that already covers everything parsed follows the reader only
   once this much more body has been parsed and at least the current
   element requirement (initially the minimum below) of rendering elements
   has closed. Bytes alone are not content: inline <style> and hidden menus
   can run for tens of kilobytes. */
#define PREVIEW_POLICY_EXTENSION_BYTES (4u * 1024u)
#define PREVIEW_POLICY_EXTENSION_ELEMENTS 32u
#define PREVIEW_POLICY_EXTENSION_ELEMENTS_LIMIT 4096u
/* After an empty first-screen attempt (the viewport held only boxes, image
   slots the stream does not count as content, or nothing, or it held image
   slots above text and the compositor declined it), the next one
   waits for this many more rendering elements, doubled by each further
   empty attempt, or for the parsed body to double. Re-laying out the same
   prefix shows the same nothing: a large inline script or JSON blob can add
   megabytes without a single element, and every attempt is a layout from
   the top plus the stylesheet fingerprint. An empty attempt that already
   laid out past the first screen (truncated at its limit) is laid out once
   more at the refresh depth (three screens), at the next checkpoint and
   without a wait, and from then on every first-screen attempt goes that
   deep: content the cut left out can still paint into the first screen
   (cnn.com's headline is an absolutely positioned link whose static
   position follows a 320 px video, so a 408 px cut drops it). A covered
   empty attempt at that depth waits for the body to double: what follows
   flows below the screen. */
#define PREVIEW_POLICY_EMPTY_ELEMENTS 128u
#define PREVIEW_POLICY_EMPTY_ELEMENTS_LIMIT (64u * 1024u)
/* After any attempt ends, no extension starts until the stream has had
   this many times that attempt's cost (layout, retained copy, raster and
   compose). Each extension lays the document out from the top, and the
   parser does not run during it: a reader at the preview's edge otherwise
   gets a layout after every few kilobytes and the parser never gets ahead.
   Extension layouts then take at most a third of the following phase,
   whatever the reader does. */
#define PREVIEW_POLICY_EXTENSION_REST 2u
/* Admitted checks (past the stream's cheap gates) without new input. */
#define PREVIEW_POLICY_CHECK_LIMIT 4u

typedef enum {
    PREVIEW_PHASE_NONE = 0,
    PREVIEW_PHASE_FIRST_SCREEN,
    PREVIEW_PHASE_SETTLED,
    PREVIEW_PHASE_FOLLOWING,
    PREVIEW_PHASE_ABANDONED
} PreviewPhase;

typedef enum {
    PREVIEW_ACTION_NONE = 0,
    /* The first preview. */
    PREVIEW_ACTION_FIRST,
    /* The first screen again, from more of the document. */
    PREVIEW_ACTION_REFRESH,
    /* Deeper, to follow the reader. */
    PREVIEW_ACTION_EXTEND
} PreviewAction;

typedef struct {
    PreviewPhase phase;
    /* An attempt is in progress (between started and painted/failed). */
    bool building;
    unsigned refreshes;
    unsigned extensions;
    unsigned checks;
    /* Parsed bytes when the last attempt started. */
    size_t attempt_bytes;
    /* Rendering elements the next extension needs, once the live preview
       covers everything parsed: doubled when one laid out no more content,
       reset when one did. */
    size_t extension_elements;
    /* The stream's gates refused the last extension (the stylesheet could
       not follow, say); the next waits for more body, at these bytes. */
    bool refused;
    size_t refused_bytes;
    /* Empty first-screen attempts, and where the last one was. */
    unsigned empty_attempts;
    size_t empty_elements;
    size_t empty_bytes;
    size_t empty_wait_elements;
    /* A covered empty attempt asked for first screens laid out to the
       refresh depth; the next attempt, the first that deep, comes without
       the empty wait. */
    bool deep_first;
    bool deep_retry;
    /* When the attempt in progress started, and before when no extension
       starts (PREVIEW_POLICY_EXTENSION_REST). */
    uint64_t attempt_started_us;
    uint64_t rest_until_us;
} PreviewPolicy;

typedef struct {
    /* The monotonic clock at this checkpoint. */
    uint64_t now_us;
    size_t parsed_bytes;
    /* Closed elements that can draw (not style, script, link, meta,
       template). */
    size_t closed_content_elements;
    int reader_y;
    int viewport_height;
    /* Depth of a preview that is not following anyone: the viewport and
       the configured lookahead. */
    int base_limit_y;
    /* The retained preview on screen, if any. */
    bool live;
    bool live_truncated;
    int live_content_end_y;
    size_t live_closed_elements;
} PreviewPolicyInput;

typedef struct {
    PreviewAction action;
    /* Layout depth for the attempt. */
    int limit_y;
    /* Fresh input since the last admitted check (reopens the check cap). */
    bool fresh;
    /* A first-screen attempt shallower than the refresh depth: if it comes
       out empty and covered, the next one goes that deep. */
    bool deepens;
    /* An extension would be built but the last attempt's rest has not
       passed: the stream asks again when no bytes arrive. */
    bool resting;
    /* Why nothing is built (for validation logs); NULL when building. */
    const char *reason;
} PreviewDecision;

typedef struct {
    bool retained;
    int content_end_y;
    bool truncated;
    bool first_screen_filled;
} PreviewPaintResult;

void preview_policy_init(PreviewPolicy *policy);
/* Input-driven transitions: a reader who scrolled is being followed. */
void preview_policy_observe(PreviewPolicy *policy,
                            const PreviewPolicyInput *input);
PreviewDecision preview_policy_decide(const PreviewPolicy *policy,
                                      const PreviewPolicyInput *input);
/* The stream's cheap gates passed for this decision. */
void preview_policy_note_check(PreviewPolicy *policy,
                               const PreviewDecision *decision);
/* The stream's costly gates refused this decision: following the reader
   again waits for more body rather than repeating them on every feed. */
void preview_policy_refused(PreviewPolicy *policy,
                            const PreviewDecision *decision,
                            size_t parsed_bytes);
/* A structural checkpoint (head or body closed): checks may run again. */
void preview_policy_reopen_checks(PreviewPolicy *policy);
/* now_us: the monotonic clock. Each outcome below takes it too: the time
   since the attempt started is its cost, and the next extension rests
   PREVIEW_POLICY_EXTENSION_REST times that. */
void preview_policy_attempt_started(PreviewPolicy *policy,
                                    const PreviewDecision *decision,
                                    size_t parsed_bytes, uint64_t now_us);
/* previous_content_end_y: the live preview's, before this one (0 if none). */
void preview_policy_painted(PreviewPolicy *policy,
                            const PreviewDecision *decision,
                            const PreviewPaintResult *result,
                            int previous_content_end_y, uint64_t now_us);
void preview_policy_failed(PreviewPolicy *policy, uint64_t now_us);
/* The attempt laid out but nothing in the viewport could be shown.
   closed_content_elements: the input's, when the attempt was decided;
   covered: the layout reached its limit (its flow covers the first
   screen). */
void preview_policy_empty(PreviewPolicy *policy,
                          const PreviewDecision *decision,
                          size_t closed_content_elements, bool covered,
                          uint64_t now_us);
void preview_policy_abandon(PreviewPolicy *policy);
/* Nothing has been painted or attempted, and more may still be. */
bool preview_policy_awaiting_first(const PreviewPolicy *policy);

#endif
