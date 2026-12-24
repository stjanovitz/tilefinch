/* CSS declaration-block scanning and the per-property parser that
   writes parsed values into a ComputedStyle + presence mask.
   Split out of style.c. */

#include "style_budget_category.h"
#include "style_internal.h"
#include "clip_shape.h"
#include "tilefinch_compiler.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Legacy clip:rect() remains common in accessible visually-hidden content.
   The renderer already has bounded overflow clips; detect the important
   zero-area case here so an absolutely positioned box cannot leak pixels
   through minimum layout dimensions. */
static bool parse_empty_clip_rect(const Stylesheet *sheet,
                                  const char *value, size_t value_length,
                                  bool *empty)
{
    if (empty == NULL) return false;
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(sheet, value, value_length, resolved,
                       sizeof(resolved), 0)) return false;
    char *at = resolved;
    while (isspace((unsigned char) *at)) at++;
    if (strcmp(at, "auto") == 0) {
        *empty = false;
        return true;
    }
    if (strncasecmp(at, "rect(", 5) != 0) return false;
    at += 5;
    double coordinates[4] = {0};
    bool automatic[4] = {false};
    for (size_t i = 0; i < 4; i++) {
        while (isspace((unsigned char) *at)) at++;
        if (strncasecmp(at, "auto", 4) == 0
            && !name_character(at[4])) {
            automatic[i] = true;
            at += 4;
        } else {
            char *end = NULL;
            coordinates[i] = strtod(at, &end);
            if (end == at) return false;
            at = end;
            if (strncasecmp(at, "px", 2) == 0) at += 2;
            else if (coordinates[i] != 0.0
                     && (isalpha((unsigned char) *at) || *at == '%')) {
                return false;
            }
        }
        while (isspace((unsigned char) *at)) at++;
        if (i < 3 && *at == ',') at++;
    }
    while (isspace((unsigned char) *at)) at++;
    if (*at++ != ')') return false;
    while (isspace((unsigned char) *at)) at++;
    if (*at != '\0') return false;
    *empty = (!automatic[1] && !automatic[3]
              && coordinates[1] <= coordinates[3])
        || (!automatic[0] && !automatic[2]
            && coordinates[2] <= coordinates[0]);
    return true;
}

/* The quick test for style_separate_signed_numbers, which decides. */
bool style_value_has_joined_sign(const char *text, size_t length)
{
    for (size_t at = 1; at + 1 < length; at++) {
        if (text[at] != '-' && text[at] != '+') continue;
        unsigned char before = (unsigned char) text[at - 1];
        unsigned char after = (unsigned char) text[at + 1];
        if ((isdigit(before) || before == '%' || before == ')')
            && (isdigit(after) || after == '.')) return true;
    }
    return false;
}

/* A sign that starts a number right after a plain number, a percentage or a
   closing parenthesis, as minified values write it: `0-3px` is `0 -3px`.
   After a unit it is not one (`1px-3px` is a single, unknown dimension).
   Copies `text` with a space before each such sign; returns the length, or
   0 when there is none or the copy does not fit. */
size_t style_separate_signed_numbers(const char *text, size_t length,
                                     char *output, size_t capacity)
{
    size_t written = 0, separated = 0;
    bool plain = false;
    for (size_t at = 0; at < length;) {
        size_t start = at;
        bool number = plain;
        plain = false;
        char c = text[at];
        size_t digits = at + (c == '-' || c == '+');
        if (c == '\'' || c == '"') {
            for (at++; at < length && text[at] != c; at++)
                if (text[at] == '\\') at++;
            at++;
        } else if (digits < length
                   && (isdigit((unsigned char) text[digits])
                       || (text[digits] == '.' && digits + 1 < length
                           && isdigit((unsigned char) text[digits + 1])))) {
            if (number && digits != at) {
                if (written + 1 >= capacity) return 0;
                output[written++] = ' ';
                separated++;
            }
            at = digits;
            while (at < length && isdigit((unsigned char) text[at])) at++;
            if (at + 1 < length && text[at] == '.'
                && isdigit((unsigned char) text[at + 1]))
                for (at++; at < length
                         && isdigit((unsigned char) text[at]);) at++;
            size_t power = at + 1;
            if (power < length && (text[power] == '-' || text[power] == '+'))
                power++;
            if (power < length && (text[at] | 0x20) == 'e'
                && isdigit((unsigned char) text[power]))
                for (at = power; at < length
                         && isdigit((unsigned char) text[at]);) at++;
            plain = true;
            if (at < length && text[at] == '%') at++;
            else if (at < length
                     && (name_character(text[at]) || text[at] == '\\')
                     && (text[at] != '-' || (at + 1 < length
                         && !isdigit((unsigned char) text[at + 1])
                         && text[at + 1] != '.')))
                plain = false;
        }
        if (at == start || (!plain && at > start && c != '\'' && c != '"')) {
            /* A name, or a number's unit. */
            size_t name = at;
            while (at < length && (name_character(text[at])
                                   || text[at] == '\\'))
                at += text[at] == '\\' ? 2u : 1u;
            if (at == name + 3 && at < length && text[at] == '('
                && span_case_equal(text + name, 3, "url"))
                while (at < length && text[at] != ')') at++;
            if (at == start) plain = text[at++] == ')';
        }
        if (at > length) at = length;
        if (written + (at - start) >= capacity) return 0;
        memcpy(output + written, text + start, at - start);
        written += at - start;
    }
    if (separated == 0) return 0;
    output[written] = '\0';
    return written;
}

size_t declaration_value_length(const char *value, size_t length)
{
    if (value == NULL) return length;
    size_t end = length;
    while (end != 0 && isspace((unsigned char) value[end - 1])) end--;
    static const char keyword[] = "important";
    if (end < sizeof(keyword) - 1) return length;
    size_t keyword_at = end - (sizeof(keyword) - 1);
    for (size_t i = 0; i < sizeof(keyword) - 1; i++) {
        if (tolower((unsigned char) value[keyword_at + i]) != keyword[i]) {
            return length;
        }
    }
    size_t at = keyword_at;
    while (at != 0) {
        while (at != 0 && isspace((unsigned char) value[at - 1])) at--;
        if (at >= 2 && value[at - 2] == '*' && value[at - 1] == '/') {
            size_t comment_end = at;
            at -= 2;
            while (at >= 2
                   && !(value[at - 2] == '/' && value[at - 1] == '*')) {
                at--;
            }
            if (at < 2) return length;
            at -= 2;
            if (at == comment_end) return length;
            continue;
        }
        break;
    }
    if (at == 0 || value[at - 1] != '!') return length;
    size_t result = at - 1;
    while (result != 0
           && isspace((unsigned char) value[result - 1])) result--;
    return result;
}

bool declaration_is_important(const char *value, size_t length)
{
    return declaration_value_length(value, length) != length;
}

size_t skip_css_space_and_comments(const char *text, size_t length,
                                          size_t at)
{
    while (at < length) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        if (at + 1 >= length || text[at] != '/' || text[at + 1] != '*') {
            break;
        }
        at += 2;
        while (at + 1 < length
               && !(text[at] == '*' && text[at + 1] == '/')) at++;
        at += at + 1 < length ? 2 : 0;
    }
    return at;
}

size_t find_declaration_end(const char *text, size_t length,
                                   size_t at)
{
    static const uint8_t special[256] = {
        ['\''] = 1, ['"'] = 1, ['/'] = 2, ['('] = 3,
        [')'] = 4, ['{'] = 5, ['}'] = 5, [';'] = 5
    };
    int parentheses = 0;
    size_t end = at;
    while (end < length) {
        uint8_t cls = 0;
        while (end < length
               && (cls = special[(unsigned char) text[end]]) == 0) {
            end++;
        }
        if (end >= length) return length;
        char c = text[end];
        if (cls == 5u) {
            if (parentheses == 0) return end;
            end++;
            continue;
        }
        if (cls == 3u) {
            parentheses++;
            end++;
            continue;
        }
        if (cls == 4u) {
            if (parentheses > 0) parentheses--;
            end++;
            continue;
        }
        if (cls == 1u) {
            char quote = c;
            end++;
            while (end < length) {
                char q = text[end];
                if (q == '\\' && end + 1 < length) {
                    end += 2;
                    continue;
                }
                end++;
                if (q == quote) break;
            }
            continue;
        }
        /* cls == 2u: '/' */
        if (end + 1 < length && text[end + 1] == '*') {
            end += 2;
            while (end + 1 < length
                   && !(text[end] == '*' && text[end + 1] == '/')) {
                end++;
            }
            if (end + 1 < length) end += 2;
            else return length;
            continue;
        }
        end++;
    }
    return length;
}

/* Property dispatch.  Each CSS property (or property alias) maps to one
   handler via a table sorted by (name length, name); the former ~1,450-line
   if/else chain dispatched the same bodies through a strcmp cascade.
   Handlers return false only to abort the whole parse (allocation failure),
   matching the old chain's return semantics. */
typedef struct {
    Stylesheet *sheet;
    const char *name;
    size_t name_length;
    const char *value;
    size_t value_length;
    ComputedStyle *style;
    uint64_t *mask;
    uint64_t *mask_high;
    uint64_t *inherit_mask;
    bool important;
} StylePropertyParse;

typedef bool (*StylePropertyHandler)(const StylePropertyParse *parse);

typedef struct {
    const char *name;
    uint8_t name_length;
    StylePropertyHandler handler;
} StylePropertyEntry;

/* Property families remain in one translation unit so the parser's helpers
   and dispatch table stay private while each CSS responsibility is local. */
#include "style_properties/visual_basics.inc"
#include "style_properties/typography.inc"

/* Keep the bool result on the PSP: otherwise GCC can specialize it away
   and make each edge wrapper pay for a call and a separate return. */
#ifdef PSP
#define STYLE_EDGE_BODY TILEFINCH_HOT_BOUNDARY
#else
#define STYLE_EDGE_BODY TILEFINCH_OUT_OF_LINE
#endif
#define STYLE_EDGE_HANDLER(name, apply, selection)                 \
    static bool style_property_##name(const StylePropertyParse *p) \
    { return style_property_##apply(p, selection); }

#include "style_properties/box_model.inc"
#include "style_properties/layout.inc"
#include "style_properties/positioning_visual.inc"

#undef STYLE_EDGE_HANDLER
#undef STYLE_EDGE_BODY

#include "style_properties/dispatch.inc"
