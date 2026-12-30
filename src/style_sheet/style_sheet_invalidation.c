/* Stylesheet invalidation analysis: which DOM changes can change
   which rules' matches. Identity (class/id) tokens and tests,
   relational and structural rules, attribute-change tokens, SVG
   raster tokens, attribute-selector names and readers, and
   direction-change rules. Part of the style_sheet owner
   (src/style_sheet/style_sheet_private.h). */

#include "style_sheet_private.h"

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

void style_rule_relational_filter(const StyleRule *rule,
                                         StyleRuleFilter *filter,
                                         uint32_t *tokens)
{
    filter->relational_count = 0;
    filter->relational_opaque = true;
    if (rule == NULL || rule->selector == NULL) return;
    const char *text = rule->selector;
    size_t length = rule->selector_length;
    size_t split = rule->rightmost_compound_offset;
    if (split > length) return;
    /* :has() makes an element's match depend on its descendants, `of S`
       nth forms on its siblings' classes, and escaped identifiers cannot be
       hashed like the live class list. */
    if (memchr(text, '\\', length) != NULL) return;
    if (memchr(text, '(', length) == NULL) {
        /* Without a function the subject's own tokens are not asked for. */
        length = split;
    } else if (selector_text_has_ci(text, length, ":has(")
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
    const char *span = NULL;
    size_t close = identity_test_close(text, length, at);
    if (close == length
        || !style_attribute_identity_test_parse(
               text + at + 1u, close - at - 1u, form, value, &span,
               value_length)
        || *value_length >= STYLE_SELECTOR_IDENTIFIER_CAPACITY)
        return false;
    if (span != value) memcpy(value, span, *value_length);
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

void stylesheet_identity_tests_free(Stylesheet *sheet)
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
                                    &value_length, &token)) {
            if (value_length < sizeof(value)) continue;
            tests->complete = false;
            return true;
        }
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
        if (i && (i & 255u) == 0
            && !tilefinch_platform_cooperate("stylesheet-identity", i)) {
            ok = false;
            break;
        }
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
                       && style_selector_attribute_name_byte(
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
                                    rule->rightmost_compound_offset,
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
           && style_selector_attribute_name_byte(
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

void style_rule_subject_state_gates(const char *compound, size_t length,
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

bool style_rule_subject_attribute_bloom(
    const char *compound, size_t compound_length, StyleTokenBloom *bloom)
{
    size_t length, test_length;
    const char *test;
    const char *name = style_rule_leading_attribute(
        compound, compound_length, &length, &test, &test_length);
    if (name == NULL) return false;
    char scratch[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
    const char *value = NULL;
    size_t value_length = 0;
    unsigned form = 0;
    bool parsed = style_attribute_identity_test_parse(
        test, test_length, &form, scratch, &value, &value_length);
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
            char unescaped[STYLE_SELECTOR_IDENTIFIER_CAPACITY];
            if (memchr(token, '\\', token_length) != NULL) {
                if (!style_css_unescape_value(token, token_length, unescaped,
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
        int presentation = custom_property ? 0
            : style_retained_presentation_index(rule->name, rule->name_length);
        if (presentation < 0) continue;
        /* A presentation value that is not inherited reaches a raster when
           it matches the SVG itself, whose own class changes always refresh
           it. */
        bool relational_only =
            presentation >= (int) STYLE_RETAINED_PRESENTATION_INHERITED;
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
               && style_selector_attribute_name_byte((unsigned char) text[end])) {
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

bool stylesheet_selectors_contain(const Stylesheet *sheet, const char *text)
{
    for (size_t i = 0; i < sheet->count; i++)
        if (style_find_ignoring_case(sheet->rules[i].selector, text) != NULL)
            return true;
    for (size_t i = 0; i < sheet->custom_rule_count; i++)
        if (style_find_ignoring_case(sheet->custom_rules[i].selector, text)
            != NULL)
            return true;
    return false;
}

static const char *find_attr_call_ci(const char *text)
{
    if (text == NULL) return NULL;
    for (const char *at = text; *at != '\0'; at++) {
        if ((*at == 'a' || *at == 'A') && strncasecmp(at, "attr(", 5) == 0)
            return at;
    }
    return NULL;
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
            && find_attr_call_ci(declaration->deferred_declarations) != NULL);
}

static void attribute_reader_note(Stylesheet *sheet, const char *name,
                                  size_t name_length)
{
    if (sheet->attribute_readers_opaque) return;
    uint32_t hash = style_fnv1a(STYLE_FNV1A_SEED, name, name_length, true);
    for (size_t i = 0; i < sheet->attribute_reader_count; i++)
        if (sheet->attribute_reader_hashes[i] == hash) return;
    if (sheet->attribute_reader_count == STYLE_ATTRIBUTE_READER_LIMIT)
        sheet->attribute_readers_opaque = true;
    else
        sheet->attribute_reader_hashes[sheet->attribute_reader_count++] = hash;
}

/* Notes the name of every attr( in `text`. A name that is not a plain
   identifier (an escape, a namespace, a var() or non-ASCII) makes the list
   opaque. */
static void attribute_readers_note_text(Stylesheet *sheet, const char *text)
{
    const char *at = text;
    while (!sheet->attribute_readers_opaque
           && (at = find_attr_call_ci(at)) != NULL) {
        at += 5;
        while (isspace((unsigned char) *at)) at++;
        const char *start = at;
        while (isalnum((unsigned char) *at) || *at == '-'
               || *at == '_' || *at == ':') at++;
        if (at == start || *at == '\\' || *at == '|' || *at == '('
            || (unsigned char) *at >= 0x80u) {
            sheet->attribute_readers_opaque = true;
            return;
        }
        attribute_reader_note(sheet, start, (size_t) (at - start));
    }
}

/* Lists the attribute names the sheet's declarations read (see
   attribute_reader_hashes): every attr() name in the text of a lazy or
   var()-dependent declaration, which is where any name those resolve to
   is written, and the names a parsed declaration's generated content
   reads. */
static void attribute_readers_collect(Stylesheet *sheet)
{
    sheet->attribute_reader_count = 0;
    sheet->attribute_readers_opaque = false;
    for (size_t i = 0; i < sheet->declaration_count
                       && !sheet->attribute_readers_opaque; i++) {
        const StyleDeclaration *declaration = &sheet->declarations[i];
        if (!declaration_may_read_attr(declaration)) continue;
        bool lazy = style_declaration_is_lazy(declaration);
        if ((lazy || style_declaration_has_deferred(declaration))
            && declaration->deferred_declarations != NULL)
            attribute_readers_note_text(sheet,
                                        declaration->deferred_declarations);
        if (lazy) {
            if (declaration->deferred_declarations == NULL)
                sheet->attribute_readers_opaque = true;
            continue;
        }
        ComputedStyle values;
        stylesheet_declaration_values(sheet, declaration, &values);
        if (values.generated_attr_length != STYLE_GENERATED_SCALAR_LENGTH
            && values.generated_attr != NULL)
            attribute_reader_note(sheet, values.generated_attr,
                                  values.generated_attr_length);
        if (values.generated_expression && values.generated_text != NULL)
            attribute_readers_note_text(sheet, values.generated_text);
    }
}

bool stylesheet_declarations_read_attribute(
    const Stylesheet *const_sheet, const char *name, size_t name_length)
{
    if (const_sheet == NULL || name == NULL || name_length == 0) return true;
    Stylesheet *sheet = (Stylesheet *) const_sheet;
    if (!sheet->attribute_readers_ready
        || sheet->attribute_reader_generation != sheet->build_generation
        || sheet->attribute_reader_declarations != sheet->declaration_count) {
        attribute_readers_collect(sheet);
        sheet->attribute_reader_generation = sheet->build_generation;
        sheet->attribute_reader_declarations = sheet->declaration_count;
        sheet->attribute_readers_ready = true;
    }
    if (sheet->attribute_readers_opaque) return true;
    uint32_t hash = style_fnv1a(STYLE_FNV1A_SEED, name, name_length, true);
    for (size_t i = 0; i < sheet->attribute_reader_count; i++)
        if (sheet->attribute_reader_hashes[i] == hash) return true;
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
               && style_selector_attribute_name_byte((unsigned char) text[end])) {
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
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    uint8_t rtl_key = rtl_markup_absent ? 1u : 0u;
    if (capacity <= 8u
        && sheet->direction_rules_state != 0u
        && sheet->direction_rules_generation == sheet->build_generation
        && sheet->direction_rules_sheet_count == sheet->count
        && sheet->direction_rules_rtl_absent == rtl_key) {
        if (sheet->direction_rules_state == 2u) return false;
        if (sheet->direction_rules_count > capacity) return false;
        for (size_t i = 0; i < sheet->direction_rules_count; i++) {
            indices[i] = (size_t) sheet->direction_rules_indices[i];
        }
        *count = sheet->direction_rules_count;
        return true;
    }
    size_t found_count = 0;
    bool overflow = false;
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
        if (found_count < 8u) {
            mutable_sheet->direction_rules_indices[found_count] = (uint32_t) i;
        }
        if (found_count == capacity) {
            overflow = true;
            break;
        }
        indices[found_count++] = i;
    }
    if (capacity <= 8u || (!overflow && found_count <= 8u)) {
        mutable_sheet->direction_rules_generation = sheet->build_generation;
        mutable_sheet->direction_rules_sheet_count = sheet->count;
        mutable_sheet->direction_rules_rtl_absent = rtl_key;
        if (overflow) {
            mutable_sheet->direction_rules_count = 0;
            mutable_sheet->direction_rules_state = 2u;
        } else {
            mutable_sheet->direction_rules_count = (uint8_t) found_count;
            mutable_sheet->direction_rules_state = 1u;
        }
    }
    if (overflow) return false;
    *count = found_count;
    return true;
}
