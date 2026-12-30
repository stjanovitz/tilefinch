#include "tilefinch/reader_mode.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "tilefinch/platform.h"
#include "tilefinch/layout.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/resources.h"

#include <lexbor/dom/interfaces/element.h>

#ifndef __PSP__
#include "tilefinch_test_faults.h"
#endif

/* The classifier keeps one scratch record per element, for at most 8,192
   elements. Its walk may visit eight times as many nodes: text and comment
   nodes cost no record, and article pages carry about one text node per
   element (en.wikipedia.org's PlayStation Portable article: 6,130 elements,
   about 13,000 nodes). */
#define READER_NODE_LIMIT 8192u
#define READER_ANALYZE_VISIT_LIMIT (READER_NODE_LIMIT * 8u)
#define READER_DEPTH_LIMIT 128u
#define READER_ENTRY_LIMIT 64u
#define READER_PART_SCAN_LIMIT 256u
#define READER_MARKER_LIMIT 640u
#define READER_LABEL_LIMIT 192u
/* An extracted view (Reader or Basic) is bounded by what it emits: emitted
   semantic nodes and escaped markup bytes. Each emitted node costs about
   1 KiB once presented (October 2026 site census: the parsed clone keeps
   about 0.6 KiB per node, its laid-out boxes about 0.4 KiB more), so the
   bound scales with the page budget's free room. A preparation always gets
   the floor (512 nodes, 256 KiB: the fixed bound before scaling); beyond
   that, one more node per KiB of room left above a 4 MiB reserve, up to
   8,192 nodes. The reserve covers what presenting any view costs whatever
   its size (restyling the raw page and laying out the view before the
   page's scripts are retired: about 2 MiB on en.wikipedia.org, up to
   3.3 MiB on the census) plus a margin, so the extra nodes never take the
   room that step needs. The byte bound follows the node bound at 256 bytes
   per node (census pages average about 120) from 256 KiB up to its 1 MiB
   ceiling, which it reaches at 4,096 nodes. The node ceiling was raised to
   8,192 without raising that markup ceiling (deliberately, cd30f7b7), so
   above 4,096 nodes the bytes bound a view first. The markup buffer grows
   on demand, so a small page never holds the whole byte bound.
   Both bounds are fixed when a preparation starts, so the same budget state
   always yields the same view. */
#define READER_EXTRACT_NODE_CEILING 8192u
#define READER_EXTRACT_NODE_COST 1024u
#define READER_EXTRACT_RESERVE_BYTES (4u * 1024u * 1024u)
#define READER_EXTRACT_BYTES_PER_NODE 256u
#define READER_EXTRACT_BYTE_CEILING (1024u * 1024u)
#define READER_EXTRACT_INITIAL_BYTES (64u * 1024u)
/* Reader walks only its article or listing root; this bounds its non-emitting
   wrappers and text at four source nodes per emitted node. */
#define READER_EXTRACT_VISIT_LIMIT (READER_EXTRACT_NODE_CEILING * 4u)
/* Basic view is bounded by what it emits, not by how much wrapper markup
   precedes the content: a news front page reaches its first story after
   thousands of layout wrappers (apnews.com: 24,585 nodes). The walk stops as
   soon as the emitted prefix is full; this only bounds a page of mostly
   non-emitting nodes, at the same ceiling as other whole-document walks.
   Every 128 nodes is a cooperative checkpoint. */
#define READER_BASIC_VISIT_LIMIT 65536u
#define READER_EXTRACT_DEPTH_LIMIT 64u
#define READER_EXTRACT_TAIL_RESERVE 2048u
#define READER_TEXT_WORK_SLICE 4096u
#define READER_INLINE_STYLE_SCAN_LIMIT 2048u
#define READER_BASIC_FORM_LIMIT 8u
#define READER_BASIC_CONTROL_LIMIT 32u
#define READER_BASIC_FORM_SCAN_LIMIT 192u
#define READER_BASIC_SELECT_OPTION_LIMIT 128u
#define READER_BASIC_SELECT_SCAN_LIMIT 1024u
#define READER_NODE_WORK_SLICE 128u
#define READER_ANCHOR_VALUE_LIMIT 192u
#define READER_INVALID_INDEX UINT16_MAX

enum {
    READER_STAT_EXCLUDED = 1u << 0,
    READER_STAT_IMAGE = 1u << 1,
    READER_STAT_META = 1u << 2,
    READER_STAT_HEADING = 1u << 3,
    READER_STAT_OWN_HIDDEN = 1u << 4,
    READER_STAT_OWN_REGION = 1u << 5,
    READER_STAT_OWN_LINK = 1u << 6,
    READER_STAT_OWN_STYLE_HIDDEN = 1u << 7
};

typedef struct {
    lxb_dom_node_t *node;
    uint32_t text_bytes;
    uint32_t link_bytes;
    uint16_t parent;
    uint16_t paragraphs;
    uint8_t flags;
    uint8_t own_flags;
} ReaderNodeStat;

typedef struct {
    uint16_t title;
    uint16_t container;
    const char *href;
    const char *label;
    uint16_t href_length;
    uint16_t label_length;
    uint16_t title_quality;
} ReaderEntry;

typedef struct {
    lxb_dom_node_t *node;
    const char *name;
} ReaderMarkerUndo;

typedef struct {
    ReaderMarkerUndo *items;
    size_t count;
    size_t capacity;
    bool dry_run;
} ReaderMutationJournal;

/* Computed styles of the last filtered image's element ancestors, top-down.
   The extraction walks the document top-down, so consecutive images share
   most of their chain and only the unshared tail is cascaded again. */
typedef struct {
    lxb_dom_node_t *nodes[READER_EXTRACT_DEPTH_LIMIT];
    bool hidden[READER_EXTRACT_DEPTH_LIMIT];
    ComputedStyle styles[READER_EXTRACT_DEPTH_LIMIT];
    size_t count;
} ReaderImageStyleChain;

typedef struct {
    const PocDocument *document;
    const LayoutDocument *source_layout;
    const Stylesheet *source_stylesheet;
    /* Lazily allocated beside the extraction, only with the extraction
       reserve still free; without it every image cascades its whole
       chain as before. */
    ReaderImageStyleChain *image_styles;
    bool image_styles_refused;
    Budget *budget;
    char *data;
    size_t length;
    /* Allocated bytes; grows toward byte_limit. */
    size_t capacity;
    size_t byte_limit;
    size_t content_limit;
    size_t node_limit;
    size_t nodes;
    size_t visited_nodes;
    size_t escaped_input_bytes;
    size_t next_cooperate_at;
    size_t next_node_cooperate_at;
    /* Basic only: source nodes compared with hidden copies of the page's
       text. All such searches of one view share one limit. */
    size_t copy_visits;
    /* Basic only: see reader_painted_text(). */
    size_t paint_cursor;
    size_t paint_visits;
    /* Basic only: styles worked out to confirm that the page hides a part. */
    unsigned hidden_checks;
    uint32_t visible_text_bytes;
    uint16_t retained_forms;
    uint16_t retained_controls;
    /* Basic only: visible form controls the view leaves out, and those it
       keeps (selects, text areas and inputs other than hidden ones, the
       kinds dropped_controls counts). */
    uint16_t dropped_controls;
    uint16_t kept_visible_controls;
    uint16_t mapped_anchors;
    bool truncated;
    bool tail_mode;
    bool basic_mode;
    bool basic_main;
    bool basic_has_main_shortcut;
    const char *basic_first_fragment;
    size_t basic_first_fragment_length;
    bool bounded_out;
    /* Basic only: inline content (text, an image or a control) sits on the
       current line since the last block boundary, and a flattened block
       wrapper (div and its kind) ended on such a line. Unstyled HTML lays
       those wrappers out as blocks; the view keeps their line breaks so a
       story card's label, headline and summary do not run together. */
    bool line_open;
    bool break_pending;
    /* Basic only: the last text written on the open line. */
    lxb_dom_node_t *line_text;
    /* Basic only: the open line holds nothing but a small image, which shares
       it with the label that follows. */
    bool line_icon;
    /* Basic only: emitted anchors currently open around the walk. */
    uint16_t link_depth;
    lxb_dom_node_t *promoted[3];
    lxb_dom_node_t *reading_parts[3];
    lxb_dom_node_t *reading_root;
} ReaderExtractBuffer;

typedef struct {
    uint32_t bytes;
    bool pending_space;
} ReaderVisibleTextScan;

typedef struct {
    bool seen;
    bool hidden;
    bool important;
} ReaderInlineVisibility;

/* Element classes for reader_mode's tag ladders, indexed by static lexbor
   tag id. Testing the id is exactly the old case-insensitive name test:
   local names are interned lower-case and a name in lexbor's static table
   always takes its static id, in any namespace; a custom or other dynamic
   element (id >= LXB_TAG__LAST_ENTRY) belongs to no class. */
enum {
    READER_TAG_HIDDEN = 1u << 0,        /* never reader content */
    READER_TAG_CONTENT_BLOCK = 1u << 1, /* headings, paragraphs, sections,
                                           quotes, tables and figures */
    READER_TAG_CHROME = 1u << 2,        /* landmark page chrome */
    READER_TAG_FORM_CONTROL = 1u << 3,  /* basic-mode form controls */
    READER_TAG_EXTRACT = 1u << 4,       /* kept by reader_extract_tag */
    READER_TAG_EXTRACT_BASIC = 1u << 5  /* kept by it in basic mode only */
};

static const uint8_t reader_tag_class[LXB_TAG__LAST_ENTRY] = {
    [LXB_TAG_A] = READER_TAG_EXTRACT,
    [LXB_TAG_ABBR] = READER_TAG_EXTRACT,
    [LXB_TAG_ADDRESS] = READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_ARTICLE] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_ASIDE] = READER_TAG_CHROME | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_AUDIO] = READER_TAG_EXTRACT,
    [LXB_TAG_B] = READER_TAG_EXTRACT,
    [LXB_TAG_BLOCKQUOTE] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_BR] = READER_TAG_EXTRACT,
    [LXB_TAG_BUTTON] = READER_TAG_FORM_CONTROL | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_CAPTION] = READER_TAG_EXTRACT,
    [LXB_TAG_CITE] = READER_TAG_EXTRACT,
    [LXB_TAG_CODE] = READER_TAG_EXTRACT,
    [LXB_TAG_DD] = READER_TAG_EXTRACT,
    [LXB_TAG_DETAILS] = READER_TAG_EXTRACT,
    [LXB_TAG_DL] = READER_TAG_EXTRACT,
    [LXB_TAG_DT] = READER_TAG_EXTRACT,
    [LXB_TAG_EM] = READER_TAG_EXTRACT,
    [LXB_TAG_FIGCAPTION] = READER_TAG_EXTRACT,
    [LXB_TAG_FIGURE] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_FOOTER] = READER_TAG_CHROME | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_FORM] = READER_TAG_CHROME | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_H1] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_H2] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_H3] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_H4] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_H5] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_H6] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_HEAD] = READER_TAG_HIDDEN,
    [LXB_TAG_HEADER] = READER_TAG_EXTRACT,
    [LXB_TAG_HR] = READER_TAG_EXTRACT,
    [LXB_TAG_I] = READER_TAG_EXTRACT,
    [LXB_TAG_IMG] = READER_TAG_EXTRACT,
    [LXB_TAG_INPUT] = READER_TAG_FORM_CONTROL | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_KBD] = READER_TAG_EXTRACT,
    [LXB_TAG_LABEL] = READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_LI] = READER_TAG_EXTRACT,
    [LXB_TAG_MAIN] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_MARK] = READER_TAG_EXTRACT,
    [LXB_TAG_MENU] = READER_TAG_CHROME | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_NAV] = READER_TAG_CHROME | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_NOSCRIPT] = READER_TAG_HIDDEN,
    [LXB_TAG_OL] = READER_TAG_EXTRACT,
    [LXB_TAG_OPTION] = READER_TAG_FORM_CONTROL | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_P] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_PICTURE] = READER_TAG_EXTRACT,
    [LXB_TAG_PRE] = READER_TAG_EXTRACT,
    [LXB_TAG_Q] = READER_TAG_EXTRACT,
    [LXB_TAG_SAMP] = READER_TAG_EXTRACT,
    [LXB_TAG_SCRIPT] = READER_TAG_HIDDEN,
    [LXB_TAG_SECTION] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_SELECT] = READER_TAG_FORM_CONTROL | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_SOURCE] = READER_TAG_EXTRACT,
    [LXB_TAG_STRONG] = READER_TAG_EXTRACT,
    [LXB_TAG_STYLE] = READER_TAG_HIDDEN,
    [LXB_TAG_SUB] = READER_TAG_EXTRACT,
    [LXB_TAG_SUMMARY] = READER_TAG_EXTRACT,
    [LXB_TAG_SUP] = READER_TAG_EXTRACT,
    [LXB_TAG_TABLE] = READER_TAG_CONTENT_BLOCK | READER_TAG_EXTRACT,
    [LXB_TAG_TBODY] = READER_TAG_EXTRACT,
    [LXB_TAG_TD] = READER_TAG_EXTRACT,
    [LXB_TAG_TEMPLATE] = READER_TAG_HIDDEN,
    [LXB_TAG_TEXTAREA] = READER_TAG_FORM_CONTROL | READER_TAG_EXTRACT_BASIC,
    [LXB_TAG_TFOOT] = READER_TAG_EXTRACT,
    [LXB_TAG_TH] = READER_TAG_EXTRACT,
    [LXB_TAG_THEAD] = READER_TAG_EXTRACT,
    [LXB_TAG_TIME] = READER_TAG_EXTRACT,
    [LXB_TAG_TR] = READER_TAG_EXTRACT,
    [LXB_TAG_UL] = READER_TAG_EXTRACT,
    [LXB_TAG_VIDEO] = READER_TAG_EXTRACT,
};

static unsigned reader_tag_classes(const lxb_dom_node_t *node)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->local_name < LXB_TAG__LAST_ENTRY
        ? reader_tag_class[node->local_name] : 0u;
}

static bool reader_has_attribute(lxb_dom_node_t *node, const char *name)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && name != NULL
        && lxb_dom_element_has_attribute(
               lxb_dom_interface_element(node),
               (const lxb_char_t *) name, strlen(name));
}

static bool reader_slice_contains_ci(const char *text, size_t length,
                                     const char *needle)
{
    if (text == NULL || needle == NULL) return false;
    size_t wanted = strlen(needle);
    if (wanted == 0 || wanted > length) return false;
    for (size_t i = 0; i <= length - wanted; i++) {
        if (strncasecmp(text + i, needle, wanted) == 0) return true;
    }
    return false;
}

static uint32_t reader_add_u32(uint32_t left, uint32_t right)
{
    return right > UINT32_MAX - left ? UINT32_MAX : left + right;
}

static void reader_visible_text_scan(ReaderVisibleTextScan *scan,
                                     const char *text, size_t length)
{
    if (scan == NULL) return;
    for (size_t i = 0; text != NULL && i < length; i++) {
        unsigned char value = (unsigned char) text[i];
        if (isspace(value)) {
            scan->pending_space = scan->bytes != 0;
        } else {
            if (scan->pending_space && scan->bytes != UINT32_MAX)
                scan->bytes++;
            if (scan->bytes != UINT32_MAX) scan->bytes++;
            scan->pending_space = false;
        }
    }
}

static uint32_t reader_visible_text_bytes(const char *text, size_t length)
{
    ReaderVisibleTextScan scan = {0};
    reader_visible_text_scan(&scan, text, length);
    return scan.bytes;
}

static bool reader_text_has_duration(const char *text, size_t length)
{
    for (size_t i = 0; text != NULL && i + 3u < length; i++) {
        if (!isdigit((unsigned char) text[i])) continue;
        size_t at = i;
        while (at < length && isdigit((unsigned char) text[at])
               && at - i < 3u) at++;
        if (at == length || text[at] != ':') continue;
        at++;
        if (at + 1u < length && isdigit((unsigned char) text[at])
            && isdigit((unsigned char) text[at + 1u])) return true;
    }
    return false;
}

static bool reader_text_has_meta(const char *text, size_t length)
{
    return reader_text_has_duration(text, length)
        || reader_slice_contains_ci(text, length, " views")
        || reader_slice_contains_ci(text, length, " view")
        || reader_slice_contains_ci(text, length, " watched");
}

static bool reader_css_name_is(const char *text, size_t length,
                               const char *wanted)
{
    while (length != 0 && isspace((unsigned char) text[0])) {
        text++;
        length--;
    }
    while (length != 0 && isspace((unsigned char) text[length - 1u]))
        length--;
    size_t wanted_length = strlen(wanted);
    return length == wanted_length
        && strncasecmp(text, wanted, wanted_length) == 0;
}

/* Normalize one deliberately small inline-style value. Whitespace and CSS
   comments are insignificant for the simple keywords/numbers admitted here;
   quotes and functions are left unsupported so a content string containing
   "display:none" cannot hide an otherwise visible subtree. */
static bool reader_css_simple_value(const char *text, size_t length,
                                    char *normalized, size_t capacity,
                                    bool *important)
{
    if (normalized == NULL || capacity == 0 || important == NULL)
        return false;
    size_t used = 0;
    for (size_t at = 0; text != NULL && at < length;) {
        if (isspace((unsigned char) text[at])) {
            at++;
            continue;
        }
        if (at + 1u < length && text[at] == '/' && text[at + 1u] == '*') {
            at += 2u;
            while (at + 1u < length
                   && !(text[at] == '*' && text[at + 1u] == '/')) at++;
            if (at + 1u >= length) return false;
            at += 2u;
            continue;
        }
        unsigned char value = (unsigned char) text[at++];
        if (value == '\'' || value == '"' || value == '(' || value == ')'
            || value == ';' || value == ':') return false;
        if (used + 1u >= capacity) return false;
        normalized[used++] = (char) tolower(value);
    }
    normalized[used] = '\0';
    static const char suffix[] = "!important";
    size_t suffix_length = sizeof(suffix) - 1u;
    *important = used >= suffix_length
        && memcmp(normalized + used - suffix_length,
                  suffix, suffix_length) == 0;
    if (*important) {
        used -= suffix_length;
        normalized[used] = '\0';
    }
    return used != 0;
}

static bool reader_css_value_is_any(const char *value,
                                    const char *const *wanted,
                                    size_t wanted_count)
{
    for (size_t i = 0; i < wanted_count; i++)
        if (strcmp(value, wanted[i]) == 0) return true;
    return false;
}

static bool reader_css_opacity(const char *value, bool *hidden)
{
    if (hidden == NULL) return false;
    static const char *const visible_keywords[] = {
        "initial", "unset", "revert", "revert-layer"
    };
    if (reader_css_value_is_any(
            value, visible_keywords,
            sizeof(visible_keywords) / sizeof(visible_keywords[0]))) {
        *hidden = false;
        return true;
    }
    size_t at = 0;
    bool negative = value[at] == '-';
    if (value[at] == '+' || value[at] == '-') at++;
    bool digit = false;
    bool dot = false;
    bool zero = true;
    for (; value[at] != '\0'; at++) {
        if (value[at] == '%' && value[at + 1u] == '\0') break;
        if (value[at] == '.') {
            if (dot) return false;
            dot = true;
            continue;
        }
        if (!isdigit((unsigned char) value[at])) return false;
        if (value[at] != '0') zero = false;
        digit = true;
    }
    if (!digit) return false;
    /* CSS clamps an admitted negative <alpha-value> to zero. */
    *hidden = zero || negative;
    return true;
}

static void reader_inline_visibility_update(ReaderInlineVisibility *state,
                                            bool hidden, bool important)
{
    if (state == NULL) return;
    if (!state->seen || important || !state->important) {
        state->seen = true;
        state->hidden = hidden;
        state->important = important;
    }
}

static bool reader_inline_style_hidden(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *style = document_attribute(node, "style", &length);
    if (style == NULL || length == 0) return false;
    if (length > READER_INLINE_STYLE_SCAN_LIMIT)
        length = READER_INLINE_STYLE_SCAN_LIMIT;
    ReaderInlineVisibility display = {0};
    ReaderInlineVisibility visibility = {0};
    ReaderInlineVisibility opacity = {0};
    for (size_t at = 0; at < length;) {
        size_t start = at;
        size_t colon = SIZE_MAX;
        unsigned char quote = 0;
        unsigned int parentheses = 0;
        bool escaped = false;
        bool comment = false;
        for (; at < length; at++) {
            unsigned char value = (unsigned char) style[at];
            if (comment) {
                if (value == '*' && at + 1u < length
                    && style[at + 1u] == '/') {
                    comment = false;
                    at++;
                }
                continue;
            }
            if (quote != 0) {
                if (escaped) escaped = false;
                else if (value == '\\') escaped = true;
                else if (value == quote) quote = 0;
                continue;
            }
            if (value == '/' && at + 1u < length
                && style[at + 1u] == '*') {
                comment = true;
                at++;
            } else if (value == '\'' || value == '"') {
                quote = value;
            } else if (value == '(') {
                if (parentheses != UINT_MAX) parentheses++;
            } else if (value == ')' && parentheses != 0) {
                parentheses--;
            } else if (value == ':' && parentheses == 0
                       && colon == SIZE_MAX) {
                colon = at;
            } else if (value == ';' && parentheses == 0) {
                break;
            }
        }
        size_t end = at;
        if (at < length) at++;
        if (colon == SIZE_MAX || colon <= start || colon >= end) continue;
        char value[40];
        bool important = false;
        if (!reader_css_simple_value(
                style + colon + 1u, end - colon - 1u,
                value, sizeof(value), &important)) continue;
        if (reader_css_name_is(style + start, colon - start, "display")) {
            static const char *const visible_values[] = {
                "block", "inline", "inline-block", "inlineblock",
                "flex", "inline-flex", "inlineflex", "grid",
                "inline-grid", "inlinegrid", "table", "contents",
                "list-item", "listitem", "flow-root", "flowroot",
                "initial", "unset", "revert", "revert-layer"
            };
            if (strcmp(value, "none") == 0) {
                reader_inline_visibility_update(
                    &display, true, important);
            } else if (reader_css_value_is_any(
                           value, visible_values,
                           sizeof(visible_values)
                               / sizeof(visible_values[0]))) {
                reader_inline_visibility_update(
                    &display, false, important);
            }
        } else if (reader_css_name_is(
                       style + start, colon - start, "visibility")) {
            static const char *const visible_values[] = {
                "visible", "initial", "unset", "revert", "revert-layer"
            };
            if (strcmp(value, "hidden") == 0
                || strcmp(value, "collapse") == 0) {
                reader_inline_visibility_update(
                    &visibility, true, important);
            } else if (reader_css_value_is_any(
                           value, visible_values,
                           sizeof(visible_values)
                               / sizeof(visible_values[0]))) {
                reader_inline_visibility_update(
                    &visibility, false, important);
            }
        } else if (reader_css_name_is(
                       style + start, colon - start, "opacity")) {
            bool hidden = false;
            if (reader_css_opacity(value, &hidden))
                reader_inline_visibility_update(
                    &opacity, hidden, important);
        }
    }
    return (display.seen && display.hidden)
        || (visibility.seen && visibility.hidden)
        || (opacity.seen && opacity.hidden);
}

static lxb_dom_node_t *reader_next_within(lxb_dom_node_t *node,
                                          lxb_dom_node_t *boundary);

static bool reader_attribute_is_ci(lxb_dom_node_t *node, const char *name,
                                   const char *wanted)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    return value != NULL && length == strlen(wanted)
        && strncasecmp(value, wanted, length) == 0;
}

/* Collapsed disclosure content: a region the author hid with the `hidden`
   attribute until the reader opens it, either `hidden=until-found` or the
   WAI-ARIA disclosure pattern, where the control just before the region names
   it in aria-controls and reports aria-expanded="false" (MediaWiki's mobile
   sections hold almost all of an article this way). Reader and Basic retire
   the page's scripts, so the control could never open it there; both keep
   the content instead. The control search is bounded to 64 nodes of the
   immediately preceding element. */
static bool reader_collapsed_disclosure(lxb_dom_node_t *node)
{
    /* The caller has seen the attribute; a bare `hidden` has no value. */
    size_t length = 0;
    const char *hidden = document_attribute(node, "hidden", &length);
    if (hidden != NULL && length == sizeof("until-found") - 1u
        && strncasecmp(hidden, "until-found", length) == 0) return true;
    size_t id_length = 0;
    const char *id = document_attribute(node, "id", &id_length);
    if (id == NULL || id_length == 0u) return false;
    lxb_dom_node_t *previous = node->prev;
    while (previous != NULL && previous->type != LXB_DOM_NODE_TYPE_ELEMENT)
        previous = previous->prev;
    lxb_dom_node_t *at = previous;
    for (size_t visited = 0; at != NULL && visited < 64u;
         visited++, at = reader_next_within(at, previous)) {
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT
            || !reader_attribute_is_ci(at, "aria-expanded", "false"))
            continue;
        size_t controls_length = 0;
        const char *controls = document_attribute(
            at, "aria-controls", &controls_length);
        for (size_t token = 0; controls != NULL && token < controls_length;) {
            while (token < controls_length
                   && isspace((unsigned char) controls[token])) token++;
            size_t start = token;
            while (token < controls_length
                   && !isspace((unsigned char) controls[token])) token++;
            if (token - start == id_length
                && memcmp(controls + start, id, id_length) == 0)
                return true;
        }
    }
    return false;
}

static bool reader_hidden_attributes(lxb_dom_node_t *node);

static bool reader_hidden_element(lxb_dom_node_t *node)
{
    if (reader_tag_classes(node) & READER_TAG_HIDDEN) return true;
    return reader_hidden_attributes(node);
}

/* A document parsed with scripting disabled (a script-free load, such as
   Basic view by default) has <noscript> content parsed as markup and
   rendered, as in any browser with scripts off: often the page's only
   full-size images. Reader and Basic view keep it there; everywhere else
   it stays hidden, as the page itself hides it. */
static bool reader_hidden_element_in(const PocDocument *document,
                                     lxb_dom_node_t *node)
{
    if (document != NULL && document->noscript_rendered
        && document_node_is_tag(node, LXB_TAG_NOSCRIPT))
        return reader_hidden_attributes(node);
    return reader_hidden_element(node);
}

static bool reader_hidden_attributes(lxb_dom_node_t *node)
{
    size_t length = 0;
    if (reader_has_attribute(node, "hidden")
        && !reader_collapsed_disclosure(node)) return true;
    const char *aria_hidden = document_attribute(node, "aria-hidden", &length);
    if (aria_hidden != NULL && length == 4u
        && strncasecmp(aria_hidden, "true", 4u) == 0) return true;
    /* The style fallback can deliberately reveal a useful server-rendered
       html/body shell after failed hydration. Do not countermand that policy
       here; inline visibility only filters descendant duplicates. */
    if (document_node_is_tag(node, LXB_TAG_HTML) || document_node_is_tag(node, LXB_TAG_BODY))
        return false;
    if (reader_has_attribute(node, "inert")) return true;
    if (document_node_is_tag(node, LXB_TAG_DIALOG)
        && !reader_has_attribute(node, "open")) return true;
    return reader_inline_style_hidden(node);
}

static bool reader_attribute_has_any_token(
    lxb_dom_node_t *node, const char *name,
    const char *const *wanted, size_t wanted_count)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    for (size_t at = 0; value != NULL && at < length;) {
        while (at < length && isspace((unsigned char) value[at])) at++;
        size_t start = at;
        while (at < length && !isspace((unsigned char) value[at])) at++;
        for (size_t i = 0; i < wanted_count; i++) {
            size_t wanted_length = strlen(wanted[i]);
            if (at - start == wanted_length
                && strncasecmp(
                    value + start, wanted[i], wanted_length) == 0)
                return true;
        }
    }
    return false;
}

static bool reader_header_is_link_masthead(lxb_dom_node_t *node)
{
    if (!document_node_is_tag(node, LXB_TAG_HEADER)) return false;
    /* A linked-logo masthead remains page chrome even when an author puts
       the entire page inside main. Do not mistake a byline/title header for
       it: accept only a small tree of links, images and neutral wrappers. */
    size_t links = 0, visited = 0;
    lxb_dom_node_t *part = node->first_child;
    bool linked_masthead = true;
    for (; part != NULL && visited < READER_PART_SCAN_LIMIT;
         part = reader_next_within(part, node), visited++) {
        if (document_node_is_tag(part, LXB_TAG_A)) links++;
        else if (part->type == LXB_DOM_NODE_TYPE_ELEMENT
                 && !document_node_is_tag(part, LXB_TAG_IMG)
                 && !document_node_is_tag(part, LXB_TAG_DIV)
                 && !document_node_is_tag(part, LXB_TAG_SPAN)
                 && !document_node_is_tag(part, LXB_TAG_PICTURE)
                 && !document_node_is_tag(part, LXB_TAG_SOURCE)) {
            linked_masthead = false;
            break;
        } else if (part->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(part, &length);
            if (reader_visible_text_bytes(text, length) != 0) {
                linked_masthead = false;
                break;
            }
        }
    }
    return linked_masthead && part == NULL && links >= 2u;
}

static bool reader_basic_navigation_header(lxb_dom_node_t *node)
{
    if (!document_node_is_tag(node, LXB_TAG_HEADER)) return false;
    /* A page-level navigation shell may be inside main. Keep article and
       section headers expanded, and never classify a title/prose header by
       its link count alone. No site names or author class names are used. */
    lxb_dom_node_t *ancestor = node->parent;
    size_t depth = 0;
    for (; ancestor != NULL && depth < READER_EXTRACT_DEPTH_LIMIT;
         ancestor = ancestor->parent, depth++) {
        if (document_node_is_tag(ancestor, LXB_TAG_ARTICLE)
            || document_node_is_tag(ancestor, LXB_TAG_SECTION)) return false;
    }
    if (ancestor != NULL) return false;
    size_t links = 0, visited = 0;
    bool navigation_control = false;
    lxb_dom_node_t *part = node->first_child;
    for (; part != NULL && visited < READER_PART_SCAN_LIMIT; visited++) {
        bool skip = part->type == LXB_DOM_NODE_TYPE_ELEMENT
            && (reader_hidden_element(part) || document_node_is_tag(part, LXB_TAG_SVG)
                || document_node_is_tag(part, LXB_TAG_NAV));
        if (document_node_is_tag(part, LXB_TAG_NAV)) {
            links += 2u;
            navigation_control = true;
        }
        if (!skip) {
            if (document_node_is_tag(part, LXB_TAG_A)) links++;
            if (document_node_is_tag(part, LXB_TAG_BUTTON) || document_node_is_tag(part, LXB_TAG_INPUT)
                || document_node_is_tag(part, LXB_TAG_SELECT)) navigation_control = true;
            if (reader_tag_classes(part) & READER_TAG_CONTENT_BLOCK)
                return false;
            if (part->type == LXB_DOM_NODE_TYPE_TEXT) {
                size_t length = 0;
                const char *text = document_text_data(part, &length);
                if (reader_visible_text_bytes(text, length) != 0u) {
                    bool label = false;
                    lxb_dom_node_t *parent = part->parent;
                    for (size_t at = 0; parent != node && parent != NULL
                         && at < READER_EXTRACT_DEPTH_LIMIT;
                         parent = parent->parent, at++) {
                        if (document_node_is_tag(parent, LXB_TAG_A)
                            || document_node_is_tag(parent, LXB_TAG_BUTTON)
                            || document_node_is_tag(parent, LXB_TAG_LABEL)
                            || document_node_is_tag(parent, LXB_TAG_OPTION)) {
                            label = true;
                            break;
                        }
                    }
                    if (!label) return false;
                }
            }
        }
        if (!skip) {
            part = reader_next_within(part, node);
        } else {
            size_t at = 0;
            while (part != node && part->next == NULL
                   && at++ < READER_EXTRACT_DEPTH_LIMIT) part = part->parent;
            if (at > READER_EXTRACT_DEPTH_LIMIT) return false;
            part = part == node ? NULL : part->next;
        }
    }
    return part == NULL && links >= 2u && navigation_control;
}

static bool reader_header_is_page_chrome(lxb_dom_node_t *node)
{
    if (!document_node_is_tag(node, LXB_TAG_HEADER)) return false;
    if (reader_header_is_link_masthead(node)) return true;
    lxb_dom_node_t *ancestor = node->parent;
    static const char *const content_roles[] = { "article", "main" };
    for (size_t depth = 0; ancestor != NULL && depth < 64u;
         depth++, ancestor = ancestor->parent) {
        if (document_node_is_tag(ancestor, LXB_TAG_ARTICLE)
            || document_node_is_tag(ancestor, LXB_TAG_MAIN)
            || reader_attribute_has_any_token(
                ancestor, "role", content_roles,
                sizeof(content_roles) / sizeof(content_roles[0])))
            return false;
        if (document_node_is_tag(ancestor, LXB_TAG_BODY)) return true;
    }
    /* A malformed or excessively deep ancestry must not let page chrome
       dominate the bounded Reader score. */
    return true;
}

static bool reader_engine_media_marker(
    const PocDocument *document, lxb_dom_node_t *node)
{
    return document_is_declared_video_card(document, node);
}

static bool reader_excluded_region(
    const PocDocument *document, lxb_dom_node_t *node)
{
    if (reader_engine_media_marker(document, node)) return true;
    if ((reader_tag_classes(node) & READER_TAG_CHROME)
        || reader_header_is_page_chrome(node)) return true;
    static const char *const roles[] = {
        "banner", "navigation", "search", "complementary", "contentinfo"
    };
    return reader_attribute_has_any_token(
        node, "role", roles, sizeof(roles) / sizeof(roles[0]));
}

static bool reader_document_has_video_element(PocDocument *document)
{
    lxb_dom_node_t *body = document_body_node(document);
    if (body == NULL) return false;
    lxb_dom_node_t *node = body;
    lxb_dom_node_t *boundary = body->parent;
    size_t visited = 0u;
    while (node != NULL && node != boundary && visited++ < READER_NODE_LIMIT) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && document_node_is_tag(node, LXB_TAG_VIDEO)
            && !document_is_declared_video_card(document, node)) return true;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != boundary && node->next == NULL)
            node = node->parent;
        node = node == NULL || node == boundary ? NULL : node->next;
    }
    return false;
}

static bool reader_primary_media_element(lxb_dom_node_t *node)
{
    if (!document_node_is_tag(node, LXB_TAG_VIDEO) && !document_node_is_tag(node, LXB_TAG_AUDIO))
        return false;
    size_t length = 0;
    const char *source = document_attribute(node, "src", &length);
    while (source != NULL && length != 0
           && isspace((unsigned char) source[0])) {
        source++;
        length--;
    }
    while (length != 0 && isspace((unsigned char) source[length - 1u]))
        length--;
    if (source != NULL && length != 0) return true;
    for (lxb_dom_node_t *child = node->first_child;
         child != NULL; child = child->next) {
        if (!document_node_is_tag(child, LXB_TAG_SOURCE)) continue;
        source = document_attribute(child, "src", &length);
        while (source != NULL && length != 0
               && isspace((unsigned char) source[0])) {
            source++;
            length--;
        }
        while (length != 0 && isspace((unsigned char) source[length - 1u]))
            length--;
        if (source != NULL && length != 0) return true;
    }
    return false;
}

static bool reader_head_media_hint(lxb_dom_node_t *node)
{
    if (document_node_is_tag(node, LXB_TAG_META)) {
        size_t property_length = 0, content_length = 0;
        const char *property = document_attribute(
            node, "property", &property_length);
        const char *content = document_attribute(
            node, "content", &content_length);
        return property != NULL && content != NULL
            && reader_slice_contains_ci(
                property, property_length, "og:type")
            && reader_slice_contains_ci(content, content_length, "video");
    }
    if (!document_node_is_tag(node, LXB_TAG_SCRIPT)) return false;
    size_t type_length = 0;
    const char *type = document_attribute(node, "type", &type_length);
    if (type == NULL
        || !reader_slice_contains_ci(type, type_length, "ld+json")) {
        return false;
    }
    size_t inspected = 0;
    for (lxb_dom_node_t *child = node->first_child;
         child != NULL && inspected < 4096u; child = child->next) {
        if (child->type != LXB_DOM_NODE_TYPE_TEXT) continue;
        size_t length = 0;
        const char *text = document_text_data(child, &length);
        if (length > 4096u - inspected) length = 4096u - inspected;
        if (reader_slice_contains_ci(text, length, "videoobject")) return true;
        inspected += length;
    }
    return false;
}

static lxb_dom_node_t *reader_next_within(lxb_dom_node_t *node,
                                          lxb_dom_node_t *boundary)
{
    if (node == NULL) return NULL;
    if (node->first_child != NULL) return node->first_child;
    while (node != NULL && node != boundary) {
        if (node->next != NULL) return node->next;
        node = node->parent;
    }
    return NULL;
}

static bool reader_document_head_media_hint(const PocDocument *document)
{
    if (document == NULL || document->html == NULL) return false;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *head = NULL;
    lxb_dom_node_t *node = root;
    for (size_t visited = 0; node != NULL && visited < 64u; visited++) {
        if (document_node_is_tag(node, LXB_TAG_HEAD)) {
            head = node;
            break;
        }
        node = reader_next_within(node, root);
    }
    if (head == NULL) return false;
    node = head->first_child;
    for (size_t visited = 0; node != NULL && visited < 512u; visited++) {
        if (reader_head_media_hint(node)) return true;
        node = reader_next_within(node, head);
    }
    return false;
}

static bool reader_extract_grow(ReaderExtractBuffer *output, size_t needed)
{
    if (needed <= output->capacity) return true;
    if (needed > output->byte_limit) return false;
    size_t next = output->capacity;
    while (next < needed)
        next = next > output->byte_limit / 2u ? output->byte_limit : next * 2u;
    /* Optional growth never becomes a counted allocation failure: check the
       room first (with slack for the allocator header). */
    if (budget_remaining(output->budget) < next - output->capacity + 64u)
        return false;
    char *grown = budget_realloc_category(
        output->budget, BUDGET_CATEGORY_DOM, output->data, next);
    if (grown == NULL) return false;
    output->data = grown;
    output->capacity = next;
    return true;
}

static bool reader_extract_append(ReaderExtractBuffer *output,
                                  const char *text, size_t length)
{
    if (output == NULL || text == NULL) return false;
    size_t limit = output->tail_mode
        ? output->byte_limit : output->content_limit;
    if (output->length >= limit
        || length > limit - output->length - 1u) {
        if (!output->tail_mode) output->truncated = true;
        return false;
    }
    /* Content appends keep the tail reserve allocated, so the closing tags
       and notice after a cut never need to grow the buffer. A refused growth
       ends the view at this balanced prefix, like the byte bound. */
    size_t needed = output->length + length + 1u;
    if (!output->tail_mode) {
        needed += READER_EXTRACT_TAIL_RESERVE;
        if (needed > output->byte_limit) needed = output->byte_limit;
    }
    if (!reader_extract_grow(output, needed)) {
        if (!output->tail_mode) output->truncated = true;
        return false;
    }
    memcpy(output->data + output->length, text, length);
    output->length += length;
    output->data[output->length] = '\0';
    return true;
}

_Static_assert(READER_EXTRACT_NODE_CEILING == READER_EXTRACT_NODE_CEILING_PUBLIC,
               "extracted-view node ceiling diverged");

size_t reader_extract_node_bound(const Budget *budget)
{
    size_t remaining = budget == NULL ? 0u : budget_remaining(budget);
    size_t room = remaining > READER_EXTRACT_RESERVE_BYTES
        ? remaining - READER_EXTRACT_RESERVE_BYTES : 0u;
    size_t extra = room / READER_EXTRACT_NODE_COST;
    if (extra > READER_EXTRACT_NODE_CEILING - READER_EXTRACT_NODE_FLOOR)
        extra = READER_EXTRACT_NODE_CEILING - READER_EXTRACT_NODE_FLOOR;
    return READER_EXTRACT_NODE_FLOOR + extra;
}

/* Fix one preparation's emitted bounds from the budget's free room and
   allocate the initial markup buffer. */
static bool reader_extract_begin(ReaderExtractBuffer *output,
                                 PocDocument *document, bool basic_mode)
{
    *output = (ReaderExtractBuffer) {
        .document = document,
        .budget = document->budget,
        .next_cooperate_at = READER_TEXT_WORK_SLICE,
        .next_node_cooperate_at = READER_NODE_WORK_SLICE,
        .basic_mode = basic_mode
    };
    output->node_limit = reader_extract_node_bound(document->budget);
    size_t bytes = output->node_limit * READER_EXTRACT_BYTES_PER_NODE;
    if (bytes < READER_EXTRACT_BYTE_FLOOR) bytes = READER_EXTRACT_BYTE_FLOOR;
    if (bytes > READER_EXTRACT_BYTE_CEILING)
        bytes = READER_EXTRACT_BYTE_CEILING;
    output->byte_limit = bytes;
    output->content_limit = bytes - READER_EXTRACT_TAIL_RESERVE;
    output->data = budget_malloc_category(
        document->budget, BUDGET_CATEGORY_DOM, READER_EXTRACT_INITIAL_BYTES);
    if (output->data == NULL) return false;
    output->capacity = READER_EXTRACT_INITIAL_BYTES;
    output->data[0] = '\0';
    return true;
}

static bool reader_extract_literal(ReaderExtractBuffer *output,
                                   const char *text)
{
    return reader_extract_append(output, text, strlen(text));
}

static bool reader_extract_escaped(ReaderExtractBuffer *output,
                                   const char *text, size_t length,
                                   bool attribute, bool *meaningful)
{
    if (output == NULL || (text == NULL && length != 0)) return false;
    if (meaningful != NULL) *meaningful = false;
    size_t at = 0;
    while (at < length) {
        size_t until_checkpoint = output->next_cooperate_at
            > output->escaped_input_bytes
            ? output->next_cooperate_at - output->escaped_input_bytes
            : READER_TEXT_WORK_SLICE;
        size_t chunk = length - at;
        if (chunk > until_checkpoint) chunk = until_checkpoint;
        size_t end = at + chunk;
        size_t run = at;
        for (size_t i = at; i < end; i++) {
            if (meaningful != NULL
                && !isspace((unsigned char) text[i])) *meaningful = true;
            const char *escape = NULL;
            switch ((unsigned char) text[i]) {
            case '&': escape = "&amp;"; break;
            case '<': escape = "&lt;"; break;
            case '>': escape = "&gt;"; break;
            case '"': if (attribute) escape = "&quot;"; break;
            default: break;
            }
            if (escape == NULL) continue;
            if (i != run
                && !reader_extract_append(output, text + run, i - run))
                return false;
            if (!reader_extract_literal(output, escape)) return false;
            run = i + 1u;
        }
        if (end != run
            && !reader_extract_append(output, text + run, end - run))
            return false;
        output->escaped_input_bytes += chunk;
        at = end;
        if (output->escaped_input_bytes >= output->next_cooperate_at) {
            if (!tilefinch_platform_cooperate(
                    "reader-extract", output->escaped_input_bytes))
                return false;
            if (output->next_cooperate_at
                > SIZE_MAX - READER_TEXT_WORK_SLICE) {
                output->next_cooperate_at = SIZE_MAX;
            } else {
                output->next_cooperate_at += READER_TEXT_WORK_SLICE;
            }
        }
    }
    return true;
}

static bool reader_extract_declared_video(
    ReaderExtractBuffer *output, const MediaDeclaredVideo *declared)
{
    if (output == NULL || declared == NULL
        || (declared->media_url[0] == '\0'
            && declared->embed_url[0] == '\0')) return false;
    if (!reader_extract_literal(
            output,
            "<video controls data-tilefinch-declared-media-card=reader "
            "style=\"display:block;width:100%;height:135px;max-height:50vh;"
            "box-sizing:border-box;margin:8px 0;border:2px solid #547696;"
            "border-radius:8px;background:#162431\" aria-label=\""))
        return false;
    const char *label = declared->title[0] == '\0'
        ? "Play declared video in Tilefinch" : declared->title;
    if (!reader_extract_escaped(
            output, label, strlen(label), true, NULL)
        || !reader_extract_literal(output, "\"")) return false;
    if (declared->thumbnail_url[0] != '\0') {
        if (!reader_extract_literal(output, " poster=\"")
            || !reader_extract_escaped(
                output, declared->thumbnail_url,
                strlen(declared->thumbnail_url), true, NULL)
            || !reader_extract_literal(output, "\"")) return false;
    }
    if (declared->duration[0] != '\0') {
        if (!reader_extract_literal(
                output, " data-tilefinch-media-duration=\"")
            || !reader_extract_escaped(
                output, declared->duration, strlen(declared->duration),
                true, NULL)
            || !reader_extract_literal(output, "\"")) return false;
    }
    return reader_extract_literal(output, "></video>");
}

static bool reader_attribute_equals_ci_trimmed(
    lxb_dom_node_t *node, const char *name, const char *wanted)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    while (value != NULL && length != 0
           && isspace((unsigned char) value[0])) {
        value++;
        length--;
    }
    while (length != 0
           && isspace((unsigned char) value[length - 1u])) length--;
    size_t wanted_length = strlen(wanted);
    return value != NULL && length == wanted_length
        && strncasecmp(value, wanted, wanted_length) == 0;
}

static bool reader_basic_outside_chrome(lxb_dom_node_t *node)
{
    /* The shortcut must never point inside collapsed navigation or an
       authored disclosure. Ordinary HTML gives a page one main landmark. */
    size_t depth = 0;
    lxb_dom_node_t *at = node->parent;
    for (; at != NULL && depth++ < READER_EXTRACT_DEPTH_LIMIT; at = at->parent) {
        if (document_node_is_tag(at, LXB_TAG_BODY)) return true;
        if (document_node_is_tag(at, LXB_TAG_DETAILS)
            || document_node_is_tag(at, LXB_TAG_NAV)
            || document_node_is_tag(at, LXB_TAG_HEADER)
            || reader_attribute_equals_ci_trimmed(at, "role", "navigation")
            || reader_attribute_equals_ci_trimmed(at, "role", "banner")
            || reader_attribute_equals_ci_trimmed(at, "role", "doc-toc")) return false;
    }
    return false;
}

static bool reader_basic_descends_from(lxb_dom_node_t *node,
                                       lxb_dom_node_t *ancestor,
                                       bool *bounded_out)
{
    lxb_dom_node_t *at = node;
    size_t visited = 0;
    for (; at != NULL && visited++ <= READER_EXTRACT_DEPTH_LIMIT;
         at = at->parent) {
        if (at == ancestor) return true;
    }
    if (at != NULL && bounded_out != NULL) *bounded_out = true;
    return false;
}

/* Preserve the HTML disabled inheritance which the extracted markup would
   otherwise lose when fieldset/optgroup wrappers are flattened. Failure to
   prove the state within a bound omits the control and marks complete Basic
   admission bounded, so no partially actionable clone can be installed. */
static bool reader_basic_effectively_disabled(lxb_dom_node_t *node,
                                               bool *bounded_out)
{
    if (bounded_out != NULL) *bounded_out = false;
    if (reader_has_attribute(node, "disabled")) return true;
    if (document_node_is_tag(node, LXB_TAG_OPTION)) {
        lxb_dom_node_t *at = node == NULL ? NULL : node->parent;
        size_t visited = 0;
        for (; at != NULL && visited++ <= READER_EXTRACT_DEPTH_LIMIT;
             at = at->parent) {
            if ((document_node_is_tag(at, LXB_TAG_OPTGROUP)
                 || document_node_is_tag(at, LXB_TAG_SELECT))
                && reader_has_attribute(at, "disabled")) return true;
            if (document_node_is_tag(at, LXB_TAG_SELECT)) {
                at = NULL;
                break;
            }
        }
        if (at != NULL) {
            if (bounded_out != NULL) *bounded_out = true;
            return true;
        }
    }
    lxb_dom_node_t *at = node == NULL ? NULL : node->parent;
    size_t visited = 0;
    for (; at != NULL && visited++ <= READER_EXTRACT_DEPTH_LIMIT;
         at = at->parent) {
        if (!document_node_is_tag(at, LXB_TAG_FIELDSET)
            || !reader_has_attribute(at, "disabled")) continue;
        lxb_dom_node_t *legend = NULL;
        lxb_dom_node_t *child = at->first_child;
        size_t children_visited = 0;
        for (; child != NULL
               && children_visited++ < READER_BASIC_FORM_SCAN_LIMIT;
             child = child->next) {
            if (document_node_is_tag(child, LXB_TAG_LEGEND)) {
                legend = child;
                break;
            }
        }
        if (legend == NULL && child != NULL) {
            if (bounded_out != NULL) *bounded_out = true;
            return true;
        }
        bool ancestry_bounded = false;
        if (legend != NULL
            && reader_basic_descends_from(
                   node, legend, &ancestry_bounded)) continue;
        if (ancestry_bounded) {
            if (bounded_out != NULL) *bounded_out = true;
            return true;
        }
        return true;
    }
    if (at != NULL) {
        if (bounded_out != NULL) *bounded_out = true;
        return true;
    }
    return false;
}

static bool reader_basic_query_input(lxb_dom_node_t *node,
                                     bool *bounded_out)
{
    if (bounded_out != NULL) *bounded_out = false;
    if (!document_node_is_tag(node, LXB_TAG_INPUT)) return false;
    size_t name_length = 0;
    const char *name = document_attribute(node, "name", &name_length);
    if (name == NULL || name_length == 0) return false;
    size_t type_length = 0;
    const char *type = document_attribute(node, "type", &type_length);
    bool query_type = type == NULL || type_length == 0
        || reader_attribute_equals_ci_trimmed(node, "type", "text")
        || reader_attribute_equals_ci_trimmed(node, "type", "search");
    if (!query_type) return false;
    return !reader_basic_effectively_disabled(node, bounded_out);
}

static bool reader_basic_form_method_get(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *method = document_attribute(node, "method", &length);
    return method == NULL || length == 0
        || reader_attribute_equals_ci_trimmed(node, "method", "get");
}

static bool reader_basic_control_has_own_label(lxb_dom_node_t *node,
                                               bool *bounded_out)
{
    if (bounded_out != NULL) *bounded_out = false;
    size_t length = 0;
    const char *label = document_attribute(node, "aria-label", &length);
    if (label != NULL && length != 0) return true;
    label = document_attribute(node, "placeholder", &length);
    if (label != NULL && length != 0) return true;
    lxb_dom_node_t *at = node == NULL ? NULL : node->parent;
    size_t visited = 0;
    for (; at != NULL && visited++ <= READER_EXTRACT_DEPTH_LIMIT;
         at = at->parent) {
        if (document_node_is_tag(at, LXB_TAG_LABEL)) return true;
        if (document_node_is_tag(at, LXB_TAG_FORM)) break;
    }
    if (at != NULL && !document_node_is_tag(at, LXB_TAG_FORM)
        && bounded_out != NULL) *bounded_out = true;
    return false;
}

static bool reader_basic_label_targets(
    lxb_dom_node_t *label, const char *id, size_t id_length)
{
    if (!document_node_is_tag(label, LXB_TAG_LABEL) || id == NULL || id_length == 0)
        return false;
    size_t for_length = 0;
    const char *for_value = document_attribute(label, "for", &for_length);
    return for_value != NULL && for_length == id_length
        && memcmp(for_value, id, id_length) == 0;
}

/* Admit a form by authored semantics, never by button text or click-handler
   guesses. The scan is constant-storage and bounded independently from the
   complete-document extractor. */
static bool reader_basic_form_admitted(lxb_dom_node_t *form,
                                       bool *bounded_out)
{
    if (bounded_out != NULL) *bounded_out = false;
    if (!document_node_is_tag(form, LXB_TAG_FORM)
        || !reader_basic_form_method_get(form)) return false;
    size_t label_length = 0;
    const char *form_label = document_attribute(
        form, "aria-label", &label_length);
    bool form_is_search = form_label != NULL && label_length != 0;
    if (!form_is_search) {
        size_t role_length = 0;
        const char *role = document_attribute(form, "role", &role_length);
        form_is_search = role != NULL && role_length == 6u
            && strncasecmp(role, "search", 6u) == 0;
    }
    lxb_dom_node_t *query = NULL;
    lxb_dom_node_t *node = form->first_child;
    size_t visited = 0;
    for (; node != NULL && visited++ < READER_BASIC_FORM_SCAN_LIMIT;) {
        bool disabled_scan_bounded = false;
        if (reader_basic_query_input(node, &disabled_scan_bounded)) {
            query = node;
            break;
        }
        if (disabled_scan_bounded) {
            if (bounded_out != NULL) *bounded_out = true;
            return false;
        }
        node = reader_next_within(node, form);
    }
    if (query == NULL) {
        /* A declared search must not silently disappear. A large generic
           filter with no recognized query can stay inert: the extractor
           still keeps its prose and links, and reports dropped controls. */
        if (form_is_search && node != NULL && bounded_out != NULL)
            *bounded_out = true;
        return false;
    }
    bool label_scan_bounded = false;
    if (form_is_search
        || reader_basic_control_has_own_label(
               query, &label_scan_bounded))
        return true;
    if (label_scan_bounded) {
        if (bounded_out != NULL) *bounded_out = true;
        return false;
    }
    size_t id_length = 0;
    const char *id = document_attribute(query, "id", &id_length);
    /* No label outside the field's ancestors can target a missing ID.
       Refusing the view at the label-scan cap would lose unrelated links
       and prose even though this form was already known to be inert. */
    if (id == NULL || id_length == 0u) return false;
    node = form->first_child;
    visited = 0;
    for (; node != NULL && visited++ < READER_BASIC_FORM_SCAN_LIMIT;) {
        if (reader_basic_label_targets(node, id, id_length)) return true;
        node = reader_next_within(node, form);
    }
    if (node != NULL && bounded_out != NULL) *bounded_out = true;
    return false;
}

static bool reader_basic_submit_button(lxb_dom_node_t *node)
{
    if (!document_node_is_tag(node, LXB_TAG_BUTTON)) return false;
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    return type == NULL || length == 0
        || reader_attribute_equals_ci_trimmed(node, "type", "submit");
}

static bool reader_basic_form_control(lxb_dom_node_t *node,
                                      bool *bounded_out)
{
    if (bounded_out != NULL) *bounded_out = false;
    if (reader_basic_effectively_disabled(node, bounded_out)) return false;
    if (document_node_is_tag(node, LXB_TAG_INPUT)) {
        size_t length = 0;
        const char *type = document_attribute(node, "type", &length);
        return type == NULL || length == 0
            || reader_attribute_equals_ci_trimmed(node, "type", "text")
            || reader_attribute_equals_ci_trimmed(node, "type", "search")
            || reader_attribute_equals_ci_trimmed(node, "type", "hidden")
            || reader_attribute_equals_ci_trimmed(node, "type", "submit");
    }
    if (document_node_is_tag(node, LXB_TAG_SELECT)) {
        /* The Basic projection currently retains one selected option and its
           controller serializes one value. Refuse a multiple-select at the
           complete-extraction boundary rather than silently changing its
           successful-controls semantics. */
        if (reader_has_attribute(node, "multiple")) {
            if (bounded_out != NULL) *bounded_out = true;
            return false;
        }
        size_t option_count = 0;
        size_t visited = 0;
        lxb_dom_node_t *at = node->first_child;
        for (; at != NULL && visited++ < READER_BASIC_SELECT_SCAN_LIMIT;
             at = reader_next_within(at, node)) {
            if (document_node_is_tag(at, LXB_TAG_OPTION)
                && ++option_count > READER_BASIC_SELECT_OPTION_LIMIT) {
                if (bounded_out != NULL) *bounded_out = true;
                return false;
            }
        }
        if (at != NULL) {
            if (bounded_out != NULL) *bounded_out = true;
            return false;
        }
        return true;
    }
    return document_node_is_tag(node, LXB_TAG_OPTION)
        || document_node_is_tag(node, LXB_TAG_TEXTAREA)
        || reader_basic_submit_button(node);
}

static const char *reader_extract_tag(lxb_dom_node_t *node,
                                      bool basic_mode,
                                      bool admitted_form,
                                      bool basic_control_safe)
{
    unsigned classes = reader_tag_classes(node);
    /* The element's own (static, lower-case) name, as the old name table
       returned it. */
    const char *name = (classes & (READER_TAG_EXTRACT
                                   | READER_TAG_EXTRACT_BASIC)) != 0
        ? (const char *) lxb_tag_name_by_id(node->local_name, NULL) : NULL;
    if (classes & READER_TAG_EXTRACT) return name;
    if (basic_mode && (classes & READER_TAG_EXTRACT_BASIC)) {
        if (document_node_is_tag(node, LXB_TAG_FORM))
            return admitted_form ? "form" : NULL;
        if (document_node_is_tag(node, LXB_TAG_LABEL))
            return admitted_form ? "label" : NULL;
        if (classes & READER_TAG_FORM_CONTROL)
            return admitted_form && basic_control_safe ? name : NULL;
        return name;
    }
    return NULL;
}

static bool reader_extract_attribute(ReaderExtractBuffer *output,
                                     lxb_dom_node_t *node,
                                     const char *name)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    if (value == NULL || length == 0) return true;
    return reader_extract_append(output, " ", 1u)
        && reader_extract_literal(output, name)
        && reader_extract_literal(output, "=\"")
        && reader_extract_escaped(output, value, length, true, NULL)
        && reader_extract_append(output, "\"", 1u);
}

/* Live form values are DOM properties, so they deliberately do not rewrite
   the authored content attribute. Basic is a one-time native projection,
   however, and must snapshot the value visible at the moment it is prepared.
   Keep this separate from reader_extract_attribute so an explicitly empty
   live value still emits value="" rather than falling back to the authored
   default when the extracted markup is parsed. */
static bool reader_extract_value_attribute(ReaderExtractBuffer *output,
                                           const char *name,
                                           const char *value,
                                           size_t length)
{
    return output != NULL && name != NULL && value != NULL
        && reader_extract_append(output, " ", 1u)
        && reader_extract_literal(output, name)
        && reader_extract_literal(output, "=\"")
        && reader_extract_escaped(output, value, length, true, NULL)
        && reader_extract_append(output, "\"", 1u);
}

static bool reader_extract_boolean_attribute(ReaderExtractBuffer *output,
                                             lxb_dom_node_t *node,
                                             const char *name);

static bool reader_extract_option_selected(ReaderExtractBuffer *output,
                                           lxb_dom_node_t *node)
{
    size_t marker_length = 0;
    const char *marker = document_attribute(
        node, "data-tilefinch-option-selected", &marker_length);
    /* Keep authored selected as the extracted control's reset default, then
       project the current property through the same bounded marker consumed
       by layout and native form submission. The live marker is authoritative
       even when false. Malformed source markers follow those consumers'
       fail-soft unselected interpretation and are normalized rather than
       copied verbatim. */
    if (!reader_extract_boolean_attribute(output, node, "selected"))
        return false;
    if (marker == NULL) return true;
    bool selected = marker_length == 4u
        && memcmp(marker, "true", 4u) == 0;
    return reader_extract_value_attribute(
        output, "data-tilefinch-option-selected",
        selected ? "true" : "false", selected ? 4u : 5u);
}

static bool reader_extract_prefixed_anchor_attribute(
    ReaderExtractBuffer *output, lxb_dom_node_t *node, const char *name,
    bool count_mapping, bool *mapped_out)
{
    if (mapped_out != NULL) *mapped_out = false;
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    if (value == NULL || length == 0) return true;
    if (length > READER_ANCHOR_VALUE_LIMIT) {
        output->bounded_out = true;
        return true;
    }
    if (!reader_extract_append(output, " ", 1u)
        || !reader_extract_literal(output, name)
        || !reader_extract_literal(output, "=\"")
        || !reader_extract_literal(output, READER_EXTRACTED_ANCHOR_PREFIX)
        || !reader_extract_escaped(output, value, length, true, NULL)
        || !reader_extract_append(output, "\"", 1u)) return false;
    if (count_mapping && output->mapped_anchors != UINT16_MAX)
        output->mapped_anchors++;
    if (mapped_out != NULL) *mapped_out = true;
    return true;
}

static bool reader_static_href(const char *href, size_t length, bool has_base)
{
    if (href == NULL) return false;
    while (length != 0u && isspace((unsigned char) *href)) {
        href++;
        length--;
    }
    while (length != 0u && isspace((unsigned char) href[length - 1u]))
        length--;
    /* An empty href or bare hash commonly needs a script. A base URL can
       give either a real destination. */
    if (!has_base && (length == 0u || (length == 1u && href[0] == '#')))
        return false;
    return length < sizeof("javascript:") - 1u
        || strncasecmp(href, "javascript:", sizeof("javascript:") - 1u) != 0;
}

bool reader_layout_has_static_content(const LayoutDocument *layout)
{
    /* Probe only on recovery, without allocating another tree. Hit regions
       survive opacity:0, so also look for paint at a content link. Bound
       the candidate set instead of rescanning the commands per link. */
    const LinkRegion *links[4];
    size_t count = 0;
    for (size_t i = 0; i < layout->link_count && count < 4u; i++) {
        const LinkRegion *link = &layout->links[i];
        if (link->node && !link->pointer_transparent && !link->stretched
            && link->width > 0 && link->height > 0
            && reader_static_href(link->url, link->url_length, false)
            && reader_basic_outside_chrome(link->node))
            links[count++] = link;
    }
    if (!count) return false;
    uint32_t bytes = 0;
    bool painted_link = false;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *c = &layout->commands[i];
        if (c->opacity_scale == 0 || c->width <= 0 || c->height <= 0
            || c->x >= layout->viewport.css_width || c->y >= layout->height
            || (int64_t)c->x + c->width <= 0 || (int64_t)c->y + c->height <= 0)
            continue;
        if (c->type == DRAW_TEXT && !draw_command_is_text_shadow(c)) {
            if (bytes < 64u)
                bytes = reader_add_u32(bytes, reader_visible_text_bytes(
                    c->text, c->text_length));
        } else if (c->type != DRAW_IMAGE || !c->image) continue;
        for (size_t j = 0; !painted_link && j < count; j++) {
            const LinkRegion *link = links[j];
            painted_link = c->x < (int64_t)link->x + link->width
                && c->y < (int64_t)link->y + link->height
                && link->x < (int64_t)c->x + c->width
                && link->y < (int64_t)c->y + c->height;
        }
        if (bytes >= 64u && painted_link) return true;
    }
    return false;
}

static bool reader_extract_href(ReaderExtractBuffer *output,
                                lxb_dom_node_t *node)
{
    if (output->basic_mode) {
        size_t length = 0;
        const char *href = document_attribute(node, "href", &length);
        if (!reader_static_href(href, length,
                                output->document->base_href_snapshot != NULL))
            return true;
    }
    /* Keep the authored URL in history. While an extracted presentation is
       active the native fragment resolver prefers the prefixed clone target,
       then falls back to the raw id/name. */
    return reader_extract_attribute(output, node, "href");
}

static bool reader_extract_boolean_attribute(ReaderExtractBuffer *output,
                                             lxb_dom_node_t *node,
                                             const char *name)
{
    if (!reader_has_attribute(node, name)) return true;
    return reader_extract_append(output, " ", 1u)
        && reader_extract_literal(output, name);
}

static void reader_extract_rewind(ReaderExtractBuffer *output,
                                  size_t checkpoint)
{
    if (output == NULL || checkpoint > output->length) return;
    output->length = checkpoint;
    output->data[checkpoint] = '\0';
}

static bool reader_extract_separator(ReaderExtractBuffer *output)
{
    if (output == NULL || output->length == 0
        || isspace((unsigned char) output->data[output->length - 1u]))
        return true;
    return reader_extract_append(output, " ", 1u);
}

/* Basic view's line model: tags that start and end a line of their own. */
static bool reader_basic_block_tag(const char *tag)
{
    static const char *const tags[] = {
        "p", "div", "li", "ul", "ol", "dl", "dt", "dd", "h1", "h2", "h3",
        "h4", "h5", "h6", "header", "footer", "section", "article", "aside",
        "main", "nav", "details", "summary", "table", "tr", "td", "th",
        "thead", "tbody", "tfoot", "caption", "blockquote", "figure",
        "figcaption", "pre", "hr", "br", "form", "fieldset", "legend",
        "address", "hgroup", "center", "dialog", "menu"
    };
    if (tag == NULL) return false;
    for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++)
        if (strcmp(tag, tags[i]) == 0) return true;
    return false;
}

static const LayoutNodeBox *reader_source_box(
    const ReaderExtractBuffer *output, lxb_dom_node_t *node)
{
    if (output->source_layout == NULL) return NULL;
    for (; node != NULL; node = node->parent) {
        const LayoutNodeBox *box =
            layout_box_for_node(output->source_layout, node);
        if (box != NULL) return box;
    }
    return NULL;
}

/* The original layout's paint of the text at AT, or NULL when it painted
   none there. Text is looked up in document order, which is nearly paint
   order, so a search goes on from the last one found and rarely has to look
   far. Searches of the whole paint list share one limit; past it a text
   painted far out of order counts as not painted. */
static const DrawCommand *reader_painted_text(ReaderExtractBuffer *output,
                                              const char *at)
{
    enum { NEAR = 512 };
    const LayoutDocument *layout = output->source_layout;
    size_t count = layout == NULL ? 0u : layout->count;
    size_t index = output->paint_cursor < count ? output->paint_cursor : 0u;
    for (size_t steps = 0; steps < count; steps++) {
        if (steps >= NEAR
            && output->paint_visits++ >= 2u * READER_BASIC_VISIT_LIMIT) break;
        const DrawCommand *command = &layout->commands[index];
        if (command->type == DRAW_TEXT && at >= command->text
            && (size_t) (at - command->text) < command->text_length) {
            output->paint_cursor = index;
            return command;
        }
        if (++index == count) index = 0u;
    }
    return NULL;
}

/* Whether the page showed NEXT close beside the line's last text, both one
   short line high: the parts of a price, or a story's age and section.
   Larger neighbours are columns, which Basic view stacks. */
static bool reader_basic_same_row(const ReaderExtractBuffer *output,
                                  lxb_dom_node_t *next)
{
    enum { PART_WIDTH = 200, PART_HEIGHT = 48, PART_GAP = 40 };
    if (output->line_text == NULL) return false;
    const LayoutNodeBox *left =
        reader_source_box(output, output->line_text->parent);
    const LayoutNodeBox *right = reader_source_box(output, next);
    if (left == NULL || right == NULL || left == right
        || left->width <= 0 || right->width <= 0 || left->height <= 0
        || right->height <= 0 || left->width > PART_WIDTH
        || right->width > PART_WIDTH || left->height > PART_HEIGHT
        || right->height > PART_HEIGHT) return false;
    int gap = right->x - (left->x + left->width);
    int top = left->y > right->y ? left->y : right->y;
    int left_end = left->y + left->height, right_end = right->y + right->height;
    int bottom = left_end < right_end ? left_end : right_end;
    int shorter = left->height < right->height ? left->height : right->height;
    /* A box around the other one overlaps it, so it fails the gap test. */
    return gap >= -2 && gap <= PART_GAP && (bottom - top) * 2 >= shorter;
}

/* End Basic view's current line with a <br> when inline content is on it,
   unless the page showed NEXT beside that content.
   A full node bound degrades to the ordinary word separator. */
static bool reader_basic_line_break(ReaderExtractBuffer *output,
                                    lxb_dom_node_t *next)
{
    output->break_pending = false;
    if (!output->line_open) return true;
    if (output->nodes >= output->node_limit || output->line_icon
        || reader_basic_same_row(output, next))
        return reader_extract_separator(output);
    if (!reader_extract_literal(output, "<br>")) return false;
    output->nodes++;
    output->line_open = false;
    output->line_text = NULL;
    output->line_icon = false;
    return true;
}

static bool reader_text_has_content(const char *text, size_t length)
{
    for (size_t i = 0; i < length; i++)
        if (!isspace((unsigned char) text[i])) return true;
    return false;
}

static bool reader_extract_basic_submit_caption(ReaderExtractBuffer *output,
                                                  lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *label = document_attribute(node, "aria-label", &length);
    if (length > READER_LABEL_LIMIT || !reader_text_has_content(label, length))
        label = document_attribute(node, "title", &length);
    if (length > READER_LABEL_LIMIT || !reader_text_has_content(label, length)) {
        label = "Submit";
        lxb_dom_node_t *form = node->parent;
        for (size_t depth = 0; form != NULL && depth < READER_EXTRACT_DEPTH_LIMIT;
             depth++, form = form->parent) {
            if (!document_node_is_tag(form, LXB_TAG_FORM)) continue;
            if (reader_attribute_equals_ci_trimmed(form, "role", "search"))
                label = "Search";
            break;
        }
        length = strlen(label);
    }
    size_t before = output->length;
    if (reader_extract_escaped(output, label, length, false, NULL)) {
        output->nodes++;
        return true;
    }
    if (!output->truncated) return false;
    /* Optional cosmetic text must never withdraw an admitted form. */
    reader_extract_rewind(output, before);
    output->truncated = false;
    return true;
}

static bool reader_flattened_block_wrapper(lxb_dom_node_t *node)
{
    return document_node_is_tag(node, LXB_TAG_ADDRESS) || document_node_is_tag(node, LXB_TAG_CENTER)
        || document_node_is_tag(node, LXB_TAG_DIALOG) || document_node_is_tag(node, LXB_TAG_DIV)
        || document_node_is_tag(node, LXB_TAG_FIELDSET) || document_node_is_tag(node, LXB_TAG_HGROUP);
}

static bool reader_prune_when_empty(const char *tag)
{
    if (tag == NULL) return false;
    static const char *const tags[] = {
        "a", "p", "li", "ul", "ol", "dl", "dt", "dd", "blockquote",
        "figure", "figcaption", "caption", "h1", "h2", "h3", "h4",
        "h5", "h6", "header", "summary", "picture"
    };
    for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++)
        if (strcmp(tag, tags[i]) == 0) return true;
    return false;
}

/* Only positive layout evidence removes table structure. Header/caption
   tables remain tables, including unlabeled plain numeric data. */
static bool reader_layout_table(lxb_dom_node_t *table, bool *cancelled)
{
    if (reader_attribute_equals_ci_trimmed(table, "role", "presentation")
        || reader_attribute_equals_ci_trimmed(table, "role", "none"))
        return true;
    bool layout_content = false;
    size_t visited = 0, links = 0, empty_cells = 0, rows = 0, images = 0;
    for (lxb_dom_node_t *node = table->first_child; node != NULL;) {
        if (++visited > READER_NODE_LIMIT) return false;
        if (visited % READER_NODE_WORK_SLICE == 0u
            && !tilefinch_platform_cooperate("reader-table", visited)) {
            *cancelled = true;
            return false;
        }
        if (document_node_is_tag(node, LXB_TAG_TH) || document_node_is_tag(node, LXB_TAG_CAPTION)
            || reader_has_attribute(node, "headers")
            || reader_has_attribute(node, "scope")) return false;
        if (document_node_is_tag(node, LXB_TAG_TABLE) || document_node_is_tag(node, LXB_TAG_H1)
            || document_node_is_tag(node, LXB_TAG_H2) || document_node_is_tag(node, LXB_TAG_P)
            || document_node_is_tag(node, LXB_TAG_FORM) || document_node_is_tag(node, LXB_TAG_NAV))
            layout_content = true;
        if (document_node_is_tag(node, LXB_TAG_A)) links++;
        if (document_node_is_tag(node, LXB_TAG_TR)) rows++;
        if (document_node_is_tag(node, LXB_TAG_IMG)) images++;
        if (document_node_is_tag(node, LXB_TAG_TD) && node->first_child == NULL) empty_cells++;
        /* A nested table is itself layout evidence, not an invitation to
           classify its data cells as part of the outer table. */
        if (!document_node_is_tag(node, LXB_TAG_TABLE) && node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != table && node->next == NULL) node = node->parent;
        if (node == table) break;
        node = node->next;
    }
    return layout_content || (links >= 8u && empty_cells >= 3u)
        || (rows <= 2u && links >= 4u && images != 0u);
}

static bool reader_previous_ends_link(lxb_dom_node_t *node)
{
    lxb_dom_node_t *previous = node->prev;
    for (size_t depth = 0; previous != NULL && depth < 64u; depth++) {
        if (document_node_is_tag(previous, LXB_TAG_A)) return true;
        previous = previous->last_child;
    }
    return false;
}

/* Simplification reveals hidden prose for recovery, but revealing alternate
   responsive logos duplicates branding. Filter only images with positive CSS
   hiding evidence, never images merely absent from a provisional layout. A
   disclosure keeps its hidden media available when the reader opens it. */
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static ReaderImageStyleChain *reader_image_style_chain(
    ReaderExtractBuffer *output)
{
    if (output->image_styles != NULL || output->image_styles_refused)
        return output->image_styles;
    size_t remaining = budget_remaining(output->budget);
    if (remaining >= READER_EXTRACT_RESERVE_BYTES
        && remaining - READER_EXTRACT_RESERVE_BYTES
               >= sizeof(ReaderImageStyleChain))
        output->image_styles = budget_malloc_category(
            output->budget, BUDGET_CATEGORY_DOM,
            sizeof(ReaderImageStyleChain));
    if (output->image_styles == NULL) output->image_styles_refused = true;
    else output->image_styles->count = 0u;
    return output->image_styles;
}

static void reader_image_style_chain_release(ReaderExtractBuffer *output)
{
    budget_free(output->budget, output->image_styles);
    output->image_styles = NULL;
}

static ComputedStyle reader_image_ancestor_style(
    const ReaderExtractBuffer *output, lxb_dom_node_t *node,
    const ComputedStyle *parent)
{
#ifdef TILEFINCH_TEST_FAULTS
    tilefinch_test_faults()->reader_image_style_resolutions++;
#endif
    return style_for_node(output->source_stylesheet, node, parent);
}

/* The styles of NODE's ancestors below <body>, outermost first, with NODE's
   own last; NULL when there is no sheet, no memory for the chain, or the
   nesting is too deep. */
static const ReaderImageStyleChain *reader_style_chain_at(
    ReaderExtractBuffer *output, lxb_dom_node_t *node, bool *cancelled)
{
    *cancelled = false;
    if (output->source_stylesheet == NULL) return NULL;
    lxb_dom_node_t *ancestors[READER_EXTRACT_DEPTH_LIMIT];
    size_t depth = 0;
    for (lxb_dom_node_t *at = node;
         at != NULL && !document_node_is_tag(at, LXB_TAG_BODY)
             && !document_node_is_tag(at, LXB_TAG_HTML); at = at->parent) {
        if (depth == READER_EXTRACT_DEPTH_LIMIT) return NULL;
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        ancestors[depth++] = at;
    }
    ReaderImageStyleChain *chain = reader_image_style_chain(output);
    if (chain == NULL || depth == 0u) return NULL;
    size_t shared = 0;
    while (shared < chain->count && shared < depth
           && chain->nodes[shared] == ancestors[depth - 1u - shared])
        shared++;
    chain->count = shared;
    for (size_t level = shared; level < depth; level++) {
        if (level != shared && ((level - shared) & 15u) == 0u
            && !tilefinch_platform_cooperate("reader-image-styles",
                                             depth - level)) {
            *cancelled = true;
            return NULL;
        }
        lxb_dom_node_t *at = ancestors[depth - 1u - level];
        chain->styles[level] = reader_image_ancestor_style(
            output, at, level == 0u ? NULL : &chain->styles[level - 1u]);
        chain->hidden[level] = (level != 0u && chain->hidden[level - 1u])
            || chain->styles[level].display == DISPLAY_NONE
            || chain->styles[level].opacity == 0;
        chain->nodes[level] = at;
        chain->count = level + 1u;
    }
    return chain;
}

static bool reader_image_style_hidden(ReaderExtractBuffer *output,
                                      lxb_dom_node_t *node, bool *cancelled)
{
    *cancelled = false;
    if (output->source_stylesheet == NULL) return false;
    size_t depth = 0;
    for (lxb_dom_node_t *at = node;
         at != NULL && !document_node_is_tag(at, LXB_TAG_BODY)
             && !document_node_is_tag(at, LXB_TAG_HTML); at = at->parent) {
        if (depth == READER_EXTRACT_DEPTH_LIMIT) return false;
        if (reader_collapsed_disclosure(at)
            || document_node_is_tag(at, LXB_TAG_DETAILS)) return false;
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT) depth++;
    }
    const ReaderImageStyleChain *chain =
        reader_style_chain_at(output, node, cancelled);
    /* Unlike display and opacity, inherited visibility can be overridden
       by a visible descendant. Use the image's final inherited value. */
    if (chain != NULL)
        return chain->hidden[depth - 1u]
            || chain->styles[depth - 1u].visibility_hidden;
    if (*cancelled || depth == 0u) return false;
    lxb_dom_node_t *ancestors[READER_EXTRACT_DEPTH_LIMIT];
    size_t used = 0;
    for (lxb_dom_node_t *at = node; used < depth; at = at->parent)
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT) ancestors[used++] = at;
    bool hidden = false, has_parent = false;
    ComputedStyle style = {0};
    while (depth != 0) {
        if ((depth & 15u) == 0u
            && !tilefinch_platform_cooperate("reader-image-styles", depth)) {
            *cancelled = true;
            return false;
        }
        style = reader_image_ancestor_style(output,
            ancestors[--depth], has_parent ? &style : NULL);
        has_parent = true;
        hidden = hidden || style.display == DISPLAY_NONE
            || style.opacity == 0;
    }
    return hidden || style.visibility_hidden;
}

static bool reader_block_element(const lxb_dom_node_t *node)
{
    return node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->local_name < LXB_TAG__LAST_ENTRY
        && reader_basic_block_tag(
               (const char *) lxb_tag_name_by_id(node->local_name, NULL));
}

static bool reader_heading(const lxb_dom_node_t *node)
{
    return node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && node->local_name >= LXB_TAG_H1 && node->local_name <= LXB_TAG_H6;
}

/* What a few nodes of the source below ROOT hold, without SKIP's subtree
   and subtrees hidden by attribute. The scan is bounded: `whole` says it
   saw everything. */
typedef struct {
    const char *first_text;
    lxb_dom_node_t *first_text_parent;
    size_t text_bytes;
    unsigned images;
    bool links;
    bool headings;
    bool controls;
    bool code;
    bool digits;
    bool whole;
} ReaderGlance;

static ReaderGlance reader_glance(lxb_dom_node_t *root,
                                  const lxb_dom_node_t *skip)
{
    enum { GLANCE_NODE_LIMIT = 192 };
    ReaderGlance seen = {.code = document_node_is_tag(root, LXB_TAG_PRE)};
    lxb_dom_node_t *node = root->first_child;
    for (size_t visited = 0; node != NULL; visited++) {
        if (visited == GLANCE_NODE_LIMIT) return seen;
        bool descend = false;
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            seen.text_bytes += reader_visible_text_bytes(text, length);
            for (size_t i = 0; i < length; i++) {
                seen.digits |= isdigit((unsigned char) text[i]) != 0;
                if (seen.first_text != NULL
                    || isspace((unsigned char) text[i])) continue;
                seen.first_text = text + i;
                seen.first_text_parent = node->parent;
            }
        } else if (node->type == LXB_DOM_NODE_TYPE_ELEMENT && node != skip
                   && !reader_hidden_element(node)) {
            descend = true;
            seen.links |= document_node_is_tag(node, LXB_TAG_A);
            seen.headings |= reader_heading(node);
            seen.controls |= document_node_is_tag(node, LXB_TAG_FORM)
                || document_node_is_tag(node, LXB_TAG_SELECT)
                || document_node_is_tag(node, LXB_TAG_TEXTAREA)
                || document_node_is_tag(node, LXB_TAG_INPUT);
            seen.code |= document_node_is_tag(node, LXB_TAG_PRE);
            if (document_node_is_tag(node, LXB_TAG_IMG)) seen.images++;
        }
        if (descend && node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    seen.whole = true;
    return seen;
}

static lxb_dom_node_t *reader_sibling_element(lxb_dom_node_t *node, bool next)
{
    do node = next ? node->next : node->prev;
    while (node != NULL && node->type != LXB_DOM_NODE_TYPE_ELEMENT);
    return node;
}

static lxb_dom_node_t *reader_enclosing_link(lxb_dom_node_t *node)
{
    for (size_t depth = 0; node != NULL && depth < 16u;
         depth++, node = node->parent)
        if (document_node_is_tag(node, LXB_TAG_A)
            || document_node_is_tag(node, LXB_TAG_BUTTON)) return node;
    return NULL;
}

/* Whether NODE's text is all that a link or button around it says. A second
   name that is not shown either does not count. */
static bool reader_basic_only_name(const ReaderExtractBuffer *output,
                                   lxb_dom_node_t *node)
{
    lxb_dom_node_t *link = reader_enclosing_link(node->parent);
    if (link == NULL) return false;
    ReaderGlance other = reader_glance(link, node);
    if (other.first_text == NULL) return true;
    const LayoutNodeBox *box =
        reader_source_box(output, other.first_text_parent);
    return document_node_is_tag(other.first_text_parent, LXB_TAG_TITLE)
        || (box != NULL && box->width <= 1 && box->height <= 1);
}

/* Text the page clips to a pixel for screen readers. It repeats what the
   page shows, except where it is all a link says or stands in for a
   neighbour hidden from screen readers (a price cut up for its design, a "%"
   or a rating's stars drawn by the style sheet). */
static bool reader_basic_spoken_only(const ReaderExtractBuffer *output,
                                     lxb_dom_node_t *node)
{
    if (document_node_is_tag(node, LXB_TAG_H1)) return false;
    ReaderGlance own = reader_glance(node, NULL);
    if (own.text_bytes == 0u || own.controls) return false;
    for (unsigned side = 0; side < 2u; side++) {
        lxb_dom_node_t *beside = reader_sibling_element(node, side != 0u);
        if (beside != NULL
            && (reader_attribute_is_ci(beside, "aria-hidden", "true")
                || reader_attribute_is_ci(beside, "role", "presentation"))
            && (document_node_is_tag(beside, LXB_TAG_SPAN)
                || (!document_node_is_tag(beside, LXB_TAG_SVG)
                    && reader_glance(beside, NULL).first_text != NULL)))
            return false;
    }
    /* A title that is only spoken is still the page's title. */
    for (lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent)
        if (document_node_is_tag(at, LXB_TAG_H1)) return false;
    return !reader_basic_only_name(output, node);
}

/* Whether the page shows everything ROOT, which it hides, has: its links,
   its longer texts and, if it has links, its first texts of any length.
   That is a copy laid out for another screen width. A table of contents
   repeats headings, but its links are its own; hidden prose may open with
   its visible teaser, but its later paragraphs are its own. */
static bool reader_basic_shown_elsewhere(ReaderExtractBuffer *output,
                                         lxb_dom_node_t *root, bool *cancelled)
{
    enum { TEXTS = 4, TEXT_BYTES = 20, PARTS = 20, NODES = 512 };
    struct {
        const char *data;
        size_t length;
        bool link;
        bool found;
    } parts[PARTS];
    size_t count = 0, texts = 0, visited = 0;
    bool links = reader_glance(root, NULL).links;
    for (lxb_dom_node_t *at = root->first_child; at != NULL;
         at = reader_next_within(at, root)) {
        size_t length = 0;
        bool link = document_node_is_tag(at, LXB_TAG_A);
        const char *data = link ? document_attribute(at, "href", &length)
            : at->type == LXB_DOM_NODE_TYPE_TEXT
                ? document_text_data(at, &length) : NULL;
        if (++visited == NODES) return false;
        if (data == NULL
            || (!link && ((length < TEXT_BYTES && (!links || texts >= TEXTS))
                          || !reader_text_has_content(data, length))))
            continue;
        if (count == PARTS) return false;
        texts += !link;
        parts[count].data = data;
        parts[count].length = length;
        parts[count].link = link;
        parts[count++].found = false;
    }
    if (texts == 0u) return false;
    size_t missing = count;
    lxb_dom_node_t *body = document_body_node(output->document);
    lxb_dom_node_t *at = body == NULL ? NULL : body->first_child;
    for (; at != NULL && output->copy_visits < 4u * READER_BASIC_VISIT_LIMIT;
         output->copy_visits++) {
        if (output->copy_visits % READER_NODE_WORK_SLICE == 0u
            && !tilefinch_platform_cooperate("reader-basic-copies",
                                             output->copy_visits)) {
            *cancelled = true;
            return false;
        }
        size_t length = 0;
        bool link = document_node_is_tag(at, LXB_TAG_A);
        const char *data = link ? document_attribute(at, "href", &length)
            : at->type == LXB_DOM_NODE_TYPE_TEXT
                ? document_text_data(at, &length) : NULL;
        for (size_t i = 0; data != NULL && i < count; i++) {
            if (parts[i].found || parts[i].link != link
                || length != parts[i].length
                || memcmp(data, parts[i].data, length) != 0) continue;
            /* Shown: its nearest block has a box. */
            lxb_dom_node_t *block = at->parent;
            while (block != NULL && !reader_block_element(block))
                block = block->parent;
            if (block == NULL || layout_box_for_node(
                    output->source_layout, block) == NULL) break;
            parts[i].found = true;
            if (--missing == 0u) return true;
        }
        if (at != root && at->first_child != NULL) {
            at = at->first_child;
            continue;
        }
        while (at != body && at->next == NULL) at = at->parent;
        at = at == body ? NULL : at->next;
    }
    return false;
}

/* Basic view keeps prose the page hides, because the script that would show
   it is gone. What only repeats the visible page, and short notes without a
   link, or a control or heading before them, stay hidden, as does text the
   page clips to a pixel. The complete original layout finds candidates; the
   style then has to confirm that the page hides them. */
static bool reader_basic_unseen(ReaderExtractBuffer *output,
                                lxb_dom_node_t *node, bool *cancelled)
{
    enum { NOTE_BYTES = 160, CHECK_LIMIT = 256 };
    const LayoutDocument *layout = output->source_layout;
    if (layout == NULL || layout->content_limit_y != 0) return false;
    /* An icon's name, which no browser draws. */
    if (document_node_is_tag(node, LXB_TAG_TITLE)
        || document_node_is_tag(node, LXB_TAG_DESC))
        return reader_basic_spoken_only(output, node);
    bool block = reader_block_element(node);
    if ((!block && !document_node_is_tag(node, LXB_TAG_SPAN))
        || document_node_is_tag(node, LXB_TAG_BR)
        || document_node_is_tag(node, LXB_TAG_FORM)
        || document_node_is_tag(node, LXB_TAG_SUMMARY)) return false;
    const LayoutNodeBox *box = layout_box_for_node(layout, node);
    if (box != NULL)
        return box->width <= 1 && box->height <= 1
            && ((box->clips_x && box->clips_y) || box->clip_path_clip)
            && reader_basic_spoken_only(output, node);
    /* Below a hidden block that was kept, everything is. */
    lxb_dom_node_t *around = node->parent;
    while (around != NULL && !reader_block_element(around)
           && !document_node_is_tag(around, LXB_TAG_BODY))
        around = around->parent;
    if (around == NULL || (!document_node_is_tag(around, LXB_TAG_BODY)
                           && layout_box_for_node(layout, around) == NULL))
        return false;
    ReaderGlance inside = reader_glance(node, NULL);
    /* An inline element never has a box, so its text's paint has to say. */
    if (inside.controls || inside.first_text == NULL
        || (!block && inside.first_text_parent != node)
        || reader_painted_text(output, inside.first_text) != NULL
        || reader_collapsed_disclosure(node)) return false;
    for (; around != NULL; around = around->parent)
        if (document_node_is_tag(around, LXB_TAG_DETAILS)) return false;
    bool copy = reader_basic_shown_elsewhere(output, node, cancelled);
    if (!copy && (*cancelled || !inside.whole || inside.links || inside.code
                  || inside.text_bytes >= NOTE_BYTES)) return false;
    if (output->hidden_checks++ >= CHECK_LIMIT) return false;
    const ReaderImageStyleChain *chain =
        reader_style_chain_at(output, node, cancelled);
    if (chain == NULL || chain->count == 0u) return false;
    const ComputedStyle *style = &chain->styles[chain->count - 1u];
    if (style->display != DISPLAY_NONE)
        return (style->hidden || style->clip_rect_empty)
            && reader_basic_spoken_only(output, node);
    if (reader_basic_only_name(output, node)) return false;
    lxb_dom_node_t *before = reader_sibling_element(node, false);
    return copy || before == NULL
        || !(document_node_is_tag(before, LXB_TAG_A) || reader_heading(before)
             || document_node_is_tag(before, LXB_TAG_BUTTON)
             || document_node_is_tag(before, LXB_TAG_LABEL)
             || reader_has_attribute(before, "aria-expanded")
             || reader_glance(before, NULL).headings);
}

/* A button Basic view cannot run, whose text only names its command. Text
   in a heading or link, longer text, a number (a rating, a count of
   replies), links and pictures are content. */
static bool reader_basic_command_button(lxb_dom_node_t *node)
{
    enum { COMMAND_BYTES = 48 };
    for (lxb_dom_node_t *at = node->parent; at != NULL; at = at->parent)
        if (reader_heading(at) || document_node_is_tag(at, LXB_TAG_A))
            return false;
    /* An accordion's button is the title of the region after it. */
    size_t length = 0, id_length = 0;
    const char *controls = document_attribute(node, "aria-controls", &length);
    lxb_dom_node_t *at = node;
    for (unsigned level = 0; controls != NULL && at != NULL && level < 3u;
         level++, at = at->parent) {
        lxb_dom_node_t *region = reader_sibling_element(at, true);
        const char *id = region == NULL ? NULL
            : document_attribute(region, "id", &id_length);
        if (id != NULL && id_length == length
            && memcmp(id, controls, length) == 0) return false;
    }
    ReaderGlance inside = reader_glance(node, NULL);
    return inside.whole && inside.text_bytes <= COMMAND_BYTES && !inside.digits
        && inside.images == 0u && !inside.links && !inside.headings;
}

/* "Loading..." or "..." alone in an element: a script would replace it. */
static bool reader_basic_placeholder_text(const lxb_dom_node_t *node,
                                          const char *text, size_t length)
{
    static const char word[] = "loading";
    if (node->prev != NULL || node->next != NULL || length > 64u) return false;
    while (length != 0u && isspace((unsigned char) text[length - 1u])) length--;
    while (length != 0u && isspace((unsigned char) *text)) text++, length--;
    bool named = length >= sizeof(word) - 1u
        && strncasecmp(text, word, sizeof(word) - 1u) == 0;
    if (named) {
        text += sizeof(word) - 1u;
        length -= sizeof(word) - 1u;
    } else if (!document_node_is_tag(node->parent, LXB_TAG_P)
               && !document_node_is_tag(node->parent, LXB_TAG_DIV)) {
        /* An ellipsis inside a line or a list of pages means itself. */
        return false;
    }
    return (named && length == 0u)
        || (length == 3u && (memcmp(text, "...", 3u) == 0
                             || memcmp(text, "\xe2\x80\xa6", 3u) == 0));
}

/* A list item that opens with a heading, picture or table, or has no text:
   a card, which a bullet does not help to tell from the next. */
static bool reader_basic_card_item(lxb_dom_node_t *item)
{
    size_t visited = 0;
    for (lxb_dom_node_t *at = item->first_child; at != NULL && visited < 64u;
         visited++) {
        if (at->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(at, &length);
            if (text != NULL && reader_text_has_content(text, length))
                return false;
        } else if (reader_heading(at) || document_node_is_tag(at, LXB_TAG_IMG)
                   || document_node_is_tag(at, LXB_TAG_VIDEO)
                   || document_node_is_tag(at, LXB_TAG_FIGURE)
                   || document_node_is_tag(at, LXB_TAG_TABLE)) {
            return true;
        }
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT && at->first_child != NULL
            && !reader_hidden_element(at)) {
            at = at->first_child;
            continue;
        }
        while (at != item && at->next == NULL) at = at->parent;
        at = at == item ? NULL : at->next;
    }
    return visited < 64u;
}

/* Whether the page set the text of NODE apart from the text before it on
   the line without a space character: as a flex item, an inline block or by
   a margin. Where the original layout painted both tells; fragments of one
   word touch. A phrase that only screen readers get is clipped to a pixel or
   painted nowhere. */
static bool reader_basic_words_apart(ReaderExtractBuffer *output,
                                     lxb_dom_node_t *node, const char *text,
                                     size_t length)
{
    enum { WORD_GAP = 3 };
    if (!output->line_open || output->line_text == NULL || length == 0u
        || output->line_text->parent == node->parent
        || isspace((unsigned char) text[0])
        || strchr(",.;:!?)]%", text[0]) != NULL) return false;
    size_t before_length = 0;
    const char *before =
        document_text_data(output->line_text, &before_length);
    if (before == NULL || before_length == 0u
        || isspace((unsigned char) before[before_length - 1u])) return false;
    const DrawCommand *left =
        reader_painted_text(output, before + before_length - 1u);
    const DrawCommand *right = left == NULL ? NULL
        : reader_painted_text(output, text);
    if (right != NULL
        && (right->y >= left->y + left->height
            || left->y >= right->y + right->height || right->x < left->x
            || right->x - (left->x + left->width) >= WORD_GAP)) return true;
    const LayoutNodeBox *box = reader_source_box(output, node->parent);
    if (left != NULL && memchr(text, ' ', length) != NULL
        && (right == NULL
            || (box != NULL && box->width <= 1 && box->height <= 1)))
        return true;
    /* Touching or unknown: two phrases of several words, the second starting
       like a new one, are still never one word. */
    return (isupper((unsigned char) text[0]) || isdigit((unsigned char) text[0]))
        && isalnum((unsigned char) before[before_length - 1u])
        && memchr(text, ' ', length) != NULL
        && memchr(before, ' ', before_length) != NULL;
}

/* Whether text beside an image already says what it shows: the smallest
   element around it that has text is a card of its own (a story, a product,
   a captioned figure). An image inside running text is part of that text. */
static bool reader_image_captioned(lxb_dom_node_t *image)
{
    for (lxb_dom_node_t *at = image->parent; at != NULL
             && !document_node_is_tag(at, LXB_TAG_BODY); at = at->parent) {
        if (document_node_is_tag(at, LXB_TAG_P) || reader_heading(at)
            || document_node_is_tag(at, LXB_TAG_TD)
            || document_node_is_tag(at, LXB_TAG_DD)) return false;
        ReaderGlance around = reader_glance(at, NULL);
        /* A lazy image often has a second copy in <noscript>. */
        if (!around.whole || around.images > 2u) return false;
        for (lxb_dom_node_t *child = at->first_child; child != NULL;
             child = child->next) {
            size_t length = 0;
            const char *text = child->type == LXB_DOM_NODE_TYPE_TEXT
                ? document_text_data(child, &length) : NULL;
            if (text != NULL && reader_text_has_content(text, length))
                return false;
        }
        if (around.text_bytes != 0u)
            return around.links || around.headings
                || document_node_is_tag(at, LXB_TAG_A)
                || document_node_is_tag(at, LXB_TAG_FIGURE)
                || document_node_is_tag(at, LXB_TAG_LI);
    }
    return false;
}

/* The text shown until an image loads. Basic view leaves out a description
   that repeats the card's own text, and names an otherwise empty link. */
static bool reader_extract_image_text(ReaderExtractBuffer *output,
                                      lxb_dom_node_t *image)
{
    if (!output->basic_mode)
        return reader_extract_attribute(output, image, "alt");
    if (reader_image_captioned(image)) return true;
    size_t length = 0;
    const char *alt = document_attribute(image, "alt", &length);
    if (alt != NULL && reader_text_has_content(alt, length))
        return reader_extract_attribute(output, image, "alt");
    lxb_dom_node_t *link = reader_enclosing_link(image);
    if (link == NULL || !document_node_is_tag(link, LXB_TAG_A)) return true;
    const char *label = document_attribute(link, "aria-label", &length);
    if (label == NULL) label = document_attribute(link, "title", &length);
    if (label == NULL || length > READER_LABEL_LIMIT
        || !reader_text_has_content(label, length)
        || reader_glance(link, NULL).images != 1u) return true;
    return reader_extract_value_attribute(output, "alt", label, length);
}

/* The controls Basic view counts as dropped when it leaves them out:
   selects, text areas and inputs other than hidden ones. */
static bool reader_basic_visible_control(lxb_dom_node_t *node)
{
    return document_node_is_tag(node, LXB_TAG_SELECT)
        || document_node_is_tag(node, LXB_TAG_TEXTAREA)
        || (document_node_is_tag(node, LXB_TAG_INPUT)
            && !reader_attribute_equals_ci_trimmed(node, "type", "hidden"));
}

/* The visible controls under ROOT, for a Basic view its bound cut short:
   the walk never reached those after the cut, and a form it withdrew took
   its controls with it. Hidden subtrees are skipped as the walk skips
   them; a select's or text area's contents are not searched. Bounded and
   cooperative like the walk; *BOUNDED says it stopped early. */
static uint32_t reader_basic_visible_controls(lxb_dom_node_t *root,
                                              bool *bounded)
{
    uint32_t count = 0;
    size_t visited = 0, next_cooperate_at = READER_NODE_WORK_SLICE;
    lxb_dom_node_t *node = root == NULL ? NULL : root->first_child;
    while (node != NULL) {
        if (++visited > 4u * READER_BASIC_VISIT_LIMIT) {
            *bounded = true;
            break;
        }
        if (visited >= next_cooperate_at) {
            if (!tilefinch_platform_cooperate("reader-basic-controls",
                                              visited)) {
                *bounded = true;
                break;
            }
            next_cooperate_at += READER_NODE_WORK_SLICE;
        }
        bool descend = false;
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && !reader_hidden_element(node)) {
            if (reader_basic_visible_control(node)) count++;
            else descend = !document_node_is_tag(node, LXB_TAG_SELECT)
                && !document_node_is_tag(node, LXB_TAG_TEXTAREA);
        }
        if (descend && node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    return count;
}

static bool reader_extract_node(ReaderExtractBuffer *output,
                                lxb_dom_node_t *node, size_t depth,
                                bool in_admitted_form,
                                bool in_layout_table,
                                bool *meaningful_content)
{
    if (meaningful_content != NULL) *meaningful_content = false;
    if (output == NULL || node == NULL) return false;
    for (size_t i = 0; i < sizeof(output->promoted) / sizeof(output->promoted[0]); i++)
        if (node == output->promoted[i]) return true;
    if (output->truncated) return true;
    if (depth > READER_EXTRACT_DEPTH_LIMIT
        || output->visited_nodes++ >= (output->basic_mode
                                           ? READER_BASIC_VISIT_LIMIT
                                           : READER_EXTRACT_VISIT_LIMIT)) {
        output->truncated = true;
        return true;
    }
    if (output->visited_nodes >= output->next_node_cooperate_at) {
        if (!tilefinch_platform_cooperate(
                "reader-extract-nodes", output->visited_nodes)) {
            output->bounded_out = true;
            return false;
        }
        if (output->next_node_cooperate_at
            > SIZE_MAX - READER_NODE_WORK_SLICE) {
            output->next_node_cooperate_at = SIZE_MAX;
        } else {
            output->next_node_cooperate_at += READER_NODE_WORK_SLICE;
        }
    }
    if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
        size_t length = 0;
        const char *text = document_text_data(node, &length);
        size_t checkpoint = output->length;
        if (text == NULL
            || (output->basic_mode && !in_admitted_form
                && reader_basic_placeholder_text(node, text, length)))
            return true;
        bool meaningful = false;
        bool text_line_open = output->line_open;
        bool text_break_pending = output->break_pending;
        lxb_dom_node_t *text_line_text = output->line_text;
        bool text_line_icon = output->line_icon;
        size_t text_nodes = output->nodes;
        if (output->basic_mode && output->break_pending
            && reader_text_has_content(text, length)
            && !reader_basic_line_break(output, node->parent)) {
            if (!output->truncated) return false;
            reader_extract_rewind(output, checkpoint);
            output->nodes = text_nodes;
            output->line_open = text_line_open;
            output->break_pending = text_break_pending;
            output->line_text = text_line_text;
            output->line_icon = text_line_icon;
            return true;
        }
        if (output->basic_mode
            && reader_basic_words_apart(output, node, text, length)
            && !reader_extract_separator(output)) {
            if (!output->truncated) return false;
            reader_extract_rewind(output, checkpoint);
            output->nodes = text_nodes;
            output->line_open = text_line_open;
            output->break_pending = text_break_pending;
            output->line_text = text_line_text;
            output->line_icon = text_line_icon;
            return true;
        }
        if (reader_extract_escaped(
                output, text, length, false, &meaningful)) {
            if (meaningful && output->basic_mode) {
                output->line_open = true;
                output->line_icon = false;
                output->line_text = node;
            }
            if (meaningful) {
                output->visible_text_bytes = reader_add_u32(
                    output->visible_text_bytes,
                    reader_visible_text_bytes(text, length));
            }
            if (meaningful_content != NULL) *meaningful_content = meaningful;
            return true;
        }
        if (!output->truncated) return false;
        reader_extract_rewind(output, checkpoint);
        output->nodes = text_nodes;
        output->line_open = text_line_open;
        output->break_pending = text_break_pending;
        output->line_text = text_line_text;
        output->line_icon = text_line_icon;
        return true;
    }
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || reader_hidden_element_in(output->document, node)
        || reader_engine_media_marker(output->document, node)
        || (!output->basic_mode
            && reader_excluded_region(output->document, node)))
        return true;
    if (document_node_is_tag(node, LXB_TAG_IMG)) {
        bool cancelled = false;
        bool hidden = reader_image_style_hidden(output, node, &cancelled);
        if (cancelled) {
            output->bounded_out = true;
            return false;
        }
        if (hidden) return true;
    } else if (output->basic_mode && !in_admitted_form) {
        bool cancelled = false;
        bool unseen = reader_basic_unseen(output, node, &cancelled);
        if (cancelled) {
            output->bounded_out = true;
            return false;
        }
        if (unseen) return true;
    }
    /* Form and control admission counts before this node, so a form the
       bound cuts through can be withdrawn whole (see below). */
    const uint16_t forms_checkpoint = output->retained_forms;
    const uint16_t controls_checkpoint = output->retained_controls;
    const uint16_t kept_visible_checkpoint = output->kept_visible_controls;
    bool admitted_form = in_admitted_form;
    if (document_node_is_tag(node, LXB_TAG_FORM)) {
        admitted_form = false;
        bool form_scan_bounded = false;
        if (output->basic_mode && !in_admitted_form
            && reader_basic_form_admitted(node, &form_scan_bounded)) {
            if (output->retained_forms < READER_BASIC_FORM_LIMIT) {
                output->retained_forms++;
                admitted_form = true;
            } else {
                output->bounded_out = true;
            }
        }
        if (form_scan_bounded) output->bounded_out = true;
    }
    bool basic_control_node =
        (reader_tag_classes(node) & READER_TAG_FORM_CONTROL) != 0;
    bool control_state_bounded = false;
    bool basic_control_safe = !basic_control_node
        || (output->basic_mode && admitted_form
            && reader_basic_form_control(node, &control_state_bounded));
    if (control_state_bounded) output->bounded_out = true;
    /* An unretained chooser is not prose. Flattening its option labels can
       put hundreds of hidden choices ahead of the page's actual content.
       Keep ordinary button text, but omit unusable select subtrees whole. */
    if (document_node_is_tag(node, LXB_TAG_SELECT) && !basic_control_safe) {
        if (output->basic_mode && output->dropped_controls < UINT16_MAX)
            output->dropped_controls++;
        return true;
    }
    bool counted_control = basic_control_safe && output->basic_mode
        && admitted_form
        && (document_node_is_tag(node, LXB_TAG_INPUT)
            || document_node_is_tag(node, LXB_TAG_SELECT)
            || document_node_is_tag(node, LXB_TAG_TEXTAREA)
            || document_node_is_tag(node, LXB_TAG_BUTTON));
    bool control_admitted = true;
    if (counted_control) {
        if (output->retained_controls >= READER_BASIC_CONTROL_LIMIT) {
            output->bounded_out = true;
            control_admitted = false;
        } else {
            output->retained_controls++;
        }
    }
    const char *tag = control_admitted
        ? reader_extract_tag(
              node, output->basic_mode, admitted_form, basic_control_safe)
        : NULL;
    if (output->basic_mode && reader_basic_visible_control(node)) {
        if (tag == NULL) {
            if (output->dropped_controls < UINT16_MAX)
                output->dropped_controls++;
        } else if (output->kept_visible_controls < UINT16_MAX) {
            output->kept_visible_controls++;
        }
    }
    if (output->basic_mode && document_node_is_tag(node, LXB_TAG_TABLE)) {
        bool cancelled = false;
        in_layout_table = reader_layout_table(node, &cancelled);
        if (cancelled) {
            output->bounded_out = true;
            return false;
        }
    }
    bool layout_cell = in_layout_table
        && (document_node_is_tag(node, LXB_TAG_TH) || document_node_is_tag(node, LXB_TAG_TD));
    if (in_layout_table) {
        if (document_node_is_tag(node, LXB_TAG_TABLE) || document_node_is_tag(node, LXB_TAG_TR)) tag = "div";
        else if (layout_cell || document_node_is_tag(node, LXB_TAG_THEAD)
            || document_node_is_tag(node, LXB_TAG_TBODY) || document_node_is_tag(node, LXB_TAG_TFOOT))
            tag = NULL;
    }
    bool contents = output->basic_mode
        && reader_attribute_equals_ci_trimmed(node, "role", "doc-toc");
    bool folded_navigation = output->basic_mode && !in_admitted_form
        && (document_node_is_tag(node, LXB_TAG_NAV)
            || contents
            || reader_header_is_link_masthead(node)
            || reader_basic_navigation_header(node)
            || reader_attribute_equals_ci_trimmed(node, "role", "navigation")
            || reader_attribute_equals_ci_trimmed(node, "role", "banner"));
    if (folded_navigation) tag = "nav";
    bool main_checkpoint = output->basic_main;
    bool shortcut_checkpoint = output->basic_has_main_shortcut;
    bool mark_main = output->basic_mode && !main_checkpoint
        && !folded_navigation && !in_admitted_form && output->link_depth == 0u
        && (output->nodes >= 3u || output->visible_text_bytes >= 64u)
        && (document_node_is_tag(node, LXB_TAG_MAIN)
            || reader_attribute_equals_ci_trimmed(node, "role", "main"))
        && reader_basic_outside_chrome(node);
    if (mark_main) tag = "main";
    size_t submit_value_length = 0;
    const char *submit_value = NULL;
    bool empty_submit_input = false;
    if (output->basic_mode && tag != NULL && strcmp(tag, "input") == 0
        && reader_attribute_equals_ci_trimmed(node, "type", "submit")) {
        submit_value = document_control_value(node, &submit_value_length);
        if (submit_value == NULL)
            submit_value = document_attribute(node, "value", &submit_value_length);
        empty_submit_input = submit_value != NULL
            && !reader_text_has_content(submit_value, submit_value_length);
        /* Separate the display label from the submitted value. */
        if (empty_submit_input) tag = "button";
    }
    const char *image_source = NULL;
    size_t image_source_length = 0;
    if (tag != NULL && strcmp(tag, "img") == 0) {
        image_source = image_select_source(NULL, node, &image_source_length);
        /* A placeholder without a usable source paints its alt text into a
           zero-height replaced box in the bounded renderer. The caption and
           surrounding prose remain; omit the broken visual entirely. */
        if (image_source_is_placeholder(image_source, image_source_length)) tag = NULL;
    }
    /* A paragraph inside a link (a card or menu item wrapping its text in
       <p>) would split the link around a block. Basic view flattens it like
       a div: the link stays one inline run and keeps its line breaks. */
    bool link_paragraph = output->basic_mode && tag != NULL
        && output->link_depth != 0u && strcmp(tag, "p") == 0;
    if (link_paragraph) tag = NULL;
    bool emitted = tag != NULL;
    size_t flattened_id_length = 0;
    const char *flattened_id = emitted ? NULL
        : document_attribute(node, "id", &flattened_id_length);
    bool marker_emitted = flattened_id != NULL
        && flattened_id_length != 0
        && flattened_id_length <= READER_ANCHOR_VALUE_LIMIT;
    if (flattened_id != NULL
        && flattened_id_length > READER_ANCHOR_VALUE_LIMIT)
        output->bounded_out = true;
    bool separated_wrapper = !emitted
        && (link_paragraph || reader_flattened_block_wrapper(node));
    size_t node_cost = (emitted || marker_emitted ? 1u : 0u)
        + (folded_navigation ? 2u : 0u);
    if (node_cost > output->node_limit - output->nodes) {
        /* Preserve a balanced semantic prefix and tell the reader that the
           suffix was intentionally omitted under the device bound. Unknown
           wrapper elements do not consume this scarce emitted-node quota
           unless they carry a fragment target that must remain addressable. */
        output->truncated = true;
        return true;
    }
    size_t checkpoint = output->length;
    size_t nodes_checkpoint = output->nodes;
    uint16_t anchors_checkpoint = output->mapped_anchors;
    bool line_open_checkpoint = output->line_open;
    bool break_pending_checkpoint = output->break_pending;
    lxb_dom_node_t *line_text_checkpoint = output->line_text;
    bool line_icon_checkpoint = output->line_icon;
    bool basic_lines = output->basic_mode && !in_admitted_form;
    bool block_tag = emitted && reader_basic_block_tag(tag);
    bool inert_button = output->basic_mode && !emitted
        && document_node_is_tag(node, LXB_TAG_BUTTON);
    /* Its page's script is gone, so a bare command label only adds noise. */
    if (inert_button && reader_basic_command_button(node)) return true;
    if (basic_lines && emitted) {
        if (block_tag) {
            output->line_open = false;
            output->break_pending = false;
            output->line_text = NULL;
            output->line_icon = false;
        } else if (output->break_pending
                   && !reader_basic_line_break(output, node)) {
            goto append_failed;
        }
    }
    if (folded_navigation && output->basic_mode) {
        output->line_open = false;
        output->break_pending = false;
        output->line_text = NULL;
        output->line_icon = false;
    }
    /* Independent adjacent links must remain separate after their layout
       wrappers disappear. Do not insert spaces between ordinary inline
       spans: authors also use those to split a single word. */
    if ((inert_button || (emitted && strcmp(tag, "a") == 0
                         && reader_previous_ends_link(node)))
        && !reader_extract_separator(output)) goto append_failed;
    if (separated_wrapper && basic_lines && output->line_open) {
        if (!reader_basic_line_break(output, node)) goto append_failed;
    } else if (separated_wrapper && !reader_extract_separator(output)) {
        goto append_failed;
    }
    if (layout_cell && !reader_extract_separator(output)) goto append_failed;
    if (folded_navigation) {
        size_t label_length = 0;
        const char *label = document_attribute(node, "aria-label", &label_length);
        if (!reader_extract_literal(output, "<details><summary>"))
            goto append_failed;
        if (label != NULL && label_length != 0u
            && label_length <= READER_LABEL_LIMIT) {
            if (!reader_extract_escaped(output, label, label_length, false, NULL))
                goto append_failed;
        } else if (!reader_extract_literal(output, contents ? "Contents" : "Site menu"))
            goto append_failed;
        if (!reader_extract_literal(output, "</summary>")) goto append_failed;
        output->nodes += 2u;
    }
    if (marker_emitted) {
        /* Unknown wrappers are flattened, but their fragment position is
           still observable. Keep a deliberately empty neutral marker at the
           exact point where the wrapper began. The resolver recognizes the
           marker attribute rather than treating arbitrary zero-sized nodes
           in the hidden source tree as scroll targets. */
        if (!reader_extract_literal(
                output, "<span data-tilefinch-reader-anchor")
            || !reader_extract_prefixed_anchor_attribute(
                   output, node, "id", true, NULL)
            || !reader_extract_literal(output, "></span>"))
            goto append_failed;
        output->nodes++;
    }
    bool retained_anchor_identity = false;
    const char *live_control_value = NULL;
    size_t live_control_value_length = 0;
    if (output->basic_mode && emitted
        && (strcmp(tag, "input") == 0
            || strcmp(tag, "textarea") == 0)) {
        live_control_value = document_control_value(
            node, &live_control_value_length);
    }
    size_t main_marker_at = 0;
    bool compact_image = false;
    if (emitted) {
        if (!reader_extract_append(output, "<", 1u)
            || !reader_extract_literal(output, tag)) goto append_failed;
        if (mark_main) {
            main_marker_at = output->length;
            if (!reader_extract_literal(output, " " READER_BASIC_MAIN_MARKER))
                goto append_failed;
        }
        if (!reader_extract_attribute(output, node, "lang")
            || !reader_extract_attribute(output, node, "dir"))
            goto append_failed;
        if (!reader_extract_prefixed_anchor_attribute(
                output, node, "id", true, &retained_anchor_identity))
            goto append_failed;
        if (strcmp(tag, "a") == 0) {
            bool retained_name = false;
            if (!reader_extract_href(output, node)
                || !reader_extract_prefixed_anchor_attribute(
                       output, node, "name", true, &retained_name)
                || !reader_extract_attribute(output, node, "title"))
                goto append_failed;
            retained_anchor_identity = retained_anchor_identity
                || retained_name;
            size_t href_length = 0;
            const char *href = document_attribute(
                node, "href", &href_length);
            if (retained_anchor_identity
                && (href == NULL || href_length == 0u)
                && (!output->basic_mode || node->first_child == NULL)
                && !reader_extract_literal(
                       output, " data-tilefinch-reader-anchor")) {
                goto append_failed;
            }
        } else if (strcmp(tag, "img") == 0) {
            if (!reader_extract_literal(output, " src=\"")
                    || !reader_extract_escaped(
                        output, image_source, image_source_length, true, NULL)
                    || !reader_extract_append(output, "\"", 1u))
                goto append_failed;
            if (!reader_extract_image_text(output, node)
                || !reader_extract_attribute(output, node, "width")
                || !reader_extract_attribute(output, node, "height")
                || !reader_extract_attribute(output, node, "srcset")
                || !reader_extract_attribute(output, node, "sizes"))
                goto append_failed;
            const LayoutNodeBox *box = output->source_layout == NULL
                ? NULL : layout_box_for_node(output->source_layout, node);
            if (box != NULL && box->content_width > 0) {
                compact_image = box->content_width <= 64;
                if (compact_image
                    && !reader_extract_literal(output,
                        " data-tilefinch-reader-compact-image"))
                    goto append_failed;
                /* Native simplified-view CSS keeps height auto and caps
                   width at its viewport. Retain only the useful source
                   inline size, not clipping, transforms or cropped height. */
                char sizing[48];
                int written = snprintf(sizing, sizeof(sizing),
                                       "width:%dpx!important",
                                       box->content_width);
                if (written < 0 || (size_t) written >= sizeof(sizing)
                    || !reader_extract_value_attribute(
                           output, "style", sizing, (size_t) written))
                    goto append_failed;
            }
        } else if (strcmp(tag, "video") == 0
                   || strcmp(tag, "audio") == 0) {
            if (!reader_extract_attribute(output, node, "src")
                || !reader_extract_attribute(output, node, "poster")
                || !reader_extract_boolean_attribute(
                       output, node, "controls")
                || !reader_extract_attribute(output, node, "type"))
                goto append_failed;
        } else if (strcmp(tag, "source") == 0) {
            if (!reader_extract_attribute(output, node, "src")
                || !reader_extract_attribute(output, node, "type")
                || !reader_extract_attribute(output, node, "media")
                || !reader_extract_attribute(output, node, "srcset")
                || !reader_extract_attribute(output, node, "sizes"))
                goto append_failed;
        } else if (strcmp(tag, "th") == 0 || strcmp(tag, "td") == 0) {
            if (!reader_extract_attribute(output, node, "colspan")
                || !reader_extract_attribute(output, node, "rowspan")
                || !reader_extract_attribute(output, node, "scope")
                || !reader_extract_attribute(output, node, "headers"))
                goto append_failed;
        } else if (strcmp(tag, "ol") == 0) {
            if (!reader_extract_attribute(output, node, "start")
                || !reader_extract_boolean_attribute(
                       output, node, "reversed"))
                goto append_failed;
        } else if (strcmp(tag, "li") == 0) {
            if (!reader_extract_attribute(output, node, "value")
                || (output->basic_mode && reader_basic_card_item(node)
                    && !reader_extract_literal(
                           output, " " READER_BASIC_CARD_MARKER)))
                goto append_failed;
        } else if (strcmp(tag, "time") == 0) {
            if (!reader_extract_attribute(output, node, "datetime"))
                goto append_failed;
        } else if (strcmp(tag, "details") == 0) {
            if (!reader_extract_boolean_attribute(output, node, "open"))
                goto append_failed;
        } else if (strcmp(tag, "form") == 0) {
            if (!reader_extract_literal(output, " method=\"get\"")
                || !reader_extract_attribute(output, node, "action")
                || !reader_extract_attribute(output, node, "role")
                || !reader_extract_attribute(output, node, "aria-label"))
                goto append_failed;
        } else if (strcmp(tag, "label") == 0) {
            if (!reader_extract_prefixed_anchor_attribute(
                    output, node, "for", false, NULL)) goto append_failed;
        } else if (strcmp(tag, "input") == 0) {
            if (!reader_extract_attribute(output, node, "type")
                || !reader_extract_attribute(output, node, "name")
                || (live_control_value != NULL
                    ? !reader_extract_value_attribute(
                          output, "value", live_control_value,
                          live_control_value_length)
                    : !reader_extract_attribute(output, node, "value"))
                || !reader_extract_attribute(output, node, "placeholder")
                || !reader_extract_attribute(output, node, "aria-label")
                || !reader_extract_attribute(output, node, "autocomplete")
                || !reader_extract_boolean_attribute(
                       output, node, "readonly")
                || !reader_extract_boolean_attribute(
                       output, node, "required")) goto append_failed;
        } else if (strcmp(tag, "select") == 0
                   || strcmp(tag, "textarea") == 0
                   || strcmp(tag, "button") == 0) {
            if (!reader_extract_attribute(output, node, "name")
                || (empty_submit_input
                    ? (!reader_extract_value_attribute(output, "value",
                          submit_value, submit_value_length)
                       || !reader_extract_literal(output, " type=\"submit\""))
                    : (!reader_extract_attribute(output, node, "value")
                       || !reader_extract_attribute(output, node, "type")))
                || !reader_extract_attribute(output, node, "placeholder")
                || !reader_extract_attribute(output, node, "aria-label")
                || (strcmp(tag, "textarea") == 0
                    && !reader_extract_boolean_attribute(
                           output, node, "readonly"))
                || !reader_extract_boolean_attribute(
                       output, node, "required")) goto append_failed;
        } else if (strcmp(tag, "option") == 0) {
            if (!reader_extract_attribute(output, node, "value")
                || !reader_extract_option_selected(output, node))
                goto append_failed;
        } else if (strcmp(tag, "abbr") == 0
                   || strcmp(tag, "blockquote") == 0
                   || strcmp(tag, "q") == 0) {
            const char *attribute = strcmp(tag, "abbr") == 0
                ? "title" : "cite";
            if (!reader_extract_attribute(output, node, attribute))
                goto append_failed;
        }
        if (!reader_extract_append(output, ">", 1u)) goto append_failed;
        output->nodes++;
    }
    bool link_opened = output->basic_mode && emitted && strcmp(tag, "a") == 0;
    if (mark_main) {
        size_t id_length = 0;
        const char *id = document_attribute(node, "id", &id_length);
        output->basic_main = true;
        output->basic_has_main_shortcut = output->document->base_href_snapshot == NULL
            && id != NULL && id_length != 0u
            && output->basic_first_fragment != NULL
            && output->basic_first_fragment_length == id_length
            && memcmp(output->basic_first_fragment, id, id_length) == 0;
    }
    if (link_opened) output->link_depth++;
    bool meaningful = emitted
        && (strcmp(tag, "img") == 0 || strcmp(tag, "video") == 0
            || strcmp(tag, "audio") == 0 || strcmp(tag, "form") == 0
            || strcmp(tag, "input") == 0 || strcmp(tag, "select") == 0
            || strcmp(tag, "textarea") == 0
            || strcmp(tag, "button") == 0);
    bool child_in_admitted_form = admitted_form;
    uint32_t text_before_children = output->visible_text_bytes;
    if (output->basic_mode && admitted_form
        && (!control_admitted || !basic_control_safe)
        && (document_node_is_tag(node, LXB_TAG_SELECT)
            || document_node_is_tag(node, LXB_TAG_TEXTAREA)
            || document_node_is_tag(node, LXB_TAG_BUTTON))) {
        child_in_admitted_form = false;
    }
    if (emitted && strcmp(tag, "textarea") == 0
        && live_control_value != NULL) {
        bool value_meaningful = false;
        if (!reader_extract_escaped(
                output, live_control_value, live_control_value_length,
                false, &value_meaningful)) goto append_failed;
        if (value_meaningful) {
            output->visible_text_bytes = reader_add_u32(
                output->visible_text_bytes,
                reader_visible_text_bytes(
                    live_control_value, live_control_value_length));
        }
    } else {
        if (node == output->reading_root) {
            output->reading_root = NULL;
            for (size_t i = 0; i < 3u; i++) {
                lxb_dom_node_t *part = output->reading_parts[i];
                if (part == NULL) continue;
                bool already_emitted = false;
                for (lxb_dom_node_t *at = part; at != NULL; at = at->parent) {
                    for (size_t j = 0; j < i; j++)
                        already_emitted = already_emitted || at == output->promoted[j];
                    if (at == node) break;
                }
                if (already_emitted) continue;
                bool part_meaningful = false;
                if (!reader_extract_node(output, part, depth + 1u, false,
                        false, &part_meaningful)) return false;
                output->promoted[i] = part;
                meaningful = meaningful || part_meaningful;
            }
        }
        for (lxb_dom_node_t *child = node->first_child;
             child != NULL && !output->truncated; child = child->next) {
            bool child_meaningful = false;
            if (!reader_extract_node(
                    output, child, depth + 1u, child_in_admitted_form,
                    in_layout_table,
                    &child_meaningful)) return false;
            meaningful = meaningful || child_meaningful;
        }
    }
    if (link_opened) output->link_depth--;
    if (output->basic_mode && emitted && strcmp(tag, "button") == 0
        && !output->truncated && output->nodes < output->node_limit
        && output->visible_text_bytes == text_before_children
        && !reader_extract_basic_submit_caption(output, node)) return false;
    if (mark_main && !meaningful) {
        /* A later retained landmark can still win. Do not leave a marker
           for an empty wrapper earlier in the serialized document. */
        memset(output->data + main_marker_at, ' ', sizeof(" " READER_BASIC_MAIN_MARKER) - 1u);
        output->basic_main = main_checkpoint;
        output->basic_has_main_shortcut = shortcut_checkpoint;
    }
    if (inert_button && meaningful && !output->truncated
        && !reader_extract_separator(output)) goto append_failed;
    /* Replaced content and controls are inline content of the line. */
    if (basic_lines && emitted && !block_tag
        && (strcmp(tag, "img") == 0 || strcmp(tag, "video") == 0
            || strcmp(tag, "audio") == 0 || strcmp(tag, "input") == 0
            || strcmp(tag, "select") == 0 || strcmp(tag, "textarea") == 0
            || strcmp(tag, "button") == 0)) {
        /* A small image stays on the line; a larger one ends it. */
        if (strcmp(tag, "img") != 0) {
            output->line_open = true;
            output->line_icon = false;
            output->line_text = NULL;
        } else if (compact_image) {
            output->line_icon = !output->line_open || output->line_icon;
            output->line_open = true;
            output->line_text = NULL;
        } else {
            output->line_open = false;
            output->break_pending = false;
            output->line_text = NULL;
            output->line_icon = false;
        }
    }
    if (output->truncated && emitted && strcmp(tag, "form") == 0) {
        /* A shortened Basic view may end mid-page, but never mid-form: a
           form missing the controls after the cut would submit a different
           query than the page's own. Withdraw the whole form instead. */
        reader_extract_rewind(output, checkpoint);
        output->nodes = nodes_checkpoint;
        output->mapped_anchors = anchors_checkpoint;
        output->retained_forms = forms_checkpoint;
        output->retained_controls = controls_checkpoint;
        output->kept_visible_controls = kept_visible_checkpoint;
        output->basic_main = main_checkpoint;
        output->basic_has_main_shortcut = shortcut_checkpoint;
        output->line_open = line_open_checkpoint;
        output->break_pending = break_pending_checkpoint;
        output->line_text = line_text_checkpoint;
        output->line_icon = line_icon_checkpoint;
        return true;
    }
    if (emitted && strcmp(tag, "img") != 0 && strcmp(tag, "source") != 0
        && strcmp(tag, "input") != 0
        && strcmp(tag, "br") != 0 && strcmp(tag, "hr") != 0) {
        bool previous_tail_mode = output->tail_mode;
        if (output->truncated) output->tail_mode = true;
        if (!reader_extract_literal(output, "</")
            || !reader_extract_literal(output, tag)
            || !reader_extract_append(output, ">", 1u)) {
            output->tail_mode = previous_tail_mode;
            return false;
        }
        output->tail_mode = previous_tail_mode;
    }
    if (block_tag && output->basic_mode) {
        output->line_open = false;
        output->break_pending = false;
        output->line_text = NULL;
        output->line_icon = false;
    }
    if (folded_navigation) {
        bool previous_tail_mode = output->tail_mode;
        if (output->truncated) output->tail_mode = true;
        bool closed = reader_extract_literal(output, "</details>");
        output->tail_mode = previous_tail_mode;
        if (!closed) return false;
        output->line_open = false;
        output->break_pending = false;
        output->line_text = NULL;
        output->line_icon = false;
    }
    if (!output->truncated && emitted && !meaningful
        && !retained_anchor_identity
        && (folded_navigation || reader_prune_when_empty(tag))) {
        reader_extract_rewind(output, checkpoint);
        output->nodes = nodes_checkpoint;
        output->mapped_anchors = anchors_checkpoint;
        output->basic_main = main_checkpoint;
        output->basic_has_main_shortcut = shortcut_checkpoint;
        output->line_open = line_open_checkpoint;
        output->break_pending = break_pending_checkpoint;
        output->line_text = line_text_checkpoint;
        output->line_icon = line_icon_checkpoint;
        return true;
    }
    if (!output->truncated && separated_wrapper
        && !reader_extract_separator(output)) goto append_failed;
    if (separated_wrapper && basic_lines && meaningful && output->line_open)
        output->break_pending = true;
    if (link_opened && meaningful && nodes_checkpoint <= 12u
        && output->basic_first_fragment == NULL
        && !output->basic_main && reader_basic_outside_chrome(node)) {
        size_t n = 0;
        const char *href = document_attribute(node, "href", &n);
        if (href != NULL && n > 1u && href[0] == '#') {
            output->basic_first_fragment = href + 1;
            output->basic_first_fragment_length = n - 1u;
        }
    }
    if (meaningful_content != NULL) *meaningful_content = meaningful;
    return true;

append_failed:
    if (!output->truncated) return false;
    reader_extract_rewind(output, checkpoint);
    output->nodes = nodes_checkpoint;
    output->mapped_anchors = anchors_checkpoint;
    output->basic_main = main_checkpoint;
    output->basic_has_main_shortcut = shortcut_checkpoint;
    output->line_open = line_open_checkpoint;
    output->break_pending = break_pending_checkpoint;
    output->line_text = line_text_checkpoint;
    output->line_icon = line_icon_checkpoint;
    return true;
}

static bool reader_path_has_segment(const char *href, size_t length,
                                    const char *segment)
{
    size_t wanted = strlen(segment);
    for (size_t i = 0; i + wanted <= length; i++) {
        size_t after = i + wanted;
        if (href[i] == '/' && strncasecmp(href + i, segment, wanted) == 0
            && (after == length || href[after] == '/'
                || href[after] == '?' || href[after] == '#'
                || href[after] == '&' || href[after] == '='))
            return true;
    }
    return false;
}

static bool reader_date_shaped_path(const char *href, size_t length)
{
    for (size_t i = 0; i + 8u <= length; i++) {
        if (href[i] != '/') continue;
        const char *at = href + i + 1u;
        bool year_month = isdigit((unsigned char) at[0])
            && isdigit((unsigned char) at[1])
            && isdigit((unsigned char) at[2])
            && isdigit((unsigned char) at[3])
            && (at[4] == '-' || at[4] == '/')
            && isdigit((unsigned char) at[5])
            && isdigit((unsigned char) at[6]);
        if (!year_month) continue;
        size_t after_month = i + 8u;
        if (after_month == length || href[after_month] == '/'
            || href[after_month] == '-' || href[after_month] == '?'
            || href[after_month] == '#') return true;
    }
    return false;
}

static bool reader_watch_href(const char *href, size_t length)
{
    if (href == NULL || length == 0 || reader_date_shaped_path(href, length))
        return false;
    static const char *const excluded[] = {
        "/tag", "/tags", "/category", "/categories", "/search",
        "/page", "/pagination", "/login", "/signin", "/register"
    };
    for (size_t i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++)
        if (reader_path_has_segment(href, length, excluded[i])) return false;
    if (reader_slice_contains_ci(href, length, "?viewkey=")
        || reader_slice_contains_ci(href, length, "&viewkey=")
        || reader_path_has_segment(href, length, "/watch")
        || reader_slice_contains_ci(href, length, "/video-")
        || reader_slice_contains_ci(href, length, "/video.")) return true;
    for (size_t i = 0; i < length; i++) {
        if (href[i] != '/' || i + 4u >= length) continue;
        size_t at = i + 1u;
        size_t digits = 0;
        while (at < length && isdigit((unsigned char) href[at])) {
            at++;
            digits++;
        }
        if (digits >= 4u
            && (at == length || href[at] == '/' || href[at] == '?'
                || href[at] == '#' || href[at] == '.')) return true;
    }
    return false;
}

static const char *reader_nested_image_alt(lxb_dom_node_t *anchor,
                                           size_t *length)
{
    *length = 0;
    lxb_dom_node_t *boundary = anchor == NULL ? NULL : anchor->parent;
    lxb_dom_node_t *node = anchor;
    size_t visited = 0;
    while (node != NULL && node != boundary && visited++ < 64u) {
        if (document_node_is_tag(node, LXB_TAG_IMG)) {
            const char *alt = document_attribute(node, "alt", length);
            if (alt != NULL && *length != 0) return alt;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        for (;;) {
            if (node->next != NULL) {
                node = node->next;
                break;
            }
            node = node->parent;
            if (node == NULL || node == boundary) break;
        }
    }
    return NULL;
}

static bool reader_title_badge_element(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    size_t length = 0;
    const char *class_name = document_attribute(node, "class", &length);
    return reader_slice_contains_ci(class_name, length, "badge")
        || reader_slice_contains_ci(class_name, length, "quality");
}

static uint32_t reader_anchor_title_bytes(lxb_dom_node_t *anchor)
{
    lxb_dom_node_t *boundary = anchor == NULL ? NULL : anchor->parent;
    lxb_dom_node_t *node = anchor;
    size_t visited = 0;
    size_t hidden_depth = 0;
    uint32_t bytes = 0;
    while (node != NULL && node != boundary && visited++ < 64u) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node != anchor && reader_title_badge_element(node))
            hidden_depth++;
        if (node->type == LXB_DOM_NODE_TYPE_TEXT && hidden_depth == 0) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            bytes = reader_add_u32(
                bytes, reader_visible_text_bytes(text, length));
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        for (;;) {
            if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
                && node != anchor && reader_title_badge_element(node))
                hidden_depth--;
            if (node->next != NULL) {
                node = node->next;
                break;
            }
            node = node->parent;
            if (node == NULL || node == boundary) break;
        }
    }
    return bytes;
}

static uint16_t reader_title_quality(lxb_dom_node_t *anchor,
                                     const ReaderNodeStat *stat,
                                     const char **label,
                                     uint16_t *label_length)
{
    *label = NULL;
    *label_length = 0;
    size_t length = 0;
    const char *title = document_attribute(anchor, "title", &length);
    if (title == NULL || length == 0)
        title = document_attribute(anchor, "aria-label", &length);
    if (title != NULL && length != 0) {
        *label = title;
        *label_length = (uint16_t) (length > READER_LABEL_LIMIT
            ? READER_LABEL_LIMIT : length);
        return (uint16_t) (49152u
            + (length > 16383u ? 16383u : length));
    }
    uint32_t text = stat == NULL ? 0u : reader_anchor_title_bytes(anchor);
    if (text != 0) return (uint16_t) (32768u
        + (text > 16383u ? 16383u : text));
    title = reader_nested_image_alt(anchor, &length);
    if (title != NULL && length != 0) {
        *label = title;
        *label_length = (uint16_t) (length > READER_LABEL_LIMIT
            ? READER_LABEL_LIMIT : length);
        return (uint16_t) (16384u
            + (length > 16383u ? 16383u : length));
    }
    return 0;
}

static uint16_t reader_common_ancestor(const ReaderNodeStat *stats,
                                       uint16_t left, uint16_t right)
{
    for (size_t left_depth = 0;
         left != READER_INVALID_INDEX && left_depth < 6u;
         left_depth++, left = stats[left].parent) {
        uint16_t candidate = right;
        for (size_t right_depth = 0;
             candidate != READER_INVALID_INDEX && right_depth < 6u;
             right_depth++, candidate = stats[candidate].parent)
            if (candidate == left) return left;
    }
    return READER_INVALID_INDEX;
}

static uint16_t reader_entry_container(
    const ReaderNodeStat *stats, uint16_t anchor_index)
{
    uint16_t at = stats[anchor_index].parent;
    uint16_t fallback = anchor_index;
    for (size_t depth = 0; at != READER_INVALID_INDEX && depth < 4u;
         depth++, at = stats[at].parent) {
        fallback = at;
        if ((stats[at].flags & (READER_STAT_IMAGE | READER_STAT_META)) != 0)
            return fallback;
    }
    return fallback;
}

static bool reader_journal_contains(const ReaderMutationJournal *journal,
                                    lxb_dom_node_t *node, const char *name)
{
    for (size_t i = 0; journal != NULL && i < journal->count; i++)
        if (journal->items[i].node == node
            && strcmp(journal->items[i].name, name) == 0) return true;
    return false;
}

static bool reader_set_marker_slice(ReaderMutationJournal *journal,
                                    lxb_dom_node_t *node, const char *name,
                                    const char *value, size_t length)
{
    if (journal == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || value == NULL || length == 0) return false;
    if (reader_journal_contains(journal, node, name)) return true;
    if (reader_has_attribute(node, name)
        || journal->count == journal->capacity) return false;
    if (journal->dry_run) {
        journal->items[journal->count++] = (ReaderMarkerUndo) {
            .node = node,
            .name = name
        };
        return true;
    }
    if (lxb_dom_element_set_attribute(
            lxb_dom_interface_element(node),
            (const lxb_char_t *) name, strlen(name),
            (const lxb_char_t *) value, length) == NULL) return false;
    journal->items[journal->count++] = (ReaderMarkerUndo) {
        .node = node,
        .name = name
    };
    return true;
}

static bool reader_set_marker(ReaderMutationJournal *journal,
                              lxb_dom_node_t *node, const char *name,
                              const char *value)
{
    return reader_set_marker_slice(
        journal, node, name, value, value == NULL ? 0u : strlen(value));
}

static void reader_rollback_markers(ReaderMutationJournal *journal)
{
    if (journal != NULL && journal->dry_run) {
        journal->count = 0;
        return;
    }
    while (journal != NULL && journal->count != 0) {
        ReaderMarkerUndo *undo = &journal->items[--journal->count];
        (void) lxb_dom_element_remove_attribute(
            lxb_dom_interface_element(undo->node),
            (const lxb_char_t *) undo->name, strlen(undo->name));
    }
}

static bool reader_mark_path(ReaderMutationJournal *journal,
                             lxb_dom_node_t *node, lxb_dom_node_t *body)
{
    for (node = node == NULL ? NULL : node->parent;
         node != NULL; node = node->parent) {
        if (!reader_set_marker(
                journal, node, "data-tilefinch-reader-path", "1"))
            return false;
        if (node == body) return true;
    }
    return false;
}

static bool reader_descends_from(const ReaderNodeStat *stats,
                                 uint16_t child, uint16_t ancestor)
{
    for (uint16_t at = child; at != READER_INVALID_INDEX;
         at = stats[at].parent)
        if (at == ancestor) return true;
    return false;
}

static bool reader_mark_entry_parts(const ReaderNodeStat *stats,
                                    size_t count, ReaderEntry *entry,
                                    ReaderMutationJournal *journal)
{
    uint16_t container = entry->container;
    uint16_t title = entry->title;
    if (container >= count || title >= count
        || !reader_set_marker(journal, stats[container].node,
                              "data-tilefinch-reader-entry", "1")
        || !reader_set_marker(journal, stats[title].node,
                              "data-tilefinch-reader-title", "1"))
        return false;
    if (entry->label != NULL && entry->label_length != 0
        && !reader_set_marker_slice(
               journal, stats[title].node, "data-tilefinch-reader-label",
               entry->label, entry->label_length)) return false;
    bool thumbnail_marked = false;
    bool meta_marked = false;
    for (size_t i = container + 1u; i < count; i++) {
        if (!reader_descends_from(stats, (uint16_t) i, container)) break;
        if (!thumbnail_marked && document_node_is_tag(stats[i].node, LXB_TAG_IMG)) {
            thumbnail_marked = reader_set_marker(
                journal, stats[i].node,
                "data-tilefinch-reader-thumb", "1");
            if (!thumbnail_marked) return false;
        }
        if (!meta_marked && (stats[i].own_flags & READER_STAT_META) != 0) {
            meta_marked = reader_set_marker(
                journal, stats[i].node,
                "data-tilefinch-reader-meta", "1");
            if (!meta_marked) return false;
        }
        size_t class_length = 0;
        const char *class_name = document_attribute(
            stats[i].node, "class", &class_length);
        if (i != title && reader_descends_from(stats, (uint16_t) i, title)
            && stats[i].text_bytes <= 16u
            && ((stats[i].own_flags & READER_STAT_META) != 0
                || reader_slice_contains_ci(
                       class_name, class_length, "badge")
                || reader_slice_contains_ci(
                       class_name, class_length, "quality"))) {
            if (!reader_set_marker(
                    journal, stats[i].node,
                    "data-tilefinch-reader-hide", "1"))
                return false;
        }
    }
    return true;
}

/* Automatic Reader replaces the page with its extraction, so it engages
   only on a clear article. The October 2026 site census showed what
   separates one from a front page, product page or application shell that
   also has a dense text region:
   - a page title (an h1) inside the extracted root;
   - prose: at least five paragraphs of 120 bytes or more of their own text
     with at most a quarter of it in links, making up at least a third of the
     root's paragraphs, and with preformatted text, at least half of the
     root's non-link text (a front page's short teasers and a converter's
     label paragraphs fail this; reviews in list items do not count);
   - at most two headline links: h2-h4 headings whose text is mostly a link
     to another page (npr.org's front page has 44; a heading's own fragment
     link, as on MDN, is not a headline link).
   An authored <article> root with a heading needs only the headline rule. */
#define READER_AUTO_PROSE_PARAGRAPH_BYTES 120u
#define READER_AUTO_PROSE_PARAGRAPHS 5u
#define READER_AUTO_HEADLINE_LINKS 2u

static size_t reader_subtree_end(const ReaderNodeStat *stats, size_t count,
                                 size_t root)
{
    /* Records are in document order, so a subtree is contiguous and ends at
       the first record whose parent precedes the root. */
    size_t end = root + 1u;
    while (end < count && stats[end].parent != READER_INVALID_INDEX
           && stats[end].parent >= root)
        end++;
    return end;
}

static uint32_t reader_own_content(const ReaderNodeStat *stat)
{
    return stat->text_bytes > stat->link_bytes
        ? stat->text_bytes - stat->link_bytes : 0u;
}

static bool reader_heading_links_away(const ReaderNodeStat *stats,
                                      size_t count, size_t heading)
{
    const ReaderNodeStat *stat = &stats[heading];
    if (stat->text_bytes == 0u || stat->link_bytes * 2u < stat->text_bytes)
        return false;
    lxb_dom_node_t *anchor = NULL;
    size_t end = reader_subtree_end(stats, count, heading);
    for (size_t i = heading + 1u; i < end && anchor == NULL; i++)
        if ((stats[i].own_flags & READER_STAT_OWN_LINK) != 0)
            anchor = stats[i].node;
    uint16_t at = stat->parent;
    for (size_t depth = 0; anchor == NULL && at != READER_INVALID_INDEX
         && depth < 8u; depth++, at = stats[at].parent)
        if ((stats[at].own_flags & READER_STAT_OWN_LINK) != 0)
            anchor = stats[at].node;
    size_t length = 0;
    const char *href = anchor == NULL ? NULL
        : document_attribute(anchor, "href", &length);
    return href == NULL || length == 0u || href[0] != '#';
}

static bool reader_article_is_clear(const ReaderNodeStat *stats,
                                    size_t count, size_t root)
{
    if (root >= count
        || (stats[root].flags & READER_STAT_OWN_STYLE_HIDDEN) != 0) return false;
    size_t end = reader_subtree_end(stats, count, root);
    uint32_t prose = 0;
    size_t paragraphs = 0, prose_paragraphs = 0, headlines = 0, titles = 0;
    for (size_t i = root; i < end; i++) {
        const ReaderNodeStat *stat = &stats[i];
        if ((stat->flags & (READER_STAT_EXCLUDED | READER_STAT_OWN_STYLE_HIDDEN)) != 0) continue;
        if (document_node_is_tag(stat->node, LXB_TAG_H1)) titles++;
        if ((document_node_is_tag(stat->node, LXB_TAG_H2)
             || document_node_is_tag(stat->node, LXB_TAG_H3)
             || document_node_is_tag(stat->node, LXB_TAG_H4))
            && reader_heading_links_away(stats, count, i)) headlines++;
        if (document_node_is_tag(stat->node, LXB_TAG_P)) {
            paragraphs++;
            uint32_t own = reader_own_content(stat);
            if (own >= READER_AUTO_PROSE_PARAGRAPH_BYTES
                && stat->link_bytes * 4u <= stat->text_bytes) {
                prose_paragraphs++;
                prose = reader_add_u32(prose, own);
            }
        } else if (document_node_is_tag(stat->node, LXB_TAG_PRE)) {
            prose = reader_add_u32(prose, reader_own_content(stat));
        }
    }
    if (headlines > READER_AUTO_HEADLINE_LINKS) return false;
    if (document_node_is_tag(stats[root].node, LXB_TAG_ARTICLE)
        && (stats[root].flags & READER_STAT_HEADING) != 0) return true;
    return titles != 0u
        && prose_paragraphs >= READER_AUTO_PROSE_PARAGRAPHS
        && prose_paragraphs * 3u >= paragraphs
        && (uint64_t) prose * 2u
               >= (uint64_t) reader_own_content(&stats[root]);
}

static bool reader_prepare_listing(const ReaderNodeStat *stats, size_t count,
                                   ReaderEntry *entries, size_t entry_count,
                                   lxb_dom_node_t *body,
                                   ReaderDocumentAnalysis *analysis,
                                   uint16_t *listing_root,
                                   ReaderMutationJournal *journal)
{
    uint16_t best_root = READER_INVALID_INDEX;
    size_t best_count = 0;
    for (size_t i = 0; i < entry_count; i++) {
        uint16_t container = entries[i].container;
        uint16_t root = container >= count
            ? READER_INVALID_INDEX : stats[container].parent;
        if (root == READER_INVALID_INDEX) continue;
        size_t clustered = 0;
        for (size_t j = 0; j < entry_count; j++)
            if (entries[j].container < count
                && stats[entries[j].container].parent == root) clustered++;
        if (clustered > best_count) {
            best_count = clustered;
            best_root = root;
        }
    }
    if (best_count < 8u || best_root == READER_INVALID_INDEX) return true;
    if (!reader_set_marker(
            journal, stats[best_root].node,
            "data-tilefinch-reader-list", "1")
        || !reader_mark_path(journal, stats[best_root].node, body)) return false;
    size_t marked = 0;
    for (size_t i = 0; i < entry_count; i++) {
        if (entries[i].container >= count
            || stats[entries[i].container].parent != best_root) continue;
        if (!reader_mark_entry_parts(
                stats, count, &entries[i], journal)) return false;
        marked++;
    }
    analysis->listing_entries = (uint16_t) marked;
    *listing_root = best_root;
    return true;
}

static bool reader_prepare_article(const ReaderNodeStat *stats, size_t count,
                                   lxb_dom_node_t *body,
                                   ReaderDocumentAnalysis *analysis,
                                   uint16_t *article_root,
                                   ReaderMutationJournal *journal,
                                   bool declared_media)
{
    uint16_t winner = READER_INVALID_INDEX;
    uint32_t best_score = 0;
    uint16_t semantic_winner = READER_INVALID_INDEX;
    uint32_t semantic_score = 0;
    uint16_t main_winner = READER_INVALID_INDEX;
    uint32_t main_score = 0;
    for (size_t i = 0; i < count; i++) {
        const ReaderNodeStat *stat = &stats[i];
        if ((stat->flags & READER_STAT_EXCLUDED) != 0
            || stat->text_bytes < 240u
            || !(document_node_is_tag(stat->node, LXB_TAG_ARTICLE)
                 || document_node_is_tag(stat->node, LXB_TAG_MAIN)
                 || document_node_is_tag(stat->node, LXB_TAG_SECTION)
                 || document_node_is_tag(stat->node, LXB_TAG_DIV))) continue;
        uint32_t content_bytes = stat->text_bytes > stat->link_bytes
            ? stat->text_bytes - stat->link_bytes : 0u;
        if (content_bytes <= stat->text_bytes / 2u) continue;
        uint32_t score = reader_add_u32(
            content_bytes, (uint32_t) stat->paragraphs * 80u);
        if ((document_node_is_tag(stat->node, LXB_TAG_MAIN)
             || reader_attribute_equals_ci_trimmed(stat->node, "role", "main"))
            && score > main_score) {
            main_score = score;
            main_winner = (uint16_t) i;
        }
        /* Prefer the page's authored semantic article over an otherwise
           identical main/div wrapper. This also gives auto-Reader a concrete
           content-shape signal instead of treating every prose-heavy landing
           page as a high-confidence article. */
        if (document_node_is_tag(stat->node, LXB_TAG_ARTICLE))
            score = reader_add_u32(score, 160u);
        if (document_node_is_tag(stat->node, LXB_TAG_ARTICLE)
            && content_bytes >= 600u && stat->paragraphs >= 3u
            && score > semantic_score) {
            semantic_score = score;
            semantic_winner = (uint16_t) i;
        }
        if (score > best_score) {
            best_score = score;
            winner = (uint16_t) i;
        }
    }
    /* A containing main/div gains every recommendation paragraph. Its
       larger aggregate must not displace a substantial authored article. */
    if (semantic_winner != READER_INVALID_INDEX
        && winner != READER_INVALID_INDEX
        && reader_descends_from(stats, semantic_winner, winner))
        winner = semantic_winner;
    else if (main_winner != READER_INVALID_INDEX
        && winner != READER_INVALID_INDEX
        && reader_descends_from(stats, main_winner, winner)
        && (uint64_t) main_score * 4u >= (uint64_t) best_score * 3u)
        winner = main_winner;
    if (winner == READER_INVALID_INDEX) return true;
    const ReaderNodeStat *selected = &stats[winner];
    uint32_t visible = analysis->visible_text_bytes;
    uint32_t threshold = (visible / 100u) * 35u
        + ((visible % 100u) * 35u + 99u) / 100u;
    bool dominant = selected->text_bytes >= (declared_media ? 256u : 600u)
        && selected->paragraphs >= (declared_media ? 2u : 3u)
        && visible != 0 && selected->text_bytes >= threshold;
    if (!dominant) return true;
    if (!reader_set_marker(journal, selected->node,
                           "data-tilefinch-reader-article", "1")
        || !reader_mark_path(journal, selected->node, body)) return false;
    *article_root = winner;
    return true;
}

static bool reader_prepare_watch(const ReaderNodeStat *stats, size_t count,
                                 uint16_t media_index,
                                 lxb_dom_node_t *body,
                                 uint16_t *article_root,
                                 ReaderMutationJournal *journal)
{
    uint16_t winner = READER_INVALID_INDEX;
    if (media_index < count) {
        winner = media_index;
        bool semantic_root = false;
        for (size_t depth = 0; winner != READER_INVALID_INDEX && depth < 6u;
             depth++) {
            if (document_node_is_tag(stats[winner].node, LXB_TAG_MAIN)
                || document_node_is_tag(stats[winner].node, LXB_TAG_ARTICLE)) {
                semantic_root = true;
                break;
            }
            uint16_t parent = stats[winner].parent;
            if (parent == READER_INVALID_INDEX || parent == 0u) break;
            winner = parent;
        }
        if (!semantic_root || winner == READER_INVALID_INDEX
            || (stats[winner].flags & READER_STAT_HEADING) == 0) {
            winner = READER_INVALID_INDEX;
        }
    } else {
        uint32_t best_score = 0;
        for (size_t i = 1; i < count; i++) {
            const ReaderNodeStat *stat = &stats[i];
            if ((stat->flags & READER_STAT_EXCLUDED) != 0
                || !(document_node_is_tag(stat->node, LXB_TAG_MAIN)
                     || document_node_is_tag(stat->node, LXB_TAG_ARTICLE))) continue;
            uint32_t content = stat->text_bytes > stat->link_bytes
                ? stat->text_bytes - stat->link_bytes : 0u;
            uint32_t score = reader_add_u32(content,
                document_node_is_tag(stat->node, LXB_TAG_ARTICLE) ? 256u : 128u);
            if (score > best_score) {
                best_score = score;
                winner = (uint16_t) i;
            }
        }
    }
    if (winner == READER_INVALID_INDEX || winner == 0u) return true;
    if (!reader_set_marker(journal, stats[winner].node,
                           "data-tilefinch-reader-article", "1")
        || !reader_mark_path(journal, stats[winner].node, body)) return false;
    *article_root = winner;
    return true;
}

/* One ownership boundary for every extracted presentation. The caller owns
   body markers and document_refresh rollback; this helper only constructs,
   populates, and connects the bounded native root. */
static bool reader_commit_extracted_root(
    PocDocument *document, lxb_dom_node_t *body,
    const ReaderExtractBuffer *output, ReaderPageKind kind,
    bool connect_root, lxb_dom_node_t **installed_root)
{
    if (installed_root != NULL) *installed_root = NULL;
    if (document == NULL || document->html == NULL || body == NULL
        || output == NULL || output->data == NULL) return false;
    static const lxb_char_t root_name[] = "main";
    lxb_dom_element_t *element = lxb_dom_document_create_element(
        &document->html->dom_document, root_name,
        sizeof(root_name) - 1u, NULL);
    lxb_dom_node_t *root = element == NULL
        ? NULL : lxb_dom_interface_node(element);
    const char *kind_name = reader_page_kind_name(kind);
    bool okay = root != NULL;
    if (okay) okay = lxb_dom_element_set_attribute(
        element, (const lxb_char_t *) "data-tilefinch-reader-root",
        sizeof("data-tilefinch-reader-root") - 1u,
        (const lxb_char_t *) kind_name, strlen(kind_name)) != NULL;
    if (okay && output->truncated)
        okay = lxb_dom_element_set_attribute(
            element,
            (const lxb_char_t *) "data-tilefinch-reader-truncated",
            sizeof("data-tilefinch-reader-truncated") - 1u,
            (const lxb_char_t *) "1", 1u) != NULL;
    if (okay) okay = lxb_dom_element_set_attribute(
        element, (const lxb_char_t *) "hidden", 6u,
        (const lxb_char_t *) "hidden", 6u) != NULL;
    if (okay) okay = document_set_element_inner_html(
        document, root, output->data, output->length);
    if (okay && connect_root) okay = lxb_dom_node_append_child(body, root)
        == LXB_DOM_EXCEPTION_OK;
    if (!okay && root != NULL) {
        if (root->parent != NULL) lxb_dom_node_remove(root);
        lxb_dom_node_destroy_deep(root);
    }
    if (okay && installed_root != NULL) *installed_root = root;
    return okay;
}

/* This search runs only over a freshly parsed, native-authored Reader root,
   before author script can run. It converts the diagnostic marker into exact
   pointer provenance used by layout and activation. */
static lxb_dom_node_t *reader_find_generated_media_card(
    lxb_dom_node_t *root)
{
    if (root == NULL) return NULL;
    for (lxb_dom_node_t *node = root->first_child;
         node != NULL; node = node->next) {
        size_t marker_length = 0u;
        const char *marker = document_attribute(
            node, "data-tilefinch-declared-media-card", &marker_length);
        if (marker != NULL && marker_length == sizeof("reader") - 1u
            && memcmp(marker, "reader", sizeof("reader") - 1u) == 0) {
            return node;
        }
    }
    return NULL;
}

static void reader_forget_generated_media_card(PocDocument *document)
{
    if (document != NULL) document->reader_declared_video_card_node = NULL;
}

static bool reader_install_extracted_tree(
    PocDocument *document, lxb_dom_node_t *body,
    const LayoutDocument *source_layout,
    const ReaderNodeStat *stats, size_t count,
    ReaderPageKind kind, uint16_t article_root, uint16_t listing_root,
    const MediaDeclaredVideo *declared_video,
    bool synthesize_declared_video,
    ReaderDocumentAnalysis *analysis, bool install,
    bool require_complete, bool connect_root,
    bool *meaningful_output, lxb_dom_node_t **installed_root)
{
    if (meaningful_output != NULL) *meaningful_output = false;
    if (installed_root != NULL) *installed_root = NULL;
    if (document == NULL || document->budget == NULL || document->html == NULL
        || body == NULL || stats == NULL || count == 0
        || kind == READER_PAGE_RAW) return false;
    ReaderExtractBuffer output;
    if (!reader_extract_begin(&output, document, false)) return false;
    output.source_layout = source_layout;
    bool okay = reader_extract_literal(
        &output, "<header><strong>Reader</strong></header>");
    if (okay && synthesize_declared_video)
        okay = reader_extract_declared_video(&output, declared_video);
    bool article_meaningful = false;
    if (okay && article_root < count) {
        if (kind == READER_PAGE_ARTICLE) {
            lxb_dom_node_t *parts[3] = {0};
            /* A page title may be a sibling of the selected prose subtree.
               Use only its enclosing main landmark, not an unrelated title
               elsewhere on a multi-article page. */
            size_t title_start = article_root;
            for (uint16_t at = stats[article_root].parent;
                 at != READER_INVALID_INDEX; at = stats[at].parent) {
                if (document_node_is_tag(stats[at].node, LXB_TAG_ARTICLE)) break;
                if (document_node_is_tag(stats[at].node, LXB_TAG_MAIN)
                    || reader_attribute_equals_ci_trimmed(
                        stats[at].node, "role", "main")) {
                    title_start = at;
                    break;
                }
            }
            for (size_t i = title_start; i < article_root; i++) {
                if ((stats[i].flags & READER_STAT_EXCLUDED) == 0
                    && document_node_is_tag(stats[i].node, LXB_TAG_H1)) {
                    parts[0] = stats[i].node;
                    break;
                }
            }
            size_t end = reader_subtree_end(stats, count, article_root);
            for (size_t i = article_root; i < end; i++) {
                if ((stats[i].flags & READER_STAT_EXCLUDED) != 0) continue;
                if (parts[0] == NULL && document_node_is_tag(stats[i].node, LXB_TAG_H1)) {
                    parts[0] = stats[i].node;
                    for (uint16_t at = stats[i].parent;
                         at != READER_INVALID_INDEX && at != article_root;
                         at = stats[at].parent) {
                        if (document_node_is_tag(stats[at].node, LXB_TAG_HEADER)) {
                            parts[0] = stats[at].node;
                            break;
                        }
                    }
                }
                if (parts[1] == NULL && document_node_is_tag(stats[i].node, LXB_TAG_A)) {
                    static const char *const author[] = {"author"};
                    if (reader_attribute_has_any_token(stats[i].node, "rel", author, 1u))
                        parts[1] = stats[i].node;
                }
                if (parts[2] == NULL && document_node_is_tag(stats[i].node, LXB_TAG_P)
                    && reader_own_content(&stats[i]) >= 120u) {
                    bool caption = false;
                    for (uint16_t at = stats[i].parent;
                         at != READER_INVALID_INDEX && at != article_root;
                         at = stats[at].parent)
                        caption = caption || document_node_is_tag(stats[at].node, LXB_TAG_FIGURE)
                            || document_node_is_tag(stats[at].node, LXB_TAG_FIGCAPTION)
                            || document_node_is_tag(stats[at].node, LXB_TAG_LI);
                    if (!caption) parts[2] = stats[i].node;
                }
            }
            /* Put the reading identity and opening prose before lead media
               whose authored grid order often comes first in the DOM. Each
               source node is emitted exactly once; no text is synthesized. */
            if (parts[0] != NULL) {
                memcpy(output.reading_parts, parts, sizeof(parts));
                output.reading_root = stats[article_root].node;
            }
        }
        if (okay) okay = reader_extract_node(
            &output, stats[article_root].node, 0u, false,
            false,
            &article_meaningful);
    }
    bool listing_meaningful = false;
    if (okay && !output.truncated && listing_root < count) {
        if (kind == READER_PAGE_WATCH)
            okay = reader_extract_literal(&output, "<h2>More</h2>");
        if (okay) {
            okay = reader_extract_node(
                &output, stats[listing_root].node, 0u, false,
                false,
                &listing_meaningful);
        }
    }
    if (okay && output.truncated) {
        output.tail_mode = true;
        okay = reader_extract_literal(
            &output,
            "<p data-tilefinch-reader-truncated=\"1\">"
            "Reader view shortened to fit this device.</p>");
    }
    if (!okay) {
        budget_free(document->budget, output.data);
        return false;
    }
    bool meaningful = kind == READER_PAGE_LISTING
        ? listing_meaningful : article_meaningful;
    if (okay && !meaningful) {
        if (analysis != NULL) {
            analysis->mapped_anchors = output.mapped_anchors;
            if (output.truncated) analysis->extraction_truncated = true;
            if (output.truncated || output.bounded_out)
                analysis->bounded_out = true;
        }
        budget_free(document->budget, output.data);
        return true;
    }
    if (meaningful_output != NULL) *meaningful_output = true;
    if (analysis != NULL) {
        analysis->extracted_bytes = output.length > UINT32_MAX
            ? UINT32_MAX : (uint32_t) output.length;
        analysis->extracted_nodes = output.nodes > UINT16_MAX
            ? UINT16_MAX : (uint16_t) output.nodes;
        analysis->mapped_anchors = output.mapped_anchors;
        analysis->extraction_truncated = output.truncated;
        if (output.truncated || output.bounded_out)
            analysis->bounded_out = true;
    }
    /* Strict automatic recovery needs the complete source decision, but it
       must not pay for a second serialize-and-discard pass. Serialize once
       and decline installation transactionally when the bounded result is
       incomplete. Explicit Reader mode continues to admit the labeled,
       shortened tree. */
    if (require_complete
        && (output.truncated || output.bounded_out
            || (analysis != NULL && analysis->bounded_out))) {
        budget_free(document->budget, output.data);
        return true;
    }
    if (!install) {
        budget_free(document->budget, output.data);
        return true;
    }
    lxb_dom_node_t *root = NULL;
    okay = reader_commit_extracted_root(
        document, body, &output, kind, connect_root, &root);
    if (okay && synthesize_declared_video) {
        lxb_dom_node_t *card = reader_find_generated_media_card(root);
        if (card == NULL) {
            if (root->parent != NULL) lxb_dom_node_remove(root);
            lxb_dom_node_destroy_deep(root);
            root = NULL;
            okay = false;
        } else {
            document->reader_declared_video_card_node = card;
        }
    }
    if (okay && installed_root != NULL) *installed_root = root;
    budget_free(document->budget, output.data);
    return okay;
}

static bool reader_document_prepare_internal(
    PocDocument *document, const Stylesheet *stylesheet,
    const LayoutDocument *source_layout,
    ReaderDocumentAnalysis *analysis, bool install, bool require_complete,
    bool connect_root, lxb_dom_node_t **prepared_root)
{
    if (prepared_root != NULL) *prepared_root = NULL;
    if (analysis == NULL) return false;
    *analysis = (ReaderDocumentAnalysis) { .prepared = true };
    lxb_dom_node_t *body = document_body_node(document);
    if (document == NULL || document->budget == NULL || body == NULL)
        return true;
    if (source_layout != NULL && (stylesheet == NULL
        || source_layout->image_content_generation != document->content_generation
        || source_layout->image_style_generation != document_style_generation()
        || source_layout->image_sheet_generation != stylesheet->build_generation))
        source_layout = NULL;
    size_t capacity = document->element_count;
    if (capacity == 0) return true;
    if (capacity > READER_NODE_LIMIT) capacity = READER_NODE_LIMIT;
    ReaderNodeStat *stats = budget_calloc_category(
        document->budget, BUDGET_CATEGORY_DOM, capacity, sizeof(*stats));
    if (stats == NULL) return true;
    uint16_t stack[READER_DEPTH_LIMIT];
    ComputedStyle *style_stack = stylesheet == NULL ? NULL
        : budget_calloc_category(
              document->budget, BUDGET_CATEGORY_DOM,
              READER_DEPTH_LIMIT, sizeof(*style_stack));
    if (stylesheet != NULL && style_stack == NULL) {
        budget_free(document->budget, stats);
        return true;
    }
    ComputedStyle root_style = {0};
    bool has_root_style = style_stack != NULL && body->parent != NULL
        && body->parent->type == LXB_DOM_NODE_TYPE_ELEMENT;
    if (has_root_style)
        root_style = style_for_node(stylesheet, body->parent, NULL);
    size_t depth = 0;
    size_t count = 0;
    size_t hidden_depth = 0;
    size_t style_hidden_depth = 0;
    size_t excluded_depth = 0;
    size_t link_depth = 0;
    bool primary_media = false;
    const MediaDeclaredVideo *declared_video =
        media_declared_video_cached(document);
    bool declared_primary_media = declared_video != NULL;
    bool declared_watch_evidence = declared_primary_media
        && (declared_video->structured || declared_video->og_video
            || declared_video->og_type_video);
    bool head_media_hint = reader_document_head_media_hint(document);
    uint16_t primary_media_index = READER_INVALID_INDEX;
    lxb_dom_node_t *node = body;
    lxb_dom_node_t *boundary = body->parent;
    size_t visited = 0;
    size_t analyzed_text_bytes = 0;
    size_t next_text_cooperate_at = READER_TEXT_WORK_SLICE;
    bool okay = true;
    while (node != NULL && node != boundary) {
        if (++visited > READER_ANALYZE_VISIT_LIMIT) {
            analysis->bounded_out = true;
            break;
        }
        if ((visited & 255u) == 0
            && !tilefinch_platform_cooperate("reader-analyze", visited)) {
            analysis->bounded_out = true;
            okay = false;
            break;
        }
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            if (count == capacity && capacity == READER_NODE_LIMIT) {
                /* The element bound, like the visit bound, keeps the prefix
                   for manual Reader and rules out automatic Reader. */
                analysis->bounded_out = true;
                break;
            }
            if (count == capacity || depth == READER_DEPTH_LIMIT) {
                analysis->bounded_out = true;
                okay = false;
                break;
            }
            bool hidden = reader_hidden_element_in(document, node);
            bool style_hidden = false;
            if (style_stack != NULL) {
                const ComputedStyle *parent_style = depth == 0
                    ? (has_root_style ? &root_style : NULL)
                    : &style_stack[depth - 1u];
                style_stack[depth] = style_for_node(
                    stylesheet, node, parent_style);
                /* Reader deliberately recovers a useful server-rendered body
                   from globally hidden hydration shells. Descendant authored
                   hiding still means a player is not a visible primary media
                   experience, but it must not remove prose from extraction. */
                style_hidden = depth != 0
                    && (style_stack[depth].display == DISPLAY_NONE
                    || style_stack[depth].visibility_hidden
                    || style_stack[depth].opacity == 0u);
            }
            bool excluded = reader_excluded_region(document, node);
            bool link = document_node_is_tag(node, LXB_TAG_A);
            if (hidden) hidden_depth++;
            if (style_hidden) style_hidden_depth++;
            if (excluded) excluded_depth++;
            if (link) link_depth++;
            ReaderNodeStat *stat = &stats[count];
            stat->node = node;
            stat->parent = depth == 0 ? READER_INVALID_INDEX
                : stack[depth - 1u];
            if (hidden_depth != 0 || excluded_depth != 0)
                stat->flags |= READER_STAT_EXCLUDED;
            /* Hidden prose remains recoverable in manual Reader, but must
               not make an unrelated visible landing page an auto article.
               own_flags still records only this element for depth unwind. */
            if (style_hidden_depth != 0)
                stat->flags |= READER_STAT_OWN_STYLE_HIDDEN;
            if (hidden) stat->own_flags |= READER_STAT_OWN_HIDDEN;
            if (style_hidden)
                stat->own_flags |= READER_STAT_OWN_STYLE_HIDDEN;
            if (excluded) stat->own_flags |= READER_STAT_OWN_REGION;
            if (link) stat->own_flags |= READER_STAT_OWN_LINK;
            if (document_node_is_tag(node, LXB_TAG_IMG))
                stat->own_flags |= READER_STAT_IMAGE;
            if (document_node_is_tag(node, LXB_TAG_H1) || document_node_is_tag(node, LXB_TAG_H2)
                || document_node_is_tag(node, LXB_TAG_H3))
                stat->own_flags |= READER_STAT_HEADING;
            /* Like text, a paragraph in hidden or excluded chrome does not
               count toward any candidate. */
            if (document_node_is_tag(node, LXB_TAG_P) && hidden_depth == 0
                && excluded_depth == 0) stat->paragraphs = 1u;
            stat->flags |= stat->own_flags;
            bool media_element = hidden_depth == 0
                && style_hidden_depth == 0 && excluded_depth == 0
                && reader_primary_media_element(node);
            if (hidden_depth != 0 && reader_head_media_hint(node))
                head_media_hint = true;
            primary_media = primary_media || media_element;
            if (media_element && !document_node_is_tag(node, LXB_TAG_META)
                && primary_media_index == READER_INVALID_INDEX)
                primary_media_index = (uint16_t) count;
            stack[depth++] = (uint16_t) count++;
        } else if (node->type == LXB_DOM_NODE_TYPE_TEXT && depth != 0) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            if (hidden_depth == 0 && excluded_depth == 0) {
                ReaderVisibleTextScan text_scan = {0};
                bool has_meta = false;
                for (size_t at = 0; text != NULL && at < length;) {
                    size_t until_checkpoint = next_text_cooperate_at
                        > analyzed_text_bytes
                        ? next_text_cooperate_at - analyzed_text_bytes
                        : READER_TEXT_WORK_SLICE;
                    size_t chunk = length - at;
                    if (chunk > until_checkpoint) chunk = until_checkpoint;
                    reader_visible_text_scan(&text_scan, text + at, chunk);
                    size_t meta_start = at > 16u ? at - 16u : 0u;
                    has_meta = has_meta || reader_text_has_meta(
                        text + meta_start, at + chunk - meta_start);
                    analyzed_text_bytes += chunk;
                    at += chunk;
                    if (analyzed_text_bytes >= next_text_cooperate_at) {
                        if (!tilefinch_platform_cooperate(
                                "reader-analyze-text",
                                analyzed_text_bytes)) {
                            analysis->bounded_out = true;
                            okay = false;
                            break;
                        }
                        if (next_text_cooperate_at
                            > SIZE_MAX - READER_TEXT_WORK_SLICE) {
                            next_text_cooperate_at = SIZE_MAX;
                        } else {
                            next_text_cooperate_at += READER_TEXT_WORK_SLICE;
                        }
                    }
                }
                if (!okay) break;
                uint32_t bytes = text_scan.bytes;
                ReaderNodeStat *stat = &stats[stack[depth - 1u]];
                stat->text_bytes = reader_add_u32(stat->text_bytes, bytes);
                if (link_depth != 0)
                    stat->link_bytes = reader_add_u32(
                        stat->link_bytes, bytes);
                if (has_meta) {
                    stat->flags |= READER_STAT_META;
                    stat->own_flags |= READER_STAT_META;
                }
            }
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        for (;;) {
            if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
                const ReaderNodeStat *closing = depth == 0 ? NULL
                    : &stats[stack[depth - 1u]];
                if (closing != NULL
                    && (closing->own_flags & READER_STAT_OWN_LINK) != 0)
                    link_depth--;
                if (closing != NULL
                    && (closing->own_flags & READER_STAT_OWN_REGION) != 0)
                    excluded_depth--;
                if (closing != NULL
                    && (closing->own_flags & READER_STAT_OWN_HIDDEN) != 0)
                    hidden_depth--;
                if (closing != NULL
                    && (closing->own_flags
                        & READER_STAT_OWN_STYLE_HIDDEN) != 0)
                    style_hidden_depth--;
                depth--;
            }
            if (node->next != NULL) {
                node = node->next;
                break;
            }
            node = node->parent;
            if (node == NULL || node == boundary) break;
        }
    }
    analysis->visited_nodes = visited > UINT32_MAX
        ? UINT32_MAX : (uint32_t) visited;
    if (okay) {
        for (size_t i = count; i != 0; i--) {
            ReaderNodeStat *stat = &stats[i - 1u];
            if (stat->parent == READER_INVALID_INDEX) continue;
            ReaderNodeStat *parent = &stats[stat->parent];
            parent->text_bytes = reader_add_u32(
                parent->text_bytes, stat->text_bytes);
            parent->link_bytes = reader_add_u32(
                parent->link_bytes, stat->link_bytes);
            parent->paragraphs = (uint16_t) (
                stat->paragraphs > UINT16_MAX - parent->paragraphs
                    ? UINT16_MAX : parent->paragraphs + stat->paragraphs);
            parent->flags |= stat->flags
                & (READER_STAT_IMAGE | READER_STAT_META
                   | READER_STAT_HEADING);
        }
        if (count != 0)
            analysis->visible_text_bytes = stats[0].text_bytes;

        ReaderEntry entries[READER_ENTRY_LIMIT];
        size_t entry_count = 0;
        memset(entries, 0, sizeof(entries));
        for (size_t i = 0; i < count; i++) {
            if (!document_node_is_tag(stats[i].node, LXB_TAG_A)
                || (stats[i].flags & READER_STAT_EXCLUDED) != 0) continue;
            size_t href_length = 0;
            const char *href = document_attribute(
                stats[i].node, "href", &href_length);
            if (!reader_watch_href(href, href_length)
                || href_length > UINT16_MAX) continue;
            uint16_t container = reader_entry_container(
                stats, (uint16_t) i);
            if (container == READER_INVALID_INDEX
                || (stats[container].flags & READER_STAT_EXCLUDED) != 0
                || (stats[container].flags
                    & (READER_STAT_IMAGE | READER_STAT_META)) == 0) continue;
            size_t found = entry_count;
            for (size_t j = 0; j < entry_count; j++)
                if (entries[j].href_length == href_length
                    && memcmp(entries[j].href, href, href_length) == 0) {
                    found = j;
                    break;
                }
            const char *label = NULL;
            uint16_t label_length = 0;
            uint16_t quality = reader_title_quality(
                stats[i].node, &stats[i], &label, &label_length);
            if (found == entry_count) {
                if (entry_count == READER_ENTRY_LIMIT) continue;
                entries[entry_count++] = (ReaderEntry) {
                    .title = (uint16_t) i,
                    .container = container,
                    .href = href,
                    .label = label,
                    .href_length = (uint16_t) href_length,
                    .label_length = label_length,
                    .title_quality = quality
                };
            } else {
                uint16_t common = reader_common_ancestor(
                    stats, entries[found].container, container);
                if (common != READER_INVALID_INDEX && common != 0u)
                    entries[found].container = common;
                if (quality > entries[found].title_quality) {
                    entries[found].title = (uint16_t) i;
                    entries[found].label = label;
                    entries[found].label_length = label_length;
                    entries[found].title_quality = quality;
                }
            }
        }
        uint16_t listing = READER_INVALID_INDEX;
        uint16_t article = READER_INVALID_INDEX;
        size_t marker_capacity = count + entry_count * 4u + 4u;
        if (marker_capacity > READER_MARKER_LIMIT)
            marker_capacity = READER_MARKER_LIMIT;
        ReaderMarkerUndo *undo = marker_capacity == 0 ? NULL
            : budget_alloc_array_category(
                  document->budget, BUDGET_CATEGORY_DOM,
                  marker_capacity, sizeof(*undo));
        ReaderMutationJournal journal = {
            .items = undo,
            .capacity = marker_capacity,
            .dry_run = !install
        };
        if (marker_capacity != 0 && undo == NULL) okay = false;
        BudgetAllocationOwner previous =
            document_allocation_owner_enter(document);
        if (okay && primary_media) okay = reader_prepare_watch(
            stats, count, primary_media_index, body, &article, &journal);
        if (okay && !primary_media) okay = reader_prepare_article(
            stats, count, body, analysis, &article, &journal,
            declared_watch_evidence);
        bool declared_watch_root = declared_watch_evidence
            && article < count
            && stats[article].paragraphs >= 2u
            && stats[article].text_bytes >= 256u;
        /* A watch page's related rail is secondary only when a primary
           media/title subtree was actually preserved. With a head-only media
           hint and no trustworthy root, leave the page conservatively raw
           rather than exposing only the recommendations. */
        if (okay && (!primary_media || article != READER_INVALID_INDEX)
            && !(head_media_hint && !primary_media
                 && !declared_watch_root))
            okay = reader_prepare_listing(
                stats, count, entries, entry_count, body, analysis, &listing,
                &journal);
        if (okay) {
            ReaderPageKind kind = (primary_media || declared_watch_root)
                    && article != READER_INVALID_INDEX ? READER_PAGE_WATCH
                : analysis->listing_entries >= 8u ? READER_PAGE_LISTING
                : article != READER_INVALID_INDEX
                    ? READER_PAGE_ARTICLE : READER_PAGE_RAW;
            lxb_dom_node_t *extracted_root = NULL;
            bool extracted_meaningful = false;
            if (kind != READER_PAGE_RAW) {
                const char *kind_name = reader_page_kind_name(kind);
                okay = reader_set_marker(
                    &journal, body, "data-tilefinch-reader-kind", kind_name);
                if (okay) okay = reader_install_extracted_tree(
                    document, body, source_layout,
                    stats, count, kind, article, listing,
                    declared_video, declared_watch_root && !primary_media,
                    analysis, install, require_complete,
                    connect_root,
                    &extracted_meaningful,
                    &extracted_root);
                if (okay && !extracted_meaningful) {
                    reader_rollback_markers(&journal);
                    analysis->listing_entries = 0u;
                    kind = READER_PAGE_RAW;
                } else if (okay && require_complete
                           && (analysis->bounded_out
                               || analysis->extraction_truncated)) {
                    /* Complete recovery classified and serialized the source
                       in one pass, but deliberately connected no root. Undo
                       the provisional body/path markers while preserving the
                       classified analysis for diagnostics and manual Reader. */
                    reader_rollback_markers(&journal);
                }
            }
            analysis->kind = kind;
            /* A bounded prefix can still produce a useful manual Reader tree,
               but an unseen suffix could change the page kind. Never use that
               partial conclusion for optional auto-engagement. */
            bool auto_article = kind != READER_PAGE_ARTICLE
                || reader_article_is_clear(stats, count, article);
            analysis->high_confidence = kind != READER_PAGE_RAW
                && auto_article && !analysis->bounded_out;
            if (okay && install && connect_root && extracted_root != NULL
                && kind != READER_PAGE_RAW
                && !document_refresh(document)) {
                /* Refresh allocates its replacement metadata before changing
                   the committed counters/cache. If that allocation is
                   refused, restore the exact pre-Reader DOM while the marker
                   journal and extracted root are still owned and reachable. */
                if (extracted_root != NULL) {
                    reader_forget_generated_media_card(document);
                    if (extracted_root->parent != NULL)
                        lxb_dom_node_remove(extracted_root);
                    lxb_dom_node_destroy_deep(extracted_root);
                }
                reader_rollback_markers(&journal);
                okay = false;
            }
            if (okay && install && extracted_root != NULL
                && kind != READER_PAGE_RAW && prepared_root != NULL) {
                *prepared_root = extracted_root;
            }
        }
        if (!okay) reader_rollback_markers(&journal);
        document_allocation_owner_leave(document, previous);
        budget_free(document->budget, undo);
    }
    budget_free(document->budget, style_stack);
    budget_free(document->budget, stats);
    if (!okay) {
        *analysis = (ReaderDocumentAnalysis) {
            .prepared = true,
            .bounded_out = true,
            .visited_nodes = analysis->visited_nodes
        };
    }
    /* Reader analysis and its extracted tree are optional presentation work.
       Allocation refusal while refreshing the connected clone has already
       restored the exact raw DOM above; report that stable RAW result rather
       than aborting an otherwise valid navigation. */
    return true;
}

bool reader_document_prepare_with_layout(
    PocDocument *document, const Stylesheet *stylesheet,
    const LayoutDocument *source_layout, ReaderDocumentAnalysis *analysis)
{
    return reader_document_prepare_internal(
        document, stylesheet, source_layout, analysis, true, false, true, NULL);
}

bool reader_document_prepare_detached_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis, lxb_dom_node_t **prepared_root)
{
    return reader_document_prepare_internal(
        document, stylesheet, NULL, analysis, true, false, false, prepared_root);
}

bool reader_document_analyze_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis)
{
    return reader_document_prepare_internal(
        document, stylesheet, NULL, analysis, false, false, false, NULL);
}

bool reader_document_prepare_complete_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis)
{
    if (analysis == NULL) return false;
    return reader_document_prepare_internal(
        document, stylesheet, NULL, analysis, true, true, true, NULL);
}

bool reader_document_prepare_complete_with_layout(
    PocDocument *document, const Stylesheet *stylesheet,
    const LayoutDocument *source_layout, ReaderDocumentAnalysis *analysis)
{
    return reader_document_prepare_internal(
        document, stylesheet, source_layout, analysis, true, true, true, NULL);
}

static bool reader_exact_root_matches(
    lxb_dom_node_t *root, ReaderPageKind kind)
{
    if (root == NULL || kind == READER_PAGE_RAW
        || root->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
    size_t marker_length = 0;
    const char *marker = document_attribute(
        root, "data-tilefinch-reader-root", &marker_length);
    const char *expected = reader_page_kind_name(kind);
    size_t expected_length = strlen(expected);
    return marker != NULL && marker_length == expected_length
        && memcmp(marker, expected, expected_length) == 0;
}

bool reader_document_connect_prepared_view(
    PocDocument *document, lxb_dom_node_t *root, ReaderPageKind kind)
{
    if (document == NULL) return false;
    lxb_dom_node_t *body = document_body_node(document);
    if (body == NULL || root == NULL
        || root->parent != NULL || !reader_exact_root_matches(root, kind)) {
        return false;
    }
    if (lxb_dom_node_append_child(body, root) != LXB_DOM_EXCEPTION_OK)
        return false;
    if (document_refresh(document)) return true;
    lxb_dom_node_remove(root);
    return false;
}

void reader_document_discard_exact_prepared_view(
    PocDocument *document, lxb_dom_node_t *root, ReaderPageKind kind)
{
    if (document == NULL || root == NULL
        || !reader_exact_root_matches(root, kind)) return;
    lxb_dom_node_t *body = document_body_node(document);
    bool connected = root->parent != NULL;
    if (connected) lxb_dom_node_remove(root);
    reader_forget_generated_media_card(document);
    lxb_dom_node_destroy_deep(root);
    if (body != NULL) {
        (void) lxb_dom_element_remove_attribute(
            lxb_dom_interface_element(body),
            (const lxb_char_t *) "data-tilefinch-reader-kind",
            sizeof("data-tilefinch-reader-kind") - 1u);
    }
    if (connected) (void) document_refresh(document);
}

static bool reader_document_prepare_basic_internal(
    PocDocument *document, const Stylesheet *stylesheet,
    const LayoutDocument *source_layout,
    ReaderDocumentAnalysis *analysis, bool require_complete,
    bool defer_shortened_view)
{
    if (analysis == NULL) return false;
    *analysis = (ReaderDocumentAnalysis) { .prepared = true };
    if (document == NULL || document->budget == NULL)
        return true;
    lxb_dom_node_t *body = document_body_node(document);
    if (body == NULL) return true;
    ReaderExtractBuffer output;
    if (!reader_extract_begin(&output, document, true)) {
        analysis->bounded_out = true;
        return true;
    }
    output.source_stylesheet = stylesheet;
    if (source_layout != NULL && stylesheet != NULL
        && source_layout->image_content_generation == document->content_generation
        && source_layout->image_style_generation == document_style_generation()
        && source_layout->image_sheet_generation == stylesheet->build_generation)
        output.source_layout = source_layout;
    /* Basic view's card also offers a page that declares only its player
       page (the embed hop). */
    const MediaDeclaredVideo *declared_video =
        media_declared_video_or_embed_cached(document);
    bool synthesize_declared_video = declared_video != NULL
        && !reader_document_has_video_element(document);
    static const char header[] = "<header><strong>Basic view</strong>";
    bool okay = reader_extract_literal(&output, header)
        && reader_extract_literal(&output, "</header>");
    if (okay && synthesize_declared_video)
        okay = reader_extract_declared_video(&output, declared_video);
    bool meaningful = synthesize_declared_video;
    for (lxb_dom_node_t *child = body->first_child;
         okay && child != NULL && !output.truncated; child = child->next) {
        bool child_meaningful = false;
        okay = reader_extract_node(
            &output, child, 0u, false, false, &child_meaningful);
        meaningful = meaningful || child_meaningful;
    }
    reader_image_style_chain_release(&output);
    /* Insert the native shortcut only when a target survived extraction.
       The prefix is fixed; use existing capacity, never grow or shorten a
       view to add an optional affordance under pressure. */
    static const char shortcut[] =
        " &nbsp; <a " READER_BASIC_SKIP_MARKER " href=\"#" READER_BASIC_MAIN_FRAGMENT
        "\">Skip to main content</a>";
    size_t shortcut_bytes = sizeof(shortcut) - 1u;
    if (okay && output.basic_main && !output.basic_has_main_shortcut
        && output.nodes < output.node_limit
        && shortcut_bytes < output.capacity - output.length
        && output.length < output.content_limit
        && shortcut_bytes < output.content_limit - output.length) {
        size_t at = sizeof(header) - 1u;
        memmove(output.data + at + shortcut_bytes, output.data + at,
                output.length - at + 1u);
        memcpy(output.data + at, shortcut, shortcut_bytes);
        output.length += shortcut_bytes;
        output.nodes++;
    }
    /* A view the bound cut short leaves out the controls after the cut,
       and those of a form it withdrew (reader_extract_node): count them as
       dropped too, so a caller that needs every control
       (browser_basic_default_presentable) is not shown a view without them. */
    if (okay && output.truncated) {
        bool controls_bounded = false;
        uint32_t visible = reader_basic_visible_controls(body,
                                                         &controls_bounded);
        if (visible > output.kept_visible_controls) {
            uint32_t missing = visible - output.kept_visible_controls;
            if (missing > output.dropped_controls)
                output.dropped_controls = missing > UINT16_MAX
                    ? UINT16_MAX : (uint16_t) missing;
        }
    }
    /* Complete admission refuses any omitted action (form, control,
       select option or anchor: bounded_out), but a view shortened by its
       emitted node or byte bound is a balanced, honestly labeled prefix and
       is admitted. */
    if (okay && (!require_complete || !output.bounded_out)
        && (output.truncated || output.bounded_out)) {
        output.tail_mode = true;
        okay = reader_extract_literal(
            &output,
            output.truncated
                ? "<p data-tilefinch-reader-truncated=\"1\">"
                  "Basic view shortened to fit this device.</p>"
                : "<p data-tilefinch-basic-bounded=\"1\">"
                  "Some controls or anchors were omitted to fit this device."
                  "</p>");
    }
    analysis->visited_nodes = output.visited_nodes > UINT32_MAX
        ? UINT32_MAX : (uint32_t) output.visited_nodes;
    analysis->visible_text_bytes = output.visible_text_bytes;
    analysis->extracted_bytes = output.length > UINT32_MAX
        ? UINT32_MAX : (uint32_t) output.length;
    analysis->extracted_nodes = output.nodes > UINT16_MAX
        ? UINT16_MAX : (uint16_t) output.nodes;
    analysis->retained_forms = output.retained_forms;
    analysis->dropped_controls = output.dropped_controls;
    analysis->mapped_anchors = output.mapped_anchors;
    analysis->bounded_out = output.bounded_out
        || (output.truncated && !require_complete);
    analysis->extraction_truncated = output.truncated;
    if (meaningful) analysis->kind = READER_PAGE_BASIC;
    if (!okay || !meaningful || (require_complete && output.bounded_out)) {
        budget_free(document->budget, output.data);
        if (!okay) analysis->bounded_out = true;
        return okay;
    }
    if (defer_shortened_view && output.truncated) {
        budget_free(document->budget, output.data);
        return true;
    }
    ReaderMarkerUndo undo[1];
    ReaderMutationJournal journal = {
        .items = undo,
        .capacity = sizeof(undo) / sizeof(undo[0])
    };
    lxb_dom_node_t *root = NULL;
    BudgetAllocationOwner previous =
        document_allocation_owner_enter(document);
    okay = reader_set_marker(
        &journal, body, "data-tilefinch-reader-kind", "basic");
    if (okay) okay = reader_commit_extracted_root(
        document, body, &output, READER_PAGE_BASIC, true, &root);
    if (okay && synthesize_declared_video) {
        lxb_dom_node_t *card = reader_find_generated_media_card(root);
        if (card == NULL) {
            okay = false;
        } else {
            document->reader_declared_video_card_node = card;
        }
    }
    if (okay && !document_refresh(document)) okay = false;
    if (!okay) {
        if (root != NULL) {
            reader_forget_generated_media_card(document);
            if (root->parent != NULL) lxb_dom_node_remove(root);
            lxb_dom_node_destroy_deep(root);
        }
        reader_rollback_markers(&journal);
    }
    document_allocation_owner_leave(document, previous);
    budget_free(document->budget, output.data);
    if (!okay) {
        *analysis = (ReaderDocumentAnalysis) {
            .prepared = true,
            .bounded_out = true,
            .visited_nodes = analysis->visited_nodes
        };
    }
    return okay;
}

bool reader_document_prepare_basic_complete_with_layout(
    PocDocument *document, const Stylesheet *stylesheet,
    const LayoutDocument *layout, ReaderDocumentAnalysis *analysis)
{
    /* Extraction already builds into bounded temporary markup before any DOM
       mutation. Complete admission can therefore validate and commit that
       same buffer once, rather than repeating the entire source traversal. */
    return reader_document_prepare_basic_internal(
        document, stylesheet, layout, analysis, true, false);
}

bool reader_document_prepare_basic_for_reclaim(
    PocDocument *document, const Stylesheet *stylesheet,
    const LayoutDocument *layout, ReaderDocumentAnalysis *analysis)
{
    return reader_document_prepare_basic_internal(
        document, stylesheet, layout, analysis, true, true);
}

bool reader_document_discard_prepared_view(
    PocDocument *document, ReaderPageKind kind)
{
    if (document == NULL || kind == READER_PAGE_RAW) return false;
    lxb_dom_node_t *body = document_body_node(document);
    lxb_dom_node_t *root = body == NULL ? NULL : body->last_child;
    size_t marker_length = 0;
    const char *marker = root == NULL ? NULL : document_attribute(
        root, "data-tilefinch-reader-root", &marker_length);
    const char *expected = reader_page_kind_name(kind);
    size_t expected_length = strlen(expected);
    if (root == NULL || root->type != LXB_DOM_NODE_TYPE_ELEMENT
        || marker == NULL || marker_length != expected_length
        || memcmp(marker, expected, expected_length) != 0) return false;
    lxb_dom_node_remove(root);
    reader_forget_generated_media_card(document);
    lxb_dom_node_destroy_deep(root);
    (void) lxb_dom_element_remove_attribute(
        lxb_dom_interface_element(body),
        (const lxb_char_t *) "data-tilefinch-reader-kind",
        sizeof("data-tilefinch-reader-kind") - 1u);
    /* document_refresh allocates replacement metadata before publishing it.
       The DOM and public marker are already restored even if that optional
       bookkeeping allocation is refused again. */
    return document_refresh(document);
}

#ifndef __PSP__
bool reader_document_prepare(PocDocument *document,
                             ReaderDocumentAnalysis *analysis)
{
    return reader_document_prepare_with_stylesheet(document, NULL, analysis);
}

bool reader_document_prepare_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis)
{
    return reader_document_prepare_with_layout(
        document, stylesheet, NULL, analysis);
}

bool reader_document_prepare_basic_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis)
{
    return reader_document_prepare_basic_internal(
        document, stylesheet, NULL, analysis, false, false);
}

bool reader_document_prepare_basic_complete_with_stylesheet(
    PocDocument *document, const Stylesheet *stylesheet,
    ReaderDocumentAnalysis *analysis)
{
    return reader_document_prepare_basic_complete_with_layout(
        document, stylesheet, NULL, analysis);
}
#endif

const char *reader_page_kind_name(ReaderPageKind kind)
{
    switch (kind) {
    case READER_PAGE_BASIC: return "basic";
    case READER_PAGE_ARTICLE: return "article";
    case READER_PAGE_LISTING: return "listing";
    case READER_PAGE_WATCH: return "watch";
    case READER_PAGE_RAW:
    default: return "raw";
    }
}
