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

/* Whether a value of the property may hold a name the author chose, whose
   case counts, or a function usually written with a capital, which its
   parser reads in any case. */
bool style_property_keeps_case(const char *name, size_t length)
{
    const char *start, *other = NULL;
    switch (length == 0 ? 0 : name[0] | 0x20) {
    case '-': return true;
    case 'c': start = "content"; other = "counter"; break;
    case 'f': start = "font"; break;
    case 'g': start = "grid"; break;
    case 'l': start = "list"; break;
    case 'q': start = "quotes"; break;
    case 't': return span_case_equal(name, length, "transform");
    default: return false;
    }
    for (; start != NULL; start = other, other = NULL) {
        size_t size = strlen(start);
        if (length >= size && strncasecmp(name, start, size) == 0)
            return true;
    }
    return false;
}

bool style_value_uses_element_color(const char *text, size_t length)
{
    const char *open = memchr(text, '(', length);
    for (size_t at = open == NULL ? length : 0; at + 11u <= length; at++) {
        /* light-dark( and currentcolor, by their rarest letter first. */
        if ((text[at] | 0x20) == 'l' && text[at + 5u] == '-'
            && strncasecmp(text + at, "light-dark(", 11) == 0) return true;
        if ((text[at] | 0x20) == 'c' && at + 12u <= length
            && strncasecmp(text + at, "currentcolor", 12) == 0) return true;
    }
    return false;
}

/* The quick test for style_normalize_value, which decides. Single pass over
   `text`; skips math functions whose arguments contain `%` or `var(` since
   style_math_literal cannot fold them. */
bool style_value_is_odd(const char *text, size_t length, bool keep_case)
{
    for (size_t at = 0; at < length; at++) {
        unsigned char c = (unsigned char) text[at];
        if (!keep_case && c >= 'A' && c <= 'Z') return true;
        if ((c == '-' || c == '+') && at != 0 && at + 1u < length) {
            unsigned char before = (unsigned char) text[at - 1u];
            unsigned char after = (unsigned char) text[at + 1u];
            if ((isdigit(before) || before == '%' || before == ')')
                && (isdigit(after) || after == '.')) return true;
        } else if (c == '(') {
            size_t name = at;
            while (name != 0 && name_character(text[name - 1u])) name--;
            if (style_math_function(text + name, length - name)) {
                size_t scan = at + 1u;
                unsigned depth = 1u;
                bool foldable = true;
                for (; scan < length && depth != 0; scan++) {
                    char ch = text[scan];
                    if (ch == '(') depth++;
                    else if (ch == ')') depth--;
                    else if (ch == '%'
                             || ((ch | 0x20) == 'v' && scan + 4u <= length
                                 && (text[scan + 1u] | 0x20) == 'a'
                                 && (text[scan + 2u] | 0x20) == 'r'
                                 && text[scan + 3u] == '(')) {
                        foldable = false;
                        break;
                    }
                }
                if (foldable) return true;
            }
        }
    }
    return false;
}

/* A sign that starts a number right after a plain number, a percentage or a
   closing parenthesis, as minified values write it: `0-3px` is `0 -3px`.
   After a unit it is not one (`1px-3px` is a single, unknown dimension).
   Copies `text` with a space before each such sign and, without
   `keep_case`, names, functions and units in lower case; returns the
   length, or 0 when nothing changes or the copy does not fit. */
size_t style_normalize_value(const char *text, size_t length, bool keep_case,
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
            if (start == name && at < length && text[at] == '('
                && style_math_function(text + start, length - start)) {
                /* What is known already reads as a plain value. */
                size_t stop = at, depth = 0;
                do {
                    if (text[stop] == '(') depth++;
                    if (text[stop++] == ')') depth--;
                } while (depth != 0 && stop < length);
                /* A property rounds and clamps a number that is its whole
                   value itself. */
                size_t literal = style_math_literal(
                    text + start, stop - start,
                    keep_case || start != 0 || stop != length,
                    output + written, capacity - written);
                if (literal != 0) {
                    written += literal;
                    separated++;
                    at = stop;
                    plain = true;
                    continue;
                }
            }
            if (at == start) plain = text[at++] == ')';
        }
        if (at > length) at = length;
        if (written + (at - start) >= capacity) return 0;
        memcpy(output + written, text + start, at - start);
        bool custom = at - start > 2 && text[start] == '-'
            && text[start + 1] == '-';
        bool address = at < length && text[at] == ')' && at - start > 3
            && span_case_equal(text + start, 4, "url(");
        for (size_t i = 0; !keep_case && !custom && c != '\'' && c != '"'
             && i < (address ? 3u : at - start); i++) {
            char lower = (char) tolower((unsigned char) text[start + i]);
            separated += lower != output[written + i];
            output[written + i] = lower;
        }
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

const char *style_find_var(const char *text, size_t length)
{
    const char *end = text + length, *at = text;
    while ((at = memchr(at, '(', (size_t) (end - at))) != NULL) {
        at++;
        if (at - text < 4 || strncasecmp(at - 4, "var", 3) != 0) continue;
        size_t name = skip_css_space_and_comments(text, length,
                                                  (size_t) (at - text));
        if (length - name > 2
            && (text[name] == '\\'
                || (text[name] == '-' && text[name + 1] != '\0'
                    && strchr(" \t\n\r\f,)", text[name + 2]) == NULL)))
            return at - 4;
    }
    return end;
}

const uint8_t style_css_special[256] = {
    ['\''] = 1, ['"'] = 1, ['/'] = 2, ['('] = 3, [')'] = 4,
    ['{'] = 5, ['}'] = 5, [';'] = 5, ['\\'] = 6
};

size_t style_css_string_end(const char *text, size_t length, size_t at)
{
    char quote = text[at++];
    while (at < length) {
        char c = text[at];
        if (c == '\\' && at + 1 < length) {
            at += text[at + 1] == '\r' && at + 2 < length
                && text[at + 2] == '\n' ? 3 : 2;
            continue;
        }
        if (c == '\n' || c == '\r' || c == '\f') return at;
        at++;
        if (c == quote) return at;
    }
    return length;
}

size_t style_css_url_end(const char *text, size_t length, size_t open)
{
    if (open < 3 || (text[open - 1] | 0x20) != 'l'
        || (text[open - 2] | 0x20) != 'r' || (text[open - 3] | 0x20) != 'u'
        || (open > 3 && (isalnum((unsigned char) text[open - 4])
                         || (text[open - 4] != '\0'
                             && strchr("-_\\", text[open - 4]) != NULL))))
        return open;
    size_t at = open + 1;
    while (at < length && isspace((unsigned char) text[at])) at++;
    if (at < length && (text[at] == '"' || text[at] == '\'')) return open;
    for (; at < length; at++) {
        if (text[at] == ')') return at;
        if (text[at] == '\\') at++;
    }
    return length;
}

size_t find_declaration_end(const char *text, size_t length,
                                   size_t at)
{
    int parentheses = 0;
    size_t end = at;
    /* Braces are part of a custom property's value. */
    bool custom = length - at > 2 && text[at] == '-' && text[at + 1] == '-';
    while (end < length) {
        uint8_t cls = 0;
        while (end < length
               && (cls = style_css_special[(unsigned char) text[end]]) == 0) {
            end++;
        }
        if (end >= length) return length;
        char c = text[end];
        if (custom && c == '{') cls = 3;
        else if (custom && c == '}' && parentheses > 0) cls = 4;
        if (cls == 5u) {
            if (parentheses == 0) return end;
            end++;
            continue;
        }
        if (cls == 3u) {
            size_t url = c == '(' ? style_css_url_end(text, length, end) : end;
            if (url == end) parentheses++;
            end = url < length ? url + 1u : length;
            continue;
        }
        if (cls == 4u) {
            if (parentheses > 0) parentheses--;
            end++;
            continue;
        }
        if (cls == 1u) {
            end = style_css_string_end(text, length, end);
            continue;
        }
        if (cls == 6u) {
            end += end + 1 < length ? 2 : 1;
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

/* The keywords that give a property that is not inherited its initial value. */
bool style_reset_keyword(const char *value, size_t length)
{
    return span_case_equal(value, length, "initial")
        || span_case_equal(value, length, "unset")
        || span_case_equal(value, length, "revert")
        || span_case_equal(value, length, "revert-layer");
}

/* The place of a declared keyword in `words`, a list parted by bars, or -1:
   a value that is not in the list is invalid and must leave an earlier
   declaration standing. The first word is the initial value, which the
   CSS-wide keywords give too; an inherited property answers `inherit` and
   `unset` before it asks. */
static TILEFINCH_OUT_OF_LINE int style_declared_keyword(
    const StylePropertyParse *parse, const char *words)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return -1;
    const char *value = resolved;
    size_t length = strlen(resolved);
    trim(&value, &length);
    if (style_reset_keyword(value, length)
        || span_case_equal(value, length, "inherit")) return 0;
    for (int index = 0;; index++) {
        size_t word = strcspn(words, "|");
        if (word == length && strncasecmp(words, value, length) == 0)
            return index;
        if (words[word] == '\0') return -1;
        words += word + 1u;
    }
}

static bool style_inherits_keyword(const StylePropertyParse *parse)
{
    return span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset");
}

/* `inherit` and `unset` on an inherited property that the element's defaults
   already took from its parent: the block says nothing about it. */
static bool style_inherited_in_place(const StylePropertyParse *parse,
                                     uint64_t high_bit)
{
    if (!style_inherits_keyword(parse)) return false;
    *parse->mask_high &= ~high_bit;
    return true;
}

static bool style_integer_value(const char *text, int *integer);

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
