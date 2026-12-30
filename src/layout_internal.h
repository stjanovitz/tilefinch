#ifndef TILEFINCH_LAYOUT_INTERNAL_H
#define TILEFINCH_LAYOUT_INTERNAL_H

/* Shared internals for the layout subsystem translation units
   (layout.c, layout_paint.c, layout_inline.c, layout_flex.c,
   layout_table.c, layout_block.c).  Nothing here is part of the public
   tilefinch API; consumers must keep including tilefinch/layout.h only. */

#include "tilefinch/layout.h"
#include "tilefinch/integer_math.h"
#include "tilefinch/text_bidi.h"
#include "style_paint_internal.h"
#include "style_cache_internal.h"

#include <limits.h>


/* DRAW_IMAGE does not use its text member. A fixed <img> or inline <svg> may
   borrow its node identity there (text_length stays zero), allowing
   allocation-free resource rebinding after the image table moves. This is
   native metadata, never an author DOM marker. Its box does not depend on the
   resource, so the resource can arrive or be evicted without a flow. Intrinsic
   sizing retains full flow; fallback alt ink is a separate retained text
   command, retired on image arrival. An absolutely positioned or fixed one
   resolves its percentages against its containing block, never against its
   content; `containing_height` is that block's height where the caller
   knows it (0 otherwise). */
static inline bool layout_fixed_image_slot(lxb_dom_node_t *node,
                                           const ComputedStyle *style,
                                           const ComputedStyle *parent,
                                           int containing_height)
{
    bool positioned = style->out_of_flow || style->fixed_position;
    return (document_node_is_tag(node, LXB_TAG_IMG)
            || document_node_is_tag(node, LXB_TAG_SVG))
        && style->has_width && style->has_height
        && style->width > 0 && style->height > 0
        && style->width <= STYLE_LENGTH_DIRECT_LIMIT
        && style->height <= STYLE_LENGTH_DIRECT_LIMIT
        && (!style->width_percent || positioned
            || (parent != NULL && parent->has_width
            && parent->width > 0 && parent->width <= STYLE_LENGTH_DIRECT_LIMIT
            && !parent->width_percent))
        && (!style->height_percent
            || (positioned && containing_height > 0)
            || (parent != NULL && parent->has_height
            && parent->height > 0 && parent->height <= STYLE_LENGTH_DIRECT_LIMIT
            && !parent->height_percent))
        && !style->width_max_content
        && style->min_width >= 0 && style->min_height >= 0
        && style->min_width <= STYLE_LENGTH_DIRECT_LIMIT
        && style->min_height <= STYLE_LENGTH_DIRECT_LIMIT
        && style->max_width >= 0 && style->max_height >= 0
        && (style->max_width == STYLE_LENGTH_NONE
            || style->max_width <= STYLE_LENGTH_DIRECT_LIMIT)
        && (style->max_height == STYLE_LENGTH_NONE
            || style->max_height <= STYLE_LENGTH_DIRECT_LIMIT);
}

/* A "ratio slot" (LAYOUT_IMAGE_SLOT_RATIO): an unloaded <img> with a
   specified width and its box from the ratio of its width and height
   attributes (layout_unloaded_image_ratio). Its box is computed by the
   code a loaded one's is, with the attribute pair for the natural pair, so
   it is that box when the image arrives at exactly the attribute size
   (checked then, layout_ratio_image_matches). Excluded is what reads the
   natural size or availability apart from that pair: a CSS aspect-ratio,
   a percentage or max-content width, a specified height (both make a
   fixed slot), positioning out of flow, max-height:min-content, CSS
   content, and a flex or grid item. The caller adds that its image is
   unavailable and the attribute ratio applies. */
static inline bool layout_ratio_image_slot(lxb_dom_node_t *node,
                                           const ComputedStyle *style,
                                           const ComputedStyle *parent)
{
    return document_node_is_tag(node, LXB_TAG_IMG)
        && !style->generated_image
        && style->has_width && !style->has_height
        && !style->width_percent && !style->width_max_content
        && style->aspect_width <= 0
        && !style->out_of_flow && !style->fixed_position
        && style->max_height != STYLE_LENGTH_MIN_CONTENT
        && parent != NULL
        && parent->display != DISPLAY_FLEX
        && parent->display != DISPLAY_INLINE_FLEX
        && parent->display != DISPLAY_GRID
        && parent->display != DISPLAY_INLINE_GRID;
}

#undef budget_malloc
#undef budget_calloc
#undef budget_realloc
#undef budget_alloc_array
#undef budget_realloc_array
#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_LAYOUT, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_LAYOUT, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_LAYOUT, (p), (s))
#define budget_alloc_array(b, n, s) budget_alloc_array_category((b), BUDGET_CATEGORY_LAYOUT, (n), (s))
#define budget_realloc_array(b, p, n, s) budget_realloc_array_category((b), BUDGET_CATEGORY_LAYOUT, (p), (n), (s))

typedef struct {
    lxb_dom_node_t *cell;
    uint16_t column;
    uint16_t column_span;
    uint16_t row_span;
    /* The span the cell's own row gives it, before an auto-layout table
       cuts it at the last column a cell starts in (column_span). */
    uint16_t row_column_span;
} TableCellPlacement;

typedef struct {
    lxb_dom_node_t *table;
    int available_width;
    size_t count;
    /* `count` column widths and the cells in document order, both owned. */
    int *widths;
    TableCellPlacement *placements;
    size_t placement_count;
    /* Where the last lookup found its cell: the next one is mostly there. */
    size_t placement_hint;
    lxb_dom_node_t *first_row;
    int collapsed_left_gutter;
    int collapsed_right_gutter;
    int collapsed_top_gutter;
    int collapsed_bottom_gutter;
    uint8_t spacing_x;
    uint8_t spacing_y;
    bool border_collapse;
    bool has_row_spans;
    /* The first column is at the right edge. */
    bool rtl;
    /* LayoutContext.table_track_clock at the last lookup that found it. */
    uint32_t last_use;
} TableTracks;

/* Column-track slots in one layout pass. A slot is needed only while its
   table (or a table nested inside it) is being laid out; when all are
   taken, the least recently used slot of a table that does not enclose the
   requesting one is reused, so the bound is table nesting depth. */
#define LAYOUT_TABLE_TRACK_SLOTS 32

#define LAYOUT_MARGIN_CACHE_CAPACITY 128
#define LAYOUT_MARGIN_CACHE_PROBE_LIMIT 4

typedef struct {
    lxb_dom_node_t *node;
    uint32_t style_signature;
    /* The largest positive and the smallest negative margin that meet. */
    int top[2];
    int bottom[2];
    uint64_t stamp;
    uint8_t valid_mask;
    bool through;       /* with `top`: its margins collapse through it */
} LayoutMarginCacheEntry;

/* Layout repeatedly asks for the same node's style while measuring intrinsic
   sizes and then placing flex/table content.  Styles cannot change during one
   layout build, so this bounded local cache avoids re-running the complete
   selector cascade without retaining page-lifetime state.  The 512-entry
   table is transient: it is released with the LayoutContext and therefore
   does not increase the committed page footprint.

   Measured on the same large article fixture in a release build (2026-07),
   raising the table from 128 to 512 reduced median layout time from about
   159 ms to 131 ms while adding about 192 KiB only during layout.  That is a
   useful PSP trade because it removes repeated selector work without
   increasing the retained cache/tile set.  Re-measure with
   TILEFINCH_TRACE_LAYOUT_PROFILE if ComputedStyle grows materially. */
#define LAYOUT_STYLE_CACHE_CAPACITY 512
/* Must divide the capacity; bounds the open-addressing probe window of the
   per-build style cache. */
#define LAYOUT_STYLE_CACHE_PROBE_LIMIT 8
/* Intrinsic size walks revisit the same flex/table subtree with the same
   containing-width bound.  Cache completed measurements only for the life of
   one layout build; node content, styles, images, and fonts are immutable at
   that boundary.  The key includes every varying input (node, limit, maximum
   versus minimum, and the min-width exception), so this changes no sizing
   semantics and adds only a small transient table.  Three-run article
   section-expansion medians (release, 2026-07) favored 256 entries: 47.3 ms
   versus 50.9 ms at 128 and 48.1 ms at 512, with identical output frames and
   unchanged retained/global-peak budget readings. */
#define LAYOUT_INTRINSIC_CACHE_CAPACITY 256
#define LAYOUT_INTRINSIC_CACHE_PROBE_LIMIT 8
#define LAYOUT_PSEUDO_STYLE_CAPACITY 4

/* One generated box's style within one build, for exactly this parent. */
typedef struct {
    const lxb_dom_node_t *node;
    uint64_t variable_reads;
    PseudoElement pseudo;
    ComputedStyle parent;
    ComputedStyle style;
} LayoutPseudoStyle;

#if (LAYOUT_STYLE_CACHE_CAPACITY & (LAYOUT_STYLE_CACHE_CAPACITY - 1)) != 0 \
    || LAYOUT_STYLE_CACHE_PROBE_LIMIT > LAYOUT_STYLE_CACHE_CAPACITY
#error "layout style cache must be a power of two and cover its probe window"
#endif
#if (LAYOUT_INTRINSIC_CACHE_CAPACITY \
       & (LAYOUT_INTRINSIC_CACHE_CAPACITY - 1)) != 0 \
    || LAYOUT_INTRINSIC_CACHE_PROBE_LIMIT > LAYOUT_INTRINSIC_CACHE_CAPACITY
#error "layout intrinsic cache must be a power of two and cover its probe window"
#endif
/* Four expensive block/style units bound the interval before native input
   gets another safe point; the frontend still throttles cheap pad polls. */
#define LAYOUT_WORK_QUOTA 4
/* Whole-display-list passes (paint order, spatial index) checkpoint after
   this many items: ~20 ms on the PSP for a long article. */
#define LAYOUT_BATCH_STRIDE 1024u
/* Auto-table sizing normally inspects every row before placing the first
   one. The ephemeral first-paint pass needs only a representative bounded
   prefix; the authoritative pass still measures every row. */
#define LAYOUT_PREVIEW_TABLE_ROW_LIMIT 16
/* Authored DOM depth is untrusted.  Layout still has a few stateful,
   post-order algorithms whose complete worklist conversion would duplicate
   their state machines.  Their large per-level state lives in the bounded
   heap scratch arena, while the audited native frames stay small.  Sixty-four
   levels covers ordinary framework and news-site wrapper depth without
   giving hostile input unbounded C-stack growth; deeper trees retain the
   deterministic content-preserving fallback. */
#ifndef LAYOUT_TREE_CALL_DEPTH_LIMIT
/* Keep ordinary framework wrapper depth (the 40-level regression case)
   exact, then enter the bounded content-only fallback before the large block
   layout frame can consume either the PSP main stack or an ASan host stack.
   At 64 levels the current feature-complete frame exhausted an 8 MiB ASan
   stack before the guard could run. */
#define LAYOUT_TREE_CALL_DEPTH_LIMIT 48
#endif
/* Block layout carries substantially more per-level state than the other
   recursive walkers.  Allocate that state in small, per-build pages so the
   larger correctness bound does not reserve its worst-case footprint for
   shallow documents.  Pages form a bounded cache for sibling subtrees and
   are all released as soon as the layout build completes.

   Measured with identical 24 MiB replay runs (2026-07): a compact news page
   used 64,256 scratch bytes instead of the old 96,384; a long article used
   the same 96,384; a deep news front used 160,640 to eliminate 357 depth
   fallbacks, while its whole-page peak remained unchanged at 11,656,153 bytes
   because layout was
   not the global high-water phase.  Those figures predate the margin-collapse
   state moving into this arena, which grew each entry by about a third; the
   page count is unchanged because it is fixed by the depth bound. */
#ifndef LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH
#define LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH 8
#endif
#if LAYOUT_TREE_CALL_DEPTH_LIMIT < 1 || LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH < 1
#error "layout depth and scratch page bounds must be positive"
#endif
#define LAYOUT_BLOCK_SCRATCH_PAGE_COUNT \
    ((LAYOUT_TREE_CALL_DEPTH_LIMIT + LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH - 1) \
     / LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH)
#define LAYOUT_FALLBACK_VISIT_LIMIT 65536
/* A single CSS length and the retained scroll coordinate use the same
   bounded domain.  This prevents thousands of legal maximum-sized boxes
   from overflowing int coordinates or forcing a multi-megabyte spatial
   index for a document no handheld can usefully navigate. */
#define LAYOUT_COORDINATE_LIMIT STYLE_LENGTH_DIRECT_LIMIT

static inline int layout_clamp_coordinate(int64_t value)
{
    if (value > LAYOUT_COORDINATE_LIMIT) return LAYOUT_COORDINATE_LIMIT;
    if (value < -LAYOUT_COORDINATE_LIMIT) return -LAYOUT_COORDINATE_LIMIT;
    return (int) value;
}

/* layout_clamp_coordinate of the exact sum or difference. The overflow
   builtins keep this in 32-bit arithmetic: an int overflow lies beyond the
   limit on the side of the true result, which is the side of `left`. */
static inline int layout_clamp_int_coordinate(int value)
{
    return value > LAYOUT_COORDINATE_LIMIT ? LAYOUT_COORDINATE_LIMIT
        : (value < -LAYOUT_COORDINATE_LIMIT ? -LAYOUT_COORDINATE_LIMIT : value);
}

static inline int layout_add_coordinate(int left, int right)
{
#if defined(__GNUC__) || defined(__clang__)
    int sum;
    if (__builtin_add_overflow(left, right, &sum))
        return left < 0 ? -LAYOUT_COORDINATE_LIMIT : LAYOUT_COORDINATE_LIMIT;
    return layout_clamp_int_coordinate(sum);
#else
    return layout_clamp_coordinate((int64_t) left + right);
#endif
}

static inline int layout_subtract_coordinate(int left, int right)
{
#if defined(__GNUC__) || defined(__clang__)
    int difference;
    if (__builtin_sub_overflow(left, right, &difference))
        return left < 0 ? -LAYOUT_COORDINATE_LIMIT : LAYOUT_COORDINATE_LIMIT;
    return layout_clamp_int_coordinate(difference);
#else
    return layout_clamp_coordinate((int64_t) left - right);
#endif
}

static inline int layout_scale_dimension(int value, int numerator, int denominator)
{
    if (value <= 0 || numerator <= 0 || denominator <= 0) return 0;
    int result = tilefinch_mul_div_int(value, numerator, denominator);
    return result > LAYOUT_COORDINATE_LIMIT
        ? LAYOUT_COORDINATE_LIMIT : result;
}

typedef struct LayoutBlockScratch LayoutBlockScratch;

/* -webkit-line-clamp of one box, counted by the lines of every block that
   shares its formatting context. The ranges are those of the last line
   allowed, for the marker. */
typedef struct {
    size_t command_start, command_end, link_start, link_end;
    int right;
    uint8_t limit, lines;
    bool pending, ended;
} LayoutLineClamp;

enum {
    LAYOUT_NODE_LINK_START,
    LAYOUT_NODE_LINK_END,
    LAYOUT_NODE_CONTROL_START,
    LAYOUT_NODE_CONTROL_END,
    LAYOUT_NODE_INTERACTION_STRIDE
};

/* Stacking contexts are needed only while the retained display list is
   ordered.  Keep their nesting metadata in the transient LayoutContext
   rather than adding a word to every PSP DrawCommand or LayoutNodeBox. */
typedef struct {
    lxb_dom_node_t *node;
    uint32_t command_start;
    uint32_t command_end;
    uint32_t decoration_end;
    int z_index;
    bool generated_pseudo;
} LayoutStackingContext;

/* A generated flex or grid item as laid out, so that a pass which later
   changes its container's size can move it too. Its commands carry its
   position: the box is `dx`, `dy` from the first. */
typedef struct {
    const lxb_dom_node_t *node;
    uint32_t start, end;
    int dx, dy, width, height;
    PseudoElement pseudo;
} LayoutGeneratedBox;
#define LAYOUT_GENERATED_BOX_LIMIT 512u

/* The commands [start, end) of a positioned box (LayoutContext
   .positioned_ranges, post-order). Its in-flow content paints as one unit
   at its tree position, before the positioned boxes inside it, which are
   units of their own (CSS 2.1 E.2 step 8); a z-index: auto box is no
   stacking context, so only these ranges say what is its own content. */
typedef struct {
    lxb_dom_node_t *node;   /* NULL for a generated box */
    uint32_t start;
    uint32_t end;
} LayoutPositionedRange;

/* A positioned box laid out once its auto-height containing block finished
   (LayoutContext.positioned_height_jobs). Its commands [start, end) paint
   as if emitted at `anchor`, the command index its tree position gave it,
   so later positioned siblings still paint over it. Recorded in post-order:
   `end` never decreases from one record to the next. */
typedef struct {
    uint32_t anchor;
    uint32_t start;
    uint32_t end;
} LayoutDeferredPaint;

#define LAYOUT_DEFERRED_PAINT_LIMIT 1024u

/* A box placed from the bottom of a block whose height was still open. */
typedef struct {
    lxb_dom_node_t *node;
    lxb_dom_node_t *containing_node;
    int assumed_bottom;
} LayoutBottomFixup;

#define LAYOUT_BOTTOM_FIXUP_LIMIT 4096u

/* A box that waits for the height of its containing block. */
typedef struct {
    lxb_dom_node_t *node, *containing_node, *link_container;
    int x, y, width;
    size_t paint_anchor;
    uint32_t sequence;
    /* `node`'s generated box of this kind, or PSEUDO_NONE for itself. */
    PseudoElement pseudo;
    /* The containing node is an inline box: its fragments are the
       containing block, once the block they are in is finished. */
    bool inline_host;
    /* The command at `paint_anchor` moved with the line and holds the
       automatic horizontal position. */
    bool marked;
} LayoutPositionedHeightJob;

/* A block in the flow beside or under an earlier float: its background and
   border paint before the float (CSS 2.1 E.2 steps 4 and 5). Recorded in
   post-order. */
typedef struct {
    const lxb_dom_node_t *block;
    const lxb_dom_node_t *over;
} LayoutFloatCover;

/* visibility participates in layout and is inherited, but a descendant may
   explicitly become visible again.  Retain only visibility boundaries while
   layout is in flight, then resolve them into command/interaction state and
   discard them with LayoutContext. */
typedef struct {
    uint32_t command_start;
    uint32_t command_end;
    uint32_t link_start;
    uint32_t link_end;
    uint32_t control_start;
    uint32_t control_end;
    bool hidden;
} LayoutVisibilityRange;

typedef struct LayoutBidiFlow LayoutBidiFlow;
typedef struct LayoutAnchorTable LayoutAnchorTable;
typedef struct LayoutAnchorActive LayoutAnchorActive;

typedef struct {
    lxb_dom_node_t *node;
    ComputedStyle style;
    uint64_t stamp;
} LayoutStyleCacheEntry;

typedef struct {
    lxb_dom_node_t *node;
    int limit;
    int width;
    uint8_t kind;
    bool ignore_own_width;
    /* The measurement printed a CSS counter (LayoutContext.counter_reads):
       a change anywhere before it in the document can move it. */
    bool reads_counters;
    uint64_t stamp;
} LayoutIntrinsicCacheEntry;

/* A subgrid consumes only the parent tracks covered by its own grid area.
   Carry that settled slice through the recursive layout call instead of
   retaining another track table on every computed style.  The bound is the
   engine's explicit-track bound on either axis; longer row spans are clamped
   to it where the slice is filled. */
#define LAYOUT_ASSIGNED_GRID_TRACK_LIMIT GRID_TRACK_REPEAT_LIMIT
typedef struct {
    lxb_dom_node_t *node;
    uint8_t column_count;
    uint8_t row_count;
    uint8_t column_line_names[GRID_TRACK_REPEAT_LIMIT + 1]
                             [STYLE_GRID_LINE_NAMES_PER_LINE];
    uint8_t row_line_names[GRID_TRACK_REPEAT_LIMIT + 1]
                          [STYLE_GRID_LINE_NAMES_PER_LINE];
    int column_widths[LAYOUT_ASSIGNED_GRID_TRACK_LIMIT];
    int row_heights[LAYOUT_ASSIGNED_GRID_TRACK_LIMIT];
    int column_gap;
    int row_gap;
} LayoutAssignedGridTracks;

/* A cache starts with this many style entries and grows, by powers of
   two up to the limit, when a build walks more styled elements than it
   holds (layout_reuse_fit_styles). Entries are small: the computed values
   live in payloads shared by every entry that resolved to the same bytes, so
   a page of repeated components needs far fewer payloads than elements. */
#define LAYOUT_REUSE_STYLE_CAPACITY 1024u
#define LAYOUT_REUSE_STYLE_CAPACITY_LIMIT 16384u
#define LAYOUT_REUSE_STYLE_PAYLOAD_LIMIT 4096u
#define LAYOUT_REUSE_STYLE_PAGE_SIZE 128u
#define LAYOUT_REUSE_STYLE_PAGE_COUNT \
    (LAYOUT_REUSE_STYLE_PAYLOAD_LIMIT / LAYOUT_REUSE_STYLE_PAGE_SIZE)
#define LAYOUT_REUSE_STYLE_SHARE_BUCKETS 512u
typedef struct {
    ComputedStyle style;
    uint32_t hash;
    uint16_t references;
    /* The next payload in its share bucket, or on the free list; plus one,
       zero ending either list. */
    uint16_t next;
} LayoutReuseStylePayload;
_Static_assert(LAYOUT_REUSE_STYLE_PAYLOAD_LIMIT < UINT16_MAX
               && LAYOUT_REUSE_STYLE_CAPACITY_LIMIT < UINT16_MAX,
    "style payload indices and reference counts must fit 16 bits");
_Static_assert((LAYOUT_REUSE_STYLE_SHARE_BUCKETS
                & (LAYOUT_REUSE_STYLE_SHARE_BUCKETS - 1u)) == 0,
    "style share buckets are masked");
#define LAYOUT_REUSE_PENDING_NODE_LIMIT 32u
#define LAYOUT_REUSE_PENDING_TOKEN_LIMIT 32u
#define LAYOUT_REUSE_INTRINSIC_CAPACITY 256u
#define LAYOUT_REUSE_INTRINSIC_CAPACITY_LIMIT 4096u
#define LAYOUT_REUSE_INTRINSIC_PROBE_LIMIT 4u
#define LAYOUT_REUSE_TABLE_ROW_CAPACITY 32u
#define LAYOUT_REUSE_TABLE_ROW_PROBE_LIMIT 8u
#if (LAYOUT_REUSE_TABLE_ROW_CAPACITY \
       & (LAYOUT_REUSE_TABLE_ROW_CAPACITY - 1)) != 0 \
    || LAYOUT_REUSE_TABLE_ROW_PROBE_LIMIT > LAYOUT_REUSE_TABLE_ROW_CAPACITY
#error "layout table-row reuse cache must be a power of two and cover its probe window"
#endif

typedef struct {
    lxb_dom_node_t *node;
    uint64_t parent_hash;
    uint64_t stamp;
    /* stylesheet_custom_property_name_bits of every custom property its
       resolution looked up, and of those its own inline style declares:
       an inline custom-property write drops only the styles that read one
       of the changed names. */
    uint64_t variable_reads;
    uint64_t inline_variables;
    /* Bit 1 << pseudo: that pseudo-element generates nothing (no custom
       property read). A ::before/::after bit holds whatever copy of
       `style` it was resolved from (layout_reuse_pseudo_absent); a
       placeholder's only from exactly `style`. Dropped with the entry, so
       any change that could restyle the element re-resolves it. */
    uint8_t pseudo_absent;
    /* LAYOUT_REUSE_FONT_DEPENDENT: the style read font metrics (`ch`);
       LAYOUT_REUSE_CONTAINER_DEPENDENT: it consulted a container query and
       is not reused while a pass logs container-query evaluations. */
    uint8_t dependent;
    uint16_t payload;
    /* Bit 1 << pseudo: a build resolved that pseudo-element while this
       entry stood (geometry proofs check only those). */
    uint8_t pseudo_resolved;
} LayoutReuseStyleEntry;
#define LAYOUT_REUSE_FONT_DEPENDENT 1u
#define LAYOUT_REUSE_CONTAINER_DEPENDENT 2u

/* A spanning cell's contribution to the column widths: its content minimum
   and maximum, and its percentage in hundredths of a percent (0 for none),
   over `span` columns from `column`. The table takes off the spacing
   between the columns once it knows them (table_measure_rows). */
#define LAYOUT_TABLE_ROW_SPAN_CELLS 8u
/* A row with more columns or spanning cells than an entry holds is measured
   again instead. */
#define LAYOUT_REUSE_TABLE_COLUMNS 16u
typedef struct {
    int minimum;
    int maximum;
    uint16_t points;
    uint16_t column;
    uint16_t span;
} TableSpanCell;

/* A viewport preview measures only a bounded prefix of an auto-layout table.
   Retain each completed row's intrinsic contribution, rather than the
   provisional aggregate tracks, so the authoritative pass can include every
   row without repeating the prefix's selector and text work. */
typedef struct {
    lxb_dom_node_t *row;
    int available_width;
    size_t count;
    /* Each column's maximum and content minimum (CSS Tables 3 column
       min/max: a fixed cell's width is its maximum, never its minimum), its
       raw percentage in hundredths of a percent, and masks of the columns
       a cell covers, constrains with a fixed width, or sizes by a
       percentage. */
    int preferred[LAYOUT_REUSE_TABLE_COLUMNS];
    int minimum[LAYOUT_REUSE_TABLE_COLUMNS];
    uint16_t percent[LAYOUT_REUSE_TABLE_COLUMNS];
    uint16_t seen;
    uint16_t constrained;
    uint16_t percent_columns;
    /* The row's spanning cells, distributed over their columns once every
       row's single-column cells are merged (layout_table.c). */
    uint8_t span_count;
    bool reads_counters; /* as LayoutIntrinsicCacheEntry.reads_counters */
    TableSpanCell spans[LAYOUT_TABLE_ROW_SPAN_CELLS];
    uint64_t stamp;
} LayoutReuseTableRowEntry;

/* Only counter marks and DOM depth, not a second computed-style table. The
   optional index is transferred to/from one build; cursors are never reused.
   Memory bounds it before the node limit does. */
#define LAYOUT_COUNTER_NODE_LIMIT 65536u
/* Boxes nested deeper than this count for nothing. */
#define LAYOUT_COUNTER_DEPTH 254u
typedef struct {
    lxb_dom_node_t *node;
    uint16_t marks_id;
    uint8_t depth;
    /* A PseudoElement, and whether an element is a list item. */
    uint8_t kind;
} LayoutCounterEntry;

/* One retained run measurement (layout_text_cache.c): every input of
   measured_flow_text_width_fixed, the run's bytes, and its result. The
   face is named by its lifetime serial, which a reload or replacement of
   the face renews. */
#define LAYOUT_TEXT_MEASURE_BYTES 32u
#define LAYOUT_TEXT_MEASURE_WAYS 4u
/* A table starts at 16 KiB and doubles, up to 256 KiB, when a build
   replaced more than an eighth of its live entries. */
#define LAYOUT_TEXT_MEASURE_INITIAL_CAPACITY 256u
#define LAYOUT_TEXT_MEASURE_CAPACITY_LIMIT 4096u
typedef struct {
    uint64_t face_serial;
    uint32_t hash; /* zero: empty */
    uint32_t stamp;
    int32_t width;
    int32_t font_size_fixed;
    int16_t letter_spacing;
    int16_t scale;
    uint8_t length;
    uint8_t metric_family;
    uint8_t transform;
    uint8_t flags;
    char text[LAYOUT_TEXT_MEASURE_BYTES];
} LayoutTextMeasureEntry;
_Static_assert(LAYOUT_TEXT_MEASURE_BYTES <= UINT8_MAX,
    "retained run lengths must fit a byte");
_Static_assert((LAYOUT_TEXT_MEASURE_INITIAL_CAPACITY
                & (LAYOUT_TEXT_MEASURE_INITIAL_CAPACITY - 1u)) == 0
               && (LAYOUT_TEXT_MEASURE_CAPACITY_LIMIT
                   & (LAYOUT_TEXT_MEASURE_CAPACITY_LIMIT - 1u)) == 0
               && LAYOUT_TEXT_MEASURE_INITIAL_CAPACITY
                  >= LAYOUT_TEXT_MEASURE_WAYS,
    "run measurement sets must be a power of two");
_Static_assert(sizeof(LayoutCounterEntry) <= 2u * sizeof(void *),
    "an element of the counter index is two words");

typedef struct LayoutReuseParserFrontier LayoutReuseParserFrontier;

struct LayoutReuseCache {
    struct LayoutBidiAbsence *bidi_absence;
    int focus_scroll;
    /* layout_unpin_tall_fixed_stacks's last decision on this page; kept
       across resets like focus_scroll. */
    uint8_t fixed_unpin_state;
    bool extending;
    Budget *budget;
    const Stylesheet *sheet;
    uint64_t sheet_generation;
    const FontSet *fonts;
    const ImageResources *images;
    /* How each entry of `images` looked to layout when last seen. Loads and
       arrivals happen in place in the same table, so the pointer alone
       cannot tell that an image's intrinsic size changed. */
    struct LayoutReuseImageSeen {
        const lxb_dom_node_t *node;
        int width;
        int height;
        bool available;
    } images_seen[IMAGE_TRACKED_NODE_LIMIT];
    size_t images_seen_count;
    int viewport_width;
    uint64_t clock;
    uint64_t style_build_clock;
    /* style_mask + 1 entries (a power of two), and the live entries the
       builds since the last fit evicted. */
    LayoutReuseStyleEntry *styles;
    /* Hash metadata retains the original probe/LRU plan. Full styles are
       admitted only for occupied slots, in bounded pages without grow-copy
       peaks, and shared by value through the buckets. Invalidations recycle
       payloads; clear reuses existing pages. */
    LayoutReuseStylePayload *style_pages[LAYOUT_REUSE_STYLE_PAGE_COUNT];
    uint16_t style_share[LAYOUT_REUSE_STYLE_SHARE_BUCKETS]; /* index + 1 */
    uint16_t style_payload_count;
    uint16_t style_payload_free; /* index + 1, zero means no free payload */
    bool style_payload_refused;
    bool style_pressure_trimmed;
    bool style_growth_blocked;
    size_t style_mask;
    size_t style_shortfall;
    /* Since the sizes were last cleared, a style went or was not kept:
       its element may still have a size measured under it. */
    bool style_unkept;
    bool font_publication_active;
    /* A stylesheet picture was laid out as content (`content: url()`), so
       the arrival of one can change sizes. */
    bool pictures_as_content;
    LayoutIntrinsicCacheEntry *intrinsic;
    size_t intrinsic_mask;
    size_t intrinsic_count;
    size_t intrinsic_shortfall;
    uint64_t intrinsic_clock;
    uint64_t intrinsic_build_clock;
    lxb_dom_node_t *pending_intrinsic_nodes[16];
    uint8_t pending_intrinsic_count;
    bool pending_intrinsic_clear;
    /* Counter values moved: drop every entry that printed a counter. */
    bool pending_intrinsic_counters;
    LayoutReuseTableRowEntry *table_rows;
    LayoutReuseStats stats;
    /* Font/image arrivals do not change CSS counter operations. Transfer the
       existing bounded index between builds rather than keeping a second
       copy. Any DOM/style invalidation discards the whole ordered prefix,
       and with it every retained measurement that printed a counter
       (reads_counters): the changed element need not contain it. */
    LayoutCounterEntry *counter_entries;
    const lxb_dom_node_t *counter_root;
    size_t counter_count, counter_capacity;
    bool counter_bounded_out;
    bool selector_has_has;
    uint8_t style_dependencies;
    /* Class and id tokens the sheet's selectors read on elements other
       than their subject (sorted by identity hash, with the key that
       rule's subject carries, 0 for none, and whether it reaches the
       subject across siblings), and the custom-property names rules keyed
       by each token declare. A class change restyles its element, the
       elements in its subtree (its parent's, across siblings) that carry
       a listed subject key of a changed token, and the styles that read
       one of those names; an unkeyed subject keeps the subtree scope.
       Built for `identity_sheet` at its generation and rule counts;
       `identity_unbounded` when some selector names an identity no token
       can (class changes then keep the subtree scope). */
    struct LayoutIdentityDependent {
        uint32_t token;
        uint32_t subject_key;
        bool sibling;
    } *identity_tokens;
    size_t identity_token_count, identity_token_capacity;
    struct LayoutIdentityNames {
        uint32_t token;
        uint64_t names;
    } *identity_names;
    size_t identity_name_count, identity_name_capacity;
    const Stylesheet *identity_sheet;
    uint64_t identity_generation;
    size_t identity_rule_count, identity_custom_count;
    bool identity_unbounded;
    /* Attribute-selector names are listed the same way (keyed by
       stylesheet_identity_attribute_hash) unless some cannot be. */
    bool identity_attributes_opaque;
    /* stylesheet_structural_custom_rules of `structural_sheet` at its
       generation and custom-rule count: keyed rows sorted by key, and the
       names of unkeyed subjects. `structural_unbounded` when they could
       not be listed (every reader then goes). */
    StyleKeyNames *structural_rules;
    size_t structural_rule_count, structural_rule_capacity;
    uint64_t structural_unkeyed_names;
    const Stylesheet *structural_sheet;
    uint64_t structural_generation;
    size_t structural_custom_count;
    bool structural_ready;
    bool structural_unbounded;
    /* layout_reuse_cache_set_structure_filter: the :has() entries the
       current structure change can reach (UINT64_MAX: all). */
    uint64_t structure_entries;
    uint32_t structure_serial;
    /* Elements a :has() change reaches by key rather than by the walk
       (style_has_note_change), dropped from both tables at the flush. */
    StyleHasPending has_pending;
    /* Indices of rules whose selectors can observe a checkbox or radio's
       checked state (:checked, [checked], :default, :indeterminate, and the
       validity pseudo-classes a required control feeds). A toggle drops only
       the retained lists those rules can select; bounded-out means reset. */
#define LAYOUT_REUSE_STATE_RULE_LIMIT 128u
    uint32_t state_rules[LAYOUT_REUSE_STATE_RULE_LIMIT];
    size_t state_rule_count;
    bool state_rules_bounded;
    /* What those rules read of a control's value: whether it is empty, or
       all of it. */
#define LAYOUT_VALUE_STATE_EMPTY UINT8_C(1)
#define LAYOUT_VALUE_STATE_ANY   UINT8_C(2)
    uint8_t value_state;
    bool selector_focus_has_sibling;
    bool selector_has_structure;
    /* :empty or :blank outside a :has() argument, with a sibling
       combinator: a parent's child list can then restyle the parent's
       siblings (`.a:empty + p`), but only a parent carrying the key of a
       compound holding the test (all of them when one has none). */
    bool selector_has_empty;
    /* Which child lists can restyle a child's descendants (sibling tests
       before a descendant combinator), and through which children. */
    StyleStructureKeys structure;
    /* Where a test counting from the end of the siblings can sit: what
       appending a later (hidden) sibling can restyle. */
    StyleTrailingKeys trailing;
    /* What :has() arguments can see of an inserted subtree. These two are
       scanned from the sheet when first needed (hidden_facts_ready). */
    StyleHasArgumentKeys has_arguments;
    bool hidden_facts_ready;
#define LAYOUT_REUSE_EMPTY_KEY_LIMIT 8u
    uint32_t empty_keys[LAYOUT_REUSE_EMPTY_KEY_LIMIT];
    uint8_t empty_key_count;
    bool empty_any;
    /* A complete build records unresolved external visuals (as previews
       always do) for deferred loading after a provisional commit. */
    bool record_unresolved_visuals;
    /* Exact matched-rule lists for whole documents; page caches only, so the
       streaming preview cache never retains matches across parser appends. */
    struct StyleRetainedMatches *matches;
    bool matches_enabled;
    /* A streaming preview's, until adopted
       (layout_reuse_cache_mark_streaming_preview). */
    bool streaming_preview;
    /* The runtime evicts freed subtrees through
       layout_reuse_cache_retire_subtree, so removals, moves and innerHTML
       replacements may invalidate their scope instead of resetting. */
    bool node_retirement;
    bool matches_attempted;
    /* layout_reuse_cache_epoch. */
    uint64_t epoch;
    /* Class/id changes queued for one token-aware pass over the matched
       lists (layout_reuse_cache_flush_invalidations). */
    uint32_t pending_tokens[LAYOUT_REUSE_PENDING_TOKEN_LIMIT];
    size_t pending_token_count;
    const lxb_dom_node_t *pending_nodes[LAYOUT_REUSE_PENDING_NODE_LIMIT];
    size_t pending_node_count;
    bool pending_active;
    bool pending_overflow;
    bool pending_parent_scope;
    /* Retained run measurements (layout_text_cache.c), allocated on first
       use with the style payloads' headroom and released with them under
       pressure; `text_measure_generation` is the optional-glyph generation
       they were measured under, and `text_measure_build_evictions` the
       live entries this build replaced. */
    LayoutTextMeasureEntry *text_measures;
    uint64_t text_measure_generation;
    uint32_t text_measure_capacity;
    uint32_t text_measure_clock;
    uint32_t text_measure_build_evictions;
    bool text_measure_refused;
    /* layout_reuse_cache_yield_text_measures: never admitted again. */
    bool text_measure_yielded;
    /* The path to the last node of a document still being parsed, while
       the cache follows the parse (src/layout_reuse_parser.inc). */
    struct LayoutReuseParserFrontier *parser;
    /* The parse finished: the next prepare or style read restyles what it
       added since the last build, then drops `parser`. */
    bool parser_settling;
    /* Geometry read proofs (layout_reuse_proof_*). `proof_coverage` names
       the last build (LayoutDocument.reuse_serial) every element style of
       which an entry still holds, at `proof_coverage_epoch`; any other
       loss of an entry clears it. While a proof is open each dropped entry
       is kept as a row instead (`proof_rows`, the first drop of a node,
       holding its payload), and nothing new is stored. A style the covered
       build used that the table could not keep (a full probe window) is
       held in `proof_held` instead, and every proof re-checks it. */
#define LAYOUT_REUSE_PROOF_ROW_LIMIT 32u
#define LAYOUT_REUSE_PROOF_HELD_LIMIT 16u
    LayoutReuseStyleEntry proof_rows[LAYOUT_REUSE_PROOF_ROW_LIMIT];
    LayoutReuseStyleEntry proof_held[LAYOUT_REUSE_PROOF_HELD_LIMIT];
    uint8_t proof_row_count;
    uint8_t proof_held_count;
    bool proof_active;
    bool proof_overflow;
    /* The drop under way loses nothing: a re-resolution to the same
       payload, or a freed node's entry. */
    bool proof_quiet;
    /* Between a build's preparation and its take: its own re-resolutions
       replace entries. */
    bool proof_building;
    /* The build under way failed to store a style it resolved. */
    bool proof_build_lost;
    uint32_t proof_build_serial;
    uint32_t proof_coverage;
    uint64_t proof_coverage_epoch;
    uint64_t proof_epoch;
};

/* Called for every style entry an invalidation, eviction or replacement
   drops, before its payload is released. */
void layout_reuse_proof_note_drop(LayoutReuseCache *cache,
                                  const LayoutReuseStyleEntry *entry);
/* A build of `cache` begins (after its preparation) and is taken: the
   serial its layout carries when every style it resolved stayed stored. */
uint32_t layout_reuse_proof_build_begin(LayoutReuseCache *cache);
uint32_t layout_reuse_proof_build_end(LayoutReuseCache *cache,
                                      uint32_t serial, bool complete);

/* Atomic inline boxes (inline-blocks, replaced elements, form controls)
   placed on the line being built. They are laid out at the line top and
   moved to their vertical-align position when the line is flushed. Lines
   nest (an inline-block holds lines of its own), so the entries form one
   bounded stack per layout: a line owns the entries above the depth it
   started at and pops them when it flushes. */
#define LINE_ATOMIC_LIMIT 64
#define LINE_RELATIVE_LIMIT 4
/* A line's boxes positioned by their own insets; any more move with it. */
#define LINE_INSET_LIMIT 4

/* What one box added to the document: [start, end) of each list. */
typedef struct {
    uint32_t command_start, command_end;
    uint32_t link_start, link_end;
    uint32_t control_start, control_end;
    uint32_t node_box_start, node_box_end;
} LineInsetRange;
enum {
    LINE_ATOMIC_BASELINE,
    LINE_ATOMIC_TOP,
    LINE_ATOMIC_BOTTOM,
    LINE_ATOMIC_FLOAT
};
typedef struct {
    lxb_dom_node_t *node;
    /* When command_end is nonzero the box is these commands plus the
       node's own box (replaced elements and form controls paint their
       background and borders around the box range); otherwise the node's
       retained subtree is moved. */
    uint32_t command_start;
    uint32_t command_end;
    /* Interaction regions registered outside the node's own box range. */
    uint32_t extra_link_start;
    uint32_t extra_link_end;
    uint32_t extra_control_start;
    uint32_t extra_control_end;
    /* Margin-box top (absolute) and height. */
    int top;
    int height;
    /* Distance from the margin-box top to the point that sits on the line
       baseline (the box baseline, or its middle for vertical-align:middle). */
    int baseline;
    uint8_t mode;
} LineAtomic;
typedef struct {
    size_t count;
    LineAtomic entries[LINE_ATOMIC_LIMIT];
} LineAtomicStack;

typedef struct {
    lxb_dom_node_t *node;
    const lxb_dom_node_t *containing_node;
    int bottom;          /* a length, or a percentage */
    bool percent;
    bool from_bottom;    /* `bottom` without `top` */
    bool fixed_x, fixed_y;  /* an inset places it on this axis */
} LayoutInsetAnchored;

typedef struct {
    int start, height;  /* from the grid's content box */
    uint16_t weight;    /* of an fr row */
    bool automatic;
} LayoutGridRow;

typedef struct {
    const lxb_dom_node_t *node;
    uint16_t rows, items;
    /* `rows` LayoutGridRows, then the first and last row of each in-flow
       item in placement order. */
    LayoutGridRow *row;
} LayoutGridRows;

/* Ordered lists whose numbering a build remembers at once. */
#define LAYOUT_LIST_MARKER_MEMO 4u

typedef struct {
    LayoutDocument *layout;
    const PocDocument *document;
    const Stylesheet *sheet;
    const FontSet *fonts;
    const WebFontSet *web_fonts;
    /* Result of the most recently completed block, consumed immediately by
       its inline parent. Transient, not per-node retained baseline storage. */
    const lxb_dom_node_t *completed_baseline_node;
    int completed_first_baseline;
    int completed_last_baseline;
    /* Its border-box height had its own height been automatic, or -1 when
       this layout does not tell (a flex item's content minimum). */
    int completed_natural_height;
    const ImageResources *images;
    LayoutCounterEntry *counter_entries;
    struct LayoutCounterCursor *counter_cursors;
    /* The entry of the element a counter was last printed for. */
    size_t counter_lookup;
    /* Generated text in the making. */
    char *generated_scratch;
    size_t generated_scratch_capacity;
    size_t counter_entry_count;
    size_t counter_entry_capacity;
    bool counter_entries_bounded_out;
    bool counter_entries_prepared;
    bool counter_entries_allocation_failed;
    /* Counter values generated content has resolved so far, including
       those inside retained measurements a lookup returned: a measurement
       that saw this move printed a counter. */
    uint32_t counter_reads;
    size_t trace_paint_lines;
    size_t trace_flex_translate_lines;
    size_t trace_flex_sizing_lines;
    uint64_t style_resolutions;
    uint64_t flow_profile_last_us;
    LayoutFlowPhase flow_profile_phase;
    bool flow_profile_active;
    uint64_t style_cache_hits;
    uint64_t style_cache_misses;
    uint64_t style_resolve_us;
    uint64_t style_rule_queries_at_start;
    uint64_t style_rule_candidates_at_start;
    uint64_t style_variable_lookups_at_start;
    uint64_t style_variable_rule_candidates_at_start;
    uint64_t style_variable_cache_hits_at_start;
    uint64_t style_variable_cache_misses_at_start;
    uint64_t style_variable_cache_negative_hits_at_start;
    uint64_t style_variable_cache_evictions_at_start;
    size_t style_variable_cache_bytes;
    bool style_variable_cache_owned;
    bool style_selector_cooperation_owned;
    StyleAncestorBloomCache ancestor_bloom_cache;
    uint64_t style_deferred_rule_applications_at_start;
    uint64_t style_deferred_rule_us_at_start;
    uint64_t style_cache_clock;
    uint64_t intrinsic_width_visits;
    uint64_t intrinsic_min_visits;
    uint64_t intrinsic_cache_hits;
    uint64_t intrinsic_cache_misses;
    uint64_t intrinsic_cache_clock;
    uint64_t intrinsic_paired_text_measurements;
    uint64_t margin_collapse_visits;
    /* The containing width for the percentage margins of the boxes a margin
       collapse walk looks into, set by the block that starts the walk. */
    int margin_collapse_basis;
    /* Whether the margins of the block last asked for its top margin
       (layout_block_collapsed_block_top_margin) collapse through it. */
    bool margin_collapses_through;
    /* The margins that met at the edge last asked for: a sum of them says
       too little where more meet them. */
    int margin_edge[2];
    uint64_t margin_cache_hits;
    uint64_t margin_cache_misses;
    uint64_t margin_cache_clock;
    uint64_t flat_iterator_passes;
    uint64_t flat_iterator_yields;
    uint64_t flex_iterator_passes;
    uint64_t flex_iterator_yields;
    uint64_t flex_basis_resolutions;
    uint64_t flex_minimum_resolutions;
    LayoutBlockScratch *block_scratch_pages[LAYOUT_BLOCK_SCRATCH_PAGE_COUNT];
    size_t block_scratch_page_count;
    size_t block_scratch_allocation_failures;
    size_t tree_call_depth;
    size_t max_tree_call_depth;
    size_t depth_fallback_count;
    size_t fallback_visits;
    bool depth_limit_reported;
    bool failure_reported;
    bool intrinsic_pair_mode;
    /* Prevent an intrinsic min/max constraint from recursively applying
       itself while its content contribution is being measured. */
    lxb_dom_node_t *intrinsic_constraint_node;
    /* Pictures count as empty in a measurement of overflowing content. */
    bool intrinsic_without_pictures;
    LayoutStyleCacheEntry style_cache[LAYOUT_STYLE_CACHE_CAPACITY];
    /* The generated boxes styled last: planning, measuring and placing an
       icon ask for the same one in turn. */
    LayoutPseudoStyle pseudo_styles[LAYOUT_PSEUDO_STYLE_CAPACITY];
    unsigned pseudo_style_next;
    LayoutIntrinsicCacheEntry
        intrinsic_cache[LAYOUT_INTRINSIC_CACHE_CAPACITY];
    LayoutMarginCacheEntry margin_cache[LAYOUT_MARGIN_CACHE_CAPACITY];
    TableTracks table_tracks[LAYOUT_TABLE_TRACK_SLOTS];
    /* Borrowed for the row being placed, including its cell descendants. */
    const lxb_dom_node_t *placing_table_row;
    TableTracks *placing_row_tracks;
    size_t table_track_count;
    uint32_t table_track_clock;
    LayoutStackingContext *stacking_contexts;
    size_t stacking_context_count;
    /* The element whose background is the canvas (layout_begin_canvas). */
    const lxb_dom_node_t *canvas_node;
    size_t stacking_context_capacity;
    LayoutVisibilityRange *visibility_ranges;
    size_t visibility_range_count;
    size_t visibility_range_capacity;
    LayoutGeneratedBox *generated_boxes;
    size_t generated_box_count;
    size_t generated_box_capacity;
    LayoutPositionedRange *positioned_ranges;
    size_t positioned_range_count;
    size_t positioned_range_capacity;
    /* A range could not be recorded: paint positioned commands in source
       order rather than with an incomplete unit tree. */
    bool positioned_ranges_lost;
    uint64_t slice_started_ns;
    size_t slice_units;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    size_t safe_point_clock_checks;
    size_t safe_point_time_yields;
#endif
    lxb_dom_node_t *slice_last_node;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    /* Stall attribution: where the current slice began. */
    lxb_dom_node_t *slice_first_node;
#endif
    /* Nonzero only for the ephemeral first-paint pass. Work whose normal-flow
       origin reaches this CSS y coordinate can be deferred to the
       authoritative build. */
    int preview_y_limit;
    /* A build laid out through one node (layout_build_context_through):
       preview_y_limit stays 0 until that node's box is recorded, then
       limits the rest. Tables measure every row, so none above the cut is
       measured from its first rows only. */
    bool preview_through;
    bool record_unresolved_visuals;
    /* This pass owns the sheet's container-query log: containers record
       their content box as layout learns it, and nothing measured by an
       earlier pass (reused container-dependent styles, intrinsic sizes,
       table rows) stands in for an evaluation the log would miss. */
    bool container_live;
    /* Inline elements visited, for time-only checkpoints inside a block's
       inline content (block layout checkpoints once per block). */
    size_t inline_visits;
    bool preview_truncated;
    /* Inside layout_measure_block. */
    bool measuring;
    /* The rows of content-sized grids that an enclosing flex or grid line may
       still stretch, latest last (layout_restretch_grid). */
    LayoutGridRows *grid_rows;
    size_t grid_rows_count, grid_rows_capacity;
    /* Absolutely positioned boxes placed from the bottom of their containing
       block, which move with it if a flex or grid line resizes it, and those
       with a box between them and their containing block, which stay when
       only that box moves (layout_keep_anchored). */
#define LAYOUT_INSET_ANCHORED_LIMIT 256u
    LayoutInsetAnchored *inset_anchored;
    size_t inset_anchored_count, inset_anchored_capacity;
    /* How many older notes made room for later ones. */
    size_t inset_anchored_dropped;
    /* A grid container may assign a definite stretched row size without
       mutating the retained computed style. The node key makes this safe
       across recursive child layout. */
    lxb_dom_node_t *assigned_grid_node;
    int assigned_grid_height;
    bool assigned_grid_height_valid;
    /* The stretched grid height is a minimum: the item sits in a row that
       may still grow to its content (an fr row, CSS Grid 7.2.4). */
    bool assigned_grid_minimum;
    /* Not when a percentage height inside it resolved against that height:
       its content then says nothing about its minimum. */
    bool assigned_grid_definite;
    uint32_t percent_height_count;
    LayoutAssignedGridTracks assigned_grid_tracks;
    lxb_dom_node_t *assigned_flex_node;
    int assigned_flex_height;
    bool assigned_flex_minimum;
    /* With the minimum: the item's declared height, past which its content
       does not make it taller; 0 for none. */
    int assigned_flex_limit;
    uint32_t unresolved_height_count;
    /* Floats and inline-blocks are laid out at their own (shrink-to-fit or
       declared) width, but their percentage margins, padding and
       min/max-width still refer to the containing block (CSS 2.1 10.2,
       10.3.5, 10.3.9). Keyed by node like the assigned flex/grid sizes
       above. */
    lxb_dom_node_t *percentage_basis_node;
    int percentage_basis_width;
    /* Bottom-anchored absolutely positioned boxes placed while their
       containing block's height was still auto (layout_block): moved to
       the block's final padding-box bottom once it is known. A box past
       the limit keeps its placement. */
    LayoutBottomFixup *bottom_fixups;
    size_t bottom_fixup_count;
    size_t bottom_fixup_capacity;
    /* Absolute descendants whose height or vertical position depends on an
       auto-height containing block (percentage heights or vertical insets,
       or both vertical insets with an auto height or auto margins) wait
       for its used padding box. No second layout or raster. `paint_anchor`
       is the command index they would have started at; command insertion
       keeps it current. */
    LayoutPositionedHeightJob *positioned_height_jobs;
    size_t positioned_height_job_count;
    size_t positioned_height_job_capacity;
    /* The active floats of the blocks being laid out, outermost first. */
    struct FloatExclusion *float_pool;
    size_t float_pool_count, float_pool_capacity;
    /* Where the justified lines being laid out may be spread: the ends in
       26.6 pixels of what stands before their spaces, outermost first. */
    int *line_gaps;
    size_t line_gap_count, line_gap_capacity;
    LayoutDeferredPaint *deferred_paint;
    size_t deferred_paint_count;
    size_t deferred_paint_capacity;
    LayoutFloatCover *float_covers;
    size_t float_cover_count;
    size_t float_cover_capacity;
    /* The last deferred box left in place: its anchor and command end. */
    size_t deferred_in_place_anchor;
    size_t deferred_in_place_end;
    /* Deferred boxes are numbered as they are queued, which is tree order
       (layout_deferred_sequence). Two of them can hold the same anchor
       without being neighbours in the tree: one queued before a positioned
       box began, the other inside it before it emitted anything. The
       numbers of the box left in place and of the last recorded range tell
       a box that follows one of them from a box that precedes it. */
    uint32_t deferred_sequence;
    uint32_t deferred_in_place_sequence;
    uint32_t deferred_last_sequence;
    LayoutAnchorTable *anchors;
    const LayoutAnchorActive *anchor_active;
    /* Queued anchor-positioned boxes waiting for a containing block's
       layout_block to finish (layout_anchor_finish_host). */
    size_t anchor_host_jobs;
    LineAtomicStack line_atomics;
    /* The block whose descendants layout_block is currently placing. A box
       reached through an inline or display:contents <a href> between it and
       this container belongs to that link (see layout_container_link). */
    lxb_dom_node_t *link_container;
    /* The line clamp of the formatting context being laid out, or NULL.
       Command insertion keeps its range current. */
    LayoutLineClamp *line_clamp;
    /* Per-command blur is separately bounded by radius and raster area.
       This counter bounds their aggregate per-frame work; overflow disables
       the cosmetic effect for the whole layout so fixed chrome can return to
       the retained cache instead of repeatedly traversing and blurring it. */
    uint8_t backdrop_filter_count;
    uint8_t focus_inset_slot_count;
    uint8_t focus_inset_offscreen_slots;
    uint8_t focus_pseudo_visibility_slots;
    bool backdrop_filter_disabled;
    /* A declared-video label is discovered only if an authored <video>
       actually reaches paint. The retained copies live in LayoutDocument's
       bounded generated-text arena, so draw commands never point at this
       ephemeral build context or a temporary discovery result. */
    const char *declared_video_title;
    const char *declared_video_duration;
    size_t declared_video_title_length;
    size_t declared_video_duration_length;
    bool declared_video_scanned;
    bool document_bidi_text_present;
    bool document_bidi_markup_present;
    /* layout_bidi_prepare(): when set, a formatting context needs the bidi
       pipeline only if it is authored bidi, some element can change
       direction, or it is an ancestor of RTL text (the sorted set below). */
    bool bidi_prepared;
    bool bidi_direction_change_possible;
    lxb_dom_node_t **bidi_rtl_ancestors;
    size_t bidi_rtl_ancestor_count;
    /* Style resolution performed by bidi scans (lab and validation
       builds), which bidi_us leaves out. */
    uint64_t bidi_scan_style_us;
    bool cancelled;
    LayoutReuseCache *reuse;
    /* Per ordered list (the few most recent, so lists nested in items keep
       their parents'): the <li> numbered last and its ordinal, so the next
       item counts on from it instead of from the list's start, and a
       reversed list's item count (layout_list_item_ordinal). The DOM does
       not change during a build. */
    struct {
        const lxb_dom_node_t *list;
        const lxb_dom_node_t *item;
        int ordinal;
        int count;
        bool counted;
    } list_markers[LAYOUT_LIST_MARKER_MEMO];
    /* The text of a disc, circle or square, once made: every item's. */
    struct {
        const char *text;
        size_t length;
    } bullets[3];
#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PROFILE_LAYOUT_FLOW)
    size_t pseudo_resolutions, pseudo_generated, pseudo_absence_hits;
#endif
} LayoutContext;

/* A CSS replacement uses the existing source-keyed stylesheet-image role.
   It remains distinct from the element's markup image and background URL. */
static inline const ImageResource *layout_replaced_image(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style)
{
    if (!style->generated_image)
        return images_find_node(context->images, node);
    if (context->reuse != NULL) context->reuse->pictures_as_content = true;
    return images_find_background_source(context->images, node,
        style->generated_text, PSEUDO_NONE);
}

/* Shared between the layout job (layout.c) and the reuse cache
   (layout_reuse.c): release the retained counter entries, and drop what a
   container-state change makes stale. */
void layout_reuse_clear_counters(LayoutReuseCache *cache);
void layout_reuse_container_state_changed(LayoutReuseCache *cache);
/* A pseudo-element of `node` known, from the reuse cache, to generate
   nothing when resolved from `parent` (its element's style, or for
   ::before/::after any adjusted copy of it): layout skips resolving it
   again. Callers read only generated_content of an absent
   pseudo-element. */
bool layout_reuse_pseudo_absent(const LayoutReuseCache *cache,
                                const Stylesheet *sheet,
                                const lxb_dom_node_t *node,
                                PseudoElement pseudo,
                                const ComputedStyle *parent);
/* Records a resolution's outcome (sheet->variable_read_names holding the
   custom properties it read). */
void layout_reuse_note_pseudo(LayoutReuseCache *cache,
                              const Stylesheet *sheet,
                              const lxb_dom_node_t *node,
                              PseudoElement pseudo,
                              const ComputedStyle *parent,
                              const ComputedStyle *result);
#ifndef TILEFINCH_NO_TRACE
/* TILEFINCH_TRACE_INVALIDATION_VERIFY: a pseudo-element the cache reported
   absent, resolved straight from the sheet (src/layout_reuse_verify.inc). */
void layout_reuse_verify_pseudo_absent(const LayoutReuseCache *cache,
                                       const Stylesheet *sheet,
                                       lxb_dom_node_t *node,
                                       PseudoElement pseudo,
                                       const ComputedStyle *parent);
#endif

#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PROFILE_LAYOUT_FLOW)
typedef struct {
    LayoutContext *context;
    LayoutFlowPhase previous;
    bool changed;
} LayoutFlowScope;
void layout_flow_profile_begin(LayoutContext *context);
void layout_flow_profile_end(LayoutContext *context);
void layout_flow_profile_report(LayoutContext *context);
LayoutFlowScope layout_flow_scope_enter(LayoutContext *context,
                                        LayoutFlowPhase phase);
void layout_flow_scope_leave(LayoutFlowScope *scope);
/* Cleanup covers early returns as well as recursive calls. Equal nested
   phases do not read the clock, and each interval is charged exactly once. */
#define LAYOUT_FLOW_SCOPE(context, phase) \
    LayoutFlowScope flow_scope __attribute__((cleanup(layout_flow_scope_leave))) \
        = layout_flow_scope_enter((context), (phase))
#else
#define LAYOUT_FLOW_SCOPE(context, phase) ((void) 0)
#define layout_flow_profile_begin(context) ((void) 0)
#define layout_flow_profile_end(context) ((void) 0)
#define layout_flow_profile_report(context) ((void) 0)
#endif
ComputedStyle layout_style_for_pseudo(LayoutContext *context,
                                      lxb_dom_node_t *node,
                                      PseudoElement pseudo,
                                      const ComputedStyle *parent);

/* Records the target (or finds its earlier record); NULL when the layout
   keeps no record of it. */
ImagePriorityTarget *layout_note_unresolved_external_visual(
    LayoutContext *context, lxb_dom_node_t *node, const char *source,
    uint8_t kind, PseudoElement pseudo);
/* Gives each recorded single-layer element background its border box (CSS
   pixels) once the layout's boxes are final, and each recorded element
   mask its box when layout placed one. */
void layout_size_background_visuals(LayoutDocument *layout);
/* Records a single-layer mask's declared box (layout_declared_box_size)
   and mask-size on its unresolved target, for the loader. */
void layout_size_mask_visual(LayoutContext *context,
                             ImagePriorityTarget *target,
                             const ComputedStyle *style);

/* The first stop records the traversal prefix (LayoutDocument
   preview_cut_*): everything recorded before it is laid out exactly as the
   complete build lays it out. */
inline void layout_note_preview_cut(LayoutContext *context, bool inexact)
{
    LayoutDocument *layout = context->layout;
    if (!context->preview_truncated && layout != NULL) {
        layout->preview_cut_link_count = layout->link_count;
        layout->preview_cut_control_count = layout->control_count;
        layout->preview_cut_box_count = layout->node_box_count;
        layout->preview_cut_command_count = layout->count;
    }
    if (inexact && layout != NULL) layout->preview_inexact = true;
    context->preview_truncated = true;
}

/* layout_build_context_through: the first box recorded for `nodes` (each
   target and its nearest ancestors, so one that records no box of its own
   is still passed) sets *limit to that box's y plus depth. */
#define LAYOUT_PREVIEW_THROUGH_NODES 16u
typedef struct LayoutPreviewThrough {
    const lxb_dom_node_t *nodes[LAYOUT_PREVIEW_THROUGH_NODES];
    size_t count;
    int depth;
    int *limit;
} LayoutPreviewThrough;

/* A cut inside the container whose box starts at `top` may move what it
   laid out before the cut, where the complete layout never places it
   (LayoutDocument preview_moved_top). */
static inline void layout_note_preview_moved(LayoutContext *context,
                                             int top)
{
    LayoutDocument *layout = context->layout;
    if (layout == NULL) return;
    if (!layout->preview_moved || top < layout->preview_moved_top)
        layout->preview_moved_top = top;
    layout->preview_moved = true;
}

/* layout_note_preview_cut for an inexact cut inside the container at
   `top`. */
static inline void layout_note_preview_inexact(LayoutContext *context,
                                               int top)
{
    layout_note_preview_cut(context, true);
    layout_note_preview_moved(context, top);
}

static inline bool layout_preview_limit_reached(LayoutContext *context,
                                                int y)
{
    if (context == NULL || context->preview_y_limit <= 0
        || y < context->preview_y_limit) return false;
    layout_note_preview_cut(context, false);
    return true;
}

/* A stop for runaway pages; neighbouring floats of one row share an entry. */
#define LAYOUT_FLOAT_LIMIT 8192u

typedef struct FloatExclusion {
    int x;
    int right;
    int top;
    int bottom;
    uint8_t side; /* a FloatMode */
    /* What is left of the rounded percentages up to this edge. */
    int8_t fraction;
    /* The (first) floating element, or NULL for a generated box. */
    const lxb_dom_node_t *node;
} FloatExclusion;

typedef struct {
    lxb_dom_node_t *node;
    int x;
    int y;
    int width;
    int height;
    /* A minimum height is a provisional padding-box bound, not the final
       containing-block height for bottom-positioned descendants. */
    bool height_provisional;
    bool direction_rtl;
    bool fixed_direction_rtl;
    /* CSS transforms, filters, perspective, containment, and an authored
       will-change establish a separate containing block for fixed
       descendants. Keep it alongside the ordinary positioned ancestor: a
       nearer position:relative ancestor must not erase an earlier transform. */
    lxb_dom_node_t *fixed_node;
    int fixed_x;
    int fixed_y;
    int fixed_width;
    int fixed_height;
    /* The active floats around the box, in LayoutContext.float_pool. */
    uint32_t float_base, float_count;
    /* The relatively positioned inline box that is the containing block
       instead of `node`: its rectangle is known once its lines are placed.
       The other fields are those of the block around it. */
    lxb_dom_node_t *inline_host;
} PositionedBox;

/* Whether `height` is the block's, rather than not known yet. A finished
   or declared height of 0 is one. */
static inline bool positioned_box_height_known(const PositionedBox *box)
{
    return box->height > 0
        || (box->height == 0 && box->node != NULL && !box->height_provisional);
}

struct ClipShapePolygon;
/* Clips a box to a polygon, which the layout takes over, in `clip_box`. */
bool layout_set_box_clip_polygon(LayoutDocument *layout, size_t index,
                                 struct ClipShapePolygon *polygon,
                                 StyleOverflowClipBox clip_box);
/* Gives the box of `node`, just recorded, the gradients of its mask, which
   cover its commands from `command_start` on. Where only the content can
   take it, the fill at `background` gets a ramp of its own; -1 for none. */
void layout_apply_mask(LayoutContext *context, lxb_dom_node_t *node,
                       const ComputedStyle *style, size_t command_start,
                       size_t background);
/* What a box clips, as it is turned with it; `turned` holds the bounds it is
   about to get. Upright when the memory is refused. */
void layout_turn_box_clip(LayoutDocument *layout, size_t index,
                          const LayoutNodeBox *turned, float x, float y,
                          const float turn[4]);
/* Moves an outline into the layout's table and gives its clip code, or
   CLIP_SHAPE_CODE_NONE without room for it. */
int layout_store_clip_polygon(LayoutDocument *layout,
                              struct ClipShapePolygon *polygon);
/* Records the box of an inline picture whose commands start at
   `command_start`, `image_command` its picture's when `has_image`, and clips
   it to its clip-path. */
bool layout_add_picture_box(LayoutContext *context, lxb_dom_node_t *node,
                            const ComputedStyle *style, int x, int y,
                            int width, int height, size_t command_start,
                            size_t image_command, bool has_image,
                            size_t link_start, size_t control_start);
/* A block container's line-height in 26.6 pixels, or its face's normal
   height; zero for an authored zero. */
int layout_inline_style_line_height_fixed(
    LayoutContext *context, const ComputedStyle *style);

static inline bool layout_style_establishes_fixed_containing_block(
    const ComputedStyle *style)
{
    return style != NULL
        && (style->has_transform || style->has_perspective
            || style->has_filter || style->has_layout_containment
            || style->will_change_transform);
}

/* LinkRegion.url_length's largest value. */
#define LAYOUT_LINK_URL_LENGTH_LIMIT ((UINT32_C(1) << 29) - 1u)

/* The largest command index a node box holds; a command insertion at or
   after it changes nothing in the box. */
static inline uint32_t layout_node_box_command_max(const LayoutNodeBox *box)
{
    uint32_t maximum = box->command_start;
    if (box->command_end > maximum) maximum = box->command_end;
    if (box->scroll_command_start > maximum)
        maximum = box->scroll_command_start;
    if (box->scroll_command_end > maximum) maximum = box->scroll_command_end;
    return maximum;
}

/* Keep `bounds` an upper bound after entry `index` came to hold command
   index `value`. */
static inline void layout_run_bounds_raise(LayoutRunBounds *bounds,
                                           size_t index, uint32_t value)
{
    if (bounds->bounds == NULL) return;
    size_t run = index / LAYOUT_BOUND_RUN;
    if (run >= bounds->capacity) {
        bounds->lost = true;
        return;
    }
    if (value > bounds->bounds[run]) bounds->bounds[run] = value;
}

/* The bounds covering `count` entries, or NULL when every entry must be
   examined. */
static inline uint32_t *layout_run_bounds_for(LayoutRunBounds *bounds,
                                              size_t count)
{
    size_t runs = count / LAYOUT_BOUND_RUN + (count % LAYOUT_BOUND_RUN != 0);
    return bounds->lost || runs > bounds->capacity ? NULL : bounds->bounds;
}

bool layout_run_bounds_grow(Budget *budget, LayoutRunBounds *bounds,
                            size_t entries);
void layout_run_bounds_release(Budget *budget, LayoutRunBounds *bounds);

typedef struct {
    int largest_positive;
    int smallest_negative;
    bool valid;
} CollapsedMargin;

typedef struct {
    int start_x;
    int base_left;
    int x;
    int x_fixed;
    int right;
    int base_right;
    int y;
    int y_fixed;
    int line_height;
    int line_height_fixed;
    int line_gap;
    /* The block container's own line-height (CSS 2.1 strut). Applied when
       a line's inline content contributed no height at all, so a run with
       line-height: 0 cannot collapse its parent's line and pull the next
       block up over it. Other lines keep the engine's content-derived
       height. Zero when the container is unknown. */
    int strut_fixed;
    /* The strut's baseline from the line top, used to align atomic inline
       boxes on lines without text (CSS 2.1 10.8.1). Zero in quirks-mode
       documents, whose image-only lines have no strut. */
    int strut_baseline;
    /* The same of the inline boxes with content on the line, above and below
       the baseline, where one has a line height of its own. */
    int16_t inline_ascent, inline_descent;
    /* What the open boxes that repeat their edges on every line take of its
       room: in `start_x`, and in `right`. */
    int16_t clone_start, clone_end;
    int first_baseline;
    int last_baseline;
    bool has_baseline;
    /* The block's atomic-inline stack and the depth this line owns from. */
    LineAtomicStack *atomics;
    size_t atomic_base;
    /* The authored first-line indent is distinct from the temporary
       inline-start displacement imposed by active floats. */
    int first_line_indent;
    bool pending_space;
    bool find_block_start;
    bool has_text_character;
    bool previous_atomic;
    /* The line ends with a space of preserved white space. */
    bool preserved_space;
    /* Tracking stays in signed 26.6 pixels across inline boundaries. */
    int16_t pending_space_letter_spacing;
    /* The collapsed space's own width: it keeps the font of the text it was
       authored in, not of the text after it. */
    int pending_space_fixed;
    bool x_fixed_valid;
    bool y_fixed_valid;
    /* See layout_carry_fraction(): of the inline boxes on this line, and of
       the floats at its start and end. */
    int8_t box_fraction;
    int8_t start_fraction;
    int8_t right_fraction;
    uint32_t text_generation;
    /* The text_generation at which a zero-width space or a soft hyphen came
       last: the line may break there. */
    uint32_t break_generation;
    struct InlineCssomOpenBox *cssom_open;
    /* The document text about to be flowed, for what markup joins to it. For
       the text of a ::before or ::after, the element it belongs to, the
       element's style and the pseudo's own edges after the text. */
    lxb_dom_node_t *text_node;
    const ComputedStyle *text_host_style;
    int text_host_edges;
    PseudoElement text_pseudo;
    /* The width a balanced paragraph of several texts wraps at: 0 before its
       first text, below 0 where it has none. */
    int balance_width;
    /* The first and last block-level boxes laid out inside the inline
       element now open: they interrupt its background. */
    const lxb_dom_node_t *split_first;
    const lxb_dom_node_t *split_last;
    uint16_t cssom_line;
    /* The baseline of the reported boxes where no content gives the line
       one. */
    int fragment_baseline;
    LayoutDocument *layout;
    size_t command_start;
    size_t link_start;
    size_t control_start;
    size_t node_box_start;
    TextAlign text_align;
    /* The side of a line that text did not wrap, or 0 for the same one;
       TEXT_ALIGN_JUSTIFY spreads such lines too. */
    TextAlign text_align_last;
    /* text-align: justify, and whether text wrapped the line. */
    bool justify, wrapped;
    /* The block's own text never wraps, so its lines have no place to go on
       below a float. */
    bool never_wraps;
    size_t gap_base;
    bool direction_rtl;
    /* The commands [start, end) of the list marker on this line, and the
       room an inside one takes before the text. An outside one stays by the
       box's start edge, however the line's text is aligned or ordered. */
    bool marker_outside;
    uint32_t marker_start, marker_end;
    int marker_room;
    PositionedBox positioned_box;
    /* In-flow percentage heights use the immediate block's definite
       content height, not the nearest positioned ancestor. Zero is auto. */
    int containing_height;
    bool floats_enabled;
    bool first_inline_block_collapses_top;
    /* The margin of the last block placed in this flow, which the next one
       collapses with; blocks inside inline elements share it. NULL where
       margins do not collapse. */
    CollapsedMargin *block_margin;
    bool inline_overflow_ellipsis;
    /* How far the content of any line reaches past the block's end edge,
       in pixels. */
    int line_overflow;
    /* The line clamp this line counts for, or NULL. */
    LayoutLineClamp *clamp;
    /* The line's floats in LayoutContext.float_pool, whose last ones they
       are while no block inside is laid out. The first float_inherited are
       of the blocks around it, which share them. */
    uint32_t float_base, float_count, float_inherited;
    /* The finished block leaves its floats to the line it stood in. */
    bool floats_shared;
    /* Unset for a line that holds only text. */
    LayoutContext *context;
    LayoutBidiFlow *bidi_flow;
    bool bidi_pipeline_expected;
    /* Relative inline offsets already applied to this line's commands
       [start, end); line alignment discounts them from the line height. */
    uint8_t relative_count;
    uint32_t relative_start[LINE_RELATIVE_LIMIT];
    uint32_t relative_end[LINE_RELATIVE_LIMIT];
    int relative_dy[LINE_RELATIVE_LIMIT];
    /* Positioned boxes on this line placed by their own left or right:
       aligning the line's text does not move them. */
    uint8_t inset_count;
    LineInsetRange inset[LINE_INSET_LIMIT];
} LineState;

bool layout_line_clamp_overflow(LineState *line);

/* The last line allowed is full: anything more ends in its marker. */
static inline bool line_clamp_pending(const LineState *line)
{
    return line->clamp != NULL && line->clamp->pending;
}

/* The marker is there and nothing more is laid out. */
static inline bool line_clamp_ended(const LineState *line)
{
    return line->clamp != NULL && line->clamp->ended;
}

/* How far a tab at `position` from the start of its line moves, where a
   space is `space` wide with its word spacing; all 26.6. */
int layout_tab_advance(const ComputedStyle *style, int space, int position);
bool layout_control_text_fit(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *style, size_t start,
                             int x, int width);
/* An <rt> in the <ruby> it annotates, and the width of the base before it. */
static inline bool layout_node_is_ruby_text(const lxb_dom_node_t *node)
{
    return document_node_is_tag(node, LXB_TAG_RT)
        && document_node_is_tag(node->parent, LXB_TAG_RUBY);
}
int layout_ruby_base_width(LayoutContext *context, lxb_dom_node_t *text,
                           const ComputedStyle *ruby, int limit);
LineInsetRange layout_line_inset_begin(const LayoutDocument *layout);
void layout_line_static_position(LayoutContext *context,
                                 lxb_dom_node_t *node,
                                 const ComputedStyle *parent,
                                 const LineState *line,
                                 const ComputedStyle *style, int *x, int *y);
void layout_line_inset_end(LineState *line, const ComputedStyle *style,
                           LineInsetRange range);

/* 26.6 fixed-point helpers. They saturate at the int range and stay in
   32-bit arithmetic (no soft 64-bit operations on the PSP); right shifts of
   negative values are arithmetic on every supported compiler. */
static inline int layout_fixed_from_integer(int value)
{
    if (value >= (1 << 25)) return INT_MAX;
    if (value < -(1 << 25)) return INT_MIN;
    return value * 64;
}

static inline int layout_fixed_floor(int value)
{
    return value >> 6;
}

static inline int layout_fixed_ceil(int value)
{
    return (value >> 6) + ((value & 63) != 0);
}

static inline int layout_fixed_fraction(int value)
{
    return value & 63;
}

/* Shared out-of-line implementations: the saturating 64-bit forms are
   larger than a call. */
int layout_fixed_add(int left, int right);
int layout_fixed_subtract(int left, int right);

typedef struct {
    bool active;
    int margin_top;
    int margin_right;
    int margin_bottom;
    int margin_left;
    int border_height;
    ClearMode clear_mode;
    /* A table, flow-root, flex or grid box roots its own formatting
       context: margins never collapse through it, even when empty. */
    bool formatting_root;
} GeneratedPseudoFlow;


typedef struct {
    LayoutContext *context;
    lxb_dom_node_t *container;
    lxb_dom_node_t *cursor;
    ComputedStyle container_style;
    bool include_whitespace;
} FlatItemIterator;

typedef struct {
    lxb_dom_node_t *node;
    ComputedStyle parent_style;
    ComputedStyle style;
    bool anonymous_text;
    PseudoElement generated_pseudo;
    LayoutNodeBox *generated_box;
} FlatItem;

typedef struct {
    const lxb_dom_node_t *node;
    int offset;
} FlexBaseline;

#define FLEX_MAIN_LIMIT 128u
/* Items a measured column may have: a long list beside one growing panel is
   ordinary, and the resolver's passes stay bounded by the square of this. */
#define LAYOUT_MEASURED_COLUMN_LIMIT 1024u
typedef struct {
    int basis, inner, minimum, maximum, grow, result, natural;
    unsigned shrink;
    bool frozen;
    int16_t fraction; /* see layout_carry_fraction() */
} FlexMainItem;

typedef struct {
    Budget *budget;
    /* The distinct `order` values, one walk each, when `active`. */
    int *values;
    size_t count;
    bool active;
    bool no_generated_items;
    LayoutNodeBox *generated_boxes;
    LayoutNodeBox inline_generated_boxes[2];
    FlexBaseline *baselines;
    size_t baseline_count;
    FlexMainItem *main_items;
    /* A measured column's items: completed_natural_height plus one, or 0. */
    int *natural_heights;
    /* Items in flow. */
    size_t item_count;
    /* Or every item, those out of flow too, in the order they go in. */
    lxb_dom_node_t **ordered_nodes;
    size_t ordered_count;
    uint8_t *line_starts;
} FlexOrderPlan;

typedef struct {
    FlatItemIterator source;
    const FlexOrderPlan *plan;
    size_t order_index;
    unsigned generated_phase;
} FlexItemIterator;

#define FLEX_ORDER_VALUE_LIMIT 32u
#define FLEX_ORDER_ITEM_LIMIT 65536u
#define GRID_TRACK_LIMIT GRID_TRACK_REPEAT_LIMIT
/* Rows of the occupancy window, and of the explicit/fixed-size row tables
   kept on the stack. */
#define GRID_PLACEMENT_ROW_LIMIT 64
/* Rows a grid can have in all. Rows past the window's 64 are reached by
   sliding it (grid_placement_slide) and sized in a Budget-charged table
   that layout_block_grid.c allocates only for grids that need it. */
#define GRID_IMPLICIT_ROW_LIMIT 4096

/* Grid auto-placement is transient and deliberately fixed-size. One word per
   row of a 64-row window is an occupancy bitmap for the supported columns;
   no placement matrix or per-item retained allocation reaches the page.
   Row-flow auto-placement moves forward, so when it runs past the window
   the window slides down to the search position: the rows it leaves are
   then treated as full (a dense or explicitly placed item can no longer go
   back into a hole there). */
_Static_assert(GRID_TRACK_LIMIT < 32,
               "grid occupancy rows are 32-bit column bitmaps");
/* Items locked to a major-axis track (a definite row in row flow) whose
   minor-axis position the reservation pass records; later locked items are
   placed in document order like before. */
#define GRID_LOCKED_ITEM_LIMIT 64
#define GRID_LOCKED_NO_FIT UINT8_MAX
_Static_assert(GRID_IMPLICIT_ROW_LIMIT >= GRID_PLACEMENT_ROW_LIMIT
               && GRID_IMPLICIT_ROW_LIMIT <= UINT16_MAX,
               "grid rows are 16-bit and the window must fit");
typedef struct {
    /* occupied[i] is row row_base + i. */
    uint32_t occupied[GRID_PLACEMENT_ROW_LIMIT];
    /* Minor-axis start of each locked item, in placement order, chosen by
       grid_placement_reserve() before any auto-placed item (CSS Grid 8.5
       steps 1-2). Their cells are already in `occupied`. */
    uint8_t locked_positions[GRID_LOCKED_ITEM_LIMIT];
    uint8_t locked_count;
    uint8_t locked_next;
    bool reserved;
    uint8_t columns;
    uint8_t rows;
    uint8_t explicit_columns;
    uint8_t explicit_rows;
    uint8_t column_origin;
    uint8_t row_origin;
    uint8_t cursor_column;
    bool flow_column;
    bool dense;
    bool inherited_columns;
    bool inherited_rows;
    uint16_t cursor_row;
    uint16_t row_base;
    /* Rows placement may use in all: GRID_IMPLICIT_ROW_LIMIT, or the window
       alone when layout could not size more rows. */
    uint16_t row_limit;
} GridPlacementState;

/* Tracks take the contributions of the items they hold in rising span order,
   and those of items crossing a flexible track last (CSS Grid 12.5). Sizing
   walks the items once per distinct span: `current` is the one being sized
   and `next` the smallest later one seen, 0 when none is left. */
typedef struct {
    int current;
    int next;
    size_t visits;  /* items walked in this pass, for a caller's bound */
    bool flexible;  /* the due item crosses a flexible track */
} GridSpanOrder;

typedef struct {
    uint8_t column;
    uint8_t column_span;
    uint8_t row_span;
    uint16_t row;
} GridItemPlacement;

/* A block whose box begins above its content's: `box_y` is where the box
   starts and `border_y` its top border, which a legend interrupts from
   `gap_left` to `gap_right`. */
typedef struct {
    int box_y;
    int border_y;
    int gap_left;
    int gap_right;
    bool active;
} LayoutOutsideParts;

/* Iterators retain two complete ComputedStyle values.  Keeping the active
   iterator and item in an explicitly bounded heap arena removes the largest
   objects from every recursive layout_block frame.  The union is safe because
   flat/grid and flex passes do not overlap within one block invocation. */
struct LayoutBlockScratch {
    LayoutLineClamp line_clamp;
    ComputedStyle style;
    /* The content's own height in a single-line row or column, which may lay
       it out taller; -1 when unknown. */
    int natural_content;
    LineState line;
    LayoutOutsideParts outside;
    PositionedBox descendant_positioned_box;
    /* Queued anchor-positioned boxes when the block began: those whose
       containing block it is come later (layout_anchor_finish_host). */
    size_t anchor_job_mark;
    FlexOrderPlan row_order;
    FlexOrderPlan column_order;
    LayoutBidiFlow *bidi_flow;
    union {
        struct {
            FlatItemIterator iterator;
            FlatItem item;
        } flat;
        struct {
            FlexItemIterator iterator;
            FlexItemIterator saved_iterator;
            FlatItem item;
            FlatItem lookahead_item;
        } flex;
        /* Margin collapsing is a third pass that never overlaps the flat or
           flex traversal of the same block: it runs before a child is laid
           out, so no layout_block frame occupies the depths it walks.  The
           fields are kept distinct per function rather than overlaid,
           because block_collapses_through is called at the same depth as
           collapsed_block_top_margin.  The top and bottom walks do share,
           and cannot nest: neither calls the other. */
        struct {
            ComputedStyle pseudo;
            ComputedStyle inline_child;
            ComputedStyle through_resolved;
            ComputedStyle through_child;
            FlatItemIterator iterator;
            FlatItem item;
            FlatItem last;
        } collapse;
    } traversal;
};

typedef struct {
    size_t count;
    size_t auto_main_margins;
    bool resolved;
    int basis;
    int grow;
} FlexLineMetrics;

/* Growth factors are thousandths of a share, not lengths: their sum passes
   the largest coordinate on an ordinary row. */
static inline int flex_add_grow(int total, int grow)
{
    return total > INT_MAX - grow ? INT_MAX : total + grow;
}

struct LayoutNodeIndexEntry {
    lxb_dom_node_t *node;
    uint32_t index;
};

struct LayoutFocusIndexEntry {
    lxb_dom_node_t *node;
    uint32_t link_plus_one;
    uint32_t control_plus_one;
};

static inline size_t layout_pointer_hash(const void *pointer)
{
    uintptr_t value = (uintptr_t) pointer >> 3;
#if UINTPTR_MAX > UINT32_MAX
    value ^= value >> 33;
    value *= UINT64_C(0xff51afd7ed558ccd);
    value ^= value >> 33;
#else
    value ^= value >> 16;
    value *= UINT32_C(0x7feb352d);
    value ^= value >> 15;
#endif
    return (size_t) value;
}

/* CSS font-weight boundary: at or above LAYOUT_BOLD_FACE_WEIGHT the bold
   face is selected, or a synthetic emboldening pass runs when none exists.
   DrawCommand stores weights in ten-unit increments;
   draw_command_font_weight() decodes them and draw_uses_bold_face() applies
   the bold boundary. */
#define LAYOUT_BOLD_FACE_WEIGHT TILEFINCH_FONT_BOLD_FACE_WEIGHT

/* Tracing.  TILEFINCH_TRACE_* environment variables are read once per build
   into LayoutDocument.trace_flags; defining TILEFINCH_NO_TRACE compiles every
   trace body out entirely for the PSP profile. */
#ifndef TILEFINCH_NO_TRACE
#define TILEFINCH_TRACE_COMPILED_IN 1
#else
#define TILEFINCH_TRACE_COMPILED_IN 0
#endif

#define LAYOUT_TRACE_LAYOUT         (UINT32_C(1) << 0)
#define LAYOUT_TRACE_PAINT          (UINT32_C(1) << 1)
#define LAYOUT_TRACE_CLIP           (UINT32_C(1) << 2)
#define LAYOUT_TRACE_FLEX_TRANSLATE (UINT32_C(1) << 3)
#define LAYOUT_TRACE_LAYOUT_SLICES  (UINT32_C(1) << 4)
#define LAYOUT_TRACE_LAYOUT_PROFILE (UINT32_C(1) << 5)
#define LAYOUT_TRACE_SCROLL_WIDTH   (UINT32_C(1) << 6)

#define LAYOUT_TRACE(layout_document, FLAG) \
    (TILEFINCH_TRACE_COMPILED_IN != 0 \
     && ((layout_document)->trace_flags & LAYOUT_TRACE_##FLAG) != 0)

/* Cross-translation-unit prototypes.  These functions were file-local
   statics before the layout.c decomposition; they remain internal to
   the layout subsystem. */

AlignItems flex_item_alignment(const ComputedStyle *container, const ComputedStyle *item);
/* Physical columns start on the inline side in horizontal writing,
   but on the block side in vertical writing. Keep text direction intact. */
static inline bool flex_column_from_right(const ComputedStyle *style)
{
    unsigned mode = computed_style_writing_mode(style);
    bool right = mode == STYLE_WRITING_HORIZONTAL_TB
        ? computed_style_direction_rtl(style) : mode == STYLE_WRITING_VERTICAL_RL;
    return right != style->flex_wrap_reverse;
}
/* In vertical writing modes, layout_block_turn_axes() folds RTL into
   FLEX_COLUMN_REVERSE / flex_wrap_reverse so physical reflection follows the
   vertical inline axis. Writing-mode start/end already follow RTL, so cancel
   that fold when resolving start/end via style_align_content_in_axis(). */
static inline bool flex_vertical_rtl(const ComputedStyle *style)
{
    return computed_style_writing_mode(style) != STYLE_WRITING_HORIZONTAL_TB
        && computed_style_direction_rtl(style);
}
static inline bool flex_column_justify_reversed(const ComputedStyle *style,
                                                bool physical_reverse)
{
    return physical_reverse != flex_vertical_rtl(style);
}
static inline bool flex_row_align_reversed(const ComputedStyle *style)
{
    return style->flex_wrap_reverse != flex_vertical_rtl(style);
}
void layout_align_positioned_flex_item(LayoutContext *context,
    const ComputedStyle *style, int content_x, int content_y,
    int content_width, int content_height, const FlatItem *item);
/* A moved (not turned or scaled) box grew by `delta` after its transform. */
void layout_box_stretched(LayoutDocument *layout, const LayoutNodeBox *box,
                          int delta);
void layout_record_box_transform(LayoutDocument *layout, LayoutNodeBox *box,
                                 int x, int y);
/* Memory ends the table long before what `next` can hold. */
enum {
    INLINE_FRAGMENT_LIMIT = (1 << 20) - 1, INLINE_FRAGMENT_LINES = (1 << 12) - 1,
    INLINE_FRAGMENT_BUCKETS = 256
};
struct LayoutInlineFragments {
    uint32_t heads[INLINE_FRAGMENT_BUCKETS];
    uint32_t count, capacity, line;
    LayoutInlineFragment entries[];
};
void layout_add_inline_fragment(LineState *line, lxb_dom_node_t *node,
                                int x, int y, int width, int height);
void layout_align_inline_fragments(LineState *line, int offset, int drop,
                                  bool mirror, int right);
void layout_move_inline_fragments(LayoutDocument *layout,
    const lxb_dom_node_t *source, size_t start, int dx, int dy);
void layout_move_node_inline_fragments(LayoutDocument *layout,
    const lxb_dom_node_t *node, int dx, int dy);
void layout_adjust_inline_fragment_commands(LayoutDocument *layout,
                                             size_t at, size_t count);
void layout_trim_inline_fragments(LayoutDocument *layout);
void layout_clamp_inline_fragment_commands(LayoutDocument *layout);
ComputedStyle layout_style_for_node(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent);
/* The paragraph of `node`'s inline content, or of `text` alone when that is
   an item of its own (bare or generated text in a flex or grid container). */
LayoutBidiFlow *layout_bidi_flow_create(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const char *text, size_t length,
    bool *attempted);
/* flow_text() for such an item, and its last line. */
bool layout_item_text(LayoutContext *context, LineState *line,
    lxb_dom_node_t *node, const ComputedStyle *style, const char *text,
    size_t length, const char *link_url, size_t link_length,
    lxb_dom_node_t *link_node);
void layout_bidi_flow_destroy(LayoutBidiFlow *flow);
void layout_bidi_insert_commands(LayoutContext *context, size_t index,
                                 size_t count);
void layout_bidi_prepare(LayoutContext *context, Budget *budget);
size_t layout_bidi_forget_absence(LayoutReuseCache *reuse);
void layout_bidi_release(LayoutContext *context, Budget *budget);
void layout_bidi_note_text_command(
    LineState *line, size_t command_index,
    const char *text, size_t length, int logical_advance_fixed,
    int space_advance_fixed);
void layout_bidi_note_atomic(
    LineState *line, lxb_dom_node_t *node, PseudoElement pseudo,
    size_t command_start, size_t link_start,
    size_t control_start, size_t node_box_start,
    size_t previous_line_command_start, int previous_cursor_fixed);
bool layout_bidi_measure_shaped_text(
    LineState *line, const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int letter_spacing,
    TextTransformMode transform, bool kerning, int *width_fixed);
/* Intrinsic sizing measures words outside any inline flow. A word of a
   text node with Arabic letters whose letters changed form is as wide as
   those forms, as the flow will draw it. A whole word whose forms cannot
   depend on the rest of the node (no bracket, joiner or control) is shaped
   on its own, and its width is retained in the reuse cache across nodes
   and builds; the node's paragraph is analysed, at most once, only for the
   other words. Begin and end bracket one node's words; byte ranges are
   relative to the node's text. */
typedef struct LayoutBidiIntrinsicShaping {
    LayoutContext *context;
    const char *text;
    size_t length;
    TextBidiParagraph *paragraph;
    uint64_t generation;
    bool joins;    /* Arabic letters, within the analysis limits */
    bool analysed; /* paragraph creation was attempted */
} LayoutBidiIntrinsicShaping;
void layout_bidi_intrinsic_shaping_begin(
    LayoutBidiIntrinsicShaping *shaping, LayoutContext *context,
    const char *text, size_t length);
void layout_bidi_intrinsic_shaping_end(LayoutBidiIntrinsicShaping *shaping);
bool layout_bidi_intrinsic_shaped_width(
    LayoutBidiIntrinsicShaping *shaping, size_t byte_start, size_t byte_end,
    const FontFace *face, FontFamily metric_family, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int letter_spacing,
    TextTransformMode transform, bool kerning, int *width_fixed);
bool layout_bidi_fitting_shaped_prefix(
    LineState *line, const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int letter_spacing,
    TextTransformMode transform, bool kerning, int available_fixed,
    size_t *prefix);
bool layout_bidi_resolve_line(LineState *line);
/* The fragment just added covers the commands from `start` on. */
void layout_bidi_note_fragment(LineState *line, size_t start);
/* Moves the line's fragments to where its reordered text went. */
void layout_bidi_place_fragments(LineState *line, bool resolved);
/* Keeps only the glyphs of a resolved command inside [low, high) and fits its
   box to them; false when it has none left. */
bool layout_bidi_clip_command(LayoutDocument *layout, size_t command_index,
                              int low_fixed, int high_fixed);
void layout_bidi_control_text(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *style, size_t command_start);
const LayoutBidiCommand *layout_bidi_command_for_index(
    const LayoutDocument *layout, size_t command_index);
/* Moves the visual-order glyphs of the commands in [command_start,
   command_end) by dx. Their x is absolute, so every horizontal move of a
   command range must make this call alongside it. */
void layout_bidi_translate_commands(
    LayoutDocument *layout, size_t command_start, size_t command_end,
    int dx);
void layout_bidi_scale_commands(
    LayoutDocument *layout, size_t command_start,
    int origin_x_twice, uint16_t scale_q14);
void layout_bidi_rebase_command(
    LayoutDocument *layout, size_t command_index, int old_x_fixed);
DrawCommand *layout_add_command(LayoutDocument *layout, DrawCommand command);
bool layout_image_shadow(LayoutContext *context, const ComputedStyle *style,
                         const DrawCommand *image);
bool layout_add_text_shadow_commands(
    LayoutContext *context, const ComputedStyle *style,
    const DrawCommand *text);
bool layout_insert_text_shadow_commands(
    LayoutContext *context, const ComputedStyle *style,
    const DrawCommand *text, size_t index, size_t *inserted);
/* The slot of `gradient` over `tile`; false when memory refuses one. */
bool layout_intern_gradient(LayoutDocument *layout, const StyleGradient *gradient, LayoutGradientTile tile, size_t *slot);
/* Gives a fill, a text or a mask the colors of `gradient`, or else their
   average. `current` is the color of the element. */
void layout_set_command_gradient(LayoutDocument *layout, DrawCommand *command, const StyleGradient *gradient, LayoutGradientTile tile, uint32_t current);
void layout_truncate_gradients(LayoutDocument *layout, size_t count);
/* Copies `gradient` with `tile` to the end of the table. */
bool layout_append_gradient(LayoutDocument *layout, const StyleGradient *gradient, LayoutGradientTile tile);
FlexLineMetrics flex_line_metrics(LayoutContext *context, FlexItemIterator *iterator, FlatItem *item, int content_width, int content_height, int gap, FlexMainItem *sizes, size_t capacity);
GeneratedPseudoFlow generated_pseudo_flow( LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, PseudoElement pseudo, int width, int containing_height);
bool add_fixed_range(LayoutDocument *layout, size_t start, size_t end, size_t link_start, size_t link_end, size_t control_start, size_t control_end, int origin_y, int height, int inset, bool from_bottom);
/* The boxes of `node`'s subtree start at `box_start`; its style says which
   axes its insets (or an anchor) place. */
void layout_fixed_range_set_generated(LayoutDocument *layout, size_t command_start, lxb_dom_node_t *node, const ComputedStyle *style, int x, int width);
void layout_fixed_range_set_owner(LayoutDocument *layout, size_t command_start, lxb_dom_node_t *node, size_t box_start, bool placed_x, bool placed_y);
/* Lays out a fixed stack covering most of the viewport as scrolling with
   the page (layout_scroll.c). state carries the page's last decision for
   hysteresis (NULL: none) and receives this one. */
void layout_unpin_backdrops(LayoutDocument *layout);
void layout_unpin_tall_fixed_stacks(LayoutDocument *layout,
                                    int viewport_height, uint8_t *state);
void layout_record_grid_columns(LayoutDocument *layout,
    lxb_dom_node_t *node, const int *widths, unsigned count, unsigned origin);
/* The size-contained content height of `node`'s recorded box (see
   LayoutDocument.node_container_contained_heights); -1 marks it definite.
   No-op unless container geometry is being collected. */
void layout_note_contained_height(LayoutDocument *layout,
                                  const lxb_dom_node_t *node, int height);
/* Whether presses pass through a box. */
static inline bool layout_pointer_transparent(const ComputedStyle *style)
{
    return style->pointer_events_none || style->visibility_hidden
        || computed_style_inert(style) || style->transform_hides;
}

bool add_node_box(LayoutDocument *layout, lxb_dom_node_t *node, int x, int y,
                  int width, int height, int client_width, int client_height,
                  int content_width, int content_height,
                  int padding_horizontal, int padding_vertical, bool clips_x,
                  bool clips_y, int clip_radius,
                  uint8_t overflow_clip_margin, int clip_inset_left,
                  int clip_inset_top, bool clip_only_x, bool clip_only_y,
                  uint8_t positioned_ancestor_distance,
                  bool cssom_geometry_authoritative,
                  bool pointer_transparent,
                  size_t command_start, size_t command_end,
                  size_t scroll_command_start, size_t scroll_command_end,
                  size_t link_start, size_t link_end,
                  size_t control_start, size_t control_end);
LayoutNodeBox *layout_box_for_node_mutable(
    LayoutDocument *layout, const lxb_dom_node_t *node);
bool layout_add_sticky_range(LayoutDocument *layout, const StickyRange *range);
/* Sets the limits of the ranges since command `start`, which `box` holds. */
/* Gives the insets of `range` that are percentages their size in a scrollport
   of this size. */
void layout_resolve_sticky_insets(StickyRange *range, const Stylesheet *sheet,
                                  int width, int height);
void layout_bound_sticky_ranges(LayoutContext *context, size_t start,
                                const LayoutNodeBox *box,
                                const ComputedStyle *style);
void layout_sticky_row_groups(LayoutContext *context, lxb_dom_node_t *table,
                              const ComputedStyle *style);
bool attribute_is(lxb_dom_node_t *node, const char *name, const char *wanted);
bool layout_node_is_hidden_input(lxb_dom_node_t *node);
bool build_paint_order(LayoutDocument *layout, LayoutContext *context);
bool build_spatial_index(LayoutDocument *layout, LayoutContext *context);
bool flat_iterator_next(FlatItemIterator *iterator, FlatItem *item);
bool text_has_content(lxb_dom_node_t *node);
/* The captions of a table and the legend of a fieldset, which are no part of
   the content: they are laid out beside it. */
bool layout_child_is_outside(const lxb_dom_node_t *container,
                             const ComputedStyle *container_style,
                             lxb_dom_node_t *child,
                             const ComputedStyle *style);
bool flex_iterator_next(FlexItemIterator *iterator, FlatItem *item);
bool flex_order_plan_build(FlexOrderPlan *plan, LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style);
bool flow_inline(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, LineState *line, const char *link_url, size_t link_url_length, lxb_dom_node_t *link_node);
bool flow_subtree_fallback(LayoutContext *context, lxb_dom_node_t *root, const ComputedStyle *style, LineState *line, const char *inherited_link_url, size_t inherited_link_length, lxb_dom_node_t *inherited_link_node);
bool flow_text(LayoutContext *context, LineState *line, const char *text, size_t length, const ComputedStyle *style, const char *link_url, size_t link_url_length, lxb_dom_node_t *link_node);
int generated_inline_pseudo_width(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, PseudoElement pseudo, bool *block);
const char *layout_generated_line_text(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent,
    PseudoElement pseudo, size_t *length, bool *atomic);
bool flow_generated_inline_pseudo(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, PseudoElement pseudo, LineState *line, const char *link_url, size_t link_url_length, lxb_dom_node_t *link_node, bool *flowed);
bool generated_pseudo_is_flow_block(const ComputedStyle *style);
int layout_inline_strut_baseline(LayoutContext *context,
                                 const ComputedStyle *style,
                                 lxb_dom_node_t *node);
int layout_list_symbol_offset(const LayoutContext *context,
                              const ComputedStyle *style, int *size);
int layout_style_text_width(LayoutContext *context,
                            const ComputedStyle *style,
                            const char *text, size_t length);
/* The room a disclosure triangle takes before its label, and its size. */
int layout_disclosure_offset(const ComputedStyle *style, int *size);
bool layout_disclosure_marker(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *style, bool open,
                              LineState *line);
/* Notes the commands from `start` on as the line's marker, now placed for
   left-to-right text, and moves an outside one to a right-to-left line's
   right side. */
void layout_line_marker(LineState *line, size_t start, bool outside,
                        int room);
/* Mirrors the marker between the line's start and `right`. */
void layout_line_marker_mirror(LineState *line, int right);
/* Generated text and counters (layout_counters.c). What they return is kept
   for the life of the layout; NULL stands for none. */
void layout_resolve_generated_text(LayoutContext *context,
                                   lxb_dom_node_t *node, PseudoElement pseudo,
                                   ComputedStyle *style);
/* The marker of a list item whose own style `marker` holds and which takes
   the marker's: its text and in *TYPE none, a disclosure triangle, a bullet
   or, for text that brings its own gap, LIST_STYLE_NAMED. */
const char *layout_list_marker(LayoutContext *context, lxb_dom_node_t *node,
                               ComputedStyle *marker, ListStyleType *type,
                               size_t *length,
                               const ImageResource **picture);
/* Between a list item's picture marker and its text. */
#define LAYOUT_MARKER_PICTURE_GAP 7
bool flow_marker_picture(LayoutContext *context, LineState *line,
                         const ComputedStyle *style,
                         const ImageResource *picture);
/* The room an inside marker takes before the text of its item. */
int layout_inside_marker_width(LayoutContext *context, lxb_dom_node_t *node,
                               const ComputedStyle *style);
bool layout_node_is_list(const lxb_dom_node_t *node);
int layout_list_item_ordinal(LayoutContext *context,
                             const lxb_dom_node_t *node);
void layout_generated_texts_release(LayoutDocument *layout);
const char *layout_retain_generated_text(
    LayoutDocument *layout, const char *text, size_t length);
bool is_block_display(DisplayMode display);
bool layout_add_control(LayoutDocument *layout, int x, int y, int width, int height, ControlType type, lxb_dom_node_t *node, bool pointer_transparent);
ControlType layout_input_control_type(lxb_dom_node_t *node);
/* The border-box width a control has without an authored one, or zero. */
int layout_control_default_width(LayoutContext *context, lxb_dom_node_t *node,
                                 const ComputedStyle *style);
/* The height of a single-line field's text: its line height, but never less
   than `normal`, which is the control face's and not a web font's. */
int layout_control_line_height(LayoutContext *context,
                               const lxb_dom_node_t *node,
                               const ComputedStyle *style);
bool layout_paint_input_parts(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int x, int y, int width, int height, int flags, bool *handled);
bool layout_control_text_style(LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, bool placeholder, DrawCommand *text);
int layout_control_default_height(lxb_dom_node_t *node);
/* A textarea's content height: its rows (two by default) of its used
   line-height, as HTML sizes it whatever its appearance, or the least its
   content takes with `field-sizing: content`. Zero for any other element. */
int layout_textarea_rows_content_height(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style);
/* The most text of a textarea's value that layout flows. */
#define LAYOUT_TEXTAREA_TEXT_LIMIT 32768u
void layout_textarea_used_style(lxb_dom_node_t *node, ComputedStyle *style);
bool layout_textarea_flow(LayoutContext *context, lxb_dom_node_t *node,
                          const ComputedStyle *style, LineState *line);
bool layout_paint_special_input(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int x, int y, int width, int height,
    bool *handled);
bool layout_paint_select_indicator(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int x, int y, int width, int height);
bool layout_add_backdrop(LayoutContext *context, lxb_dom_node_t *node,
                         const ComputedStyle *style);
void layout_place_backdrop(LayoutContext *context, lxb_dom_node_t *node,
                           const ComputedStyle *style);
bool layout_paint_audio_control(
    LayoutContext *context, const ComputedStyle *style,
    int x, int y, int width, int height);
bool layout_video_opens_player(lxb_dom_node_t *node);
bool layout_paint_video_control(
    LayoutContext *context, lxb_dom_node_t *node,
    int x, int y, int width, int height);
const char *layout_control_value_text(lxb_dom_node_t *node, bool input,
                                      ControlType input_type,
                                      size_t *length, bool *placeholder);
bool layout_control_add_resize_grip(LayoutContext *context,
                                    lxb_dom_node_t *node,
                                    const ComputedStyle *style,
                                    int x, int y, int width, int height);
bool layout_block_control_paint(LayoutContext *context, lxb_dom_node_t *node,
                                const ComputedStyle *style, int outer_x,
                                int outer_y, int outer_width,
                                int border_height, int content_bottom);
static inline bool layout_audio_has_controls(lxb_dom_node_t *node)
{
    return node->local_name == LXB_TAG_AUDIO
        && lxb_dom_element_has_attribute(
               lxb_dom_interface_element(node),
               (const lxb_char_t *) "controls", 8);
}
/* Whether a control still has the frame the browser gives it: no authored
   border, background or corners, and its native appearance. */
bool layout_control_native_frame(const lxb_dom_node_t *node,
                                 const ComputedStyle *style);
/* Exactly the block elements layout_block_control_paint acts on: native
   controls and media faces, the declared video card, and editing hosts.
   `node` is an element. */
static inline bool layout_block_may_paint_control(
    LayoutContext *context, lxb_dom_node_t *node)
{
    switch (node->local_name) {
    case LXB_TAG_INPUT: case LXB_TAG_TEXTAREA: case LXB_TAG_BUTTON:
    case LXB_TAG_SELECT: case LXB_TAG_LABEL: case LXB_TAG_SUMMARY:
    case LXB_TAG_VIDEO: case LXB_TAG_IFRAME:
    case LXB_TAG_PROGRESS: case LXB_TAG_METER:
        return true;
    default:
        return layout_audio_has_controls(node)
            || document_is_declared_video_card(context->document, node)
            || lxb_dom_element_has_attribute(
                   lxb_dom_interface_element(node),
                   (const lxb_char_t *) "contenteditable", 15);
    }
}
bool layout_add_link(LayoutDocument *layout, const DrawCommand *command,
                     size_t command_index, const char *url,
                     size_t url_length, lxb_dom_node_t *node,
                     bool pointer_transparent);
bool layout_anonymous_text(LayoutContext *context, const FlatItem *item, lxb_dom_node_t *container, int x, int y, int width, int *bottom);
bool layout_generated_flex_item(LayoutContext *context, const FlatItem *item, int x, int y, int width, int percentage_basis, int containing_height, int *bottom);
int layout_generated_text_offset(const ComputedStyle *style, int free,
                                 bool block_axis);
int layout_generated_flex_width(LayoutContext *context, const FlatItem *item, bool minimum);
/* Remembers a generated item's box (LayoutGeneratedBox). */
void layout_note_generated_box(LayoutContext *context, const LayoutNodeBox *box, PseudoElement pseudo);
/* Whether a box with this style makes its ::before and ::after items. */
bool layout_generates_items(const ComputedStyle *style);
/* Lays out a generated item in an `available`-wide column or grid area,
   shrunk to its content unless `stretch`. */
bool layout_generated_area_item(LayoutContext *context, const FlatItem *item, int x, int y, int available, bool stretch, int containing_height, int *bottom);
/* Its margin box without laying it out: text counts as one line. */
int layout_generated_item_height(LayoutContext *context, const FlatItem *item, int width);
int intrinsic_item_width(LayoutContext *context, const FlatItem *item, int limit, bool minimum);
bool layout_generated_flex_in_flow(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style, PseudoElement pseudo);
const LayoutNodeBox *flex_item_box(const LayoutDocument *layout, const FlatItem *item);
/* The same box without its transform and relative offset, which move no
   other box:
   what a line, column or track measures and aligns. `plain` holds it when it
   differs. */
const LayoutNodeBox *flex_item_flow_box(const LayoutContext *context, const FlatItem *item, LayoutNodeBox *plain);
/* `root` (with `contents`, only what is in it) moved by dx, dy after its
   layout: positioned boxes in it whose containing block did not move go back
   on the axes their insets fix. */
void layout_keep_anchored(LayoutContext *context, const lxb_dom_node_t *root, bool contents, int dx, int dy);
void translate_flex_item(LayoutContext *context, const FlatItem *item, int dx, int dy);
bool layout_batch_checkpoint(LayoutContext *context, size_t at, size_t count, size_t *checkpoint_at);
bool layout_batch_cooperate(LayoutContext *context, size_t work_units);
/* Poll repeated index visits without changing the publication work quota. */
bool layout_index_poll(LayoutContext *context, size_t work_units);
bool layout_text_cooperate(LayoutContext *context, size_t work_units);
bool layout_block(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, int x, int y, int width, int containing_height, bool assigned_width, const PositionedBox *positioned_box, int *bottom);
void layout_line_leave_painted(LineState *line);
/* The width shrink-to-fit cannot go below: `available`, or what the content
   needs if that is more. Both count the margins. */
int layout_shrink_to_fit_limit(LayoutContext *context, lxb_dom_node_t *node,
                               const ComputedStyle *parent,
                               const ComputedStyle *style, int available);
bool layout_place_float(LayoutContext *context, lxb_dom_node_t *node,
                        const ComputedStyle *parent,
                        const ComputedStyle *style, LineState *line,
                        int containing_height,
                        int margin_fraction);
bool layout_block_in_inline(LayoutContext *context, lxb_dom_node_t *node,
                            const ComputedStyle *parent,
                            ComputedStyle *style, LineState *line,
                            int *block_top, int *block_bottom);
int layout_collapsed_block_top_margin(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style);
bool layout_cooperate(LayoutContext *context, lxb_dom_node_t *node);
/* A checkpoint for whole-document preparation walks before flow: yields
   on the clock alone, without charging layout work units (they size later
   policy such as optional font publication). False once cancelled. */
bool layout_cooperate_timed(LayoutContext *context);
bool layout_insert_commands(LayoutContext *context, size_t index,
                            const DrawCommand *commands, size_t count);
/* The next number of the order deferred boxes are queued in. */
static inline uint32_t layout_deferred_sequence(LayoutContext *context)
{
    return ++context->deferred_sequence;
}
/* Record a deferred positioned box's commands [start, end) to paint at
   `anchor` (LayoutDeferredPaint); `sequence` is the number the box was
   queued with. False only when out of memory. */
void layout_note_float_cover(LayoutContext *context,
                             const lxb_dom_node_t *node,
                             const FloatExclusion *floats, size_t count,
                             int x, int y, int width, int height);
/* The content size of a box that contain (or skipped content) sizes as if it
   were empty, or -1: the inline or the block axis. */
int layout_contained_size(const LayoutContext *context, lxb_dom_node_t *node,
                          const ComputedStyle *style, bool block_axis);
/* Room for one more record in a list from the budget that holds `count`;
   `list` is the address of its pointer. */
bool layout_list_reserve(LayoutContext *context, void *list, size_t *capacity,
                         size_t count, size_t size);
bool layout_record_deferred_paint(LayoutContext *context, size_t anchor,
                                  size_t start, size_t end,
                                  uint32_t sequence);
/* What one flex or grid container's out-of-flow children, placed in tree
   order, learned about their later siblings' paint
   (layout_record_positioned_item_paint): zero before the first. */
typedef struct {
    /* The child placed last, and its later sibling with the earliest
       command (NULL when none had a box). */
    const lxb_dom_node_t *after;
    const lxb_dom_node_t *first;
    /* Those siblings' first commands rise in tree order. */
    bool ordered;
} LayoutPositionedPaintScan;
typedef enum {
    LAYOUT_POSITIONED_IN_PLACE,
    LAYOUT_POSITIONED_DEFERRED,
    LAYOUT_POSITIONED_DEFER_FAILED
} LayoutPositionedDefer;
LayoutPositionedDefer layout_defer_positioned_item(LayoutContext *context,
    LayoutPositionedPaintScan *scan, const FlatItem *item,
    const PositionedBox *box, int x, int y, int width, bool heights);
bool layout_record_positioned_item_paint(LayoutContext *context,
    LayoutPositionedPaintScan *scan, const FlatItem *item, size_t start);
bool layout_insert_command(LayoutContext *context, size_t index,
                           DrawCommand command);
#define layout_node_within document_flat_node_within
bool layout_positioned_command_escapes_clip(
    const LayoutDocument *layout, size_t command_index,
    const LayoutNodeBox *clip_box);
bool layout_tree_enter(LayoutContext *context, lxb_dom_node_t *node, const char *phase);
bool node_effectively_disabled(lxb_dom_node_t *node);
/* Paints a box-bearing or out-of-flow ::before/::after of `node` at the
   originating box (x, y, width, height). `containing` is the absolutely
   positioned containing block for an out-of-flow pseudo (the nearest
   positioned ancestor's padding box, or the node's own when it is
   positioned); NULL keeps the originating box. */
bool paint_pseudo(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, PseudoElement pseudo, int x, int y, int width, int height, size_t insertion_index, int forced_border_height, const PositionedBox *containing);
/* Where an absolutely positioned generated box without insets goes: the
   end of the line it would have joined, or below it for a block. */
typedef struct {
    int x, y, block_x, block_y;
} LayoutStaticPosition;
bool paint_positioned_pseudo(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, PseudoElement pseudo, int x, int y, int width, int height, size_t insertion_index, const PositionedBox *containing, const LayoutStaticPosition *at);
bool resolve_computed_length(const Stylesheet *sheet, int value, bool percent, int reference, int *resolved);
bool style_maximum_width(const Stylesheet *sheet, const ComputedStyle *style, int containing_width, int *maximum);
void constrain_replaced_content_size(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, const ComputedStyle *style,
    int containing_width, int containing_height,
    bool width_definite, bool height_definite, bool preserve_ratio,
    int *width, int *height);
bool style_uses_bold_face(const ComputedStyle *style);
bool style_uses_synthetic_weight(const FontSet *fonts, const WebFontSet *web_fonts, const ComputedStyle *style, const FontFace *face);
bool table_cell_uses_collapsed_geometry(
    const LayoutContext *context, const lxb_dom_node_t *cell);
TableTracks *table_tracks_for_rows(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int available_width);
TableTracks *table_tracks_for_table(LayoutContext *context, lxb_dom_node_t *table, const ComputedStyle *table_style, int available_width);
/* The min-content or max-content width of a table, at most what there is. */
int table_intrinsic_width(LayoutContext *context, lxb_dom_node_t *table,
                          const ComputedStyle *table_style,
                          int available_width, bool minimum);
const char *first_text_data(lxb_dom_node_t *node, size_t *length);
/* A text node's data as layout sees it: empty for a shadow host's light
   text the flat tree leaves out (document_shadow_text_rendered). */
const char *layout_text_data(lxb_dom_node_t *node, size_t *length);
int distribute_flex_rows(LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style, const FlexOrderPlan *order_plan, int width, int declared, int *stretch_free, size_t *stretch_lines);
int flex_child_basis(LayoutContext *context, const FlatItem *item, int content_width, int content_height);
int flex_resolve_main(FlexMainItem *items, size_t count, int available);
/* Align in layout's increasing-coordinate axis before any final mirroring. */
int layout_content_offset(JustifyContent alignment, int space, int tracks,
                          int *gap);
void flex_measure_row_main(LayoutContext *context, FlatItem *item,
    FlexMainItem *main, int width, int height, bool definite_height);
int flex_child_row_minimum(LayoutContext *context, const FlatItem *item, int content_width, bool css_table_row);
int grid_item_minimum_contribution(
    LayoutContext *context, const FlatItem *item, int available,
    int start, int span, const uint8_t track_types[GRID_TRACK_LIMIT]);
int intrinsic_min_text_width(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, int limit);
/* Shared by layout_intrinsic.c and the flex minimum-size rules in
   layout_flex.c. */
int intrinsic_min_text_width_internal(LayoutContext *context,
                                      lxb_dom_node_t *node,
                                      const ComputedStyle *parent,
                                      int limit, bool ignore_own_width);
int intrinsic_replaced_width(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *parent,
                             const ComputedStyle *style);
/* Whether a replaced element has a natural size, or at least a ratio, for
   its automatic sizes to follow. */
bool layout_replaced_sized(LayoutContext *context, lxb_dom_node_t *node,
                           const ComputedStyle *style);
/* The margin-box width of a ratio-only picture (LayoutReplacedInfo) that is
   itself the item being sized within `available`; 0 for any other element. */
int layout_ratio_only_item_width(LayoutContext *context, lxb_dom_node_t *node,
                                 const ComputedStyle *parent,
                                 const ComputedStyle *style, int available);
int layout_ratio_outer_width(LayoutContext *context, lxb_dom_node_t *node,
                             const ComputedStyle *parent,
                             const ComputedStyle *style, int limit, int height);
int intrinsic_min_text_width_ignoring_own_width(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, int limit);
/* What a box's used side margins have beyond what the measurements here
   count for it: percentages of an unknown width count as nothing. A box
   sized to its own content adds this to its measured width. */
int layout_own_margin_extra(LayoutContext *context, lxb_dom_node_t *node,
                            const ComputedStyle *parent,
                            const ComputedStyle *used);
void intrinsic_text_widths(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, int limit,
    int *maximum, int *minimum);
bool intrinsic_grid_subgrid_column_requirements(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int columns, int rows, int limit,
    int minimums[GRID_TRACK_LIMIT], int maximums[GRID_TRACK_LIMIT]);
bool layout_indent_negative(const LayoutContext *context, const ComputedStyle *style);
int intrinsic_text_width(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, int limit);
/* The width of an inline box up to the first line that ends in it, or -1. */
int layout_intrinsic_first_line(LayoutContext *context, lxb_dom_node_t *node,
                                const ComputedStyle *style, int limit);
int intrinsic_positioned_width(LayoutContext *context, lxb_dom_node_t *node,
                               const ComputedStyle *parent, int limit);
bool layout_reuse_intrinsic_ensure(LayoutReuseCache *cache);

static inline size_t layout_intrinsic_cache_hash(
    lxb_dom_node_t *node, int limit, unsigned kind, bool ignore_own_width)
{
    size_t mixed = layout_pointer_hash(node);
    mixed ^= (size_t) (unsigned) limit * (size_t) UINT32_C(2654435761);
    mixed ^= (size_t) kind << 3;
    mixed ^= ignore_own_width ? (size_t) UINT32_C(0x9e3779b9) : 0;
    return mixed;
}
int layout_fixed_scale_floor(int value, int numerator, int denominator);
int scale_fixed_around_center(int value_fixed, int origin_twice,
                              uint16_t scale_q14);
/* The first text baseline among the box's commands, in layout coordinates
   and including each line's half-leading (the baseline inline layout aligns
   on). Text in relative, sticky and z-indexed boxes stays in flow and
   counts; text in out-of-flow (absolute or fixed) descendants does not
   (CSS Flexbox 8.5, CSS Position 3, 3.4). False, leaving *baseline
   unchanged, when there is none. */
bool layout_box_first_text_baseline(const LayoutDocument *layout,
                                    const LayoutNodeBox *box, int *baseline);
/* All text-measurement tracking arguments below are signed 26.6 pixels. */
int measured_text_width_fixed_mode(const FontFace *face, FontFamily metric_family, const char *text, size_t length, int font_size_fixed, bool synthetic_bold, bool metric_bold, int scale, int letter_spacing, bool kerning);
int measured_flow_text_width_fixed(const FontFace *face, FontFamily metric_family, const char *text, size_t length, int font_size_fixed, bool synthetic_bold, bool metric_bold, int scale, int letter_spacing, TextTransformMode transform, bool kerning);
int measured_flow_text_width(const FontFace *face, FontFamily metric_family, const char *text, size_t length, int font_size_fixed, bool synthetic_bold, bool metric_bold, int scale, int letter_spacing, TextTransformMode transform, bool kerning);
/* measured_flow_text_width_fixed, and whether the face measured the run
   (false: the per-character estimate stood in). */
int measured_flow_text_width_fixed_checked(const FontFace *face, FontFamily metric_family, const char *text, size_t length, int font_size_fixed, bool synthetic_bold, bool metric_bold, int scale, int letter_spacing, TextTransformMode transform, bool kerning, bool *exact);
/* --- layout_text_cache.c: retained run measurements ------------------- */
/* measured_flow_text_width_fixed of a short run, answered from `cache`'s
   retained measurements when it holds this exact run (NULL: measures). */
int layout_text_measure(LayoutReuseCache *cache, const FontFace *face,
                        FontFamily metric_family, const char *text,
                        size_t length, int font_size_fixed,
                        bool synthetic_bold, bool metric_bold, int scale,
                        int letter_spacing, TextTransformMode transform,
                        bool kerning);
/* The retained width of a contextually shaped whole word (26.6; -1 when
   none of its letters changed form), keyed like layout_text_measure without
   the scale. Only layout_bidi_intrinsic_shaped_width decides which words
   are independent of their context; `generation` is the optional glyph
   generation the width was measured under. */
bool layout_text_measure_find_shaped(
    LayoutReuseCache *cache, const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int letter_spacing,
    TextTransformMode transform, bool kerning, int *width_fixed);
void layout_text_measure_store_shaped(
    LayoutReuseCache *cache, const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int letter_spacing,
    TextTransformMode transform, bool kerning, int width_fixed,
    uint64_t generation);
/* Discards every retained measurement and frees the table. */
size_t layout_text_measure_release(LayoutReuseCache *cache);
/* Once per build (layout_reuse_cache_prepare): retry a refused table,
   and grow one whose last build replaced live entries. */
void layout_text_measure_prepare(LayoutReuseCache *cache);
/* --- layout_replaced.c: one intrinsic model for replaced elements ----- */
/* An element is replaced when style->generated_image is set or
   layout_replaced_element_tag() holds; the info is meaningful only then. */
typedef struct LayoutReplacedInfo {
    const ImageResource *image;  /* layout_replaced_image(); may be NULL */
    /* The natural size when `available`; otherwise the 300x150 (controlled
       audio 300x54) default of video, iframe, canvas and audio[controls];
       otherwise 0. */
    int natural_width;
    int natural_height;
    bool available;              /* decoded with a positive size */
    bool canvas;
    bool audio_controls;
    /* The default box is two independent lengths rather than a ratio
       (video, iframe, audio[controls] without an image or aspect-ratio). */
    bool fallback_dimensions;
    /* A picture with a ratio but no natural size (an SVG that only gives a
       viewBox). With both sizes automatic it fills the width available to
       it: its natural size here is its ratio, scaled past any container,
       which every flow path scales down to fit. It adds nothing to a width
       measured from content. */
    bool ratio_only;
} LayoutReplacedInfo;
/* A number of pixels in an attribute, -1 without one. */
int html_dimension_attribute(lxb_dom_node_t *node, const char *name);
static inline bool layout_replaced_element_tag(const lxb_dom_node_t *node)
{
    switch (node->local_name) {
    case LXB_TAG_IMG: case LXB_TAG_SVG: case LXB_TAG_VIDEO:
    case LXB_TAG_AUDIO: case LXB_TAG_CANVAS: case LXB_TAG_IFRAME:
        return node->type == LXB_DOM_NODE_TYPE_ELEMENT;
    default:
        return false;
    }
}
void layout_replaced_info(LayoutContext *context, lxb_dom_node_t *node,
                          const ComputedStyle *style,
                          LayoutReplacedInfo *info);
/* Whether an input shows its picture rather than its label. */
bool layout_image_button_drawn(LayoutContext *context, lxb_dom_node_t *node,
                               const ComputedStyle *style);
/* Queues the missing image of an unavailable CSS replacement or <img src>
   for priority loading. Flow paths call it; intrinsic measurement does
   not. */
/* Whether the picture keeps a width its container has no room for. */
bool layout_replaced_overflows(const lxb_dom_node_t *node,
                               const ComputedStyle *style,
                               const LayoutReplacedInfo *info);
/* Fits an inline SVG's DRAW_IMAGE to its box (ImageResource.svg_box). */
void layout_place_inline_svg(DrawCommand *command,
                             const ComputedStyle *style);
void layout_replaced_note_unresolved(LayoutContext *context,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *style,
                                     const LayoutReplacedInfo *info);
bool layout_add_replaced_alt_text(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int x, int y, int width, int height);
/* An <img> whose pixels have not arrived (or never will) still has a box
   when its size follows from one specified dimension and a preferred aspect
   ratio: CSS aspect-ratio, else the ratio HTML maps from positive width and
   height attributes. Returns that ratio as a stand-in intrinsic size, or
   false when the element must fall back to inline alt text. */
bool layout_unloaded_image_ratio(const Stylesheet *sheet,
                                 lxb_dom_node_t *node,
                                 const ComputedStyle *style,
                                 int *ratio_width, int *ratio_height);
/* Inline alt text for an <img> without a box flows as ordinary text; an
   authored line-height below one line (BBC wraps images in line-height:0)
   would stack every wrapped line on the first, so it uses `normal`. */
ComputedStyle layout_alt_text_flow_style(const ComputedStyle *style);
void layout_mark_flowed_alt(LayoutDocument *layout, size_t start,
                            lxb_dom_node_t *node);
int resolve_declared_length(const Stylesheet *sheet, int value, bool percent, int reference);
/* Boxes beside one another keep what rounding took from their percentage
   widths and margins, in 64ths of a pixel, so that three thirds fill a row
   instead of overflowing it. layout_margin_fraction() reads the margins
   before resolve_margin(); layout_width_fraction() gives 0 unless `outer`,
   the margin box, still has the declared width `value`.
   layout_carry_fraction() moves `position` by the whole pixels in the sum
   and returns the rest. */
int layout_margin_fraction(const Stylesheet *sheet,
                           const ComputedStyle *style, int reference);
int layout_width_fraction(const Stylesheet *sheet, const ComputedStyle *style,
                          int value, bool percent, int reference, int outer);
int layout_carry_fraction(int *position, int fraction);
int constrain_border_box_width(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *parent, const ComputedStyle *style,
    int containing_width, int candidate, bool *has_maximum);
int root_scroll_width_after_clipping(LayoutDocument *layout, int viewport_width,
                                     LayoutContext *context);
int root_scroll_height_after_clipping(LayoutDocument *layout, int minimum_height,
                                      LayoutContext *context);
int style_content_height(const Stylesheet *sheet, const ComputedStyle *style, int width_reference, int containing_height);
int style_minimum_width(const Stylesheet *sheet, const ComputedStyle *style, int containing_width);
int style_pixel_height(const Stylesheet *sheet, const ComputedStyle *style, int reference);

size_t table_cell_span(lxb_dom_node_t *cell);
size_t table_cell_row_span(lxb_dom_node_t *cell);
bool table_cell_row_span_placed(const LayoutContext *context,
                                lxb_dom_node_t *cell);
/* The width of a table's box once its columns are known. */
int table_used_width(LayoutContext *context, lxb_dom_node_t *table,
                     const ComputedStyle *style, int outer_width);
/* Whether a cell that spans rows leaves its row's height alone. */
static inline bool table_cell_leaves_row(const LayoutContext *context,
                                         lxb_dom_node_t *cell)
{
    return table_cell_row_span(cell) > 1
        && table_cell_row_span_placed(context, cell);
}
int table_settle_row_spans(LayoutContext *context, lxb_dom_node_t *table,
                           TableTracks *tracks,
                           const ComputedStyle *table_style);
bool table_record_groups(LayoutContext *context, lxb_dom_node_t *table,
                         const ComputedStyle *table_style);
void table_expand_row_spans(LayoutContext *context, const TableTracks *tracks,
                            const ComputedStyle *table_style);
/* Shares `extra` height of a table taller than its rows among them. */
void table_share_height(LayoutContext *context, lxb_dom_node_t *table,
                       const ComputedStyle *table_style, int extra);
void table_collapse_outer_edges(LayoutContext *context, lxb_dom_node_t *table,
                                ComputedStyle *style);
void layout_expand_table_cell(LayoutContext *context, lxb_dom_node_t *cell,
                              const ComputedStyle *style, int height);
bool table_cell_placement(TableTracks *tracks, lxb_dom_node_t *cell,
                          size_t *column, size_t *column_span);
size_t utf8_character_length(const char *text, size_t available);
size_t utf8_codepoints(const char *text, size_t length);
size_t utf8_line_segment_length(const char *text, size_t available,
                                bool keep_cjk_together, bool hyphens_none,
                                bool *discard);
uint16_t alpha_opacity_scale(uint8_t alpha);
/* Whether the retained paint acts on all a box painted: a blend mode, or a
   background clipped to the text. */
static inline bool layout_paint_spans_box(const LayoutContext *context,
                                          const ComputedStyle *style)
{
    unsigned id = computed_style_paint_stack_id(style);
    const StylePaintStack *paint = id == 0
        ? NULL : stylesheet_paint_stack(context->sheet, id);
    return paint != NULL
        && ((paint->reserved & STYLE_PAINT_MIX_BLEND_MASK) != 0
            || style_paint_fills_text(paint));
}
void layout_paint_text_gradient(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    size_t start, size_t end);
/* The background layers of `style`; `scratch` holds a lone picture. */
const StylePaintLayers *layout_background_layers(const Stylesheet *sheet,
                                                 const ComputedStyle *style,
                                                 StylePaintLayers *scratch);
/* Turns `command`, whose box is the area to paint and whose radius rounds
   it, into the picture `image` or the gradient of `layer`, placed in the
   positioning area `origin` (x, y, width, height). False when nothing
   shows. */
bool layout_place_layer(LayoutDocument *layout, DrawCommand *command,
                        const StylePaintLayer *layer,
                        const ImageResource *image, const int origin[4],
                        uint32_t current);
/* The `color` of `style` as 0xAARRGGBB. */
static inline uint32_t layout_current_color(const ComputedStyle *style)
{
    return (uint32_t) style->color_alpha << 24
        | (style->color & UINT32_C(0x00ffffff));
}
/* Leaves a generated box whose place depends on the final height of
   `containing` to that box's completion; false when it cannot wait. */
bool layout_defer_positioned_pseudo(LayoutContext *context,
                                    lxb_dom_node_t *node, PseudoElement pseudo,
                                    const PositionedBox *box, int x, int y,
                                    int width);
bool layout_defer_positioned_element(LayoutContext *context,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *style,
                                     const PositionedBox *box, int x, int y,
                                     int width);
uint32_t blend_color_over(uint32_t foreground, uint8_t alpha, uint32_t background);
uint8_t draw_font_weight_code_for_style(const ComputedStyle *style);
uint8_t text_decoration_bits(const ComputedStyle *style);
void layout_style_text_lines(LayoutContext *context,
                             const ComputedStyle *style, DrawCommand *text);
void align_flex_row_items(LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style, const FlexOrderPlan *order_plan, int width, int declared, bool definite, int stretch_free, size_t stretch_lines);
void layout_border_triangle(DrawCommand *command, const StyleEdges *borders,
                            unsigned side, int x, int y, int width, int height);
/* The strokes, at most LAYOUT_BORDER_STROKES, of a border whose sides meet
   at a slant: rounded ones that differ in width or color, and square ones
   that differ in color, show what is behind or have more than one shade.
   `box` is the border box with its radius. None (zero) when four rectangles
   do, or for a dashed or dotted side. */
enum { LAYOUT_BORDER_STROKES = 8 };
size_t layout_border_strokes(const Stylesheet *sheet,
                             const ComputedStyle *style,
                             const DrawCommand *box, DrawCommand *strokes);
void layout_border_broken_line(DrawCommand *side, unsigned line, int thickness);
void layout_mask_background_gradient(LayoutContext *context,
                                      const ComputedStyle *style,
                                      DrawCommand *command);
void layout_stretch_grid_item(LayoutContext *context, const FlatItem *item,
                              int target_height);
void layout_shrink_grid_item(LayoutContext *context, const FlatItem *item,
                             int target_height);
void layout_shrink_grid_scroller(LayoutContext *context, const FlatItem *item,
                                 int target_height, bool percent_of_area);
/* Grows, and with `shrink` shrinks, the `count` in-flow items of a laid out
   single-line column to fill `height`; returns how far its end moved.
   `extent` is the column's natural height, generated content included. */
int layout_distribute_column(LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const FlexOrderPlan *order, int width,
    int height, int extent, size_t count, bool definite, bool shrink);
bool layout_simple_column_basis(LayoutContext *context, const FlatItem *item,
                                int width, int *basis);
/* Where a block-like box (not a table cell) taller than its content puts it:
   JUSTIFY_START, JUSTIFY_CENTER or JUSTIFY_END. */
JustifyContent layout_block_content_position(const lxb_dom_node_t *node,
                                             const ComputedStyle *style);
/* An element's opacity (0 to 255) over the commands [start, end). */
void layout_fade_commands(LayoutDocument *layout, size_t start, size_t end,
                          unsigned opacity);
bool apply_visual_range(LayoutContext *context, lxb_dom_node_t *node,
                        size_t command_start, size_t link_start,
                        size_t control_start, const ComputedStyle *style,
                        bool flex_or_grid_item);
bool apply_pseudo_visual_range(LayoutContext *context, lxb_dom_node_t *node,
                              size_t command_start, size_t command_end,
                              const ComputedStyle *style);
bool layout_record_visibility_range(
    LayoutContext *context, size_t command_start, size_t link_start,
    size_t control_start, bool hidden);
bool layout_resolve_visibility(LayoutContext *context);
void clear_line_floats(LineState *line, ClearMode clear);
void flat_iterator_init(FlatItemIterator *iterator, LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *container_style);
void flat_text_link(lxb_dom_node_t *node, lxb_dom_node_t *container, const char **url, size_t *url_length, lxb_dom_node_t **link_node);
bool layout_container_link(const lxb_dom_node_t *node, const lxb_dom_node_t *container, const char **url, size_t *url_length, lxb_dom_node_t **link_node);
void flex_plan_recall_generated(LayoutContext *context, const lxb_dom_node_t *node, const ComputedStyle *style, FlexOrderPlan *plan);
void flex_iterator_init(FlexItemIterator *iterator, LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style, const FlexOrderPlan *plan);
void flex_order_plan_destroy(FlexOrderPlan *plan);
/* Widen [*minimum_track, *maximum_track) to cover one item's placement on
   one axis, relative to the explicit grid: implicit tracks before line 1
   make *minimum_track negative. */
void grid_axis_extent(unsigned start, unsigned end, unsigned span,
                      int explicit_tracks, int *minimum_track,
                      int *maximum_track);
void grid_placement_init(GridPlacementState *state, int columns, int rows,
                         const ComputedStyle *container);
bool grid_place_item(GridPlacementState *state, const ComputedStyle *style,
                     GridItemPlacement *placement);
bool grid_span_is_due(GridSpanOrder *order, int start, int span, const uint8_t *types);
bool grid_next_span_pass(GridSpanOrder *order, LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style, const FlexOrderPlan *plan, const GridPlacementState *first, GridPlacementState *placement, FlexItemIterator *iterator, FlatItem *item);
/* True when the item has a definite position in the grid's major axis
   (its row for row flow, its column for column flow). */
bool grid_item_locked_to_major_axis(const ComputedStyle *style,
                                    const ComputedStyle *container);
typedef void (*GridItemPlacementResolver)(
    LayoutContext *context, lxb_dom_node_t *container,
    const ComputedStyle *container_style, ComputedStyle *item);
/* Run CSS Grid 8.5 steps 1-2 on an initialized state: claim the areas of
   items with definite positions in both axes, then place the items locked
   to a major-axis track, so the sequential grid_place_item() pass that
   follows auto-places the remaining items around both. Iterates the items
   twice with the caller's iterator storage; returns false only when the
   layout was cancelled. */
bool grid_placement_reserve(GridPlacementState *state, LayoutContext *context,
                            lxb_dom_node_t *container,
                            const ComputedStyle *container_style,
                            const FlexOrderPlan *order,
                            GridItemPlacementResolver resolve,
                            FlexItemIterator *iterator, FlatItem *item);
void layout_finish_work_slice(LayoutContext *context);
void layout_flush_line(LineState *line);
void layout_scale_range(LayoutDocument *layout, size_t command_start, size_t link_start, size_t control_start, size_t node_box_start, int origin_x_twice, int origin_y_twice, uint16_t scale_q14, lxb_dom_node_t *source);
void layout_mirror_range(LayoutDocument *layout, size_t command_start,
                         size_t link_start, size_t control_start,
                         size_t node_box_start, int origin_x_twice,
                         lxb_dom_node_t *source);
/* Applies the style's transform to everything the box emitted from the
   given starts on. */
void layout_apply_box_transform(
    LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *style,
    int outer_x, int outer_y, int outer_width, int border_height,
    size_t node_command_start, size_t node_link_start,
    size_t node_control_start, size_t node_box_start);
void layout_rotate_range_quadrants(LayoutDocument *layout,
                                   size_t command_start, size_t link_start,
                                   size_t control_start,
                                   size_t node_box_start,
                                   int origin_x_twice, int origin_y_twice,
                                   uint8_t quadrants,
                                   lxb_dom_node_t *source);
void layout_transform_origin_twice(
    const Stylesheet *sheet, const ComputedStyle *style,
    int box_x, int box_y, int box_width, int box_height,
    int *origin_x_twice, int *origin_y_twice);
/* A stop for runaway pages; the page budget decides before it. */
#define LAYOUT_TURNED_LIMIT 65536u
/* Shows the commands of a span through a matrix (StylePaintStack.turn)
   about a point. */
void layout_turn_command_span(LayoutDocument *layout, size_t start,
                              size_t end, int origin_x_twice,
                              int origin_y_twice, const float matrix[4]);
void layout_truncate_turned(LayoutDocument *layout, size_t count);
void layout_transform_command_span(
    LayoutDocument *layout, size_t command_start, size_t command_end,
    int origin_x_twice, int origin_y_twice, uint16_t scale_q14,
    uint8_t rotate_quadrants, bool mirrored, const float *turn, int dx, int dy);
void layout_style_for_node_into(LayoutContext *context, lxb_dom_node_t *node, const ComputedStyle *parent, ComputedStyle *result);
bool layout_ancestor_style(LayoutContext *context, lxb_dom_node_t *node, ComputedStyle *result);
typedef enum {
    LAYOUT_FIXED_SPAN_COMMANDS,
    LAYOUT_FIXED_SPAN_LINKS,
    LAYOUT_FIXED_SPAN_CONTROLS,
    LAYOUT_FIXED_SPAN_BOXES
} LayoutFixedSpan;
unsigned layout_fixed_range_keeps(const LayoutDocument *layout, size_t start,
                                  LayoutFixedSpan span, size_t i);
void layout_translate_range(LayoutDocument *layout, size_t command_start, size_t link_start, size_t control_start, size_t node_box_start, int dx, int dy, const char *phase, lxb_dom_node_t *source);
void layout_tree_leave(LayoutContext *context);
void layout_tree_note_fallback(LayoutContext *context, lxb_dom_node_t *node, const char *phase);
void line_cursor_set(LineState *line, int x);
int layout_single_text_advance_fixed(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int used_width);
void line_finish_vertical(LineState *line);
/* Adds a float beside the lines from `flow_y` on. Where memory ends the flow
   goes on below it instead. */
void layout_line_take_floats(LineState *line, int flow_y);
void layout_line_add_float(LineState *line, int flow_y, FloatExclusion added);
static inline const FloatExclusion *line_floats(const LineState *line)
{
    return line->float_count == 0 ? NULL
        : line->context->float_pool + line->float_base;
}
void resolve_padding(const Stylesheet *sheet, ComputedStyle *style, int containing_inline_width);
/* Aligns a child placed by finish_positioned_heights in its flex container,
   as layout_align_positioned_flex_item does for the others. */
void layout_realign_deferred_flex_child(LayoutContext *context, lxb_dom_node_t *child, const ComputedStyle *container);
void reverse_flex_column_items(LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style, const FlexOrderPlan *order_plan, int content_width, int content_top, int content_height);
bool place_wrapped_flex_columns(LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style, const FlexOrderPlan *order_plan, int content_x, int content_width, int content_top, int content_height, size_t item_count);
void reverse_flex_cross_items(LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style, const FlexOrderPlan *order_plan, int content_width, int content_top, int content_height);
void reverse_flex_row_items(LayoutContext *context, lxb_dom_node_t *container, const ComputedStyle *style, const FlexOrderPlan *order_plan, int content_x, int content_width);
void trace_flex_sizing(LayoutContext *context, const char *phase, lxb_dom_node_t *container, lxb_dom_node_t *item_node, const ComputedStyle *item_style, int content_width, int total_basis, int remaining, int cursor_x, int basis, int used_width);
void trace_flex_translation(LayoutContext *context, const char *phase, lxb_dom_node_t *container, lxb_dom_node_t *item, int alignment, int content_x, int content_width, int box_x, int box_width, int target_x, int dx);
void translate_node_subtree(LayoutDocument *layout, lxb_dom_node_t *node, int dx, int dy);
void layout_translate_box_contents(LayoutDocument *layout, lxb_dom_node_t *node, int dy);
void update_float_bounds(LineState *line);
void update_float_band(LineState *line);
/* Moves what the open line holds so far. */
void layout_line_shift(LineState *line, int offset);
void update_float_bounds_for_span(LineState *line, int height);

/* Adds a scroll offset change to layout->scroll_travel. */
static inline void layout_note_scroll_travel(LayoutDocument *layout, int dx,
                                             int dy)
{
    uint32_t x = dx < 0 ? (uint32_t) 0 - (uint32_t) dx : (uint32_t) dx;
    uint32_t y = dy < 0 ? (uint32_t) 0 - (uint32_t) dy : (uint32_t) dy;
    layout->scroll_travel += x + y;
}

/* layout_node_overflow_placement over boxes found by `lookup` (a live
   layout's, or ones kept after it was released). */
typedef const LayoutNodeBox *(*LayoutBoxLookup)(const void *boxes,
                                               const lxb_dom_node_t *node);
bool layout_boxes_overflow_placement(LayoutBoxLookup lookup,
                                     const void *boxes,
                                     const lxb_dom_node_t *node,
                                     LayoutScrollPlacement *placement);

/* Everything a subtree's layout can append to, so a discarded attempt (an
   anchor-positioning fallback that overflowed) leaves no trace: draw,
   link, control and node-box lists and the side tables keyed by them. */
typedef struct {
    size_t commands, links, controls, node_boxes, fixed, sticky;
    size_t bidi_glyphs, bidi_commands, gradients;
    size_t inline_fragments, grid_columns, visual_priority;
    size_t stacking_contexts, visibility_ranges, deferred_paint, turned;
    size_t float_covers;
    size_t positioned_ranges;
    size_t generated_boxes;
    size_t bottom_fixups, positioned_height_jobs;
    size_t grid_rows, inset_anchored, inset_anchored_dropped;
    uint32_t unresolved_heights;
    uint8_t backdrop_filters, focus_inset_slots, focus_inset_offscreen,
        focus_pseudo_visibility, empty_fixed;
} LayoutAttemptSnapshot;
void layout_attempt_snapshot(const LayoutContext *context,
                             LayoutAttemptSnapshot *snapshot);
void layout_attempt_restore(LayoutContext *context,
                            const LayoutAttemptSnapshot *snapshot);

/* Spread the rows of a content-sized grid over `content_height`, its new
   content-box height, as CSS Grid 11.8 and 12.7 would have, and move and
   stretch its items with them. False when its rows were not kept. The
   grid's own box is already resized. */
bool layout_restretch_grid(LayoutContext *context, lxb_dom_node_t *node,
                           const ComputedStyle *style, int content_width,
                           int content_height);
void layout_grid_rows_release(LayoutContext *context);
/* Frees the records of the grids laid out after the first `kept`. */
void layout_grid_rows_forget(LayoutContext *context, size_t kept);

/* The margin-box height of `item` laid out alone at (x, y), leaving no
   trace. At most `limit`: content past it is not laid out. False when it
   cannot be measured here (inside another measurement, after a preview
   cut) or its layout failed. */
bool layout_measure_block(LayoutContext *context, const FlatItem *item,
                          lxb_dom_node_t *container, int x, int y, int width,
                          int containing_height, bool assigned_width,
                          const PositionedBox *positioned_box, int limit,
                          int *height);

/* CSS Anchor Positioning (layout_anchor.c). The candidate style and
   inset-modified containing block of the one box layout_anchor's job
   runner is placing; never its descendants. */
struct LayoutAnchorActive {
    const lxb_dom_node_t *node;
    const ComputedStyle *style;
    bool suppress_fixed;
    bool has_anchor_rect;
    bool area_mode;
    uint8_t align_x; /* 0=none, 1=start, 2=center, 3=end, 4=anchor-center */
    uint8_t align_y;
    int anchor_x, anchor_y, anchor_w, anchor_h;
    int imcb_x, imcb_y, imcb_w, imcb_h;
};

/* One pointer test per box on pages without anchor positioning. */
static inline const LayoutAnchorActive *layout_anchor_active_for(
    const LayoutContext *context, const lxb_dom_node_t *node)
{
    const LayoutAnchorActive *active = context->anchor_active;
    return active != NULL && active->node == node ? active : NULL;
}

void layout_anchor_destroy(Budget *budget, LayoutAnchorTable *anchors);
void layout_anchor_shift_paint_anchors(LayoutContext *context,
                                       size_t index, size_t count);
/* A positioned box that began with `first` boxes queued has finished at
   command `end`. The boxes queued inside it that it did not place (a fixed
   box, whose containing block is further out) come after it in tree order,
   and its own content paints as one unit: they paint at its end, not in
   the middle of it or, when it had emitted nothing yet, before it. */
void layout_anchor_hold_paint_anchors(LayoutContext *context, size_t first,
                                      size_t end);
void layout_anchor_register_node(LayoutContext *context, lxb_dom_node_t *node,
                                 bool fixed_subtree);
bool layout_anchor_pseudo_uses(const LayoutContext *context,
                               const ComputedStyle *style);
void layout_anchor_resolve_pseudo(
    LayoutContext *context, lxb_dom_node_t *node, PseudoElement pseudo,
    const PositionedBox *containing, ComputedStyle *style);
bool layout_anchor_should_defer(LayoutContext *context, lxb_dom_node_t *node,
                                const ComputedStyle *style);
/* Places an anchor-positioned box: queued until its containing block is
   final (or the end of layout), or laid out at once if the queue is full.
   False only when layout itself failed. */
bool layout_anchor_defer(LayoutContext *context, lxb_dom_node_t *node,
                         const ComputedStyle *style,
                         const ComputedStyle *parent_style,
                         const PositionedBox *positioned_box, int x, int y);
/* The number of queued boxes, for layout_anchor_finish_host's `first`. */
size_t layout_anchor_job_count(const LayoutContext *context);
void layout_anchor_place_last_job(LayoutContext *context, size_t at);
/* Runs the queued boxes whose containing block is `host`, now that its
   padding box (`box`, `padding_height`) is final. They were queued while
   it was laid out, at or after `first`. */
bool layout_anchor_finish_host(LayoutContext *context,
                               const lxb_dom_node_t *host,
                               const PositionedBox *box, int padding_height,
                               size_t first);
void layout_anchor_adjust_positioned_axes(
    const LayoutAnchorActive *active, const ComputedStyle *style,
    int cb_x, int cb_y, int cb_w, int cb_h, int outer_w, int border_h,
    int left, int right, int top, int bottom, int *target_x, int *target_y);
/* Runs the remaining queued boxes; raises *bottom and *right to the
   scrollable overflow of those that scroll with the document. */
bool layout_finish_anchor_jobs(LayoutContext *context, int *bottom,
                               int *right);

#endif /* TILEFINCH_LAYOUT_INTERNAL_H */
