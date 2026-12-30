#ifndef TILEFINCH_BROWSER_ENGINE_H
#define TILEFINCH_BROWSER_ENGINE_H

#include "tilefinch/runtime_types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/turn.h"
#include "tilefinch/view_limits.h"

typedef TilefinchNavigationPhase BrowserNavigationPhase;
#define BROWSER_NAVIGATION_PHASE_CONNECTING TILEFINCH_NAVIGATION_PHASE_CONNECTING
#define BROWSER_NAVIGATION_PHASE_RECEIVING TILEFINCH_NAVIGATION_PHASE_RECEIVING
#define BROWSER_NAVIGATION_PHASE_RUNNING_SCRIPTS TILEFINCH_NAVIGATION_PHASE_RUNNING_SCRIPTS
#define BROWSER_NAVIGATION_PHASE_FINISHING TILEFINCH_NAVIGATION_PHASE_FINISHING
#include "tilefinch/content_blocker.h"
#include "tilefinch/page_outline.h"
#include "tilefinch/page_selection.h"
#include "tilefinch/controller.h"
#include "tilefinch/diagnostics.h"
#include "tilefinch/document_backing.h"
#include "tilefinch/feed_view.h"
#include "tilefinch/font.h"
#include "tilefinch/navigation.h"
#include "tilefinch/render.h"
#include "tilefinch/reader_mode.h"
#include "tilefinch/session.h"
#include "tilefinch/tls_session_store.h"

#define BROWSER_ENGINE_PROFILE_NAME_LIMIT 32
#define BROWSER_ENGINE_PATH_LIMIT 512
/* The device profile's recommended page budget, browser_config_init's
   default for embedders; the PSP app runs BROWSER_PSP_APP_MEMORY_LIMIT_MB. */
#define BROWSER_PSP_RECOMMENDED_CONTENT_LIMIT (24u * 1024u * 1024u)
#define BROWSER_PSP_STRICT_CONTENT_LIMIT (16u * 1024u * 1024u)
/* The process-global TLS ticket arena is a fixed part of this non-page
   reserve, so remote sessions cannot consume page-admissible heap. */
#define BROWSER_PSP_TLS_SESSION_STORE_RESERVE_BYTES \
    TLS_SESSION_STORE_STORAGE_BYTES
#define BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE (8u * 1024u * 1024u)
_Static_assert(BROWSER_PSP_TLS_SESSION_STORE_RESERVE_BYTES
                   <= BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE,
               "TLS session arena must fit the PSP non-page reserve");
/* The strict profile's installed-app QuickJS heap floor (the app's is
   BROWSER_PSP_APP_INSTALLED_APP_HEAP_MB; see docs/GAME_PROFILE.md,
   "Installed-app heap"). */
#define BROWSER_PSP_STRICT_INSTALLED_APP_HEAP (6u * 1024u * 1024u)
/* Default module bytecode ceilings (BrowserConfig.module_bytecode_cache_limit).
   See .private-investigations/MEMORY_EXPERIMENTS.md for the measurement. */
#define BROWSER_MODULE_BYTECODE_CACHE_BYTES (1024u * 1024u)
#define BROWSER_MODULE_BYTECODE_CACHE_STRICT_BYTES (512u * 1024u)
/* The default classic-script bytecode ceilings
   (BrowserConfig.classic_bytecode_cache_limit) are in session.h, whose
   browser_session_init applies the same default. */

#include "tilefinch/device_defaults.h"
/* STRICT is an engineering pressure profile (16 MiB page, 4 MiB heap, 1 MiB
   of script source); REALISTIC is the PSP app's own configuration
   (browser_config_apply_psp_app_defaults). */
typedef enum {
    BROWSER_PSP_MEMORY_STRICT = 0,
    BROWSER_PSP_MEMORY_REALISTIC
} BrowserPspMemoryProfile;

typedef struct {
    char name[BROWSER_ENGINE_PROFILE_NAME_LIMIT];
    unsigned target_clock_mhz;
    int framebuffer_width;
    int framebuffer_height;
    int navigation_viewport_width;
    size_t recommended_memory_limit;
    size_t minimum_non_page_reserve;
    size_t maximum_tile_capacity;
} BrowserDeviceProfile;

typedef struct {
    bool enabled;
    bool document_scripts_enabled;
    /* Trusted, native-by-default selection copied into new navigation realms.
       This does not switch the backend of an already-created runtime. */
    bool game_audio_internal_slots;
    ScriptExecutionPolicy execution_policy;
    size_t heap_limit;
    /* QuickJS heap floor for an installed app launched from the offline
       library (0: same as heap_limit). It is carved from memory_limit like
       every other heap, and applies only to that app's top-level realm. */
    size_t installed_app_heap_limit;
    unsigned runtime_timeout_ms;
    size_t maximum_scripts;
    size_t maximum_total_bytes;
    size_t maximum_file_bytes;
    long network_timeout_ms;
#ifdef TILEFINCH_MULTITOUCH
    bool multitouch;
#endif
} BrowserJavaScriptConfig;

typedef struct {
    bool enabled;
    bool web_fonts_enabled;
    WebFontMode web_font_mode;
    size_t maximum_stylesheets;
    size_t maximum_stylesheet_bytes;
    size_t maximum_stylesheet_file_bytes;
    size_t maximum_font_attempts;
    size_t maximum_font_bytes;
    size_t maximum_font_file_bytes;
    size_t maximum_font_face_backend_bytes;
    size_t maximum_images;
    size_t maximum_image_bytes;
    size_t maximum_image_file_bytes;
    size_t maximum_decoded_image_bytes;
    long timeout_ms;
    /* Each deferred image batch is published through a full relayout that
       costs about what the committed page's layout cost. When that layout
       needed more work units than this, the deferred queue is finished
       unloaded instead of reflowing the page for seconds per batch. Zero
       disables the guard. */
    size_t maximum_publication_work_units;
} BrowserResourceConfig;

typedef struct {
    bool enabled;
    bool staged_loading;
    size_t maximum_total_bytes;
    /* Optional faces are published through a full relayout that costs about
       what the committed page's layout cost. When that layout needed more
       work units than this, keep the fallback faces for the page instead of
       staging a batch whose publication would block for seconds. Zero
       disables the guard. */
    size_t maximum_publication_work_units;
    char sans_path[BROWSER_ENGINE_PATH_LIMIT];
    char serif_path[BROWSER_ENGINE_PATH_LIMIT];
    char sans_italic_path[BROWSER_ENGINE_PATH_LIMIT];
    char sans_bold_path[BROWSER_ENGINE_PATH_LIMIT];
    char serif_bold_path[BROWSER_ENGINE_PATH_LIMIT];
    char metric_sans_path[BROWSER_ENGINE_PATH_LIMIT];
    char metric_sans_bold_path[BROWSER_ENGINE_PATH_LIMIT];
} BrowserFontConfig;

typedef struct {
    TilefinchDiagnosticCallback callback;
    void *opaque;
    TilefinchDiagnosticSeverity minimum_severity;
} BrowserDiagnosticConfig;

typedef struct {
    BrowserDeviceProfile device;
    /* Memory intentionally unavailable to page-owned allocations: PSP UI,
       thread stacks, TLS/backend state, sockets and fragmentation headroom. */
    size_t non_page_memory_reserve;
    size_t memory_limit;
    size_t history_capacity;
    size_t session_cache_limit;
    /* In-memory ES module bytecode kept across page loads (zero disables).
       Separate from session_cache_limit: its entries are compiler output,
       not HTTP responses, and a revisit or self-reload of a module-heavy app
       hits them where the small response cache holds almost none of its
       modules. Charged to the same page Budget and reclaimed with it. */
    size_t module_bytecode_cache_limit;
    /* In-memory classic external-script bytecode, the same way (zero
       disables). It used to hang off HTTP response entries and was evicted
       with them, which left almost nothing for a revisit. */
    size_t classic_bytecode_cache_limit;
    /* Optional persistent compiled-script directory (empty: off, the
       default), whether this engine writes to it, and its size ceiling
       (zero: BROWSER_SCRIPT_DISK_DEFAULT_BYTES); see
       browser_session_script_disk_configure. */
    char script_cache_dir[BROWSER_SCRIPT_DISK_DIRECTORY_LIMIT];
    bool script_cache_write;
    size_t script_cache_limit;
    size_t maximum_document_bytes;
    long navigation_timeout_ms;
    NavigationReplacementMode navigation_replacement_mode;
    /* Optional authored CSS viewport override used by lab/device profiles.
       Zero selects the document/default viewport; otherwise both dimensions
       must be positive and bounded. */
    int declared_css_width;
    int declared_css_height;
    /* Present the authoritative first viewport before commit/history/UI
       setup. Admission remains bounded and, when the engine owns its tile
       cache, that raster work is promoted into the committed renderer. */
    bool progressive_first_paint;
    /* In-place relayouts of a page whose last complete layout took at
       least this long show the screens around the reader first and finish
       in idle work (UINT64_MAX: always relayout synchronously). */
    uint64_t relayout_preview_threshold_us;
    size_t tile_capacity;
    /* Optional fonts and deferred images wait for queued startup scripts
       for at most this long after the page's runtime appears; the runtime
       turn cap applies as well. Zero keeps only the turn cap. */
    uint64_t startup_resource_deferral_us;
    uint64_t idle_work_budget_us;
    size_t idle_work_maximum_units;
    Canvas2DLimits canvas_2d;
    /* Detached Image() loads: separate encoded and decoded ceilings.
       Zero selects the existing 1 MiB default; the page Budget still owns
       all bytes. An explicit limit also extends canvas image-source imports
       without changing destination or per-response limits. */
    size_t maximum_detached_image_bytes;
    BrowserJavaScriptConfig javascript;
    BrowserResourceConfig resources;
    BrowserFontConfig fonts;
    BrowserDiagnosticConfig diagnostics;
} BrowserConfig;

typedef enum {
    BROWSER_ENGINE_ACTIVE = 0,
    BROWSER_ENGINE_SHUTDOWN
} BrowserEngineState;

typedef struct {
    BrowserEngineState state;
    size_t control_bytes;
    size_t framebuffer_bytes;
    size_t non_page_memory_reserve;
    size_t budget_limit;
    size_t budget_current;
    size_t budget_peak;
    size_t budget_external_reserved;
    size_t budget_external_reserved_peak;
    size_t session_inline_accounting_bytes;
    size_t budget_active_allocations;
    size_t budget_largest_allocation;
    size_t allocation_failures;
    bool page_loaded;
    bool fonts_ready;
    bool controller_ready;
    bool render_ready;
    DocumentBackingKind backing_kind;
    size_t loads_started;
    size_t loads_committed;
    size_t loads_cancelled;
    size_t pages_destroyed;
    size_t controller_focus_moves;
    size_t controller_activations;
    size_t controller_text_edits;
    size_t rendered_frames;
    size_t unchanged_runtime_frames_suppressed;
    uint64_t maximum_render_us;
    size_t idle_jobs_scheduled;
    size_t idle_jobs_completed;
    size_t idle_jobs_cancelled;
    size_t idle_slices;
    size_t idle_slice_overruns;
    size_t idle_image_admission_skips;
    uint64_t idle_work_us;
    uint64_t maximum_idle_slice_us;
    uint64_t maximum_idle_unit_us;
    size_t startup_visual_slices;
    uint64_t startup_visual_us;
    uint64_t maximum_startup_visual_slice_us;
    uint64_t maximum_startup_visual_unit_us;
    size_t diagnostics_emitted;
    size_t diagnostics_filtered;
    TilefinchDiagnosticSubsystem last_diagnostic_subsystem;
    TilefinchDiagnosticCode last_diagnostic_code;
    NavigationPerformance navigation;
} BrowserEngineMetrics;

/* Validation-only phase attribution for BrowserEngine construction. Release
   builds return false from browser_engine_creation_metrics() and carry no
   per-engine storage for these timestamps. */
typedef struct {
    uint64_t control_ready_us;
    uint64_t session_ready_us;
    uint64_t blocker_ready_us;
    uint64_t navigation_ready_us;
    uint64_t fonts_ready_us;
    uint64_t framebuffer_ready_us;
} BrowserEngineCreationMetrics;


typedef enum {
    BROWSER_OPTIONAL_RECLAIM_FONT_STAGING = 0,
    BROWSER_OPTIONAL_RECLAIM_SESSION_CACHE,
    BROWSER_OPTIONAL_RECLAIM_RENDER_CACHE,
    BROWSER_OPTIONAL_RECLAIM_JS_FIRST_GC,
    BROWSER_OPTIONAL_RECLAIM_JS_SECOND_GC,
    BROWSER_OPTIONAL_RECLAIM_JS_TRIM,
    BROWSER_OPTIONAL_RECLAIM_PHASE_COUNT
} BrowserOptionalMemoryReclaimPhase;

/* A pressure-triggered, one-phase-per-pump reclaim. `target_remaining_bytes`
   is a headroom goal, not an amount to evict; the job stops as soon as the
   shared Budget reaches it. */
typedef struct {
    BrowserOptionalMemoryReclaim reclaimed;
    size_t target_remaining_bytes;
    BrowserOptionalMemoryReclaimPhase phase;
    bool active;
} BrowserOptionalMemoryReclaimJob;

typedef struct BrowserEngine BrowserEngine;

/* Optional frontend stylesheet policy for reopening Basic on Back/Forward.
   Apply the Basic stylesheet, not a navigation or a change of UI state.
   NULL selects the built-in default Basic stylesheet. */
typedef bool (*BrowserBasicHistoryStyle)(BrowserEngine *, const char *, void *);
void browser_engine_set_basic_history_style(
    BrowserEngine *engine, BrowserBasicHistoryStyle apply, void *opaque);

typedef TilefinchNavigation BrowserNavigationJobStatus;
#define BROWSER_NAVIGATION_JOB_IDLE TILEFINCH_NAV_IDLE
#define BROWSER_NAVIGATION_JOB_PENDING TILEFINCH_NAV_LOADING
#define BROWSER_NAVIGATION_JOB_SUCCEEDED TILEFINCH_NAV_SUCCEEDED
#define BROWSER_NAVIGATION_JOB_FAILED TILEFINCH_NAV_FAILED
#define BROWSER_NAVIGATION_JOB_CANCELLED TILEFINCH_NAV_CANCELLED

typedef struct {
    NavigationLoadQuota load;
} BrowserNavigationJobQuota;

typedef struct {
    BrowserNavigationJobStatus status;
    /* For a site adapter's navigation, load carries the adapter's transport
       counters and its progress_units (see SiteAdapterLoadMetrics). */
    NavigationLoadMetrics load;
    /* Monotonic overall navigation completion, from 0 through 1000. It
       combines transport progress with explicit parse/build/commit phases. */
    size_t completion_per_mille;
    uint64_t elapsed_us;
    uint64_t navigation_session_started_us;
    uint64_t provisional_capture_started_us;
    uint64_t provisional_first_present_us;
    uint64_t maximum_transform_slice_us;
    uint64_t maximum_irreducible_unit_us;
    /* Final commit of a bounded adapter-authored document. These deltas keep
       provider transform time separate from generic parser/style/layout
       cost without embedding a precompiled page in the executable. */
    uint64_t adapter_commit_us;
    uint64_t adapter_parse_us;
    uint64_t adapter_style_us;
    uint64_t adapter_resource_us;
    uint64_t adapter_layout_us;
    uint64_t adapter_runtime_us;
    uint64_t adapter_request_wall_us;
    uint64_t adapter_transport_total_us;
    uint64_t adapter_dns_us;
    uint64_t adapter_tcp_us;
    uint64_t adapter_tls_us;
    uint64_t adapter_server_us;
    uint64_t adapter_body_transfer_us;
    uint64_t adapter_admission_collect_us;
    size_t adapter_transport_samples;
    size_t adapter_reused_connections;
    size_t adapter_document_cache_hits;
    size_t adapter_document_cache_stores;
    size_t pump_calls;
    size_t incumbent_pages_preserved;
    size_t provisional_paints;
    size_t provisional_scrolls;
    size_t provisional_bytes;
    int provisional_scroll_y;
    /* How far down the page a reader can bring content on screen while the
       navigation is still pending: where the deepest preview's laid-out
       content ends, in page pixels, and when that preview was painted
       (relative to the navigation start, like
       provisional_first_present_us). */
    int provisional_reach_px;
    uint64_t provisional_reach_us;
    /* What the reader's screen showed, relative to the navigation start
       like provisional_first_present_us, which counts any preview frame:
       when a presented, fully rasterized screen at the reader's position
       (a load preview's, or the committed page's as the load ends) first
       held non-space text or a decoded image, and when it first held
       text. 0 = not by the end of the load. */
    uint64_t first_content_us;
    uint64_t first_text_us;
    /* The load preview's reading hint: when a presented preview screen
       first held neither while the preview held some further down, and
       when that ended (the screen showed content, a page press moved the
       preview, or the load ended). 0 = never shown. */
    uint64_t reading_hint_shown_us;
    uint64_t reading_hint_cleared_us;
    size_t transform_slices;
    size_t transform_quota_overruns;
    /* Largest native adapter transform slice in bytes. */
    size_t maximum_transform_slice_bytes;
    size_t irreducible_unit_overruns;
} BrowserNavigationJobMetrics;

typedef TilefinchPreview BrowserProvisionalViewport;

void browser_device_profile_psp3000(BrowserDeviceProfile *profile);
/* Low-level base for custom devices. NULL keeps the historical PSP geometry
   and conservative limits, not the shipping application's settings. */
void browser_config_init(BrowserConfig *config,
                         const BrowserDeviceProfile *profile);
/* Fresh, independent configurations. Supply fonts, platform services and
   explicit overrides afterwards. No device probing or allocation here. */
bool browser_config_init_psp(BrowserConfig *config, BrowserPspMemoryProfile profile);
enum { BROWSER_VIEW_DOCUMENT_BYTES = 2 * 1024 * 1024 };
bool browser_config_init_embedded(BrowserConfig *config, int width, int height,
                                  size_t memory_bytes, bool javascript);
bool browser_config_init_desktop(BrowserConfig *config, size_t memory_bytes);
bool browser_config_init_view(BrowserConfig *config, int width, int height,
                              size_t memory_bytes, bool javascript, bool desktop);
/* Unlike the initializers, these apply only the named limits in place. */
bool browser_config_apply_psp_memory_profile(
    BrowserConfig *config, BrowserPspMemoryProfile profile);
/* The BROWSER_PSP_APP_* configuration with the realistic execution policy.
   Callers apply boot-time overrides (and fonts) afterwards. */
bool browser_config_apply_psp_app_defaults(BrowserConfig *config);
/* The script admission limits the PSP app and the lab both derive from their
   boot settings: installs the execution policy for `profile`, then the
   script count and byte limits, clamping the per-file limit to the total
   and then to the policy's host compile ceiling. False when the profile has
   no policy. */
bool browser_config_apply_script_limits(
    BrowserConfig *config, ScriptExecutionProfile profile,
    size_t maximum_scripts, size_t maximum_total_bytes,
    size_t maximum_file_bytes);
bool browser_config_set_font_paths(
    BrowserConfig *config, const char *sans_path, const char *serif_path,
    const char *sans_italic_path, const char *sans_bold_path,
    const char *serif_bold_path, const char *metric_sans_path,
    const char *metric_sans_bold_path, size_t maximum_total_bytes);
void browser_config_set_staged_font_loading(
    BrowserConfig *config, bool staged);
bool browser_config_validate(const BrowserConfig *config,
                             char *error, size_t error_capacity);

/*
 * BrowserEngine is heap-resident so its fixed control block never consumes a
 * PSP thread stack.  The content budget begins after that fixed control block
 * and accounts for the framebuffer, session, page, fonts, and render caches.
 * Only one allocation owner may be active. Ordinary creates are exclusive;
 * cooperative SDK views explicitly opt into one shared owner.
 */
BrowserEngine *browser_engine_create(const BrowserConfig *config,
                                     char *error, size_t error_capacity);
bool browser_engine_transpose_view(BrowserEngine *engine);
#ifdef TILEFINCH_HOST_VIEWS
bool browser_engine_resize_view(BrowserEngine *engine, int width, int height);
/* Adapter-only. Up to two owner-thread engines with one long-lived Budget. */
BrowserEngine *browser_engine_create_profiled(const BrowserConfig *config, Budget *shared,
    BrowserSession *profile, char *error, size_t capacity);
BrowserEngine *browser_engine_create_shared(const BrowserConfig *config, Budget *shared,
                                            char *error, size_t capacity);
#endif
bool browser_engine_shutdown(BrowserEngine *engine);
void browser_engine_destroy(BrowserEngine *engine);

const BrowserConfig *browser_engine_config(const BrowserEngine *engine);
/* Arm (or disarm) the installed-app heap floor for the next top-level
   realm. Callers arm immediately before committing an offline app's
   document and disarm right after, so the floor can only reach that app. */
void browser_engine_arm_installed_app_heap(BrowserEngine *engine, bool armed);
bool browser_engine_set_web_font_mode(BrowserEngine *engine, WebFontMode mode);
/* Changes author-script policy for subsequent navigations. The PSP settings
   UI requests a reload of the active page after changing it. */
bool browser_engine_set_javascript_enabled(
    BrowserEngine *engine, bool enabled);
const char *browser_engine_last_error(const BrowserEngine *engine);
long browser_engine_last_tls_verify_result(const BrowserEngine *engine);
bool browser_engine_last_tls_verify_result_available(
    const BrowserEngine *engine);
bool browser_engine_last_tls_verification_failed(
    const BrowserEngine *engine);
/* Why the last load failed, from typed facts (a transport timeout, the
   document over its byte limit, no response, a refused allocation), for a
   frontend's headline; the engine's sentence stays in last_error. Declining
   draft loss returns CANCELLED rather than a transport failure. OK while
   none has failed since the last load began. */
TilefinchDiagnosticCode browser_engine_navigation_failure_code(
    const BrowserEngine *engine);
TilefinchDiagnosticCode browser_engine_last_diagnostic_code(
    const BrowserEngine *engine);
bool browser_engine_metrics(const BrowserEngine *engine,
                            BrowserEngineMetrics *metrics);
bool browser_engine_creation_metrics(
    const BrowserEngine *engine, BrowserEngineCreationMetrics *metrics);
bool browser_engine_content_blocker_configure(
    BrowserEngine *engine, ContentBlockerMode mode,
    const char *custom_path);
bool browser_engine_content_blocker_set_allowed_sites(
    BrowserEngine *engine, const char *const *sites, size_t count);
bool browser_engine_content_blocker_metrics(
    const BrowserEngine *engine, ContentBlockerMetrics *metrics);
/* Only BASIC mode uses this setting; see content_blocker_set_paywall_scripts. */
bool browser_engine_content_blocker_set_paywall_scripts(
    BrowserEngine *engine, bool blocked);

BrowserNavigationPhase browser_navigation_job_phase(
    const BrowserNavigationJobMetrics *metrics);

bool browser_engine_commit_html(BrowserEngine *engine, const char *url,
                                const char *html, size_t html_length,
                                bool record_history);
/* Script-free browser templates only. Never use for installed app HTML. */
bool browser_engine_commit_generated_html(BrowserEngine *engine, const char *url,
                                          const char *html, size_t length,
                                          bool record_history);
/* Initial backing document for a native frontend surface, before any page
   is committed. Creates neither an author realm nor resource transport and
   preserves the configured policies for the next ordinary navigation. */
bool browser_engine_commit_empty_document(BrowserEngine *engine,
                                          const char *url, bool record_history);
/* Rebuild a locally supplied history target after the frontend moved the
   cursor. Restore matching-document controls before shell publication, then
   semantic focus and scroll. Same-document refreshes remain ordinary commits. */
bool browser_engine_commit_history_html(BrowserEngine *engine, const char *url,
                                        const char *html, size_t html_length);
bool browser_engine_load_url(BrowserEngine *engine, const char *url,
                             bool record_history);
bool browser_engine_load_url_with_limits(
    BrowserEngine *engine, const char *url, size_t maximum_bytes,
    long timeout_ms, bool record_history);
/*
 * Responsive URL/action/history navigation. The incumbent page and its
 * controller remain usable until the candidate's no-fail commit boundary.
 * Each pump performs at most one fetch/parser slice or one transactional
 * finalization phase.
 */
/* Preference applies only to new user navigations, never traversal,
   submissions, script redirects, or explicit Original page. */
void browser_engine_prefer_feed(BrowserEngine *engine, bool prefer);
const FeedChoices *browser_engine_feed_choices(BrowserEngine *engine);
bool browser_engine_feed_active(const BrowserEngine *engine);
const char *browser_engine_feed_original(const BrowserEngine *engine);
bool browser_engine_open_feed(BrowserEngine *engine, size_t selection,
                              size_t maximum_bytes, long timeout_ms);
bool browser_engine_begin_navigation_url(
    BrowserEngine *engine, const char *url, size_t maximum_bytes,
    long timeout_ms, bool record_history);
bool browser_engine_begin_navigation_action(
    BrowserEngine *engine, const ControllerAction *action,
    size_t maximum_bytes, long timeout_ms);
bool browser_engine_begin_navigation_history(
    BrowserEngine *engine, bool forward, size_t maximum_bytes,
    long timeout_ms);
BrowserNavigationJobStatus browser_engine_pump_navigation(
    BrowserEngine *engine, const BrowserNavigationJobQuota *quota);
void browser_engine_cancel_navigation(BrowserEngine *engine,
                                      const char *reason);
/*
 * Retire transport work owned by the committed page while retaining each
 * cancellation result for its normal resource/runtime consumer. This is the
 * safe boundary before a platform tears down and recreates its network stack.
 */
size_t browser_engine_cancel_network_work(
    BrowserEngine *engine, const char *reason);
/*
 * While the native player owns the screen the committed page's optional
 * network work stops and stays stopped. In-flight dynamic scripts are
 * requeued, not failed: their elements wait as on a slow network and start
 * again, in order, after release. Every other page request is cancelled as
 * browser_engine_cancel_network_work does (its normal error path). The
 * page's fetch domain then admits nothing new until release: fetch()/XHR
 * and new scripts stay queued, image loads wait out their own timeouts.
 * Player, resolver and probe schedulers are outside the page domain.
 * Idempotent for one page domain; returns the requests requeued or
 * cancelled.
 */
size_t browser_engine_hold_page_network(
    BrowserEngine *engine, const char *reason);
void browser_engine_release_page_network(BrowserEngine *engine);
bool browser_engine_page_network_held(const BrowserEngine *engine);
BrowserNavigationJobStatus browser_engine_navigation_status(
    const BrowserEngine *engine);
bool browser_engine_navigation_pending(const BrowserEngine *engine);
/* Heavy pages (include/tilefinch/script_admission.h, js_runtime.h). The
   policy applies to the next page realm and to the current one. The state
   is the committed page's; false without a live page realm. Answering runs
   or refuses the big scripts that wait; stopping retires the page's
   realms, keeping its DOM, as a script that ran out of memory does, so the
   Basic view fallback treats the page as degraded. */
void browser_engine_set_heavy_page_policy(BrowserEngine *engine,
                                          ScriptHeavyPolicy policy);
/* A per-site policy: when set, each new page realm takes the resolver's
   answer for its top-level URL instead of the policy above, so a site's
   remembered choice holds from its first script and never carries over to
   the next site. NULL goes back to the policy above. */
void browser_engine_set_heavy_page_resolver(
    BrowserEngine *engine, ScriptHeavyPolicyResolver resolver, void *opaque);
bool browser_engine_heavy_page(BrowserEngine *engine,
                               ScriptHeavyState *state);
bool browser_engine_answer_heavy_page(BrowserEngine *engine, bool run);
/* The committed page's child frames' big scripts, asked about apart from
   the page's own (navigation_heavy_frames, navigation_answer_heavy_frames):
   one answer per page load covers every frame, and neither answer changes
   the other or the site's "always" allowance. */
bool browser_engine_heavy_frames(BrowserEngine *engine,
                                 NavigationHeavyFrames *frames);
bool browser_engine_answer_heavy_frames(BrowserEngine *engine, bool run);
bool browser_engine_stop_page_scripts(BrowserEngine *engine);
/*
 * Room for a media decoder that the Budget refused. Each call takes the
 * next step towards `needed_bytes` unused (0: as much as the step frees),
 * least destructive first, and says which it took, so the caller can try
 * its allocation again after each:
 *   OPTIONAL         fonts staged for later, a collected and trimmed script
 *                    heap, session caches, decoded images, resident tiles;
 *   SCRIPTS_STOPPED  the page's realms, as browser_engine_stop_page_scripts
 *                    (its DOM and position stay for the return);
 *   NONE             the room is there, or nothing is left to give.
 * `*stage` starts at 0 for each open. When the scripts were stopped,
 * browser_engine_take_media_room_scripts_stopped says so once, while the
 * same page is still committed (not after an embed hop's Back).
 */
typedef enum {
    BROWSER_MEDIA_ROOM_NONE = 0,
    BROWSER_MEDIA_ROOM_OPTIONAL,
    BROWSER_MEDIA_ROOM_SCRIPTS_STOPPED
} BrowserMediaRoomStep;
BrowserMediaRoomStep browser_engine_make_media_room(
    BrowserEngine *engine, size_t needed_bytes, unsigned *stage);
bool browser_engine_take_media_room_scripts_stopped(BrowserEngine *engine);
/* True once the committed page's realm ran out of memory, took the
   server-rendered body down with it, and the engine put that body back and
   retired the realm (navigation_page_memory_rescued). */
bool browser_engine_page_memory_rescued(const BrowserEngine *engine);

/* True once after a page update (a runtime turn, input, background work)
   retired the page because memory refused its layout or style even with
   its scripts stopped (NAVIGATION_PAGE_OUT_OF_MEMORY_ERROR), while no other
   page has replaced it. */
bool browser_engine_take_page_memory_retirement(BrowserEngine *engine);

/* While a navigation loads: parser-blocking JavaScript time spent against
   its stage allowance (a running turn included). Pages that exhaust it keep
   their server content but lose JavaScript, so frontends can show it. */
bool browser_engine_parser_script_time(const BrowserEngine *engine,
                                      uint64_t *used_us, uint64_t *limit_us);
typedef enum {
    BROWSER_NAVIGATION_RETURN_NONE = 0,
    BROWSER_NAVIGATION_RETURN_BACK,
    BROWSER_NAVIGATION_RETURN_FORWARD
} BrowserNavigationReturnTarget;
/* Exact history direction that returns from the last successful navigation
   to its originating entry. A successful Back traversal therefore returns
   FORWARD rather than moving farther away from the usable page. */
BrowserNavigationReturnTarget browser_engine_last_navigation_return_target(
    const BrowserEngine *engine);
/* Borrows the in-flight destination until the job reaches a terminal state. */
const char *browser_engine_pending_navigation_url(
    const BrowserEngine *engine);
bool browser_engine_navigation_job_metrics(
    const BrowserEngine *engine, BrowserNavigationJobMetrics *metrics);
/*
 * A provisional viewport is one frame of the pending document's streaming
 * preview, never candidate DOM/controller state. It is available only while
 * an asynchronous navigation remains pending. Scrolling moves it at once,
 * showing a checkerboard where tiles are not rasterized yet or content is
 * not laid out yet; scrolling toward the end of the laid-out content asks
 * the stream for a deeper preview. Final commit carries the scroll position
 * into the authoritative page, laid out through it.
 */
bool browser_engine_provisional_viewport(
    const BrowserEngine *engine, BrowserProvisionalViewport *viewport);
/* One page (the viewport less the ordinary Page Down overlap), or CSS
   pixels for analog scrolling. Either moves at once, with a checkerboard
   where tiles are not rasterized or content is not laid out yet. */
bool browser_engine_scroll_provisional_page(
    BrowserEngine *engine, int direction);
bool browser_engine_scroll_provisional_by(BrowserEngine *engine, int delta);
/* Bounded preview work for frontend checkpoints: rasterize a slice of the
   missing tiles, then recompose and present (pace these to the display).
   Returns true while more remain. */
bool browser_engine_provisional_raster_step(BrowserEngine *engine);
/* D-pad focus over the preview's visible links and controls (spatial, like
   a loaded page), drawn as a focus ring and carried into the committed
   page. */
bool browser_engine_provisional_focus_direction(
    BrowserEngine *engine, ControllerFocusDirection direction);
typedef TilefinchPreviewAction BrowserPreviewActivation;
#define BROWSER_PREVIEW_ACTIVATION_NONE TILEFINCH_PREVIEW_NONE
#define BROWSER_PREVIEW_ACTIVATION_FOCUSED TILEFINCH_PREVIEW_FOCUSED
#define BROWSER_PREVIEW_ACTIVATION_NAVIGATE TILEFINCH_PREVIEW_NAVIGATE
#define BROWSER_PREVIEW_ACTIVATION_DEFERRED TILEFINCH_PREVIEW_DEFERRED
/* Activate the focused preview item, or the one under a device point. */
BrowserPreviewActivation browser_engine_provisional_activate(
    BrowserEngine *engine, bool at_point, int device_x, int device_y,
    ControllerAction *action);
/* True once, after a commit that focused an item whose activation waited
   for the page, provided that page and focus have not been superseded.
   The frontend then activates the focused item. */
bool browser_engine_take_deferred_activation(BrowserEngine *engine);
bool browser_engine_history_move(BrowserEngine *engine, bool forward);
/* Pick from the resident tab history, not persistent URL history. Recheck
   the displayed snapshot before classifying the selected destination. */
int browser_engine_history_pick(const BrowserEngine *engine, unsigned row,
                                char *url, size_t capacity, bool *same_document);
const PageOutline *browser_engine_tab_history(BrowserEngine *engine);
bool browser_engine_begin_history_by(BrowserEngine *engine, int delta,
                                      size_t maximum_bytes, long timeout_ms);
/*
 * Low-level cursor API. Prefer browser_engine_open_local_by below.
 * History steps for pages the frontend renders itself (native or generated
 * pages with no server). The step moves the history cursor one entry without
 * loading anything, cancelling idle work first like every other cursor move,
 * and reports the new entry's saved scroll and, when `text` is not NULL, a
 * copy of its URL and title, so the frontend never borrows engine history.
 * It fails without moving when there is no entry in that direction or its
 * text does not fit. When the frontend then cannot open the page it rolls
 * the step back; after opening it, it restores the entry's saved scroll.
 */
typedef TilefinchEntryText BrowserHistoryEntryText;
/* Synchronous local traversal. expected_url is the caller's classified
   copy. The opener must not push history or start a new navigation. Return
   false without publishing on failure. Generated HTML restores its own
   document view; use restore_scroll for page-only openers, not overlays. */
typedef enum {
    BROWSER_HISTORY_UNAVAILABLE,
    BROWSER_HISTORY_DECLINED,
    BROWSER_HISTORY_OPEN_FAILED,
    BROWSER_HISTORY_OPENED
} BrowserHistoryOutcome;
typedef bool (*BrowserHistoryOpen)(BrowserEngine *engine, const char *url,
                                   const char *title, void *context);
BrowserHistoryOutcome browser_engine_open_local_by(
    BrowserEngine *engine, int delta, const char *expected_url,
    bool restore_scroll, BrowserHistoryOpen open, void *context);
BrowserHistoryOutcome browser_engine_open_history_html(
    BrowserEngine *engine, bool forward, const char *expected_url,
    const char *html, size_t length);
BrowserHistoryOutcome browser_engine_open_history_html_by(
    BrowserEngine *engine, int delta, const char *expected_url,
    const char *html, size_t length);
bool browser_engine_history_step(
    BrowserEngine *engine, bool forward, BrowserHistoryEntryText *text,
    int *scroll_y);
bool browser_engine_history_step_rollback(BrowserEngine *engine, bool forward);
bool browser_engine_history_restore_scroll(
    BrowserEngine *engine, int scroll_y);
bool browser_engine_replace_history(
    BrowserEngine *engine, const NavigationHistoryRecord *records,
    size_t count, size_t current_index);
/* PSP tab transitions capture the incumbent before choosing another tab and
   arm its exact target's RAM-only controls before any candidate can commit.
   Clear by passing NULL when the transition finishes or rolls back. */
bool browser_engine_capture_history_controls(BrowserEngine *engine);
/* Deferred native departure: check before initiating any navigation.
   A replacing operation (notably closing a tab) loses even short drafts.
   The approval is scoped to the immediate, non-reentrant resume only. */
bool browser_engine_draft_at_risk(BrowserEngine *engine,
    const ControllerAction *link, int history_delta, bool replacing);
void browser_engine_confirmed_departure(BrowserEngine *engine, bool confirmed);
/* Explicit tab switch only: ask before leaving an unretainable draft.
   Background snapshots use capture_history_controls and never prompt. */
bool browser_engine_prepare_tab_departure(BrowserEngine *engine);
bool browser_engine_set_tab_restore(BrowserEngine *engine,
                                    const NavigationHistoryRecord *record);
void browser_engine_recover_tab_history(BrowserEngine *engine);
bool browser_engine_restore_view(
    BrowserEngine *engine, int scroll_y, int focus_kind,
    size_t focus_index);
bool browser_engine_restore_view_with_identity(
    BrowserEngine *engine, int scroll_y, int focus_kind,
    size_t focus_index, uint64_t focus_identity);
bool browser_engine_restore_tab_view(
    BrowserEngine *engine, const NavigationHistoryRecord *record);
bool browser_engine_execute_action(BrowserEngine *engine,
                                   const ControllerAction *action,
                                   size_t maximum_bytes,
                                   long timeout_ms);
/*
 * The embed hop. When Play finds nothing playable on a page that declares a
 * player page, the controller returns a navigation with embed_hop set;
 * executing it (browser_engine_execute_action or
 * browser_engine_begin_navigation_action) starts the hop, and any other
 * navigation ends it. While browser_engine_embed_hop_active, the frontend
 * polls once per frame:
 * - WAITING: the player page is loading or running;
 * - READY: *action is the page-video action for the player page's first
 *   identity-matched stream; open it at once as any page video;
 * - PLAYING: the hop's player is open; once it closes,
 *   browser_engine_embed_hop_take_return says whether to go Back to the
 *   original page. When it fails because the stream is offline or not
 *   available, browser_engine_embed_hop_take_unavailable ends the hop as
 *   TIMED_OUT does, with that message instead;
 * - TIMED_OUT: nothing playable within BROWSER_EMBED_HOP_TIMEOUT_US of the
 *   player page's commit; the hop has ended, so say so and go Back;
 * - NONE: no hop (or it ended because the load failed or the user left).
 */
#define BROWSER_EMBED_HOP_TIMEOUT_US UINT64_C(45000000)
typedef enum {
    BROWSER_EMBED_HOP_NONE = 0,
    BROWSER_EMBED_HOP_WAITING,
    BROWSER_EMBED_HOP_READY,
    BROWSER_EMBED_HOP_PLAYING,
    BROWSER_EMBED_HOP_TIMED_OUT
} BrowserEmbedHopStatus;
bool browser_engine_embed_hop_active(const BrowserEngine *engine);
BrowserEmbedHopStatus browser_engine_embed_hop_poll(
    BrowserEngine *engine, ControllerAction *action);
bool browser_engine_embed_hop_take_return(BrowserEngine *engine);
/* FAILURE is the hop's open failure: engine text, or the failed-video
   panel's headline. When it is a MEDIA_FAILURE_STREAM_UNAVAILABLE one
   (media_failure_message.h), the hop ends and this says whether to go Back
   (the player page is still current); the frontend closes the player and
   shows that headline. Any other failure keeps the hop: its panel stays
   and closing it goes Back as usual. */
bool browser_engine_embed_hop_take_unavailable(BrowserEngine *engine,
                                               const char *failure);
/* Semantic input commands retain no queued input allocation. DOM mutation,
 * script dispatch, and relayout still use their ordinary bounded page budget.
 * Device-space scroll and pointer coordinates use the configured framebuffer
 * dimensions. Activation returns a navigation/form action for policy-aware
 * callers to inspect before passing it to browser_engine_execute_action(). */
struct BrowserTabs;
bool browser_engine_capture_tab(const BrowserEngine *engine, struct BrowserTabs *tabs);
struct BrowserTabs *browser_engine_create_tabs(BrowserEngine *engine);
bool browser_engine_restore_tab_entries(BrowserEngine *engine,
    NavigationHistoryRecord *records, size_t count, size_t current);
bool browser_engine_focus_kind(const BrowserEngine *engine, ControllerFocusKind *out);
size_t browser_engine_activation_count(const BrowserEngine *engine);
bool browser_engine_rebind_focus(BrowserEngine *engine);
bool browser_engine_background_pending(const BrowserEngine *engine);
bool browser_engine_bot_wall(const BrowserEngine *engine, NavigationBotWall *wall);
bool browser_engine_viewport(const BrowserEngine *engine, ViewportContext *out);
bool browser_engine_focus_move(BrowserEngine *engine, bool forward);
#ifdef TILEFINCH_LIBRARY_BRIDGE
bool browser_engine_focus_dial(BrowserEngine *engine, bool forward, bool groups);
#endif
bool browser_engine_focus_direction(BrowserEngine *engine,
                                    ControllerFocusDirection direction);
/* Hardware arrow tap: let the page cancel the normal focus/scroll action. */
bool browser_engine_press_arrow(BrowserEngine *engine,
                                ControllerFocusDirection direction);
bool browser_engine_focus_at(BrowserEngine *engine, int x, int y);
#ifdef TILEFINCH_MULTITOUCH
bool browser_engine_contact(BrowserEngine *engine, unsigned id, ControllerPointerPhase phase,
                            int x, int y, bool tap, bool *claimed, bool *activate);
#endif
bool browser_engine_pointer_event(BrowserEngine *engine,
                                  ControllerPointerPhase phase,
                                  int x, int y, bool *activate,
                                  bool *page_changed);
bool browser_engine_pointer_commit_click(BrowserEngine *engine);
bool browser_engine_focus_node(BrowserEngine *engine, lxb_dom_node_t *node);
/* Snapshot borrowed until the next request or release. Jumps reject a
   different document, presentation or heading instead of using stale pixels. */
const PageOutline *browser_engine_page_outline(BrowserEngine *engine);
const PageToolsView *browser_engine_page_tools(BrowserEngine *engine, bool feeds);
ReadingPosition browser_engine_reading_position(const BrowserEngine *engine);
bool browser_engine_resume_reading(BrowserEngine *engine, ReadingPosition saved);
/* The native picker pauses page work. Stale indices fail closed. */
bool browser_engine_selection_begin(BrowserEngine *, PageSelection *, int screen_x, int screen_y);
bool browser_engine_selection_move(BrowserEngine *, PageSelection *, PageSelectionMove);
bool browser_engine_selection_current(const BrowserEngine *, const PageSelection *);
/* The modal can paint at a different Y without navigating or sending page
   scroll events. Render the regular frame again after a preview. */
bool browser_engine_selection_render(BrowserEngine *, const PageSelection *);
void browser_engine_release_outline(BrowserEngine *engine);
bool browser_engine_jump_to_heading(BrowserEngine *engine, unsigned index);
bool browser_engine_outline_can_back(const BrowserEngine *engine);
bool browser_engine_outline_back(BrowserEngine *engine);

/* Policy is consulted on the owner thread. The caller owns context until
   it unregisters the policy or the engine shuts down. */
void browser_engine_set_image_policy(BrowserEngine *engine,
    bool (*automatic)(const void *, const char *), const void *context);
bool browser_engine_images_on_demand(const BrowserEngine *engine);
bool browser_engine_load_page_images(BrowserEngine *engine);

bool browser_engine_scroll_by(BrowserEngine *engine, int delta_y);
bool browser_engine_scroll_settle(BrowserEngine *engine);
LayoutCursor browser_engine_pointer_cursor(const BrowserEngine *engine);
LayoutScrollbarWidth browser_engine_root_scrollbar_width(
    const BrowserEngine *engine);
bool browser_engine_scroll_step(BrowserEngine *engine, int direction,
                                unsigned held_frames);
bool browser_engine_scroll_page(BrowserEngine *engine, int direction);
/*
 * The scroll presses a frontend presents from. Same work and return as
 * browser_engine_scroll_by (amount = delta), browser_engine_scroll_page
 * (amount = direction) or browser_engine_scroll_to_edge (amount != 0 for the
 * bottom), and *changed says whether a new frame is owed: the document or a
 * nested scroller moved, a relayout or focus paint was applied, the render
 * shell changed or the first-paint hold was released. A press at a page's
 * edge (or on a page that cannot scroll) succeeds with *changed false, and
 * the frontend skips the redraw.
 */
typedef enum {
    BROWSER_SCROLL_BY,
    BROWSER_SCROLL_PAGE,
    BROWSER_SCROLL_EDGE
} BrowserScrollRequest;
bool browser_engine_scroll(BrowserEngine *engine,
                           BrowserScrollRequest request, int amount,
                           bool *changed);
/*
 * While a provisional page's layout completion runs (from one of its
 * cooperative checkpoints), the committed page can still be paged: the
 * completion reads the document, not the committed layout, the render cache
 * or the scroll position, and carries the reader's position over when it
 * adopts. These page and paint without cancelling it; ordinary input calls
 * cancel idle work and must not be used there. False when no completion is
 * running or the page did not move / nothing changed.
 */
bool browser_engine_layout_completion_running(const BrowserEngine *engine);
/*
 * Page presses queued behind author work or a relayout, which may be changing
 * the page, cannot scroll it yet. This shows where they will land, `presses`
 * pages away (signed), from resident tiles with a checkerboard for the rest;
 * the page's position, layout and tiles stay as they are. False when no such
 * frame can be shown. browser_engine_take_press_preview says, once, that the
 * framebuffer holds one and the page must be painted again.
 */
bool browser_engine_preview_page_presses(BrowserEngine *engine, int presses);
bool browser_engine_take_press_preview(BrowserEngine *engine);
/* One page in direction; paints at once from resident tiles with a
   checkerboard for the rest. */
bool browser_engine_completion_scroll_page(BrowserEngine *engine,
                                           int direction);
/* One bounded raster slice toward the position a completion-time scroll
   reached; true when the framebuffer changed: the complete frame, or with
   show_progress the partial one (a full recompose, so callers ration it). */
bool browser_engine_completion_raster_step(BrowserEngine *engine,
                                           bool show_progress);
/* A completion-time scroll still has tiles to fill. */
bool browser_engine_completion_frame_pending(const BrowserEngine *engine);
bool browser_engine_scroll_to_edge(BrowserEngine *engine, bool bottom);

#define BROWSER_FIND_QUERY_LIMIT TILEFINCH_FIND_QUERY_LIMIT
#define BROWSER_TEXT_ANCHOR_LIMIT 64u
typedef struct {
    char query[BROWSER_FIND_QUERY_LIMIT + 1u];
    size_t match_count;
    size_t selected;
    bool truncated;
    bool wrapped;
} BrowserFindSnapshot;

/* Find operates on the retained visible-text display list. A query performs
   one bounded index build; next/previous are O(1), scroll to the match with
   context, and leave layout/DOM untouched. */
bool browser_engine_find_begin(BrowserEngine *engine, const char *query,
                               BrowserFindSnapshot *snapshot);
bool browser_engine_find_move(BrowserEngine *engine, int direction,
                              BrowserFindSnapshot *snapshot);
bool browser_engine_find_snapshot(BrowserEngine *engine,
                                  BrowserFindSnapshot *snapshot);
bool browser_engine_capture_text_anchor(
    const BrowserEngine *engine,
    char anchor[BROWSER_TEXT_ANCHOR_LIMIT + 1u], int *document_y);
bool browser_engine_restore_text_anchor(
    BrowserEngine *engine, const char *anchor, int nearest_y);
/* Same-document Basic-view toggle only. An unambiguous surviving ID,
   link, or named form field keeps focus without dispatching author events.
   generation identifies the committed DOM, not a navigation request. */
typedef struct {
    uint64_t generation;
    uint64_t identity;
    uint64_t action;
    uint64_t label;
    ControllerFocusKind kind;
} BrowserBasicViewFocus;
BrowserBasicViewFocus browser_engine_capture_basic_focus(
    const BrowserEngine *engine, bool basic);
bool browser_engine_restore_basic_focus(BrowserEngine *engine, bool basic,
                                       BrowserBasicViewFocus saved);
void browser_engine_find_clear(BrowserEngine *engine);
bool browser_engine_text_value(const BrowserEngine *engine, char *output,
                               size_t capacity, size_t *length);
bool browser_engine_text_input_info(
    const BrowserEngine *engine, ControllerTextInputInfo *info);
/* controller_keyboard_done_submits for the page's focused field. */
bool browser_engine_keyboard_done_submits(const BrowserEngine *engine);
#ifdef TILEFINCH_HOST_VIEWS
/* controller.h describes these. */
bool browser_engine_insert_composed(BrowserEngine *engine, const char *utf8,
                                    size_t length);
bool browser_engine_delete_forward(BrowserEngine *engine);
bool browser_engine_select_text(BrowserEngine *engine, size_t anchor,
                                size_t caret);
bool browser_engine_move_caret(BrowserEngine *engine, ControllerCaretMove move,
                               bool extend);
bool browser_engine_selected_text(BrowserEngine *engine, char *output,
                                  size_t capacity);
#endif
bool browser_engine_replace_text(BrowserEngine *engine, const char *utf8,
                                 size_t length);
bool browser_engine_insert_text(BrowserEngine *engine, const char *utf8,
                                size_t length);
bool browser_engine_backspace(BrowserEngine *engine);
/* Restore the document's authored autofocus target when an incremental
   relayout temporarily left the controller without a focus owner. This does
   not fall back to the first arbitrary control. */
bool browser_engine_restore_autofocus(BrowserEngine *engine);
/* Move controller focus to the form control that page script focused (the
   element carrying data-tilefinch-focus), e.g. a <label> click or a
   focus() call. True when focus moved. */
bool browser_engine_adopt_script_focus(BrowserEngine *engine);
/* The same, but only when script focused a text field. A caller polling
   after an activation uses it so a later focus() elsewhere can't take
   controller focus from where the user left it. */
bool browser_engine_adopt_script_text_focus(BrowserEngine *engine);
/* The focused region in CSS page coordinates, clipped to the ancestors
   that clip it (overflow hidden/clip), for drawing a focus indicator. */
bool browser_engine_focus_indicator_rect(const BrowserEngine *engine,
                                         int *x, int *y,
                                         int *width, int *height);
/* With deferral on, a top-level navigation requested by page script
   (location.href, location.reload(), ...) stays pending instead of loading
   synchronously inside browser_engine_advance_runtime, which on the PSP froze
   the UI for a whole page load. The frontend takes it and begins an ordinary
   navigation job with browser_engine_begin_navigation_url; the referer and
   user activation carry over to that job. */
void browser_engine_set_defer_script_navigation(BrowserEngine *engine,
                                                bool defer);
/* With deferral on, a form page script submitted outside a user
   activation (form.submit(), or requestSubmit() whose submit event was not
   cancelled, e.g. after an async verification step) is taken as a
   navigation action for the frontend to begin as a job. Inside an
   activation the controller consumes it as before. */
bool browser_engine_take_script_form_submission(BrowserEngine *engine,
                                               ControllerAction *action);
bool browser_engine_take_script_navigation(BrowserEngine *engine,
                                           char *url, size_t capacity,
                                           bool *record_history);
/* With deferral on, a <meta http-equiv=refresh> or Refresh-header
   navigation that came due is taken the same way, after any page-script
   navigation: begin it with browser_engine_begin_navigation_url and
   record_history false (it replaces the current entry). STOPPED reports
   once that the loop guard kept the page (NAVIGATION_REFRESH_CHAIN_LIMIT). */
NavigationRefreshTake browser_engine_take_refresh_navigation(
    BrowserEngine *engine, char *url, size_t capacity);
/* Select one deferred action for immediate dispatch, in browser order.
   Form data may borrow engine storage; consume it before reentering the
   engine. A URL carries the one-shot attribution for begin_navigation_url.
   Neither refresh notice starts a load. */
typedef TilefinchDeferredKind BrowserDeferredKind;
typedef TilefinchDeferred BrowserDeferredNavigation;
#define BROWSER_DEFERRED_NONE TILEFINCH_DEFERRED_NONE
#define BROWSER_DEFERRED_FORM TILEFINCH_DEFERRED_FORM
#define BROWSER_DEFERRED_URL TILEFINCH_DEFERRED_URL
#define BROWSER_DEFERRED_REFRESH_STOPPED TILEFINCH_DEFERRED_REFRESH_STOPPED
#define BROWSER_DEFERRED_REFRESH_OFFERED TILEFINCH_DEFERRED_REFRESH_OFFERED
BrowserDeferredKind browser_engine_take_deferred_navigation(
    BrowserEngine *engine, BrowserDeferredNavigation *out);

/* A user input event (a button press): restarts the refresh loop guard's
   count of unattended refresh navigations. Editing a form field also
   cancels the page's pending refresh (browser_engine_insert_text,
   browser_engine_replace_text, browser_engine_backspace). */
void browser_engine_note_user_input(BrowserEngine *engine);
/* Preserve the initiator, activation and history "replace" if a platform
   retries the same deferred script navigation after reclaiming optional
   memory. A fresh URL navigation must not inherit this attribution. */
typedef NavigationIntent BrowserScriptNavigationAttribution;
bool browser_engine_capture_script_navigation_attribution(
    const BrowserEngine *engine, BrowserScriptNavigationAttribution *out);
void browser_engine_restore_script_navigation_attribution(
    BrowserEngine *engine, const BrowserScriptNavigationAttribution *attribution);
bool browser_engine_activate(BrowserEngine *engine,
                             ControllerAction *action);
/* Read the focused built-in provider's direct-media target without firing
 * page handlers or changing focus. This is intentionally narrower than an
 * activation preview: callers may use it for bounded speculation, while the
 * real activation remains the sole source of user-visible actions. */
bool browser_engine_focused_provider_media_url(
    const BrowserEngine *engine, char *url, size_t capacity);
/* Promote the focused provider card's authored image to the head of the
   deferred plan. False means that image is still pending; true means it is
   decoded or no longer fetchable, so media speculation may proceed. */
bool browser_engine_prepare_focused_provider_media_thumbnail(
    BrowserEngine *engine);
/* Page media is consumed by a platform player rather than by navigation.
   The facade keeps DOM/CSP ownership on the engine side and exposes only an
   already-resolved, bounded request plus state feedback. */
long browser_engine_file_target(const BrowserEngine *engine);
#ifdef TILEFINCH_LOCAL_PAYLOADS
ScriptLocalPayload *browser_engine_take_local(BrowserEngine *engine, bool audio);
bool browser_engine_file_connected(BrowserEngine *engine, long handle);
#endif
bool browser_engine_selected_file(BrowserEngine *engine, long handle,
    const char *name, const char *mime, const void *data, size_t length);

bool browser_engine_consume_media_request(
    BrowserEngine *engine, ScriptMediaRequest *request);
bool browser_engine_update_media_state(
    BrowserEngine *engine, int64_t node_handle, ScriptMediaState state,
    double current_time, double duration);
/*
 * Advances page callbacks and commits any resulting layout. The optional
 * output reports whether the committed display list has visible damage, not
 * merely whether a layout generation advanced; callers can therefore avoid
 * presenting an unchanged frame after a no-op style/layout mutation.
 */
bool browser_engine_advance_runtime(BrowserEngine *engine,
                                    unsigned elapsed_ms,
                                    size_t maximum_callbacks,
                                    bool *visible_layout_changed);
/* Whether page time has to pass for :hover or :active to appear. */
bool browser_engine_pointer_state_due(const BrowserEngine *engine);
bool browser_engine_page_gamepad_available(const BrowserEngine *engine);
bool browser_engine_set_gamepad_state(
    BrowserEngine *engine, const TilefinchGamepadState *state);
bool browser_engine_set_page_visibility(BrowserEngine *engine, bool visible);
bool browser_engine_page_fullscreen_active(BrowserEngine *engine);
bool browser_engine_exit_page_fullscreen(BrowserEngine *engine);
/* See script_runtime_take_page_controls_notice(); true without a page. */
bool browser_engine_take_page_controls_notice(BrowserEngine *engine);
bool browser_engine_page_controls_requested(const BrowserEngine *engine);
/* Release page-owned presentation devices before a platform suspend while
   retaining the document and decoded, budget-owned game assets. */
void browser_engine_suspend_page_presentations(BrowserEngine *engine);
bool browser_engine_refresh_shell(BrowserEngine *engine);
/*
 * Rebuild only the engine-owned render shell after a caller performs a
 * transitional direct relayout. Controller focus and interaction state are
 * preserved. New engine commands should normally refresh both sides
 * internally instead.
 */
bool browser_engine_refresh_render_shell(BrowserEngine *engine);
/*
 * Apply the committed navigation session's latest bounded relayout-damage
 * rectangle to the engine-owned render shell without discarding unaffected
 * tiles.
 */
bool browser_engine_apply_layout_damage(BrowserEngine *engine);
/*
 * Select forced-dark page painting without altering authored image/video/
 * canvas pixels. The choice persists across navigation render-shell swaps.
 */
bool browser_engine_set_forced_dark(BrowserEngine *engine, bool enabled);
/* The forced-dark choice in effect. A missing engine reports a new
   engine's value. */
bool browser_engine_forced_dark(const BrowserEngine *engine);
/* Full invalidation after the application-level provider changes. */
bool browser_engine_optional_glyphs_updated(BrowserEngine *engine);
/* Repaint after one deferred block read without evicting glyphs that are
   already independent of the provider's small block cache. */
bool browser_engine_optional_glyph_payloads_ready(BrowserEngine *engine);
/* True once after either of those two. They only invalidate retained pixels,
   so the frontend must render the page again for the change to reach the
   screen. It takes this while the page is what is showing. */
bool browser_engine_take_optional_glyph_repaint(BrowserEngine *engine);
/* Visible Unicode-script hints gathered without a second DOM walk. The
   frontend may use these to attach installed optional glyph packs lazily. */
uint16_t browser_engine_glyph_script_mask(const BrowserEngine *engine);
/* The committed document's usage census for the in-page language-pack
   offer; NULL while no page is active. */
const DocumentGlyphCensus *browser_engine_glyph_census(
    const BrowserEngine *engine);
bool browser_engine_render_frame(BrowserEngine *engine,
                                 const char *optional_ppm_path);
bool browser_engine_canvas_materialize(BrowserEngine *engine);
/*
 * Compose the frame at the current scroll position from the tiles already
 * rasterized, drawing a checkerboard where one is still missing, without
 * rasterizing or disturbing a pending bounded frame job. A frontend publishes
 * this at once after a scroll so input never waits for raster, then keeps
 * pumping the job. `placeholders` receives the number of checkerboard tiles
 * (0 means the frame is complete).
 */
bool browser_engine_render_placeholder_frame(BrowserEngine *engine,
                                             size_t *placeholders);
typedef enum {
    BROWSER_RENDER_JOB_CANCELLED = -2,
    BROWSER_RENDER_JOB_FAILED = -1,
    BROWSER_RENDER_JOB_PENDING = 0,
    BROWSER_RENDER_JOB_COMPLETE = 1
} BrowserRenderJobStatus;
/*
 * Prepare at most maximum_units expensive tiles and publish the completed
 * frame only after all selected resident tiles are ready. Repeated calls are
 * latest-wins when scroll or layout state changes. Zero units checks cached
 * tiles only: a warm frame completes, while a cold frame remains pending.
 */
BrowserRenderJobStatus browser_engine_render_frame_bounded(
    BrowserEngine *engine, uint64_t budget_us, size_t maximum_units);
/*
 * Cancellation is cooperative at tile/compositor boundaries. Callers that
 * receive CANCELLED should retain their last presented surface even though a
 * just-completed compositor may have updated the engine-owned candidate.
 */
BrowserRenderJobStatus browser_engine_render_frame_bounded_cancelable(
    BrowserEngine *engine, uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation);
/* A page can owe a frame before tile preparation starts. Coalesce visual
   changes until one scheduled frame finishes. A pending navigation suspends
   the incumbent; hiding the page discards its request. The frontend still
   chooses when to paint and owns presentation of completed frames. */
typedef TilefinchSchedule BrowserPaintState;
#define BROWSER_PAINT_UNAVAILABLE TILEFINCH_SCHEDULE_UNAVAILABLE
#define BROWSER_PAINT_CLEAN TILEFINCH_SCHEDULE_CLEAN
#define BROWSER_PAINT_SUSPENDED TILEFINCH_SCHEDULE_SUSPENDED
#define BROWSER_PAINT_RUNNABLE TILEFINCH_SCHEDULE_RUNNABLE
BrowserPaintState browser_engine_schedule_page_paint(
    BrowserEngine *engine, bool visible, bool changed);
bool browser_engine_page_paint_pending(const BrowserEngine *engine);
BrowserRenderJobStatus browser_engine_paint_scheduled_page(
    BrowserEngine *engine, uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation);
void browser_engine_cancel_render_job(BrowserEngine *engine);
bool browser_engine_render_frame_pending(const BrowserEngine *engine);
bool browser_engine_canvas_frame_pending(const BrowserEngine *engine);
/* Whether the committed page or one of its frames has a task its next
   runtime advance could run now (script_runtime_task_runnable). */
bool browser_engine_poll_tasks(const BrowserEngine *engine, ScriptTaskSchedule *schedule);
static inline bool browser_engine_page_task_runnable(const BrowserEngine *engine)
{
    return browser_engine_poll_tasks(engine, NULL);
}
/* The committed top realm's virtual frame-timer head, without JS entry;
   see script_runtime_frame_clock_delay_ms. */
bool browser_engine_frame_clock_delay_ms(const BrowserEngine *engine,
                                         unsigned *delay_ms);
/* Validation diagnostics (host and PSP validation builds): the committed
   page realm's runnable work, see script_runtime_runnable_state. False
   without a live page realm. */
bool browser_engine_runnable_state(BrowserEngine *engine,
                                   ScriptRunnableState *state);
bool browser_engine_run_idle_work(
    BrowserEngine *engine, bool *visual_changed);
bool browser_engine_run_deferred_image_work(
    BrowserEngine *engine, bool *visual_changed);
void browser_engine_cancel_idle_work(BrowserEngine *engine);
/* Changes whenever the facade replaces its render shell, even within one navigation. */
uint64_t browser_engine_render_shell_serial(const BrowserEngine *engine);
/*
 * Make room for a short-lived device service such as voice recognition.
 * This preserves the committed document, layout, script realm, controller,
 * focus, scroll position, resident tiles, and presented framebuffer.
 */
bool browser_engine_reclaim_optional_memory(
    BrowserEngine *engine, BrowserOptionalMemoryReclaim *reclaim);
void browser_engine_prepare_optional_memory_reclaim(
    BrowserEngine *engine, size_t target_remaining_bytes,
    BrowserOptionalMemoryReclaimJob *job);
bool browser_engine_optional_memory_reclaim_pending(
    const BrowserOptionalMemoryReclaimJob *job);
/* Runs at most one potentially expensive phase. Returns true once the target
   was reached or every optional source was exhausted. */
bool browser_engine_pump_optional_memory_reclaim(
    BrowserEngine *engine, BrowserOptionalMemoryReclaimJob *job);
bool browser_engine_maintain_background_workers(BrowserEngine *engine);
bool browser_engine_bind_document_backing(BrowserEngine *engine,
                                          const DocumentBacking *backing);
const DocumentBacking *browser_engine_document_backing(
    const BrowserEngine *engine);

typedef TilefinchPageSnapshot BrowserViewSnapshot;

bool browser_engine_view_snapshot(
    const BrowserEngine *engine, BrowserViewSnapshot *snapshot);

/*
 * Scalar per-frame facts, cheaper than copying a BrowserViewSnapshot.
 * page_generation tracks navigation requests (including failed attempts).
 * document_id tracks the committed DOM, including in-place replacements,
 * and is zero when no document is loaded. Both are engine-local.
 */
uint64_t browser_engine_page_generation(const BrowserEngine *engine);
uint64_t browser_engine_document_id(const BrowserEngine *engine);
/* Copy the entry URL only when it belongs to the committed DOM. Returns
   that document's ID, or zero with empty output (including on truncation). */
uint64_t browser_engine_document_entry(const BrowserEngine *engine,
                                       char *url, size_t capacity);
bool browser_engine_page_loaded(const BrowserEngine *engine);
/* The current page's scripts were refused or retired for memory: its realm
   hit the script memory limit, a host compile was refused for memory before
   the page committed, or the runtime was retired after degrading. Not
   ordinary widget errors, JavaScript disabled for the site, or a script
   refused after the page showed its content
   (navigation_page_late_compile_memory_refusals), which counts only when the
   page shows little (browser_engine_page_memory_recovery_due). */
bool browser_engine_page_script_memory_failed(const BrowserEngine *engine);
/* Narrower: the current page's scripts were stopped because their realm
   ran out of memory (its server-rendered page kept, or put back), not by
   the reader, for the media room or for the next page. */
bool browser_engine_page_scripts_stopped_for_memory(
    const BrowserEngine *engine);
/* Whether a memory failure should send the current page back through the
   recovery checks (Basic view fallback): its scripts failed for memory as
   above, or its realm is still live after QuickJS refused it heap (an "out
   of memory" the page caught or reported) and the page shows little: it
   paints nothing, or it has nothing to focus and activate. A page that
   keeps its content and actions after such an error is left alone. */
bool browser_engine_page_memory_recovery_due(const BrowserEngine *engine);
/*
 * Copies of the current history entry, so the frontend never borrows engine
 * history. They return false, with empty text and zero scroll, when there is
 * no current entry or its text does not fit; a NAVIGATION_URL_LIMIT buffer
 * (and BrowserHistoryEntryText) always fits. Any output may be NULL.
 */
bool browser_engine_current_entry(
    const BrowserEngine *engine, char *url, size_t url_capacity,
    int *scroll_y);
bool browser_engine_current_entry_text(
    const BrowserEngine *engine, BrowserHistoryEntryText *text,
    int *scroll_y);
/* Copy of the URL of the entry one step back or forward, without moving the
   cursor; false (with an empty URL) when there is none. */
bool browser_engine_history_peek(
    const BrowserEngine *engine, bool forward, char *url,
    size_t url_capacity);
/* Copy of the committed page's document URL; false (with an empty URL)
   without an active navigation session. */
bool browser_engine_page_document_url(
    const BrowserEngine *engine, char *url, size_t url_capacity);
/* A target is a comparison token, not a DOM or pixel pointer. A later
   action must resolve it again. No active navigation exposes the old page. */
typedef TilefinchTargetKind BrowserTargetKind;
#define BROWSER_TARGET_PAGE TILEFINCH_PAGE
#define BROWSER_TARGET_LINK TILEFINCH_LINK
#define BROWSER_TARGET_IMAGE TILEFINCH_IMAGE
#define BROWSER_TARGET_TEXT TILEFINCH_TEXT
#define BROWSER_TARGET_FIELD TILEFINCH_FIELD
typedef enum {
    BROWSER_ACTION_SHARE = 1, BROWSER_ACTION_COPY = 2, BROWSER_ACTION_OPEN_TAB = 4,
    BROWSER_ACTION_SAVE = 8, BROWSER_ACTION_BOOKMARK = 16
} BrowserTargetAction;
typedef TilefinchContextTarget BrowserPageTarget;
typedef TilefinchImageGallery BrowserImageGallery;

/* Inspect a non-image hold without moving focus or dispatching events. */
bool browser_engine_context_target(const BrowserEngine *, bool pointing, int x, int y,
                                   BrowserPageTarget *);
bool browser_engine_link_label(const BrowserEngine *, const BrowserPageTarget *, PageHeading *);
/* The image query uses device coordinates when pointing, otherwise focus.
   Page and focused link queries need no coordinates. */
bool browser_engine_target(const BrowserEngine *engine, BrowserTargetKind kind,
    bool pointing, int x, int y, BrowserPageTarget *out);
unsigned browser_engine_target_url(const BrowserEngine *engine,
    const BrowserPageTarget *target, char *url, size_t capacity);

/* Gallery and pixels are synchronous inspection views only. Rebuild after
   any engine mutation. No DOM pointer is accepted back from the frontend. */
bool browser_engine_image_gallery(const BrowserEngine *engine,
    const BrowserPageTarget *selected, BrowserImageGallery *out);
const ImageResource *browser_engine_gallery_preview(const BrowserEngine *engine,
    const BrowserImageGallery *gallery, unsigned index, BrowserPageTarget *target);
size_t browser_engine_image_headroom(const BrowserEngine *engine);
/* Effective location of the committed page, including a same-document
   fragment. A pending navigation must not change it. */
bool browser_engine_committed_location(
    const BrowserEngine *engine, char *url, size_t url_capacity);
/* The committed document's Content-Security-Policy, which native page
   media snapshots so every redirect hop is checked against media-src.
   NULL when there is no engine. */
const struct TilefinchContentSecurityPolicy *
browser_engine_page_content_security_policy(const BrowserEngine *engine);
/* Incremental relayouts of the current session so far; a change across an
   operation means it relaid out the page. */
size_t browser_engine_page_incremental_relayouts(const BrowserEngine *engine);
/* HTTP status of the last top-level response (0 when none). */
long browser_engine_last_http_status(const BrowserEngine *engine);

#ifdef TILEFINCH_PSP_VALIDATION_LOG
/* Run the old speculative layouts for a paired Basic history timing run.
   They are still not displayed. Only the validation input driver uses this. */
void browser_engine_validation_basic_history_raw_previews(bool enabled);
void browser_engine_validation_basic_history_full_layout(bool enabled);
#endif
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Copied counters that only validation reports read. Shipping PSP builds do
   not declare it, so report-only engine facts cannot leak into policy. */
typedef struct {
    uint64_t generation;
    bool loaded;
    size_t incremental_relayouts;
    size_t full_relayouts;
    size_t fast_relayouts;
    uint64_t layout_us;
    int layout_height;
    size_t layout_fixed_count;
    uint64_t layout_text_fingerprint;
    LayoutPerformance layout_performance;
    char last_cf_mitigated[32];
    size_t managed_challenge_heap_raises;
    /* Bound images at least 32 px square that the viewport shows (layout
       reuse study: when the first thumbnail appears). */
    size_t visible_images;
} BrowserValidationCounters;
/* False, with zeroed counters, before the engine has a navigation session. */
bool browser_engine_validation_counters(
    const BrowserEngine *engine, BrowserValidationCounters *counters);
#endif

/* Memory study (host lab and PSP validation builds only;
   docs/engineering/VALIDATION_RECORDS.md, "Memory make-up"): the
   tilefinch-budget-at-peak, -js-budget-split, -dom-split, -resource-split,
   -session-split, -render-split and -frame-realm lines for the committed
   page, each through `print` (psp_log_printf on a PSP). Walks the page's
   tables and documents; allocation-free. With `heap_detail` every realm
   also logs a compact jsmem census (builds with the census compiled in). */
typedef int (*BrowserMemoryPrint)(const char *format, ...);
void browser_engine_memory_report(const BrowserEngine *engine,
                                  const char *phase, bool heap_detail,
                                  BrowserMemoryPrint print);
/* Only the compact jsmem census of every live realm. */
void browser_engine_memory_census(const BrowserEngine *engine,
                                  const char *reason);

typedef struct {
    const uint16_t *pixels;
    size_t pixel_count;
    int width;
    int height;
    int stride;
} BrowserFrameView;

/* One frontend sampling boundary for engine-owned views. Every member expires
   together at the next engine mutation; callers refresh the whole snapshot
   rather than retaining independently sampled navigation/controller state. */
typedef struct {
    BrowserFrameView frame;
    const NavigationSession *navigation;
    const BrowserController *controller;
} BrowserFrontendSnapshot;

bool browser_engine_frame_view(
    const BrowserEngine *engine, BrowserFrameView *view);
bool browser_engine_frontend_snapshot(
    const BrowserEngine *engine, BrowserFrontendSnapshot *snapshot);
bool browser_engine_fill_frame(BrowserEngine *engine, uint16_t color);
bool browser_engine_set_user_css(
    BrowserEngine *engine, const char *css, size_t length);
bool browser_engine_apply_user_css(
    BrowserEngine *engine, const char *css, size_t length);
/* Page zoom (a viewport_page_zoom_steps percentage; see
   viewport_apply_page_zoom). The set form takes effect at the next
   navigation; the apply form also re-lays the current page out with `css`
   as its user sheet, in one transaction with the render shell, and leaves
   the page, its zoom and its sheet unchanged when anything is refused. */
bool browser_engine_set_page_zoom(BrowserEngine *engine, unsigned percent);
/* Apply just zoom to the current sheet. An unchanged viewport is a no-op,
   even when percent is already selected; presentation rebuilds remain
   available separately for font/resource changes. */
bool browser_engine_apply_page_zoom(BrowserEngine *engine, unsigned percent);
unsigned browser_engine_page_zoom(const BrowserEngine *engine);
bool browser_engine_apply_presentation(
    BrowserEngine *engine, const char *css, size_t length,
    unsigned zoom_percent);

/* Stage a navigation's sheet or reapply an existing presentation without
   changing mode. These do not claim ownership of a Reader projection. */
bool browser_engine_set_reading_style(BrowserEngine *engine,
    const BrowserReadingStyle *style, bool relayout);
/* Prepare and activate one projection. A rejected controller or stylesheet
   keeps the incumbent presentation. Analysis reports any script reclamation
   that already happened during bounded Basic extraction. */
bool browser_engine_change_reading_mode(BrowserEngine *engine,
    const BrowserReadingStyle *style, ReaderDocumentAnalysis *analysis);
/* Builds the native Basic presentation without rebuilding author CSS.
   Requires that prepare_basic_view established this page's exact root. */
bool browser_engine_apply_basic_presentation(
    BrowserEngine *engine, const char *css, size_t length);
#if !defined(__PSP__)
/* Deterministic host seam for proving that CSS adoption and render-shell
   publication roll back as one transaction. */
void browser_engine_test_refuse_next_render_shell_init(void);
/* Deterministic wall clock for recovery-settle tests. Zero restores the
   platform monotonic clock. */
void browser_engine_test_set_recovery_time_us(uint64_t now_us);
/* Recovery time since commit as every recovery-settle check sees it,
   overriding the clock above; zero restores it. */
void browser_engine_test_set_recovery_elapsed_us(uint64_t elapsed_us);
/* The name of the index-th idle step in run order, NULL past the end. */
const char *browser_engine_test_idle_step_name(size_t index);
#endif
/* Prepare the bounded semantic tree and return true only when Reader is
   actually available. A safely analyzed RAW page returns false without
   changing its committed layout, scroll position, or controller focus; its
   diagnostic analysis remains readable with browser_engine_reader_analysis. */
bool browser_engine_prepare_reader(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis);
/* Freeze a prepared Reader projection after frontend CSS succeeds. The exact
   native root is revalidated, then only this page's author realms are retired;
   configured JavaScript policy remains available to later navigations. */
bool browser_engine_activate_reader_view(BrowserEngine *engine);
/* Analyze Reader suitability without connecting an extracted root or
   consuming the page's one Reader/Basic presentation slot. */
bool browser_engine_analyze_reader(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis);
/* Prepare an action-preserving Basic view without applying presentation CSS.
   Admission is complete and transactional: the raw DOM remains authoritative,
   and no partial extracted tree is connected when a byte/node/form bound is
   reached. Existing Reader and Basic roots are never accumulated. */
bool browser_engine_prepare_basic_view(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis);
/* Freeze a prepared Basic projection into a script-free action surface after
   the frontend has successfully applied its presentation CSS. This retires
   only the current page's author realms; configured JavaScript policy remains
   enabled for later navigations. */
bool browser_engine_activate_basic_view(BrowserEngine *engine);
/* Report the same settled-presentation predicate used by automatic blank-page
   recovery. A viewport background by itself is blank; text, images, controls,
   links, or any additional painted layer are useful output. */
bool browser_engine_page_is_visually_blank(const BrowserEngine *engine);

/* Recover a committed author page only when its settled layout paints no
   useful content or controls, the engine recorded concrete author-script
   degradation, and the bounded Reader extractor produces a semantic tree.
   Negative admission does not apply presentation CSS; checks for blank output
   and script evidence precede Reader DOM preparation. This stricter recovery
   boundary may admit a bounded low-confidence article that ordinary optional
   auto-Reader correctly declines, because the alternative is proven blank.
   A bounded-out or truncated analysis remains unavailable. Live author work
   returns DEFERRED before Reader analysis or DOM mutation. */
BrowserBlankReaderRecovery browser_engine_prepare_blank_reader_recovery(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis);

/* Offer Basic after author work settles and current-page
   degradation is proven: either memory prevented script initialization, or
   the page is blank/has no positive-size actionable region. Surviving header
   links alone do not suppress measured memory failure. After a memory
   stop, leave readable content with a working link in normal view.
   Preparation does not apply
   CSS or hide raw pixels; the frontend decides whether to switch and calls
   prepare_basic_view. A shortened probe can be analysis-only so accepting
   it can reclaim the heap before installing the view. */
BrowserBasicViewRecovery browser_engine_prepare_basic_view_recovery(
    BrowserEngine *engine, ReaderDocumentAnalysis *analysis);
typedef enum {
    BROWSER_DECLARED_MEDIA_CARD_NONE = 0,
    BROWSER_DECLARED_MEDIA_CARD_INSTALLED,
    BROWSER_DECLARED_MEDIA_CARD_UNAVAILABLE,
    BROWSER_DECLARED_MEDIA_CARD_DEFERRED
} BrowserDeclaredMediaCard;
/* Install at most one engine-owned play surface for explicit page video
   metadata when the page offers no author video or audio that page media
   can open (none, or only ones with no source or a blob: source).
   Existing media elements are never mutated. A degraded page (script
   failure or memory refusal) and a healthy page whose parser kept a
   declaration both qualify; insertion waits for the same author-settle
   boundary used by automatic Basic recovery (12 runtime ticks and 250 ms),
   and is transactional on every refusal. */
BrowserDeclaredMediaCard browser_engine_prepare_declared_media_card(
    BrowserEngine *engine);
/* Why the last settled card decision was made: "installed", "refused",
   "author-media", "no-declaration", "no-body", "not-loaded", or "none"
   before any decision (static text, never NULL). */
const char *browser_engine_declared_media_card_reason(
    const BrowserEngine *engine);
/* What Play on the page acts on, as a d-pad focus target: the declared
   media card; else the first author video or audio element in document
   order that page media can open (browser_engine_author_media_openable),
   else the first other one, each focused itself when it is a focus target
   or through the first focus target of its nearest enclosing element (its
   player's control). Bounded DOM and layout walks. */
typedef enum {
    BROWSER_PAGE_MEDIA_NONE = 0,
    BROWSER_PAGE_MEDIA_CARD,
    BROWSER_PAGE_MEDIA_AUTHOR,
    BROWSER_PAGE_MEDIA_AUTHOR_PLAYER,
    BROWSER_PAGE_MEDIA_ELEMENT,
    BROWSER_PAGE_MEDIA_ELEMENT_PLAYER
} BrowserPageMediaTarget;
BrowserPageMediaTarget browser_engine_page_media_target(
    BrowserEngine *engine, lxb_dom_node_t **focus_target);
/* Whether d-pad focus is on page media: the card, an author video or audio
   element, or the target above. Cross there plays, whatever page notice is
   showing. */
bool browser_engine_focus_on_page_media(BrowserEngine *engine);
/* Whether an author <video>/<audio> offers a source page media can open:
   a non-empty, non-blob: src, or such a <source> child (bounded). The one
   rule the declared media card and validation focus-page-media share. */
bool browser_engine_author_media_openable(lxb_dom_node_t *media);
void browser_engine_set_reader_candidate_mode(BrowserEngine *engine,
                                              bool enabled);
bool browser_engine_reader_analysis(
    const BrowserEngine *engine, ReaderDocumentAnalysis *analysis);
/* Temporarily move, never duplicate, an extracted page's private sheet
   while its replacement loads. Finish even on rejection or cancellation. */
typedef struct {
    uint64_t document;
    char *css;
    size_t length;
    unsigned zoom;
} BrowserSuspendedStyle;
bool browser_engine_reader_view_active(const BrowserEngine *engine);
void browser_engine_suspend_style(BrowserEngine *engine, BrowserSuspendedStyle *saved,
                                  unsigned normal_zoom);
void browser_engine_finish_style(BrowserEngine *engine, BrowserSuspendedStyle *saved);
bool browser_engine_basic_view_active(const BrowserEngine *engine);

/*
 * Read-only transitional views. They expire at the next engine mutation and
 * exist for diagnostics/policy migration; frontends must not retain them.
 */
const NavigationSession *browser_engine_navigation_view(
    const BrowserEngine *engine);
const BrowserController *browser_engine_controller_view(
    const BrowserEngine *engine);
const FontFace *browser_engine_font_face(
    const BrowserEngine *engine, FontFamily family);
const FontFace *browser_engine_font_face_variant(
    const BrowserEngine *engine, FontFamily family, bool italic, bool bold);
/* Load only the regular sans face used by native HOME chrome. This is a
   deliberate pre-presentation boundary: HOME must never switch from the
   embedded fallback after it is already visible, while every other page
   face remains staged. */
bool browser_engine_prepare_native_home_font(BrowserEngine *engine);
const FontFace *browser_engine_native_home_font(
    const BrowserEngine *engine);
bool browser_engine_pump_baseline_fonts(BrowserEngine *engine);
bool browser_engine_baseline_fonts_ready(const BrowserEngine *engine);
/* Finish the bounded trusted-face set required by a built-in provider before
   its candidate page can measure or expose text. Ordinary pages retain the
   staged, CSS-census-driven optional-font path. */
bool browser_engine_prepare_navigation_fonts(
    BrowserEngine *engine, const char *method, const char *url);
const TileCache *browser_engine_render_metrics_view(
    const BrowserEngine *engine);

/*
 * Deliberately shared service state. Device media and voice reservations use
 * the same bounded envelope as the page; this is not a presentation API.
 */
Budget *browser_engine_budget(BrowserEngine *engine);
BrowserSession *browser_engine_session(BrowserEngine *engine);
const BrowserSession *browser_engine_session_view(const BrowserEngine *engine);

/* Transitional mutable accessors retained for tests and unmigrated tools. */
NavigationSession *browser_engine_navigation(BrowserEngine *engine);
BrowserController *browser_engine_controller(BrowserEngine *engine);
/* One-shot native offer after a response interrupted document navigation.
   No file is saved by navigation itself. New navigation clears an old offer. */
const char *browser_engine_download_offer(const BrowserEngine *engine);
bool browser_engine_take_download_offer(BrowserEngine *engine,
    char *url, size_t url_capacity, char *filename, size_t filename_capacity);
/* One-shot: a navigation answered MPEG audio (audio/mpeg), so its body was
   not parsed; the native audio player opens this address instead. */
bool browser_engine_take_media_audio_offer(BrowserEngine *engine,
                                           char *url, size_t url_capacity);
FontSet *browser_engine_fonts(BrowserEngine *engine);
TileCache *browser_engine_render_shell(BrowserEngine *engine);
uint16_t *browser_engine_framebuffer(BrowserEngine *engine,
                                     size_t *pixel_count);

#endif
