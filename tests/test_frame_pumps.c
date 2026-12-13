#include "tilefinch/frame_pumps.h"

#include <stdio.h>
#include <string.h>

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
            return 1; \
        } \
    } while (0)

/* Pump pairs which can claim the same contended resource within one frame.
   Every entry is a stated decision. A new pump, a dropped yield, or a new
   resource claim changes the computed set and fails this test until the
   author either adds a yield relation or records the reason here. */
typedef struct {
    FramePumpId first;
    FramePumpId second;
    const char *reason;
} FramePumpOverlap;

static const FramePumpOverlap expected_overlaps[] = {
    /* Deliberate. */
    { FRAME_PUMP_PROVIDER_PRERESOLVE, FRAME_PUMP_PAGE_IDLE,
      "pre-resolution takes the first slice and page idle may continue one "
      "bounded slice after it" },
    { FRAME_PUMP_PROVIDER_PRERESOLVE, FRAME_PUMP_DEFERRED_IMAGE,
      "pre-resolution runs before the frame is presented; the image unit "
      "runs after the input response is already visible" },
    /* User-started foreground Memory Stick writers. Each is modal or
       explicitly requested, and none is optional work that could yield
       without stalling what the user asked for. */
    { FRAME_PUMP_UPDATE_SESSION, FRAME_PUMP_SCREENSHOT,
      "both user-started; the capture is four rows per frame" },
    { FRAME_PUMP_UPDATE_SESSION, FRAME_PUMP_OFFLINE_DOWNLOAD,
      "both user-started foreground transfers" },
    { FRAME_PUMP_SCREENSHOT, FRAME_PUMP_OFFLINE_DOWNLOAD,
      "both user-started; the capture is four rows per frame" },
};

static int test_policy_table(void)
{
    const char *defect = NULL;
    if (!frame_pumps_policy_valid(&defect)) {
        fprintf(stderr, "frame pump policy: %s\n", defect);
        return 1;
    }
    for (unsigned id = 0; id < FRAME_PUMP_COUNT; id++)
        CHECK(frame_pump_policy((FramePumpId) id) != NULL);
    CHECK(frame_pump_policy(FRAME_PUMP_COUNT) == NULL);
    return 0;
}

static int test_admission(void)
{
    FramePumpFrame frame = {0};
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0, 0));

    /* A fact named by the policy refuses; an unrelated fact does not. */
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE,
                             FRAME_FACT_INPUT_BUTTONS, 0));
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE,
                            FRAME_FACT_INPUT_INTENT, 0));
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE,
                             FRAME_FACT_INPUT_INTENT, 0));

    /* Cache restoration alone stays out of the association ladder. */
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE,
                            FRAME_FACT_NETWORK_WARMING, 0));
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_CACHE,
                             FRAME_FACT_NETWORK_WARMING, 0));
    /* An immediately opened native provider must not spend every frame on
       optional page idle and starve the worker it will need for its API. */
    frame_pumps_begin(&frame);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_PROVIDER_PRERESOLVE, 0,
                             FRAME_PUMP_BIT(FRAME_PUMP_TRANSPORT_PREPARE)));
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE, 0,
                             FRAME_PUMP_BIT(FRAME_PUMP_TRANSPORT_PREPARE)));
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_DEFERRED_IMAGE, 0,
                             FRAME_PUMP_BIT(FRAME_PUMP_TRANSPORT_PREPARE)));
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_TRANSPORT_PREPARE,
                            FRAME_FACT_NETWORK_WARMING, 0));
    frame_pumps_mark_ran(&frame, FRAME_PUMP_TRANSPORT_PREPARE);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS, 0, 0));
    frame_pumps_begin(&frame);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_TRANSPORT_PREPARE,
                             FRAME_FACT_INPUT_BUTTONS, 0));

    /* Yielding to pending work does not need that work to have run. */
    frame_pumps_begin(&frame);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0,
                             FRAME_PUMP_BIT(FRAME_PUMP_SCREENSHOT)));
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0, 0));
    /* Pending work the policy does not name is ignored. */
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE, 0,
                            FRAME_PUMP_BIT(FRAME_PUMP_SCREENSHOT)));

    /* Yielding to a consumed slice needs the slice, not the admission. */
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0, 0));
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE, 0, 0));
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0, 0));
    frame_pumps_mark_ran(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_PROVIDER_PRERESOLVE, 0, 0));
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE, 0, 0));
    /* A new frame forgets the slice. */
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE, 0, 0));

    /* A writer which started and finished inside this frame was never seen
       as pending. Its recorded slice alone defers restoration. */
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SCREENSHOT, 0, 0));
    frame_pumps_mark_ran(&frame, FRAME_PUMP_SCREENSHOT);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0, 0));

    /* A frame performs one Memory Stick operation and one long idle slice.
       These were contention the per-site predicates allowed by omission. */
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_OFFLINE_DOWNLOAD, 0, 0));
    frame_pumps_mark_ran(&frame, FRAME_PUMP_OFFLINE_DOWNLOAD);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE, 0, 0));
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS, 0, 0));
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0, 0));
    frame_pumps_mark_ran(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS, 0, 0));
    /* Expendable cache bodies wait for the required faces, not the reverse. */
    frame_pumps_begin(&frame);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_CACHE, 0,
                             FRAME_PUMP_BIT(FRAME_PUMP_BASELINE_FONTS)));
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0,
                            FRAME_PUMP_BIT(FRAME_PUMP_BASELINE_FONTS)));
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS, 0, 0));

    /* The font read yields only to a contending handshake. */
    frame_pumps_begin(&frame);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS,
                             FRAME_FACT_PRECONNECT_CONTENDS, 0));
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS,
                            FRAME_FACT_NETWORK_WARMING, 0));

    CHECK(!frame_pumps_admit(NULL, FRAME_PUMP_PAGE_IDLE, 0, 0));
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_COUNT, 0, 0));
    return 0;
}

static int test_order_is_observed(void)
{
    FramePumpFrame frame = {0};
    frame_pumps_begin(&frame);
    (void) frame_pumps_admit(&frame, FRAME_PUMP_OFFLINE_DOWNLOAD, 0, 0);
    (void) frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE, 0, 0);
    (void) frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE, 0, 0);
    (void) frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS, 0, 0);
    CHECK(frame.order_violations == 0);
    (void) frame_pumps_admit(&frame, FRAME_PUMP_SCREENSHOT, 0, 0);
    CHECK(frame.order_violations == 1);
    /* The count survives the frame so an exit report can publish it. */
    frame_pumps_begin(&frame);
    CHECK(frame.order_violations == 1);
    (void) frame_pumps_admit(&frame, FRAME_PUMP_SCREENSHOT, 0, 0);
    CHECK(frame.order_violations == 1);
    return 0;
}

/* A call site may only record a slice the policy admitted in this frame. */
static int test_slices_require_admission(void)
{
    FramePumpFrame frame = {0};
    frame_pumps_begin(&frame);
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SCREENSHOT, 0, 0));
    frame_pumps_mark_ran(&frame, FRAME_PUMP_SCREENSHOT);
    CHECK(frame.wiring_violations == 0);
    CHECK(frame.admissions[FRAME_PUMP_SCREENSHOT] == 1);
    CHECK(frame.slices[FRAME_PUMP_SCREENSHOT] == 1);

    /* Never asked. */
    frame_pumps_mark_ran(&frame, FRAME_PUMP_UPDATE_SESSION);
    CHECK(frame.wiring_violations == 1);
    /* Asked and refused. */
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_PAGE_IDLE,
                             FRAME_FACT_INPUT_BUTTONS, 0));
    CHECK(frame.admissions[FRAME_PUMP_PAGE_IDLE] == 0);
    frame_pumps_mark_ran(&frame, FRAME_PUMP_PAGE_IDLE);
    CHECK(frame.wiring_violations == 2);
    /* Admitted last frame is not admitted now. */
    frame_pumps_begin(&frame);
    frame_pumps_mark_ran(&frame, FRAME_PUMP_SCREENSHOT);
    CHECK(frame.wiring_violations == 3);
    return 0;
}

/* A yield is a refusal owed to another pump. A refusing frame fact is not
   one, so a run's yield counts say which overlap decisions arbitrated. */
static int test_yields_count_only_pump_relations(void)
{
    FramePumpFrame frame = {0};
    frame_pumps_begin(&frame);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS,
                             FRAME_FACT_PRECONNECT_CONTENDS, 0));
    CHECK(frame.yields[FRAME_PUMP_BASELINE_FONTS] == 0);

    /* yields_to_ran: the restore consumed the Memory Stick this frame. */
    CHECK(frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE, 0, 0));
    frame_pumps_mark_ran(&frame, FRAME_PUMP_SITE_RESTORE_STORAGE);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_BASELINE_FONTS, 0, 0));
    CHECK(frame.yields[FRAME_PUMP_BASELINE_FONTS] == 1);

    /* yields_to_active: fonts still have work, cache bodies wait. */
    frame_pumps_begin(&frame);
    CHECK(!frame_pumps_admit(&frame, FRAME_PUMP_SITE_RESTORE_CACHE, 0,
                             FRAME_PUMP_BIT(FRAME_PUMP_BASELINE_FONTS)));
    CHECK(frame.yields[FRAME_PUMP_SITE_RESTORE_CACHE] == 1);
    CHECK(frame.admissions[FRAME_PUMP_SITE_RESTORE_CACHE] == 0);
    return 0;
}

/* Run one frame using only what a real call site can do: sample, ask, and
   record a slice after a successful admission. `work` is the pumps with
   something to do; a pump in `finishes` completes inside its slice, so later
   pumps sample it as no longer pending and only its recorded slice remains --
   the case a yields_to_active relation alone would miss. Returns the pumps
   which ran. */
static uint16_t simulate_frame(uint32_t facts, uint16_t work,
                               uint16_t finishes, uint32_t *wiring_violations)
{
    FramePumpFrame frame = {0};
    uint16_t pending = work;
    frame_pumps_begin(&frame);
    for (unsigned id = 0; id < FRAME_PUMP_COUNT; id++) {
        if ((work & FRAME_PUMP_BIT(id)) == 0) continue;
        if (!frame_pumps_admit(&frame, (FramePumpId) id, facts, pending))
            continue;
        frame_pumps_mark_ran(&frame, (FramePumpId) id);
        if ((finishes & FRAME_PUMP_BIT(id)) != 0)
            pending &= (uint16_t) ~FRAME_PUMP_BIT(id);
    }
    *wiring_violations += frame.wiring_violations;
    return frame.ran;
}

static int test_resource_overlaps_are_pinned(void)
{
    bool observed[FRAME_PUMP_COUNT][FRAME_PUMP_COUNT];
    uint32_t wiring_violations = 0;
    memset(observed, 0, sizeof(observed));
    /* Only pumps somebody yields to while active can change an outcome by
       finishing, so only their completion needs enumerating. */
    uint16_t watched = 0;
    for (unsigned id = 0; id < FRAME_PUMP_COUNT; id++)
        watched |= frame_pump_policy((FramePumpId) id)->yields_to_active;
    /* Admission reads facts only through each policy's blocked_by, so fact
       sets that block the same pumps behave identically: simulate one
       representative per distinct blocked set instead of all 2^13. */
    static bool blocked_seen[1u << FRAME_PUMP_COUNT];
    static uint32_t representatives[FRAME_FACT_ALL + 1u];
    size_t representative_count = 0;
    memset(blocked_seen, 0, sizeof(blocked_seen));
    for (uint32_t facts = 0; facts <= FRAME_FACT_ALL; facts++) {
        uint16_t blocked = 0;
        for (unsigned id = 0; id < FRAME_PUMP_COUNT; id++) {
            if ((facts & frame_pump_policy((FramePumpId) id)->blocked_by) != 0)
                blocked |= FRAME_PUMP_BIT(id);
        }
        if (blocked_seen[blocked]) continue;
        blocked_seen[blocked] = true;
        representatives[representative_count++] = facts;
    }
    for (size_t r = 0; r < representative_count; r++) {
        uint32_t facts = representatives[r];
        for (uint32_t work = 0; work < (1u << FRAME_PUMP_COUNT); work++) {
          /* Enumerate every subset of the watched pumps which have work. */
          uint16_t candidates = (uint16_t) (work & watched);
          for (uint16_t finishes = candidates;;
               finishes = (uint16_t) ((finishes - 1u) & candidates)) {
            uint16_t ran = simulate_frame(
                facts, (uint16_t) work, finishes, &wiring_violations);
            for (unsigned a = 0; a < FRAME_PUMP_COUNT; a++) {
                if ((ran & FRAME_PUMP_BIT(a)) == 0) continue;
                for (unsigned b = a + 1u; b < FRAME_PUMP_COUNT; b++) {
                    if ((ran & FRAME_PUMP_BIT(b)) == 0) continue;
                    if ((frame_pump_policy((FramePumpId) a)->resources
                         & frame_pump_policy((FramePumpId) b)->resources)
                        != 0) observed[a][b] = true;
                }
            }
            if (finishes == 0) break;
          }
        }
    }
    int failures = 0;
    CHECK(wiring_violations == 0);
    size_t expected_count =
        sizeof(expected_overlaps) / sizeof(expected_overlaps[0]);
    for (size_t i = 0; i < expected_count; i++) {
        const FramePumpOverlap *overlap = &expected_overlaps[i];
        CHECK(overlap->first < overlap->second);
        CHECK(overlap->reason != NULL && overlap->reason[0] != '\0');
        if (!observed[overlap->first][overlap->second]) {
            fprintf(stderr,
                    "stale overlap waiver: %s + %s can no longer share a "
                    "frame; remove it\n",
                    frame_pump_policy(overlap->first)->name,
                    frame_pump_policy(overlap->second)->name);
            failures++;
        }
        observed[overlap->first][overlap->second] = false;
    }
    for (unsigned a = 0; a < FRAME_PUMP_COUNT; a++) {
        for (unsigned b = a + 1u; b < FRAME_PUMP_COUNT; b++) {
            if (!observed[a][b]) continue;
            fprintf(stderr,
                    "undeclared overlap: %s and %s can claim the same "
                    "resource in one frame; add a yield or state why not\n",
                    frame_pump_policy((FramePumpId) a)->name,
                    frame_pump_policy((FramePumpId) b)->name);
            failures++;
        }
    }
    return failures == 0 ? 0 : 1;
}

/* A navigation behind the PSP loop's slice: a staged body the parser
   consumes 2 KiB per pump at 2 ms each, a transport thread that downloads
   meanwhile (progress units and downloaded bytes move together), and a
   clock the pumps move. */
typedef struct {
    uint64_t now_us;
    size_t staged;
    size_t progress_units;
    size_t downloaded_bytes;
    size_t parser_progress_units;
    size_t download_per_pump;
    bool pending;
    bool has_metrics;
} SliceNavigation;

static bool slice_sample(void *context, FrameNavigationSliceSample *sample)
{
    const SliceNavigation *navigation = context;
    if (!navigation->has_metrics) return false;
    *sample = (FrameNavigationSliceSample) {
        navigation->progress_units, navigation->downloaded_bytes,
        navigation->parser_progress_units };
    return true;
}

static bool slice_pump(void *context)
{
    SliceNavigation *navigation = context;
    size_t parsed = navigation->staged < 2048 ? navigation->staged : 2048;
    navigation->staged -= parsed;
    navigation->parser_progress_units += parsed;
    navigation->now_us += parsed != 0 ? 2000 : 100;
    navigation->progress_units += navigation->download_per_pump;
    navigation->downloaded_bytes += navigation->download_per_pump;
    return navigation->pending;
}

static uint64_t slice_now(void *context)
{
    return ((SliceNavigation *) context)->now_us;
}

static uint64_t frozen_clock(void *context)
{
    (void)context;
    return 1000;
}

static size_t slice_run(SliceNavigation *navigation, bool count_parser)
{
    FrameNavigationSlice slice = {
        .context = navigation, .sample = slice_sample, .pump = slice_pump,
        .now_us = slice_now, .count_parser_progress = count_parser
    };
    return frame_navigation_slice_run(&slice);
}

/* The slice loop itself: parser-only pumps continue it until its time is
   spent; with the parser term switched off (the device A/B) one ends it,
   as before. It is self-limiting: a pump with nothing staged makes no
   progress, whatever the transport thread downloads meanwhile, and ends
   the slice; so does a navigation that finished, and one with no
   counters is pumped once. */
static int test_navigation_slice_loop(void)
{
    SliceNavigation staged = {
        .now_us = 1000, .staged = 16384, .download_per_pump = 4096,
        .pending = true, .has_metrics = true };
    CHECK(slice_run(&staged, true) == 6);
    CHECK(staged.parser_progress_units == 6 * 2048
          && staged.now_us == 1000 + FRAME_NAVIGATION_SLICE_US);
    SliceNavigation before = {
        .now_us = 1000, .staged = 16384, .download_per_pump = 4096,
        .pending = true, .has_metrics = true };
    CHECK(slice_run(&before, false) == 1);
    CHECK(before.parser_progress_units == 2048);

    SliceNavigation drained = {
        .now_us = 1000, .staged = 4096, .download_per_pump = 4096,
        .pending = true, .has_metrics = true };
    CHECK(slice_run(&drained, true) == 3);
    CHECK(drained.staged == 0 && drained.now_us == 1000 + 4000 + 100);
    SliceNavigation waiting = {
        .now_us = 1000, .download_per_pump = 16384,
        .pending = true, .has_metrics = true };
    CHECK(slice_run(&waiting, true) == 1);
    CHECK(slice_run(&waiting, false) == 1);

    SliceNavigation finished = {
        .now_us = 1000, .staged = 16384, .pending = false,
        .has_metrics = true };
    CHECK(slice_run(&finished, true) == 1);
    SliceNavigation uncounted = {
        .now_us = 1000, .staged = 16384, .pending = true };
    CHECK(slice_run(&uncounted, true) == 1);

    /* Even a nonadvancing platform clock must hand control back. */
    SliceNavigation frozen = {.staged = 2048 * 128, .pending = true, .has_metrics = true};
    CHECK(frame_navigation_slice_run(&(FrameNavigationSlice){
        .context = &frozen, .sample = slice_sample, .pump = slice_pump,
        .now_us = frozen_clock, .count_parser_progress = true}) == 64);
    CHECK(frozen.staged == 2048 * 64);
    return 0;
}

int main(void)
{
    CHECK(frame_paint_progress_due(1000, 1000, true, false));
    CHECK(frame_paint_progress_due(1000, 0, false, true));
    CHECK(!frame_paint_progress_due(16999, 1000, false, true));
    CHECK(!frame_paint_progress_due(17000, 1000, false, true));
    CHECK(!frame_paint_progress_due(32999, 1000, false, true));
    CHECK(frame_paint_progress_due(33000, 1000, false, true));
    CHECK(frame_paint_progress_due(999, 1000, false, true));
    CHECK(!frame_paint_progress_due(100000, 1000, false, false));
    /* A provider navigation pumps again only after a pump that made
       progress, and only inside the frame's slice. */
    CHECK(frame_navigation_slice_continue(10, 11, 1000, 1000));
    CHECK(frame_navigation_slice_continue(10, 11, 1000,
                                          1000 + FRAME_NAVIGATION_SLICE_US - 1));
    CHECK(!frame_navigation_slice_continue(10, 11, 1000,
                                           1000 + FRAME_NAVIGATION_SLICE_US));
    CHECK(!frame_navigation_slice_continue(10, 10, 1000, 1001));
    CHECK(frame_navigation_slice_continue(SIZE_MAX, 0, 1000, 1001));
    CHECK(!frame_navigation_slice_continue(10, 11, 1000, 999));
    /* A pump that only parsed part of a staged delivery is progress; one
       that only waited is not, and neither are document bytes the
       transport thread downloaded meanwhile (progress units count them
       too). A delivery and a finalize step still are. */
    size_t units = frame_navigation_slice_units(16384, 4096, 2048);
    CHECK(frame_navigation_slice_continue(
        units, frame_navigation_slice_units(16384, 4096, 4096), 1000, 1001));
    CHECK(!frame_navigation_slice_continue(
        units, frame_navigation_slice_units(16384, 4096, 2048), 1000, 1001));
    CHECK(!frame_navigation_slice_continue(
        units, frame_navigation_slice_units(16384 + 8192, 4096 + 8192, 2048),
        1000, 1001));
    CHECK(frame_navigation_slice_continue(
        units, frame_navigation_slice_units(16384 + 16384, 4096, 2048),
        1000, 1001));
    CHECK(frame_navigation_slice_continue(
        units, frame_navigation_slice_units(16384 + 1, 4096, 2048),
        1000, 1001));
    if (test_navigation_slice_loop() != 0) return 1;
    if (test_policy_table() != 0) return 1;
    if (test_admission() != 0) return 1;
    if (test_order_is_observed() != 0) return 1;
    if (test_slices_require_admission() != 0) return 1;
    if (test_yields_count_only_pump_relations() != 0) return 1;
    if (test_resource_overlaps_are_pinned() != 0) return 1;
    puts("frame pumps: PASS");
    return 0;
}
