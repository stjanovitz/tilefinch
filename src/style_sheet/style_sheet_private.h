#ifndef TILEFINCH_STYLE_SHEET_PRIVATE_H
#define TILEFINCH_STYLE_SHEET_PRIVATE_H

/* Stylesheet construction and storage: selector interning, custom
   properties, declaration/rule storage, @media/@supports/@layer,
   @font-face and web-font collection, rule ordering and the rule
   index, and the public stylesheet_* build/query/destroy API.

   Private to the style_sheet owner: src/style_sheet.c and the units
   in src/style_sheet/. What the rest of the style subsystem shares
   with these files stays in style_sheet_internal.h.

   The owner's translation units:
     src/style_sheet.c             lifecycle and the public build API
                                   (transitions.inc, media_queries.inc)
     style_sheet_parser.c          the CSS parser
     style_sheet_rules.c           rule and declaration construction
     style_sheet_rule_index.c      the rule index and quick-reject filters
     style_sheet_variables.c       custom properties and retained values
     animations.c                  keyframes and the animation layer
     style_sheet_invalidation.c    which DOM changes can change a match */
#include "style_budget_category.h"
#include "style_internal.h"
#include "style_cache_internal.h"
#include "style_sparse_properties.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <lexbor/tag/tag.h>

#include "tilefinch/platform.h"
#include "tilefinch/url.h"
#include "diagnostic_trace.h"
#include "tilefinch_compiler.h"

#define STYLE_PARSED_IR_MAGIC UINT32_C(0x54464952)
#define STYLE_PARSED_IR_VERSION UINT16_C(4)
#define STYLE_PARSED_IR_MAX_BYTES (256u * 1024u)
#define STYLE_PARSED_IR_CONTAINER_DEPTH 8u
/* Built while prefers-color-scheme answered dark; the IR holds rules
   selected by media queries, so it is reused only under the same answer. */
#define STYLE_PARSED_IR_PREFERS_DARK UINT16_C(2)

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t viewport_width;
    uint32_t viewport_height;
    uint32_t operation_count;
    uint32_t payload_bytes;
} StyleParsedIrHeader;

typedef struct {
    uint32_t declaration_length;
    uint16_t selector_length;
    /* STYLE_PARSED_IR_RULES, or a container scope: BEGIN carries the
       @container condition as its "selector" and no declarations; END
       carries one ignored byte. Only builders that allow container scopes
       (constructed sheets) record them. */
    uint16_t kind;
} StyleParsedIrOperation;

#define STYLE_PARSED_IR_RULES UINT16_C(0)
#define STYLE_PARSED_IR_CONTAINER_BEGIN UINT16_C(1)
#define STYLE_PARSED_IR_CONTAINER_END UINT16_C(2)
#define STYLE_PARSED_IR_KEYFRAMES UINT16_C(3)

typedef struct {
    Budget *budget;
    unsigned char *data;
    size_t length;
    size_t capacity;
    size_t maximum_length;
    size_t operation_count;
    bool eligible;
    /* @container scopes are recorded as operations instead of
       disqualifying the IR (replay re-registers each query). */
    bool container_scopes;
} StyleParsedIrBuilder;

/* Group-rule nesting at which a sliced parse can stop. */
#define STYLE_CSS_RESUME_DEPTH 9u
/* How deep blocks may nest: only a bound on the parser's recursion. */
#define STYLE_BLOCK_DEPTH 64u

typedef struct {
    const char *declarations;
    size_t declaration_length;
    uint32_t declaration_indices[2];
    uint8_t slots;
} StyleFontDeclarationFixup;

/* One context spans every authored CSS input in a stylesheet batch. Font
   faces are therefore discovered by the ordinary rule walk, while the small
   set of declarations that mention font-family can be finalized after later
   faces have been seen. The source spans are borrowed only until finish. */
typedef struct {
    Stylesheet *sheet;
    StyleFontDeclarationFixup *font_fixups;
    size_t font_fixup_count;
    size_t font_fixup_capacity;
    StyleParsedIrBuilder *parsed_ir;
    bool discover_font_faces;
    /* Sliced parsing (stylesheet_sliced_parse_*): when slice_deadline_us is
       nonzero the structure walk may stop at a rule boundary once the clock
       passes it, recording where each enclosing group rule resumes. */
    uint64_t slice_deadline_us;
    size_t slice_items;
    unsigned unsplittable_depth;
    /* The @scope being parsed: `:where(START)` and `:where(LIMIT)`, with
       any enclosing scope written in. The limit is optional. */
    const char *scope_start, *scope_limit;
    bool suspended;
    bool resuming;
    unsigned resume_levels;
    size_t resume_at[STYLE_CSS_RESUME_DEPTH];
    size_t resume_close[STYLE_CSS_RESUME_DEPTH];
} StyleCssParseContext;

/* The Stylesheet.diagnostic_* counters measure what the cascade dropped or
   rejected, for the host lab and test reports. They compile out with the
   trace switches (shipping PSP builds). The fields stay, since public
   struct layouts must not depend on that private define. */
#ifndef TILEFINCH_NO_TRACE
static inline void style_diagnostic_saturating_add(uint64_t *value, size_t increment)
{
    if (value == NULL || *value == UINT64_MAX || increment == 0) return;
    uint64_t add = (uint64_t) increment;
    *value = add > UINT64_MAX - *value ? UINT64_MAX : *value + add;
}
#define STYLE_DIAGNOSTIC_COUNT(sheet, field) \
    style_diagnostic_saturating_add(&(sheet)->field, 1)
#else
#define STYLE_DIAGNOSTIC_COUNT(sheet, field) ((void) 0)
#endif

/* Properties the cascade does not decode into ComputedStyle but retain as
   authored text for a later consumer: the rows of STYLE_SPARSE_PROPERTIES
   (style_sparse_properties.h). That one table decides what is retained and
   what @supports reports as implemented. Vendor aliases are stored under
   their standard name. */
enum {
    STYLE_SPARSE_PRESENCE_NONE = 0,
    STYLE_SPARSE_PRESENCE_MULTICOLUMN,
    STYLE_SPARSE_PRESENCE_CURSOR,
    STYLE_SPARSE_PRESENCE_SCROLL,
    STYLE_SPARSE_PRESENCE_ANCHOR,
    STYLE_SPARSE_PRESENCE_INTRINSIC,
    STYLE_SPARSE_PRESENCE_ACCENT
};

typedef struct {
    const char *name;
    const char *alias;
    uint32_t modern;
    uint8_t name_length;
    uint8_t typography;
    uint8_t presence;
} StyleSparseProperty;

#define STYLE_PRESCAN_CUSTOM_CACHE_LIMIT 16u
#define STYLE_LAZY_DECLARATION_MAX_BYTES 4096u

typedef struct {
    const char *name;
    size_t name_length;
    const char *value;
    size_t value_length;
    uint16_t declaration_order;
    int16_t sparse_index;
    int8_t transition_kind;
    bool important;
    bool is_custom;
    bool decoded_custom;
} StylePrescannedRetainedDecl;

typedef struct {
    uint32_t declaration_indices[2];
    uint8_t image_source_slots[2];
    bool has_rules[2];
    bool prepared;
    bool prescanned;
    bool force_eager;
    bool has_known[2];
    bool has_container_units;
    bool has_image_var;
    bool custom_overflow;
    bool image_var_overflow;
    uint8_t image_var_count;
    uint32_t image_var_hashes[8];
    uint16_t prescan_values_flags[2];
    /* A normal or important declaration can show, hide, move or size. */
    bool shows;
    uint8_t cached_custom_count;
    StylePrescannedRetainedDecl cached_customs[STYLE_PRESCAN_CUSTOM_CACHE_LIMIT];
    /* What add_revert_rule_mask keeps, but for the order. */
    StyleRevertRuleMask revert;
} StyleParsedRuleDeclarations;

static inline bool style_selector_attribute_name_byte(unsigned char value);

typedef struct {
    const unsigned char *data;
    size_t operation_count;
} StyleParsedIrInput;

static inline bool style_selector_attribute_name_byte(unsigned char value)
{
    return value >= 0x80 || isalnum(value) || value == '-' || value == '_';
}

/* Defined in one style_sheet unit, called from another. */
void style_motion_rules_link(Stylesheet *sheet);
/* transitions.inc: the declarations that win each longhand of one group for
   an element, sheet rules and the style attribute together. `inline_rules`
   (zeroed, a slot for the shorthand and one for each longhand) holds the
   winners the attribute gives. */
void style_motion_winners(const Stylesheet *sheet, lxb_dom_node_t *node,
                          PseudoElement pseudo, unsigned base,
                          unsigned longhands,
                          const StyleTransitionRule **winners,
                          StyleTransitionRule *inline_rules);
/* The text a winner gives with var() resolved (into `resolved`), or NULL
   when its longhands take their initial values. */
const char *style_motion_rule_value(const Stylesheet *sheet,
                                    lxb_dom_node_t *node,
                                    PseudoElement pseudo,
                                    const StyleTransitionRule *rule,
                                    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY],
                                    size_t *length);
bool transition_rule_later(const StyleTransitionRule *candidate,
                           const StyleTransitionRule *current);
bool transition_value_is_css_wide(const char *text, size_t length);
/* The timed longhands' <time>, in milliseconds. */
bool transition_time_ms(const char *text, size_t length, double *ms);
bool timing_number(const char *text, size_t length, bool integer,
                   double *number);
/* animations.c */
bool style_animation_value_valid(StyleTransitionKind kind, const char *text,
                                 size_t length);
/* The end of the block that `css[open]` opens, or `length`. */
size_t find_matching_brace(const char *css, size_t open, size_t length);
/* Retains a @keyframes rule, taking one place in the rule order so that it
   leaves with its source. */
bool stylesheet_add_keyframes(Stylesheet *sheet, const char *name,
                              size_t name_length, const char *body,
                              size_t body_length);
bool stylesheet_add_motion_rule(Stylesheet *sheet, const char *selector,
                                size_t selector_length,
                                StyleTransitionKind kind, const char *value,
                                size_t value_length, unsigned specificity,
                                unsigned order, bool important,
                                PseudoElement pseudo);
uint64_t stylesheet_next_generation(void);
char *stylesheet_reserve_text(Stylesheet *sheet, size_t length);
/* A complex selector's weight; `depth` counts the functions around it. */
unsigned style_selector_specificity(const char *text, size_t length,
                                    unsigned depth);
bool stylesheet_admit_custom_value(Stylesheet *sheet, size_t length);
const char *stylesheet_store_selector(Stylesheet *sheet, const char *text,
    size_t length);
int style_position_try_longhand(const char *name, size_t name_length);
bool stylesheet_register_property(Stylesheet *sheet, const char *name,
    size_t name_length, const char *block, size_t block_length);
bool stylesheet_register_position_try(Stylesheet *sheet, const char *prelude,
    size_t prelude_length, const char *declarations,
    size_t declarations_length);
int style_retained_presentation_index(const char *name, size_t name_length);
void style_var_hash_set_add(uint32_t *hashes, uint8_t *count, uint8_t limit,
    bool *overflow, uint32_t hash);
bool style_value_collect_var_hashes(const char *value, size_t length,
    uint32_t *hashes, uint8_t *count, uint8_t limit, bool *overflow);
uint32_t *stylesheet_image_variable_sets(Stylesheet *sheet);
bool style_block_image_uses_variable(Stylesheet *sheet, const char *text,
    size_t length);
bool style_selector_fast_key_matches(const Stylesheet *sheet,
    const char *selector, size_t selector_length, uint8_t suffix_bytes,
    uint8_t key_length, const StyleMatchSubject *subject);
bool style_declarations_equal(const Stylesheet *sheet,
    const StyleDeclaration *stored, const StyleDeclaration *candidate);
uint32_t style_stored_declaration_hash(const Stylesheet *sheet,
    const StyleDeclaration *declaration);
void style_declaration_values_compact(Stylesheet *sheet);
bool style_declaration_values_replace(Stylesheet *sheet,
    StyleDeclaration *declaration, const ComputedStyle *values);
bool style_declaration_index_insert(Stylesheet *sheet,
    uint32_t declaration_index);
bool style_declaration_index_prepare(Stylesheet *sheet, size_t required_count);
const char *style_retained_presentation_property(const char *name,
    size_t name_length);
extern const StyleSparseProperty style_sparse_properties[];
const char *style_sparse_property_alias(const char *name,
                                               size_t name_length);
int style_sparse_anchor_row(const char *name, size_t name_length);
bool style_sparse_initial_keyword(const char *value, size_t length);
bool style_sparse_declaration_valid(const Stylesheet *owner, int sparse,
                                    const char *value, size_t value_length);
void style_selector_assign_fast_key(StyleRule *rule, const char *text,
                                     size_t length);
bool style_selector_to_rule(StyleCssParseContext *context,
    const char *selector, size_t length, const char *declarations,
    size_t declaration_length, StyleParsedRuleDeclarations *parsed);
bool style_position_try_part(char *value, size_t capacity, int part);
/* Leads a position-try shorthand value where it is retained under one of
   its longhands, so a reader can tell it from the longhand's own value.
   A control byte, which no CSS value starts with; add_custom_rule drops a
   longhand declaration that is written with it. */
#define STYLE_POSITION_TRY_SHORTHAND_MARK '\001'
int style_motion_value_supported(const char *name, size_t name_length,
                                 const char *value, size_t value_length);
bool style_supports_retained_layout_value(
    Stylesheet *sheet, size_t property,
    const char *value, size_t value_length);
bool style_css_unescape_value(const char *text, size_t length, char *output,
    size_t capacity);
bool style_parse_css_range(StyleCssParseContext *context, const char *css,
    size_t begin, size_t length);
void style_css_parse_context_dispose(StyleCssParseContext *context);
bool style_css_parse_context_finish(StyleCssParseContext *context);
bool stylesheet_parse_style_element(StyleCssParseContext *context,
    lxb_dom_node_t *element,
    const TilefinchContentSecurityPolicy *content_security_policy);
void style_rule_relational_filter(const StyleRule *rule,
    StyleRuleFilter *filter, uint32_t *tokens);
void stylesheet_identity_tests_free(Stylesheet *sheet);
void style_rule_subject_state_gates(const char *compound, size_t length,
    StyleRuleFilter *filter);
bool style_rule_subject_attribute_bloom(const char *compound,
    size_t compound_length, StyleTokenBloom *bloom);
void stylesheet_suffix_state_begin(Stylesheet *sheet);
void stylesheet_suffix_state_finish(Stylesheet *sheet, bool parsed);
uint64_t style_gate_element_slots(lxb_dom_node_t *node,
                                  const StyleMatchSubject *subject,
                                  const uint64_t *gate, uint32_t *slots);
bool stylesheet_custom_rule_gate_key(const StyleCustomRule *rule,
    uint32_t *hash);
void stylesheet_prepare_shadow_carriers(Stylesheet *sheet);
void stylesheet_prepare_custom_rule_index(Stylesheet *sheet);
bool style_rule_is_dead_never_match(const Stylesheet *sheet,
                                           size_t rule_index);
bool stylesheet_parse_ir_body(StyleCssParseContext *parse, const void *opaque);


#endif /* TILEFINCH_STYLE_SHEET_PRIVATE_H */
