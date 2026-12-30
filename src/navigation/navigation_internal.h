/* Private to the navigation owner. Nothing outside navigation includes
   it; what other subsystems share with navigation stays in
   navigation_resource_work.h and navigation_staging_policy.h.

   The owner's translation units, in the order a load reaches them:
     src/navigation.c              session setup and configuration, the
                                   page lifecycle every unit shares,
                                   teardown
     navigation_document_stream.c  the streaming document, speculative
                                   preloads, progressive previews
     navigation_style.c            stylesheet checkpoints and style
                                   preparation
     navigation_load.c             the load state machine, parser and
                                   script checkpoints
     navigation_commit.c           the commit transaction
     navigation_frames.c           child frames and event dispatch
     navigation_history.c          session history, declarative refresh,
                                   the per-frame runtime advance
     navigation_mutations.c        the script mutation journal before
                                   relayout: classification, style
                                   sources, layout reuse, geometry proofs
     navigation_relayout.c         relayout
     navigation_pointer.c          what :hover and :active match
     navigation_background.c       background page work: deferred
                                   images, fonts and resources
     navigation_probes.c           validation builds only: the bodies of
                                   navigation's probes (src/tf_probe.h)
   The .inc files beside them are seams of the one unit that includes
   them. */
#ifndef TILEFINCH_NAVIGATION_INTERNAL_H
#define TILEFINCH_NAVIGATION_INTERNAL_H

#include "tilefinch/navigation.h"
#ifdef TILEFINCH_LIBRARY_BRIDGE
#include "app_bridge.h"
#endif
#include "tilefinch/feed_view.h"
#include "tilefinch/file_download.h"
#include "tilefinch/preview_policy.h"
#include "diagnostic_trace.h"
#include "tilefinch_test_faults.h"
#include "tilefinch_compiler.h"
#include "navigation_staging_policy.h"
#include "navigation_resource_work.h"
#include "stylesheet_inputs.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/declarative_refresh.h"
#include "tilefinch/fetch.h"
#include "tilefinch/frame_sandbox.h"
#include "tilefinch/frame_lite.h"
#include "tilefinch/image_retarget.h"
#include "tilefinch/linked_video_preview.h"
#include "tilefinch/media_capture.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/media_mp3.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/platform.h"
#include "tilefinch/pixel_math.h"
#include "tilefinch/render.h"
#include "tilefinch/request_context.h"
#include "tilefinch/resource_integrity.h"
#include "tilefinch/site_identity.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/url.h"
#include "tilefinch/web_crypto.h"
#include "tilefinch/work_vector.h"
#include "tilefinch/work_ledger.h"

#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <lexbor/ns/const.h>

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_NAVIGATION, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_NAVIGATION, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_NAVIGATION, (p), (s))

#define NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT 65536u

/* The frame and page capability traces are host-lab instrumentation: only
   interactive_main.c enables them. A PSP build without tracing or the
   validation log reads them as constant false, so the probe scripts, report
   formatting and stack-source capture they guard are compiled out. */
#if defined(TILEFINCH_NO_TRACE) && !defined(TILEFINCH_PSP_VALIDATION_LOG)
#define NAVIGATION_TRACES_FRAME_CAPABILITIES(session) ((void) (session), false)
#define NAVIGATION_TRACES_PAGE_CAPABILITIES(session) ((void) (session), false)
#define NAVIGATION_CAPABILITY_TRACES_COMPILED 0
#else
#define NAVIGATION_CAPABILITY_TRACES_COMPILED 1
#define NAVIGATION_TRACES_FRAME_CAPABILITIES(session) \
    ((session)->trace_frame_capabilities)
#define NAVIGATION_TRACES_PAGE_CAPABILITIES(session) \
    ((session)->trace_page_capabilities)
#endif

/* Counters only tests, the host lab and the validation log read
   (NavigationRefreshStats beyond its chain guard and the refresh's counted
   latch, installed_app_heap_raises): builds without tracing or that log keep
   the fields but never fill them. */
#if defined(TILEFINCH_NO_TRACE) && !defined(TILEFINCH_PSP_VALIDATION_LOG)
#define NAVIGATION_TEST_COUNTERS 0
#else
#define NAVIGATION_TEST_COUNTERS 1
#endif

struct NavigationFramePresentation {
    Stylesheet stylesheet;
    LayoutDocument layout;
    int width;
    int height;
    /* The child freed a node since this snapshot, and its layout's regions may
       name it. Input rebuilds the snapshot before reading them. */
    bool nodes_retired;
    /* The frame's element had no box in its parent's complete layout
       (display:none, itself or an ancestor): the child's layout was built,
       but no pixels were drawn or published. Once the element has a box the
       frame is drawn (navigation_deliver_frame_messages). */
    bool hidden;
};

#define NAVIGATION_IMAGE_READER_NEAR 2
#define NAVIGATION_IMAGE_READER_FAR 4

/* A live document needs a URL and viewport per position, not another
   array of form drafts: its controls remain in the same DOM. The two
   stacks and the full window together hold at most 64 positions. */
typedef struct NavigationPosition {
    struct NavigationPosition *next;
    char *url, *title, *effective_url, *script_state;
    uint32_t position;
    PageViewState view;
} NavigationPosition;

/* Only a same-page relayout can park work for readmission. When an old
   page is destroyed after a commit its former address holds the new page;
   a decoder must never roll that table back to its saved checkpoint. */
typedef enum {
    IMAGE_JOB_FINISHED, IMAGE_JOB_REPLAN, IMAGE_JOB_RETIRE
} NavigationImageRelease;

typedef enum {
    /* No allocation was refused since the last assessment. */
    NAVIGATION_SCRIPT_MEMORY_UNREFUSED,
    /* Refused, with room left: the realm runs on. */
    NAVIGATION_SCRIPT_MEMORY_KEPT,
    /* Refused and out of room: the realm was stopped. */
    NAVIGATION_SCRIPT_MEMORY_STOPPED
} NavigationScriptMemoryVerdict;

#define node_name_is document_element_name_is

typedef struct {
    lxb_dom_node_t *node;
    char *url;
    uint64_t request_id;
    size_t maximum_bytes;
    bool script;
    bool module;
    bool cors;
    bool render_blocking_style;
    TilefinchCredentialsMode credentials;
    /* The CSP grant the parser's element will carry (nonce, integrity). */
    uint8_t csp_grant;
    /* The document's CSP policy count when the request was made: a policy
       a later <meta> adds saw neither its URL nor its redirects. */
    uint8_t csp_policies;
    bool launched;
    bool complete;
    /* A script request in the document's map of preloaded resources: a
       <link rel=preload as=script>, or the scanner's CORS <script src>
       (which the HTTP cache cannot serve). Its completed response goes to
       the map (script_runtime_offer_preloaded_script) with the element's
       integrity metadata (NULL: none). A module's (<link rel=modulepreload>,
       a scanned <script type=module src>) completed response goes to the
       module HTTP cache instead; one still in flight at the end of parsing
       goes to the realm either way. */
    bool map_entry;
    char *integrity;
    /* Its authorized response when it completed before the realm existed,
       offered to the map once the realm is created
       (navigation_stream_offer_held_preloads). */
    BrowserSharedBody *held_body;
    size_t held_length;
    char *held_response_url;
    char held_content_type[64];
    /* In flight at the end of parsing with no realm yet: request_id waits
       for the page's realm (navigation_stream_hand_preloads_to_realm). */
    bool awaiting_realm;
} NavigationPreload;

#define NAVIGATION_PRELOAD_LIMIT 24
#define NAVIGATION_IGNORED_PRELOAD_LIMIT 64
#define NAVIGATION_PRELOAD_CONCURRENCY 2
#define NAVIGATION_PRELOAD_SCAN_TAG_LIMIT 4096
/* Stylesheet sources (<style>, <link rel=stylesheet>) the blocking sheet's
   recorded inputs track, in a Budget array grown on demand. A document with
   more is past what a continuation can prove unchanged: every changed
   checkpoint then rebuilds the sheet. */
#define NAVIGATION_STYLESHEET_INPUT_LIMIT 512
/* Sources one append takes, an array of node pointers on the stack. A
   checkpoint suffix longer than this rebuilds the sheet; a prepared append
   (style_prepare.inc) takes its suffix in runs of this many. */
#define NAVIGATION_STYLESHEET_SUFFIX_LIMIT 64

typedef struct {
    lxb_dom_node_t *node;
    uint64_t hash;
    bool style;
} NavigationStylesheetInput;

typedef enum {
    NAVIGATION_PARSER_CHECKPOINT_OK = 0,
    NAVIGATION_PARSER_CHECKPOINT_SOFT_REFUSAL,
    NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE
} NavigationParserCheckpointOutcome;

typedef enum {
    NAVIGATION_PARSER_REFUSAL_NONE = 0,
    NAVIGATION_PARSER_REFUSAL_METADATA,
    NAVIGATION_PARSER_REFUSAL_FINGERPRINT,
    NAVIGATION_PARSER_REFUSAL_STYLESHEET,
    NAVIGATION_PARSER_REFUSAL_MUTATION,
    NAVIGATION_PARSER_REFUSAL_CSSOM,
    NAVIGATION_PARSER_REFUSAL_SCRIPT
} NavigationParserRefusalReason;

/* The speculative preload scanner's position in the document head. TAG and
   COMMENT carry their progress in preload_scan_tag/_length; DONE and
   DISABLED are terminal for the navigation. */
typedef enum {
    NAVIGATION_PRELOAD_SCAN_TEXT = 0,
    NAVIGATION_PRELOAD_SCAN_TAG,
    /* A tag outgrew preload_scan_tag. Its end is still tracked, quotes
       included, and then the scanner disables itself: a tag it could not
       read may have been one that changes how later URLs resolve. */
    NAVIGATION_PRELOAD_SCAN_TAG_OVERFLOW,
    NAVIGATION_PRELOAD_SCAN_COMMENT,
    NAVIGATION_PRELOAD_SCAN_DONE,       /* </head>: nothing left to find */
    NAVIGATION_PRELOAD_SCAN_DISABLED    /* <base> or an unreadable tag */
} NavigationPreloadScanState;

/* Stylesheet preparation for a parser-blocking script, done across parser
   pumps before the script's end tag is fed (style_prepare.inc). */
typedef enum {
    NAVIGATION_STYLE_PREPARE_IDLE = 0,
    NAVIGATION_STYLE_PREPARE_RUNTIME,
    NAVIGATION_STYLE_PREPARE_SETTLE,
    NAVIGATION_STYLE_PREPARE_BUILD,
    NAVIGATION_STYLE_PREPARE_PARSE,
    NAVIGATION_STYLE_PREPARE_APPEND,
    NAVIGATION_STYLE_PREPARE_FINISH
} NavigationStylePreparePhase;

typedef struct {
    NavigationStylePreparePhase phase;
    StylesheetParseDeferral deferral;
    uint64_t fingerprint;
    /* The document's stylesheet inputs; those from next_input on are not
       yet in the sheet. */
    NavigationStylesheetInput *inputs;
    size_t input_count;
    size_t next_input;
    size_t rules_before;
    /* The script being prepared for, and the last one whose preparation
       was abandoned (its checkpoint then builds as before). */
    lxb_dom_node_t *script;
    lxb_dom_node_t *declined;
    /* The parser pump runs preparations (navigation_load_process_staged_body
       calls the gate); a preview may then start one instead of building. */
    bool gated;
    bool preview_declined;
    bool continuation;
    bool from_cache;
    /* A sheet prepared for the next checkpoint, which counts it as that
       checkpoint's build rather than a reuse. */
    bool fresh;
} NavigationStylePrepare;

/* A painted streaming preview kept so the reader can scroll it while the
   document streams. Its text is copied out of the DOM (the parser
   reallocates a text node at the parse frontier as characters arrive), and
   each image command remembers its node and table index so it can be
   re-resolved when the image table moves or is reordered. */
typedef struct {
    LayoutDocument layout;
    char *text;
    uint32_t *image_commands;
    uint32_t *image_indices;
    lxb_dom_node_t **image_nodes;
    size_t image_count;
    const ImageResource *image_base;
    size_t image_table_count;
    /* Its empty fixed image slots are tracked too (a load without an image
       table of its own, whose inline SVGs may be rasterized for it). */
    bool tracks_empty_slots;
    /* Where laid-out content ends; rows below it are placeholder. */
    int content_end_y;
    /* Stopped at its layout limit: more of the parsed DOM remains. */
    bool truncated;
    /* Rendering elements the parser had closed when it was built. */
    size_t closed_elements;
    bool live;
} NavigationRetainedPreview;

typedef struct {
    NavigationSession *session;
    PocDocument *document;
    DocumentParser *parser;
    uint64_t started_us;
    uint64_t response_headers_elapsed_us;
    /* The response hop's transport timing when its headers arrived. */
    FetchTransportTiming response_header_timing;
    uint16_t response_status;
    char next_hop_protocol[16];
    char response_content_type[256];
    uint64_t parse_us;
    char document_url[NAVIGATION_URL_LIMIT];
    char resource_base_url[NAVIGATION_URL_LIMIT];
    /* The request referrer uses the incumbent document's policy. The response
       policy below governs requests emitted by the new document, so retain
       both until its realm is created. */
    char referrer_source_url[NAVIGATION_URL_LIMIT];
    char initiator_referrer_policy[128];
    char document_referrer[NAVIGATION_URL_LIMIT];
    char referrer_policy[128];
    ScriptRuntime *runtime;
    /* Complete, visibly useful body prefix observed before an author parser
       callback. Bounded refresh attempts may preserve later server-rendered
       actions without serializing the body before every script. It is a
       rollback source only; the live document remains authoritative unless
       hydration collapses its content. */
    DocumentBodySnapshot server_body_snapshot;
    size_t server_body_snapshot_node_count;
    size_t server_body_snapshot_text_bytes;
    uint8_t server_body_snapshot_refresh_attempts;
    FetchSchedulerDomain *fetch_domain;
    FetchScheduler *scheduler;
    StreamingScriptState scripts;
    ScriptResult script_result;
    Stylesheet blocking_stylesheet;
    /* Parser-time canvas drawing must survive retirement of a short-lived
       script realm and move atomically with the candidate document. */
    ImageResources canvas_images;
    StylesheetDocumentResources stylesheet_resources;
    ExternalStylesheetStats blocking_stylesheets;
    LayoutReuseCache *preview_layout_reuse;
    LayoutDocument cssom_layout;
    const FontSet *fonts;
    const ImageResources *images;
    ViewportContext viewport;
    int viewport_width;
    NavigationPreload preloads[NAVIGATION_PRELOAD_LIMIT];
    size_t preload_count;
    lxb_dom_node_t *ignored_preloads[NAVIGATION_IGNORED_PRELOAD_LIMIT];
    size_t ignored_preload_count;
    /* Bytes of the preloads' held_body responses, within
       SCRIPT_PRELOADED_SCRIPT_BYTE_LIMIT. */
    size_t held_preload_bytes;
    char preload_scan_tag[NAVIGATION_PRELOAD_SCAN_TAG_LIMIT];
    size_t preload_scan_tag_length;
    char preload_scan_quote;
    unsigned preload_scan_raw_text;
    NavigationPreloadScanState preload_scan;
    NavigationStylesheetEventRecord stylesheet_events[
        NAVIGATION_STYLESHEET_EVENT_LIMIT];
    size_t stylesheet_event_count;
    uint64_t preload_deadline_us;
    uint64_t blocking_stylesheet_fingerprint;
    NavigationStylesheetInput *stylesheet_inputs;
    size_t stylesheet_input_count;
    size_t parsed_body_bytes;
    size_t closed_element_count;
    /* Closed elements that can draw (not style, script, link, meta or
       template). */
    size_t closed_content_count;
    /* Parser-blocking JavaScript is useful only while its bounded cumulative
       stage remains healthy. These counters are staging-only: EOF either
       adopts the live realm or commits the still-authoritative server DOM. */
    uint64_t parser_script_stage_us;
    /* When the author turn now running began; zero between turns. Lets the
       frontend show the stage clock while a long script is still running. */
    uint64_t parser_script_turn_started_us;
    size_t parser_script_stage_work;
    /* Execution time and source work the scripts that ran inside a
       write() added (navigation_stream_take_written_share). */
    uint64_t parser_script_written_us;
    size_t parser_script_written_work;
    size_t parser_script_consecutive_failures;
    bool head_closed;
    bool body_closed;
    bool blocking_stylesheet_ready;
    /* The user stylesheet the blocking sheet carries
       (navigation_stylesheet_user_css_hash when it was built or taken). */
    uint64_t blocking_stylesheet_user_css;
    bool cssom_layout_ready;
    bool blocking_stylesheet_fingerprint_valid;
    bool stylesheet_input_overflow;
    bool stylesheet_event_baseline_adopted;
    bool runtime_transferred;
    bool scheduler_transferred;
    bool script_disabled_after_failure;
    bool optional_work_shed;
    bool parser_script_circuit_open;
    NavigationParserCheckpointOutcome parser_checkpoint_outcome;
    NavigationParserRefusalReason pending_parser_refusal;
    /* When the load preview is (re)built and how deep (preview_policy.h). */
    PreviewPolicy preview_policy;
    bool suppress_streaming_preview;
    bool basic_history_target;
    /* The last decision held an extension back for its rest: a pump that
       feeds nothing asks again, since the rest can end while no bytes
       arrive (a slow server, a parser waiting for a script). */
    bool preview_resting;
    bool pre_eof_preview_style_refresh_attempted;
    /* Consecutive parser feeds coalesced for a header drawer. UINT8_MAX
       retires this one-shot allowance, including after a stalled feed. */
    uint8_t drawer_preview_feeds;
    /* Two slots: a new preview is built and painted at its final address
       while the live one stays scrollable. At most one is live. */
    NavigationRetainedPreview previews[2];
    /* Rasters of the inline SVGs in the preview's first screen (icons and
       logos in fixed slots), made without the network once a preview is on
       screen; used only when the load has no image table of its own, and
       dropped with the previews. */
    ImageResources preview_svgs;
    NavigationStylePrepare style_prepare;
} NavigationDocumentStream;

/* One walk over the document's stylesheet sources, <style> and
   <link rel=stylesheet>, in document order (the order the loader takes
   them). The streamed fingerprint, the head key, the static key and the
   continuation's input capture all fold this walk with the folds below, so
   they cannot disagree on what a source is or what of it counts. */
typedef struct {
    lxb_dom_node_t *next;
    lxb_dom_node_t *boundary_parent;
    size_t visited;
} NavigationStylesheetWalk;

typedef struct {
    lxb_dom_node_t *node;
    const char *name;
    size_t name_length;
    bool style; /* otherwise a <link rel=stylesheet> */
} NavigationStylesheetSource;

typedef enum {
    NAVIGATION_STYLESHEET_WALK_END,
    NAVIGATION_STYLESHEET_WALK_SOURCE,
    /* NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT nodes visited. */
    NAVIGATION_STYLESHEET_WALK_LIMIT
} NavigationStylesheetWalkStep;
#define NAVIGATION_VISIBLE_IMAGE_PRIORITY_LIMIT 128u

typedef enum {
    NAVIGATION_FINALIZE_PARSE = 0,
    NAVIGATION_FINALIZE_BUILD,
    NAVIGATION_FINALIZE_COMMIT,
    NAVIGATION_FINALIZE_DONE
} NavigationFinalizePhase;

/* Common display checkpoint. If the page itself is retired, its inline
   image table cannot be borrowed when displaying the failure overlay. */
typedef struct {
    ViewportContext viewport;
    const FontSet *fonts;
    const ImageResources *images;
    uint64_t resource_fingerprint;
    int left, top, right, bottom;
    bool style_rebuild_required, damage_valid;
} NavigationDisplayCheckpoint;

void navigation_display_checkpoint(const NavigationSession *session,
    NavigationDisplayCheckpoint *state);
void navigation_display_restore(NavigationSession *session,
    const NavigationDisplayCheckpoint *state);

struct NavigationLoad {
    NavigationSession *session;
    uint64_t generation;
    uint64_t started_us;
    uint64_t response_completed_us;
    FetchScheduler *scheduler;
    uint64_t request_id;
    FetchResult response;
    FetchStreamOptions stream_options;
    TilefinchRequestContext request_context;
    DocumentParser parser;
    NavigationDocumentStream *document_stream;
    LayoutBuildJob *layout_job;
    bool layout_pressure_retried;
    const FontSet *fonts;
    const ImageResources *images;
    char requested_url[NAVIGATION_URL_LIMIT];
    char request_url[NAVIGATION_URL_LIMIT];
    char effective_url[NAVIGATION_URL_LIMIT];
    char effective_history_url[NAVIGATION_URL_LIMIT];
    char source_url[NAVIGATION_URL_LIMIT];
    char client_hint_tokens[1024];
    char client_hint_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char method[17];
    char content_type[256];
    char *body;
    size_t body_length;
    size_t maximum_bytes;
    long timeout_ms;
    int viewport_width;
    NavigationLoadStatus status;
    NavigationLoadMetrics metrics;
    bool record_history;
    bool parser_active;
    bool response_taken;
    bool response_cookies_accepted;
    bool adapter_redirect;
    char download_filename[FILE_DOWNLOAD_FILENAME_LIMIT];
    bool no_content;
    /* A top-level GET answered MPEG audio: the native player opens
       effective_url instead of the HTML parser reading an endless body. */
    bool media_audio;
    bool expect_feed, automatic_feed, xml_probe, feed_view, local_feed;
    uint16_t feed_start, feed_next;
    unsigned char *feed_xml;
    size_t feed_length;
    bool client_hint_retried;
    bool client_hint_retry_pending;
    bool zero_body_retry_attempted;
    bool suppress_streaming_preview;
    bool staging_released;
    unsigned char *staged_body;
    size_t staged_body_offset;
    size_t staged_body_length;
    size_t staged_body_capacity;
    bool staged_stall;
    NavigationFinalizePhase finalize_phase;
    bool layout_preview_candidate;
    PocDocument finalized_document;
    NavigationSession *candidate_session;
    char commit_url[NAVIGATION_URL_LIMIT];
    char response_referrer_policy[128];
    /* The final response's Refresh header, for the committed document. */
    char refresh_header[NAVIGATION_REFRESH_HEADER_LIMIT];
    /* The armed history "replace" (a followed declarative refresh or
       location.replace()): replace the current entry rather than keep it
       (record_history is false). */
    bool replace_history;
    bool low_memory_replacement;
    bool incumbent_retired;
    bool replacement_outcome_reported;
    NavigationDisplayCheckpoint incumbent;
};

enum { NAVIGATION_FOCUS_PAINT_CANDIDATE_LIMIT = 4 };

/* A page's late initialization commonly inserts small <style> elements one
   after another, and switches a preloaded sheet's <link> to a stylesheet.
   Rebuilding the whole sheet for each re-parses and re-fetches every
   source, reloads every image and costs seconds on the device. When the
   journal proves the only stylesheet change is sources the sheet has not
   ingested (new <style> blocks, new or newly-stylesheet <link>s, style
   preloads), insert their rules at their document position in place and
   keep the retained matched-rule lists for elements the new rules cannot
   select. Every source the sheet already holds must still be connected, in
   the same order, and unchanged; image resources the journal cannot account
   for keep the full rebuild. */
typedef enum {
    NAVIGATION_PRESENTATION_AUTHOR,
    NAVIGATION_PRESENTATION_BASIC,
    NAVIGATION_PRESENTATION_BASIC_BAND,
    NAVIGATION_PRESENTATION_BASIC_HISTORY_BAND
} NavigationPresentationMode;

/* Where the rules an in-place style change added or took out can reach:
   the whole document, or only the subtrees of these shadow hosts. A
   constructed sheet adopted by shadow roots alone (none of its rules
   reaches the document tree) can match only inside those trees, the hosts
   themselves (:host) and their light children (::slotted); the host's
   subtree holds all three, and what those elements pass on by inheritance.
   Computed styles outside them stay valid, and so does what image
   discovery found there. */
#define NAVIGATION_STYLE_IMAGE_HOST_LIMIT 64u
typedef struct {
    bool whole_document;
    size_t count;
    lxb_dom_node_t *hosts[NAVIGATION_STYLE_IMAGE_HOST_LIMIT];
} NavigationStyleImageScope;

/* Production callers need only the proof's result, not diagnostic strings. */
#ifndef TILEFINCH_NO_TRACE
typedef const char *NavigationHiddenRefusal;
#define NAVIGATION_HIDDEN_REFUSED(reason) (reason)
#else
typedef bool NavigationHiddenRefusal;
#define NAVIGATION_HIDDEN_REFUSED(reason) true
#endif

/* Defined in one navigation file and called from another. */

/* navigation.c */
void navigation_note_layout_failure(NavigationSession *session, unsigned phase,
    bool cancelled, size_t refusals);
bool navigation_deferred_target_live(const NavigationPage *page,
    const ImagePriorityTarget *target);

/* navigation/page_lifecycle.inc */
void navigation_frame_presentation_note_retired(void *opaque,
    const lxb_dom_node_t *root);
NavigationFrame *navigation_frame_parent(NavigationSession *session,
    const NavigationFrame *frame);
ScriptResult *navigation_frame_parent_result(NavigationSession *session,
    const NavigationFrame *frame);
const LayoutDocument *navigation_frame_parent_layout(NavigationSession *session,
    const NavigationFrame *frame);
ImageResources *navigation_frame_parent_images(NavigationSession *session,
    const NavigationFrame *frame);
uint64_t navigation_record_slice(NavigationSession *session,
    NavigationSlicePhase phase, uint64_t started_us, size_t work_units);
uint64_t navigation_record_layout_slices_elapsed(NavigationSession *session,
    uint64_t elapsed_us, const LayoutDocument *layout);
uint64_t navigation_record_layout_slices(NavigationSession *session,
    uint64_t started_us, const LayoutDocument *layout);
uint64_t navigation_record_resource_slices(NavigationSession *session,
    uint64_t started_us, const ExternalStylesheetStats *stylesheets,
    const ExternalImageStats *images);
uint64_t navigation_record_script_slices(NavigationSession *session,
    uint64_t started_us, const ScriptResult *result,
    size_t fallback_work_units);
void navigation_compiled_stylesheet_cache_reclaim_under_pressure(NavigationSession *session);
void navigation_compiled_stylesheet_cache_move(NavigationSession *destination,
    NavigationSession *source);
bool navigation_compiled_stylesheet_cache_take(NavigationSession *session,
    uint64_t fingerprint, Stylesheet *sheet,
    ExternalStylesheetStats *external_stats);
bool navigation_compiled_stylesheet_cache_take_head(NavigationSession *session,
    uint64_t head_key, Stylesheet *sheet,
    ExternalStylesheetStats *external_stats);
void navigation_compiled_stylesheet_cache_store_sheet(NavigationSession *session,
    NavigationPage *page, Stylesheet *sheet);
void navigation_compiled_stylesheet_cache_store(NavigationSession *session,
    NavigationPage *page);
bool navigation_build_stylesheet(NavigationSession *session);
bool navigation_build_usable_stylesheet_fallback(Stylesheet *stylesheet,
    Budget *budget, const PocDocument *document,
    const ViewportContext *viewport);
bool navigation_install_usable_stylesheet_fallback(NavigationSession *session);
typedef struct {
    size_t failures, injected;
} NavigationLayoutAttempt;

static inline NavigationLayoutAttempt navigation_layout_attempt(const Budget *budget)
{
    return (NavigationLayoutAttempt) {budget->failure_count, budget->injected_failure_count};
}

bool navigation_recover_initial_layout(NavigationSession *session,
    NavigationLayoutAttempt attempt, LayoutBuildJob **job);
ImageRetargetReader navigation_image_reader(const NavigationSession *session,
    int near, int far);
void navigation_lend_image_boxes(NavigationSession *session,
    ImageLayoutBoxes *boxes);
void navigation_lend_image_scale(NavigationSession *session,
    ImageLayoutBoxes *boxes);
void navigation_keep_image_boxes(NavigationSession *session);
void navigation_drop_image_boxes(NavigationSession *session);
void navigation_return_image_boxes(NavigationSession *session,
    ImageLayoutBoxes *boxes);
void navigation_ensure_layout_reuse(NavigationSession *session);
void navigation_layout_reuse_sample(const LayoutReuseCache *cache,
    LayoutReuseStats *stats);
void navigation_record_layout_reuse(NavigationSession *session,
    const LayoutReuseStats *before, const LayoutReuseStats *after);
bool navigation_build_layout(NavigationSession *session,
    LayoutDocument *layout, const FontSet *fonts,
    const ImageResources *images);
bool navigation_load_web_fonts(NavigationSession *session,
    const char *document_url);
ScriptNavigationTiming navigation_timing_from_fetch(uint64_t navigation_started_us,
    uint64_t response_completed_us, uint64_t response_headers_elapsed_us,
    const FetchResult *fetch);
bool navigation_author_fonts(void *opaque, ScriptAuthorFonts *fonts);
ScriptRuntime *navigation_create_runtime(NavigationSession *session,
    PocDocument *document, const char *url, const char *document_referrer,
    uint64_t navigation_started_us, const char *referrer_policy,
    bool defer_document_scripts, const ViewportContext *viewport,
    ScriptDocumentScope document_scope, FetchSchedulerDomain *fetch_domain,
    const Stylesheet *stylesheet, ImageResources *canvas_images,
    const FontSet *fonts, const char *location_href, ScriptResult *result);
bool navigation_flush_candidate_geometry(void *opaque);
bool navigation_flush_committed_geometry(void *opaque);
void navigation_update_font_usage(NavigationSession *session);
void navigation_attach_layout(NavigationSession *session);
int navigation_max_scroll(const NavigationSession *session);
uint64_t navigation_fingerprint_bytes(uint64_t hash, const char *data,
    size_t length);
bool navigation_page_resource_fingerprint(const PocDocument *document,
    uint64_t *hash);
void navigation_note_committed_fingerprint(NavigationSession *session);
bool navigation_fingerprint_part_changed(const NavigationSession *session,
    unsigned part);
bool navigation_resource_fingerprint(NavigationSession *session,
    const PocDocument *document, uint64_t *hash);
void navigation_damage_add(int *left, int *top, int *right, int *bottom,
    const DrawCommand *command);
void navigation_set_damage(NavigationSession *session, int left, int top,
                           int right, int bottom);
void navigation_include_damage(NavigationSession *session, const int bounds[4]);
void navigation_owe_damage(NavigationSession *session);
void navigation_publish_layout(NavigationSession *session);
void navigation_damage_add_rect(int *left, int *top, int *right, int *bottom,
    int x, int y, int width, int height);
bool navigation_fixed_focus_context_equal(const LayoutDocument *old,
    const LayoutDocument *next, bool resource_bodies_unchanged);
void navigation_measure_damage(NavigationSession *session,
    const LayoutDocument *old_layout, const LayoutDocument *new_layout,
    const ScriptMutationJournal *journal);
char *navigation_bounded_copy(Budget *budget, const char *text, size_t limit);
void navigation_capture_cached_script_error(NavigationSession *session,
    const char *stack);
void navigation_record_soft_script_error(NavigationSession *session,
    const ExternalScriptMetrics *metrics);
void navigation_positions_clear(Budget *budget, NavigationPosition **stack);
void navigation_entry_destroy(Budget *budget, NavigationEntry *entry);
void navigation_position_clear(Budget *budget, NavigationPosition *item);
/* Before the page's realm goes: keep what its scripts put in history.state. */
void navigation_keep_history_states(NavigationSession *session);
bool navigation_page_has_owned_state(const NavigationPage *page);
void navigation_free_frame_message(Budget *budget, NavigationMessage *message);
void navigation_frame_drop_heavy_hold(NavigationFrame *frame);
void navigation_frame_cancel_fetch(NavigationSession *session,
    NavigationFrame *frame, const char *reason);
void navigation_frame_stop_runtime(NavigationFrame *frame);
void navigation_frame_release_document(NavigationSession *session,
    NavigationFrame *frame);
void navigation_frame_dispose(NavigationSession *session,
    NavigationFrame *frame);
void navigation_clear_image_targets(Budget *budget, NavigationPage *page);
void navigation_release_image_job(NavigationPage *page,
    NavigationImageRelease mode);
typedef enum {
    PAGE_JOBS_STOP, PAGE_JOBS_RETIRE
} NavigationPageJobEnd;
void navigation_end_page_jobs(NavigationSession *session, NavigationPage *page,
                              NavigationPageJobEnd mode, const char *reason);
void navigation_page_destroy_value(NavigationSession *session,
    NavigationPage *page);
void navigation_page_destroy(NavigationSession *session);
bool navigation_retire_failed_document_refresh(NavigationSession *session,
    ScriptRuntime *runtime);
bool navigation_frame_parent_realm_live(const NavigationSession *session,
    const ScriptRuntime *parent_runtime, size_t parent_frame_slot_plus_one);
bool navigation_dispatch_frame_parent_event(NavigationSession *session,
    ScriptRuntime *parent_runtime, size_t parent_frame_slot_plus_one,
    lxb_dom_node_t *node, const char *event_type);
NavigationScriptMemoryVerdict navigation_judge_realm_memory(ScriptRuntime *runtime,
    size_t *refusals_assessed, uint8_t *kept_low, const char *where);
bool navigation_stop_script_realms_for_memory(NavigationSession *session,
    bool static_fallback);
NavigationScriptMemoryVerdict navigation_assess_script_memory(NavigationSession *session,
    const char *where);
void navigation_accept_response_cookies(BrowserSession *browser_session,
    const TilefinchRequestContext *request_context, const FetchResult *fetch,
    const char *fallback_url);
bool navigation_is_stylesheet_link(lxb_dom_node_t *node);
bool navigation_is_style_preload(lxb_dom_node_t *node);
bool navigation_document_resource_base(PocDocument *document,
    const char *document_url, char output[ NAVIGATION_URL_LIMIT]);
void navigation_adopt_stylesheet_events(const PocDocument *document,
    const char *base_url, NavigationStylesheetEventRecord *records,
    size_t *count);
bool navigation_dispatch_stylesheet_events(NavigationSession *session,
    const char *base_url);
void navigation_collect_document_stack_source_context_into(PocDocument *document,
    const char *stack, char *output, size_t output_size);
void navigation_collect_stack_source_context_into(NavigationFrame *frame,
    const char *stack, char *output, size_t output_size);
void navigation_collect_stack_source_context(NavigationFrame *frame,
    const char *stack);
bool navigation_stack_function_name(const char *stack, char *output,
    size_t output_size);
bool navigation_stack_generated_function_name(const char *stack, char *output,
    size_t output_size);
bool navigation_stack_generated_location(const char *stack,
    unsigned long *line, unsigned long *column);

/* navigation/navigation_frames.c */
bool navigation_deliver_frame_messages(NavigationSession *session);
NavigationScriptMemoryVerdict navigation_stop_exhausted_frame_realm(NavigationSession *session,
    NavigationFrame *frame);
bool navigation_stop_exhausted_frame_realms(NavigationSession *session);
bool navigation_load_frames(NavigationSession *session,
    const char *parent_url);
bool navigation_refresh_frame_presentation_or_defer(
    NavigationSession *session, NavigationFrame *frame);
bool navigation_progress_frames(NavigationSession *session);
void navigation_follow_frame(NavigationSession *session,
                             NavigationFrame *frame);

/* navigation/declarative_refresh.inc */
void navigation_refresh_adopt_header(NavigationSession *session,
    const char *document_url);
void navigation_refresh_supersede(NavigationSession *session);
void navigation_hand_history_replace(NavigationSession *session);
bool navigation_take_history_replace(NavigationSession *session,
    uint64_t generation, const char *url, bool record_history);

/* navigation/navigation_history.c */
bool navigation_history_push(NavigationSession *session, const char *url,
    const char *title, uint64_t document_id);
bool navigation_history_replace_current(NavigationSession *session,
    const char *url, const char *title, uint64_t document_id);

/* navigation/diagnostics.inc */
bool navigation_page_capability_trace_setup(NavigationSession *session);
void navigation_page_capability_trace_report(NavigationSession *session);

/* navigation/navigation_document_stream.c */
void navigation_stream_adopt_stylesheet_event_baseline(NavigationDocumentStream *stream);
bool navigation_token_contains(const char *value, size_t length,
                                      const char *wanted);
size_t navigation_stream_release_held_preload(NavigationDocumentStream *stream,
    NavigationPreload *preload);
void navigation_stream_hand_preloads_to_realm(NavigationSession *session,
    NavigationDocumentStream *stream, ScriptRuntime *runtime,
    FetchScheduler *scheduler);
void navigation_stream_confirm_stylesheet_preload(NavigationDocumentStream *stream,
    lxb_dom_node_t *node);
void navigation_stream_scan_style_preloads(NavigationDocumentStream *stream,
    const unsigned char *data, size_t length);
bool navigation_scan_document_referrer_policy(const PocDocument *document,
    char policy[128]);
unsigned navigation_page_zoom(const NavigationSession *session);
bool navigation_resolve_page_viewport(const NavigationSession *session,
    const PocDocument *document, int device_width, int device_height,
    unsigned zoom_percent, ViewportContext *viewport);
bool navigation_stream_scan_metadata(NavigationDocumentStream *stream);
size_t navigation_stream_active_style_preloads(const NavigationDocumentStream *stream);
bool navigation_stream_has_active_style_speculation(const NavigationDocumentStream *stream);
void navigation_stream_progress_preloads(NavigationDocumentStream *stream,
    unsigned wait_ms);
bool navigation_stream_poll_style_preloads(NavigationDocumentStream *stream);
void navigation_stream_settle_style_preloads(NavigationDocumentStream *stream);
void navigation_stream_settle_script_preload(NavigationDocumentStream *stream,
    const char *reference, uint64_t parser_deadline_us);
void navigation_stream_settle_preloads(NavigationDocumentStream *stream);
void navigation_stream_launch_preloads(NavigationDocumentStream *stream);

/* navigation/navigation_style.c */
void navigation_stream_release_blocking_stylesheet(NavigationDocumentStream *stream);
uint64_t navigation_stylesheet_fingerprint_field(uint64_t hash,
    const char *marker, const char *value, size_t length, bool present);
void navigation_stylesheet_walk_begin(NavigationStylesheetWalk *walk,
    const PocDocument *document);
NavigationStylesheetWalkStep navigation_stylesheet_walk_next(NavigationStylesheetWalk *walk,
    NavigationStylesheetSource *source);
uint64_t navigation_stylesheet_style_hash(uint64_t hash, lxb_dom_node_t *node);
bool navigation_stream_collect_stylesheet_inputs(NavigationDocumentStream *stream,
    const PocDocument *document, NavigationStylesheetInput **inputs,
    size_t *count, bool *overflow);
void navigation_stream_replace_stylesheet_inputs(NavigationDocumentStream *stream,
    NavigationStylesheetInput *inputs, size_t count, bool overflow);
uint64_t navigation_stylesheet_user_css_hash(const NavigationSession *session);
bool navigation_stream_continue_stylesheet_suffix_with_resources(NavigationDocumentStream *stream,
    PocDocument *document, uint64_t fingerprint, bool require_inline,
    FetchScheduler *scheduler_override,
    StylesheetDocumentResources *resources_override);
bool navigation_stream_stylesheet_fingerprint(NavigationDocumentStream *stream,
    const PocDocument *document, uint64_t *fingerprint);
bool navigation_stream_stylesheet_head_key(NavigationDocumentStream *stream,
    const PocDocument *document, uint64_t *key, size_t *head_count,
    size_t *body_count, bool *body_inline);
bool navigation_stream_try_continue_stylesheet(NavigationDocumentStream *stream,
    PocDocument *document, uint64_t fingerprint);
bool navigation_stream_build_blocking_stylesheet_with_timeout(NavigationDocumentStream *stream,
    PocDocument *document, uint64_t fingerprint, long timeout_ms);
bool navigation_stream_ensure_blocking_stylesheet(void *opaque);
bool navigation_stream_flush_cssom_layout(void *opaque);

/* navigation/stream_runtime.inc */
void navigation_stream_destroy_staging(NavigationDocumentStream *stream);
void navigation_stream_release(NavigationDocumentStream *stream);
void navigation_stream_shed_optional_work(NavigationDocumentStream *stream,
    const char *reason, bool shed_resources);
bool navigation_stream_prepare_runtime(NavigationDocumentStream *stream,
    bool create_runtime);

/* navigation/parser_script_checkpoint.inc */
bool navigation_test_parser_checkpoint_fault_armed(void);
void navigation_stream_mark_parser_refusal(
    NavigationDocumentStream *stream, NavigationParserRefusalReason reason);
NavigationParserCheckpointOutcome navigation_stream_metadata_checkpoint(NavigationDocumentStream *stream);

/* navigation/style_prepare.inc */
bool navigation_stream_style_prepare_for_preview(NavigationDocumentStream *stream);
void navigation_stream_style_prepare_gate(NavigationDocumentStream *stream,
    const unsigned char *data, size_t *length, size_t staged_length,
    uint64_t deadline_us);

/* navigation/navigation_commit.c */
/* The task boundary check (see navigation_judge_realm_memory). Only the
   page's realm is judged here; a child frame's realm is judged on its own
   (navigation_stop_exhausted_frame_realm). */
bool navigation_restore_server_body_if_degraded(
    NavigationSession *session, const DocumentBodySnapshot *snapshot);
bool navigation_preview_has_unresolved_visible_visuals(const LayoutDocument *preview,
    int viewport_height);
bool navigation_preview_has_visible_content(const LayoutDocument *preview,
    int viewport_width, int viewport_height);
bool navigation_preview_has_slots_above_text(const LayoutDocument *preview,
    int viewport_width, int viewport_height);
void navigation_collect_visible_image_priority(const LayoutDocument *preview,
    int viewport_height, ImagePriorityTarget *targets, size_t capacity,
    size_t *count);
bool navigation_attribute_equals(lxb_dom_node_t *node, const char *name,
    const char *value);
size_t navigation_progressive_preview_estimate_nodes(size_t nodes);
/* navigation_commit.c: the top-level static-page scan (executable
   script, frame elements, on* handlers, javascript: hrefs). */
bool navigation_document_has_author_runtime_content(
    const PocDocument *document);
bool navigation_finish_authoritative_layout(NavigationSession *session,
    const char *url, NavigationDocumentStream *streaming,
    const NavigationPage *previous_page, bool progressive_preview_candidate,
    const FontSet *fonts, const ImageResources *images);
bool navigation_build_reader_band(NavigationSession *session,
    LayoutDocument *layout, const FontSet *fonts, const ImageResources *images,
    int ordinary, int available, bool *truncated, int *prefetch_start);
const char *navigation_prepare_publication(
    NavigationSession *owner, NavigationSession *candidate,
    const NavigationCandidateHooks *hooks, uint64_t generation,
    const char *url, bool record, bool replace);
void navigation_retire_replaced_page(NavigationSession *owner, NavigationPage *page);
void navigation_mark_committed(NavigationSession *session);
bool navigation_commit_document(NavigationSession *session,
    uint64_t generation, const char *url, PocDocument *document,
    int viewport_width, const FontSet *fonts, const ImageResources *images,
    bool record_history, NavigationDocumentStream *streaming,
    FetchSchedulerDomain *shared_fetch_domain, bool allow_runtime,
    bool defer_authoritative_layout, LayoutBuildJob **deferred_layout_job,
    bool *deferred_preview_candidate);

/* navigation/progressive_preview.inc */
void navigation_stream_drop_previews(
    NavigationDocumentStream *stream);
const ImageResources *navigation_stream_preview_images(const NavigationDocumentStream *stream);
NavigationRetainedPreview *navigation_stream_live_preview(
    NavigationDocumentStream *stream);
bool navigation_retained_preview_resolve_images(NavigationRetainedPreview *preview,
    const ImageResources *images);
void navigation_stream_try_pre_eof_preview(
    NavigationDocumentStream *stream);

/* navigation/navigation_history.c */
bool navigation_test_consume_static_fallback_layout_refusal(void);
bool navigation_test_consume_same_document_relayout_refusal(void);
void navigation_attach_history(NavigationSession *session);
unsigned navigation_restored_target(void *opaque, int delta, ScriptHistoryTarget *target);
void navigation_clamp_scroll_to_layout(NavigationSession *session);
/* The same, after the content in view moved by `shift` (scroll anchoring). */
void navigation_shift_scroll_to_layout(NavigationSession *session, int shift);

/* navigation/navigation_mutations.c */
bool navigation_selector_mentions_attribute(const Stylesheet *sheet,
    const char *attribute);
bool navigation_head_scripts_are_nonvisual(const NavigationPage *page,
    bool relational, lxb_dom_node_t *changed);
void navigation_retire_subtree(void *opaque, const lxb_dom_node_t *root);
void navigation_retire_visual_batch_targets(Budget *budget,
                                            NavigationPage *page,
                                            const lxb_dom_node_t *root);
void navigation_clear_visual_batch_targets(Budget *budget,
                                           NavigationPage *page);
/* A queued batch was dropped unloaded: the next look finds it again. */
void navigation_look_again(NavigationPage *page);
void navigation_bind_frame_images_moved(NavigationFrame *frame);
void navigation_bind_node_retirement(NavigationSession *session);
void navigation_stream_bind_node_retirement(
    NavigationDocumentStream *stream);
bool navigation_mutation_is_transient(const ScriptMutationJournal *mutations,
    size_t index);
bool navigation_mutations_are_semantic_only(const NavigationSession *session,
    const ScriptMutationJournal *mutations);
bool navigation_focus_geometry_unchanged(
    NavigationSession *session, const ScriptMutationJournal *mutations);
bool navigation_mutations_are_paint_only_focus(NavigationSession *session,
    const ScriptMutationJournal *mutations, bool *border_paint, bool *local);

/* navigation/style_sources.inc */
const char *navigation_page_document_url(NavigationSession *session);
/* Load and error events of stylesheet links and style preloads that
   settled outside a full rebuild (the parser's preloads, a link the style
   append lane loaded), dispatched after the relayout committed so their
   handlers' DOM changes journal for the next one. A full rebuild dispatches
   its own between loading the sheets and laying out. */
bool navigation_settle_style_preloads(
    NavigationSession *session, lxb_dom_node_t *const *nodes, size_t count);
void navigation_pause_image_preloads(NavigationPage *page);
typedef enum {
    STYLE_APPEND_REFUSED,  /* original sheet remains usable */
    STYLE_APPEND_APPLIED,
    STYLE_APPEND_PARTIAL   /* rebuild before reusing any style */
} NavigationStyleAppend;
NavigationStyleAppend navigation_try_append_style_sources(
    NavigationSession *session,
    const ScriptMutationJournal *mutations, bool images_rebuilt,
    bool *images_unaccounted, bool *images_affected,
    NavigationStyleImageScope *image_scope,
    bool for_read);
/* Post-script style: rebuild the sheet if scripts changed what it was
   compiled from, and drop reused styles the script mutations reached. */
bool navigation_commit_try_append_style_sources(
    NavigationSession *session, const ScriptMutationJournal *mutations);
void navigation_style_image_scope_merge(NavigationStyleImageScope *scope,
    bool whole_document, lxb_dom_node_t *const *hosts, size_t host_count);
bool navigation_settle_read_sheets(void *opaque);
/* For a document whose source fingerprint is the one the page sheet was
   built from: whether the sheet holds the elements that are in the document.
   The fingerprint does not tell a <style> from its copy, so one that took
   the place of another is noted in its stead. */
bool navigation_style_sources_held(NavigationSession *session);
bool navigation_rescope_unchanged_sources(NavigationSession *session);

/* navigation/layout_reuse.inc */
void navigation_prepare_layout_reuse(
    NavigationSession *session, ScriptMutationJournal *mutations,
    bool full_rebuild, const bool *local_focus);
void navigation_settle_transient_reuse(NavigationSession *session,
    ScriptMutationJournal *mutations);
void navigation_evict_layout_reuse_under_pressure(
    NavigationSession *session);

/* navigation/navigation_relayout.c */
TILEFINCH_OUT_OF_LINE bool navigation_hold_image_changes(NavigationSession *session,
    unsigned elapsed_ms);
bool navigation_sweep_stylesheet_events(NavigationSession *session);
bool navigation_relayout_preview_eligible(const NavigationSession *session);
void navigation_queue_discovered_visuals(NavigationSession *session);
bool navigation_layout_provisional(const NavigationSession *session);
bool navigation_journal_inserted(void *context,
                                        const lxb_dom_node_t *node);
NavigationHiddenRefusal navigation_hidden_record_refusal(NavigationSession *session,
    const ScriptMutationJournal *mutations, const ScriptMutationRecord *record,
    bool *head_checked);
bool navigation_relayout_static_fallback(NavigationSession *session);
const DrawCommand *navigation_scroll_text_anchor(const LayoutDocument *layout,
    int scroll_y, int *viewport_offset);
int navigation_scroll_for_text_anchor(const LayoutDocument *layout,
    const DrawCommand *anchor, int viewport_offset, int fallback);

/* navigation/geometry_proof.inc */
void navigation_prepare_geometry_proof(
    NavigationSession *session, ScriptMutationJournal *mutations,
    bool *geometry_unchanged);

/* navigation/navigation_background.c */
size_t navigation_web_font_reserve(const NavigationSession *session);
/* Whether the page still loads something its load event waits for: images
   far below the reader and frames without room do not count. */
bool navigation_load_event_waits(const NavigationSession *session);
/* Laid-out entries far from the reader give way, as for a viewport look
   (navigation_background.c). */
void navigation_evict_far_images(
    NavigationSession *session, int64_t band_top, int64_t band_bottom,
    size_t slots);

static inline uint64_t navigation_now_us(void)
{
    return tilefinch_platform_monotonic_time_us();
}

/* Attributes of resource elements the fingerprint covers. */
static const char *const resource_fingerprint_attributes[] = {
    "rel", "href", "xlink:href", "src", "srcset",
    "data-src", "data-srcset", "media", "type", "sizes",
    "poster"
};

static inline bool url_origin(const char *url, char *output, size_t capacity)
{
    return tilefinch_url_origin(url, output, capacity);
}

static inline lxb_dom_node_t *navigation_next_document_node(lxb_dom_node_t *root,
                                                     lxb_dom_node_t *node)
{
    if (node->first_child != NULL) return node->first_child;
    while (node != root && node->next == NULL) node = node->parent;
    return node == root ? NULL : node->next;
}
static inline uint64_t navigation_elapsed_us(uint64_t started, uint64_t finished)
{
    return finished >= started ? finished - started : 0;
}

/* Inline SVGs have no network latency, but rasterizing them still consumes
   the same bounded image table and decoded-byte budget as external images.
   Seed a few early document icons before eager raster fallback so compact
   responsive navigation cannot disappear behind large hero artwork. The
   priority loader resolves the real ancestor style chain and harmlessly
   skips desktop/hidden variants. */
static inline bool navigation_svg_has_renderable_content(lxb_dom_node_t *svg)
{
    /* Symbols and definitions draw only through <use>, so a sprite sheet
       does not take one of the bounded early-icon slots. */
    return image_inline_svg_draws_content(svg, 64u, NULL);
}
static inline bool navigation_node_connected(const lxb_dom_node_t *node)
{
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent) {
        if (at->type == LXB_DOM_NODE_TYPE_DOCUMENT) return true;
    }
    return false;
}

#endif /* TILEFINCH_NAVIGATION_INTERNAL_H */
