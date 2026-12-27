/* Selector syntax check for style rules, querySelector(), matches(),
   closest() and CSS.supports(selector()): a recursive descent over the CSS tokens a
   selector may contain, following the grammar of Selectors Level 4
   section 18. Names compare ASCII case-insensitively. Each step advances
   the cursor, and a ")" at nesting depth above zero ends the argument being
   parsed, so the whole check is one pass over the text. */
#include "tilefinch/selector_syntax.h"

#include <stdint.h>
#include <string.h>

typedef struct {
    const unsigned char *text;
    size_t length;
    size_t at;
    unsigned depth;
    bool forgiving;
    bool supports;
} SelectorScan;

/* The pseudo-classes and pseudo-elements there are, each after a space. One
   that takes an argument says after a colon what kind, with a "?" when the
   argument may be left out. The engine parses those after the "|" but does
   nothing for them:
     s complex selector list      r relative selector list
     f :is()/:where() list        c compound selector
     C compound selector list     n An+B [of S]       a An+B
     i one identifier             p identifiers       l :lang() ranges
     v an identifier or * */
static const char selector_pseudo_classes[] =
    " active any-link autofill checked current default defined dir:i disabled"
    " empty enabled first-child first-of-type focus focus-visible"
    " focus-within fullscreen has:r host:?c host-context:c hover"
    " indeterminate in-range invalid is:f lang:l last-child last-of-type link"
    " modal not:s nth-child:n nth-last-child:n nth-last-of-type:a"
    " nth-of-type:a only-child only-of-type open optional out-of-range"
    " picture-in-picture placeholder-shown popover-open read-only read-write"
    " required root scope state:i target user-invalid user-valid valid visited"
    " where:f -webkit-any:C -webkit-any-link -webkit-autofill"
    " -webkit-full-screen | active-view-transition corner-present decrement"
    " double-button end future horizontal increment interest-source"
    " interest-target no-button past single-button start target-after"
    " target-before target-current vertical window-inactive xr-overlay"
    " -webkit-drag -webkit-full-page-media -webkit-full-screen-ancestor ";

static const char selector_pseudo_elements[] =
    " after backdrop before file-selector-button first-letter first-line"
    " marker part:p placeholder selection slotted:c | checkmark column cue:?s"
    " details-content grammar-error highlight:i picker:i picker-icon"
    " scroll-button:v scroll-marker scroll-marker-group search-text"
    " spelling-error target-text view-transition view-transition-group:v"
    " view-transition-group-children:v view-transition-image-pair:v"
    " view-transition-new:v view-transition-old:v ";

static int byte_at(const SelectorScan *scan, size_t at)
{
    return at < scan->length ? scan->text[at] : -1;
}

static bool is_space(int c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static bool is_digit(int c) { return c >= '0' && c <= '9'; }

static bool is_hex(int c)
{
    return is_digit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f');
}

/* NUL is preprocessed to U+FFFD, a name character, like any non-ASCII
   byte of UTF-8. */
static bool is_name_start(int c)
{
    return ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_' || c >= 0x80
        || c == 0;
}

static bool is_name_char(int c)
{
    return is_name_start(c) || is_digit(c) || c == '-';
}

/* The end of the argument (or of the text) being parsed. */
static bool at_end(const SelectorScan *scan)
{
    int c = byte_at(scan, scan->at);
    return c < 0 || (scan->depth > 0 && c == ')');
}

static bool escape_at(const SelectorScan *scan, size_t at)
{
    if (byte_at(scan, at) != '\\') return false;
    int next = byte_at(scan, at + 1);
    return next != '\n' && next != '\r' && next != '\f';
}

static bool ident_at(const SelectorScan *scan, size_t at)
{
    int c = byte_at(scan, at);
    if (c == '-') {
        int next = byte_at(scan, at + 1);
        return is_name_start(next) || next == '-' || escape_at(scan, at + 1);
    }
    return is_name_start(c) || escape_at(scan, at);
}

/* Consumes a name the caller found with ident_at(). With `out`, stores its
   ASCII-lowercased, unescaped spelling; a non-ASCII character or a name
   that does not fit stores 0x80, which matches no keyword. */
static void consume_name(SelectorScan *scan, char *out, size_t capacity)
{
    size_t used = 0;
    bool fits = true;
    for (;;) {
        int c = byte_at(scan, scan->at), value;
        if (is_name_char(c)) {
            value = c;
            scan->at++;
        } else if (escape_at(scan, scan->at)) {
            scan->at++;
            c = byte_at(scan, scan->at);
            if (is_hex(c)) {
                unsigned long code = 0;
                for (unsigned digits = 0;
                     digits < 6u && is_hex(byte_at(scan, scan->at));
                     digits++) {
                    int h = byte_at(scan, scan->at++);
                    code = code * 16u
                        + (unsigned long) (is_digit(h) ? h - '0'
                                                       : (h | 32) - 'a' + 10);
                }
                if (byte_at(scan, scan->at) == '\r'
                    && byte_at(scan, scan->at + 1) == '\n')
                    scan->at += 2;
                else if (is_space(byte_at(scan, scan->at)))
                    scan->at++;
                value = code != 0 && code < 0x80 ? (int) code : 0x80;
            } else if (c < 0) {
                value = 0x80;
            } else {
                value = c;
                scan->at++;
            }
        } else {
            break;
        }
        if (out == NULL) continue;
        if (used + 1u < capacity)
            out[used++] = (char) (value >= 'A' && value <= 'Z'
                                  ? value + 32 : value);
        else
            fits = false;
    }
    if (out == NULL) return;
    if (!fits) {
        out[0] = (char) 0x80;
        used = 1;
    }
    out[used] = '\0';
}

static bool skip_space(SelectorScan *scan)
{
    size_t start = scan->at;
    while (is_space(byte_at(scan, scan->at))) scan->at++;
    return scan->at > start;
}

static bool consume_string(SelectorScan *scan)
{
    int quote = byte_at(scan, scan->at++);
    while (scan->at <= scan->length) {
        int c = byte_at(scan, scan->at++);
        if (c == quote) return true;
        if (c < 0 || c == '\n' || c == '\r' || c == '\f') return false;
        if (c == '\\' && byte_at(scan, scan->at++) < 0) return false;
    }
    return false;
}

static bool consume_digits(SelectorScan *scan)
{
    size_t start = scan->at;
    while (is_digit(byte_at(scan, scan->at))) scan->at++;
    return scan->at > start;
}

static bool consume_keyword(SelectorScan *scan, const char *word)
{
    size_t length = strlen(word);
    if (length > scan->length - scan->at) return false;
    for (size_t i = 0; i < length; i++)
        if ((scan->text[scan->at + i] | 32) != word[i]) return false;
    scan->at += length;
    return true;
}

/* An+B: odd, even, an integer, or [+-]?<digits>?n with an optional
   [+-] <digits> that may be spaced from both. */
static bool consume_anb(SelectorScan *scan)
{
    if (consume_keyword(scan, "odd") || consume_keyword(scan, "even"))
        return true;
    int c = byte_at(scan, scan->at);
    if (c == '+' || c == '-') scan->at++;
    bool digits = consume_digits(scan);
    if ((byte_at(scan, scan->at) | 32) != 'n') return digits;
    scan->at++;
    size_t after_n = scan->at;
    skip_space(scan);
    c = byte_at(scan, scan->at);
    if (c == '+' || c == '-') {
        scan->at++;
        skip_space(scan);
        if (consume_digits(scan)) return true;
    }
    scan->at = after_n;
    return true;
}

const char *selector_word_find(const char *list, const char *word,
                               size_t length)
{
    for (const char *at = list; (at = strchr(at, ' ')) != NULL;) {
        at++;
        if (strncmp(at, word, length) == 0
            && (at[length] == ' ' || at[length] == ':')) return at + length;
    }
    return NULL;
}

static int parse_compound(SelectorScan *scan, bool allow_element,
                          bool in_has, bool compound_context);
static bool parse_list(SelectorScan *scan, bool relative,
                       bool allow_element, bool in_has,
                       bool compound_context);
static bool parse_complex(SelectorScan *scan, bool relative,
                          bool allow_element, bool in_has,
                          bool compound_context);

/* Lexbor discards invalid entries in :is()/:where(). For DOM queries the
   syntax pre-check must permit the same recovery without swallowing the
   enclosing ')' or a comma escaped inside an invalid component. */
static void skip_invalid_selector_entry(SelectorScan *scan)
{
    unsigned nested = 0;
    while (scan->at < scan->length) {
        int c = byte_at(scan, scan->at);
        if (nested == 0 && (c == ',' || c == ')')) return;
        if (c == '"' || c == '\'') {
            if (!consume_string(scan)) return;
            continue;
        }
        if (c == '\\') {
            scan->at++;
            if (scan->at < scan->length) scan->at++;
            continue;
        }
        if (c == '/' && byte_at(scan, scan->at + 1) == '*') {
            scan->at += 2;
            while (scan->at < scan->length &&
                   (byte_at(scan, scan->at) != '*' ||
                    byte_at(scan, scan->at + 1) != '/')) scan->at++;
            if (scan->at < scan->length) scan->at += 2;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') nested++;
        else if ((c == ')' || c == ']' || c == '}') && nested != 0) nested--;
        scan->at++;
    }
}

static bool parse_attribute(SelectorScan *scan)
{
    scan->at++;
    skip_space(scan);
    if (!ident_at(scan, scan->at)) return false;
    consume_name(scan, NULL, 0);
    skip_space(scan);
    int c = byte_at(scan, scan->at);
    if (c == ']') {
        scan->at++;
        return true;
    }
    if (c == '~' || c == '|' || c == '^' || c == '$' || c == '*')
        c = byte_at(scan, ++scan->at);
    if (c != '=') return false;
    scan->at++;
    skip_space(scan);
    c = byte_at(scan, scan->at);
    if (c == '"' || c == '\'') {
        if (!consume_string(scan)) return false;
    } else if (ident_at(scan, scan->at)) {
        consume_name(scan, NULL, 0);
    } else {
        return false;
    }
    skip_space(scan);
    if (ident_at(scan, scan->at)) {
        char modifier[4];
        consume_name(scan, modifier, sizeof(modifier));
        if (strcmp(modifier, "i") != 0 && strcmp(modifier, "s") != 0)
            return false;
        skip_space(scan);
    }
    if (byte_at(scan, scan->at) != ']') return false;
    scan->at++;
    return true;
}

static bool parse_argument(SelectorScan *scan, char grammar, bool in_has,
                           bool compound_context)
{
    skip_space(scan);
    switch (grammar) {
    case 's':
        /* :not() inside :host() or ::slotted() takes compounds only. */
        if (compound_context) grammar = 'C';
        else return parse_list(scan, false, false, in_has, false);
        break;
    case 'r':
        return parse_list(scan, true, false, in_has, compound_context);
    case 'f':
        if (!scan->forgiving)
            return (at_end(scan) && !scan->supports)
                || parse_list(scan, false, false, in_has, compound_context);
        while (!at_end(scan)) {
            size_t start = scan->at;
            if (!parse_complex(scan, false, false, in_has, compound_context)) {
                scan->at = start;
                skip_invalid_selector_entry(scan);
            }
            if (at_end(scan)) break;
            if (byte_at(scan, scan->at++) != ',') return false;
        }
        return true;
    case 'c': {
        int kind = parse_compound(scan, false, in_has, true);
        skip_space(scan);
        return kind == 1 && at_end(scan);
    }
    case 'n':
    case 'a': {
        if (!consume_anb(scan)) return false;
        bool spaced = skip_space(scan);
        if (at_end(scan)) return true;
        if (grammar != 'n' || !spaced || !ident_at(scan, scan->at))
            return false;
        char word[4];
        consume_name(scan, word, sizeof(word));
        return strcmp(word, "of") == 0
            && parse_list(scan, false, false, in_has, compound_context);
    }
    case 'i':
        if (!ident_at(scan, scan->at)) return false;
        consume_name(scan, NULL, 0);
        skip_space(scan);
        return at_end(scan);
    case 'p':
        while (scan->at < scan->length) {
            if (!ident_at(scan, scan->at)) return false;
            consume_name(scan, NULL, 0);
            bool spaced = skip_space(scan);
            if (at_end(scan)) return true;
            if (!spaced) return false;
        }
        return false;
    case 'v':
        if (byte_at(scan, scan->at) == '*') scan->at++;
        else if (ident_at(scan, scan->at)) consume_name(scan, NULL, 0);
        else return false;
        skip_space(scan);
        return at_end(scan);
    default:
        break;
    }
    /* Comma-separated lists of compounds or :lang() ranges. */
    while (scan->at < scan->length) {
        int c = byte_at(scan, scan->at);
        if (grammar == 'C') {
            if (parse_compound(scan, false, in_has, true) != 1) return false;
        } else if (grammar == 'l' && (c == '"' || c == '\'')) {
            if (!consume_string(scan)) return false;
        } else if (grammar == 'l' && ident_at(scan, scan->at)) {
            consume_name(scan, NULL, 0);
        } else {
            return false;
        }
        skip_space(scan);
        if (at_end(scan)) return true;
        if (byte_at(scan, scan->at) != ',') return false;
        scan->at++;
        skip_space(scan);
    }
    return false;
}

/* What may follow a pseudo-element: its own ::marker, any sub-element, for
   those that stand for a real box the state of that box, and where it is
   among others. */
enum {
    AFTER_ANY = 1, AFTER_MARKER = 4, AFTER_ELEMENT = 8, AFTER_STATE = 16,
    AFTER_PLACE = 32
};

/* Returns 0 (invalid), `follows` for a pseudo-class, or 2 plus what may
   follow for a pseudo-element. `follows` is what the pseudo-element before
   it in the compound allows, AFTER_ANY for none. */
static int parse_pseudo(SelectorScan *scan, bool allow_element, bool in_has,
                        bool compound_context, int follows)
{
    bool element = byte_at(scan, ++scan->at) == ':';
    if (element) scan->at++;
    if (!ident_at(scan, scan->at)) return 0;
    char name[36];
    consume_name(scan, name, sizeof(name));
    /* CSS 2 spells these four pseudo-elements with one colon too. */
    if (!element
        && (!strcmp(name, "before") || !strcmp(name, "after")
            || !strcmp(name, "first-line") || !strcmp(name, "first-letter")))
        element = true;
    if (element && !allow_element) return 0;
    const char *list = element ? selector_pseudo_elements
                               : selector_pseudo_classes;
    const char *kind = selector_word_find(list, name, strlen(name));
    bool unknown = kind == NULL;
    /* Browsers take any ::-webkit- name but a pseudo-class's, so that a list
       which names one still applies. */
    if (unknown && (!element || !scan->forgiving
                    || strncmp(name, "-webkit-", 8) != 0
                    || selector_word_find(selector_pseudo_classes, name,
                                          strlen(name)) != NULL)) return 0;
    bool parsed_only = unknown || kind > strchr(list, '|');
    if (parsed_only && scan->supports) return 0;
    kind = unknown || kind[0] != ':' ? "" : kind + 1;
    if (follows == AFTER_ANY) {
    } else if (element) {
        if ((follows & (strcmp(name, "marker") == 0
                            ? AFTER_MARKER | AFTER_ELEMENT
                            : AFTER_ELEMENT)) == 0) return 0;
    } else if (kind[0] != 'f' || !scan->forgiving) {
        static const char place[] =
            " empty first-child first-of-type has last-child last-of-type"
            " nth-child nth-last-child nth-last-of-type nth-of-type"
            " only-child only-of-type root ";
        if ((follows & (selector_word_find(place, name, strlen(name)) != NULL
                            ? AFTER_PLACE : AFTER_STATE)) == 0) return 0;
    }
    int result = follows;
    if (element) {
        result = 2 | (parsed_only ? AFTER_ELEMENT | AFTER_STATE | AFTER_PLACE
            : !strcmp(name, "part") ? AFTER_ELEMENT | AFTER_STATE
            : !strcmp(name, "slotted") ? AFTER_ELEMENT
            : !strcmp(name, "file-selector-button") ? AFTER_STATE
            : !strcmp(name, "before") || !strcmp(name, "after")
                ? AFTER_MARKER : 0);
    }
    if (byte_at(scan, scan->at) != '(')
        return kind[0] == '\0' || kind[0] == '?' ? result : 0;
    if (kind[0] == '?') kind++;
    bool has = strcmp(name, "has") == 0;
    if (kind[0] == '\0' || (has && in_has)
        || scan->depth >= SELECTOR_SYNTAX_NESTING_LIMIT)
        return 0;
    scan->at++;
    scan->depth++;
    bool valid = parse_argument(scan, kind[0],
                                in_has || has, compound_context);
    scan->depth--;
    if (!valid || byte_at(scan, scan->at) != ')') return 0;
    scan->at++;
    return result;
}

/* Returns 0 (invalid or empty), 1 (compound), or 2 (compound ending in a
   pseudo-element, which only further pseudos may follow). */
static int parse_compound(SelectorScan *scan, bool allow_element,
                          bool in_has, bool compound_context)
{
    size_t start = scan->at;
    int kind = AFTER_ANY;
    if (byte_at(scan, scan->at) == '*') scan->at++;
    else if (ident_at(scan, scan->at)) consume_name(scan, NULL, 0);
    while (scan->at < scan->length) {
        int c = byte_at(scan, scan->at);
        if (c == '#' || c == '.') {
            if (kind != AFTER_ANY) return 0;
            /* An ID selector's hash must be an identifier: "#1" is not. */
            if (!ident_at(scan, ++scan->at)) return 0;
            consume_name(scan, NULL, 0);
        } else if (c == '[') {
            if (kind != AFTER_ANY || !parse_attribute(scan)) return 0;
        } else if (c == '&') {
            if (kind != AFTER_ANY) return 0;
            scan->at++;
        } else if (c == ':') {
            kind = parse_pseudo(scan, allow_element, in_has,
                                compound_context, kind);
            if (kind == 0) return 0;
        } else {
            break;
        }
    }
    return scan->at <= start ? 0 : kind == AFTER_ANY ? 1 : 2;
}

static bool is_combinator(int c) { return c == '>' || c == '+' || c == '~'; }

static bool parse_complex(SelectorScan *scan, bool relative,
                          bool allow_element, bool in_has,
                          bool compound_context)
{
    skip_space(scan);
    if (relative && is_combinator(byte_at(scan, scan->at))) {
        scan->at++;
        skip_space(scan);
    }
    int kind = parse_compound(scan, allow_element, in_has,
                              compound_context);
    while (kind != 0) {
        bool spaced = skip_space(scan);
        if (at_end(scan) || byte_at(scan, scan->at) == ',') return true;
        if (kind == 2) return false;
        if (is_combinator(byte_at(scan, scan->at))) {
            scan->at++;
            skip_space(scan);
        } else if (!spaced) {
            return false;
        }
        kind = parse_compound(scan, allow_element, in_has, compound_context);
    }
    return false;
}

static bool parse_list(SelectorScan *scan, bool relative,
                       bool allow_element, bool in_has,
                       bool compound_context)
{
    while (parse_complex(scan, relative, allow_element, in_has,
                         compound_context)) {
        if (at_end(scan)) return true;
        if (scan->supports && scan->depth == 0) return false;
        scan->at++; /* the comma */
    }
    return false;
}

bool selector_syntax_valid_mode(const char *text, size_t length,
                                unsigned mode)
{
    if (text == NULL) return false;
    SelectorScan scan = {
        .text = (const unsigned char *) text, .length = length,
        .forgiving = (mode & SELECTOR_SYNTAX_FORGIVING) != 0,
        .supports = (mode & SELECTOR_SYNTAX_SUPPORTS) != 0,
    };
    return parse_list(&scan, (mode & SELECTOR_SYNTAX_RELATIVE) != 0, true,
                      false, false);
}

bool selector_syntax_plain(const char *text, size_t length)
{
    bool begins = true;
    for (size_t at = 0; at < length; at++) {
        int c = (unsigned char) text[at];
        if (is_name_start(c) && c != 0) {
            begins = false;
        } else if (c == '.' || c == '#') {
            int next = at + 1u < length ? (unsigned char) text[at + 1u] : 0;
            if (next == 0 || !is_name_start(next)) return false;
            begins = false;
        } else if (c == ',' || is_combinator(c)) {
            if (begins) return false;
            begins = true;
        } else if (!is_space(c)
                   && ((!is_digit(c) && c != '-') || begins
                       || !is_name_char((unsigned char) text[at - 1u]))) {
            return false;
        }
    }
    return !begins;
}

bool selector_text_is_normal(const char *text, size_t length, bool nested)
{
    bool pseudo = false;
    unsigned depth = 0;
    char quote = 0;
    for (size_t at = 0; at < length; at++) {
        char c = text[at];
        char next = at + 1u < length ? text[at + 1u] : '\0';
        if (c == '\\') at++;
        else if (quote != 0) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') quote = c;
        else if ((c == '/' && next == '*') || (c == '|' && next != '=')
                 || (c == '&' && !nested)
                 || (pseudo && c >= 'A' && c <= 'Z')) return false;
        else if (c == '(' || c == '[') depth++;
        else if (c == ')' || c == ']') depth -= depth != 0;
        pseudo = c == ':' || (pseudo && is_name_char((unsigned char) c));
    }
    return quote == 0 && depth == 0;
}

size_t selector_text_normalize(const char *text, size_t length, char *out,
                               bool nested)
{
    uint64_t square = 0;
    unsigned depth = 0;
    size_t used = 0;
    char quote = 0;
    for (size_t at = 0; at < length;) {
        char c = text[at++];
        char next = at < length ? text[at] : '\0';
        if (c == '\\' && at < length) {
            out[used++] = c;
            c = next;
            at++;
        } else if (quote != 0) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '/' && next == '*') {
            for (at++; at < length; at++)
                if (text[at] == '*' && at + 1u < length
                    && text[at + 1u] == '/') break;
            at = at < length ? at + 2u : length;
            /* It still parts two names, which then make no selector. */
            next = at < length ? text[at] : '\0';
            if (used == 0 || !is_name_char((unsigned char) out[used - 1u])
                || next == '\0'
                || !(is_name_char((unsigned char) next) || next == '\\'
                     || next == '(')) continue;
        } else if (c == ':') {
            out[used++] = c;
            if (next == ':') out[used++] = text[at++];
            while (at < length && is_name_char((unsigned char) text[at])) {
                c = text[at++];
                out[used++] = c >= 'A' && c <= 'Z' ? (char) (c + 32) : c;
            }
            continue;
        } else if (next == '|' && c == '*' && at + 1u < length
                   && text[at + 1u] != '=' && text[at + 1u] != '|') {
            /* Any namespace is what a name without one means. */
            at++;
            continue;
        } else if (c == '|' && next != '=' && used != 0
                   && out[used - 1u] == '[') {
            continue;
        } else if (c == '&' && !nested) {
            memcpy(out + used, ":scope", 6);
            used += 6u;
            continue;
        } else if (c == '(' || c == '[') {
            square = square << 1 | (c == '[');
            depth++;
        } else if ((c == ')' || c == ']') && depth != 0) {
            square >>= 1;
            depth--;
        }
        out[used++] = c;
    }
    /* What the end of the text leaves open, it closes. */
    if (quote != 0) out[used++] = quote;
    for (; depth != 0; depth--, square >>= 1)
        out[used++] = (square & 1u) != 0 ? ']' : ')';
    return used;
}
