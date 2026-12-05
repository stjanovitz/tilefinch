/* Private contract shared by the PSP browser EBOOT translation units.
 *
 * Every psp_app TU (and src/psp_script_main.c itself) must include this
 * header FIRST and must not include system or project headers ahead of it.
 * The reason is the `#define printf psp_log_printf` below: device logging
 * only reaches the bounded validation sink through that redirect, and the
 * redirect must be established after all included declarations are parsed so
 * those declarations never see the macro. A TU that omits this header still
 * compiles but silently bypasses device logging.
 *
 * The common include set deliberately gives every PSP app TU the same SDK and
 * feature-macro environment. Keep TU-specific headers after this one.
 */
#ifndef TILEFINCH_PSP_APP_INTERNAL_H
#define TILEFINCH_PSP_APP_INTERNAL_H

#include "psp_navigation_watchdog.h"
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspge.h>
#include <pspiofilemgr.h>
#include <pspkernel.h>
#include <psploadexec.h>
#include <psppower.h>
#include <psprtc.h>
#include <pspsysmem.h>

#include <errno.h>
#include <dirent.h>
#include <stdbool.h>
#include <limits.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef TILEFINCH_PSP_LIVE_NETWORK
#include <time.h>
#endif

#include "tilefinch/browser_engine.h"
#include "tilefinch/youtube_login.h"
#include "tilefinch/canvas_ge_presenter.h"
#include "tilefinch/browser_profile.h"
#include "tilefinch/browser_tabs.h"
#include "tilefinch/build_version.h"
#include "tilefinch/budget.h"
#include "tilefinch/budget_quickjs.h"
#include "tilefinch/cancellation.h"
#include "tilefinch/captive_portal.h"
#include "tilefinch/fetch.h"
#include "tilefinch/frame_pumps.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/install_paths.h"
#include "tilefinch/media_backend.h"
#include "tilefinch/media_http.h"
#include "tilefinch/media_mp4.h"
#include "tilefinch/navigation.h"
#include "tilefinch/omnibox.h"
#include "tilefinch/platform.h"
#ifdef TILEFINCH_PSP_LIVE_NETWORK
#include "tilefinch/psp_network.h"
#include "tilefinch/psp_network_supervisor.h"
#endif
#include "tilefinch/psp_display.h"
#include "tilefinch/psp_boot_config.h"
#include "tilefinch/psp_boot_order.h"
#include "tilefinch/psp_clock_worker.h"
#include "tilefinch/psp_local_route.h"
#include "tilefinch/psp_log.h"
#include "tilefinch/psp_lifecycle.h"
#include "tilefinch/psp_media_present.h"
#include "tilefinch/psp_media_scale.h"
#include "tilefinch/psp_media_session.h"
#include "tilefinch/psp_offline_store.h"
#include "tilefinch/psp_power_policy.h"
#include "tilefinch/psp_profile_store.h"
#include "tilefinch/psp_text_input.h"
#include "tilefinch/psp_ui.h"
#include "tilefinch/psp_tabs.h"
#include "tilefinch/psp_ui_settings.h"
#include "tilefinch/psp_basic_fallback.h"
#include "tilefinch/psp_reader_policy.h"
#include "tilefinch/psp_update_session.h"
#include "tilefinch/psp_voice_component_session.h"
#include "tilefinch/psp_glyph_component_session.h"
#include "tilefinch/ui_language.h"
#include "tilefinch/psp_ui_language_repair.h"
#include "tilefinch/render.h"
#include "tilefinch/screenshot_png.h"
#include "tilefinch/session_persistence.h"
#include "tilefinch/sha256.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/update.h"
#include "tilefinch/viewport.h"
#include "tilefinch/youtube_resolver.h"
#include "tilefinch/psp_update_check.h"
#include "media_backend_psp_policy.h"
#include "psp_media_pixels.h"

/* The device logging redirect. See the file comment: this must come after
   every other header and before any code that logs. */
#define printf psp_log_printf

/* Validation-only boot.cfg knobs. Builds without the validation log run
   psp_boot_config_disable_automation() after loading boot.cfg, which zeroes
   every knob read through this macro (and nothing writes them later), so
   there it folds to a constant 0 and the compiler drops the scenario
   drivers each knob gates. The never-taken branch keeps the expression
   type-checked, as the psp_log stubs do. */
#ifdef TILEFINCH_PSP_VALIDATION_LOG
#define PSP_VALIDATION_KNOB(value) (value)
#else
#define PSP_VALIDATION_KNOB(value) (0 ? (value) : 0)
#endif

#define PSP_SCREEN_WIDTH 480
#define PSP_SCREEN_HEIGHT 272
#define PSP_VRAM_STRIDE 512
#define MIB (1024u * 1024u)
#define KIB 1024u
/* The ground behind startup and the first page frame: the selected
   palette's (the default one until the profile names another), never a
   fixed color from an older palette. */
#define PSP_STARTUP_BACKGROUND (psp_ui_theme_active_palette->ground)

#define PSP_MEDIA_PREVIEW_WIDTH 128
#define PSP_MEDIA_PREVIEW_HEIGHT 72
#define PSP_RENDER_JOB_BUDGET_US 2000u
/* A frame that starts with a page task already runnable does not wait for
   vblank; it yields this long instead, so the lower-priority transport
   setup, image decode and codec threads still run between busy frames. */
#define PSP_PAGE_TASK_YIELD_US 2000u
/* The deadline remains authoritative. A one-tile ceiling left spare time in
   each slice and stretched ordinary focus repaints across extra vblanks. */
#define PSP_RENDER_JOB_MAXIMUM_TILES 4u
#define PSP_RENDER_JOB_TIMEOUT_US UINT64_C(2000000)
/* Large valid documents may finish layout after the old 35-second ceiling.
   Keep one bounded minute; cooperative input/cancellation remain independent. */
#define PSP_NETWORK_CONNECT_TIMEOUT_US UINT64_C(45000000)
/* A HOME tile must hold focus this long (think-time) before its host earns a
   speculative background TCP+TLS connect (docs/engineering/
   PSP_TRANSPORT.md). */
#define PSP_HOME_PRECONNECT_DWELL_MS 300u
/* Result-row speculation waits longer than a TCP preconnect because resolving
   a video can consume a substantial response. A settled focus is evidence of
   intent; d-pad traversal is not. */
#define PSP_YOUTUBE_PRERESOLVE_DWELL_US UINT64_C(700000)
/* Completed descriptors remain useful across a short focus-to-Play pause,
   but signed media URLs and scarce response storage should not sit parked
   behind a five-minute focus. */
#define PSP_YOUTUBE_PRERESOLVE_RETENTION_US UINT64_C(90000000)
/* A pending job retains its original 30-second resolver deadline. Preserve at
   least half of that budget for an explicit Play instead of transferring a
   nearly expired speculative attempt. Completed jobs are unaffected. */
#define PSP_YOUTUBE_PRERESOLVE_PENDING_ADOPT_US UINT64_C(15000000)
/* The runaway-response guard for every page navigation the app starts
   (typed URLs, links, forms, history, reloads, the startup page). It
   matches the engine default: a single 4 MiB cap refused real front
   pages (CNN's home document is 5.7 MB) before the memory budget, which
   is the actual page-size policy, could admit or degrade them. */
#define PSP_NAVIGATION_DOCUMENT_BYTES BROWSER_PSP_APP_DOCUMENT_BYTES
#define PSP_NAVIGATION_TIMEOUT_MS BROWSER_PSP_APP_NAVIGATION_TIMEOUT_MS
#define PSP_YOUTUBE_PRERESOLVE_WORKING_BYTES (2u * MIB)
#define PSP_YOUTUBE_PRERESOLVE_RESERVE_BYTES (1u * MIB)
#define PSP_YOUTUBE_PRERESOLVE_WATCH_BYTES (1536u * KIB)
#define PSP_YOUTUBE_PRERESOLVE_PLAYER_BYTES (512u * KIB)
_Static_assert(
    PSP_YOUTUBE_PRERESOLVE_WATCH_BYTES
        <= PSP_YOUTUBE_PRERESOLVE_WORKING_BYTES,
    "speculative watch response must fit its admission charge");
_Static_assert(
    PSP_YOUTUBE_PRERESOLVE_PLAYER_BYTES
        <= PSP_YOUTUBE_PRERESOLVE_WORKING_BYTES,
    "speculative player response must fit its admission charge");
#define PSP_NETWORK_PRESENT_INTERVAL_US UINT64_C(100000)
#define PSP_NAVIGATION_PRESENT_INTERVAL_US UINT64_C(100000)
#define PSP_HOME_EXIT_GRACE_MS 30000u
#define PSP_MEDIA_STABILITY_URL \
    "https://www.youtube.com/watch?v=TFTEST00001"

#ifndef TILEFINCH_UPDATE_REPOSITORY_OWNER
#define TILEFINCH_UPDATE_REPOSITORY_OWNER "stjanovitz"
#endif
#ifndef TILEFINCH_UPDATE_REPOSITORY_NAME
#define TILEFINCH_UPDATE_REPOSITORY_NAME "tilefinch"
#endif

/* ---- private executable-wide declarations ---------------------------- */

/* src/psp_script_main.c */

bool psp_write_failure_report(
    const char *stage, const char *detail, const char *url,
    long http_status, int native_result);
/* Applies the profile policy without writing. clear_existing is used only by
   the explicit Off action, never during ordinary boot. */
bool psp_failure_report_configure(bool enabled, bool clear_existing);
const char *psp_wifi_diagnostic_report(void);
void psp_wifi_diagnostic_clear(void);
bool psp_write_navigation_failure_report(
    const char *stage, const char *detail, const char *url,
    const NavigationSession *navigation);
#ifdef TILEFINCH_PSP_LIVE_NETWORK
bool psp_write_network_failure_report(const PspNetwork *network);
#endif
bool psp_request_omnibox(
    PspTextInputService *text_input, const uint16_t *engine_frame,
    PspUiState *ui, const BrowserProfile *profile,
    const char *current_url, bool use_voice, bool start_empty,
    char *destination, size_t destination_capacity);

/* src/psp_app/psp_app_page.c */
/* Installs the page's user sheet (Reader/Basic or the page text size, plus
   the content-blocker sheets) and its page zoom: ui->page_zoom_percent for
   ordinary pages, 100% for Reader and Basic view (`reader_mode`), which
   have their own text size. `relayout` applies both to the open page in
   one transaction; otherwise they take effect at the next navigation. */
bool psp_set_presentation_css(
    BrowserEngine *engine, const PspUiState *ui,
    const BrowserProfile *profile, bool reader_mode,
    const char *url, unsigned font_percent, bool relayout);
void psp_leave_reader_for_navigation(
    BrowserEngine *engine, PspUiState *ui, const BrowserProfile *profile,
    const char *url);
/* Sites whose heavy app runs for this session (psp_app_heavy.c). */
#define PSP_HEAVY_SESSION_SITE_LIMIT 8u

typedef struct {
    bool pending;
    unsigned incumbent_percent;
    unsigned destination_percent;
} PspReaderNavigation;
bool psp_reader_navigation_prepare(
    BrowserEngine *engine, PspUiState *ui, const BrowserProfile *profile,
    PspReaderNavigation *navigation, const char *url);
void psp_reader_navigation_finish(
    BrowserEngine *engine, PspUiState *ui, const BrowserProfile *profile,
    PspReaderNavigation *navigation, const char *current_url,
    bool succeeded);
bool psp_retry_navigation_action_after_reclaim(
    BrowserEngine *engine, const ControllerAction *action,
    size_t maximum_bytes, long timeout_ms);
bool psp_retry_navigation_url_after_reclaim(
    BrowserEngine *engine, const char *url, size_t maximum_bytes,
    long timeout_ms, bool record_history);
void psp_report_job_failure(
    const char *kind, const char *checkpoint, int status, long http_status,
    const char *error);
/* Sets the page JavaScript policy on ENGINE for a top-level navigation
   to URL with METHOD, through the Basic-by-default state
   (psp_basic_default_begin): off when the site opens in Basic view by
   default. Every navigation start uses it; false when the engine refused,
   and the state is unchanged. A start that then fails calls
   psp_navigation_abandon_javascript. */
bool psp_navigation_begin_javascript(BrowserEngine *engine,
                                     const BrowserProfile *profile,
                                     const char *url, const char *method);
void psp_navigation_abandon_javascript(BrowserEngine *engine,
                                       const BrowserProfile *profile);
PspBasicDefault *psp_app_basic_default(void);
bool psp_begin_page_load(BrowserEngine *engine, PspUiState *ui,
                         const BrowserProfile *profile,
                         const uint16_t *frame,
                         PspTextInputService *text_input,
                         const char *url, bool record_history,
                         size_t maximum_bytes, long timeout_ms);
bool psp_replace_focused_text(
    BrowserEngine *engine, const uint16_t *frame, PspUiState *ui,
    PspTextInputService *text_input, bool voice_requested,
    bool *submit_requested);
BrowserNavigationJobQuota psp_navigation_quota(void);
bool psp_run_initial_page_load(
    BrowserEngine *engine, PspUiState *ui, const uint16_t *frame,
    const char *url, size_t maximum_bytes, long timeout_ms,
    const char *argv0, bool dump_provisional, bool *stopped);
/* Chrome glyph cache changes, serialized against a supervisor presentation
   that may be drawing from the cache on the callback thread. */
void psp_presentation_rebind_chrome_fonts(
    const FontFace *regular, const FontFace *bold, unsigned scale);
void psp_presentation_preload_chrome_scale(unsigned scale);
/* Validation log line for what the last chrome-font binding rasterized. */
void psp_report_chrome_glyph_preload(void);
BrowserSessionPersistenceLimits psp_site_data_limits(
    unsigned cache_megabytes);
bool psp_site_data_load(
    BrowserSession *session, const char *path,
    BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits,
    BrowserSessionPersistenceStatus *status_out);
bool psp_site_data_save(
    const BrowserSession *session, const char *path,
    BrowserSessionPersistenceMask mask,
    const BrowserSessionPersistenceLimits *limits);
void psp_report_blocking_script_samples(
    const NavigationPerformance *performance);
void psp_report_background_transport_metrics(void);
void psp_report_budget_counters(const Budget *budget, const char *phase);
void psp_profile_record_current(
    BrowserProfile *profile, PspProfileStore *store,
    const BrowserEngine *engine, uint64_t now_us);
bool psp_recovery_record_current(
    const BrowserProfile *profile, const char *path,
    const BrowserEngine *engine);
bool psp_profile_open_page(
    BrowserEngine *engine, PspUiState *ui, BrowserProfile *profile,
    PspProfilePageKind kind);
bool psp_profile_open_page_history(
    BrowserEngine *engine, PspUiState *ui, BrowserProfile *profile,
    PspProfilePageKind kind, bool record_history);

/* src/psp_app/psp_app_runtime.c
 *
 * These four have process lifetime and are written by this file's exit,
 * power, and background-UI callbacks, so the runtime TU owns their storage.
 */
extern PspMediaSession *psp_active_media;
extern atomic_uint psp_background_ui_available;
extern atomic_bool psp_home_exit_requested;
extern PspLifecycle psp_lifecycle;
extern PspDisplay psp_display;
/* Forget which decoded picture each scanout buffer holds. Anything that
   writes a buffer other than the video presenter must call this. */
void psp_media_present_forget_buffers(void);

typedef struct {
    uint64_t maximum_us;
    uint64_t steady_since_us;
    uint64_t steady_maximum_us;
    uint64_t steady_peak_elapsed_us;
    uint64_t steady_peak_audio_us;
    uint64_t steady_peak_video_us;
    unsigned steady_peak_no_frame_ms;
    unsigned steady_samples;
} PspMediaStabilitySkew;

/* The cooperative-work supervisor's state. The interactive loop and callback
   presenter share the provisional-present request, button history, and
   checkpoint counters, so this layout is part of their private contract. */
typedef struct {
    PspUiState *ui;
    PspUiState supervisor_ui;
    PspUiScreen original_screen;
    bool original_chrome_visible;
    /* Session-local: cancellation only retains input when this very scope
       yielded a rollback-safe font transaction. */
    bool input_yield;
    PspUiMediaState supervisor_media_ui;
    /* The copy's presentation once a press changed it (the track menu,
       Auto next, the caption toggle's memory): the copy borrows the
       owner's presentation and never writes it (AU-05), so a press that
       would moves it here. Every press the copy takes is queued in
       media_presses, and the owner applies them (its loop takes no edges
       of its own meanwhile) at the next refresh or at the scope's end.
       media_owner is the state they apply to. */
    PspUiMediaPresentation supervisor_presentation;
    PspUiMediaPressQueue media_presses;
    PspUiMediaState *media_owner;
    BrowserEngine *engine;
    const uint16_t *frame;
    uint64_t last_present_us;
    uint64_t last_checkpoint_us;
    uint64_t maximum_checkpoint_gap_us;
    const char *maximum_checkpoint_gap_phase;
    const char *last_phase;
    size_t last_completed_work_units;
    size_t checkpoint_calls;
    size_t presentations;
    size_t input_acknowledgements;
    uint64_t maximum_input_ack_us;
    uint64_t cancellation_requested_us;
    uint64_t started_us;
    uint32_t supervisor_previous_buttons;
    uint32_t fallback_previous_buttons;
    const char *cancel_status;
    bool periodic_present;
    /* Runtime checkpoints own presentation on the browser thread only;
       the callback thread must never enter while author code can use GE. */
    bool owner_thread_only;
    bool cursor_feedback;
    bool acknowledge_non_cancel_busy;
    bool log_session;
    bool media_surface;
    /* Set once a media scope's cancellation has been latched and the player
       overlay has been dropped from the supervisor's snapshot. media_surface
       is cleared at the same moment so the periodic tick repaints the page;
       this flag is what still remembers that the stopping work is a video, so
       later presses keep saying so. */
    bool media_detached;
    bool validation_cancel_injected;
    bool validation_preview_scroll_injected;
    volatile unsigned active;
    unsigned supervised;
    volatile unsigned presenting;
    volatile unsigned provisional_present_requested;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    unsigned preview_receipts;
    int preview_receipt_y;
    bool preview_receipt_complete;
#endif
    /* Page presses not yet applied to the load preview, signed. */
    volatile int provisional_scroll_requests;
    /* The load preview frame last presented, which periodic supervisor
       presents repaint instead of the incumbent page. Set and cleared on
       the browser thread; retire_frame waits out a callback-thread present
       before the engine frees it. */
    const uint16_t *volatile page_frame;
    uint64_t provisional_fill_us;
    /* While a load is pending the browser loop stays interactive between
       pumps: it presents (cursor, menus, toasts over the preview) and acts
       on presses the supervisor forwards, the supervisor remaining the one
       receiver of button edges.

       Presses for the browser loop, one per entry so a burst made while
       it was busy stays a burst: written by the supervisor (head), read
       by the loop (tail); what is left when the load ends goes to the
       completed-input FIFO. */
    volatile uint32_t forwarded_pressed[8];
    volatile unsigned forwarded_head;
    volatile unsigned forwarded_tail;
    /* Published by the browser loop each frame; the supervisor presents
       only once it has gone quiet. */
    volatile uint64_t owner_frame_us;
    volatile uint64_t owner_present_us;
    volatile unsigned owner_page_screen;
    /* Button edges observed while the browser thread is inside a bounded
       page-owned service. The callback thread records them, but never calls
       into the controller or DOM; cooperate_end transfers the FIFO back to
       the browser thread after fencing the callback. Four entries cover a
       short burst without making an unexpectedly slow service an unbounded
       input queue. */
    uint32_t pending_page_input[4];
    /* When each was pressed: a press queued behind a relayout is timed
       from here, not from its replay. */
    uint64_t pending_page_input_us[4];
    uint8_t pending_page_input_count;
    bool page_input_yield_boundary;
    uint8_t pending_page_input_dropped;
    /* The media actions the owner derived from media_presses, newest of
       each kind (psp_ui_media_press_queue_settle): the timeline action is
       handed over at each refresh, the other (a command) when
       cooperate_end fences presentation, where it wins over a timeline
       action still waiting; the browser thread then takes it as an
       ordinary input event. Apart, a later timeline press cannot replace
       a waiting command. */
    PspUiMediaMailbox pending_media;
    /* The load preview's reading hint as last projected into
       supervisor_ui (psp_navigation_preview_hint_refresh), and when. */
    bool supervisor_reading_hint;
    uint64_t supervisor_reading_hint_us;
    TilefinchCancellation cancellation;
} PspNavigationCooperate;

extern PspNavigationCooperate psp_navigation_cooperate;
extern volatile unsigned psp_validation_cancel_after_ms;
extern volatile unsigned psp_validation_preview_scroll;

int psp_setup_callbacks(void);
bool psp_home_exit_pending(void);
uint64_t psp_time_ns(void *context);
uint64_t psp_time_us(void *context);
uint64_t psp_wall_time_ns(void *context);
const char *psp_preferred_language(void *context);
TilefinchDateFormat psp_preferred_date_format(void *context);
void psp_log_message(void *context, const char *message);
bool psp_present_internal(
    const uint16_t *frame, const PspUiState *ui, bool include_media);
bool psp_media_menu_feedback_pending(void);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
void psp_focus_feedback_begin(BrowserEngine *engine, int action, uint64_t started_us);
/* Validation: a page-up/down press the engine carried out. A moving one
   starts its tilefinch-scroll-feedback record; one that changed nothing
   (the page's edge) reports noop=1 at once, timed to the report. */
void psp_scroll_feedback_press(BrowserEngine *engine, int action,
    uint64_t started_us, bool changed, const PspUiState *ui);
/* Validation: report the last focus move's settled frame (tilefinch-focus-frame). */
void psp_focus_frame_settle(const BrowserEngine *engine);
/* Validation: once per loop iteration before its wait; on the first quiet
   iteration (no page work, input or load) after a present, hashes the frame
   a pending settled record will report. */
void psp_focus_frame_idle(const BrowserEngine *engine, bool quiet);
void psp_media_menu_feedback_input(const PspUiMediaState *media,
    bool was_open, unsigned old_tab, uint32_t started_us);
void psp_load_experience_report(const char *scope, BrowserEngine *engine,
                                const BrowserNavigationJobMetrics *metrics);
#endif
bool psp_present(const uint16_t *frame, const PspUiState *ui);
bool psp_present_cursor_feedback(
    const uint16_t *frame, const PspUiState *ui);
bool psp_present_supervisor_ui(const uint16_t *frame, const PspUiState *ui);
void psp_present_boot_surface(
    PspUiStartupView view, const char *status, int progress_per_mille);
void psp_present_boot_entrance(
    unsigned frame, const char *stage, const PspUiState *home);
void psp_refresh_page_color_mode(PspUiState *ui);
/* One display timer for the browser owner, including its foreground waits. */
void psp_display_timer_update(
    const PspUiState *ui, uint64_t now_us, bool video_playing);
void psp_display_timer_wait(const PspUiState *ui);
void psp_display_timer_reset(void);
bool psp_request_policy_clock(
    void *context, unsigned cpu_mhz, unsigned bus_mhz,
    uint64_t *request_us);
bool psp_platform_present(
    void *context, const uint16_t *pixels, size_t width,
    size_t height, size_t stride_pixels);
bool psp_platform_copy_pixel_rows(
    void *context, unsigned char *destination, size_t destination_stride,
    const unsigned char *source, size_t source_stride,
    size_t row_bytes, size_t rows);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
void psp_snapshot_validation_vfpu_copy(bool enabled);
unsigned psp_snapshot_validation_vfpu_copies(void);
#endif
void psp_show_page_script_clock(PspUiState *ui, const BrowserEngine *engine);
/* The engine's cooperate_at service: BOUNDARY is the checkpoint's
   TilefinchCooperateBoundary flags; PHASE names it for the log only. */
bool psp_platform_cooperate(
    void *context, const char *phase, size_t completed_work_units,
    unsigned boundary);
void psp_platform_retire_frame(void *context, const uint16_t *pixels);
void psp_work_cooperate_begin(
    PspUiState *ui, const uint16_t *frame,
    bool periodic_present, bool acknowledge_non_cancel_busy,
    bool log_session, const char *cancel_status, const char *phase,
    BrowserEngine *engine, PspUiMediaState *media_ui);
void psp_navigation_cooperate_begin(
    PspUiState *ui, const uint16_t *frame, BrowserEngine *engine);
void psp_runtime_cooperate_begin(PspUiState *ui, const uint16_t *frame,
                                 PspUiToolbarInputState *toolbar);
bool psp_runtime_cooperate_end(uint32_t *observed_buttons);
/* The armed scope runs page-idle work for this engine: while it completes a
   provisional page's layout, page presses scroll that page instead of
   cancelling the completion (browser_engine_completion_scroll_page). */
void psp_runtime_cooperate_serve_page_scroll(BrowserEngine *engine);
void psp_runtime_cooperate_preview_page_presses(BrowserEngine *engine);
/* Refreshes the supervisor's player snapshot during a media scope, after
   applying to media_ui the presses its copy took privately. A timeline
   press (scrub, commit, cancel, play/pause) the supervisor holds is moved
   to *timeline_intent for the browser thread; true when one was. */
bool psp_work_cooperate_refresh_media(PspUiMediaState *media_ui,
                                      PspUiMediaIntent *timeline_intent);
/* The page toast a media open raises; the scope's end retires it. */
#define PSP_MEDIA_OPEN_STATUS "OPENING VIDEO  O CANCEL"
void psp_work_cooperate_begin_media_open(
    PspUiState *ui, const uint16_t *engine_frame,
    PspUiMediaState *media_ui);
void psp_navigation_cooperate_end(const char *scope);
bool psp_navigation_cooperate_take_media_intent(
    PspUiMediaIntent *intent);
bool psp_navigation_cooperate_take_page_input(uint32_t *pressed,
                                              uint64_t *pressed_us);
/* Browser thread: append a press to the completed page-input FIFO the loop
   replays (as though the supervisor had held it); false when full. */
bool psp_navigation_cooperate_queue_page_input(uint32_t pressed);
/* The supervisor's presentation fence (cooperate->presenting). Held, the
   callback-thread supervisor neither presents nor samples the pad. Returns
   whether it was taken: false when no scope is active and this thread does
   not already hold it. A thread that holds it may acquire it again (a
   modal inside a modal); each true acquire is released once. */
bool psp_presentation_fence_acquire(void);
void psp_presentation_fence_release(bool held);
/* Whether the calling thread holds the fence (acquires nest on it). */
bool psp_presentation_fence_held_here(void);
/* PspOfflineStore.release_view: the supervisor's UI copy forgets a preview
   about to be freed. A scope begun over its sheet (the navigation pump
   starting again while it is up) would otherwise draw freed memory once the
   sheet is answered. */
void psp_work_cooperate_release_view(const void *view);
/* What a supervisor present repaints under its chrome. */
const uint16_t *psp_supervisor_page_frame(
    const PspNavigationCooperate *cooperate);

bool psp_navigation_cooperate_page_input_pending(void);
/* Browser loop, each frame of a supervised load: publish liveness and the
   page-screen state, and take the presses forwarded to it. */
uint32_t psp_navigation_cooperate_owner_frame(bool page_screen);
/* Browser loop present during a supervised load: the preview frame (or the
   incumbent page) under the loop's own UI. */
bool psp_navigation_cooperate_owner_present(const PspUiState *ui);
/* Replace the busy-work status line the supervisor shows (progress text);
   matches PspOfflineStore.show_progress. */
void psp_work_cooperate_show_status(void *context, const char *status);
bool psp_navigation_cooperate_active(void);
bool psp_navigation_cooperate_supervised(void);
bool psp_navigation_cancel_requested(void);
const TilefinchCancellation *psp_navigation_cancellation(void);
uint32_t psp_navigation_observed_buttons(void);
/* page: delta is a direction and moves one page; otherwise CSS pixels. */
bool psp_request_provisional_scroll(
    BrowserEngine *engine, PspUiState *ui, int delta, bool page);
/* Browser thread, while `engine` loads: show or retire the load preview's
   reading hint in `ui` (the loop's own) and, under the presentation fence,
   in the supervisor's copy, from the engine's provisional viewport. */
void psp_navigation_preview_hint_refresh(BrowserEngine *engine,
                                         PspUiState *ui);
void psp_background_ui_tick(void);
const char *psp_user_visible_error(
    const char *detail, long tls_verify_result,
    bool tls_verify_result_available, bool tls_verification_failed,
    TilefinchTlsGuidance *tls_guidance,
    char *summary, size_t summary_size);
#ifdef TILEFINCH_PSP_LIVE_NETWORK
void psp_sample_wifi_strength(const PspNetwork *network, uint64_t now_us);
#endif
#ifdef TILEFINCH_PSP_VALIDATION_LOG
typedef struct {
    uint64_t flush_us;
    uint64_t set_framebuffer_us;
    uint64_t vblank_us;
    uint32_t flush_calls;
    uint32_t set_framebuffer_calls;
    uint32_t vblank_calls;
} PspDisplayBackendTiming;

typedef struct {
    uint64_t base_us;
    uint64_t base_cpu_us;
    uint32_t base_bytes;
    bool base_cpu_valid;
    uint64_t composite_us;
    uint64_t publish_us;
    uint64_t publish_flush_us;
    uint64_t publish_set_framebuffer_us;
    uint64_t publish_vblank_us;
    uint64_t ui_focus_scroll_us;
    uint64_t ui_chrome_us;
    uint64_t ui_cursor_us;
    uint64_t ui_screen_us;
    uint64_t ui_toast_us;
    uint64_t ui_loading_us;
    uint32_t sequence;
} PspPresentPhaseTiming;

typedef enum {
    PSP_POWER_TEST_OFF = 0,
    PSP_POWER_TEST_ADAPTIVE,
    PSP_POWER_TEST_FIXED_HIGH
} PspPowerTestPhase;

typedef struct {
    PspPowerTestPhase phase;
    uint64_t started_us;
    uint64_t next_sample_us;
    uint64_t high_ms;
    uint64_t idle_ms;
    uint64_t transition_ms;
    unsigned starting_completions;
    unsigned starting_failures;
    int starting_capacity;
    int starting_percent;
} PspPowerTest;

#define PSP_POWER_AUTO_SEGMENTS 4u
#define PSP_POWER_AUTO_SEGMENT_US UINT64_C(30000000)

typedef struct {
    bool active;
    unsigned segment;
    uint64_t started_us;
    uint64_t adaptive_elapsed_ms;
    uint64_t fixed_elapsed_ms;
    uint64_t adaptive_high_ms;
    uint64_t adaptive_idle_ms;
    uint64_t adaptive_transition_ms;
    uint64_t fixed_high_ms;
    uint64_t fixed_idle_ms;
    uint64_t fixed_transition_ms;
    int adaptive_capacity_delta;
    int fixed_capacity_delta;
    int adaptive_percent_delta;
    int fixed_percent_delta;
    bool adaptive_capacity_valid;
    bool fixed_capacity_valid;
    bool adaptive_percent_valid;
    bool fixed_percent_valid;
} PspPowerAutoTest;

typedef struct {
    PspPowerTestPhase phase;
    uint64_t elapsed_ms;
    uint64_t high_ms;
    uint64_t idle_ms;
    uint64_t transition_ms;
    int capacity_delta;
    int percent_delta;
} PspPowerTestResult;

void psp_report_presentation_cadence(const char *phase);
bool psp_present_validation_last_timing(PspPresentPhaseTiming *timing);
void psp_present_validation_measure_cpu(bool enabled);
/* Validation-only owner-thread observation immediately before publication.
   It must not paint, mutate presentation ownership, or perform output. */
void psp_present_validation_pre_publish_hook(void (*hook)(uint32_t sequence));
bool psp_display_validation_timing_snapshot(
    PspDisplayBackendTiming *timing);
void psp_video_scanout_note_discontinuity(void);
void psp_video_scanout_measurement(bool enabled);
void psp_cursor_latency_sample(uint64_t sampled_us);
void psp_cursor_latency_idle(void);
void psp_clock_validation_probe(void);
const char *psp_power_test_phase_name(PspPowerTestPhase phase);
void psp_power_log_battery(
    const char *event, PspPowerTestPhase phase, uint64_t elapsed_ms);
void psp_power_test_tick(
    PspPowerTest *test, uint64_t now_us, unsigned elapsed_ms,
    const PspClockWorkerSnapshot *worker);
PspPowerTestResult psp_power_test_finish(
    PspPowerTest *test, uint64_t now_us,
    const PspClockWorkerSnapshot *worker, const char *reason);
void psp_power_auto_begin_segment(
    PspPowerAutoTest *automatic, PspPowerTest *test, uint64_t now_us,
    const PspClockWorkerSnapshot *worker, PspUiState *ui);
void psp_power_auto_accumulate(
    PspPowerAutoTest *automatic, const PspPowerTestResult *result);
void psp_power_auto_log_summary(
    const PspPowerAutoTest *automatic, uint64_t now_us, const char *reason);
bool psp_power_auto_start(
    PspPowerAutoTest *automatic, PspPowerTest *test, uint64_t now_us,
    const PspClockWorkerSnapshot *worker, PspUiState *ui,
    bool allow_unmeasured, const char *trigger);
#else
/* Shipping builds compile the cadence report out at the call site rather
   than guarding each of them. */
#define psp_report_presentation_cadence(phase) ((void) 0)
#define psp_video_scanout_note_discontinuity() ((void) 0)
#define psp_video_scanout_measurement(enabled) ((void) (enabled))
#define psp_cursor_latency_sample(sampled_us) ((void) (sampled_us))
#define psp_cursor_latency_idle() ((void) 0)
#endif

/* src/psp_app/psp_app_input.c */
#ifdef TILEFINCH_PSP_LIVE_NETWORK
typedef struct PspNetworkLifecycle PspNetworkLifecycle;
#endif
typedef struct {
    BrowserEngine *engine;
    PspMediaSession *media;
#ifdef TILEFINCH_PSP_LIVE_NETWORK
    PspNetwork *network;
    PspNetworkLifecycle *network_lifecycle;
#endif
} PspVoicePrepareContext;

typedef enum {
    PSP_SCREENSHOT_DESTINATION_OK = 0,
    PSP_SCREENSHOT_DESTINATION_UNAVAILABLE,
    PSP_SCREENSHOT_DESTINATION_FULL
} PspScreenshotDestination;

void psp_text_input_present(
    void *user, const uint16_t *frame, const PspUiState *ui);
/* PspTextInputService modal hooks; USER is the PspInteractiveState whose
   navigation watchdog pauses while the keyboard is open. */
bool psp_text_input_modal_begin(void *user);
void psp_text_input_modal_end(void *user, bool begun);
void psp_find_view_update(PspUiFindView *view,
                          const BrowserFindSnapshot *snapshot);
void psp_find_sync(BrowserEngine *engine, PspUiState *ui,
                   PspUiFindView *view);
size_t psp_text_input_prepare_voice(void *user);
uint32_t psp_ui_buttons(uint32_t buttons);

/* Ends a cooperative scope and adopts the buttons held through it as the
   previous button state, so a press made inside the scope does not act
   again on release. The sample must precede the end, which resets the
   supervisor state it is read from. */
static inline void psp_navigation_cooperate_end_adopting_buttons(
    const char *scope, uint32_t *previous_buttons)
{
    uint32_t observed = psp_ui_buttons(psp_navigation_observed_buttons());
    psp_navigation_cooperate_end(scope);
    *previous_buttons = observed;
}
uint32_t psp_gamepad_standard_ui_buttons(uint32_t buttons);
/* Consume button-down transitions accumulated by the PSP controller service.
   Current held state and analog axes still come from SceCtrlData. */
uint32_t psp_controller_take_latched_pressed(void);
PspUiInput psp_ui_input(const SceCtrlData *pad, uint32_t previous_buttons,
                        unsigned elapsed_ms);
const char *psp_ui_action_acknowledgement(PspUiAction action);
bool psp_present_action_ack(const uint16_t *frame, PspUiState *ui,
                           PspUiAction action, const char *message,
                           uint64_t input_started_us);
bool psp_screenshot_space_short(const char *directory);
PspScreenshotDestination psp_screenshot_destination(
    const char *data_directory,
    char output[SCREENSHOT_PNG_PATH_CAPACITY]);
bool psp_open_screenshot_list(
    BrowserEngine *engine, const char *data_directory, bool push_history);
const char *psp_media_action_name(PspUiMediaAction action);
void psp_sibling_path(char *output, size_t size, const char *argv0,
                      const char *name);
/* Replaces this process with another Memory Stick EBOOT. Modern CFW's VSH
   handoff is required on hardware; the standard call remains the PPSSPP and
   firmware fallback. A successful call never returns. */
bool psp_load_exec_eboot(const char *eboot_path,
                         int *cfw_result, int *fallback_result);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
bool psp_probe_file(
    const char *path, size_t maximum_bytes, size_t *size_out,
    uint8_t digest[TILEFINCH_SHA256_DIGEST_BYTES]);
/* Loads another EBOOT in this one's place, for the `exit_to=` remote loop.
   Returns only when the handoff failed, so every caller falls through to the
   exit it would have taken anyway. Must be called after psp_log_finish():
   the load replaces the process and nothing after it runs. */
bool psp_exit_handoff(const char *eboot_path);
#endif
void psp_config_warning(
    void *context, const char *path, size_t line_number, const char *key);
uint64_t psp_frame_hash(const uint16_t *frame, size_t pixels);
bool psp_dump_frame_named(
    const char *argv0, const char *name, const uint16_t *frame,
    size_t pixels);
bool psp_dump_frame_strided_named(
    const char *argv0, const char *name, const uint16_t *frame,
    size_t pixels, size_t stride_pixels);
bool psp_content_blocker_apply_allowed_sites(
    BrowserEngine *engine, const BrowserProfile *profile);
void psp_content_blocker_restore_allowed_site_count(
    BrowserProfile *profile, size_t count);
void psp_sync_ui(PspUiState *ui, const BrowserEngine *engine,
                 const BrowserProfile *profile);

/* src/psp_app/psp_app_surfaces.c -- tab strip */
void psp_tabs_sync_ui(
    PspUiState *ui, const BrowserTabs *tabs, PspUiTabsView *view);
void psp_tabs_capture_thumbnail(
    PspUiTabsView *view, size_t index, const uint16_t *frame,
    int width, int height, int stride);
void psp_tabs_remove_thumbnail(PspUiTabsView *view, size_t index);
void psp_tabs_invalidate_thumbnail(PspUiTabsView *view, size_t index);
/* src/psp_app/psp_app_surfaces.c -- HOME and COLLECTIONS */
#define PSP_HOME_ROW_LIMIT \
    (PSP_UI_HOME_TILE_LIMIT + PSP_UI_HOME_CONTINUE_LIMIT)

typedef enum {
    PSP_HOME_TARGET_NONE = 0,
    /* Opens the omnibox rather than navigating. */
    PSP_HOME_TARGET_SEARCH,
    PSP_HOME_TARGET_BUILTIN,
    PSP_HOME_TARGET_BOOKMARK,
    PSP_HOME_TARGET_TAB
} PspHomeTargetKind;

typedef struct {
    PspUiHomeView view;
    uint8_t kind[PSP_HOME_ROW_LIMIT];
    uint8_t index[PSP_HOME_ROW_LIMIT];
} PspHomeSurface;

typedef struct {
    PspUiCollectionsView view;
    /* Only the bounded download section needs synthesized status strings;
       every other row continues borrowing profile/library storage. */
    char download_detail[OFFLINE_LIBRARY_ITEM_LIMIT][96];
} PspCollectionsSurface;

/* Process presentation exists independently of a loaded page. The browser
   engine supplies the optional chrome font faces, but it does not own the UI
   state or native HOME/COLLECTIONS surfaces. */
typedef struct {
    PspUiState ui;
    PspUiTabsView tab_view;
    PspUiFindView find_view;
    PspHomeSurface home_surface;
    PspCollectionsSurface collections_surface;
    /* Settings > Device & storage > Site data & storage, and the full
       origins its rows and the Memory Stick offer act on (the UI keeps
       shortened labels). */
    PspUiSiteStorageView site_storage_view;
    char site_storage_origins[PSP_UI_SITE_STORAGE_ROW_LIMIT]
                            [BROWSER_ORIGIN_LIMIT];
    char site_storage_offer_origin[BROWSER_ORIGIN_LIMIT];
    bool chrome_fonts_bound;
} PspPresentationResources;

void psp_presentation_init(PspPresentationResources *presentation);
/* GE-direct canvas publication: the engine whose frame presents identify,
   the CPU-path switch (validation A/B) and its counters. */
void psp_present_canvas_engine_bind(BrowserEngine *engine);
void psp_present_canvas_ge_enable(bool enabled, bool verify);
const CanvasGePresenterStats *psp_present_canvas_ge_stats(void);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
void psp_present_validation_vfpu_copy(bool enabled, bool verify);
void psp_present_validation_vfpu_copy_counts(
    uint32_t *copies, uint32_t *checks, uint32_t *errors);
#endif
void psp_presentation_bind_chrome_fonts(
    PspPresentationResources *presentation, BrowserEngine *engine);
void psp_presentation_unbind_chrome_fonts(
    PspPresentationResources *presentation);

enum { PSP_STORAGE_PATH_CAPACITY = 768 };

/* Canonical immutable paths derived once from the install layout. Keeping
   them together makes their stack cost explicit and prevents helpers from
   treating a borrowed path pointer as an owned resource. */
typedef struct {
    char profile[PSP_STORAGE_PATH_CAPACITY];
    char tab_hibernation[PSP_STORAGE_PATH_CAPACITY];
    char tab_session[PSP_STORAGE_PATH_CAPACITY];
    char recovery[PSP_STORAGE_PATH_CAPACITY];
    char persistent_cache[PSP_STORAGE_PATH_CAPACITY];
    char local_storage[PSP_STORAGE_PATH_CAPACITY];
    char tls_sessions[PSP_STORAGE_PATH_CAPACITY];
    char content_blocker[PSP_STORAGE_PATH_CAPACITY];
    char content_allowlist[PSP_STORAGE_PATH_CAPACITY];
    char offline_library[PSP_STORAGE_PATH_CAPACITY];
    char site_storage[PSP_STORAGE_PATH_CAPACITY];
    /* Keep compiled scripts: the persistent compiled-script tier. */
    char script_cache[PSP_STORAGE_PATH_CAPACITY];
    char youtube_login[PSP_STORAGE_PATH_CAPACITY];
} PspStoragePaths;

/* One operation record, rather than six pointers to main's locals. This is
   persistent loop state, not lifecycle authority. */
typedef struct {
    int observed_scroll;
    uint64_t observed_generation;
    uint64_t last_change_us;
    uint64_t last_save_us;
    bool dirty;
} PspRecoveryTracker;

typedef struct {
    ScreenshotPngWriter writer;
    uint16_t *pixels;
    unsigned reported_tenth;
} PspScreenshotJob;

/* Ephemeral view of engine-owned state. `navigation` and `controller` are
   const aliases of the engine's live records, not copies, so a mutating engine
   operation can change or invalidate what they point at. Refresh the whole
   record after every mutating engine operation; its members are never
   independently sampled or retained across a mutation. */
typedef struct {
    const uint16_t *frame;
    size_t frame_pixels;
    const NavigationSession *navigation;
    const BrowserController *controller;
} PspEngineViews;

bool psp_engine_views_refresh(
    PspEngineViews *views, const BrowserEngine *engine);

/* The current history entry's URL, copied into `buffer` (size it
   NAVIGATION_URL_LIMIT), or NULL when there is no current entry. The copy
   stays valid across engine mutations, unlike a borrowed NavigationEntry. */
static inline const char *psp_app_current_url(
    const BrowserEngine *engine, char *buffer, size_t capacity)
{
    return browser_engine_current_entry(engine, buffer, capacity, NULL)
        ? buffer : NULL;
}

typedef enum {
    PSP_YOUTUBE_PRERESOLVE_IDLE = 0,
    PSP_YOUTUBE_PRERESOLVE_THUMBNAIL,
    PSP_YOUTUBE_PRERESOLVE_DWELL,
    PSP_YOUTUBE_PRERESOLVE_RESOLVING,
    PSP_YOUTUBE_PRERESOLVE_READY,
    PSP_YOUTUBE_PRERESOLVE_FAILED,
    PSP_YOUTUBE_PRERESOLVE_CONSUMED
} PspYoutubePreresolveState;

/* One speculative provider resolver, owned by the browser lifetime but not by
   the media machine. The explicit state makes thumbnail-before-resolution a
   lifecycle invariant. Only RESOLVING and READY may own `job`; transfer
   clears that pointer before the same activation records CONSUMED. It never
   opens a CDN URL: ownership moves to the media session only after an explicit
   Play activation. */
typedef struct {
    YoutubeResolveJob *job;
    char video_id[YOUTUBE_VIDEO_ID_CAPACITY];
    char observed_video_id[YOUTUBE_VIDEO_ID_CAPACITY];
    uint64_t generation;
    uint64_t observed_generation;
    uint64_t focus_since_us;
    uint64_t started_us;
    uint64_t ready_us;
    int maximum_height;
    YoutubeTrackPreferences track_preferences;
    unsigned starts;
    unsigned completions;
    unsigned cancellations;
    unsigned memory_deferrals;
    size_t observed_focus_moves;
    size_t observed_focus_index;
    ControllerFocusKind observed_focus_kind;
    PspYoutubePreresolveState state;
    bool observation_valid;
    /* Set by the tick that actually pumped the resolver, so its owner can
       record the consumed frame slice; cleared at the start of every tick. */
    bool pumped_this_tick;
} PspYoutubePreresolve;

void psp_youtube_preresolve_reset(
    PspYoutubePreresolve *preresolve, const char *reason);
void psp_youtube_preresolve_tick(
    PspYoutubePreresolve *preresolve, Budget *budget,
    BrowserSession *session, const char *focused_video_id,
    uint64_t generation, int maximum_height,
    const YoutubeTrackPreferences *track_preferences, uint64_t now_us,
    bool thumbnail_settled, bool eligible, bool transport_capacity,
    bool pump_allowed);
YoutubeResolveJob **psp_youtube_preresolve_job_for_open(
    PspYoutubePreresolve *preresolve, const char *url,
    uint64_t generation, int maximum_height, uint64_t now_us);
void psp_youtube_preresolve_note_taken(PspYoutubePreresolve *preresolve);

/* Process-lifetime storage and physical ownership facts. This record does not
   decide lifecycle transitions: media/network machines remain authoritative,
   while `clock_live` records an admitted clock service (or retained exit
   cleanup). The worker's handle query also covers failed initialization. */
typedef struct {
    TilefinchInstallPaths install_paths;
    PspBootConfig config;
    PspPresentationResources presentation;
    PspStoragePaths storage;
    PspTextInputService text_input;
    PspClockWorker clock_worker;
    TilefinchDiagnosticQrReport *diagnostic_qr;
    bool clock_live;
    bool persistent_site_data_available;
} PspProcessResources;

bool psp_app_apply_chrome_theme(
    PspProcessResources *process, BrowserChromeTheme theme,
    const char *custom_filename,
    char *error, size_t error_capacity);

/* Resources whose lifetime is bounded by the browser engine. Pointer members
   are owned handles, not expiring views; service objects live here by value.
   Their state machines remain the only control authority. */
typedef struct {
    BrowserEngine *engine;
    BrowserSession *session;
    Budget *budget;
    BrowserProfile *profile;
    BrowserTabs *tabs;
    PspProfileStore profile_store;
    uint64_t youtube_login_restored_identity;
    bool youtube_login_pending;
    uint64_t youtube_login_offer_identity;
    PspOfflineStore offline_store;
    PspMediaSession media;
    PspYoutubePreresolve youtube_preresolve;
    PspUpdateSession update_session;
    PspVoiceComponentSession *voice_component_session;
    PspGlyphComponentSession *glyph_component_session;
    TilefinchUiTranslation *ui_translation;
    unsigned char *ui_language_download;
    uint64_t ui_language_request;
    unsigned ui_language_requested;
    bool ui_language_waiting_font;
    /* The once-per-boot missing-language check has run. */
    bool ui_language_repair_checked;
    PspUiThemeCatalog *theme_catalog;
} PspBrowserResources;

/* Why the interactive loop is ending. The tag owns the handoff policy too:
   restart outcomes relaunch the stable slot launcher, while every other
   outcome follows the configured console handoff. */
typedef enum {
    PSP_EXIT_NONE = 0,
    PSP_EXIT_USER,
    PSP_EXIT_HOME_CALLBACK,
    PSP_EXIT_VALIDATION_COMPLETE,
    PSP_EXIT_UPDATE_RESTART,
    PSP_EXIT_CONFIG_RESTART
} PspExitCause;

typedef struct {
    PspExitCause cause;
} PspExitPlan;

bool psp_exit_plan_requested(const PspExitPlan *plan);
bool psp_exit_plan_restarts_launcher(const PspExitPlan *plan);
void psp_exit_plan_request(PspExitPlan *plan, PspExitCause cause);

/* Independent physical obligations retained after controlled shutdown. The
   bits report what could not safely be freed; callers never choose them. */
enum {
    PSP_SHUTDOWN_RETAIN_MEDIA_BACKEND = 1u << 0,
    PSP_SHUTDOWN_RETAIN_MEDIA_DMA = 1u << 1,
    PSP_SHUTDOWN_RETAIN_TRANSPORT = 1u << 2,
    PSP_SHUTDOWN_RETAIN_NETWORK_STACK = 1u << 3,
    PSP_SHUTDOWN_RETAIN_MULTIPLAYER = 1u << 4,
    PSP_SHUTDOWN_RETAIN_CLOCK = 1u << 5
};

typedef struct {
    uint32_t retained;
} PspShutdownReport;

typedef enum {
    PSP_SITE_DATA_RESTORE_DISABLED = 0,
    PSP_SITE_DATA_RESTORE_LOCAL_STORAGE,
    PSP_SITE_DATA_RESTORE_CACHE,
    PSP_SITE_DATA_RESTORE_DONE
} PspSiteDataRestorePhase;

/* One-shot post-Home restore operation. The parser owns the transactional
   staging session; this record only sequences the two independent files and
   accounts bounded idle slices. */
typedef struct {
    BrowserSessionPersistenceLoad *load;
    BrowserSessionPersistenceLimits cache_limits;
    BrowserSessionPersistenceLimits storage_limits;
    PspSiteDataRestorePhase phase;
    size_t pumps;
    size_t bytes_budgeted;
    bool cache_enabled;
    /* Cache restore was skipped, canceled or could not verify the snapshot.
       Exit may write a fresh file, but cannot rotate an existing generation. */
    bool cache_restore_cancelled_unread;
    /* Same protection for localStorage, including boot with site data off. */
    bool storage_restore_unread;
} PspSiteDataRestore;

typedef struct PspCaptivePortal PspCaptivePortal;

/* What the failed-load recovery sheet can do. An ordinary failed navigation
   sits over its incumbent page, so Return only dismisses the sheet. Only a
   successfully committed blank page needs Return to move history (in the
   exact direction that restores the originating entry) or, when there is no
   history predecessor, to reopen native Home. */
typedef enum {
    PSP_RECOVERY_OFFER_NONE = 0,
    PSP_RECOVERY_OFFER_OVER_INCUMBENT,
    PSP_RECOVERY_OFFER_RETURN_BACK,
    PSP_RECOVERY_OFFER_RETURN_FORWARD,
    PSP_RECOVERY_OFFER_RETURN_HOME
} PspRecoveryOffer;

/* The same offer without a history or Home return: what remains once a
   later failure overlays the page again or a commit supersedes it. */
static inline PspRecoveryOffer psp_recovery_offer_without_return(
    PspRecoveryOffer offer)
{
    return offer == PSP_RECOVERY_OFFER_NONE
        ? PSP_RECOVERY_OFFER_NONE : PSP_RECOVERY_OFFER_OVER_INCUMBENT;
}

/* Persistent state owned by one interactive-loop invocation. These are
   operation records and counters, not parallel media/network control state. */
typedef struct {
    uint32_t previous_buttons;
    /* Until this time a text field focused by page script opens the
       keyboard: the activating press's transient user activation. Zero when
       no activation is waiting on a late focus(). */
    uint64_t script_text_focus_deadline_us;
    PspUiToolbarInputState toolbar_input;
    TilefinchGamepadCapture gamepad_capture;
    TilefinchGamepadState gamepad_state;
    uint64_t navigation_job_started_us;
    /* Progress watchdog for the navigation started at the time above;
       restarted whenever that start time changes. */
    PspNavigationWatchdog navigation_watchdog;
    PspTabTransition tab_transition;
    PspRecoveryTracker recovery;
    PspExitPlan exit;
    PspSiteDataRestore site_data_restore;
    /* Declared admission state for this frame's optional pumps. */
    FramePumpFrame frame_pumps;
    bool transport_prepare_pending;
    unsigned transport_prepare_phase;
    PspReaderNavigation reader_navigation;
    PspCaptivePortal *captive_portal;
    bool blank_reader_recovery_pending;
    uint64_t blank_reader_recovery_generation;
    /* "Reload in Basic view": the next commit of basic_reload_url loaded
       without page JavaScript and is presented in Basic view. */
    bool basic_reload_pending;
    char basic_reload_url[NAVIGATION_URL_LIMIT];
    /* Settings -> Appearance -> Page zoom re-lays the page out once the
       choice has rested for PSP_PAGE_ZOOM_SETTLE_US, not on every press. */
    bool page_zoom_pending;
    uint64_t page_zoom_changed_us;
    /* The navigation generation already re-examined for the Basic fallback
       after its scripts failed post-commit, and the one already prompted
       (Ask), so neither repeats for one page. */
    uint64_t basic_failure_examined_generation;
    uint64_t basic_prompt_generation;
    /* Heavy pages (psp_app_heavy.c): the navigation generation examined,
       which offers and statuses it already showed, the page the offer was
       for, and the sites run for this session. */
    uint64_t heavy_generation;
    bool heavy_offer_shown;
    /* The frame offer (a frame holding a large script) was shown. */
    bool heavy_frame_offer_shown;
    bool heavy_status_shown;
    bool heavy_low_memory_shown;
    bool heavy_rescue_shown;
    /* This page's script-memory stop is noted for its site, and its site
       was checked for the "load without scripts?" offer (R5). */
    bool script_memory_noted;
    bool scripts_off_offer_checked;
    /* The offer on screen and the sites that let it pass this session. */
    PspScriptsOffSession scripts_off_session;
    uint64_t heavy_shell_since_us;
    /* Polls left before the page is weighed again (psp_app_heavy.c). */
    uint8_t heavy_measure_countdown;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    unsigned heavy_logged_class;
    size_t heavy_logged_waiting;
#endif
    char heavy_offer_url[NAVIGATION_URL_LIMIT];
    /* The profile the engine's per-site heavy resolver reads
       (psp_app_heavy_boot). */
    const BrowserProfile *heavy_profile;
    size_t heavy_session_site_count;
    char heavy_session_sites[PSP_HEAVY_SESSION_SITE_LIMIT]
                           [CONTENT_BLOCKER_HOST_LIMIT];
    /* The failed-load recovery sheet's offer; lifecycle_retry_url is the
       page Retry reloads while the offer is not NONE. */
    PspRecoveryOffer recovery_offer;
    uint8_t captive_portal_failure_count;
    char lifecycle_retry_url[NAVIGATION_URL_LIMIT];
    /* Callback-supervisor input waiting for the browser thread to regain a
       usable media pipeline. This is an input mailbox, not lifecycle state. */
    PspUiMediaIntent deferred_media_intent;
    bool deferred_media_intent_pending;
    /* Direct provider activation commits the player before any pressure
       reclaim. The job is armed only when decoder headroom is actually short
       and advances by one bounded phase per frame after that presentation. */
    BrowserOptionalMemoryReclaimJob provider_handoff_reclaim;
    uint64_t provider_handoff_reclaim_pump_us;
    bool provider_handoff_present_pending;
    bool validation_media_play_injected;
    bool validation_media_play_confirmed;
    bool media_stability_active;
    bool media_stability_auto_exit;
    uint64_t media_stability_started_us;
    uint64_t media_stability_next_sample_us;
    bool media_stability_forward_seek;
    bool media_stability_backward_seek;
    unsigned media_stability_loops;
    PspMediaStabilitySkew media_stability_skew;
    unsigned media_stability_min_free;
    unsigned media_stability_min_largest;
    int media_stability_start_capacity;
    int media_stability_start_percent;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    PspPowerTest power_test;
    PspPowerAutoTest power_auto;
    bool power_auto_boot_pending;
#endif
    PspScreenshotJob screenshot;
} PspInteractiveState;

/* window.alert/confirm/prompt (psp_app_page_dialog.c). Bind the owners the
   modal draws on and reads; they live for the process. */
void psp_page_dialog_bind(PspUiState *ui, PspEngineViews *views,
                          PspTextInputService *text_input,
                          PspInteractiveState *interactive,
                          Budget *budget, const char *argv0);
/* The platform page_dialog service (tilefinch/platform.h). */
bool psp_confirm_draft_loss(void *context);
/* Sample around a single start: Stay is not a transport failure to log. */
unsigned psp_draft_stays(void);
bool psp_page_dialog_show(void *context,
                          const TilefinchPageDialogRequest *request,
                          TilefinchPageDialogResponse *response);
/* Microseconds page dialogs have been open in all; a load loop pauses its
   watchdog by the growth (psp_navigation_watchdog_pause). */
uint64_t psp_page_dialog_open_us(void);
/* Another browser modal (the microphone prompt) was open this long. */
void psp_page_dialog_add_open_us(uint64_t open_us);

/* Page microphone capture (psp_app_media_capture.c). Bind the owners the
   prompt draws on, the budget its buffers come from and the profile it
   remembers answers in; they live for the process. Voice typing's
   microphone flag in TEXT_INPUT is shared, so the input is initialized
   once between them. */
void psp_media_capture_bind(PspUiState *ui, PspEngineViews *views,
                            PspTextInputService *text_input,
                            PspInteractiveState *interactive,
                            PspBrowserResources *browser, const char *argv0);
/* Fills the media_capture services (tilefinch/platform.h). */
void psp_media_capture_install(TilefinchPlatformServices *services);

/* src/psp_app/psp_app_input.c. Callback-thread media input crosses one
   generation-bearing supervisor fence, then returns to the ordinary browser-
   thread receiver through these helpers. */
/* During a media-open scope: refresh the supervisor's player snapshot and
   take any timeline press it holds as this loop's deferred intent. */
void psp_app_refresh_supervisor_media(
    PspInteractiveState *interactive, PspUiMediaState *media_ui);
void psp_app_capture_supervisor_media_intent(
    PspInteractiveState *interactive);
bool psp_app_dispatch_deferred_media_intent(
    PspMediaSession *media, PspInteractiveState *interactive);

void psp_home_sync_ui(
    PspUiState *ui, PspHomeSurface *surface, const BrowserProfile *profile,
    const BrowserTabs *tabs, bool engine_ready);
PspHomeTargetKind psp_home_target_kind(
    const PspHomeSurface *surface, size_t row, size_t *target);
const char *psp_home_target_url(
    const PspHomeSurface *surface, size_t row,
    const BrowserProfile *profile);
void psp_collections_sync_ui(
    PspUiState *ui, PspCollectionsSurface *surface,
    const BrowserProfile *profile, PspOfflineStore *offline_store,
    PspUiCollectionSection section);
const char *psp_collections_row_url(
    const PspCollectionsSurface *surface, size_t row);
PspUiCollectionSection psp_collections_action_section(
    PspUiAction action, PspUiCollectionSection current);

/* ---- UI command receiver --------------------------------------------- *
 *
 * PspApp is a borrowed view over the canonical process,
 * browser, interactive, and engine-view records. It owns none of them and
 * carries no lifecycle authority: boot constructs the owners, the named
 * interactive loop borrows them, and controlled teardown consumes them only
 * after the media/network machines have decided their terminal outcome.
 * Copying an owner into this view would lie about lifetime.
 *
 * PspAppFrameState is different by construction: its three values are
 * sampled afresh for one frame and cannot escape that iteration.
 */
typedef struct {
    PspProcessResources *process;
    PspBrowserResources *browser;

    PspEngineViews *views;

#ifdef TILEFINCH_PSP_LIVE_NETWORK
    PspNetwork *network;
    PspNetworkLifecycle *network_lifecycle;
    /* This boot's background update-available check. */
    PspUpdateCheck *update_check;
#endif
    PspInteractiveState *interactive;
} PspApp;

/* Opens the keyboard when page script focused a text field after an
   activation's frame, while that activation is still live. */
bool psp_open_keyboard_for_late_script_focus(PspApp *app);

/* The profile asks for update checks and a trusted endpoint exists for its
   channel: the settings half of the update check's eligibility (see
   tilefinch/psp_update_check.h), used at boot and after every change. */
bool psp_app_update_check_configured(const BrowserProfile *profile,
                                     const PspBootConfig *config);

/* Rebuilt every iteration of the interactive loop. */
typedef struct {
    uint64_t ui_sample_us;
    /* A press the supervisor queued during page work: when it was made. */
    uint64_t replayed_press_us;
    bool page_dirty;
    /* A focus placeholder reached scanout; keep its raster job, but avoid
       another partial-frame publication until useful progress accumulates. */
    bool focus_partial_presented;
    bool pointer_activation;
    /* The activation came from a cursor click on the loading page. */
    bool preview_pointer;
    int preview_pointer_x;
    int preview_pointer_y;
    /* The previous iteration published a canvas frame: this one will
       render and present again after the page's animation callbacks. */
    bool canvas_live;
    /* The previous iteration skipped the page's callbacks for a focus
       move; this one must run them. */
    bool runtime_deferred;
    /* Set by a focus action that presented over a live canvas: skip this
       iteration's page callbacks (and so its second composition). */
    bool defer_runtime;
} PspAppFrameState;

/* Applies a Page zoom change once it has settled (psp_app_settings.c);
   called every frame, it does nothing while no change is waiting. */
void psp_app_page_zoom_settle(PspApp *app, PspAppFrameState *frame);

/* src/psp_app/psp_app_captive_portal.c. One user-triggered probe and one
   ephemeral sign-in tab; no background connectivity polling. */
bool psp_captive_portal_start(PspApp *app, PspAppFrameState *frame);
void psp_captive_portal_pump(PspApp *app, PspAppFrameState *frame);
bool psp_app_background_handle_frame(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent,
    uint64_t now_us);
void psp_captive_portal_navigation_settled(
    PspApp *app, PspAppFrameState *frame, bool succeeded, bool cancelled);
bool psp_captive_portal_cancel(PspApp *app, PspAppFrameState *frame);
/* Whether shutdown may capture the live document into ordinary tab/recovery
   state after retiring an ephemeral sign-in page. */
bool psp_captive_portal_destroy(PspApp *app);
bool psp_captive_portal_active(const PspInteractiveState *interactive);

/* src/psp_app/psp_app_youtube.c */
const char *psp_app_youtube_login_boot(PspProcessResources *, PspBrowserResources *);
bool psp_app_youtube_login_poll(PspApp *app);
void psp_app_youtube_login_action(PspApp *, PspAppFrameState *, const PspUiIntent *);
void psp_app_youtube_login_setting(PspApp *, PspAppFrameState *, unsigned policy);
bool psp_app_youtube_login_clear(PspApp *app);
void psp_app_youtube_preresolve_tick(
    PspApp *app, const PspAppFrameState *frame, const PspUiIntent *intent,
    bool render_job_pending, bool offline_download_active,
    bool input_active);

/* src/psp_app/psp_app_surfaces.c -- declared after PspApp because they take
   it. Every internal-home navigation goes through these two; see the
   definitions for why the classifier and the routing must stay paired. */
void psp_show_native_home(PspApp *app);
bool psp_route_native_home(PspApp *app, const char *url);
/* Show native COLLECTIONS on `section` with its rows synced: the open half
   of every route that lands there. `reopen` re-enters the surface even when
   it is already showing (resetting its selection); without it an open
   surface only changes section rows. */
void psp_open_native_collections(
    PspApp *app, PspUiCollectionSection section, bool reopen);

/* src/psp_app/psp_app_actions.c */
#ifdef TILEFINCH_PSP_LIVE_NETWORK
/* Brings the network up for an action about to fetch url; false when the
   caller must abandon the action. */
bool psp_action_network_ready(PspApp *app, const char *method,
                              const char *url,
                              const uint16_t *engine_frame);
#endif
/* Offers a file download for url (NULL: nothing to offer). */
void psp_app_offer_file(PspApp *app, PspAppFrameState *frame,
                        const char *url, const char *failure_status);

/* psp_app_surfaces.c: Opens the selected COLLECTIONS row (bookmark, history entry, saved page, download or offline app). */
void psp_app_collection_activate(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent, const uint16_t *engine_frame);
/* psp_app_surfaces.c: Opens, switches to or closes a tab and lands on its destination. */
void psp_app_tab_request(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent, const uint16_t *engine_frame);
/* psp_app_page.c: Page tools -> Reader: enter or leave the extracted Reader presentation for the current page. */
void psp_app_toggle_reader(
    PspApp *app, PspAppFrameState *frame);
/* psp_app_input.c: Captures the visible frame and starts the bounded PNG writer. */
void psp_app_take_screenshot(
    PspApp *app, const uint16_t *engine_frame);
/* src/psp_app/psp_app_activation.c: a Cross/Enter press on the page. */
typedef struct {
    ControllerAction action;
    bool activated;
    bool preview;
    size_t activations_before;
} PspPageActivation;
bool psp_app_activate_page(
    PspApp *app, PspAppFrameState *frame, bool enter_only,
    const uint16_t *engine_frame, PspPageActivation *activation);
void psp_app_route_controller_action(
    PspApp *app, PspAppFrameState *frame, const uint16_t *engine_frame,
    ControllerAction *action);
void psp_app_dispatch_activation(
    PspApp *app, PspAppFrameState *frame, bool enter_only,
    const uint16_t *engine_frame);
void psp_app_embed_hop_tick(PspApp *app, PspAppFrameState *frame);

/* src/psp_app/psp_app_actions.c */
void psp_app_dispatch_action(
    PspApp *app, PspAppFrameState *frame, PspUiIntent *intent);
/* Sample the frame facts and ask the declared pump policy
   (include/tilefinch/frame_pumps.h). local_facts carries the FRAME_FACT_*
   bits only the caller can observe: input, page dirt and the render job. */
bool psp_app_frame_pump_admit(PspApp *app, FramePumpId id,
                              uint32_t local_facts);
void psp_app_frame_pump_ran(PspApp *app, FramePumpId id);
/* Admission and the slice record in one call, for a pump whose slice follows
   admission unconditionally. Every pump site uses either this or the pair
   above; tests/test_psp_sdk_contracts.py checks that none is left out. */
bool psp_app_frame_pump_run(PspApp *app, FramePumpId id);
void psp_app_pump_provider_handoff_reclaim(
    PspApp *app, uint64_t frame_us, bool player_presented);
/* src/psp_app/psp_app_storage.c */
void psp_app_site_storage_boot(PspProcessResources *process,
                               PspBrowserResources *browser);
void psp_app_site_storage_sync_ui(PspUiState *ui,
                                  const BrowserSession *session,
                                  const BrowserProfile *profile,
                                  const char *url);
/* Shows a pending Memory Stick offer over the page; true when it opened. */
bool psp_app_site_storage_poll(PspApp *app);
/* src/psp_app/psp_app_page.c (needs PspApp) */
/* Basic view on the page at url (Page tools, the recovery sheet and the
   automatic fallback alike). Enabling presents the prepared Basic tree:
   presentation CSS first, then activation, which retires the page's realms.
   Disabling puts the raw sheet back. Either way the chrome, the engine
   views and focus follow, and *page_dirty is set. A refusal leaves the
   view and the sheet as they were and returns false. */
bool psp_app_set_basic_view(PspApp *app, const char *url, bool enable,
                            bool *page_dirty);
bool psp_app_restore_basic_history_style(
    BrowserEngine *engine, const char *url, void *opaque);
/* A bot wall whose page paints nothing (navigation_bot_wall) keeps its
   notice up instead of leaving the reader a blank page: while the notice is
   still the toast on screen it is extended before it runs out. Once the
   page paints, or another status takes the toast, it runs out as usual.
   The toast is already on screen, so the chrome does not change. */
void psp_app_bot_wall_poll(PspApp *app);
/* src/psp_app/psp_app_heavy.c */
/* Installs the per-site heavy-page policy on the engine: every page realm
   starts with its own site's choice (remembered, this session's, else the
   setting). */
void psp_app_heavy_boot(BrowserEngine *engine, const BrowserProfile *profile,
                        PspInteractiveState *interactive, PspUiState *ui);
bool psp_app_heavy_poll(PspApp *app);
/* The reader's answer to the "load without scripts?" offer. */
void psp_app_scripts_off_answer(PspApp *app, PspAppFrameState *frame,
                                bool accept);
void psp_app_heavy_action(PspApp *app, PspAppFrameState *frame,
                          const PspUiIntent *intent);
bool psp_app_heavy_setting(PspApp *app, PspAppFrameState *frame,
                           const PspUiIntent *intent);
/* The recovery sheet over the committed page, titled for a page too heavy
   for the PSP (src/psp_script_main.c). */
void psp_present_heavy_recovery(PspApp *app, const char *loaded_url,
                                const char *detail, uint8_t actions);
void psp_app_site_storage_action(PspApp *app, PspAppFrameState *frame,
                                 const PspUiIntent *intent);
bool psp_app_site_storage_setting(PspApp *app, PspAppFrameState *frame,
                                  const PspUiIntent *intent);
/* Keep compiled scripts: configures the persistent compiled-script tier at
   boot from the profile (boot.cfg module_cache_dir, a development override,
   was applied with the engine), and clears it on request. */
void psp_app_script_cache_boot(PspProcessResources *process,
                               PspBrowserResources *browser);
/* src/psp_app/psp_app_settings.c */
void psp_app_apply_setting(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent);
void psp_app_handle_theme_catalog(
    PspApp *app, PspAppFrameState *frame, const PspUiIntent *intent);
void psp_app_refresh_network_profile_label(PspApp *app, int profile);
bool psp_app_edit_developer_update_url(
    PspApp *app, PspAppFrameState *frame);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
bool psp_app_set_video_decoder(PspApp *app);
void psp_app_seed_video_decoder_choice(
    PspUiState *ui, const PspBootConfig *config);
#endif

#ifdef TILEFINCH_PSP_VALIDATION_LOG
/* src/psp_app/psp_app_input_script.c. Present only in validation builds;
   shipping EBOOTs link neither the glue nor the parser. */
bool psp_input_script_begin(
    const TilefinchInstallPaths *install_paths, const char *argv0,
    const char *name);
bool psp_input_script_running(void);
unsigned psp_input_script_step_now(const char **kind);
bool psp_input_script_report_pending(void);
void psp_input_script_interrupt_by_user(void);
bool psp_input_script_frame(
    PspUiInput *input, bool ready, bool page_ready);
void psp_webgl_measurement_mark(const char *mark, bool owner);
void psp_webgl_measurement_main_frame(void);
bool psp_input_script_busy_frame(PspUiInput *input);
uint64_t psp_input_script_request_time(uint64_t sampled_us);
void psp_input_script_measure_presented(const PspUiState *ui);
bool psp_input_script_text_frame(PspUiInput *input);
void psp_input_script_observe(
    const PspUiIntent *intent, const PspUiState *ui);
void psp_input_script_observe_page(
    const PspEngineViews *views, const BrowserEngine *engine);
/* Performs the page action (focus-page-media) of a step firing now. */
void psp_input_script_page_actions(BrowserEngine *engine);
void psp_input_script_observe_media(
    const PspUiMediaIntent *intent, const PspUiMediaState *media);
void psp_input_script_observe_gamepad(
    bool connected, uint32_t buttons, int16_t axis_x, int16_t axis_y,
    bool published);
uint16_t psp_input_script_diagnostic_step(void);
uint32_t psp_input_script_diagnostic_buttons(void);
void psp_input_script_capture_live_mark(
    const uint16_t *frame, size_t pixels, size_t stride_pixels);
void psp_input_script_capture_named(
    const char *mark, const uint16_t *frame, size_t pixels,
    size_t stride_pixels);
/* Retain a validation-only burst of the actual scanout buffers accepted
   around a subtitle transition. Writes are deferred to the script summary,
   so observation cannot manufacture the presentation fault it measures. */
void psp_input_script_capture_media_present(
    const PspUiMediaState *media, const uint16_t *pixels_565,
    const uint32_t *pixels_8888, size_t stride_pixels,
    bool video_surface, unsigned buffer_index, bool skipped,
    bool supervisor, const MediaVideoFrame *frame,
    const PspMediaPresentRecord *records, size_t record_count);
void psp_input_script_summary(void);
#endif

#ifdef TILEFINCH_PSP_LIVE_NETWORK
struct PspNetworkLifecycle {
    PspNetworkSupervisor machine;
    PspNetworkRequestTable requests;
    uint64_t next_generation;
    uint64_t request_generation[PSP_NETWORK_REQUEST_COUNT];
    PspNetworkRejoinOperation rejoin;
    PspNetworkShutdownOperation shutdown;
    uint64_t next_health_probe_us;
    uint64_t drain_deadline_us;
    uint32_t health_probes;
    uint32_t regressions;
    bool rejoin_active;
    bool shutdown_active;
    bool quiesce_requested;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    uint32_t events;
    uint32_t mismatches;
    uint32_t violations;
    uint32_t lease_wedges;
    unsigned trace_head;
    unsigned trace_count;
    PspNetworkSupervisorEventType trace_event[16];
    PspNetworkSupervisorState trace_from[16];
    PspNetworkSupervisorState trace_to[16];
    PspNetworkSupervisorState trace_expected[16];
    uint32_t trace_violations[16];
    const char *trace_checkpoint[16];
#endif
};

/* src/psp_app/psp_app_network.c */
bool psp_network_status_active(PspNetworkStatus status);
void psp_network_lifecycle_init(PspNetworkLifecycle *lifecycle);
void psp_network_lifecycle_bind(PspNetworkLifecycle *lifecycle);
void psp_network_lifecycle_request(
    PspNetworkLifecycle *lifecycle, PspNetworkRequester requester,
    bool active, int profile_index, const PspNetwork *network,
    PspNetworkSupervisorState expected, const char *checkpoint);
void psp_network_lifecycle_ladder_terminal(
    PspNetworkLifecycle *lifecycle, const PspNetwork *network,
    const char *checkpoint);
void psp_network_lifecycle_suspend(
    PspNetworkLifecycle *lifecycle, const PspNetwork *network,
    bool retain_ready_stack, const char *checkpoint);
void psp_network_lifecycle_resume_result(
    PspNetworkLifecycle *lifecycle, const PspNetwork *network,
    bool retained_ready, bool healthy, const char *checkpoint);
void psp_network_lifecycle_report(PspNetworkLifecycle *lifecycle);
bool psp_network_lifecycle_started(const PspNetworkLifecycle *lifecycle);
bool psp_network_lifecycle_ready(const PspNetworkLifecycle *lifecycle);
bool psp_network_lifecycle_warming(const PspNetworkLifecycle *lifecycle);
void psp_network_lifecycle_pump(
    PspNetworkLifecycle *lifecycle, PspNetwork *network,
    uint64_t now_us);
void psp_report_network_result(PspNetwork *network);
bool psp_connect_network(PspNetwork *network, int profile_index,
                         const uint16_t *frame, PspUiState *ui);
bool psp_shutdown_network_logged(PspNetwork *network);
bool psp_ensure_network_for_navigation(
    PspNetwork *network, PspNetworkLifecycle *lifecycle, int profile_index,
    const char *method, const char *url, bool present_destination,
    const uint16_t *frame, PspUiState *ui);
bool psp_app_ensure_network_for_navigation(PspApp *app, const char *method,
    const char *url, const uint16_t *frame);
void psp_app_prepare_transport(PspApp *app, uint32_t facts, bool connection_wait);
#endif

/* User-initiated optional-model work is deliberately cold. Keeping its
   orchestration outside main preserves the PSP hot-symbol ratchet and makes
   ordinary page/video frames pay only this one inactive call. */
bool psp_voice_component_handle_frame(
    PspApp *app, const PspUiIntent *intent, uint64_t now_us);
BrowserGlyphLanguage psp_ui_language_glyphs(const BrowserProfile *profile);
bool psp_ui_language_font_available(const PspBrowserResources *browser);
bool psp_ui_language_handle_frame(PspApp *app, const PspUiIntent *intent, uint64_t now_us);
void psp_ui_language_destroy(PspBrowserResources *browser);
/* Once per boot, when the UI is first idle: offers the Interface language
   row if the saved language's catalog or glyph pack needs a download. */
bool psp_ui_language_repair_poll(PspApp *app);
const char *psp_glyph_component_request_pack(PspApp *app, TilefinchGlyphPack pack);

bool psp_glyph_component_handle_frame(
    PspApp *app, const PspUiIntent *intent, uint64_t now_us);
/* A page dialog's text can use a script the page's own text does not, and
   the main loop, which reads pack glyphs, is blocked while it is open. Each
   call attaches at most one pack for the dialog's text and reads one unit of
   pending glyph data; true means the dialog should be drawn again. The
   engine is told on the next main-loop frame, not from inside page script. */
bool psp_glyph_component_dialog_glyphs(
    PspApp *app, const char *message, const char *value);
/* The app the page dialog uses for glyphs while the interactive loop runs;
   NULL outside it. */
void psp_page_dialog_set_app(PspApp *app);

#endif /* TILEFINCH_PSP_APP_INTERNAL_H */
