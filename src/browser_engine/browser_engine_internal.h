#ifndef TILEFINCH_BROWSER_ENGINE_INTERNAL_H
#define TILEFINCH_BROWSER_ENGINE_INTERNAL_H

/* Shared only by the browser engine's own translation units: the
   engine's state, its private types and limits, and the few
   functions one unit calls in another. Everything else stays
   static in its unit. Other subsystems use
   tilefinch/browser_engine.h.

   The engine's translation units:
     src/browser_engine.c           creation, configuration and teardown,
                                    fonts, errors, history entries and
                                    tabs, and the views other subsystems
                                    read
     browser_engine_navigation.c    loads, commits and history moves, focus
                                    and control restore, heavy-page and
                                    memory decisions, the site host
     browser_engine_input.c         focus, pointer, scrolling, find,
                                    selection, the outline and page tools
     browser_engine_reader.c        Reader and Basic view, presentation,
                                    zoom and blank-page recovery
     browser_engine_render.c        the render shell, candidate frames,
                                    provisional viewport, focus paint and
                                    display damage (display.inc)
     browser_engine_report.c        load, document and memory reports
     browser_engine_probes.c        validation builds only: the bodies of
                                    the engine's probes (src/tf_probe.h) */

#include "tilefinch/browser_engine.h"
#include "tilefinch/image_retarget.h"
#include "tilefinch/browser_turn.h"
#include "sdk_turn.h"
#include "navigation_resource_work.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/media_failure_message.h"
#include "tilefinch/file_download.h"
#include "tilefinch_test_faults.h"
#include "tilefinch_compiler.h"
#include "tilefinch/page_find.h"
#include "tilefinch/linked_video_preview.h"
#include "tilefinch/utf8_encode.h"
#include "tilefinch/platform.h"
#include "tilefinch/site_adapter.h"
#include "site_provider.h"
#include "tilefinch/site_identity.h"
#ifdef TILEFINCH_LIBRARY_BRIDGE
#include "app_bridge.h"
#endif
#include "tilefinch/ui_language.h"
#include "tilefinch/url.h"
#ifdef TILEFINCH_LIBRARY_DISPLAY
#include "frame_damage.h"
#endif

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

#define KIB (1024u)
#define MIB (1024u * 1024u)
#define BROWSER_PROVISIONAL_FINAL_RESERVE (1u * MIB)
/* Tile raster between frontend checkpoints while a preview is painted. */
#define BROWSER_PROVISIONAL_RASTER_SLICE_US UINT64_C(6000)
#define BROWSER_FONT_IDLE_READ_BYTES (16u * KIB)
#define BROWSER_BLANK_READER_SETTLE_TICKS 12u
#define BROWSER_RECOVERY_SETTLE_US UINT64_C(250000)
/* A declared media card on a healthy page decodes its poster only while
   this much of the engine budget stays free; below it the card is the
   browser-colored box with its title, duration and play glyph. */
#define BROWSER_MEDIA_CARD_POSTER_HEADROOM (2u * MIB)
/* Insertion attempts after a transient refusal, per navigation. */
#define BROWSER_MEDIA_CARD_REFUSAL_RETRIES 2u
/* The declared media card's settle window ends this long after commit
   even on a page whose scripts never go quiet. */
#define BROWSER_MEDIA_CARD_SETTLE_CAP_US UINT64_C(3000000)
#define BROWSER_DRAFT_RETAINED_ERROR "form draft is too large or cannot be restored; page kept open"

/* Only a pending cross-document load needs a private copy of drafts. */
typedef struct {
    PageViewState state;
    NavigationHistoryControl controls[NAVIGATION_HISTORY_CONTROL_LIMIT];
    size_t control_count;
} BrowserHistoryView;

typedef struct {
    size_t count;
    /* The exact URL follows the allocated control records. */
    NavigationHistoryControl controls[];
} BrowserTabRestore;

typedef struct {
    NavigationLoad *load;
    SiteAdapterLoad *adapter;
    DocumentBacking previous_backing;
    BrowserNavigationJobStatus status;
    TilefinchDiagnosticSubsystem failure_subsystem;
    TilefinchDiagnosticCode failure_code;
    /* Budget refusals made by the load's own steps (its start and its
       pumps): a failure after one is reported as memory
       (browser_engine_failure_code). The incumbent page keeps running on the
       same Budget between pumps, and its recoverable refusals (cache puts,
       optional decodes) are not the load's. */
    size_t load_budget_failures;
    /* Shared allocation failure counter at the start of this step. */
    size_t budget_failures_mark;
    size_t previous_history_index;
    BrowserHistoryView restore;
    BrowserNavigationJobMetrics metrics;
    uint64_t started_us;
    uint64_t generation;
    bool previous_backing_valid;
    bool hooks_installed;
    /* Active restore and retained job identity have different lifetimes. */
    bool history_move;
    bool history_traversal;
    size_t requested_limit;
    long requested_timeout;
    bool offer_preferred_feed;
    bool feed_request, feed_cached, feed_automatic;
    bool history_forward;
    bool record_history;
    bool rebind_reload;
    bool provider_faces_pending;
    /* A load that handed over to a site adapter: its chain and last status,
       for the sign-in trail (browser_engine_handoff_chain). */
    bool handoff_chain_kept;
    long handoff_http_status;
    FetchChainFacts handoff_chain;
    char url[NAVIGATION_URL_LIMIT];
    char download_filename[FILE_DOWNLOAD_FILENAME_LIMIT];
    char media_audio_url[NAVIGATION_URL_LIMIT];
} BrowserEngineNavigationWork;

/* The load preview on screen. NONE: nothing. FRAME: a frame is presented
   but nothing can move it (a one-off paint, or the scrollable preview was
   dropped). LIVE: a tile cache over the stream's retained preview composes
   any scroll position. FILLING: live, with visible tiles still to
   rasterize (a checkerboard on screen). */
typedef enum {
    BROWSER_PREVIEW_VIEW_NONE = 0,
    BROWSER_PREVIEW_VIEW_FRAME,
    BROWSER_PREVIEW_VIEW_LIVE,
    BROWSER_PREVIEW_VIEW_FILLING
} BrowserPreviewView;

/* An activation on the preview that waits for the page: IDLE, WAITING for
   the commit, then READY for the frontend to take once. */
typedef enum {
    BROWSER_DEFERRED_ACTIVATION_IDLE = 0,
    BROWSER_DEFERRED_ACTIVATION_WAITING,
    BROWSER_DEFERRED_ACTIVATION_READY
} BrowserDeferredActivation;

static inline bool browser_preview_view_live(BrowserPreviewView view)
{
    return view == BROWSER_PREVIEW_VIEW_LIVE
        || view == BROWSER_PREVIEW_VIEW_FILLING;
}

typedef enum {
    BROWSER_EMBED_HOP_PHASE_IDLE = 0,
    BROWSER_EMBED_HOP_PHASE_WAITING,
    BROWSER_EMBED_HOP_PHASE_PLAYING
} BrowserEngineEmbedHopPhase;

/* See the embed hop in browser_engine_navigation.c. */
typedef struct {
    BrowserEngineEmbedHopPhase phase;
    bool committed;
    uint32_t seen_generation;
    uint64_t committed_before_us;
    uint64_t committed_us;
    uint64_t started_us;
    /* Armed, the page being left not yet released (the embed hop). */
    bool release_pending;
} BrowserEngineEmbedHop;

typedef struct {
    bool listing;
    char *feed;
    char source[];
} FeedRoute;

struct BrowserEngine {
    BrowserBasicHistoryStyle basic_history_style;
    void *basic_history_style_opaque;
    BrowserConfig config;
    Budget budget;
#ifdef TILEFINCH_HOST_VIEWS
    Budget *shared;
    BrowserEngine *peer;
    BrowserSession *profile;
#endif
    /* The last script form submission's body when it outgrew
       ControllerAction.body; the action points here. */
    BrowserSession session;
    ContentBlocker *content_blocker;
    NavigationSession navigation;
    BrowserController controller;
    BrowserController candidate_controller;
    FontSet fonts;
    /* Completed optional reads are private until the whole bounded batch can
       switch metrics in one transaction, not one page relayout per face. */
    FontSet staged_fonts;
    FontFaceLoad *font_load;
    FontSetFaceMask font_loading_face;
    uint64_t font_publication_retry_us;
    TileCache render;
    TileCache candidate_render;
    /* The load preview: one frame, composed at any scroll position from a
       tile cache over the stream's retained preview layout. The layout is
       borrowed and revalidated (navigation_load_retained_preview) before
       every use. A repaint rasterizes into the other cache while the front
       one keeps serving scrolls, then they swap. */
    BrowserPreviewView provisional_view;
    uint16_t *provisional_frame;
    size_t provisional_frame_pixels;
    TileCache provisional_renders[2];
    /* The cache over provisional_layout (LIVE and FILLING). */
    unsigned provisional_front;
    const LayoutDocument *provisional_layout;
    int provisional_scroll_y;
    int provisional_maximum_scroll;
    /* Of the live preview, for the const viewport accessor (which must not
       read the borrowed layout without revalidating it). */
    int provisional_content_end;
    int provisional_viewport_height;
    /* Focus on the preview (a link or control node of the pending DOM),
       carried into the committed page; an activation that has to wait for
       it (a control, a same-page link) runs once the page commits. */
    lxb_dom_node_t *provisional_focus_node;
    BrowserDeferredActivation provisional_activation;
    lxb_dom_node_t *deferred_activation_target;
    uint64_t deferred_activation_page;
    uint32_t deferred_activation_focus_serial;
    /* Direction of the last scroll: where paint-ahead goes (+1 below). */
    int paint_ahead_direction;
    DocumentBacking backing;
    TilefinchDiagnostics diagnostics;
    uint16_t *framebuffer;
    size_t framebuffer_pixels;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    TfFrameDamage damage;
    bool frame_held;          /* Between hold and release. */
    bool held_paint_waiting;  /* A paint was refused because of the hold. */
    bool held_repaint;        /* A direct write was skipped during the hold. */
#endif
    BrowserEngineState state;
    bool session_ready;
    bool navigation_ready;
    /* A script navigation taken for the frontend keeps its referer and
       user activation for the navigation job begun next. */
    bool script_navigation_attributed;
    bool fonts_ready;
    uint64_t startup_deferral_started_us;
    /* Idle turns: the script-bytecode store or persistent-tier step
       skipped one turn for an image retarget that changed a surface. */
    bool idle_cache_waited;
    const void *startup_deferral_runtime;
    uint64_t startup_deferral_page;
    /* A provisional page's layout completion is running: its cooperative
       checkpoints may page and paint the committed page (see
       browser_engine_completion_scroll_page). */
    bool layout_completion_running;
    /* A completion-time scroll left tiles to fill; one happened at all
       (the frame loop then repaints, whatever the completion's outcome). */
    bool completion_frame_pending;
    /* The frame shows queued page presses, not the page's position. */
    bool press_preview_shown;
    bool completion_scrolled;
    bool font_publication_guarded;
    FontSetFaceMask font_requested_faces;
    FontSetFaceMask font_failed_faces;
    bool controller_ready;
    bool render_ready;
    bool paint_requested;
    bool optional_glyph_repaint_pending;
    bool candidate_controller_ready;
    bool candidate_render_ready;
    bool candidate_shell_prepared;
    bool replacement_frame_frozen;
    bool forced_dark;
    /* Whether the committed page declares its own dark rendering. Root
       selectors, late sheets and head metadata can all change in place. */
    bool page_dark_valid;
    bool page_dark;
    uint64_t page_dark_owner;
    uint64_t page_dark_document_generation;
    uint64_t page_dark_content_generation;
    uint64_t page_dark_stylesheet_generation;
#ifdef TILEFINCH_APP_PROVIDER
    bool provider_publishing;
#endif
    bool autofocus_pending;
    size_t autofocus_layout_at_commit;
    /* A page update retired the page because memory refused it; taken once
       by the frontend (browser_engine_take_page_memory_retirement). */
    bool page_memory_retirement_pending;
    size_t render_relayout_generation;
    uint64_t render_shell_serial;
    uint64_t initial_tile_hold_started_us;
    bool initial_tile_hold;
    size_t render_focus_paint_generation;
    /* The focus region whose outline the last frame drew (x, y, width,
       height in page pixels), when it drew one. */
    int focus_outline_drawn[4];
    bool focus_outline_shown;
    bool focus_outline_blended;
    bool find_highlights_shown;
    size_t unchanged_runtime_frames_suppressed;
    PageFindIndex find;
    uint64_t find_page;
    size_t find_layout_generation;
    TilefinchDiagnosticSubsystem last_diagnostic_subsystem;
    TilefinchDiagnosticCode last_diagnostic_code;
    /* The last load's failure (browser_engine_failure_code); OK after a
       commit or a cancel. */
    TilefinchDiagnosticCode last_navigation_failure_code;
    /* Compile-admission rejections already observed on the current page, so
       each rejection produces one warning event rather than one per frame. */
    size_t observed_compile_rejections;
    uint64_t blank_reader_recovery_page;
    size_t blank_reader_recovery_first_runtime_tick;
    uint64_t basic_view_recovery_page;
    size_t basic_view_recovery_first_runtime_tick;
    /* At most two positions for the current document/history entry. Node
       addresses are lookup keys only, never retained DOM ownership. */
    struct {
        uint64_t page_id;
        uint64_t url;
        uint32_t position;
        struct BrowserBasicPosition {
            uintptr_t focus;
            int scroll_px;
            int scroll_css;
            int scale_numerator;
            int scale_denominator;
            bool focus_visible;
            bool valid;
        } view[2], arrival;
    } basic_position;
    uint64_t declared_media_recovery_page;
    size_t declared_media_recovery_first_runtime_tick;
    lxb_dom_node_t *declared_media_card;
    uint64_t declared_media_card_page;
    uint64_t declared_media_outcome_page;
    size_t declared_media_outcome_content_generation;
    BrowserDeclaredMediaCard declared_media_outcome;
    /* Transient insertion refusals (allocation, relayout, shell) on the
       current navigation; a few are retried after another settle window. */
    uint64_t declared_media_refusal_page;
    unsigned declared_media_refusals;
    /* Why the last settled decision was made, for the frontend log. */
    const char *declared_media_reason;
    BrowserEngineEmbedHop embed_hop;
    /* browser_engine_hold_page_network: the held page domain (retained). */
    bool page_network_held;
    FetchSchedulerDomain *held_page_domain;
    /* browser_engine_make_media_room stopped this page's scripts. */
    bool media_room_scripts_stopped;
    uint64_t media_room_page;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    BrowserEngineCreationMetrics creation_metrics;
#endif
    BrowserEngineNavigationWork navigation_work;
    /* Outlives each navigation job, including a synchronous refusal that
       never installs a job. No second session or copy of the address. */
    struct {
        uint64_t turn, previous_document;
        bool explicit_address, confirmed_departure;
    } view_controller;
    PageToolsView page_tools;
    PageOutline *outline, *preview_headings, *tab_history;
    uint64_t outline_owner, outline_generation, outline_preview;
    uint64_t heading_return_owner, preview_revision, reader_view_owner;
    uint32_t heading_return_position;
    int heading_return_y;
    bool heading_return_basic, heading_return_reader;
    bool prefer_feed;
    FeedChoices feed_choices;
    uint64_t feed_document;
    FeedRoute *feed_routes[4], *feed_pending;
    BrowserTabRestore *tab_restore;
    char last_error[256];
};

/* Both views of one SDK context share a stable allocation owner.
   A standalone engine (including PSP) retains its inline budget. */
#ifndef TILEFINCH_HOST_VIEWS
#define ENGINE_SESSION(e) (&(e)->session)
#define ENGINE_MEMORY(e) (&(e)->budget)
#else
#define ENGINE_SESSION(e) ((e)->profile ? (e)->profile : &(e)->session)
#define ENGINE_MEMORY(e) ((e)->shared ? (e)->shared : &(e)->budget)
#endif

enum {
    BROWSER_SCREEN_TEXT = 1u,
    BROWSER_SCREEN_IMAGE = 2u
};

typedef struct {
    char text[BROWSER_TEXT_ANCHOR_LIMIT + 1u];
    int y;
} BrowserBasicTextAnchor;

/* src/browser_engine.c */
void browser_engine_clear_error(BrowserEngine *engine);
bool browser_engine_copy_entry_text(char *out, size_t capacity,
    const char *text);
bool browser_engine_emit_diagnostic(BrowserEngine *engine,
    TilefinchDiagnosticSeverity severity,
    TilefinchDiagnosticSubsystem subsystem, TilefinchDiagnosticCode code,
    const char *name, const char *detail, uint64_t value, uint64_t auxiliary);
bool browser_engine_ensure_baseline_fonts(BrowserEngine *engine);
void browser_engine_prepare_provider_faces(BrowserEngine *engine);
uint64_t browser_engine_recovery_now_us(void);
bool browser_engine_set_error_code(BrowserEngine *engine,
    TilefinchDiagnosticSubsystem subsystem, TilefinchDiagnosticCode code,
    const char *name, const char *message);
bool browser_engine_test_consume_render_shell_refusal(void);

/* src/browser_engine/browser_engine_reader.c */
void browser_engine_deferred_reader_images_ready(
    void *opaque, NavigationSession *navigation);
void browser_engine_image_table_moved(
    void *opaque, NavigationSession *navigation, uintptr_t previous_base,
    size_t previous_count, const uint8_t *remap);
lxb_dom_node_t *browser_engine_resolve_reader_root(NavigationPage *page,
    ReaderPageKind kind);

/* src/browser_engine/browser_engine_input.c */
void browser_engine_basic_text_anchors(const BrowserEngine *engine,
    int scroll_y, BrowserBasicTextAnchor out[2]);
bool browser_engine_match_text_anchor(BrowserEngine *engine,
    const char *anchor, int nearest_y, bool unique_distant, int *matched_y);
void browser_engine_outline_capture_preview(BrowserEngine *, const LayoutDocument *);
void browser_engine_paint_find_highlights(BrowserEngine *engine, int scroll_y);
bool browser_engine_settle_bounded_layout(BrowserEngine *engine);

/* src/browser_engine/browser_engine_render.c */
void browser_engine_abort_candidate_shell(void *opaque);
bool browser_engine_apply_focus_paint(BrowserEngine *engine);
unsigned browser_engine_band_content(const LayoutDocument *layout, int top,
    int bottom);
bool browser_engine_bind_current_full_document(BrowserEngine *engine);
void browser_engine_commit_candidate_shell(void *opaque);
void browser_engine_end_reading_hint(BrowserEngine *engine, uint64_t at_us);
bool browser_engine_freeze_replacement_frame(void *opaque,
    const NavigationSession *incumbent);
bool browser_engine_paint_progressive_preview(void *opaque,
    NavigationSession *candidate, const LayoutDocument *layout);
bool browser_engine_prepare_candidate_shell(void *opaque,
    NavigationSession *candidate);
void browser_engine_replacement_outcome(void *opaque,
    const NavigationSession *session, bool success);
bool browser_engine_report_retired_update(BrowserEngine *engine,
    const char *phase);
void browser_engine_reset_provisional_viewport(BrowserEngine *engine);
void browser_engine_reset_shell(BrowserEngine *engine);
bool browser_engine_restore_candidate_controls(void *opaque,
    NavigationSession *candidate);

/* src/browser_engine/browser_engine_navigation.c */
bool browser_engine_apply_autofocus(BrowserEngine *engine);
lxb_dom_node_t *browser_engine_attribute_owner(lxb_dom_node_t *node,
    const lxb_char_t *name, size_t name_length);
bool browser_engine_collect_script_form_submission(BrowserEngine *engine,
    ControllerAction *action);
bool browser_engine_commit_same_document_action(BrowserEngine *engine,
    const char *url);
uint64_t browser_engine_focus_identity(const NavigationSession *navigation,
    int kind, size_t raw_index);
const char *browser_engine_history_destination(const NavigationSession *nav,
    int delta);
bool browser_engine_history_focus_visible(const BrowserEngine *engine,
    int top);
uint64_t browser_engine_history_hash_attribute(uint64_t identity,
    lxb_dom_node_t *node, const char *attribute);
bool browser_engine_history_sensitive_control(lxb_dom_node_t *node);
bool browser_engine_restore_controls(
    NavigationSession *navigation,
    const NavigationHistoryControl *controls, size_t count);
bool browser_engine_retry_deferred_autofocus(BrowserEngine *engine,
    bool layout_still_settling);
lxb_dom_node_t *browser_engine_semantic_focus(const BrowserEngine *engine,
    int kind, size_t ordinal, size_t *raw_index);
void browser_engine_store_current_focus(BrowserEngine *engine);

#endif
