/* Stylesheet construction and storage: selector interning, custom
   properties, declaration/rule storage, @media/@supports/@layer,
   @font-face and web-font collection, rule ordering and the rule
   index, and the public stylesheet_* build/query/destroy API.
   Split out of style.c. */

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

#define STYLE_VARIABLE_CACHE_DEFAULT_ENTRIES 512u
/* The getComputedStyle lease is retained for the page's lifetime, unlike
   a layout build's table. ChatGPT send (1251 reads, 25 clears): 64 entries
   hit 801 lookups vs 818 at 256 in the same 17 ms (host), for 10 KiB
   instead of 40 KiB on the PSP (160-byte entries). A whole-document sweep
   (2145 reads, no clears) is the case that wants more: 24.5 vs 21.8 ms. */
#define STYLE_VARIABLE_CACHE_LEASE_ENTRIES 64u
#define STYLE_VARIABLE_CACHE_MIN_ENTRIES 32u
#define STYLE_VARIABLE_CACHE_MAX_ENTRIES 512u
#define STYLE_VARIABLE_CACHE_PROBES 8u

#define STYLE_PARSED_IR_MAGIC UINT32_C(0x54464952)
#define STYLE_PARSED_IR_VERSION UINT16_C(3)
#define STYLE_PARSED_IR_MAX_BYTES (256u * 1024u)
#define STYLE_PARSED_IR_CONTAINER_DEPTH 8u
#define STYLE_PARSED_IR_HAS_MOTION_KEYFRAMES UINT16_C(1)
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

/* Whether `text` holds "animation" in any ASCII case. Every declaration
   name the motion scan keeps contains it, so a rule without it is skipped
   in one byte pass instead of a declaration-by-declaration parse. */
static bool stylesheet_text_mentions_animation(const char *text,
                                               size_t length)
{
    static const char rest[] = "nimation";
    for (size_t at = 0; length >= 9u && at <= length - 9u; at++) {
        if ((text[at] | 0x20) != 'a') continue;
        size_t i = 0;
        while (i < 8u && (text[at + 1u + i] | 0x20) == rest[i]) i++;
        if (i == 8u) return true;
    }
    return false;
}

/* Bounds of the motion scheduler's CSS source: all of it, one rule's
   header or (animation-only) body, and how many keyframes blocks and
   animated style rules it keeps. Past any of them it is bounded out. */
#define STYLE_MOTION_CSS_MAXIMUM_BYTES (64u * 1024u)
#define STYLE_MOTION_CSS_MAXIMUM_RULE_BYTES 4096u
#define STYLE_MOTION_CSS_MAXIMUM_KEYFRAMES 16u
#define STYLE_MOTION_CSS_MAXIMUM_RULES 128u

/* Optional scheduler metadata. Refusal leaves ordinary styling intact and
   the bootstrap can still discover inline motion from the DOM. Anything
   not kept sets motion_css_bounded_out: the source is then incomplete. */
static void stylesheet_note_motion_source(
    Stylesheet *sheet, const char *header, size_t header_length,
    const char *body, size_t body_length, bool keyframes)
{
    enum {
        maximum_bytes = STYLE_MOTION_CSS_MAXIMUM_BYTES,
        maximum_rule_bytes = STYLE_MOTION_CSS_MAXIMUM_RULE_BYTES
    };
    if (sheet == NULL || sheet->budget == NULL
        || sheet->motion_css_bounded_out
        || sheet->source.motion_source_blocked
        || sheet->parsing_scoped_source
        || sheet->current_container_query != 0) return;
    if (!keyframes && !stylesheet_text_mentions_animation(body, body_length))
        return;
    char declarations[maximum_rule_bytes];
    size_t kept = 0;
    if (!keyframes) {
        for (size_t at = 0; at < body_length;) {
            at = skip_css_space_and_comments(body, body_length, at);
            if (at == body_length) break;
            size_t end = find_declaration_end(body, body_length, at);
            const char *item = body + at;
            size_t length = end - at;
            trim(&item, &length);
            const char *colon = memchr(item, ':', length);
            if (colon != NULL) {
                const char *name = item;
                size_t name_length = (size_t) (colon - item);
                trim(&name, &name_length);
                bool animation = (name_length == 9
                    && span_case_equal(name, name_length, "animation"))
                    || (name_length > 10
                        && span_case_equal(name, 10, "animation-"))
                    || ((name_length == 17
                         || (name_length > 17 && name[17] == '-'))
                        && span_case_equal(name, 17, "-webkit-animation"));
                if (animation) {
                    if (length >= sizeof(declarations) - kept) {
                        sheet->motion_css_bounded_out = true;
                        return;
                    }
                    memcpy(declarations + kept, item, length);
                    kept += length;
                    declarations[kept++] = ';';
                }
            }
            at = end + (end < body_length);
        }
        if (kept == 0) return;
        body = declarations;
        body_length = kept;
    }
    if (header_length > maximum_rule_bytes
        || body_length > maximum_rule_bytes
        || (keyframes
            ? sheet->motion_css_keyframes >= STYLE_MOTION_CSS_MAXIMUM_KEYFRAMES
            : sheet->motion_css_rules >= STYLE_MOTION_CSS_MAXIMUM_RULES)) {
        sheet->motion_css_bounded_out = true;
        return;
    }
    size_t added = header_length + body_length + 3u;
    if (added > maximum_bytes - sheet->motion_css_length) {
        sheet->motion_css_bounded_out = true;
        return;
    }
    size_t needed = sheet->motion_css_length + added + 1u;
    if (needed > sheet->motion_css_capacity) {
        size_t capacity = sheet->motion_css_capacity != 0
            ? sheet->motion_css_capacity : 512u;
        while (capacity < needed && capacity < maximum_bytes + 1u) {
            capacity = capacity > (maximum_bytes + 1u) / 2u
                ? maximum_bytes + 1u : capacity * 2u;
        }
        char *source = budget_realloc(sheet->budget, sheet->motion_css, capacity);
        if (source == NULL) {
            sheet->motion_css_bounded_out = true;
            return;
        }
        sheet->motion_css = source;
        sheet->motion_css_capacity = capacity;
    }
    char *out = sheet->motion_css + sheet->motion_css_length;
    memcpy(out, header, header_length);
    out[header_length] = '{';
    memcpy(out + header_length + 1u, body, body_length);
    out[header_length + body_length + 1u] = '}';
    out[header_length + body_length + 2u] = '\n';
    sheet->motion_css_length += added;
    sheet->motion_css[sheet->motion_css_length] = '\0';
    if (keyframes) sheet->motion_css_keyframes++;
    else sheet->motion_css_rules++;
}

typedef struct {
    Budget *budget;
    unsigned char *data;
    size_t length;
    size_t capacity;
    size_t maximum_length;
    size_t operation_count;
    bool eligible;
    bool has_motion_keyframes;
    /* @container scopes are recorded as operations instead of
       disqualifying the IR (replay re-registers each query). */
    bool container_scopes;
} StyleParsedIrBuilder;

/* Stylesheet construction and mutation are confined to the browser thread.
   A process-wide sequence therefore gives stable-address sheets a cheap
   semantic identity without adding synchronization to the PSP hot path. */
static uint64_t stylesheet_generation_sequence;

/* Group-rule nesting at which a sliced parse can stop: the structure walk
   parses style rules only to depth 8 and never stops deeper than that. */
#define STYLE_CSS_RESUME_DEPTH 9u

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
    bool suspended;
    bool resuming;
    unsigned resume_levels;
    size_t resume_at[STYLE_CSS_RESUME_DEPTH];
    size_t resume_close[STYLE_CSS_RESUME_DEPTH];
} StyleCssParseContext;

/* Defined by queries_selectors.inc. Declaration retention is included first,
   so keep this local forward declaration beside the include boundary. */
static void selector_assign_fast_key(StyleRule *rule, const char *text,
                                     size_t length);

static void style_parsed_ir_builder_discard(StyleParsedIrBuilder *builder)
{
    builder->eligible = false;
    budget_free(builder->budget, builder->data);
    builder->data = NULL;
    builder->capacity = 0;
}

static void style_parsed_ir_builder_disqualify(StyleCssParseContext *context)
{
    if (context != NULL && context->parsed_ir != NULL) {
        style_parsed_ir_builder_discard(context->parsed_ir);
    }
}

static bool style_parsed_ir_builder_append(
    StyleCssParseContext *context, uint16_t kind, const char *selectors,
    size_t selector_length, const char *declarations,
    size_t declaration_length);

static bool style_parsed_ir_builder_record(
    StyleCssParseContext *context, const char *selectors,
    size_t selector_length, const char *declarations,
    size_t declaration_length)
{
    return style_parsed_ir_builder_append(
        context, STYLE_PARSED_IR_RULES, selectors, selector_length,
        declarations, declaration_length);
}

/* Records entering (`condition` non-NULL) or leaving an @container scope,
   or disqualifies the IR when the builder does not take container scopes. */
static void style_parsed_ir_builder_container(
    StyleCssParseContext *context, const char *condition,
    size_t condition_length)
{
    StyleParsedIrBuilder *builder = context == NULL ? NULL
        : context->parsed_ir;
    if (builder == NULL || !builder->eligible) return;
    if (!builder->container_scopes) {
        style_parsed_ir_builder_discard(builder);
        return;
    }
    static const char end_marker[] = "}";
    (void) style_parsed_ir_builder_append(
        context,
        condition != NULL ? STYLE_PARSED_IR_CONTAINER_BEGIN
                          : STYLE_PARSED_IR_CONTAINER_END,
        condition != NULL ? condition : end_marker,
        condition != NULL ? condition_length : 1u, "", 0);
}

static bool style_parsed_ir_builder_append(
    StyleCssParseContext *context, uint16_t kind, const char *selectors,
    size_t selector_length, const char *declarations,
    size_t declaration_length)
{
    StyleParsedIrBuilder *builder = context == NULL ? NULL
        : context->parsed_ir;
    if (builder == NULL || !builder->eligible) return true;
    if (selectors == NULL || declarations == NULL
        || selector_length == 0 || selector_length > UINT16_MAX
        || declaration_length > UINT32_MAX
        || sizeof(StyleParsedIrOperation) > SIZE_MAX - selector_length
        || sizeof(StyleParsedIrOperation) + selector_length
               > SIZE_MAX - declaration_length) {
        style_parsed_ir_builder_discard(builder);
        return true;
    }
    size_t added = sizeof(StyleParsedIrOperation) + selector_length
        + declaration_length;
    if (builder->length > builder->maximum_length
        || added > builder->maximum_length - builder->length) {
        style_parsed_ir_builder_discard(builder);
        return true;
    }
    size_t required = builder->length + added;
    if (required > builder->capacity) {
        size_t capacity = builder->capacity == 0 ? 4096u
            : builder->capacity;
        if (capacity > builder->maximum_length) {
            capacity = builder->maximum_length;
        }
        while (capacity < required) {
            size_t next = capacity > builder->maximum_length / 2u
                ? builder->maximum_length : capacity * 2u;
            if (next <= capacity) {
                style_parsed_ir_builder_discard(builder);
                return true;
            }
            capacity = next;
        }
        unsigned char *grown = budget_realloc(
            builder->budget, builder->data, capacity);
        if (grown == NULL) {
            style_parsed_ir_builder_discard(builder);
            return true;
        }
        builder->data = grown;
        builder->capacity = capacity;
    }
    StyleParsedIrOperation operation = {
        .declaration_length = (uint32_t) declaration_length,
        .selector_length = (uint16_t) selector_length,
        .kind = kind
    };
    memcpy(builder->data + builder->length, &operation, sizeof(operation));
    builder->length += sizeof(operation);
    memcpy(builder->data + builder->length, selectors, selector_length);
    builder->length += selector_length;
    memcpy(builder->data + builder->length, declarations,
           declaration_length);
    builder->length += declaration_length;
    builder->operation_count++;
    return true;
}

/* The Stylesheet.diagnostic_* counters measure what the cascade dropped or
   rejected, for the host lab and test reports. They compile out with the
   trace switches (shipping PSP builds). The fields stay, since public
   struct layouts must not depend on that private define. */
#ifndef TILEFINCH_NO_TRACE
static void diagnostic_saturating_add(uint64_t *value, size_t increment)
{
    if (value == NULL || *value == UINT64_MAX || increment == 0) return;
    uint64_t add = (uint64_t) increment;
    *value = add > UINT64_MAX - *value ? UINT64_MAX : *value + add;
}
#define STYLE_DIAGNOSTIC_COUNT(sheet, field) \
    diagnostic_saturating_add(&(sheet)->field, 1)
#else
#define STYLE_DIAGNOSTIC_COUNT(sheet, field) ((void) 0)
#endif

#include "style_sheet/declarations.inc"
#include "style_sheet/transitions.inc"
#include "style_sheet/queries_selectors.inc"
#include "style_sheet/parser.inc"

static int compare_rules(const void *left, const void *right)
{
    const StyleRule *a = left;
    const StyleRule *b = right;
    if (a->origin != b->origin) return a->origin < b->origin ? -1 : 1;
    if (a->important != b->important) return a->important ? 1 : -1;
    if (a->layer != b->layer) {
        if (!a->important) {
            if (a->layer == UINT16_MAX) return 1;
            if (b->layer == UINT16_MAX) return -1;
            return (a->layer >> 8) < (b->layer >> 8) ? -1 : 1;
        }
        if (a->layer == UINT16_MAX) return -1;
        if (b->layer == UINT16_MAX) return 1;
        return (a->layer >> 8) > (b->layer >> 8) ? -1 : 1;
    }
    if (a->specificity != b->specificity) return a->specificity < b->specificity ? -1 : 1;
    if (a->order != b->order) return a->order < b->order ? -1 : 1;
    return 0;
}

/* Frees Stylesheet.shadow_carriers once neither index numbers groups by
   it: a rebuilt table could rank the carriers differently. */
static void stylesheet_release_shadow_carriers(Stylesheet *sheet)
{
    if (sheet->rule_index_groups != NULL || sheet->custom_rule_index_ready)
        return;
    budget_free(sheet->budget, (void *) sheet->shadow_carriers);
    sheet->shadow_carriers = NULL;
    sheet->shadow_carrier_count = 0;
    sheet->shadow_carrier_bytes = 0;
}

void stylesheet_drop_rule_index(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    budget_free(sheet->budget, sheet->rule_index_groups);
    sheet->rule_index_groups = NULL;
    budget_free(sheet->budget, sheet->rule_index_buckets);
    budget_free(sheet->budget, sheet->rule_index_slots);
    budget_free(sheet->budget, sheet->rule_index_entries);
    budget_free(sheet->budget, sheet->rule_filters);
    budget_free(sheet->budget, sheet->rule_relational_tokens);
    budget_free(sheet->budget, sheet->rule_ancestor_tokens);
    sheet->rule_index_buckets = NULL;
    sheet->rule_index_slots = NULL;
    sheet->rule_index_payload_count = 0;
    sheet->rule_index_payload_capacity = 0;
    sheet->rule_index_key_limit = 0;
    sheet->rule_index_entries = NULL;
    sheet->rule_filters = NULL;
    sheet->rule_relational_tokens = NULL;
    sheet->rule_relational_token_count = 0;
    sheet->rule_relational_token_capacity = 0;
    sheet->rule_ancestor_tokens = NULL;
    sheet->rule_index_bucket_count = 0;
    sheet->rule_index_universal_count = 0;
    sheet->rule_index_derived_keys = 0;
    sheet->rule_index_bytes = 0;
    sheet->rule_index_ready = false;
    sheet->rule_index_attempted = false;
    sheet->rule_ancestor_filter_active = false;
    sheet->rule_subject_attribute_filter_active = false;
    sheet->rule_index_scoped_split = false;
    sheet->rule_index_has_attributes = false;
    stylesheet_release_shadow_carriers(sheet);
}

static StyleTokenBloom style_selector_compound_bloom(
    const char *text, size_t length)
{
    if (text == NULL || length == 0) return style_token_bloom_empty();
    size_t at = 0;
    StyleTokenBloom bloom = style_token_bloom_empty();
    while (at < length && isspace((unsigned char) text[at])) at++;
    if (at < length && name_character(text[at])) {
        size_t end = skip_selector_identifier(text, length, at);
        if (end != at && memchr(text + at, '\\', end - at) == NULL) {
            style_token_bloom_merge(
                &bloom, style_compound_token_bloom(
                    STYLE_SELECTOR_TAG, text + at, end - at));
        }
        at = end;
    } else if (at < length && text[at] == '*') {
        at++;
    }
    unsigned square = 0;
    unsigned round = 0;
    char quote = 0;
    for (; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\' && at + 1u < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (square != 0 && (value == '\'' || value == '"')) {
            quote = value;
        } else if (value == '[') {
            square++;
        } else if (value == ']' && square != 0) {
            square--;
        } else if (square == 0 && value == '(') {
            round++;
        } else if (square == 0 && value == ')' && round != 0) {
            round--;
        } else if (square == 0 && round == 0
                   && (value == '.' || value == '#')) {
            StyleSelectorOpcode opcode = value == '.'
                ? STYLE_SELECTOR_CLASS : STYLE_SELECTOR_ID;
            size_t begin = at + 1u;
            size_t end = skip_selector_identifier(text, length, begin);
            if (end != begin) {
                if (memchr(text + begin, '\\', end - begin) == NULL) {
                    style_token_bloom_merge(
                        &bloom, style_compound_token_bloom(
                            opcode, text + begin, end - begin));
                } else {
                    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
                    size_t decoded_length = 0;
                    const char *decoded = style_selector_identifier_span(
                        text + begin, end - begin, scratch, sizeof(scratch),
                        &decoded_length);
                    if (decoded != NULL && decoded_length != 0) {
                        style_token_bloom_merge(
                            &bloom, style_compound_token_bloom(
                                opcode, decoded, decoded_length));
                    }
                }
                at = end - 1u;
            }
        }
    }
    return bloom;
}

static void style_selector_compound_ancestor_tokens(
    const char *text, size_t length,
    StyleAncestorFilter *primary, StyleAncestorFilter *tag_fallback)
{
    if (text == NULL || length == 0) return;
    size_t at = 0;
    if (text[at] != '.' && text[at] != '#' && text[at] != '['
        && text[at] != ':' && text[at] != '*') {
        size_t end = skip_selector_identifier(text, length, at);
        if (end != at && memchr(text + at, '\\', end - at) == NULL) {
            style_ancestor_filter_add_token(
                tag_fallback, STYLE_SELECTOR_TAG, text + at, end - at);
        }
        at = end;
    } else if (at < length && text[at] == '*') {
        at++;
    }
    unsigned square = 0, round = 0;
    char quote = 0;
    for (; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\' && at + 1u < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (square != 0 && (value == '\'' || value == '"')) {
            quote = value;
        } else if (value == '[') {
            square++;
        } else if (value == ']' && square != 0) {
            square--;
        } else if (square == 0 && value == '(') {
            round++;
        } else if (square == 0 && value == ')' && round != 0) {
            round--;
        } else if (square == 0 && round == 0
                   && (value == '.' || value == '#')) {
            StyleSelectorOpcode opcode = value == '.'
                ? STYLE_SELECTOR_CLASS : STYLE_SELECTOR_ID;
            size_t begin = at + 1u;
            size_t end = skip_selector_identifier(text, length, begin);
            if (end != begin) {
                if (memchr(text + begin, '\\', end - begin) == NULL) {
                    style_ancestor_filter_add_token(
                        primary, opcode, text + begin, end - begin);
                } else {
                    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
                    size_t decoded_length = 0;
                    const char *decoded = style_selector_identifier_span(
                        text + begin, end - begin, scratch, sizeof(scratch),
                        &decoded_length);
                    if (decoded != NULL && decoded_length != 0) {
                        style_ancestor_filter_add_token(
                            primary, opcode, decoded, decoded_length);
                    }
                }
                at = end - 1u;
            }
        }
    }
}

static StyleTokenBloom style_rule_compound_bloom(
    const Stylesheet *sheet, size_t rule_index)
{
    if (sheet == NULL || rule_index >= sheet->count) {
        return style_token_bloom_empty();
    }
    const StyleRule *rule = &sheet->rules[rule_index];
    size_t offset = style_rule_rightmost_compound(rule);
    if (rule->selector == NULL
        || offset >= rule->selector_length) {
        return style_token_bloom_empty();
    }
    return style_selector_compound_bloom(
        rule->selector + offset, rule->selector_length - offset);
}

static StyleAncestorFilter style_rule_ancestor_filter(
    const Stylesheet *sheet, size_t rule_index)
{
    if (sheet == NULL || !sheet->selector_program_ready
        || sheet->selector_program_offsets == NULL
        || rule_index >= sheet->count) return style_ancestor_filter_empty();
    uint16_t instruction = sheet->selector_program_offsets[rule_index];
    if (instruction == UINT16_MAX
        || instruction >= sheet->selector_program_instruction_count) {
        return style_ancestor_filter_empty();
    }
    const StyleRule *rule = &sheet->rules[rule_index];
    StyleAncestorFilter primary = style_ancestor_filter_empty();
    StyleAncestorFilter tag_fallback = style_ancestor_filter_empty();
    bool in_ancestor = false;
    while (instruction < sheet->selector_program_instruction_count) {
        const StyleSelectorInstruction *op =
            &sheet->selector_program[instruction++];
        switch (style_instruction_opcode(op)) {
        case STYLE_SELECTOR_PARENT:
        case STYLE_SELECTOR_ANCESTOR:
            in_ancestor = true;
            break;
        case STYLE_SELECTOR_ADJACENT:
        case STYLE_SELECTOR_GENERAL_SIBLING:
            in_ancestor = false;
            break;
        case STYLE_SELECTOR_TAG_ID:
            if (in_ancestor) {
                size_t length = 0;
                const char *name = (const char *) lxb_tag_name_by_id(
                    op->text_offset, &length);
                if (name == NULL) return style_ancestor_filter_empty();
                style_ancestor_filter_add_token(
                    &tag_fallback, STYLE_SELECTOR_TAG, name, length);
            }
            break;
        case STYLE_SELECTOR_TAG:
        case STYLE_SELECTOR_CLASS:
        case STYLE_SELECTOR_ID:
            if (!in_ancestor) break;
            if (op->text_offset > rule->selector_length
                || op->text_length
                    > rule->selector_length - op->text_offset) {
                return style_ancestor_filter_empty();
            }
            style_ancestor_filter_add_token(
                op->opcode == STYLE_SELECTOR_TAG ? &tag_fallback : &primary,
                (StyleSelectorOpcode) op->opcode,
                rule->selector + op->text_offset, op->text_length);
            break;
        case STYLE_SELECTOR_COMPOUND:
            if (!in_ancestor) break;
            if (op->text_offset > rule->selector_length
                || style_instruction_length(op)
                    > rule->selector_length - op->text_offset) {
                return style_ancestor_filter_empty();
            }
            style_selector_compound_ancestor_tokens(
                rule->selector + op->text_offset, style_instruction_length(op),
                &primary, &tag_fallback);
            break;
        case STYLE_SELECTOR_ATTRIBUTE_PRESENT:
        case STYLE_SELECTOR_ATTRIBUTE_NAME:
        case STYLE_SELECTOR_ATTRIBUTE_EXACT:
        case STYLE_SELECTOR_ATTRIBUTE_WORD:
        case STYLE_SELECTOR_ATTRIBUTE_PREFIX:
        case STYLE_SELECTOR_ATTRIBUTE_SUFFIX:
        case STYLE_SELECTOR_ATTRIBUTE_SUBSTRING:
        case STYLE_SELECTOR_ATTRIBUTE_DASH:
        case STYLE_SELECTOR_PSEUDO:
        case STYLE_SELECTOR_CLASS_TOKEN_PREFIX:
            break;
        case STYLE_SELECTOR_END:
            style_ancestor_filter_merge(&primary, tag_fallback);
            return primary;
        default:
            return style_ancestor_filter_empty();
        }
    }
    return style_ancestor_filter_empty();
}

/* The rule's rightmost compound, trimmed, when its prepared offset is the
   split the compiled program makes of the same text (both use
   style_selector_last_combinator, the string matcher on the trimmed
   selector the offset is relative to); false otherwise. */
static bool style_rule_matcher_compound(const StyleRule *rule,
                                        const char **text, size_t *length)
{
    if (rule == NULL || rule->selector == NULL) return false;
    size_t start = style_rule_rightmost_compound(rule);
    if (start >= rule->selector_length) return false;
    const char *whole = rule->selector;
    size_t whole_length = rule->selector_length;
    trim(&whole, &whole_length);
    if (whole != rule->selector
        || style_selector_rightmost_compound_start(whole, whole_length)
            != start) return false;
    *text = rule->selector + start;
    *length = rule->selector_length - start;
    trim(text, length);
    return *length != 0;
}

/* Required ancestor tokens as they are found: the packed 512-bit Bloom bits
   of all of them, and the first one's exact hash. */
typedef struct {
    StyleAncestorFilter bloom;
    uint32_t first_hash;
    bool found;
} StyleRequiredTokens;

static void style_required_token_add(StyleRequiredTokens *tokens,
                                     StyleSelectorOpcode opcode,
                                     const char *text, size_t length)
{
    uint32_t hash = style_token_hash(opcode, text, length);
    style_ancestor_filter_add_hash(&tokens->bloom, hash);
    if (!tokens->found) {
        tokens->first_hash = hash;
        tokens->found = true;
    }
}

/* Adds the decoded `.class` / `#id` tokens that open `compound` (skipping an
   optional leading tag name or `*`). */
static void style_compound_leading_tokens(const char *compound,
                                          size_t length,
                                          StyleRequiredTokens *tokens)
{
    size_t at = 0;
    if (at < length && compound[at] == '*') {
        at++;
    } else if (at < length && (name_character(compound[at])
                               || compound[at] == '\\')) {
        at = skip_selector_identifier(compound, length, at);
    }
    for (; at < length
         && (compound[at] == '.' || compound[at] == '#');) {
        bool id = compound[at++] == '#';
        size_t end = skip_selector_identifier(compound, length, at);
        if (end == at) return;
        char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
        size_t decoded_length = 0;
        const char *decoded = style_selector_identifier_span(
            compound + at, end - at, scratch, sizeof(scratch),
            &decoded_length);
        if (decoded != NULL && decoded_length != 0) {
            style_required_token_add(
                tokens, id ? STYLE_SELECTOR_ID : STYLE_SELECTOR_CLASS,
                decoded, decoded_length);
        }
        at = end;
    }
}

/* Tokens a rule requires of some ancestor of its subject through a
   top-level :is()/:where() of its rightmost compound: for a one-option
   argument whose last combinator is a descendant or child one, the leading
   tokens of the compound left of that combinator. Tailwind's `**:` and `*:`
   variants compile to `:is(.\*\*\:mb-4 *)` and `:is(.\*\:p-2 > *)`, rules
   with no subject key that walked every element's whole ancestor chain
   (about 30 such rules and 1.4 M ancestor visits on xe.com). These tokens
   join the rule's ancestor Bloom, and for a universal-range rule the first
   becomes its exact ancestor token (StyleRuleFilter.ancestor_token), which
   rejects it for every element no ancestor of which carries the class.
   The compound is tokenized exactly as compound_matches_depth does, options
   are split by style_selector_list_option_end and the combinator by
   style_selector_last_combinator, as the functional matcher does. */
static void style_rule_functional_ancestor_tokens(
    const StyleRule *rule, StyleRequiredTokens *tokens)
{
    const char *text = NULL;
    size_t length = 0;
    if (!style_rule_matcher_compound(rule, &text, &length)) return;
    size_t at = 0;
    if (text[at] == '*') at++;
    else if (name_character(text[at]) || text[at] == '\\')
        at = skip_selector_identifier(text, length, at);
    while (at < length) {
        char value = text[at];
        if (value == '.' || value == '#') {
            size_t end = skip_selector_identifier(text, length, at + 1);
            if (end == at + 1) return;
            at = end;
        } else if (value == '[') {
            size_t end = at + 1;
            char quote = 0;
            while (end < length) {
                if (quote != 0) { if (text[end] == quote) quote = 0; }
                else if (text[end] == '\'' || text[end] == '"')
                    quote = text[end];
                else if (text[end] == ']') break;
                end++;
            }
            if (end == length) return;
            at = end + 1;
        } else if (value == ':') {
            if (at + 1 < length && text[at + 1] == ':') return;
            size_t name = ++at;
            while (at < length && name_character(text[at])) at++;
            StylePseudoKind kind = style_pseudo_kind(text + name, at - name);
            if (at >= length || text[at] != '(') continue;
            int depth = 1;
            size_t close = ++at;
            while (close < length && depth != 0) {
                if (text[close] == '(') depth++;
                else if (text[close] == ')') depth--;
                if (depth != 0) close++;
            }
            if (depth != 0) return;
            const char *option = text + at;
            size_t option_length = close - at;
            trim(&option, &option_length);
            at = close + 1;
            if (kind != STYLE_PSEUDO_IS || option_length == 0
                || style_selector_list_option_end(
                       option, option_length, 0) != option_length) continue;
            size_t split = 0;
            char combinator = 0;
            if (!style_selector_last_combinator(
                    option, option_length, &split, &combinator)
                || (combinator != ' ' && combinator != '>')) continue;
            size_t prefix_length = split;
            while (prefix_length != 0
                   && isspace((unsigned char) option[prefix_length - 1]))
                prefix_length--;
            if (prefix_length == 0) continue;
            size_t ancestor = style_selector_rightmost_compound_start(
                option, prefix_length);
            const char *compound = option + ancestor;
            size_t compound_length = prefix_length - ancestor;
            trim(&compound, &compound_length);
            style_compound_leading_tokens(compound, compound_length, tokens);
        } else if (isspace((unsigned char) value)) {
            at++;
        } else {
            return;
        }
    }
}

/* The same for the compiled program's ancestor compounds: a whole-text
   compound reached through a parent or ancestor step (not past a sibling
   step) is matched by compound_matches_depth against an ancestor of the
   subject, so its leading tokens are required of one. The Bloom above
   skips escaped tokens; these are decoded. */
static void style_rule_program_ancestor_tokens(
    const Stylesheet *sheet, size_t rule_index, StyleRequiredTokens *tokens)
{
    if (sheet == NULL || !sheet->selector_program_ready
        || sheet->selector_program_offsets == NULL
        || rule_index >= sheet->count) return;
    uint16_t instruction = sheet->selector_program_offsets[rule_index];
    if (instruction == UINT16_MAX
        || instruction >= sheet->selector_program_instruction_count) return;
    const StyleRule *rule = &sheet->rules[rule_index];
    bool in_ancestor = false;
    while (instruction < sheet->selector_program_instruction_count) {
        const StyleSelectorInstruction *op =
            &sheet->selector_program[instruction++];
        StyleSelectorOpcode opcode = style_instruction_opcode(op);
        switch (opcode) {
        case STYLE_SELECTOR_PARENT:
        case STYLE_SELECTOR_ANCESTOR:
            in_ancestor = true;
            break;
        case STYLE_SELECTOR_ADJACENT:
        case STYLE_SELECTOR_GENERAL_SIBLING:
            in_ancestor = false;
            break;
        case STYLE_SELECTOR_CLASS:
        case STYLE_SELECTOR_ID:
        case STYLE_SELECTOR_COMPOUND:
            if (!in_ancestor) break;
            if (op->text_offset > rule->selector_length
                || style_instruction_length(op)
                    > rule->selector_length - op->text_offset) return;
            if (opcode == STYLE_SELECTOR_COMPOUND) {
                const char *compound = rule->selector + op->text_offset;
                size_t compound_length = style_instruction_length(op);
                trim(&compound, &compound_length);
                style_compound_leading_tokens(
                    compound, compound_length, tokens);
            } else {
                style_required_token_add(
                    tokens, (StyleSelectorOpcode) op->opcode,
                    rule->selector + op->text_offset, op->text_length);
            }
            break;
        case STYLE_SELECTOR_END:
            return;
        default:
            break;
        }
    }
}

static const char *style_rule_index_derived_key(
    const StyleRule *rule, char *scratch, size_t capacity,
    SelectorType *type, size_t *key_length);

/* The one-based slot of `hash` in the sheet's exact ancestor-token table,
   added when there is room; 0 when the table is full or cannot be made. */
static uint8_t stylesheet_ancestor_token_slot(Stylesheet *sheet,
                                              uint32_t hash)
{
    static uint32_t next_stamp;
    if (sheet->rule_ancestor_tokens == NULL) {
        sheet->rule_ancestor_tokens = budget_calloc(
            sheet->budget, 1, sizeof(*sheet->rule_ancestor_tokens));
        if (sheet->rule_ancestor_tokens == NULL) return 0;
        if (++next_stamp == 0) next_stamp = 1;
        sheet->rule_ancestor_tokens->stamp = next_stamp;
    }
    struct StyleRuleAncestorTokens *table = sheet->rule_ancestor_tokens;
    unsigned found = style_rule_ancestor_token_find(table, hash);
    if (found != 0) return (uint8_t) found;
    if (table->count >= STYLE_RULE_ANCESTOR_TOKEN_LIMIT) return 0;
    size_t slot = hash & (STYLE_RULE_ANCESTOR_TOKEN_SLOTS - 1u);
    while (table->slots[slot] != 0)
        slot = (slot + 1u) & (STYLE_RULE_ANCESTOR_TOKEN_SLOTS - 1u);
    table->hashes[table->count++] = hash;
    table->slots[slot] = table->count;
    return table->count;
}

static bool selector_text_has_ci(const char *text, size_t length,
                                 const char *needle)
{
    size_t needle_length = strlen(needle);
    if (needle_length == 0 || length < needle_length) return false;
    for (size_t at = 0; at + needle_length <= length; at++) {
        size_t i = 0;
        while (i < needle_length
               && tolower((unsigned char) text[at + i]) == needle[i]) i++;
        if (i == needle_length) return true;
    }
    return false;
}

/* '.' for a [class] test, '#' for an [id] test, '\\' for an escaped name
   (the matcher may decode it to either: callers treat it as reading every
   identity), otherwise 0. */
static char attribute_selector_targets_identity(const char *text,
                                                size_t length)
{
    size_t at = 0;
    while (at < length && isspace((unsigned char) text[at])) at++;
    size_t begin = at;
    while (at < length && (isalnum((unsigned char) text[at])
                           || text[at] == '-' || text[at] == '_')) at++;
    if (at < length && text[at] == '\\') return '\\';
    size_t name_length = at - begin;
    if (name_length == 5 && strncasecmp(text + begin, "class", 5) == 0)
        return '.';
    return name_length == 2 && strncasecmp(text + begin, "id", 2) == 0
           ? '#' : 0;
}

uint32_t stylesheet_identity_token_hash(bool id, const char *text,
                                        size_t length)
{
    const char *kind = id ? "#" : ".";
    return style_fnv1a(style_fnv1a(STYLE_FNV1A_SEED, kind, 1, false),
                       text, length, false);
}

static void relational_tokens_add(StyleRuleFilter *filter, uint32_t *tokens,
                                  uint32_t hash)
{
    for (size_t i = 0; i < filter->relational_count; i++) {
        if (tokens[i] == hash) return;
    }
    if (filter->relational_count == STYLE_RELATIONAL_TOKEN_LIMIT) {
        filter->relational_opaque = true;
        return;
    }
    tokens[filter->relational_count++] = hash;
}

static void style_rule_relational_filter(const StyleRule *rule,
                                         StyleRuleFilter *filter,
                                         uint32_t *tokens)
{
    filter->relational_count = 0;
    filter->relational_opaque = true;
    if (rule == NULL || rule->selector == NULL) return;
    const char *text = rule->selector;
    size_t length = rule->selector_length;
    size_t split = style_rule_rightmost_compound(rule);
    if (split > length) return;
    /* :has() makes an element's match depend on its descendants, `of S`
       nth forms on its siblings' classes, and escaped identifiers cannot be
       hashed like the live class list. */
    if (selector_text_has_ci(text, length, ":has(")
        || memchr(text, '\\', length) != NULL
        || (selector_text_has_ci(text, length, ":nth-")
            && selector_text_has_ci(text, length, " of "))) return;
    filter->relational_opaque = false;
    unsigned square = 0;
    unsigned parentheses = 0;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == quote) quote = 0;
            continue;
        }
        if (square != 0) {
            if (value == '"' || value == '\'') quote = value;
            else if (value == ']') square--;
            continue;
        }
        if (value == '[') {
            square++;
            if ((at < split || parentheses != 0)
                && attribute_selector_targets_identity(
                    text + at + 1u, length - at - 1u)) {
                filter->relational_opaque = true;
            }
            continue;
        }
        if (value == '(') { parentheses++; continue; }
        if (value == ')') {
            if (parentheses != 0) parentheses--;
            continue;
        }
        /* A rightmost :is()/:where()/:not() can itself contain an ancestor
           or sibling selector. Its tokens are not local to this element. */
        if ((value == '.' || value == '#')
            && (at < split || parentheses != 0)) {
            size_t begin = at + 1u;
            size_t end = skip_selector_identifier(text, length, begin);
            if (end != begin) {
                relational_tokens_add(filter, tokens, stylesheet_identity_token_hash(
                    value == '#', text + begin, end - begin));
                at = end - 1u;
            }
        }
    }
}

size_t stylesheet_rules_affected_by_tokens(
    const Stylesheet *sheet, const uint32_t *hashes, size_t hash_count,
    uint32_t *out, size_t capacity)
{
    if (sheet == NULL || sheet->rule_filters == NULL || hashes == NULL
        || out == NULL) return SIZE_MAX;
    size_t count = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRuleFilter *filter = &sheet->rule_filters[i];
        bool affected = filter->relational_opaque;
        for (size_t r = 0; !affected && r < filter->relational_count; r++) {
            for (size_t h = 0; !affected && h < hash_count; h++) {
                affected = sheet->rule_relational_tokens[
                    filter->relational_offset + r] == hashes[h];
            }
        }
        if (!affected) continue;
        if (count == capacity || i > UINT32_MAX) return SIZE_MAX;
        out[count++] = (uint32_t) i;
    }
    return count;
}

/* Decodes a CSS identifier with escapes into `out`; false when it does
   not fit or is malformed. */
static bool identity_identifier_decode(const char *text, size_t length,
                                       char *out, size_t capacity,
                                       size_t *used)
{
    size_t written = 0;
    for (size_t at = 0; at < length;) {
        unsigned char value = (unsigned char) text[at++];
        uint32_t codepoint = value;
        if (value == '\\') {
            if (at >= length) return false;
            if (isxdigit((unsigned char) text[at])) {
                codepoint = 0;
                for (size_t digits = 0; digits < 6 && at < length
                     && isxdigit((unsigned char) text[at]); digits++, at++) {
                    unsigned char digit = (unsigned char) text[at];
                    codepoint = codepoint * 16u + (isdigit(digit)
                        ? (uint32_t) (digit - '0')
                        : (uint32_t) (tolower(digit) - 'a' + 10));
                }
                if (at < length && isspace((unsigned char) text[at])) at++;
                if (codepoint == 0 || codepoint > 0x10ffffu) return false;
            } else {
                codepoint = (unsigned char) text[at++];
            }
        }
        unsigned char bytes[4];
        size_t count = 1;
        if (codepoint <= 0x7fu || value != '\\') {
            bytes[0] = (unsigned char) codepoint;
        } else if (codepoint <= 0x7ffu) {
            bytes[0] = (unsigned char) (0xc0u | (codepoint >> 6));
            bytes[1] = (unsigned char) (0x80u | (codepoint & 63u));
            count = 2;
        } else if (codepoint <= 0xffffu) {
            bytes[0] = (unsigned char) (0xe0u | (codepoint >> 12));
            bytes[1] = (unsigned char) (0x80u | ((codepoint >> 6) & 63u));
            bytes[2] = (unsigned char) (0x80u | (codepoint & 63u));
            count = 3;
        } else {
            bytes[0] = (unsigned char) (0xf0u | (codepoint >> 18));
            bytes[1] = (unsigned char) (0x80u | ((codepoint >> 12) & 63u));
            bytes[2] = (unsigned char) (0x80u | ((codepoint >> 6) & 63u));
            bytes[3] = (unsigned char) (0x80u | (codepoint & 63u));
            count = 4;
        }
        if (count > capacity - written) return false;
        memcpy(out + written, bytes, count);
        written += count;
    }
    *used = written;
    return true;
}

static bool selector_attribute_name_byte(unsigned char value);

uint32_t stylesheet_identity_attribute_hash(const char *name, size_t length)
{
    return style_fnv1a(style_fnv1a(STYLE_FNV1A_SEED, "[", 1, false),
                       name, length, true);
}

/* Whether the compound holding `at` (a token, or a pseudo-class's '(') is
   the last of its complex selector: no combinator follows before the item
   ends (a ',' or the enclosing ')' at this level, or the text's end). */
static bool identity_compound_is_last(const char *text, size_t length,
                                      size_t at)
{
    unsigned nested = 0;
    char quote = 0;
    for (; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\' && at + 1 < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (value == '"' || value == '\'') {
            quote = value;
        } else if (value == '\\') {
            at++;
        } else if (value == '(' || value == '[') {
            nested++;
        } else if (value == ')' || value == ']') {
            if (nested == 0) return true;
            nested--;
        } else if (nested != 0) {
            continue;
        } else if (value == ',') {
            return true;
        } else if (value == '>' || value == '+' || value == '~') {
            return false;
        } else if (isspace((unsigned char) value)) {
            while (at < length && isspace((unsigned char) text[at])) at++;
            return at >= length || text[at] == ',' || text[at] == ')';
        }
    }
    return true;
}

/* Whether the '(' at `paren` opens :is(), :where(), :not() or an older
   spelling of :is(): an argument matched against the element itself. */
static bool identity_logical_pseudo_at(const char *text, size_t paren)
{
    size_t begin = paren;
    while (begin > 0 && (isalnum((unsigned char) text[begin - 1])
                         || text[begin - 1] == '-')) begin--;
    if (begin == 0 || text[begin - 1] != ':'
        || (begin >= 2 && text[begin - 2] == ':')) return false;
    static const char *const names[] = {
        "is", "where", "not", "matches", "any", "-webkit-any", "-moz-any"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        size_t n = strlen(names[i]);
        if (paren - begin == n && strncasecmp(text + begin, names[i], n) == 0)
            return true;
    }
    return false;
}

/* For `[class~=name]` or `[id=name]` (no flag, no escape), given the text
   after its '[', the one token it tests, as `.name` or `#name` would: true
   and *hash set. Other [class]/[id] tests read every token of their kind. */
static bool identity_attribute_exact_token(const char *text, size_t length,
                                           char kind, uint32_t *hash)
{
    size_t at = 0;
    while (at < length && isspace((unsigned char) text[at])) at++;
    at += kind == '#' ? 2u : 5u;
    while (at < length && isspace((unsigned char) text[at])) at++;
    if (kind == '.') {
        if (at + 1 >= length || text[at] != '~' || text[at + 1] != '=')
            return false;
        at += 2;
    } else {
        if (at >= length || text[at] != '=') return false;
        at++;
    }
    while (at < length && isspace((unsigned char) text[at])) at++;
    char quote = at < length && (text[at] == '"' || text[at] == '\'')
        ? text[at] : 0;
    if (quote != 0) at++;
    size_t begin = at;
    while (at < length && text[at] != quote && text[at] != ']'
           && !isspace((unsigned char) text[at])) {
        if (text[at] == '\\' || text[at] == '"' || text[at] == '\''
            || text[at] == '[') return false;
        at++;
    }
    size_t end = at;
    if (quote != 0) {
        if (at >= length || text[at] != quote) return false;
        at++;
    }
    while (at < length && isspace((unsigned char) text[at])) at++;
    if (end == begin || at >= length || text[at] != ']') return false;
    *hash = stylesheet_identity_token_hash(kind == '#', text + begin,
                                           end - begin);
    return true;
}

/* ---- Partial [class]/[id] tests ------------------------------------

   A [class*=x] or [id^=x] test off a rule's subject used to read every
   identity of its kind (the empty-name token every change carries). Each
   such test now has a token of its own, hashed from its form and value; a
   change carries it only when the test's answer differs between the old
   and the new value (stylesheet_attribute_change_tokens). Past the row or
   value bounds the sheet keeps the empty-name token for all of them, and
   stays that way for its lifetime: a change journaled then carries only
   that token, and a later generation with fewer rules (a removed adopted
   sheet) must not register a test under a token the change never carried.
   A change and the identity tables so never disagree about which token
   names a test. */
#define STYLE_IDENTITY_TEST_ROW_LIMIT 256u
#define STYLE_IDENTITY_TEST_POOL_LIMIT 8192u
#define STYLE_IDENTITY_TEST_ID 0x80u

typedef struct {
    uint32_t token;
    uint16_t offset;
    uint8_t length;
    uint8_t form;  /* STYLE_ATTRIBUTE_TEST_*, | STYLE_IDENTITY_TEST_ID */
} StyleIdentityTestRow;

struct StyleIdentityTests {
    uint64_t generation;
    size_t rules, custom_rules;
    bool complete;
    bool marker_checked, marker_unused;
    uint32_t marker;
    uint16_t count, capacity, pool_used, pool_capacity;
    StyleIdentityTestRow *rows;
    char *pool;
};

static uint32_t identity_test_hash(unsigned form, const char *value,
                                   size_t length)
{
    unsigned char key = (unsigned char) form;
    return style_fnv1a(style_fnv1a(STYLE_FNV1A_SEED ^ UINT32_C(0x5bd1e995),
                                   &key, 1, false), value, length, false);
}

/* The closing bracket of the test opening at text[at], as the matcher
   finds it; `length` when there is none. */
static size_t identity_test_close(const char *text, size_t length, size_t at)
{
    char quote = 0;
    for (size_t end = at + 1u; end < length; end++) {
        if (quote != 0) { if (text[end] == quote) quote = 0; }
        else if (text[end] == '\'' || text[end] == '"') quote = text[end];
        else if (text[end] == ']') return end;
    }
    return length;
}

/* The token of the identity test opening at text[at] (kind '.' or '#'),
   false when the matcher rejects it. */
static bool identity_test_token(const char *text, size_t length, size_t at,
                                char kind, unsigned *form, char *value,
                                size_t *value_length, uint32_t *token)
{
    size_t close = identity_test_close(text, length, at);
    if (close == length
        || !style_attribute_identity_test_parse(
               text + at + 1u, close - at - 1u, form, value, value_length))
        return false;
    if (kind == '#') *form |= STYLE_IDENTITY_TEST_ID;
    *token = identity_test_hash(*form, value, *value_length);
    return true;
}

/* Whether the table lists the test (form, value): a test the table missed
   keeps the empty-name token, so a token no change carries is never
   registered. */
static bool identity_tests_hold(const StyleIdentityTests *tests,
                                unsigned form, const char *value,
                                size_t length)
{
    for (size_t i = 0; i < tests->count; i++) {
        const StyleIdentityTestRow *row = &tests->rows[i];
        if (row->form == form && row->length == length
            && (length == 0
                || memcmp(tests->pool + row->offset, value, length) == 0))
            return true;
    }
    return false;
}

static void stylesheet_identity_tests_free(Stylesheet *sheet)
{
    StyleIdentityTests *tests = sheet->identity_tests;
    if (tests == NULL) return;
    budget_free(sheet->budget, tests->rows);
    budget_free(sheet->budget, tests->pool);
    budget_free(sheet->budget, tests);
    sheet->identity_tests = NULL;
}

/* Adds every identity test of one selector; false when an allocation was
   refused. Past the bounds the table is marked incomplete. */
static bool identity_tests_add_selector(Stylesheet *sheet,
                                        StyleIdentityTests *tests,
                                        const char *text, size_t length)
{
    char quote = 0;
    for (size_t at = 0; tests->complete && text != NULL && at < length;
         at++) {
        char c = text[at];
        if (quote != 0) {
            if (c == '\\' && at + 1 < length) at++;
            else if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') { quote = c; continue; }
        if (c == '\\') { at++; continue; }
        if (c != '[') continue;
        char kind = attribute_selector_targets_identity(text + at + 1u,
                                                        length - at - 1u);
        unsigned form = 0;
        char value[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
        size_t value_length = 0;
        uint32_t token = 0;
        if (kind == 0 || kind == '\\'
            || !identity_test_token(text, length, at, kind, &form, value,
                                    &value_length, &token))
            continue;
        if (identity_tests_hold(tests, form, value, value_length)) continue;
        if (tests->count == STYLE_IDENTITY_TEST_ROW_LIMIT
            || value_length > UINT8_MAX
            || value_length > STYLE_IDENTITY_TEST_POOL_LIMIT
                              - tests->pool_used) {
            tests->complete = false;
            return true;
        }
        if (tests->count == tests->capacity) {
            uint16_t grown = tests->capacity == 0 ? 16u
                : (uint16_t) (tests->capacity * 2u);
            StyleIdentityTestRow *rows = budget_realloc(
                sheet->budget, tests->rows, grown * sizeof(*rows));
            if (rows == NULL) return false;
            tests->rows = rows;
            tests->capacity = grown;
        }
        if (value_length > (size_t) (tests->pool_capacity
                                     - tests->pool_used)) {
            size_t grown = tests->pool_capacity == 0 ? 256u
                : tests->pool_capacity * 2u;
            while (grown - tests->pool_used < value_length) grown *= 2u;
            if (grown > STYLE_IDENTITY_TEST_POOL_LIMIT)
                grown = STYLE_IDENTITY_TEST_POOL_LIMIT;
            char *pool = budget_realloc(sheet->budget, tests->pool, grown);
            if (pool == NULL) return false;
            tests->pool = pool;
            tests->pool_capacity = (uint16_t) grown;
        }
        /* The pool stays unallocated while every value is empty. */
        if (value_length != 0)
            memcpy(tests->pool + tests->pool_used, value, value_length);
        tests->rows[tests->count++] = (StyleIdentityTestRow) {
            token, tests->pool_used, (uint8_t) value_length, (uint8_t) form};
        tests->pool_used = (uint16_t) (tests->pool_used + value_length);
    }
    return true;
}

/* The sheet's tests for its current generation and rule counts; NULL when
   past the bounds (the empty-name token stands for every test), and
   *refused when the table could not be allocated (callers stay
   conservative). */
static const StyleIdentityTests *stylesheet_identity_tests(
    const Stylesheet *const_sheet, bool *refused)
{
    Stylesheet *sheet = (Stylesheet *) const_sheet;
    *refused = false;
#ifndef TILEFINCH_NO_TRACE
    static int disabled = -1;
    if (disabled < 0)
        disabled = getenv("TILEFINCH_DISABLE_PARTIAL_IDENTITY_TOKENS") != NULL;
    if (disabled) return NULL;
#endif
    if (sheet == NULL || sheet->budget == NULL) return NULL;
    StyleIdentityTests *tests = sheet->identity_tests;
    /* Incomplete stays incomplete for the sheet's lifetime. */
    if (tests != NULL && !tests->complete) return NULL;
    if (tests != NULL && tests->generation == sheet->build_generation
        && tests->rules == sheet->count
        && tests->custom_rules == sheet->custom_rule_count)
        return tests;
    if (tests == NULL) {
        tests = budget_calloc(sheet->budget, 1, sizeof(*tests));
        if (tests == NULL) {
            *refused = true;
            return NULL;
        }
        sheet->identity_tests = tests;
    }
    tests->generation = sheet->build_generation;
    tests->rules = sheet->count;
    tests->custom_rules = sheet->custom_rule_count;
    tests->count = tests->pool_used = 0;
    tests->marker_checked = false;
    tests->complete = true;
    bool ok = true;
    for (size_t i = 0; ok && tests->complete && i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        if (rule->selector != NULL
            && memchr(rule->selector, '[', rule->selector_length) != NULL)
            ok = identity_tests_add_selector(sheet, tests, rule->selector,
                                             rule->selector_length);
    }
    for (size_t i = 0;
         ok && tests->complete && i < sheet->custom_rule_count; i++) {
        const char *selector = sheet->custom_rules[i].selector;
        if (selector != NULL && strchr(selector, '[') != NULL)
            ok = identity_tests_add_selector(sheet, tests, selector,
                                             strlen(selector));
    }
    if (!ok) {
        /* Built again on the next query. */
        stylesheet_identity_tests_free(sheet);
        *refused = true;
        return NULL;
    }
    return tests->complete ? tests : NULL;
}

static bool change_tokens_add(uint32_t *hashes, size_t capacity,
                              size_t *count, uint32_t hash);

/* Appends the tokens of `kind`'s tests whose answer differs between the
   old and the new value (NULL: absent). False when they do not fit. */
static bool identity_tests_flips(const StyleIdentityTests *tests, bool id,
                                 const char *old_value, size_t old_length,
                                 const char *new_value, size_t new_length,
                                 uint32_t *hashes, size_t capacity,
                                 size_t *count)
{
    for (size_t i = 0; i < tests->count; i++) {
        const StyleIdentityTestRow *row = &tests->rows[i];
        if (((row->form & STYLE_IDENTITY_TEST_ID) != 0) != id) continue;
        unsigned form = row->form & ~STYLE_IDENTITY_TEST_ID;
        /* Not NULL for an empty value: the matcher reads NULL as none. */
        const char *value = row->length == 0 ? ""
            : tests->pool + row->offset;
        if (style_attribute_identity_test_matches(
                form, value, row->length, old_value, old_length)
            != style_attribute_identity_test_matches(
                form, value, row->length, new_value, new_length)
            && !change_tokens_add(hashes, capacity, count, row->token))
            return false;
    }
    return true;
}

bool style_selector_identity_tokens(const char *text, size_t length,
                                    size_t split, bool every_position,
                                    StyleIdentityTokenVisit visit,
                                    void *context, bool *attributes_opaque,
                                    const StyleIdentityTests *tests)
{
    if (text == NULL) return true;
    if (split > length) split = 0;
    enum { NESTING = 32 };
    bool has_argument[NESTING] = {false};
    /* An :is()/:where()/:not() argument in the subject compound (or in
       such an argument's own last compound): its last compound tests the
       subject itself, like the subject compound does. */
    bool subject_argument[NESTING] = {false};
    unsigned depth = 0, has_depth = 0;
#define IDENTITY_LOCAL(position) \
    (depth == 0 ? (position) > split \
     : depth <= NESTING && subject_argument[depth - 1u] \
       && identity_compound_is_last(text, length, (position)))
    char quote = 0;
    unsigned square = 0;
    bool ok = true;
    for (size_t at = 0; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\' && at + 1 < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (square != 0) {
            if (value == '"' || value == '\'') quote = value;
            else if (value == ']') square--;
            continue;
        }
        if (value == '[') {
            square++;
            /* A [class~=x]/[id=x] test reads that token; another
               [class]/[id] test its own token when the sheet's table
               lists it (carried only by a change that flips its answer),
               else the kind's empty-name token, which every change of the
               kind carries (stylesheet_attribute_change_tokens). */
            char kind = attribute_selector_targets_identity(
                text + at + 1u, length - at - 1u);
            if (kind == '\\' && (every_position || !IDENTITY_LOCAL(at))) {
                ok = false;
            } else if (kind != 0 && (every_position || !IDENTITY_LOCAL(at))) {
                uint32_t exact = 0;
                unsigned form = 0;
                char value[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
                size_t value_length = 0;
                if (has_depth != 0 && !every_position) ok = false;
                else if (identity_attribute_exact_token(
                             text + at + 1u, length - at - 1u, kind, &exact))
                    visit(context, exact);
                else if (tests != NULL
                         && identity_test_token(text, length, at, kind,
                                                &form, value, &value_length,
                                                &exact)
                         && identity_tests_hold(tests, form, value,
                                                value_length))
                    visit(context, exact);
                else visit(context, stylesheet_identity_token_hash(
                    kind == '#', "", 0));
            }
            if (attributes_opaque != NULL && has_depth == 0
                && (every_position || !(at > split && depth == 0))) {
                size_t begin = at + 1u;
                while (begin < length && isspace((unsigned char) text[begin]))
                    begin++;
                size_t end = begin;
                while (end < length
                       && selector_attribute_name_byte(
                              (unsigned char) text[end])) end++;
                size_t next = end;
                while (next < length && isspace((unsigned char) text[next]))
                    next++;
                /* `*|`, `|name`, `ns|name` and escaped names. */
                char match = next < length ? text[next] : '\0';
                if (end == begin
                    || !(match == ']' || match == '='
                         || ((match == '~' || match == '|' || match == '^'
                              || match == '$' || match == '*')
                             && next + 1u < length
                             && text[next + 1u] == '=')))
                    *attributes_opaque = true;
                else
                    visit(context, stylesheet_identity_attribute_hash(
                        text + begin, end - begin));
            }
            continue;
        }
        if (value == '(') {
            bool has = at >= 4 && strncasecmp(text + at - 4, ":has", 4) == 0;
            if (depth < NESTING) {
                has_argument[depth] = has;
                subject_argument[depth] = !has && has_depth == 0
                    && identity_logical_pseudo_at(text, at)
                    && IDENTITY_LOCAL(at);
            }
            if (has) has_depth++;
            depth++;
            continue;
        }
        if (value == ')') {
            if (depth != 0) {
                depth--;
                if (depth < NESTING && has_argument[depth]) has_depth--;
            }
            continue;
        }
        if (value == '\\' && at + 1 < length) {
            at++;
            continue;
        }
        if (value != '.' && value != '#') continue;
        size_t begin = at + 1u;
        size_t end = skip_selector_identifier(text, length, begin);
        if (end == begin) continue;
        at = end - 1u;
        bool local = IDENTITY_LOCAL(begin);
        if (!every_position && (local || has_depth != 0)) continue;
        char decoded[256];
        size_t decoded_length = 0;
        const char *name = text + begin;
        size_t name_length = end - begin;
        if (memchr(name, '\\', name_length) != NULL) {
            if (!identity_identifier_decode(name, name_length, decoded,
                                            sizeof(decoded),
                                            &decoded_length)) {
                ok = false;
                continue;
            }
            name = decoded;
            name_length = decoded_length;
        }
        visit(context, stylesheet_identity_token_hash(
            value == '#', name, name_length));
    }
    return ok;
#undef IDENTITY_LOCAL
}

/* Whether a selector can match its subject by way of a sibling: a sibling
   combinator or an :nth-* pseudo-class (whose `of S` reads siblings)
   anywhere, conservatively including an an+b's '+'. */
static bool identity_selector_reaches_siblings(const char *text,
                                               size_t length)
{
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\' && at + 1 < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (value == '"' || value == '\'') quote = value;
        else if (value == '\\') at++;
        else if (value == '+' || value == '~') return true;
        else if (value == ':' && at + 4 < length
                 && strncasecmp(text + at + 1, "nth-", 4) == 0) return true;
    }
    return false;
}

typedef struct {
    StyleIdentityScan *scan;
    const char *text;
    size_t length, split;
    bool ready;
    const StyleIdentityTests *tests;
} IdentityScanSelector;

/* The subject key and sibling reach are worked out for the few selectors
   that read an identity off their subject. */
static void identity_scan_visit(void *context, uint32_t hash)
{
    IdentityScanSelector *selector = context;
    StyleIdentityScan *scan = selector->scan;
    if (!selector->ready) {
        scan->subject_key = style_selector_compound_key_at(
            selector->text, selector->length, selector->split);
        scan->sibling = identity_selector_reaches_siblings(selector->text,
                                                           selector->length);
        selector->ready = true;
    }
    scan->nonlocal(scan->context, hash);
}

static bool identity_scan_selector(const char *text, size_t length,
                                   size_t split, StyleIdentityScan *scan,
                                   const StyleIdentityTests *tests)
{
    /* Most selectors are one compound with no functional argument or
       attribute test (atomic CSS): nothing in them is off the subject. */
    if (split == 0 && memchr(text, '(', length) == NULL
        && memchr(text, '[', length) == NULL) return true;
    IdentityScanSelector selector = {
        .scan = scan, .text = text, .length = length, .split = split,
        .tests = tests
    };
    return style_selector_identity_tokens(text, length, split, false,
                                          identity_scan_visit, &selector,
                                          &scan->attributes_opaque, tests);
}

static bool structural_name_after_colon(const char *at)
{
    return at[0] == ':'
        && (strncmp(at + 1, "first-", 6) == 0
            || strncmp(at + 1, "last-", 5) == 0
            || strncmp(at + 1, "only-", 5) == 0
            || strncmp(at + 1, "empty", 5) == 0);
}

/* One pass: identity_selector_reaches_siblings's walk, with the positional
   names matched as written wherever they sit (inside strings and after an
   escape too, as a plain substring search finds them). */
bool style_selector_structural_text(const char *selector)
{
    char quote = 0;
    for (const char *at = selector; *at != '\0'; at++) {
        if (structural_name_after_colon(at)) return true;
        char value = *at;
        if (quote != 0) {
            if (value == '\\' && at[1] != '\0') {
                at++;
                if (structural_name_after_colon(at)) return true;
            } else if (value == quote) {
                quote = 0;
            }
            continue;
        }
        if (value == '"' || value == '\'') {
            quote = value;
        } else if (value == '\\') {
            if (at[1] == '\0') break;
            at++;
            if (structural_name_after_colon(at)) return true;
        } else if (value == '+' || value == '~') {
            return true;
        } else if (value == ':' && strncasecmp(at + 1, "nth-", 4) == 0) {
            return true;
        }
    }
    return false;
}

bool stylesheet_structural_custom_rules(const Stylesheet *sheet,
                                        StyleKeyNamesVisit visit,
                                        void *context)
{
    for (size_t i = 0; sheet != NULL && i < sheet->custom_rule_count; i++) {
        /* The fact the rule keeps (style_selector_structural_text). */
        StyleCustomRule *rule = &((Stylesheet *) sheet)->custom_rules[i];
        if (i != 0)
            style_custom_rule_facts_from(rule, &sheet->custom_rules[i - 1]);
        if (rule->selector == NULL || !style_custom_rule_structural(rule))
            continue;
        size_t length = strlen(rule->selector);
        StyleKeyNames entry = {
            style_selector_compound_key_at(
                rule->selector, length,
                style_selector_rightmost_compound_start(rule->selector,
                                                        length)),
            stylesheet_custom_property_name_bits(rule->name,
                                                 rule->name_length)
        };
        if (!visit(context, entry)) return false;
    }
    return true;
}

bool stylesheet_identity_scan(const Stylesheet *sheet,
                              StyleIdentityScan *scan)
{
    if (sheet == NULL || scan == NULL) return false;
    bool refused = false;
    const StyleIdentityTests *tests = stylesheet_identity_tests(sheet,
                                                                &refused);
    if (refused) return false;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        if (!identity_scan_selector(rule->selector, rule->selector_length,
                                    style_rule_rightmost_compound(rule),
                                    scan, tests)) return false;
    }
    for (size_t i = 0; i < sheet->custom_rule_count; i++) {
        const StyleCustomRule *rule = &sheet->custom_rules[i];
        size_t length = strlen(rule->selector);
        if (!identity_scan_selector(
                rule->selector, length,
                style_selector_rightmost_compound_start(rule->selector,
                                                        length),
                scan, tests)) return false;
        scan->names = stylesheet_custom_property_name_bits(
            rule->name, rule->name_length);
        if (!style_selector_identity_tokens(rule->selector, length, 0, true,
                                            scan->declares, scan->context,
                                            &scan->attributes_opaque, tests))
            return false;
    }
    return true;
}

typedef struct {
    uint32_t marker, wildcard;
    bool read;
} StyleMarkerProbe;

static void style_note_marker(void *context, uint32_t token)
{
    StyleMarkerProbe *probe = context;
    if (token == probe->marker || token == probe->wildcard)
        probe->read = true;
}

bool stylesheet_unused_class_marker(const Stylesheet *sheet,
                                    const uint32_t *tokens, size_t count)
{
    if (sheet == NULL || tokens == NULL || count != 2) return false;
    uint32_t wildcard = stylesheet_identity_token_hash(false, "", 0);
    if (tokens[1] != wildcard) return false;
    StyleIdentityTests *tests = sheet->identity_tests;
    if (tests == NULL || !tests->complete
        || tests->generation != sheet->build_generation
        || tests->rules != sheet->count
        || tests->custom_rules != sheet->custom_rule_count) return false;
    /* One scan per sheet generation, not per image or per distinct class.
       A single added/removed token plus the class wildcard is the common
       completion marker. Check all positions, including :has(), siblings,
       pseudo-elements and custom properties. */
    if (tests->marker_checked)
        return tests->marker == tokens[0] && tests->marker_unused;
    tests->marker_checked = true;
    tests->marker_unused = false;
    tests->marker = tokens[0];
    if (stylesheet_declarations_read_attribute(sheet, "class", 5)) return false;
    StyleMarkerProbe probe = {.marker = tokens[0], .wildcard = wildcard};
    for (size_t i = 0; i < sheet->count + sheet->custom_rule_count; i++) {
        const char *text = i < sheet->count ? sheet->rules[i].selector
            : sheet->custom_rules[i - sheet->count].selector;
        if (text == NULL) continue;
        if (!style_selector_identity_tokens(text, strlen(text), 0, true,
                                            style_note_marker, &probe,
                                            NULL, tests) || probe.read)
            return false;
    }
    tests->marker_unused = true;
    return true;
}

static bool class_list_has_token(const char *list, size_t length,
                                 const char *token, size_t token_length)
{
    size_t at = 0;
    while (at < length) {
        while (at < length && isspace((unsigned char) list[at])) at++;
        size_t begin = at;
        while (at < length && !isspace((unsigned char) list[at])) at++;
        if (at - begin == token_length
            && memcmp(list + begin, token, token_length) == 0) return true;
    }
    return false;
}

static bool change_tokens_add(uint32_t *hashes, size_t capacity,
                              size_t *count, uint32_t hash)
{
    for (size_t i = 0; i < *count; i++) {
        if (hashes[i] == hash) return true;
    }
    if (*count == capacity) return false;
    hashes[(*count)++] = hash;
    return true;
}

static bool class_list_difference_tokens(const char *from, size_t from_length,
                                         const char *against,
                                         size_t against_length,
                                         uint32_t *hashes, size_t capacity,
                                         size_t *count)
{
    size_t at = 0;
    while (at < from_length) {
        while (at < from_length && isspace((unsigned char) from[at])) at++;
        size_t begin = at;
        while (at < from_length && !isspace((unsigned char) from[at])) at++;
        if (at != begin
            && !class_list_has_token(against, against_length,
                                     from + begin, at - begin)
            && !change_tokens_add(hashes, capacity, count,
                                  stylesheet_identity_token_hash(
                                      false, from + begin, at - begin))) {
            return false;
        }
    }
    return true;
}

bool stylesheet_attribute_change_tokens(
    const Stylesheet *sheet, const char *name, size_t name_length,
    const char *old_value, size_t old_length,
    const char *new_value, size_t new_length, uint32_t *hashes,
    size_t capacity, size_t *count)
{
    if (name == NULL || hashes == NULL || count == NULL) return false;
    *count = 0;
    bool id = name_length == 2 && strncasecmp(name, "id", 2) == 0;
    if (!id && !(name_length == 5 && strncasecmp(name, "class", 5) == 0))
        return false;
    /* Presence alone moves a [class]/[id] test: an empty value is not an
       absent one there, although it carries no token. */
    bool presence = (old_value == NULL) != (new_value == NULL);
    if (old_value == NULL) old_length = 0;
    if (new_value == NULL) new_length = 0;
    if (old_length > 4096u || new_length > 4096u) return false;
    bool same = !presence && old_length == new_length
        && (old_length == 0
            || memcmp(old_value, new_value, old_length) == 0);
    if (!id) {
        if (!class_list_difference_tokens(
                old_value, old_length, new_value, new_length,
                hashes, capacity, count)
            || !class_list_difference_tokens(
                new_value, new_length, old_value, old_length,
                hashes, capacity, count)) return false;
    } else {
        if (old_length != 0
            && !change_tokens_add(hashes, capacity, count,
                                  stylesheet_identity_token_hash(
                                      true, old_value, old_length))) {
            return false;
        }
        if (new_length != 0
            && !change_tokens_add(hashes, capacity, count,
                                  stylesheet_identity_token_hash(
                                      true, new_value, new_length))) {
            return false;
        }
        same = *count == 0 && !presence;
    }
    if (same) return true;
    /* Without the sheet its tests' tokens cannot be named. */
    if (sheet == NULL
        || !change_tokens_add(hashes, capacity, count,
                              stylesheet_identity_token_hash(id, "", 0)))
        return false;
    bool refused = false;
    const StyleIdentityTests *tests = stylesheet_identity_tests(sheet,
                                                                &refused);
    if (refused) return false;
    return tests == NULL
        || identity_tests_flips(tests, id, old_value, old_length,
                                new_value, new_length, hashes, capacity,
                                count);
}

/* Whether rule `index` can hide or reveal an element or give it an image:
   what the image pass reads besides image elements themselves. */
static bool stylesheet_rule_affects_discovery(const Stylesheet *sheet,
                                              size_t index)
{
    const StyleDeclaration *declaration = stylesheet_rule_declaration(
        sheet, &sheet->rules[index]);
    if (declaration == NULL) return true;
    if (style_declaration_is_lazy(declaration)) {
        return (declaration->values_flags
                & STYLE_DECLARATION_VALUES_MAY_DISCOVER) != 0;
    }
    const uint64_t discovery_mask = S_DISPLAY | S_VISIBILITY
        | S_BACKGROUND_IMAGE | S_MASK_IMAGE | S_CONTENT;
    uint8_t stack_id = 0;
    if ((declaration->values_flags
            & STYLE_DECLARATION_VALUES_PAINT_STACK) != 0) {
        ComputedStyle values;
        stylesheet_declaration_values(sheet, declaration, &values);
        stack_id = computed_style_paint_stack_id(&values);
    }
    const StylePaintStack *stack = stack_id == 0
        ? NULL : stylesheet_paint_stack(sheet, stack_id);
    bool stack_images = stack_id != 0
        && (stack == NULL
            || (stack->components
                & (STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE
                   | STYLE_PAINT_COMPONENT_MASK_IMAGE)) != 0);
    return (declaration->mask & discovery_mask) != 0
        || (declaration->inherit_mask & discovery_mask) != 0
        || style_declaration_has_deferred(declaration)
        || declaration->deferred_program_count != 0
        || stack_images;
}

bool stylesheet_rules_affect_discovery(const Stylesheet *sheet,
                                       const uint32_t *indices, size_t count)
{
    if (sheet == NULL || (indices == NULL && count != 0)) return true;
    for (size_t i = 0; i < count; i++) {
        if (indices[i] >= sheet->count
            || stylesheet_rule_affects_discovery(sheet, indices[i]))
            return true;
    }
    return false;
}

bool stylesheet_rules_subject_keys(const Stylesheet *sheet,
                                   const uint32_t *indices, size_t count,
                                   uint32_t *keys, size_t capacity,
                                   size_t *key_count)
{
    if (sheet == NULL || key_count == NULL
        || (indices == NULL && count != 0)) return false;
    for (size_t i = 0; i < count; i++) {
        if (indices[i] >= sheet->count) return false;
        const StyleRule *rule = &sheet->rules[indices[i]];
        uint32_t key = style_selector_compound_key_at(
            rule->selector, rule->selector_length,
            style_rule_rightmost_compound(rule));
        if (key == 0) return false;
        bool known = false;
        for (size_t k = 0; !known && k < *key_count; k++)
            known = keys[k] == key;
        if (known) continue;
        if (*key_count == capacity) return false;
        keys[(*key_count)++] = key;
    }
    return true;
}

static size_t style_index_skip_block(const char *, size_t, size_t);

/* Only recognize a whole attribute predicate, or a flat list of such
   alternatives. Never infer subject requirements from a negation, a
   relative selector, or the ancestor of the rightmost compound. */
static uint8_t style_attribute_alternatives(const StyleRule *rule)
{
    const char *s = rule->selector;
    size_t n = rule->selector_length;
    if (rule->has_fast_key || s == NULL || n == 0
        || (s[0] != '[' && s[0] != ':')) return 0;
    size_t p = 0;
    bool list = n > 5 && !memcmp(s, ":is(", 4) && s[n - 1] == ')';
    if (list) { p = 4; n--; }
    uint8_t bits = 0;
    for (unsigned i = 0; i < 16; i++) {
        while (p < n && isspace((unsigned char) s[p])) p++;
        if (n - p < 4 || s[p] != '[') return 0;
        const unsigned char *name = (const unsigned char *) s + p + 1;
        if ((unsigned) ((name[0] | 32) - 'a') >= 26u
            || (unsigned) ((name[1] | 32) - 'a') >= 26u) return 0;
        bits |= style_attribute_bit(name);
        p = style_index_skip_block(s, n, p);
        if (s[p - 1] != ']') return 0;
        while (p < n && isspace((unsigned char) s[p])) p++;
        if (p == n) return bits;
        if (!list || s[p++] != ',') return 0;
    }
    return 0;
}

/* The attribute opening the subject compound is required even for a rule
   that must use the string matcher. Do not look within functional pseudos
   or at another compound. Qualified, escaped and synthetic names are left
   entirely to the matcher. */
static const char *style_rule_leading_attribute(const char *compound,
    size_t length, size_t *name_length, const char **test, size_t *test_length)
{
    if (compound == NULL || length < 3u
        || memchr(compound, '[', length) == NULL) return NULL;
    size_t open = length;
    unsigned round = 0;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = compound[at];
        if (quote != 0) {
            if (value == '\\' && at + 1u < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (round == 0 && value == '[') {
            open = at;
            break;
        } else if (value == '(') {
            round++;
        } else if (value == ')' && round != 0) {
            round--;
        } else if (round != 0 && (value == '\'' || value == '"')) {
            quote = value;
        }
    }
    if (open >= length) return NULL;
    size_t close = identity_test_close(compound, length, open);
    if (close == length) return NULL;
    size_t at = open + 1u;
    while (at < close && isspace((unsigned char) compound[at])) at++;
    size_t start = at;
    while (at < close && (unsigned char) compound[at] < 0x80u
           && selector_attribute_name_byte(
            (unsigned char) compound[at])) at++;
    size_t end = at;
    while (at < close && isspace((unsigned char) compound[at])) at++;
    if (end == start || end - start > 63u
        || (at != close && compound[at] != '='
            && !(at + 1u < close && compound[at + 1u] == '='
                && strchr("~|^$*", compound[at]) != NULL))
        || span_case_equal(compound + start, end - start, STYLE_FOCUS_MARKER))
        return NULL;
    *name_length = end - start;
    if (test != NULL) *test = compound + open + 1u;
    if (test_length != NULL) *test_length = close - (open + 1u);
    return compound + start;
}

static void style_rule_subject_state_gates(const char *compound, size_t length,
                                           StyleRuleFilter *filter)
{
    if (compound == NULL || memchr(compound, ':', length) == NULL) return;
    unsigned square = 0, round = 0;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = compound[at];
        if (quote != 0) {
            if (value == '\\' && at + 1u < length) at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (square != 0 && (value == '\'' || value == '"')) {
            quote = value;
        } else if (value == '[') {
            square++;
        } else if (value == ']' && square != 0) {
            square--;
        } else if (square == 0 && value == '(') {
            round++;
        } else if (square == 0 && value == ')' && round != 0) {
            round--;
        } else if (square == 0 && round == 0 && value == ':') {
            if (at + 1u < length && compound[at + 1u] == ':') {
                at++;
                continue;
            }
            size_t name = at + 1u;
            size_t end = skip_selector_identifier(compound, length, name);
            size_t name_length = end - name;
            if (name_length == 4u
                && strncasecmp(compound + name, "root", 4u) == 0
                && (end == length || compound[end] != '(')) {
                filter->requires_root = 1;
            } else if (name_length == 4u
                       && strncasecmp(compound + name, "host", 4u) == 0) {
                filter->requires_host = 1;
            } else if ((name_length == 5u
                        && strncasecmp(compound + name, "focus", 5u) == 0)
                       || (name_length == 13u
                           && strncasecmp(compound + name,
                                          "focus-visible", 13u) == 0)) {
                if (end == length || compound[end] != '(') {
                    filter->requires_focus = 1;
                }
            }
            if (end > at) at = end - 1u;
        }
    }
}

static bool style_rule_subject_attribute_bloom(
    const char *compound, size_t compound_length, StyleTokenBloom *bloom)
{
    size_t length, test_length;
    const char *test;
    const char *name = style_rule_leading_attribute(
        compound, compound_length, &length, &test, &test_length);
    if (name == NULL) return false;
    char value[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    size_t value_length = 0;
    unsigned form = 0;
    bool parsed = style_attribute_identity_test_parse(test, test_length, &form,
                                                       value, &value_length);
    StyleTokenBloom required;
    if (parsed && form == STYLE_ATTRIBUTE_TEST_EXACT && value_length <= 128u) {
        required = style_attribute_exact_bloom(name, length, value, value_length);
    } else if (parsed && form == STYLE_ATTRIBUTE_TEST_WORD
               && span_case_equal(name, length, "class")) {
        required = style_compound_token_bloom(STYLE_SELECTOR_CLASS, value, value_length);
    } else {
        required = style_compound_token_bloom(STYLE_SELECTOR_ATTRIBUTE_NAME, name, length);
    }
    style_token_bloom_merge(bloom, required);
    return true;
}

static const char *style_rule_index_key(
    const StyleRule *rule, char *scratch, SelectorType *type,
    size_t *key_length);

static bool style_rule_is_dead_never_match(const Stylesheet *sheet,
                                           size_t rule_index);

static void stylesheet_prepare_rule_filters(Stylesheet *sheet,
                                            const uint8_t *dead_bits)
{
    if (sheet == NULL || sheet->budget == NULL || sheet->count == 0
        || sheet->count > SIZE_MAX / sizeof(StyleRuleFilter)) return;
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_DISABLE_STYLE_RULE_FILTER") != NULL) return;
#endif
    budget_free(sheet->budget, sheet->rule_ancestor_tokens);
    sheet->rule_ancestor_tokens = NULL;
    StyleRuleFilter *filters = budget_malloc(
        sheet->budget, sheet->count * sizeof(*filters));
    if (filters == NULL) return;
    bool useful = false;
    bool relational_refused = false;
    bool ancestors_useful = false;
    bool attributes_useful = false;
    uint8_t pseudo_bits = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        bool dead = dead_bits != NULL
            ? ((dead_bits[i >> 3] >> (i & 7u)) & 1u) != 0
            : style_rule_is_dead_never_match(sheet, i);
        if (dead) {
            filters[i] = (StyleRuleFilter) {0};
            continue;
        }
        filters[i] = (StyleRuleFilter) {
            .attribute_alternatives = style_attribute_alternatives(&sheet->rules[i]),
            .compound = style_rule_compound_bloom(sheet, i),
            .ancestors = style_rule_ancestor_filter(sheet, i)
        };
        const StyleRule *rule = &sheet->rules[i];
        const char *compound = NULL;
        size_t compound_length = 0;
        if (rule->selector != NULL
            && (memchr(rule->selector, ':', rule->selector_length) != NULL
                || (sheet->count >= 128u
                    && memchr(rule->selector, '[', rule->selector_length) != NULL))
            && style_rule_matcher_compound(rule, &compound, &compound_length)) {
            style_rule_subject_state_gates(compound, compound_length, &filters[i]);
            if (sheet->count >= 128u
                && style_rule_subject_attribute_bloom(
                       compound, compound_length, &filters[i].compound)) {
                filters[i].subject_attributes = true;
                attributes_useful = true;
            }
        }
        StyleRequiredTokens required = {0};
        style_rule_functional_ancestor_tokens(&sheet->rules[i], &required);
        style_ancestor_filter_merge(&filters[i].ancestors, required.bloom);
        char key_scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
        SelectorType key_type = SELECTOR_TAG;
        size_t key_length = 0;
        const char *indexed_key = style_rule_index_key(
            &sheet->rules[i], key_scratch, &key_type, &key_length);
        bool hot_candidate = indexed_key == NULL;
        if (!hot_candidate && key_type == SELECTOR_TAG) {
            const StyleRuleIndexBucket *bucket = style_rule_find_bucket(
                sheet, key_type, indexed_key, key_length, false,
                (PseudoElement) sheet->rules[i].pseudo);
            if (bucket != NULL && bucket->count >= 32u) hot_candidate = true;
        }
        if (hot_candidate) {
            /* A universal-range or hot tag-bucket rule: many elements see it. */
            if (!required.found)
                style_rule_program_ancestor_tokens(sheet, i, &required);
            if (required.found)
                filters[i].ancestor_token = (uint8_t)
                    style_rule_ancestor_token_bit(
                        stylesheet_ancestor_token_slot(
                            sheet, required.first_hash));
        }
        uint32_t tokens[STYLE_RELATIONAL_TOKEN_LIMIT];
        style_rule_relational_filter(&sheet->rules[i], &filters[i], tokens);
        size_t token_count = filters[i].relational_count;
        if (filters[i].relational_opaque) token_count = 0;
        if (token_count != 0 && !relational_refused) {
            size_t used = sheet->rule_relational_token_count;
            if (token_count > STYLE_RELATIONAL_POOL_TOKEN_LIMIT - used) {
                relational_refused = true;
            } else if (token_count
                       > sheet->rule_relational_token_capacity - used) {
                size_t capacity = sheet->rule_relational_token_capacity;
                capacity = capacity == 0 ? 128u : capacity * 2u;
                if (capacity > STYLE_RELATIONAL_POOL_TOKEN_LIMIT)
                    capacity = STYLE_RELATIONAL_POOL_TOKEN_LIMIT;
                uint32_t *grown = budget_realloc(
                    sheet->budget, sheet->rule_relational_tokens,
                    capacity * sizeof(*grown));
                if (grown == NULL) relational_refused = true;
                else {
                    sheet->rule_relational_tokens = grown;
                    sheet->rule_relational_token_capacity = capacity;
                }
            }
            if (!relational_refused) {
                filters[i].relational_offset = (uint32_t) used;
                memcpy(sheet->rule_relational_tokens + used, tokens,
                       token_count * sizeof(*tokens));
                sheet->rule_relational_token_count += token_count;
            }
        }
        if (token_count == 0 || relational_refused) {
            filters[i].relational_count = 0;
            if (token_count != 0) filters[i].relational_opaque = true;
        }
        const StyleDeclaration *declaration = stylesheet_rule_declaration(
            sheet, &sheet->rules[i]);
        filters[i].discovery = stylesheet_rule_affects_discovery(sheet, i);
        if (rule->pseudo == PSEUDO_BEFORE || rule->pseudo == PSEUDO_AFTER) {
            bool may_generate = declaration == NULL
                || style_declaration_may_generate(declaration);
            bool may_image = style_declaration_may_supply_pseudo_image(
                sheet, declaration);
            filters[i].pseudo_generate = may_generate ? 1u : 0u;
            filters[i].pseudo_image = may_image ? 1u : 0u;
            if (may_generate) pseudo_bits |= (uint8_t) (1u << rule->pseudo);
            if (may_image) pseudo_bits |= (uint8_t) (1u << (4u + rule->pseudo));
        }
        /* What an inline SVG raster resolves: currentColor and em sizes
           inherit from any matched element, var() may feed either, and the
           default viewport reads only the SVG's own width/height. */
        if (style_declaration_is_lazy(declaration)) {
            filters[i].svg_raster = (uint8_t) (
                ((declaration->values_flags
                  & STYLE_DECLARATION_VALUES_MAY_SVG_INHERIT) != 0
                     ? STYLE_RULE_SVG_RASTER_INHERITED : 0)
                | ((declaration->values_flags
                    & STYLE_DECLARATION_VALUES_MAY_SVG_SIZE) != 0
                     ? STYLE_RULE_SVG_RASTER_SIZE : 0));
        } else {
            uint64_t set = declaration == NULL ? 0
                : declaration->mask | declaration->inherit_mask;
            filters[i].svg_raster = (uint8_t) (
                (declaration == NULL || (set & (S_COLOR | S_FONT_SCALE)) != 0
                 || style_declaration_has_deferred(declaration)
                 || declaration->deferred_program_count != 0
                     ? STYLE_RULE_SVG_RASTER_INHERITED : 0)
                | ((set & (S_WIDTH | S_HEIGHT)) != 0
                     ? STYLE_RULE_SVG_RASTER_SIZE : 0));
        }
        useful = useful || !style_token_bloom_empty_value(filters[i].compound)
            || !style_ancestor_filter_is_empty(filters[i].ancestors)
            || filters[i].ancestor_token != 0
            || filters[i].attribute_alternatives != 0
            || filters[i].requires_focus != 0
            || filters[i].requires_root != 0
            || filters[i].requires_host != 0;
        ancestors_useful = ancestors_useful
            || !style_ancestor_filter_is_empty(filters[i].ancestors);
    }
    sheet->pseudo_content_bits = pseudo_bits;
    sheet->pseudo_content_generation = sheet->build_generation;
    sheet->pseudo_content_rules = sheet->count;
    sheet->pseudo_content_ready = true;
    if (!useful) {
        budget_free(sheet->budget, filters);
        budget_free(sheet->budget, sheet->rule_relational_tokens);
        sheet->rule_relational_tokens = NULL;
        sheet->rule_relational_token_count = 0;
        sheet->rule_relational_token_capacity = 0;
        budget_free(sheet->budget, sheet->rule_ancestor_tokens);
        sheet->rule_ancestor_tokens = NULL;
        return;
    }
    sheet->rule_filters = filters;
    sheet->rule_ancestor_filter_active = ancestors_useful;
    sheet->rule_subject_attribute_filter_active = attributes_useful;
    sheet->rule_index_bytes += sheet->count * sizeof(*filters);
    sheet->rule_index_bytes += sheet->rule_relational_token_capacity
                              * sizeof(*sheet->rule_relational_tokens);
}

void stylesheet_drop_custom_rule_index(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    budget_free(sheet->budget, sheet->custom_rule_index);
    sheet->custom_rule_index = NULL;
    sheet->custom_rule_index_count = 0;
    sheet->custom_rule_index_bytes = 0;
    budget_free(sheet->budget, sheet->retained_gate);
    sheet->retained_gate = NULL;
    sheet->retained_gate_keyless = 0;
    sheet->custom_rule_index_ready = false;
    sheet->custom_rule_index_attempted = false;
    stylesheet_release_shadow_carriers(sheet);
}

static void stylesheet_suffix_state_begin(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    budget_free(sheet->budget, sheet->selector_append_offsets);
    sheet->selector_append_offsets = NULL;
    sheet->selector_append_offset_count = 0;
    sheet->selector_append_active = false;
    sheet->selector_append_restore_rule_index = sheet->rule_index_ready;
    bool preserve_selector_program = true;
#ifndef TILEFINCH_NO_TRACE
    preserve_selector_program =
        getenv("TILEFINCH_DISABLE_SELECTOR_APPEND_REUSE") == NULL;
#endif
    size_t append_offset_count = (size_t) sheet->next_order * 2u;
    bool append_offset_count_valid = sheet->next_order == 0
        || append_offset_count / 2u == (size_t) sheet->next_order;
    if (preserve_selector_program && sheet->selector_program_ready
        && sheet->selector_program != NULL
        && sheet->selector_program_offsets != NULL
        && sheet->next_order != 0
        && append_offset_count_valid
        && append_offset_count <= SIZE_MAX / sizeof(uint16_t)) {
        size_t count = append_offset_count;
        uint16_t *offsets = budget_malloc(
            sheet->budget, count * sizeof(*offsets));
        if (offsets != NULL) {
            for (size_t i = 0; i < count; i++) offsets[i] = UINT16_MAX;
            bool complete = true;
            for (size_t i = 0; i < sheet->count; i++) {
                const StyleRule *rule = &sheet->rules[i];
                size_t key = (size_t) rule->order * 2u
                    + (rule->important ? 1u : 0u);
                if (key >= count) {
                    complete = false;
                    break;
                }
                offsets[key] = sheet->selector_program_offsets[i];
            }
            if (complete) {
                sheet->selector_append_offsets = offsets;
                sheet->selector_append_offset_count = count;
                sheet->selector_append_active = true;
                /* Instructions and their old offset allocation remain owned
                   while parsing. No style resolution occurs until finish. */
                sheet->selector_program_ready = false;
                sheet->selector_program_attempted = false;
            } else {
                budget_free(sheet->budget, offsets);
            }
        }
    }
    if (!sheet->selector_append_active) {
        stylesheet_drop_selector_program(sheet);
    }
    stylesheet_drop_rule_index(sheet);
    stylesheet_drop_custom_rule_index(sheet);
}

static void stylesheet_suffix_state_finish(Stylesheet *sheet, bool parsed)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    bool restore_rule_index =
        sheet->selector_append_restore_rule_index;
    bool extended = false;
    size_t reused = 0;
    size_t compiled = 0;
    if (parsed && sheet->selector_append_active) {
        extended = stylesheet_extend_selector_program(
            sheet, sheet->selector_append_offsets,
            sheet->selector_append_offset_count, &reused, &compiled);
    }
    budget_free(sheet->budget, sheet->selector_append_offsets);
    sheet->selector_append_offsets = NULL;
    sheet->selector_append_offset_count = 0;
    sheet->selector_append_active = false;
    sheet->selector_append_restore_rule_index = false;
    if (!extended) stylesheet_drop_selector_program(sheet);
    if (extended) {
        sheet->selector_append_reused_rules += reused;
        sheet->selector_append_compiled_rules += compiled;
    }
    if (parsed && restore_rule_index) stylesheet_prepare_rule_index(sheet);
}

static uint32_t style_rule_key_hash(SelectorType type, const char *text,
                                    size_t length);

/* The gate slot hash of an attribute name, ASCII case folded (the matcher
   lower-cases the selector's name), apart from tag/class/id key hashes. */
static uint32_t style_retained_gate_attribute_hash(const char *name,
                                                   size_t length)
{
    return style_fnv1a(STYLE_FNV1A_SEED ^ UINT32_C(0x41747472), name, length,
                       true);
}

/* The gate slot hash of a key every element the custom rule selects must
   carry, as the matcher compares it (style_subject_key_matches,
   attribute_matches): the stored rightmost tag/class/id key, the key the
   rule index derives for an escaped class or id (utility classes such as
   .rounded-ss-\[6px\]), or the name of the attribute selector that opens
   the rightmost compound ([slot=title]). False when the rule has none of
   these, and for the focus probes' marker attribute, which an element can
   carry without the DOM having it (style_focus_override_swap). */
static bool stylesheet_custom_rule_gate_key(const StyleCustomRule *rule,
                                            uint32_t *hash)
{
    if (rule->selector == NULL || rule->selector_length == 0) return false;
    size_t length = rule->selector_length;
    if (rule->fast_key_suffix_bytes != UINT8_MAX && rule->fast_key_length != 0
        && rule->fast_key_suffix_bytes <= length
        && rule->fast_key_length <= length - rule->fast_key_suffix_bytes) {
        /* The key retained_rule_fast_matches already requires. */
        size_t offset = length - rule->fast_key_suffix_bytes
            - rule->fast_key_length;
        char marker = offset == 0 ? '\0' : rule->selector[offset - 1u];
        SelectorType type = marker == '#' ? SELECTOR_ID
            : marker == '.' ? SELECTOR_CLASS : SELECTOR_TAG;
        *hash = style_rule_key_hash(type, rule->selector + offset,
                                    rule->fast_key_length);
        return true;
    }
    StyleRule metadata = {
        .selector = rule->selector,
        .selector_length = rule->selector_length
    };
    selector_assign_fast_key(&metadata, rule->selector, length);
    if (metadata.has_fast_key) {
        /* A key too far from the end to store in the custom rule. */
        const char *key = style_rule_fast_key(&metadata);
        if (key == NULL) return false;
        *hash = style_rule_key_hash((SelectorType) metadata.type, key,
                                    metadata.fast_key_length);
        return true;
    }
    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    SelectorType type = SELECTOR_TAG;
    size_t key_length = 0;
    const char *key = style_rule_index_derived_key(
        &metadata, scratch, sizeof(scratch), &type, &key_length);
    if (key != NULL && key_length != 0) {
        *hash = type == SELECTOR_ATTRIBUTE
            ? style_retained_gate_attribute_hash(key, key_length)
            : style_rule_key_hash(type, key, key_length);
        return true;
    }
    const char *compound = NULL;
    size_t compound_length = 0;
    if (!style_rule_matcher_compound(&metadata, &compound, &compound_length)
        || compound_length < 3 || compound[0] != '[') return false;
    size_t at = 1;
    while (at < compound_length && isspace((unsigned char) compound[at]))
        at++;
    size_t begin = at;
    /* Plain ASCII names only: an escape, a namespace or any other byte
       leaves the rule keyless. */
    while (at < compound_length
           && (isalnum((unsigned char) compound[at]) || compound[at] == '-'
               || compound[at] == '_')) at++;
    size_t end = at;
    while (at < compound_length && isspace((unsigned char) compound[at]))
        at++;
    if (end == begin || at >= compound_length) return false;
    char next = compound[at];
    bool operator_follows = next == ']' || next == '='
        || ((next == '~' || next == '|' || next == '^' || next == '$'
             || next == '*')
            && at + 1 < compound_length && compound[at + 1] == '=');
    if (!operator_follows
        || span_case_equal(compound + begin, end - begin, STYLE_FOCUS_MARKER))
        return false;
    *hash = style_retained_gate_attribute_hash(compound + begin, end - begin);
    return true;
}

StyleRetainedGate style_retained_gate_begin(const Stylesheet *sheet,
                                            lxb_dom_node_t *node)
{
    StyleRetainedGate previous = {0};
    if (sheet == NULL || sheet->resolve_scratch == NULL) return previous;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    previous = scratch->retained_gate;
    scratch->retained_gate.node = NULL;
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT)
        return previous;
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    if (!sheet->custom_rule_index_ready || sheet->retained_gate == NULL)
        return previous;
    const uint64_t *gate = sheet->retained_gate;
    const uint32_t slots = STYLE_RETAINED_GATE_SLOTS - 1u;
    StyleMatchSubject subject = {0};
    style_match_subject_prepare(node, &subject);
    uint64_t mask = 0;
    if (subject.tag != NULL && subject.tag_length != 0)
        mask |= gate[style_rule_key_hash(SELECTOR_TAG, subject.tag,
                                         subject.tag_length) & slots];
    if (subject.id != NULL && subject.id_length != 0)
        mask |= gate[style_rule_key_hash(SELECTOR_ID, subject.id,
                                         subject.id_length) & slots];
    /* Split as class_contains_length splits. */
    size_t at = 0;
    while (subject.classes != NULL && at < subject.classes_length) {
        while (at < subject.classes_length
               && isspace((unsigned char) subject.classes[at])) at++;
        size_t begin = at;
        while (at < subject.classes_length
               && !isspace((unsigned char) subject.classes[at])) at++;
        if (at != begin)
            mask |= gate[style_rule_key_hash(SELECTOR_CLASS,
                                             subject.classes + begin,
                                             at - begin) & slots];
    }
    for (const lxb_dom_attr_t *attr =
             lxb_dom_interface_element(node)->first_attr;
         attr != NULL; attr = attr->next) {
        size_t name_length = 0;
        const char *name = (const char *) lxb_dom_attr_qualified_name(
            (lxb_dom_attr_t *) attr, &name_length);
        if (name == NULL || name_length == 0) continue;
        mask |= gate[style_retained_gate_attribute_hash(name, name_length)
                     & slots];
        /* A prefixed name (xlink:href) also answers for its local part. */
        const char *colon = memchr(name, ':', name_length);
        if (colon != NULL && (size_t) (colon - name) + 1u < name_length)
            mask |= gate[style_retained_gate_attribute_hash(
                             colon + 1,
                             name_length - (size_t) (colon - name) - 1u)
                         & slots];
    }
    scratch->retained_gate = (StyleRetainedGate) {
        .node = node, .mask = mask,
        .generation = sheet->retained_gate_generation
    };
    return previous;
}

void style_retained_gate_end(const Stylesheet *sheet,
                             StyleRetainedGate previous)
{
    if (sheet != NULL && sheet->resolve_scratch != NULL)
        sheet->resolve_scratch->retained_gate = previous;
}

static int compare_shadow_carriers(const void *left, const void *right)
{
    uintptr_t a = (uintptr_t) *(const lxb_dom_node_t *const *) left;
    uintptr_t b = (uintptr_t) *(const lxb_dom_node_t *const *) right;
    return a == b ? 0 : a < b ? -1 : 1;
}

/* Builds Stylesheet.shadow_carriers from the shadow-tree <style> scopes,
   unless an index already did. Without it (no scope, or a refused
   allocation) every rule keeps group 0 and lookups scan them all, as
   before the groups. */
static void stylesheet_prepare_shadow_carriers(Stylesheet *sheet)
{
    size_t scopes = sheet->scopes.shadow_scope_count;
    if (scopes == 0 || sheet->shadow_carriers != NULL) return;
    const lxb_dom_node_t **carriers = budget_malloc(
        sheet->budget, scopes * sizeof(*carriers));
    if (carriers == NULL) return;
    for (size_t i = 0; i < scopes; i++)
        carriers[i] = sheet->scopes.shadow_scopes[i].carrier;
    qsort(carriers, scopes, sizeof(*carriers), compare_shadow_carriers);
    size_t distinct = 0;
    for (size_t i = 0; i < scopes; i++) {
        if (distinct == 0 || carriers[distinct - 1u] != carriers[i])
            carriers[distinct++] = carriers[i];
    }
    sheet->shadow_carriers = carriers;
    sheet->shadow_carrier_count = distinct;
    sheet->shadow_carrier_bytes = scopes * sizeof(*carriers);
}

static void stylesheet_prepare_custom_rule_index(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL
        || sheet->custom_rule_index_ready
        || sheet->custom_rule_index_attempted) return;
    sheet->custom_rule_index_attempted = true;
    if (sheet->custom_rule_count == 0
        || sheet->custom_rule_count >= STYLE_CUSTOM_INDEX_KEYED
        || sheet->custom_rule_count
             > SIZE_MAX / sizeof(StyleCustomRuleIndexEntry)) return;
    StyleCustomRuleIndexEntry *entries = budget_malloc(
        sheet->budget, sheet->custom_rule_count * sizeof(*entries));
    if (entries == NULL) return;
    /* See Stylesheet.retained_gate. Without the table (a refused
       allocation) every lookup scans as before. */
    uint64_t *gate = budget_calloc(sheet->budget, STYLE_RETAINED_GATE_SLOTS,
                                   sizeof(*gate));
    uint64_t keyless = 0;
    uint64_t shadow_only = sheet->scopes.adopted_scopes_failed
        ? 0 : sheet->scopes.adopted_shadow_only_mask;
    sheet->custom_rule_index_bytes = 0;
    stylesheet_prepare_shadow_carriers(sheet);
    for (size_t i = 0; i < sheet->custom_rule_count; i++) {
        const StyleCustomRule *rule = &sheet->custom_rules[i];
        /* Retained rules pack declaration order in the low eight bits. */
        bool scoped = shadow_only != 0
            && (style_adopted_source_bit(sheet, rule->order >> 8)
                & shadow_only) != 0;
        uint32_t hash = custom_rule_name_hash(rule->name,
                                              strlen(rule->name));
        uint32_t key_hash = 0;
        bool keyed = gate != NULL
            && stylesheet_custom_rule_gate_key(rule, &key_hash);
        if (gate != NULL
            && !(rule->name[0] == '-' && rule->name[1] == '-')) {
            uint64_t bit = UINT64_C(1) << (hash & 63u);
            if (keyed)
                gate[key_hash & (STYLE_RETAINED_GATE_SLOTS - 1u)] |= bit;
            else
                keyless |= bit;
        }
        /* A rule of a sheet only shadow roots adopt is admitted by its
           adopting roots, not a <style>'s tree; it stays in group 0. */
        uint32_t group = scoped ? 0 : style_shadow_carrier_group(
            sheet, style_shadow_scope_carrier(sheet, rule->order >> 8));
        entries[i] = (StyleCustomRuleIndexEntry) {
            .key = (hash & ~STYLE_CUSTOM_KEY_GROUP_MASK) | group,
            .index = (uint32_t) i | (scoped ? STYLE_CUSTOM_INDEX_SCOPED : 0)
                | (keyed ? STYLE_CUSTOM_INDEX_KEYED : 0)
        };
    }
    qsort(entries, sheet->custom_rule_count, sizeof(*entries),
          compare_custom_rule_index_entries);
    sheet->custom_rule_index = entries;
    sheet->custom_rule_index_count = sheet->custom_rule_count;
    sheet->custom_rule_index_bytes +=
        sheet->custom_rule_count * sizeof(*entries);
    if (gate != NULL) {
        sheet->retained_gate = gate;
        sheet->retained_gate_keyless = keyless;
        sheet->retained_gate_generation++;
        sheet->custom_rule_index_bytes +=
            STYLE_RETAINED_GATE_SLOTS * sizeof(*gate);
    }
    sheet->custom_rule_index_ready = true;
}

static uint32_t style_rule_key_hash(SelectorType type, const char *text,
                                    size_t length)
{
    /* The open-addressed table consumes only the low log2(capacity) bits
       and confirms collisions with an exact type/length/text comparison.
       A 64-bit FNV multiply therefore bought no correctness while being
       particularly expensive on 32-bit Allegrex. */
    bool fold_case = type == SELECTOR_TAG || type == SELECTOR_ATTRIBUTE;
    uint32_t hash = style_fnv1a(STYLE_FNV1A_SEED ^ (uint32_t) type, text,
                                length, fold_case);
    return hash == 0 ? UINT32_C(1) : hash;
}

/* Tag and attribute-name buckets fold ASCII case (style_rule_key_hash);
   class and id keys are exact. */
static bool style_rule_key_text_equal(SelectorType type, const char *left,
                                      const char *right, size_t length)
{
    if (memcmp(left, right, length) == 0) return true;
    if (type != SELECTOR_TAG && type != SELECTOR_ATTRIBUTE) return false;
    for (size_t i = 0; i < length; i++) {
        if (style_ascii_lower((unsigned char) left[i])
            != style_ascii_lower((unsigned char) right[i])) return false;
    }
    return true;
}

const char *style_rule_fast_key(const StyleRule *rule)
{
    return rule != NULL && rule->has_fast_key && rule->selector != NULL
           && rule->fast_key_offset <= rule->selector_length
           && rule->fast_key_length
                <= rule->selector_length - rule->fast_key_offset
        ? rule->selector + rule->fast_key_offset : NULL;
}

/* The rule-index key of a rule without a stored fast key, derived from the
   matcher's own reading of its rightmost compound; NULL when there is none.
   A stored fast key must be escape-free and short (it is compared in place
   and its length kept in a byte), so Tailwind-style utility classes such as
   `.w-\[20\%\]` or `.md\:flex` used to land in the universal range and be
   matched in full against every element: 95% of the unindexed rules on the
   heavy census pages, about 300 selector tests per element.

   The compound matcher (compound_matches_depth) tests the compound's tokens
   in order and fails at the first one the element lacks, after decoding each
   identifier with style_selector_identifier_span. So the leading run of
   `.class` / `#id` tokens is required of every element the rule matches,
   exactly as decoded there: the rule can only match an element carrying the
   decoded ID (preferred) or the run's last decoded class. The compound starts
   at the rule's prepared rightmost-compound offset, the split both the
   string matcher and the compiled program use. Nothing else reads this key:
   every other fast-key consumer still treats the rule as keyless. */
static size_t style_index_skip_block(const char *text, size_t length,
                                     size_t at);

static const char *style_compound_index_key_ex(
    const char *text, size_t length, char *scratch, size_t capacity,
    SelectorType *type, size_t *key_length, bool allow_tag, bool allow_attr)
{
    size_t at = 0;
    if (length == 0) return NULL;
    const char *id_key = NULL, *class_key = NULL;
    const char *attr_key = NULL, *tag_key = NULL;
    size_t id_begin = 0, id_length = 0;
    size_t class_begin = 0, class_length = 0;
    size_t attr_begin = 0, attr_length = 0;
    size_t tag_begin = 0, tag_length = 0;
    if (text[0] == '*') {
        if (length > 1 && text[1] == '|') return NULL;
        at = 1;
    } else if (text[0] != '.' && text[0] != '#' && text[0] != '['
               && text[0] != ':') {
        size_t end = skip_selector_identifier(text, length, 0);
        if (end == 0 || (end < length && text[end] == '|')) return NULL;
        if (allow_tag) {
            tag_key = text;
            tag_begin = 0;
            tag_length = end;
        }
        at = end;
    }
    while (at < length) {
        char ch = text[at];
        if (ch == '#' || ch == '.') {
            at++;
            size_t end = skip_selector_identifier(text, length, at);
            if (end == at) return NULL;
            if (ch == '#') {
                if (id_key == NULL) {
                    id_key = text;
                    id_begin = at;
                    id_length = end - at;
                }
            } else {
                class_key = text;
                class_begin = at;
                class_length = end - at;
            }
            at = end;
        } else if (ch == '[') {
            size_t close = style_index_skip_block(text, length, at);
            if (close > length || close < at + 3u || text[close - 1] != ']')
                return NULL;
            if (allow_attr && attr_key == NULL) {
                size_t p = at + 1u;
                size_t inner_end = close - 1u;
                while (p < inner_end && isspace((unsigned char) text[p])) p++;
                size_t start = p;
                while (p < inner_end && (unsigned char) text[p] < 0x80u
                       && selector_attribute_name_byte(
                              (unsigned char) text[p])) p++;
                size_t name_end = p;
                while (p < inner_end && isspace((unsigned char) text[p])) p++;
                if (name_end > start && name_end - start <= 63u
                    && (p == inner_end || text[p] == '='
                        || (p + 1u < inner_end && text[p + 1u] == '='
                            && strchr("~|^$*", text[p]) != NULL))
                    && !span_case_equal(text + start, name_end - start,
                                        STYLE_FOCUS_MARKER)) {
                    attr_key = text;
                    attr_begin = start;
                    attr_length = name_end - start;
                }
            }
            at = close;
        } else if (ch == ':') {
            at++;
            if (at < length && text[at] == ':') at++;
            size_t end = skip_selector_identifier(text, length, at);
            if (end == at) return NULL;
            at = end;
            if (at < length && text[at] == '(') {
                size_t close = style_index_skip_block(text, length, at);
                if (close > length || text[close - 1] != ')') return NULL;
                at = close;
            }
        } else {
            return NULL;
        }
    }
    if (id_key != NULL) {
        const char *key = style_selector_identifier_span(
            text + id_begin, id_length, scratch, capacity, key_length);
        if (key == NULL || *key_length == 0) return NULL;
        *type = SELECTOR_ID;
        return key;
    }
    if (class_key != NULL) {
        const char *key = style_selector_identifier_span(
            text + class_begin, class_length, scratch, capacity, key_length);
        if (key == NULL || *key_length == 0) return NULL;
        *type = SELECTOR_CLASS;
        return key;
    }
    if (attr_key != NULL) {
        *type = SELECTOR_ATTRIBUTE;
        *key_length = attr_length;
        return text + attr_begin;
    }
    if (tag_key != NULL) {
        const char *key = style_selector_identifier_span(
            text + tag_begin, tag_length, scratch, capacity, key_length);
        if (key == NULL || *key_length == 0) return NULL;
        *type = SELECTOR_TAG;
        return key;
    }
    return NULL;
}

static const char *style_rule_index_derived_key(
    const StyleRule *rule, char *scratch, size_t capacity,
    SelectorType *type, size_t *key_length)
{
    if (rule == NULL || rule->selector == NULL
        || scratch == NULL || type == NULL || key_length == NULL)
        return NULL;
    if (rule->has_fast_key && rule->type != SELECTOR_TAG) return NULL;
    const char *text = NULL;
    size_t length = 0;
    if (!style_rule_matcher_compound(rule, &text, &length)) return NULL;
    return style_compound_index_key_ex(
        text, length, scratch, capacity, type, key_length,
        !rule->has_fast_key, true);
}

/* Past the string, bracket or parenthesis block opening at `at`. */
static size_t style_index_skip_block(const char *text, size_t length,
                                     size_t at)
{
    char open = text[at];
    if (open == '"' || open == '\'') {
        for (at++; at < length; at++) {
            if (text[at] == '\\') at++;
            else if (text[at] == open) return at + 1;
        }
        return length;
    }
    char close = open == '(' ? ')' : ']';
    unsigned depth = 0;
    for (; at < length; at++) {
        char value = text[at];
        if (value == '\\') at++;
        else if (value == '"' || value == '\'')
            at = style_index_skip_block(text, length, at) - 1;
        else if (value == open) depth++;
        else if (value == close && --depth == 0) return at + 1;
    }
    return length;
}

#define STYLE_RULE_INDEX_OPTION_LIMIT 16u
typedef bool (*StyleRuleOptionVisit)(void *context, SelectorType type,
                                     const char *key, size_t length);

/* The options of one :is()/:where() argument [at, end): their number when
   each ends on a compound with a leading class or id (calling `visit`, when
   given, with each key; it stops the walk by returning true), else 0. */
static size_t style_index_list_keys(const char *text, size_t at, size_t end,
                                    StyleRuleOptionVisit visit,
                                    void *context)
{
    size_t options = 0;
    while (at < end) {
        size_t item_end = at;
        while (item_end < end && text[item_end] != ',') {
            char value = text[item_end];
            item_end = value == '\\' ? item_end + 2
                : value == '(' || value == '[' || value == '"'
                  || value == '\'' ? style_index_skip_block(text, end, item_end)
                : item_end + 1;
        }
        if (item_end > end) item_end = end;
        const char *option = text + at;
        size_t length = item_end - at;
        trim(&option, &length);
        size_t start = length == 0 ? 0
            : style_selector_rightmost_compound_start(option, length);
        char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
        SelectorType type = SELECTOR_TAG;
        size_t key_length = 0;
        const char *key = start >= length ? NULL
            : style_compound_index_key_ex(option + start, length - start,
                                          scratch, sizeof(scratch), &type,
                                          &key_length, true, true);
        if (key == NULL || ++options > STYLE_RULE_INDEX_OPTION_LIMIT)
            return 0;
        if (visit != NULL && visit(context, type, key, key_length))
            return options;
        at = item_end + 1;
    }
    return options;
}

/* The options of the first :is()/:where() of the rule's rightmost compound
   whose options all end on a compound with a leading class or id (see
   style_index_list_keys), at most STYLE_RULE_INDEX_OPTION_LIMIT; 0 when it
   has none. An element the rule matches matches one option, so carries its
   key: the rule index files the rule in one bucket per key instead of the
   universal range. Only the index reads these keys, as it reads the
   derived ones. */
static size_t style_rule_index_option_keys(const StyleRule *rule,
                                           StyleRuleOptionVisit visit,
                                           void *context)
{
    const char *text = NULL;
    size_t length = 0;
    if (rule == NULL || rule->has_fast_key || rule->selector == NULL
        || memchr(rule->selector, '(', rule->selector_length) == NULL
        || !style_rule_matcher_compound(rule, &text, &length)) return 0;
    for (size_t at = 0; at < length;) {
        char value = text[at];
        if (value == '\\') {
            at += 2;
            continue;
        }
        if (value == '"' || value == '\'' || value == '[' || value == '(') {
            at = style_index_skip_block(text, length, at);
            continue;
        }
        if (value != ':' || (at + 1 < length && text[at + 1] == ':')) {
            at += value == ':' ? 2 : 1;
            continue;
        }
        size_t name = at + 1;
        size_t open = skip_selector_identifier(text, length, name);
        at = open > name ? open : name;
        if (open >= length || text[open] != '('
            || !((open - name == 2 && strncasecmp(text + name, "is", 2) == 0)
                 || (open - name == 5
                     && strncasecmp(text + name, "where", 5) == 0)))
            continue;
        size_t close = style_index_skip_block(text, length, open);
        if (close > length || text[close - 1] != ')') return 0;
        at = close;
        size_t options = style_index_list_keys(text, open + 1, close - 1,
                                               NULL, NULL);
        if (options == 0) continue;
        if (visit != NULL)
            (void) style_index_list_keys(text, open + 1, close - 1, visit,
                                         context);
        return options;
    }
    return 0;
}

/* The key a rule is indexed under: its stored class/id fast key, else a
   derived id/class/attribute key (also upgrading tag-keyed rules such as
   `div.md\:flex` or `button[data-x]`), else its stored tag key; NULL for a
   rule that stays in the universal range or uses :is()/:where() option keys. */
static const char *style_rule_index_key(
    const StyleRule *rule, char *scratch, SelectorType *type,
    size_t *key_length)
{
    if (rule->has_fast_key && rule->type != SELECTOR_TAG) {
        *type = (SelectorType) rule->type;
        *key_length = rule->fast_key_length;
        return style_rule_fast_key(rule);
    }
    const char *derived = style_rule_index_derived_key(
        rule, scratch, STYLE_SELECTOR_IDENTIFIER_CAPACITY, type, key_length);
    if (derived != NULL) return derived;
    if (rule->has_fast_key) {
        *type = (SelectorType) rule->type;
        *key_length = rule->fast_key_length;
        return style_rule_fast_key(rule);
    }
    return NULL;
}

static bool style_rule_bucket_key_matches(
    const Stylesheet *sheet, const StyleRuleIndexBucket *bucket,
    SelectorType type, const char *text, size_t length, uint32_t hash,
    PseudoElement pseudo)
{
    if (bucket->representative == STYLE_RULE_INDEX_EMPTY
        || bucket->hash != hash) return false;
    uint32_t rep_word = bucket->representative;
    uint32_t rep_index = rep_word & STYLE_BUCKET_REP_INDEX_MASK;
    if (rep_index >= sheet->count) return false;
    const StyleRule *rule = &sheet->rules[rep_index];
    if (rule->pseudo != pseudo) return false;
    if ((rep_word & STYLE_BUCKET_REP_OPTION) != 0) return true;
    SelectorType rep_type = (SelectorType) (
        (rep_word >> STYLE_BUCKET_REP_TYPE_SHIFT) & 3u);
    if (rep_type != type) return false;
    if ((rep_word & STYLE_BUCKET_REP_FAST) != 0) {
        return rule->fast_key_length == length
            && style_rule_key_text_equal(type, style_rule_fast_key(rule),
                                         text, length);
    }
    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    size_t rep_length = 0;
    const char *rep_key = style_rule_index_derived_key(
        rule, scratch, sizeof(scratch), &rep_type, &rep_length);
    return rep_key == NULL
        || (rep_type == type && rep_length == length
            && style_rule_key_text_equal(type, rep_key, text, length));
}

StyleRuleIndexBucket *style_rule_find_bucket(
    const Stylesheet *sheet, SelectorType type, const char *text,
    size_t length, bool create, PseudoElement pseudo)
{
    if (sheet == NULL || sheet->rule_index_slots == NULL
        || sheet->rule_index_bucket_count == 0 || text == NULL) return NULL;
    uint32_t hash = style_rule_key_hash(type, text, length)
        ^ ((uint32_t) pseudo * UINT32_C(0x9e3779b9));
    size_t mask = sheet->rule_index_bucket_count - 1;
    size_t slot = (size_t) hash & mask;
    for (size_t probes = 0; probes < sheet->rule_index_bucket_count;
         probes++, slot = (slot + 1) & mask) {
        uint32_t index = sheet->rule_index_slots[slot];
        if (index == 0) {
            if (!create) return NULL;
            Stylesheet *mutable_sheet = (Stylesheet *) sheet;
            if (sheet->rule_index_payload_count
                == sheet->rule_index_payload_capacity) {
                size_t capacity = sheet->rule_index_payload_capacity;
                size_t keys = sheet->rule_index_key_limit;
                capacity = capacity == 0 ? 128u
                    : capacity > keys / 2u ? keys : capacity * 2u;
                if (capacity > keys) capacity = keys;
                if (capacity <= sheet->rule_index_payload_count
                    || capacity > UINT32_MAX
                    || capacity > SIZE_MAX / sizeof(StyleRuleIndexBucket))
                    return NULL;
                StyleRuleIndexBucket *grown = budget_realloc(
                    sheet->budget, sheet->rule_index_buckets,
                    capacity * sizeof(*grown));
                if (grown == NULL) return NULL;
                mutable_sheet->rule_index_buckets = grown;
                mutable_sheet->rule_index_payload_capacity = capacity;
            }
            index = (uint32_t) mutable_sheet->rule_index_payload_count++;
            StyleRuleIndexBucket *bucket = &sheet->rule_index_buckets[index];
            *bucket = (StyleRuleIndexBucket) {
                .hash = hash, .representative = STYLE_RULE_INDEX_EMPTY
            };
            sheet->rule_index_slots[slot] = index + 1u;
            return bucket;
        }
        StyleRuleIndexBucket *bucket = &sheet->rule_index_buckets[index - 1u];
        if (style_rule_bucket_key_matches(sheet, bucket, type, text, length,
                                          hash, pseudo)) return bucket;
    }
    return NULL;
}

static void stylesheet_compact_storage(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
#define STYLE_SHRINK(field, count_field, capacity_field) do { \
        if (sheet->count_field != 0 \
            && sheet->capacity_field > sheet->count_field) { \
            void *compact = budget_realloc( \
                sheet->budget, sheet->field, \
                sheet->count_field * sizeof(*sheet->field)); \
            if (compact != NULL) { \
                sheet->field = compact; \
                sheet->capacity_field = sheet->count_field; \
            } \
        } \
    } while (0)
    STYLE_SHRINK(rules, count, capacity);
    STYLE_SHRINK(declarations, declaration_count, declaration_capacity);
    STYLE_SHRINK(declaration_values, declaration_value_bytes,
                 declaration_value_capacity);
    STYLE_SHRINK(variables, variable_count, variable_capacity);
    STYLE_SHRINK(custom_rules, custom_rule_count, custom_rule_capacity);
    STYLE_SHRINK(transition_rules, transition_rule_count,
                 transition_rule_capacity);
    STYLE_SHRINK(deferred_instructions, deferred_instruction_count,
                 deferred_instruction_capacity);
    STYLE_SHRINK(generated_texts, generated_text_count,
                 generated_text_capacity);
    STYLE_SHRINK(counter_operation_sets, counter_operation_set_count,
                 counter_operation_set_capacity);
    STYLE_SHRINK(image_urls, image_url_count, image_url_capacity);
#undef STYLE_SHRINK
}

/* Files one rule under each distinct key of its :is() options: counting
   (style_rule_option_count, creating buckets) or filling the entries
   (style_rule_option_fill, each bucket's `first` its cursor). */
typedef struct {
    Stylesheet *sheet;
    uint32_t rule;
    /* Filed in the bucket's tail (StyleRuleIndexBucket.unscoped). */
    bool tail;
    bool failed;
    size_t limit;
    size_t used;
    /* Bucket indices, not pointers: creating a bucket may move them. */
    uint32_t buckets[STYLE_RULE_INDEX_OPTION_LIMIT];
} StyleRuleOptionFile;

static StyleRuleIndexBucket *style_rule_option_bucket(
    StyleRuleOptionFile *file, SelectorType type, const char *key,
    size_t length, bool create)
{
    const StyleRule *rule = &file->sheet->rules[file->rule];
    StyleRuleIndexBucket *bucket = style_rule_find_bucket(
        file->sheet, type, key, length, create, (PseudoElement) rule->pseudo);
    if (bucket == NULL) {
        file->failed = true;
        return NULL;
    }
    uint32_t index = (uint32_t) (bucket - file->sheet->rule_index_buckets);
    for (size_t i = 0; i < file->used; i++)
        if (file->buckets[i] == index) return NULL;
    file->buckets[file->used++] = index;
    return bucket;
}

static bool style_rule_option_count(void *context, SelectorType type,
                                    const char *key, size_t length)
{
    StyleRuleOptionFile *file = context;
    StyleRuleIndexBucket *bucket =
        style_rule_option_bucket(file, type, key, length, true);
    if (bucket != NULL) {
        if (type == SELECTOR_ATTRIBUTE)
            file->sheet->rule_index_has_attributes = true;
        if (bucket->representative == STYLE_RULE_INDEX_EMPTY)
            bucket->representative = file->rule | STYLE_BUCKET_REP_OPTION;
        bucket->count++;
        if (!file->tail) bucket->unscoped++;
    }
    return file->failed;
}

static bool style_rule_option_fill(void *context, SelectorType type,
                                   const char *key, size_t length)
{
    StyleRuleOptionFile *file = context;
    StyleRuleIndexBucket *bucket =
        style_rule_option_bucket(file, type, key, length, false);
    if (bucket != NULL) {
        if (bucket->first >= file->limit) file->failed = true;
        else file->sheet->rule_index_entries[bucket->first++] = file->rule;
    }
    return file->failed;
}

/* Same-binary A/B switch for host and PSP validation builds:
   TILEFINCH_RULE_INDEX_TREE_GROUPS=0 files every shadow-tree <style> rule
   with the document's rules, as before the tree groups. A shipping build
   always groups. */
static bool stylesheet_rule_tree_groups_enabled(void)
{
#if TILEFINCH_LAB_ENVIRONMENT
    static int enabled = -1;
    if (enabled < 0) {
        const char *value =
            tilefinch_lab_getenv("TILEFINCH_RULE_INDEX_TREE_GROUPS");
        enabled = value == NULL || strcmp(value, "0") != 0;
    }
    return enabled != 0;
#else
    return true;
#endif
}

/* Builds Stylesheet.rule_index_groups for a sheet with a shadow tree's
   <style>. Without it (none, too many rules, or a refused allocation)
   every rule keeps group 0, as before the groups. */
static void stylesheet_prepare_rule_groups(Stylesheet *sheet)
{
    _Static_assert(STYLE_SHADOW_SCOPE_LIMIT <= UINT16_MAX
                   && STYLE_SHADOW_SCOPE_LIMIT
                      < (UINT32_C(1) << (32u - STYLE_RULE_TREE_GROUP_INDEX_BITS)),
                   "every tree group fits its uint16_t and the packed sort key");
    if (sheet->scopes.shadow_scope_count == 0
        || sheet->count >= STYLE_RULE_TREE_GROUP_RULE_LIMIT
        || !stylesheet_rule_tree_groups_enabled()) return;
    stylesheet_prepare_shadow_carriers(sheet);
    if (sheet->shadow_carrier_count == 0) return;
    uint16_t *groups = budget_calloc(sheet->budget, sheet->count,
                                     sizeof(*groups));
    if (groups == NULL) {
        stylesheet_release_shadow_carriers(sheet);
        return;
    }
    uint64_t shadow_only = sheet->scopes.adopted_scopes_failed
        ? 0 : sheet->scopes.adopted_shadow_only_mask;
    bool grouped = false;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        /* A rule of a sheet only shadow roots adopt is admitted by its
           adopting roots, not a <style>'s tree; it stays in group 0. */
        if (shadow_only != 0
            && (style_adopted_source_bit(sheet, rule->order) & shadow_only)
                != 0) continue;
        groups[i] = (uint16_t) style_shadow_carrier_group(
            sheet, style_shadow_scope_carrier(sheet, rule->order));
        if (groups[i] != 0) grouped = true;
    }
    if (!grouped) {
        budget_free(sheet->budget, groups);
        stylesheet_release_shadow_carriers(sheet);
        return;
    }
    sheet->rule_index_groups = groups;
}

static int compare_rule_tail_keys(const void *left, const void *right)
{
    uint32_t a = *(const uint32_t *) left, b = *(const uint32_t *) right;
    return a == b ? 0 : a < b ? -1 : 1;
}

/* Sorts the entries [begin, end), ascending by rule index, by (tree group,
   rule index): group 0 (adopted-scoped rules) stays first. */
static void stylesheet_sort_rule_tail(Stylesheet *sheet, uint32_t begin,
                                      uint32_t end)
{
    uint32_t *entries = sheet->rule_index_entries;
    const uint16_t *groups = sheet->rule_index_groups;
    bool grouped = false;
    for (uint32_t i = begin; !grouped && i < end; i++)
        grouped = groups[entries[i]] != 0;
    if (!grouped || end - begin < 2u) return;
    for (uint32_t i = begin; i < end; i++)
        entries[i] |= (uint32_t) groups[entries[i]]
            << STYLE_RULE_TREE_GROUP_INDEX_BITS;
    qsort(entries + begin, end - begin, sizeof(*entries),
          compare_rule_tail_keys);
    for (uint32_t i = begin; i < end; i++)
        entries[i] &= STYLE_RULE_TREE_GROUP_RULE_LIMIT - 1u;
}

size_t stylesheet_rules_tested_per_element(Stylesheet *sheet)
{
    if (sheet == NULL) return 0;
    stylesheet_prepare_rule_index(sheet);
    return sheet->rule_index_ready
        ? sheet->rule_index_universal_unscoped_ends[PSEUDO_NONE]
        : sheet->count;
}

static bool style_rule_is_dead_never_match(const Stylesheet *sheet,
                                           size_t rule_index)
{
    const StyleRule *rule = &sheet->rules[rule_index];
    if (rule->selector == NULL
        || memchr(rule->selector, ':', rule->selector_length) == NULL) {
        return false;
    }
    /* style_selector_compile() skips any rule with a direct never-match
       pseudo-class, so a compiled offset proves the rule is live in O(1). */
    if (sheet->selector_program_ready
        && sheet->selector_program_offsets != NULL
        && sheet->selector_program_offsets[rule_index] != UINT16_MAX) {
        return false;
    }
    return style_selector_has_direct_never_match_pseudo(
        rule->selector, rule->selector_length);
}

void stylesheet_prepare_rule_index(Stylesheet *sheet)
{
    stylesheet_prepare_custom_rule_index(sheet);
    stylesheet_prepare_selector_program(sheet);
    if (sheet == NULL || sheet->budget == NULL || sheet->rule_index_ready
        || sheet->rule_index_attempted) return;
    sheet->rule_index_attempted = true;
    stylesheet_compact_storage(sheet);
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_DISABLE_STYLE_INDEX") != NULL) return;
#endif
    if (sheet->count == 0 || sheet->count > STYLE_BUCKET_REP_INDEX_MASK
        || sheet->count > SIZE_MAX / 2u
        || sheet->count > SIZE_MAX / sizeof(uint32_t)) return;

    /* Option rules file under up to STYLE_RULE_INDEX_OPTION_LIMIT keys. */
    size_t keys = sheet->count;
    for (size_t i = 0; i < sheet->count; i++) {
        size_t options = style_rule_index_option_keys(
            &sheet->rules[i], NULL, NULL);
        if (options > 1u && keys <= SIZE_MAX / 4u - options)
            keys += options - 1u;
    }
    if (keys > SIZE_MAX / 4u) return;
    size_t bucket_count = 16;
    while (bucket_count < keys * 2u) {
        if (bucket_count > SIZE_MAX / 2u) return;
        bucket_count *= 2u;
    }
    if (bucket_count > SIZE_MAX / sizeof(uint32_t)) return;
    uint32_t *slots = budget_calloc(
        sheet->budget, bucket_count, sizeof(*slots));
    uint32_t *entries = budget_malloc(
        sheet->budget, sheet->count * sizeof(*entries));
    if (slots == NULL || entries == NULL) {
        budget_free(sheet->budget, slots);
        budget_free(sheet->budget, entries);
        return;
    }
    sheet->rule_index_slots = slots;
    sheet->rule_index_entries = entries;
    sheet->rule_index_bucket_count = bucket_count;
    sheet->rule_index_key_limit = keys;

    char key_scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    sheet->rule_index_derived_keys = 0;
    size_t universal_count = 0, option_entries = 0;
    uint32_t universal_counts[PSEUDO_COUNT] = {0};
    uint32_t universal_scoped[PSEUDO_COUNT] = {0};
    /* Rules of adopted sheets only shadow roots adopt are kept after the
       other rules of each range, so elements outside every adopting
       carrier never see them as candidates. */
    uint64_t shadow_only = sheet->scopes.adopted_scopes_failed
        ? 0 : sheet->scopes.adopted_shadow_only_mask;
    sheet->rule_index_scoped_split = false;
    /* Rules of shadow trees' <style>s go there too, and are then sorted
       by tree (stylesheet_sort_rule_tail). */
    stylesheet_prepare_rule_groups(sheet);
    const uint16_t *groups = sheet->rule_index_groups;
    _Static_assert(PSEUDO_NONE == 0 && PSEUDO_BEFORE == 1 && PSEUDO_AFTER == 2
                   && PSEUDO_PLACEHOLDER == 3 && PSEUDO_COUNT == 4,
                   "rule-index partitions must cover every pseudo element");
    size_t skipped_dead = 0;
    uint8_t *dead_bits = budget_calloc(
        sheet->budget, (sheet->count + 7u) / 8u, 1u);
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        if (rule->pseudo >= PSEUDO_COUNT) {
            budget_free(sheet->budget, dead_bits);
            stylesheet_drop_rule_index(sheet);
            sheet->rule_index_attempted = true;
            return;
        }
        if (style_rule_is_dead_never_match(sheet, i)) {
            if (dead_bits != NULL) dead_bits[i >> 3] |= (uint8_t) (1u << (i & 7u));
            skipped_dead++;
            continue;
        }
        bool scoped = shadow_only != 0
            && (style_adopted_source_bit(sheet, rule->order)
                & shadow_only) != 0;
        if (scoped) sheet->rule_index_scoped_split = true;
        bool tail = scoped || (groups != NULL && groups[i] != 0);
        SelectorType key_type = SELECTOR_TAG;
        size_t length = 0;
        const char *fast_key = style_rule_index_key(
            rule, key_scratch, &key_type, &length);
        if (fast_key == NULL && !rule->has_fast_key) {
            StyleRuleOptionFile file = {
                .sheet = sheet, .rule = (uint32_t) i, .tail = tail
            };
            if (style_rule_index_option_keys(rule, NULL, NULL) != 0) {
                (void) style_rule_index_option_keys(
                    rule, style_rule_option_count, &file);
                if (file.failed) {
                    budget_free(sheet->budget, dead_bits);
                    stylesheet_drop_rule_index(sheet);
                    sheet->rule_index_attempted = true;
                    return;
                }
                option_entries += file.used - 1u;
                continue;
            }
            universal_count++;
            universal_counts[rule->pseudo]++;
            if (tail) universal_scoped[rule->pseudo]++;
            continue;
        }
        if (fast_key == NULL) {
            budget_free(sheet->budget, dead_bits);
            stylesheet_drop_rule_index(sheet);
            sheet->rule_index_attempted = true;
            return;
        }
        if (!rule->has_fast_key || key_type != (SelectorType) rule->type)
            sheet->rule_index_derived_keys++;
        if (key_type == SELECTOR_ATTRIBUTE)
            sheet->rule_index_has_attributes = true;
        StyleRuleIndexBucket *bucket = style_rule_find_bucket(
            sheet, key_type, fast_key, length, true,
            (PseudoElement) rule->pseudo);
        if (bucket == NULL) {
            budget_free(sheet->budget, dead_bits);
            stylesheet_drop_rule_index(sheet);
            sheet->rule_index_attempted = true;
            return;
        }
        if (bucket->representative == STYLE_RULE_INDEX_EMPTY) {
            bool rep_fast = rule->has_fast_key
                && key_type == (SelectorType) rule->type;
            bucket->representative = (uint32_t) i
                | (((uint32_t) key_type & 3u) << STYLE_BUCKET_REP_TYPE_SHIFT)
                | (rep_fast ? STYLE_BUCKET_REP_FAST : 0u);
        }
        bucket->count++;
        if (!tail) bucket->unscoped++;
    }
    size_t entry_count = sheet->count - skipped_dead + option_entries;
    if (option_entries != 0) {
        entries = entry_count > UINT32_MAX
                || entry_count > SIZE_MAX / sizeof(*entries) ? NULL
            : budget_realloc(sheet->budget, sheet->rule_index_entries,
                             entry_count * sizeof(*entries));
        if (entries == NULL) {
            budget_free(sheet->budget, dead_bits);
            stylesheet_drop_rule_index(sheet);
            sheet->rule_index_attempted = true;
            return;
        }
        sheet->rule_index_entries = entries;
    }
    size_t next = universal_count;
    for (size_t i = 0; i < bucket_count; i++) {
        if (slots[i] == 0) continue;
        StyleRuleIndexBucket *bucket =
            &sheet->rule_index_buckets[slots[i] - 1u];
        bucket->first = (uint32_t) next;
        next += bucket->count;
    }
    if (next != entry_count) {
        budget_free(sheet->budget, dead_bits);
        stylesheet_drop_rule_index(sheet);
        sheet->rule_index_attempted = true;
        return;
    }
    uint32_t universal_at[PSEUDO_COUNT] = {0};
    for (size_t i = 1; i < PSEUDO_COUNT; i++)
        universal_at[i] = universal_at[i - 1] + universal_counts[i - 1];
    uint32_t universal_scoped_at[PSEUDO_COUNT];
    for (size_t i = 0; i < PSEUDO_COUNT; i++) {
        sheet->rule_index_universal_ends[i] = universal_at[i] + universal_counts[i];
        sheet->rule_index_universal_unscoped_ends[i] =
            sheet->rule_index_universal_ends[i] - universal_scoped[i];
        universal_scoped_at[i] = sheet->rule_index_universal_unscoped_ends[i];
    }
    /* Unscoped rules first, then the tail (scoped and grouped ones), each
       pass ascending. Skip pass 1 entirely when neither scoped split nor
       grouping can put any rule in the tail. */
    int pass_limit = (sheet->rule_index_scoped_split || groups != NULL) ? 2 : 1;
    for (int pass = 0; pass < pass_limit; pass++) {
        for (size_t i = 0; i < sheet->count; i++) {
            bool dead = dead_bits != NULL
                ? ((dead_bits[i >> 3] >> (i & 7u)) & 1u) != 0
                : style_rule_is_dead_never_match(sheet, i);
            if (dead) continue;
            const StyleRule *rule = &sheet->rules[i];
            bool tail = (sheet->rule_index_scoped_split
                         && (style_adopted_source_bit(sheet, rule->order)
                             & shadow_only) != 0)
                || (groups != NULL && groups[i] != 0);
            if (pass == 1 && !tail) continue;
            SelectorType key_type = SELECTOR_TAG;
            size_t key_length = 0;
            const char *fast_key = style_rule_index_key(
                rule, key_scratch, &key_type, &key_length);
            if (fast_key == NULL && !rule->has_fast_key
                && style_rule_index_option_keys(rule, NULL, NULL) != 0) {
                if (tail != (pass == 1)) continue;
                StyleRuleOptionFile file = {
                    .sheet = sheet, .rule = (uint32_t) i, .tail = tail,
                    .limit = entry_count
                };
                (void) style_rule_index_option_keys(
                    rule, style_rule_option_fill, &file);
                if (file.failed) {
                    budget_free(sheet->budget, dead_bits);
                    stylesheet_drop_rule_index(sheet);
                    sheet->rule_index_attempted = true;
                    return;
                }
                continue;
            }
            if (fast_key == NULL && !rule->has_fast_key) {
                if (pass == 0)
                    entries[tail ? universal_scoped_at[rule->pseudo]++
                                 : universal_at[rule->pseudo]++] =
                        (uint32_t) i;
                continue;
            }
            if (tail != (pass == 1)) continue;
            StyleRuleIndexBucket *bucket = fast_key == NULL ? NULL
                : style_rule_find_bucket(
                      sheet, key_type, fast_key, key_length, false,
                      (PseudoElement) rule->pseudo);
            if (bucket == NULL || bucket->first >= entry_count) {
                budget_free(sheet->budget, dead_bits);
                stylesheet_drop_rule_index(sheet);
                sheet->rule_index_attempted = true;
                return;
            }
            entries[bucket->first++] = (uint32_t) i;
        }
    }
    for (size_t i = 0; i < sheet->rule_index_payload_count; i++) {
        sheet->rule_index_buckets[i].first -= sheet->rule_index_buckets[i].count;
    }
    if (groups != NULL) {
        for (size_t i = 0; i < sheet->rule_index_payload_count; i++) {
            const StyleRuleIndexBucket *bucket = &sheet->rule_index_buckets[i];
            stylesheet_sort_rule_tail(sheet, bucket->first + bucket->unscoped,
                                      bucket->first + bucket->count);
        }
        for (size_t i = 0; i < PSEUDO_COUNT; i++)
            stylesheet_sort_rule_tail(
                sheet, sheet->rule_index_universal_unscoped_ends[i],
                sheet->rule_index_universal_ends[i]);
    }
    sheet->rule_index_universal_count = universal_count;
    sheet->rule_index_bytes = bucket_count * sizeof(*slots)
                              + sheet->rule_index_payload_capacity
                                * sizeof(*sheet->rule_index_buckets)
                              + entry_count * sizeof(*entries)
                              + (groups == NULL ? 0
                                 : sheet->count * sizeof(*groups));
    stylesheet_prepare_rule_filters(sheet, dead_bits);
    budget_free(sheet->budget, dead_bits);
    sheet->rule_index_ready = true;
}

static void update_cascade_ranges(Stylesheet *sheet)
{
    for (size_t phase = 0; phase < 4; phase++) {
        sheet->cascade_starts[phase] = sheet->count;
        sheet->cascade_ends[phase] = sheet->count;
    }
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        size_t phase = rule->important
            ? (rule->origin == 0 ? CASCADE_AUTHOR_IMPORTANT
                                 : CASCADE_USER_IMPORTANT)
            : (rule->origin == 0 ? CASCADE_AUTHOR_NORMAL
                                 : CASCADE_USER_NORMAL);
        if (sheet->cascade_starts[phase] == sheet->count) {
            sheet->cascade_starts[phase] = i;
        }
        sheet->cascade_ends[phase] = i + 1;
    }
}

static void stylesheet_rank_layer_children(Stylesheet *sheet,
                                           unsigned parent,
                                           unsigned *next_rank)
{
    for (size_t i = 0; i < sheet->layer_count; i++) {
        if (sheet->layer_parents[i] != parent) continue;
        stylesheet_rank_layer_children(sheet, (unsigned) i, next_rank);
        sheet->layer_ranks[i] = (uint8_t) (*next_rank)++;
    }
}

static void stylesheet_refresh_layer_keys(Stylesheet *sheet)
{
    unsigned next_rank = 1;
    stylesheet_rank_layer_children(sheet, UINT8_MAX, &next_rank);
    for (size_t i = 0; i < sheet->count; i++) {
        if (sheet->rules[i].layer == UINT16_MAX) continue;
        unsigned id = sheet->rules[i].layer & UINT8_MAX;
        if (id < sheet->layer_count) {
            sheet->rules[i].layer =
                ((unsigned) sheet->layer_ranks[id] << 8) | id;
        }
    }
    for (size_t i = 0; i < sheet->custom_rule_count; i++) {
        if (sheet->custom_rules[i].layer == UINT_MAX) continue;
        unsigned id = sheet->custom_rules[i].layer & UINT8_MAX;
        if (id < sheet->layer_count) {
            sheet->custom_rules[i].layer =
                ((unsigned) sheet->layer_ranks[id] << 8) | id;
        }
    }
    for (size_t i = 0; i < sheet->transition_rule_count; i++) {
        if (sheet->transition_rules[i].layer == UINT_MAX) continue;
        unsigned id = sheet->transition_rules[i].layer & UINT8_MAX;
        if (id < sheet->layer_count) {
            sheet->transition_rules[i].layer =
                ((unsigned) sheet->layer_ranks[id] << 8) | id;
        }
    }
}

static void stylesheet_finalize_rule_order(Stylesheet *sheet)
{
    if (sheet == NULL) return;
    stylesheet_refresh_layer_keys(sheet);
    if (sheet->count > 1) {
        qsort(sheet->rules, sheet->count, sizeof(*sheet->rules),
              compare_rules);
    }
    sheet->focus_rule_index_ready = false;
    sheet->has_rule_index_ready = false;
    update_cascade_ranges(sheet);
    sheet->rule_batch_dirty = false;
}

bool stylesheet_build(Stylesheet *sheet, Budget *budget,
                      const PocDocument *document, int viewport_width)
{
    ViewportContext viewport;
    if (!viewport_context_init(&viewport, viewport_width, 272,
                               viewport_width, 272)) return false;
    return stylesheet_build_context(sheet, budget, document, &viewport);
}

static bool stylesheet_initialize(
    Stylesheet *sheet, Budget *budget, int viewport_width, int viewport_height,
    int device_width, int device_height)
{
    if (sheet == NULL || budget == NULL || viewport_width <= 0
        || viewport_height <= 0) return false;
    memset(sheet, 0, sizeof(*sheet));
    sheet->budget = budget;
    sheet->build_generation = stylesheet_next_generation();
    sheet->viewport_width = viewport_width;
    sheet->viewport_height = viewport_height;
    sheet->device_width = device_width;
    sheet->device_height = device_height;
    sheet->prefers_dark = stylesheet_prefers_dark_color_scheme();
    sheet->current_layer = UINT_MAX;
    memset(sheet->layer_parents, UINT8_MAX, sizeof(sheet->layer_parents));
    stylesheet_read_trace_environment(sheet);
    sheet->resolve_scratch = budget_calloc(
        budget, 1, sizeof(*sheet->resolve_scratch));
    return sheet->resolve_scratch != NULL;
}

static TILEFINCH_OUT_OF_LINE bool stylesheet_initialize_document(
    Stylesheet *sheet, Budget *budget, const PocDocument *document,
    const ViewportContext *viewport, bool defer_document_rules)
{
    if (sheet == NULL || budget == NULL || document == NULL
        || document->html == NULL || viewport == NULL
        || viewport->css_width <= 0 || viewport->css_height <= 0) return false;
    if (!stylesheet_initialize(
            sheet, budget, viewport->css_width, viewport->css_height,
            viewport->screen_width > 0
                ? viewport->screen_width : viewport->device_width,
            viewport->screen_height > 0
                ? viewport->screen_height : viewport->device_height)) {
        return false;
    }
    sheet->block_inline_style_attributes =
        !tilefinch_csp_allows_style_attribute(
            &document->content_security_policy);
    sheet->noscript_rendered = document->noscript_rendered;
    sheet->font_text_pages = document->font_text_pages;
    sheet->api_registrations = document->registered_properties;
    sheet->noscript_images = document->noscript_images;
    sheet->document_rules_deferred = defer_document_rules;
    for (const DocumentRegisteredProperty *property = document->registered_properties;
         property != NULL; property = property->next) {
        if (!stylesheet_register_api_property(sheet, property)) {
            stylesheet_destroy(sheet);
            return false;
        }
    }
    return true;
}

bool stylesheet_build_context(Stylesheet *sheet, Budget *budget,
                              const PocDocument *document,
                              const ViewportContext *viewport)
{
    if (!stylesheet_initialize_document(sheet, budget, document, viewport,
                                        false)) return false;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    StyleCssParseContext parse = {
        .sheet = sheet,
        .discover_font_faces = true
    };
    bool parsed = collect_styles(
        &parse, root, &document->content_security_policy);
    parsed = parsed && style_css_parse_context_finish(&parse);
    if (!parsed) {
        style_css_parse_context_dispose(&parse);
        stylesheet_destroy(sheet);
        return false;
    }
    stylesheet_finalize_rule_order(sheet);
    /* Adopted sheets cascade after every document source. */
    if (!stylesheet_add_adopted_sheets(sheet, document)) {
        stylesheet_destroy(sheet);
        return false;
    }
    return true;
}

bool stylesheet_build_context_deferred(
    Stylesheet *sheet, Budget *budget, const PocDocument *document,
    const ViewportContext *viewport)
{
    return stylesheet_initialize_document(sheet, budget, document, viewport,
                                          true);
}

bool stylesheet_reset_document_rules(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL
        || sheet->viewport_width <= 0 || sheet->viewport_height <= 0) {
        return false;
    }
    Budget *budget = sheet->budget;
    int viewport_width = sheet->viewport_width;
    int viewport_height = sheet->viewport_height;
    int device_width = sheet->device_width;
    int device_height = sheet->device_height;
    bool block_inline_style_attributes =
        sheet->block_inline_style_attributes;
    bool noscript_rendered = sheet->noscript_rendered;
    uint64_t font_text_pages = sheet->font_text_pages;
    const DocumentRegisteredProperty *api_registrations = sheet->api_registrations;
    ImageNoscriptStore *noscript_images = sheet->noscript_images;
    stylesheet_destroy(sheet);
    bool initialized = stylesheet_initialize(
        sheet, budget, viewport_width, viewport_height, device_width,
        device_height);
    if (initialized) {
        sheet->document_rules_deferred = true;
        sheet->block_inline_style_attributes =
            block_inline_style_attributes;
        sheet->noscript_rendered = noscript_rendered;
        sheet->font_text_pages = font_text_pages;
        sheet->api_registrations = api_registrations;
        sheet->noscript_images = noscript_images;
        for (const DocumentRegisteredProperty *property = api_registrations;
             property != NULL; property = property->next) {
            if (!stylesheet_register_api_property(sheet, property)) {
                stylesheet_destroy(sheet);
                return false;
            }
        }
    }
    return initialized;
}

bool stylesheet_retarget_viewport(Stylesheet *sheet, int viewport_width,
                                  int viewport_height)
{
    if (sheet == NULL || viewport_width <= 0 || viewport_height <= 0
        || sheet->has_viewport_media_query) {
        return false;
    }
    if (sheet->viewport_width != viewport_width
        || sheet->viewport_height != viewport_height) {
        sheet->viewport_width = viewport_width;
        sheet->viewport_height = viewport_height;
        sheet->build_generation = stylesheet_next_generation();
    }
    return true;
}

bool stylesheet_begin_rule_batch(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL || sheet->rule_batch_active) {
        return false;
    }
    stylesheet_suffix_state_begin(sheet);
    sheet->rule_batch_active = true;
    sheet->rule_batch_dirty = false;
    return true;
}

bool stylesheet_end_rule_batch(Stylesheet *sheet)
{
    if (sheet == NULL || !sheet->rule_batch_active) return false;
    sheet->rule_batch_active = false;
    if (sheet->rule_batch_dirty) stylesheet_finalize_rule_order(sheet);
    stylesheet_suffix_state_finish(sheet, true);
    return true;
}

bool stylesheet_add_css(Stylesheet *sheet, const char *css, size_t length)
{
    return stylesheet_add_css_from_context(
        sheet, css, length, NULL, NULL, NULL);
}

void stylesheet_enable_static_custom_element_fallback(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->static_custom_element_fallback) return;
    sheet->static_custom_element_fallback = true;
    /* Matching changed without changing retained rules. Give layout/style
       reuse the same generation signal as an authored stylesheet mutation. */
    sheet->build_generation = stylesheet_next_generation();
}

bool stylesheet_add_css_from(Stylesheet *sheet, const char *css,
                             size_t length, const char *source_base_url)
{
    return stylesheet_add_css_from_context(
        sheet, css, length, source_base_url, NULL, NULL);
}

typedef bool (*StylesheetParseBody)(StyleCssParseContext *, const void *);

/* One parse scope owns scratch/origin restoration and suffix-index lifetime.
   As before, a rejected suffix may retain valid preceding rules: this is not
   an atomic rollback of authored declarations. */
static bool stylesheet_run_parse_transaction(
    Stylesheet *sheet, const char *base, const char *policy, unsigned origin,
    bool discover_font_faces, StyleParsedIrBuilder *parsed_ir,
    StylesheetParseBody body, const void *input)
{
    StyleResolveScratch saved_scratch = *sheet->resolve_scratch;
    unsigned saved_origin = sheet->current_origin;
    bool own_suffix_state = !sheet->rule_batch_active;
    if (own_suffix_state) stylesheet_suffix_state_begin(sheet);
    sheet->current_origin = origin;
    sheet->resolve_scratch->current_image_source_base = base;
    sheet->resolve_scratch->current_image_source_referrer_policy = policy;
    sheet->resolve_scratch->current_image_source_slot = 0;
    StyleCssParseContext parse = {
        .sheet = sheet, .parsed_ir = parsed_ir,
        .discover_font_faces = discover_font_faces
    };
    bool parsed = body(&parse, input);
    parsed = parsed && style_css_parse_context_finish(&parse);
    if (!parsed) style_css_parse_context_dispose(&parse);
    sheet->current_origin = saved_origin;
    *sheet->resolve_scratch = saved_scratch;
    if (parsed) {
        sheet->rule_batch_dirty = true;
        tilefinch_platform_trace_step("css-rule-order");
        if (!sheet->rule_batch_active) stylesheet_finalize_rule_order(sheet);
    }
    tilefinch_platform_trace_step("css-suffix-finish");
    if (own_suffix_state) stylesheet_suffix_state_finish(sheet, parsed);
    tilefinch_platform_trace_step("css-added");
    return parsed;
}

/* One source's parse: its policy is installed for the transaction and the
   enclosing policy restored afterwards, so it cannot outlive the source. */
static bool stylesheet_run_source_transaction(
    Stylesheet *sheet, const StyleSourceOptions *source, const char *base,
    const char *policy, StyleParsedIrBuilder *parsed_ir,
    StylesheetParseBody body, const void *input)
{
    StyleSourceOptions enclosing = sheet->source;
    sheet->source = source != NULL ? *source : (StyleSourceOptions) {0};
    bool parsed = stylesheet_run_parse_transaction(sheet, base, policy,
        sheet->current_origin, true, parsed_ir, body, input);
    sheet->source = enclosing;
    return parsed;
}

typedef struct { const char *css; size_t length; } StyleCssTextInput;

static bool stylesheet_parse_text_body(StyleCssParseContext *parse,
                                       const void *opaque)
{
    const StyleCssTextInput *input = opaque;
    TILEFINCH_WORK_ADD(css_bytes, input->length);
    return parse_css_range(parse, input->css, 0, input->length);
}

typedef struct {
    const unsigned char *data;
    size_t operation_count;
} StyleParsedIrInput;

static bool stylesheet_parse_ir_body(StyleCssParseContext *parse,
                                     const void *opaque)
{
    const StyleParsedIrInput *input = opaque;
    Stylesheet *sheet = parse->sheet;
    size_t at = sizeof(StyleParsedIrHeader);
    bool parsed = true;
    /* Container scopes as the parser entered them: the queries a scope
       left behind, and how deep inside a scope whose query could not be
       registered (its rules are skipped, as the parser skips them). */
    uint8_t previous[STYLE_PARSED_IR_CONTAINER_DEPTH];
    size_t depth = 0, skipped = 0;
    uint8_t outer_query = sheet->current_container_query;
    for (size_t i = 0; parsed && i < input->operation_count; i++) {
        StyleParsedIrOperation operation;
        memcpy(&operation, input->data + at, sizeof(operation));
        at += sizeof(operation);
        const char *selectors = (const char *) input->data + at;
        at += operation.selector_length;
        const char *declarations = (const char *) input->data + at;
        at += operation.declaration_length;
        if (operation.kind == STYLE_PARSED_IR_CONTAINER_BEGIN) {
            uint8_t query = 0;
            if (skipped != 0) {
                skipped++;
            } else if (!style_register_container_query(
                           sheet, selectors, operation.selector_length,
                           sheet->current_container_query, &query)) {
                parsed = false;
            } else if (query == 0) {
                skipped = 1;
            } else {
                previous[depth++] = sheet->current_container_query;
                sheet->current_container_query = query;
            }
            continue;
        }
        if (operation.kind == STYLE_PARSED_IR_CONTAINER_END) {
            if (skipped != 0) skipped--;
            else sheet->current_container_query = previous[--depth];
            continue;
        }
        if (skipped != 0) continue;
        if (operation.kind == STYLE_PARSED_IR_KEYFRAMES) {
            stylesheet_note_motion_source(sheet, selectors,
                operation.selector_length, declarations,
                operation.declaration_length, true);
            continue;
        }
        parsed = selector_list_to_rules(
            parse, selectors, operation.selector_length,
            declarations, operation.declaration_length);
    }
    sheet->current_container_query = outer_query;
    return parsed;
}

typedef struct {
    lxb_dom_node_t *const *elements;
    size_t count;
    const TilefinchContentSecurityPolicy *policy;
} StyleElementsInput;

static bool stylesheet_parse_elements_body(StyleCssParseContext *parse,
                                           const void *opaque)
{
    const StyleElementsInput *input = opaque;
    bool parsed = true;
    for (size_t i = 0; parsed && i < input->count; i++) {
        lxb_dom_node_t *element = input->elements[i];
        size_t name_length = 0;
        const char *name = document_element_name(element, &name_length);
        /* The caller hands over only <style> elements. */
        parsed = name != NULL && span_equal(name, name_length, "style")
            && stylesheet_parse_style_element(parse, element, input->policy);
    }
    return parsed;
}

static bool stylesheet_add_css_from_context_internal(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, StyleParsedIrBuilder *parsed_ir)
{
    if (sheet == NULL || sheet->budget == NULL
        || (css == NULL && length != 0)) return false;
    /* Empty response bodies are valid stylesheets.  Some transports expose
       them as a non-NULL sentinel while deterministic replay naturally uses
       { NULL, 0 }; both representations must be equivalent.  Returning
       before dropping the index also makes a semantic no-op allocation-free. */
    if (length == 0) return true;
    /* External UTF-8 byte streams consume their signature during decoding.
       Do not turn it into part of the first selector, or strip U+FEFF from
       authored CSS strings / the middle of a source. */
    if (source_base_url != NULL && length >= 3u
        && memcmp(css, "\xef\xbb\xbf", 3u) == 0) {
        css += 3;
        length -= 3u;
        if (length == 0) return true;
    }
    /* Parsing can append some valid rules before rejecting a malformed
       suffix.  Invalidate observers before the first possible mutation,
       including that conservative failure case. */
    sheet->build_generation = stylesheet_next_generation();
    char normalized_policy[STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY];
    const char *retained_policy = NULL;
    if (source_base_url != NULL) {
        if (!web_font_referrer_policy_normalize(
                source_referrer_policy, normalized_policy)) return false;
        retained_policy = normalized_policy;
    }
    StyleCssTextInput input = {css, length};
    return stylesheet_run_source_transaction(sheet, source, source_base_url,
        retained_policy, parsed_ir, stylesheet_parse_text_body, &input);
}

bool stylesheet_add_css_from_context(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source)
{
    return stylesheet_add_css_from_context_internal(
        sheet, css, length, source_base_url, source_referrer_policy, source,
        NULL);
}

struct StyleCssSlicedParse {
    Stylesheet *sheet;
    const char *css;
    size_t length;
    char *base;
    char policy[STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY];
    StyleSourceOptions source;
    StyleResolveScratch scratch;
    unsigned origin;
    StyleCssParseContext parse;
    bool own_batch;
    bool started;
    bool finished;
    bool failed;
};

/* Installs the source's parse policy, origin and resolve scratch for one
   slice, as stylesheet_run_parse_transaction does for a whole parse, and
   hands the enclosing values back in the out parameters. */
static void stylesheet_sliced_parse_enter(
    StyleCssSlicedParse *sliced, StyleSourceOptions *enclosing_source,
    StyleResolveScratch *enclosing_scratch, unsigned *enclosing_origin)
{
    Stylesheet *sheet = sliced->sheet;
    *enclosing_source = sheet->source;
    *enclosing_scratch = *sheet->resolve_scratch;
    *enclosing_origin = sheet->current_origin;
    sheet->source = sliced->source;
    *sheet->resolve_scratch = sliced->scratch;
    sheet->current_origin = sliced->origin;
}

static void stylesheet_sliced_parse_leave(
    StyleCssSlicedParse *sliced, const StyleSourceOptions *enclosing_source,
    const StyleResolveScratch *enclosing_scratch, unsigned enclosing_origin)
{
    Stylesheet *sheet = sliced->sheet;
    sliced->scratch = *sheet->resolve_scratch;
    sheet->source = *enclosing_source;
    *sheet->resolve_scratch = *enclosing_scratch;
    sheet->current_origin = enclosing_origin;
}

StyleCssSlicedParse *stylesheet_sliced_parse_begin(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source)
{
    if (sheet == NULL || sheet->budget == NULL
        || (css == NULL && length != 0)) return NULL;
    StyleCssSlicedParse *sliced = budget_calloc(
        sheet->budget, 1u, sizeof(*sliced));
    if (sliced == NULL) return NULL;
    if (source_base_url != NULL && length >= 3u
        && memcmp(css, "\xef\xbb\xbf", 3u) == 0) {
        css += 3;
        length -= 3u;
    }
    if (source_base_url != NULL) {
        size_t base_length = strlen(source_base_url);
        sliced->base = budget_malloc(sheet->budget, base_length + 1u);
        if (sliced->base == NULL
            || !web_font_referrer_policy_normalize(
                   source_referrer_policy, sliced->policy)) {
            budget_free(sheet->budget, sliced->base);
            budget_free(sheet->budget, sliced);
            return NULL;
        }
        memcpy(sliced->base, source_base_url, base_length + 1u);
    }
    sliced->sheet = sheet;
    sliced->css = css;
    sliced->length = length;
    if (source != NULL) sliced->source = *source;
    sliced->scratch = *sheet->resolve_scratch;
    sliced->scratch.current_image_source_base = sliced->base;
    sliced->scratch.current_image_source_referrer_policy =
        sliced->base != NULL ? sliced->policy : NULL;
    sliced->scratch.current_image_source_slot = 0;
    sliced->origin = sheet->current_origin;
    sliced->parse = (StyleCssParseContext) {
        .sheet = sheet, .discover_font_faces = true
    };
    return sliced;
}

StyleCssSliceResult stylesheet_sliced_parse_step(
    StyleCssSlicedParse *sliced, uint64_t deadline_us)
{
    if (sliced == NULL || sliced->failed) return STYLE_CSS_SLICE_FAILED;
    if (sliced->finished) return STYLE_CSS_SLICE_DONE;
    Stylesheet *sheet = sliced->sheet;
    if (!sliced->started) {
        if (sliced->length == 0) {
            sliced->finished = true;
            return STYLE_CSS_SLICE_DONE;
        }
        /* The batch defers rule ordering and index rebuilds to the end of
           the source, as one whole parse inside the loader's batch would.
           The sheet resolves no style until the parse finishes. */
        if (!sheet->rule_batch_active) {
            if (!stylesheet_begin_rule_batch(sheet)) {
                sliced->failed = true;
                return STYLE_CSS_SLICE_FAILED;
            }
            sliced->own_batch = true;
        }
        sheet->build_generation = stylesheet_next_generation();
        sliced->started = true;
        TILEFINCH_WORK_ADD(css_bytes, sliced->length);
    }
    StyleSourceOptions enclosing_source;
    StyleResolveScratch enclosing_scratch;
    unsigned enclosing_origin = 0;
    stylesheet_sliced_parse_enter(sliced, &enclosing_source,
                                  &enclosing_scratch, &enclosing_origin);
    StyleCssParseContext *parse = &sliced->parse;
    parse->resuming = parse->suspended;
    parse->suspended = false;
    parse->slice_items = 0;
    parse->slice_deadline_us = deadline_us != 0 ? deadline_us : 1u;
    bool parsed = parse_css_range(parse, sliced->css, 0, sliced->length);
    parse->slice_deadline_us = 0;
    /* A resume that could not descend its recorded path would skip rules. */
    if (parse->resuming) parsed = false;
    bool more = parsed && parse->suspended;
    if (parsed && !more) {
        parsed = style_css_parse_context_finish(parse);
        if (parsed) sheet->rule_batch_dirty = true;
    }
    stylesheet_sliced_parse_leave(sliced, &enclosing_source,
                                  &enclosing_scratch, enclosing_origin);
    if (!parsed) {
        sliced->failed = true;
        return STYLE_CSS_SLICE_FAILED;
    }
    if (more) return STYLE_CSS_SLICE_MORE;
    sliced->finished = true;
    if (sliced->own_batch) {
        sliced->own_batch = false;
        if (!stylesheet_end_rule_batch(sheet)) {
            sliced->failed = true;
            return STYLE_CSS_SLICE_FAILED;
        }
    }
    sheet->build_generation = stylesheet_next_generation();
    return STYLE_CSS_SLICE_DONE;
}

size_t stylesheet_sliced_parse_progress(const StyleCssSlicedParse *sliced)
{
    if (sliced == NULL) return 0;
    if (sliced->finished) return sliced->length;
    const StyleCssParseContext *parse = &sliced->parse;
    unsigned level = parse->resume_levels - 1u;
    return level < STYLE_CSS_RESUME_DEPTH ? parse->resume_at[level] : 0;
}

void stylesheet_sliced_parse_release(StyleCssSlicedParse *sliced)
{
    if (sliced == NULL) return;
    Stylesheet *sheet = sliced->sheet;
    if (!sliced->finished) {
        /* Abandoned midway: the rules parsed so far stay, as after a
           rejected suffix, and the caller discards or rebuilds the sheet. */
        style_css_parse_context_dispose(&sliced->parse);
        if (sliced->own_batch) (void) stylesheet_end_rule_batch(sheet);
    }
    budget_free(sheet->budget, sliced->base);
    budget_free(sheet->budget, sliced);
}

static void style_parsed_ir_builder_finish(
    StyleParsedIrBuilder *builder, int viewport_width, int viewport_height,
    size_t source_length, bool parsed,
    unsigned char **ir_data, size_t *ir_length)
{
    if (builder == NULL || builder->budget == NULL
        || ir_data == NULL || ir_length == NULL) return;
    if (parsed && builder->eligible && builder->operation_count != 0
        && builder->operation_count <= UINT32_MAX
        && builder->length <= UINT32_MAX
        /* A response cache keeps IR only when it beats the source; a
           constructed sheet's IR stands in for its parse (see
           stylesheet_parse_adopted_sheet) and is bounded there. */
        && (builder->length < source_length || builder->container_scopes)) {
        unsigned char *result = budget_realloc(
            builder->budget, builder->data, builder->length);
        if (result != NULL) {
            StyleParsedIrHeader header = {
                .magic = STYLE_PARSED_IR_MAGIC,
                .version = STYLE_PARSED_IR_VERSION,
                .flags = (uint16_t) (
                    (builder->has_motion_keyframes
                         ? STYLE_PARSED_IR_HAS_MOTION_KEYFRAMES : 0)
                    | (stylesheet_prefers_dark_color_scheme()
                         ? STYLE_PARSED_IR_PREFERS_DARK : 0)),
                .viewport_width = (uint32_t) viewport_width,
                .viewport_height = (uint32_t) viewport_height,
                .operation_count = (uint32_t) builder->operation_count,
                .payload_bytes = (uint32_t) (
                    builder->length - sizeof(StyleParsedIrHeader))
            };
            memcpy(result, &header, sizeof(header));
            *ir_data = result;
            *ir_length = builder->length;
            builder->data = NULL;
        }
    }
    budget_free(builder->budget, builder->data);
    builder->data = NULL;
}

static bool stylesheet_capture_ir(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, bool container_scopes,
    unsigned char **ir_data, size_t *ir_length);

bool stylesheet_add_css_from_context_capture_ir(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source,
    unsigned char **ir_data, size_t *ir_length)
{
    return stylesheet_capture_ir(sheet, css, length, source_base_url,
                                 source_referrer_policy, source, false,
                                 ir_data, ir_length);
}

static bool stylesheet_capture_ir(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, bool container_scopes,
    unsigned char **ir_data, size_t *ir_length)
{
    if (ir_data != NULL) *ir_data = NULL;
    if (ir_length != NULL) *ir_length = 0;
    if (sheet == NULL || sheet->budget == NULL
        || ir_data == NULL || ir_length == NULL) return false;
    StyleParsedIrBuilder builder = {
        .budget = sheet->budget,
        .length = sizeof(StyleParsedIrHeader),
        /* Finish retains only IR smaller than the source. Stop growing as
           soon as that is impossible; later operations cannot shrink it. */
        .maximum_length = length > STYLE_PARSED_IR_MAX_BYTES
                || container_scopes
            ? STYLE_PARSED_IR_MAX_BYTES : (length != 0 ? length - 1u : 0),
        .eligible = length > sizeof(StyleParsedIrHeader),
        .container_scopes = container_scopes
    };
    bool parsed = stylesheet_add_css_from_context_internal(
        sheet, css, length, source_base_url, source_referrer_policy, source,
        &builder);
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_STYLESHEETS") != NULL) {
        fprintf(stderr,
                "tilefinch-stylesheet-ir action=capture parsed=%d "
                "eligible=%d operations=%zu bytes=%zu\n",
                parsed, builder.eligible, builder.operation_count,
                builder.length);
    }
#endif
    tilefinch_platform_trace_step("css-ir-finish");
    style_parsed_ir_builder_finish(
        &builder, sheet->viewport_width, sheet->viewport_height, length,
        parsed,
        ir_data, ir_length);
    tilefinch_platform_trace_step("css-ir-done");
    return parsed;
}

static bool stylesheet_parsed_ir_validate(
    const Stylesheet *sheet, const unsigned char *ir_data, size_t ir_length,
    StyleParsedIrHeader *header_out)
{
    if (sheet == NULL || ir_data == NULL
        || ir_length < sizeof(StyleParsedIrHeader)
        || ir_length > STYLE_PARSED_IR_MAX_BYTES) return false;
    StyleParsedIrHeader header;
    memcpy(&header, ir_data, sizeof(header));
    if (header.magic != STYLE_PARSED_IR_MAGIC
        || header.version != STYLE_PARSED_IR_VERSION
        || (header.flags & ~(STYLE_PARSED_IR_HAS_MOTION_KEYFRAMES
                             | STYLE_PARSED_IR_PREFERS_DARK)) != 0
        || ((header.flags & STYLE_PARSED_IR_PREFERS_DARK) != 0)
               != stylesheet_prefers_dark_color_scheme()
        || header.operation_count == 0
        || header.operation_count
               > STYLE_PARSED_IR_MAX_BYTES
                   / (sizeof(StyleParsedIrOperation) + 1u)
        || header.viewport_width != (uint32_t) sheet->viewport_width
        || header.viewport_height != (uint32_t) sheet->viewport_height
        || header.payload_bytes != ir_length - sizeof(header)) return false;
    size_t at = sizeof(header);
    size_t container_depth = 0;
    for (size_t i = 0; i < header.operation_count; i++) {
        if (sizeof(StyleParsedIrOperation) > ir_length - at) return false;
        StyleParsedIrOperation operation;
        memcpy(&operation, ir_data + at, sizeof(operation));
        at += sizeof(operation);
        if (operation.kind > STYLE_PARSED_IR_KEYFRAMES
            || operation.selector_length == 0
            || operation.selector_length > ir_length - at) return false;
        /* Scopes must nest within the replay's fixed stack. */
        if (operation.kind == STYLE_PARSED_IR_CONTAINER_BEGIN) {
            if (++container_depth > STYLE_PARSED_IR_CONTAINER_DEPTH)
                return false;
        } else if (operation.kind == STYLE_PARSED_IR_CONTAINER_END) {
            if (container_depth == 0) return false;
            container_depth--;
        }
        at += operation.selector_length;
        if (operation.declaration_length > ir_length - at) return false;
        at += operation.declaration_length;
    }
    if (at != ir_length || container_depth != 0) return false;
    if (header_out != NULL) *header_out = header;
    return true;
}

bool stylesheet_parsed_ir_matches(
    const Stylesheet *sheet, const unsigned char *ir_data, size_t ir_length)
{
    return stylesheet_parsed_ir_validate(
        sheet, ir_data, ir_length, NULL);
}

StyleParsedIrApplyResult stylesheet_add_parsed_ir_from_context(
    Stylesheet *sheet, const unsigned char *ir_data, size_t ir_length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, size_t *operation_count)
{
    if (operation_count != NULL) *operation_count = 0;
    StyleParsedIrHeader header;
    if (sheet == NULL || sheet->budget == NULL
        || style_source_options_active(source)
        || !stylesheet_parsed_ir_validate(
               sheet, ir_data, ir_length, &header)) {
        return STYLE_PARSED_IR_REJECTED;
    }
    char normalized_policy[STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY];
    const char *retained_policy = NULL;
    if (source_base_url != NULL) {
        if (!web_font_referrer_policy_normalize(
                source_referrer_policy, normalized_policy)) {
            return STYLE_PARSED_IR_FAILED;
        }
        retained_policy = normalized_policy;
    }
    sheet->build_generation = stylesheet_next_generation();
    if ((header.flags & STYLE_PARSED_IR_HAS_MOTION_KEYFRAMES) != 0) {
        sheet->has_motion_keyframes = true;
        if (!sheet->parsing_adopted_sheet)
            sheet->motion_keyframes_outside_adopted = true;
    }
    StyleParsedIrInput input = {ir_data, header.operation_count};
    if (!stylesheet_run_source_transaction(sheet, source, source_base_url,
            retained_policy, NULL, stylesheet_parse_ir_body, &input)) {
        return STYLE_PARSED_IR_FAILED;
    }
    if (operation_count != NULL) *operation_count = header.operation_count;
    return STYLE_PARSED_IR_APPLIED;
}

static void stylesheet_head_mark_note(Stylesheet *sheet,
                                      const lxb_dom_node_t *element);

void stylesheet_note_style_source(Stylesheet *sheet,
                                  const lxb_dom_node_t *element)
{
    if (sheet == NULL || element == NULL) return;
    stylesheet_head_mark_note(sheet, element);
    if (sheet->style_sources_bounded_out) return;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        if (sheet->style_source_nodes[i] == element) return;
    }
    if (sheet->style_source_count == STYLE_SOURCE_NODE_LIMIT) {
        sheet->style_sources_bounded_out = true;
        return;
    }
    sheet->style_source_first_order[sheet->style_source_count] =
        sheet->next_order;
    sheet->style_source_revisions[sheet->style_source_count] = 0;
    sheet->style_source_plain[sheet->style_source_count] = false;
    sheet->style_source_nodes[sheet->style_source_count++] = element;
}

static bool stylesheet_css_mentions(const char *css, size_t length,
                                    const char *word)
{
    size_t word_length = strlen(word);
    for (size_t i = 0; word_length <= length && i <= length - word_length;
         i++) {
        if (strncasecmp(css + i, word, word_length) == 0) return true;
    }
    return false;
}

bool stylesheet_constructed_text_plain(const char *css, size_t length)
{
    if (css == NULL || length == 0) return true;
    static const char *const allowed[] = {
        "media", "supports", "keyframes", "-webkit-keyframes"
    };
    for (size_t i = 0; i < length; i++) {
        if (css[i] != '@') continue;
        size_t end = i + 1;
        while (end < length && (isalnum((unsigned char) css[end])
                                || css[end] == '-' || css[end] == '_'))
            end++;
        size_t name_length = end - i - 1;
        bool known = false;
        for (size_t a = 0; !known && a < sizeof(allowed) / sizeof(allowed[0]);
             a++)
            known = strlen(allowed[a]) == name_length
                && strncasecmp(css + i + 1, allowed[a], name_length) == 0;
        if (!known) return false;
        i = end - 1;
    }
    return !stylesheet_css_mentions(css, length, ":root")
        && !stylesheet_css_mentions(css, length, "rtl")
        && !stylesheet_css_mentions(css, length, "override");
}

bool stylesheet_constructed_sheet_plain(const lxb_dom_node_t *sheet)
{
    if (sheet == NULL) return false;
    size_t length = 0;
    const char *css = document_cssom_sheet_text(sheet, &length);
    if (css == NULL) {
        lxb_dom_node_t *child = sheet->first_child;
        /* The builders parse a multi-child sheet as a <style> element. */
        if (child != NULL && child->next != NULL) return false;
        css = child == NULL ? NULL : document_text_data(child, &length);
    }
    return stylesheet_constructed_text_plain(css, length);
}

size_t stylesheet_style_source_count(const Stylesheet *sheet)
{
    return sheet == NULL ? 0 : sheet->style_source_count;
}

bool stylesheet_style_source_known(const Stylesheet *sheet,
                                   const lxb_dom_node_t *element)
{
    if (sheet == NULL || element == NULL) return false;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        if (sheet->style_source_nodes[i] == element) return true;
    }
    return false;
}

/* Whether changing the class/id tokens `hashes` on some element can change
   which elements the rule matches. With own_key false only tokens outside
   the rightmost compound count: a change on the matched element itself is
   the caller's concern. */
static bool style_rule_tokens_may_change_match(
    const Stylesheet *sheet, const StyleRule *rule, const StyleRuleFilter *filter,
    const uint32_t *hashes, size_t count, bool own_key)
{
    if (filter->relational_opaque || (own_key && !rule->has_fast_key))
        return true;
    for (size_t r = 0; r < filter->relational_count; r++) {
        for (size_t h = 0; h < count; h++) {
            if (sheet->rule_relational_tokens[filter->relational_offset + r]
                == hashes[h]) return true;
        }
    }
    if (own_key
        && (rule->type == SELECTOR_CLASS || rule->type == SELECTOR_ID)) {
        const char *key = style_rule_fast_key(rule);
        if (key == NULL) return true;
        uint32_t hash = stylesheet_identity_token_hash(
            rule->type == SELECTOR_ID, key, rule->fast_key_length);
        for (size_t h = 0; h < count; h++) {
            if (hash == hashes[h]) return true;
        }
    }
    return false;
}

bool stylesheet_tokens_may_affect_discovery(
    const Stylesheet *sheet, const uint32_t *hashes, size_t count)
{
    if (sheet == NULL || hashes == NULL || count == 0) return true;
    if (sheet->rule_filters == NULL || !sheet->rule_index_ready) return true;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRuleFilter *filter = &sheet->rule_filters[i];
        if (filter->discovery
            && style_rule_tokens_may_change_match(
                   sheet, &sheet->rules[i], filter, hashes, count, true))
            return true;
    }
    return false;
}

typedef struct {
    uint32_t *hashes;
    size_t count;
    size_t capacity;
} SvgRasterTokenList;

static bool svg_raster_token_add(Stylesheet *sheet, SvgRasterTokenList *list,
                                 uint32_t hash)
{
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 64u : list->capacity * 2u;
        if (capacity > SIZE_MAX / sizeof(*list->hashes)) return false;
        uint32_t *grown = budget_realloc(
            sheet->budget, list->hashes, capacity * sizeof(*grown));
        if (grown == NULL) return false;
        list->hashes = grown;
        list->capacity = capacity;
    }
    list->hashes[list->count++] = hash;
    return true;
}

static size_t svg_raster_skip_escape(const char *text, size_t length,
                                     size_t at)
{
    /* `at` is the backslash; a hex escape may end in one space, which is
       part of the escape rather than a descendant combinator. */
    size_t next = at + 1u;
    unsigned digit = 0;
    size_t digits = 0;
    while (next < length && digits < 6
           && style_css_hex_digit((unsigned char) text[next], &digit)) {
        next++;
        digits++;
    }
    if (digits == 0) return next < length ? next + 1u : next;
    if (next < length && isspace((unsigned char) text[next])) next++;
    return next;
}

/* Appends the class/id tokens of one custom-rule selector, unescaped as a
   live class list spells them. With relational_only, just those outside the
   rightmost compound or inside a functional pseudo-class. False when the
   selector's token dependency cannot be listed (an identity attribute
   selector, `of S`) or the list could not grow. */
static bool svg_raster_selector_tokens(Stylesheet *sheet, const char *text,
                                       size_t length, bool relational_only,
                                       SvgRasterTokenList *list)
{
    if (selector_text_has_ci(text, length, ":nth-")
        && selector_text_has_ci(text, length, " of ")) return false;
    size_t split = 0;
    for (int pass = relational_only ? 0 : 1; pass < 2; pass++) {
        unsigned square = 0, parentheses = 0;
        char quote = 0;
        for (size_t at = 0; at < length; at++) {
            char value = text[at];
            if (quote != 0) {
                if (value == '\\') at++;
                else if (value == quote) quote = 0;
                continue;
            }
            if (value == '\\') {
                at = svg_raster_skip_escape(text, length, at) - 1u;
                continue;
            }
            if (square != 0) {
                if (value == '"' || value == '\'') quote = value;
                else if (value == ']') square--;
                continue;
            }
            bool counted = !relational_only || at < split
                || parentheses != 0;
            if (value == '[') {
                square++;
                if (pass == 1 && counted
                    && attribute_selector_targets_identity(
                           text + at + 1u, length - at - 1u)) return false;
                continue;
            }
            if (value == '(') { parentheses++; continue; }
            if (value == ')') {
                if (parentheses != 0) parentheses--;
                continue;
            }
            if (pass == 0) {
                if (parentheses == 0
                    && (isspace((unsigned char) value) || value == '>'
                        || value == '+' || value == '~')) split = at + 1u;
                continue;
            }
            if (value != '.' && value != '#') continue;
            size_t begin = at + 1u;
            size_t end = skip_selector_identifier(text, length, begin);
            if (end == begin) continue;
            at = end - 1u;
            if (!counted) continue;
            const char *token = text + begin;
            size_t token_length = end - begin;
            char unescaped[STYLE_CUSTOM_SELECTOR_CAPACITY];
            if (memchr(token, '\\', token_length) != NULL) {
                if (!css_unescape_value(token, token_length, unescaped,
                                        sizeof(unescaped))) return false;
                token = unescaped;
                token_length = strlen(unescaped);
            }
            if (!svg_raster_token_add(
                    sheet, list, stylesheet_identity_token_hash(
                        value == '#', token, token_length))) return false;
        }
    }
    return true;
}

static int compare_svg_raster_tokens(const void *left, const void *right)
{
    uint32_t a = *(const uint32_t *) left, b = *(const uint32_t *) right;
    return (a > b) - (a < b);
}

static void stylesheet_prepare_svg_raster_tokens(Stylesheet *sheet)
{
    if (sheet->svg_raster_tokens_ready
        && sheet->svg_raster_token_generation == sheet->build_generation
        && sheet->svg_raster_token_rules == sheet->custom_rule_count) return;
    budget_free(sheet->budget, sheet->svg_raster_tokens);
    sheet->svg_raster_tokens = NULL;
    sheet->svg_raster_token_count = 0;
    SvgRasterTokenList list = {0};
    bool opaque = false;
    for (size_t i = 0; !opaque && i < sheet->custom_rule_count; i++) {
        const StyleCustomRule *rule = &sheet->custom_rules[i];
        bool custom_property = rule->name_length > 2
            && rule->name[0] == '-' && rule->name[1] == '-';
        if (!custom_property
            && retained_presentation_index(
                   rule->name, rule->name_length) < 0) continue;
        /* Of the presentation values only opacity is not inherited: it
           reaches a raster when it matches the SVG itself, whose own class
           changes always refresh it. */
        bool relational_only = !custom_property
            && span_case_equal(rule->name, rule->name_length, "opacity");
        opaque = rule->selector == NULL
            || !svg_raster_selector_tokens(
                   sheet, rule->selector, rule->selector_length,
                   relational_only, &list);
    }
    if (opaque || list.count > UINT32_MAX) {
        budget_free(sheet->budget, list.hashes);
        list = (SvgRasterTokenList) {0};
        opaque = true;
    } else if (list.count != 0) {
        qsort(list.hashes, list.count, sizeof(*list.hashes),
              compare_svg_raster_tokens);
        size_t unique = 1;
        for (size_t i = 1; i < list.count; i++) {
            if (list.hashes[i] != list.hashes[unique - 1u])
                list.hashes[unique++] = list.hashes[i];
        }
        uint32_t *compact = budget_realloc(
            sheet->budget, list.hashes, unique * sizeof(*compact));
        if (compact != NULL) list.hashes = compact;
        list.count = unique;
    }
    sheet->svg_raster_tokens = list.hashes;
    sheet->svg_raster_token_count = (uint32_t) list.count;
    sheet->svg_raster_tokens_opaque = opaque;
    sheet->svg_raster_token_generation = sheet->build_generation;
    sheet->svg_raster_token_rules = sheet->custom_rule_count;
    sheet->svg_raster_tokens_ready = true;
}

bool stylesheet_tokens_may_affect_svg_raster(
    const Stylesheet *const_sheet, const uint32_t *hashes, size_t count)
{
    if (const_sheet == NULL || hashes == NULL || count == 0
        || const_sheet->budget == NULL) return true;
    if (const_sheet->rule_filters == NULL || !const_sheet->rule_index_ready)
        return true;
    for (size_t i = 0; i < const_sheet->count; i++) {
        const StyleRuleFilter *filter = &const_sheet->rule_filters[i];
        if (filter->svg_raster != 0
            && style_rule_tokens_may_change_match(
                   const_sheet, &const_sheet->rules[i], filter, hashes, count,
                   (filter->svg_raster & STYLE_RULE_SVG_RASTER_INHERITED)
                       != 0)) return true;
    }
    /* Custom properties and SVG presentation values are custom rules, not
       indexed rules; their tokens are listed once per sheet generation. */
    Stylesheet *sheet = (Stylesheet *) const_sheet;
    stylesheet_prepare_svg_raster_tokens(sheet);
    if (sheet->svg_raster_tokens_opaque) return true;
    for (size_t h = 0; h < count; h++) {
        if (sheet->svg_raster_token_count != 0
            && bsearch(&hashes[h], sheet->svg_raster_tokens,
                       sheet->svg_raster_token_count,
                       sizeof(*sheet->svg_raster_tokens),
                       compare_svg_raster_tokens) != NULL) return true;
    }
    return false;
}

/* Attribute names borrowed from selector text while the sorted set is built;
   the set itself keeps only unique lower-cased copies. */
typedef struct {
    const char *text;
    size_t length;
} SelectorAttributeName;

typedef struct {
    SelectorAttributeName *names;
    size_t count;
    size_t capacity;
} SelectorAttributeNameList;

/* Bounds on one build: unique names held while scanning, and the retained
   set. A sheet beyond them answers conservatively. */
#define STYLE_SELECTOR_ATTRIBUTE_NAME_LIMIT 2048u
#define STYLE_SELECTOR_ATTRIBUTE_BYTE_LIMIT (64u * 1024u)

static int selector_attribute_lower(unsigned char value)
{
    return value >= 'A' && value <= 'Z' ? value + ('a' - 'A') : value;
}

static int compare_selector_attribute_names(const void *left,
                                            const void *right)
{
    const SelectorAttributeName *a = left, *b = right;
    size_t shared = a->length < b->length ? a->length : b->length;
    for (size_t i = 0; i < shared; i++) {
        int x = selector_attribute_lower((unsigned char) a->text[i]);
        int y = selector_attribute_lower((unsigned char) b->text[i]);
        if (x != y) return x - y;
    }
    return (a->length > b->length) - (a->length < b->length);
}

/* Sorts the list and drops repeated names (ASCII case-insensitive). */
static void selector_attribute_names_compact(SelectorAttributeNameList *list)
{
    if (list->count < 2u) return;
    qsort(list->names, list->count, sizeof(*list->names),
          compare_selector_attribute_names);
    size_t unique = 1;
    for (size_t i = 1; i < list->count; i++) {
        if (compare_selector_attribute_names(
                &list->names[unique - 1u], &list->names[i]) != 0)
            list->names[unique++] = list->names[i];
    }
    list->count = unique;
}

static bool selector_attribute_name_byte(unsigned char value)
{
    return value >= 0x80 || isalnum(value) || value == '-' || value == '_';
}

/* Appends the attribute names one selector's attribute selectors test,
   borrowing the selector text. Escapes and quoted strings outside an
   attribute selector (escaped Tailwind class names, :lang("x")) are not
   attribute selectors. False when a name cannot be listed: an escaped or
   namespace-qualified name, a form this scan does not parse, or a full
   list. */
static bool selector_attribute_names_collect(
    Stylesheet *sheet, const char *text, size_t length,
    SelectorAttributeNameList *list)
{
    /* Most selectors test no attribute at all. */
    if (memchr(text, '[', length) == NULL) return true;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\') at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (value == '\\') {
            at = svg_raster_skip_escape(text, length, at) - 1u;
            continue;
        }
        if (value == '"' || value == '\'') {
            quote = value;
            continue;
        }
        if (value != '[') continue;
        size_t begin = at + 1u;
        while (begin < length && isspace((unsigned char) text[begin])) begin++;
        size_t end = begin;
        while (end < length
               && selector_attribute_name_byte((unsigned char) text[end])) {
            end++;
        }
        size_t next = end;
        while (next < length && isspace((unsigned char) text[next])) next++;
        /* `*|`, `|name`, `name\..` and `ns|name` all land here. */
        if (end == begin || next == length) return false;
        char match = text[next];
        if (match != ']' && match != '='
            && !((match == '~' || match == '|' || match == '^'
                  || match == '$' || match == '*')
                 && next + 1u < length && text[next + 1u] == '=')) {
            return false;
        }
        const SelectorAttributeName *last = list->count == 0 ? NULL
            : &list->names[list->count - 1u];
        bool repeated = last != NULL && last->length == end - begin
            && memcmp(last->text, text + begin, end - begin) == 0;
        if (!repeated && list->count == STYLE_SELECTOR_ATTRIBUTE_NAME_LIMIT) {
            selector_attribute_names_compact(list);
            if (list->count == STYLE_SELECTOR_ATTRIBUTE_NAME_LIMIT)
                return false;
        }
        if (!repeated && list->count == list->capacity) {
            size_t capacity = list->capacity == 0 ? 64u : list->capacity * 2u;
            SelectorAttributeName *grown = budget_realloc(
                sheet->budget, list->names, capacity * sizeof(*grown));
            if (grown == NULL) return false;
            list->names = grown;
            list->capacity = capacity;
        }
        if (!repeated) {
            list->names[list->count++] = (SelectorAttributeName) {
                text + begin, end - begin
            };
        }
        /* The value may hold escapes, quotes and brackets of its own. */
        char value_quote = 0;
        at = next;
        for (; at < length; at++) {
            char inner = text[at];
            if (value_quote != 0) {
                if (inner == '\\') at++;
                else if (inner == value_quote) value_quote = 0;
            } else if (inner == '\\') {
                at++;
            } else if (inner == '"' || inner == '\'') {
                value_quote = inner;
            } else if (inner == ']') {
                break;
            }
        }
        if (at >= length) return false;
    }
    return quote == 0;
}

static void stylesheet_prepare_selector_attribute_names(Stylesheet *sheet)
{
    if (sheet->selector_attribute_names_ready
        && sheet->selector_attribute_generation == sheet->build_generation
        && sheet->selector_attribute_rules == sheet->count
        && sheet->selector_attribute_custom_rules
               == sheet->custom_rule_count) return;
    budget_free(sheet->budget, sheet->selector_attribute_names);
    sheet->selector_attribute_names = NULL;
    sheet->selector_attribute_name_count = 0;
    sheet->selector_attribute_name_bytes = 0;
    SelectorAttributeNameList list = {0};
    bool opaque = false;
    for (size_t i = 0; !opaque && i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        opaque = rule->selector != NULL
            && !selector_attribute_names_collect(
                   sheet, rule->selector, rule->selector_length, &list);
    }
    for (size_t i = 0; !opaque && i < sheet->custom_rule_count; i++) {
        const StyleCustomRule *rule = &sheet->custom_rules[i];
        opaque = rule->selector != NULL
            && !selector_attribute_names_collect(
                   sheet, rule->selector, rule->selector_length, &list);
    }
    /* One allocation: sorted offsets, then "name\0" bytes. */
    size_t unique = 0, bytes = 0;
    if (!opaque) {
        selector_attribute_names_compact(&list);
        unique = list.count;
        for (size_t i = 0; i < unique; i++) bytes += list.names[i].length + 1u;
        opaque = bytes > STYLE_SELECTOR_ATTRIBUTE_BYTE_LIMIT;
    }
    uint32_t *offsets = NULL;
    if (!opaque && unique != 0) {
        offsets = budget_realloc(
            sheet->budget, NULL, unique * sizeof(*offsets) + bytes);
        opaque = offsets == NULL;
    }
    if (offsets != NULL) {
        char *names = (char *) (offsets + unique);
        size_t used = 0;
        for (size_t i = 0; i < unique; i++) {
            offsets[i] = (uint32_t) used;
            for (size_t c = 0; c < list.names[i].length; c++) {
                names[used++] = (char) selector_attribute_lower(
                    (unsigned char) list.names[i].text[c]);
            }
            names[used++] = '\0';
        }
        sheet->selector_attribute_names = offsets;
        sheet->selector_attribute_name_count = (uint32_t) unique;
        sheet->selector_attribute_name_bytes =
            unique * sizeof(*offsets) + bytes;
    }
    budget_free(sheet->budget, list.names);
    sheet->selector_attribute_names_opaque = opaque;
    sheet->selector_attribute_generation = sheet->build_generation;
    sheet->selector_attribute_rules = sheet->count;
    sheet->selector_attribute_custom_rules = sheet->custom_rule_count;
    sheet->selector_attribute_names_ready = true;
}

/* Orders a listed (lower-case) name against the first name_length bytes of
   the query: zero when the listed name begins with the query. */
static int selector_attribute_name_order(const char *listed,
                                         const char *name,
                                         size_t name_length)
{
    for (size_t i = 0; i < name_length; i++) {
        int x = (unsigned char) listed[i];
        int y = selector_attribute_lower((unsigned char) name[i]);
        if (x != y) return x - y;
    }
    return 0;
}

bool stylesheet_selectors_reference_attribute_prefix(
    const Stylesheet *const_sheet, const char *name, size_t name_length)
{
    if (const_sheet == NULL || name == NULL || name_length == 0) return true;
    if (const_sheet->count == 0 && const_sheet->custom_rule_count == 0)
        return false;
    if (const_sheet->budget == NULL) return true;
    /* The names are listed once per sheet generation and rule counts. */
    Stylesheet *sheet = (Stylesheet *) const_sheet;
    stylesheet_prepare_selector_attribute_names(sheet);
    if (sheet->selector_attribute_names_opaque) return true;
    const uint32_t *offsets = sheet->selector_attribute_names;
    const char *names = (const char *) (offsets
        + sheet->selector_attribute_name_count);
    size_t low = 0, high = sheet->selector_attribute_name_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        if (selector_attribute_name_order(
                names + offsets[middle], name, name_length) < 0) {
            low = middle + 1u;
        } else {
            high = middle;
        }
    }
    /* The first name not below the query begins with it, if any does. */
    return low < sheet->selector_attribute_name_count
        && selector_attribute_name_order(
               names + offsets[low], name, name_length) == 0;
}

static bool declaration_may_read_attr(const StyleDeclaration *declaration)
{
    if (style_declaration_is_lazy(declaration)) {
        return (declaration->values_flags
                & STYLE_DECLARATION_VALUES_MAY_ATTR) != 0;
    }
    return (declaration->values_flags
            & STYLE_DECLARATION_VALUES_GENERATED_ATTR) != 0
        || (style_declaration_has_deferred(declaration)
            && strstr(declaration->deferred_declarations, "attr(") != NULL);
}

static bool generated_expression_reads_attribute(
    const char *expression, const char *name, size_t name_length)
{
    if (expression == NULL) return false;
    const char *at = expression;
    while ((at = strstr(at, "attr(")) != NULL) {
        at += 5;
        while (isspace((unsigned char) *at)) at++;
        const char *start = at;
        while (isalnum((unsigned char) *at) || *at == '-'
               || *at == '_' || *at == ':') at++;
        if ((size_t) (at - start) == name_length
            && strncasecmp(start, name, name_length) == 0)
            return true;
    }
    return false;
}

bool stylesheet_declarations_read_attribute(
    const Stylesheet *const_sheet, const char *name, size_t name_length)
{
    if (const_sheet == NULL || name == NULL || name_length == 0) return true;
    Stylesheet *sheet = (Stylesheet *) const_sheet;
    if (!sheet->attribute_readers_ready
        || sheet->attribute_reader_generation != sheet->build_generation
        || sheet->attribute_reader_declarations != sheet->declaration_count) {
        bool present = false;
        for (size_t i = 0; !present && i < sheet->declaration_count; i++)
            present = declaration_may_read_attr(&sheet->declarations[i]);
        sheet->attribute_readers_present = present;
        sheet->attribute_reader_generation = sheet->build_generation;
        sheet->attribute_reader_declarations = sheet->declaration_count;
        sheet->attribute_readers_ready = true;
    }
    if (!sheet->attribute_readers_present) return false;
    for (size_t i = 0; i < sheet->declaration_count; i++) {
        const StyleDeclaration *declaration = &sheet->declarations[i];
        if (!declaration_may_read_attr(declaration)) continue;
        if ((style_declaration_is_lazy(declaration)
             || style_declaration_has_deferred(declaration))
            && declaration->deferred_declarations != NULL
            && strstr(declaration->deferred_declarations, "attr(") != NULL)
            return true;
        ComputedStyle values;
        stylesheet_declaration_values(sheet, declaration, &values);
        if (values.generated_attr != NULL
            && values.generated_attr_length == name_length
            && strncasecmp(values.generated_attr, name, name_length) == 0)
            return true;
        if (values.generated_expression
            && generated_expression_reads_attribute(
                values.generated_text, name, name_length))
            return true;
    }
    return false;
}

/* Index just past the attribute selector whose '[' is at `open` (its value
   may hold quotes, escapes and brackets), or `length + 1` when
   unterminated. */
static size_t selector_attribute_skip(const char *text, size_t length,
                                      size_t open)
{
    char quote = 0;
    for (size_t at = open + 1u; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\') at++;
            else if (value == quote) quote = 0;
        } else if (value == '\\') {
            at++;
        } else if (value == '"' || value == '\'') {
            quote = value;
        } else if (value == ']') {
            return at + 1u;
        }
    }
    return length + 1u;
}

/* Whether the compound holding position `at` (top level) is followed by a
   combinator or a pseudo-element before its complex selector ends. */
static bool selector_subject_continues(const char *text, size_t length,
                                       size_t at)
{
    unsigned depth = 0;
    char quote = 0;
    while (at < length) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\') at++;
            else if (value == quote) quote = 0;
            at++;
            continue;
        }
        if (value == '\\') {
            at += 2u;
            continue;
        }
        if (value == '"' || value == '\'') {
            quote = value;
        } else if (value == '(') {
            depth++;
        } else if (value == ')') {
            if (depth == 0) return true;
            depth--;
        } else if (value == '[') {
            at = selector_attribute_skip(text, length, at);
            continue;
        } else if (depth == 0) {
            if (value == ',') return false;
            if (value == '>' || value == '+' || value == '~' || value == '|')
                return true;
            if (value == ':' && at + 1u < length && text[at + 1u] == ':')
                return true;
            if (isspace((unsigned char) value)) {
                while (at < length && isspace((unsigned char) text[at])) at++;
                if (at < length && text[at] != ',') return true;
                continue;
            }
        }
        at++;
    }
    return false;
}

/* 1 when `text` tests attribute `name` only at the top level of its subject
   compound, 0 when it does not test it, -1 when it tests it elsewhere or
   cannot be scanned. */
static int selector_attribute_subject_test(const char *text, size_t length,
                                           const char *name,
                                           size_t name_length)
{
    if (memchr(text, '[', length) == NULL) return 0;
    int found = 0;
    unsigned depth = 0;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char value = text[at];
        if (quote != 0) {
            if (value == '\\') at++;
            else if (value == quote) quote = 0;
            continue;
        }
        if (value == '\\') {
            at++;
            continue;
        }
        if (value == '"' || value == '\'') {
            quote = value;
            continue;
        }
        if (value == '(') {
            depth++;
            continue;
        }
        if (value == ')') {
            if (depth != 0) depth--;
            continue;
        }
        if (value != '[') continue;
        size_t begin = at + 1u;
        while (begin < length && isspace((unsigned char) text[begin])) begin++;
        size_t end = begin;
        while (end < length
               && selector_attribute_name_byte((unsigned char) text[end])) {
            end++;
        }
        /* Escaped and namespace-qualified names are not compared. */
        if (end == begin || end == length || text[end] == '\\'
            || (text[end] == '|' && end + 1u < length
                && text[end + 1u] != '=')) return -1;
        size_t close = selector_attribute_skip(text, length, at);
        if (close > length || text[close - 1u] != ']') return -1;
        at = close - 1u;
        if (end - begin != name_length
            || strncasecmp(text + begin, name, name_length) != 0) continue;
        if (depth != 0 || selector_subject_continues(text, length, close))
            return -1;
        found = 1;
    }
    return quote != 0 ? -1 : found;
}

bool stylesheet_attribute_selectors_subject_only(
    const Stylesheet *const_sheet, const char *name, size_t name_length)
{
    if (const_sheet == NULL || name == NULL || name_length == 0) return false;
    Stylesheet *sheet = (Stylesheet *) const_sheet;
    bool memo = name_length < sizeof(sheet->subject_attribute_memo[0].name);
    if (sheet->subject_attribute_generation != sheet->build_generation
        || sheet->subject_attribute_rules != sheet->count
        || sheet->subject_attribute_custom_rules != sheet->custom_rule_count) {
        sheet->subject_attribute_generation = sheet->build_generation;
        sheet->subject_attribute_rules = sheet->count;
        sheet->subject_attribute_custom_rules = sheet->custom_rule_count;
        sheet->subject_attribute_memo_count = 0;
        sheet->subject_attribute_memo_next = 0;
    }
    for (size_t i = 0; memo && i < sheet->subject_attribute_memo_count; i++) {
        const char *stored = sheet->subject_attribute_memo[i].name;
        if (strlen(stored) == name_length
            && strncasecmp(stored, name, name_length) == 0)
            return sheet->subject_attribute_memo[i].subject_only;
    }
    bool subject_only = true;
    for (size_t i = 0; subject_only && i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        if (rule->selector == NULL) continue;
        int test = selector_attribute_subject_test(
            rule->selector, rule->selector_length, name, name_length);
        subject_only = test == 0 || (test > 0 && rule->pseudo == PSEUDO_NONE);
    }
    /* A custom property reaches descendants through var(). */
    for (size_t i = 0; subject_only && i < sheet->custom_rule_count; i++) {
        const StyleCustomRule *rule = &sheet->custom_rules[i];
        subject_only = rule->selector == NULL
            || selector_attribute_subject_test(
                   rule->selector, rule->selector_length, name,
                   name_length) == 0;
    }
    if (memo) {
        size_t slot = sheet->subject_attribute_memo_count
            < sizeof(sheet->subject_attribute_memo)
                  / sizeof(sheet->subject_attribute_memo[0])
            ? sheet->subject_attribute_memo_count++
            : sheet->subject_attribute_memo_next++
                  % (sizeof(sheet->subject_attribute_memo)
                     / sizeof(sheet->subject_attribute_memo[0]));
        memcpy(sheet->subject_attribute_memo[slot].name, name, name_length);
        sheet->subject_attribute_memo[slot].name[name_length] = '\0';
        sheet->subject_attribute_memo[slot].subject_only = subject_only;
    }
    return subject_only;
}

void stylesheet_append_result_release(Stylesheet *sheet,
                                      StylesheetAppendResult *result)
{
    if (sheet == NULL || result == NULL) return;
    budget_free(sheet->budget, result->remap);
    result->remap = NULL;
    budget_free(sheet->budget, result->appended);
    result->appended = NULL;
    result->appended_count = 0;
}

static unsigned stylesheet_inserted_rule_order(
    unsigned order, unsigned tail_start, unsigned boundary, unsigned count)
{
    if (order == UINT_MAX) return order;
    if (order >= tail_start) return order - tail_start + boundary;
    return order >= boundary ? order + count : order;
}

static int stylesheet_compare_revert_order(const void *a, const void *b)
{
    unsigned left = ((const StyleRevertRuleMask *) a)->order;
    unsigned right = ((const StyleRevertRuleMask *) b)->order;
    return (left > right) - (left < right);
}

typedef struct {
    lxb_dom_node_t *const *elements;
    size_t count;
    const TilefinchContentSecurityPolicy *policy;
} StyleAppendElementsInput;

static bool stylesheet_append_elements_source(Stylesheet *sheet,
                                              void *opaque)
{
    const StyleAppendElementsInput *input = opaque;
    return stylesheet_append_style_elements(
        sheet, input->elements, input->count, input->policy);
}

bool stylesheet_append_style_elements_tracked(
    Stylesheet *sheet, lxb_dom_node_t *const *elements, size_t count,
    const TilefinchContentSecurityPolicy *content_security_policy,
    size_t after_source, StylesheetAppendResult *result)
{
    StyleAppendElementsInput input = {
        elements, count, content_security_policy
    };
    return stylesheet_append_sources_tracked(
        sheet, stylesheet_append_elements_source, &input, after_source,
        result);
}

/* The first order of the user rules that follow every author rule below
   `tail_start` (stylesheet_add_user_css ends a built sheet), or
   `tail_start` when no user rule does. */
static unsigned stylesheet_trailing_user_order(const Stylesheet *sheet,
                                               unsigned tail_start)
{
    bool author = false;
    unsigned last_author = 0;
#define STYLE_NOTE_AUTHOR(origin_value, order_value) do { \
        unsigned noted = (order_value); \
        if ((origin_value) == 0 && noted < tail_start \
            && (!author || noted > last_author)) { \
            author = true; \
            last_author = noted; \
        } \
    } while (0)
    for (size_t i = 0; i < sheet->count; i++)
        STYLE_NOTE_AUTHOR(sheet->rules[i].origin, sheet->rules[i].order);
    for (size_t i = 0; i < sheet->custom_rule_count; i++)
        STYLE_NOTE_AUTHOR(sheet->custom_rules[i].origin,
                          sheet->custom_rules[i].order >> 8);
    for (size_t i = 0; i < sheet->transition_rule_count; i++)
        STYLE_NOTE_AUTHOR(sheet->transition_rules[i].origin,
                          sheet->transition_rules[i].order >> 8);
#undef STYLE_NOTE_AUTHOR
    unsigned first = tail_start;
#define STYLE_NOTE_USER(origin_value, order_value) do { \
        unsigned noted = (order_value); \
        if ((origin_value) != 0 && noted < first \
            && (!author || noted > last_author)) first = noted; \
    } while (0)
    for (size_t i = 0; i < sheet->count; i++)
        STYLE_NOTE_USER(sheet->rules[i].origin, sheet->rules[i].order);
    for (size_t i = 0; i < sheet->custom_rule_count; i++)
        STYLE_NOTE_USER(sheet->custom_rules[i].origin,
                        sheet->custom_rules[i].order >> 8);
    for (size_t i = 0; i < sheet->transition_rule_count; i++)
        STYLE_NOTE_USER(sheet->transition_rules[i].origin,
                        sheet->transition_rules[i].order >> 8);
#undef STYLE_NOTE_USER
    return first;
}

static uint64_t stylesheet_head_fixed_signature(const Stylesheet *sheet);
static uint64_t stylesheet_parse_context_with_text_count(
    const Stylesheet *sheet, size_t generated_text_count);

bool stylesheet_append_sources_tracked(
    Stylesheet *sheet, StylesheetSourceAppender append, void *opaque,
    size_t after_source, StylesheetAppendResult *result)
{
    if (result == NULL) return false;
    memset(result, 0, sizeof(*result));
    if (sheet == NULL || sheet->budget == NULL || append == NULL) return false;
    size_t old_count = sheet->count;
    size_t old_sources = sheet->style_source_count;
    unsigned old_adopted_end = sheet->scopes.adopted_rule_order_end;
    size_t old_adopted_sources = sheet->scopes.adopted_source_count;
    if (old_count > UINT16_MAX || after_source > old_sources) return false;
    unsigned *old_orders = old_count == 0 ? NULL
        : budget_malloc(sheet->budget, old_count * sizeof(*old_orders));
    bool old_identity_valid = old_count == 0 || old_orders != NULL;
    for (size_t i = 0; i < old_count; i++) {
        if (!old_identity_valid) break;
        if (sheet->rules[i].order > (UINT_MAX - 1u) / 2u) {
            old_identity_valid = false;
            break;
        }
        old_orders[i] = sheet->rules[i].order * 2u
            + (sheet->rules[i].important ? 1u : 0u);
    }
    size_t old_generated_text = sheet->generated_text_count;
    uint64_t signature_before = stylesheet_parse_context_signature(sheet);
    uint64_t fixed_before = stylesheet_head_fixed_signature(sheet);
    unsigned tail_start = sheet->next_order;
    bool ok = append(sheet, opaque);
    if (!ok) {
        budget_free(sheet->budget, old_orders);
        return false;
    }
    result->old_count = old_count;
    result->context_changed =
        stylesheet_parse_context_signature(sheet) != signature_before;
    /* Old generated text IDs and their strings are append-only. A new
       string affects the source-order compilation key but can't change an
       existing computed value. All other context differences stay wide. */
    result->local_context = !result->context_changed
        || (sheet->generated_text_count > old_generated_text
            && stylesheet_parse_context_with_text_count(sheet, old_generated_text)
                 == signature_before);
    result->cascade_unchanged = sheet->count == old_count
        && !result->context_changed
        && stylesheet_head_fixed_signature(sheet) == fixed_before;
    /* A selector's normal and important declarations share `order`. Their
       pair (order, importance) survives the cascade re-sort. The appended
       rules were numbered after every existing rule; move them to their
       document position by shifting the
       later rules up, then re-sort. Both the selector program and the rule
       index key on rule positions or orders, so they rebuild lazily. */
    unsigned appended_orders = sheet->next_order - tail_start;
    unsigned boundary = after_source < old_sources
        ? sheet->style_source_first_order[after_source] : tail_start;
    /* An adopted source owns the orders from its first one up to the next
       source's, the last one up to adopted_rule_order_end. A rebuild adds
       the user stylesheet after the adopted sheets; numbered after the
       user rules, a sheet adopted since would take them in, and they
       would reach only its shadow trees. It goes in front of them. */
    if (boundary == tail_start
        && sheet->scopes.adopted_source_count > old_adopted_sources)
        boundary = stylesheet_trailing_user_order(sheet, tail_start);
    bool shifted = boundary != tail_start && appended_orders != 0;
    if (shifted) {
        sheet->rewrite_epoch++;
        for (size_t j = 0; j < sheet->count; j++) {
            sheet->rules[j].order = stylesheet_inserted_rule_order(
                sheet->rules[j].order, tail_start, boundary, appended_orders);
        }
        /* Custom/retained declarations and rollback masks share source-order
           identity with ordinary rules. Index invalidation alone cannot
           repair their cascade precedence after a non-tail insertion. */
        for (size_t j = 0; j < sheet->custom_rule_count; j++) {
            /* Retained rules pack declaration order in the low eight bits. */
            unsigned packed = sheet->custom_rules[j].order;
            unsigned order = stylesheet_inserted_rule_order(
                packed >> 8, tail_start, boundary, appended_orders);
            sheet->custom_rules[j].order =
                (order <= (UINT_MAX >> 8) ? order << 8
                                         : UINT_MAX - UINT8_MAX)
                | (packed & UINT8_MAX);
        }
        for (size_t j = 0; j < sheet->transition_rule_count; j++) {
            unsigned packed = sheet->transition_rules[j].order;
            unsigned order = stylesheet_inserted_rule_order(
                packed >> 8, tail_start, boundary, appended_orders);
            sheet->transition_rules[j].order =
                (order <= (UINT_MAX >> 8) ? order << 8
                                         : UINT_MAX - UINT8_MAX)
                | (packed & UINT8_MAX);
        }
        for (size_t j = 0; j < sheet->revert_rule_mask_count; j++) {
            sheet->revert_rule_masks[j].order = stylesheet_inserted_rule_order(
                sheet->revert_rule_masks[j].order, tail_start, boundary,
                appended_orders);
        }
        /* Shadow-tree style ranges move with their rules; a range never
           straddles the boundary, so its ends map with it. Re-sort after. */
        for (size_t j = 0; j < sheet->scopes.shadow_scope_count; j++) {
            StyleShadowScope *scope = &sheet->scopes.shadow_scopes[j];
            unsigned last = stylesheet_inserted_rule_order(
                scope->end - 1u, tail_start, boundary, appended_orders);
            scope->begin = stylesheet_inserted_rule_order(
                scope->begin, tail_start, boundary, appended_orders);
            scope->end = last + 1u;
        }
        for (size_t j = 1; j < sheet->scopes.shadow_scope_count; j++) {
            StyleShadowScope moving = sheet->scopes.shadow_scopes[j];
            size_t k = j;
            while (k > 0 && sheet->scopes.shadow_scopes[k - 1u].begin > moving.begin) {
                sheet->scopes.shadow_scopes[k] = sheet->scopes.shadow_scopes[k - 1u];
                k--;
            }
            sheet->scopes.shadow_scopes[k] = moving;
        }
        if (sheet->revert_rule_mask_count > 1) {
            qsort(sheet->revert_rule_masks, sheet->revert_rule_mask_count,
                  sizeof(*sheet->revert_rule_masks),
                  stylesheet_compare_revert_order);
        }
        stylesheet_drop_selector_program(sheet);
        /* The appended sheet's compiled fragment seeded its rules under
           their tail orders, which now name other rules. */
        stylesheet_drop_selector_fragment_seeds(sheet);
        stylesheet_drop_rule_index(sheet);
        stylesheet_drop_custom_rule_index(sheet);
        stylesheet_finalize_rule_order(sheet);
    }
    /* The adopted range ends with the last adopted source's rules, in front
       of the user rules. stylesheet_add_adopted_sheet ended it at the tail;
       an appended adopted source ends at its boundary plus what it parsed,
       even when it parsed nothing and no rule moved. */
    if (shifted || sheet->scopes.adopted_source_count > old_adopted_sources) {
        unsigned end = old_adopted_end;
        if (shifted && end != 0)
            end = stylesheet_inserted_rule_order(
                end - 1u, tail_start, boundary, appended_orders) + 1u;
        if (sheet->scopes.adopted_source_count > old_adopted_sources
            && boundary + appended_orders > end)
            end = boundary + appended_orders;
        sheet->scopes.adopted_rule_order_end = end;
    }
    /* Keep the source list in document order, with first orders matching
       the moved rules. A source that parsed no rule (an empty block, a
       sheet whose fetch failed) still takes its place: it is a boundary.
       A bounded-out sheet records no new source, but the ones it holds
       still bound later insertions. Which sources move follows their
       place in the list, not their first orders: an empty source in front
       of the insertion shares the boundary's order and stays in front,
       and one at the user rules (only an empty source starts there) moves
       down to the boundary. */
    if (boundary != tail_start) {
        for (size_t s = 0; s < sheet->style_source_count; s++) {
            unsigned order = sheet->style_source_first_order[s];
            if (s >= old_sources) {
                sheet->style_source_first_order[s] =
                    order - tail_start + boundary;
            } else if (s >= after_source) {
                sheet->style_source_first_order[s] = order + appended_orders;
            } else if (order > boundary) {
                sheet->style_source_first_order[s] = boundary;
            }
        }
        size_t new_sources = sheet->style_source_count - old_sources;
        if (new_sources != 0 && after_source < old_sources) {
            const lxb_dom_node_t *nodes[STYLE_SOURCE_NODE_LIMIT];
            unsigned firsts[STYLE_SOURCE_NODE_LIMIT];
            uint32_t revisions[STYLE_SOURCE_NODE_LIMIT];
            bool plain[STYLE_SOURCE_NODE_LIMIT];
            memcpy(nodes, sheet->style_source_nodes, sizeof(nodes));
            memcpy(firsts, sheet->style_source_first_order, sizeof(firsts));
            memcpy(revisions, sheet->style_source_revisions, sizeof(revisions));
            memcpy(plain, sheet->style_source_plain, sizeof(plain));
            size_t at = 0;
#define STYLE_SOURCE_MOVE(s) do { \
                sheet->style_source_nodes[at] = nodes[s]; \
                sheet->style_source_first_order[at] = firsts[s]; \
                sheet->style_source_revisions[at] = revisions[s]; \
                sheet->style_source_plain[at] = plain[s]; \
            } while (0)
            for (size_t s = 0; s < after_source; s++, at++)
                STYLE_SOURCE_MOVE(s);
            for (size_t s = old_sources; s < old_sources + new_sources; s++, at++)
                STYLE_SOURCE_MOVE(s);
            for (size_t s = after_source; s < old_sources; s++, at++)
                STYLE_SOURCE_MOVE(s);
#undef STYLE_SOURCE_MOVE
        }
    }
    size_t order_span = (size_t) sheet->next_order;
    bool identity_span_valid = order_span <= (SIZE_MAX / 2u) - 1u
        && sheet->next_order <= (UINT_MAX - 1u) / 2u;
    order_span = identity_span_valid ? (order_span + 1u) * 2u : 0;
    uint16_t *by_order = old_identity_valid && identity_span_valid
        && order_span <= SIZE_MAX / sizeof(*by_order)
        && sheet->count <= UINT16_MAX
        ? budget_malloc(sheet->budget, order_span * sizeof(*by_order)) : NULL;
    uint8_t *old_present = by_order == NULL ? NULL
        : budget_calloc(sheet->budget, order_span, sizeof(*old_present));
    if (by_order == NULL || old_present == NULL) {
        budget_free(sheet->budget, by_order);
        budget_free(sheet->budget, old_present);
        budget_free(sheet->budget, old_orders);
        result->appended_bounded_out = true;
        return true;
    }
    memset(by_order, 0xff, order_span * sizeof(*by_order));
    bool remap_valid = true;
    for (size_t j = 0; j < sheet->count; j++) {
        if (sheet->rules[j].order > (UINT_MAX - 1u) / 2u) {
            remap_valid = false;
            break;
        }
        size_t key = (size_t) sheet->rules[j].order * 2u
            + (sheet->rules[j].important ? 1u : 0u);
        if (key >= order_span || by_order[key] != UINT16_MAX) {
            remap_valid = false;
            break;
        }
        by_order[key] = (uint16_t) j;
    }
    uint16_t *remap = old_count == 0 ? NULL
        : budget_malloc(sheet->budget, old_count * sizeof(*remap));
    if (old_count != 0 && remap == NULL) remap_valid = false;
    for (size_t i = 0; remap_valid && i < old_count; i++) {
        unsigned order = old_orders[i] / 2u;
        unsigned important = old_orders[i] & 1u;
        if (shifted && order != UINT_MAX && order >= boundary) {
            if (appended_orders > (UINT_MAX - 1u) / 2u - order) {
                remap_valid = false;
                break;
            }
            order += appended_orders;
        }
        size_t key = (size_t) order * 2u + important;
        if (key >= order_span || by_order[key] == UINT16_MAX) {
            remap_valid = false;
            break;
        }
        remap[i] = by_order[key];
        old_present[key] = 1;
    }
    if (remap_valid) {
        /* Every prior rule mapped, so the new rules are exactly the
           remainder; the module sheets a page inserts late can carry a
           few hundred of them. */
        size_t appended_capacity = sheet->count - old_count;
        result->appended = appended_capacity == 0 ? NULL
            : budget_malloc(sheet->budget,
                            appended_capacity * sizeof(*result->appended));
        if (appended_capacity != 0 && result->appended == NULL) {
            result->appended_bounded_out = true;
        }
        for (size_t j = 0; !result->appended_bounded_out && j < sheet->count;
             j++) {
            size_t key = (size_t) sheet->rules[j].order * 2u
                + (sheet->rules[j].important ? 1u : 0u);
            if (key < order_span && old_present[key]) continue;
            if (result->appended_count == appended_capacity) {
                result->appended_bounded_out = true;
                break;
            }
            result->appended[result->appended_count++] = (uint32_t) j;
        }
        result->remap = remap;
    } else {
        budget_free(sheet->budget, remap);
        result->appended_bounded_out = true;
    }
    budget_free(sheet->budget, by_order);
    budget_free(sheet->budget, old_present);
    budget_free(sheet->budget, old_orders);
    return true;
}

/* The cascade-order spans of the adopted sources being removed, ascending
   and disjoint, and what they take out of the order space below a point. */
typedef struct {
    unsigned begin[DOCUMENT_ADOPTED_TIER_LIMIT];
    unsigned end[DOCUMENT_ADOPTED_TIER_LIMIT];
    unsigned below[DOCUMENT_ADOPTED_TIER_LIMIT];
    size_t count;
} StyleRemovedOrders;

/* The order `order` takes once the spans are gone, or UINT_MAX when one of
   them holds it. */
static unsigned style_removed_order_map(const StyleRemovedOrders *removed,
                                        unsigned order)
{
    size_t low = 0, high = removed->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        if (removed->end[middle] <= order) low = middle + 1u;
        else high = middle;
    }
    if (low < removed->count && order >= removed->begin[low]) return UINT_MAX;
    unsigned taken = low == 0 ? 0
        : removed->below[low - 1u] + (removed->end[low - 1u]
                                      - removed->begin[low - 1u]);
    return order - taken;
}

/* A packed order (declaration order in the low eight bits): UINT_MAX when
   removed. Saturated packs are refused before anything moves. */
static unsigned style_removed_packed_map(const StyleRemovedOrders *removed,
                                         unsigned packed)
{
    unsigned order = style_removed_order_map(removed, packed >> 8);
    return order == UINT_MAX ? UINT_MAX
        : (order << 8) | (packed & UINT8_MAX);
}

bool stylesheet_remove_adopted_sources_tracked(
    Stylesheet *sheet, const lxb_dom_node_t *const *nodes, size_t count,
    StylesheetAppendResult *result, bool *affects_discovery)
{
    if (result == NULL || affects_discovery == NULL) return false;
    memset(result, 0, sizeof(*result));
    *affects_discovery = false;
    if (sheet == NULL || sheet->budget == NULL || (nodes == NULL && count != 0)
        || sheet->style_sources_bounded_out || sheet->rule_batch_active)
        return false;
    size_t held = sheet->scopes.adopted_source_count;
    if (count == 0 || held > DOCUMENT_ADOPTED_TIER_LIMIT
        || held > sheet->style_source_count || count > held
        || sheet->count > UINT16_MAX
        || sheet->next_order > (UINT_MAX >> 8)
        || sheet->scopes.adopted_rule_order_end > sheet->next_order)
        return false;
    size_t base = sheet->style_source_count - held;
    const unsigned *first = &sheet->style_source_first_order[base];
    bool gone[DOCUMENT_ADOPTED_TIER_LIMIT] = {false};
    for (size_t i = 0; i < count; i++) {
        size_t k = 0;
        while (k < held && sheet->style_source_nodes[base + k] != nodes[i]) k++;
        if (k == held || gone[k]) return false;
        gone[k] = true;
    }
    /* Each source's rules are the span up to the next source's first
       order; the last one's ends with the adopted tail. */
    StyleRemovedOrders removed = {0};
    unsigned total = 0;
    for (size_t k = 0; k < held; k++) {
        unsigned end = k + 1u < held ? first[k + 1u]
            : sheet->scopes.adopted_rule_order_end;
        if (first[k] > end) return false;
        if (!gone[k] || first[k] == end) continue;
        removed.begin[removed.count] = first[k];
        removed.end[removed.count] = end;
        removed.below[removed.count] = total;
        removed.count++;
        total += end - first[k];
    }
    /* Shadow-tree <style> ranges belong to document sources, which come
       before the adopted tail; one inside a removed span is not this
       sheet's layout. */
    for (size_t j = 0; j < sheet->scopes.shadow_scope_count; j++) {
        const StyleShadowScope *scope = &sheet->scopes.shadow_scopes[j];
        if (scope->end > scope->begin
            && (style_removed_order_map(&removed, scope->begin) == UINT_MAX
                || style_removed_order_map(&removed, scope->end - 1u)
                       == UINT_MAX)) return false;
    }
    size_t old_count = sheet->count;
    uint16_t *remap = old_count == 0 ? NULL
        : budget_malloc(sheet->budget, old_count * sizeof(*remap));
    if (old_count != 0 && remap == NULL) return false;
    /* Removed rules that hid an element or gave it an image: what they
       leave visible may need image discovery, as an appended rule's may. */
    size_t gone_rules = 0;
    for (size_t i = 0; i < old_count; i++) {
        if (sheet->rules[i].order != UINT_MAX
            && style_removed_order_map(&removed, sheet->rules[i].order)
                   == UINT_MAX) remap[gone_rules++] = (uint16_t) i;
    }
    if (gone_rules != 0) {
        uint32_t *indices = budget_malloc(sheet->budget,
                                          gone_rules * sizeof(*indices));
        for (size_t i = 0; indices != NULL && i < gone_rules; i++)
            indices[i] = remap[i];
        *affects_discovery = indices == NULL
            || stylesheet_rules_affect_discovery(sheet, indices, gone_rules);
        budget_free(sheet->budget, indices);
    }
    /* Removal keeps the relative cascade order of every surviving rule, so
       the sorted array stays sorted as it is compacted. */
    size_t kept = 0;
    for (size_t i = 0; i < old_count; i++) {
        StyleRule rule = sheet->rules[i];
        unsigned order = rule.order == UINT_MAX ? UINT_MAX
            : style_removed_order_map(&removed, rule.order);
        if (rule.order != UINT_MAX && order == UINT_MAX) {
            remap[i] = UINT16_MAX;
            if (rule.important && sheet->important_rule_count != 0)
                sheet->important_rule_count--;
            continue;
        }
        rule.order = order;
        remap[i] = (uint16_t) kept;
        sheet->rules[kept++] = rule;
    }
    sheet->count = kept;
    size_t custom_kept = 0;
    for (size_t j = 0; j < sheet->custom_rule_count; j++) {
        unsigned packed = style_removed_packed_map(
            &removed, sheet->custom_rules[j].order);
        if (packed == UINT_MAX) continue;
        StyleCustomRule rule = sheet->custom_rules[j];
        rule.order = packed;
        sheet->custom_rules[custom_kept++] = rule;
    }
    sheet->custom_rule_count = custom_kept;
    size_t transition_kept = 0;
    for (size_t j = 0; j < sheet->transition_rule_count; j++) {
        unsigned packed = style_removed_packed_map(
            &removed, sheet->transition_rules[j].order);
        if (packed == UINT_MAX) continue;
        StyleTransitionRule rule = sheet->transition_rules[j];
        rule.order = packed;
        sheet->transition_rules[transition_kept++] = rule;
    }
    sheet->transition_rule_count = transition_kept;
    size_t revert_kept = 0;
    for (size_t j = 0; j < sheet->revert_rule_mask_count; j++) {
        unsigned order = style_removed_order_map(
            &removed, sheet->revert_rule_masks[j].order);
        if (order == UINT_MAX) continue;
        StyleRevertRuleMask mask = sheet->revert_rule_masks[j];
        mask.order = order;
        sheet->revert_rule_masks[revert_kept++] = mask;
    }
    sheet->revert_rule_mask_count = revert_kept;
    for (size_t j = 0; j < sheet->scopes.shadow_scope_count; j++) {
        StyleShadowScope *scope = &sheet->scopes.shadow_scopes[j];
        if (scope->end <= scope->begin) continue;
        unsigned last = style_removed_order_map(&removed, scope->end - 1u);
        scope->begin = style_removed_order_map(&removed, scope->begin);
        scope->end = last + 1u;
    }
    /* The source table loses the removed entries; the survivors' first
       orders close the gaps. */
    size_t at = base;
    for (size_t k = 0; k < held; k++) {
        if (gone[k]) continue;
        /* An empty survivor may share its first order with the start of a
           removed span after it: only spans that end at or below it move
           it down. */
        unsigned begin = first[k];
        unsigned taken = 0;
        for (size_t r = 0; r < removed.count && removed.end[r] <= begin; r++)
            taken += removed.end[r] - removed.begin[r];
        sheet->style_source_nodes[at] = sheet->style_source_nodes[base + k];
        sheet->style_source_first_order[at] = begin - taken;
        sheet->style_source_revisions[at] =
            sheet->style_source_revisions[base + k];
        sheet->style_source_plain[at] = sheet->style_source_plain[base + k];
        at++;
    }
    sheet->style_source_count = at;
    sheet->scopes.adopted_source_count = (uint8_t) (held - count);
    sheet->scopes.adopted_rule_order_end -= total;
    sheet->next_order -= total;
    /* Every rule-position and order keyed accelerator rebuilds lazily; the
       generation tells the order- and count-keyed caches the set moved. */
    sheet->build_generation = stylesheet_next_generation();
    stylesheet_drop_selector_program(sheet);
    stylesheet_drop_selector_fragment_seeds(sheet);
    stylesheet_drop_rule_index(sheet);
    stylesheet_drop_custom_rule_index(sheet);
    stylesheet_finalize_rule_order(sheet);
    result->old_count = old_count;
    result->remap = remap;
    return true;
}

bool stylesheet_append_style_elements(
    Stylesheet *sheet, lxb_dom_node_t *const *elements, size_t count,
    const TilefinchContentSecurityPolicy *content_security_policy)
{
    if (sheet == NULL || sheet->budget == NULL
        || (elements == NULL && count != 0)) return false;
    if (count == 0) return true;
    sheet->build_generation = stylesheet_next_generation();
    StyleElementsInput input = {elements, count, content_security_policy};
    return stylesheet_run_parse_transaction(sheet, NULL, NULL,
        sheet->current_origin, true, NULL, stylesheet_parse_elements_body,
        &input);
}

bool stylesheet_add_style_element(
    Stylesheet *sheet, lxb_dom_node_t *element,
    const TilefinchContentSecurityPolicy *content_security_policy)
{
    lxb_dom_node_t *elements[] = {element};
    return stylesheet_append_style_elements(
        sheet, elements, 1, content_security_policy);
}

/* Parses one adopted sheet from its text, or replays the parsed form the
   document cached at this revision, and caches what a fresh parse built. A
   replay is the parse it stands for: the IR re-derives every declaration
   against this sheet's intern tables, and the selector fragment is
   verified against the rules it seeds (a miss changes nothing). */
static bool stylesheet_parse_adopted_sheet_text(
    Stylesheet *sheet, const PocDocument *document, lxb_dom_node_t *node,
    uint32_t revision, const char *css, size_t length);

static bool stylesheet_parse_adopted_sheet(Stylesheet *sheet,
                                           const PocDocument *document,
                                           lxb_dom_node_t *node,
                                           uint32_t revision)
{
    size_t length = 0;
    const char *css = document_cssom_sheet_text(node, &length);
    for (lxb_dom_node_t *child = css == NULL ? node->first_child : NULL; child != NULL;
         child = child->next) {
        /* The bridge keeps a constructed sheet's text in one node. */
        if (css != NULL) return stylesheet_add_style_element(sheet, node, NULL);
        css = document_text_data(child, &length);
    }
    stylesheet_note_style_source(sheet, node);
    if (css == NULL || length == 0) return true;
    /* A constructed sheet may hold :host/::slotted() rules: whether they
       apply is settled per adopting root (style_shadow_scope_admits). */
    sheet->parsing_scoped_source = true;
    bool parsed_ok = stylesheet_parse_adopted_sheet_text(
        sheet, document, node, revision, css, length);
    sheet->parsing_scoped_source = false;
    return parsed_ok;
}

/* stylesheet_parse_adopted_sheet, recording whether this sheet's own rules
   set the keyframes summary: removing it later recomputes the summary from
   the sheets that stay. */
static bool stylesheet_parse_adopted_sheet_noted(Stylesheet *sheet,
                                                 const PocDocument *document,
                                                 lxb_dom_node_t *node,
                                                 uint32_t revision)
{
    bool summary = sheet->has_motion_keyframes;
    sheet->has_motion_keyframes = false;
    sheet->parsing_adopted_sheet = true;
    bool parsed = stylesheet_parse_adopted_sheet(sheet, document, node,
                                                 revision);
    sheet->parsing_adopted_sheet = false;
    bool own = sheet->has_motion_keyframes;
    sheet->has_motion_keyframes = summary || own;
    if (parsed)
        document_constructed_sheet_note_keyframes(document, node, revision,
                                                  own);
    return parsed;
}

static bool stylesheet_parse_adopted_sheet_text(
    Stylesheet *sheet, const PocDocument *document, lxb_dom_node_t *node,
    uint32_t revision, const char *css, size_t length)
{
    size_t rules_before = sheet->count;
    const unsigned char *ir = NULL, *fragment = NULL;
    size_t ir_bytes = 0, fragment_bytes = 0;
    bool cached = document_constructed_sheet_cache(
        document, node, revision, &ir, &ir_bytes, &fragment, &fragment_bytes);
    StyleParsedIrApplyResult replayed = STYLE_PARSED_IR_REJECTED;
    if (ir != NULL) {
        replayed = stylesheet_add_parsed_ir_from_context(
            sheet, ir, ir_bytes, NULL, NULL, NULL, NULL);
        if (replayed == STYLE_PARSED_IR_FAILED) return false;
    }
    unsigned char *new_ir = NULL;
    size_t new_ir_bytes = 0;
    /* A sheet parsed once (the common case) keeps no cache; one parsed
       again is likely to be parsed again, and keeps its form. */
    bool keep = cached || document_constructed_sheet_note_parse(
        document, node, revision);
    if (replayed != STYLE_PARSED_IR_APPLIED) {
        bool parsed = ir == NULL && keep
            ? stylesheet_capture_ir(sheet, css, length, NULL, NULL, NULL,
                                    true, &new_ir, &new_ir_bytes)
            : stylesheet_add_css_from_context(
                  sheet, css, length, NULL, NULL, NULL);
        if (!parsed) {
            budget_free(sheet->budget, new_ir);
            return false;
        }
    }
    size_t rules_after = sheet->count;
    if (rules_after <= rules_before || !keep) {
        budget_free(sheet->budget, new_ir);
        return true;
    }
    if (fragment != NULL
        && stylesheet_compiled_fragment_apply(
               sheet, rules_before, rules_after, fragment, fragment_bytes)
           != 0) {
        budget_free(sheet->budget, new_ir);
        return true;
    }
    unsigned char *new_fragment = NULL;
    size_t new_fragment_bytes = 0;
    if (stylesheet_compiled_fragment_build(
            sheet, rules_before, rules_after, &new_fragment,
            &new_fragment_bytes))
        (void) stylesheet_compiled_fragment_apply(
            sheet, rules_before, rules_after, new_fragment,
            new_fragment_bytes);
    /* Keep what was rebuilt, beside the half that still matched. */
    (void) document_constructed_sheet_cache_store(
        document, node, revision,
        new_ir != NULL ? new_ir : (cached ? ir : NULL),
        new_ir != NULL ? new_ir_bytes : (cached ? ir_bytes : 0),
        new_fragment, new_fragment_bytes);
    budget_free(sheet->budget, new_ir);
    budget_free(sheet->budget, new_fragment);
    return true;
}

bool stylesheet_add_adopted_sheet(Stylesheet *sheet,
                                  const PocDocument *document,
                                  lxb_dom_node_t *node, uint32_t revision)
{
    if (sheet == NULL || node == NULL) return false;
    bool known = stylesheet_style_source_known(sheet, node);
    /* A constructed source cannot be parsed without an order boundary:
       untracked rules would have source bit zero and escape confinement.
       Decline the optional source before parsing, without invalidating
       the boundaries of adopted sources that already fit. */
    if (!known && (sheet->style_sources_bounded_out
                   || sheet->style_source_count == STYLE_SOURCE_NODE_LIMIT))
        return true;
    /* The parsed rules must stay contiguous for the selector fragment
       until it is applied: parse inside a rule batch (the caller's when
       one is open). */
    bool own_batch = !sheet->rule_batch_active
        && stylesheet_begin_rule_batch(sheet);
    bool parsed = stylesheet_parse_adopted_sheet_noted(sheet, document,
                                                       node, revision);
    if (own_batch && !stylesheet_end_rule_batch(sheet)) parsed = false;
    if (!parsed) return false;
    for (size_t i = 0; i < sheet->style_source_count; i++) {
        if (sheet->style_source_nodes[i] != node) continue;
        sheet->style_source_revisions[i] = revision;
        sheet->style_source_plain[i] = stylesheet_constructed_sheet_plain(node);
        break;
    }
    if (!known && stylesheet_style_source_known(sheet, node)
        && sheet->scopes.adopted_source_count < UINT8_MAX) {
        sheet->scopes.adopted_source_count++;
        sheet->scopes.adopted_rule_order_end = sheet->next_order;
        sheet->scopes.adopted_sources_signature = document_adopted_tier_hash(
            sheet->scopes.adopted_sources_signature, node, revision);
    }
    return true;
}

bool stylesheet_add_adopted_sheets(Stylesheet *sheet,
                                   const PocDocument *document)
{
    lxb_dom_node_t *nodes[DOCUMENT_ADOPTED_TIER_LIMIT];
    uint32_t revisions[DOCUMENT_ADOPTED_TIER_LIMIT];
    size_t count = document_adopted_sheets_active(
        document, nodes, revisions, DOCUMENT_ADOPTED_TIER_LIMIT);
    /* Past the bound the tier is applied up to it. */
    if (count == SIZE_MAX) count = DOCUMENT_ADOPTED_TIER_LIMIT;
    for (size_t i = 0; i < count; i++) {
        if (!stylesheet_add_adopted_sheet(sheet, document, nodes[i],
                                          revisions[i]))
            return false;
    }
    /* Scope metadata is optional: a refusal suppresses confined sources
       rather than retiring the page's entire stylesheet. */
    (void) stylesheet_set_adopted_scopes(sheet, document, NULL, 0, NULL, NULL);
    return true;
}

#define stylesheet_signature_bytes fnv1a64

static uint64_t stylesheet_signature_container_queries(
    uint64_t hash, const Stylesheet *sheet)
{
    uint8_t query_count = sheet->conditional_queries == NULL ? 0
        : sheet->conditional_queries->query_count;
    uint8_t name_count = sheet->conditional_queries == NULL ? 0
        : sheet->conditional_queries->name_count;
    hash = stylesheet_signature_bytes(
        hash, &query_count, sizeof(query_count));
    hash = stylesheet_signature_bytes(
        hash, &name_count, sizeof(name_count));
    if (sheet->conditional_queries == NULL) return hash;
    hash = stylesheet_signature_bytes(
        hash, sheet->conditional_queries->queries,
        query_count * sizeof(sheet->conditional_queries->queries[0]));
    hash = stylesheet_signature_bytes(
        hash, sheet->conditional_queries->names,
        name_count * sizeof(sheet->conditional_queries->names[0]));
    return hash;
}

static uint64_t stylesheet_parse_context_with_text_count(
    const Stylesheet *sheet, size_t generated_text_count)
{
    if (sheet == NULL) return 0;
    uint64_t hash = UINT64_C(1469598103934665603);
    hash = stylesheet_signature_bytes(
        hash, &sheet->variable_count, sizeof(sheet->variable_count));
    for (size_t i = 0; i < sheet->variable_count; i++) {
        const StyleVariable *variable = &sheet->variables[i];
        hash = stylesheet_signature_bytes(
            hash, variable->name, variable->name_length + 1u);
        hash = stylesheet_signature_bytes(
            hash, variable->value, variable->value_length + 1u);
    }
    /* Registered initial values answer var() lookups without an element. */
    hash = stylesheet_signature_bytes(
        hash, &sheet->registered_property_count,
        sizeof(sheet->registered_property_count));
    for (size_t i = 0; i < sheet->registered_property_count; i++) {
        const StyleRegisteredProperty *property =
            &sheet->registered_properties[i];
        hash = stylesheet_signature_bytes(
            hash, property->name, property->name_length + 1u);
        uint8_t flags = (property->inherits ? 1u : 0u)
            | (property->length_syntax ? 2u : 0u)
            | (property->registered_by_api ? 4u : 0u);
        hash = stylesheet_signature_bytes(hash, &flags, sizeof(flags));
        if (property->initial_value != NULL) {
            hash = stylesheet_signature_bytes(
                hash, property->initial_value,
                property->initial_length + 1u);
        }
    }
    hash = stylesheet_signature_bytes(
        hash, &sheet->layer_count, sizeof(sheet->layer_count));
    hash = stylesheet_signature_bytes(
        hash, sheet->layer_names,
        sheet->layer_count * sizeof(sheet->layer_names[0]));
    hash = stylesheet_signature_bytes(
        hash, sheet->layer_parents,
        sheet->layer_count * sizeof(sheet->layer_parents[0]));
    /* These intern pools have hard structural caps.  A suffix which consumes
       a slot before an already-compiled external sheet would change which
       later declarations survive a clean document-order rebuild even when
       the suffix adds no global variables. */
    hash = stylesheet_signature_bytes(
        hash, &sheet->image_url_count, sizeof(sheet->image_url_count));
    hash = stylesheet_signature_bytes(
        hash, &generated_text_count, sizeof(generated_text_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->counter_operation_set_count,
        sizeof(sheet->counter_operation_set_count));
    uint8_t grid_area_name_count =
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->name_count;
    uint8_t grid_area_template_count =
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->template_count;
    uint8_t grid_track_template_count =
        sheet->grid_tracks == NULL ? 0 : (uint8_t) sheet->grid_tracks->count;
    uint8_t grid_line_name_count =
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->line_name_count;
    hash = stylesheet_signature_bytes(
        hash, &grid_area_name_count, sizeof(grid_area_name_count));
    hash = stylesheet_signature_bytes(
        hash, &grid_area_template_count, sizeof(grid_area_template_count));
    hash = stylesheet_signature_bytes(
        hash, &grid_track_template_count,
        sizeof(grid_track_template_count));
    hash = stylesheet_signature_bytes(
        hash, &grid_line_name_count, sizeof(grid_line_name_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->border_color_set_count,
        sizeof(sheet->border_color_set_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->math_program_count, sizeof(sheet->math_program_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->math_instruction_count,
        sizeof(sheet->math_instruction_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->custom_rule_count, sizeof(sheet->custom_rule_count));
    hash = stylesheet_signature_container_queries(hash, sheet);
    size_t image_source_count =
        sheet->image_sources == NULL ? 0 : sheet->image_sources->count;
    hash = stylesheet_signature_bytes(
        hash, &image_source_count, sizeof(image_source_count));
    size_t family_count =
        sheet->web_fonts == NULL ? 0 : sheet->web_fonts->family_count;
    hash = stylesheet_signature_bytes(
        hash, &family_count, sizeof(family_count));
    if (sheet->web_fonts != NULL) {
        for (size_t i = 0; i < family_count; i++) {
            const StyleWebFontFamily *family =
                &sheet->web_fonts->families[i];
            hash = stylesheet_signature_bytes(
                hash, family->name, strlen(family->name) + 1u);
            hash = stylesheet_signature_bytes(
                hash, &family->regular.source_count,
                sizeof(family->regular.source_count));
            hash = stylesheet_signature_bytes(
                hash, &family->bold.source_count,
                sizeof(family->bold.source_count));
        }
    }
    return hash;
}

uint64_t stylesheet_parse_context_signature(const Stylesheet *sheet)
{
    return stylesheet_parse_context_with_text_count(
        sheet, sheet == NULL ? 0 : sheet->generated_text_count);
}

/* What a head mark cannot cut back: root variables (rewritten in place),
   @property registrations, layers, @container queries, grid templates,
   @font-face families, keyframes, scopes and in-place rewrites. */
static uint64_t stylesheet_head_fixed_signature(const Stylesheet *sheet)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    hash = stylesheet_signature_bytes(
        hash, &sheet->rewrite_epoch, sizeof(sheet->rewrite_epoch));
    hash = stylesheet_signature_bytes(
        hash, &sheet->variable_count, sizeof(sheet->variable_count));
    for (size_t i = 0; i < sheet->variable_count; i++) {
        /* A redeclaration stores new arena text. */
        hash = stylesheet_signature_bytes(
            hash, &sheet->variables[i].value,
            sizeof(sheet->variables[i].value));
    }
    hash = stylesheet_signature_bytes(
        hash, &sheet->registered_property_count,
        sizeof(sheet->registered_property_count));
    hash = stylesheet_signature_bytes(
        hash, &sheet->layer_count, sizeof(sheet->layer_count));
    hash = stylesheet_signature_container_queries(hash, sheet);
    size_t grid[4] = {
        sheet->grid_tracks == NULL ? 0 : sheet->grid_tracks->count,
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->name_count,
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->template_count,
        sheet->grid_areas == NULL ? 0 : sheet->grid_areas->line_name_count
    };
    hash = stylesheet_signature_bytes(hash, grid, sizeof(grid));
    size_t families = sheet->web_fonts == NULL
        ? 0 : sheet->web_fonts->family_count;
    hash = stylesheet_signature_bytes(hash, &families, sizeof(families));
    for (size_t i = 0; i < families; i++) {
        const StyleWebFontFamily *family = &sheet->web_fonts->families[i];
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT;
             face++) {
            hash = stylesheet_signature_bytes(
                hash, &family->faces[face].source_count,
                sizeof(family->faces[face].source_count));
        }
    }
    size_t motion[3] = {
        sheet->motion_css_length, sheet->motion_css_rules,
        sheet->motion_css_keyframes
    };
    hash = stylesheet_signature_bytes(hash, motion, sizeof(motion));
    bool flags[2] = {
        sheet->has_motion_keyframes, sheet->motion_css_bounded_out
    };
    hash = stylesheet_signature_bytes(hash, flags, sizeof(flags));
    size_t scopes[2] = {
        sheet->scopes.adopted_source_count,
        sheet->scopes.shadow_scope_count
    };
    return stylesheet_signature_bytes(hash, scopes, sizeof(scopes));
}

static void stylesheet_head_mark_capture(Stylesheet *sheet)
{
    StyleHeadMark *mark = &sheet->head_mark;
    *mark = (StyleHeadMark) {
        .state = STYLE_HEAD_MARK_SET,
        .next_order = sheet->next_order,
        .modern_typography_mask = sheet->modern_typography_mask,
        .has_bidi_declarations = sheet->has_bidi_declarations,
        .has_multicolumn_rules = sheet->has_multicolumn_rules,
        .has_container_relative_units = sheet->has_container_relative_units,
        .image_declarations_use_variables =
            sheet->image_declarations_use_variables,
        .has_scroll_interaction_rules = sheet->has_scroll_interaction_rules,
        .has_cursor_rules = sheet->has_cursor_rules,
        .modern_property_mask = sheet->modern_property_mask,
        .custom_rule_count = sheet->custom_rule_count,
        .transition_rule_count = sheet->transition_rule_count,
        .revert_rule_mask_count = sheet->revert_rule_mask_count,
        .declaration_count = sheet->declaration_count,
        .declaration_value_bytes = sheet->declaration_value_bytes,
        .deferred_bytes = sheet->deferred_bytes,
        .deferred_instruction_count = sheet->deferred_instruction_count,
        .math_instruction_count = sheet->math_instruction_count,
        .math_program_count = sheet->math_program_count,
        .generated_text_count = sheet->generated_text_count,
        .generated_text_bytes = sheet->generated_text_bytes,
        .image_url_count = sheet->image_url_count,
        .image_url_bytes = sheet->image_url_bytes,
        .image_source_count = sheet->image_sources == NULL
            ? 0 : sheet->image_sources->count,
        .image_source_base_bytes = sheet->image_sources == NULL
            ? 0 : sheet->image_sources->retained_base_bytes,
        .counter_operation_set_count = sheet->counter_operation_set_count,
        .border_color_set_count = sheet->border_color_set_count,
        .paint_stack_count = sheet->paint_storage == NULL
            ? 0 : sheet->paint_storage->count,
        .custom_value_long_bytes = sheet->custom_value_long_bytes,
        .text_tail = sheet->selector_chunks_tail,
        .text_tail_used = sheet->selector_chunks_tail == NULL
            ? 0 : sheet->selector_chunks_tail->used,
        .selector_bytes = sheet->selector_bytes,
        .selector_storage_bytes = sheet->selector_storage_bytes,
        .fixed = stylesheet_head_fixed_signature(sheet)
    };
}

void stylesheet_set_head_mark(Stylesheet *sheet)
{
    if (sheet != NULL) stylesheet_head_mark_capture(sheet);
}

static bool style_source_in_head(const lxb_dom_node_t *element)
{
    for (const lxb_dom_node_t *node = element->parent; node != NULL;
         node = node->parent) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) return false;
        if (node->local_name == LXB_TAG_HEAD) return true;
        if (node->local_name == LXB_TAG_BODY
            || node->local_name == LXB_TAG_HTML) return false;
    }
    return false;
}

static void stylesheet_head_mark_note(Stylesheet *sheet,
                                      const lxb_dom_node_t *element)
{
    StyleHeadMark *mark = &sheet->head_mark;
    if (mark->state == STYLE_HEAD_MARK_INVALID) return;
    bool head = style_source_in_head(element);
    if (mark->state == STYLE_HEAD_MARK_NONE) {
        if (!head) stylesheet_head_mark_capture(sheet);
    } else if (head) {
        mark->state = STYLE_HEAD_MARK_INVALID;
    }
}

/* Whether the mark still describes a prefix of the sheet: nothing it
   cannot undo moved, every pool only grew, and the custom, transition and
   revert records (appended in source order) split at its order. */
static bool stylesheet_head_mark_applies(const Stylesheet *sheet)
{
    const StyleHeadMark *mark = &sheet->head_mark;
    size_t image_sources = sheet->image_sources == NULL
        ? 0 : sheet->image_sources->count;
    size_t paint_stacks = sheet->paint_storage == NULL
        ? 0 : sheet->paint_storage->count;
    if (mark->fixed != stylesheet_head_fixed_signature(sheet)
        || mark->next_order > sheet->next_order
        || mark->custom_rule_count > sheet->custom_rule_count
        || mark->transition_rule_count > sheet->transition_rule_count
        || mark->revert_rule_mask_count > sheet->revert_rule_mask_count
        || mark->declaration_count > sheet->declaration_count
        || mark->declaration_value_bytes > sheet->declaration_value_bytes
        || mark->deferred_bytes > sheet->deferred_bytes
        || mark->deferred_instruction_count
               > sheet->deferred_instruction_count
        || mark->math_instruction_count > sheet->math_instruction_count
        || mark->math_program_count > sheet->math_program_count
        || mark->generated_text_count > sheet->generated_text_count
        || mark->generated_text_bytes > sheet->generated_text_bytes
        || mark->image_url_count > sheet->image_url_count
        || mark->image_url_bytes > sheet->image_url_bytes
        || mark->image_source_count > image_sources
        || mark->counter_operation_set_count
               > sheet->counter_operation_set_count
        || mark->border_color_set_count > sheet->border_color_set_count
        || mark->paint_stack_count > paint_stacks
        || mark->custom_value_long_bytes > sheet->custom_value_long_bytes
        || mark->selector_bytes > sheet->selector_bytes) return false;
    if (mark->text_tail != NULL) {
        bool found = false;
        for (const StyleTextChunk *chunk = sheet->selector_chunks;
             chunk != NULL; chunk = chunk->next) {
            if (chunk == mark->text_tail) {
                found = chunk->used >= mark->text_tail_used;
                break;
            }
        }
        if (!found) return false;
    }
    for (size_t i = 0; i < sheet->custom_rule_count; i++) {
        bool before = (sheet->custom_rules[i].order >> 8) < mark->next_order;
        if (before != (i < mark->custom_rule_count)) return false;
    }
    for (size_t i = 0; i < sheet->transition_rule_count; i++) {
        bool before =
            (sheet->transition_rules[i].order >> 8) < mark->next_order;
        if (before != (i < mark->transition_rule_count)) return false;
    }
    for (size_t i = 0; i < sheet->revert_rule_mask_count; i++) {
        bool before = sheet->revert_rule_masks[i].order < mark->next_order;
        if (before != (i < mark->revert_rule_mask_count)) return false;
    }
    return true;
}

static int stylesheet_compare_u16(const void *left, const void *right)
{
    uint16_t a = *(const uint16_t *) left, b = *(const uint16_t *) right;
    return a < b ? -1 : a > b;
}

/* Keeps the compiled selector program of the rules before `order_end`,
   packed: a rule's instructions are position-independent and run to the
   start of the next compiled rule's, so the cut leaves no unreachable
   instructions behind and the program does not grow across navigations.
   Returns the kept rules' new offsets (in rule order, to install once the
   rules are filtered), or NULL with the program dropped (it compiles again
   on first use). */
static uint16_t *stylesheet_head_pack_selector_program(
    Stylesheet *sheet, unsigned order_end, size_t kept)
{
    Budget *budget = sheet->budget;
    size_t count = sheet->count;
    size_t total = sheet->selector_program_instruction_count;
    if (!sheet->selector_program_ready || sheet->selector_program == NULL
        || sheet->selector_program_offsets == NULL || kept == 0
        || count > UINT16_MAX || total >= UINT16_MAX) {
        stylesheet_drop_selector_program(sheet);
        return NULL;
    }
    uint16_t *starts = budget_malloc(budget, count * sizeof(*starts));
    uint16_t *moved = budget_malloc(budget, count * sizeof(*moved));
    uint16_t *offsets = budget_malloc(budget, kept * sizeof(*offsets));
    StyleSelectorInstruction *program = NULL;
    bool packed = starts != NULL && moved != NULL && offsets != NULL;
    size_t distinct = 0;
    for (size_t i = 0; packed && i < count; i++) {
        uint16_t offset = sheet->selector_program_offsets[i];
        if (offset != UINT16_MAX) starts[distinct++] = offset;
    }
    if (packed && distinct > 1)
        qsort(starts, distinct, sizeof(*starts), stylesheet_compare_u16);
    size_t unique = 0;
    for (size_t i = 0; packed && i < distinct; i++) {
        if (unique == 0 || starts[unique - 1u] != starts[i])
            starts[unique++] = starts[i];
    }
    for (size_t i = 0; packed && i < unique; i++) moved[i] = UINT16_MAX;
    /* Mark the runs the kept rules use. */
    size_t live = 0;
    for (size_t i = 0; packed && i < count; i++) {
        uint16_t offset = sheet->selector_program_offsets[i];
        if (sheet->rules[i].order >= order_end || offset == UINT16_MAX)
            continue;
        const uint16_t *found = bsearch(&offset, starts, unique,
            sizeof(*starts), stylesheet_compare_u16);
        size_t k = (size_t) (found - starts);
        size_t end = k + 1u < unique ? starts[k + 1u] : total;
        if (found == NULL || end > total || end <= offset) {
            packed = false;
        } else if (moved[k] == UINT16_MAX) {
            moved[k] = 0;
            live += end - offset;
        }
    }
    if (packed && live != 0) {
        program = budget_malloc(budget, live * sizeof(*program));
        packed = program != NULL;
    }
    size_t at = 0;
    for (size_t k = 0; packed && k < unique; k++) {
        if (moved[k] == UINT16_MAX) continue;
        size_t end = k + 1u < unique ? starts[k + 1u] : total;
        size_t length = end - starts[k];
        memcpy(program + at, sheet->selector_program + starts[k],
               length * sizeof(*program));
        moved[k] = (uint16_t) at;
        at += length;
    }
    size_t compiled = 0, next = 0;
    for (size_t i = 0; packed && i < count; i++) {
        if (sheet->rules[i].order >= order_end) continue;
        uint16_t offset = sheet->selector_program_offsets[i];
        if (offset == UINT16_MAX) {
            offsets[next++] = UINT16_MAX;
            continue;
        }
        const uint16_t *found = bsearch(&offset, starts, unique,
            sizeof(*starts), stylesheet_compare_u16);
        offsets[next++] = moved[found - starts];
        compiled++;
    }
    budget_free(budget, starts);
    budget_free(budget, moved);
    if (!packed || compiled == 0) {
        budget_free(budget, offsets);
        budget_free(budget, program);
        stylesheet_drop_selector_program(sheet);
        return NULL;
    }
    budget_free(budget, sheet->selector_program);
    budget_free(budget, sheet->selector_program_offsets);
    sheet->selector_program = program;
    sheet->selector_program_offsets = NULL;
    sheet->selector_program_instruction_count = live;
    sheet->selector_program_rule_count = compiled;
    sheet->selector_program_bytes =
        kept * sizeof(*offsets) + live * sizeof(*program);
    return offsets;
}

bool stylesheet_truncate_to_head(Stylesheet *sheet, bool body_sources)
{
    if (sheet == NULL || sheet->budget == NULL || sheet->rule_batch_active
        || sheet->selector_append_active
        || sheet->selector_fragment_program != NULL
        || sheet->scopes.adopted_source_count != 0
        || sheet->scopes.shadow_scope_count != 0
        || sheet->head_mark.state == STYLE_HEAD_MARK_INVALID) return false;
    /* The user stylesheet is parsed after the document's sources and ends
       the head part as a body source does (stylesheet_add_user_css), so
       its rules are cut with the body and the caller adds it again. A user
       rule inside the head part would be kept and then added twice. */
    unsigned head_end = sheet->head_mark.state == STYLE_HEAD_MARK_NONE
        ? sheet->next_order : sheet->head_mark.next_order;
    for (size_t i = 0; i < sheet->count; i++)
        if (sheet->rules[i].origin != 0 && sheet->rules[i].order < head_end)
            return false;
    for (size_t i = 0; i < sheet->custom_rule_count; i++)
        if (sheet->custom_rules[i].origin != 0
            && (sheet->custom_rules[i].order >> 8) < head_end) return false;
    for (size_t i = 0; i < sheet->transition_rule_count; i++)
        if (sheet->transition_rules[i].origin != 0
            && (sheet->transition_rules[i].order >> 8) < head_end)
            return false;
    if (sheet->head_mark.state == STYLE_HEAD_MARK_NONE) return !body_sources;
    if (!stylesheet_head_mark_applies(sheet)) return false;
    const StyleHeadMark mark = sheet->head_mark;
    size_t kept = 0;
    for (size_t i = 0; i < sheet->count; i++)
        if (sheet->rules[i].order < mark.next_order) kept++;
    bool rule_index = sheet->rule_index_ready;
    stylesheet_drop_rule_index(sheet);
    stylesheet_drop_custom_rule_index(sheet);
    uint16_t *program_offsets =
        stylesheet_head_pack_selector_program(sheet, mark.next_order, kept);
    kept = 0;
    size_t important = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        if (sheet->rules[i].order >= mark.next_order) continue;
        if (sheet->rules[i].important) important++;
        sheet->rules[kept++] = sheet->rules[i];
    }
    sheet->count = kept;
    sheet->important_rule_count = important;
    if (program_offsets != NULL) {
        sheet->selector_program_offsets = program_offsets;
        sheet->selector_program_ready = true;
        sheet->selector_program_attempted = true;
    }
    sheet->custom_rule_count = mark.custom_rule_count;
    sheet->transition_rule_count = mark.transition_rule_count;
    sheet->revert_rule_mask_count = mark.revert_rule_mask_count;
    for (size_t i = 0; i < mark.declaration_count; i++) {
        StyleDeclaration *d = &sheet->declarations[i];
        if ((d->deferred_program_reserved & STYLE_DEFERRED_AFTER_HEAD_MARK)
            != 0) {
            d->mask = 0;
            d->mask_high = 0;
            d->inherit_mask = 0;
            d->values_offset = 0;
            d->values_length = 0;
            d->values_flags &= STYLE_DECLARATION_VALUES_PRESCAN_MASK;
            d->deferred_program_offset = UINT32_MAX;
            d->deferred_program_count = 0;
            d->deferred_program_reserved = (uint16_t) (
                STYLE_DEFERRED_LAZY_UNPARSED | STYLE_DEFERRED_ARENA_BACKED
                | (d->deferred_program_reserved
                   & STYLE_DEFERRED_LAZY_IMPORTANT));
        }
    }
    for (size_t i = mark.declaration_count; i < sheet->declaration_count;
         i++) {
        if ((sheet->declarations[i].deferred_program_reserved
             & STYLE_DEFERRED_ARENA_BACKED) == 0) {
            budget_free(sheet->budget,
                        sheet->declarations[i].deferred_declarations);
        }
    }
    sheet->declaration_count = mark.declaration_count;
    sheet->declaration_value_bytes = mark.declaration_value_bytes;
    sheet->deferred_bytes = mark.deferred_bytes;
    for (size_t i = 0; i < sheet->declaration_index_slot_count; i++)
        sheet->declaration_index_slots[i] = UINT32_MAX;
    for (size_t i = 0; sheet->declaration_index_slots != NULL
                       && i < sheet->declaration_count; i++) {
        if (!style_declaration_index_insert(sheet, (uint32_t) i)) break;
    }
    sheet->deferred_instruction_count = mark.deferred_instruction_count;
    sheet->deferred_program_bytes = sheet->deferred_instruction_count
        * sizeof(*sheet->deferred_instructions);
    sheet->math_instruction_count = mark.math_instruction_count;
    sheet->math_program_count = mark.math_program_count;
    for (size_t i = mark.generated_text_count;
         i < sheet->generated_text_count; i++) {
        budget_free(sheet->budget, sheet->generated_texts[i]);
    }
    sheet->generated_text_count = mark.generated_text_count;
    sheet->generated_text_bytes = mark.generated_text_bytes;
    for (size_t i = mark.image_url_count; i < sheet->image_url_count; i++) {
        budget_free(sheet->budget,
                    (unsigned char *) sheet->image_urls[i]
                        - offsetof(StyleImageReference, reference));
    }
    sheet->image_url_count = mark.image_url_count;
    sheet->image_url_bytes = mark.image_url_bytes;
    if (sheet->image_sources != NULL) {
        for (size_t i = mark.image_source_count;
             i < sheet->image_sources->count; i++) {
            budget_free(sheet->budget,
                        sheet->image_sources->items[i].base_url);
        }
        sheet->image_sources->count = mark.image_source_count;
        sheet->image_sources->retained_base_bytes =
            mark.image_source_base_bytes;
    }
    sheet->counter_operation_set_count = mark.counter_operation_set_count;
    sheet->border_color_set_count = mark.border_color_set_count;
    if (sheet->paint_storage != NULL)
        sheet->paint_storage->count = mark.paint_stack_count;
    sheet->custom_value_long_bytes = mark.custom_value_long_bytes;
    StyleTextChunk *released = mark.text_tail == NULL
        ? sheet->selector_chunks : mark.text_tail->next;
    while (released != NULL) {
        StyleTextChunk *next = released->next;
        budget_free(sheet->budget, released);
        released = next;
    }
    if (mark.text_tail == NULL) {
        sheet->selector_chunks = NULL;
    } else {
        mark.text_tail->next = NULL;
        mark.text_tail->used = mark.text_tail_used;
    }
    sheet->selector_chunks_tail = mark.text_tail;
    sheet->selector_bytes = mark.selector_bytes;
    sheet->selector_storage_bytes = mark.selector_storage_bytes;
    sheet->modern_property_mask = mark.modern_property_mask;
    sheet->modern_typography_mask = mark.modern_typography_mask;
    sheet->has_bidi_declarations = mark.has_bidi_declarations;
    sheet->has_multicolumn_rules = mark.has_multicolumn_rules;
    sheet->has_container_relative_units = mark.has_container_relative_units;
    sheet->image_declarations_use_variables =
        mark.image_declarations_use_variables;
    sheet->has_scroll_interaction_rules = mark.has_scroll_interaction_rules;
    sheet->has_cursor_rules = mark.has_cursor_rules;
    /* The memo would skip noting a style attribute's sparse properties in
       the masks just cut back. */
    (void) stylesheet_drop_inline_scans(sheet);
    sheet->next_order = mark.next_order;
    update_cascade_ranges(sheet);
    sheet->focus_rule_index_ready = false;
    sheet->has_rule_index_ready = false;
    sheet->has_class_hashes_ready = false;
    sheet->has_attribute_memo_count = 0;
    sheet->has_attribute_memo_next = 0;
    sheet->has_plan_ready = false;
    sheet->pseudo_content_ready = false;
    sheet->user_css_changes_context = false;
    sheet->build_generation = stylesheet_next_generation();
    if (rule_index) stylesheet_prepare_rule_index(sheet);
    return true;
}

bool stylesheet_add_user_css(Stylesheet *sheet, const char *css, size_t length)
{
    if (sheet == NULL || sheet->budget == NULL
        || (css == NULL && length != 0)) return false;
    if (length == 0) return true;
    /* What follows the document's <head> sources ends their part of the
       sheet (stylesheet_truncate_to_head). */
    if (sheet->head_mark.state == STYLE_HEAD_MARK_NONE)
        stylesheet_head_mark_capture(sheet);
    sheet->build_generation = stylesheet_next_generation();
    StyleCssTextInput input = {css, length};
    uint64_t context_before = stylesheet_parse_context_signature(sheet);
    bool parsed = stylesheet_run_parse_transaction(sheet, NULL, NULL, 1, false,
        NULL, stylesheet_parse_text_body, &input);
    if (parsed && stylesheet_parse_context_signature(sheet) != context_before)
        sheet->user_css_changes_context = true;
    return parsed;
}

/* Whether every declaration of `name` in declaration text has one of
   `inert`'s values (case-insensitive, `!important` allowed). A declared
   property starts the text or follows `;`, `{` or whitespace and is
   followed by `:`; a substring test took every `flex-direction` for
   `direction`. Any other value, including var(), a comment or an escape,
   is taken as a change. */
static bool style_span_property_values_inert(const char *text, size_t length,
                                             const char *name,
                                             const char *const *inert,
                                             size_t inert_count)
{
    size_t name_length = strlen(name);
    for (size_t at = 0; at + name_length <= length; at++) {
        if (strncasecmp(text + at, name, name_length) != 0) continue;
        char before = at == 0 ? ';' : text[at - 1];
        if (before != ';' && before != '{' && !isspace((unsigned char) before))
            continue;
        size_t cursor = at + name_length;
        while (cursor < length && isspace((unsigned char) text[cursor]))
            cursor++;
        if (cursor >= length || text[cursor] != ':') continue;
        cursor++;
        while (cursor < length && isspace((unsigned char) text[cursor]))
            cursor++;
        size_t end = cursor;
        while (end < length && text[end] != ';' && text[end] != '}') end++;
        size_t value_end = end;
        while (value_end > cursor
               && isspace((unsigned char) text[value_end - 1u])) value_end--;
        if (value_end - cursor >= 9u
            && strncasecmp(text + value_end - 9u, "important", 9u) == 0) {
            size_t bang = value_end - 9u;
            while (bang > cursor && isspace((unsigned char) text[bang - 1u]))
                bang--;
            if (bang > cursor && text[bang - 1u] == '!') {
                value_end = bang - 1u;
                while (value_end > cursor
                       && isspace((unsigned char) text[value_end - 1u]))
                    value_end--;
            }
        }
        bool matched = false;
        for (size_t i = 0; !matched && i < inert_count; i++) {
            matched = strlen(inert[i]) == value_end - cursor
                && strncasecmp(text + cursor, inert[i],
                               value_end - cursor) == 0;
        }
        if (!matched) return false;
        at = end > at ? end - 1u : at;
    }
    return true;
}

bool style_declarations_may_change_direction(const char *text, size_t length)
{
    /* As the parsed declarations count (style_property_direction and
       style_property_unicode_bidi): only an RTL direction or an override
       can reorder text without RTL codepoints. A CSS-wide keyword takes a
       value some other source must already have supplied. */
    static const char *const direction_inert[] = {
        "ltr", "initial", "inherit", "unset", "revert", "revert-layer"
    };
    static const char *const unicode_bidi_inert[] = {
        "normal", "embed", "isolate", "plaintext", "initial", "inherit",
        "unset", "revert", "revert-layer"
    };
    if (text == NULL) return false;
    return !style_span_property_values_inert(
               text, length, "direction", direction_inert,
               sizeof(direction_inert) / sizeof(direction_inert[0]))
        || !style_span_property_values_inert(
               text, length, "unicode-bidi", unicode_bidi_inert,
               sizeof(unicode_bidi_inert) / sizeof(unicode_bidi_inert[0]));
}

/* The selector requires [dir=rtl] on some element outside any functional
   pseudo-class (where :not() could negate it): it cannot match a document
   without dir="rtl" markup. */
static bool style_selector_requires_dir_rtl(const char *selector)
{
    int depth = 0;
    for (const char *at = selector; at != NULL && *at != '\0'; at++) {
        if (*at == '\\' && at[1] != '\0') {
            at++;
            continue;
        }
        if (*at == '(') depth++;
        else if (*at == ')' && depth > 0) depth--;
        if (*at != '[' || depth != 0) continue;
        const char *cursor = at + 1;
        while (isspace((unsigned char) *cursor)) cursor++;
        if (strncasecmp(cursor, "dir", 3) != 0) continue;
        cursor += 3;
        while (isspace((unsigned char) *cursor)) cursor++;
        if (*cursor != '=') continue;
        cursor++;
        while (isspace((unsigned char) *cursor)) cursor++;
        char quote = *cursor == '"' || *cursor == '\'' ? *cursor : 0;
        if (quote != 0) cursor++;
        if (strncasecmp(cursor, "rtl", 3) != 0) continue;
        cursor += 3;
        if (quote != 0) {
            if (*cursor != quote) continue;
            cursor++;
        }
        while (isspace((unsigned char) *cursor)) cursor++;
        if (*cursor == 'i' || *cursor == 'I' || *cursor == 's'
            || *cursor == 'S') {
            cursor++;
            while (isspace((unsigned char) *cursor)) cursor++;
        }
        if (*cursor == ']') return true;
    }
    return false;
}

bool stylesheet_direction_change_rules(const Stylesheet *sheet,
                                       bool rtl_markup_absent,
                                       size_t *indices, size_t capacity,
                                       size_t *count)
{
    if (count != NULL) *count = 0;
    if (sheet == NULL || count == NULL || (indices == NULL && capacity != 0))
        return false;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleDeclaration *declaration =
            stylesheet_rule_declaration(sheet, &sheet->rules[i]);
        if (declaration == NULL) continue;
        bool has_bidi_mask =
            (declaration->mask_high & (S2_DIRECTION | S2_UNICODE_BIDI)) != 0;
        ComputedStyle values = {0};
        if (has_bidi_mask) {
            stylesheet_declaration_values(sheet, declaration, &values);
        }
        if (style_declaration_is_lazy(declaration)) continue;
        bool has_deferred = style_declaration_has_deferred(declaration);
        if (!has_bidi_mask && !has_deferred) continue;
        bool changes =
            ((declaration->mask_high & S2_DIRECTION) != 0
             && computed_style_direction_rtl(&values))
            || ((declaration->mask_high & S2_UNICODE_BIDI) != 0
                && (values.unicode_bidi == STYLE_UNICODE_BIDI_OVERRIDE
                    || values.unicode_bidi
                        == STYLE_UNICODE_BIDI_ISOLATE_OVERRIDE))
            || (has_deferred
                && style_declarations_may_change_direction(
                       declaration->deferred_declarations,
                       declaration->deferred_length));
        if (!changes) continue;
        if (style_rule_is_dead_never_match(sheet, i)) continue;
        if (rtl_markup_absent
            && style_selector_requires_dir_rtl(sheet->rules[i].selector))
            continue;
        if (*count == capacity) return false;
        indices[(*count)++] = i;
    }
    return true;
}

bool stylesheet_rule_index_matches(const Stylesheet *sheet, size_t index,
                                   lxb_dom_node_t *node)
{
    return style_rule_selector_matches(sheet, index, node);
}

bool stylesheet_rule_indices_match_node(const Stylesheet *sheet,
                                        const size_t *indices, size_t count,
                                        lxb_dom_node_t *node)
{
    if (sheet == NULL || indices == NULL || count == 0 || node == NULL)
        return false;
    StyleMatchSubject subject = style_match_subject(sheet, node);
    for (size_t i = 0; i < count; i++) {
        size_t index = indices[i];
        if (index >= sheet->count) continue;
        if (!rule_fast_matches(sheet, &sheet->rules[index], &subject))
            continue;
        if (style_rule_selector_matches(sheet, index, node))
            return true;
    }
    return false;
}

size_t stylesheet_web_font_source_count(const Stylesheet *sheet)
{
    if (sheet == NULL || sheet->web_fonts == NULL) return 0;
    size_t count = 0;
    for (size_t i = 0; i < sheet->web_fonts->family_count; i++) {
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++)
            count += sheet->web_fonts->families[i].faces[face].source_count;
    }
    return count;
}

bool stylesheet_web_font_source(const Stylesheet *sheet, size_t index,
                                StylesheetWebFontSource *source)
{
    if (sheet == NULL || sheet->web_fonts == NULL || source == NULL) {
        return false;
    }
    for (size_t slot = 0; slot < sheet->web_fonts->family_count; slot++) {
        const StyleWebFontFamily *family =
            &sheet->web_fonts->families[slot];
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++) {
            const StyleWebFontFaceSource *selected = &family->faces[face];
            for (size_t candidate = 0;
                 candidate < selected->source_count; candidate++) {
                if (index != 0) {
                    index--;
                    continue;
                }
                *source = (StylesheetWebFontSource) {
                    .reference = selected->references[candidate],
                    .source_base_url = selected->source_bases[candidate],
                    .source_referrer_policy =
                        selected->source_bases[candidate] == NULL
                        ? NULL
                        : selected
                              ->source_referrer_policies[candidate],
                    .family_slot = (unsigned) slot,
                    .bold = sheet->web_fonts->loaded.families[slot]
                                .weights[face] >= 600,
                    .face_slot = (uint8_t) face,
                    .weight = sheet->web_fonts->loaded.families[slot]
                                  .weights[face]
                };
                return true;
            }
        }
    }
    return false;
}

FontFace *stylesheet_web_font_face(Stylesheet *sheet, unsigned family_slot,
                                   bool bold)
{
    return stylesheet_web_font_face_at(sheet, family_slot, bold ? 1u : 0u);
}

FontFace *stylesheet_web_font_face_at(Stylesheet *sheet, unsigned family_slot,
                                     unsigned face_slot)
{
    if (sheet == NULL || sheet->web_fonts == NULL
        || family_slot >= sheet->web_fonts->family_count
        || family_slot >= TILEFINCH_WEB_FONT_FAMILY_LIMIT
        || face_slot >= TILEFINCH_WEB_FONT_WEIGHT_LIMIT) return NULL;
    WebFontFamilyFaces *faces =
        &sheet->web_fonts->loaded.families[family_slot];
    return &faces->faces[face_slot];
}

const WebFontSet *stylesheet_web_font_set(const Stylesheet *sheet)
{
    return sheet == NULL || sheet->web_fonts == NULL
           ? NULL : &sheet->web_fonts->loaded;
}

void stylesheet_share_unchanged_web_fonts(Stylesheet *target,
    const StyleWebFonts *source, size_t maximum_backend_bytes)
{
    if (target == NULL || source == NULL || target->web_fonts == source
        || target->web_fonts == NULL) return;
    for (size_t to = 0; to < target->web_fonts->family_count; to++) {
        for (size_t from = 0; from < source->family_count; from++) {
            if (strcmp(target->web_fonts->families[to].name,
                       source->families[from].name) != 0) continue;
            for (size_t tw = 0; tw < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; tw++) {
                const StyleWebFontFaceSource *a = &target->web_fonts->families[to].faces[tw];
                if (a->source_count == 0) continue;
                for (size_t sw = 0; sw < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; sw++) {
                    const StyleWebFontFaceSource *b = &source->families[from].faces[sw];
                    const FontFace *face = &source->loaded.families[from].faces[sw];
                    if (!face->loaded || a->source_count != b->source_count
                        || target->web_fonts->loaded.families[to].weights[tw]
                            != source->loaded.families[from].weights[sw]
                        || target->web_fonts->loaded.families[to].weight_max[tw]
                            != source->loaded.families[from].weight_max[sw]) continue;
                    bool same = true;
                    for (size_t i = 0; i < a->source_count; i++) {
                        const char *ab = a->source_bases[i], *bb = b->source_bases[i];
                        if (strcmp(a->references[i], b->references[i]) != 0
                            || ((ab == NULL) != (bb == NULL))
                            || (ab && strcmp(ab, bb) != 0)
                            || strcmp(a->source_referrer_policies[i], b->source_referrer_policies[i]) != 0)
                            same = false;
                    }
                    if (same && font_face_share_encoded(
                        &target->web_fonts->loaded.families[to].faces[tw],
                        face, target->budget, face->data, face->data_length,
                        maximum_backend_bytes)) break;
                }
            }
            break;
        }
    }
}

void stylesheet_release_web_fonts(Budget *budget, StyleWebFonts *fonts)
{
    if (fonts == NULL) return;
    web_font_set_destroy(&fonts->loaded);
    for (size_t slot = 0; slot < fonts->family_count; slot++) {
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++) {
            StyleWebFontFaceSource *selected = &fonts->families[slot].faces[face];
            for (size_t source = 0; source < selected->source_count; source++) {
                budget_free(budget, selected->source_bases[source]);
                budget_free(budget, selected->references[source]);
            }
        }
    }
    budget_free(budget, fonts);
}

bool stylesheet_web_font_stats(const Stylesheet *sheet,
                               StylesheetWebFontStats *stats)
{
    if (sheet == NULL || stats == NULL) return false;
    *stats = sheet->web_fonts == NULL
             ? (StylesheetWebFontStats) {0}
             : sheet->web_fonts->stats;
    return true;
}

void stylesheet_destroy(Stylesheet *sheet)
{
    if (sheet == NULL) return;
    style_selector_cooperation_end(sheet);
    style_variable_cache_end(sheet);
    style_container_layout_state_clear(sheet);
    style_container_log_release(sheet);
    if (sheet->budget != NULL) {
        for (size_t i = 0; i < sheet->declaration_count; i++) {
            if ((sheet->declarations[i].deferred_program_reserved
                 & STYLE_DEFERRED_ARENA_BACKED) == 0) {
                budget_free(sheet->budget,
                            sheet->declarations[i].deferred_declarations);
            }
        }
        style_scopes_release(sheet);
        budget_free(sheet->budget, sheet->rules);
        budget_free(sheet->budget, sheet->motion_css);
        budget_free(sheet->budget, sheet->focus_rule_indices);
        budget_free(sheet->budget, sheet->has_rule_indices);
        budget_free(sheet->budget, sheet->has_custom_rule_indices);
        budget_free(sheet->budget, sheet->has_class_hashes);
        style_has_plan_destroy(sheet);
        budget_free(sheet->budget, sheet->declarations);
        budget_free(sheet->budget, sheet->declaration_values);
        budget_free(sheet->budget, sheet->revert_rule_masks);
        budget_free(sheet->budget, sheet->declaration_index_slots);
        StyleTextChunk *chunk = sheet->selector_chunks;
        while (chunk != NULL) {
            StyleTextChunk *next = chunk->next;
            budget_free(sheet->budget, chunk);
            chunk = next;
        }
        budget_free(sheet->budget, sheet->variables);
        budget_free(sheet->budget, sheet->custom_rules);
        budget_free(sheet->budget, sheet->registered_properties);
        budget_free(sheet->budget, sheet->transition_rules);
        budget_free(sheet->budget, sheet->conditional_queries);
        if (sheet->paint_storage != NULL) {
            for (size_t block = 0;
                 block < sheet->paint_storage->capacity; block++) {
                budget_free(
                    sheet->budget, sheet->paint_storage->blocks[block]);
            }
            budget_free(sheet->budget, sheet->paint_storage->blocks);
            budget_free(sheet->budget, sheet->paint_storage);
        }
        if (sheet->grid_tracks != NULL) {
            for (size_t block = 0;
                 block < sheet->grid_tracks->capacity; block++) {
                budget_free(
                    sheet->budget, sheet->grid_tracks->blocks[block]);
            }
            budget_free(sheet->budget, sheet->grid_tracks->blocks);
            budget_free(sheet->budget, sheet->grid_tracks);
        }
        budget_free(sheet->budget, sheet->grid_areas);
        budget_free(sheet->budget, sheet->border_color_sets);
        budget_free(sheet->budget, sheet->custom_rule_index);
        budget_free(sheet->budget, (void *) sheet->shadow_carriers);
        budget_free(sheet->budget, sheet->retained_gate);
        budget_free(sheet->budget, sheet->svg_raster_tokens);
        stylesheet_identity_tests_free(sheet);
        budget_free(sheet->budget, sheet->inline_scans);
        budget_free(sheet->budget, sheet->selector_attribute_names);
        budget_free(sheet->budget, sheet->deferred_instructions);
        budget_free(sheet->budget, sheet->class_tokens);
        sheet->class_tokens = NULL;
        sheet->class_tokens_refused = false;
        budget_free(sheet->budget, sheet->resolve_scratch);
        budget_free(sheet->budget, sheet->rule_index_buckets);
        budget_free(sheet->budget, sheet->rule_index_slots);
        budget_free(sheet->budget, sheet->rule_index_entries);
        budget_free(sheet->budget, sheet->rule_index_groups);
        budget_free(sheet->budget, sheet->rule_filters);
        budget_free(sheet->budget, sheet->rule_relational_tokens);
        budget_free(sheet->budget, sheet->rule_ancestor_tokens);
        budget_free(sheet->budget, sheet->selector_program);
        budget_free(sheet->budget, sheet->selector_program_offsets);
        budget_free(sheet->budget, sheet->selector_fragment_program);
        budget_free(sheet->budget, sheet->selector_fragment_offsets);
        budget_free(sheet->budget, sheet->selector_fragment_counts);
        budget_free(sheet->budget, sheet->selector_append_offsets);
        budget_free(sheet->budget, sheet->math_instructions);
        budget_free(sheet->budget, sheet->math_programs);
        for (size_t i = 0; i < sheet->generated_text_count; i++) {
            budget_free(sheet->budget, sheet->generated_texts[i]);
        }
        budget_free(sheet->budget, sheet->generated_texts);
        budget_free(sheet->budget, sheet->counter_operation_sets);
        for (size_t i = 0; i < sheet->image_url_count; i++) {
            StyleImageReference *reference =
                (StyleImageReference *)
                    ((unsigned char *) sheet->image_urls[i]
                     - offsetof(StyleImageReference, reference));
            budget_free(sheet->budget, reference);
        }
        budget_free(sheet->budget, sheet->image_urls);
        if (sheet->image_sources != NULL) {
            for (size_t i = 0; i < sheet->image_sources->count; i++) {
                budget_free(sheet->budget,
                            sheet->image_sources->items[i].base_url);
            }
            budget_free(sheet->budget, sheet->image_sources->items);
            budget_free(sheet->budget, sheet->image_sources);
        }
        stylesheet_release_web_fonts(sheet->budget, sheet->web_fonts);
    }
    memset(sheet, 0, sizeof(*sheet));
}

const StyleGradient *stylesheet_background_overlay_gradient(
    const Stylesheet *sheet, uint16_t one_based_id)
{
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, (uint8_t) one_based_id);
    if (stack == NULL || stack->background_count == 0
        || stack->backgrounds[0].kind != STYLE_PAINT_IMAGE_GRADIENT
        || stack->backgrounds[0].gradient.stop_count < 2) {
        return NULL;
    }
    return &stack->backgrounds[0].gradient;
}

const StyleGradient *stylesheet_background_gradient(
    const Stylesheet *sheet, const ComputedStyle *style)
{
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (stack == NULL
        || (stack->components & STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE) == 0) {
        return NULL;
    }
    for (size_t i = stack->background_count; i-- > 0;) {
        if (stack->backgrounds[i].kind == STYLE_PAINT_IMAGE_GRADIENT
            && stack->backgrounds[i].gradient.stop_count >= 2) {
            return &stack->backgrounds[i].gradient;
        }
    }
    return NULL;
}

size_t stylesheet_box_shadow_count(
    const Stylesheet *sheet, const ComputedStyle *style)
{
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    return stack != NULL
        && (stack->components & STYLE_PAINT_COMPONENT_BOX_SHADOW) != 0
        ? stack->box_shadow_count : 0;
}

const StyleBoxShadow *stylesheet_box_shadow(
    const Stylesheet *sheet, const ComputedStyle *style, size_t index)
{
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (stack == NULL
        || (stack->components & STYLE_PAINT_COMPONENT_BOX_SHADOW) == 0
        || index >= stack->box_shadow_count
        || index >= STYLE_BOX_SHADOW_LIMIT) return NULL;
    return &stack->box_shadows[index];
}

const StylePaintStack *stylesheet_paint_stack(
    const Stylesheet *sheet, uint8_t one_based_id)
{
    if (sheet == NULL || sheet->paint_storage == NULL
        || one_based_id == 0
        || one_based_id > sheet->paint_storage->count) {
        return NULL;
    }
    return style_paint_storage_const_slot(
        sheet->paint_storage, one_based_id - 1u);
}

int stylesheet_border_radius_code(
    const Stylesheet *sheet, const ComputedStyle *style)
{
    (void) sheet;
    if (style == NULL) return 0;
    return style->border_radius;
}

size_t style_selector_rightmost_compound_start(const char *text, size_t length)
{
    size_t split = 0;
    char combinator = 0;
    size_t start = style_selector_last_combinator(
        text, length, &split, &combinator) ? split + 1 : 0;
    while (start < length && isspace((unsigned char) text[start])) start++;
    return start;
}
