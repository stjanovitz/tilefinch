#ifndef TILEFINCH_STYLE_SHEET_INTERNAL_H
#define TILEFINCH_STYLE_SHEET_INTERNAL_H

/* Stylesheet and cascade internals: the modern and sparse property gates,
   text chunks and web-font families, cascade levels, the resolve scratch,
   deferred declaration programs and revert masks, the custom-rule limits,
   tracing, and the declaration/sheet prototypes (style_properties.c,
   style_sheet.c, style_compat_reveal.c). Part of style_internal.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tilefinch/work_vector.h"
#include "style_cache_internal.h"
#include "style_scopes.h"

enum {
    STYLE_MODERN_USER_SELECT = 1u << 0,
    STYLE_MODERN_TOUCH_ACTION = 1u << 1,
    STYLE_MODERN_TEXT_SIZE_ADJUST = 1u << 2,
    STYLE_MODERN_RESIZE = 1u << 3,
    STYLE_MODERN_TEXT_WRAP = 1u << 4,
    STYLE_MODERN_TRANSLATE = 1u << 5,
    STYLE_MODERN_ROTATE = 1u << 6,
    STYLE_MODERN_SCALE = 1u << 7,
    STYLE_MODERN_ISOLATION = 1u << 8,
    STYLE_MODERN_LOGICAL_RADIUS = 1u << 9,
    STYLE_MODERN_TYPOGRAPHY = 1u << 10,
    STYLE_MODERN_MIX_BLEND = 1u << 11,
    STYLE_MODERN_BACKDROP_FILTER = 1u << 12,
    STYLE_MODERN_BACKFACE_VISIBILITY = 1u << 13,
    STYLE_MODERN_TRANSFORM_STYLE = 1u << 14,
    STYLE_MODERN_COLOR_SCHEME = 1u << 15,
    STYLE_MODERN_BORDER_IMAGE = 1u << 16,
    STYLE_MODERN_ANCHOR = 1u << 17,
    STYLE_MODERN_FIELD_SIZING = 1u << 18,
    STYLE_MODERN_BOX_BREAK = 1u << 19
};

enum {
    STYLE_MODERN_TYPOGRAPHY_HYPHENS = 1u << 0,
    STYLE_MODERN_TYPOGRAPHY_TAB_SIZE = 1u << 1,
    STYLE_MODERN_TYPOGRAPHY_KERNING = 1u << 2,
    STYLE_MODERN_TYPOGRAPHY_TEXT_RENDERING = 1u << 3,
    STYLE_MODERN_TYPOGRAPHY_NUMERIC = 1u << 4
};

/* Records the sparse declarations of one style attribute in the sheet's
   monotonic presence summary: the modern resolver bits and the layout
   gates (multicolumn, cursor, scroll). Style resolution calls it for each
   element's attribute before that element's modern pass, which makes it
   the one route for every way an attribute is written (markup, setAttribute,
   cssText, CSSOM, including parse-time scripts whose sheet is later
   replaced). A bit can therefore turn on midway through a style pass. That
   is safe because the bits are pure gates: with a bit on, an element that
   declares none of its properties, and whose ancestors declare none,
   resolves exactly as with the bit off (an absent text-size-adjust leaves
   font_size_unit 0, an absent text-wrap or tab-size inherits the parent's
   default, user-select resets to auto, and the rest change nothing), and
   ancestors resolve before descendants. So every element resolved before
   the first declaring element is unaffected by the late bit, and that
   element and everything after it see it. A new resolver branch must keep
   that property; the layout test "modern properties set only by style
   attributes" compares such a pass with one whose bits were all preset. */
bool style_sparse_note_inline(const Stylesheet *sheet, const char *text,
                              size_t length);
/* The row of a property kept as its declared text, or -1. */
int style_sparse_property_index(const char *name, size_t name_length);

struct StyleTextChunk {
    StyleTextChunk *next;
    size_t used;
    size_t capacity;
    char data[];
};

typedef struct {
    char *references[STYLE_WEB_FONT_SOURCE_LIMIT];
    char *source_bases[STYLE_WEB_FONT_SOURCE_LIMIT];
    char source_referrer_policies[STYLE_WEB_FONT_SOURCE_LIMIT]
                                 [STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY];
    size_t source_count;
    uint8_t text_priority[STYLE_WEB_FONT_SOURCE_LIMIT];
    /* One bit for each source that the loader has asked for. */
    uint8_t tried;
    FontFaceAdjust adjust;
} StyleWebFontFaceSource;

typedef struct {
    char name[STYLE_WEB_FONT_NAME_CAPACITY];
    union {
        struct { StyleWebFontFaceSource regular; StyleWebFontFaceSource bold; };
        StyleWebFontFaceSource faces[TILEFINCH_WEB_FONT_WEIGHT_LIMIT];
    };
    /* It has italic faces only, which then serve all its text. */
    bool italic;
} StyleWebFontFamily;

/* A declared face without a slot. */
typedef struct StyleWaitingFontFace {
    struct StyleWaitingFontFace *next;
    StyleWebFontFaceSource source;
    uint16_t weight, weight_max;
    bool italic;
    char name[];
} StyleWaitingFontFace;

/* A family declared only as local(): a name for one of the built-in faces. */
#define STYLE_LOCAL_FONT_LIMIT 8u
typedef struct {
    char name[STYLE_WEB_FONT_NAME_CAPACITY];
    FontFamily family;
} StyleLocalFont;

struct StyleWebFonts {
    WebFontSet loaded;
    StyleLocalFont locals[STYLE_LOCAL_FONT_LIMIT];
    size_t local_count;
    StyleWebFontFamily families[TILEFINCH_WEB_FONT_FAMILY_LIMIT];
    size_t family_count;
    /* In the order of their rules. */
    StyleWaitingFontFace *waiting;
    /* The slots of families that a rule has named, one bit each. */
    uint8_t named;
    size_t retained_source_bytes;
    StylesheetWebFontStats stats;
};

/* The slot a face of these weights has or can take, or
   TILEFINCH_WEB_FONT_WEIGHT_LIMIT. */
size_t style_web_font_face_slot(const WebFontFamilyFaces *faces,
                                unsigned weight, unsigned weight_max);
void style_web_font_release_sources(Budget *budget, StyleWebFonts *fonts,
                                    StyleWebFontFaceSource *face);
/* Adds a face without sources at the end of the waiting ones. */
StyleWaitingFontFace *style_web_font_wait(Budget *budget,
                                          StyleWebFonts *fonts,
                                          const char *name, unsigned weight,
                                          unsigned weight_max, bool italic);

enum {
    CASCADE_AUTHOR_NORMAL,
    CASCADE_USER_NORMAL,
    CASCADE_AUTHOR_IMPORTANT,
    CASCADE_USER_IMPORTANT
};

/* How deep chains of custom properties and var() fallbacks resolve: each
   level is a recursion. */
#define STYLE_VARIABLE_RESOLVING_LIMIT 64u
#define STYLE_VARIABLE_FALLBACK_DEPTH 32u
#define STYLE_VARIABLE_SUBSTITUTION_LIMIT 256u

/* An element's retained-property gate mask: the OR of the gate slots of
   its tag, id, classes and attribute names (Stylesheet.retained_gate). */
typedef struct {
    const lxb_dom_node_t *node;
    uint64_t mask;
    uint32_t generation;
} StyleRetainedGate;

/* A custom-property declaration whose references are being resolved, on
   the stack of the lookup that resolves it. */
typedef struct StyleVariableFrame {
    struct StyleVariableFrame *outer;
    const lxb_dom_node_t *node;
    const char *name;
    size_t name_length;
    PseudoElement pseudo;
    bool cyclic;
} StyleVariableFrame;

struct StyleResolveScratch {
    /* Class-token scopes in progress: class-token sets (on the Stylesheet)
       are valid only while this is non-zero. */
    uint32_t class_tokens_depth;
    /* Image-source provenance for the declarations currently being
       parsed (external stylesheet base URL / referrer policy / slot). */
    const char *current_image_source_base;
    const char *current_image_source_referrer_policy;
    uint8_t current_image_source_slot;
    /* The node currently being resolved and its font-relative bases,
       consulted by var()/em/rem reparsing. */
    lxb_dom_node_t *resolution_node;
    PseudoElement resolution_pseudo;
    /* The element whose retained-property gate mask is current (see
       style_retained_gate_begin), or NULL, and the gate build it is for. */
    StyleRetainedGate retained_gate;
    /* Custom-property declarations whose var() references are being
       resolved, the innermost one. A nested lookup of one of them is a
       reference cycle; see variable_resolve_at_declaration. */
    StyleVariableFrame *variable_resolving;
    unsigned variable_resolving_count;
    /* var() expansion work under the outermost resolution in progress;
       see lookup_variable. */
    unsigned variable_work_nesting;
    unsigned variable_substitutions;
    /* A var() named nothing usable and had no fallback. */
    bool variable_missing;
    /* The value under resolution is valid but longer than its buffer. */
    bool value_overflow;
    /* A property's handler runs: the var() text it resolves is its value,
       which style_normalize_value brings to one form. */
    bool resolving_property_value;
    bool resolving_keeps_case;
    int font_resolution_parent;
    int font_resolution_inherited;
    int font_resolution_root;
    bool font_resolution_active;
    bool font_resolution_locked;
    int font_ch_basis;
    /* What 1lh is for the element being resolved, 26.6 pixels: its
       parent's line height until its own is known. */
    int line_height_basis, line_height_parent;
    /* What currentcolor and light-dark() read, as line_height_basis does
       for 1lh: ARGB colors and the used color scheme. */
    uint32_t color_basis, color_parent;
    bool color_property;
    bool color_scheme_dark;
    bool color_basis_final;
    bool font_ch_basis_active;
    bool font_ch_pending;
    bool font_relative_applied;
    bool non_font_relative_applied;
    /* A rule the element matches, or its style attribute, declares an
       animation property, and its animations are in step with that. */
    bool animation_seen, animation_ready;
    bool inline_modern_present;
    bool logical_applied;
    bool logical_axes_locked;
    bool logical_axes_mismatch;
    uint8_t logical_axes;
    /* Transient and owned by one layout build, never by the retained sheet,
       or lent by `variable_cache_lease` (which may create it on demand) for
       the lease owner's resolutions. */
    struct StyleVariableCache *variable_cache;
    struct StyleVariableCacheLease *variable_cache_lease;
    struct StyleAncestorBloomCache *ancestor_bloom_cache;
    struct StyleContainerState *container_states;
    struct StyleContainerMatchCacheEntry *container_match_cache;
    size_t container_state_capacity;
    size_t container_state_count;
    size_t container_match_cache_capacity;
    int container_inline_basis;
    int container_block_basis;
    bool container_basis_active;
    bool container_basis_resolved;
    /* style() conditions around the one being answered. */
    uint8_t style_query_nesting;
    /* Container-query evaluations of one probe layout pass, re-checked
       against the geometry that pass measured (style_queries.c). Held by
       pointer: nested resolutions save and restore this whole struct, and
       must not roll the log back. */
    struct StyleContainerLog *container_log;
    /* Retained matched-rule table attached by the layout reuse owner for one
       element resolution, plus the element currently being recorded. */
    struct StyleRetainedMatches *retained_matches;
    uint16_t retained_pending_rules[STYLE_RETAINED_MATCH_RULE_LIMIT];
    uint8_t retained_pending_count;
    bool retained_pending_active;
    bool retained_pending_valid;
    /* The adopted-scope mask of the element last asked about, valid in the
       class-token scope it was computed in (the DOM cannot change there). */
    const lxb_dom_node_t *adopted_scope_node;
    uint32_t adopted_scope_tokens_scope;
    uint64_t adopted_scope_mask;
    /* Likewise whether the parent last asked about hosts a shadow tree:
       siblings ask in turn, and the answer scans the parent's children. */
    const lxb_dom_node_t *shadow_parent_node;
    uint32_t shadow_parent_tokens_scope;
    bool shadow_parent_is_host;
};

#define STYLE_DEFERRED_FONT_RELATIVE UINT16_C(1)
#define STYLE_DEFERRED_NON_FONT_RELATIVE UINT16_C(2)
#define STYLE_DEFERRED_LOGICAL UINT16_C(4)
#define STYLE_DEFERRED_DYNAMIC UINT16_C(8)
#define STYLE_DEFERRED_CH UINT16_C(16)
/* `all:inherit` changes the cascade baseline rather than one property bit.
   Retain it on the compiled declaration without growing StyleDeclaration. */
#define STYLE_DECLARATION_ALL_INHERIT UINT16_C(32)
/* The deferred text has no "font-size" at all, so the per-element scan for
   an absolute font basis (declaration_absolute_font_basis) cannot find one.
   Set only where proven; absent means scan. */
#define STYLE_DEFERRED_NO_FONT_SIZE UINT16_C(64)
/* `all:unset` and `all:initial`, like `all:inherit`: the baseline becomes
   every property's initial value, inherited ones (unset) taken from the
   parent. */
#define STYLE_DECLARATION_ALL_UNSET UINT16_C(128)
#define STYLE_DECLARATION_ALL_INITIAL UINT16_C(256)
/* `all:revert`: the baseline becomes the element's user-agent style. */
#define STYLE_DECLARATION_ALL_REVERT UINT16_C(16384)
#define STYLE_DECLARATION_ALL_MASK \
    (STYLE_DECLARATION_ALL_INHERIT | STYLE_DECLARATION_ALL_UNSET \
     | STYLE_DECLARATION_ALL_INITIAL | STYLE_DECLARATION_ALL_REVERT)
/* Two-stage lazy declaration parsing flags (zero StyleDeclaration growth):
   - LAZY_UNPARSED: raw trimmed CSS declaration block sits in `deferred_declarations`
     and has not yet run `style_parse_declarations`.
   - ARENA_BACKED: `deferred_declarations` points into `sheet->selector_chunks`
     (never individually `budget_free`d; stays valid for head_mark rollback and
     stable hashing in `declaration_index_slots`).
   - LAZY_IMPORTANT: which cascade lane (0 = normal, 1 = !important) this lazy
     declaration parses when materialized.
   - HAS_DYNAMIC: after materialization, runtime-deferred evaluation is still
     required (var(), em/rem/ch, cq*, logical, calc font-size, unresolved web font).
   - AFTER_HEAD_MARK: a head-mark declaration materialized after head_mark was
     captured; `stylesheet_truncate_to_head` resets it back to LAZY_UNPARSED. */
#define STYLE_DEFERRED_LAZY_UNPARSED UINT16_C(512)
#define STYLE_DEFERRED_ARENA_BACKED UINT16_C(1024)
#define STYLE_DEFERRED_LAZY_IMPORTANT UINT16_C(2048)
#define STYLE_DEFERRED_HAS_DYNAMIC UINT16_C(4096)
#define STYLE_DEFERRED_AFTER_HEAD_MARK UINT16_C(8192)
_Static_assert((STYLE_DEFERRED_NO_FONT_SIZE
                & (STYLE_DEFERRED_FONT_RELATIVE
                   | STYLE_DEFERRED_NON_FONT_RELATIVE
                   | STYLE_DEFERRED_LOGICAL | STYLE_DEFERRED_DYNAMIC
                   | STYLE_DEFERRED_CH | STYLE_DECLARATION_ALL_MASK))
                   == 0
               && ((STYLE_DECLARATION_ALL_UNSET | STYLE_DECLARATION_ALL_INITIAL)
                   & (STYLE_DEFERRED_FONT_RELATIVE
                      | STYLE_DEFERRED_NON_FONT_RELATIVE
                      | STYLE_DEFERRED_LOGICAL | STYLE_DEFERRED_DYNAMIC
                      | STYLE_DEFERRED_CH | STYLE_DECLARATION_ALL_INHERIT))
                   == 0
               && ((STYLE_DEFERRED_LAZY_UNPARSED | STYLE_DEFERRED_ARENA_BACKED
                    | STYLE_DEFERRED_LAZY_IMPORTANT
                    | STYLE_DEFERRED_HAS_DYNAMIC
                    | STYLE_DEFERRED_AFTER_HEAD_MARK)
                   & (STYLE_DEFERRED_FONT_RELATIVE
                      | STYLE_DEFERRED_NON_FONT_RELATIVE
                      | STYLE_DEFERRED_LOGICAL | STYLE_DEFERRED_DYNAMIC
                      | STYLE_DEFERRED_CH | STYLE_DEFERRED_NO_FONT_SIZE
                      | STYLE_DECLARATION_ALL_MASK)) == 0,
               "deferred declaration flags must not overlap");

static inline bool style_declaration_is_lazy(const StyleDeclaration *d)
{
    return d != NULL
        && (d->deferred_program_reserved & STYLE_DEFERRED_LAZY_UNPARSED) != 0;
}

static inline bool style_declaration_has_deferred(const StyleDeclaration *d)
{
    return d != NULL && d->deferred_declarations != NULL
        && ((d->deferred_program_reserved & STYLE_DEFERRED_ARENA_BACKED) == 0
            || (d->deferred_program_reserved & STYLE_DEFERRED_HAS_DYNAMIC) != 0);
}

/* A declaration a ::before/::after rule applies can create its box. */
static inline bool style_declaration_may_generate(
    const StyleDeclaration *declaration)
{
    if (declaration == NULL) return false;
    if (style_declaration_is_lazy(declaration)) {
        return (declaration->values_flags
                & STYLE_DECLARATION_VALUES_MAY_CONTENT) != 0;
    }
    return (declaration->inherit_mask & S_CONTENT) != 0
        || ((declaration->mask & S_CONTENT) != 0
            && (declaration->values_flags
                & STYLE_DECLARATION_VALUES_GENERATED_CONTENT) != 0)
        || (declaration->values_flags
            & STYLE_DECLARATION_VALUES_DEFERRED_CONTENT) != 0;
}

/* Whether a ::before/::after declaration can supply a CSS background, mask
   or content image URL (directly, via a paint stack, via inherit/all, or via var()). */
static inline bool style_declaration_may_supply_pseudo_image(
    const Stylesheet *sheet, const StyleDeclaration *declaration)
{
    if (declaration == NULL) return true;
    if (style_declaration_is_lazy(declaration)) {
        return (declaration->values_flags
                & STYLE_DECLARATION_VALUES_MAY_PSEUDO_IMAGE) != 0;
    }
    if ((declaration->inherit_mask & (S_BACKGROUND_IMAGE | S_MASK_IMAGE)) != 0
        || (declaration->values_flags
            & (STYLE_DECLARATION_VALUES_HAS_IMAGE_URL
               | STYLE_DECLARATION_VALUES_DEFERRED_IMAGE)) != 0) {
        return true;
    }
    if ((declaration->values_flags & STYLE_DECLARATION_VALUES_PAINT_STACK) != 0) {
        ComputedStyle values;
        stylesheet_declaration_values(sheet, declaration, &values);
        uint16_t stack_id = computed_style_paint_stack_id(&values);
        if (stack_id != 0) {
            const StylePaintStack *stack =
                stylesheet_paint_stack(sheet, stack_id);
            if (stack == NULL
                || (stack->components
                    & (STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE
                       | STYLE_PAINT_COMPONENT_MASK_IMAGE)) != 0) {
                return true;
            }
        }
    }
    return false;
}

#define STYLE_PRESCAN_PROP_KNOWN UINT16_C(1)
#define STYLE_PRESCAN_PROP_DISCOVER UINT16_C(2)
#define STYLE_PRESCAN_PROP_SVG_INHERIT UINT16_C(4)
#define STYLE_PRESCAN_PROP_SVG_SIZE UINT16_C(8)
#define STYLE_PRESCAN_PROP_CONTENT UINT16_C(16)
#define STYLE_PRESCAN_PROP_BIDI UINT16_C(32)
#define STYLE_PRESCAN_PROP_ALL UINT16_C(64)
#define STYLE_PRESCAN_PROP_IMAGE UINT16_C(128)
#define STYLE_PRESCAN_PROP_BOX_SHADOW UINT16_C(256)
/* Can show, hide, move or size a box. */
#define STYLE_PRESCAN_PROP_SHOWS UINT16_C(512)

uint16_t style_property_prescan_flags(const char *name, size_t name_length);
bool stylesheet_materialize_declaration(Stylesheet *sheet,
                                        uint32_t declaration_index,
                                        uint8_t image_source_slot);

/* A declaration's values encode as (first word, word count) byte pairs,
   each followed by that many nonzero 32-bit words; absent words are zero.
   The worst case alternates zero and nonzero words. */
#define STYLE_DECLARATION_VALUE_WORDS (sizeof(ComputedStyle) / 4u)
#define STYLE_DECLARATION_VALUES_ENCODED_MAX \
    (sizeof(ComputedStyle) + 2u * ((STYLE_DECLARATION_VALUE_WORDS + 1u) / 2u))
_Static_assert(sizeof(ComputedStyle) % 4u == 0,
               "declaration values encode whole 32-bit words");
_Static_assert(sizeof(ComputedStyle) / 4u <= UINT8_MAX,
               "declaration value word indices must fit one byte");
_Static_assert(STYLE_DECLARATION_VALUES_ENCODED_MAX <= UINT16_MAX,
               "encoded declaration values must fit values_length");
size_t style_declaration_values_encode(const ComputedStyle *values,
                                       uint8_t *encoded, size_t capacity);

struct StyleDeferredInstruction {
    uint32_t value_offset;
    uint16_t value_length;
    uint8_t property_index;
    uint8_t important;
};

_Static_assert(sizeof(StyleDeferredInstruction) == 8,
               "deferred declaration instructions must remain PSP-compact");

struct StyleRevertRuleMask {
    uint64_t mask;
    uint64_t mask_high;
    /* Those that `revert-layer` gives the value of the layers below, in the
       normal rule, the important one or both (bits 1 and 2). */
    uint64_t layer_mask;
    uint64_t layer_mask_high;
    uint32_t order;
    uint8_t layer_lanes;
};
struct StyleLayerBase {
    ComputedStyle style;
    const lxb_dom_node_t *node;
    /* The origin, importance and layer, or 0 before the first rule. */
    uint32_t key;
};

_Static_assert(sizeof(StyleCustomRule) <= 3u * sizeof(void *) + 24u,
               "retained sparse-rule metadata must stay compact");
_Static_assert(STYLE_SELECTOR_CHUNK_MAX_BYTES <= UINT16_MAX + 1u
               && STYLE_CUSTOM_NAME_CAPACITY <= UINT8_MAX + 1u,
               "custom rule text lengths must fit their compact fields");
_Static_assert(STYLE_CUSTOM_VALUE_CAPACITY <= UINT16_MAX + 1u
               && STYLE_CUSTOM_SHORT_VALUE_CAPACITY
                  < STYLE_CUSTOM_RESOLVED_CAPACITY
               && STYLE_CUSTOM_RESOLVED_CAPACITY
                  <= STYLE_CUSTOM_VALUE_CAPACITY,
               "custom-property value limits must nest");

/* Tracing.  Mirrors the layout subsystem: environment is read once per
   stylesheet build; TILEFINCH_NO_TRACE compiles the trace bodies out. */
#ifndef TILEFINCH_NO_TRACE
#define TILEFINCH_TRACE_COMPILED_IN 1
#else
#define TILEFINCH_TRACE_COMPILED_IN 0
#endif

#define STYLE_TRACE_PAINT  (UINT8_C(1) << 0)
#define STYLE_TRACE_LAYOUT (UINT8_C(1) << 1)

#define STYLE_TRACE(sheet, FLAG) \
    (TILEFINCH_TRACE_COMPILED_IN != 0 \
     && ((sheet)->trace_flags & STYLE_TRACE_##FLAG) != 0)

/* A NUL-terminated copy that lives as long as the sheet. */
const char *stylesheet_store_text(Stylesheet *sheet, const char *text,
                                  size_t length);
/* A style() feature: whether custom property `name` of `node` computes to
   `value`, or, with NULL, to anything but its initial value. */
bool style_custom_property_test(const Stylesheet *sheet, lxb_dom_node_t *node,
                                const char *name, size_t name_length,
                                const char *value, size_t value_length);

/* style_properties.c: minified values that join a signed number to the one
   before it. */
bool style_property_keeps_case(const char *name, size_t length);
/* Whether the property, or the prefixed name it answers to, has a handler. */
bool style_property_known(const char *name, size_t length);
bool style_value_is_odd(const char *text, size_t length, bool keep_case);
size_t style_normalize_value(const char *text, size_t length, bool keep_case,
                             char *output, size_t capacity);

/* style_properties.c */
bool declaration_is_important(const char *value, size_t length);
bool style_deferred_focus_shadow(const Stylesheet *sheet,
    const StyleDeclaration *declaration, bool outset);
bool style_deferred_focus_shadow_exceeds(const Stylesheet *sheet,
    const StyleDeclaration *declaration, lxb_dom_node_t *node, size_t layers);
size_t declaration_value_length(const char *value, size_t length);
bool style_property_of_line_height(const char *name, size_t name_length,
                                   const char *value, size_t value_length);
size_t skip_css_space_and_comments(const char *text, size_t length,
                                   size_t at);
size_t find_declaration_end(const char *text, size_t length, size_t at);
/* What the scanners stop at: 1 a quote, 2 a slash, 3 and 4 parentheses,
   5 a brace or semicolon, 6 a backslash. */
extern const uint8_t style_css_special[256];
/* Where the string that opens at `at` ends: past its closing quote, or at
   the line end that breaks it off. */
size_t style_css_string_end(const char *text, size_t length, size_t at);
/* The closing parenthesis of the unquoted url( token that opens at `open`,
   or `length`; `open` when what opens there is something else. */
size_t style_css_url_end(const char *text, size_t length, size_t open);
/* The `revert_rule` masks have two words each: what `revert-rule` or
   `revert-layer` removes from the rule, and what the latter names. */
bool style_parse_declarations(Stylesheet *sheet, const char *text,
                              size_t length, ComputedStyle *style,
                              uint64_t *mask, uint64_t *mask_high,
                              uint64_t *inherit_mask,
                              bool collect_variables, int important_filter,
                              uint64_t *revert_rule_mask,
                              uint64_t *revert_rule_mask_high);
bool style_parse_declarations_split(Stylesheet *sheet, const char *text,
                                    size_t length,
                                    ComputedStyle *normal_style,
                                    uint64_t *normal_mask,
                                    uint64_t *normal_mask_high,
                                    uint64_t *normal_inherit_mask,
                                    ComputedStyle *important_style,
                                    uint64_t *important_mask,
                                    uint64_t *important_mask_high,
                                    uint64_t *important_inherit_mask,
                                    uint64_t *normal_revert_rule_mask,
                                    uint64_t *normal_revert_rule_mask_high,
                                    uint64_t *important_revert_rule_mask,
                                    uint64_t *important_revert_rule_mask_high);
bool style_compile_deferred_program(Stylesheet *sheet, const char *text,
                                    size_t length, uint32_t *program_offset,
                                    uint16_t *program_count);
bool style_property_name_is_logical(const char *name, size_t length);
bool style_apply_deferred_program_basis(
    Stylesheet *sheet, const char *text, size_t length,
    uint32_t program_offset, uint16_t program_count, bool important,
    bool font_size_possible, ComputedStyle *style, uint64_t *mask,
    uint64_t *mask_high, uint64_t *inherit_mask);

/* style_sheet.c */
bool style_set_variable(Stylesheet *sheet, const char *name,
                        size_t name_length, const char *value,
                        size_t value_length);
/* The entry of a rule that has one, or NULL. */
const StyleRevertRuleMask *stylesheet_rule_revert_entry(
    const Stylesheet *sheet, const StyleRule *rule);
void stylesheet_rule_revert_mask(const Stylesheet *sheet,
                                 const StyleRule *rule,
                                 uint64_t *mask, uint64_t *mask_high);

/* style_compat_reveal.c: the post-cascade site-compatibility reveals,
   applied to `style` (resolved with `parent`) for `node`. */
void style_compat_post_cascade(const Stylesheet *sheet,
                               lxb_dom_node_t *node,
                               const ComputedStyle *parent,
                               ComputedStyle *style);

/* style_sheet.c: bracket a run of style_retained_property_value lookups
   on one element in which the DOM does not change. Lookups for that
   element skip the properties its keys rule out; others are unaffected.
   End restores the state begin returned, so brackets nest. */
#define STYLE_RETAINED_GATE_SLOTS 1024u
StyleRetainedGate style_retained_gate_begin(const Stylesheet *sheet,
                                            lxb_dom_node_t *node);
void style_retained_gate_end(const Stylesheet *sheet,
                             StyleRetainedGate previous);
/* The gate bit of a retained (non-custom) property name, and, inside
   `node`'s gate bracket, the bits no sheet rule that can select `node`
   declares (0 when the gate is not trusted): a lookup of a name whose bit
   is set can find only the style attribute's declarations. The answer
   depends only on the element's tag, id, classes and attribute names and
   on the gate build (retained_gate_generation). */
uint64_t style_retained_gate_name_bit(const char *name, size_t length);
uint64_t style_retained_gate_absent_bits(const Stylesheet *sheet,
                                         const lxb_dom_node_t *node);
#endif /* TILEFINCH_STYLE_SHEET_INTERNAL_H */
