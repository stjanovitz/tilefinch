/* Bounded paragraph bidi integration. Ordinary LTR blocks never enter this
   file beyond the cheap subtree scan performed by layout_bidi_flow_create. */

#include "layout_internal.h"
#include "tilefinch/platform.h"
#include "tilefinch/text_bidi.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* A flow's tables grow with its text in the layout's Budget; these stops
   are for runaway input. Each span, command and atomic box takes at least
   one analysis unit. A longer line keeps its logical order. */
#define LAYOUT_BIDI_FLOW_LIMIT TEXT_BIDI_CODEPOINT_LIMIT
#define LAYOUT_BIDI_LINE_UNIT_LIMIT 8192u
#define LAYOUT_BIDI_SCAN_NODE_LIMIT 32768u
#define LAYOUT_BIDI_DEPTH_LIMIT 64u

typedef struct {
    const char *source;
    uint32_t source_length;
    uint32_t paragraph_byte_start;
    /* Every element's generated text is one retained string, so its words
       are told apart by the order they are laid out in: up to `noted`. */
    uint32_t noted;
    bool generated;
} LayoutBidiSourceSpan;

typedef struct {
    uint32_t command_index;
    int32_t logical_advance_fixed;
    int32_t space_advance_fixed;
    uint16_t unit_start;
    uint16_t unit_count;
} LayoutBidiFlowCommand;

typedef struct {
    lxb_dom_node_t *node;
    uint32_t paragraph_byte_start;
    uint32_t command_start, command_end;
    uint32_t link_start, link_end;
    uint32_t control_start, control_end;
    uint32_t node_box_start, node_box_end;
    int32_t logical_start_fixed;
    int32_t logical_end_fixed;
    int32_t pending_dx;
    uint16_t unit;
    uint8_t pseudo;
    uint8_t laid_out;
    uint8_t pending_translate;
} LayoutBidiAtomic;

typedef struct {
    uint32_t codepoint;
    int32_t x_fixed;
    uint16_t logical_byte_offset;
    uint32_t command_index;
    uint16_t advance_fixed;
    uint8_t logical_byte_length;
    uint8_t level;
} LayoutBidiVisualGlyph;

/* A fragment, the first command it covers, and how far it reaches past its
   text before and after it. */
typedef struct {
    uint32_t index, start;
    int lead, trail;
} LayoutBidiFragment;

struct LayoutBidiFlow {
    Budget *budget;
    LayoutContext *context;
    TextBidiParagraph *paragraph;
    char *text;
    LayoutBidiSourceSpan *spans;
    LayoutBidiFlowCommand *commands;
    LayoutBidiAtomic *atomics;
    uint16_t *visual_order;
    LayoutBidiVisualGlyph *visual_glyphs;
    size_t byte_count, byte_capacity;
    size_t span_count, span_capacity;
    size_t command_count, command_capacity;
    size_t atomic_count, atomic_capacity;
    size_t order_capacity, glyph_capacity;
    LayoutBidiFragment *fragments;
    size_t fragment_count, fragment_capacity;
    /* Text, atomic boxes and lines arrive in order, so each search starts
       where the last one ended: the span noted last, the first box not laid
       out yet, and the first command of the line being resolved. */
    size_t span_hint;
    size_t atomic_hint;
    size_t command_hint;
    size_t scan_nodes;
    size_t paragraph_start;
    /* The controls a paragraph separator closes, to open again after it. */
    uint16_t open_controls[2u * LAYOUT_BIDI_DEPTH_LIMIT];
    size_t open_count;
    bool truncated;
    /* The block's text-align where each paragraph has a direction of its
       own (unicode-bidi: plaintext). */
    bool own_directions;
    TextAlign align;
    /* One control's own text: no line width was measured to hold it to. */
    bool shaped_width_free;
};

/* `items` with room for `needed` entries; NULL, with the old block still
   valid, past `limit` or when the Budget refuses. */
static void *bidi_grown(Budget *budget, void *items, size_t *capacity,
                        size_t needed, size_t item_size, size_t limit)
{
    if (needed <= *capacity) return items;
    if (needed > limit) return NULL;
    size_t grown = *capacity < 16u ? 16u : *capacity;
    while (grown < needed) grown *= 2u;
    if (grown > limit) grown = limit;
    void *moved = budget_realloc_array(budget, items, grown, item_size);
    if (moved != NULL) *capacity = grown;
    return moved;
}

static size_t bidi_unit_at_byte(const LayoutBidiFlow *flow, size_t byte);

static bool bidi_atomic_inline_node(lxb_dom_node_t *node,
                                    const ComputedStyle *style)
{
    if (node == NULL || style == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT)
        return false;
    if (style->display == DISPLAY_INLINE_BLOCK
        || style->display == DISPLAY_INLINE_FLEX
        || style->display == DISPLAY_INLINE_GRID) return true;
    return document_node_is_tag(node, LXB_TAG_IMG)
        || document_node_is_tag(node, LXB_TAG_SVG)
        || document_node_is_tag(node, LXB_TAG_VIDEO)
        || document_node_is_tag(node, LXB_TAG_AUDIO)
        || document_node_is_tag(node, LXB_TAG_IFRAME)
        || document_node_is_tag(node, LXB_TAG_CANVAS)
        || document_node_is_tag(node, LXB_TAG_INPUT)
        || document_node_is_tag(node, LXB_TAG_TEXTAREA)
        || document_node_is_tag(node, LXB_TAG_SELECT)
        || document_node_is_tag(node, LXB_TAG_BUTTON);
}

/* The style of an inline descendant. Resolving it is cascade work, and
   the first pass to touch an inline subtree pays it, so the lab and
   validation builds keep it out of the bidi timer (bidi_scan_style_us). */
static ComputedStyle bidi_style_for_node(LayoutContext *context,
                                         lxb_dom_node_t *node,
                                         const ComputedStyle *parent)
{
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    ComputedStyle style = layout_style_for_node(context, node, parent);
    context->bidi_scan_style_us +=
        tilefinch_platform_monotonic_time_us() - started_us;
    return style;
#else
    return layout_style_for_node(context, node, parent);
#endif
}

static bool bidi_scan_inline_subtree(LayoutContext *context,
                                     lxb_dom_node_t *node,
                                     const ComputedStyle *parent,
                                     bool root, unsigned depth,
                                     size_t *nodes, size_t *bytes,
                                     bool *limited)
{
    if (context == NULL || node == NULL || parent == NULL || nodes == NULL
        || bytes == NULL || limited == NULL
        || depth >= LAYOUT_BIDI_DEPTH_LIMIT
        || ++*nodes > LAYOUT_BIDI_SCAN_NODE_LIMIT) {
        if (limited != NULL) *limited = true;
        return false;
    }
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        if (text == NULL) return false;
        if (length > TEXT_BIDI_PARAGRAPH_BYTE_LIMIT - *bytes) {
            *limited = true;
            return false;
        }
        *bytes += length;
        return text_bidi_maybe_needed(text, length);
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    ComputedStyle style = root ? *parent
        : bidi_style_for_node(context, node, parent);
    if (style.display == DISPLAY_NONE || style.visibility_hidden) return false;
    if (!root && is_block_display(style.display)) return false;
    bool direction_boundary = !root
        && computed_style_direction_rtl(&style)
               != computed_style_direction_rtl(parent);
    /* A same-direction `dir=ltr`/isolate is visually inert when this entire
       formatting context contains no RTL text or controls. Keep scanning so
       a later opposing run still admits the complete paragraph, but do not
       send common server-authored LTR wrappers through the shaped renderer.
       A real direction change remains significant even for ASCII content. */
    if (direction_boundary) return true;
    for (lxb_dom_node_t *child = node->first_child; child != NULL;
         child = child->next) {
        if (bidi_scan_inline_subtree(
                context, child, &style, false, depth + 1u,
                nodes, bytes, limited)) return true;
        if (*limited) return false;
    }
    return false;
}

static size_t bidi_encode(uint32_t codepoint, char output[4])
{
    if (codepoint <= 0x7fu) {
        output[0] = (char) codepoint;
        return 1;
    }
    if (codepoint <= 0x7ffu) {
        output[0] = (char) (0xc0u | (codepoint >> 6));
        output[1] = (char) (0x80u | (codepoint & 0x3fu));
        return 2;
    }
    if (codepoint <= 0xffffu) {
        output[0] = (char) (0xe0u | (codepoint >> 12));
        output[1] = (char) (0x80u | ((codepoint >> 6) & 0x3fu));
        output[2] = (char) (0x80u | (codepoint & 0x3fu));
        return 3;
    }
    if (codepoint <= 0x10ffffu) {
        output[0] = (char) (0xf0u | (codepoint >> 18));
        output[1] = (char) (0x80u | ((codepoint >> 12) & 0x3fu));
        output[2] = (char) (0x80u | ((codepoint >> 6) & 0x3fu));
        output[3] = (char) (0x80u | (codepoint & 0x3fu));
        return 4;
    }
    return 0;
}

static bool bidi_append_bytes(LayoutBidiFlow *flow, const char *text,
                              size_t length, bool source)
{
    flow->truncated = true;
    if (length > TEXT_BIDI_PARAGRAPH_BYTE_LIMIT - flow->byte_count)
        return false;
    char *bytes = bidi_grown(
        flow->budget, flow->text, &flow->byte_capacity,
        flow->byte_count + length, 1u, TEXT_BIDI_PARAGRAPH_BYTE_LIMIT);
    if (bytes == NULL) return false;
    flow->text = bytes;
    if (source && length != 0) {
        LayoutBidiSourceSpan *spans = bidi_grown(
            flow->budget, flow->spans, &flow->span_capacity,
            flow->span_count + 1u, sizeof(*spans), LAYOUT_BIDI_FLOW_LIMIT);
        if (spans == NULL) return false;
        flow->spans = spans;
        spans[flow->span_count++] = (LayoutBidiSourceSpan) {
            .source = text,
            .source_length = (uint32_t) length,
            .paragraph_byte_start = (uint32_t) flow->byte_count
        };
    }
    memcpy(bytes + flow->byte_count, text, length);
    flow->byte_count += length;
    flow->truncated = false;
    return true;
}

static bool bidi_append_control(LayoutBidiFlow *flow, uint32_t codepoint)
{
    char encoded[4];
    size_t length = bidi_encode(codepoint, encoded);
    return length != 0 && bidi_append_bytes(flow, encoded, length, false);
}

/* What follows a separator starts a paragraph of its own, inside the same
   embeddings and isolates. */
static bool bidi_reopen_controls(LayoutBidiFlow *flow)
{
    flow->paragraph_start = flow->byte_count;
    for (size_t i = 0; i < flow->open_count; i++) {
        if (!bidi_append_control(flow, flow->open_controls[i])) return false;
    }
    return true;
}

/* A <br> or an in-flow block ends the paragraph before it, if there is
   one: white space alone, as between two blocks, makes no line. */
static bool bidi_append_break(LayoutBidiFlow *flow)
{
    size_t at = flow->byte_count;
    while (at > flow->paragraph_start && flow->text[at - 1u] == ' ') at--;
    return at == flow->paragraph_start
        || (bidi_append_bytes(flow, "\n", 1u, false)
            && bidi_reopen_controls(flow));
}

/* Source text as its white-space shows it. A collapsible line feed or tab is
   a space and must not reach the algorithm as a separator; a line feed that
   is kept ends the paragraph. Byte offsets do not change. */
static bool bidi_append_text(LayoutBidiFlow *flow, const char *text,
                             size_t length, const ComputedStyle *style)
{
    unsigned mode = style->white_space_mode;
    bool collapse = mode == WHITE_SPACE_NORMAL || mode == WHITE_SPACE_NOWRAP;
    bool keep_tabs = !collapse && mode != WHITE_SPACE_PRE_LINE;
    for (size_t at = 0; at < length;) {
        const char *feed = collapse ? NULL
            : memchr(text + at, '\n', length - at);
        size_t end = feed == NULL ? length : (size_t) (feed - text) + 1u;
        size_t start = flow->byte_count;
        if (!bidi_append_bytes(flow, text + at, end - at, true)) return false;
        size_t last = flow->byte_count - (feed != NULL);
        for (size_t i = start; i < last; i++) {
            char byte = flow->text[i];
            if (byte == '\n' || byte == '\r' || byte == '\f'
                || (byte == '\t' && !keep_tabs)) flow->text[i] = ' ';
        }
        if (feed != NULL && !bidi_reopen_controls(flow)) return false;
        at = end;
    }
    return true;
}

static bool bidi_append_atomic(LayoutBidiFlow *flow, lxb_dom_node_t *node,
                               PseudoElement pseudo)
{
    LayoutBidiAtomic *atomics = bidi_grown(
        flow->budget, flow->atomics, &flow->atomic_capacity,
        flow->atomic_count + 1u, sizeof(*atomics), LAYOUT_BIDI_FLOW_LIMIT);
    if (atomics == NULL) {
        flow->truncated = true;
        return false;
    }
    flow->atomics = atomics;
    atomics[flow->atomic_count++] = (LayoutBidiAtomic) {
        .node = node, .pseudo = (uint8_t) pseudo,
        .paragraph_byte_start = (uint32_t) flow->byte_count
    };
    return bidi_append_control(flow, 0xfffcu);
}

/* The bullet or bracket a rule puts beside the text is part of the line.
   Left out, its width was shared among the line's spaces. */
static bool bidi_append_generated(LayoutBidiFlow *flow, lxb_dom_node_t *node,
                                  const ComputedStyle *style,
                                  PseudoElement pseudo)
{
    size_t length = 0;
    bool atomic = false;
    const char *text = layout_generated_line_text(
        flow->context, node, style, pseudo, &length, &atomic);
    if (atomic) return bidi_append_atomic(flow, node, pseudo);
    if (text == NULL || length == 0) return true;
    size_t first = flow->span_count;
    if (!bidi_append_text(flow, text, length, style)) return false;
    while (first < flow->span_count) flow->spans[first++].generated = true;
    return true;
}

static bool bidi_flatten(LayoutBidiFlow *flow, lxb_dom_node_t *node,
                         const ComputedStyle *parent, bool root,
                         unsigned depth)
{
    if (depth >= LAYOUT_BIDI_DEPTH_LIMIT
        || ++flow->scan_nodes > LAYOUT_BIDI_SCAN_NODE_LIMIT) {
        flow->truncated = true;
        return false;
    }
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = layout_text_data(node, &length);
        return text == NULL || bidi_append_text(flow, text, length, parent);
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return true;
    ComputedStyle style = root ? *parent
        : bidi_style_for_node(flow->context, node, parent);
    if (style.display == DISPLAY_NONE || style.visibility_hidden) return true;
    if (document_node_is_tag(node, LXB_TAG_BR)) return bidi_append_break(flow);
    if (!root && is_block_display(style.display))
        return style.out_of_flow || style.float_mode != FLOAT_NONE
            || bidi_append_break(flow);

    size_t dir_length = 0;
    const char *dir = document_attribute(node, "dir", &dir_length);
    bool explicit_dir = dir != NULL && dir_length != 0;
    StyleUnicodeBidi mode = style.unicode_bidi;
    if (explicit_dir && mode == STYLE_UNICODE_BIDI_NORMAL)
        mode = STYLE_UNICODE_BIDI_ISOLATE;
    /* The paragraph's base level already is the direction of the block it
       stands in. */
    if (root) mode = computed_style_bidi_override(&style)
        ? STYLE_UNICODE_BIDI_OVERRIDE : STYLE_UNICODE_BIDI_NORMAL;
    bool rtl = computed_style_direction_rtl(&style);
    uint32_t first = 0, second = 0, last = 0, second_last = 0;
    switch (mode) {
    case STYLE_UNICODE_BIDI_EMBED:
        first = rtl ? 0x202bu : 0x202au; /* RLE/LRE */
        last = 0x202cu;                  /* PDF */
        break;
    case STYLE_UNICODE_BIDI_ISOLATE:
        first = rtl ? 0x2067u : 0x2066u; /* RLI/LRI */
        if (explicit_dir
                ? dir_length == 4 && strncasecmp(dir, "auto", 4) == 0
                : document_node_is_tag(node, LXB_TAG_BDI))
            first = 0x2068u; /* FSI */
        last = 0x2069u;                  /* PDI */
        break;
    case STYLE_UNICODE_BIDI_OVERRIDE:
        first = rtl ? 0x202eu : 0x202du; /* RLO/LRO */
        last = 0x202cu;
        break;
    case STYLE_UNICODE_BIDI_ISOLATE_OVERRIDE:
        first = rtl ? 0x2067u : 0x2066u;
        second = rtl ? 0x202eu : 0x202du;
        second_last = 0x202cu;
        last = 0x2069u;
        break;
    case STYLE_UNICODE_BIDI_PLAINTEXT:
        first = 0x2068u;                 /* bounded paragraph-like isolate */
        last = 0x2069u;
        break;
    default:
        break;
    }
    size_t open_count = flow->open_count;
    if (first != 0) flow->open_controls[flow->open_count++] = (uint16_t) first;
    if (second != 0)
        flow->open_controls[flow->open_count++] = (uint16_t) second;
    if ((first != 0 && !bidi_append_control(flow, first))
        || (second != 0 && !bidi_append_control(flow, second))) return false;
    if (!root && bidi_atomic_inline_node(node, &style)) {
        if (!bidi_append_atomic(flow, node, PSEUDO_NONE)) return false;
    } else {
        if (!bidi_append_generated(flow, node, &style, PSEUDO_BEFORE))
            return false;
        for (lxb_dom_node_t *child = node->first_child; child != NULL;
             child = child->next) {
            if (!bidi_flatten(flow, child, &style, false, depth + 1u))
                return false;
        }
        if (!bidi_append_generated(flow, node, &style, PSEUDO_AFTER))
            return false;
    }
    flow->open_count = open_count;
    return (second_last == 0 || bidi_append_control(flow, second_last))
        && (last == 0 || bidi_append_control(flow, last));
}

#define LAYOUT_BIDI_RTL_ANCESTOR_LIMIT 2048u
#define LAYOUT_BIDI_RETAINED_ANCESTORS 32u

/* A compact, optional proof for repeated provisional layouts. This records
 * a DOM fact, not the current result of a dynamic selector: no inline
 * direction change exists and every candidate rule needs a class/id that
 * occurs nowhere in the walked tree. Focus/hover cannot create that key.
 * Store only complete, sparse walks; never lend this storage to a job. */
typedef struct LayoutBidiAbsence {
    const lxb_html_document_t *root;
    uint64_t content, host, sheet;
    size_t count;
    lxb_dom_node_t *ancestors[];
} LayoutBidiAbsence;

size_t layout_bidi_forget_absence(LayoutReuseCache *reuse)
{
    if (reuse == NULL || reuse->bidi_absence == NULL) return 0;
    size_t bytes = sizeof(LayoutBidiAbsence)
        + reuse->bidi_absence->count * sizeof(lxb_dom_node_t *);
    budget_free(reuse->budget, reuse->bidi_absence);
    reuse->bidi_absence = NULL;
    reuse->stats.retained_bytes -= bytes;
    return bytes;
}

static bool bidi_text_has_rtl(const char *text, size_t length)
{
    size_t at = 0;
    while (at < length && (unsigned char) text[at] < 0x80u) at++;
    return at < length && text_bidi_maybe_needed(text + at, length - at);
}

static int bidi_compare_nodes(const void *left, const void *right)
{
    uintptr_t a = (uintptr_t) *(lxb_dom_node_t *const *) left;
    uintptr_t b = (uintptr_t) *(lxb_dom_node_t *const *) right;
    return a < b ? -1 : (a > b ? 1 : 0);
}

static bool bidi_ancestor_listed(lxb_dom_node_t **nodes, size_t count,
                                 lxb_dom_node_t *node)
{
    for (size_t i = count; i > 0; i--) {
        if (nodes[i - 1u] == node) return true;
    }
    return false;
}

/*
 * Most formatting contexts on a page with some RTL text (an interlanguage
 * list, a single quoted name) contain none. Without this summary every
 * paragraph resolved the style of each inline descendant just to prove that
 * it had no direction change: about three seconds per layout of a large
 * article on a PSP. One walk records the elements that contain RTL text and
 * whether any element can change direction at all; anything uncertain
 * leaves bidi_prepared false and the per-paragraph scan decides.
 */
void layout_bidi_prepare(LayoutContext *context, Budget *budget)
{
    if (context == NULL || budget == NULL || context->document == NULL)
        return;
    context->bidi_prepared = false;
    if (context->document_bidi_markup_present) return;
    if (!context->document_bidi_text_present
        && (context->sheet == NULL
            || !context->sheet->has_bidi_declarations)) return;
    const Stylesheet *sheet = context->sheet;
    const PocDocument *doc = context->document;
    LayoutReuseCache *reuse = context->reuse;
    bool prove = context->preview_y_limit > 0 && reuse != NULL
        && (reuse->extending || reuse->bidi_absence != NULL)
        && !reuse->style_pressure_trimmed && !doc->script_realm_bound
        && sheet != NULL && sheet->scopes.shadow_scope_count == 0
        && sheet->scopes.adopted_source_count == 0;
    uint64_t content = doc->content_generation;
    uint64_t host = prove ? document_style_generation() : 0;
    uint64_t build = sheet == NULL ? 0 : sheet->build_generation;
    LayoutBidiAbsence *memo = prove ? reuse->bidi_absence : NULL;
    if (memo != NULL) {
        if (memo->root == doc->html && memo->host == host
            && memo->content == content && memo->sheet == build) {
            /* The allocation can synchronously trim this very memo. */
            size_t count = memo->count;
            lxb_dom_node_t *snapshot[LAYOUT_BIDI_RETAINED_ANCESTORS];
            size_t bytes = count * sizeof(*snapshot);
            if (bytes != 0) {
                memcpy(snapshot, memo->ancestors, bytes);
                context->bidi_rtl_ancestors = budget_malloc(budget, bytes);
                if (context->bidi_rtl_ancestors == NULL) return;
                memcpy(context->bidi_rtl_ancestors, snapshot, bytes);
            }
            context->bidi_rtl_ancestor_count = count;
            context->bidi_direction_change_possible = false;
            context->bidi_prepared = true;
            return;
        }
        (void) layout_bidi_forget_absence(reuse);
    }
    /* Only build a new proof ahead of the reader. At an unprepared edge
       take the original path without paying its extra key checks. */
    prove = prove && reuse->extending;
    size_t candidates[8];
    size_t candidate_count = 0;
    bool change_possible = false;
    if (sheet != NULL
        /* Rules that need [dir=rtl] are left out of the candidates; the
           walk below treats any dir="rtl" element as a possible change
           itself, so a document that has one loses nothing. */
        && !stylesheet_direction_change_rules(
               sheet, true, candidates,
               sizeof(candidates) / sizeof(candidates[0]),
               &candidate_count)) return;
    uint32_t required[8];
    for (size_t i = 0; prove && i < candidate_count; i++) {
        const StyleRule *rule = &sheet->rules[candidates[i]];
        const char *s = rule->selector;
        prove = rule->selector_length != 0 && (s[0] == '.' || s[0] == '#')
            && memchr(s, ',', rule->selector_length) == NULL
            && memchr(s, '\\', rule->selector_length) == NULL
            && (required[i] = style_selector_compound_key_at(
                    s, rule->selector_length, 0)) != 0;
    }
    lxb_dom_node_t **ancestors = budget_malloc(
        budget, LAYOUT_BIDI_RTL_ANCESTOR_LIMIT * sizeof(*ancestors));
    if (ancestors == NULL) return;
    size_t count = 0;
    lxb_dom_node_t *root = context->document->html == NULL ? NULL
        : lxb_dom_interface_node(context->document->html);
    lxb_dom_node_t *node = root;
    size_t visited = 0;
    while (node != NULL) {
        /* This walk covers the whole document before any flow, 0.1 s on
           the PSP for a long article; keep input and cancel alive. */
        if ((++visited & 63u) == 0 && !layout_cooperate_timed(context)) {
            budget_free(budget, ancestors);
            return;
        }
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            if (context->document_bidi_text_present) {
                size_t length = 0;
                const char *text = layout_text_data(node, &length);
                if (text != NULL && bidi_text_has_rtl(text, length)) {
                    for (lxb_dom_node_t *up = node->parent; up != NULL;
                         up = up->parent) {
                        if (bidi_ancestor_listed(ancestors, count, up)) break;
                        if (count == LAYOUT_BIDI_RTL_ANCESTOR_LIMIT) {
                            budget_free(budget, ancestors);
                            return;
                        }
                        ancestors[count++] = up;
                    }
                }
            }
        } else if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
                   && !change_possible) {
            if (prove && style_element_carries_any_key_unsorted(
                    node, required, candidate_count)) prove = false;
            lxb_dom_element_t *element = lxb_dom_interface_element(node);
            if (element->first_attr != NULL) {
                for (lxb_dom_attr_t *attr = element->first_attr;
                     attr != NULL && !change_possible; attr = attr->next) {
                    if (attr->node.local_name == LXB_DOM_ATTR_STYLE) {
                        size_t val_len = 0;
                        const lxb_char_t *val =
                            lxb_dom_attr_value(attr, &val_len);
                        if (val != NULL && val_len != 0
                            && style_declarations_may_change_direction(
                                   (const char *) val, val_len)) {
                            change_possible = true;
                        }
                    } else if (attr->node.local_name == LXB_DOM_ATTR_DIR) {
                        size_t val_len = 0;
                        const lxb_char_t *val =
                            lxb_dom_attr_value(attr, &val_len);
                        if (val != NULL && val_len == 3u
                            && strncasecmp((const char *) val, "rtl", 3u)
                                   == 0) {
                            change_possible = true;
                        }
                    }
                }
            }
            if (!change_possible && candidate_count != 0
                && stylesheet_rule_indices_match_node(
                       sheet, candidates, candidate_count, node)) {
                change_possible = true;
            }
        }
        /* Script, style and template text never renders: front pages
           carry megabytes of it, and scanning it for RTL code points
           cost more than the layout it was preparing. */
        bool raw_text = node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (node->local_name == LXB_TAG_SCRIPT
                || node->local_name == LXB_TAG_STYLE
                || node->local_name == LXB_TAG_TEMPLATE);
        if (node->first_child != NULL && !raw_text) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != root && node->next == NULL)
            node = node->parent;
        if (node == NULL || node == root) break;
        node = node->next;
    }
    qsort(ancestors, count, sizeof(*ancestors), bidi_compare_nodes);
#ifndef TILEFINCH_NO_TRACE
    context->layout->performance.bidi_prepare_nodes += (uint32_t) visited;
#endif
    if (prove && !change_possible && count <= LAYOUT_BIDI_RETAINED_ANCESTORS
        && content == doc->content_generation && host == document_style_generation()
        && build == sheet->build_generation) {
        size_t bytes = sizeof(*memo) + count * sizeof(*ancestors);
        if (!budget_pressure_required(budget, bytes,
                LAYOUT_REUSE_STYLE_WORKING_BYTES + LAYOUT_REUSE_STYLE_RESERVE_BYTES))
            memo = budget_malloc(budget, bytes);
        else memo = NULL;
        if (memo != NULL) {
            if (reuse->style_pressure_trimmed || reuse->bidi_absence != NULL) {
                budget_free(budget, memo);
            } else {
                *memo = (LayoutBidiAbsence) { doc->html, content, host, build, count };
                memcpy(memo->ancestors, ancestors, count * sizeof(*ancestors));
                reuse->bidi_absence = memo;
                reuse->stats.retained_bytes += bytes;
            }
        }
    }
    context->bidi_rtl_ancestors = ancestors;
    context->bidi_rtl_ancestor_count = count;
    context->bidi_direction_change_possible = change_possible;
    context->bidi_prepared = true;
}

void layout_bidi_release(LayoutContext *context, Budget *budget)
{
    if (context == NULL) return;
    budget_free(budget, context->bidi_rtl_ancestors);
    context->bidi_rtl_ancestors = NULL;
    context->bidi_rtl_ancestor_count = 0;
    context->bidi_prepared = false;
}

static bool bidi_node_contains_rtl_text(const LayoutContext *context,
                                        lxb_dom_node_t *node)
{
    return context->bidi_rtl_ancestor_count != 0
        && bsearch(&node, context->bidi_rtl_ancestors,
                   context->bidi_rtl_ancestor_count,
                   sizeof(*context->bidi_rtl_ancestors),
                   bidi_compare_nodes) != NULL;
}

/* `dir=auto` gives an element one direction, which its style holds; each
   paragraph of a preformatted one and the text of a field take their own. */
static TextBidiBase bidi_paragraph_base(lxb_dom_node_t *node,
                                        const ComputedStyle *style)
{
    bool rtl = computed_style_direction_rtl(style);
    size_t dir_length = 0;
    const char *dir = document_attribute(node, "dir", &dir_length);
    bool dir_auto = dir != NULL && dir_length == 4u
        && strncasecmp(dir, "auto", 4u) == 0
        && (document_node_is_tag(node, LXB_TAG_INPUT)
            || document_node_is_tag(node, LXB_TAG_TEXTAREA)
            || document_node_is_tag(node, LXB_TAG_PRE));
    if (dir_auto || style->unicode_bidi == STYLE_UNICODE_BIDI_PLAINTEXT)
        return rtl ? TEXT_BIDI_BASE_AUTO_RTL : TEXT_BIDI_BASE_AUTO_LTR;
    return rtl ? TEXT_BIDI_BASE_RTL : TEXT_BIDI_BASE_LTR;
}

/* Charges the bidi timer for one flow, less the style resolution its
   scans performed. */
static void bidi_charge_us(LayoutContext *context, uint64_t started_us,
                           uint64_t style_before_us)
{
    uint64_t elapsed = tilefinch_platform_monotonic_time_us() - started_us;
    uint64_t style_us = context->bidi_scan_style_us - style_before_us;
    context->layout->performance.bidi_us +=
        style_us < elapsed ? elapsed - style_us : 0;
}

LayoutBidiFlow *layout_bidi_flow_create(LayoutContext *context,
                                         lxb_dom_node_t *node,
                                         const ComputedStyle *style,
                                         const char *text, size_t length,
                                         bool *attempted)
{
    if (attempted != NULL) *attempted = false;
    if (context == NULL || context->layout == NULL || node == NULL
        || style == NULL) return NULL;
    bool authored_bidi = style->unicode_bidi != STYLE_UNICODE_BIDI_NORMAL
                         || computed_style_direction_rtl(style);
    bool possible_bidi = context->document_bidi_text_present
        || context->document_bidi_markup_present
        || (context->sheet != NULL
            && context->sheet->has_bidi_declarations);
    if (!authored_bidi && !possible_bidi)
        return NULL;
    if (!authored_bidi && text != NULL
        && !text_bidi_maybe_needed(text, length)) return NULL;
    if (!authored_bidi && text == NULL && context->bidi_prepared
        && !context->bidi_direction_change_possible
        && !bidi_node_contains_rtl_text(context, node))
        return NULL;
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    uint64_t style_before_us = context->bidi_scan_style_us;
    size_t budget_before = context->layout->budget->current;
    size_t nodes = 0, bytes = 0;
    bool limited = false;
    if (!authored_bidi && text == NULL)
        context->layout->performance.bidi_subtree_scans++;
    if (!authored_bidi && text == NULL
        && !bidi_scan_inline_subtree(
               context, node, style, true, 0, &nodes, &bytes, &limited)) {
        if (limited) {
            if (attempted != NULL) *attempted = true;
            context->layout->performance.bidi_limit_degradations++;
        }
        bidi_charge_us(context, started_us, style_before_us);
        return NULL;
    }
    if (attempted != NULL) *attempted = true;
    LayoutBidiFlow *flow = budget_calloc(
        context->layout->budget, 1, sizeof(*flow));
    if (flow == NULL) {
        context->layout->performance.bidi_line_fallbacks++;
        bidi_charge_us(context, started_us, style_before_us);
        return NULL;
    }
    flow->budget = context->layout->budget;
    flow->context = context;
    TextBidiBase base = bidi_paragraph_base(node, style);
    flow->own_directions = base == TEXT_BIDI_BASE_AUTO_LTR
        || base == TEXT_BIDI_BASE_AUTO_RTL;
    flow->align = style->text_align;
    bool gathered = text != NULL
        ? bidi_append_text(flow, text, length, style)
        : bidi_flatten(flow, node, style, true, 0);
    if (!gathered || flow->truncated
        || flow->byte_count == 0) {
        if (flow->truncated)
            context->layout->performance.bidi_limit_degradations++;
        layout_bidi_flow_destroy(flow);
        bidi_charge_us(context, started_us, style_before_us);
        return NULL;
    }
    TextBidiStatus status = TEXT_BIDI_MALFORMED;
    flow->paragraph = text_bidi_paragraph_create(
        flow->budget, flow->text, flow->byte_count, base, &status);
    if (flow->paragraph == NULL) {
        layout_bidi_flow_destroy(flow);
        if (status == TEXT_BIDI_LIMIT_EXCEEDED)
            context->layout->performance.bidi_limit_degradations++;
        else
            context->layout->performance.bidi_line_fallbacks++;
        bidi_charge_us(context, started_us, style_before_us);
        return NULL;
    }
    for (size_t i = 0; i < flow->atomic_count; i++) {
        size_t unit = bidi_unit_at_byte(
            flow, flow->atomics[i].paragraph_byte_start);
        if (unit >= text_bidi_paragraph_count(flow->paragraph)
            || unit > UINT16_MAX) {
            layout_bidi_flow_destroy(flow);
            context->layout->performance.bidi_line_fallbacks++;
            bidi_charge_us(context, started_us, style_before_us);
            return NULL;
        }
        flow->atomics[i].unit = (uint16_t) unit;
    }
    context->layout->performance.bidi_paragraphs++;
    size_t transient = context->layout->budget->current - budget_before;
    if (transient
        > context->layout->performance.bidi_peak_transient_bytes) {
        context->layout->performance.bidi_peak_transient_bytes = transient;
    }
    bidi_charge_us(context, started_us, style_before_us);
    return flow;
}

void layout_bidi_flow_destroy(LayoutBidiFlow *flow)
{
    if (flow == NULL) return;
    text_bidi_paragraph_destroy(flow->paragraph);
    budget_free(flow->budget, flow->text);
    budget_free(flow->budget, flow->spans);
    budget_free(flow->budget, flow->commands);
    budget_free(flow->budget, flow->atomics);
    budget_free(flow->budget, flow->visual_order);
    budget_free(flow->budget, flow->visual_glyphs);
    budget_free(flow->budget, flow->fragments);
    budget_free(flow->budget, flow);
}

/* First retained entry whose command is at or after `command_index`. The
   entries stay sorted by command (bidi_command_insert), so the bulk moves
   below touch only the commands they move, not the whole document's. */
static size_t bidi_command_lower_bound(const LayoutDocument *layout,
                                       size_t command_index)
{
    size_t low = 0, high = layout->bidi_command_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        if (layout->bidi_commands[middle].command_index < command_index)
            low = middle + 1u;
        else high = middle;
    }
    return low;
}

void layout_bidi_insert_commands(LayoutContext *context, size_t index,
                                 size_t count)
{
    LayoutDocument *layout = context->layout;
    /* Decoration insertion moves both resolved glyph maps and the command
       references of containing paragraphs whose line has not flushed yet.
       Admission in layout_insert_commands bounds every adjusted index. */
    for (size_t i = bidi_command_lower_bound(layout, index);
         i < layout->bidi_command_count; i++) {
        layout->bidi_commands[i].command_index += count;
    }
    if (!context->document_bidi_text_present
        && !context->document_bidi_markup_present
        && (context->sheet == NULL || !context->sheet->has_bidi_declarations))
        return;
    for (size_t page = 0; page < LAYOUT_BLOCK_SCRATCH_PAGE_COUNT; page++) {
        LayoutBlockScratch *scratch = context->block_scratch_pages[page];
        if (scratch == NULL) continue;
        for (size_t slot = 0; slot < LAYOUT_BLOCK_SCRATCH_PAGE_DEPTH; slot++) {
            LayoutBidiFlow *flow = scratch[slot].bidi_flow;
            if (flow == NULL) continue;
            for (size_t i = 0; i < flow->command_count; i++) {
                LayoutBidiFlowCommand *command = &flow->commands[i];
                if (command->command_index >= index)
                    command->command_index += count;
            }
            for (size_t i = 0; i < flow->atomic_count; i++) {
                LayoutBidiAtomic *atomic = &flow->atomics[i];
                if (!atomic->laid_out) continue;
                if (index <= atomic->command_start) atomic->command_start += count;
                if (index < atomic->command_end) atomic->command_end += count;
            }
        }
    }
}

static size_t bidi_unit_at_byte(const LayoutBidiFlow *flow, size_t byte)
{
    const TextBidiUnit *units = text_bidi_paragraph_units(flow->paragraph);
    size_t low = 0, high = text_bidi_paragraph_count(flow->paragraph);
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        if (units[middle].byte_offset < byte) low = middle + 1u;
        else high = middle;
    }
    return low;
}

/* The span that holds a run of source text, found from the one noted last.
   Generated text matches its next piece not laid out yet when `noting`. */
static LayoutBidiSourceSpan *bidi_span_for(LayoutBidiFlow *flow,
                                           const char *text, size_t length,
                                           bool noting)
{
    uintptr_t wanted = (uintptr_t) text;
    for (size_t i = 0; i < flow->span_count; i++) {
        size_t at = flow->span_hint + i;
        if (at >= flow->span_count) at -= flow->span_count;
        LayoutBidiSourceSpan *span = &flow->spans[at];
        uintptr_t start = (uintptr_t) span->source;
        if (wanted < start || wanted - start > span->source_length
            || length > span->source_length - (wanted - start)) continue;
        if (noting) {
            if (span->generated && wanted - start < span->noted) continue;
            span->noted = (uint32_t) (wanted - start + length);
            flow->span_hint = at;
        }
        return span;
    }
    return NULL;
}

static bool bidi_source_unit_range(
    LayoutBidiFlow *flow, const char *text, size_t length, bool noting,
    size_t *unit_start, size_t *unit_end, size_t *paragraph_byte_start)
{
    if (text == NULL) return false;
    const LayoutBidiSourceSpan *span = bidi_span_for(
        flow, text, length, noting);
    if (span == NULL) return false;
    size_t byte = span->paragraph_byte_start
        + ((uintptr_t) text - (uintptr_t) span->source);
    *unit_start = bidi_unit_at_byte(flow, byte);
    *unit_end = bidi_unit_at_byte(flow, byte + length);
    *paragraph_byte_start = byte;
    return *unit_end >= *unit_start;
}

unsigned layout_text_case_beyond_ascii(unsigned codepoint, bool upper)
{
    /* Capitals a fixed distance before their small letters. */
    static const struct { uint16_t first, last, distance; } shifted[] = {
        {0x00c0, 0x00d6, 32}, {0x00d8, 0x00de, 32}, {0x0386, 0x0386, 38},
        {0x0388, 0x038a, 37}, {0x038c, 0x038c, 64}, {0x038e, 0x038f, 63},
        {0x0391, 0x03a1, 32}, {0x03a3, 0x03ab, 32}, {0x0400, 0x040f, 80},
        {0x0410, 0x042f, 32}
    };
    /* A capital, then its small letter, all the way. */
    static const struct { uint16_t first, last; } paired[] = {
        {0x0100, 0x012f}, {0x0132, 0x0137}, {0x0139, 0x0148},
        {0x014a, 0x0177}, {0x0179, 0x017e}, {0x01a0, 0x01a5},
        {0x01af, 0x01b0}, {0x01cd, 0x01dc}, {0x01de, 0x01ef},
        {0x01f8, 0x021f}, {0x0222, 0x0233}, {0x0460, 0x0481},
        {0x048a, 0x04bf}, {0x04c1, 0x04ce}, {0x04d0, 0x052f},
        {0x1e00, 0x1e95}, {0x1ea0, 0x1eff}
    };
    if (codepoint > 0x1effu) return codepoint;
    for (size_t i = 0; i < sizeof(shifted) / sizeof(shifted[0]); i++) {
        unsigned distance = shifted[i].distance;
        unsigned capital = upper ? codepoint - distance : codepoint;
        if (capital >= shifted[i].first && capital <= shifted[i].last)
            return upper ? capital : codepoint + distance;
    }
    if (codepoint == 0x00ffu && upper) return 0x0178u;
    if (codepoint == 0x0178u && !upper) return 0x00ffu;
    if (codepoint == 0x03c2u && upper) return 0x03a3u;
    for (size_t i = 0; i < sizeof(paired) / sizeof(paired[0]); i++) {
        if (codepoint < paired[i].first || codepoint > paired[i].last)
            continue;
        bool small = ((codepoint - paired[i].first) & 1u) != 0;
        return small == upper ? upper ? codepoint - 1u : codepoint + 1u
                              : codepoint;
    }
    return codepoint;
}

void layout_text_case_in_place(char *text, size_t length,
                               TextTransformMode mode, bool first)
{
    for (size_t at = 0; at < length; first = false) {
        unsigned codepoint = (unsigned char) text[at];
        size_t used = codepoint < 0x80u ? 1u
            : font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0) return;
        unsigned mapped = layout_text_case(codepoint, mode, first);
        char encoded[4];
        if (mapped != codepoint && bidi_encode(mapped, encoded) == used)
            memcpy(text + at, encoded, used);
        at += used;
    }
}

static int bidi_shaped_unit_advance(
    const FontFace *face, FontFamily metric_family,
    const TextBidiUnit *unit, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, TextTransformMode transform,
    bool first, bool kerning, bool *exact)
{
    uint32_t codepoint = layout_text_case(
        unit->shaped_codepoint, transform, first);
    if (font_codepoint_default_ignorable(codepoint)) return 0;
    char encoded[4];
    size_t length = bidi_encode(codepoint, encoded);
    if (length == 0) return 0;
    int advance = font_text_width_for_family_at_size_fixed_mode(
        face, metric_family, encoded, length, font_size_fixed,
        synthetic_bold, metric_bold, kerning);
    if (advance <= 0 && codepoint != unit->codepoint) {
        length = bidi_encode(unit->codepoint, encoded);
        advance = length == 0 ? 0
            : font_text_width_for_family_at_size_fixed_mode(
                  face, metric_family, encoded, length, font_size_fixed,
                  synthetic_bold, metric_bold, kerning);
    }
    /* A negative advance is the face refusing the size or variation. */
    if (advance < 0 && exact != NULL) *exact = false;
    return advance < 0 ? 0 : advance;
}

/* The width of units [first, last), summed from the forms the shaper chose;
   false when none of them changed form, so the ordinary whole-run path (its
   kerning and optional sequences) still measures Hebrew, Latin and
   unchanged Arabic text. `exact` (optional) turns false when a face could
   not measure a form. */
static bool bidi_shaped_units_width(
    const TextBidiUnit *units, size_t first, size_t last,
    size_t paragraph_byte, const FontFace *face, FontFamily metric_family,
    int font_size_fixed, bool synthetic_bold, bool metric_bold,
    int letter_spacing, TextTransformMode transform, bool kerning,
    int *width_fixed, bool *exact)
{
    bool shaped = false;
    for (size_t i = first; i < last; i++) {
        if (units[i].shaped_codepoint != units[i].codepoint) {
            shaped = true;
            break;
        }
    }
    if (!shaped) return false;
    int width = 0;
    bool visible = false;
    for (size_t i = first; i < last; i++) {
        uint32_t codepoint = units[i].shaped_codepoint;
        bool ignored = font_codepoint_default_ignorable(codepoint);
        int advance = bidi_shaped_unit_advance(
            face, metric_family, &units[i], font_size_fixed,
            synthetic_bold, metric_bold, transform,
            units[i].byte_offset == paragraph_byte, kerning, exact);
        if (visible && !ignored) {
            advance = layout_fixed_add(
                advance, letter_spacing);
        }
        width = layout_fixed_add(width, advance);
        if (!ignored) visible = true;
    }
    /* An unattached optional Arabic pack can leave every contextual form
       without a metric. Let the ordinary logical-codepoint fallback retain
       its established .notdef advances until that pack is available. */
    if (width <= 0) return false;
    *width_fixed = width;
    return true;
}

bool layout_bidi_measure_shaped_text(
    LineState *line, const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int letter_spacing,
    TextTransformMode transform, bool kerning, int *width_fixed)
{
    if (line == NULL || line->bidi_flow == NULL || width_fixed == NULL)
        return false;
    LayoutBidiFlow *flow = line->bidi_flow;
    size_t first = 0, last = 0, paragraph_byte = 0;
    if (!bidi_source_unit_range(
            flow, text, length, false, &first, &last, &paragraph_byte))
        return false;
    return bidi_shaped_units_width(
        text_bidi_paragraph_units(flow->paragraph), first, last,
        paragraph_byte, face, metric_family, font_size_fixed,
        synthetic_bold, metric_bold, letter_spacing, transform, kerning,
        width_fixed, NULL);
}

/* Arabic, Arabic Supplement and Extended-A/B: the blocks whose letters join.
   Hebrew and directional controls reorder but never change form. */
static bool bidi_text_may_join(const char *text, size_t length)
{
    const unsigned char *bytes = (const unsigned char *) text;
    for (size_t at = 0; at < length; at++) {
        unsigned char lead = bytes[at];
        if ((lead >= 0xd8u && lead <= 0xddu)
            || (lead == 0xe0u && at + 1u < length
                && bytes[at + 1u] >= 0xa1u && bytes[at + 1u] <= 0xa3u))
            return true;
    }
    return false;
}

/* Whether text_bidi_paragraph_create can analyse the whole node: valid
   UTF-8 within the byte and codepoint limits. */
static bool bidi_text_fits_analysis(const char *text, size_t length)
{
    if (length == 0 || length > TEXT_BIDI_PARAGRAPH_BYTE_LIMIT) return false;
    size_t count = 0;
    for (size_t at = 0; at < length;) {
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0) return false;
        if (++count > TEXT_BIDI_CODEPOINT_LIMIT) return false;
        at += used;
    }
    return true;
}

/* Codepoints whose unit can sit in a word shaped apart from its node:
   neither mirrored nor a boundary neutral or explicit control. Printable
   ASCII other than the brackets, no-break space, and the Arabic blocks
   and presentation forms other than the letter mark (U+061C) and the
   ornate parentheses. */
static bool bidi_codepoint_context_free(unsigned codepoint)
{
    if (codepoint >= 0x21u && codepoint <= 0x7eu)
        return codepoint != '(' && codepoint != ')' && codepoint != '<'
            && codepoint != '>' && codepoint != '[' && codepoint != ']'
            && codepoint != '{' && codepoint != '}';
    return codepoint == 0xa0u
        || (codepoint >= 0x0600u && codepoint <= 0x077fu
            && codepoint != 0x061cu)
        || (codepoint >= 0x0870u && codepoint <= 0x08ffu)
        || (codepoint >= 0xfb50u && codepoint <= 0xfdffu
            && codepoint != 0xfd3eu && codepoint != 0xfd3fu)
        || (codepoint >= 0xfe70u && codepoint <= 0xfefcu);
}

/* Whether the forms of [start, end) do not depend on the rest of the node,
   so its shaped width can be retained by its bytes alone. It must be a
   whole word, bounded by white space or the node's ends: white space
   neither joins nor is transparent, so joining stops there. Inside it,
   only levels can carry context in, and only where two units must share
   one to join. Every joining letter in these blocks is strong
   right-to-left, so the word's letters share a level wherever it stands,
   and a neighbour on another level (a digit, a Latin letter, punctuation)
   would not have joined anyway. A mirrored bracket takes its form from
   its level, and a joiner (U+200C, U+200D) or other boundary neutral can
   take its level from the text before the word, so a word holding one is
   shaped in place. */
static bool bidi_word_shapes_alone(const char *text, size_t length,
                                   size_t start, size_t end)
{
    if ((start != 0 && !isspace((unsigned char) text[start - 1u]))
        || (end != length && !isspace((unsigned char) text[end])))
        return false;
    for (size_t at = start; at < end;) {
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, end - at, &codepoint);
        if (used == 0 || !bidi_codepoint_context_free(codepoint))
            return false;
        at += used;
    }
    return true;
}

/* Whether no unit of the word can change form: ASCII without a mirrored
   bracket. Such a word neither joins nor mirrors, wherever it stands. */
static bool bidi_word_keeps_form(const char *text, size_t length)
{
    for (size_t at = 0; at < length; at++) {
        unsigned char byte = (unsigned char) text[at];
        if (byte >= 0x80u || byte == '(' || byte == ')' || byte == '<'
            || byte == '>' || byte == '[' || byte == ']' || byte == '{'
            || byte == '}') return false;
    }
    return true;
}

void layout_bidi_intrinsic_shaping_begin(
    LayoutBidiIntrinsicShaping *shaping, LayoutContext *context,
    const char *text, size_t length)
{
    *shaping = (LayoutBidiIntrinsicShaping) {
        .context = context, .text = text, .length = length
    };
    shaping->joins = context != NULL && context->layout != NULL
        && text != NULL && bidi_text_may_join(text, length)
        && bidi_text_fits_analysis(text, length);
    if (shaping->joins)
        shaping->generation = font_optional_glyph_generation();
}

void layout_bidi_intrinsic_shaping_end(LayoutBidiIntrinsicShaping *shaping)
{
    if (shaping == NULL) return;
    text_bidi_paragraph_destroy(shaping->paragraph);
    shaping->paragraph = NULL;
}

/* Words shaped on their own; a longer one is found in its node's paragraph. */
#define BIDI_INTRINSIC_WORD_UNITS 32u

bool layout_bidi_intrinsic_shaped_width(
    LayoutBidiIntrinsicShaping *shaping, size_t byte_start, size_t byte_end,
    const FontFace *face, FontFamily metric_family, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int letter_spacing,
    TextTransformMode transform, bool kerning, int *width_fixed)
{
    if (shaping == NULL || !shaping->joins || width_fixed == NULL
        || byte_end <= byte_start || byte_end > shaping->length)
        return false;
    LayoutReuseCache *cache = shaping->context->reuse;
    const char *word = shaping->text + byte_start;
    size_t word_length = byte_end - byte_start;
    if (bidi_word_keeps_form(word, word_length)) return false;
    bool alone = bidi_word_shapes_alone(
        shaping->text, shaping->length, byte_start, byte_end);
    bool retained = alone && cache != NULL
        && word_length <= LAYOUT_TEXT_MEASURE_BYTES;
    int width = 0;
    if (retained && layout_text_measure_find_shaped(
            cache, face, metric_family, word, word_length, font_size_fixed,
            synthetic_bold, metric_bold, letter_spacing, transform, kerning,
            &width)) {
        if (width < 0) return false;
        *width_fixed = width;
        return true;
    }
    bool exact = true;
    bool shaped;
    TextBidiUnit run[BIDI_INTRINSIC_WORD_UNITS];
    size_t run_count = alone ? text_bidi_shape_level_run(
        word, word_length, run, BIDI_INTRINSIC_WORD_UNITS) : 0;
    if (run_count != 0) {
        /* The word's own forms are its forms in the node. */
        shaped = bidi_shaped_units_width(
            run, 0, run_count, 0, face, metric_family, font_size_fixed,
            synthetic_bold, metric_bold, letter_spacing, transform, kerning,
            &width, &exact);
    } else {
        if (!shaping->analysed) {
            shaping->analysed = true;
            TextBidiStatus status;
            /* Joining does not depend on direction, so the base is
               immaterial. */
            shaping->paragraph = text_bidi_paragraph_create(
                shaping->context->layout->budget, shaping->text,
                shaping->length, TEXT_BIDI_BASE_AUTO_LTR, &status);
        }
        if (shaping->paragraph == NULL) return false;
        const TextBidiUnit *units =
            text_bidi_paragraph_units(shaping->paragraph);
        size_t count = text_bidi_paragraph_count(shaping->paragraph);
        size_t low = 0, high = count;
        while (low < high) {
            size_t middle = low + (high - low) / 2u;
            if (units[middle].byte_offset < byte_start) low = middle + 1u;
            else high = middle;
        }
        size_t last = low;
        while (last < count && units[last].byte_offset < byte_end) last++;
        shaped = bidi_shaped_units_width(
            units, low, last, byte_start, face, metric_family,
            font_size_fixed, synthetic_bold, metric_bold, letter_spacing,
            transform, kerning, &width, &exact);
    }
    if (retained && exact) {
        layout_text_measure_store_shaped(
            cache, face, metric_family, word, word_length, font_size_fixed,
            synthetic_bold, metric_bold, letter_spacing, transform, kerning,
            shaped ? width : -1, shaping->generation);
    }
    if (shaped) *width_fixed = width;
    return shaped;
}

bool layout_bidi_fitting_shaped_prefix(
    LineState *line, const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int font_size_fixed,
    bool synthetic_bold, bool metric_bold, int letter_spacing,
    TextTransformMode transform, bool kerning, int available_fixed,
    size_t *prefix)
{
    if (line == NULL || line->bidi_flow == NULL || prefix == NULL)
        return false;
    LayoutBidiFlow *flow = line->bidi_flow;
    size_t first = 0, last = 0, paragraph_byte = 0;
    if (!bidi_source_unit_range(
            flow, text, length, false, &first, &last, &paragraph_byte))
        return false;
    const TextBidiUnit *units = text_bidi_paragraph_units(flow->paragraph);
    bool shaped = false;
    for (size_t i = first; i < last; i++) {
        if (units[i].shaped_codepoint != units[i].codepoint) {
            shaped = true;
            break;
        }
    }
    if (!shaped) return false;
    int width = 0;
    bool visible = false;
    size_t used = 0;
    for (size_t i = first; i < last; i++) {
        uint32_t codepoint = units[i].shaped_codepoint;
        bool ignored = font_codepoint_default_ignorable(codepoint);
        int advance = bidi_shaped_unit_advance(
            face, metric_family, &units[i], font_size_fixed,
            synthetic_bold, metric_bold, transform,
            units[i].byte_offset == paragraph_byte, kerning, NULL);
        if (visible && !ignored) {
            advance = layout_fixed_add(
                advance, letter_spacing);
        }
        int next = layout_fixed_add(width, advance);
        size_t relative_end = (size_t) units[i].byte_offset
            + units[i].byte_length - paragraph_byte;
        if (used != 0 && next > available_fixed) break;
        width = next;
        used = relative_end > length ? length : relative_end;
        if (!ignored) visible = true;
        if (width > available_fixed) break;
    }
    if (width <= 0) return false;
    *prefix = used == 0 ? (length == 0 ? 0 : 1) : used;
    return true;
}

void layout_bidi_note_text_command(LineState *line, size_t command_index,
                                   const char *text, size_t length,
                                   int logical_advance_fixed,
                                   int space_advance_fixed)
{
    if (line == NULL || line->bidi_flow == NULL || text == NULL
        || length == 0 || command_index > UINT32_MAX) return;
    LayoutBidiFlow *flow = line->bidi_flow;
    size_t first = 0, last = 0, paragraph_byte = 0;
    if (!bidi_source_unit_range(
            flow, text, length, true, &first, &last, &paragraph_byte)) return;
    /* A line taken back lays its text out again: its commands are gone. */
    while (flow->command_count != 0
           && flow->commands[flow->command_count - 1u].command_index
                  >= command_index) flow->command_count--;
    LayoutBidiFlowCommand *commands = bidi_grown(
        flow->budget, flow->commands, &flow->command_capacity,
        flow->command_count + 1u, sizeof(*commands), LAYOUT_BIDI_FLOW_LIMIT);
    if (commands == NULL) return;
    flow->commands = commands;
    commands[flow->command_count++] = (LayoutBidiFlowCommand) {
        .command_index = (uint32_t) command_index,
        .logical_advance_fixed = logical_advance_fixed,
        .space_advance_fixed = space_advance_fixed,
        .unit_start = (uint16_t) first,
        .unit_count = (uint16_t) (last - first)
    };
}

void layout_bidi_note_atomic(LineState *line, lxb_dom_node_t *node,
                             PseudoElement pseudo,
                             size_t command_start, size_t link_start,
                             size_t control_start, size_t node_box_start,
                             size_t previous_line_command_start,
                             int previous_cursor_fixed)
{
    if (line == NULL || line->bidi_flow == NULL || line->layout == NULL
        || node == NULL) return;
    /* Generated text broken across lines cannot move as one piece. */
    if (pseudo != PSEUDO_NONE && command_start < line->command_start) return;
    LayoutBidiFlow *flow = line->bidi_flow;
    while (flow->atomic_hint < flow->atomic_count
           && flow->atomics[flow->atomic_hint].laid_out) flow->atomic_hint++;
    for (size_t i = flow->atomic_hint; i < flow->atomic_count; i++) {
        LayoutBidiAtomic *atomic = &flow->atomics[i];
        if (atomic->node != node || atomic->pseudo != pseudo
            || atomic->laid_out) continue;
        if (command_start > UINT32_MAX || line->layout->count > UINT32_MAX
            || link_start > UINT32_MAX
            || line->layout->link_count > UINT32_MAX
            || control_start > UINT32_MAX
            || line->layout->control_count > UINT32_MAX
            || node_box_start > UINT32_MAX
            || line->layout->node_box_count > UINT32_MAX) return;
        atomic->command_start = (uint32_t) command_start;
        atomic->command_end = (uint32_t) line->layout->count;
        atomic->link_start = (uint32_t) link_start;
        atomic->link_end = (uint32_t) line->layout->link_count;
        atomic->control_start = (uint32_t) control_start;
        atomic->control_end = (uint32_t) line->layout->control_count;
        atomic->node_box_start = (uint32_t) node_box_start;
        atomic->node_box_end = (uint32_t) line->layout->node_box_count;
        atomic->logical_start_fixed = previous_line_command_start
                == line->command_start
            ? previous_cursor_fixed
            : layout_fixed_from_integer(line->start_x);
        atomic->logical_end_fixed = line->x_fixed_valid
            ? line->x_fixed : layout_fixed_from_integer(line->x);
        atomic->laid_out = 1;
        return;
    }
}

static LayoutBidiAtomic *bidi_atomic_for_unit(
    LayoutBidiFlow *flow, size_t line_command_start,
    size_t line_command_end, size_t unit)
{
    /* The boxes are in unit order. */
    size_t low = 0, high = flow->atomic_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        if (flow->atomics[middle].unit < unit) low = middle + 1u;
        else high = middle;
    }
    if (low == flow->atomic_count) return NULL;
    LayoutBidiAtomic *atomic = &flow->atomics[low];
    return atomic->laid_out && atomic->unit == unit
        && ((atomic->command_start < line_command_end
             && atomic->command_end > line_command_start)
            || (atomic->command_start == atomic->command_end
                && atomic->command_start >= line_command_start
                && atomic->command_start <= line_command_end))
        ? atomic : NULL;
}

static bool bidi_atomic_bounds(const LayoutDocument *layout,
                               const LayoutBidiAtomic *atomic,
                               int *left, int *right)
{
    int minimum = INT_MAX, maximum = INT_MIN;
#define BIDI_INCLUDE_BOX(x_, width_) do { \
    int bx_ = (x_); \
    int64_t br_ = (int64_t) bx_ + (width_); \
    if (bx_ < minimum) minimum = bx_; \
    if (br_ > maximum && br_ <= INT_MAX) maximum = (int) br_; \
} while (0)
    for (size_t i = atomic->command_start;
         i < atomic->command_end && i < layout->count; i++)
        BIDI_INCLUDE_BOX(layout->commands[i].x, layout->commands[i].width);
    for (size_t i = atomic->link_start;
         i < atomic->link_end && i < layout->link_count; i++)
        BIDI_INCLUDE_BOX(layout->links[i].x, layout->links[i].width);
    for (size_t i = atomic->control_start;
         i < atomic->control_end && i < layout->control_count; i++)
        BIDI_INCLUDE_BOX(layout->controls[i].x, layout->controls[i].width);
    for (size_t i = atomic->node_box_start;
         i < atomic->node_box_end && i < layout->node_box_count; i++)
        BIDI_INCLUDE_BOX(layout->node_boxes[i].x, layout->node_boxes[i].width);
#undef BIDI_INCLUDE_BOX
    if (minimum == INT_MAX || maximum <= minimum) return false;
    *left = minimum;
    *right = maximum;
    return true;
}

static void bidi_translate_atomic(LayoutDocument *layout,
                                  const LayoutBidiAtomic *atomic, int dx)
{
    if (dx == 0) return;
    int delta_fixed = layout_fixed_from_integer(dx);
    layout_bidi_translate_commands(
        layout, atomic->command_start, atomic->command_end, dx);
    for (size_t i = atomic->command_start;
         i < atomic->command_end && i < layout->count; i++) {
        DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT) {
            draw_command_set_text_x_fixed(command, layout_fixed_add(
                draw_command_text_x_fixed(command),
                delta_fixed));
        } else {
            command->x = layout_add_coordinate(command->x, dx);
        }
    }
    for (size_t i = atomic->link_start;
         i < atomic->link_end && i < layout->link_count; i++)
        layout->links[i].x = layout_add_coordinate(layout->links[i].x, dx);
    for (size_t i = atomic->control_start;
         i < atomic->control_end && i < layout->control_count; i++)
        layout->controls[i].x = layout_add_coordinate(
            layout->controls[i].x, dx);
    for (size_t i = atomic->node_box_start;
         i < atomic->node_box_end && i < layout->node_box_count; i++)
        layout->node_boxes[i].x = layout_add_coordinate(
            layout->node_boxes[i].x, dx);
}

static const LayoutBidiFlowCommand *bidi_command_for_unit(
    const LayoutBidiFlow *flow, size_t line_command_start,
    size_t line_command_end, size_t unit)
{
    for (size_t i = flow->command_hint; i < flow->command_count; i++) {
        const LayoutBidiFlowCommand *command = &flow->commands[i];
        if (command->command_index < line_command_start
            || command->command_index >= line_command_end) continue;
        if (unit >= command->unit_start
            && unit - command->unit_start < command->unit_count)
            return command;
    }
    return NULL;
}

static const LayoutBidiFlowCommand *bidi_nearest_command_for_unit(
    const LayoutBidiFlow *flow, size_t line_command_start,
    size_t line_command_end, size_t line_unit_start, size_t line_unit_end,
    size_t unit)
{
    (void) line_unit_start;
    (void) line_unit_end;
    const LayoutBidiFlowCommand *best = NULL;
    size_t best_distance = SIZE_MAX;
    bool best_is_after = true;
    for (size_t i = flow->command_hint; i < flow->command_count; i++) {
        const LayoutBidiFlowCommand *candidate = &flow->commands[i];
        size_t unit_start = candidate->unit_start;
        size_t unit_count = candidate->unit_count;
        if (candidate->command_index < line_command_start
            || candidate->command_index >= line_command_end
            || unit_count == 0u
            || unit_count > SIZE_MAX - unit_start)
            continue;
        size_t end = unit_start + unit_count;
        size_t distance = 0;
        bool is_after = false;
        if (unit < candidate->unit_start) {
            distance = candidate->unit_start - unit;
            is_after = true;
        } else if (unit >= end) {
            distance = unit - (end - 1u);
        } else {
            return candidate;
        }
        /* Preserve the old expanding search's tie rule: the nearest command
           before the gap wins over an equally distant command after it. */
        if (distance < best_distance
            || (distance == best_distance && best_is_after && !is_after)) {
            best = candidate;
            best_distance = distance;
            best_is_after = is_after;
        }
    }
    return best;
}

static int bidi_glyph_advance(const LayoutDocument *layout,
                              const DrawCommand *command,
                              uint32_t codepoint, uint32_t previous,
                              const char *sequence, size_t sequence_length)
{
    DrawTextFace resolved = draw_command_text_face(layout, command);
    const FontFace *face = resolved.face;
    FontFamily family = resolved.metric_family;
    bool bold_face = resolved.bold_face;
    bool synthetic_bold = resolved.synthetic_bold;
    char encoded[4];
    size_t length = sequence == NULL
        ? bidi_encode(codepoint, encoded) : sequence_length;
    const char *source = sequence == NULL ? encoded : sequence;
    int advance = length == 0 ? 0
        : font_text_width_for_family_at_size_fixed_mode(
              face, family, source, length,
              draw_command_text_font_size_fixed(command),
              synthetic_bold, bold_face,
              !draw_command_text_kerning_none(command));
    if (advance < 0) advance = 0;
    if (previous != 0) {
        if (!draw_command_text_kerning_none(command)) {
            advance = layout_fixed_add(
                advance, font_kerning_for_family_at_size_fixed(
                    face, family, previous, codepoint,
                    draw_command_text_font_size_fixed(command), bold_face));
        }
        advance = layout_fixed_add(
            advance, draw_command_text_letter_spacing_fixed(command));
    }
    return advance;
}

/* Capacity for `needed` entries: doubling while small, then fixed steps
   like the display list, so a long page never holds two large copies. */
static size_t bidi_grown_capacity(size_t capacity, size_t needed,
                                  size_t first, size_t limit)
{
    if (capacity == 0) capacity = first;
    while (capacity < needed && capacity < limit)
        capacity += capacity < 4096u ? capacity : 4096u;
    return capacity > limit ? limit : capacity;
}

static bool bidi_reserve(LayoutDocument *layout, size_t commands,
                         size_t glyphs)
{
    if (commands > LAYOUT_BIDI_COMMAND_LIMIT - layout->bidi_command_count
        || glyphs > LAYOUT_BIDI_GLYPH_LIMIT - layout->bidi_glyph_count)
        return false;
    size_t needed_commands = layout->bidi_command_count + commands;
    if (needed_commands > layout->bidi_command_capacity) {
        size_t capacity = bidi_grown_capacity(
            layout->bidi_command_capacity, needed_commands, 16u,
            LAYOUT_BIDI_COMMAND_LIMIT);
        LayoutBidiCommand *grown = budget_realloc(
            layout->budget, layout->bidi_commands,
            capacity * sizeof(*grown));
        if (grown == NULL) return false;
        layout->bidi_commands = grown;
        layout->bidi_command_capacity = capacity;
    }
    size_t needed_glyphs = layout->bidi_glyph_count + glyphs;
    if (needed_glyphs > layout->bidi_glyph_capacity) {
        size_t capacity = bidi_grown_capacity(
            layout->bidi_glyph_capacity, needed_glyphs, 64u,
            LAYOUT_BIDI_GLYPH_LIMIT);
        LayoutBidiGlyph *grown = budget_realloc(
            layout->budget, layout->bidi_glyphs,
            capacity * sizeof(*grown));
        if (grown == NULL) return false;
        layout->bidi_glyphs = grown;
        layout->bidi_glyph_capacity = capacity;
    }
    return true;
}

/* Lookups bisect these by command. A line's entries usually arrive in order,
   but one inside an atomic box or a control arrives before the line around it
   flushes its lower commands. */
static void bidi_command_insert(LayoutDocument *layout,
                                LayoutBidiCommand value)
{
    size_t at = layout->bidi_command_count;
    while (at > 0
           && layout->bidi_commands[at - 1u].command_index
              > value.command_index) at--;
    memmove(layout->bidi_commands + at + 1u, layout->bidi_commands + at,
            (layout->bidi_command_count - at)
                * sizeof(*layout->bidi_commands));
    layout->bidi_commands[at] = value;
    layout->bidi_command_count++;
}

/* A blank the line shows as room between commands, not as a command. */
static bool bidi_blank(uint32_t codepoint)
{
    return codepoint == ' ' || codepoint == 0x00a0u || codepoint == '\t';
}

/* A blank's share of that room; a tab's is an estimate. */
static int bidi_blank_weight(const LayoutBidiFlowCommand *map,
                             uint32_t codepoint)
{
    int weight = map->space_advance_fixed > 0 ? map->space_advance_fixed : 1;
    return codepoint == '\t' ? 4 * weight : weight;
}

/* Whether the space `unit` between commands has a width: the ones after the
   first of a run, even from other elements, collapse into it. */
static bool bidi_gap_takes_room(const LayoutBidiFlow *flow,
                                size_t line_command_start,
                                size_t line_command_end, size_t unit_start,
                                size_t unit)
{
    const TextBidiUnit *units = text_bidi_paragraph_units(flow->paragraph);
    if (bidi_command_for_unit(flow, line_command_start, line_command_end,
                              unit) != NULL) return false;
    while (unit-- > unit_start) {
        uint32_t codepoint = units[unit].codepoint;
        if (font_codepoint_default_ignorable(codepoint)) continue;
        return codepoint != ' '
            || bidi_command_for_unit(flow, line_command_start,
                                     line_command_end, unit) != NULL;
    }
    return true;
}

bool layout_bidi_resolve_line(LineState *line)
{
    if (line == NULL || line->bidi_flow == NULL || line->layout == NULL
        || line->command_start >= line->layout->count) return false;
    LayoutBidiFlow *flow = line->bidi_flow;
    size_t line_end = line->layout->count;
    size_t unit_start = SIZE_MAX, unit_end = 0, mapped_commands = 0;
    if (flow->command_hint > flow->command_count) flow->command_hint = 0;
    while (flow->command_hint < flow->command_count
           && flow->commands[flow->command_hint].command_index
                  < line->command_start) flow->command_hint++;
    for (size_t i = flow->command_hint; i < flow->command_count; i++) {
        const LayoutBidiFlowCommand *map = &flow->commands[i];
        if (map->command_index < line->command_start
            || map->command_index >= line_end || map->unit_count == 0) continue;
        if (map->unit_start < unit_start) unit_start = map->unit_start;
        size_t end = (size_t) map->unit_start + map->unit_count;
        if (end > unit_end) unit_end = end;
        mapped_commands++;
    }
    for (size_t i = 0; i < flow->atomic_count; i++) {
        const LayoutBidiAtomic *atomic = &flow->atomics[i];
        if (!atomic->laid_out) continue;
        bool on_line = (atomic->command_start < line_end
                        && atomic->command_end > line->command_start)
            || (atomic->command_start == atomic->command_end
                && atomic->command_start >= line->command_start
                && atomic->command_start <= line_end);
        if (!on_line) continue;
        if (atomic->unit < unit_start) unit_start = atomic->unit;
        if ((size_t) atomic->unit + 1u > unit_end)
            unit_end = (size_t) atomic->unit + 1u;
    }
    if (unit_start == SIZE_MAX || unit_end <= unit_start
        || unit_end - unit_start > LAYOUT_BIDI_LINE_UNIT_LIMIT) return false;
    if (flow->own_directions) {
        line->direction_rtl =
            (text_bidi_level_at(flow->paragraph, unit_start) & 1u) != 0;
        if (flow->align == TEXT_ALIGN_START || flow->align == TEXT_ALIGN_END
            || flow->align == TEXT_ALIGN_JUSTIFY)
            line->text_align =
                (flow->align == TEXT_ALIGN_END) != line->direction_rtl
                ? TEXT_ALIGN_RIGHT : TEXT_ALIGN_LEFT;
    }
    size_t run_count = 0;
    size_t unit_count = unit_end - unit_start;
    uint16_t *order = bidi_grown(
        flow->budget, flow->visual_order, &flow->order_capacity, unit_count,
        sizeof(*order), LAYOUT_BIDI_LINE_UNIT_LIMIT);
    if (order != NULL) flow->visual_order = order;
    LayoutBidiVisualGlyph *glyphs = bidi_grown(
        flow->budget, flow->visual_glyphs, &flow->glyph_capacity, unit_count,
        sizeof(*glyphs), LAYOUT_BIDI_LINE_UNIT_LIMIT);
    if (glyphs != NULL) flow->visual_glyphs = glyphs;
    if (order == NULL || glyphs == NULL) {
        line->layout->performance.bidi_line_fallbacks++;
        return false;
    }
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    if (!text_bidi_line_visual_order(
            flow->paragraph, unit_start, unit_count, flow->visual_order,
            flow->order_capacity, &run_count)) {
        line->layout->performance.bidi_line_fallbacks++;
        line->layout->performance.bidi_us +=
            tilefinch_platform_monotonic_time_us() - started_us;
        return false;
    }
    (void) run_count;
    const TextBidiUnit *units = text_bidi_paragraph_units(flow->paragraph);
    int pen_fixed = layout_fixed_from_integer(line->start_x);
    int marker_fixed = line->marker_start >= line->command_start
        ? layout_fixed_from_integer(line->marker_room) : 0;
    if (!line->direction_rtl)
        pen_fixed = layout_fixed_add(pen_fixed, marker_fixed);
    int old_end = line->x_fixed_valid ? line->x_fixed
        : layout_fixed_from_integer(line->x);
    int64_t mapped_width_fixed = 0;
    for (size_t i = flow->command_hint; i < flow->command_count; i++) {
        const LayoutBidiFlowCommand *map = &flow->commands[i];
        if (map->command_index >= line->command_start
            && map->command_index < line_end) {
            mapped_width_fixed += map->logical_advance_fixed;
        }
    }
    for (size_t i = 0; i < flow->atomic_count; i++) {
        LayoutBidiAtomic *atomic = &flow->atomics[i];
        atomic->pending_translate = 0;
        int left = 0, right = 0;
        int advance = atomic->logical_end_fixed
                      - atomic->logical_start_fixed;
        if (bidi_atomic_for_unit(
                flow, line->command_start, line_end, atomic->unit) != atomic)
            continue;
        if (bidi_atomic_bounds(line->layout, atomic, &left, &right)) {
            mapped_width_fixed += advance > 0
                ? advance : (int64_t) (right - left) * 64;
        } else if (atomic->pseudo != PSEUDO_NONE && advance > 0) {
            mapped_width_fixed += advance;
        }
    }
    int64_t original_spacing_fixed = (int64_t) old_end - pen_fixed
                                     - mapped_width_fixed;
    if (line->direction_rtl) original_spacing_fixed -= marker_fixed;
    if (original_spacing_fixed < 0) original_spacing_fixed = 0;
    int64_t spacing_weight_total = 0;
    size_t spacing_count = 0;
    for (size_t i = 0; i < unit_count; i++) {
        size_t logical = flow->visual_order[i];
        uint32_t codepoint = units[logical].shaped_codepoint;
        if (!bidi_blank(codepoint)
            || !bidi_gap_takes_room(flow, line->command_start, line_end,
                                    unit_start, logical)) continue;
        const LayoutBidiFlowCommand *spacing_map =
            bidi_nearest_command_for_unit(
                flow, line->command_start, line_end, unit_start,
                unit_end, logical);
        if (spacing_map == NULL) continue;
        spacing_weight_total += bidi_blank_weight(spacing_map, codepoint);
        spacing_count++;
    }
    /* With no space to take it, what is left is the letter spacing after
       the last letter. */
    int trailing_fixed = spacing_count == 0 && original_spacing_fixed < INT_MAX
        ? (int) original_spacing_fixed : 0;
    if (line->direction_rtl)
        pen_fixed = layout_fixed_add(pen_fixed, trailing_fixed);
    int64_t spacing_assigned = 0;
    size_t spacing_seen = 0;
    size_t visual_count = 0;
    const LayoutBidiFlowCommand *last_map = NULL;
    uint32_t previous = 0;
    for (size_t i = 0; i < unit_count; i++) {
        size_t logical = flow->visual_order[i];
        LayoutBidiAtomic *atomic = bidi_atomic_for_unit(
            flow, line->command_start, line_end, logical);
        if (atomic != NULL) {
            int left = 0, right = 0;
            int advance = atomic->logical_end_fixed
                          - atomic->logical_start_fixed;
            if (!bidi_atomic_bounds(line->layout, atomic, &left, &right)) {
                /* Generated blanks paint nothing and still take room. */
                if (atomic->pseudo != PSEUDO_NONE && advance > 0)
                    pen_fixed = layout_fixed_add(pen_fixed, advance);
                continue;
            }
            int leading = layout_fixed_from_integer(left)
                          - atomic->logical_start_fixed;
            if (advance <= 0) {
                leading = 0;
                advance = layout_fixed_from_integer(right - left);
            }
            int target = layout_fixed_ceil(
                layout_fixed_add(pen_fixed, leading));
            atomic->pending_dx = target - left;
            atomic->pending_translate = 1;
            pen_fixed = layout_fixed_add(pen_fixed, advance);
            previous = 0;
            last_map = NULL;
            continue;
        }
        const LayoutBidiFlowCommand *map = bidi_command_for_unit(
            flow, line->command_start, line_end, logical);
        uint32_t codepoint = units[logical].shaped_codepoint;
        if (font_codepoint_default_ignorable(codepoint)) continue;
        if (map == NULL) {
            if (bidi_blank(codepoint)
                && bidi_gap_takes_room(flow, line->command_start, line_end,
                                       unit_start, logical)) {
                const LayoutBidiFlowCommand *spacing_map =
                    bidi_nearest_command_for_unit(
                        flow, line->command_start, line_end, unit_start,
                        unit_end, logical);
                if (spacing_map != NULL) {
                    int64_t advance = ++spacing_seen == spacing_count
                        ? original_spacing_fixed - spacing_assigned
                        : (spacing_weight_total == 0 ? 0
                           : original_spacing_fixed
                             * bidi_blank_weight(spacing_map, codepoint)
                             / spacing_weight_total);
                    if (advance < 0) advance = 0;
                    if (advance > INT_MAX) advance = INT_MAX;
                    pen_fixed = layout_fixed_add(
                        pen_fixed, (int) advance);
                    spacing_assigned += advance;
                }
            }
            previous = 0;
            continue;
        }
        const DrawCommand *style = &line->layout->commands[map->command_index];
        const char *sequence = NULL;
        size_t sequence_length = 0;
        size_t sequence_units = 1;
        if (logical >= map->unit_start) {
            size_t local_byte = units[logical].byte_offset
                - units[map->unit_start].byte_offset;
            size_t used = 0;
            unsigned key = 0;
            if (local_byte < style->text_length
                && font_optional_glyph_match_sequence(
                       style->text + local_byte,
                       style->text_length - local_byte, &used, &key)) {
                size_t covered = units[logical].byte_length;
                while (covered < used && i + sequence_units < unit_count) {
                    size_t next = flow->visual_order[i + sequence_units];
                    const LayoutBidiFlowCommand *next_map =
                        bidi_command_for_unit(
                            flow, line->command_start, line_end, next);
                    if (next_map != map || next != logical + sequence_units)
                        break;
                    covered += units[next].byte_length;
                    sequence_units++;
                }
                if (covered == used && used <= UINT16_MAX) {
                    sequence = style->text + local_byte;
                    sequence_length = used;
                    codepoint = key;
                } else {
                    sequence_units = 1;
                }
            }
        }
        if (sequence == NULL) {
            codepoint = draw_command_transform_codepoint(
                style, codepoint, logical == map->unit_start);
        }
        if (last_map != map) previous = 0;
        int advance = bidi_glyph_advance(
            line->layout, style, codepoint, previous,
            sequence, sequence_length);
        if (advance <= 0 && sequence == NULL
            && codepoint != units[logical].codepoint) {
            advance = bidi_glyph_advance(
                line->layout, style, units[logical].codepoint,
                previous, NULL, 0);
        }
        if (advance <= 0 && map->unit_count != 0) {
            if (units[logical].cluster_extender) {
                advance = 0;
            } else {
                size_t paintable = 0, paintable_before = 0;
                for (size_t item = map->unit_start;
                     item < (size_t) map->unit_start + map->unit_count;
                     item++) {
                    uint32_t original = units[item].codepoint;
                    if (font_codepoint_default_ignorable(original)
                        || units[item].cluster_extender) continue;
                    if (item < logical) paintable_before++;
                    paintable++;
                }
                if (paintable == 0) paintable = 1;
                int quotient = map->logical_advance_fixed / (int) paintable;
                int remainder = map->logical_advance_fixed
                                - quotient * (int) paintable;
                advance = quotient + (remainder > 0
                    && paintable_before < (size_t) remainder ? 1 : 0);
            }
        }
        size_t logical_offset = units[logical].byte_offset
            - units[map->unit_start].byte_offset;
        size_t logical_length = sequence != NULL ? sequence_length
            : units[logical].byte_length;
        if (logical_offset > UINT16_MAX || logical_length > UINT8_MAX)
            return false;
        flow->visual_glyphs[visual_count++] = (LayoutBidiVisualGlyph) {
            .codepoint = codepoint,
            .x_fixed = pen_fixed,
            .logical_byte_offset = (uint16_t) logical_offset,
            .command_index = map->command_index,
            .advance_fixed = (uint16_t) (
                advance < 0 ? 0
                : (advance > UINT16_MAX ? UINT16_MAX : advance)),
            .logical_byte_length = (uint8_t) logical_length,
            .level = units[logical].level
        };
        pen_fixed = layout_fixed_add(pen_fixed, advance);
        previous = sequence == NULL ? codepoint : 0;
        last_map = map;
        i += sequence_units - 1u;
    }
    pen_fixed = layout_fixed_add(
        pen_fixed, line->direction_rtl ? marker_fixed : trailing_fixed);
    int difference = pen_fixed - old_end;
    if (!flow->shaped_width_free
        && (difference > 2 * 64 || difference < -2 * 64)) {
        if (LAYOUT_TRACE(line->layout, LAYOUT_PROFILE)) {
            fprintf(stderr,
                    "layout-bidi-fallback units=%zu difference=%d "
                    "old-end=%d shaped-end=%d mapped=%zu glyphs=%zu\n",
                    unit_count, difference, old_end, pen_fixed,
                    mapped_commands, visual_count);
        }
        /* The line was wrapped with materially different metrics. Preserve
           the readable legacy layout instead of overflowing its chosen box. */
        line->layout->performance.bidi_line_fallbacks++;
        line->layout->performance.bidi_us +=
            tilefinch_platform_monotonic_time_us() - started_us;
        return false;
    }
    if (!bidi_reserve(line->layout, mapped_commands, visual_count)) {
        line->layout->performance.bidi_limit_degradations++;
        line->layout->performance.bidi_us +=
            tilefinch_platform_monotonic_time_us() - started_us;
        return false;
    }
    for (size_t i = 0; i < flow->atomic_count; i++) {
        LayoutBidiAtomic *atomic = &flow->atomics[i];
        if (atomic->pending_translate) {
            bidi_translate_atomic(line->layout, atomic, atomic->pending_dx);
            atomic->pending_translate = 0;
        }
    }
    for (size_t command_index = line->command_start;
         command_index < line_end; command_index++) {
        size_t count = 0;
        for (size_t i = 0; i < visual_count; i++)
            if (flow->visual_glyphs[i].command_index == command_index) count++;
        if (count == 0) continue;
        size_t glyph_start = line->layout->bidi_glyph_count;
        int minimum = INT_MAX, maximum = INT_MIN;
        uint8_t level = 0;
        for (size_t map_at = flow->command_hint; map_at < flow->command_count; map_at++) {
            const LayoutBidiFlowCommand *map = &flow->commands[map_at];
            if (map->command_index == command_index) {
                level = units[map->unit_start].level;
                break;
            }
        }
        for (size_t i = 0; i < visual_count; i++) {
            const LayoutBidiVisualGlyph *source = &flow->visual_glyphs[i];
            if (source->command_index != command_index) continue;
            line->layout->bidi_glyphs[line->layout->bidi_glyph_count++] =
                (LayoutBidiGlyph) {
                    .codepoint = source->codepoint,
                    .x_fixed = source->x_fixed,
                    .logical_byte_offset = source->logical_byte_offset,
                    .advance_fixed = source->advance_fixed,
                    .logical_byte_length = source->logical_byte_length,
                    .level = source->level
                };
            if (source->x_fixed < minimum) minimum = source->x_fixed;
            int right = layout_fixed_add(
                source->x_fixed, source->advance_fixed);
            if (right > maximum) maximum = right;
        }
        DrawCommand *command = &line->layout->commands[command_index];
        draw_command_set_text_x_fixed(command, minimum);
        command->width = layout_fixed_ceil(maximum)
                         - layout_fixed_floor(minimum);
        command->radius &= ~LAYOUT_TEXT_RTL;
        bidi_command_insert(line->layout, (LayoutBidiCommand) {
            .command_index = (uint32_t) command_index,
            .glyph_start = (uint32_t) glyph_start,
            .glyph_count = (uint16_t) count,
            .level = level
        });
        for (size_t link = line->link_start;
             link < line->layout->link_count; link++) {
            LinkRegion *region = &line->layout->links[link];
            size_t linked_command = region->z_index < 0
                ? (size_t) (-(int64_t) region->z_index - 1) : SIZE_MAX;
            if (linked_command == command_index) {
                region->x = command->x;
                region->width = command->width;
            }
        }
    }
    line->x_fixed = pen_fixed;
    line->x = layout_fixed_ceil(pen_fixed);
    line->x_fixed_valid = true;
    if (line->direction_rtl && !line->marker_outside)
        layout_line_marker_mirror(line, line->x);
    line->layout->performance.bidi_us +=
        tilefinch_platform_monotonic_time_us() - started_us;
    return true;
}

/* The horizontal extent of the painted commands [start, end). */
static bool bidi_command_extent(const LayoutDocument *layout, size_t start,
                                size_t end, int *left, int *right)
{
    bool found = false;
    for (size_t i = start; i < end && i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->width <= 0
            || (command->type == DRAW_TEXT
                && draw_command_text_out_of_flow(command))) continue;
        int edge = layout_add_coordinate(command->x, command->width);
        if (!found || command->x < *left) *left = command->x;
        if (!found || edge > *right) *right = edge;
        found = true;
    }
    return found;
}

void layout_bidi_note_fragment(LineState *line, size_t start)
{
    LayoutBidiFlow *flow = line->bidi_flow;
    const LayoutInlineFragments *table = line->layout->inline_fragments;
    int left = 0, right = 0;
    if (table == NULL || table->count == 0) return;
    const LayoutInlineFragment *f = &table->entries[table->count - 1u];
    if (start < line->command_start) start = line->command_start;
    if (!bidi_command_extent(line->layout, start, f->command, &left, &right))
        return;
    LayoutBidiFragment *grown = bidi_grown(
        flow->budget, flow->fragments, &flow->fragment_capacity,
        flow->fragment_count + 1u, sizeof(*grown), INLINE_FRAGMENT_LIMIT);
    if (grown == NULL) return;
    flow->fragments = grown;
    grown[flow->fragment_count++] = (LayoutBidiFragment) {
        .index = table->count - 1u, .start = (uint32_t) start,
        .lead = layout_subtract_coordinate(left, f->x),
        .trail = layout_subtract_coordinate(
            layout_add_coordinate(f->x, f->width), right)
    };
}

void layout_bidi_place_fragments(LineState *line, bool resolved)
{
    LayoutBidiFlow *flow = line->bidi_flow;
    LayoutInlineFragments *table = line->layout->inline_fragments;
    for (size_t i = 0; resolved && table != NULL && i < flow->fragment_count;
         i++) {
        const LayoutBidiFragment *note = &flow->fragments[i];
        int left = 0, right = 0;
        if (note->index >= table->count) break;
        LayoutInlineFragment *f = &table->entries[note->index];
        if (f->line != line->cssom_line
            || !bidi_command_extent(line->layout, note->start, f->command,
                                    &left, &right)) continue;
        f->x = layout_subtract_coordinate(
            left, line->direction_rtl ? note->trail : note->lead);
        f->width = layout_subtract_coordinate(right, left)
            + note->lead + note->trail;
    }
    flow->fragment_count = 0;
}

/* A control's value or placeholder is an attribute or edit buffer, so no
   paragraph flow reaches it: resolve the commands from command_start, its text
   and any shadows of it, as a line of their own. Like Latin control text it
   ignores text-align, and sits at the start edge of its own direction. Any
   failure leaves the text logical, which is what it was before. */
void layout_bidi_control_text(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *style, size_t command_start)
{
    LayoutDocument *layout = context->layout;
    if (command_start >= layout->count) return;
    const DrawCommand *text = &layout->commands[layout->count - 1u];
    if (text->type != DRAW_TEXT
        || text->text_length > TEXT_BIDI_PARAGRAPH_BYTE_LIMIT
        || !text_bidi_maybe_needed(text->text, text->text_length)) return;
    LayoutBidiFlow *flow = budget_calloc(layout->budget, 1, sizeof(*flow));
    if (flow == NULL) {
        layout->performance.bidi_line_fallbacks++;
        return;
    }
    flow->budget = layout->budget;
    flow->context = context;
    flow->shaped_width_free = true;
    TextBidiStatus status = TEXT_BIDI_MALFORMED;
    flow->paragraph = text_bidi_paragraph_create(
        flow->budget, text->text, text->text_length,
        bidi_paragraph_base(node, style), &status);
    size_t units = text_bidi_paragraph_count(flow->paragraph);
    if (flow->paragraph == NULL || units == 0 || units > UINT16_MAX) {
        if (status == TEXT_BIDI_LIMIT_EXCEEDED)
            layout->performance.bidi_limit_degradations++;
        else if (status != TEXT_BIDI_NOT_NEEDED)
            layout->performance.bidi_line_fallbacks++;
        layout_bidi_flow_destroy(flow);
        return;
    }
    layout->performance.bidi_paragraphs++;
    bool rtl = (text_bidi_paragraph_level(flow->paragraph) & 1u) != 0u;
    for (size_t at = command_start; at < layout->count; at++) {
        DrawCommand *command = &layout->commands[at];
        if (command->type != DRAW_TEXT) continue;
        int box_x = command->x, box_width = command->width;
        int logical_advance = bidi_glyph_advance(
            layout, command, 0, 0, command->text, command->text_length);
        if (logical_advance <= 0)
            logical_advance = (int) units * 6 * command->scale * 64;
        LayoutBidiFlowCommand *commands = bidi_grown(
            flow->budget, flow->commands, &flow->command_capacity, 1u,
            sizeof(*commands), 1u);
        if (commands == NULL) break;
        flow->commands = commands;
        commands[0] = (LayoutBidiFlowCommand) {
            .command_index = (uint32_t) at,
            .logical_advance_fixed = logical_advance,
            .unit_count = (uint16_t) units
        };
        flow->command_count = 1;
        flow->command_hint = 0;
        LineState line = {
            .layout = layout, .bidi_flow = flow, .command_start = at,
            .link_start = layout->link_count,
            .start_x = box_x, .x = box_x
        };
        if (!layout_bidi_resolve_line(&line)) break;
        if (rtl) {
            int old_x_fixed = draw_command_text_x_fixed(command);
            draw_command_set_text_x_fixed(command, layout_fixed_add(
                old_x_fixed,
                layout_fixed_from_integer(box_width - command->width)));
            layout_bidi_rebase_command(layout, at, old_x_fixed);
        }
    }
    layout_bidi_flow_destroy(flow);
}

bool layout_bidi_clip_command(LayoutDocument *layout, size_t command_index,
                              int low_fixed, int high_fixed)
{
    size_t at = bidi_command_lower_bound(layout, command_index);
    if (at == layout->bidi_command_count
        || layout->bidi_commands[at].command_index != command_index)
        return false;
    LayoutBidiCommand *command = &layout->bidi_commands[at];
    LayoutBidiGlyph *glyphs = &layout->bidi_glyphs[command->glyph_start];
    int minimum = INT_MAX, maximum = INT_MIN;
    uint16_t kept = 0;
    for (size_t i = 0; i < command->glyph_count; i++) {
        int right = layout_fixed_add(glyphs[i].x_fixed,
                                     glyphs[i].advance_fixed);
        if (glyphs[i].x_fixed < low_fixed || right > high_fixed) continue;
        if (glyphs[i].x_fixed < minimum) minimum = glyphs[i].x_fixed;
        if (right > maximum) maximum = right;
        glyphs[kept++] = glyphs[i];
    }
    command->glyph_count = kept;
    if (kept == 0) return false;
    DrawCommand *drawn = &layout->commands[command_index];
    draw_command_set_text_x_fixed(drawn, minimum);
    drawn->width = layout_fixed_ceil(maximum) - layout_fixed_floor(minimum);
    return true;
}

const LayoutBidiCommand *layout_bidi_command_for_index(
    const LayoutDocument *layout, size_t command_index)
{
    if (layout == NULL) return NULL;
    size_t low = bidi_command_lower_bound(layout, command_index);
    return low < layout->bidi_command_count
               && layout->bidi_commands[low].command_index == command_index
        ? &layout->bidi_commands[low] : NULL;
}

static void bidi_glyph_caret_edges(const LayoutBidiGlyph *glyph,
                                   size_t *left_logical,
                                   size_t *right_logical)
{
    size_t start = glyph->logical_byte_offset;
    size_t end = start + glyph->logical_byte_length;
    if ((glyph->level & 1u) != 0u) {
        *left_logical = end;
        *right_logical = start;
    } else {
        *left_logical = start;
        *right_logical = end;
    }
}

static bool bidi_nearest_caret(const LayoutDocument *layout,
                               const LayoutBidiCommand *command,
                               int wanted_x, int direction,
                               size_t *logical_byte_offset,
                               int *caret_x_fixed)
{
    if (layout == NULL || command == NULL || logical_byte_offset == NULL
        || caret_x_fixed == NULL || command->glyph_count == 0)
        return false;
    bool found = false;
    uint64_t best_distance = UINT64_MAX;
    int best_x = 0;
    size_t best_logical = 0;
    for (size_t at = 0; at < command->glyph_count; at++) {
        const LayoutBidiGlyph *glyph = &layout->bidi_glyphs[
            command->glyph_start + at];
        int left_x = glyph->x_fixed;
        int right_x = layout_fixed_add(left_x, glyph->advance_fixed);
        size_t left_logical = 0, right_logical = 0;
        bidi_glyph_caret_edges(glyph, &left_logical, &right_logical);
        const int positions[2] = {left_x, right_x};
        const size_t logicals[2] = {left_logical, right_logical};
        for (size_t edge = 0; edge < 2; edge++) {
            int candidate = positions[edge];
            if ((direction < 0 && candidate >= wanted_x)
                || (direction > 0 && candidate <= wanted_x)) continue;
            int64_t delta = (int64_t) candidate - wanted_x;
            uint64_t distance = (uint64_t) (delta < 0 ? -delta : delta);
            if (!found || distance < best_distance
                || (distance == best_distance && candidate < best_x)) {
                found = true;
                best_distance = distance;
                best_x = candidate;
                best_logical = logicals[edge];
            }
        }
    }
    if (!found) return false;
    *logical_byte_offset = best_logical;
    *caret_x_fixed = best_x;
    return true;
}

bool layout_bidi_visual_hit_test(const LayoutDocument *layout,
                                 size_t command_index, int x_fixed,
                                 size_t *logical_byte_offset,
                                 int *caret_x_fixed)
{
    const LayoutBidiCommand *command = layout_bidi_command_for_index(
        layout, command_index);
    return bidi_nearest_caret(
        layout, command, x_fixed, 0, logical_byte_offset, caret_x_fixed);
}

bool layout_bidi_visual_step(const LayoutDocument *layout,
                             size_t command_index, int current_x_fixed,
                             int visual_direction,
                             size_t *logical_byte_offset,
                             int *caret_x_fixed)
{
    if (visual_direction == 0) return false;
    const LayoutBidiCommand *command = layout_bidi_command_for_index(
        layout, command_index);
    return bidi_nearest_caret(
        layout, command, current_x_fixed,
        visual_direction < 0 ? -1 : 1,
        logical_byte_offset, caret_x_fixed);
}

void layout_bidi_translate_commands(LayoutDocument *layout,
                                    size_t command_start,
                                    size_t command_end, int dx)
{
    if (layout == NULL || dx == 0 || command_start >= command_end
        || layout->bidi_command_count == 0) return;
    int delta = layout_fixed_from_integer(dx);
    for (size_t i = bidi_command_lower_bound(layout, command_start);
         i < layout->bidi_command_count; i++) {
        const LayoutBidiCommand *command = &layout->bidi_commands[i];
        if (command->command_index >= command_end) break;
        for (size_t glyph = 0; glyph < command->glyph_count; glyph++) {
            LayoutBidiGlyph *item = &layout->bidi_glyphs[
                command->glyph_start + glyph];
            item->x_fixed = layout_fixed_add(item->x_fixed, delta);
        }
    }
}

void layout_bidi_scale_commands(LayoutDocument *layout,
                                size_t command_start,
                                int origin_x_twice, uint16_t scale_q14)
{
    if (layout == NULL || scale_q14 == 16384u) return;
    for (size_t i = bidi_command_lower_bound(layout, command_start);
         i < layout->bidi_command_count; i++) {
        const LayoutBidiCommand *command = &layout->bidi_commands[i];
        for (size_t glyph = 0; glyph < command->glyph_count; glyph++) {
            LayoutBidiGlyph *item = &layout->bidi_glyphs[
                command->glyph_start + glyph];
            item->x_fixed = scale_fixed_around_center(
                item->x_fixed, origin_x_twice, scale_q14);
            uint32_t advance = ((uint32_t) item->advance_fixed * scale_q14
                                + 8192u) / 16384u;
            item->advance_fixed = (uint16_t) (
                advance > UINT16_MAX ? UINT16_MAX : advance);
        }
    }
}

void layout_bidi_rebase_command(LayoutDocument *layout,
                                size_t command_index, int old_x_fixed)
{
    if (layout == NULL || command_index >= layout->count) return;
    const LayoutBidiCommand *command = layout_bidi_command_for_index(
        layout, command_index);
    if (command == NULL) return;
    int delta = layout_fixed_subtract(
        draw_command_text_x_fixed(&layout->commands[command_index]),
        old_x_fixed);
    for (size_t glyph = 0; glyph < command->glyph_count; glyph++) {
        LayoutBidiGlyph *item = &layout->bidi_glyphs[
            command->glyph_start + glyph];
        item->x_fixed = layout_fixed_add(item->x_fixed, delta);
    }
}
