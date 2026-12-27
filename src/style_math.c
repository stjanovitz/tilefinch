/* CSS calc()/math expression parsing and evaluation, plus the base
   length parsers built on it.  Split out of style.c. */

#include "style_budget_category.h"
#include "style_internal.h"
#include "tilefinch_compiler.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>



uint32_t style_anchor_ident_hash(const char *name, size_t length)
{
    if (name == NULL || length == 0) return 0;
    uint32_t hash = style_fnv1a(STYLE_FNV1A_SEED, name, length, false);
    return hash == 0 ? 1u : hash;
}

uint32_t stylesheet_anchor_name_hash(const Stylesheet *sheet,
                                     uint8_t anchor_name_id)
{
    if (sheet == NULL || anchor_name_id == 0
        || anchor_name_id > sheet->anchor_name_count
        || sheet->anchor_name_hashes == NULL) return 0;
    return sheet->anchor_name_hashes[anchor_name_id - 1u];
}

/* One rlh in pixels, from the last root element that was resolved. */
static double style_root_line_height(const Stylesheet *sheet, int font_size)
{
    return sheet != NULL && sheet->root_line_height > 0
        ? sheet->root_line_height / 64.0 : font_size * 1.15;
}

/* One lh in pixels. Whoever resolves an element compares the count of reads
   to learn whether its own line height matters to its other values. */
static double style_line_height_unit(const Stylesheet *sheet)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL
        || sheet->resolve_scratch->line_height_basis <= 0)
        return STYLE_DEFAULT_FONT_PX * 1.15;
    ((Stylesheet *) sheet)->line_height_reads++;
    return sheet->resolve_scratch->line_height_basis / 64.0;
}

static bool style_math_intern_anchor_name(Stylesheet *sheet,
                                          const char *name, size_t length,
                                          uint8_t *id_out)
{
    if (sheet == NULL || sheet->budget == NULL || id_out == NULL
        || length < 3u || name[0] != '-' || name[1] != '-') return false;
    uint32_t hash = style_anchor_ident_hash(name, length);
    for (uint16_t i = 0; i < sheet->anchor_name_count; i++) {
        if (sheet->anchor_name_hashes[i] == hash) {
            *id_out = (uint8_t) (i + 1u);
            return true;
        }
    }
    if (sheet->anchor_name_count >= STYLE_ANCHOR_NAME_LIMIT) return false;
    if (sheet->anchor_name_count == sheet->anchor_name_capacity) {
        size_t capacity = sheet->anchor_name_capacity == 0
            ? 16u : (size_t) sheet->anchor_name_capacity * 2u;
        if (capacity > STYLE_ANCHOR_NAME_LIMIT)
            capacity = STYLE_ANCHOR_NAME_LIMIT;
        uint32_t *grown = budget_realloc(
            sheet->budget, sheet->anchor_name_hashes,
            capacity * sizeof(*grown));
        if (grown == NULL) return false;
        sheet->anchor_name_hashes = grown;
        sheet->anchor_name_capacity = (uint16_t) capacity;
    }
    sheet->anchor_name_hashes[sheet->anchor_name_count++] = hash;
    *id_out = (uint8_t) sheet->anchor_name_count;
    return true;
}

static bool style_math_parse_anchor_side(const char *t, size_t n,
                                         uint8_t *side_out)
{
    if (span_case_equal(t, n, "top")) *side_out = STYLE_ANCHOR_SIDE_TOP;
    else if (span_case_equal(t, n, "right")) *side_out = STYLE_ANCHOR_SIDE_RIGHT;
    else if (span_case_equal(t, n, "bottom")) *side_out = STYLE_ANCHOR_SIDE_BOTTOM;
    else if (span_case_equal(t, n, "left")) *side_out = STYLE_ANCHOR_SIDE_LEFT;
    else if (span_case_equal(t, n, "inside")) *side_out = STYLE_ANCHOR_SIDE_INSIDE;
    else if (span_case_equal(t, n, "outside")) *side_out = STYLE_ANCHOR_SIDE_OUTSIDE;
    else if (span_case_equal(t, n, "start")) *side_out = STYLE_ANCHOR_SIDE_START;
    else if (span_case_equal(t, n, "end")) *side_out = STYLE_ANCHOR_SIDE_END;
    else if (span_case_equal(t, n, "self-start")) *side_out = STYLE_ANCHOR_SIDE_SELF_START;
    else if (span_case_equal(t, n, "self-end")) *side_out = STYLE_ANCHOR_SIDE_SELF_END;
    else if (span_case_equal(t, n, "center")) *side_out = STYLE_ANCHOR_SIDE_CENTER;
    else return false;
    return true;
}

static bool style_math_parse_anchor_size_kw(const char *t, size_t n,
                                            uint8_t *size_out)
{
    if (span_case_equal(t, n, "width")) *size_out = STYLE_ANCHOR_SIZE_WIDTH;
    else if (span_case_equal(t, n, "height")) *size_out = STYLE_ANCHOR_SIZE_HEIGHT;
    else if (span_case_equal(t, n, "block")) *size_out = STYLE_ANCHOR_SIZE_BLOCK;
    else if (span_case_equal(t, n, "inline")) *size_out = STYLE_ANCHOR_SIZE_INLINE;
    else if (span_case_equal(t, n, "self-block")) *size_out = STYLE_ANCHOR_SIZE_SELF_BLOCK;
    else if (span_case_equal(t, n, "self-inline")) *size_out = STYLE_ANCHOR_SIZE_SELF_INLINE;
    else return false;
    return true;
}

static int style_math_parse_sum(StyleMathParser *parser);

static int style_math_fail(StyleMathParser *parser)
{
    parser->failed = true;
    return -1;
}

static void style_math_skip_space(StyleMathParser *parser)
{
    while (parser->at < parser->length
           && isspace((unsigned char) parser->text[parser->at])) {
        parser->at++;
    }
}

/* The next character after white space, NUL at the end. */
static char style_math_peek(StyleMathParser *parser)
{
    style_math_skip_space(parser);
    return parser->at < parser->length ? parser->text[parser->at] : '\0';
}

/* The identifier at the reading position, consumed. */
static const char *style_math_word(StyleMathParser *parser, size_t *length)
{
    const char *start = parser->text + parser->at;
    while (parser->at < parser->length
           && (isalnum((unsigned char) parser->text[parser->at])
               || parser->text[parser->at] == '-')) parser->at++;
    *length = (size_t) (parser->text + parser->at - start);
    return start;
}

/* The place of a word in a list of NUL-ended words that an empty one ends,
   or -1. */
static int style_word_index(const char *words, const char *text, size_t length)
{
    for (int i = 0; *words != '\0'; i++) {
        size_t size = strlen(words);
        if (size == length && strncasecmp(words, text, length) == 0) return i;
        words += size + 1u;
    }
    return -1;
}

/* Rounded to a fixed-point integer, kept within +/-limit; NaN is zero, as
   CSS has it for a whole calculation. */
static int32_t style_math_fixed(double value, double limit, double scale)
{
    if (isnan(value)) return 0;
    value = fmax(-limit, fmin(limit, value)) * scale;
    return (int32_t) (value < 0.0 ? value - 0.5 : value + 0.5);
}

static int32_t style_math_px_q8(double pixels)
{
    return style_math_fixed(pixels, STYLE_LENGTH_DIRECT_LIMIT, 256.0);
}

static int32_t style_math_q16(double number)
{
    return style_math_fixed(number, 32767.0, 65536.0);
}

/* A value known now takes the place of the operands it came from: they are
   the last nodes, `at` the first of them. */
static int style_math_fold(StyleMathParser *parser, size_t at, uint8_t type,
                           double a, double b)
{
    if (parser->failed || at >= STYLE_MATH_NODE_LIMIT)
        return style_math_fail(parser);
    parser->nodes[at] = (StyleMathNode) {
        .a = a, .b = b, .op = STYLE_MATH_NODE_VALUE, .type = type
    };
    parser->node_count = at + 1u;
    return (int) at;
}

/* An operation on lengths that waits for the basis of percentages or for an
   anchor. */
static int style_math_add_node(StyleMathParser *parser, StyleMathNode node)
{
    if (parser->failed || parser->node_count >= STYLE_MATH_NODE_LIMIT)
        return style_math_fail(parser);
    node.type = STYLE_MATH_TYPE_LENGTH;
    parser->nodes[parser->node_count] = node;
    return (int) parser->node_count++;
}

static bool style_math_folded(const StyleMathParser *parser, int index)
{
    return parser->nodes[index].op == STYLE_MATH_NODE_VALUE;
}

static double style_math_least(double a, double b)
{
    return isnan(a) || a < b ? a : b;
}

static double style_math_most(double a, double b)
{
    return isnan(a) || a > b ? a : b;
}

/* a + b, a - b, min(a, b) and max(a, b). */
static int style_math_binary(StyleMathParser *parser, uint8_t op,
                             int left, int right)
{
    if (left < 0 || right < 0) return -1;
    const StyleMathNode *a = &parser->nodes[left];
    const StyleMathNode *b = &parser->nodes[right];
    if (a->type != b->type) return style_math_fail(parser);
    bool sum = op == STYLE_MATH_NODE_ADD || op == STYLE_MATH_NODE_SUBTRACT;
    if (style_math_folded(parser, left) && style_math_folded(parser, right)
        && (sum || a->b == b->b)) {
        double sign = op == STYLE_MATH_NODE_SUBTRACT ? -1.0 : 1.0;
        return style_math_fold(
            parser, (size_t) left, a->type,
            sum ? a->a + sign * b->a
            : op == STYLE_MATH_NODE_MINIMUM ? style_math_least(a->a, b->a)
                                            : style_math_most(a->a, b->a),
            sum ? a->b + sign * b->b : a->b);
    }
    return style_math_add_node(parser, (StyleMathNode) {
        .op = op, .left = (uint8_t) left, .right = (uint8_t) right
    });
}

static int style_math_product(StyleMathParser *parser, int left, int right,
                              bool divide)
{
    if (left < 0 || right < 0) return -1;
    size_t at = (size_t) left;
    const StyleMathNode *value = &parser->nodes[left];
    const StyleMathNode *number = &parser->nodes[right];
    if (divide && value->type != STYLE_MATH_TYPE_NUMBER
        && value->type == number->type && style_math_folded(parser, left)
        && style_math_folded(parser, right)) {
        /* What two values of one unit give is a number. */
        bool percent = value->a == 0.0 && number->a == 0.0;
        if (!percent && (value->b != 0.0 || number->b != 0.0))
            return style_math_fail(parser);
        return style_math_fold(parser, at, STYLE_MATH_TYPE_NUMBER,
                               percent ? value->b / number->b
                                       : value->a / number->a, 0.0);
    }
    if (!divide && value->type == STYLE_MATH_TYPE_NUMBER) {
        const StyleMathNode *swap = value;
        value = number;
        number = swap;
        left = right;
    }
    if (number->type != STYLE_MATH_TYPE_NUMBER) return style_math_fail(parser);
    double scalar = number->a;
    if (style_math_folded(parser, left)) {
        double a = divide ? value->a / scalar : value->a * scalar;
        double b = value->b == 0.0 ? 0.0
            : divide ? value->b / scalar : value->b * scalar;
        return style_math_fold(parser, at, value->type, a, b);
    }
    return style_math_add_node(parser, (StyleMathNode) {
        .a = scalar, .left = (uint8_t) left,
        .op = divide ? STYLE_MATH_NODE_DIVIDE : STYLE_MATH_NODE_SCALE
    });
}

/* Reads one CSS <number-token> strictly within [parser->at, parser->length)
   without scanning past the slice or accepting hex / inf / nan forms. Digits
   past the precision of a double are dropped; a number too large for one is
   the largest there is. */
static bool style_math_read_number(StyleMathParser *parser, double *number)
{
    size_t at = parser->at, length = parser->length, used = 0;
    const char *text = parser->text;
    char buffer[64];
    int dropped = 0;
    bool digits = false, point = false, nonzero = false;
    if (at < length && (text[at] == '+' || text[at] == '-'))
        buffer[used++] = text[at++];
    for (; at < length; at++) {
        if (text[at] == '.' && !point && at + 1u < length
            && isdigit((unsigned char) text[at + 1u])) {
            point = true;
            continue;
        }
        if (!isdigit((unsigned char) text[at])) break;
        digits = true;
        if (!nonzero && text[at] == '0') {
            if (point && dropped > -9999) dropped--;
            continue;
        }
        nonzero = true;
        if (used < 40u) {
            buffer[used++] = text[at];
            if (point && dropped > -9999) dropped--;
        } else if (!point && dropped < 9999) {
            dropped++;
        }
    }
    if (!digits) return false;
    if (!nonzero) {
        buffer[used++] = '0';
        dropped = 0;
    }
    long exponent = dropped;
    if (at < length && (text[at] == 'e' || text[at] == 'E')) {
        size_t next = at + 1u;
        bool negative = next < length && text[next] == '-';
        if (next < length && (text[next] == '+' || text[next] == '-')) next++;
        if (next < length && isdigit((unsigned char) text[next])) {
            long given = 0;
            for (at = next; at < length && isdigit((unsigned char) text[at]);
                 at++)
                if (given < 99999) given = given * 10 + (text[at] - '0');
            exponent += negative ? -given : given;
        }
    }
    if (exponent == 0) buffer[used] = '\0';
    else snprintf(buffer + used, sizeof(buffer) - used, "e%ld", exponent);
    double value = strtod(buffer, NULL);
    *number = isfinite(value) ? value : copysign(DBL_MAX, value);
    parser->at = at;
    return true;
}

static int style_math_parse_anchor_fn(StyleMathParser *parser, bool is_size)
{
    uint8_t required_flag = is_size ? STYLE_MATH_ALLOW_ANCHOR_SIZE
                                    : STYLE_MATH_ALLOW_ANCHOR;
    if ((parser->allow_anchor & required_flag) == 0 || parser->sheet == NULL)
        return style_math_fail(parser);
    bool has_name = false;
    uint8_t name_id = 0;
    bool has_side_or_size = false;
    uint8_t side_or_size = is_size ? STYLE_ANCHOR_SIZE_AUTO : 0;
    double percent = 0.0;
    for (;;) {
        char c = style_math_peek(parser);
        if (c == ')' || c == ',') break;
        if (c == '-' && parser->at + 1u < parser->length
            && parser->text[parser->at + 1u] == '-') {
            size_t start = parser->at;
            while (parser->at < parser->length
                   && !isspace((unsigned char) parser->text[parser->at])
                   && parser->text[parser->at] != ','
                   && parser->text[parser->at] != ')') {
                parser->at++;
            }
            if (has_name || !style_math_intern_anchor_name(
                    (Stylesheet *) parser->sheet,
                    parser->text + start, parser->at - start, &name_id))
                return style_math_fail(parser);
            has_name = true;
            continue;
        }
        if (has_side_or_size) return style_math_fail(parser);
        has_side_or_size = true;
        if (!is_size && (isdigit((unsigned char) c) || c == '+' || c == '-'
                         || c == '.')) {
            if (!style_math_read_number(parser, &percent)
                || parser->at >= parser->length
                || parser->text[parser->at] != '%')
                return style_math_fail(parser);
            parser->at++;
            side_or_size = STYLE_ANCHOR_SIDE_PERCENT;
            continue;
        }
        size_t length = 0;
        const char *word = style_math_word(parser, &length);
        if (!(is_size
              ? style_math_parse_anchor_size_kw(word, length, &side_or_size)
              : style_math_parse_anchor_side(word, length, &side_or_size)))
            return style_math_fail(parser);
    }
    if (!is_size && !has_side_or_size) return style_math_fail(parser);
    int fallback = -1;
    if (parser->text[parser->at] == ',') {
        if (!has_side_or_size && !has_name) return style_math_fail(parser);
        parser->at++;
        fallback = style_math_parse_sum(parser);
        if (fallback < 0) return -1;
        const StyleMathNode *value = &parser->nodes[fallback];
        if (value->type != STYLE_MATH_TYPE_LENGTH) {
            if (value->type != STYLE_MATH_TYPE_NUMBER || value->a != 0.0)
                return style_math_fail(parser);
            fallback = style_math_fold(parser, (size_t) fallback,
                                       STYLE_MATH_TYPE_LENGTH, 0.0, 0.0);
        }
    }
    if (style_math_peek(parser) != ')') return style_math_fail(parser);
    parser->at++;
    return style_math_add_node(parser, (StyleMathNode) {
        .a = percent,
        .op = is_size ? STYLE_MATH_NODE_ANCHOR_SIZE : STYLE_MATH_NODE_ANCHOR,
        .left = fallback >= 0 ? (uint8_t) fallback : STYLE_MATH_NODE_LIMIT,
        .right = side_or_size, .third = name_id
    });
}

/* The screen has no cutout: the safe areas are zero, and any other
   environment variable has its fallback. */
static int style_math_parse_environment(StyleMathParser *parser)
{
    size_t length = 0, first = parser->node_count;
    (void) style_math_peek(parser);
    const char *name = style_math_word(parser, &length);
    bool safe_area = style_word_index(
        "safe-area-inset-top\0safe-area-inset-right\0"
        "safe-area-inset-bottom\0safe-area-inset-left\0", name, length) >= 0;
    int fallback = -1;
    if (style_math_peek(parser) == ',') {
        parser->at++;
        fallback = style_math_parse_sum(parser);
    }
    if (length == 0 || style_math_peek(parser) != ')'
        || (!safe_area && fallback < 0)) return style_math_fail(parser);
    parser->at++;
    return safe_area ? style_math_fold(parser, first, STYLE_MATH_TYPE_LENGTH,
                                       0.0, 0.0) : fallback;
}

enum {
    STYLE_MATH_CALC, STYLE_MATH_WEBKIT_CALC, STYLE_MATH_ENV,
    STYLE_MATH_ANCHOR, STYLE_MATH_ANCHOR_SIZE_OF,
    /* These take any number of arguments, two at a time. */
    STYLE_MATH_MIN, STYLE_MATH_MAX, STYLE_MATH_HYPOT,
    STYLE_MATH_CLAMP_OF, STYLE_MATH_PROGRESS,
    STYLE_MATH_ROUND, STYLE_MATH_MOD, STYLE_MATH_REM, STYLE_MATH_ATAN2,
    STYLE_MATH_POW, STYLE_MATH_LOG,
    STYLE_MATH_ABS, STYLE_MATH_SIGN,
    STYLE_MATH_SIN, STYLE_MATH_COS, STYLE_MATH_TAN,
    STYLE_MATH_ASIN, STYLE_MATH_ACOS, STYLE_MATH_ATAN,
    STYLE_MATH_SQRT, STYLE_MATH_EXP
};

enum { STYLE_ROUND_NEAREST, STYLE_ROUND_UP, STYLE_ROUND_DOWN, STYLE_ROUND_ZERO };

/* round() by one of the ways above, mod() and rem(). */
static double style_math_step(double value, double step, int function,
                              int strategy)
{
    if (function == STYLE_MATH_ABS) return fabs(value);
    if (function != STYLE_MATH_ROUND) {
        double rest = fmod(value, step);
        if (function == STYLE_MATH_REM || rest == 0.0
            || (rest < 0.0) == (step < 0.0)) return rest;
        return isinf(step) ? NAN : rest + step;
    }
    if (isinf(value) && !isinf(step)) return value;
    if (isinf(step) && !isinf(value))
        return strategy == STYLE_ROUND_UP && value > 0.0 ? INFINITY
            : strategy == STYLE_ROUND_DOWN && value < 0.0 ? -INFINITY : 0.0;
    step = fabs(step);
    value /= step;
    return step * (strategy == STYLE_ROUND_UP ? ceil(value)
                   : strategy == STYLE_ROUND_DOWN ? floor(value)
                   : strategy == STYLE_ROUND_ZERO ? trunc(value)
                   : floor(value + 0.5));
}

/* The functions of arguments that are known now. Percentages count as
   their number, which holds for the ones here whatever they are of. */
static int style_math_compute(StyleMathParser *parser, int function,
                              int strategy, const int *values, size_t count)
{
    double x[3] = {0.0, 1.0, 0.0};
    uint8_t type = parser->nodes[values[0]].type, result = type;
    bool pixels = false, percent = false;
    bool step = function == STYLE_MATH_ROUND || function == STYLE_MATH_MOD
        || function == STYLE_MATH_REM || function == STYLE_MATH_ABS;
    bool folded = true;
    for (size_t i = 0; i < count; i++) {
        const StyleMathNode *node = &parser->nodes[values[i]];
        if (node->type != type) return style_math_fail(parser);
        if (!style_math_folded(parser, values[i])) folded = false;
        pixels = pixels || node->a != 0.0;
        percent = percent || node->b != 0.0;
        x[i] = node->b != 0.0 ? node->b : node->a;
    }
    size_t wanted = function >= STYLE_MATH_ABS ? 1u
        : function == STYLE_MATH_PROGRESS ? 3u : 2u;
    bool number = type == STYLE_MATH_TYPE_NUMBER;
    if ((count != wanted && !(count == 1u && (function == STYLE_MATH_LOG
                || function == STYLE_MATH_HYPOT
                || (function == STYLE_MATH_ROUND && number)))))
        return style_math_fail(parser);
    if (!folded || (pixels && percent)) {
        if (!step) return style_math_fail(parser);
        return style_math_add_node(parser, (StyleMathNode) {
            .a = function, .op = STYLE_MATH_NODE_STEP,
            .left = (uint8_t) values[0],
            .right = (uint8_t) (count > 1u ? values[1] : STYLE_MATH_NODE_LIMIT),
            .third = (uint8_t) strategy
        });
    }
    if (function >= STYLE_MATH_SIN && function <= STYLE_MATH_TAN
        ? !number && type != STYLE_MATH_TYPE_ANGLE
        : !number && (function == STYLE_MATH_POW || function == STYLE_MATH_LOG
                      || function >= STYLE_MATH_ASIN))
        return style_math_fail(parser);
    double a = x[0], b = x[1], value = 0.0;
    switch (function) {
    case STYLE_MATH_HYPOT:
        value = count == 1u ? fabs(a) : hypot(a, b);
        break;
    case STYLE_MATH_PROGRESS:
        value = b == x[2] ? (a > b ? 1.0 : 0.0) : (a - b) / (x[2] - b);
        value = style_math_most(0.0, style_math_least(value, 1.0));
        result = STYLE_MATH_TYPE_NUMBER;
        break;
    case STYLE_MATH_ROUND:
    case STYLE_MATH_MOD:
    case STYLE_MATH_REM:
    case STYLE_MATH_ABS:
        value = style_math_step(a, b, function, strategy);
        break;
    case STYLE_MATH_SIGN:
        value = a > 0.0 ? 1.0 : a < 0.0 ? -1.0 : a;
        result = STYLE_MATH_TYPE_NUMBER;
        break;
    case STYLE_MATH_ATAN2:
        value = atan2(a, b);
        break;
    case STYLE_MATH_POW: value = pow(a, b); break;
    case STYLE_MATH_LOG:
        value = count == 1u ? log(a) : log(a) / log(b);
        break;
    case STYLE_MATH_SQRT: value = sqrt(a); break;
    case STYLE_MATH_EXP: value = exp(a); break;
    case STYLE_MATH_ASIN: value = asin(a); break;
    case STYLE_MATH_ACOS: value = acos(a); break;
    case STYLE_MATH_ATAN: value = atan(a); break;
    default:
        if (!number) a /= STYLE_RADIAN_DEGREES;
        result = STYLE_MATH_TYPE_NUMBER;
        value = function == STYLE_MATH_SIN ? sin(a)
            : function == STYLE_MATH_COS ? cos(a) : tan(a);
        break;
    }
    if (function == STYLE_MATH_ATAN2 || function == STYLE_MATH_ASIN
        || function == STYLE_MATH_ACOS || function == STYLE_MATH_ATAN) {
        value *= STYLE_RADIAN_DEGREES;
        result = STYLE_MATH_TYPE_ANGLE;
    }
    percent = percent && result == STYLE_MATH_TYPE_LENGTH;
    return style_math_fold(parser, (size_t) values[0], result,
                           percent ? 0.0 : value, percent ? value : 0.0);
}

static const char style_math_functions[] =
    "calc\0-webkit-calc\0env\0anchor\0anchor-size\0min\0max\0hypot\0"
    "clamp\0progress\0round\0mod\0rem\0atan2\0pow\0log\0abs\0sign\0"
    "sin\0cos\0tan\0asin\0acos\0atan\0sqrt\0exp\0";

bool style_math_function(const char *text, size_t length)
{
    const char *end = length == 0 ? NULL : memchr(text, '(', length);
    return end != NULL && style_word_index(style_math_functions, text,
                                           (size_t) (end - text)) >= 0;
}

static int style_math_parse_function(StyleMathParser *parser,
                                     const char *name, size_t name_length)
{
    int function = style_word_index(style_math_functions, name, name_length);
    if (function == STYLE_MATH_ENV) return style_math_parse_environment(parser);
    if (function == STYLE_MATH_ANCHOR
        || function == STYLE_MATH_ANCHOR_SIZE_OF)
        return style_math_parse_anchor_fn(
            parser, function == STYLE_MATH_ANCHOR_SIZE_OF);
    if (function < 0) return style_math_fail(parser);
    int values[3], strategy = STYLE_ROUND_NEAREST;
    size_t count = 0;
    for (;;) {
        /* clamp() may leave a bound out, and round() begins with how. */
        size_t start = parser->at, length = 0;
        (void) style_math_peek(parser);
        const char *word = style_math_word(parser, &length);
        char after = style_math_peek(parser);
        int value = -1;
        if (function == STYLE_MATH_CLAMP_OF && count != 1u
            && span_case_equal(word, length, "none")) {
            value = STYLE_MATH_NODE_LIMIT;
        } else if (function == STYLE_MATH_ROUND && count == 0 && after == ','
                   && strategy == STYLE_ROUND_NEAREST
                   && (strategy = style_word_index(
                           "nearest\0up\0down\0to-zero\0", word, length)) >= 0) {
            parser->at++;
            value = style_math_parse_sum(parser);
        } else {
            if (strategy < 0) strategy = STYLE_ROUND_NEAREST;
            parser->at = start;
            value = style_math_parse_sum(parser);
        }
        if (value < 0) return -1;
        if (count == 1u && function <= STYLE_MATH_MAX)
            values[0] = style_math_binary(
                parser, function == STYLE_MATH_MIN ? STYLE_MATH_NODE_MINIMUM
                                                   : STYLE_MATH_NODE_MAXIMUM,
                values[0], value);
        else if (count == 3u) return style_math_fail(parser);
        else values[count++] = value;
        if (count == 2u && function == STYLE_MATH_HYPOT) {
            values[0] = style_math_compute(parser, function, 0, values, 2u);
            count = 1u;
        }
        if (values[0] < 0) return -1;
        char c = style_math_peek(parser);
        if (c != ')' && (c != ',' || function <= STYLE_MATH_WEBKIT_CALC))
            return style_math_fail(parser);
        parser->at++;
        if (c == ')') break;
    }
    if (function <= STYLE_MATH_MAX) return values[0];
    if (function != STYLE_MATH_CLAMP_OF)
        return style_math_compute(parser, function, strategy, values, count);
    if (count != 3u) return style_math_fail(parser);
    /* A bound that is left out leaves min() or max(). */
    int low = values[0], preferred = values[1], high = values[2];
    if (high == STYLE_MATH_NODE_LIMIT)
        return low == STYLE_MATH_NODE_LIMIT ? preferred
            : style_math_binary(parser, STYLE_MATH_NODE_MAXIMUM, low,
                                preferred);
    if (low == STYLE_MATH_NODE_LIMIT)
        return style_math_binary(parser, STYLE_MATH_NODE_MINIMUM, preferred,
                                 high);
    const StyleMathNode *a = &parser->nodes[low];
    const StyleMathNode *v = &parser->nodes[preferred];
    const StyleMathNode *z = &parser->nodes[high];
    if (a->type != v->type || a->type != z->type)
        return style_math_fail(parser);
    if (style_math_folded(parser, low) && style_math_folded(parser, preferred)
        && style_math_folded(parser, high) && a->b == v->b && a->b == z->b)
        return style_math_fold(
            parser, (size_t) low, a->type,
            style_math_most(a->a, style_math_least(v->a, z->a)), a->b);
    return style_math_add_node(parser, (StyleMathNode) {
        .op = STYLE_MATH_NODE_CLAMP, .left = (uint8_t) low,
        .right = (uint8_t) preferred, .third = (uint8_t) high
    });
}

StyleMathBasis style_math_basis(const Stylesheet *sheet)
{
    const StyleResolveScratch *scratch =
        sheet == NULL ? NULL : sheet->resolve_scratch;
    StyleMathBasis basis = {STYLE_DEFAULT_FONT_PX, STYLE_DEFAULT_FONT_PX, 0,
                            0, 0};
    if (scratch != NULL && scratch->font_resolution_active) {
        if (scratch->font_resolution_inherited > 0)
            basis.em = scratch->font_resolution_inherited;
        if (scratch->font_resolution_root > 0)
            basis.rem = scratch->font_resolution_root;
    }
    basis.ch = scratch != NULL && scratch->font_ch_basis_active
        ? scratch->font_ch_basis : (basis.em + 1) / 2;
    if (sheet != NULL) {
        basis.viewport_width = sheet->viewport_width;
        basis.viewport_height = sheet->viewport_height;
    }
    return basis;
}

bool style_length_unit(const Stylesheet *sheet, const StyleMathBasis *basis,
                       const char *unit, size_t length, double *pixels)
{
    static const double fixed[] = {
        1.0, 16.0, 4.0 / 3.0, 96.0, 96.0 / 2.54, 96.0 / 25.4, 96.0 / 101.6
    };
    int index = style_word_index("px\0pc\0pt\0in\0cm\0mm\0q\0", unit, length);
    if (index >= 0) {
        *pixels = fixed[index];
        return true;
    }
    bool root = length > 2u && (unit[0] | 0x20) == 'r';
    index = style_word_index("em\0ic\0ex\0cap\0ch\0lh\0", unit + root,
                             length - root);
    if (index >= 0) {
        /* The fonts tell no height of x or of capitals: half an em is the
           fallback of CSS, and capitals are about 0.7 of one. */
        *pixels = (root ? basis->rem : basis->em)
            * (index < 2 ? 1.0 : index == 3 ? 0.7 : 0.5);
        if (index == 4 && !root) {
            *pixels = basis->ch;
            if (sheet != NULL && sheet->resolve_scratch != NULL
                && !sheet->resolve_scratch->font_ch_basis_active)
                sheet->resolve_scratch->font_ch_pending = true;
        } else if (index == 5) {
            *pixels = root ? style_root_line_height(sheet, basis->rem)
                           : style_line_height_unit(sheet);
        }
        return true;
    }
    int width = basis->viewport_width, height = basis->viewport_height;
    if (length > 2u && strncasecmp(unit, "cq", 2) == 0) {
        if (sheet == NULL) return false;
        ((Stylesheet *) sheet)->container_consults++;
        ((Stylesheet *) sheet)->container_units_used = true;
        StyleResolveScratch *scratch = sheet->resolve_scratch;
        if (scratch != NULL && !scratch->container_basis_resolved) {
            style_container_units_for_node(
                (Stylesheet *) sheet, scratch->resolution_node,
                scratch->resolution_pseudo);
        }
        if (scratch != NULL && scratch->container_basis_active) {
            width = scratch->container_inline_basis;
            height = scratch->container_block_basis;
        }
        unit += 2;
        length -= 2u;
    } else {
        /* The small, large and dynamic viewports are the one there is. */
        if (length > 2u && strchr("sldSLD", unit[0]) != NULL) {
            unit++;
            length--;
        }
        if (length < 2u || (unit[0] | 0x20) != 'v' || width <= 0
            || height <= 0) return false;
        unit++;
        length--;
    }
    index = style_word_index("w\0i\0h\0b\0min\0max\0", unit, length);
    if (index < 0) return false;
    *pixels = (index < 2 ? width : index < 4 ? height
               : (index == 4) == (width < height) ? width : height) / 100.0;
    return true;
}

static int style_math_parse_primary(StyleMathParser *parser)
{
    char c = style_math_peek(parser);
    if (c == '(') {
        parser->at++;
        int value = style_math_parse_sum(parser);
        if (style_math_peek(parser) != ')') return style_math_fail(parser);
        parser->at++;
        return value;
    }
    size_t first = parser->node_count, unit_length = 0;
    if (isalpha((unsigned char) c)
        || (c == '-' && parser->at + 1u < parser->length
            && isalpha((unsigned char) parser->text[parser->at + 1u]))) {
        const char *name = style_math_word(parser, &unit_length);
        if (parser->at < parser->length && parser->text[parser->at] == '(') {
            parser->at++;
            return style_math_parse_function(parser, name, unit_length);
        }
        static const double constants[] = {
            2.718281828459045, 3.141592653589793, INFINITY, -INFINITY, NAN
        };
        int constant = style_word_index("e\0pi\0infinity\0-infinity\0nan\0",
                                        name, unit_length);
        /* These words mean something in a function only. */
        if (constant < 0 || parser->nesting == 0)
            return style_math_fail(parser);
        return style_math_fold(parser, first, STYLE_MATH_TYPE_NUMBER,
                               constants[constant], 0.0);
    }
    if (!isdigit((unsigned char) c) && c != '.' && c != '-' && c != '+')
        return style_math_fail(parser);
    double number = 0.0, scale = 1.0;
    if (!style_math_read_number(parser, &number))
        return style_math_fail(parser);
    if (parser->at >= parser->length)
        return style_math_fold(parser, first, STYLE_MATH_TYPE_NUMBER, number,
                               0.0);
    if (parser->text[parser->at] == '%') {
        parser->at++;
        return style_math_fold(parser, first, STYLE_MATH_TYPE_LENGTH, 0.0,
                               number);
    }
    const char *unit = style_math_word(parser, &unit_length);
    uint8_t type = STYLE_MATH_TYPE_LENGTH;
    if (unit_length == 0) {
        type = STYLE_MATH_TYPE_NUMBER;
    } else if (!style_length_unit(parser->sheet, &parser->basis, unit,
                                  unit_length, &scale)) {
        type = STYLE_MATH_TYPE_ANGLE;
        if (!style_angle_unit_degrees(unit, unit_length, &scale)) {
            type = STYLE_MATH_TYPE_TIME;
            int index = style_word_index("ms\0s\0", unit, unit_length);
            if (index < 0) return style_math_fail(parser);
            if (index == 1) scale = 1000.0;
        }
    }
    return style_math_fold(parser, first, type, number * scale, 0.0);
}

static int style_math_parse_product(StyleMathParser *parser)
{
    int result = style_math_parse_primary(parser);
    for (;;) {
        char operation = style_math_peek(parser);
        if (result < 0 || (operation != '*' && operation != '/'))
            return result;
        parser->at++;
        result = style_math_product(
            parser, result, style_math_parse_primary(parser),
            operation == '/');
    }
}

static int style_math_parse_sum(StyleMathParser *parser)
{
    if (++parser->nesting > STYLE_MATH_NESTING_LIMIT)
        return style_math_fail(parser);
    int result = style_math_parse_product(parser);
    for (;;) {
        char operation = style_math_peek(parser);
        if (result < 0 || (operation != '+' && operation != '-')) break;
        /* Without white space around it the sign belongs to a number. */
        size_t at = parser->at++;
        if (at == 0 || !isspace((unsigned char) parser->text[at - 1u])
            || parser->at >= parser->length
            || !isspace((unsigned char) parser->text[parser->at]))
            return style_math_fail(parser);
        result = style_math_binary(
            parser, operation == '+' ? STYLE_MATH_NODE_ADD
                                     : STYLE_MATH_NODE_SUBTRACT,
            result, style_math_parse_product(parser));
    }
    parser->nesting--;
    return result;
}

/* A whole value is one component: a number, a dimension or a math
   function. Operators and bare parentheses belong inside a math function
   (`calc((1px + 2px) * 2)`), so `(1px)` and `1px + 2px` are not values. */
static int style_math_run(StyleMathParser *parser, const Stylesheet *sheet,
                          const char *text, size_t length,
                          const StyleMathBasis *basis, uint8_t allow_anchor)
{
    /* The nodes are left as they are: each is written before it is read. */
    parser->sheet = sheet;
    parser->text = text;
    parser->length = text == NULL ? 0 : length;
    parser->at = parser->node_count = 0;
    parser->nesting = 0;
    parser->basis = basis != NULL ? *basis : style_math_basis(sheet);
    parser->allow_anchor = allow_anchor;
    parser->failed = false;
    if (style_math_peek(parser) == '(') return -1;
    int root = style_math_parse_primary(parser);
    return root < 0 || style_math_peek(parser) != '\0'
        || parser->at != parser->length ? -1 : root;
}

/* The same for a length: a literal zero needs no unit. */
static int style_math_run_length(StyleMathParser *parser,
                                 const Stylesheet *sheet, const char *text,
                                 size_t length, const StyleMathBasis *basis,
                                 uint8_t allow_anchor)
{
    int root = style_math_run(parser, sheet, text, length, basis,
                              allow_anchor);
    if (root < 0) return -1;
    StyleMathNode *node = &parser->nodes[root];
    if (node->type == STYLE_MATH_TYPE_NUMBER && node->a == 0.0
        && memchr(text, '(', length) == NULL)
        node->type = STYLE_MATH_TYPE_LENGTH;
    return node->type == STYLE_MATH_TYPE_LENGTH ? root : -1;
}

bool style_math_scalar(const Stylesheet *sheet, const char *text,
                       size_t length, StyleMathType type, double *value)
{
    StyleMathParser parser;
    int root = style_math_run(&parser, sheet, text, length, NULL, 0);
    if (root < 0 || !style_math_folded(&parser, root)) return false;
    const StyleMathNode *node = &parser.nodes[root];
    bool percent = type == STYLE_MATH_TYPE_PERCENT;
    if (node->type != (percent ? STYLE_MATH_TYPE_LENGTH : type)
        || (percent && (node->a != 0.0
                        || (node->b == 0.0
                            && memchr(text, '%', length) == NULL))))
        return false;
    double number = percent ? node->b : node->a;
    *value = isnan(number) ? 0.0 : fmax(-1e15, fmin(1e15, number));
    return true;
}

bool style_math_length(const Stylesheet *sheet, const char *text,
                       size_t length, const StyleMathBasis *basis,
                       double *pixels, double *percent)
{
    StyleMathParser parser;
    int root = style_math_run_length(&parser, sheet, text, length, basis, 0);
    if (root < 0 || !style_math_folded(&parser, root)) return false;
    const StyleMathNode *node = &parser.nodes[root];
    if (percent != NULL) *percent = style_math_q16(node->b) / 65536.0;
    else if (node->b != 0.0) return false;
    const double limit = STYLE_LENGTH_DIRECT_LIMIT;
    *pixels = isnan(node->a) ? 0.0 : fmax(-limit, fmin(limit, node->a));
    return true;
}

size_t style_math_literal(const char *text, size_t length, bool number,
                          char *output, size_t capacity)
{
    static const char *const units[] = {"", "px", "deg", "ms", "%"};
    if (style_value_relative_units(text, length) != 0) return 0;
    StyleMathParser parser;
    int root = style_math_run(&parser, NULL, text, length, NULL, 0);
    if (root < 0 || !style_math_folded(&parser, root)) return 0;
    const StyleMathNode *node = &parser.nodes[root];
    if (node->type == STYLE_MATH_TYPE_NUMBER && !number) return 0;
    bool percent = node->b != 0.0;
    double value = percent ? node->b : node->a;
    /* What is out of a property's range is for its own parser to clamp. */
    if ((percent && node->a != 0.0) || !(value >= 0.0 && value < 1e9))
        return 0;
    int written = snprintf(output, capacity, "%.9g%s", value,
                           units[percent ? STYLE_MATH_TYPE_PERCENT
                                         : node->type]);
    return written < 0 || (size_t) written >= capacity ? 0 : (size_t) written;
}

static void style_math_emit(StyleMathCandidate *candidate, int depth,
                            StyleMathInstruction instruction)
{
    candidate->instructions[candidate->count++] = instruction;
    if (depth > candidate->stack_depth)
        candidate->stack_depth = (uint8_t) depth;
}

/* One instruction for each node, operands first, so that neither the
   program nor its stack outgrows the nodes. `depth` counts what the stack
   holds already. */
static void style_math_emit_node(const StyleMathParser *parser, int index,
                                 int depth, StyleMathCandidate *candidate)
{
    const StyleMathNode *node = &parser->nodes[index];
    if (node->op == STYLE_MATH_NODE_VALUE) {
        if (node->b != 0.0) candidate->has_percent = true;
        style_math_emit(candidate, depth + 1, (StyleMathInstruction) {
            .a = style_math_px_q8(node->a), .b = style_math_q16(node->b),
            .op = STYLE_MATH_PUSH_AFFINE
        });
        return;
    }
    if (node->left != STYLE_MATH_NODE_LIMIT)
        style_math_emit_node(parser, node->left, depth, candidate);
    if (node->op == STYLE_MATH_NODE_ANCHOR
        || node->op == STYLE_MATH_NODE_ANCHOR_SIZE) {
        candidate->has_anchor = true;
        style_math_emit(candidate, depth + 1, (StyleMathInstruction) {
            .a = style_math_q16(node->a),
            .op = node->op == STYLE_MATH_NODE_ANCHOR_SIZE
                ? STYLE_MATH_PUSH_ANCHOR_SIZE : STYLE_MATH_PUSH_ANCHOR,
            .reserved = {
                node->right, node->third,
                node->left != STYLE_MATH_NODE_LIMIT ? 1u : 0u
            }
        });
        return;
    }
    StyleMathInstruction instruction = {.op = STYLE_MATH_SCALE};
    if (node->op == STYLE_MATH_NODE_SCALE) {
        instruction.a = style_math_q16(node->a);
    } else if (node->op == STYLE_MATH_NODE_DIVIDE) {
        instruction.a = style_math_q16(node->a);
        if (instruction.a == 0)
            instruction.a = style_math_q16(copysign(INFINITY, node->a));
        else instruction.op = STYLE_MATH_DIVIDE;
    } else {
        if (node->right != STYLE_MATH_NODE_LIMIT)
            style_math_emit_node(parser, node->right, depth + 1, candidate);
        instruction.reserved[0] = (uint8_t) node->a;
        instruction.reserved[1] = node->third;
        if (node->op == STYLE_MATH_NODE_CLAMP)
            style_math_emit_node(parser, node->third, depth + 2, candidate);
        instruction.op = node->op == STYLE_MATH_NODE_ADD ? STYLE_MATH_ADD
            : node->op == STYLE_MATH_NODE_SUBTRACT ? STYLE_MATH_SUBTRACT
            : node->op == STYLE_MATH_NODE_MINIMUM ? STYLE_MATH_MINIMUM
            : node->op == STYLE_MATH_NODE_MAXIMUM ? STYLE_MATH_MAXIMUM
            : node->op == STYLE_MATH_NODE_STEP ? STYLE_MATH_STEP
                                                  : STYLE_MATH_CLAMP;
    }
    style_math_emit(candidate, 0, instruction);
}

bool style_math_used_length(const Stylesheet *sheet, const char *text,
                            size_t length, int reference, int *pixels)
{
    StyleMathParser parser;
    StyleMathCandidate candidate = {.count = 0};
    int root = style_math_run_length(&parser, sheet, text, length, NULL, 0);
    if (root < 0) return false;
    style_math_emit_node(&parser, root, 0, &candidate);
    return style_math_resolve_instructions(
        candidate.instructions, candidate.count, candidate.stack_depth,
        reference, pixels);
}

/* Media queries see the initial font and no cascade; Q8 keeps fractional
   thresholds instead of rounding a half-pixel boundary to an integer. */
bool style_math_resolve_media_length(const char *text, size_t length,
                                      int width, int height, int32_t *pixels_q8)
{
    StyleMathBasis basis = style_math_basis(NULL);
    basis.viewport_width = width;
    basis.viewport_height = height;
    double pixels = 0.0;
    if (pixels_q8 == NULL || !style_math_length(NULL, text, length, &basis,
                                                &pixels, NULL)) return false;
    *pixels_q8 = style_math_px_q8(pixels);
    return true;
}

bool style_parse_letter_spacing(const Stylesheet *sheet, const char *text,
                               size_t length, int16_t *fixed)
{
    double pixels;
    if (fixed == NULL || !style_math_length(sheet, text, length, NULL,
                                            &pixels, NULL)) return false;
    pixels = fmax(-128.0, fmin(127.0 + 63.0 / 64.0, pixels)) * 64.0;
    *fixed = (int16_t) (pixels < 0.0 ? pixels - 0.5 : pixels + 0.5);
    return true;
}

static bool style_math_scaled(int64_t value, int64_t scalar_q16,
                              int64_t *result)
{
    if (result == NULL || scalar_q16 > INT32_MAX
        || scalar_q16 < INT32_MIN) return false;
    /* Both operands are bounded to signed 32-bit values before this helper is
       called, so their product is representable in int64_t.  Keeping the
       multiply whole also avoids a division-by-zero branch for a zero scale. */
    *result = value * scalar_q16 / STYLE_MATH_Q16;
    return true;
}

static bool style_math_divided(int64_t value, int64_t divisor_q16,
                               int64_t *result)
{
    if (result == NULL || divisor_q16 == 0 || divisor_q16 > INT32_MAX
        || divisor_q16 < INT32_MIN) return false;
    /* A retained coefficient and a Q16 divisor are each signed 32-bit;
       multiplying the coefficient by Q16 therefore remains within int64_t. */
    *result = value * STYLE_MATH_Q16 / divisor_q16;
    return true;
}

static uint32_t style_math_hash(const StyleMathInstruction *instructions,
                                size_t count)
{
    return style_fnv1a(STYLE_FNV1A_SEED, instructions,
                       count * sizeof(*instructions), false);
}

static bool style_math_intern(Stylesheet *sheet,
                              const StyleMathCandidate *candidate,
                              StyleLength *value)
{
    if (sheet == NULL || candidate == NULL || value == NULL
        || candidate->count == 0 || candidate->count > UINT8_MAX) return false;
    uint32_t hash = style_math_hash(candidate->instructions,
                                    candidate->count);
    for (size_t i = 0; i < sheet->math_program_count; i++) {
        const StyleMathProgram *program = &sheet->math_programs[i];
        if (program->hash == hash && program->count == candidate->count
            && memcmp(sheet->math_instructions + program->first,
                      candidate->instructions,
                      candidate->count * sizeof(*candidate->instructions))
               == 0) {
            *value = STYLE_LENGTH_PROGRAM_TAG + (StyleLength) i;
            return true;
        }
    }
    if (sheet->math_program_count >= STYLE_MATH_PROGRAM_LIMIT
        || candidate->count > STYLE_MATH_INSTRUCTION_LIMIT
            - sheet->math_instruction_count) return false;
    size_t required_instructions = sheet->math_instruction_count
                                   + candidate->count;
    if (required_instructions > sheet->math_instruction_capacity) {
        size_t capacity = sheet->math_instruction_capacity == 0
                          ? 32 : sheet->math_instruction_capacity;
        while (capacity < required_instructions) capacity *= 2;
        if (capacity > STYLE_MATH_INSTRUCTION_LIMIT) {
            capacity = STYLE_MATH_INSTRUCTION_LIMIT;
        }
        StyleMathInstruction *instructions = budget_realloc(
            sheet->budget, sheet->math_instructions,
            capacity * sizeof(*instructions));
        if (instructions == NULL) return false;
        sheet->math_instructions = instructions;
        sheet->math_instruction_capacity = capacity;
    }
    if (sheet->math_program_count == sheet->math_program_capacity) {
        size_t capacity = sheet->math_program_capacity == 0
                          ? 16 : sheet->math_program_capacity * 2;
        if (capacity > STYLE_MATH_PROGRAM_LIMIT) {
            capacity = STYLE_MATH_PROGRAM_LIMIT;
        }
        StyleMathProgram *programs = budget_realloc(
            sheet->budget, sheet->math_programs,
            capacity * sizeof(*programs));
        if (programs == NULL) return false;
        sheet->math_programs = programs;
        sheet->math_program_capacity = capacity;
    }
    size_t first = sheet->math_instruction_count;
    memcpy(sheet->math_instructions + first, candidate->instructions,
           candidate->count * sizeof(*candidate->instructions));
    sheet->math_instruction_count += candidate->count;
    size_t index = sheet->math_program_count++;
    sheet->math_programs[index] = (StyleMathProgram) {
        .first = (uint16_t) first,
        .count = (uint8_t) candidate->count,
        .stack_depth = candidate->stack_depth,
        .hash = hash
    };
    sheet->math_pool_bytes =
        sheet->math_instruction_capacity * sizeof(*sheet->math_instructions)
        + sheet->math_program_capacity * sizeof(*sheet->math_programs);
    *value = STYLE_LENGTH_PROGRAM_TAG + (StyleLength) index;
    return true;
}

bool parse_style_length_flags(Stylesheet *sheet, const char *text,
                              size_t length, uint8_t allow_anchor,
                              StyleLength *value, bool *has_percent)
{
    if (value == NULL) return false;
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    struct StyleLongValue *mark = sheet == NULL ? NULL : sheet->long_values;
    const char *resolved = style_resolve_text(sheet, text, length, small);
    StyleMathParser parser;
    int root = resolved == NULL ? -1
        : style_math_run_length(&parser, sheet, resolved, strlen(resolved),
                                NULL, allow_anchor);
    style_long_values_end(sheet, mark);
    if (root < 0) return false;
    const StyleMathNode *node = &parser.nodes[root];
    if (node->op == STYLE_MATH_NODE_VALUE
        && !(allow_anchor & STYLE_LENGTH_KEEP_PROGRAM)) {
        int32_t pixels = style_math_px_q8(node->a);
        int32_t percent = style_math_q16(node->b);
        if (has_percent != NULL) *has_percent = percent != 0;
        if (percent == 0) {
            *value = (pixels < 0 ? pixels - 128 : pixels + 128) / 256;
            return true;
        }
        if (pixels == 0 && percent >= -STYLE_LENGTH_PERCENT_BIAS
            && percent < STYLE_LENGTH_PERCENT_BIAS) {
            *value = STYLE_LENGTH_PERCENT_TAG
                     + (StyleLength) (percent + STYLE_LENGTH_PERCENT_BIAS);
            return true;
        }
    }
    StyleMathCandidate candidate = {.count = 0};
    style_math_emit_node(&parser, root, 0, &candidate);
    if (has_percent != NULL) *has_percent = candidate.has_percent;
    if (!style_math_intern(sheet, &candidate, value)) return false;
    if (candidate.has_anchor && sheet != NULL) sheet->has_anchor_rules = true;
    return true;
}

bool parse_style_length(Stylesheet *sheet, const char *text,
                        size_t length, StyleLength *value,
                        bool *has_percent)
{
    return parse_style_length_flags(sheet, text, length, 0, value, has_percent);
}

/* Existing ComputedStyle percentage flags are useful both for percentage
   definiteness and for retaining the compact integer representation used by
   older callers.  Preserve that representation for an exact integral
   percentage; mixed expressions remain tagged program references. */
bool parse_dimension_length_flags(Stylesheet *sheet, const char *text,
                                  size_t length, uint8_t allow_anchor,
                                  StyleLength *value, bool *has_percent)
{
    bool percent = false;
    StyleLength parsed = 0;
    if (!parse_style_length_flags(sheet, text, length, allow_anchor,
                                  &parsed, &percent)) {
        return false;
    }
    if (percent && parsed >= STYLE_LENGTH_PERCENT_TAG
        && parsed <= STYLE_LENGTH_PERCENT_END) {
        int64_t q16 = (int64_t) parsed - STYLE_LENGTH_PERCENT_TAG
                      - STYLE_LENGTH_PERCENT_BIAS;
        if (q16 % STYLE_MATH_Q16 == 0) {
            parsed = (StyleLength) (q16 / STYLE_MATH_Q16);
        }
    }
    *value = parsed;
    if (has_percent != NULL) *has_percent = percent;
    return true;
}

bool parse_dimension_length(Stylesheet *sheet, const char *text,
                            size_t length, StyleLength *value,
                            bool *has_percent)
{
    return parse_dimension_length_flags(sheet, text, length, 0, value,
                                        has_percent);
}

bool style_parse_margin_length(const Stylesheet *sheet, const char *text,
                               size_t length, int *value, bool *percent)
{
    /* Plain lengths need no expression parser. */
    if (memchr(text, '(', length) == NULL && memchr(text, '%', length) == NULL) {
        *value = style_parse_length(sheet, text, length, INT_MIN, percent);
        return *value != INT_MIN;
    }
    StyleLength parsed = 0;
    if (!parse_dimension_length((Stylesheet *) sheet, text, length, &parsed,
                                percent)) return false;
    *value = parsed;
    /* What needs the containing width is marked as a percentage. */
    if (parsed > STYLE_LENGTH_DIRECT_LIMIT
        || parsed < -STYLE_LENGTH_DIRECT_LIMIT) *percent = true;
    if (*percent && sheet != NULL) ((Stylesheet *) sheet)->percent_margins = true;
    return true;
}

void style_math_restore(Stylesheet *sheet, size_t program_count,
                               size_t instruction_count)
{
    if (sheet == NULL) return;
    sheet->math_program_count = program_count;
    sheet->math_instruction_count = instruction_count;
}

bool style_keyword(const Stylesheet *sheet, const char *text,
                          size_t length, const char *keyword)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    return style_resolve_value(sheet, text, length, resolved, sizeof(resolved), 0)
           && strcmp(resolved, keyword) == 0;
}

static int64_t style_math_clamp_used(int64_t value)
{
    const int64_t limit = (int64_t) STYLE_LENGTH_DIRECT_LIMIT * 256;
    if (value > limit) return limit;
    if (value < -limit) return -limit;
    return value;
}

static int style_math_round_used(int64_t value)
{
    value = style_math_clamp_used(value);
    return (int) (value < 0 ? (value - 128) / 256
                            : (value + 128) / 256);
}

static TILEFINCH_OUT_OF_LINE bool style_math_resolve_instructions_anchor(
    const StyleMathInstruction *instructions, size_t count,
    uint8_t stack_depth, int reference,
    StyleAnchorLengthResolver resolver, void *resolver_opaque,
    int64_t *used_q8)
{
    if (instructions == NULL || used_q8 == NULL || count == 0
        || stack_depth == 0 || stack_depth > STYLE_MATH_STACK_LIMIT) {
        return false;
    }
    int64_t basis = reference;
    if (basis > STYLE_LENGTH_DIRECT_LIMIT) basis = STYLE_LENGTH_DIRECT_LIMIT;
    if (basis < -STYLE_LENGTH_DIRECT_LIMIT) {
        basis = -STYLE_LENGTH_DIRECT_LIMIT;
    }
    int64_t stack[STYLE_MATH_STACK_LIMIT];
    size_t depth = 0;
    for (size_t i = 0; i < count; i++) {
        const StyleMathInstruction *instruction = &instructions[i];
        if (instruction->op == STYLE_MATH_PUSH_AFFINE) {
            if (depth >= STYLE_MATH_STACK_LIMIT) return false;
            stack[depth++] = style_math_clamp_used(
                (int64_t) instruction->a
                + basis * instruction->b * 256
                  / (100 * STYLE_MATH_Q16));
            continue;
        }
        if (instruction->op == STYLE_MATH_PUSH_ANCHOR
            || instruction->op == STYLE_MATH_PUSH_ANCHOR_SIZE) {
            bool has_fallback = instruction->reserved[2] != 0;
            bool is_size = instruction->op == STYLE_MATH_PUSH_ANCHOR_SIZE;
            int64_t anchor_q8 = 0;
            bool resolved = resolver != NULL
                && resolver(resolver_opaque, is_size,
                            instruction->reserved[1],
                            instruction->reserved[0],
                            instruction->a, &anchor_q8);
            if (has_fallback) {
                if (depth < 1) return false;
                if (resolved) stack[depth - 1] = style_math_clamp_used(anchor_q8);
            } else {
                if (!resolved || depth >= STYLE_MATH_STACK_LIMIT) return false;
                stack[depth++] = style_math_clamp_used(anchor_q8);
            }
            continue;
        }
        if (instruction->op == STYLE_MATH_SCALE) {
            if (depth < 1) return false;
            int64_t scaled = 0;
            if (!style_math_scaled(stack[depth - 1], instruction->a,
                                   &scaled)) return false;
            stack[depth - 1] = style_math_clamp_used(scaled);
            continue;
        }
        if (instruction->op == STYLE_MATH_DIVIDE) {
            if (depth < 1) return false;
            int64_t divided = 0;
            if (!style_math_divided(stack[depth - 1], instruction->a,
                                    &divided)) return false;
            stack[depth - 1] = style_math_clamp_used(divided);
            continue;
        }
        if (instruction->op == STYLE_MATH_CLAMP) {
            if (depth < 3) return false;
            int64_t high = stack[--depth];
            int64_t preferred = stack[--depth];
            int64_t low = stack[depth - 1];
            int64_t result = preferred > high ? high : preferred;
            stack[depth - 1] = result < low ? low : result;
            continue;
        }
        if (instruction->op == STYLE_MATH_STEP) {
            int function = instruction->reserved[0];
            double step = 0.0;
            if (depth < (function == STYLE_MATH_ABS ? 1u : 2u)) return false;
            if (function != STYLE_MATH_ABS) step = (double) stack[--depth];
            double value = style_math_step((double) stack[depth - 1u], step,
                                           function, instruction->reserved[1]);
            const double limit = STYLE_LENGTH_DIRECT_LIMIT * 256.0;
            stack[depth - 1u] = style_math_fixed(value, limit, 1.0);
            continue;
        }
        if (depth < 2) return false;
        int64_t right = stack[--depth];
        int64_t left = stack[depth - 1];
        if (instruction->op == STYLE_MATH_ADD) {
            stack[depth - 1] = style_math_clamp_used(left + right);
        } else if (instruction->op == STYLE_MATH_SUBTRACT) {
            stack[depth - 1] = style_math_clamp_used(left - right);
        } else if (instruction->op == STYLE_MATH_MINIMUM) {
            stack[depth - 1] = left < right ? left : right;
        } else if (instruction->op == STYLE_MATH_MAXIMUM) {
            stack[depth - 1] = left > right ? left : right;
        } else {
            return false;
        }
    }
    if (depth != 1) return false;
    *used_q8 = stack[0];
    return true;
}

bool style_math_resolve_instructions(
    const StyleMathInstruction *instructions, size_t count,
    uint8_t stack_depth, int reference, int *pixels)
{
    int64_t used_q8 = 0;
    if (pixels == NULL
        || !style_math_resolve_instructions_anchor(
               instructions, count, stack_depth, reference, NULL, NULL,
               &used_q8)) return false;
    *pixels = style_math_round_used(used_q8);
    return true;
}

bool style_length_uses_anchor(const Stylesheet *sheet, StyleLength value)
{
    if (sheet == NULL || value < STYLE_LENGTH_PROGRAM_TAG
        || value > STYLE_LENGTH_PROGRAM_END) return false;
    size_t index = (size_t) (value - STYLE_LENGTH_PROGRAM_TAG);
    if (index >= sheet->math_program_count) return false;
    const StyleMathProgram *program = &sheet->math_programs[index];
    if ((size_t) program->first + program->count
        > sheet->math_instruction_count) return false;
    for (size_t i = 0; i < program->count; i++) {
        uint8_t op = sheet->math_instructions[program->first + i].op;
        if (op == STYLE_MATH_PUSH_ANCHOR || op == STYLE_MATH_PUSH_ANCHOR_SIZE)
            return true;
    }
    return false;
}

static bool style_length_used_q8(
    const Stylesheet *sheet, StyleLength value, int reference,
    StyleAnchorLengthResolver resolver, void *resolver_opaque,
    int64_t *used_q8)
{
    if (value == STYLE_LENGTH_NONE) return false;
    int64_t basis = reference;
    if (basis > STYLE_LENGTH_DIRECT_LIMIT) basis = STYLE_LENGTH_DIRECT_LIMIT;
    if (basis < -STYLE_LENGTH_DIRECT_LIMIT) {
        basis = -STYLE_LENGTH_DIRECT_LIMIT;
    }
    if (value < STYLE_LENGTH_PERCENT_TAG) {
        *used_q8 = (int64_t) value * 256;
        return true;
    }
    if (value <= STYLE_LENGTH_PERCENT_END) {
        int64_t percent_q16 = (int64_t) value
                              - STYLE_LENGTH_PERCENT_TAG
                              - STYLE_LENGTH_PERCENT_BIAS;
        *used_q8 = basis * percent_q16 * 256 / (100 * STYLE_MATH_Q16);
        return true;
    }
    if (value < STYLE_LENGTH_PROGRAM_TAG || value > STYLE_LENGTH_PROGRAM_END
        || sheet == NULL) return false;
    size_t index = (size_t) (value - STYLE_LENGTH_PROGRAM_TAG);
    if (index >= sheet->math_program_count) return false;
    const StyleMathProgram *program = &sheet->math_programs[index];
    if ((size_t) program->first + program->count
        > sheet->math_instruction_count || program->stack_depth == 0
        || program->stack_depth > STYLE_MATH_STACK_LIMIT) return false;
    return style_math_resolve_instructions_anchor(
        sheet->math_instructions + program->first, program->count,
        program->stack_depth, reference, resolver, resolver_opaque, used_q8);
}

bool style_length_resolve_anchor(
    const Stylesheet *sheet, StyleLength value, int reference,
    StyleAnchorLengthResolver resolver, void *resolver_opaque, int *pixels)
{
    if (pixels == NULL) return false;
    if (value < STYLE_LENGTH_PERCENT_TAG && value != STYLE_LENGTH_NONE) {
        *pixels = value;
        return true;
    }
    int64_t used_q8 = 0;
    if (!style_length_used_q8(sheet, value, reference, resolver,
                              resolver_opaque, &used_q8)) return false;
    *pixels = style_math_round_used(used_q8);
    return true;
}

int style_length_fraction(const Stylesheet *sheet, StyleLength value,
                          int reference)
{
    int64_t used_q8 = 0;
    if (value < STYLE_LENGTH_PERCENT_TAG
        || !style_length_used_q8(sheet, value, reference, NULL, NULL,
                                 &used_q8) || used_q8 <= 0) return 0;
    return (int) (used_q8 / 4
                  - (int64_t) style_math_round_used(used_q8) * 64);
}

bool style_length_resolve(const Stylesheet *sheet, StyleLength value,
                          int reference, int *pixels)
{
    return style_length_resolve_anchor(sheet, value, reference,
                                       NULL, NULL, pixels);
}

/* A math function as whole pixels, or as a whole percentage; a bare number
   counts as pixels. An expression that mixes the two is the caller's
   fallback: parse_style_length keeps it. */
static TILEFINCH_OUT_OF_LINE bool style_math_whole_length(
    const Stylesheet *sheet, const char *text, size_t length, double *value,
    bool *percent)
{
    double percentage = 0.0;
    if (!style_math_length(sheet, text, length, NULL, value, &percentage))
        return style_math_scalar(sheet, text, length, STYLE_MATH_TYPE_NUMBER,
                                 value);
    if (percentage == 0.0) return true;
    if (*value != 0.0) return false;
    *value = percentage;
    *percent = true;
    return true;
}

int style_parse_length(const Stylesheet *sheet, const char *text,
                       size_t length, int fallback, bool *percent)
{
    if (percent != NULL) *percent = false;
    char value[STYLE_MATH_SOURCE_CAPACITY];
    if (!style_resolve_value(sheet, text, length, value, sizeof(value), 0)) return fallback;
    size_t value_length = strlen(value);
    double number = 0.0;
    bool percentage = false;
    if (value_length > 1 && value[value_length - 1] == ')') {
        if (!style_math_whole_length(sheet, value, value_length, &number,
                                     &percentage)) return fallback;
    } else {
        char *end = NULL;
        double factor = 1.0;
        number = strtod(value, &end);
        if (end == value) return fallback;
        while (isspace((unsigned char) *end)) end++;
        percentage = strcmp(end, "%") == 0;
        StyleMathBasis basis = style_math_basis(sheet);
        if (*end != '\0' && !percentage
            && !style_length_unit(sheet, &basis, end, strlen(end), &factor))
            return fallback;
        number *= factor;
        if (!isfinite(number)) return fallback;
    }
    if (percent != NULL) *percent = percentage;
    number = fmax(-32767.0, fmin(32767.0, number));
    return (int) (number < 0.0 ? number - 0.5 : number + 0.5);
}
