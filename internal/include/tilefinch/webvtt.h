#ifndef TILEFINCH_WEBVTT_H
#define TILEFINCH_WEBVTT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"

#define WEBVTT_WIRE_LIMIT (4u * 1024u * 1024u)
#define WEBVTT_CUE_LIMIT 2048u
/* A cue's visible text, in bytes with its terminator: the player's caption
   buffer (PSP_UI_MEDIA_SUBTITLE_TEXT_CAPACITY), enough for two rows of a
   script at two or three bytes per letter. Longer text is cut on a
   character boundary. */
#define WEBVTT_TEXT_CAPACITY 256u
#define WEBVTT_TEXT_POOL_LIMIT (128u * 1024u)

typedef struct WebVttDocument WebVttDocument;
typedef struct WebVttBuilder WebVttBuilder;

/* Incremental parsing keeps a multi-megabyte caption response out of the PSP
   heap. The retained document remains a fixed cue/index plus text-pool bound;
   minimum_time_us lets a track selected mid-video spend that bound on useful
   current and future cues.

   HTML <track>: require a WebVTT signature, skip non-cue blocks and
   respect the authored end time even for very short caption gaps. */
WebVttBuilder *webvtt_builder_create(
    Budget *budget, uint64_t minimum_time_us);
/* Generated timed text may be delivered without the signature and can
   optionally hold the previous caption across a short inter-cue gap.
   This is never the constructor for an authored HTML track. */
WebVttBuilder *webvtt_builder_create_generated(
    Budget *budget, uint64_t minimum_time_us, uint16_t bridge_ms);
bool webvtt_builder_feed(
    WebVttBuilder *builder, const unsigned char *bytes,
    size_t length);
/* True once the cue or text-pool bound refused a cue. No later cue is
   kept after that (the window ends at the last cue before the refusal), so
   the caller can stop the transfer and finish the builder. */
bool webvtt_builder_full(const WebVttBuilder *builder);
/* Finish consumes the builder, including on an empty result. Destroy is
   for cancellation or a failed feed. */
WebVttDocument *webvtt_builder_finish(
    WebVttBuilder *builder);
void webvtt_builder_destroy(WebVttBuilder *builder);

void webvtt_destroy(WebVttDocument *document);
const char *webvtt_text_at(
    const WebVttDocument *document, uint64_t time_us,
    size_t *cursor);
size_t webvtt_cue_count(
    const WebVttDocument *document);

/* The playback time range a document covers. start_us is the builder's
   minimum_time_us and end_us the end of its last retained cue. truncated
   means the cue or text-pool bound stopped retention there, so the resource
   holds later cues that need another window. */
typedef struct {
    uint64_t start_us;
    uint64_t end_us;
    bool truncated;
} WebVttWindow;
bool webvtt_window(const WebVttDocument *document, WebVttWindow *window);

typedef enum {
    WEBVTT_WINDOW_KEEP = 0,
    /* Playback is before the window: rebuild from the new position. */
    WEBVTT_WINDOW_RELOAD,
    /* A truncated window ends within lead_us of playback (or before it):
       fetch a later window while this one keeps showing. */
    WEBVTT_WINDOW_EXTEND
} WebVttWindowAction;
WebVttWindowAction webvtt_window_action(
    const WebVttDocument *document, uint64_t time_us,
    uint64_t lead_us);

/* Retry a failed extension without discarding the incumbent captions.
   Three attempts per retained window, separated by five monotonic seconds.
   Call only with no request in flight; zero-initialize on track/seek reset. */
typedef struct {
    uint64_t window_end_us;
    uint64_t attempted_us;
    unsigned attempts;
} WebVttRetry;
bool webvtt_retry_extension(WebVttRetry *retry,
    uint64_t window_end_us, uint64_t monotonic_us);

#endif
