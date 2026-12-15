/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_SCHEDULING_H
#define TILEFINCH_SCHEDULING_H
#include "tilefinch/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Optional per-call policy. The clock is the host monotonic microsecond
   clock, not page time. input_pending must be cheap and non-reentrant. */
typedef struct {
    size_t struct_size;
    unsigned budget_us;
    bool (*input_pending)(void *user);
    void *user;
    uint64_t input_id; /* Optional host correlation tag, not proof of response. */
} TilefinchTurnOptions;

typedef enum {
    TILEFINCH_TURN_COMPLETE, TILEFINCH_TURN_TIME, TILEFINCH_TURN_INPUT,
    TILEFINCH_TURN_CLOCK_FAULT, TILEFINCH_TURN_INVALID
} TilefinchTurnStop;

typedef enum {
    TILEFINCH_PHASE_SETUP, TILEFINCH_PHASE_NAVIGATION, TILEFINCH_PHASE_RUNTIME,
    TILEFINCH_PHASE_IDLE, TILEFINCH_PHASE_PAINT, TILEFINCH_PHASE_SERVICES,
    TILEFINCH_PHASE_REPORT, TILEFINCH_PHASE_COUNT
} TilefinchTurnPhase;

typedef struct {
    size_t struct_size;
    TilefinchTurnStop stop;
    bool advanced;
    uint64_t elapsed_us, overrun_us;
    uint64_t phase_us[TILEFINCH_PHASE_COUNT];
    unsigned callbacks, bridge_callbacks;
    unsigned raster_tiles, idle_units;
    uint64_t longest_interval_us; /* Between samples, not necessarily one JS call. */
    TilefinchTurnPhase longest_phase;
    uint64_t input_id, document;
    uint64_t frame_sequence, ready_us; /* Per view; sequence zero without READY. */
} TilefinchTurnReport;

/* Set both struct_size fields to sizeof the structure. This is a soft
   admission limit, not preemption. When advanced is false no time or
   notices were consumed: retain elapsed time and retry after servicing
   input or obtaining a positive budget. A READY frame has normal lifetime. */
TilefinchStep tilefinch_view_step_budgeted(TilefinchView *view, unsigned elapsed_ms,
    const TilefinchTurnOptions *options, TilefinchTurnReport *report);

/* Use the same monotonic clock at capture, synchronous dispatch, submission
   and presentation. Correlate within one view; use unique nonzero input IDs. */
uint64_t tilefinch_view_clock_us(const TilefinchView *view);
typedef struct {
    uint64_t input_id, document, frame_sequence;
    uint64_t arrival_us, dispatch_us, handled_us, submitted_us, presented_us;
} TilefinchPresentation;
typedef struct {
    uint64_t queued_us, handler_us, to_frame_us, submit_us, display_us, total_us;
} TilefinchLatency;

/* Call only for an actually presented frame with verified feedback. Pass its
   saved report, not the latest step. Does not retain data or access the view. */
bool tilefinch_input_latency(const TilefinchTurnReport *report,
    const TilefinchPresentation *presentation, TilefinchLatency *latency);

/* Resume at first_row, copying exactly row_count rows into the original
   full-sized back buffer. changed describes this band in frame coordinates.
   Don't mutate the view or present the buffer until all bands are copied.
   If abandoned, discard the partial buffer or refill before reuse. */
bool tilefinch_frame_copy_rows(const TilefinchFrame *frame, TilefinchPixelFormat format,
    void *pixels, size_t pitch_bytes, size_t capacity, bool retained,
    int first_row, int row_count, TilefinchRect *changed);

#ifdef __cplusplus
}
#endif
#endif
