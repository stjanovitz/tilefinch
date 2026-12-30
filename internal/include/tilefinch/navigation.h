#ifndef TILEFINCH_NAVIGATION_H
#define TILEFINCH_NAVIGATION_H

#include "tilefinch/runtime_types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/bot_wall.h"
#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/reader_mode.h"
#include "tilefinch/fetch.h"
#include "tilefinch/font.h"
#include "tilefinch/layout.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/resources.h"
#include "tilefinch/style.h"

#define NAVIGATION_URL_LIMIT 2048
/* Largest url-encoded form body a navigation may send. */
#define NAVIGATION_FORM_BODY_LIMIT (64u * 1024u)
/* A Refresh header value: room for a URL-limit URL plus its delay and
   "; url=". A longer value is ignored (no refresh), as a meta whose URL
   does not fit is. */
#define NAVIGATION_REFRESH_HEADER_LIMIT (NAVIGATION_URL_LIMIT + 64)
#define NAVIGATION_TITLE_LIMIT 256
/* Child documents a page may hold. Each is allocated when it starts, and past
   the first few the page Budget admits it (navigation_frame_room); this
   stop only bounds runaway pages and the nesting walks. */
#define NAVIGATION_FRAME_LIMIT 32
/* Frames that start without asking the Budget first. */
#define NAVIGATION_FRAME_UNASKED 4
/* Page memory a further frame must find free: a realm, its document and
   snapshot, and room for the page to go on. */
#define NAVIGATION_FRAME_ADMISSION_BYTES (5u * 1024u * 1024u)
/* Frames on their way at once past the first few; the rest of the page's
   transfers keep their slots. */
#define NAVIGATION_FRAMES_COMING_LIMIT 8
/* A Cloudflare managed challenge runs an obfuscated bytecode interpreter
   whose working set is far above an ordinary page's. Measured against the
   live service on 2026-09-21 with packed numeric arrays in the engine: the
   challenge frame is clean at 8 MiB and above, refuses allocations up to
   9 MiB, stops refusing at 10 MiB, and at the ordinary 7 MiB limit fails
   inside its own interpreter with a TypeError that is really an allocation
   refusal. With this limit the frame ran clean with no refusals in every
   live run. How much the whole page then needs depends on the challenge the
   service happens to issue: 24.1 MB in some runs, which fits the PSP's 24 MiB
   page ceiling, and 28.3 MB in others, which does not. The Budget still
   decides; this limit only stops the frame from failing when the page has
   the memory.

   So a child frame which is part of a managed challenge gets this
   script-heap limit instead of the configured one, when the configured one is
   lower. It is a limit, not a reservation: every byte is still admitted by
   the page Budget, and an ordinary page never sees it. */
#define NAVIGATION_MANAGED_CHALLENGE_JS_HEAP_BYTES (10u * 1024u * 1024u)
/* Frame elements one document's discovery looks at. */
#define NAVIGATION_FRAME_DISCOVERY_LIMIT 256
/* A single message task may enqueue replies while an earlier burst is still
   pending.  Keep enough fixed metadata for one 16-message inbound burst plus
   a bounded reply burst; payload bytes remain separately Budget-charged. */
#define NAVIGATION_MESSAGE_LIMIT 32
#define NAVIGATION_STYLESHEET_EVENT_LIMIT 128
#define NAVIGATION_BLOCKING_SCRIPT_SAMPLE_LIMIT 24
/* Resource, frame, and asynchronous page-runtime scheduler views share this
   cap. The independent top-level NavigationLoad transport adds at most one
   transient slot while a document is being fetched. */
#define NAVIGATION_PAGE_FETCH_SLOT_LIMIT 16

/* Shadow hosts a read-time sheet change can name for its image pass
   (NAVIGATION_STYLE_IMAGE_HOST_LIMIT). */
#define NAVIGATION_READ_SHEET_HOST_LIMIT 64u

typedef struct {
    uint64_t total_us;
    uint64_t max_us;
    size_t slices;
    size_t work_units;
    size_t max_work_units;
    size_t cooperative_yields;
    size_t restarts;
    size_t discarded_stale;
} NavigationSliceStats;

typedef enum {
    NAVIGATION_SLICE_NETWORK = 0,
    NAVIGATION_SLICE_PARSER,
    NAVIGATION_SLICE_SCRIPT,
    NAVIGATION_SLICE_STYLE,
    NAVIGATION_SLICE_RESOURCE,
    NAVIGATION_SLICE_LAYOUT,
    NAVIGATION_SLICE_PAINT,
    NAVIGATION_SLICE_RUNTIME,
    NAVIGATION_SLICE_TEARDOWN,
    NAVIGATION_SLICE_COUNT
} NavigationSlicePhase;

typedef struct NavigationFramePresentation NavigationFramePresentation;

typedef struct {
    PocDocument document;
    ImageResources images;
    ScriptRuntime *runtime;
    /* The iframe element and its handle belong to this immediate parent
       realm.  Zero parent_frame_slot_plus_one denotes the top-level page;
       otherwise the value names another entry in the fixed frame table.
       Runtime identity is retained explicitly because node handles are only
       unique within one realm. */
    ScriptRuntime *parent_runtime;
    size_t parent_frame_slot_plus_one;
    /* This frame's index in NavigationPage.frames. */
    size_t slot;
    NavigationFramePresentation *presentation;
    /* The response ledger of the document's external stylesheets, made
       when it first links one, so a snapshot refresh does not fetch them
       again; it goes with the presentation. */
    StylesheetDocumentResources *stylesheet_resources;
    ScriptResult script_result;
    lxb_dom_node_t *element;
    long parent_handle;
    char parent_url[NAVIGATION_URL_LIMIT];
    char url[NAVIGATION_URL_LIMIT];
    /* The origin of the container's src as resolved when the frame was
       created (empty when it has none): Permissions Policy's 'src', which
       a redirect or a later navigation of the child does not move. */
    char src_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char referrer_policy[128];
    long http_status;
    char server[64];
    char cf_ray[64];
    char capability_trace[2048];
    char reject_source_context[3072];
    char callback_error_source_context[3072];
    uint64_t fetch_request_id;
    /* Stable across redirects and Critical-CH retries: this is the time
       origin of the child browsing context, not merely its final hop. */
    uint64_t fetch_started_us;
    uint32_t sandbox_flags;
    uint64_t lifecycle_generation;
    /* What the frame loads from when it is not a plain GET of `url`: a
       document in memory, or a POST. Owned until its document commits. */
    ScriptFrameNavigation *request;
    bool fetch_pending;
    bool client_hint_retried;
    bool loaded;
    /* True when committed from a remote HTTP(S) response rather than an
       engine-generated local document (offline library, error page, or
       site adapter view). */
    bool network_document;
    bool retired;
    /* The document came from the page, not from a server: `url` then only
       gives its origin and base, and the parent's policy applies to it. */
    bool local;
    bool mute_load;
    /* content_generation + 1 and node_count of this frame's document when
       nested-frame discovery last walked it; a zero generation means never
       walked. Node count catches parser-appended frames, which do not
       bump the script-mutation generation. */
    uint64_t discovery_generation;
    size_t discovery_node_count;
    bool opaque_origin;
    bool presentation_dirty;
    /* The realm ran out of memory and was stopped on its own
       (navigation_stop_exhausted_frame_realm): the document stays and is
       drawn without scripts, as a top-level page whose realm was retired.
       realm_refusals_seen is the realm's allocation-refusal count when it
       was last assessed, realm_memory_kept_low the assessments that kept
       it with little room (as NavigationPage's script_memory_kept_low). */
    bool realm_memory_stopped;
    /* A big script waits for the page's answer. With no earlier scripts the
       realm/document are discarded and loaded again from heavy_response;
       otherwise the live realm/document resume in place, skipping scripts
       already completed. The bools stay together and the rest is 8 bytes,
       so the optional field below still lands in the PSP tail padding. */
    bool heavy_held;
    size_t heavy_held_bytes;
    FetchResult *heavy_response;
    size_t realm_refusals_seen;
    /* After the word above, with the optional field below, in the PSP tail
       padding: the bool run above stays four bytes. */
    uint8_t realm_memory_kept_low;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    /* frame_lite lazy_realm (include/tilefinch/frame_lite.h): committed
       with scripts allowed but no realm, because nothing in the document
       can run script or take a press. Its snapshot is drawn without one. */
    bool lite_realm_skipped;
#endif
} NavigationFrame;

/* An attempted source belongs to the element, not to its loaded document.
   It survives a failed request but not removal or an explicit source edit. */
typedef struct {
    ScriptRuntime *owner;
    long handle;
    enum {
        FRAME_SOURCE_ATTEMPTED,
        FRAME_SOURCE_CHANGED,
        FRAME_SOURCE_WAITING_FOR_SLOT
    } state;
    /* A script's navigation, not the attributes, gave the document. */
    bool scripted;
    /* The owner keeps the element for the frame's sake until it has left
       the document. */
    bool pinned;
    /* The refused navigation of an element that waits for a slot. */
    ScriptFrameNavigation *request;
} NavigationFrameSource;

typedef struct {
    ScriptRuntime *source;
    uint64_t sequence;
    uint64_t source_generation;
    uint64_t target_generation;
    long source_frame_handle;
    long target_frame_handle;
    char source_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char *json;
    char *target_origin;
    /* Private key bytes trail the terminating NUL in the JSON allocation. */
    size_t key_offset;
    size_t key_length;
} NavigationMessage;

typedef struct {
    /* Match a named control and its authored kind, not just its old position. */
    uint64_t identity;
    uint16_t control_index;
    /* The value's length, or a tag: NAVIGATION_HISTORY_CONTROL_OPTIONS on
       bounded option-selectedness (the length is under the mask), or
       exactly NAVIGATION_HISTORY_CONTROL_DISCLOSURES for the one record of
       disclosure open states: bit n of value is DOM disclosure ordinal n,
       and control_index is how many were recorded. Neither record contains
       a DOM pointer. A text value's length may carry
       NAVIGATION_HISTORY_CONTROL_USER: the user, not only a page script,
       edited it, so restoring it restores a draft. */
    uint16_t value_length;
    char value[128];
} NavigationHistoryControl;

#define NAVIGATION_HISTORY_CONTROL_OPTIONS 0x8000u
#define NAVIGATION_HISTORY_CONTROL_DISCLOSURES 0x4000u
#define NAVIGATION_HISTORY_CONTROL_USER 0x2000u
#define NAVIGATION_HISTORY_CONTROL_CHOICE 0x1000u
#define NAVIGATION_HISTORY_CONTROL_LENGTH_MASK 0x7fffu

#define NAVIGATION_HISTORY_CONTROL_LIMIT 8u

/* last_error after a failed layout construction; its details are in
   NavigationSession.last_layout_failure: the LayoutPerformance.failed_phase,
   whether it was cancelled, and the Budget's refusals during it and its use
   and limit at the time. */
#define NAVIGATION_LAYOUT_FAILED_ERROR "layout construction failed"
/* last_error when a runtime update was refused for memory and the page had
   to be retired: its layout or style could not be rebuilt even with the
   page's scripts stopped. */
#define NAVIGATION_PAGE_OUT_OF_MEMORY_ERROR "page ran out of memory"
typedef struct {
    unsigned phase;
    bool cancelled;
    size_t refusals;
    size_t current;
    size_t limit;
} NavigationLayoutFailure;

/* A view is a value, never a DOM pointer or a form draft. The ordinal is
   semantic (not an inline fragment index). Only RAM keeps the identity
   and Basic hints. Keep the existing flat C field names on public records
   as aliases of the same storage (C11 common initial sequence). */
#define TILEFINCH_PAGE_VIEW_FIELDS \
    uint64_t focus_identity;       \
    size_t focus_index;            \
    int scroll_y;                  \
    int focus_kind;                \
    bool basic_view;               \
    bool basic_focus_visible;      \
    bool feed_view;                \
    uint16_t feed_start
typedef struct { TILEFINCH_PAGE_VIEW_FIELDS; } PageViewState;

/* While detached, the landing keeps only its scroll. The saved focus,
   presentation and private controls still belong to the original owner. */
static inline PageViewState navigation_owner_view(
    PageViewState view, bool detached, int detached_scroll_y)
{
    if (detached) view.scroll_y = detached_scroll_y;
    return view;
}

typedef struct {
    char *url;
    char *title;
    /* RAM-only lineage. A history reload can change the effective location
       without changing the request URL saved for future traversals. */
    uint64_t history_document_id;
    uint32_t script_history_position;
    /* history.scrollRestoration was "manual" when a reload of this entry
       began: the new document starts at the top. */
    bool scroll_manual;
    char *effective_url;
    /* history.state of an entry whose realm is gone (ScriptHistoryTarget). */
    char *script_state;
    /* A redirect can temporarily separate the one saved view (including
       a private draft) from the last effective document. While detached,
       NULL means the request URL; an alias reuses its existing allocation. */
    char *detached_view_url;
    int detached_scroll_y;
    bool view_detached;
    union { PageViewState view; struct { TILEFINCH_PAGE_VIEW_FIELDS; }; };
    NavigationHistoryControl controls[NAVIGATION_HISTORY_CONTROL_LIMIT];
    size_t control_count;
} NavigationEntry;

static inline const char *navigation_entry_effective_url(const NavigationEntry *entry)
{
    return entry == NULL ? NULL : entry->effective_url != NULL
        ? entry->effective_url : entry->url;
}
static inline const char *navigation_entry_view_url(const NavigationEntry *entry)
{
    if (entry == NULL || !entry->view_detached) return navigation_entry_effective_url(entry);
    return entry->detached_view_url != NULL ? entry->detached_view_url : entry->url;
}

typedef struct {
    const char *url;
    const char *title;
    /* Optional RAM-only addresses. NULL aliases the request URL. */
    const char *effective_url;
    const char *detached_view_url;
    int detached_scroll_y;
    bool view_detached;
    union { PageViewState view; struct { TILEFINCH_PAGE_VIEW_FIELDS; }; };
    const NavigationHistoryControl *controls;
    size_t control_count;
} NavigationHistoryRecord;

static inline const char *navigation_record_view_url(const NavigationHistoryRecord *record)
{
    const char *owner = record->view_detached
        ? record->detached_view_url : record->effective_url;
    return owner != NULL ? owner : record->url;
}

/* Consecutive refresh navigations (meta refresh or the Refresh header) that
   may run with no user input between them. The next one that comes due is
   stopped and the page stays as it is: a page refreshing itself every
   second must not reload the PSP forever. Any button press, and any
   navigation the user starts, resets the run. */
#define NAVIGATION_REFRESH_CHAIN_LIMIT 5u

typedef enum {
    /* The document has not declared a refresh (yet). */
    NAVIGATION_REFRESH_NONE = 0,
    /* Declared; the timer runs from the document's load. */
    NAVIGATION_REFRESH_PENDING,
    /* Came due while the frontend defers page navigations: waiting for
       navigation_take_refresh_navigation. */
    NAVIGATION_REFRESH_DUE,
    NAVIGATION_REFRESH_FOLLOWED,
    /* Another navigation began, or the user took control of the page. */
    NAVIGATION_REFRESH_CANCELLED,
    /* NAVIGATION_REFRESH_CHAIN_LIMIT reached. */
    NAVIGATION_REFRESH_STOPPED,
    /* A same-URL reload came due after the user had pressed a button on
       this page: it is not followed; the frontend offers it instead. */
    NAVIGATION_REFRESH_OFFERED,
    /* The target is a URL this browser never navigates to from a page
       refresh (javascript:, data:, file:, about:, any non-HTTP(S) URL). */
    NAVIGATION_REFRESH_REFUSED
} NavigationRefreshState;

/* The committed document's declarative refresh: the HTML Standard's
   "will declaratively refresh" flag plus the one timer it allows. Page
   state, so it is created and destroyed with the document. */
typedef struct {
    NavigationRefreshState state;
    /* The committed document and any Refresh header were examined. This
       happens on the first runtime advance after commit, which is after the
       document's load event; it is when the timer starts. */
    bool examined;
    /* Included in NavigationRefreshStats.declared/refused. */
    bool counted;
    bool from_header;
    /* The target is the document's own URL (an auto-reload). */
    bool reload;
    /* A stopped refresh not yet reported to the frontend. */
    bool stop_notice;
    /* An offered reload not yet reported to the frontend. */
    bool offer_notice;
    /* The user has acted (navigation_note_user_input) since this document
       committed: a same-URL reload is then offered, not followed. */
    bool user_touched;
    uint32_t delay_seconds;
    uint64_t elapsed_ms;
    char url[NAVIGATION_URL_LIMIT];
} NavigationRefresh;

typedef struct {
    /* Refresh navigations since the last user input or user navigation. */
    size_t chain;
    /* The rest are counted only in builds with tracing or the validation
       log (tests and the host lab read them). */
    size_t declared;
    size_t followed;
    size_t cancelled;
    size_t stopped;
    size_t refused;
    size_t offered;
} NavigationRefreshStats;

typedef struct {
    lxb_dom_node_t *element;
    uint64_t resolved_url_hash;
    /* Preloading bytes and attaching them as a stylesheet are separate
       resource completions, even for the same element and URL. */
    bool preload;
    /* Its error was a lost connection's; a retry may still load it. */
    bool retryable;
} NavigationStylesheetEventRecord;

typedef enum {
    NAVIGATION_SCRIPT_STOP_NONE,
    NAVIGATION_SCRIPT_STOP_MEMORY,
    NAVIGATION_SCRIPT_STOP_BROWSER,      /* "Stop scripts", heavy-page prompt */
    NAVIGATION_SCRIPT_STOP_MEDIA_ROOM,
    NAVIGATION_SCRIPT_STOP_INCUMBENT,    /* Freed for the next page's load */
    NAVIGATION_SCRIPT_STOP_NOT_CREATED,  /* Never admitted at commit */
    NAVIGATION_SCRIPT_STOP_OTHER
} NavigationScriptStopReason;

typedef struct {
    uint8_t reason;
    uint8_t refused_reason;
    uint32_t after_commit_ms;
    uint32_t heap_limit_kib;
    uint32_t heap_used_kib;
    uint32_t heap_refusals;
    uint32_t refused_kib;
    uint32_t budget_free_kib;
} NavigationScriptStop;

typedef struct {
    lxb_dom_node_t *node; /* on a page without scripts */
    long handle;          /* weak, on a page with them */
    unsigned count;
} NavigationPointerMark;

typedef struct {
    PocDocument document;
    ReaderDocumentAnalysis reader_analysis;
    /* Native provenance for the one connected extracted presentation root.
       The generation-tagged handle, rather than an author-controlled marker,
       lets controller sinks distinguish Basic controls from the live raw
       realm. A raw pointer is used only when no runtime can mutate the DOM. */
    lxb_dom_node_t *reader_root;
    long reader_root_handle;
    ReaderPageKind reader_root_kind;
    Stylesheet stylesheet;
    StylesheetDocumentResources stylesheet_resources;
    ExternalStylesheetStats external_stylesheets;
    ExternalFontStats external_fonts;
    ExternalFontLoader external_font_loader;
    bool web_font_pressure_fallback;
    bool web_font_fallback_attempted;
    uint8_t resource_cursor; /* Next class to try when several are ready. */
    ImageResources images;
    LayoutDocument layout;
    LayoutReuseCache *layout_reuse;
    /* The innermost elements marked for :hover and :active, and how many
       elements carry each marker (navigation_set_pointer_state). */
    NavigationPointerMark pointer_marks[2];
    struct LinkedVideoPreviewJob *linked_video_preview;
    lxb_dom_node_t *linked_video_preview_nodes[2];
    long linked_video_preview_handles[2];
    uint8_t linked_video_preview_attempts;
    uint64_t linked_video_preview_scan_generation;
    uint64_t linked_video_preview_scan_content;
    size_t linked_video_preview_scan_cursor;
    int linked_video_preview_scan_scroll_y;
    bool linked_video_preview_scan_valid;
    char referrer_policy[128];
    char resource_base_url[NAVIGATION_URL_LIMIT];
    /* Full document URL of the committed page, retained so a
       resource-driven style rebuild can re-request external CSS, images,
       and fonts without depending on a history entry being present. */
    char document_url[NAVIGATION_URL_LIMIT];
    /* A paginated feed owns one response, never a list of old documents. */
    unsigned char *feed_xml;
    size_t feed_length;
    uint16_t feed_start, feed_next;
    uint64_t history_document_id;
    /* Session-local owner for work on this concrete DOM. Request generation
       advances even on cancellation; history IDs can be restored on reload. */
    uint64_t instance_id;
    /* Successful same-document URL changes do not replace the DOM. */
    uint32_t url_revision;
    /* Live same-document positions outside the full history window. */
    struct NavigationPosition *earlier, *later;
    ScriptRuntime *runtime;
    ScriptResult script_result;
    /* Current-document fact. Session script counters are diagnostic totals
       and can outlive a page; frontend recovery must never consult them. */
    bool script_degradation_observed;
    /* Current-page memory admission/retirement failure. Header links do not
       prove an application initialized after this measured refusal. */
    bool script_memory_limited;
    /* One idle retry if retirement could not replace an empty display list. */
    bool static_layout_retry_pending;
    /* script_result.host_compile_memory_refusals when the page first
       committed with a layout. A later refusal (a dynamic script, an ad
       SDK) came after the content was built and cannot have kept it from
       the page; see navigation_page_late_compile_memory_refusals. */
    size_t script_compile_memory_refusals_at_commit;
    /* Why this document lost its realm, with the memory picture at that
       moment. First cause wins. Numbers only: it feeds a shareable report. */
    NavigationScriptStop script_stop;
    /* The realm's allocation refusals (its heap limit's and the page
       Budget's) when navigation_assess_script_memory last judged it: a
       task boundary assesses the realm only after a new refusal. */
    size_t script_memory_refusals_assessed;
    /* The page's realm ran out of memory and took the server-rendered body
       down with it; the body was restored from the memory-rescue copy and
       the realm retired (navigation_page_memory_rescued). */
    bool script_memory_rescued;
    /* Assessments that kept the realm with under twice the stop headroom
       left; the third such stops it (docs/engineering/SCRIPT_MEMORY.md,
       "Exhaustion"). */
    uint8_t script_memory_kept_low;
    FetchSchedulerDomain *fetch_domain;
    FetchScheduler *resource_scheduler;
    /* Optional visual resources continue only from owner idle ticks. The
       legacy full-document continuation is stateless; simple static pages
       additionally retain a bounded viewport-ordered document-image queue.
       Streaming mutable pages use that queue for ordinary img elements,
       with weak handles and source-generation checks across author turns.
       Its one active, at-most-two-target job is externally pumped. */
    bool image_continuation_pending;
    bool visual_image_publication_pending;
    bool web_font_publication_pending;
    bool relayout_dom_unchanged;
    uint8_t visual_image_publication_age;
    uint64_t web_font_publication_started_us;
    /* Display retargeting (images_retarget_display_step) runs from owner
       idle ticks once image loading is done, until a step finds nothing to
       change for the committed layout identified here. */
    struct {
        const void *commands;
        size_t count;
        size_t images;
        size_t relayouts;
        size_t loads;
        /* The reader's scroll position (and the layout's scroll_travel,
           how far its scroll containers had moved) the settled step
           judged, and whether the table held a large vector raster (or one
           released for distance) whose state depends on them: moving half
           a viewport from there, page and containers together, runs the
           step again. */
        int reader_top;
        uint32_t scroll_travel;
        bool distance_candidates;
        bool settled;
        uint8_t retries;
    } image_retarget;
    /* Where navigation_prepare_near_vector_images last looked, so presses
       that barely move do not scan the display list again. */
    struct {
        int top;
        uint32_t scroll_travel;
        size_t generation;
        size_t images;
        bool valid;
    } vector_input_look;
    ImagePriorityTarget *deferred_image_targets;
    size_t deferred_image_count;
    size_t deferred_image_cursor;
    uint64_t deferred_image_sheet_generation;
    ImagePriorityLoadJob *deferred_image_job;
    uint8_t deferred_image_batch_count;
    uint8_t deferred_image_publication_age;
    int deferred_image_rank_scroll_y;
    bool deferred_image_rank_valid;
    size_t deferred_image_eligible_end;
    /* The page realm was retired while the queue held its weak node handles:
       the queue's next turn takes the plan again from the document
       (navigation_replan_retired_document_images). */
    bool deferred_images_replan;
    /* Once an admission bound has refused an image, images in and around the
       viewport are found again from the laid-out page after each adopted
       layout and each half-viewport scrolled, and the entries farthest from
       the reader make way for them (navigation_admit_viewport_images). */
    bool viewport_images_pending;
    /* The reader moved: a queue from an earlier position is out of date. */
    bool viewport_images_moved;
    /* The same search for a page with bounds to spare, since a whole-document
       walk no longer follows each change: once after a change that could
       reveal an image (ScriptMutationJournal.image_reveal_possible), and once
       the page has had one, each half viewport scrolled, for what that change
       revealed further away. */
    bool image_reveal_armed;
    bool image_reveal_look;
    /* The <noscript> image fallback (navigation_noscript_images_advance):
       page time since the load and since the reader last moved, whether a
       look may take fallbacks now, and a look owed for them (and for
       nothing else). */
    uint32_t noscript_settle_ms;
    uint32_t noscript_still_ms;
    int noscript_scroll_y;
    bool noscript_ready;
    bool noscript_look;
    bool noscript_look_only;
    bool deferred_images_from_viewport;
    int viewport_images_scroll_y;
    /* What the last look saw when every image it found was already waiting
       in the resting queue. A look from the same layout, position, table and
       queue finds the same again, so it is not repeated
       (navigation_viewport_look_repeats). */
    struct {
        bool valid;
        int scroll_y;
        int css_height;
        size_t generation;
        size_t node_boxes;
        size_t images;
        size_t attempted;
        size_t loaded;
        size_t evictions;
        const void *queue;
        size_t queue_count;
        size_t queue_cursor;
    } viewport_look_witness;
    bool loaded;
    /* True when committed from a remote HTTP(S) response rather than an
       engine-generated local document (offline library, error page, or
       site adapter view). */
    bool network_document;
    /* Monotonic successful-commit boundary. Recovery settle windows begin
       here rather than at request start, so a slow fetch cannot consume the
       page's opportunity to reveal itself after first presentation. */
    uint64_t committed_us;
    /* Budget-owned, each at a fixed address for as long as the page lives:
       realms keep pointers to a frame's document and images. */
    NavigationFrame *frames[NAVIGATION_FRAME_LIMIT];
    size_t frame_count;
    /* document.content_generation + 1 and node_count when top-level frame
       discovery last walked the page; a zero generation means never
       walked. Node count catches parser-appended frames. */
    uint64_t frame_discovery_generation;
    size_t frame_discovery_node_count;
    NavigationFrameSource *frame_sources;
    size_t frame_source_capacity;
    NavigationStylesheetEventRecord stylesheet_events[
        NAVIGATION_STYLESHEET_EVENT_LIMIT];
    size_t stylesheet_event_count;
    /* A dispatch pass found no link or style preload awaiting its load or
       error event. Until then relayouts that rebuild no stylesheet still
       look for one: a parser-discovered preload settles before the page
       realm can observe it, and its event must not wait for an unrelated
       full rebuild. */
    bool stylesheet_events_swept;
    NavigationMessage messages[NAVIGATION_MESSAGE_LIMIT];
    size_t message_count;
    uint64_t compiled_stylesheet_fingerprint;
    uint64_t compiled_stylesheet_resource_signature;
    uint64_t compiled_stylesheet_build_generation;
    bool compiled_stylesheet_cacheable;
    /* The sheet's <head> part can serve a later document whose <head>
       sources have this key (navigation_stream_stylesheet_head_key):
       recorded with the fingerprint. body_sources: the document also has
       style sources outside <head>. */
    bool compiled_stylesheet_head_valid;
    bool compiled_stylesheet_head_body_sources;
    uint64_t compiled_stylesheet_head_key;
    /* An in-place relayout of a large page adopted only the screens around
       the scroll position (layout.content_limit_y); idle work completes it
       with navigation_complete_layout. */
    bool layout_provisional;
    /* The native, script-free Basic sheet owns the current presentation. */
    bool basic_presentation;
    /* If an idle extension prepared extra readable screens, schedule the
       next extension from its original target, not from the end of the
       reserve. Zero for ordinary builds; never a scroll or hit-test limit. */
    int layout_prefetch_start;
    /* Build cost of the last complete layout, which predicts the next. */
    uint64_t layout_complete_us;
    /* The last complete layout's size, which predicts the complete build a
       bounded focus layout owes (a truncated one holds a few screens). */
    size_t layout_complete_commands;
    size_t layout_complete_node_boxes;
    /* Consecutive refused completion builds, and when idle work may try
       again: the wait doubles from half a second to sixteen, since memory
       pressure passes (tiles and images are reclaimable). */
    uint8_t layout_completion_failures;
    uint64_t layout_completion_retry_us;
    /* The last jump into this provisional layout (navigation_note_layout_
       jump): its target, and the scroll and box y it left. */
    lxb_dom_node_t *layout_jump_node;
    int layout_jump_scroll_y;
    int layout_jump_box_y;
    /* A bounded focus relayout (navigation_relayout_plan) published a
       provisional layout on a page with a script realm: nonzero, it is the
       y above which that layout is proven to be the complete layout's own
       (its region); 0 otherwise. Script never reads it (js_rt_bridge_layout),
       and frontend input settles it first unless the input provably reads
       only the region (browser_engine_settle_bounded_layout). */
    int bounded_focus_region_end;
    /* The page stopped taking bounded focus relayouts: one failed its region
       check, or script completed them before idle work did (it read
       geometry right after each move, so bounding only added a build). */
    bool bounded_focus_refused;
    uint8_t bounded_focus_script_completions;
    /* This bounded layout's completion by script is counted already: the
       latch counts layouts script completed, not geometry reads. */
    bool bounded_focus_completion_counted;
    /* The complete build script's geometry read asked for over this
       bounded layout was refused (memory): later reads answer from its
       proven region (js_rt_bridge_proven_box) without building again,
       until the next publication. */
    bool bounded_focus_geometry_refused;
    /* Committed without the whole-document image walk: the first complete
       layout records its unresolved images, backgrounds and masks, which
       then load nearest-first through the deferred image queue. */
    bool visual_discovery_pending;
    /* Masks and backgrounds that discovery found: loaded together in the
       next idle pass and published with one (provisional) relayout. Stamped
       with the stylesheet build_generation that interned target->source so a
       rebuilt stylesheet can never cause a stale-pointer dereference. */
    ImagePriorityTarget *visual_batch_targets;
    size_t visual_batch_count;
    uint64_t visual_batch_sheet_generation;
    NavigationRefresh refresh;
    /* A stylesheet change a script read applied ahead of its relayout
       (navigation_settle_read_sheets): the relayout that consumes the
       journal owes the image pass that change asked for. `hosts` are the
       shadow hosts the new rules reach; a node retirement in between
       drops them for the whole document. `reparsed_bytes`: the <style>
       text reads parsed again since the last relayout. */
    struct {
        bool pending;
        bool images;
        bool whole_document;
        uint8_t host_count;
        uint32_t reparsed_bytes;
        lxb_dom_node_t *hosts[NAVIGATION_READ_SHEET_HOST_LIMIT];
    } read_sheet_settle;
} NavigationPage;

typedef struct NavigationSession NavigationSession;

/* Cross-document URL loads are transactional by default.  The explicit
   low-memory mode trades rollback after incumbent retirement for a lower
   peak: the response is downloaded first, the visible frame may be frozen by
   an owner hook, and only then is the incumbent page retired before parsing
   or starting a candidate runtime. */
typedef enum {
    NAVIGATION_REPLACEMENT_TRANSACTIONAL = 0,
    NAVIGATION_REPLACEMENT_LOW_MEMORY
} NavigationReplacementMode;

/* Both replacement hooks run at no-allocation boundaries.  freeze is called
   while the incumbent page is still valid and should only retain already
   provisioned visual state; it returns whether a frozen frame is available.
   outcome is called after all failed candidate staging has been released, or
   after a successful candidate has been published. */
typedef bool (*NavigationReplacementFreezeCallback)(
    void *opaque, const NavigationSession *incumbent);
typedef void (*NavigationReplacementOutcomeCallback)(
    void *opaque, const NavigationSession *session, bool success);

/* Optional owner hook for fallible state which must be staged against a
   candidate page before that page becomes observable.  prepare may allocate
   and must leave abort able to release any partial staging even when prepare
   returns false.  commit is called only after every remaining fallible commit
   step has succeeded and therefore must not allocate or fail. */
typedef bool (*NavigationCandidatePrepareCallback)(
    void *opaque, NavigationSession *candidate);
typedef void (*NavigationCandidateFinalizeCallback)(void *opaque);

/* Capture callbacks and their owner as one value. Graph restoration may
   replace layout; shell preparation may not replace its input graph. */
typedef struct {
    NavigationCandidatePrepareCallback prepare;
    NavigationCandidatePrepareCallback restore;
    NavigationCandidateFinalizeCallback abort;
    NavigationCandidateFinalizeCallback commit;
    void *opaque;
} NavigationCandidateHooks;

/* Optional best-effort presentation before commit/history/UI setup. The
   layout may be a bounded top-of-document preview; it is owned by navigation
   and valid only during the callback. Returning false does not fail
   navigation. If a presented candidate subsequently fails, the callback is
   invoked once with a NULL layout to roll back that provisional frame. */
typedef bool (*NavigationProgressivePaintCallback)(
    void *opaque, NavigationSession *candidate,
    const LayoutDocument *layout);

/* Optional owner hook after deferred document images become available but
   before navigation transactionally rebuilds layout. The hook may install
   bounded same-document aliases; allocation refusal remains a soft resource
   omission and must leave the committed display list valid. */
typedef void (*NavigationDeferredImageReadyCallback)(
    void *opaque, NavigationSession *session);

/* The loader appended resources and moved its table. Rebind borrowed visual
   clones before input can interrupt publication; the old table is not live.
   `remap` is NULL for that growth. Otherwise the table stayed at
   `previous_base` and lost entries, renumbered as images_evict_farthest says. */
typedef void (*NavigationImageTableMovedCallback)(
    void *opaque, NavigationSession *session, uintptr_t previous_base,
    size_t previous_count, const uint8_t *remap);

/* Owner-only boundaries, never allocator callbacks. Only a refused
   navigation reservation can also trim the incumbent script runtime. */
typedef void (*NavigationReclaimOptionalCallback)(void *opaque, bool for_navigation);

typedef struct {
    size_t ordinal;
    size_t node_count;
    size_t source_bytes;
    size_t dom_mutations;
    uint64_t total_us;
    uint64_t metadata_us;
    uint64_t runtime_startup_us;
    uint64_t stylesheet_us;
    uint64_t mutation_checkpoint_us;
    uint64_t stylesheet_fingerprint_us;
    uint64_t process_us;
    uint64_t compile_us;
    uint64_t host_callback_us;
    /* Remaining loader/evaluation boundary after compilation. For an
       external script this can also include bounded fetch and admission. */
    uint64_t execute_us;
    bool external;
    bool succeeded;
} NavigationBlockingScriptSample;

typedef struct {
    uint64_t network_us;
    uint64_t parse_us;
    uint64_t parser_feed_us;
    uint64_t parser_callback_us;
    uint64_t parser_metadata_us;
    uint64_t parser_runtime_startup_us;
    uint64_t parser_stylesheet_us;
    uint64_t parser_mutation_checkpoint_us;
    uint64_t parser_script_us;
    uint64_t parser_script_compile_us;
    uint64_t parser_script_execute_us;
    uint64_t parser_script_rescan_us;
    size_t parser_script_mutations;
    /* Cumulative parser-stage circuit telemetry. Admission is measured only
       at synchronous parser-blocking boundaries. Once the circuit opens, the
       document's realm is retired as a unit, so its deferred, async, and
       later dynamic work cannot resume against the preserved server tree. */
    uint64_t parser_script_stage_us;
    size_t parser_script_stage_work;
    size_t parser_script_stage_skipped;
    size_t parser_script_stage_breakers;
    /* Breakers opened by consecutive failures that say the realm is in
       trouble (out of memory, watchdog interrupt, compile admission
       refusal, engine failure). */
    size_t parser_script_stage_failure_breakers;
    size_t parser_script_stage_time_breakers;
    size_t parser_script_stage_work_breakers;
    /* Scripts run while the document streamed, up to its last
       parser-blocking script, that failed at their own exception
       (ExternalScriptMetrics.author_exceptions): reported to the window
       error event, and not counted by the failure breaker. */
    size_t parser_script_author_exceptions;
    NavigationBlockingScriptSample blocking_script_samples[
        NAVIGATION_BLOCKING_SCRIPT_SAMPLE_LIMIT];
    size_t blocking_script_sample_count;
    size_t blocking_script_samples_dropped;
    uint64_t parser_eof_metadata_us;
    uint64_t parser_eof_preload_us;
    uint64_t parser_finish_us;
    uint64_t script_us;
    uint64_t style_us;
    uint64_t resource_us;
    uint64_t stylesheet_resource_us;
    /* Stylesheet load/error event dispatch (inside stylesheet_resource_us
       where it runs in the resource phase): the whole pass, and the page's
       handlers alone. */
    uint64_t stylesheet_event_us;
    uint64_t stylesheet_event_handler_us;
    size_t stylesheet_event_dispatches;
    uint64_t image_resource_us;
    uint64_t font_resource_us;
    uint64_t resource_fingerprint_us;
    uint64_t layout_us;
    uint64_t final_layout_us;
    uint64_t relayout_us;
    uint64_t runtime_us;
    /* Phases of navigation_advance_runtime, wall time: the page realm's
       script_runtime_advance call, the child-frame pass (of which the
       frames' own script_runtime_advance calls), cross-frame message
       delivery, and the rest after the page call. */
    uint64_t advance_page_script_us;
    uint64_t advance_frames_us;
    uint64_t advance_frame_script_us;
    uint64_t advance_messages_us;
    /* Between the page call and the frame pass (dynamic frame loading and
       progress), and the relayout the page requested (whole call). */
    uint64_t advance_frame_setup_us;
    uint64_t advance_relayout_us;
    size_t fast_relayouts;
    size_t full_relayouts;
    size_t provisional_relayouts;
    size_t provisional_extensions;
    size_t provisional_completions;
    size_t provisional_cancellations;
    /* Readers of one node's box (a fragment, a Find match) that laid a
       provisional page out only through it; those that still had to
       complete it; and completions that found the box moved from where
       the jump read it (navigation_settle_layout_jump). */
    size_t layout_through_builds;
    size_t layout_through_fallbacks;
    size_t layout_jump_corrections;
    /* Focus-only relayouts that took the bounded (viewport plus two
       screens) build, those whose region check failed and fell back to
       the complete build, provisional layouts script completed before idle
       work did, and those frontend input completed first. */
    size_t bounded_focus_relayouts;
    size_t bounded_focus_fallbacks;
    size_t bounded_focus_script_completions;
    size_t bounded_focus_input_settles;
    size_t resource_fingerprint_scans;
    size_t blocking_stylesheet_builds;
    /* Stylesheets prepared across parser pumps before a parser-blocking
       script's end tag (navigation/style_prepare.inc): preparations
       completed and abandoned, the pumps they took, their longest step,
       and their total time. */
    size_t blocking_stylesheet_prepared;
    size_t blocking_stylesheet_prepare_abandoned;
    size_t blocking_stylesheet_prepare_pumps;
    uint64_t blocking_stylesheet_prepare_max_step_us;
    uint64_t blocking_stylesheet_prepare_us;
    size_t blocking_stylesheet_reuses;
    size_t blocking_stylesheet_adoptions;
    size_t blocking_stylesheet_final_reuses;
    size_t compiled_stylesheet_cache_hits;
    size_t compiled_stylesheet_cache_misses;
    size_t compiled_stylesheet_cache_stores;
    size_t compiled_stylesheet_cache_evictions;
    size_t compiled_stylesheet_cache_retained_bytes;
    size_t compiled_stylesheet_cache_unmarked_skips;
    size_t compiled_stylesheet_cache_generation_skips;
    size_t compiled_stylesheet_cache_size_skips;
    size_t compiled_stylesheet_cache_pressure_skips;
    uint64_t compiled_stylesheet_cache_last_stored_signature;
    uint64_t compiled_stylesheet_cache_last_observed_signature;
    uint64_t compiled_stylesheet_cache_last_stored_fingerprint;
    uint64_t compiled_stylesheet_cache_last_observed_fingerprint;
    /* A later document took the cached sheet's <head> part. Refusals: the
       head key matched but the sheet could not be cut back to it. */
    size_t compiled_stylesheet_cache_head_hits;
    size_t compiled_stylesheet_cache_head_refusals;
    size_t blocking_stylesheet_continuations;
    /* Commit adopted the preview's sheet by appending body <style>s. */
    size_t blocking_stylesheet_commit_continuations;
    size_t blocking_stylesheet_continuation_fallbacks;
    /* Continuations refused because the layout viewport moved after the
       streaming sheet was compiled; the sheet is rebuilt at the new width. */
    size_t blocking_stylesheet_viewport_rebuilds;
    size_t blocking_stylesheet_continuation_rules;
    size_t blocking_stylesheet_continuation_prefix_inputs;
    size_t blocking_stylesheet_continuation_suffix_inputs;
    size_t blocking_stylesheet_continuation_rules_before;
    uint64_t blocking_stylesheet_continuation_us;
    uint64_t blocking_stylesheet_continuation_discovery_us;
    uint64_t blocking_stylesheet_continuation_context_us;
    uint64_t blocking_stylesheet_continuation_append_us;
    uint64_t blocking_stylesheet_fingerprint_us;
    size_t mutation_fast_relayouts;
    size_t mutation_layout_pressure_retries;
    size_t mutation_layout_pressure_recoveries;
    /* Mutation relayouts that still did not fit after the pressure retry
       and were laid out again with the page's realms stopped for memory. */
    size_t mutation_layout_script_retirements;
    size_t mutation_resource_rebuilds;
    /* Inserted <style> elements appended to the page sheet in place instead
       of rebuilding it, and attempts that had to fall back. */
    size_t mutation_style_appends;
    size_t mutation_style_append_fallbacks;
    /* Of those appends, the ones a script read made ahead of its relayout
       so the read saw the new rules. */
    size_t mutation_style_read_appends;
    /* Image discovery after an in-place style change that walked only the
       subtrees of the shadow hosts whose adopted sheets changed (and the
       journal's own roots) instead of the whole document. */
    size_t style_append_scoped_image_scans;
    /* Relayouts that re-derived the image table alone, keeping the sheet,
       its external CSS, stylesheet events and web fonts (image-only
       resource changes, or ones the journal could not itemize). */
    size_t mutation_image_rebuilds;
    /* Tracked images removed for images around the reader. */
    size_t viewport_image_evictions;
    /* Times the laid-out page was searched for images around the reader. */
    size_t viewport_image_looks;
    /* Style append time: the document walk and fingerprint that prove it,
       loading/parsing the new sources, the order bookkeeping around them,
       the layout reuse note, and the image-discovery rule check. */
    uint64_t style_append_walk_us;
    uint64_t style_append_load_us;
    uint64_t style_append_track_us;
    uint64_t style_append_note_us;
    uint64_t style_append_discovery_us;
    size_t mutation_image_resource_scans;
    size_t mutation_conservative_scans;
    size_t mutation_journal_overflows;
    size_t semantic_relayout_skips;
    /* Journals whose every change stayed inside content that renders
       nothing (display:none), proven unable to restyle anything that
       renders: no relayout. */
    size_t hidden_relayout_skips;
    /* Journals that left the tree as it was (content inserted and removed
       again within the turn): no relayout. */
    size_t transient_relayout_skips;
    size_t focus_outline_relayout_skips;
    size_t focus_paint_relayout_skips;
    size_t layout_reuse_style_hits;
    size_t layout_reuse_style_misses;
    size_t layout_reuse_intrinsic_hits;
    size_t layout_reuse_intrinsic_misses;
    size_t layout_reuse_table_row_hits;
    size_t layout_reuse_table_row_misses;
    size_t layout_reuse_scoped_invalidations;
    size_t layout_reuse_full_resets;
    size_t layout_reuse_pressure_evictions;
    size_t layout_reuse_retained_bytes;
    size_t layout_reuse_matched_hits;
    size_t layout_reuse_matched_misses;
    size_t layout_reuse_matched_stores;
    size_t layout_reuse_matched_token_invalidations;
    size_t layout_reuse_matched_token_fallbacks;
    size_t layout_reuse_matched_token_dropped;
    /* Scoped :has() invalidation (LayoutReuseStats has_*): changes handled
       in scope, changes that fell back to a full reset, elements dropped,
       and keyed table scans. */
    size_t layout_reuse_has_scoped;
    size_t layout_reuse_has_fallbacks;
    size_t layout_reuse_has_dropped;
    size_t layout_reuse_has_scans;
    uint64_t response_headers_us;
    uint64_t first_body_byte_us;
    size_t stylesheet_preload_timeout_bytes;
    size_t stylesheet_preload_timeout_requests;
    size_t stylesheet_preload_timeout_responses;
    size_t stylesheet_preload_failure_stage;
    size_t stylesheet_preload_failure_bytes;
    long stylesheet_preload_failure_status;
    char stylesheet_preload_failure_error[96];
    size_t stylesheet_preload_completed_bytes;
    uint64_t stylesheet_preload_last_completed_us;
    uint64_t first_dom_us;
    uint64_t first_layout_us;
    uint64_t first_paint_us;
    uint64_t completion_us;
    size_t partial_layouts;
    size_t partial_paints;
    size_t progressive_paint_rollbacks;
    uint64_t progressive_layout_us;
    uint64_t progressive_paint_us;
    size_t progressive_layout_attempts;
    size_t progressive_layout_skips;
    size_t progressive_layout_failures;
    size_t progressive_layout_adoptions;
    size_t static_image_layout_adoptions;
    size_t progressive_visual_readiness_skips;
    size_t streaming_preview_checks;
    size_t streaming_preview_attempts;
    size_t streaming_preview_paints;
    size_t streaming_preview_pre_script_checks;
    size_t streaming_preview_pre_script_paints;
    size_t streaming_preview_visibility_checks;
    size_t streaming_preview_visibility_skips;
    size_t streaming_preview_visibility_nodes;
    size_t streaming_preview_style_mismatches;
    size_t streaming_preview_style_refresh_attempts;
    size_t streaming_preview_style_refreshes;
    size_t streaming_preview_style_refresh_failures;
    size_t streaming_preview_partial_stylesheet_paints;
    size_t streaming_preview_pressure_skips;
    size_t streaming_preview_visual_readiness_skips;
    size_t streaming_preview_empty_raster_skips;
    uint64_t streaming_preview_first_attempt_us;
    uint64_t streaming_preview_last_attempt_us;
    uint64_t streaming_preview_content_ready_us;
    size_t streaming_preview_source_bytes;
    size_t streaming_preview_node_count;
    uint64_t streaming_preview_layout_us;
    uint64_t streaming_preview_paint_us;
    uint64_t streaming_preview_frame_alloc_us;
    uint64_t streaming_preview_cache_init_us;
    uint64_t streaming_preview_raster_us;
    uint64_t streaming_preview_present_us;
    uint64_t streaming_preview_style_refresh_us;
    size_t progressive_preview_commands;
    size_t progressive_preview_node_boxes;
    size_t progressive_image_priority_nodes;
    size_t progressive_image_priority_loaded;
    size_t markup_image_priority_nodes;
    size_t stylesheet_pressure_fallbacks;
    size_t image_pressure_fallbacks;
    size_t background_image_batches;
    size_t background_image_rank_scans;
    size_t background_images_loaded;
    size_t background_image_relayouts;
    size_t background_image_failures;
    size_t background_font_slices;
    size_t background_fonts_loaded;
    size_t background_font_relayouts;
    size_t background_font_failures;
    int progressive_preview_y_limit;
    size_t progressive_decoded_image_builds;
    size_t progressive_scaled_image_builds;
    size_t staged_body_slides_avoided;
    size_t staged_body_slide_bytes_avoided;
    size_t staged_body_compactions;
    size_t staged_body_compaction_bytes;
    size_t optional_work_sheds;
    /* Parser-time author work is speculative: bounded metadata/style/runtime
       checkpoints may be refused while the authoritative server DOM keeps
       parsing to EOF. Keep the reasons separate from hard Lexbor and
       response-security failures so device diagnostics can distinguish a
       useful static fallback from a corrupt response. */
    size_t parser_checkpoint_soft_refusals;
    size_t parser_checkpoint_metadata_refusals;
    size_t parser_checkpoint_fingerprint_refusals;
    size_t parser_checkpoint_stylesheet_refusals;
    size_t parser_checkpoint_mutation_refusals;
    size_t parser_checkpoint_cssom_refusals;
    size_t parser_checkpoint_script_refusals;
    size_t zero_body_navigation_retries;
    size_t frame_message_soft_failures;
    uint64_t max_slice_us;
    size_t max_slice_work_units;
    NavigationSlicePhase max_slice_phase;
    NavigationSliceStats slices[NAVIGATION_SLICE_COUNT];
    size_t low_memory_replacements_started;
    size_t low_memory_replacements_succeeded;
    size_t low_memory_replacements_failed;
    size_t low_memory_transactional_fallbacks;
    size_t low_memory_last_released_bytes;
    size_t low_memory_peak_released_bytes;
    bool low_memory_last_rollback_available;
    bool low_memory_last_frozen_frame;
} NavigationPerformance;

/* The request already owns the destination string. Bind its one-shot
   metadata to the target without retaining a second URL. */
typedef enum {
    NAV_INTENT_ADDRESS, NAV_INTENT_LINK, NAV_INTENT_FORM,
    NAV_INTENT_SCRIPT, NAV_INTENT_REFRESH
} NavigationIntentSource;

typedef struct {
    char initiator_url[NAVIGATION_URL_LIMIT];
    uint64_t target_hash;
    int history_delta;
    uint8_t source; /* NavigationIntentSource */
    bool user_activated;
    bool replace_history;
    bool deferred;
} NavigationIntent;

/* C11 common initial sequence: keep the flat spelling for consumers
   and a named record for transfers. Both views share the same storage.
   Group order and padding are not part of the promotion contract. */
#define NAV_STATE_GROUP(name, ...) union { struct { __VA_ARGS__ }; struct { __VA_ARGS__ } name; }
#ifdef TILEFINCH_LIBRARY_BRIDGE
#define NAV_FIELD_LIBRARY_BRIDGE const struct BridgeLoad *pending_bridge;
#else
#define NAV_FIELD_LIBRARY_BRIDGE
#endif
#ifdef TILEFINCH_MULTITOUCH
#define NAV_FIELD_MULTITOUCH bool multitouch;
#else
#define NAV_FIELD_MULTITOUCH
#endif
#ifdef TILEFINCH_WINDOW_ACTIONS
#define NAV_FIELD_WINDOW_ACTIONS bool offer_new_windows;
#else
#define NAV_FIELD_WINDOW_ACTIONS
#endif

struct NavigationSession {
    NAV_STATE_GROUP(live,
    /* Live owner: staged loads borrow this policy and these handles. Never
       replace them on promotion; callbacks can update them while loading. */
    Budget *budget;
    /* The last form submission's body that did not fit the action's inline
       buffer; see ControllerAction.external_body. */
    char *form_submission_body;
    NavigationEntry *history;
    size_t history_capacity;
    size_t history_count;
    size_t history_index;
    size_t history_pruned;
    /* Survives page replacement: the loop guard and counters. */
    NavigationRefreshStats refresh;
    char *user_css;
    size_t user_css_length;
    NavigationCandidateHooks candidate_hooks;
    NavigationProgressivePaintCallback progressive_paint;
    void *progressive_paint_opaque;
    NavigationDeferredImageReadyCallback deferred_image_ready;
    void *deferred_image_ready_opaque;
    NavigationImageTableMovedCallback image_table_moved;
    void *image_table_moved_opaque;
    NavigationReclaimOptionalCallback reclaim_optional;
    void *reclaim_optional_opaque;
    NavigationReplacementMode replacement_mode;
    bool progressive_paint_preserves_incumbent;
    /* The next load replaces the incumbent page under the low-memory mode
       whatever replacement_mode says (consumed when that load begins). The
       embed hop sets it after retiring the incumbent's script realm, so the
       player page never has to fit beside the page it leaves. */
    bool replacement_low_memory_next;
    /* A live draft needs full transactional rollback, even if the next
       load otherwise requests destructive low-memory replacement. */
    bool replacement_preserve_incumbent;
    /* The next load is a page opened only to play its video (the embed
       hop): its parser-blocking JavaScript -- the player itself, often one
       inline bundle of a megabyte -- gets
       NAVIGATION_PARSER_SCRIPT_STAGE_PLAYER_MAX_US instead of the ordinary
       stage limit. Consumed when that load begins, which sets
       parser_script_stage_extended for the load's lifetime. */
    bool parser_script_stage_extended_next;
    NavigationReplacementFreezeCallback replacement_freeze;
    NavigationReplacementOutcomeCallback replacement_outcome;
    void *replacement_hook_opaque;
    /* The tab's browsing context name (window.name), kept across its
       top-level documents; see ScriptWindowName. */
    ScriptWindowName *window_name;
    uint64_t generation;
    bool cancelled;
    bool scripts_enabled;
    bool document_scripts_enabled;
    /* Immutable selection for runtimes created by the shared page/frame factory. */
    bool game_audio_internal_slots;
    bool external_resources_enabled;
    bool web_fonts_enabled;
    /* Prepare content-shape Reader markers on a completed candidate DOM
       before its first authoritative stylesheet/layout pass. */
    bool prepare_reader_candidates;
    /* Leave a top-level navigation requested by page script pending in the
       runtime instead of loading it inside navigation_advance_runtime; the
       frontend takes it and runs an ordinary cooperative navigation job. */
    bool defer_script_navigation;
    NAV_FIELD_LIBRARY_BRIDGE
    size_t js_memory_limit;
    unsigned js_timeout_ms;
    /* Physical height for new documents; direct clients default to 272. */
    int device_viewport_height;
    ScriptExecutionPolicy script_execution_policy;
    Canvas2DLimits canvas_2d;
    size_t maximum_detached_image_bytes;
    NAV_FIELD_MULTITOUCH
    NAV_FIELD_WINDOW_ACTIONS
    /* Optional declared layout viewport (the fidelity oracle's emulated
       CSS viewport).  When nonzero it overrides the document's
       meta-derived resolution; the device frame keeps its size. */
    int declared_css_width;
    int declared_css_height;
    /* The user's page zoom (viewport_apply_page_zoom) for pages resolved
       from here on; zero means 100. A declared viewport ignores it. */
    unsigned page_zoom_percent;
    size_t maximum_stylesheets;
    size_t maximum_stylesheet_bytes;
    size_t maximum_stylesheet_file_bytes;
    size_t maximum_font_attempts;
    size_t maximum_font_bytes;
    size_t maximum_font_file_bytes;
    size_t maximum_font_face_backend_bytes;
    long font_timeout_ms;
    size_t maximum_images;
    size_t maximum_image_bytes;
    size_t maximum_image_file_bytes;
    size_t maximum_decoded_image_bytes;
    long resource_timeout_ms;
    /* Deferred image batches are not published on pages whose layout
       needed more work units than this (0 = no limit). */
    size_t maximum_publication_work_units;
    BrowserSession *browser_session;
    size_t maximum_scripts;
    size_t maximum_script_bytes;
    size_t maximum_script_file_bytes;
    /* Heavy-page policy for realms this session creates (js_runtime.h):
       the resolver's answer for the realm's top-level URL when one is set,
       else heavy_script_policy. */
    ScriptHeavyPolicy heavy_script_policy;
    WebFontMode web_font_mode;
    ScriptHeavyPolicyResolver heavy_policy_resolver;
    void *heavy_policy_opaque;
    long script_timeout_ms;
    /* In-place relayouts whose last complete layout took at least this long
       publish the visible screens first (UINT64_MAX: never). */
    uint64_t relayout_preview_threshold_us;
    size_t loads_started;
    size_t loads_cancelled;
    FetchStreamOptions stream_delivery;
    unsigned progressive_preview_lookahead_percent;
    bool trace_frame_capabilities;
    bool trace_page_capabilities;
    bool diagnostic_frame_safari;
    /* Page realms normally let their heap and script-source totals follow
       memory pressure; tests of the fixed limits turn that off. */
    bool fixed_script_memory_limits;
    uint64_t navigation_started_us;
    );
    NAV_STATE_GROUP(resolved,
    /* The new document supplies its resolved
       state and load accounting, not the live owner's configuration. */
    ViewportContext viewport;
    const FontSet *fonts;
    const ImageResources *images;
    /* The most recent layout build stopped at a cooperate checkpoint rather
       than being refused. Owners of optional work (web fonts) retry such a
       build later instead of marking the work failed. */
    bool layout_build_cancelled;
    /* A provisional relayout is building its replacement beside the
       committed layout, which stays intact until the build ends: a frontend
       may page through it at the build's checkpoints. */
    bool committed_layout_servable;
    bool committed_scroll_reflection_pending;
    size_t loads_committed;
    size_t page_destroys;
    size_t incremental_relayouts;
    /* A relayout held for image source changes to gather (see
       navigation_hold_image_changes), and what the last one cost. */
    bool image_hold_active;
    uint32_t image_hold_clock_ms;
    uint64_t image_hold_started_us;
    uint64_t image_hold_relayout_us;
    uint64_t resource_fingerprint;
    /* resource_fingerprint's stylesheet/source-scope [0], image-element [1]
       and exact stylesheet-source (excluding adoption scopes) [2]
       parts (see navigation_note_committed_fingerprint): valid while
       `owner` still equals the committed fingerprint. `last` is the latest
       traversal. */
    uint64_t resource_fingerprint_parts[3];
    uint64_t resource_fingerprint_parts_owner;
    uint64_t resource_fingerprint_last;
    uint64_t resource_fingerprint_parts_last[3];
    bool resource_fingerprint_parts_valid;
    bool style_rebuild_required;
    bool presentation_pending;
    bool relayout_damage_valid;
    /* Exact fixed-layer equivalence proved for this focus-only generation. */
    size_t fixed_paint_relayout_generation;
    int relayout_damage_left;
    int relayout_damage_top;
    int relayout_damage_right;
    int relayout_damage_bottom;
    /* All damage published since the renderer last caught up, and whether
       any of it was more than a canvas paint. */
    int owed_damage[4];
    bool owed_layout_damage;
    /* Same-geometry canvas/fixed-image publication changes pixels, not layout. The
       browser engine uses this to invalidate mutable image derivatives and
       the affected tiles without cloning the display list. */
    bool canvas_paint_damage_pending;
    /* Canvases painted in a turn that also relaid out (left, top, right,
       bottom; empty unless right > left). Command comparison cannot see
       their new pixels, and the layout damage must not grow to cover them:
       a retained canvas overlay repaints everything inside that damage. */
    int painted_canvas_damage[4];
    /* A successful outline-only focus relayout gate already resolved the
       focused style. Preserve its compact paint result so the controller
       does not repeat the same bounded selector/style work before present. */
    lxb_dom_node_t *focus_outline_cache_node;
    uint64_t focus_outline_cache_stylesheet_generation;
    size_t focus_outline_cache_relayout_generation;
    uint32_t focus_outline_cache_color;
    int focus_outline_cache_offset;
    uint8_t focus_outline_cache_alpha;
    uint8_t focus_outline_cache_width;
    uint8_t focus_outline_cache_style;
    bool focus_outline_cache_valid;
    /* Paint-only focus changes mutate retained command colours in place.
       BrowserEngine mirrors those colours into a scaled visual clone before
       presenting and invalidates only this bounded damage union. */
    size_t focus_paint_generation;
    bool focus_paint_damage_valid;
    int focus_paint_damage_left;
    int focus_paint_damage_top;
    int focus_paint_damage_right;
    int focus_paint_damage_bottom;
    /* A ScriptVisitKind: of the next navigation to begin, and of the latest. */
    uint8_t next_visit, visit;
    uint8_t traversal_source_plus_one;
    bool parser_script_stage_extended;
    bool replacement_failure_overlay_active;
    NavigationIntent intent;
    char pending_response_referrer_policy[128];
    /* The final response's `Refresh` header for the document being
       committed, consumed by that commit (like the referrer policy). */
    char pending_refresh_header[NAVIGATION_REFRESH_HEADER_LIMIT];
    /* Only the attempt that took a replace intent can replace history. */
    uint64_t history_replace_generation;
    /* One-shot: the next committed document is local content (a document
       committed from the offline library), so its resource scheduler starts
       deferred like a native local entry's and prepares the transport only
       for a request it admits. Consumed by that commit's setup. */
    bool next_commit_local;
    /* One-shot: the next synchronous top-level commit is an installed
       offline app launched from the local library (eligible for bounded
       direct multiplayer on user activation). Consumed at commit entry. */
    bool next_commit_installed_app;
    /* Set only while the paint callback runs for a streaming preview that
       navigation keeps for scrolling (navigation_load_retained_preview).
       Any other painted layout is valid only during the callback. */
    bool progressive_paint_retains;
    /* The reader's scroll position in the pending document's preview.
       Streaming previews are laid out far enough to cover it, and a
       provisional commit lays out from the top through it. */
    int provisional_reader_y;
    char replacement_failure_message[256];
    );
    NAV_STATE_GROUP(owned,
    /* Start empty on staging: build the page in place and move the cache. */
    NavigationPage page;
    /* One exact compiled sheet retained in RAM between same-site
       navigations. It is deliberately outside BrowserSession's persistent
       HTTP cache and therefore can never reach the Memory Stick. */
    Stylesheet compiled_stylesheet_cache;
    ExternalStylesheetStats compiled_stylesheet_cache_external_stats;
    uint64_t compiled_stylesheet_cache_fingerprint;
    uint64_t compiled_stylesheet_cache_resource_signature;
    size_t compiled_stylesheet_cache_retained_bytes;
    bool compiled_stylesheet_cache_ready;
    /* The cached sheet's <head> part also serves a document whose <head>
       sources have this key (stylesheet_truncate_to_head on the take). */
    bool compiled_stylesheet_cache_head_valid;
    bool compiled_stylesheet_cache_head_body_sources;
    uint64_t compiled_stylesheet_cache_head_key;
    );
    NAV_STATE_GROUP(accounting,
    /* Load and script accounting: seed from the live session on staging. */
    NavigationPerformance performance;
    FetchStreamMetrics last_stream;
    size_t script_discovered;
    size_t script_attempted;
    size_t script_loaded;
    size_t script_failed;
    size_t script_skipped_cross_origin;
    size_t script_skipped_module;
    size_t script_skipped_nomodule;
    size_t script_skipped_quota;
    size_t script_skipped_pressure;
    size_t script_pressure_collections;
    size_t script_pressure_reclaimed_bytes;
    size_t script_pressure_capped_requests;
    size_t script_bytes;
    size_t script_cache_hits;
    size_t script_parser_blocking;
    size_t script_deferred;
    size_t script_asynchronous;
    size_t script_modules;
    size_t script_module_map_hits;
    size_t script_inline_data_fast_paths;
    size_t script_inline_data_fast_path_bytes;
    size_t script_inline_data_quota_exemptions;
    size_t preloads_discovered;
    size_t preloads_launched;
    size_t preloads_completed;
    size_t preloads_cache_hits;
    size_t preloads_failed;
    size_t preloads_deferred;
    /* Launch sweeps stopped because the scheduler byte pool no longer held
       the headroom reserved for authoritative fetches. The preloads stay
       queued, so this is not a terminal outcome like preloads_deferred. */
    size_t preloads_headroom_skipped;
    long last_http_status;
    long last_transport_code;
    long last_tls_verify_result;
    bool last_tls_verify_result_available;
    bool last_tls_verification_failed;
    bool last_transport_timed_out;
    /* The last load's redirect chain, as its transport left it. */
    FetchChainFacts last_chain;
    /* The document's body crossed the load's maximum_bytes. */
    bool last_response_limit_exceeded;
    /* The document's response headers arrived (last_http_status is set
       only when its transfer ends). */
    bool last_response_started;
    bool last_tls12_compatibility_retry;
    char last_tls_version[16];
    char last_tls_peer_issuer[TILEFINCH_TLS_PEER_ISSUER_LIMIT];
    size_t client_hint_retries;
    char last_cf_mitigated[32];
    char last_server[64];
    /* Bot-protection vendor the committed document's response headers
       identify (tilefinch_bot_wall_header_vendor), or empty. */
    char last_bot_wall_vendor[TILEFINCH_BOT_WALL_VENDOR_LIMIT];
    char last_error[512];
    /* Details of the failure when last_error is
       NAVIGATION_LAYOUT_FAILED_ERROR. Diagnostics only; never shown. */
    NavigationLayoutFailure last_layout_failure;
    char last_script_error_context[2048];
    char last_page_trace[2048];
    char previous_page_trace[2048];
    char last_frame_trace[2048];
    char last_frame_trace_url[NAVIGATION_URL_LIMIT];
    size_t frames_discovered;
    size_t frames_loaded;
    size_t frames_failed;
    /* Runtimes given NAVIGATION_MANAGED_CHALLENGE_JS_HEAP_BYTES. */
    size_t managed_challenge_heap_raises;
    /* One-shot heap floor for the next top-level realm (an installed app
       launched from the offline library); 0 when unarmed. Consumed by that
       realm, so any later document gets js_memory_limit again. */
    size_t next_top_level_js_heap;
    /* Counted only in builds with tracing or the validation log. */
    size_t installed_app_heap_raises;
    size_t frame_messages_posted;
    size_t frame_messages_delivered;
    size_t frame_messages_to_parent;
    size_t frame_messages_to_child;
    size_t frame_messages_dropped;
    /* Messages deferred because their target browsing context is still
       fetching. They remain ordered per target, but may no longer block a
       ready, unrelated context behind them in the shared bounded queue. */
    size_t frame_messages_deferred;
    size_t frame_message_max_deferred_run;
    size_t frames_detached;
    /* Child realms stopped at their memory limit with the page's own realm
       left running. */
    size_t frames_memory_stopped;
    uint64_t next_frame_message_sequence;
    uint64_t next_frame_lifecycle_generation;
    uint64_t last_frame_message_sequence;
    long last_frame_message_source;
    long last_frame_message_target;
    char last_frame_message_event[96];
    uint64_t last_frame_message_event_sequence;
    long last_frame_message_event_source;
    uint64_t last_frame_message_event_source_generation;
    char frame_message_event_log[512];
    /* Source-free causal snapshot taken when the most recent event-shaped
       frame message was queued. It survives child-frame teardown so a late
       challenge failure can still be attributed to the browser task and
       bounded async state that immediately preceded it. */
    uint64_t last_frame_message_enqueued_us;
    uint64_t last_frame_message_source_generation;
    uint64_t last_frame_message_target_generation;
    uint64_t last_frame_message_task_sequence;
    char last_frame_message_task_kind[97];
    size_t last_frame_message_pending_tasks;
    size_t last_frame_message_root_timers;
    size_t last_frame_message_root_network;
    size_t last_frame_message_root_workers;
    size_t last_frame_message_async_completed;
    size_t last_frame_message_async_rejected;
    size_t last_frame_message_async_cancelled;
    size_t last_frame_message_async_timed_out;
    size_t last_frame_message_xhr_responses;
    size_t last_frame_message_promise_rejections;
    size_t last_frame_message_callback_errors;
    size_t last_frame_message_watchdog_polls;
    bool last_frame_message_interrupted;
    char last_frame_reject_reason[128];
    );
};
#undef NAV_STATE_GROUP
#undef NAV_FIELD_LIBRARY_BRIDGE
#undef NAV_FIELD_MULTITOUCH
#undef NAV_FIELD_WINDOW_ACTIONS


/* A request may be superseded without replacing the visible document.
   Keep those clocks distinct; use the narrowest stamp a consumer needs. */
static inline bool navigation_attempt_current(const NavigationSession *session,
                                              uint64_t generation)
{
    return session->generation == generation && !session->cancelled;
}

static inline bool navigation_page_current(const NavigationSession *session,
                                          uint64_t owner)
{
    return owner != 0 && session->page.instance_id == owner;
}

static inline bool navigation_content_current(const NavigationSession *session,
                                             uint64_t owner, uint64_t revision)
{
    return navigation_page_current(session, owner)
        && session->page.document.content_generation == revision;
}

static inline bool navigation_layout_current(const NavigationSession *session,
                                            uint64_t owner, size_t revision)
{
    return navigation_page_current(session, owner)
        && session->incremental_relayouts == revision;
}

typedef struct NavigationLoad NavigationLoad;
typedef struct NavigationUserCssTransaction NavigationUserCssTransaction;

typedef enum {
    NAVIGATION_LOAD_PENDING = 0,
    NAVIGATION_LOAD_READY_TO_FINISH,
    NAVIGATION_LOAD_FINALIZING,
    NAVIGATION_LOAD_SUCCEEDED,
    NAVIGATION_LOAD_FAILED,
    NAVIGATION_LOAD_CANCELLED
} NavigationLoadStatus;

typedef struct {
    FetchPumpQuota fetch;
    /* Response callbacks only stage bytes. Parsing consumes at most this many
       staged bytes in one navigation pump. Zero selects 64 KiB. */
    size_t maximum_parser_body_bytes;
    /* Parser callbacks and dependency APIs may contain non-resumable native
       calls. This is an honest overrun threshold, not a false preemption
       claim. Zero selects 10 ms. */
    uint64_t maximum_parser_time_us;
    /* Final parse/style/layout remains transactional. These limits are
       measured honestly; an overrun is reported rather than exposing a
       half-committed page. Zero selects no advisory ceiling. */
    size_t maximum_finalize_work_units;
    uint64_t maximum_finalize_time_us;
} NavigationLoadQuota;

typedef struct {
    size_t pump_calls;
    size_t quota_yields;
    size_t completion_per_mille;
    size_t body_bytes;
    size_t body_callbacks;
    size_t peak_buffered_bytes;
    uint64_t total_pump_us;
    uint64_t maximum_pump_us;
    size_t staged_body_bytes;
    size_t maximum_staged_body_bytes;
    uint64_t parser_pump_us;
    uint64_t maximum_parser_pump_us;
    size_t parser_quota_yields;
    bool parser_time_quota_exceeded;
    uint64_t finalize_us;
    size_t finalize_work_units;
    size_t finalize_slices;
    size_t finalize_yields;
    size_t finalize_phase;
    bool finalize_quota_exceeded;
    FetchStreamMetrics stream;
    /* Monotonic count that moves whenever the load does anything useful:
       document bytes, finalize steps, and the candidate page's scripts
       evaluated and DOM mutations. A watchdog compares successive values
       to tell a slow, working load from a stuck one. */
    size_t progress_units;
    /* Monotonic count of the streaming parser's own work: document bytes
       it has consumed and scripts its realm has evaluated. Kept apart from
       progress_units so that each consumer adds it: a stall watchdog (a
       parse that runs long scripts or style rebuilds after the transport
       has delivered its bytes still moves) and in-frame pumping
       (frame_navigation_slice_units: a pump that parses part of a staged
       delivery made progress). */
    size_t parser_progress_units;
    /* The candidate page's scripts evaluated so far, in the parser's realm
       or the candidate page's (its runtime's telemetry; 0 without one). */
    size_t scripts_evaluated;
    /* The transport has delivered the whole response; the parser may
       still be working through it. */
    bool response_received;
} NavigationLoadMetrics;

bool navigation_init(NavigationSession *session, Budget *budget,
                     size_t history_capacity);
void navigation_enable_scripts(NavigationSession *session,
                               size_t js_memory_limit,
                               unsigned timeout_ms);
/* Retires only the current document's author realms. The configured policy
   remains in force for the next navigation. Main and child-frame realms are
   all retired even when no main realm exists. Native extracted-view
   provenance is frozen before the handle table is destroyed, so an exact
   connected Reader or Basic root remains usable without an author VM. */
void navigation_retire_current_page_scripts(NavigationSession *session);
void navigation_record_script_stop(NavigationSession *session,
                                   NavigationScriptStopReason reason);
/* Before following a replacement, release a large incumbent author realm.
   Its DOM and pixels remain the rollback page, without script. Call only
   after the author task has returned and its navigation was copied out. */
void navigation_retire_large_incumbent_realm(NavigationSession *session);
/* Applies to subsequently-created page and frame runtimes.  To avoid a
   partially-applied policy, changing it while a page runtime is live fails. */
bool navigation_set_script_execution_policy(
    NavigationSession *session, const ScriptExecutionPolicy *policy);
void navigation_attach_browser_session(NavigationSession *session,
                                       BrowserSession *browser_session);
bool navigation_set_web_font_mode(NavigationSession *session, WebFontMode mode);
/* Installs one complete prepare/abort/commit set, or clears it when all three
   callbacks are NULL. Partial hook sets are rejected. */
bool navigation_set_candidate_commit_hooks(
    NavigationSession *session, NavigationCandidatePrepareCallback prepare,
    NavigationCandidateFinalizeCallback abort,
    NavigationCandidateFinalizeCallback commit, void *opaque);
/* Installs or clears a best-effort first-viewport preview.  It is attempted
   only for streamed documents with deferred visual resources and sufficient
   measured budget headroom. */
bool navigation_set_progressive_paint_hook(
    NavigationSession *session, NavigationProgressivePaintCallback paint,
    void *opaque);
void navigation_set_deferred_image_ready_hook(
    NavigationSession *session,
    NavigationDeferredImageReadyCallback callback, void *opaque);
void navigation_set_image_table_moved_hook(
    NavigationSession *session, NavigationImageTableMovedCallback callback,
    void *opaque);
/* Bounded CSS-height lookahead used only by a transient streaming preview.
   Fifty preserves the subsystem default; BrowserEngine uses one additional
   viewport so a handheld can expose one provisional page-down snapshot. */
bool navigation_set_progressive_preview_lookahead(
    NavigationSession *session, unsigned percent);
/* Declares that the installed paint callback uses separate snapshot storage
   and cannot overwrite or retain pointers into the incumbent page. */
void navigation_set_progressive_paint_preserves_incumbent(
    NavigationSession *session, bool preserves);
/* This is never enabled implicitly. It affects only subsequent streamed
   cross-document URL loads which replace a live page. */
bool navigation_set_replacement_mode(
    NavigationSession *session, NavigationReplacementMode mode);
/* Installs or clears the complete optional visual freeze/outcome pair.
   Supplying only one callback is rejected. */
bool navigation_set_replacement_hooks(
    NavigationSession *session, NavigationReplacementFreezeCallback freeze,
    NavigationReplacementOutcomeCallback outcome, void *opaque);
void navigation_enable_document_scripts(
    NavigationSession *session, size_t maximum_scripts,
    size_t maximum_total_bytes, size_t maximum_file_bytes,
    long timeout_ms);
void navigation_enable_external_resources(
    NavigationSession *session, size_t maximum_stylesheets,
    size_t maximum_stylesheet_bytes, size_t maximum_stylesheet_file_bytes,
    size_t maximum_images, size_t maximum_image_bytes,
    size_t maximum_image_file_bytes, size_t maximum_decoded_image_bytes,
    long timeout_ms);
/* Page fonts are separately bounded and opt-in. This keeps the established
   external stylesheet/image API stable for embedders which do not need a
   downloadable-font backend. Failed or unsupported faces remain a normal CSS
   fallback rather than failing navigation. */
void navigation_enable_web_fonts(
    NavigationSession *session, size_t maximum_attempts,
    size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes,
    size_t maximum_face_backend_bytes, long timeout_ms);
bool navigation_set_user_css(NavigationSession *session, const char *css,
                             size_t length);
/* The page zoom for pages resolved from now on; the current page keeps its
   viewport until navigation_apply_presentation_begin. */
bool navigation_set_page_zoom(NavigationSession *session, unsigned percent);
void navigation_set_reader_candidate_mode(NavigationSession *session,
                                          bool enabled);
/* Rebuilds user presentation CSS into staged stylesheet/layout values and
   adopts them only after every fallible step succeeds. The explicit form
   retains the previous page presentation until its caller publishes a new
   render shell, allowing allocation-free rollback across that boundary.
   Finish or roll back one candidate before preparing another. */
NavigationUserCssTransaction *navigation_apply_user_css_begin(
    NavigationSession *session, const char *css, size_t length);
/* The same transaction, also applying page zoom: the page's viewport is
   resolved again from its metadata at `zoom_percent` (a
   viewport_page_zoom_steps value) and replaced when it differs. Commit and
   rollback are navigation_apply_user_css_commit/_rollback. */
NavigationUserCssTransaction *navigation_apply_presentation_begin(
    NavigationSession *session, const char *css, size_t length,
    unsigned zoom_percent);
NavigationUserCssTransaction *navigation_apply_basic_presentation_begin(
    NavigationSession *session, const char *css, size_t length,
    bool allow_preview, bool history_band);
/* True when the loaded page already has this user sheet and `zoom_percent`
   resolves to its current viewport (a desktop page at most zoom-out steps),
   so a change to that zoom needs only navigation_set_page_zoom. */
bool navigation_presentation_unchanged(const NavigationSession *session,
                                       const char *css, size_t length,
                                       unsigned zoom_percent);
void navigation_apply_user_css_commit(
    NavigationSession *session, NavigationUserCssTransaction *transaction);
bool navigation_apply_user_css_rollback(
    NavigationSession *session, NavigationUserCssTransaction *transaction);
/* Accept resource-bearing DOM installed by a trusted native transform (for
   example the bounded Reader clone). Author JavaScript must never call this:
   it deliberately advances the mutation fingerprint without fetching. */
bool navigation_accept_native_resource_fingerprint(
    NavigationSession *session);
/* A reversible native DOM edit with no pending author mutations. Accept
   the prepared layout only if its visual shell is ready. On refusal the
   caller undoes the edit; the previous layout remains installed. */
bool navigation_relayout_native_edit(NavigationSession *session,
    bool (*accept)(void *, const LayoutDocument *), void *opaque);
/* Keep the page's display lists on its image table when that grows
   elsewhere (ImageResources.items_moved). */
void navigation_bind_page_images_moved(NavigationSession *session);
void navigation_enable_frame_capability_trace(NavigationSession *session,
                                              bool enabled);
void navigation_enable_page_capability_trace(NavigationSession *session,
                                             bool enabled);
void navigation_enable_diagnostic_frame_safari(NavigationSession *session,
                                               bool enabled);
/* Keep page realms at their configured heap and script-source totals
   instead of growing them while the page Budget has room. */
void navigation_set_fixed_script_memory_limits(NavigationSession *session,
                                               bool fixed);
/* Give the next top-level realm at least `heap_limit` bytes of QuickJS
   heap (0 disarms). Carved from the same page Budget, never added to it. */
void navigation_arm_next_top_level_heap(NavigationSession *session,
                                        size_t heap_limit);
/* Mark the next committed document as local content (false disarms); see
   NavigationSession.next_commit_local. */
void navigation_arm_next_commit_local(NavigationSession *session, bool armed);
/* Mark the next synchronous top-level commit as an installed offline app
   (false disarms); see NavigationSession.next_commit_installed_app. */
void navigation_arm_next_commit_installed_app(NavigationSession *session,
                                              bool armed);
void navigation_set_stream_delivery(
    NavigationSession *session, size_t chunk_bytes, uint64_t irregular_seed,
    size_t irregular_max_chunk_bytes, size_t stall_every_chunks,
    size_t cancel_after_bytes, size_t truncate_after_bytes);
bool navigation_collect_frame_capability_trace(NavigationSession *session);
/* The page's own heavy-script state (script_runtime_heavy_state): the
   top-level realm's scripts only. Its frames' are navigation_heavy_frames. */
bool navigation_heavy_state(NavigationSession *session,
                            ScriptHeavyState *state);
/* The page's child frames' big scripts (script_runtime_heavy_frame_begin):
   those waiting for the page's frame answer (held loads included), those
   refused, and the address of the first frame with one waiting. False
   without a committed page; without a live top-level realm only the kept
   responses are counted. */

bool navigation_heavy_frames(NavigationSession *session,
                             NavigationHeavyFrames *frames);
/* Answers the page's own waiting scripts (the top-level realm); its
   frames keep their own question. False when nothing was waiting. */
bool navigation_answer_heavy(NavigationSession *session, bool run);
/* Answers the page's frames for this page load: every frame realm, frames
   whose load waits (they load again on the next turn) and frames created
   later; the page's own scripts keep their own question. False when
   nothing was waiting. */
bool navigation_answer_heavy_frames(NavigationSession *session, bool run);
bool navigation_collect_page_capability_trace(NavigationSession *session);
void navigation_note_intent(NavigationSession *session, const char *url,
    NavigationIntentSource source, bool activated, bool replace);
void navigation_clear_intent(NavigationSession *session);
bool navigation_intent_matches(const NavigationSession *session, const char *url);
uint64_t navigation_begin(NavigationSession *session);
void navigation_cancel(NavigationSession *session, uint64_t generation);
bool navigation_commit_html(NavigationSession *session, uint64_t generation,
                            const char *url, const char *html,
                            size_t html_length, int viewport_width,
                            const FontSet *fonts,
                            const ImageResources *images,
                            bool record_history);
/* Commits trusted, browser-authored markup without creating a JavaScript
   realm. Native site adapters use this for documents that cannot contain
   author script; ordinary direct HTML commits retain their existing runtime
   semantics. */
bool navigation_commit_static_html(
    NavigationSession *session, uint64_t generation,
    const char *url, const char *html, size_t html_length,
    int viewport_width, const FontSet *fonts,
    const ImageResources *images, bool record_history);
bool navigation_load_url(NavigationSession *session, uint64_t generation,
                         const char *url, size_t maximum_bytes,
                         long timeout_ms, int viewport_width,
                         const FontSet *fonts,
                         const ImageResources *images,
                         bool record_history);
bool navigation_load_request(NavigationSession *session,
                             uint64_t generation, const char *url,
                             const char *method, const char *body,
                             size_t body_length, const char *content_type,
                             size_t maximum_bytes, long timeout_ms,
                             int viewport_width, const FontSet *fonts,
                             const ImageResources *images,
                             bool record_history);
/* The same, for a caller that can open a site adapter's page. A chain that
   lands on an address a site adapter handles (such as a sign-in return)
   is not parsed: the load is dropped at that response's headers
   and the address to open instead (navigation_load_adapter_redirect) is
   copied to `adapter_redirect`, which is otherwise left empty. The call
   then returns false with nothing committed. */
bool navigation_load_request_handoff(
    NavigationSession *session, uint64_t generation, const char *url,
    const char *method, const char *body, size_t body_length,
    const char *content_type, size_t maximum_bytes, long timeout_ms,
    int viewport_width, const FontSet *fonts, const ImageResources *images,
    bool record_history, char *adapter_redirect, size_t redirect_capacity);
NavigationLoad *navigation_load_begin_url(
    NavigationSession *session, uint64_t generation, const char *url,
    size_t maximum_bytes, long timeout_ms, int viewport_width,
    const FontSet *fonts, const ImageResources *images,
    bool record_history);
/* Parser-blocking JavaScript time this load has spent against its stage
   allowance, including a turn still running. */
bool navigation_load_parser_script_time(const NavigationLoad *load,
                                       uint64_t *used_us,
                                       uint64_t *limit_us);
NavigationLoad *navigation_load_begin_request(
    NavigationSession *session, uint64_t generation, const char *url,
    const char *method, const char *body, size_t body_length,
    const char *content_type, size_t maximum_bytes, long timeout_ms,
    int viewport_width, const FontSet *fonts,
    const ImageResources *images, bool record_history);
/* Before the first pump, prefer the saved Basic presentation over raw
   streaming previews and allow a bounded source layout for plain text. */
void navigation_load_prepare_basic_history(NavigationLoad *load);
/* A discovered feed can be served as plain text. Preserve that choice on
   traversal; apply freshness checks only to new automatic selections. */
void navigation_load_expect_feed(NavigationLoad *load, bool automatic, uint16_t first);
NavigationLoad *navigation_load_begin_feed_page(
    NavigationSession *session, uint64_t generation, uint16_t first,
    size_t maximum_bytes, long timeout_ms, int viewport_width,
    const FontSet *fonts, bool record_history);
NavigationLoadStatus navigation_load_pump(
    NavigationLoad *load, const NavigationLoadQuota *quota);
NavigationLoadStatus navigation_load_status(const NavigationLoad *load);
/* Headers were accepted but no service HTML was parsed or executed. */
const char *navigation_load_adapter_redirect(const NavigationLoad *load);
/* The redirect chain the load followed and the status of the last response
   it saw, read before a load handed over to a site adapter
   (navigation_load_adapter_redirect) is destroyed: the session's last_chain
   is filled only when a load's response is taken, and the next load clears
   it. */
bool navigation_load_chain_facts(const NavigationLoad *load,
                                 FetchChainFacts *chain, long *http_status);
/* A top-level GET's attachment stops before parsing or publishing its body. */
const char *navigation_load_download_filename(const NavigationLoad *load);
bool navigation_load_no_content(const NavigationLoad *load);
/* A top-level GET answered MPEG audio; its body was not read. The address
   the native audio player should open, or NULL. */
const char *navigation_load_media_audio_url(const NavigationLoad *load);
bool navigation_load_metrics(const NavigationLoad *load,
                             NavigationLoadMetrics *metrics);
/* With a non-NULL quota, advances exactly one transactional finalization
   phase and may return false with status NAVIGATION_LOAD_FINALIZING. Callers
   should yield and call again. A NULL quota retains the synchronous wrapper
   behavior and runs all remaining phases. */
bool navigation_load_finish(NavigationLoad *load,
                            const NavigationLoadQuota *quota);
void navigation_load_cancel(NavigationLoad *load, const char *reason);
void navigation_load_destroy(NavigationLoad *load);
/* The streaming preview last painted with progressive_paint_retains, or
   NULL. It stays valid until navigation work runs again: parsing may drop
   or replace it. Its image pointers are re-resolved on every call (the
   image table moves as images are discovered); *images_changed reports
   that a pointer changed, so derived paint caches must be rebuilt. */
const LayoutDocument *navigation_load_retained_preview(
    NavigationLoad *load, bool *images_changed);
/* Resolve a preview link's href against the pending document's base URL,
   and report whether it names that same document (a fragment link). */
bool navigation_load_resolve_preview_link(
    NavigationLoad *load, const char *href, size_t length,
    char *url, size_t capacity, bool *same_document);
const char *navigation_neighbor_url(const NavigationSession *session, bool forward);
/* Resolve and move through the same bounded window. URL is borrowed until
   mutation; callers must recheck after callbacks. No events or loads. */
const char *navigation_history_destination(const NavigationSession *session,
                                          int delta, bool *same_document);
const NavigationEntry *navigation_move_history(NavigationSession *session, int delta);
void navigation_restore_history_index(NavigationSession *session, size_t index);
/* The request address `delta` entries away when another document has it. */
const char *navigation_traversal_url(const NavigationSession *session, int delta);
bool navigation_back(NavigationSession *session, const NavigationEntry **entry);
bool navigation_forward(NavigationSession *session,
                        const NavigationEntry **entry);
const NavigationEntry *navigation_current(const NavigationSession *session);
/* A committed top-level document that is a bot-protection wall: a refusal
   status with a vendor signature in its headers or title, or a refusal
   status on a page that renders nothing because its script was refused
   (vendor empty). The frontend tells the reader the site may not work.
   paints_nothing: the committed layout draws no text or image. A silent
   challenge (AWS WAF's) leaves its page blank while it works, and for good
   when it cannot finish, so the frontend keeps its notice up meanwhile. */
typedef struct {
    long status;
    char vendor[TILEFINCH_BOT_WALL_VENDOR_LIMIT];
    char site[TILEFINCH_BOT_WALL_SITE_LIMIT];
    bool blank_after_refused_script;
    bool paints_nothing;
} NavigationBotWall;
bool navigation_bot_wall(const NavigationSession *session,
                         NavigationBotWall *wall);
/* Take a top-level navigation page script requested while
   defer_script_navigation was set, recording its referer and activation for
   the navigation begun next. */
bool navigation_take_script_navigation(NavigationSession *session,
                                       char *url, size_t capacity,
                                       bool *record_history);
typedef enum {
    NAVIGATION_REFRESH_TAKE_NONE = 0,
    /* url holds the target: begin an ordinary navigation to it without
       recording a new history entry (it replaces the current one). */
    NAVIGATION_REFRESH_TAKE_NAVIGATE,
    /* A refresh came due but the loop guard stopped it; reported once so
       the frontend can say so. */
    NAVIGATION_REFRESH_TAKE_STOPPED,
    /* A same-URL reload came due after the user had pressed a button on
       the page; reported once so the frontend can offer it (its own reload
       control reloads). */
    NAVIGATION_REFRESH_TAKE_OFFERED
} NavigationRefreshTake;
/* Take a meta refresh or Refresh-header navigation that came due while
   defer_script_navigation was set. A page-script navigation already pending
   wins: take that first (navigation_take_script_navigation). Records the
   document as referer, without user activation, like a script navigation. */
NavigationRefreshTake navigation_take_refresh_navigation(
    NavigationSession *session, char *url, size_t capacity);
/* The user acted (a button press, a typed address): the loop guard's run
   of unattended refreshes starts again, and the live page counts as
   touched, so its same-URL auto-reload is offered rather than followed. */
void navigation_note_user_input(NavigationSession *session);
/* The user took control of the page (edited a form field): a refresh not
   yet followed is cancelled. True when one was. */
bool navigation_cancel_refresh(NavigationSession *session);
/* Returns the committed document's effective URL.  A session-history entry
   retains the originally requested URL while a replayed redirect commits a
   different document, so security and resource policy must use this value. */
const char *navigation_active_document_url(
    const NavigationSession *session);
/* Resolve a document's effective URL against the supplied committed
   history entry, e.g. while the cursor provisionally names another entry. */
const char *navigation_document_url_for_entry(
    const NavigationSession *session, const NavigationEntry *entry);
/* True only for entries belonging to the page currently in memory. */
/* Before a reload of the current entry: keeps what its page chose for the
   scroll position. */
void navigation_note_reload(NavigationSession *session);
bool navigation_entry_is_same_document(
    const NavigationSession *session, const NavigationEntry *entry);
/* Bind a completed full history load to the selected entry. The request
   URL stays unchanged; an optional effective-URL copy is budgeted. */
void navigation_bind_history_document(NavigationSession *session);
/* A new document with an explicit view or draft takes the one saved slot. */
void navigation_claim_detached_view(NavigationSession *session, NavigationEntry *entry);
/*
 * Transactionally replaces only the bounded top-level history list. Every
 * string is copied before the incumbent list is changed, so OOM leaves the
 * active page and its history untouched.
 */
void navigation_clear_history(NavigationSession *session);
bool navigation_replace_history(
    NavigationSession *session, const NavigationHistoryRecord *records,
    size_t count, size_t current_index);
/* Equal after normalization and stripping fragments. This is an address
   comparison, not proof of a shared live document. */
bool navigation_urls_share_document(const char *left, const char *right);
/* True for a fragment of the active document, the current one included. The
   document's own address without a fragment is a reload. */
bool navigation_url_is_same_document(
    const NavigationSession *session, const char *url);
bool navigation_commit_same_document_url(NavigationSession *session,
                                         const char *url);
bool navigation_restore_same_document_url(NavigationSession *session,
                                          const char *url,
                                          const char *old_url,
                                          bool *restore_view);
/* Consumes synchronous hashchange/popstate scroll and mutation requests using
   the ordinary bounded relayout path. The already-published native
   URL/history remains authoritative when settlement is refused. */
bool navigation_settle_same_document_events(NavigationSession *session);
/* Makes :hover (ACTIVE: :active) match NODE and all that hold it, and nothing
   else; NULL clears it. The page is laid out again only when a kept rule asks
   the state of an element that gained or lost it. Callers resolve the
   elements they hold again. */
bool navigation_set_pointer_state(NavigationSession *session,
                                  lxb_dom_node_t *node, bool active);
/* False on a page without such rules, where the pointer needs no tracking. */
bool navigation_pointer_states_used(const NavigationSession *session);
/* The attribute scheduler.js and the :target matcher use as well. */
#define NAVIGATION_TARGET_MARKER "data-tilefinch-target"
/* True when the page's scripts have to open closed content around it. */
bool navigation_mark_fragment_target(NavigationSession *session,
                                     const char *url);
/* Apply the URL fragment to the retained layout without fetching. Missing
   targets are a successful no-op; an empty fragment scrolls to the top. */
bool navigation_scroll_to_fragment(
    NavigationSession *session, const char *url);
void navigation_discard_current_page(NavigationSession *session);
bool navigation_set_scroll(NavigationSession *session, int scroll_y);
bool navigation_advance_runtime(NavigationSession *session,
                                unsigned elapsed_ms,
                                size_t callback_budget);
/* One authoritative settled-layout blank predicate is shared by late
   allocator recovery and frontend Reader recovery. Decorative paint state on
   a viewport fill is visible output, even when its base color matches the
   page background. */
bool navigation_layout_is_visually_blank(const LayoutDocument *layout);
/* True once this page's realm ran out of memory, its server-rendered body
   was restored from the memory-rescue copy and the realm retired. */
bool navigation_page_memory_rescued(const NavigationSession *session);
/* Host compiles refused for memory since the page committed with a layout:
   scripts that arrived after its content (dynamic scripts, an ad SDK). Zero
   before commit, where every refusal may have kept content off the page. */
size_t navigation_page_late_compile_memory_refusals(const NavigationPage *page);
/* The active top-level realm alone receives built-in controller input. This
   matches the platform's explicit page-capture boundary and does not leak
   controller state into cross-origin child frames. A page without an author
   realm accepts the disconnected state as a no-op. */
bool navigation_set_gamepad_state(
    NavigationSession *session, const TilefinchGamepadState *state);
/* Runs one bounded background-resource unit. Simple static pages admit one
   viewport-ranked document image, pump transport without waiting, or consume
   one completed decode; the legacy full-document continuation remains a
   lab-only compatibility experiment. A completed resource may replace the
   current layout, so owners refresh their render shell when relayout counters
   change. */
typedef enum {
    NAVIGATION_BACKGROUND_WORK_HARD_FAILURE = 0,
    NAVIGATION_BACKGROUND_WORK_SUCCESS = 1,
    NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL = 2
} NavigationBackgroundWorkOutcome;
/* Memory relief only: never fetch or publish new resources, and never
   defer behind startup scripts. A dirty DOM waits for its owner to settle. */
NavigationBackgroundWorkOutcome navigation_run_web_font_memory_work(
    NavigationSession *session);
NavigationBackgroundWorkOutcome navigation_run_background_resources(
    NavigationSession *session);
typedef enum {
    NAVIGATION_TEST_PARSER_CHECKPOINT_NONE = 0,
    NAVIGATION_TEST_PARSER_CHECKPOINT_METADATA,
    NAVIGATION_TEST_PARSER_CHECKPOINT_FINGERPRINT,
    NAVIGATION_TEST_PARSER_CHECKPOINT_STYLESHEET,
    NAVIGATION_TEST_PARSER_CHECKPOINT_MUTATION,
    NAVIGATION_TEST_PARSER_FEED_HARD_FAILURE
} NavigationParserCheckpointTestFault;
/* True for a document served by the challenge platform itself (the managed
   challenge and Turnstile frames), matched on scheme, host and path prefix. */
bool navigation_url_is_challenge_platform(const char *url);
/* The script-heap limit a new runtime of this scope and URL would get. */
size_t navigation_script_heap_limit(const NavigationSession *session,
                                    ScriptDocumentScope document_scope,
                                    const char *url);
/* A relayout's decisions (navigation_relayout): first classified from the
   session's rebuild state and the consumed mutation journal, then refined
   as the relayout's own work reports back. */
typedef struct {
    /* The relayout consumed an author mutation journal. */
    bool mutation_driven;
    /* The sheet's sources were bounded out by a script-realm retirement
       while it holds shadow-only adopted rules: it must be rebuilt. */
    bool rebuild_bounded_out_sheet;
    /* The journal cannot itemize resource changes: fingerprint the DOM. */
    bool conservative_scan;
    /* Rebuild the stylesheet, external resources and layout from scratch. */
    bool full_rebuild;
    /* Re-derive the image table alone, keeping the sheet. */
    bool image_rebuild;
    /* Try appending changed style sources in place of a full rebuild. */
    bool style_append_tried;
    /* Requeue detached-image preloads before resources change. */
    bool pause_image_preloads;
    /* Discover images added by the mutations (or by an appended sheet). */
    bool image_resource_scan;
    /* Re-rasterize the image nodes the journal names. */
    bool image_resource_refresh;
    /* The refresh found nothing to replace: the image table is as a forced
       geometry layout saw it. */
    bool image_table_unchanged;
    /* Only this plan permits a journal proof to keep published geometry.
       A conservative scan still needs a nonvisual or unchanged-tree proof. */
    bool can_keep_geometry;
    /* A focus-only journal on a page with a script realm: lay out the
       viewport plus two screens and leave the rest to idle completion
       (navigation_relayout_incremental checks the result's region and
       falls back to the complete build when it cannot prove it). */
    bool bounded_focus;
} NavigationRelayoutPlan;

#if !defined(__PSP__)
/* The relayout plan navigation_relayout would start from for this session
   and journal, without running any of it. */
NavigationRelayoutPlan navigation_test_relayout_plan(
    const NavigationSession *session, const ScriptMutationJournal *mutations,
    bool mutation_driven);
/* Deterministic host-only seams for the streaming parser's typed outcome
   boundary. Optional checkpoint faults must preserve the server DOM; a feed
   fault must remain a hard navigation failure. */
void navigation_test_refuse_next_parser_checkpoint(
    NavigationParserCheckpointTestFault fault);
/* Whether the load's streaming parser holds a ready blocking stylesheet
   (between pumps). */
bool navigation_test_load_blocking_stylesheet_ready(
    const NavigationLoad *load);
/* Refuse one streaming scheduler creation without consuming an unrelated
   Budget allocation. This pins the resource-only degradation boundary. */
void navigation_test_refuse_next_stream_scheduler_creation(void);
/* Deterministic host-only fault seam for the transactional optional-font
   relayout boundary. */
void navigation_test_refuse_next_background_font_relayout(void);
/* Refuse the first Budget allocation made by the next transactional static
   fallback layout. This pins rollback without depending on unrelated realm-
   teardown allocation ordering. */
void navigation_test_refuse_next_static_fallback_layout(void);
/* Refuse the first layout allocation while settling the next synchronous
   hashchange/popstate mutation. */
void navigation_test_refuse_next_same_document_relayout(void);
/* Refuse the first allocation in the next general relayout build, after any
   native or author DOM mutation has already committed. */
void navigation_test_refuse_next_relayout(void);
/* Refuse one child-frame snapshot refresh after its mutation has committed. */
void navigation_test_refuse_next_frame_presentation(void);
bool navigation_test_refresh_frame_presentation(
    NavigationSession *session, NavigationFrame *frame);
/* The frame's snapshot size and whether it was drawn hidden (no pixels);
   false when it has none. */
bool navigation_test_frame_presentation(const NavigationFrame *frame,
                                        int *width, int *height,
                                        bool *hidden);
bool navigation_test_configure_frame_messaging(
    NavigationSession *session, NavigationFrame *frame);
bool navigation_test_install_frame_capability_trace(
    NavigationFrame *frame);
/* Completes a discovered frame with a synthetic text/html response through
   the runtime pump's completion step. */
bool navigation_test_complete_frame_with_headers(
    NavigationSession *session, NavigationFrame *frame, long status_code,
    const char *html, size_t length, const char *response_headers);
/* An empty entry of the page's frame table, for a test to fill in. */
NavigationFrame *navigation_test_add_frame(NavigationSession *session);
bool navigation_test_complete_frame(NavigationSession *session,
                                    NavigationFrame *frame, long status_code,
                                    const char *html, size_t length);
#endif
/* Pump exactly one deferred document-image continuation unit without also
   advancing webfonts, scripts, or other idle work. Frontends may use this
   after presenting an input frame so continuous focus/scroll activity cannot
   starve visible lazy images while input latency remains bounded. */
/* Display retargeting of decoded rasters to the committed layout's painted
   sizes (tilefinch/image_retarget.h): owner idle work after image loading
   has finished. One step changes at most one surface and returns whether it
   did; a change publishes an empty-damage layout generation. */
bool navigation_image_retarget_pending(const NavigationSession *session);
bool navigation_image_retarget_resources_settling(
    const NavigationSession *session);
bool navigation_run_image_retarget_work(NavigationSession *session);
/* After input moved the reader and before its frame: rasterize the large
   SVG rasters released for distance that the frame's tiles can paint (idle
   retargeting usually has, two viewports ahead), so the frame pays one
   rasterization per surface instead of one per tile. True when one was. */
bool navigation_prepare_near_vector_images(NavigationSession *session);
/* One image unit for the slot after a presentation: the deferred queue's
   next step, or else the image work of an idle turn (a pending publication,
   a revealed-visual batch, a due look around the reader), which a page that
   repaints every frame never otherwise gets. False on a hard failure. */
bool navigation_run_deferred_image_work(NavigationSession *session);
/* Current inherited visibility for a live image target, using the bounded
   layout style cache. Weak targets are resolved before inspecting their DOM.
   painted_only also rejects transparent/visibility-hidden presentations;
   ordinary image preloading intentionally does not require painted pixels. */
bool navigation_image_target_visible(
    NavigationSession *session, const ImagePriorityTarget *target,
    bool painted_only);
/* Whether optional image arrival can publish within the configured relayout
   bound (including the provisional-layout path). */
bool navigation_image_publication_allowed(const NavigationSession *session);
bool navigation_background_resources_pending(
    const NavigationSession *session);
/* Deferred classic bytecode stores of the page and its frames: one store
   per call (idle work only); whether one was handled / any remain. */
bool navigation_store_pending_script_bytecode(NavigationSession *session);
bool navigation_script_bytecode_pending(const NavigationSession *session);
/* Move a still-deferred document image to the next owner-idle slot. If a
   different two-image batch is active, cancel only its uncommitted suffix;
   any image already published through layout remains owned by the page. */
bool navigation_prioritize_deferred_image(
    NavigationSession *session, lxb_dom_node_t *node);
/* Close page and frame transport handles before the platform network stack
   is rebuilt. Completed cancellations are consumed by their normal owners. */
size_t navigation_cancel_network_work(
    NavigationSession *session, const char *reason);
/* Stop the page's optional network work and keep it stopped: in-flight
   dynamic <script> requests of the page and its frames go back to their
   queues (script_runtime_requeue_dynamic_scripts), the rest is cancelled as
   navigation_cancel_network_work does, and the page's fetch domain is held
   (fetch_scheduler_domain_set_held) until its owner releases it. */
size_t navigation_hold_network_work(
    NavigationSession *session, const char *reason);
/* Budget reclaim: frees the retained run measurements of the page's layout
   reuse cache and of `load`'s streaming preview cache (either may be NULL),
   and keeps them off for those caches' lifetimes. Frees only. */
size_t navigation_yield_layout_text_measures(NavigationSession *session,
                                             NavigationLoad *load);
/* Budget reclaim: frees the style-attribute scan memos of every sheet the
   session or `load` (may be NULL) can still resolve styles with, and keeps
   them off for those sheets' lives. Frees only. */
size_t navigation_yield_style_memos(NavigationSession *session,
                                    NavigationLoad *load);
/* Budget reclaim: drops the preloaded script responses `load` (may be
   NULL) holds for its realm, and those its parser realm's map has not
   used, until about needed bytes are free. Frees only. */
size_t navigation_yield_preloaded_scripts(NavigationLoad *load,
                                          size_t needed);
/* Budget reclaim between builds only (budget_make_room_between_builds):
   frees the resolved styles of the page's layout reuse cache, then, if
   about `needed` bytes are still not free, the whole cache (its retained
   match lists too); the next build starts a new one. Frees only. */
size_t navigation_yield_layout_reuse(NavigationSession *session,
                                     size_t needed);
bool navigation_dispatch_event(NavigationSession *session,
                               const char *selector,
                               const char *event_type);
bool navigation_dispatch_node_event(NavigationSession *session,
                                    lxb_dom_node_t *node,
                                    const char *event_type);
bool navigation_dispatch_node_activation(NavigationSession *session,
                                         lxb_dom_node_t *node);
/* Activate the first visible control in a loaded child browsing context.
   Cross-origin DOM remains isolated: only the browser-owned frame record and
   its retained layout are consulted. */
bool navigation_activate_frame(NavigationSession *session,
                               lxb_dom_node_t *frame_element);
/* Route a browser-owned pointer click into a loaded child browsing context.
   Coordinates are CSS pixels relative to the iframe content box. Cross-origin
   DOM remains opaque to the page; hit testing and dispatch stay native. */
bool navigation_activate_frame_at(NavigationSession *session,
                                  lxb_dom_node_t *frame_element,
                                  int offset_x, int offset_y);
bool navigation_dispatch_node_pointer(
    NavigationSession *session, lxb_dom_node_t *node, unsigned phase,
    int client_x, int client_y, int offset_x, int offset_y,
    unsigned buttons);
/* True when keydown cancelled the navigation default or the page retired. */
bool navigation_dispatch_page_arrow(NavigationSession *session, int arrow);
bool navigation_exit_page_fullscreen(NavigationSession *session);
void navigation_suspend_game_audio(NavigationSession *session);
bool navigation_update_media_state(
    NavigationSession *session, int64_t node_handle, ScriptMediaState state,
    double current_time, double duration);
bool navigation_dispatch_node_input_event(NavigationSession *session,
                                          lxb_dom_node_t *node,
                                          const char *event_type,
                                          const char *data,
                                          const char *input_type,
                                          const char *current_value,
                                          double selection);
bool navigation_dispatch_node_submit_event(NavigationSession *session,
                                           lxb_dom_node_t *form,
                                           lxb_dom_node_t *submitter);
bool navigation_evaluate_external_script(NavigationSession *session,
                                         lxb_dom_node_t *script_node,
                                         const char *source,
                                         size_t source_length,
                                         const char *source_url);
/* The same for a fetched response; `response_no_store` keeps its compiled
   bytecode out of the session (script_runtime_evaluate_external_classic_
   cached). */
bool navigation_evaluate_external_script_response(
    NavigationSession *session, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *source_url,
    bool response_no_store);
bool navigation_relayout(NavigationSession *session);
typedef enum {
    NAVIGATION_LAYOUT_COMPLETION_NONE = 0,
    NAVIGATION_LAYOUT_COMPLETION_ADOPTED,
    /* The reader had scrolled toward the placeholder: a larger provisional
       layout was adopted and the page is still incomplete. */
    NAVIGATION_LAYOUT_COMPLETION_EXTENDED,
    NAVIGATION_LAYOUT_COMPLETION_CANCELLED,
    NAVIGATION_LAYOUT_COMPLETION_FAILED
} NavigationLayoutCompletion;
bool navigation_layout_completion_pending(const NavigationSession *session);
/* The reader is at the bottom of a provisional page's scroll extent: the
   next step extends the layout they are waiting for, and scrolling further
   down cannot move the page until it does. */
bool navigation_layout_completion_awaited(const NavigationSession *session);
/* One cooperative step toward the complete layout of a provisional page;
   adopts the result and records its damage like a relayout. */
NavigationLayoutCompletion navigation_complete_layout(
    NavigationSession *session);
/* Completes a provisional layout before a caller that reads the whole page.
   False only when the build failed or was cancelled; the provisional layout
   then stays in place. */
bool navigation_complete_layout_sync(NavigationSession *session);
/* `node`'s box when it is the complete layout's own, and so is the screen
   from its top down: always in a complete layout, and in a provisional one
   only when that is proven (see navigation_relayout.c). NULL otherwise. */
const LayoutNodeBox *navigation_exact_box(const NavigationSession *session,
                                          const lxb_dom_node_t *node);
/* Lays a provisional page out only as far as the first box of `nodes` (or
   of a node's nearest ancestor, when it records none; at most
   LAYOUT_THROUGH_TARGETS nodes) and the three screens below it; the rest
   completes in idle work. A page with a script realm, or no nodes, is
   completed outright. Failure as navigation_complete_layout_sync. */
bool navigation_layout_through(NavigationSession *session,
                               const lxb_dom_node_t *const *nodes,
                               size_t count);
/* navigation_layout_through for a caller that reads `node`'s box (fragment
   scrolling): afterwards navigation_exact_box answers for it, or the layout
   is complete, since a result that cannot be proven is completed. */
bool navigation_complete_layout_through(NavigationSession *session,
                                        const lxb_dom_node_t *node);
/* Records that the reader was just scrolled to `node`'s box in a
   provisional layout: the completion that adopts the complete layout moves
   them with the box if it moved, unless they scrolled meanwhile or a
   relayout intervened. */
void navigation_note_layout_jump(NavigationSession *session,
                                 lxb_dom_node_t *node);
/* The region end of the page's bounded focus layout (see NavigationPage
   bounded_focus_region_end), or 0 when its layout is not one. */
int navigation_bounded_focus_region_end(const NavigationSession *session);
void navigation_destroy(NavigationSession *session);
const char *navigation_slice_phase_name(NavigationSlicePhase phase);

#endif
