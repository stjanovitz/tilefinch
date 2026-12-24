/* String collation behind String.prototype.localeCompare and Intl.Collator:
   one root order for every locale, after the Unicode Collation Algorithm.
   Strings compare by letters first, then accents, then case, so "apple"
   sorts before "Banana" and beside "Äpfel" rather than by code unit.

   This is a compact approximation of the CLDR root table, not the table.
   ASCII, Latin, Greek, Cyrillic, common punctuation and kana follow it;
   other scripts sort by code point after normalization. There are no
   per-language tailorings (Swedish "å" sorts with "a").

   Nothing is cached: a comparison reads its strings in place when both are
   ASCII and otherwise decomposes them in buffers it frees on return. */
#include "js_runtime_internal.h"

#include <string.h>
#include <strings.h>

/* libunicode.h needs cutils.h first. */
#include "cutils.h"
#include "libunicode.h"

enum {
    /* Levels a comparison ignores. "accent" is NO_CASE, "case" NO_ACCENT.
       intl.js reads these bits back for resolvedOptions(). */
    COLLATE_NO_CASE = 1 << 0,
    COLLATE_NO_ACCENT = 1 << 1,
    COLLATE_NUMERIC = 1 << 2,
    COLLATE_LOWER_FIRST = 1 << 3,
    COLLATE_UPPER_FIRST = 1 << 4,
    COLLATE_NO_PUNCTUATION = 1 << 5,
    COLLATE_SEARCH = 1 << 6,
    COLLATE_FLAGS = (1 << 7) - 1,

    COLLATE_LOCALE_LIMIT = 64,
};

/* Rank of each ASCII character; 0 is ignored altogether. White space, then
   _-,;:!?.'"()[]{}@*\/&#% (all "punctuation" to ignorePunctuation), then
   `^+<=>|~$, the digits and the letters without their case. */
static const uint8_t ascii_rank[128] = {
     0,  0,  0,  0,  0,  0,  0,  0,  0,  1,  2,  3,  4,  5,  0,  0,
     0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
     6, 12, 16, 28, 38, 29, 27, 15, 17, 18, 24, 32,  9,  8, 14, 25,
    39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 11, 10, 33, 34, 35, 13,
    23, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
    64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 19, 26, 20, 31,  7,
    30, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
    64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 21, 36, 22, 37,  0,
};

/* A primary weight: an ASCII character's rank, with room after each for the
   characters that follow it, and beyond them every other letter by code
   point with room for the few that do not sort by it. */
#define RANK_SHIFT 21u
#define ASCII_PRIMARY(c, after) \
    (((uint32_t) ascii_rank[(uint8_t) (c)] << RANK_SHIFT) | (after))
#define LETTER_PRIMARY(c, after) \
    (UINT32_C(0x80000000) | ((uint32_t) (c) << 3) | (after))
#define LAST_PUNCTUATION_RANK 29u

enum { MARK_STROKE = 11, MARK_LIGATURE = 15 };

/* Lower-case letters that no decomposition relates to their neighbours.
   `after` places a letter of its own behind `base`; `mark` makes it an
   accented `base`; `second` is a ligature's other letter. */
static const struct {
    uint16_t character, base;
    uint8_t after, mark, second;
} related_letters[] = {
    { 0x00df, 's', 0, 0, 's' },
    { 0x00e6, 'a', 0, MARK_LIGATURE, 'e' },
    { 0x00f0, 'd', 1, 0, 0 },
    { 0x00f8, 'o', 0, MARK_STROKE, 0 },
    { 0x00fe, 'z', 2, 0, 0 },
    { 0x0111, 'd', 0, MARK_STROKE, 0 },
    { 0x0127, 'h', 0, MARK_STROKE, 0 },
    { 0x0131, 'i', 1, 0, 0 },
    { 0x0142, 'l', 0, MARK_STROKE, 0 },
    { 0x014b, 'n', 1, 0, 0 },
    { 0x0153, 'o', 0, MARK_LIGATURE, 'e' },
    { 0x0167, 't', 0, MARK_STROKE, 0 },
    { 0x0259, 'e', 1, 0, 0 },
    { 0x0292, 'z', 1, 0, 0 },
    { 0x03c2, 0x03c3, 0, 0, 0 },
    { 0x0452, 0x0434, 1, 0, 0 },
    { 0x0454, 0x0435, 1, 0, 0 },
    { 0x0455, 0x0437, 1, 0, 0 },
    { 0x0456, 0x0438, 1, 0, 0 },
    { 0x0458, 0x0438, 4, 0, 0 },
    { 0x0459, 0x043b, 1, 0, 0 },
    { 0x045a, 0x043d, 1, 0, 0 },
    { 0x045b, 0x0442, 1, 0, 0 },
    { 0x045f, 0x0446, 1, 0, 0 },
    { 0x0491, 0x0433, 1, 0, 0 },
};
enum { LAST_RELATED_LETTER = 0x0491 };

/* Cyrillic letters that a decomposition splits but alphabets do not. */
static const struct {
    uint16_t base, mark, letter;
    uint8_t after;
} composed_letters[] = {
    { 0x0438, 0x0306, 0x0438, 3 },
    { 0x0443, 0x0306, 0x0443, 1 },
    { 0x0456, 0x0308, 0x0438, 2 },
};

/* Ranges that do not hold letters, in order, and the ASCII character each
   follows; or RANGE_IGNORED or RANGE_MARK (a combining mark). */
enum { RANGE_IGNORED = 0, RANGE_MARK = 1, RANGE_LETTER = -1 };
static const struct {
    uint32_t first, last;
    uint8_t follows;
} character_ranges[] = {
    { 0x0080, 0x009f, RANGE_IGNORED },
    { 0x00a0, 0x00a0, ' ' },
    { 0x00a1, 0x00a1, '!' },
    { 0x00a2, 0x00a5, '$' },
    { 0x00a6, 0x00a6, '~' },
    { 0x00a7, 0x00a7, '%' },
    { 0x00a9, 0x00a9, '~' },
    { 0x00ab, 0x00ab, '"' },
    { 0x00ac, 0x00ac, '~' },
    { 0x00ad, 0x00ad, RANGE_IGNORED },
    { 0x00ae, 0x00b1, '~' },
    { 0x00b6, 0x00b7, '%' },
    { 0x00bb, 0x00bb, '"' },
    { 0x00bf, 0x00bf, '?' },
    { 0x00d7, 0x00d7, '~' },
    { 0x00f7, 0x00f7, '~' },
    { 0x0300, 0x036f, RANGE_MARK },
    { 0x0483, 0x0489, RANGE_MARK },
    { 0x0591, 0x05bd, RANGE_MARK },
    { 0x05bf, 0x05c7, RANGE_MARK },
    { 0x060c, 0x060c, ',' },
    { 0x061b, 0x061b, ';' },
    { 0x061f, 0x061f, '?' },
    { 0x064b, 0x065f, RANGE_MARK },
    { 0x0670, 0x0670, RANGE_MARK },
    { 0x1680, 0x1680, ' ' },
    { 0x1ab0, 0x1aff, RANGE_MARK },
    { 0x1dc0, 0x1dff, RANGE_MARK },
    { 0x2000, 0x200a, ' ' },
    { 0x200b, 0x200f, RANGE_IGNORED },
    { 0x2010, 0x2015, '-' },
    { 0x2016, 0x2017, '%' },
    { 0x2018, 0x201b, '\'' },
    { 0x201c, 0x201f, '"' },
    { 0x2020, 0x2027, '%' },
    { 0x2028, 0x2029, ' ' },
    { 0x202a, 0x202e, RANGE_IGNORED },
    { 0x202f, 0x202f, ' ' },
    { 0x2030, 0x2038, '%' },
    { 0x2039, 0x203a, '"' },
    { 0x203b, 0x2043, '%' },
    { 0x2044, 0x2044, '~' },
    { 0x2045, 0x205f, '%' },
    { 0x2060, 0x206f, RANGE_IGNORED },
    { 0x20a0, 0x20cf, '$' },
    { 0x20d0, 0x20ff, RANGE_MARK },
    { 0x2100, 0x2bff, '~' },
    { 0x2e00, 0x2e7f, '%' },
    { 0x3000, 0x3000, ' ' },
    { 0x3001, 0x3003, '%' },
    { 0x3004, 0x3004, '~' },
    { 0x3008, 0x3011, '%' },
    { 0x3012, 0x3013, '~' },
    { 0x3014, 0x301f, '%' },
    { 0x3020, 0x3020, '~' },
    { 0x3099, 0x309a, RANGE_MARK },
    { 0x30fb, 0x30fb, '%' },
    { 0x4dc0, 0x4dff, '~' },
    { 0xfe00, 0xfe0f, RANGE_IGNORED },
    { 0xfe20, 0xfe2f, RANGE_MARK },
    { 0xfeff, 0xfeff, RANGE_IGNORED },
    { 0x1f000, 0x1faff, '~' },
    { 0xe0000, 0xe01ef, RANGE_IGNORED },
};

#define COUNT_OF(table) (sizeof(table) / sizeof((table)[0]))

static int character_range(uint32_t c)
{
    size_t low = 0, high = COUNT_OF(character_ranges);
    while (low < high) {
        size_t middle = (low + high) / 2u;
        if (c < character_ranges[middle].first) high = middle;
        else if (c > character_ranges[middle].last) low = middle + 1u;
        else return character_ranges[middle].follows;
    }
    return RANGE_LETTER;
}

static uint32_t mark_weight(uint32_t c)
{
    static const uint8_t common[] = {
        /* U+0300: grave acute circumflex tilde macron overline breve dot
           diaeresis hook ring double-acute caron */
        2, 1, 4, 9, 14, 16, 3, 10, 7, 17, 6, 8, 5
    };
    if (c - 0x300u < sizeof(common)) return common[c - 0x300u];
    if (c == 0x327u) return 12;
    if (c == 0x328u) return 13;
    if (c == 0x338u) return MARK_STROKE;
    return 32u + c;
}

/* A string being compared: `bytes` when it is ASCII, else `wide`, its
   compatibility decomposition. `digits` are left of a number whose length
   was already reported; the `next_` members are a related letter's rest. */
typedef struct {
    const uint8_t *bytes;
    const uint32_t *wide;
    size_t length, at;
    size_t digits;
    uint32_t next_primary, next_mark;
    bool next_upper;
} CollationText;

/* `primary` is 0 for a combining mark, whose weight is `mark`. */
typedef struct {
    uint32_t primary, mark;
    bool upper;
} CollationElement;

static uint32_t text_character(const CollationText *text, size_t at)
{
    return text->wide != NULL ? text->wide[at] : text->bytes[at];
}

static bool text_digit(const CollationText *text, size_t at)
{
    return at < text->length && text_character(text, at) - '0' < 10u;
}

static void wide_element(CollationText *text, uint32_t c,
                         CollationElement *element)
{
    int range = character_range(c);
    if (range == RANGE_IGNORED) return;
    if (range == RANGE_MARK) {
        element->mark = mark_weight(c);
        return;
    }
    if (range != RANGE_LETTER) {
        element->primary = ASCII_PRIMARY(range, c);
        return;
    }
    uint32_t lower[LRE_CC_RES_LEN_MAX];
    if (lre_case_conv(lower, c, 1) == 1 && lower[0] != c) {
        c = lower[0];
        element->upper = true;
    } else if (c >= 0x30a1u && c <= 0x30f6u) {
        /* Katakana follows the hiragana of the same sound. */
        c -= 0x60u;
        element->upper = true;
    }
    if (text->at < text->length) {
        for (size_t i = 0; i < COUNT_OF(composed_letters); i++) {
            if (composed_letters[i].base != c
                || composed_letters[i].mark != text->wide[text->at]) continue;
            text->at++;
            element->primary = LETTER_PRIMARY(composed_letters[i].letter,
                                              composed_letters[i].after);
            return;
        }
    }
    element->primary = LETTER_PRIMARY(c, 0);
    if (c > LAST_RELATED_LETTER) return;
    for (size_t i = 0; i < COUNT_OF(related_letters); i++) {
        if (related_letters[i].character != c) continue;
        uint32_t base = related_letters[i].base;
        element->primary = base < 128u
            ? ASCII_PRIMARY(base, related_letters[i].after)
            : LETTER_PRIMARY(base, related_letters[i].after);
        text->next_mark = related_letters[i].mark;
        if (related_letters[i].second != 0)
            text->next_primary = ASCII_PRIMARY(related_letters[i].second, 0);
        text->next_upper = element->upper;
        return;
    }
}

/* The next element that some level looks at; false at the end. */
static bool next_element(CollationText *text, unsigned flags,
                         CollationElement *element)
{
    for (;;) {
        *element = (CollationElement) {0};
        if (text->next_mark != 0) {
            element->mark = text->next_mark;
            text->next_mark = 0;
            return true;
        }
        if (text->next_primary != 0) {
            element->primary = text->next_primary;
            element->upper = text->next_upper;
            text->next_primary = 0;
            return true;
        }
        if (text->at >= text->length) return false;
        if ((flags & COLLATE_NUMERIC) && text->digits == 0
            && text_digit(text, text->at)) {
            /* A number: how many digits it has without leading zeros, which
               decides between two of them, and then those digits. */
            while (text_digit(text, text->at)
                   && text_character(text, text->at) == '0') text->at++;
            while (text_digit(text, text->at + text->digits)) text->digits++;
            size_t limit = (1u << RANK_SHIFT) - 1u;
            element->primary = ASCII_PRIMARY('0',
                (uint32_t) (text->digits < limit ? text->digits : limit));
            return true;
        }
        if (text->digits != 0) text->digits--;
        uint32_t c = text_character(text, text->at++);
        if (c < 128u) {
            element->primary = ASCII_PRIMARY(c, 0);
            element->upper = c - 'A' < 26u;
        } else {
            wide_element(text, c, element);
        }
        if ((flags & COLLATE_NO_PUNCTUATION) && element->primary != 0
            && element->primary >> RANK_SHIFT <= LAST_PUNCTUATION_RANK)
            continue;
        if (element->primary != 0 || element->mark != 0) return true;
    }
}

typedef enum { LEVEL_LETTER, LEVEL_ACCENT, LEVEL_CASE } CollationLevel;

/* The next weight `level` sees; 0 at the end. */
static uint32_t next_weight(CollationText *text, unsigned flags,
                            CollationLevel level)
{
    CollationElement element;
    while (next_element(text, flags, &element)) {
        if (level == LEVEL_ACCENT)
            return element.primary != 0 ? 1u : 1u + element.mark;
        if (element.primary == 0) continue;
        if (level == LEVEL_LETTER) return element.primary;
        return element.upper == ((flags & COLLATE_UPPER_FIRST) != 0) ? 1u : 2u;
    }
    return 0;
}

static int compare_level(CollationText left, CollationText right,
                         unsigned flags, CollationLevel level)
{
    for (;;) {
        uint32_t a = next_weight(&left, flags, level);
        uint32_t b = next_weight(&right, flags, level);
        if (a != b) return a < b ? -1 : 1;
        if (a == 0) return 0;
    }
}

static void *collation_realloc(void *opaque, void *pointer, size_t size)
{
    return js_realloc_rt(opaque, pointer, size);
}

/* The normalized code points of `length` bytes of the engine's UTF-8 (whole
   sequences, lone surrogates as three bytes); the caller releases them with
   js_free. -1 with an exception pending. */
static int decompose(JSContext *context, const char *bytes, size_t length,
                     UnicodeNormalizationEnum form, uint32_t **result)
{
    *result = NULL;
    if (length == 0) return 0;
    if (length > INT32_MAX / sizeof(uint32_t)) {
        JS_ThrowOutOfMemory(context);
        return -1;
    }
    uint32_t *points = js_malloc(context, length * sizeof(*points));
    if (points == NULL) return -1;
    int count = 0;
    for (size_t at = 0; at < length;) {
        uint8_t lead = (uint8_t) bytes[at++];
        unsigned trailing = lead < 0x80u ? 0u : lead < 0xe0u ? 1u
            : lead < 0xf0u ? 2u : 3u;
        uint32_t c = trailing == 0 ? lead : lead & (0x3fu >> trailing);
        for (; trailing != 0 && at < length; trailing--)
            c = c << 6 | ((uint8_t) bytes[at++] & 0x3fu);
        points[count++] = c;
    }
    int normalized = unicode_normalize(result, points, count, form,
                                       JS_GetRuntime(context),
                                       collation_realloc);
    js_free(context, points);
    if (normalized < 0) JS_ThrowOutOfMemory(context);
    return normalized;
}

static bool text_is_ascii(const char *bytes, size_t length)
{
    for (size_t i = 0; i < length; i++)
        if ((uint8_t) bytes[i] >= 0x80u) return false;
    return true;
}

/* The next character outside ASCII that is not ignored; 0 at the end. */
static uint32_t next_variant(const uint32_t *points, int count,
                             unsigned flags, int *at)
{
    while (*at < count) {
        uint32_t c = points[(*at)++];
        int range = c < 0x80u ? RANGE_IGNORED : character_range(c);
        if (range == RANGE_IGNORED
            || (range > RANGE_MARK && (flags & COLLATE_NO_PUNCTUATION)
                && ascii_rank[range] <= LAST_PUNCTUATION_RANK)) continue;
        return c;
    }
    return 0;
}

/* Strings equal at every level can still differ in compatibility characters
   ("™" and "TM"), which follow their plain spelling. */
static bool compare_variants(JSContext *context, const char *left,
                             size_t left_length, const char *right,
                             size_t right_length, unsigned flags, int *order)
{
    uint32_t *a = NULL, *b = NULL;
    int a_count = decompose(context, left, left_length, UNICODE_NFD, &a);
    if (a_count < 0) return false;
    int b_count = decompose(context, right, right_length, UNICODE_NFD, &b);
    if (b_count < 0) {
        js_free(context, a);
        return false;
    }
    int a_at = 0, b_at = 0;
    uint32_t x, y;
    do {
        x = next_variant(a, a_count, flags, &a_at);
        y = next_variant(b, b_count, flags, &b_at);
    } while (x == y && x != 0);
    *order = x == y ? 0 : x < y ? -1 : 1;
    js_free(context, b);
    js_free(context, a);
    return true;
}

static bool text_open(JSContext *context, const char *bytes, size_t length,
                      CollationText *text, uint32_t **wide)
{
    *text = (CollationText) {
        .bytes = (const uint8_t *) bytes, .length = length
    };
    if (text_is_ascii(bytes, length)) return true;
    int count = decompose(context, bytes, length, UNICODE_NFKD, wide);
    if (count < 0) return false;
    text->wide = *wide;
    text->length = (size_t) count;
    return true;
}

/* -1, 0 or 1 in `order`; false with an exception pending. */
static bool collate(JSContext *context, const char *left, size_t left_length,
                    const char *right, size_t right_length, unsigned flags,
                    int *order)
{
    *order = 0;
    if (left_length == right_length && memcmp(left, right, left_length) == 0)
        return true;
    CollationText a, b;
    uint32_t *a_wide = NULL, *b_wide = NULL;
    bool ok = text_open(context, left, left_length, &a, &a_wide)
        && text_open(context, right, right_length, &b, &b_wide);
    if (ok) {
        bool wide = a.wide != NULL || b.wide != NULL;
        *order = compare_level(a, b, flags, LEVEL_LETTER);
        if (*order == 0 && wide && !(flags & COLLATE_NO_ACCENT))
            *order = compare_level(a, b, flags, LEVEL_ACCENT);
        if (*order == 0 && !(flags & COLLATE_NO_CASE))
            *order = compare_level(a, b, flags, LEVEL_CASE);
        if (*order == 0 && wide
            && !(flags & (COLLATE_NO_CASE | COLLATE_NO_ACCENT)))
            ok = compare_variants(context, left, left_length, right,
                                  right_length, flags, order);
    }
    js_free(context, a_wide);
    js_free(context, b_wide);
    return ok;
}

static JSValue collate_values(JSContext *context, JSValueConst left,
                              JSValueConst right, unsigned flags)
{
    size_t left_length, right_length;
    const char *a = JS_ToCStringLen(context, &left_length, left);
    if (a == NULL) return JS_EXCEPTION;
    const char *b = JS_ToCStringLen(context, &right_length, right);
    int order = 0;
    bool ok = b != NULL
        && collate(context, a, left_length, b, right_length, flags, &order);
    JS_FreeCString(context, a);
    if (b != NULL) JS_FreeCString(context, b);
    return ok ? JS_NewInt32(context, order) : JS_EXCEPTION;
}

/* Checks a language tag's shape and reads the sort settings of its Unicode
   extension ("en-u-kn-true"). An empty tag is the default locale. */
static bool read_locale_tag(const char *tag, size_t length, unsigned *flags)
{
    bool extension = false, numeric = false, case_first = false;
    char key = 0;
    size_t size = 0;
    for (size_t at = 0; at < length; at += size + 1u) {
        const char *subtag = tag + at;
        for (size = 0; at + size < length && subtag[size] != '-'; size++) {
            bool letter = (uint8_t) ((subtag[size] | 0x20) - 'a') < 26u;
            bool digit = (uint8_t) (subtag[size] - '0') < 10u;
            if (!letter && (at == 0 || !digit)) return false;
        }
        bool last = at + size == length;
        if (size == 0 || size > 8u || at + size + 1u == length
            || (at == 0 && (size == 1u || size == 4u))
            || (size == 1u && last)) return false;
        if (size == 1u) {
            extension = (subtag[0] | 0x20) == 'u';
            key = 0;
        } else if (extension && size == 2u) {
            /* Only the first of a repeated key counts. */
            key = (subtag[0] | 0x20) == 'k' ? (char) (subtag[1] | 0x20) : 0;
            bool *seen = key == 'n' ? &numeric : &case_first;
            if ((key != 'n' && key != 'f') || *seen) {
                key = 0;
            } else {
                *seen = true;
                if (key == 'n') *flags |= COLLATE_NUMERIC;
            }
        } else if (extension && size == 5u) {
            if (key == 'n' && strncasecmp(subtag, "false", size) == 0)
                *flags &= ~(unsigned) COLLATE_NUMERIC;
            else if (key == 'f' && strncasecmp(subtag, "upper", size) == 0)
                *flags |= COLLATE_UPPER_FIRST;
            else if (key == 'f' && strncasecmp(subtag, "lower", size) == 0)
                *flags |= COLLATE_LOWER_FIRST;
        }
    }
    return true;
}

static bool read_locale(JSContext *context, JSValueConst value, bool first,
                        unsigned *flags)
{
    if (!JS_IsString(value) && !JS_IsObject(value)) {
        JS_ThrowTypeError(context, "Incorrect locale information provided");
        return false;
    }
    size_t length;
    const char *tag = JS_ToCStringLen(context, &length, value);
    if (tag == NULL) return false;
    unsigned settings = 0;
    bool valid = read_locale_tag(tag, length, &settings);
    if (!valid)
        JS_ThrowRangeError(context, "Incorrect locale information provided");
    else if (first)
        *flags |= settings;
    JS_FreeCString(context, tag);
    return valid;
}

/* A locales argument: undefined, one tag, or a list of them of which the
   first is used. Every tag is checked. */
static bool read_locales(JSContext *context, JSValueConst locales,
                         unsigned *flags)
{
    if (JS_IsNull(locales) || JS_IsString(locales))
        return read_locale(context, locales, true, flags);
    if (!JS_IsObject(locales)) return true;
    JSValue length = JS_GetPropertyStr(context, locales, "length");
    if (JS_IsException(length)) return false;
    if (JS_IsUndefined(length)) {
        /* An Intl.Locale; other objects without a length are empty lists. */
        JSValue language = JS_GetPropertyStr(context, locales, "language");
        if (JS_IsException(language)) return false;
        bool locale = JS_IsString(language);
        JS_FreeValue(context, language);
        return !locale || read_locale(context, locales, true, flags);
    }
    int64_t count = 0;
    int converted = JS_ToInt64(context, &count, length);
    JS_FreeValue(context, length);
    if (converted < 0) return false;
    if (count > COLLATE_LOCALE_LIMIT) count = COLLATE_LOCALE_LIMIT;
    for (int64_t i = 0; i < count; i++) {
        JSValue tag = JS_GetPropertyUint32(context, locales, (uint32_t) i);
        if (JS_IsException(tag)) return false;
        bool ok = read_locale(context, tag, i == 0, flags);
        JS_FreeValue(context, tag);
        if (!ok) return false;
    }
    return true;
}

/* A string option that must be one of `names`, a NULL-terminated list: its
   index, -1 when it is absent, -2 with an exception pending. */
static int read_choice(JSContext *context, JSValueConst options,
                       const char *option, const char *const *names)
{
    JSValue value = JS_GetPropertyStr(context, options, option);
    if (JS_IsException(value)) return -2;
    if (JS_IsUndefined(value)) return -1;
    const char *text = JS_ToCString(context, value);
    JS_FreeValue(context, value);
    if (text == NULL) return -2;
    int chosen = 0;
    while (names[chosen] != NULL && strcmp(names[chosen], text) != 0) chosen++;
    if (names[chosen] == NULL) {
        JS_ThrowRangeError(context, "Value %s out of range for "
                           "Intl.Collator options property %s", text, option);
        chosen = -2;
    }
    JS_FreeCString(context, text);
    return chosen;
}

/* A boolean option: -1 when it is absent, -2 with an exception pending. */
static int read_switch(JSContext *context, JSValueConst options,
                       const char *option)
{
    JSValue value = JS_GetPropertyStr(context, options, option);
    if (JS_IsException(value)) return -2;
    int result = JS_IsUndefined(value) ? -1 : JS_ToBool(context, value) != 0;
    JS_FreeValue(context, value);
    return result;
}

static bool read_options(JSContext *context, JSValueConst options,
                         unsigned *flags)
{
    static const char *const usages[] = { "sort", "search", NULL };
    static const char *const cases[] = { "upper", "lower", "false", NULL };
    static const char *const sensitivities[] = {
        "base", "accent", "case", "variant", NULL
    };
    if (JS_IsNull(options)) {
        JS_ThrowTypeError(context, "Cannot convert null to object");
        return false;
    }
    /* undefined, or a primitive, whose wrapper has none of these. */
    if (!JS_IsObject(options)) return true;
    int choice = read_choice(context, options, "usage", usages);
    if (choice == -2) return false;
    if (choice == 1) *flags |= COLLATE_SEARCH;
    choice = read_switch(context, options, "numeric");
    if (choice == -2) return false;
    if (choice == 0) *flags &= ~(unsigned) COLLATE_NUMERIC;
    if (choice == 1) *flags |= COLLATE_NUMERIC;
    choice = read_choice(context, options, "caseFirst", cases);
    if (choice == -2) return false;
    if (choice >= 0)
        *flags &= ~(unsigned) (COLLATE_UPPER_FIRST | COLLATE_LOWER_FIRST);
    if (choice == 0) *flags |= COLLATE_UPPER_FIRST;
    if (choice == 1) *flags |= COLLATE_LOWER_FIRST;
    choice = read_choice(context, options, "sensitivity", sensitivities);
    if (choice == -2) return false;
    if (choice == 0) *flags |= COLLATE_NO_CASE | COLLATE_NO_ACCENT;
    if (choice == 1) *flags |= COLLATE_NO_CASE;
    if (choice == 2) *flags |= COLLATE_NO_ACCENT;
    choice = read_switch(context, options, "ignorePunctuation");
    if (choice == 1) *flags |= COLLATE_NO_PUNCTUATION;
    return choice != -2;
}

static JSValue js_locale_compare(JSContext *context, JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    if (JS_IsNull(this_value) || JS_IsUndefined(this_value))
        return JS_ThrowTypeError(context,
            "String.prototype.localeCompare called on null or undefined");
    if (argc <= 1) return collate_values(context, this_value, argv[0], 0);
    /* Both strings convert before the arguments that follow are read. */
    JSValue left = JS_ToString(context, this_value);
    if (JS_IsException(left)) return left;
    JSValue right = JS_ToString(context, argv[0]);
    JSValue result = JS_EXCEPTION;
    unsigned flags = 0;
    if (!JS_IsException(right) && read_locales(context, argv[1], &flags)
        && (argc == 2 || read_options(context, argv[2], &flags)))
        result = collate_values(context, left, right, flags);
    JS_FreeValue(context, right);
    JS_FreeValue(context, left);
    return result;
}

JSValue js_collation_settings(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    unsigned flags = 0;
    if (argc < 2) return JS_ThrowTypeError(context, "invalid collation");
    if (!read_locales(context, argv[0], &flags)
        || !read_options(context, argv[1], &flags)) return JS_EXCEPTION;
    return JS_NewInt32(context, (int32_t) flags);
}

JSValue js_collation_compare(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    int32_t flags = 0;
    if (argc < 3) return JS_ThrowTypeError(context, "invalid collation");
    if (JS_ToInt32(context, &flags, argv[2]) < 0) return JS_EXCEPTION;
    return collate_values(context, argv[0], argv[1],
                          (unsigned) flags & COLLATE_FLAGS);
}

bool js_collation_install(JSContext *realm)
{
    /* The realm's intrinsic prototype, not its global's String, which a
       frame's parent may already have written to. */
    JSValue text = JS_NewString(realm, "");
    if (JS_IsException(text)) return false;
    JSValue prototype = JS_GetPrototype(realm, text);
    JS_FreeValue(realm, text);
    if (JS_IsException(prototype)) return false;
    JSValue compare = JS_NewCFunction(realm, js_locale_compare,
                                      "localeCompare", 1);
    bool ok = !JS_IsException(compare)
        && JS_DefinePropertyValueStr(
               realm, prototype, "localeCompare", compare,
               JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE | JS_PROP_THROW) > 0;
    JS_FreeValue(realm, prototype);
    return ok;
}
