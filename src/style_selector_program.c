/* Bounded compilation of the common tag/ID/class selector subset into
   compact right-to-left programs. Complex selectors remain on the string
   matcher in style_match.c. */

#include "style_budget_category.h"
#include "style_match_internal.h"
#include "tilefinch/platform.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <lexbor/tag/tag.h>

void stylesheet_drop_selector_program(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    budget_free(sheet->budget, sheet->selector_program);
    budget_free(sheet->budget, sheet->selector_program_offsets);
    sheet->selector_program = NULL;
    sheet->selector_program_offsets = NULL;
    sheet->selector_program_instruction_count = 0;
    sheet->selector_program_rule_count = 0;
    sheet->selector_program_bytes = 0;
    sheet->selector_program_ready = false;
    sheet->selector_program_attempted = false;
}

#define STYLE_SELECTOR_PROGRAM_BUDGET (320u * 1024u)
#define STYLE_SELECTOR_INTERN_CAPACITY 8192u
#define STYLE_SELECTOR_INTERN_PROBES 8u
#define STYLE_COMPILED_FRAGMENT_MAGIC UINT32_C(0x54465346)
#define STYLE_COMPILED_FRAGMENT_VERSION UINT16_C(4)
#define STYLE_COMPILED_FRAGMENT_MAX_BYTES (256u * 1024u)

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t viewport_width;
    uint32_t viewport_height;
    uint32_t rule_count;
    uint32_t instruction_count;
    uint32_t selector_bytes;
} StyleCompiledFragmentHeader;

typedef struct {
    uint32_t selector_offset;
    uint32_t instruction_offset;
    uint16_t selector_length;
    uint16_t instruction_count;
    uint8_t important;
    uint8_t reserved[3];
} StyleCompiledFragmentEntry;

static bool style_selector_complex_compounds_enabled(void)
{
#ifndef TILEFINCH_NO_TRACE
    return getenv("TILEFINCH_DISABLE_COMPILED_COMPLEX_SELECTORS") == NULL;
#else
    return true;
#endif
}

typedef struct {
    const char *selector;
    StyleSelectorInstruction *instructions;
    size_t count;
    size_t capacity;
    size_t combinators;
    bool complex_compounds;
} StyleSelectorBuilder;

static bool style_selector_builder_emit(StyleSelectorBuilder *builder,
                                        StyleSelectorOpcode opcode,
                                        const char *text, size_t length)
{
    if (length > UINT8_MAX) {
        if (opcode != STYLE_SELECTOR_COMPOUND || length > INT16_MAX)
            return false;
        opcode = (StyleSelectorOpcode) (STYLE_SELECTOR_LONG_COMPOUND
                                       | (length >> 8));
    }
    if (builder == NULL
        || (text != NULL
            && (text < builder->selector
                || (size_t) (text - builder->selector) > UINT16_MAX))) {
        return false;
    }
    if (builder->instructions != NULL) {
        if (builder->count >= builder->capacity) return false;
        builder->instructions[builder->count] = (StyleSelectorInstruction) {
            .text_offset = text == NULL
                ? 0 : (uint16_t) (text - builder->selector),
            .text_length = (uint8_t) length,
            .opcode = (uint8_t) opcode
        };
    }
    builder->count++;
    return true;
}

static uint16_t style_selector_builtin_tag_id(
    const char *text, size_t length)
{
    if (text == NULL || length == 0) return UINT16_MAX;
    switch (length) {
    case 1:
        switch (text[0]) {
        case 'a': return LXB_TAG_A;
        case 'p': return LXB_TAG_P;
        case 'b': return LXB_TAG_B;
        case 'i': return LXB_TAG_I;
        case 's': return LXB_TAG_S;
        case 'u': return LXB_TAG_U;
        case 'q': return LXB_TAG_Q;
        default: break;
        }
        break;
    case 2:
        if (text[0] == 'h') {
            if (text[1] >= '1' && text[1] <= '6')
                return (uint16_t) (LXB_TAG_H1 + (text[1] - '1'));
            if (text[1] == 'r') return LXB_TAG_HR;
        } else if (memcmp(text, "li", 2) == 0) return LXB_TAG_LI;
        else if (memcmp(text, "ul", 2) == 0) return LXB_TAG_UL;
        else if (memcmp(text, "ol", 2) == 0) return LXB_TAG_OL;
        else if (memcmp(text, "td", 2) == 0) return LXB_TAG_TD;
        else if (memcmp(text, "tr", 2) == 0) return LXB_TAG_TR;
        else if (memcmp(text, "th", 2) == 0) return LXB_TAG_TH;
        else if (memcmp(text, "em", 2) == 0) return LXB_TAG_EM;
        else if (memcmp(text, "br", 2) == 0) return LXB_TAG_BR;
        else if (memcmp(text, "dl", 2) == 0) return LXB_TAG_DL;
        else if (memcmp(text, "dt", 2) == 0) return LXB_TAG_DT;
        else if (memcmp(text, "dd", 2) == 0) return LXB_TAG_DD;
        break;
    case 3:
        if (memcmp(text, "div", 3) == 0) return LXB_TAG_DIV;
        if (memcmp(text, "img", 3) == 0) return LXB_TAG_IMG;
        if (memcmp(text, "svg", 3) == 0) return LXB_TAG_SVG;
        if (memcmp(text, "nav", 3) == 0) return LXB_TAG_NAV;
        if (memcmp(text, "pre", 3) == 0) return LXB_TAG_PRE;
        if (memcmp(text, "sub", 3) == 0) return LXB_TAG_SUB;
        if (memcmp(text, "sup", 3) == 0) return LXB_TAG_SUP;
        break;
    case 4:
        if (memcmp(text, "span", 4) == 0) return LXB_TAG_SPAN;
        if (memcmp(text, "body", 4) == 0) return LXB_TAG_BODY;
        if (memcmp(text, "html", 4) == 0) return LXB_TAG_HTML;
        if (memcmp(text, "form", 4) == 0) return LXB_TAG_FORM;
        if (memcmp(text, "code", 4) == 0) return LXB_TAG_CODE;
        if (memcmp(text, "path", 4) == 0) return LXB_TAG_PATH;
        if (memcmp(text, "main", 4) == 0) return LXB_TAG_MAIN;
        break;
    case 5:
        if (memcmp(text, "input", 5) == 0) return LXB_TAG_INPUT;
        if (memcmp(text, "table", 5) == 0) return LXB_TAG_TABLE;
        if (memcmp(text, "label", 5) == 0) return LXB_TAG_LABEL;
        if (memcmp(text, "tbody", 5) == 0) return LXB_TAG_TBODY;
        if (memcmp(text, "thead", 5) == 0) return LXB_TAG_THEAD;
        if (memcmp(text, "small", 5) == 0) return LXB_TAG_SMALL;
        if (memcmp(text, "aside", 5) == 0) return LXB_TAG_ASIDE;
        break;
    case 6:
        if (memcmp(text, "button", 6) == 0) return LXB_TAG_BUTTON;
        if (memcmp(text, "select", 6) == 0) return LXB_TAG_SELECT;
        if (memcmp(text, "option", 6) == 0) return LXB_TAG_OPTION;
        if (memcmp(text, "header", 6) == 0) return LXB_TAG_HEADER;
        if (memcmp(text, "footer", 6) == 0) return LXB_TAG_FOOTER;
        if (memcmp(text, "strong", 6) == 0) return LXB_TAG_STRONG;
        if (memcmp(text, "figure", 6) == 0) return LXB_TAG_FIGURE;
        if (memcmp(text, "iframe", 6) == 0) return LXB_TAG_IFRAME;
        break;
    case 7:
        if (memcmp(text, "section", 7) == 0) return LXB_TAG_SECTION;
        if (memcmp(text, "article", 7) == 0) return LXB_TAG_ARTICLE;
        if (memcmp(text, "details", 7) == 0) return LXB_TAG_DETAILS;
        if (memcmp(text, "summary", 7) == 0) return LXB_TAG_SUMMARY;
        break;
    case 8:
        if (memcmp(text, "textarea", 8) == 0) return LXB_TAG_TEXTAREA;
        if (memcmp(text, "fieldset", 8) == 0) return LXB_TAG_FIELDSET;
        break;
    default:
        break;
    }
    for (lxb_tag_id_t id = LXB_TAG__BEGIN;
         id < LXB_TAG__LAST_ENTRY && id <= UINT16_MAX; id++) {
        size_t name_length = 0;
        const char *name = (const char *) lxb_tag_name_by_id(
            id, &name_length);
        /* Preserve exact convergence with the string matcher. The parser's
           common HTML selector spelling is lowercase; unusual/custom or
           differently-cased names stay on the established text path. */
        if (name != NULL && name_length == length
            && memcmp(name, text, length) == 0) return (uint16_t) id;
    }
    return UINT16_MAX;
}

static bool style_selector_builder_emit_tag(
    StyleSelectorBuilder *builder, const char *text, size_t length)
{
    uint16_t tag_id = style_selector_builtin_tag_id(text, length);
    if (tag_id == UINT16_MAX) {
        return style_selector_builder_emit(
            builder, STYLE_SELECTOR_TAG, text, length);
    }
    if (builder == NULL) return false;
    if (builder->instructions != NULL) {
        if (builder->count >= builder->capacity) return false;
        builder->instructions[builder->count] =
            (StyleSelectorInstruction) {
                .text_offset = tag_id,
                .text_length = 0,
                .opcode = STYLE_SELECTOR_TAG_ID
            };
    }
    builder->count++;
    return true;
}

static bool style_selector_compile_simple_compound(
    StyleSelectorBuilder *builder, const char *text, size_t length)
{
    trim(&text, &length);
    if (length == 0) return false;
    size_t at = 0;
    if (text[at] == '*') {
        at++;
    } else if (name_character(text[at])) {
        size_t end = skip_selector_identifier(text, length, at);
        if (end == at || memchr(text + at, '\\', end - at) != NULL
            || !style_selector_builder_emit_tag(
                builder, text + at, end - at)) {
            return false;
        }
        at = end;
    }
    while (at < length) {
        if (text[at] == '.' || text[at] == '#') {
            char marker = text[at++];
            size_t end = skip_selector_identifier(text, length, at);
            if (end == at || memchr(text + at, '\\', end - at) != NULL
                || !style_selector_builder_emit(
                    builder,
                    marker == '.' ? STYLE_SELECTOR_CLASS
                                  : STYLE_SELECTOR_ID,
                    text + at, end - at)) {
                return false;
            }
            at = end;
        } else if (isspace((unsigned char) text[at])) {
            while (at < length
                   && isspace((unsigned char) text[at])) at++;
            if (at != length) return false;
        } else {
            return false;
        }
    }
    return true;
}

static bool style_selector_builder_emit_raw(StyleSelectorBuilder *builder,
                                            StyleSelectorOpcode opcode,
                                            uint16_t value)
{
    if (builder == NULL) return false;
    if (builder->instructions != NULL) {
        if (builder->count >= builder->capacity) return false;
        builder->instructions[builder->count] = (StyleSelectorInstruction) {
            .text_offset = value, .text_length = 0, .opcode = (uint8_t) opcode
        };
    }
    builder->count++;
    return true;
}

static bool compile_attribute_name_character(unsigned char value)
{
    /* The string matcher lowercases the decoded name; only compile names
       the lowercasing leaves unchanged. */
    return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9')
        || value == '-' || value == '_' || value >= 0x80;
}

/* Compile one bracketed attribute test starting at text[0] == '['. Returns
   the bytes consumed through the closing bracket, or 0 to leave the test
   (and the rest of the compound) to the string matcher. Only the exact
   forms whose decoding is the identity are compiled: an escape-free
   lowercase name, an optional operator, and an escape-free value with no
   case flag (the matcher knows the names that need none), so the compiled comparison equals attribute_matches(). */
static size_t style_selector_compile_attribute(StyleSelectorBuilder *builder,
                                               const char *text, size_t length)
{
    if (length < 2 || text[0] != '[') return 0;
    size_t close = 1;
    char quote = 0;
    while (close < length) {
        char value = text[close];
        if (value == '\\') return 0;
        if (quote != 0) {
            if (value == quote) quote = 0;
        } else if (value == '\'' || value == '"') {
            quote = value;
        } else if (value == ']') {
            break;
        }
        close++;
    }
    if (close >= length) return 0;
    size_t at = 1;
    while (at < close && isspace((unsigned char) text[at])) at++;
    size_t name_begin = at;
    while (at < close && name_character(text[at])) at++;
    size_t name_length = at - name_begin;
    if (name_length == 0 || name_length >= 63) return 0;
    for (size_t i = name_begin; i < at; i++) {
        if (!compile_attribute_name_character((unsigned char) text[i]))
            return 0;
    }
    while (at < close && isspace((unsigned char) text[at])) at++;
    if (at == close) {
        return style_selector_builder_emit(
                   builder, STYLE_SELECTOR_ATTRIBUTE_PRESENT,
                   text + name_begin, name_length) ? close + 1 : 0;
    }
    StyleSelectorOpcode compare;
    if (text[at] == '=') {
        compare = STYLE_SELECTOR_ATTRIBUTE_EXACT;
        at++;
    } else if (at + 1 < close && text[at + 1] == '=') {
        switch (text[at]) {
        case '~': compare = STYLE_SELECTOR_ATTRIBUTE_WORD; break;
        case '^': compare = STYLE_SELECTOR_ATTRIBUTE_PREFIX; break;
        case '$': compare = STYLE_SELECTOR_ATTRIBUTE_SUFFIX; break;
        case '*': compare = STYLE_SELECTOR_ATTRIBUTE_SUBSTRING; break;
        case '|': compare = STYLE_SELECTOR_ATTRIBUTE_DASH; break;
        default: return 0;
        }
        at += 2;
    } else {
        return 0;
    }
    while (at < close && isspace((unsigned char) text[at])) at++;
    if (at == close) return 0;
    size_t value_begin, value_end;
    if (text[at] == '\'' || text[at] == '"') {
        char delimiter = text[at++];
        value_begin = at;
        while (at < close && text[at] != delimiter) at++;
        if (at == close) return 0;
        value_end = at++;
    } else {
        value_begin = at;
        while (at < close && !isspace((unsigned char) text[at])) at++;
        value_end = at;
    }
    while (at < close && isspace((unsigned char) text[at])) at++;
    /* A trailing case flag or anything else keeps the string matcher. */
    if (at != close || value_end - value_begin > 128) return 0;
    if (!style_selector_builder_emit(
            builder, STYLE_SELECTOR_ATTRIBUTE_NAME, text + name_begin,
            name_length)
        || !style_selector_builder_emit(
            builder, compare, text + value_begin, value_end - value_begin)) {
        return 0;
    }
    return close + 1;
}

/* This standard :is() spelling is precisely a class-token prefix test:
   beginning of class or preceded by one of the five HTML space characters.
   Fold the complete union only; partial unions, flags and other spellings
   keep the established string matcher. Nothing is decoded per node. */
static bool style_selector_compile_class_token_prefix(
    StyleSelectorBuilder *builder, const char *text, size_t length)
{
    static const char head[] = ":is([class^=\"";
    static const char *const tails[] = {
        "\"],[class*=\" ", "\"],[class*=\"\\9 ", "\"],[class*=\"\\a ",
        "\"],[class*=\"\\c ", "\"],[class*=\"\\d "
    };
    size_t at = sizeof(head) - 1u;
    if (length <= at || memcmp(text, head, at) != 0) return false;
    size_t begin = at;
    while (at < length && ((text[at] >= 'a' && text[at] <= 'z')
           || (text[at] >= 'A' && text[at] <= 'Z')
           || (text[at] >= '0' && text[at] <= '9')
           || text[at] == '-' || text[at] == '_')) at++;
    size_t prefix_length = at - begin;
    if (prefix_length == 0 || prefix_length > 128u) return false;
    for (size_t i = 0; i < sizeof(tails) / sizeof(tails[0]); i++) {
        size_t tail_length = strlen(tails[i]);
        if (tail_length > length - at
            || memcmp(text + at, tails[i], tail_length) != 0) return false;
        at += tail_length;
        if (prefix_length > length - at
            || memcmp(text + at, text + begin, prefix_length) != 0) return false;
        at += prefix_length;
    }
    if (length - at != 3u || memcmp(text + at, "\"])", 3u) != 0)
        return false;
    return style_selector_builder_emit(builder, STYLE_SELECTOR_CLASS_TOKEN_PREFIX,
                                       text + begin, prefix_length);
}

/* Compile one argument-less pseudo-class starting at text[0] == ':'.
   Returns the bytes consumed, or 0 for pseudo-elements and functional
   pseudo-classes, which stay with the string matcher. Unknown and
   interactive kinds compile too: the instruction rejects them exactly as
   the string matcher does, without re-reading the selector text. */
static size_t style_selector_compile_pseudo(StyleSelectorBuilder *builder,
                                            const char *text, size_t length)
{
    if (length < 2 || text[0] != ':' || text[1] == ':') return 0;
    size_t end = 1;
    while (end < length && name_character(text[end])) end++;
    if (end == 1 || (end < length && text[end] == '(')) return 0;
    StylePseudoKind kind = style_pseudo_kind(text + 1, end - 1);
    switch (kind) {
    case STYLE_PSEUDO_NOT:
    case STYLE_PSEUDO_IS:
    case STYLE_PSEUDO_SLOT:
    case STYLE_PSEUDO_PART:
    case STYLE_PSEUDO_STATE:
    case STYLE_PSEUDO_LANG:
    case STYLE_PSEUDO_DIR:
    case STYLE_PSEUDO_HAS:
    case STYLE_PSEUDO_NTH_CHILD:
    case STYLE_PSEUDO_NTH_TYPE:
    case STYLE_PSEUDO_NTH_LAST_CHILD:
    case STYLE_PSEUDO_NTH_LAST_TYPE:
        /* Without their parenthesised argument these are rejected by the
           string matcher after it scans them; keep that path. */
        return 0;
    default:
        break;
    }
    if ((unsigned) kind > UINT16_MAX) return 0;
    return style_selector_builder_emit_raw(
               builder, STYLE_SELECTOR_PSEUDO, (uint16_t) kind) ? end : 0;
}

/* Compile the leading tag/class/id tokens of a compound and stop at the
   first attribute or pseudo-class test. *split receives the offset where
   the uncompiled suffix begins (0 when no prefix token was emitted). Only
   escape-free tokens are compiled; anything else fails so the caller keeps
   the established whole-text matcher. */
static bool style_selector_compile_compound_prefix(
    StyleSelectorBuilder *builder, const char *text, size_t length,
    size_t *split)
{
    *split = 0;
    size_t at = 0;
    bool emitted = false;
    if (text[at] == '*') {
        at++;
    } else if (name_character(text[at])) {
        size_t end = skip_selector_identifier(text, length, at);
        if (end == at || memchr(text + at, '\\', end - at) != NULL
            || !style_selector_builder_emit_tag(
                builder, text + at, end - at)) {
            return false;
        }
        at = end;
        emitted = true;
    }
    while (at < length) {
        if (text[at] == '.' || text[at] == '#') {
            char marker = text[at++];
            size_t end = skip_selector_identifier(text, length, at);
            if (end == at || memchr(text + at, '\\', end - at) != NULL
                || !style_selector_builder_emit(
                    builder,
                    marker == '.' ? STYLE_SELECTOR_CLASS
                                  : STYLE_SELECTOR_ID,
                    text + at, end - at)) {
                return false;
            }
            at = end;
            emitted = true;
        } else if (text[at] == '[') {
            size_t consumed = style_selector_compile_attribute(
                builder, text + at, length - at);
            if (consumed == 0) break;
            at += consumed;
            emitted = true;
        } else if (text[at] == ':') {
            size_t consumed = style_selector_compile_pseudo(
                builder, text + at, length - at);
            if (consumed == 0) break;
            at += consumed;
            emitted = true;
        } else if (isspace((unsigned char) text[at])) {
            /* Trailing whitespace inside a trimmed compound cannot occur;
               interior whitespace is not a compound. */
            return false;
        } else {
            return false;
        }
    }
    if (!emitted) return false;
    *split = at;
    return true;
}

static bool style_selector_compile_compound(StyleSelectorBuilder *builder,
                                            const char *text, size_t length)
{
    trim(&text, &length);
    if (builder == NULL || length == 0) return false;
    if (style_selector_compile_class_token_prefix(builder, text, length))
        return true;
    size_t checkpoint = builder->count;
    if (style_selector_compile_simple_compound(builder, text, length)) {
        return true;
    }
    /* Keep complex standards-valid compounds in the compact combinator
       program too. The established string matcher remains their single
       semantic implementation; this opcode only avoids reparsing the full
       selector and its combinator prefixes on every candidate node. */
    builder->count = checkpoint;
    if (!builder->complex_compounds) return false;
    /* Most complex compounds are a simple tag/class/id prefix followed by
       attribute or pseudo-class tests (a[href], li.item:first-child). Emit
       the prefix as ordinary tag/class/id instructions so the per-node
       string matcher only re-scans the suffix it must interpret. The
       suffix begins at the first '[' or ':' and is matched by the same
       string matcher against the same prepared subject, so the result is
       unchanged; escaped or unusual prefixes keep the whole-text opcode. */
    size_t split = 0;
    if (style_selector_compile_compound_prefix(builder, text, length, &split)
        && split != 0
        && (split == length
            || style_selector_builder_emit(
                   builder, STYLE_SELECTOR_COMPOUND, text + split,
                   length - split))) {
        return true;
    }
    builder->count = checkpoint;
    return style_selector_builder_emit(
        builder, STYLE_SELECTOR_COMPOUND, text, length);
}

static size_t style_selector_compile(const StyleRule *rule,
                                     StyleSelectorInstruction *instructions,
                                     size_t capacity,
                                     bool complex_compounds)
{
    if (rule == NULL || rule->selector == NULL
        || rule->selector_length == 0
        || style_selector_has_direct_never_match_pseudo(
               rule->selector, rule->selector_length)) return 0;
    StyleSelectorBuilder builder = {
        .selector = rule->selector,
        .instructions = instructions,
        .capacity = capacity,
        .complex_compounds = complex_compounds
    };
    const char *text = rule->selector;
    size_t length = rule->selector_length;
    trim(&text, &length);
    while (length != 0) {
        size_t split = length;
        char combinator = 0;
        (void) style_selector_last_combinator(
            text, length, &split, &combinator);
        const char *compound = combinator == 0
            ? text : text + split + 1;
        size_t compound_length = combinator == 0
            ? length : length - split - 1;
        if (!style_selector_compile_compound(
                &builder, compound, compound_length)) return 0;
        if (combinator == 0) {
            if (!style_selector_builder_emit(
                    &builder, STYLE_SELECTOR_END, NULL, 0)) return 0;
            return builder.count;
        }
        if (++builder.combinators > STYLE_SELECTOR_PROGRAM_DEPTH_LIMIT) {
            return 0;
        }
        StyleSelectorOpcode opcode = combinator == '>'
            ? STYLE_SELECTOR_PARENT
            : (combinator == '+' ? STYLE_SELECTOR_ADJACENT
               : (combinator == '~' ? STYLE_SELECTOR_GENERAL_SIBLING
                                    : STYLE_SELECTOR_ANCESTOR));
        if (!style_selector_builder_emit(&builder, opcode, NULL, 0)) return 0;
        length = split;
        while (length != 0
               && isspace((unsigned char) text[length - 1])) length--;
    }
    return 0;
}

static void stylesheet_release_fragment_seeds(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return;
    budget_free(sheet->budget, sheet->selector_fragment_program);
    budget_free(sheet->budget, sheet->selector_fragment_offsets);
    budget_free(sheet->budget, sheet->selector_fragment_counts);
    sheet->selector_fragment_program = NULL;
    sheet->selector_fragment_offsets = NULL;
    sheet->selector_fragment_counts = NULL;
    sheet->selector_fragment_instruction_count = 0;
    sheet->selector_fragment_offset_count = 0;
}

void stylesheet_drop_selector_fragment_seeds(Stylesheet *sheet)
{
    stylesheet_release_fragment_seeds(sheet);
}

static bool style_fragment_size_add(size_t *total, size_t added)
{
    if (total == NULL || added > SIZE_MAX - *total) return false;
    *total += added;
    return *total <= STYLE_COMPILED_FRAGMENT_MAX_BYTES;
}

bool stylesheet_compiled_fragment_build(
    Stylesheet *sheet, size_t rule_begin, size_t rule_end,
    unsigned char **data, size_t *length)
{
    if (data != NULL) *data = NULL;
    if (length != NULL) *length = 0;
    if (sheet == NULL || sheet->budget == NULL || data == NULL
        || length == NULL || rule_begin >= rule_end
        || rule_end > sheet->count
        || rule_end - rule_begin > UINT32_MAX) return false;
    size_t rule_count = rule_end - rule_begin;
    bool complex_compounds = style_selector_complex_compounds_enabled();
    size_t selector_bytes = 0;
    size_t instruction_count = 0;
    for (size_t i = rule_begin; i < rule_end; i++) {
        /* A page bundle compiles ~1,300 selectors twice here (90 ms on the
           PSP). The fragment is an optional cache artifact: yield, and give
           it up when the work is cancelled. */
        if (((i - rule_begin) & 63u) == 63u
            && !tilefinch_platform_cooperate("stylesheet-fragment", i))
            return false;
        const StyleRule *rule = &sheet->rules[i];
        size_t count = style_selector_compile(
            rule, NULL, 0, complex_compounds);
        if (rule->selector == NULL
            || count > UINT16_MAX
            || selector_bytes > UINT32_MAX - rule->selector_length
            || instruction_count > UINT32_MAX - count) {
#ifndef TILEFINCH_NO_TRACE
            if (getenv("TILEFINCH_TRACE_STYLESHEETS") != NULL) {
                fprintf(stderr,
                        "style-fragment-skip invalid-rule=%zu selector=%p "
                        "length=%u instructions=%zu\n",
                        i - rule_begin, (const void *) rule->selector,
                        (unsigned) rule->selector_length, count);
            }
#endif
            return false;
        }
        selector_bytes += rule->selector_length;
        instruction_count += count;
    }
    if (instruction_count == 0) return false;
    if (selector_bytes > SIZE_MAX - 3u) return false;
    size_t selector_storage_bytes = (selector_bytes + 3u) & ~(size_t) 3u;
    if (selector_storage_bytes < selector_bytes) return false;
    size_t total = sizeof(StyleCompiledFragmentHeader);
    if (rule_count > SIZE_MAX / sizeof(StyleCompiledFragmentEntry)
        || !style_fragment_size_add(
               &total, rule_count * sizeof(StyleCompiledFragmentEntry))
        || !style_fragment_size_add(&total, selector_storage_bytes)
        || instruction_count
               > SIZE_MAX / sizeof(StyleSelectorInstruction)
        || !style_fragment_size_add(
               &total,
               instruction_count * sizeof(StyleSelectorInstruction))) {
#ifndef TILEFINCH_NO_TRACE
        if (getenv("TILEFINCH_TRACE_STYLESHEETS") != NULL) {
            fprintf(stderr,
                    "style-fragment-skip rules=%zu selectors=%zu "
                    "instructions=%zu limit=%u\n",
                    rule_count, selector_storage_bytes,
                    instruction_count,
                    (unsigned) STYLE_COMPILED_FRAGMENT_MAX_BYTES);
        }
#endif
        return false;
    }
    /* The fragment outlives this page-owned stylesheet when the session
       cache adopts it, so keep its ledger charge with session state rather
       than making retained cache bytes look like live style memory. */
    unsigned char *blob = budget_malloc_category(
        sheet->budget, BUDGET_CATEGORY_SESSION, total);
    if (blob == NULL) return false;
    StyleCompiledFragmentHeader header = {
        .magic = STYLE_COMPILED_FRAGMENT_MAGIC,
        .version = STYLE_COMPILED_FRAGMENT_VERSION,
        .reserved = complex_compounds ? 1u : 0u,
        .viewport_width = (uint32_t) sheet->viewport_width,
        .viewport_height = (uint32_t) sheet->viewport_height,
        .rule_count = (uint32_t) rule_count,
        .instruction_count = (uint32_t) instruction_count,
        .selector_bytes = (uint32_t) selector_storage_bytes
    };
    memcpy(blob, &header, sizeof(header));
    StyleCompiledFragmentEntry *entries =
        (StyleCompiledFragmentEntry *) (blob + sizeof(header));
    unsigned char *selectors = blob + sizeof(header)
        + rule_count * sizeof(*entries);
    if (selector_storage_bytes > selector_bytes) {
        memset(selectors + selector_bytes, 0,
               selector_storage_bytes - selector_bytes);
    }
    StyleSelectorInstruction *instructions =
        (StyleSelectorInstruction *) (selectors + selector_storage_bytes);
    size_t selector_at = 0;
    size_t instruction_at = 0;
    for (size_t i = 0; i < rule_count; i++) {
        if ((i & 63u) == 63u
            && !tilefinch_platform_cooperate("stylesheet-fragment", i)) {
            budget_free(sheet->budget, blob);
            return false;
        }
        const StyleRule *rule = &sheet->rules[rule_begin + i];
        size_t count = style_selector_compile(
            rule, NULL, 0, complex_compounds);
        entries[i] = (StyleCompiledFragmentEntry) {
            .selector_offset = (uint32_t) selector_at,
            .instruction_offset = (uint32_t) instruction_at,
            .selector_length = rule->selector_length,
            .instruction_count = (uint16_t) count,
            .important = rule->important ? 1u : 0u
        };
        if (rule->selector_length != 0) {
            memcpy(selectors + selector_at, rule->selector,
                   rule->selector_length);
        }
        if (count != 0) {
            size_t emitted = style_selector_compile(
                rule, instructions + instruction_at,
                instruction_count - instruction_at, complex_compounds);
            if (emitted != count) {
                budget_free(sheet->budget, blob);
                return false;
            }
        }
        selector_at += rule->selector_length;
        instruction_at += count;
    }
    *data = blob;
    *length = total;
    return true;
}

size_t stylesheet_compiled_fragment_apply(
    Stylesheet *sheet, size_t rule_begin, size_t rule_end,
    const unsigned char *data, size_t length)
{
    if (sheet == NULL || sheet->budget == NULL || data == NULL
        || length < sizeof(StyleCompiledFragmentHeader)
        || rule_begin >= rule_end || rule_end > sheet->count) return 0;
    StyleCompiledFragmentHeader header;
    memcpy(&header, data, sizeof(header));
    if (header.magic != STYLE_COMPILED_FRAGMENT_MAGIC
        || header.version != STYLE_COMPILED_FRAGMENT_VERSION
        || header.reserved
               != (style_selector_complex_compounds_enabled() ? 1u : 0u)
        || header.viewport_width != (uint32_t) sheet->viewport_width
        || header.viewport_height != (uint32_t) sheet->viewport_height
        || header.rule_count != rule_end - rule_begin) return 0;
    if ((size_t) header.rule_count
            > SIZE_MAX / sizeof(StyleCompiledFragmentEntry)
        || (size_t) header.instruction_count
            > SIZE_MAX / sizeof(StyleSelectorInstruction)) return 0;
    size_t entry_bytes = (size_t) header.rule_count
        * sizeof(StyleCompiledFragmentEntry);
    size_t instruction_bytes = (size_t) header.instruction_count
        * sizeof(StyleSelectorInstruction);
    size_t expected = sizeof(header);
    if (entry_bytes > SIZE_MAX - expected) return 0;
    expected += entry_bytes;
    if (header.selector_bytes > SIZE_MAX - expected) return 0;
    expected += header.selector_bytes;
    if (instruction_bytes > SIZE_MAX - expected) return 0;
    expected += instruction_bytes;
    if (expected != length || expected > STYLE_COMPILED_FRAGMENT_MAX_BYTES) {
        return 0;
    }
    const StyleCompiledFragmentEntry *entries =
        (const StyleCompiledFragmentEntry *) (data + sizeof(header));
    const unsigned char *selectors = data + sizeof(header) + entry_bytes;
    const StyleSelectorInstruction *instructions =
        (const StyleSelectorInstruction *)
            (selectors + header.selector_bytes);
    size_t seeded = 0;
    for (size_t i = 0; i < header.rule_count; i++) {
        StyleCompiledFragmentEntry entry;
        memcpy(&entry, &entries[i], sizeof(entry));
        const StyleRule *rule = &sheet->rules[rule_begin + i];
        if (entry.selector_offset > header.selector_bytes
            || entry.selector_length
                   > header.selector_bytes - entry.selector_offset
            || entry.instruction_offset > header.instruction_count
            || entry.instruction_count
                   > header.instruction_count - entry.instruction_offset
            || entry.selector_length != rule->selector_length
            || entry.important != (rule->important ? 1u : 0u)
            || (rule->selector_length != 0
                && memcmp(selectors + entry.selector_offset, rule->selector,
                          rule->selector_length) != 0)) return 0;
        if (entry.instruction_count != 0) seeded++;
    }
    size_t offset_count = (size_t) sheet->next_order;
    if (seeded == 0 || offset_count > SIZE_MAX / 2u) return 0;
    offset_count *= 2u;
    if (offset_count == 0 || offset_count > UINT16_MAX
        || header.instruction_count > UINT16_MAX
        || sheet->selector_fragment_instruction_count
               > UINT16_MAX - header.instruction_count) return 0;
    uint16_t *offsets = budget_malloc(
        sheet->budget, offset_count * sizeof(*offsets));
    uint16_t *counts = budget_malloc(
        sheet->budget, offset_count * sizeof(*counts));
    size_t combined_instructions =
        sheet->selector_fragment_instruction_count
        + header.instruction_count;
    StyleSelectorInstruction *program = budget_malloc(
        sheet->budget, combined_instructions * sizeof(*program));
    if (offsets == NULL || counts == NULL || program == NULL) {
        budget_free(sheet->budget, offsets);
        budget_free(sheet->budget, counts);
        budget_free(sheet->budget, program);
        return 0;
    }
    for (size_t i = 0; i < offset_count; i++) {
        offsets[i] = UINT16_MAX;
        counts[i] = 0;
    }
    size_t old_offset_count = sheet->selector_fragment_offset_count;
    if (old_offset_count > offset_count) old_offset_count = offset_count;
    if (old_offset_count != 0) {
        memcpy(offsets, sheet->selector_fragment_offsets,
               old_offset_count * sizeof(*offsets));
        memcpy(counts, sheet->selector_fragment_counts,
               old_offset_count * sizeof(*counts));
    }
    size_t prior_instructions = sheet->selector_fragment_instruction_count;
    if (prior_instructions != 0) {
        memcpy(program, sheet->selector_fragment_program,
               prior_instructions * sizeof(*program));
    }
    if (header.instruction_count != 0) {
        memcpy(program + prior_instructions, instructions,
               header.instruction_count * sizeof(*program));
    }
    for (size_t i = 0; i < header.rule_count; i++) {
        StyleCompiledFragmentEntry entry;
        memcpy(&entry, &entries[i], sizeof(entry));
        if (entry.instruction_count == 0) continue;
        const StyleRule *rule = &sheet->rules[rule_begin + i];
        size_t key = (size_t) rule->order * 2u
            + (rule->important ? 1u : 0u);
        if (key >= offset_count
            || prior_instructions + entry.instruction_offset > UINT16_MAX) {
            budget_free(sheet->budget, offsets);
            budget_free(sheet->budget, counts);
            budget_free(sheet->budget, program);
            return 0;
        }
        offsets[key] = (uint16_t) (
            prior_instructions + entry.instruction_offset);
        counts[key] = entry.instruction_count;
    }
    budget_free(sheet->budget, sheet->selector_fragment_offsets);
    budget_free(sheet->budget, sheet->selector_fragment_counts);
    budget_free(sheet->budget, sheet->selector_fragment_program);
    sheet->selector_fragment_offsets = offsets;
    sheet->selector_fragment_counts = counts;
    sheet->selector_fragment_program = program;
    sheet->selector_fragment_offset_count = offset_count;
    sheet->selector_fragment_instruction_count = combined_instructions;
    return seeded;
}

/* Programs use offsets into their own rule's selector, so byte-identical
   selectors can share instructions without sharing cascade or scope state.
   This optional construction table is bounded and released before return. */
static size_t style_selector_intern_slot(const Stylesheet *sheet,
    uint16_t *table, size_t capacity_mask, size_t index, size_t *previous)
{
    const StyleRule *rule = &sheet->rules[index];
    *previous = SIZE_MAX;
    if (rule->selector == NULL || rule->selector_length == 0) return 0;
    uint32_t hash = style_fnv1a(STYLE_FNV1A_SEED, rule->selector,
                                rule->selector_length, false);
    size_t home = hash & capacity_mask;
    for (size_t probe = 0; probe < STYLE_SELECTOR_INTERN_PROBES; probe++) {
        size_t at = (home + probe) & capacity_mask;
        if (table[at] == 0) return at;
        size_t known = (size_t) table[at] - 1u;
        const StyleRule *candidate = &sheet->rules[known];
        if (candidate->selector_length == rule->selector_length
            && memcmp(candidate->selector, rule->selector,
                       rule->selector_length) == 0) {
            *previous = known;
            return at;
        }
    }
    return home;
}

void stylesheet_prepare_selector_program(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL
        || sheet->selector_program_ready
        || sheet->selector_program_attempted) return;
    sheet->selector_program_attempted = true;
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_DISABLE_COMPILED_SELECTORS") != NULL
        || sheet->count == 0 || sheet->count > UINT16_MAX) {
        stylesheet_release_fragment_seeds(sheet);
        return;
    }
#else
    if (sheet->count == 0 || sheet->count > UINT16_MAX) {
        stylesheet_release_fragment_seeds(sheet);
        return;
    }
#endif
    size_t offset_bytes = sheet->count * sizeof(uint16_t);
    if (offset_bytes >= STYLE_SELECTOR_PROGRAM_BUDGET) {
        stylesheet_release_fragment_seeds(sheet);
        return;
    }
    size_t instruction_limit =
        (STYLE_SELECTOR_PROGRAM_BUDGET - offset_bytes)
        / sizeof(StyleSelectorInstruction);
    if (instruction_limit >= UINT16_MAX) instruction_limit = UINT16_MAX - 1u;
    bool complex_compounds = style_selector_complex_compounds_enabled();
    uint16_t *offsets = budget_malloc(sheet->budget, offset_bytes);
    if (offsets == NULL) {
        stylesheet_release_fragment_seeds(sheet);
        return;
    }
    size_t intern_capacity = STYLE_SELECTOR_INTERN_CAPACITY;
    if (sheet->count > 10000u) intern_capacity = 32768u;
    else if (sheet->count > 5000u) intern_capacity = 16384u;
    if (intern_capacity > STYLE_SELECTOR_INTERN_CAPACITY
        && budget_pressure_required(sheet->budget,
            intern_capacity * sizeof(uint16_t), 512u * 1024u)) {
        intern_capacity = STYLE_SELECTOR_INTERN_CAPACITY;
    }
    uint16_t *intern = sheet->count >= 256u
        && !budget_pressure_required(sheet->budget,
            intern_capacity * sizeof(uint16_t), 512u * 1024u)
        ? budget_calloc(sheet->budget, intern_capacity,
                         sizeof(uint16_t)) : NULL;
    size_t intern_mask = intern_capacity - 1u;
    size_t capacity = sheet->count <= instruction_limit / 2u
        ? sheet->count * 2u : instruction_limit;
    if (capacity < 256u) capacity = 256u;
    if (capacity > instruction_limit) capacity = instruction_limit;
    StyleSelectorInstruction *program = NULL;
    while (capacity >= 64u) {
        program = budget_malloc(sheet->budget, capacity * sizeof(*program));
        if (program != NULL) break;
        capacity /= 2u;
    }
    if (program == NULL) {
        budget_free(sheet->budget, intern);
        budget_free(sheet->budget, offsets);
        stylesheet_release_fragment_seeds(sheet);
        return;
    }
    size_t at = 0;
    size_t compiled = 0;
    StyleSelectorInstruction scratch[128];
    for (size_t i = 0; i < sheet->count; i++) {
        size_t previous = SIZE_MAX;
        size_t slot = intern == NULL ? 0
            : style_selector_intern_slot(sheet, intern, intern_mask, i, &previous);
        if (previous != SIZE_MAX) {
            offsets[i] = offsets[previous];
            if (offsets[i] != UINT16_MAX) compiled++;
            continue;
        }
        const StyleRule *rule = &sheet->rules[i];
        size_t key = (size_t) rule->order * 2u
            + (rule->important ? 1u : 0u);
        size_t emitted = 0;
        const StyleSelectorInstruction *src = NULL;
        bool seeded = key < sheet->selector_fragment_offset_count
            && sheet->selector_fragment_offsets != NULL
            && sheet->selector_fragment_counts != NULL
            && sheet->selector_fragment_offsets[key] != UINT16_MAX
            && sheet->selector_fragment_counts[key] != 0
            && sheet->selector_fragment_offsets[key]
                   <= sheet->selector_fragment_instruction_count
            && sheet->selector_fragment_counts[key]
                   <= sheet->selector_fragment_instruction_count
                      - sheet->selector_fragment_offsets[key];
        if (seeded) {
            emitted = sheet->selector_fragment_counts[key];
            src = sheet->selector_fragment_program
                + sheet->selector_fragment_offsets[key];
        } else {
            emitted = style_selector_compile(
                rule, scratch, sizeof(scratch) / sizeof(scratch[0]),
                complex_compounds);
            if (emitted != 0) {
                src = scratch;
            } else {
                size_t needed = style_selector_compile(
                    rule, NULL, 0, complex_compounds);
                if (needed > sizeof(scratch) / sizeof(scratch[0]))
                    emitted = needed;
            }
        }
        if (emitted == 0 || emitted > instruction_limit - at
            || at >= UINT16_MAX) {
            offsets[i] = UINT16_MAX;
            continue;
        }
        if (at + emitted > capacity) {
            size_t grown = capacity;
            while (grown < at + emitted && grown < instruction_limit) {
                grown = grown <= instruction_limit / 2u
                    ? grown * 2u : instruction_limit;
            }
            if (grown < at + emitted) grown = at + emitted;
            StyleSelectorInstruction *resized = budget_realloc(
                sheet->budget, program, grown * sizeof(*program));
            if (resized == NULL) {
                offsets[i] = UINT16_MAX;
                continue;
            }
            program = resized;
            capacity = grown;
        }
        if (src != NULL) {
            memcpy(program + at, src, emitted * sizeof(*program));
        } else {
            size_t written = style_selector_compile(
                rule, program + at, capacity - at, complex_compounds);
            if (written != emitted) {
                offsets[i] = UINT16_MAX;
                continue;
            }
        }
        offsets[i] = (uint16_t) at;
        if (intern != NULL) intern[slot] = (uint16_t) (i + 1u);
        at += emitted;
        compiled++;
    }
    if (at == 0) {
        budget_free(sheet->budget, program);
        budget_free(sheet->budget, intern);
        budget_free(sheet->budget, offsets);
        stylesheet_release_fragment_seeds(sheet);
        return;
    }
    if (at < capacity) {
        StyleSelectorInstruction *shrunk = budget_realloc(
            sheet->budget, program, at * sizeof(*program));
        if (shrunk != NULL) {
            program = shrunk;
            capacity = at;
        }
    }
    sheet->selector_program = program;
    sheet->selector_program_offsets = offsets;
    sheet->selector_program_instruction_count = at;
    sheet->selector_program_rule_count = compiled;
    sheet->selector_program_bytes = offset_bytes
        + capacity * sizeof(*program);
    sheet->selector_program_ready = compiled != 0;
    budget_free(sheet->budget, intern);
    stylesheet_release_fragment_seeds(sheet);
}

bool stylesheet_extend_selector_program(
    Stylesheet *sheet, const uint16_t *prefix_offsets,
    size_t prefix_offset_count, size_t *reused_rules,
    size_t *compiled_rules)
{
    if (reused_rules != NULL) *reused_rules = 0;
    if (compiled_rules != NULL) *compiled_rules = 0;
    if (sheet == NULL || sheet->budget == NULL
        || prefix_offsets == NULL || prefix_offset_count == 0
        || sheet->selector_program == NULL
        || sheet->selector_program_offsets == NULL
        || sheet->count == 0 || sheet->count > UINT16_MAX) return false;
    size_t offset_bytes = sheet->count * sizeof(uint16_t);
    if (offset_bytes >= STYLE_SELECTOR_PROGRAM_BUDGET) return false;
    size_t instruction_limit =
        (STYLE_SELECTOR_PROGRAM_BUDGET - offset_bytes)
        / sizeof(StyleSelectorInstruction);
    if (instruction_limit >= UINT16_MAX) instruction_limit = UINT16_MAX - 1u;
    if (sheet->selector_program_instruction_count > instruction_limit) {
        return false;
    }
    bool complex_compounds = style_selector_complex_compounds_enabled();
    uint16_t *offsets = budget_malloc(sheet->budget, offset_bytes);
    if (offsets == NULL) return false;
    size_t wanted = 0;
    size_t reused = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        size_t key = (size_t) rule->order * 2u
            + (rule->important ? 1u : 0u);
        if (key < prefix_offset_count) {
            offsets[i] = prefix_offsets[key];
            if (offsets[i] != UINT16_MAX) reused++;
            continue;
        }
        size_t count = style_selector_compile(
            rule, NULL, 0, complex_compounds);
        if (count != 0
            && count <= instruction_limit
                         - sheet->selector_program_instruction_count
                         - wanted) {
            offsets[i] = (uint16_t) count;
            wanted += count;
        } else {
            offsets[i] = UINT16_MAX;
        }
    }
    size_t original_instruction_count =
        sheet->selector_program_instruction_count;
    if (wanted != 0) {
        StyleSelectorInstruction *program = budget_realloc(
            sheet->budget, sheet->selector_program,
            (original_instruction_count + wanted) * sizeof(*program));
        if (program == NULL) {
            budget_free(sheet->budget, offsets);
            return false;
        }
        sheet->selector_program = program;
    }
    size_t at = original_instruction_count;
    size_t compiled = 0;
    for (size_t i = 0; i < sheet->count; i++) {
        const StyleRule *rule = &sheet->rules[i];
        size_t key = (size_t) rule->order * 2u
            + (rule->important ? 1u : 0u);
        if (key < prefix_offset_count) continue;
        size_t count = offsets[i];
        if (count == UINT16_MAX || count > wanted - (at - original_instruction_count)) {
            continue;
        }
        size_t emitted = style_selector_compile(
            rule, sheet->selector_program + at,
            original_instruction_count + wanted - at,
            complex_compounds);
        if (emitted != count || at >= UINT16_MAX) {
            offsets[i] = UINT16_MAX;
            continue;
        }
        offsets[i] = (uint16_t) at;
        at += emitted;
        compiled++;
    }
    budget_free(sheet->budget, sheet->selector_program_offsets);
    sheet->selector_program_offsets = offsets;
    sheet->selector_program_instruction_count = at;
    sheet->selector_program_rule_count = reused + compiled;
    sheet->selector_program_bytes = offset_bytes
        + (original_instruction_count + wanted)
              * sizeof(*sheet->selector_program);
    sheet->selector_program_ready = reused + compiled != 0;
    sheet->selector_program_attempted = true;
    if (reused_rules != NULL) *reused_rules = reused;
    if (compiled_rules != NULL) *compiled_rules = compiled;
    return sheet->selector_program_ready;
}
