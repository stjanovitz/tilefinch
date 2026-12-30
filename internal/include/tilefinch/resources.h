#ifndef TILEFINCH_RESOURCES_H
#define TILEFINCH_RESOURCES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/canvas_limits.h"
#include "tilefinch/document.h"
#include "tilefinch/session.h"
#include "tilefinch/style.h"

typedef struct FetchScheduler FetchScheduler;
typedef struct ImagePriorityLoadJob ImagePriorityLoadJob;
struct LayoutReuseCache;

#define STYLESHEET_DOCUMENT_RESOURCE_LIMIT 64
#define STYLESHEET_TRANSIENT_ATTEMPT_LIMIT 3
/* Failed stylesheet URLs remembered once the ledger above is full: a page
   with many more stylesheets (amazon.com lists about 80) fails far more
   URLs than the ledger can hold. */
#define STYLESHEET_OVERFLOW_FAILURE_LIMIT 96
#define STYLESHEET_REFERRER_POLICY_LIMIT 40
#define STYLESHEET_ALTERNATE_THEME_LIMIT 16

typedef enum {
    STYLESHEET_DOCUMENT_RESOURCE_EMPTY = 0,
    STYLESHEET_DOCUMENT_RESOURCE_TRANSIENT_FAILURE,
    STYLESHEET_DOCUMENT_RESOURCE_TERMINAL_FAILURE,
    STYLESHEET_DOCUMENT_RESOURCE_LOADED
} StylesheetDocumentResourceState;

/* A stylesheet response belongs to the document which requested it, not to
   an individual parser-blocking script checkpoint.  Keeping this small
   page-lifetime ledger prevents every subsequent closing script tag from
   refetching a failed URL, and pins successful immutable bodies even when
   the shared HTTP cache has to evict its own reference. */
typedef struct {
    char *url;
    char *response_url;
    char response_referrer_policy[STYLESHEET_REFERRER_POLICY_LIMIT];
    BrowserSharedBody *body;
    /* LZ4-compressed copy of `body` created post-commit so the page ledger
       no longer pins megabytes of uncompressed raw CSS text in RAM (nor pins
       the shared HTTP cache entry against eviction). Decompressed transiently
       only if a post-commit rebuild or @media change replays the sheet. */
    BrowserSharedBody *compressed_body;
    size_t length;
    size_t attempts;
    StylesheetDocumentResourceState state;
    bool final_retry_granted;
    /* True once this response has contributed rules to the sheet.  A
       media-mismatched or failed earlier reference may be promoted by a
       later matching duplicate during suffix continuation. */
    bool rules_applied;
    /* A <link rel=stylesheet> recorded this response, so a rebuild's
       reservation walk can find it; @import-only responses cannot be. */
    bool link_originated;
    /* Both the final response URL and the response's normalized
       Referrer-Policy are known.  Retained CSS is never reapplied without
       this pair because request-key/document-policy fallbacks can leak or
       resolve descendants against the wrong stylesheet. */
    bool response_provenance_known;
    /* Speculative responses are reusable only by a link with the same fetch
       mode and credentials.  In particular, a no-CORS preload must never
       satisfy a later crossorigin stylesheet request. */
    bool cors_validated;
    TilefinchCredentialsMode credentials;
    /* A style preload charged this response to the current pass's preload
       lane; the first active link that replays it takes over the charge. */
    bool preload_charged;
    size_t preload_charge;
    /* The response reached its byte cap; only its complete rules (the
       stylesheet_complete_rules_prefix of the received bytes) are retained
       and applied. */
    bool truncated;
} StylesheetDocumentResource;

/* Filters of class, id and tag tokens; powers of two. A utility sheet leaves
   out rules for thousands of tokens, and a filter that they fill answers
   yes to any token, each time for the price of reading the sheets again. */
#define STYLESHEET_SELECTOR_TOKEN_BLOOM_WORDS 256u
#define STYLESHEET_PRIORITY_TOKEN_BLOOM_WORDS 128u
#define STYLESHEET_DROPPED_TOKEN_BLOOM_WORDS 512u

typedef struct {
    Budget *budget;
    /* The top-level page's URL when this is a child frame's ledger, the
       site its requests' cookies are judged by; NULL: the document's own. */
    const char *top_level_url;
    /* The document origin's type is authority, not something recoverable
       from document_url. Once bound, every retained response and failure
       in this ledger belongs to the same opaque or tuple-origin principal. */
    bool initiator_opaque;
    bool request_authority_bound;
    StylesheetDocumentResource items[STYLESHEET_DOCUMENT_RESOURCE_LIMIT];
    /* Completion belongs to the link, not just its shared response URL:
       media and integrity can admit one preload while refusing another. */
    struct {
        lxb_dom_node_t *element;
        StylesheetDocumentResourceState state;
    } style_preloads[STYLESHEET_DOCUMENT_RESOURCE_LIMIT];
    size_t style_preload_count;
    size_t count;
    /* Failed URLs the full ledger above cannot hold (a page with more
       distinct stylesheet URLs than the ledger): their attempts, by URL
       hash, so every parser checkpoint rebuild does not refetch them. */
    struct {
        uint64_t url_hash;
        uint8_t attempts;
        bool terminal;
    } overflow_failures[STYLESHEET_OVERFLOW_FAILURE_LIMIT];
    size_t overflow_failure_count;
    size_t retained_body_hits;
    size_t transient_retries;
    size_t transient_failures;
    size_t terminal_failures;
    size_t retry_suppressed;
    size_t final_retry_grants;
    size_t pressure_serializations;
    /* Responses cut at their byte cap and applied up to their last complete
       rule, with the bytes received and the bytes kept. */
    size_t truncated;
    size_t truncated_received_bytes;
    size_t truncated_applied_bytes;
    /* A generated theme registry can be discovered during the viewport-first
       pass and referenced by href links in a later parser continuation. Keep
       the bounded selection beside the page-lifetime response ledger so each
       continuation applies the same author choice and resource budget. */
    uint64_t alternate_theme_hashes[STYLESHEET_ALTERNATE_THEME_LIMIT];
    bool alternate_theme_active[STYLESHEET_ALTERNATE_THEME_LIMIT];
    size_t alternate_theme_count;
    bool alternate_theme_selection_valid;
    /* Parser checkpoints may have to sample a large utility sheet before
       the body exists. The authoritative pass flips this fact, then rebuilds
       once from retained bodies if an early sample was taken. */
    bool selector_census_complete;
    bool final_resample_required;
    bool final_resample_completed;
    /* Late inserted class/tag/id tokens can make a sampled large source
       relevant. Fixed metadata and eight optional transactional retries keep
       this recovery bounded without reloading CSS on ordinary mutations. */
    uint32_t sampled_selector_tokens[STYLESHEET_SELECTOR_TOKEN_BLOOM_WORDS];
    uint32_t dropped_large_source_tokens[STYLESHEET_DROPPED_TOKEN_BLOOM_WORDS];
    uint8_t dynamic_selector_resamples;
    bool sampled_large_source;
    bool dropped_large_source_tracked;
    bool dropped_large_source_by_ceiling;
} StylesheetDocumentResources;

typedef struct {
    size_t discovered;
    size_t attempted;
    size_t loaded;
    size_t failed;
    size_t skipped_limit;
    /* Source bytes whose parse working set would consume the layout reserve.
       These are deliberately omitted from the cascade rather than turning an
       optional author sheet into a page-level allocation failure. */
    size_t skipped_pressure;
    size_t skipped_media;
    /* Declarative theme registries can point at several mutually-exclusive
       sheets. Only the document-selected variant consumes the PSP's bounded
       stylesheet count, byte, and connection budgets. */
    size_t skipped_alternate_theme;
    size_t duplicate;
    size_t cache_hits;
    size_t compiled_fragment_hits;
    size_t compiled_fragment_misses;
    size_t compiled_fragment_stores;
    size_t compiled_fragment_rules_reused;
    size_t compiled_fragment_bytes;
    size_t parsed_ir_hits;
    size_t parsed_ir_misses;
    size_t parsed_ir_stores;
    size_t parsed_ir_operations_reused;
    size_t parsed_ir_bytes;
    size_t retained_body_hits;
    size_t transient_retries;
    size_t transient_failures;
    size_t terminal_failures;
    size_t retry_suppressed;
    size_t final_retry_grants;
    size_t pressure_serializations;
    size_t truncated;
    size_t truncated_received_bytes;
    size_t truncated_applied_bytes;
    size_t imports_discovered;
    size_t imports_loaded;
    size_t imports_skipped_conditions;
    size_t imports_skipped_depth;
    size_t bytes;
    /* <link rel=preload as=style> responses: a separate, smaller lane so
       optional hints never refuse an active stylesheet. A matching active
       link moves the charge to attempted/bytes. */
    size_t preload_attempted;
    size_t preload_bytes;
    size_t rules_added;
    size_t variables_added;
    size_t batches;
    size_t first_batch_loaded;
    size_t deadline_cancelled;
    bool deadline_exceeded;
    uint64_t elapsed_ms;
    uint64_t max_slice_us;
    size_t work_units;
    size_t max_slice_work_units;
    size_t cooperative_yields;
} ExternalStylesheetStats;

typedef struct {
    size_t declarations_discovered;
    size_t sources_discovered;
    size_t attempted;
    size_t loaded_faces;
    size_t failed;
    size_t unsupported;
    size_t skipped_limit;
    size_t duplicate_sources;
    size_t cache_hits;
    size_t encoded_bytes;
    size_t retained_encoded_bytes;
    size_t deadline_cancelled;
    bool deadline_exceeded;
    uint64_t elapsed_ms;
} ExternalFontStats;

/* One-request, page-local continuation for fallback-first web fonts.  The
   fetch scheduler owns request strings and response storage; this cursor
   retains no encoded body and is therefore fixed-size regardless of page
   complexity. */
typedef struct {
    size_t next_source;
    size_t pending_source;
    /* The pending source's text, which names it when slots change. */
    const char *pending_reference;
    uint64_t request_id;
    double started_ms;
    double deadline_ms;
    uint64_t required_faces;
    uint64_t preferred_faces;
    /* The face behind a STYLE_SCRIPT_FONT_SCHEME source, NULL when it is
       gone. Set after fonts_external_loader_begin(). */
    const FontFace *(*script_face)(const void *opaque, uint32_t number);
    const void *script_faces;
    bool usage_filter;
    bool cancelled;
    bool active;
} ExternalFontLoader;

/* A borrowed native canvas surface. It is held by value in its resource, so
   a table or resource copied to new storage keeps a valid record; the table
   holds no record a resource could point into. pixels is NULL when the
   resource has none. */
typedef struct ImageCanvasNativeSurface {
    const unsigned char *pixels;
    size_t stride;
    uint32_t epoch;
    bool authoritative;
} ImageCanvasNativeSurface;

/* The most entries a display-indexed image table tracks (one per image node,
   shared-source aliases included). */
#define IMAGE_TRACKED_NODE_LIMIT 192u
/* Detached script images have no byte-sized display list indices. */
#define IMAGE_PRELOAD_SLOT_LIMIT 512u
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
static inline size_t image_large_preload_limit(const Budget *budget, size_t bytes)
{
    if (bytes < 16u * 1024u * 1024u || budget->limit < 128u * 1024u * 1024u)
        return 0;
    size_t count = bytes / (64u * 1024u);
    return count < IMAGE_PRELOAD_SLOT_LIMIT ? count : IMAGE_PRELOAD_SLOT_LIMIT;
}
#endif
/* Leave room for aliases at device budgets. Larger views can spend one
   more attempt per additional MiB, never more than the byte-indexed table. */
static inline size_t image_attempt_limit(const Budget *budget)
{
    size_t mib = budget ? budget->limit / (1024u * 1024u) : 0;
    size_t count = mib <= 32u ? 128u : 128u + (mib - 32u);
    return count < IMAGE_TRACKED_NODE_LIMIT ? count : IMAGE_TRACKED_NODE_LIMIT;
}
/* A table's image work (ExternalImageStats.work) may reach this many times
   its image count before replaced images stop returning their slots. Eight
   lets every image of the count (24 on the PSP) be replaced seven times by
   a fresh download or decode: 192 on the PSP, the tracked-node table's size.
   Past it, each further replacement keeps its slot, so a page cycling new
   or failing sources starts at most one count more. */
#define IMAGE_SWAP_WORK_FACTOR 8u
/* Elements above a node whose inherited style can be resolved by itself. */
#define IMAGE_SUBTREE_ANCESTOR_LIMIT 64u

typedef enum {
    /* Stretched, or not an inline SVG. */
    IMAGE_SVG_BOX_STRETCHED,
    /* No viewBox, a size in pixels: drawn at that size and cut. */
    IMAGE_SVG_BOX_CUT,
    /* No viewBox, a size layout decides: drawn again for the box. */
    IMAGE_SVG_BOX_FOLLOWED,
    /* A viewBox: its ratio stays. */
    IMAGE_SVG_BOX_RATIO
} ImageSvgBox;

typedef struct ImageResource {
    lxb_dom_node_t *node;
    uint64_t url_hash;
    /* Hash of the authored source token. Unlike url_hash this distinguishes
       multiple CSS paint layers attached to the same element while keeping
       the retained resource fixed-size. */
    uint64_t source_hash;
    unsigned char *pixels;
    /* Non-NULL when pixels are an immutable session-cache lease, or an
       inline-SVG raster shared between tables (shared_svg_raster). Each
       resource with owns_pixels holds one reference and releases it;
       aliases merely borrow. */
    BrowserSharedBody *pixel_body;
    unsigned char *encoded;
    BrowserSharedBody *encoded_body;
    size_t encoded_length;
    int source_width;
    int source_height;
    int width;
    int height;
    bool is_mask;
    bool is_background;
    /* Mutable page-authored canvas snapshots use the same bounded decoded
       surface path as images, but are never refetched or colour-remapped. */
    bool is_canvas;
    /* Every pixel's alpha is 255, so publication never rescans the RGBA
       surface per frame. Opaque WebGL forces every resolved pixel opaque;
       a 2D commit keeps the bit exact by scanning only what it changed. */
    bool canvas_opaque;
    bool canvas_premultiplied;
    bool canvas_2d_snapshot; /* Reproducible from the 2D context, unlike WebGL. */
    /* 2D only, while canvas_opaque is false: 1 + the index of a pixel known
       to be translucent, or 0 when none is known. A commit that leaves that
       pixel alone needs no scan to stay translucent. */
    uint32_t canvas_translucent_pixel;
    /* A PSP WebGL surface may remain authoritative in EDRAM until normal
       painting consumes it. The page-owned RGBA allocation remains the
       bounded fallback/readback store; the borrowed pixels are never freed
       by ImageResources and are trusted only for their matching display
       epoch. */
    ImageCanvasNativeSurface canvas_native;
    /* WebGL only (images_canvas_frame_hold): a frame is being drawn, flushed
       in parts inside one task. Until the flush that ends it, painters show
       canvas_held_frame instead of the drawing buffer: the last complete
       frame, copied when this one began, or nothing while it is NULL (no
       frame has been completed yet). The storage is ImageResources'. */
    bool canvas_frame_open;
    bool canvas_frame_published;
    /* Non-preserved software WebGL: 1 awaits paint, 2 is cleared for
       subsequent drawing/readback. The last painted pixels stay available
       to the compositor until the next complete frame. */
    uint8_t canvas_webgl_discard;
    /* A source mutation retired this IMG request. Its old pixels may still
       paint, but don't complete the new request until publication. */
    bool request_replaced;
    const unsigned char *canvas_held_frame;
    /* A no-CORS image whose final response origin differs from the owning
       document may be painted, but it taints any canvas that consumes it. */
    bool cross_origin;
    /* Its admission spent no slot of the image count: an admitted SVG
       reused without a fetch or decode, or a short data: URL. Retiring it
       returns none. */
    bool count_exempt_surface;
    /* Publishing this resource dropped its element's failure record for the
       same source; a rollback that discards it restores the record. */
    bool recovered_failure;
    /* An SVG whose root gives no width and height, only a viewBox: it has
       a ratio but no natural size. An auto-sized background or mask layer
       contains that ratio in its area (layout_image_auto_size), and
       source_width x source_height is only the viewBox's size. It sits
       in the alignment gap before pseudo. */
    bool no_natural_size : 1;
    /* An SVG with a viewBox keeps the ratio of its picture in a box of
       another shape, unless its root asks to be stretched. */
    bool keeps_ratio : 1;
    /* An inline SVG drawn without something it names (a <use>, a gradient):
       it is drawn again when the page adds SVG content with an id. */
    bool lacks_definition : 1;
    /* Drawn again for the shape of one box, so its url_hash no longer names
       its picture. */
    bool drawn_for_box : 1;
    /* How an inline SVG meets a box of another size (ImageSvgBox). */
    unsigned char svg_box : 2;
    /* The picture of an IMAGE_SVG_BOX_CUT with overflow:visible is
       full_width x full_height and starts this far left of and above its
       box, in CSS pixels. */
    bool svg_overflows : 1;
    int16_t svg_left, svg_above;
    PseudoElement pseudo;
    bool owns_pixels;
    bool owns_encoded;
    /* Set only inside a refresh's replacement table: the pixels are an
       unchanged inline-SVG raster borrowed from the outgoing table. The
       refresh commit verifies the lender is still present, hands ownership
       over when the lender retires, and clears the bit. */
    bool borrows_previous;
    /* The pixels were handed in by a producer outside the loader (a video
       decoder or a frame snapshot), which keeps writing to them. A priority
       load rolling back its own suffix keeps such an entry. */
    bool adopted_surface;
    /* An inline-SVG raster at its source size whose pixel_body a loading
       preview's table and the committed page's can both hold (see
       images_lend_preview_rasters); it is lendable like a plain one. */
    bool shared_svg_raster;
    /* Display retargeting (src/image_retarget.c) once layout knows the
       painted size: the decoded size before the first retarget (zero until
       then; the surface never grows past it) and IMAGE_RETARGET_* state. */
    uint8_t retarget_flags;
    int full_width;
    int full_height;
} ImageResource;

/* The surface was reduced to its painted size. */
#define IMAGE_RETARGET_SHRUNK UINT8_C(1)
/* It was restored after a reduction; it is never reduced again, so
   alternating responsive layouts cost at most one reduction and one decode. */
#define IMAGE_RETARGET_GROWN UINT8_C(2)
/* Unpainted: the pixels were released and the encoded bytes kept. */
#define IMAGE_RETARGET_DROPPED UINT8_C(4)
/* Page script read the pixels (canvas drawImage, WebGL texImage2D); they
   stay at full resolution. */
#define IMAGE_RETARGET_PINNED UINT8_C(8)
/* A decode failed for good; the surface is left alone. */
#define IMAGE_RETARGET_REFUSED UINT8_C(16)
/* The encoded bytes are SVG markup (a response, a data: body, a referenced
   symbol or an inline <svg> serialization): decoding rasterizes them at the
   resource's width x height, which may be above its first raster's size. */
#define IMAGE_RETARGET_VECTOR UINT8_C(32)
/* With DROPPED: a load left it encoded for the layout that follows, which
   decodes it at its painted size before that layout is painted
   (images_retarget_decode_awaiting). */
#define IMAGE_RETARGET_AWAITING_LAYOUT UINT8_C(64)
/* With DROPPED: a large SVG waiting for a nearby paint, or a distant
   ordinary raster temporarily yielded to the required layout. The latter
   can be rebuilt in idle work before the reader reaches it. */
#define IMAGE_RETARGET_DISTANT UINT8_C(128)

/* At most this many parsed SVG documents, holding this many budget bytes
   in all, wait in a table for the layout that rasterizes them. */
#define IMAGE_SVG_KEPT_PARSE_LIMIT 4u
#define IMAGE_SVG_KEPT_PARSE_BYTES (96u * 1024u)
struct ImageSvgParse;

/* At most this many elements are remembered for a raster that memory
   refused to decode (ImageResources.memory_refusals). */
#define IMAGE_MEMORY_REFUSAL_LIMIT 8u
#define IMAGE_SVG_LIMIT_RECALL 8u

typedef enum {
    IMAGE_CANVAS_COMMIT_REFUSED = 0,
    IMAGE_CANVAS_COMMIT_CREATED,
    IMAGE_CANVAS_COMMIT_UPDATED,
    IMAGE_CANVAS_COMMIT_RESIZED
} ImageCanvasCommitResult;

typedef struct {
    size_t discovered;
    size_t attempted;
    /* Attempts the image-count cap does not charge: small rasters that never
       touch the network (inline-SVG icons, short data: URLs). They remain in
       `attempted` and are still charged to the decoded/encoded byte quotas;
       the count cap applies to attempted - count_exempt. An element whose
       image is replaced or discarded returns its attempt, so this counts
       the slots live images and failures hold. */
    size_t count_exempt;
    /* Counted attempts that started a fetch or a decode (a decoded-cache
       hit starts neither), never returned; a full rebuild starts it afresh
       with the count. Once it reaches IMAGE_SWAP_WORK_FACTOR times the image
       count, a replaced or discarded image no longer returns its slot. */
    size_t work;
    size_t loaded;
    size_t failed;
    size_t unsupported;
    /* "name.jpg.webp"-style URLs rewritten to the original they name
       ("name.jpg"); other WebP URLs are fetched and decoded as written. */
    size_t compatible_format_rewrites;
    size_t skipped_limit;
    /* A document-wide continuation may fail after the first viewport has
       already loaded.  The loader retains that committed prefix and reports
       the bounded fallback here instead of discarding useful resources. */
    size_t priority_retained_on_failure;
    size_t duplicate;
    size_t cache_hits;
    size_t decoded_cache_hits;
    size_t encoded_bytes;
    size_t decoded_bytes;
    size_t downsampled;
    size_t largest_source_decode_bytes;
    size_t largest_target_decode_bytes;
    /* Measured: the largest working set (decoder allocations plus output)
       of one raster decode. */
    size_t largest_decode_working_bytes;
    size_t masks_loaded;
    size_t backgrounds_loaded;
    size_t deadline_cancelled;
    bool deadline_exceeded;
    uint64_t elapsed_ms;
    size_t fetch_failures_http_4xx;
    /* Last synchronous load declined a cooperation checkpoint. Kept across
       rollback so navigation must not mistake cancellation for pressure. */
    bool load_cancelled;
    size_t fetch_failures_http_5xx;
    size_t fetch_failures_timeout;
    size_t fetch_failures_cancelled;
    size_t fetch_failures_quota;
    size_t fetch_failures_transport;
    size_t progress_samples;
    size_t progress_events;
    size_t progress_bytes;
    size_t stalled_polls;
    size_t no_progress_cancelled;
    size_t no_progress_origin_cooldowns;
    size_t no_progress_origin_skipped;
    uint64_t maximum_no_progress_ms;
    uint64_t maximum_request_ms;
    uint64_t max_slice_us;
    uint64_t traversal_us;
    uint64_t style_resolve_us;
    uint64_t node_style_resolve_us;
    uint64_t pseudo_style_resolve_us;
    size_t node_style_cache_hits;
    size_t node_style_cache_misses;
    /* Elements whose ::before/::after candidates cannot supply an image and
       whose pseudo-element styles were therefore not resolved. */
    size_t discovery_prefilter_skips;
    size_t discovery_prefilter_checks;
    uint64_t admission_us;
    uint64_t admission_resolve_us;
    uint64_t admission_cache_us;
    uint64_t admission_context_us;
    uint64_t admission_enqueue_us;
    uint64_t scheduler_us;
    uint64_t finish_us;
    uint64_t drain_us;
    size_t work_units;
    size_t max_slice_work_units;
    size_t cooperative_yields;
    /* Inline <svg> rasterizations performed, and those a mutation-driven
       refresh satisfied from the outgoing table's identical raster. The
       timings are collected with the image profile. */
    size_t inline_svg_rasterized;
    size_t inline_svg_refresh_reused;
    /* Inline <svg> rasters taken over from a loading preview's table
       (images_lend_preview_rasters) instead of rasterized again. */
    size_t inline_svg_preview_reused;
    uint64_t inline_svg_serialize_us;
    uint64_t inline_svg_rasterize_us;
    /* inline_svg_rasterize_us split: markup parse, raster, and the
       decoder's cooperation hooks (inside the other two). */
    uint64_t inline_svg_parse_us;
    uint64_t inline_svg_raster_us;
    uint64_t inline_svg_cooperate_us;
    /* Nodes visited resolving inline <use> references by id. */
    size_t inline_svg_id_visits;
} ExternalImageStats;

/* The page quota counts charged attempts, not aliases or small inline
   surfaces. All additions (including retries) share the view ceiling. */
static inline size_t image_attempts_spent(const ExternalImageStats *stats)
{
    return stats->attempted > stats->count_exempt
        ? stats->attempted - stats->count_exempt : 0;
}

static inline size_t image_attempt_window(const Budget *budget,
                                          size_t base, size_t extra)
{
    size_t limit = image_attempt_limit(budget);
    return base >= limit || extra >= limit - base ? limit : base + extra;
}

typedef struct ImageResources {
    Budget *budget;
    ImageResource *items;
    size_t count;
    size_t capacity;
    void (*items_moved)(void *opaque, uintptr_t previous_base,
                        size_t previous_count);
    void *items_moved_opaque;
    struct {
        lxb_dom_node_t *node;
        void *values;
        int width;
        int height;
        bool has_depth;
        bool has_stencil;
    } canvas_depth[2];
    /* The last complete WebGL frame per canvas (canvas_held_frame), kept
       for reuse while the canvas lives. */
    struct {
        lxb_dom_node_t *node;
        unsigned char *pixels;
        size_t bytes;
    } canvas_held[2];
    ExternalImageStats stats;
    /* Display retargeting (src/image_retarget.c), never rolled back with
       the loader's stats. */
    struct {
        size_t scans;
        size_t shrinks;
        size_t grows;
        size_t drops;
        /* SVG markup rasterized again (a reduction or a restore). */
        size_t rasters;
        size_t deferred;
        size_t released_bytes;
        size_t restored_bytes;
        /* Large SVG rasters a load left unrasterized because a layout
           follows, released for distance from the reader, and rasterized
           again as the reader approached (by idle work or, when a scroll
           reached one first, before that frame). */
        size_t distant_deferred;
        size_t distant_releases;
        size_t distant_restores;
        size_t distant_input_restores;
        uint64_t us;
        /* The new pixels of a surface the last display step enlarged, or
           averaged down, while it was painted: they look better than what
           its painted tiles hold. Else NULL. */
        const unsigned char *repaint;
    } retarget;
    /* The last load's decoded quota (stats.decoded_bytes), which display
       retargeting keeps to when it grows a surface; zero for none. */
    size_t decoded_limit;
    /* Bounded, generation-keyed display-size scan, owned by this table. */
    struct ImageRetargetPlan *retarget_plan;
    /* Parses of large SVG backgrounds a load left for the layout that
       follows (IMAGE_RETARGET_AWAITING_LAYOUT), each by the markup it was
       parsed from, so that layout rasterizes them without parsing them
       again (see tilefinch/image_retarget.h). */
    struct {
        const void *identity;
        struct ImageSvgParse *parse;
    } svg_parses[IMAGE_SVG_KEPT_PARSE_LIMIT];
    size_t svg_parse_bytes;
    /* <img> elements whose source failed for good while loading into this
       table: a fetch error, a refused or invalid request, or bytes no
       decoder takes. Script fires their error event once the table is
       published (script_runtime_set_images). Each names the source hash
       (image_current_source_hash) it failed for, so a newer source is not
       blamed; one per element, at most IMAGE_TRACKED_NODE_LIMIT. A record
       is dropped once the table publishes a resource for the same element
       and source (a successful retry). A rebuilt table takes them over, and
       no walk of the document requests such a source again. */
    struct ImageFailure {
        lxb_dom_node_t *node;
        /* failure_serial when noted; a rolled-back load drops the records
           noted since it began. It fills the PSP's alignment gap before
           the hash. */
        uint32_t serial;
        uint64_t source_hash;
        /* The failed attempt spent a slot of the image count, which a
           change of the element's source can return. */
        bool charged;
    } *failures;
    size_t failure_count;
    size_t failure_capacity;
    uint32_t failure_serial;
    /* Elements whose fetched raster the Budget refused to decode (the
       decode's working memory did not fit). Such an element has no entry
       and no failure, so every look at the reader's position fetched it
       again. Each record holds the free Budget bytes another try needs:
       the refused allocation's charge plus the temporary request memory
       reclaimed at teardown. The oldest record gives way to a new one. */
    struct ImageMemoryRefusal {
        const lxb_dom_node_t *node;
        size_t retry_free_bytes;
    } memory_refusals[IMAGE_MEMORY_REFUSAL_LIMIT];
    uint8_t memory_refusal_next;
    /* SVG responses refused after fetching are neither loaded nor failed.
       Suppress the same refusal until its limiting resource (Budget or
       decoded quota) improves. If target sizing can help, a different
       paint target may also retry. The oldest record gives way to a new
       one. */
    struct ImageSvgLimitRecall {
        uint64_t url_hash;
        size_t retry_room;
        uint32_t target_key;
        bool budget_limited;
    } svg_limit_recalls[IMAGE_SVG_LIMIT_RECALL];
    uint8_t svg_limit_recall_next;
    bool priority_staged;
    /* Lent for one pass of loading (images_set_layout_boxes): element boxes
       from the page's last layout, so a CSS background raster is decoded at
       the size that layout paints it rather than at its source size. NULL
       when no layout is known. */
    struct ImageLayoutBoxes *layout_boxes;
    /* Lent for one pass of loading (images_lend_preview_rasters): the inline
       SVG rasters a loading preview drew, which this table's loads share
       instead of rasterizing the same markup again. Never kept: a table
       emptied or rebuilt drops it. */
    const struct ImageResources *preview_rasters;
    /* As StylesheetDocumentResources' top_level_url, for a child frame's
       table. */
    const char *top_level_url;
    /* Bound request authority for every network-backed surface in this
       table. Opaque origins retain their nominal URL only for resolution. */
    bool initiator_opaque;
    bool request_authority_bound;
    bool load_requested;
#ifdef TILEFINCH_LARGE_IMAGE_PRELOADS
    /* Only set on the detached loader's private, non-display table. */
    uint16_t preload_limit;
    uint16_t preload_clock;
#endif
} ImageResources;

/* A layout's element boxes lent to image loading (tilefinch/layout.h). */
typedef struct ImageLayoutBoxes ImageLayoutBoxes;

/* Alias insertion can outgrow the bounded resource table after a layout has
   retained pointers into it. Keep the previous table alive until that layout
   has rebound its pointers, then release only the table allocation (the
   copied ImageResource ownership remains with ImageResources.items). */
typedef struct {
    ImageResource *previous_items;
    size_t previous_count;
    size_t aliased;
} ImageAliasResult;

#define IMAGE_PRIORITY_KIND_DOCUMENT UINT8_C(0)
#define IMAGE_PRIORITY_KIND_MASK UINT8_C(1)
#define IMAGE_PRIORITY_KIND_BACKGROUND UINT8_C(2)
#define IMAGE_PRIORITY_KIND_LINKED_VIDEO UINT8_C(3)
/* A script preloader selects srcset against the viewport, while retaining
   only a tiny raster until pixels are actually requested by script/layout. */
#define IMAGE_PRIORITY_KIND_PRELOAD UINT8_C(4)

/* Exact resource identity retained by a transient bounded layout.  CSS
   source pointers are interned in the page stylesheet; document-image
   targets leave source NULL so srcset selection remains the image loader's
   responsibility. */
typedef struct {
    lxb_dom_node_t *node;
    const char *source;
    /* Optional native weak handle for a mutable page's retained idle queue.
       Zero denotes the existing immutable/static-layout contract. */
    long weak_handle;
    /* Authoritative visual-pixel box from a bounded layout. Zero means the
       loader must retain its ordinary viewport/source policy. For a
       single-layer element background (background_sized) it is instead the
       element's border box in CSS pixels, the area its tile is sized in. */
    uint16_t display_width;
    uint16_t display_height;
    uint8_t kind;
    uint8_t pseudo;
    /* Continuation-local failure state travels with the target when the
       remaining queue is re-ranked after a scroll. These bytes occupy the
       structure's existing alignment tail on both PSP and host builds. */
    uint8_t retry_count;
    uint8_t retry_delay;
    /* A single-layer element background as the recording layout sizes it:
       its background-size and fit (layout_background_raster_size), so the
       loader decodes one painted tile rather than a viewport-wide copy. */
    uint16_t background_size_width;
    uint16_t background_size_height;
    uint8_t background_size_flags;
    uint8_t background_fit;
    bool background_sized;
    /* Stock detached preloads need no eager bitmap above the canvas import cap. */
    bool stock_preload;
} ImagePriorityTarget;

_Static_assert(
    sizeof(ImagePriorityTarget) == 2u * sizeof(void *) + sizeof(long) + 16u,
    "deferred image targets retain one bounded native weak identity");

typedef enum {
    IMAGE_PRIORITY_LOAD_PENDING = 0,
    IMAGE_PRIORITY_LOAD_COMPLETE,
    IMAGE_PRIORITY_LOAD_FAILED
} ImagePriorityLoadStatus;

#define IMAGE_PRIORITY_LOAD_BATCH_LIMIT 2u

static inline int image_resource_intrinsic_width(const ImageResource *image)
{
    return image == NULL ? 0
        : (image->source_width > 0 ? image->source_width : image->width);
}

static inline int image_resource_intrinsic_height(const ImageResource *image)
{
    return image == NULL ? 0
        : (image->source_height > 0 ? image->source_height : image->height);
}

typedef enum {
    IMAGE_DECODE_SUCCEEDED = 0,
    IMAGE_DECODE_DETERMINISTIC_FAILURE,
    IMAGE_DECODE_TRANSIENT_FAILURE
} ImageDecodeStatus;

bool stylesheet_mime_matches(const char *content_type);

/* Upper estimate of the Budget bytes that parsing `css` adds to a sheet,
   including its share of the rule index built on first use. Stylesheet
   admission compares it, plus a layout reserve, with the remaining Budget.
   Computed by one allocation-free pass over the text. */
size_t stylesheet_source_cost_estimate(const char *css, size_t length);

/* For a response truncated at its byte cap: the length of the prefix that
   ends with the last complete top-level rule, at-rule block or statement.
   Anything after it (a half rule, an unclosed @media/@supports block, an
   unterminated string or comment) is unfinished and must not be parsed. */
size_t stylesheet_complete_rules_prefix(const char *css, size_t length);
/* The scanner behind it, one top-level statement at a time: true with
   *offset moved just past the next complete statement, or false when the
   input ends first, with *open_blocks (optional) set to the number of blocks
   the unfinished tail left open. */
bool stylesheet_next_statement(const char *css, size_t length,
                               size_t *offset, size_t *open_blocks);

/* Shared staging admission for authoritative styles and their preloads.
   Existing page/source ceilings stay in force; in_flight_bytes, the sum of
   the response bounds of the stylesheet requests in flight (script and
   other requests do not count), reserves the same worst-case parse/staging
   headroom in either lane. */
size_t stylesheets_in_flight_add(size_t in_flight_bytes, size_t request_bytes);
size_t stylesheets_response_byte_limit(const Budget *budget,
    size_t single_limit, size_t remaining, size_t in_flight_bytes);

bool stylesheets_load_external(const PocDocument *document, Stylesheet *sheet,
                               Budget *budget, const char *base_url,
                               size_t maximum_count,
                               size_t maximum_total_bytes,
                               size_t maximum_single_bytes,
                               long timeout_ms,
                               FetchScheduler *scheduler,
                               BrowserSession *session,
                               ExternalStylesheetStats *stats);
bool stylesheets_load_external_tracked(
    const PocDocument *document, Stylesheet *sheet, Budget *budget,
    const char *base_url, size_t maximum_count,
    size_t maximum_total_bytes, size_t maximum_single_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    StylesheetDocumentResources *resources,
    ExternalStylesheetStats *stats);
/* Context-preserving variants separate the document's resolution base from
   its actual URL/security context.  External sheets and imports retain their
   own final response URL and normalized response Referrer-Policy for child
   CSS requests. */
bool stylesheets_load_external_with_context(
    const PocDocument *document, Stylesheet *sheet, Budget *budget,
    const char *base_url, const char *document_url,
    const char *document_referrer_policy, size_t maximum_count,
    size_t maximum_total_bytes, size_t maximum_single_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    ExternalStylesheetStats *stats);
bool stylesheets_load_external_tracked_with_context(
    const PocDocument *document, Stylesheet *sheet, Budget *budget,
    const char *base_url, const char *document_url,
    const char *document_referrer_policy, size_t maximum_count,
    size_t maximum_total_bytes, size_t maximum_single_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    StylesheetDocumentResources *resources,
    ExternalStylesheetStats *stats);
/* The direct-child variant preserves a sandboxed document's unique opaque
   origin while retaining its nominal URL for resolution and referrers. */
bool stylesheets_load_external_tracked_with_origin_context(
    const PocDocument *document, Stylesheet *sheet, Budget *budget,
    const char *base_url, const char *document_url,
    const char *document_referrer_policy, bool initiator_opaque,
    size_t maximum_count, size_t maximum_total_bytes,
    size_t maximum_single_bytes, long timeout_ms, FetchScheduler *scheduler,
    BrowserSession *session, StylesheetDocumentResources *resources,
    ExternalStylesheetStats *stats);
/* A sliced stylesheet pass: with `deferral` (minimum_bytes nonzero) the
   loaders below parse no external sheet of at least minimum_bytes (and
   below the large-source policy size) in place. They fetch, account and
   record it as usual, start a StyleCssSlicedParse for it, and stop the
   pass right after it, so later sources keep their cascade order. The
   caller steps the parse to completion, then appends the remaining
   sources (from the node after `element`) with the suffix loader. Links
   are fetched one at a time in such a pass; it is meant for sheets whose
   responses have already settled. Adopted sheets are never processed in a
   pass that stopped. A pass that stops leaves its rule batch open; the
   deferred parse and later sliced suffix passes continue in it, and the
   caller ends it (stylesheet_end_rule_batch) once the sheet is complete. */
typedef struct {
    size_t minimum_bytes;
    StyleCssSlicedParse *parse;
    BrowserSharedBody *body;
    unsigned char *copy;
    uint32_t *priority_token_bloom;
    uint32_t *selector_token_bloom;
    StylesheetDocumentResources *document_resources;
    Budget *budget;
    Stylesheet *sheet;
    /* The <link> or <style> whose sheet is being parsed. */
    lxb_dom_node_t *element;
    size_t rules_before;
    size_t variables_before;
    bool large_source;
    bool large_dropped_before;
    /* Cached DOM selector-token blooms reused across sliced suffix passes
       while the parser-paused document is immutable. */
    bool cached_bloom_valid;
    bool cached_selector_census_complete;
    const lxb_dom_node_t *cached_bloom_root;
    uint32_t cached_priority_bloom[STYLESHEET_PRIORITY_TOKEN_BLOOM_WORDS];
    uint32_t cached_selector_bloom[STYLESHEET_SELECTOR_TOKEN_BLOOM_WORDS];
} StylesheetParseDeferral;
bool stylesheets_load_external_sliced(
    const PocDocument *document, Stylesheet *sheet, Budget *budget,
    const char *base_url, const char *document_url,
    const char *document_referrer_policy, size_t maximum_count,
    size_t maximum_total_bytes, size_t maximum_single_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    StylesheetDocumentResources *resources,
    ExternalStylesheetStats *stats, StylesheetParseDeferral *deferral);
/* The suffix loader of a sliced pass. `consumed` receives how many of
   `nodes` were processed: all of them, or through the one whose parse was
   deferred. */
bool stylesheets_append_ordered_suffix_sliced(
    Stylesheet *sheet, Budget *budget, lxb_dom_node_t *const *nodes,
    size_t node_count, const char *base_url, const char *document_url,
    const char *document_referrer_policy,
    const TilefinchContentSecurityPolicy *content_security_policy,
    size_t maximum_count,
    size_t maximum_total_bytes, size_t maximum_single_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    StylesheetDocumentResources *resources,
    ExternalStylesheetStats *stats, StylesheetParseDeferral *deferral,
    size_t *consumed);
/* Steps a deferred parse; DONE adds its rules to `stats`. */
StyleCssSliceResult stylesheet_parse_deferral_step(
    StylesheetParseDeferral *deferral, uint64_t deadline_us,
    ExternalStylesheetStats *stats);
/* Ends any deferred parse (finished or not) and frees its source. */
void stylesheet_parse_deferral_release(StylesheetParseDeferral *deferral);
/* Extends an already ordered author sheet with a newly parsed source-order
   suffix. Unlike the full loader this never resets prefix rules; links,
   inline blocks, and @imports still share the ordinary bounded fetch and
   document-resource machinery. */
bool stylesheets_append_ordered_suffix_with_context(
    Stylesheet *sheet, Budget *budget, lxb_dom_node_t *const *nodes,
    size_t node_count, const char *base_url, const char *document_url,
    const char *document_referrer_policy,
    const TilefinchContentSecurityPolicy *content_security_policy,
    size_t maximum_count,
    size_t maximum_total_bytes, size_t maximum_single_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    StylesheetDocumentResources *resources,
    ExternalStylesheetStats *stats);
/* Fetches and settles style preload links (rel=preload as=style, every
   node) through the same ledger, so their load or error event can be
   dispatched; the sheet's rules are untouched. */
bool stylesheets_settle_style_preloads_with_context(
    Stylesheet *sheet, Budget *budget, lxb_dom_node_t *const *nodes,
    size_t node_count, const char *base_url, const char *document_url,
    const char *document_referrer_policy,
    const TilefinchContentSecurityPolicy *content_security_policy,
    size_t maximum_count,
    size_t maximum_total_bytes, size_t maximum_single_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    StylesheetDocumentResources *resources,
    ExternalStylesheetStats *stats);
void stylesheet_document_resources_destroy(
    StylesheetDocumentResources *resources);
/* Compresses retained uncompressed CSS bodies (length >= 4 KiB) with LZ4 and
   releases the ledger's reference to the raw body. Returns bytes freed. */
size_t stylesheet_document_resources_compress_bodies(
    StylesheetDocumentResources *resources);
/* Copy a page's response ledger for a transactional presentation rebuild.
   Bodies are shared, URL/provenance storage is independently owned, and rule
   application is reset. Refusal leaves the source and empty destination intact. */
bool stylesheet_document_resources_copy_for_rebuild(
    StylesheetDocumentResources *destination,
    const StylesheetDocumentResources *source);
/* Retains one successfully fetched speculative stylesheet for the ordinary
   ordered loader. The caller supplies normalized response provenance; this
   function never parses or applies CSS. */
bool stylesheet_document_resources_retain(
    StylesheetDocumentResources *resources, const char *request_url,
    const char *response_url, const char *response_referrer_policy,
    struct BrowserSharedBody *body, size_t length, bool cors_validated,
    TilefinchCredentialsMode credentials,
    const TilefinchResourceGrant *resource_grant);
/* Once the top-level response has left the transport, allow a URL which
   exhausted its transient parser-time attempts one last bounded retry. */
void stylesheet_document_resources_open_final_retry(
    StylesheetDocumentResources *resources);
/* Marks the current DOM as complete. Returns true only when an early large-
   sheet sample requires one ordered rebuild; all successfully retained
   sources are made eligible so that rebuild preserves cascade order. */
bool stylesheet_document_resources_prepare_complete_census(
    StylesheetDocumentResources *resources);
bool stylesheet_document_resources_prepare_complete_census_for_document(
    StylesheetDocumentResources *resources, const PocDocument *document);
bool stylesheet_document_resources_note_dynamic_tokens(
    StylesheetDocumentResources *resources, lxb_dom_node_t *root,
    bool subtree);
/* Whether the sheet a link's href names has had its rules applied (the
   ordered loaders apply one URL once; a later reference is a duplicate). */
bool stylesheet_document_resources_link_applied(
    const StylesheetDocumentResources *resources, const char *base_url,
    const char *href, size_t href_length);
/* An address a sheet reference may hold: a data: URL up to this long, any
   other up to 2048 bytes. */
#define STYLESHEET_DATA_URL_LIMIT (256u * 1024u)
#define STYLESHEET_REFERENCE_SIZE 4096u

/* The absolute address of a <link>'s or an @import's sheet, the name the
   ledger, its events and the deduplication know it by. A data: URL, which
   may hold the whole sheet, is named by its length and hash instead. */
bool stylesheet_resolve_reference(const char *base_url, const char *reference,
                                  size_t length,
                                  char output[STYLESHEET_REFERENCE_SIZE]);

/* Resolve a link's bounded href against its document base and return the
   transport ledger state. Present-but-invalid href values are deterministic
   terminal failures, allowing DOM event dispatchers to settle them without
   inventing a second URL parser. A missing href remains EMPTY. */
StylesheetDocumentResourceState stylesheet_document_resources_link_state(
    const StylesheetDocumentResources *resources, const char *base_url,
    const char *href, size_t href_length);

/* Loads at most one regular and one bold face per bounded stylesheet family.
   Page font failure is always nonfatal: CSS falls back to its encoded generic
   family. Requests use anonymous CORS semantics and deliberately bypass the
   generic HTTP cache until it can retain font-CORS and redirect provenance.
   Successfully decoded faces remain page-local for repeated layout/raster. */
bool fonts_load_external(Stylesheet *sheet, Budget *budget,
                         const char *document_base_url,
                         const char *document_url,
                         const char *referrer_policy,
                         size_t maximum_attempts,
                         size_t maximum_total_encoded_bytes,
                         size_t maximum_single_encoded_bytes,
                         size_t maximum_face_backend_bytes,
                         long timeout_ms, FetchScheduler *scheduler,
                         BrowserSession *session,
                         const TilefinchContentSecurityPolicy *csp,
                         ExternalFontStats *stats);
/* Initializes discovery without issuing network traffic.  Each subsequent
   step enqueues or settles at most one request and may decode at most one
   face.  This lets navigation paint generic fallback text before font I/O,
   then relayout only after a usable face arrives. */
bool fonts_external_loader_begin(ExternalFontLoader *loader,
                                 Stylesheet *sheet, long timeout_ms,
                                 ExternalFontStats *stats);
bool fonts_external_loader_step(
    ExternalFontLoader *loader, Stylesheet *sheet, Budget *budget,
    const char *document_base_url, const char *document_url,
    const char *referrer_policy, size_t maximum_attempts,
    size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes,
    size_t maximum_face_backend_bytes, FetchScheduler *scheduler,
    BrowserSession *session, const TilefinchContentSecurityPolicy *csp,
    ExternalFontStats *stats,
    unsigned maximum_wait_ms, bool *face_loaded);
/* Loads the faces script made that have a slot, whose bytes are here, so that
   the next layout has them. True when there was one. */
bool fonts_external_loader_take_script_faces(
    ExternalFontLoader *loader, Stylesheet *sheet, Budget *budget,
    size_t maximum_face_backend_bytes, ExternalFontStats *stats);
void fonts_external_loader_cancel(ExternalFontLoader *loader,
                                  FetchScheduler *scheduler,
                                  ExternalFontStats *stats);
bool fonts_external_loader_pending(const ExternalFontLoader *loader);
/* Defer faces the layout does not use, but reconsider them after a later
   layout. Bit family_slot * TILEFINCH_WEB_FONT_WEIGHT_LIMIT + face_slot
   marks a face; preferred faces (a subset of the required ones) load first,
   and a required face that is not preferred loads only while a preferred
   face of its family is still missing. Standalone loaders retain
   declaration-order behavior until this is set. */
void fonts_external_loader_prioritize_faces(ExternalFontLoader *loader,
    Stylesheet *sheet, uint64_t required_faces, uint64_t preferred_faces);

bool images_load_external(const PocDocument *document, Stylesheet *stylesheet,
                          ImageResources *images,
                          Budget *budget, const char *base_url,
                          const char *document_url,
                          const char *referrer_policy,
                          size_t maximum_count,
                          size_t maximum_total_encoded_bytes,
                          size_t maximum_single_encoded_bytes,
                          size_t maximum_decoded_bytes,
                          long timeout_ms, FetchScheduler *scheduler,
                          BrowserSession *session);
/* The direct-child variant carries sandbox origin authority through fetch,
   response grants, caches, and the resulting canvas origin-clean state. */
bool images_load_external_with_origin_context(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, Budget *budget, const char *base_url,
    const char *document_url, const char *referrer_policy,
    bool initiator_opaque, size_t maximum_count,
    size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session);
/* Shares the retained computed-style cache used by provisional and
   authoritative layout. Image discovery can therefore consume preview work
   and seed the final layout instead of resolving the same cascade twice.
   The ordinary entry point remains available to embedders without layout
   retention. */
bool images_load_external_reusing_layout_styles(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, Budget *budget, const char *base_url,
    const char *document_url, const char *referrer_policy,
    size_t maximum_count, size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    struct LayoutReuseCache *style_cache, const FontSet *fonts,
    int viewport_width);
/* Same complete CSS/SVG traversal, optionally leaving ordinary <img> loads
   to an owner-supplied weak-handle queue. Does not defer stylesheet images. */
bool images_load_external_reusing_layout_styles_deferred(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, Budget *budget, const char *base_url,
    const char *document_url, const char *referrer_policy,
    size_t maximum_count, size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    struct LayoutReuseCache *style_cache, const FontSet *fonts,
    int viewport_width, bool defer_document_images);
/* images_destroy + images_load_external_reusing_layout_styles_excluding in
   one step, except that an inline SVG whose serialized markup is unchanged
   takes over its outgoing raster instead of being rasterized again. On
   failure the table is left destroyed, as the two-step form would. */
bool images_rebuild_external_reusing_rasters(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, Budget *budget, const char *base_url,
    const char *document_url, const char *referrer_policy,
    size_t maximum_count, size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    struct LayoutReuseCache *style_cache, const FontSet *fonts, int viewport_width,
    lxb_dom_node_t *const *deferred_nodes, size_t deferred_node_count);
/* Additive discovery excludes at most 128 live deferred targets. New nodes,
   CSS and SVG retain the authoritative traversal. Exclusion pointers are
   borrowed for this synchronous call and never dereferenced by the filter. */
bool images_load_external_reusing_layout_styles_excluding(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, Budget *budget, const char *base_url,
    const char *document_url, const char *referrer_policy,
    size_t maximum_count, size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    struct LayoutReuseCache *style_cache, const FontSet *fonts, int viewport_width,
    lxb_dom_node_t *const *deferred_nodes, size_t deferred_node_count);
/* Additive discovery as in images_load_external_reusing_layout_styles_excluding,
   walking only these connected subtrees. Each has at most
   IMAGE_SUBTREE_ANCESTOR_LIMIT element ancestors. */
bool images_load_external_within_subtrees(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, lxb_dom_node_t *const *roots, size_t root_count,
    Budget *budget, const char *base_url, const char *document_url,
    const char *referrer_policy, size_t maximum_count,
    size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    struct LayoutReuseCache *style_cache, const FontSet *fonts, int viewport_width,
    lxb_dom_node_t *const *deferred_nodes, size_t deferred_node_count);
/* Loads a bounded set of nodes already proven visible by provisional layout.
   A subsequent images_load_external() call remains authoritative and
   deduplicates these retained resources while discovering the rest of the
   document. */
bool images_load_external_priority_nodes(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, lxb_dom_node_t *const *nodes, size_t node_count,
    Budget *budget, const char *base_url, const char *document_url,
    const char *referrer_policy, size_t maximum_count,
    size_t maximum_total_encoded_bytes, size_t maximum_single_encoded_bytes,
    size_t maximum_decoded_bytes, long timeout_ms, FetchScheduler *scheduler,
    BrowserSession *session);
/* Transactionally refreshes exact resource-bearing nodes, including <img>,
   inline SVG, and CSS image/mask owners. Fetch/decode runs against a
   temporary table while the committed layout keeps its old surfaces; only a
   completed refresh swaps ownership into the page table. Per-image
   network/decode failures are soft and remove the stale surface, while
   structural allocation failure leaves the original table untouched and
   returns false. */
bool images_refresh_external_nodes(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, lxb_dom_node_t *const *nodes, size_t node_count,
    Budget *budget, const char *base_url, const char *document_url,
    const char *referrer_policy, size_t maximum_count,
    size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session);
/* Same transactional refresh, sharing the owner's already-invalidated style
   cache with additive discovery and final layout. Uses their canonical html
   inheritance root. The caller must invalidate mutation-dependent entries
   before calling, exactly as for complete image discovery. */
bool images_refresh_external_nodes_reusing_layout_styles(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, lxb_dom_node_t *const *nodes, size_t node_count,
    Budget *budget, const char *base_url, const char *document_url,
    const char *referrer_policy, size_t maximum_count,
    size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session,
    struct LayoutReuseCache *style_cache, const FontSet *fonts,
    int viewport_width);
/* Allocation-free rollback for trusted native DOM transactions. Removes
   resources owned by the exact nodes, transferring shared backing ownership
   to retained aliases before releasing anything. Their slots of the image
   count `maximum_count` go back while the table's work allows
   (ExternalImageStats.work); zero returns none. */
void images_discard_nodes(
    ImageResources *images, lxb_dom_node_t *const *nodes, size_t node_count,
    size_t maximum_count);
/* For a source change, forget only stale failure records and return their
   charged slots while work permits, without disturbing live resources. */
void images_discard_stale_failures(
    ImageResources *images, const Stylesheet *sheet, size_t maximum_count);
/* Whether this page has been, or now would be, refused an image by a bound
   the page cannot outgrow: the tracked-node table, the image count or a byte
   quota. Only then does an image's distance from the reader decide whether
   it is kept (images_evict_farthest). */
bool images_admission_scarce(
    const ImageResources *images, size_t maximum_count,
    size_t maximum_total_encoded_bytes, size_t maximum_decoded_bytes);
/* An <img> or inline <svg> entry a later admission can recreate from its
   element. Canvases, adopted surfaces, masks, backgrounds and generated
   images have no such path. */
bool image_resource_evictable(const ImageResource *image);
/* The entry `remap` marks as removed. */
#define IMAGE_EVICTED UINT8_MAX
_Static_assert(IMAGE_TRACKED_NODE_LIMIT < IMAGE_EVICTED,
               "an evicted entry's mark is not a table index");
/* Makes room for `slots` more entries and takes a byte quota back under its
   limit, by removing the entries with the largest `distances[i]` (one per
   entry; zero keeps an entry). Entries that only share a surface go first for
   slots. For bytes, all the entries showing a surface go together, as far away
   as the nearest of them; one that is kept keeps the surface. A shared surface
   passes to a retained entry; the last entry to show one returns its bytes and
   its attempt. May fall short when too few entries may be removed. The table's
   allocation stays put and survivors move down:
   `remap[i]` (one per entry) is each entry's new index or IMAGE_EVICTED, and
   every pointer into the table must be translated before it is read
   (layout_remap_image_resources). Returns the number removed; `*released`
   says whether any surface was freed. */
size_t images_evict_farthest(
    ImageResources *images, const uint32_t *distances, size_t slots,
    size_t maximum_total_encoded_bytes, size_t maximum_decoded_bytes,
    uint8_t *remap, bool *released);
/* Rasterize the inline <svg> elements `nodes` into `images` without any
   network: an SVG that is hidden, already tracked, a sprite sheet, or
   draws through an external sprite is skipped. For a load preview, whose
   layout already proved the slots visible. False only when an allocation
   was refused; the table is then rolled back to its state on entry.
   `*added` counts the new entries. */
bool images_rasterize_inline_svgs(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, lxb_dom_node_t *const *nodes, size_t node_count,
    Budget *budget, size_t maximum_decoded_bytes, size_t *added);
bool images_load_external_priority_targets(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, const ImagePriorityTarget *targets,
    size_t target_count, Budget *budget, const char *base_url,
    const char *document_url, const char *referrer_policy,
    size_t maximum_count, size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session);
/* One externally pumped document-image load. Admission, transport, and one
   decode completion are separate bounded calls, so an idle-work owner never
   waits for the network on the browser thread. The target and all URL/context
   pointers are borrowed from the page and must outlive the job. */
ImagePriorityLoadJob *images_priority_load_begin(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, const ImagePriorityTarget *target,
    Budget *budget, const char *base_url, const char *document_url,
    const char *referrer_policy, size_t maximum_count,
    size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session);
/* The same ownership transaction may admit two already-proven-visible
   targets. Both share one rollback snapshot; the first completed response is
   still decoded and publishable while transport advances the second. */
ImagePriorityLoadJob *images_priority_load_begin_batch(
    const PocDocument *document, Stylesheet *stylesheet,
    ImageResources *images, const ImagePriorityTarget *targets,
    size_t target_count, Budget *budget, const char *base_url,
    const char *document_url, const char *referrer_policy,
    size_t maximum_count, size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes, size_t maximum_decoded_bytes,
    long timeout_ms, FetchScheduler *scheduler, BrowserSession *session);
ImagePriorityLoadStatus images_priority_load_pump(
    ImagePriorityLoadJob *job);
/* Control whether completed raster responses in this batch decode eagerly
   into RGBA pixels or remain encoded-only until scrolled near the viewport. */
void images_priority_load_set_eager_decode(
    ImagePriorityLoadJob *job, bool eager);
/* Caller must first prove target node liveness. Checks src/srcset selection
   only after the document mutation generation changes. */
bool images_priority_load_sources_current(ImagePriorityLoadJob *job);
/* Advance the job's rollback boundary after the owner has successfully
   rebuilt layout around newly decoded pixels. */
void images_priority_load_commit_progress(ImagePriorityLoadJob *job);
size_t images_priority_load_target_count(const ImagePriorityLoadJob *job);
/* Whether the last pump took a response off the network or decoded one:
   work bounded by the batch's own pixels, not by the network. */
bool images_priority_load_progressed(const ImagePriorityLoadJob *job);
bool images_priority_load_contains_node(
    const ImagePriorityLoadJob *job, const lxb_dom_node_t *node);
/* Whether the job's raster decode occupies the process-wide JPEG decoder:
   submitted and not yet collected. A synchronous image load refuses while
   it does (images_decode_worker_wait_cancelled). */
bool images_priority_load_holds_decoder(const ImagePriorityLoadJob *job);
void images_priority_load_destroy(ImagePriorityLoadJob *job);
/* The page owns all published data and may already have moved. Cancel the
   job's private work without parking or rolling back its borrowed table. */
void images_priority_load_retire(ImagePriorityLoadJob *job);
/* Stop the process-wide PSP JPEG worker before its owning Budget is torn
   down. Navigation cancellation itself never waits for the worker: a stale
   completion is discarded by generation on a later browser-thread pump. */
bool images_decode_worker_shutdown(Budget *budget);
/* Browser-thread reap for a navigation-cancelled completion. False means a
   lower-priority decode is still running; callers never wait for it. */
bool images_decode_worker_reap_cancelled(Budget *budget);
/* Required synchronous resource replacement may yield for a cancelled
   worker tail, for at most two seconds. Never steals an active owner's job. */
bool images_decode_worker_wait_cancelled(Budget *budget);
/* Whether an inline <svg> draws anything itself: a shape, text, image,
   <use> or foreignObject outside the non-rendering containers (<defs>,
   <symbol>, gradients, patterns, clip paths, masks, markers, filters,
   metadata). Symbol and definition content renders only through <use>.
   Visits at most `visit_limit` nodes; when that bound cuts the walk short
   `*bounded_out` is set and the answer is not a proof either way. */
bool image_inline_svg_draws_content(lxb_dom_node_t *svg, size_t visit_limit,
                                    bool *bounded_out);
const ImageResource *images_find_node(const ImageResources *images,
                                      const lxb_dom_node_t *node);
/* Its current source failed: only a new source is worth another request. */
bool images_node_failed(const ImageResources *images,
                        const lxb_dom_node_t *node);
/* Whether `source` is the one that failed: an <img> whose recorded failure
   was another source (none, before its <noscript> fallback) may try it. */
bool images_node_source_failed(const ImageResources *images,
                               const lxb_dom_node_t *node,
                               const char *source, size_t length);
/* Memory refused its raster, and `free_bytes` free Budget bytes are not yet
   enough to try again (ImageResources.memory_refusals). */
bool images_node_memory_refused(const ImageResources *images,
                                const lxb_dom_node_t *node,
                                size_t free_bytes);
const ImageResource *images_find_mask_node(const ImageResources *images,
                                           const lxb_dom_node_t *node);
const ImageResource *images_find_background_node(const ImageResources *images,
                                                 const lxb_dom_node_t *node);
const ImageResource *images_find_background_source(
    const ImageResources *images, const lxb_dom_node_t *node,
    const char *source, PseudoElement pseudo);
const ImageResource *images_find_mask_source(
    const ImageResources *images, const lxb_dom_node_t *node,
    const char *source, PseudoElement pseudo);
const ImageResource *images_find_pseudo_background(
    const ImageResources *images, const lxb_dom_node_t *node,
    PseudoElement pseudo);
/*
 * Select the responsive image candidate used by the loader without starting
 * a request. The returned slice is owned by the document DOM and remains
 * valid until that attribute or document is mutated/destroyed.
 */
const char *image_select_source(const Stylesheet *stylesheet,
                                lxb_dom_node_t *node, size_t *length);
/* The hash the loader keys `node`'s selected source by (0 without one). */
uint64_t image_current_source_hash(const Stylesheet *stylesheet,
                                   const lxb_dom_node_t *node);
/* The same hash for a source already selected (image_select_source). */
uint64_t image_source_hash(const char *source, size_t length);
/* The <noscript> image fallback. A placeholder the page's own script left
   empty (an <img> with no usable source, or an empty element) whose next
   sibling is a <noscript> holding one <img src> takes that source, once
   image_noscript_arm has armed the document: image_select_source answers
   it for the <img>, image_noscript_placeholder_source for the empty
   element, which paints it as a cover background without touching the DOM.
   Script never sees it (image_select_author_source). The store arming
   allocates is the document's (document_destroy releases it). */
bool image_noscript_arm(PocDocument *document, Stylesheet *sheet);
void image_noscript_release(PocDocument *document);
/* The decoded src of the one <img> in the <noscript> right after `node`,
   whether or not the fallback applies; owned by the DOM or the store. */
const char *image_noscript_markup_source(ImageNoscriptStore *store,
                                         lxb_dom_node_t *node,
                                         size_t *length);
const char *image_noscript_placeholder_source(const Stylesheet *stylesheet,
                                              lxb_dom_node_t *node,
                                              size_t *length);
/* image_select_source as page script sees it: never the fallback. */
const char *image_select_author_source(const Stylesheet *stylesheet,
                                       lxb_dom_node_t *node, size_t *length);
/* The element whose width and height attributes size `node`: of an <img> in a
   <picture> the source it takes, if that has either, else `node` itself. */
lxb_dom_node_t *image_dimension_element(const Stylesheet *stylesheet,
                                        lxb_dom_node_t *node);
/* Whether image_select_source answers the fallback for `node` (an <img>). */
bool image_noscript_fallback_shown(const Stylesheet *stylesheet,
                                   lxb_dom_node_t *node);
/* Empty sources and encoded one-pixel sentinels, not arbitrary data images.
   Simplified views share the loader's placeholder/lazy-source decision. */
bool image_source_is_placeholder(const char *source, size_t length);
/* Associate newly-created document image nodes with an already-admitted
   resource from the same committed document. This alias-only operation
   resolves authored sources with the original document provenance, but never
   fetches, decodes, or duplicates pixels. Traversal and aliases are bounded;
   aliases borrow the backing through ImageResources rather than retaining a
   source DOM node. */
ImageAliasResult images_alias_existing_document_subtree(
    const Stylesheet *stylesheet, ImageResources *images,
    lxb_dom_node_t *root, const char *base_url,
    const char *document_url, const char *referrer_policy,
    size_t maximum_aliases);
void images_alias_result_release(ImageResources *images,
                                 ImageAliasResult *result);
/*
 * Adopt one already-decoded RGBA surface as a replaced-element resource.
 * This is the generic handoff used by media backends: the producer retains
 * no ownership after success, and may update the fixed allocation in place
 * while invalidating affected render tiles. Geometry and allocation identity
 * must remain stable for the lifetime of the resource.
 */
bool images_adopt_decoded_surface(ImageResources *images, Budget *budget,
                                  lxb_dom_node_t *node,
                                  unsigned char *rgba_pixels,
                                  int width, int height);
/* Release reloadable resources before rebuilding styles. A live decoder's
   admitted, unencoded video surface must survive until the image transaction
   can transfer it; ordinary pages keep the destroy-first memory behavior. */
void images_prepare_external_rebuild(ImageResources *images);
/* Retire raw DOM references before a detached subtree is destroyed. Keep
   surfaces/indices valid for the outgoing display list until its rebuild. */
void images_retire_subtree(ImageResources *images,
                           const lxb_dom_node_t *root);
/*
 * Replace a document image already associated with node, if any, with a
 * mutable decoded surface.  Video uses this to hand off from its poster to
 * the first decoded frame without retaining both allocations or making a
 * poster prevent playback.  Ownership transfers only on success.
 */
bool images_replace_with_decoded_surface(ImageResources *images,
                                         Budget *budget,
                                         lxb_dom_node_t *node,
                                         unsigned char *rgba_pixels,
                                         int width, int height);
/* Retire only the iframe's adopted pixels. Apply the returned index map
   to all layouts borrowing the table, as for images_evict_farthest. */
bool images_remove_frame_snapshot(ImageResources *images,
                                  const lxb_dom_node_t *node, uint8_t *remap);
/* Reserve stable metadata slots before a committed layout borrows resource
   pointers. Later frame/canvas publication can then append without moving
   the table underneath that layout. */
bool images_reserve_capacity(ImageResources *images, Budget *budget,
                             size_t capacity);
/* Copies a bounded dirty rectangle from one script-owned RGBA canvas into a
   native, budget-owned page surface. At most four surfaces and 1 MiB of
   native canvas pixels may be retained per page. The caller keeps ownership
   of rgba_pixels. */
ImageCanvasCommitResult images_commit_canvas_surface(
    ImageResources *images, Budget *budget, lxb_dom_node_t *node,
    const unsigned char *rgba_pixels, size_t rgba_length,
    int width, int height, int dirty_left, int dirty_top,
    int dirty_right, int dirty_bottom);
/* Canvas 2D bridge variant. Limits are immutable realm settings, not owned by
   this table (navigation can replace the table during the canvas's lifetime).
   The combined canvas slot limit is unchanged. */
ImageCanvasCommitResult images_commit_canvas_surface_bounded(
    ImageResources *images, Budget *budget, lxb_dom_node_t *node,
    const unsigned char *rgba_pixels, size_t rgba_length,
    int width, int height, int dirty_left, int dirty_top,
    int dirty_right, int dirty_bottom, const Canvas2DLimits *limits);
/* Reserve the native canvas surface without a script-owned pixel copy.
   WebGL renders into a bounded native backend and asks for this destination
   only after the command list completes. The returned pointer remains owned
   by ImageResources and is valid until resize or page teardown. */
ImageCanvasCommitResult images_prepare_canvas_surface(
    ImageResources *images, Budget *budget, lxb_dom_node_t *node,
    int width, int height, unsigned char **rgba_pixels);
ImageCanvasCommitResult images_prepare_canvas_surface_bounded(
    ImageResources *images, Budget *budget, lxb_dom_node_t *node,
    int width, int height, unsigned char **rgba_pixels,
    size_t maximum_surface_bytes, size_t maximum_publication_bytes);
/* Persistent depth is separate from the hot ImageResource entries and exists
   only for the at-most-two bounded WebGL contexts. Values use the PSP GE's
   reversed 16-bit depth representation (near is larger). */
bool images_prepare_canvas_depth(ImageResources *images, Budget *budget,
                                 lxb_dom_node_t *node, int width, int height,
                                 uint16_t **depth_values);
/* Optional single-sample stencil is a byte per pixel, only for a context
   that requested it. Keep either plane on a same-size partial submission. */
bool images_prepare_canvas_attachments(ImageResources *images, Budget *budget,
    lxb_dom_node_t *node, int width, int height, uint16_t **depth_values,
    uint8_t **stencil_values, bool discard_previous);
bool images_set_webgl_canvas_alpha(ImageResources *images,
                                   lxb_dom_node_t *node, bool opaque,
                                   bool premultiplied);
#if !defined(__PSP__)
/* Alpha bytes 2D canvas commits have read since the process started. */
size_t images_test_canvas_alpha_scan_pixels(void);
#endif
bool images_set_canvas_native_surface(ImageResources *images,
                                      lxb_dom_node_t *node,
                                      const unsigned char *pixels,
                                      size_t stride, uint32_t epoch);
bool images_materialize_canvas_native_surface(ImageResources *images,
                                              lxb_dom_node_t *node);
/* Advances whenever any native canvas surface may change (a WebGL frame is
   rendered into EDRAM, a surface is published or forgotten). A deferred page
   publication that recorded an older value no longer describes the surface. */
uint32_t image_canvas_native_serial(void);
void image_canvas_native_serial_advance(void);
bool image_resource_native_canvas_source(const ImageResource *image,
                                         const unsigned char **pixels,
                                         size_t *stride);
bool image_resource_materialize_native_canvas(ImageResource *image);
/* WebGL frame publication. A flush that leaves the frame unfinished (one
   forced inside a task by a buffer upload, a full command queue or a
   readback) is preceded by a hold: from then until the publish that follows
   the task's last flush, painters show the last complete frame, or nothing
   before the first one. A hold inside an open frame changes nothing. */
void images_canvas_frame_hold(ImageResources *images, Budget *budget,
                              lxb_dom_node_t *node);
/* True when the canvas had a frame open. */
bool images_canvas_frame_publish(ImageResources *images,
                                 lxb_dom_node_t *node);
enum {
    IMAGE_WEBGL_RETAIN_BUFFER,
    IMAGE_WEBGL_DISCARD_ON_PAINT,
    IMAGE_WEBGL_BUFFER_DISCARDED
};
bool images_canvas_webgl_begin(ImageResources *images, lxb_dom_node_t *node,
                               bool discard_after_paint);
static inline void image_canvas_sampled_for_paint(const ImageResource *image)
{
    if (image->canvas_webgl_discard == IMAGE_WEBGL_DISCARD_ON_PAINT
        && !image->canvas_frame_open)
        ((ImageResource *) image)->canvas_webgl_discard = IMAGE_WEBGL_BUFFER_DISCARDED;
}
/* Deterministically retire one canvas's page-owned color/depth storage.
   Used by WebGL context loss so a terminal context cannot retain one of the
   two bounded depth slots until whole-page teardown. */
bool images_release_canvas(ImageResources *images, Budget *budget,
                           lxb_dom_node_t *node);
bool image_resource_available(const ImageResource *image);
/* What layout reads from the table, folded: equal fingerprints say a
   build would size and place every image as before. */
uint32_t images_layout_fingerprint(const ImageResources *images);
/* A decoded publication may briefly outlive an author source mutation. */
bool image_resource_source_current(const Stylesheet *sheet,
                                    const ImageResource *image);
const void *image_resource_backing_identity(const ImageResource *image);
/* Distinguishes corrupt/unsupported data, which is safe to negative-cache,
   from allocator pressure or a busy bounded decoder, which must be retried.
   On success, the caller owns *pixels and releases it with
   image_resource_free_decoded(). */
ImageDecodeStatus image_resource_decode_checked(
    const ImageResource *image, Budget *budget, unsigned char **pixels);
unsigned char *image_resource_decode(const ImageResource *image,
                                     Budget *budget);
void image_resource_free_decoded(Budget *budget, unsigned char *pixels);
void images_destroy(ImageResources *images);
/* Lend `boxes` (or NULL) to the next load calls on `images`; the caller
   clears it again before freeing the boxes. A rebuild hands it on to its
   replacement table. */
void images_set_layout_boxes(ImageResources *images,
                             struct ImageLayoutBoxes *boxes);
/* Lend `rasters` (a table images_rasterize_inline_svgs filled, or NULL) to
   the next load calls on `images`: an inline <svg> whose serialized markup
   matches one of its rasters takes a reference to that raster's pixels
   instead of rasterizing it again. The caller clears it (NULL) before
   `rasters` is destroyed; the shared pixels then stay with `images`. */
void images_lend_preview_rasters(ImageResources *images,
                                 const ImageResources *rasters);

#endif
