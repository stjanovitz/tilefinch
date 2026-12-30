#ifndef TILEFINCH_STYLE_MATCH_INTERNAL_H
#define TILEFINCH_STYLE_MATCH_INTERNAL_H

/* Selector-matching internals: the rule index and rule filters, the
   selector program and token blooms, StyleMatchSubject and the class-token
   cache, container queries, the focus marker and state attributes, and the
   rule-matching helpers the cascade, the retained matches and the focus
   probes share. Part of style_internal.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "fnv1a.h"
#include "style_cache_internal.h"
#include "style_values_internal.h"

#define STYLE_SELECTOR_CHUNK_MIN_BYTES 1024u
/* Also the longest selector, with its end. */
#define STYLE_SELECTOR_CHUNK_MAX_BYTES (16u * 1024u)

bool stylesheet_extend_selector_program(
    Stylesheet *sheet, const uint16_t *prefix_offsets,
    size_t prefix_offset_count, size_t *reused_rules,
    size_t *compiled_rules);

#define STYLE_RULE_INDEX_EMPTY UINT32_MAX
#define STYLE_RULE_INDEX_MAX_SOURCES 34

/* Packed into the unused upper bits of StyleRuleIndexBucket.representative
   (rule indices are bounded well below 1<<24; EMPTY is UINT32_MAX). */
#define STYLE_BUCKET_REP_INDEX_MASK UINT32_C(0x00FFFFFF)
#define STYLE_BUCKET_REP_TYPE_SHIFT 24u
#define STYLE_BUCKET_REP_FAST       UINT32_C(0x04000000)
#define STYLE_BUCKET_REP_OPTION     UINT32_C(0x08000000)

struct StyleRuleIndexBucket {
    uint32_t hash;
    uint32_t representative;
    uint32_t first;
    uint32_t count;
    /* The bucket's rules any element may match come first, ascending.
       The tail follows, sorted by (tree group, rule index): first the
       shadow-scoped rules (adopted only by shadow roots; group 0), then
       the rules of shadow trees' <style>s, tree by tree
       (Stylesheet.rule_index_groups). An element outside every adopting
       carrier is planned without the scoped part, and any element only
       with its own trees' groups (style_shadow_groups_find), since
       style_shadow_scope_admits refuses every other tree's rules. A
       component that keeps a <style> in each instance's shadow root
       repeats its rules once per instance, so this bounds an element's
       candidates by its own trees instead of the instance count. Equal to
       `count` when nothing is scoped or grouped. The universal ranges are
       split alike (Stylesheet.rule_index_universal_unscoped_ends). */
    uint32_t unscoped;
};

/* A tail sort key packs a rule's tree group above its index, so grouping
   stops at this many rules (every rule then stays in group 0). */
#define STYLE_RULE_TREE_GROUP_INDEX_BITS 20u
#define STYLE_RULE_TREE_GROUP_RULE_LIMIT \
    (UINT32_C(1) << STYLE_RULE_TREE_GROUP_INDEX_BITS)

#define STYLE_TOKEN_BLOOM_WORDS 2u
#define STYLE_ANCESTOR_FILTER_MAX_BITS 6u
#define STYLE_RELATIONAL_TOKEN_LIMIT 8u
/* Optional cold metadata. Exhaustion makes further rules opaque, never
   drops a dependency or changes selector matching. */
#define STYLE_RELATIONAL_POOL_TOKEN_LIMIT (1024u * 1024u)

typedef struct StyleAncestorFilter {
    /* Bits 0..2: count (0..6) of 9-bit indices (0..511) packed at 3 + 9*k.
       Stays 8 bytes — zero per-rule growth while indexing a 512-bit Bloom. */
    uint64_t packed;
} StyleAncestorFilter;

struct StyleRuleFilter {
    struct StyleTokenBloom {
        uint32_t words[STYLE_TOKEN_BLOOM_WORDS];
    } compound;
    StyleAncestorFilter ancestors;
    /* Hashes of every class/id token outside the rightmost compound
       (including inside :not()/:is()), so a class or id change whose tokens
       miss this list cannot change which elements this rule matches other
       than the changed element itself. `relational_opaque` marks rules whose
       dependency on other elements' classes or ids cannot be listed (:has(),
       `of S` nth forms, escaped identifiers, [class]/[id] attribute
       selectors, more tokens than fit). */
    uint32_t relational_offset;
    uint8_t relational_count;
    uint8_t relational_opaque : 1;
    /* The rule can change display/visibility or supply an image (background,
       mask, generated content) or carries deferred declarations that might.
       Image discovery resolves an element's rules only when one of its
       candidate rules has this set. */
    uint8_t discovery : 1;
    uint8_t subject_attributes : 1;
    uint8_t requires_focus : 1;
    uint8_t requires_root : 1;
    uint8_t requires_host : 1;
    /* For ::before/::after rules: whether the rule can generate content, or
       can supply a background/mask image URL (including inherit/var()). */
    uint8_t pseudo_generate : 1;
    uint8_t pseudo_image : 1;
    uint8_t attribute_alternatives;
    /* STYLE_RULE_SVG_RASTER_* bits: the rule can change what an inline SVG
       raster resolves. INHERITED (colour, font size, var()) reaches the SVG
       from any element the rule matches; SIZE (width/height) only from the
       SVG itself, so only tokens outside the rightmost compound count. */
    uint8_t svg_raster : 2;
    /* One-based ancestor-mask bit (style_rule_ancestor_token_bit) of a
       class or ID some ancestor of every element this rule matches
       carries; zero for none. Set only for rules in the universal
       range. */
    uint8_t ancestor_token : 6;
};
_Static_assert(sizeof(struct StyleRuleFilter) == 24u,
               "StyleRuleFilter must remain 24 bytes");

/* Exact ancestor requirements of universal-range rules. The 64-bit token
   Bloom saturates on utility-CSS documents (a dozen classes per element,
   twenty ancestors deep), so rules such as Tailwind's `:is(.\*\*\:x *)`
   that every element is a candidate for were walked up every element's
   whole ancestor chain. A rule naming one of these tokens is rejected
   without matching when no ancestor carries it. */
#define STYLE_RULE_ANCESTOR_TOKEN_LIMIT 255u
#define STYLE_RULE_ANCESTOR_TOKEN_SLOTS 512u
/* Tokens share the 63 bits of an ancestor mask (and the six-bit filter
   field) by index: past 63 tokens two share a bit, which can only admit a
   candidate the matcher then rejects. */
#define STYLE_RULE_ANCESTOR_TOKEN_BITS 63u
struct StyleRuleAncestorTokens {
    uint32_t hashes[STYLE_RULE_ANCESTOR_TOKEN_LIMIT];
    /* Open-addressed by hash: one-based index into `hashes`, 0 empty. */
    uint8_t slots[STYLE_RULE_ANCESTOR_TOKEN_SLOTS];
    uint8_t count;
    /* Distinguishes tables in per-build ancestor caches. */
    uint32_t stamp;
};

/* The mask bit (one-based, as kept in StyleRuleFilter.ancestor_token) of
   a token's one-based table index. */
static inline unsigned style_rule_ancestor_token_bit(unsigned index)
{
    return index == 0 ? 0u : (index - 1u) % STYLE_RULE_ANCESTOR_TOKEN_BITS + 1u;
}

static inline unsigned style_rule_ancestor_token_find(
    const struct StyleRuleAncestorTokens *tokens, uint32_t hash)
{
    for (size_t probe = 0, slot = hash & (STYLE_RULE_ANCESTOR_TOKEN_SLOTS - 1u);
         probe < STYLE_RULE_ANCESTOR_TOKEN_SLOTS;
         probe++, slot = (slot + 1u) & (STYLE_RULE_ANCESTOR_TOKEN_SLOTS - 1u)) {
        unsigned index = tokens->slots[slot];
        if (index == 0) return 0;
        if (tokens->hashes[index - 1u] == hash) return index;
    }
    return 0;
}
#define STYLE_RULE_SVG_RASTER_INHERITED UINT8_C(1)
#define STYLE_RULE_SVG_RASTER_SIZE UINT8_C(2)
void stylesheet_note_style_source(Stylesheet *sheet,
                                  const lxb_dom_node_t *element);
/* Rules whose match on some element could change when the class/id tokens
   with the given hashes change on another element. Returns SIZE_MAX when the
   filters are unavailable or more than `capacity` rules qualify. */
/* Calls `visit` with the identity hash of each class and id the selector
   tests: every one (`every_position`), or only those it reads on elements
   other than its subject (before `split`, the rightmost compound, or in a
   functional argument other than the last compound of an :is()/:where()/
   :not() argument in the subject), leaving out :has() arguments, which
   the :has() plan scopes. A [class~=name] or [id=name] test reads that
   token; another [class]/[id] test reads its own token when `tests` (the
   sheet's table, style_sheet_invalidation.c) lists it, else its kind's empty-name
   token.
   False when some identity cannot be named by a token (a [class]/[id]
   test inside :has(), an escape that does not decode). With
   `attributes_opaque`, attribute selectors' names are visited the same way
   (stylesheet_identity_attribute_hash), and one this scan cannot name
   (escaped, namespaced) sets *attributes_opaque. */
bool style_selector_identity_tokens(const char *text, size_t length,
                                    size_t split, bool every_position,
                                    StyleIdentityTokenVisit visit,
                                    void *context, bool *attributes_opaque,
                                    const StyleIdentityTests *tests);
/* One attribute test (the string matcher's parse of every attribute
   selector; the identity tables take the [class]/[id] ones), given the text
   inside its brackets: its form (STYLE_ATTRIBUTE_TEST_EXISTS, or an operator plus one,
   with STYLE_ATTRIBUTE_TEST_CASELESS for an `i` flag) and its decoded value
   (STYLE_SELECTOR_IDENTIFIER_CAPACITY bytes). False when the matcher would
   reject the test. ..._matches answers it for an attribute value as the
   matcher does (`actual` NULL: the attribute is absent). */
#define STYLE_ATTRIBUTE_TEST_EXISTS 0u
#define STYLE_ATTRIBUTE_TEST_EXACT 1u
#define STYLE_ATTRIBUTE_TEST_WORD 2u
#define STYLE_ATTRIBUTE_TEST_CASELESS 8u
/* One whose value HTML compares without regard to case. */
#define STYLE_ATTRIBUTE_TEST_HTML_CASELESS 16u
bool style_attribute_identity_test_parse(const char *text, size_t length,
                                         unsigned *form, char *scratch,
                                         const char **wanted,
                                         size_t *wanted_length);
bool style_attribute_identity_test_matches(unsigned form,
                                           const char *wanted,
                                           size_t wanted_length,
                                           const char *actual,
                                           size_t actual_length);
size_t stylesheet_rules_affected_by_tokens(
    const Stylesheet *sheet, const uint32_t *hashes, size_t hash_count,
    uint32_t *out, size_t capacity);

typedef struct {
    const uint32_t *entries;
    uint32_t at;
    uint32_t end;
} StyleRuleIndexSource;

typedef enum {
    STYLE_SELECTOR_END,
    STYLE_SELECTOR_TAG,
    STYLE_SELECTOR_TAG_ID,
    STYLE_SELECTOR_CLASS,
    STYLE_SELECTOR_ID,
    STYLE_SELECTOR_COMPOUND,
    STYLE_SELECTOR_PARENT,
    STYLE_SELECTOR_ANCESTOR,
    STYLE_SELECTOR_ADJACENT,
    STYLE_SELECTOR_GENERAL_SIBLING,
    /* Compiled attribute tests. PRESENT carries the lowercase attribute
       name. NAME loads that attribute's value for the single compare
       instruction that follows it, whose text is the wanted value with
       quotes removed; the compare opcodes are ordered like the string
       matcher's operators (exact, word, prefix, suffix, substring, dash)
       and are case-sensitive, as an unflagged attribute selector is. */
    STYLE_SELECTOR_ATTRIBUTE_PRESENT,
    STYLE_SELECTOR_ATTRIBUTE_NAME,
    STYLE_SELECTOR_ATTRIBUTE_EXACT,
    STYLE_SELECTOR_ATTRIBUTE_WORD,
    STYLE_SELECTOR_ATTRIBUTE_PREFIX,
    STYLE_SELECTOR_ATTRIBUTE_SUFFIX,
    STYLE_SELECTOR_ATTRIBUTE_SUBSTRING,
    STYLE_SELECTOR_ATTRIBUTE_DASH,
    /* An argument-less pseudo-class; text_offset holds its StylePseudoKind
       and text_length is zero. */
    STYLE_SELECTOR_PSEUDO,
    /* Complete standard :is() union of class-attribute prefix tests at
       start and after all five HTML spaces; text carries the prefix. */
    STYLE_SELECTOR_CLASS_TOKEN_PREFIX,
    /* High-bit opcodes carry the upper seven length bits of a text
       compound. The byte offset and four-byte instruction stay intact. */
    STYLE_SELECTOR_LONG_COMPOUND = 0x80
} StyleSelectorOpcode;

/* Pseudo-class classification shared by the string matcher and the
   selector compiler. */
typedef enum {
    STYLE_PSEUDO_UNKNOWN,
    STYLE_PSEUDO_VISITED, /* never matches, for privacy */
    STYLE_PSEUDO_HOVER,
    STYLE_PSEUDO_ACTIVE,
    STYLE_PSEUDO_FOCUS,
    STYLE_PSEUDO_FOCUS_VISIBLE,
    STYLE_PSEUDO_FOCUS_WITHIN,
    STYLE_PSEUDO_TARGET,
    STYLE_PSEUDO_FULLSCREEN,
    STYLE_PSEUDO_ROOT,
    STYLE_PSEUDO_SCOPE,
    STYLE_PSEUDO_DEFINED,
    STYLE_PSEUDO_FIRST,
    STYLE_PSEUDO_LAST,
    STYLE_PSEUDO_FIRST_TYPE,
    STYLE_PSEUDO_LAST_TYPE,
    STYLE_PSEUDO_ONLY_CHILD,
    STYLE_PSEUDO_ONLY_TYPE,
    STYLE_PSEUDO_EMPTY,
    STYLE_PSEUDO_NOT,
    STYLE_PSEUDO_IS,
    STYLE_PSEUDO_HAS,
    STYLE_PSEUDO_DISABLED,
    STYLE_PSEUDO_ENABLED,
    STYLE_PSEUDO_CHECKED,
    STYLE_PSEUDO_REQUIRED,
    STYLE_PSEUDO_OPTIONAL,
    STYLE_PSEUDO_LINK,
    STYLE_PSEUDO_OPEN,
    STYLE_PSEUDO_MODAL,
    STYLE_PSEUDO_POPOVER_OPEN,
    STYLE_PSEUDO_NTH_CHILD,
    STYLE_PSEUDO_NTH_TYPE,
    STYLE_PSEUDO_NTH_LAST_CHILD,
    STYLE_PSEUDO_NTH_LAST_TYPE,
    /* :host as the matcher sees it: an element hosting a shadow tree. Which
       tree's rules may use it is decided by style_shadow_scope_admits. */
    STYLE_PSEUDO_HOST,
    /* :-tf-slot(P), what is left of P::slotted(X)
       (style_shadow_selector_rewrite): the slot the element is assigned to
       matches P. */
    STYLE_PSEUDO_SLOT,
    /* :-tf-part(a b), what is left of P::part(a b): an element of a shadow
       tree. style_part_rule_admits judges its names and its host. */
    STYLE_PSEUDO_PART,
    /* :state(x): a state its ElementInternals holds. */
    STYLE_PSEUDO_STATE,
    /* What a control holds (state_pseudo_matches). */
    STYLE_PSEUDO_PLACEHOLDER_SHOWN,
    STYLE_PSEUDO_READ_WRITE,
    STYLE_PSEUDO_READ_ONLY,
    STYLE_PSEUDO_VALID,
    STYLE_PSEUDO_INVALID,
    STYLE_PSEUDO_USER_VALID, /* once the user or a submission touched it */
    STYLE_PSEUDO_USER_INVALID,
    STYLE_PSEUDO_IN_RANGE,
    STYLE_PSEUDO_OUT_OF_RANGE,
    STYLE_PSEUDO_DEFAULT,
    STYLE_PSEUDO_INDETERMINATE,
    STYLE_PSEUDO_LANG,
    STYLE_PSEUDO_DIR,
} StylePseudoKind;

StylePseudoKind style_pseudo_kind(const char *text, size_t length);
/* What a selector asks of states: a pseudo-class nothing satisfies, outside
   any function; :hover or :active anywhere; and one of those two outside any
   function, where the selector needs it to match. */
#define STYLE_SELECTOR_NEVER_MATCHES 1u
#define STYLE_SELECTOR_POINTER 2u
#define STYLE_SELECTOR_POINTER_DIRECT 4u
unsigned style_selector_state_pseudos(const char *selector, size_t length);
bool style_selector_has_direct_never_match_pseudo(const char *selector,
                                                  size_t length);

#define STYLE_SELECTOR_PROGRAM_DEPTH_LIMIT 32u
#define STYLE_SELECTOR_IDENTIFIER_CAPACITY 192u
/* How deep functional pseudo-classes nest, `:is(:is(...))`: each level
   takes stack. */
#define STYLE_SELECTOR_FUNCTION_DEPTH 32u

struct StyleSelectorInstruction {
    uint16_t text_offset;
    uint8_t text_length;
    uint8_t opcode;
};

static inline StyleSelectorOpcode style_instruction_opcode(
    const StyleSelectorInstruction *op)
{
    return op->opcode >= STYLE_SELECTOR_LONG_COMPOUND
        ? STYLE_SELECTOR_COMPOUND : (StyleSelectorOpcode) op->opcode;
}

static inline size_t style_instruction_length(const StyleSelectorInstruction *op)
{
    return op->opcode < STYLE_SELECTOR_LONG_COMPOUND ? op->text_length
        : ((size_t) (op->opcode - STYLE_SELECTOR_LONG_COMPOUND) << 8)
            | op->text_length;
}

_Static_assert(sizeof(StyleSelectorInstruction) == 4,
               "selector instructions must remain PSP-compact");

typedef struct StyleTokenBloom StyleTokenBloom;

static inline StyleTokenBloom style_token_bloom_empty(void)
{
    return (StyleTokenBloom) {{0, 0}};
}

static inline void style_token_bloom_merge(StyleTokenBloom *destination,
                                           StyleTokenBloom source)
{
    for (size_t i = 0; i < STYLE_TOKEN_BLOOM_WORDS; i++) {
        destination->words[i] |= source.words[i];
    }
}

static inline bool style_token_bloom_empty_value(StyleTokenBloom bloom)
{
    return (bloom.words[0] | bloom.words[1]) == 0;
}

static inline bool style_token_bloom_missing(StyleTokenBloom required,
                                             StyleTokenBloom available)
{
    for (size_t i = 0; i < STYLE_TOKEN_BLOOM_WORDS; i++) {
        if ((required.words[i] & ~available.words[i]) != 0) return true;
    }
    return false;
}

static inline uint32_t style_token_hash(
    StyleSelectorOpcode opcode, const char *text, size_t length)
{
    return style_fnv1a(STYLE_FNV1A_SEED ^ (uint32_t) opcode, text, length,
                       opcode == STYLE_SELECTOR_TAG
                           || opcode == STYLE_SELECTOR_ATTRIBUTE_NAME);
}

static inline StyleTokenBloom style_token_bloom_from_hash(uint32_t hash)
{
    StyleTokenBloom bloom = style_token_bloom_empty();
    for (size_t word = 0; word < STYLE_TOKEN_BLOOM_WORDS; word++) {
        uint32_t mixed = hash + UINT32_C(0x9e3779b9) * (uint32_t) word;
        mixed ^= mixed >> 16;
        mixed *= UINT32_C(0x7feb352d);
        mixed ^= mixed >> 15;
        bloom.words[word] = UINT32_C(1) << (mixed & 31u);
    }
    return bloom;
}

static inline StyleTokenBloom style_compound_token_bloom(
    StyleSelectorOpcode opcode, const char *text, size_t length)
{
    return style_token_bloom_from_hash(style_token_hash(opcode, text, length));
}

static inline StyleTokenBloom style_attribute_exact_bloom(
    const char *name, size_t length, const char *value, size_t value_length)
{
    uint32_t name_hash = style_token_hash(STYLE_SELECTOR_ATTRIBUTE_NAME, name, length);
    return style_token_bloom_from_hash(style_fnv1a(
        name_hash ^ UINT32_C(0x8d41645f), value, value_length, false));
}

static inline void style_wide_bloom_hash_bits(uint32_t hash,
                                              unsigned *b0, unsigned *b1)
{
    uint32_t m0 = hash;
    m0 ^= m0 >> 16;
    m0 *= UINT32_C(0x7feb352d);
    m0 ^= m0 >> 15;
    uint32_t m1 = hash + UINT32_C(0x9e3779b9);
    m1 ^= m1 >> 16;
    m1 *= UINT32_C(0x7feb352d);
    m1 ^= m1 >> 15;
    *b0 = m0 & (STYLE_ANCESTOR_BLOOM_BITS - 1u);
    *b1 = m1 & (STYLE_ANCESTOR_BLOOM_BITS - 1u);
}

static inline StyleWideBloom style_wide_bloom_empty(void)
{
    return (StyleWideBloom) {{0}};
}

static inline void style_wide_bloom_add_hash(StyleWideBloom *bloom,
                                             uint32_t hash)
{
    unsigned b0, b1;
    style_wide_bloom_hash_bits(hash, &b0, &b1);
    bloom->words[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
    bloom->words[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
}

static inline void style_wide_bloom_add_token(StyleWideBloom *bloom,
                                              StyleSelectorOpcode opcode,
                                              const char *text, size_t length)
{
    style_wide_bloom_add_hash(bloom, style_token_hash(opcode, text, length));
}

static inline void style_wide_bloom_merge(StyleWideBloom *dst,
                                          const StyleWideBloom *src)
{
    for (size_t i = 0; i < STYLE_ANCESTOR_BLOOM_WORDS; i++) {
        dst->words[i] |= src->words[i];
    }
}

static inline StyleAncestorFilter style_ancestor_filter_empty(void)
{
    return (StyleAncestorFilter) {0};
}

static inline bool style_ancestor_filter_is_empty(StyleAncestorFilter f)
{
    return (f.packed & 7u) == 0;
}

static inline void style_ancestor_filter_add_bit(StyleAncestorFilter *f,
                                                 unsigned bit)
{
    uint64_t p = f->packed;
    unsigned count = (unsigned) (p & 7u);
    if (count >= STYLE_ANCESTOR_FILTER_MAX_BITS) return;
    bit &= (STYLE_ANCESTOR_BLOOM_BITS - 1u);
    for (unsigned i = 0; i < count; i++) {
        if (((p >> (3u + 9u * i)) & 511u) == bit) return;
    }
    p |= ((uint64_t) bit) << (3u + 9u * count);
    f->packed = (p & ~UINT64_C(7)) | (uint64_t) (count + 1u);
}

static inline void style_ancestor_filter_add_hash(StyleAncestorFilter *f,
                                                  uint32_t hash)
{
    unsigned b0, b1;
    style_wide_bloom_hash_bits(hash, &b0, &b1);
    style_ancestor_filter_add_bit(f, b0);
    style_ancestor_filter_add_bit(f, b1);
}

static inline void style_ancestor_filter_add_token(StyleAncestorFilter *f,
                                                   StyleSelectorOpcode opcode,
                                                   const char *text,
                                                   size_t length)
{
    style_ancestor_filter_add_hash(f, style_token_hash(opcode, text, length));
}

static inline void style_ancestor_filter_merge(StyleAncestorFilter *dst,
                                               StyleAncestorFilter src)
{
    uint64_t p = src.packed;
    unsigned count = (unsigned) (p & 7u);
    p >>= 3;
    for (unsigned i = 0; i < count; i++, p >>= 9) {
        style_ancestor_filter_add_bit(dst, (unsigned) (p & 511u));
    }
}

static inline bool style_ancestor_filter_missing(StyleAncestorFilter req,
                                                 const StyleWideBloom *avail)
{
    uint64_t p = req.packed;
    if (p == 0) return false;
    unsigned count = (unsigned) (p & 7u);
    p >>= 3;
    unsigned bit = (unsigned) (p & 511u);
    if (((avail->words[bit >> 6] >> (bit & 63u)) & 1u) == 0) return true;
    for (unsigned i = 1u; i < count; i++) {
        p >>= 9;
        bit = (unsigned) (p & 511u);
        if (((avail->words[bit >> 6] >> (bit & 63u)) & 1u) == 0)
            return true;
    }
    return false;
}

/* Opening quote, '[' or '(' at start. An unterminated block consumes the
   rest of the slice. Callers that require a close test its index directly. */
size_t style_selector_block_close(const char *text, size_t length, size_t start);
static inline size_t style_selector_skip_block(const char *text, size_t length,
                                               size_t start)
{
    size_t close = style_selector_block_close(text, length, start);
    return close + (close < length);
}

/* End of the selector-list option starting at `start`: the next
   top-level comma outside quotes, parentheses and brackets, or `length`. */
size_t style_selector_list_option_end(const char *text, size_t length,
                                      size_t start);
/* One complex selector (no top-level commas): the offset of its rightmost
   compound (SIZE_MAX when not located) and the stylesheet fast key that
   compound requires (key_length 0 when none). The same analysis the
   stylesheet stores per rule, for selectors matched outside a rule. */
bool style_selector_prepare_complex(const char *text, size_t length,
                                    size_t *rightmost,
                                    SelectorType *key_type,
                                    size_t *key_offset, size_t *key_length);
bool style_selector_matches_profiled(const Stylesheet *sheet,
                                     lxb_dom_node_t *node,
                                     const char *selector,
                                     size_t selector_length);
bool style_selector_matches_prepared(const Stylesheet *sheet,
                                     lxb_dom_node_t *node,
                                     const char *selector,
                                     size_t selector_length,
                                     size_t rightmost_compound_offset);
bool style_rule_selector_matches(const Stylesheet *sheet,
                                 size_t rule_index,
                                 lxb_dom_node_t *node);
/* Returns false only for an allocation failure. Invalid or capacity-bounded
   queries are ignored with a zero output id. */
bool style_register_container_query(Stylesheet *sheet,
                                    const char *prelude, size_t length,
                                    uint8_t parent_query,
                                    uint8_t *query_id);
/* A generated box may be answered by its own element. */
bool style_container_query_matches(const Stylesheet *sheet, uint8_t query,
                                   lxb_dom_node_t *node, unsigned pseudo);
bool stylesheet_prepare_focus_rule_index(Stylesheet *sheet);
bool stylesheet_prepare_pointer_rule_index(Stylesheet *sheet);
bool stylesheet_prepare_has_rule_index(Stylesheet *sheet);
/* The sheet's classified :has() rules (style_has_invalidation.c). */
void style_has_plan_destroy(Stylesheet *sheet);
size_t style_has_plan_bytes(const Stylesheet *sheet);

typedef struct {
    lxb_dom_node_t *node;
    const char *tag;
    size_t tag_length;
    const char *id;
    size_t id_length;
    const char *classes;
    size_t classes_length;
    uintptr_t tag_id;
    /* The adopted sources whose carriers contain the element (see
       style_subject_adopted_scope), found on first need. */
    uint64_t adopted_scope;
    bool adopted_scope_known;
    /* Whether the element is inside a shadow tree, found on first need. */
    bool shadow_tree_known;
    bool in_shadow_tree;
    /* The element's inherited `lang`, found on first need. */
    bool language_known;
    const char *language;
    size_t language_length;
} StyleMatchSubject;

void style_match_subject_prepare(lxb_dom_node_t *node,
                                 StyleMatchSubject *subject);

/* The low three bits of each byte are unchanged by ASCII case folding.
   A collision only sends a candidate to the normal matcher. */
static inline uint8_t style_attribute_bit(const unsigned char *name)
{
    return (uint8_t) (1u << ((name[0] + 2u * name[1]) & 7u));
}
uint8_t style_subject_attribute_bits(lxb_dom_node_t *node);
bool style_subject_tag_matches(const StyleMatchSubject *subject,
                               const char *wanted, size_t length);
bool style_rule_selector_matches_subject(
    const Stylesheet *sheet, size_t rule_index, lxb_dom_node_t *node,
    const StyleMatchSubject *subject);

/* An element's class list split once into tokens: a rule-candidate check
   compares hashes instead of rescanning the whole attribute (utility-class
   pages carry dozens of classes and test hundreds of candidate rules per
   element). A set is found by the list's address and length; one scope
   (see style_class_tokens_scope_begin) trusts that, and a later scope
   first compares the kept copy of the list, so a set outlives the scope
   that built it without ever answering for different text. */
#define STYLE_CLASS_TOKEN_LIMIT 96u
/* chatgpt.com send -> answer, tokenizations: 8 sets 48,919, 12 sets
   21,366, 16 sets 16,284 (about 1.3 KB per set on the PSP). chatgpt-hi
   load + type, host: 12 sets 19,150 tokenizations and 7.37 ms of script
   style work, 16 sets 12,890 and 6.92 ms (medians of 5). */
#define STYLE_CLASS_TOKEN_SETS 16u
#define STYLE_CLASS_TOKEN_COPY 512u
typedef struct {
    const char *source;
    size_t length;
    uint32_t scope;
    uint16_t count;
    bool usable;
    /* One bit per token from its length and end bytes: most class tests
       fail, and a clear bit answers without hashing the wanted name. */
    uint64_t quick;
    char copy[STYLE_CLASS_TOKEN_COPY];
    uint32_t hashes[STYLE_CLASS_TOKEN_LIMIT];
    uint16_t offsets[STYLE_CLASS_TOKEN_LIMIT];
    uint8_t lengths[STYLE_CLASS_TOKEN_LIMIT];
    /* Open addressing over the hashes: token index + 1, 0 empty. */
    uint8_t slots[128];
} StyleClassTokens;

/* Prepared subjects (tag, id and class lookups) of the elements a
   compiled descendant/child walk visits, which every candidate rule
   repeats for the same ancestors. Valid only inside the scope that holds
   the DOM immutable, like the class token sets. */
#define STYLE_SUBJECT_CACHE_SIZE 64u
typedef struct StyleClassTokenCache {
    StyleClassTokens sets[STYLE_CLASS_TOKEN_SETS];
    /* The current outermost scope; never zero once a scope has begun. */
    uint32_t scope;
    uint8_t next;
    uint8_t last;
    StyleMatchSubject subjects[STYLE_SUBJECT_CACHE_SIZE];
    uint32_t subject_scopes[STYLE_SUBJECT_CACHE_SIZE];
} StyleClassTokenCache;

/* Whether the subject's class list contains `key`. Within a class-token
   scope (one style resolution: the DOM cannot change there) the list is
   tokenized once and cached in the sheet's scratch; elsewhere, and for
   short lists, a plain scan. */
bool style_subject_has_class(const Stylesheet *sheet,
                             const StyleMatchSubject *subject,
                             const char *key, size_t key_length);
bool style_subject_has_class_mode(const Stylesheet *sheet,
                                  const StyleMatchSubject *subject,
                                  const char *key, size_t key_length,
                                  bool probe_only);
/* A rule's fast-reject key against a prepared subject: an ID, a class, or
   (any other type) a tag name. Style, custom and transition rules store
   the key differently but all test it here. */
static inline bool style_subject_key_matches_mode(const Stylesheet *sheet,
    const StyleMatchSubject *subject, SelectorType type,
    const char *key, size_t length, bool probe_only)
{
    if (type == SELECTOR_ID)
        return subject->id != NULL && subject->id_length == length
            && memcmp(subject->id, key, length) == 0;
    if (type == SELECTOR_CLASS)
        return style_subject_has_class_mode(sheet, subject, key, length,
                                            probe_only);
    return style_subject_tag_matches(subject, key, length);
}

static inline bool style_subject_key_matches(const Stylesheet *sheet,
    const StyleMatchSubject *subject, SelectorType type,
    const char *key, size_t length)
{
    return style_subject_key_matches_mode(sheet, subject, type, key, length,
                                          false);
}
/* Bracket a stretch in which the DOM does not change. The outermost begin
   forgets every cached class list: attribute storage can be reused once
   the DOM changes, so a pointer and length identify a list only inside. */
void style_class_tokens_scope_begin(const Stylesheet *sheet);
void style_class_tokens_scope_end(const Stylesheet *sheet);

/* A rule holds its query's id in eight bits. */
#define STYLE_CONTAINER_QUERY_LIMIT 255u
#define STYLE_CONTAINER_NAME_LIST_LIMIT 255u
#define STYLE_CONTAINER_WALK_LIMIT 1024u

/* The text lives in the sheet's text store. */
typedef struct {
    const char *name;
    const char *condition;
    uint16_t name_length;
    uint16_t condition_length;
    uint8_t parent;
    bool needs_inline_size;
    bool needs_block_size;
    /* It, or a query around it, holds style(). */
    bool reads_style;
} StyleContainerQuery;

struct StyleConditionalQueries {
    StyleContainerQuery *queries;
    /* The container-name lists that containers use, each once. */
    const char **name_lists;
    uint8_t query_count;
    uint8_t query_capacity;
    uint8_t name_list_count;
    uint8_t name_list_capacity;
};

typedef struct StyleContainerState {
    lxb_dom_node_t *node;
    /* One-based in name_lists; 0 when no query names this container. */
    uint32_t name_list;
    int content_width;
    int content_height;
    /* Size conditions answered against this geometry, by query id
       (bit id - 1) for the first 64: such a condition depends only on the
       selected container's size and the sheet's fixed viewport, so each is
       evaluated once per stored state, not once per element. A store that
       changes the state starts both masks over. */
    uint64_t conditions_evaluated;
    uint64_t conditions_matched;
    uint8_t type;
    bool occupied;
} StyleContainerState;

typedef struct StyleContainerLogEntry {
    lxb_dom_node_t *node;
    uint8_t query;
    bool matched;
} StyleContainerLogEntry;

typedef struct StyleContainerLog {
    StyleContainerLogEntry *entries;
    size_t count;
    size_t capacity;
    const void *owner;
    bool active;
    bool overflow;
} StyleContainerLog;

typedef struct StyleContainerMatchCacheEntry {
    lxb_dom_node_t *node;
    uint8_t query;
    bool matched;
    bool occupied;
} StyleContainerMatchCacheEntry;

enum {
    STYLE_CONTAINER_TYPE_NONE,
    STYLE_CONTAINER_TYPE_INLINE_SIZE,
    STYLE_CONTAINER_TYPE_SIZE
};

/* The native attribute that marks the focused element for :focus and
   :focus-within. Focus probes never write it: they set the matcher's
   focus override below. */
#define STYLE_FOCUS_MARKER "data-tilefinch-focus"
/* Marks the element the address's fragment names, for :target. */
#define STYLE_TARGET_MARKER "data-tilefinch-target"
/* What :state() reads: the ElementInternals.states of the element. */
#define STYLE_STATE_MARKER "data-tilefinch-state"

/* A focus probe's answer to "is `node` focused?": while `node` is set, the
   matcher reads `focused` for that element's focus marker instead of the
   attribute, everywhere it reads the marker (:focus, :focus-within, and
   attribute selectors that name it, where a focused override reads as the
   marker with an empty value). Every other element reads its attribute. A
   probe swaps its override in and restores the previous one when done. */
typedef struct {
    const lxb_dom_node_t *node;
    bool focused;
    const lxb_dom_node_t *peer; /* when set: always in the opposite state */
} StyleFocusOverride;
StyleFocusOverride style_focus_override_swap(StyleFocusOverride next);
/* Whether a probe is asking for styles as if the focus were elsewhere. */
bool style_focus_overridden(void);
/* Records whether `node` takes focus from a pointer press, which
   :focus-visible leaves out. The record outlives the focus, so a probe of
   the element that lost it still reads the look it had. */
void style_focus_set_by_press(const lxb_dom_node_t *node, bool pressed);
bool style_focus_by_press(const lxb_dom_node_t *node);
/* Whether `node` carries the focus marker, as the matcher sees it. */
bool style_node_has_focus_marker(lxb_dom_node_t *node);
/* By itself or by a fieldset, optgroup or select around it. */
bool style_node_effectively_disabled(lxb_dom_node_t *node);

/* Every attribute a supported state pseudo-class reads (simple_pseudo_matches
   in style_match.c), paired with text that finds the pseudo-class in a
   selector (":focus" also finds :focus-within and :focus-visible). An
   attribute write can change such a selector's answer only through these
   pairs or an [attribute] selector. */
typedef struct {
    const char *attribute;
    const char *pseudo;
    /* Read from a form control alone: the same name on a <script> or an
       <iframe> means something else. */
    bool controls;
} StylePseudoAttribute;
extern const StylePseudoAttribute style_pseudo_attributes[];
extern const size_t style_pseudo_attribute_count;

/* Whether the character at `at` is part of an escape: behind a backslash, or
   the space that ends a numeric one ("\31 a"). */
bool style_selector_escaped(const char *text, size_t at);

/* Finds the last top-level combinator of a complex selector: outside []
   and (), ignoring escaped characters. On success *split indexes the
   combinator character (for a descendant combinator, the whitespace before
   the rightmost compound) and *combinator is '>', '+', '~' or ' '. Returns
   false, leaving both untouched, when text is a single compound. Inline:
   selector matching splits on every non-prepared match. */
/* An @scope with a limit is written into its rules' subjects as
   `:where(MARK:where(START),:where(LIMIT),:where(START) *,:where(LIMIT) *)`.
   The mark's option matches nothing, and no author list starts with it. The
   others name everything the answer depends on, and one of them matches
   whatever the condition does, so code that only reads the list stays
   right; matching it walks up to whichever comes first. */
#define STYLE_SCOPE_LIMIT_MARK ":not(*):not(*):not(*),"

inline bool style_selector_last_combinator(
    const char *text, size_t length, size_t *split, char *combinator)
{
    int square = 0;
    int round = 0;
    for (size_t i = length; i != 0; i--) {
        unsigned char value = (unsigned char) text[i - 1];
        /* Skip common name bytes before checking punctuation and escapes. */
        if ((value >= 'a' && value <= 'z')
            || (value >= '-' && value <= ':')) continue;
        if (value == '"' || value == '\'') {
            if (style_selector_escaped(text, i - 1)) continue;
            while (--i != 0 && (text[i - 1] != value
                   || style_selector_escaped(text, i - 1))) {}
            if (i == 0) return false;
            continue;
        }
        if ((value == ']' || value == '[' || value == ')' || value == '(')
            && i > 1 && text[i - 2] == '\\'
            && style_selector_escaped(text, i - 1)) continue;
        if (value == ']') square++;
        else if (value == '[' && square > 0) square--;
        else if (value == ')') round++;
        else if (value == '(' && round > 0) round--;
        else if (square == 0 && round == 0
                 && (value == '>' || value == '+' || value == '~')) {
            if (style_selector_escaped(text, i - 1)) continue;
            *split = i - 1;
            *combinator = value;
            return true;
        } else if (square == 0 && round == 0
                   && isspace((unsigned char) value)) {
            if (style_selector_escaped(text, i - 1)) continue;
            size_t right = i;
            while (right < length
                   && isspace((unsigned char) text[right])) right++;
            if (right < length) {
                size_t left = i - 1;
                while (left != 0
                       && isspace((unsigned char) text[left - 1])) left--;
                if (left != 0 && (text[left - 1] == '>'
                                  || text[left - 1] == '+'
                                  || text[left - 1] == '~')
                    && !style_selector_escaped(text, left - 1)) {
                    *split = left - 1;
                    *combinator = text[left - 1];
                } else {
                    *split = i - 1;
                    *combinator = ' ';
                }
                return true;
            }
        }
    }
    return false;
}

/* Where the rightmost compound of a complex selector begins. */
size_t style_selector_rightmost_compound_start(const char *text, size_t length);

/* style_match.c */
bool style_tag_is(lxb_dom_node_t *node, const char *wanted);
bool option_is_displayed_by_default(const Stylesheet *sheet,
                                    lxb_dom_node_t *option);
bool class_contains_length(const char *classes, size_t length,
                           const char *wanted, size_t wanted_length);

/* selector scanning shared with the sheet builder */
size_t skip_selector_identifier(const char *text, size_t length, size_t at);
/* The compound matcher's own identifier decoding: `text` itself when it has
   no escape, else its CSS-unescaped form in `scratch`; NULL when the matcher
   could never compare it (too long for `capacity`, or malformed). */
const char *style_selector_identifier_span(const char *text, size_t length,
                                           char *scratch, size_t capacity,
                                           size_t *decoded_length);

/* style_sheet_rule_index.c: rule-index access shared with the resolver */
const char *style_rule_fast_key(const StyleRule *rule);
StyleRuleIndexBucket *style_rule_find_bucket(const Stylesheet *sheet,
                                             SelectorType type,
                                             const char *text, size_t length,
                                             bool create, PseudoElement pseudo);
void stylesheet_prepare_rule_index(Stylesheet *sheet);
/* Frees the rule index (and the custom-property index); both rebuild
   lazily. */
void stylesheet_drop_rule_index(Stylesheet *sheet);
void stylesheet_drop_custom_rule_index(Stylesheet *sheet);

/* style_selector_program.c */
void stylesheet_drop_selector_program(Stylesheet *sheet);
/* Frees the compiled-fragment seeds not yet consumed by a program build.
   They are keyed by (cascade order, importance) at seeding time, so any
   renumbering of rule orders must drop them. */
void stylesheet_drop_selector_fragment_seeds(Stylesheet *sheet);
void stylesheet_prepare_selector_program(Stylesheet *sheet);

/* Rule matching shared by the cascade (style_resolve.c), the retained
   matched-rule table (style_retained_matches.c) and the focus probes
   (style_focus.c). */
static inline StyleMatchSubject style_match_subject(
    const Stylesheet *sheet, lxb_dom_node_t *node)
{
    (void) sheet;
    StyleMatchSubject subject = {0};
    style_match_subject_prepare(node, &subject);
    return subject;
}

bool rule_fast_matches(const Stylesheet *sheet, const StyleRule *rule,
                       const StyleMatchSubject *subject);

static inline bool rule_matches(const Stylesheet *sheet, size_t rule_index,
                                const StyleRule *rule, lxb_dom_node_t *node,
                                const StyleMatchSubject *subject)
{
    return rule_fast_matches(sheet, rule, subject)
           && style_container_query_matches(
               sheet, rule->container_query, node, rule->pseudo)
           && style_rule_selector_matches_subject(
               sheet, rule_index, node, subject);
}

#endif /* TILEFINCH_STYLE_MATCH_INTERNAL_H */
