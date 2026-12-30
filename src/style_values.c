/* CSS value micro-parsers: colors, images, backgrounds, transforms,
   box/border shorthands, fonts, grid tracks, and generated text.
   Split out of style.c. */

#include "style_budget_category.h"
#include "style_cssom.h"
#include "style_internal.h"
#include "tilefinch/integer_math.h"
#include "tilefinch/url.h"
#include "tilefinch_compiler.h"

#include <math.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

static bool transform_translation_parts(Stylesheet *sheet, const char *text,
    size_t length, double *pixels, double *percentage);

static int background_percent_offset(int percent, int offset)
{
    return STYLE_PERCENT_OFFSET_BASE + percent * STYLE_PERCENT_OFFSET_SPAN
        + offset + STYLE_PERCENT_OFFSET_LIMIT;
}

/* A percentage as a background size or position keeps it, with the pixels
   of a calc() beside it (style_percent_offset_split). False for pixels
   alone. */
static bool background_percentage(const Stylesheet *sheet, const char *text,
                                  size_t length, int *value)
{
    double pixels = 0.0, percentage = 0.0;
    /* As style_parse_margin_length does: the sheet is only written to by
       interning a program. */
    if (length == 0
        || !transform_translation_parts((Stylesheet *) sheet, text, length,
                                        &pixels, &percentage)
        || (percentage == 0.0 && text[length - 1u] != '%')) return false;
    int percent = (int) lround(fmax(-4095.0, fmin(4095.0, percentage)));
    int offset = (int) lround(fmax(-STYLE_PERCENT_OFFSET_LIMIT,
                                   fmin(STYLE_PERCENT_OFFSET_LIMIT, pixels)));
    if (offset != 0) {
        percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
        percent = background_percent_offset(percent, offset);
    }
    *value = percent;
    return true;
}

static bool style_parse_background_size_values(
    const Stylesheet *sheet, const char *text, size_t length,
    uint16_t *width, uint16_t *height, uint8_t *fit, uint8_t *size_flags)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *resolved = style_resolve_text(sheet, text, length, small);
    if (width == NULL || height == NULL || fit == NULL || size_flags == NULL || resolved == NULL) return false;
    const char *value = resolved;
    size_t value_length = strlen(value);
    trim(&value, &value_length);
    if (span_case_equal(value, value_length, "cover")) {
        *fit = 1;
        *size_flags = 0;
        return true;
    }
    if (span_case_equal(value, value_length, "contain")) {
        *fit = 2;
        *size_flags = 0;
        return true;
    }
    const char *parts[2] = {0};
    size_t part_lengths[2] = {0};
    size_t count = 0, cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(value, value_length, &cursor, &start,
                                      &end)) {
        if (count == 2) return false;
        parts[count] = value + start;
        part_lengths[count++] = end - start;
    }
    if (count == 0) return false;
    uint8_t flags = STYLE_BACKGROUND_SIZE_EXPLICIT;
    uint16_t dimensions[2] = {0};
    for (size_t i = 0; i < 2; i++) {
        if (i >= count
            || span_case_equal(parts[i], part_lengths[i], "auto")) {
            flags |= i == 0 ? STYLE_BACKGROUND_WIDTH_AUTO
                            : STYLE_BACKGROUND_HEIGHT_AUTO;
            continue;
        }
        int parsed = -1;
        bool percent = background_percentage(sheet, parts[i], part_lengths[i],
                                             &parsed);
        if (!percent)
            parsed = style_parse_length(sheet, parts[i], part_lengths[i], -1,
                                        NULL);
        if (parsed < 0) return false;
        if (parsed > UINT16_MAX) parsed = UINT16_MAX;
        dimensions[i] = (uint16_t) parsed;
        if (percent) {
            flags |= i == 0 ? STYLE_BACKGROUND_WIDTH_PERCENT
                            : STYLE_BACKGROUND_HEIGHT_PERCENT;
        }
    }
    *fit = 0;
    *width = dimensions[0];
    *height = dimensions[1];
    *size_flags = flags;
    return true;
}

static bool background_position_component(const Stylesheet *sheet,
                                          const char *text, size_t length,
                                          bool horizontal, int *percent)
{
    if (percent == NULL) return false;
    if (length == 6 && memcmp(text, "center", 6) == 0) {
        *percent = 50;
        return true;
    }
    if (horizontal && length == 4 && memcmp(text, "left", 4) == 0) {
        *percent = 0;
        return true;
    }
    if (horizontal && length == 5 && memcmp(text, "right", 5) == 0) {
        *percent = 100;
        return true;
    }
    if (!horizontal && length == 3 && memcmp(text, "top", 3) == 0) {
        *percent = 0;
        return true;
    }
    if (!horizontal && length == 6 && memcmp(text, "bottom", 6) == 0) {
        *percent = 100;
        return true;
    }
    return background_percentage(sheet, text, length, percent);
}

static bool background_position_pixel_component(
    const Stylesheet *sheet, const char *text, size_t length, int *pixels)
{
    trim(&text, &length);
    /* `0%` is dimensionally equal to zero pixels, but its authored unit must
       not switch the other axis from percentage alignment to sprite pixels. */
    if (pixels == NULL || background_percentage(sheet, text, length, pixels))
        return false;
    bool percent = false;
    int parsed = style_parse_length(sheet, text, length, INT_MIN, &percent);
    if (parsed == INT_MIN || percent) return false;
    *pixels = parsed;
    if (*pixels > INT16_MAX) *pixels = INT16_MAX;
    if (*pixels < INT16_MIN) *pixels = INT16_MIN;
    return true;
}

/* `edges` receives which axes hold pixels when they differ; without it the
   pixels of a mixed pair are kept as an offset from 0%, and an offset too
   large for that aligns the other axis to its start. */
static bool background_position_axes(const Stylesheet *sheet,
                                     const char *text, size_t length,
                                     ComputedStyle *style, uint8_t *edges)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *resolved = style_resolve_text(sheet, text, length, small);
    if (style == NULL || resolved == NULL) return false;
    const char *parts[2] = {0};
    size_t part_lengths[2] = {0};
    size_t count = 0, cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(resolved, strlen(resolved), &cursor,
                                      &start, &end)) {
        if (count == 2) return false;
        parts[count] = resolved + start;
        part_lengths[count++] = end - start;
    }
    if (count == 0) return false;
    /* Sprite sheets crop with device-pixel offsets (0px -1323px); detect
       any px component and record exact pixels instead of percentages. */
    bool pixel_mode = false;
    int pixel_values[2] = {0, 0};
    bool pixel_components[2] = {false, false};
    for (size_t i = 0; i < count; i++) {
        pixel_components[i] = background_position_pixel_component(
            sheet, parts[i], part_lengths[i], &pixel_values[i]);
        if (pixel_components[i]) {
            pixel_mode = true;
        }
    }
    /* One pixel axis beside a percentage or keyword. Zero is the same place
       in either unit, so most pairs still share one. */
    int other = 50;
    size_t pixel_axis = pixel_components[0] ? 0u : 1u;
    if (pixel_mode
        && (edges != NULL
            || abs(pixel_values[pixel_axis]) <= STYLE_PERCENT_OFFSET_LIMIT)
        && !(pixel_components[0] && pixel_components[1])
        && (count == 1
            || background_position_component(
                   sheet, parts[1u - pixel_axis], part_lengths[1u - pixel_axis],
                   pixel_axis == 1u, &other))
        && other != 0) {
        int axes[2] = {other, other};
        axes[pixel_axis] = pixel_values[pixel_axis];
        if (edges == NULL && axes[pixel_axis] != 0)
            axes[pixel_axis] =
                background_percent_offset(0, axes[pixel_axis]);
        style->background_position_x = (int16_t) axes[0];
        style->background_position_y = (int16_t) axes[1];
        if (edges != NULL && pixel_values[pixel_axis] != 0)
            *edges = pixel_axis == 0 ? STYLE_PAINT_POSITION_X_PIXELS
                                     : STYLE_PAINT_POSITION_Y_PIXELS;
        return true;
    }
    if (pixel_mode) {
        long values[2] = {0, 0};
        for (size_t i = 0; i < count; i++) {
            if (pixel_components[i]) values[i] = pixel_values[i];
            /* Keyword/percent components in a pixel pair resolve to the
               axis origin, which matches the sprite idiom (left/top). */
        }
        style->background_position_x = (int16_t) values[0];
        style->background_position_y = (int16_t) (count > 1 ? values[1] : 0);
        style->background_size_flags |= STYLE_BACKGROUND_POSITION_PIXELS;
        return true;
    }
    int x = 50, y = 50;
    bool first_vertical = (part_lengths[0] == 3
                           && memcmp(parts[0], "top", 3) == 0)
        || (part_lengths[0] == 6
            && memcmp(parts[0], "bottom", 6) == 0);
    /* `center right`: the keyword that names its axis decides. */
    if (count == 2 && ((part_lengths[1] == 4
                        && memcmp(parts[1], "left", 4) == 0)
                       || (part_lengths[1] == 5
                           && memcmp(parts[1], "right", 5) == 0)))
        first_vertical = true;
    if (count == 1) {
        if (first_vertical) {
            if (!background_position_component(
                    sheet, parts[0], part_lengths[0], false, &y)) return false;
        } else if (!background_position_component(
                       sheet, parts[0], part_lengths[0], true, &x)) return false;
    } else if (first_vertical) {
        if (!background_position_component(
                sheet, parts[0], part_lengths[0], false, &y)
            || !background_position_component(
                sheet, parts[1], part_lengths[1], true, &x)) return false;
    } else if (!background_position_component(
                   sheet, parts[0], part_lengths[0], true, &x)
               || !background_position_component(
                   sheet, parts[1], part_lengths[1], false, &y)) return false;
    style->background_position_x = (int16_t) x;
    style->background_position_y = (int16_t) y;
    return true;
}

static size_t transform_arguments(const char *text, size_t length,
                                  const char **parts, size_t *part_lengths,
                                  size_t capacity)
{
    size_t count = 0, start = 0;
    unsigned depth = 0;
    for (size_t i = 0; i <= length; i++) {
        char c = i < length ? text[i] : ',';
        if (c == '(') depth++;
        else if (c == ')' && depth != 0) depth--;
        bool separator = depth == 0
            && (c == ',' || isspace((unsigned char) c));
        if (!separator) continue;
        size_t end = i;
        while (start < end && isspace((unsigned char) text[start])) start++;
        while (end > start && isspace((unsigned char) text[end - 1])) end--;
        if (end > start) {
            if (count >= capacity) return capacity + 1;
            parts[count] = text + start;
            part_lengths[count++] = end - start;
        }
        start = i + 1;
    }
    return count;
}

/* A number a math function gives: scale(calc(1 - var(--filled))). */
bool style_number_function_parse(const char *text, size_t length,
                                 double *number)
{
    return text != NULL && memchr(text, '(', length) != NULL
        && style_math_scalar(NULL, text, length, STYLE_MATH_TYPE_NUMBER,
                             number);
}

bool style_parse_number_or_percent(const char *text, size_t length,
                                   double *number)
{
    if (style_math_scalar(NULL, text, length, STYLE_MATH_TYPE_NUMBER, number))
        return true;
    if (!style_math_scalar(NULL, text, length, STYLE_MATH_TYPE_PERCENT,
                           number)) return false;
    *number /= 100.0;
    return true;
}

unsigned style_value_relative_units(const char *value, size_t length)
{
    unsigned units = 0;
    for (size_t i = 1; i < length; i++) {
        unsigned char before = (unsigned char) value[i - 1u];
        if (!isalpha((unsigned char) value[i])
            || !(isdigit(before) || before == '.')) continue;
        size_t start = i;
        while (i < length && isalpha((unsigned char) value[i])) i++;
        unsigned char after = i < length ? (unsigned char) value[i] : 0;
        size_t size = i - start;
        if (size < 2u || isdigit(after) || after == '-' || after == '_'
            || after >= 0x80u) continue;
        const char *unit = value + start;
        if (strncasecmp(unit, "cq", 2) == 0) {
            if ((size == 3u && strchr("wWhHiIbB", unit[2]) != NULL)
                || span_case_equal(unit, size, "cqmin")
                || span_case_equal(unit, size, "cqmax"))
                units |= STYLE_UNITS_CONTAINER;
            continue;
        }
        if (size > 2u && (*unit | 0x20) == 'r') {
            unit++;
            size--;
        }
        if (span_case_equal(unit, size, "ch")) units |= STYLE_UNITS_CH;
        else if (span_case_equal(unit, size, "em")
                 || span_case_equal(unit, size, "ex")
                 || span_case_equal(unit, size, "ic")
                 || span_case_equal(unit, size, "lh")
                 || span_case_equal(unit, size, "cap"))
            units |= STYLE_UNITS_FONT;
    }
    return units;
}

bool style_angle_unit_degrees(const char *unit, size_t length, double *scale)
{
    static const struct {
        const char *name;
        double degrees;
    } units[] = {
        {"deg", 1.0}, {"grad", 0.9}, {"rad", 57.29577951308232},
        {"turn", 360.0}
    };
    for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); i++) {
        if (span_case_equal(unit, length, units[i].name)) {
            *scale = units[i].degrees;
            return true;
        }
    }
    return false;
}

bool style_parse_angle_degrees(const char *text, size_t length,
                               bool unitless_zero, double *degrees)
{
    if (style_math_scalar(NULL, text, length, STYLE_MATH_TYPE_ANGLE, degrees))
        return true;
    return unitless_zero && length != 0 && memchr(text, '(', length) == NULL
        && style_math_scalar(NULL, text, length, STYLE_MATH_TYPE_NUMBER,
                             degrees) && *degrees == 0.0;
}

static bool transform_angle_degrees(const char *text, size_t length,
                                     double *degrees)
{
    double angle = 0.0;
    if (!style_parse_angle_degrees(text, length, true, &angle)) return false;
    *degrees = fmod(angle, 360.0);
    return true;
}

static bool transform_skew_number(const char *text, size_t length,
                                  double *shear)
{
    double angle = 0.0;
    if (!style_parse_angle_degrees(text, length, true, &angle)
        || fabs(angle) > 75.0) return false;
    *shear = tan(angle * 0.017453292519943295);
    return true;
}

/* A translation as a pixel and a percentage part; calc() may mix them. */
static bool transform_translation_parts(Stylesheet *sheet, const char *text,
    size_t length, double *pixels, double *percentage)
{
    /* min() and max() of both bend: only a sum has two parts. */
    return style_math_length(sheet, text, length, NULL, pixels, percentage);
}

/* One axis of the finished translation: an integer of either unit, or a
   length program for a mix or a fraction of a percent. */
static void transform_store_translation(Stylesheet *sheet, double pixels,
    double percentage, StyleLength *value, bool *percent)
{
    bool fraction = fabs(percentage - round(percentage)) > 0.0005;
    if (fabs(percentage) > 0.000001 && (fraction || fabs(pixels) > 0.000001)) {
        char text[64];
        bool relative = false;
        int length = snprintf(text, sizeof(text), "calc(%.3f%% + %.2fpx)",
                              percentage, pixels);
        *percent = false;
        if (length > 0 && (size_t) length < sizeof(text)
            && parse_style_length(sheet, text, (size_t) length, value,
                                  &relative)) return;
    }
    *percent = fabs(percentage) > 0.000001;
    double final = *percent ? percentage : pixels;
    double limit = *percent ? 32767.0 : STYLE_LENGTH_DIRECT_LIMIT;
    if (final < -limit) final = -limit;
    if (final > limit) final = limit;
    *value = (int) (final < 0 ? final - 0.5 : final + 0.5);
}

unsigned style_word_set(const char *text, size_t length, const char *words)
{
    unsigned set = 0;
    size_t cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(text, length, &cursor, &start, &end)) {
        unsigned bit = 1u;
        const char *word = words;
        for (;; bit <<= 1, word++) {
            size_t size = strcspn(word, "|");
            if (size == end - start
                && strncasecmp(word, text + start, size) == 0) break;
            word += size;
            if (*word == '\0') return 0;
        }
        if ((set & bit) != 0) return 0;
        set |= bit;
    }
    return set;
}

bool style_is_identifier(const char *text, size_t length)
{
    size_t first = length != 0 && text[0] == '-';
    if (length == first || isdigit((unsigned char) text[first])) return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char) text[i];
        if (c == '\\') i++;
        else if (!isalnum(c) && c != '-' && c != '_' && c < 0x80u)
            return false;
    }
    return true;
}

bool style_names_image_function(const char *text, size_t length)
{
    const char *open = memchr(text, '(', length);
    if (open == NULL) return false;
    length = (size_t) (open - text);
    if (length > 8u && strncasecmp(text, "-webkit-", 8) == 0) {
        text += 8;
        length -= 8u;
    }
    return length != 0 && *text != '-' && ((length >= 8u
            && strncasecmp(open - 8, "gradient", 8) == 0)
        || style_word_set(text, length,
                          "url|image-set|cross-fade|image|element|paint")
            != 0);
}

__attribute__((noinline))
bool style_transform_valid(const Stylesheet *sheet, const char *value)
{
    static const char names[4][10] = {"translate", "scale", "rotate", "skew"};
    static const char solid[] = {'l', 'n', 'a', 'a'};
    for (const char *at = value;;) {
        while (isspace((unsigned char) *at)) at++;
        if (*at == '\0') return true;
        const char *name = at;
        while (isalnum((unsigned char) *at)) at++;
        size_t name_length = (size_t) (at - name);
        if (name_length == 0 || *at != '(') return false;
        const char *arguments = ++at;
        for (unsigned depth = 1; ; at++) {
            if (*at == '\0') return false;
            if (*at == '(') depth++;
            else if (*at == ')' && --depth == 0) break;
        }
        const char *parts[16];
        size_t lengths[16];
        size_t count = transform_arguments(
            arguments, (size_t) (at++ - arguments), parts, lengths, 16);
        size_t least = 1, most = 1;
        char kind = 'l';
        if (span_case_equal(name, name_length, "matrix")) {
            least = most = 6;
            kind = 'n';
        } else if (span_case_equal(name, name_length, "matrix3d")) {
            least = most = 16;
            kind = 'n';
        } else if (span_case_equal(name, name_length, "perspective")) {
            if (count == 1u && span_case_equal(parts[0], lengths[0], "none"))
                continue;
        } else {
            unsigned i = 0;
            size_t stem = 0;
            for (; i < 4u; i++) {
                stem = strlen(names[i]);
                if (name_length >= stem
                    && strncasecmp(name, names[i], stem) == 0) break;
            }
            if (i == 4u) return false;
            kind = solid[i];
            size_t rest = name_length - stem;
            char axis = (char) (name[stem] | 0x20);
            if (rest == 0) {
                if (i != 2u) most = 2;
            } else if (rest == 2u && i != 3u
                       && strncasecmp(name + stem, "3d", 2) == 0) {
                least = most = i == 2u ? 4u : 3u;
            } else if (rest != 1u || axis < 'x'
                       || axis > (i == 3u ? 'y' : 'z')) {
                return false;
            }
        }
        if (count < least || count > most) return false;
        for (size_t i = 0; i < count; i++) {
            /* Math of the wrong kind is found when it is worked out. */
            if (memchr(parts[i], '(', lengths[i]) != NULL) continue;
            double number = 0.0;
            bool percent = false;
            char want = kind == 'a' && count == 4u && i != 3u ? 'n' : kind;
            if (want == 'l'
                    ? style_parse_length(sheet, parts[i], lengths[i], INT_MIN,
                                         &percent) == INT_MIN
                : want == 'n'
                    ? !style_parse_number_or_percent(parts[i], lengths[i],
                                                     &number)
                    : !style_parse_angle_degrees(parts[i], lengths[i], true,
                                                 &number)) return false;
        }
    }
}

static void transform_multiply(double m[3][3], const double by[3][3])
{
    double product[3][3];
    for (unsigned row = 0; row < 3; row++)
        for (unsigned column = 0; column < 3; column++)
            product[row][column] = m[row][0] * by[0][column]
                + m[row][1] * by[1][column] + m[row][2] * by[2][column];
    memcpy(m, product, sizeof(product));
}

/* The turn about an axis of any length. */
static void transform_axis_turn(double turn[3][3], const double axis[3],
                                double degrees)
{
    double length = sqrt(axis[0] * axis[0] + axis[1] * axis[1]
                         + axis[2] * axis[2]);
    double cosine = cos(degrees * 0.017453292519943295);
    double sine = sin(degrees * 0.017453292519943295);
    for (unsigned row = 0; row < 3; row++)
        for (unsigned column = 0; column < 3; column++) {
            turn[row][column] = row == column ? 1.0 : 0.0;
            if (length == 0.0) continue;
            turn[row][column] = turn[row][column] * cosine
                + axis[row] * axis[column] / (length * length)
                    * (1.0 - cosine);
            if (row != column)
                turn[row][column] += axis[3u - row - column] / length * sine
                    * ((column + 1u) % 3u == row ? 1.0 : -1.0);
        }
}

/* Keeps what is left of a transform once its mirror, quarter turns and one
   scale are taken out: `turn` as in StylePaintStack, or NULL for none. */
static bool transform_keep_turn(Stylesheet *sheet, ComputedStyle *style,
                                const double *turn, double x_height,
                                double y_width)
{
    StylePaintStack stack = style_paint_stack_copy(sheet, style);
    if (turn == NULL && (stack.components & STYLE_PAINT_COMPONENT_TURN) == 0)
        return true;
    stack.components &= (uint8_t) ~STYLE_PAINT_COMPONENT_TURN;
    memset(stack.turn, 0, sizeof(stack.turn));
    memset(stack.turn_shift, 0, sizeof(stack.turn_shift));
    if (turn != NULL) {
        stack.components |= STYLE_PAINT_COMPONENT_TURN;
        for (unsigned i = 0; i < 4; i++) stack.turn[i] = (float) turn[i];
        stack.turn_shift[0] = (float) x_height;
        stack.turn_shift[1] = (float) y_width;
    }
    bool retained = false;
    return style_apply_paint_stack(sheet, style, &stack, &retained)
        && (retained || turn == NULL);
}

void style_paint_turn_by(StylePaintStack *paint, const double by[4])
{
    static const float none[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    if ((paint->components & STYLE_PAINT_COMPONENT_TURN) == 0) {
        memcpy(paint->turn, none, sizeof(none));
        memset(paint->turn_shift, 0, sizeof(paint->turn_shift));
        paint->components |= STYLE_PAINT_COMPONENT_TURN;
    }
    for (unsigned column = 0; column < 4; column += 2) {
        double x = paint->turn[column], y = paint->turn[column + 1u];
        paint->turn[column] = (float) (by[0] * x + by[2] * y);
        paint->turn[column + 1u] = (float) (by[1] * x + by[3] * y);
    }
}

const float *style_transform_turn(const Stylesheet *sheet,
                                  const ComputedStyle *style)
{
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    return paint != NULL
        && (paint->components & STYLE_PAINT_COMPONENT_TURN) != 0
        ? paint->turn : NULL;
}

/* Composes the whole list, in three dimensions, and keeps what is seen from
   the front. One scale, quarter turns and a mirror go into the style, where
   layout moves boxes exactly; the rest is kept beside it. A perspective
   shows as it does around the box's middle. */
void style_parse_transform_translation(Stylesheet *sheet,
                                        const char *text, size_t length,
                                        ComputedStyle *style)
{
    char value[STYLE_CUSTOM_RESOLVED_CAPACITY];
    style->has_transform = false;
    style->transform_scale_q14 = 16384;
    style->individual_rotate_quadrants = 0;
    style->transform_mirrored = style->transform_turned_over = false;
    style->transform_x = style->transform_y = 0;
    style->transform_x_percent = style->transform_y_percent = false;
    if (!transform_keep_turn(sheet, style, NULL, 0.0, 0.0)) {
        computed_style_set_paint_stack_id(style, 0);
        return;
    }
    if (!style_resolve_value(sheet, text, length, value, sizeof(value), 0)
        || strcmp(value, "none") == 0) return;

    /* A single reference-dependent translation fits the existing tagged
       length representation. Keep its bounded math program until the box
       size is known, rather than dropping a mixed percent/pixel calc(). */
    size_t value_length = strlen(value);
    bool single_x = strncasecmp(value, "translateX(", 11) == 0;
    bool single_y = strncasecmp(value, "translateY(", 11) == 0;
    if ((single_x || single_y) && value_length > 12u
        && value[value_length - 1u] == ')'
        && isalpha((unsigned char) value[11])) {
        StyleLength translated;
        bool has_percent = false;
        if (parse_style_length(sheet, value + 11, value_length - 12u,
                               &translated, &has_percent)) {
            style->transform_x = single_x ? translated : 0;
            style->transform_y = single_y ? translated : 0;
            style->has_transform = true;
            return;
        }
    }

    double m[3][3] = {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}};
    double moved[3] = {0.0}, by_width[2] = {0.0}, by_height[2] = {0.0};
    /* The row that perspective divides by. */
    double view[4] = {0.0, 0.0, 0.0, 1.0};
    const char *cursor = value;
    bool any = false;
    while (*cursor != '\0') {
        while (isspace((unsigned char) *cursor)) cursor++;
        if (*cursor == '\0') break;
        const char *name = cursor;
        while (isalnum((unsigned char) *cursor)) cursor++;
        size_t name_length = (size_t) (cursor - name);
        if (name_length == 0 || *cursor != '(') return;
        const char *arguments = ++cursor;
        unsigned depth = 1;
        while (*cursor != '\0' && depth != 0) {
            if (*cursor == '(') depth++;
            else if (*cursor == ')') depth--;
            if (depth != 0) cursor++;
        }
        if (depth != 0) return;
        size_t arguments_length = (size_t) (cursor - arguments);
        cursor++;
        const char *parts[16];
        size_t part_lengths[16];
        size_t count = transform_arguments(arguments, arguments_length,
                                           parts, part_lengths, 16);
        if (count > 16) return;

        double by[3][3] = {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}};
        double along[3] = {0.0}, percent[2] = {0.0};
        double by_view[4] = {0.0, 0.0, 0.0, 1.0};
        /* rotateX(), scaleY(), translateZ() and the like name one axis. */
        unsigned axis = 3;
        char last = (char) tolower((unsigned char) name[name_length - 1u]);
        bool matrix = tolower((unsigned char) name[0]) == 'm';
        if (last >= 'x' && last <= 'z' && !matrix)
            axis = (unsigned) (last - 'x');
        size_t base_length = axis < 3 ? name_length - 1u
            : name_length > 2 && strncasecmp(name + name_length - 2, "3d", 2)
                    == 0 ? name_length - 2u : name_length;
        bool deep = axis == 3 && base_length != name_length;
        if (count == 0 || (axis < 3 && count != 1)) return;
        if (span_case_equal(name, base_length, "translate")) {
            if (count > (deep ? 3u : 2u)) return;
            for (size_t i = 0; i < count; i++) {
                unsigned to = axis < 3 ? axis : (unsigned) i;
                double share = 0.0;
                if (!transform_translation_parts(sheet, parts[i],
                        part_lengths[i], &along[to], &share)
                    || (to == 2 && share != 0.0)) return;
                if (to < 2) percent[to] = share;
            }
        } else if (span_case_equal(name, base_length, "scale")) {
            if (count > (deep ? 3u : 2u)) return;
            for (size_t i = 0; i < count; i++) {
                unsigned to = axis < 3 ? axis : (unsigned) i;
                if (!style_parse_number_or_percent(
                        parts[i], part_lengths[i], &by[to][to])) return;
                if (i == 0 && axis == 3 && !deep) by[1][1] = by[0][0];
            }
        } else if (span_case_equal(name, base_length, "rotate")) {
            double about[3] = {0.0}, angle = 0.0;
            about[axis < 3 ? axis : 2u] = 1.0;
            if (count != (deep ? 4u : 1u)) return;
            for (size_t i = 0; deep && i < 3; i++)
                if (!style_math_scalar(sheet, parts[i], part_lengths[i],
                                       STYLE_MATH_TYPE_NUMBER, &about[i]))
                    return;
            if (!transform_angle_degrees(parts[count - 1u],
                                         part_lengths[count - 1u], &angle))
                return;
            transform_axis_turn(by, about, angle);
        } else if (span_case_equal(name, base_length, "skew") && !deep) {
            if (count > 2u || axis == 2
                || !transform_skew_number(parts[0], part_lengths[0],
                        axis == 1 ? &by[1][0] : &by[0][1])
                || (count == 2 && !transform_skew_number(
                        parts[1], part_lengths[1], &by[1][0]))) return;
        } else if (span_case_equal(name, name_length, "perspective")) {
            bool relative = false;
            if (count != 1) return;
            if (!span_case_equal(parts[0], part_lengths[0], "none")) {
                int distance = style_parse_length(sheet, parts[0],
                    part_lengths[0], INT_MIN, &relative);
                if (distance < 0 || relative) return;
                by_view[2] = -1.0 / (distance < 1 ? 1 : distance);
            }
        } else if (span_case_equal(name, base_length, "matrix")) {
            double values[16];
            if (count != (deep ? 16u : 6u)) return;
            for (size_t i = 0; i < count; i++)
                if (!style_math_scalar(sheet, parts[i], part_lengths[i],
                                       STYLE_MATH_TYPE_NUMBER, &values[i]))
                    return;
            size_t rows = deep ? 3u : 2u, stride = deep ? 4u : 2u;
            for (size_t row = 0; row < rows; row++) {
                for (size_t column = 0; column < rows; column++)
                    by[row][column] = values[column * stride + row];
                along[row] = values[rows * stride + row];
            }
            for (size_t column = 0; deep && column < 4; column++)
                by_view[column] = values[column * 4u + 3u];
        } else return;
        for (unsigned row = 0; row < 2; row++) {
            by_width[row] += m[row][0] * percent[0];
            by_height[row] += m[row][1] * percent[1];
        }
        double before[3] = {moved[0], moved[1], moved[2]};
        double seen[3] = {view[0], view[1], view[2]};
        for (unsigned row = 0; row < 3; row++)
            moved[row] = before[row] * by_view[3] + m[row][0] * along[0]
                + m[row][1] * along[1] + m[row][2] * along[2];
        transform_multiply(m, by);
        for (unsigned column = 0; column < 3; column++) {
            for (unsigned row = 0; row < 3; row++)
                m[row][column] += before[row] * by_view[column];
            view[column] = seen[0] * by[0][column] + seen[1] * by[1][column]
                + seen[2] * by[2][column] + view[3] * by_view[column];
        }
        view[3] = view[3] * by_view[3] + seen[0] * along[0]
            + seen[1] * along[1] + seen[2] * along[2];
        any = true;
    }
    if (!any) return;
    /* Behind the viewer, nothing shows. */
    double nearer = view[3] > 0.0 ? 1.0 / view[3] : 0.0;
    double tx = moved[0] * nearer, ty = moved[1] * nearer;
    double a = (m[0][0] - tx * view[0]) * nearer;
    double b = (m[1][0] - ty * view[0]) * nearer;
    double c = (m[0][1] - tx * view[1]) * nearer;
    double d = (m[1][1] - ty * view[1]) * nearer;
    double facing = a * d - b * c;
    double front = m[0][0] * m[1][1] - m[0][1] * m[1][0];
    if (!isfinite(facing) || !isfinite(tx) || !isfinite(ty))
        return;
    double depth = m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])
        - m[1][2] * (m[0][0] * m[2][1] - m[0][1] * m[2][0]);
    /* The back shows when the plane's normal points away. */
    bool turned_over = front * (depth + m[2][2] * front) < 0.0;
    double scale = 0.0, turn[4] = {1.0, 0.0, 0.0, 1.0};
    bool mirrored = false, rest = false;
    unsigned quadrants = 0;
    /* Flattened to a line, nothing shows. */
    if (fabs(facing) > 0.00000001) {
        /* A mirrored matrix is a sideways mirror followed by a plain one. */
        mirrored = facing < 0.0;
        double side = mirrored ? -1.0 : 1.0;
        scale = hypot(a, b);
        double cosine = side * a / scale, sine = side * b / scale;
        if (fabs(side * b + c) > 0.000001 || fabs(side * a - d) > 0.000001) {
            mirrored = false;
            rest = true;
            scale = 1.0;
            turn[0] = a; turn[1] = b; turn[2] = c; turn[3] = d;
        } else {
            double most = (double) STYLE_TRANSFORM_SCALE_Q14_MAX
                / STYLE_TRANSFORM_SCALE_Q14_ONE;
            double over = scale > most ? scale / most : 1.0;
            scale /= over;
            double quarters = atan2(sine, cosine) / 1.5707963267948966;
            if (fabs(quarters - round(quarters)) < 0.000001) {
                quadrants = (unsigned) ((int) round(quarters) + 4) & 3u;
                cosine = 1.0;
                sine = 0.0;
            }
            rest = over != 1.0 || sine != 0.0;
            turn[0] = turn[3] = cosine * over;
            turn[1] = sine * over;
            turn[2] = -turn[1];
        }
    }
    style->transform_scale_q14 = (uint16_t) (
        scale * (double) STYLE_TRANSFORM_SCALE_Q14_ONE + 0.5);
    style->individual_rotate_quadrants = (uint8_t) quadrants;
    style->transform_mirrored = mirrored;
    style->transform_turned_over = turned_over;
    double pxw = by_width[0] * nearer, pyw = by_width[1] * nearer;
    double pxh = by_height[0] * nearer, pyh = by_height[1] * nearer;
    StyleLength x = style->transform_x, y = style->transform_y;
    transform_store_translation(sheet, tx, pxw, &x,
                                &style->transform_x_percent);
    transform_store_translation(sheet, ty, pyh, &y,
                                &style->transform_y_percent);
    style->transform_x = x;
    style->transform_y = y;
    /* An identity list moves nothing but still makes the box a stacking
       context and the containing block of its fixed descendants. */
    style->has_transform = true;
    if ((rest || fabs(pxh) > 0.000001 || fabs(pyw) > 0.000001)
        && !transform_keep_turn(sheet, style, turn, pxh, pyw))
        style->has_transform = false;
}

static int style_transform_shifted(int value, float shift)
{
    double sum = (double) value + (double) shift;
    return sum >= INT_MAX ? INT_MAX : sum <= INT_MIN ? INT_MIN
        : (int) lround(sum);
}

void style_transform_resolve_translation(const Stylesheet *sheet,
    const ComputedStyle *style, int width, int height, int *x, int *y)
{
    int values[2] = {style->transform_x, style->transform_y};
    const bool percent[2] = {style->transform_x_percent, style->transform_y_percent};
    const int basis[2] = {width, height};
    for (unsigned i = 0; i < 2; i++) {
        if (percent[i]) {
            int64_t pixels = (int64_t) basis[i] * values[i] / 100;
            values[i] = pixels > INT_MAX ? INT_MAX
                : pixels < INT_MIN ? INT_MIN : (int) pixels;
        } else if (!style_length_resolve(sheet, values[i], basis[i], &values[i])) {
            values[i] = 0;
        }
    }
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (paint != NULL
        && (paint->components & STYLE_PAINT_COMPONENT_TURN) != 0) {
        values[0] = style_transform_shifted(
            values[0], paint->turn_shift[0] * (float) height / 100.0f);
        values[1] = style_transform_shifted(
            values[1], paint->turn_shift[1] * (float) width / 100.0f);
    }
    /* No page reaches this far; sums of such offsets stay in range. */
    const int limit = 1 << 24;
    *x = values[0] > limit ? limit : values[0] < -limit ? -limit : values[0];
    *y = values[1] > limit ? limit : values[1] < -limit ? -limit : values[1];
}

int style_transform_matrix_text(const Stylesheet *sheet,
                                const ComputedStyle *style, int width,
                                int height, char *value, size_t capacity)
{
    static const int8_t cosines[4] = {1, 0, -1, 0}, sines[4] = {0, 1, 0, -1};
    double scale = style->transform_scale_q14 / 16384.0;
    double cosine = cosines[style->individual_rotate_quadrants & 3u] * scale;
    double sine = sines[style->individual_rotate_quadrants & 3u] * scale;
    double flip = style->transform_mirrored ? -1.0 : 1.0;
    double parts[4] = {flip * cosine, flip * sine, -sine, cosine};
    const float *turn = style_transform_turn(sheet, style);
    for (unsigned i = 0; i < 4; i += 2) {
        double x = parts[i], y = parts[i + 1u];
        if (turn != NULL) {
            parts[i] = turn[0] * x + turn[2] * y;
            parts[i + 1u] = turn[1] * x + turn[3] * y;
        }
    }
    /* Adding zero drops the sign of a negative zero. */
    for (unsigned i = 0; i < 4; i++) parts[i] = round(parts[i] * 1e4) / 1e4 + 0.0;
    int x, y;
    style_transform_resolve_translation(sheet, style, width, height, &x, &y);
    return snprintf(value, capacity, "matrix(%g, %g, %g, %g, %d, %d)",
                    parts[0], parts[1], parts[2], parts[3], x, y);
}

static void skip_color_separator(const char **cursor)
{
    while (isspace((unsigned char) **cursor) || **cursor == ',') (*cursor)++;
}

/* The channels a relative color (`from <color>`) may name in the function
   it stands in; without one `letters` is empty. */
typedef struct {
    char letters[4];
    double values[4];
} ColorOrigin;

/* The length of the channel name at `text` and its value, or 0. */
static size_t color_origin_channel(const ColorOrigin *origin,
                                   const char *text, double *value)
{
    size_t length = 0;
    while (isalnum((unsigned char) text[length]) || text[length] == '-'
           || text[length] == '_') length++;
    unsigned channel = 3;
    if (length == 1) {
        channel = 0;
        while (channel < 3 && origin->letters[channel]
                   != tolower((unsigned char) text[0])) channel++;
    }
    if (channel == 3 && !span_case_equal(text, length, "alpha")) return 0;
    if (origin->letters[0] == '\0') return 0;
    *value = origin->values[channel];
    return length;
}

/* A math function as a color component. Channel names become numbers and
   percentages are summed as such. Results have three decimals. */
static TILEFINCH_OUT_OF_LINE bool parse_color_math(
    const char **cursor, const ColorOrigin *origin, double *number,
    bool *percent)
{
    char text[192];
    size_t used = 0;
    unsigned nesting = 0;
    const char *at = *cursor;
    *percent = false;
    do {
        if (*at == '\0' || used + 24u > sizeof(text)) return false;
        bool starts = at == *cursor
            || !(isalnum((unsigned char) at[-1]) || at[-1] == '-'
                 || at[-1] == '.');
        double value = 0.0;
        size_t name = starts && isalpha((unsigned char) *at)
            ? color_origin_channel(origin, at, &value) : 0;
        if (name != 0) {
            used += (size_t) snprintf(text + used, sizeof(text) - used,
                                      "%.5f", value);
            at += name;
            continue;
        }
        if (*at == '(') nesting++;
        if (*at == ')') nesting--;
        if (*at == '%') *percent = true;
        else text[used++] = *at;
        at++;
    } while (nesting != 0 || at[-1] != ')');
    *cursor = at;
    return style_number_function_parse(text, used, number);
}

static bool parse_color_number(const char **cursor, const ColorOrigin *origin,
                               double *number, bool *percent)
{
    skip_color_separator(cursor);
    *percent = false;
    /* CSS Color 4 "missing" component. It renders as zero; lightningcss
       and other build tools emit it for achromatic oklch() hues
       ("oklch(99.1% 0 none)"). */
    if (strncasecmp(*cursor, "none", 4) == 0
        && !isalnum((unsigned char) (*cursor)[4])
        && (*cursor)[4] != '-' && (*cursor)[4] != '_') {
        *cursor += 4;
        *number = 0.0;
        return true;
    }
    if (isalpha((unsigned char) **cursor)) {
        size_t name = color_origin_channel(origin, *cursor, number);
        *cursor += name;
        return name != 0
            || parse_color_math(cursor, origin, number, percent);
    }
    char *end = NULL;
    *number = strtod(*cursor, &end);
    if (end == *cursor) return false;
    *cursor = end;
    *percent = **cursor == '%';
    if (*percent) (*cursor)++;
    return true;
}

static double clamp_unit(double value)
{
    /* Not a number is zero. */
    return value > 1.0 ? 1.0 : (value > 0.0 ? value : 0.0);
}

static unsigned color_byte(double value)
{
    value = clamp_unit(value);
    return (unsigned) (value * 255.0 + 0.5);
}

/* A hue at *cursor's optional angle unit (a bare number is degrees),
   normalized to [0, 360). */
static double hue_degrees(const char **cursor, double hue)
{
    size_t unit_length = 0;
    while (isalpha((unsigned char) (*cursor)[unit_length])) unit_length++;
    double scale = 1.0;
    if (unit_length != 0
        && style_angle_unit_degrees(*cursor, unit_length, &scale)) {
        *cursor += unit_length;
        hue *= scale;
    }
    if (!isfinite(hue)) return 0.0;
    hue = fmod(hue, 360.0);
    if (hue < 0.0) hue += 360.0;
    return hue >= 360.0 ? 0.0 : hue;
}

static double hsl_channel(double p, double q, double hue)
{
    while (hue < 0.0) hue += 1.0;
    while (hue > 1.0) hue -= 1.0;
    if (hue < 1.0 / 6.0) return p + (q - p) * 6.0 * hue;
    if (hue < 1.0 / 2.0) return q;
    if (hue < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - hue) * 6.0;
    return p;
}

static double linear_to_srgb(double value)
{
    value = clamp_unit(value);
    return value <= 0.0031308 ? value * 12.92
           : 1.055 * pow(value, 1.0 / 2.4) - 0.055;
}

static double srgb_to_linear(double value)
{
    value = clamp_unit(value);
    return value <= 0.04045 ? value / 12.92
           : pow((value + 0.055) / 1.055, 2.4);
}

static double lab_inverse(double value)
{
    double cube = value * value * value;
    return cube > 216.0 / 24389.0 ? cube
           : (116.0 * value - 16.0) / (24389.0 / 27.0);
}

static double lab_forward(double value)
{
    return value > 216.0 / 24389.0 ? cbrt(value)
           : (24389.0 / 27.0 * value + 16.0) / 116.0;
}

static void color_to_space(uint32_t color, unsigned space, double output[3])
{
    double red = ((color >> 16) & 0xffu) / 255.0;
    double green = ((color >> 8) & 0xffu) / 255.0;
    double blue = (color & 0xffu) / 255.0;
    if (space == 0) {
        output[0] = red; output[1] = green; output[2] = blue;
        return;
    }
    red = srgb_to_linear(red);
    green = srgb_to_linear(green);
    blue = srgb_to_linear(blue);
    if (space == 1) {
        output[0] = red; output[1] = green; output[2] = blue;
    } else if (space == 2) {
        double l = cbrt(0.4122214708 * red + 0.5363325363 * green
                        + 0.0514459929 * blue);
        double m = cbrt(0.2119034982 * red + 0.6806995451 * green
                        + 0.1073969566 * blue);
        double s = cbrt(0.0883024619 * red + 0.2817188376 * green
                        + 0.6299787005 * blue);
        output[0] = 0.2104542553 * l + 0.7936177850 * m
                    - 0.0040720468 * s;
        output[1] = 1.9779984951 * l - 2.4285922050 * m
                    + 0.4505937099 * s;
        output[2] = 0.0259040371 * l + 0.7827717662 * m
                    - 0.8086757660 * s;
    } else {
        double x65 = 0.4124564 * red + 0.3575761 * green + 0.1804375 * blue;
        double y65 = 0.2126729 * red + 0.7151522 * green + 0.0721750 * blue;
        double z65 = 0.0193339 * red + 0.1191920 * green + 0.9503041 * blue;
        double x50 = 1.0478112 * x65 + 0.0228866 * y65 - 0.0501270 * z65;
        double y50 = 0.0295424 * x65 + 0.9904844 * y65 - 0.0170491 * z65;
        double z50 = -0.0092345 * x65 + 0.0150436 * y65 + 0.7521316 * z65;
        double fx = lab_forward(x50 / 0.96422);
        double fy = lab_forward(y50);
        double fz = lab_forward(z50 / 0.82521);
        output[0] = 116.0 * fy - 16.0;
        output[1] = 500.0 * (fx - fy);
        output[2] = 200.0 * (fy - fz);
    }
}

static uint32_t color_from_space(const double input[3], unsigned space)
{
    double red = input[0], green = input[1], blue = input[2];
    if (space == 2) {
        double l_root = input[0] + 0.3963377774 * input[1]
                        + 0.2158037573 * input[2];
        double m_root = input[0] - 0.1055613458 * input[1]
                        - 0.0638541728 * input[2];
        double s_root = input[0] - 0.0894841775 * input[1]
                        - 1.2914855480 * input[2];
        double l = l_root * l_root * l_root;
        double m = m_root * m_root * m_root;
        double s = s_root * s_root * s_root;
        red = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
        green = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
        blue = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
    } else if (space == 3) {
        double fy = (input[0] + 16.0) / 116.0;
        double x50 = 0.96422 * lab_inverse(fy + input[1] / 500.0);
        double y50 = lab_inverse(fy);
        double z50 = 0.82521 * lab_inverse(fy - input[2] / 200.0);
        double x = 0.9555766 * x50 - 0.0230393 * y50 + 0.0631636 * z50;
        double y = -0.0282895 * x50 + 1.0099416 * y50 + 0.0210077 * z50;
        double z = 0.0122982 * x50 - 0.0204830 * y50 + 1.3299098 * z50;
        red = 3.2404542 * x - 1.5371385 * y - 0.4985314 * z;
        green = -0.9692660 * x + 1.8760108 * y + 0.0415560 * z;
        blue = 0.0556434 * x - 0.2040259 * y + 1.0572252 * z;
    }
    if (space != 0) {
        red = linear_to_srgb(red);
        green = linear_to_srgb(green);
        blue = linear_to_srgb(blue);
    }
    return (color_byte(red) << 16) | (color_byte(green) << 8)
           | color_byte(blue);
}

typedef enum {
    COLOR_RGB, COLOR_HSL, COLOR_HWB, COLOR_LAB, COLOR_LCH, COLOR_OKLAB,
    COLOR_OKLCH, COLOR_SRGB, COLOR_SRGB_LINEAR, COLOR_DISPLAY_P3
} ColorFunction;

/* color_to_space's space of a function's own channels. */
static unsigned color_function_space(ColorFunction function)
{
    if (function == COLOR_LAB || function == COLOR_LCH) return 3;
    if (function == COLOR_OKLAB || function == COLOR_OKLCH) return 2;
    return function == COLOR_SRGB_LINEAR || function == COLOR_DISPLAY_P3;
}

/* The channels of `color` in the units a function writes them in. */
static void color_function_channels(uint32_t color, ColorFunction function,
                                    double output[3])
{
    double in[3];
    color_to_space(color, color_function_space(function), in);
    memcpy(output, in, sizeof(in));
    if (function == COLOR_RGB) {
        for (unsigned i = 0; i < 3; i++) output[i] = in[i] * 255.0;
    } else if (function == COLOR_HSL || function == COLOR_HWB) {
        double high = fmax(in[0], fmax(in[1], in[2]));
        double low = fmin(in[0], fmin(in[1], in[2]));
        double range = high - low, sum = high + low;
        double hue = range == 0.0 ? 0.0
            : high == in[0] ? (in[1] - in[2]) / range
            : high == in[1] ? (in[2] - in[0]) / range + 2.0
                            : (in[0] - in[1]) / range + 4.0;
        output[0] = (hue < 0.0 ? hue + 6.0 : hue) * 60.0;
        output[1] = low * 100.0;
        output[2] = (1.0 - high) * 100.0;
        if (function == COLOR_HSL) {
            output[1] = range == 0.0 ? 0.0
                : 100.0 * range / (sum > 1.0 ? 2.0 - sum : sum);
            output[2] = sum * 50.0;
        }
    } else if (function == COLOR_LCH || function == COLOR_OKLCH) {
        output[1] = sqrt(in[1] * in[1] + in[2] * in[2]);
        output[2] = atan2(in[2], in[1]) * 57.29577951308232;
    } else if (function == COLOR_DISPLAY_P3) {
        output[0] = linear_to_srgb(0.8224619687 * in[0]
                                   + 0.1775380313 * in[1]);
        output[1] = linear_to_srgb(0.0331941989 * in[0]
                                   + 0.9668058011 * in[1]);
        output[2] = linear_to_srgb(0.0170826307 * in[0]
                                   + 0.0723974407 * in[1]
                                   + 0.9105199286 * in[2]);
    }
}

/* The inverse, for channels already scaled from percentages. */
static uint32_t color_function_color(ColorFunction function,
                                     const double channel[3])
{
    double out[3] = {channel[0], channel[1], channel[2]};
    if (function == COLOR_RGB) {
        for (unsigned i = 0; i < 3; i++) out[i] /= 255.0;
    } else if (function == COLOR_HSL || function == COLOR_HWB) {
        double hue = channel[0] / 360.0;
        double second = clamp_unit(channel[1] / 100.0);
        double third = clamp_unit(channel[2] / 100.0);
        double low = second, high = 1.0 - third;
        if (function == COLOR_HSL) {
            high = third < 0.5 ? third * (1.0 + second)
                               : third + second - third * second;
            low = 2.0 * third - high;
        } else if (low > high) {
            low = high = second / (second + third);
        }
        out[0] = hsl_channel(low, high, hue + 1.0 / 3.0);
        out[1] = hsl_channel(low, high, hue);
        out[2] = hsl_channel(low, high, hue - 1.0 / 3.0);
    } else if (function == COLOR_LCH || function == COLOR_OKLCH) {
        double radians = channel[2] * 0.017453292519943295;
        out[1] = channel[1] * cos(radians);
        out[2] = channel[1] * sin(radians);
    } else if (function == COLOR_DISPLAY_P3) {
        /* CSS Color 4: linear Display P3 -> XYZ D65 -> linear sRGB.
           Scanout is 8-bit sRGB; out-of-gamut channels are clipped. */
        double r = srgb_to_linear(channel[0]);
        double g = srgb_to_linear(channel[1]);
        double b = srgb_to_linear(channel[2]);
        out[0] = 1.2249401763 * r - 0.2249401763 * g;
        out[1] = -0.0420569547 * r + 1.0420569547 * g;
        out[2] = -0.0196375546 * r - 0.0786360456 * g + 1.0982736001 * b;
    }
    return color_from_space(out, color_function_space(function));
}

/* How deep color functions nest; each level has its buffers. */
#define STYLE_COLOR_NESTING 3u

static bool style_parse_color_with_alpha_depth(const Stylesheet *sheet,
                                                const char *text,
                                                size_t length,
                                                uint32_t *color,
                                                uint8_t *alpha,
                                                unsigned depth);

/* rgb(), hsl(), hwb(), lab(), lch(), oklab(), oklch() and color(), absolute
   or `from` another color. */
static TILEFINCH_OUT_OF_LINE bool parse_function_color(
    const Stylesheet *sheet, const char *value, uint32_t *color,
    uint8_t *alpha, unsigned depth)
{
    /* What 100% stands for in each channel that takes a percentage. */
    static const struct {
        char name[14];
        char letters[4];
        float whole[3];
    } functions[] = {
        [COLOR_RGB] = {"rgb", "rgb", {255.0f, 255.0f, 255.0f}},
        [COLOR_HSL] = {"hsl", "hsl", {0.0f, 100.0f, 100.0f}},
        [COLOR_HWB] = {"hwb", "hwb", {0.0f, 100.0f, 100.0f}},
        [COLOR_LAB] = {"lab", "lab", {100.0f, 125.0f, 125.0f}},
        [COLOR_LCH] = {"lch", "lch", {100.0f, 150.0f, 0.0f}},
        [COLOR_OKLAB] = {"oklab", "lab", {1.0f, 0.4f, 0.4f}},
        [COLOR_OKLCH] = {"oklch", "lch", {1.0f, 0.4f, 0.0f}},
        [COLOR_SRGB] = {"srgb", "rgb", {1.0f, 1.0f, 1.0f}},
        [COLOR_SRGB_LINEAR] = {"srgb-linear", "rgb", {1.0f, 1.0f, 1.0f}},
        [COLOR_DISPLAY_P3] = {"display-p3", "rgb", {1.0f, 1.0f, 1.0f}}
    };
    const char *open = strchr(value, '(');
    if (open == NULL) return false;
    size_t name_length = (size_t) (open - value);
    const char *name = value, *cursor = open + 1;
    bool predefined = span_case_equal(value, name_length, "color");
    if (!predefined && name_length == 4
        && tolower((unsigned char) value[3]) == 'a') name_length = 3;
    unsigned function = 0;
    /* Reject other functions before reading an origin color. */
    if (!predefined) {
        while (function < COLOR_SRGB
               && !span_case_equal(name, name_length,
                                   functions[function].name)) function++;
        if (function == COLOR_SRGB) return false;
    }
    while (isspace((unsigned char) *cursor)) cursor++;
    uint32_t origin_color = 0;
    uint8_t origin_alpha = 0;
    ColorOrigin origin = {0};
    bool relative = strncasecmp(cursor, "from", 4) == 0
        && isspace((unsigned char) cursor[4]);
    if (relative) {
        size_t at = 0, start = 0, end = 0;
        cursor += 5;
        if (depth > STYLE_COLOR_NESTING
            || !style_next_top_level_token(cursor, strlen(cursor), &at,
                                           &start, &end)
            || !style_parse_color_with_alpha_depth(
                sheet, cursor + start, end - start, &origin_color,
                &origin_alpha, depth + 1)) return false;
        cursor += end;
        while (isspace((unsigned char) *cursor)) cursor++;
    }
    if (predefined) {
        name = cursor;
        while (*cursor != '\0' && !isspace((unsigned char) *cursor)) cursor++;
        function = COLOR_SRGB;
        while (function <= COLOR_DISPLAY_P3
               && !span_case_equal(name, (size_t) (cursor - name),
                                   functions[function].name)) function++;
        if (function > COLOR_DISPLAY_P3) return false;
    }
    bool commas = strchr(cursor, ',') != NULL;
    if (relative) {
        memcpy(origin.letters, functions[function].letters,
               sizeof(origin.letters));
        color_function_channels(origin_color, (ColorFunction) function,
                                origin.values);
        origin.values[3] = origin_alpha / 255.0;
    } else if (predefined && commas) {
        return false;
    }
    double channel[3];
    for (unsigned i = 0; i < 3; i++) {
        bool percent = false;
        if (!parse_color_number(&cursor, &origin, &channel[i], &percent))
            return false;
        double whole = functions[function].whole[i];
        if (whole == 0.0) channel[i] = hue_degrees(&cursor, channel[i]);
        else if (percent) channel[i] *= whole / 100.0;
        else if (function == COLOR_HSL && commas) return false;
    }
    skip_color_separator(&cursor);
    double alpha_value = relative ? origin.values[3] : 1.0;
    bool alpha_percent = false;
    bool slash = *cursor == '/';
    if (slash) cursor++;
    if ((slash || (!predefined && *cursor != ')' && *cursor != '\0'))
        && !parse_color_number(&cursor, &origin, &alpha_value,
                               &alpha_percent)) return false;
    skip_color_separator(&cursor);
    if (*cursor != ')' || cursor[1] != '\0') return false;
    if (alpha_percent) alpha_value /= 100.0;
    *alpha = (uint8_t) color_byte(alpha_value);
    *color = color_function_color((ColorFunction) function, channel);
    return true;
}

/* CSS Color 4 <color-interpolation-method> at the start of `text`:
   `in <colour space>`, and after a polar space an optional
   `<hue-interpolation-method> hue`. Returns the length it spans (0 when
   there is none, or it is malformed) and the space color_to_space mixes
   in: 0 sRGB, 1 linear sRGB, 2 Oklab, 3 Lab. Spaces without their own
   conversion use the nearest one: the XYZ spaces mix exactly as linear
   sRGB (a linear transform of it), oklch and lch as their rectangular
   forms (the hue arc is not followed), and the other RGB spaces, hsl and
   hwb as sRGB. Shared by color-mix() and the gradient header, so both
   accept the same grammar. */
static size_t color_interpolation_method(const char *text, size_t length,
                                         unsigned *space)
{
    static const struct {
        const char *name;
        uint8_t space;
        bool polar;
    } spaces[] = {
        {"srgb", 0, false}, {"srgb-linear", 1, false},
        {"display-p3", 0, false}, {"a98-rgb", 0, false},
        {"prophoto-rgb", 0, false}, {"rec2020", 0, false},
        {"xyz", 1, false}, {"xyz-d50", 1, false}, {"xyz-d65", 1, false},
        {"oklab", 2, false}, {"lab", 3, false},
        {"hsl", 0, true}, {"hwb", 0, true},
        {"oklch", 2, true}, {"lch", 3, true}
    };
    const char *tokens[4];
    size_t lengths[4];
    size_t ends[4];
    size_t count = 0;
    for (size_t at = 0; count < 4;) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        if (at >= length) break;
        size_t start = at;
        while (at < length && !isspace((unsigned char) text[at])) at++;
        tokens[count] = text + start;
        lengths[count] = at - start;
        ends[count++] = at;
    }
    if (count < 2 || !span_case_equal(tokens[0], lengths[0], "in"))
        return 0;
    size_t found = sizeof(spaces) / sizeof(spaces[0]);
    for (size_t i = 0; i < sizeof(spaces) / sizeof(spaces[0]); i++) {
        if (span_case_equal(tokens[1], lengths[1], spaces[i].name)) {
            found = i;
            break;
        }
    }
    if (found == sizeof(spaces) / sizeof(spaces[0])) return 0;
    *space = spaces[found].space;
    if (spaces[found].polar && count >= 4
        && span_case_equal(tokens[3], lengths[3], "hue")
        && (span_case_equal(tokens[2], lengths[2], "shorter")
            || span_case_equal(tokens[2], lengths[2], "longer")
            || span_case_equal(tokens[2], lengths[2], "increasing")
            || span_case_equal(tokens[2], lengths[2], "decreasing")))
        return ends[3];
    return ends[1];
}

static bool style_parse_color_mix(const Stylesheet *sheet, const char *value,
                                  uint32_t *color, uint8_t *alpha,
                                  unsigned depth)
{
    size_t length = strlen(value);
    static const char prefix[] = "color-mix(";
    if (depth > STYLE_COLOR_NESTING || length <= sizeof(prefix)
        || strncasecmp(value, prefix, sizeof(prefix) - 1) != 0
        || value[length - 1] != ')') return false;
    const char *inner = value + sizeof(prefix) - 1;
    size_t inner_length = length - sizeof(prefix);
    size_t cursor = 0, start = 0, end = 0, segment_index = 0;
    uint32_t colors[2] = {0, 0};
    uint8_t alphas[2] = {255, 255};
    double weights[2] = {-1.0, -1.0};
    unsigned interpolation_space = 0;
    while (style_next_top_level(inner, inner_length, ',', &cursor,
                                &start, &end)) {
        const char *segment = inner + start;
        size_t segment_length = end - start;
        trim(&segment, &segment_length);
        if (segment_index == 0) {
            segment_index++;
            if (color_interpolation_method(segment, segment_length,
                                           &interpolation_space)
                == segment_length) continue;
            /* The method may be left out. */
            if (segment_length > 3 && strncasecmp(segment, "in ", 3) == 0)
                return false;
            (void) color_interpolation_method("in oklab", 8,
                                              &interpolation_space);
        }
        size_t color_index = segment_index - 1;
        if (color_index >= 2) return false;
        /* The percentage stands on either side of the color. */
        size_t at = 0, word = 0, word_end = 0;
        while (style_next_top_level_token(segment, segment_length, &at, &word,
                                          &word_end)) {
            double weight = 0.0;
            if ((word != 0 && word_end != segment_length)
                || !style_math_scalar(sheet, segment + word, word_end - word,
                                      STYLE_MATH_TYPE_PERCENT, &weight))
                continue;
            if (memchr(segment + word, '(', word_end - word) != NULL)
                weight = fmax(0.0, fmin(100.0, weight));
            if (weight < 0.0 || weight > 100.0) return false;
            weights[color_index] = weight;
            if (word == 0) segment += word_end;
            segment_length -= word_end - word;
            trim(&segment, &segment_length);
            break;
        }
        if (!style_parse_color_with_alpha_depth(
                sheet, segment, segment_length, &colors[color_index],
                &alphas[color_index], depth + 1)) return false;
        segment_index++;
    }
    if (segment_index != 3) return false;
    if (weights[0] < 0.0 && weights[1] < 0.0) {
        weights[0] = weights[1] = 50.0;
    } else if (weights[0] < 0.0) {
        weights[0] = 100.0 - weights[1];
    } else if (weights[1] < 0.0) {
        weights[1] = 100.0 - weights[0];
    }
    if (weights[0] < 0.0) weights[0] = 0.0;
    if (weights[1] < 0.0) weights[1] = 0.0;
    double total = weights[0] + weights[1];
    if (!isfinite(total) || total <= 0.0) return false;
    double mix = weights[1] / total;
    if (!isfinite(mix)) return false;
    double first_alpha = alphas[0] / 255.0;
    double second_alpha = alphas[1] / 255.0;
    double mixed_alpha = first_alpha * (1.0 - mix) + second_alpha * mix;
    unsigned output_alpha = (unsigned) (mixed_alpha * 255.0 + 0.5);
    if (total < 100.0) output_alpha = (unsigned) (output_alpha * total / 100.0);
    if (output_alpha > 255) output_alpha = 255;
    double first_channels[3], second_channels[3], mixed_channels[3];
    color_to_space(colors[0], interpolation_space, first_channels);
    color_to_space(colors[1], interpolation_space, second_channels);
    for (unsigned channel = 0; channel < 3; channel++) {
        mixed_channels[channel] = mixed_alpha <= 0.0 ? 0.0
            : (first_channels[channel] * first_alpha * (1.0 - mix)
               + second_channels[channel] * second_alpha * mix) / mixed_alpha;
    }
    *color = color_from_space(mixed_channels, interpolation_space);
    *alpha = (uint8_t) output_alpha;
    return true;
}

static bool style_parse_light_dark(const Stylesheet *sheet, const char *value,
                                   uint32_t *color, uint8_t *alpha,
                                   unsigned depth)
{
    size_t length = strlen(value);
    bool dark = sheet != NULL && sheet->resolve_scratch != NULL
        && sheet->resolve_scratch->color_scheme_dark;
    static const char prefix[] = "light-dark(";
    if (depth > STYLE_COLOR_NESTING || length <= sizeof(prefix)
        || strncasecmp(value, prefix, sizeof(prefix) - 1) != 0
        || value[length - 1] != ')') return false;
    if (sheet != NULL) ((Stylesheet *) sheet)->color_basis_reads++;
    const char *inner = value + sizeof(prefix) - 1;
    size_t inner_length = length - sizeof(prefix);
    size_t cursor = 0, start = 0, end = 0, count = 0;
    uint32_t parsed_color = 0;
    uint8_t parsed_alpha = 255;
    while (style_next_top_level(inner, inner_length, ',', &cursor,
                                &start, &end)) {
        if (count >= 2
            || !style_parse_color_with_alpha_depth(
                sheet, inner + start, end - start,
                &parsed_color, &parsed_alpha, depth + 1)) return false;
        if (count == (dark ? 1u : 0u)) {
            *color = parsed_color;
            *alpha = parsed_alpha;
        }
        count++;
    }
    return count == 2;
}

static bool style_parse_color_with_alpha_depth(const Stylesheet *sheet,
                                                const char *text,
                                                size_t length,
                                                uint32_t *color,
                                                uint8_t *alpha,
                                                unsigned depth)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *value = style_resolve_text(sheet, text, length, small);
    if (value == NULL) return false;
    text = value;
    length = strlen(value);
    trim(&text, &length);
    *alpha = 255;
    if ((length == 4 || length == 5 || length == 7 || length == 9)
        && text[0] == '#') {
        uint32_t result = 0;
        size_t digits = length <= 5 ? 3 : 6;
        for (size_t i = 0; i < digits; i++) {
            unsigned char c = (unsigned char) text[i + 1];
            unsigned digit;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else return false;
            result = length <= 5 ? (result << 8) | (digit << 4) | digit
                                 : (result << 4) | digit;
        }
        if (length == 5) {
            unsigned high = (unsigned) text[4];
            high = high >= '0' && high <= '9' ? high - '0'
                   : (high >= 'a' && high <= 'f' ? high - 'a' + 10
                      : (high >= 'A' && high <= 'F' ? high - 'A' + 10 : 16));
            if (high > 15) return false;
            *alpha = (uint8_t) ((high << 4) | high);
        } else if (length == 9) {
            unsigned parsed = 0;
            for (size_t i = 7; i < 9; i++) {
                unsigned char c = (unsigned char) text[i];
                unsigned digit = c >= '0' && c <= '9' ? c - '0'
                                 : (c >= 'a' && c <= 'f' ? c - 'a' + 10
                                    : (c >= 'A' && c <= 'F'
                                       ? c - 'A' + 10 : 16));
                if (digit > 15) return false;
                parsed = (parsed << 4) | digit;
            }
            *alpha = (uint8_t) parsed;
        }
        *color = result;
        return true;
    }
    if (depth != 0 && span_case_equal(text, length, "currentcolor")) {
        const StyleResolveScratch *scratch =
            sheet != NULL ? sheet->resolve_scratch : NULL;
        uint32_t argb = scratch == NULL ? UINT32_C(0xff000000)
            : scratch->color_property ? scratch->color_parent
            : scratch->color_basis;
        if (sheet != NULL) ((Stylesheet *) sheet)->color_basis_reads++;
        *color = argb & UINT32_C(0x00ffffff);
        *alpha = (uint8_t) (argb >> 24);
        return true;
    }
    if (parse_function_color(sheet, value, color, alpha, depth)) return true;
    if (style_parse_color_mix(sheet, value, color, alpha, depth)) return true;
    if (style_parse_light_dark(sheet, value, color, alpha, depth)) return true;
    struct NamedColor { const char *name; uint32_t value; };
    /* Named and light-scheme system colors, sorted. */
    static const struct NamedColor colors[] = {
        {"accentcolor", 0x0075ff}, {"accentcolortext", 0xffffff},
        {"activetext", 0xff0000}, {"aliceblue", 0xf0f8ff},
        {"antiquewhite", 0xfaebd7}, {"aqua", 0x00ffff},
        {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff}, {"beige", 0xf5f5dc},
        {"bisque", 0xffe4c4}, {"black", 0x000000},
        {"blanchedalmond", 0xffebcd}, {"blue", 0x0000ff},
        {"blueviolet", 0x8a2be2}, {"brown", 0xa52a2a},
        {"burlywood", 0xdeb887}, {"buttonborder", 0x000000},
        {"buttonface", 0xefefef}, {"buttontext", 0x000000},
        {"cadetblue", 0x5f9ea0}, {"canvas", 0xffffff},
        {"canvastext", 0x000000}, {"chartreuse", 0x7fff00},
        {"chocolate", 0xd2691e}, {"coral", 0xff7f50},
        {"cornflowerblue", 0x6495ed}, {"cornsilk", 0xfff8dc},
        {"crimson", 0xdc143c}, {"cyan", 0x00ffff}, {"darkblue", 0x00008b},
        {"darkcyan", 0x008b8b}, {"darkgoldenrod", 0xb8860b},
        {"darkgray", 0xa9a9a9}, {"darkgreen", 0x006400},
        {"darkgrey", 0xa9a9a9}, {"darkkhaki", 0xbdb76b},
        {"darkmagenta", 0x8b008b}, {"darkolivegreen", 0x556b2f},
        {"darkorange", 0xff8c00}, {"darkorchid", 0x9932cc},
        {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a},
        {"darkseagreen", 0x8fbc8f}, {"darkslateblue", 0x483d8b},
        {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f},
        {"darkturquoise", 0x00ced1}, {"darkviolet", 0x9400d3},
        {"deeppink", 0xff1493}, {"deepskyblue", 0x00bfff},
        {"dimgray", 0x696969}, {"dimgrey", 0x696969},
        {"dodgerblue", 0x1e90ff}, {"field", 0xffffff},
        {"fieldtext", 0x000000}, {"firebrick", 0xb22222},
        {"floralwhite", 0xfffaf0}, {"forestgreen", 0x228b22},
        {"fuchsia", 0xff00ff}, {"gainsboro", 0xdcdcdc},
        {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700}, {"goldenrod", 0xdaa520},
        {"gray", 0x808080}, {"graytext", 0x808080}, {"green", 0x008000},
        {"greenyellow", 0xadff2f}, {"grey", 0x808080},
        {"highlight", 0xb3d7fe}, {"highlighttext", 0x000000},
        {"honeydew", 0xf0fff0}, {"hotpink", 0xff69b4},
        {"indianred", 0xcd5c5c}, {"indigo", 0x4b0082}, {"ivory", 0xfffff0},
        {"khaki", 0xf0e68c}, {"lavender", 0xe6e6fa},
        {"lavenderblush", 0xfff0f5}, {"lawngreen", 0x7cfc00},
        {"lemonchiffon", 0xfffacd}, {"lightblue", 0xadd8e6},
        {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff},
        {"lightgoldenrodyellow", 0xfafad2}, {"lightgray", 0xd3d3d3},
        {"lightgreen", 0x90ee90}, {"lightgrey", 0xd3d3d3},
        {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a},
        {"lightseagreen", 0x20b2aa}, {"lightskyblue", 0x87cefa},
        {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
        {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0},
        {"lime", 0x00ff00}, {"limegreen", 0x32cd32}, {"linen", 0xfaf0e6},
        {"linktext", 0x0000ee}, {"magenta", 0xff00ff}, {"mark", 0xffff00},
        {"marktext", 0x000000}, {"maroon", 0x800000},
        {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd},
        {"mediumorchid", 0xba55d3}, {"mediumpurple", 0x9370db},
        {"mediumseagreen", 0x3cb371}, {"mediumslateblue", 0x7b68ee},
        {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc},
        {"mediumvioletred", 0xc71585}, {"midnightblue", 0x191970},
        {"mintcream", 0xf5fffa}, {"mistyrose", 0xffe4e1},
        {"moccasin", 0xffe4b5}, {"navajowhite", 0xffdead}, {"navy", 0x000080},
        {"oldlace", 0xfdf5e6}, {"olive", 0x808000}, {"olivedrab", 0x6b8e23},
        {"orange", 0xffa500}, {"orangered", 0xff4500}, {"orchid", 0xda70d6},
        {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98},
        {"paleturquoise", 0xafeeee}, {"palevioletred", 0xdb7093},
        {"papayawhip", 0xffefd5}, {"peachpuff", 0xffdab9}, {"peru", 0xcd853f},
        {"pink", 0xffc0cb}, {"plum", 0xdda0dd}, {"powderblue", 0xb0e0e6},
        {"purple", 0x800080}, {"rebeccapurple", 0x663399}, {"red", 0xff0000},
        {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1},
        {"saddlebrown", 0x8b4513}, {"salmon", 0xfa8072},
        {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57},
        {"seashell", 0xfff5ee}, {"selecteditem", 0xaddff4},
        {"selecteditemtext", 0x000000}, {"sienna", 0xa0522d},
        {"silver", 0xc0c0c0}, {"skyblue", 0x87ceeb}, {"slateblue", 0x6a5acd},
        {"slategray", 0x708090}, {"slategrey", 0x708090}, {"snow", 0xfffafa},
        {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4}, {"tan", 0xd2b48c},
        {"teal", 0x008080}, {"thistle", 0xd8bfd8}, {"threedface", 0xefefef},
        {"tomato", 0xff6347}, {"transparent", 0xffffff},
        {"turquoise", 0x40e0d0}, {"violet", 0xee82ee},
        {"visitedtext", 0x551a8b}, {"wheat", 0xf5deb3}, {"white", 0xffffff},
        {"whitesmoke", 0xf5f5f5}, {"window", 0xffffff},
        {"windowtext", 0x000000}, {"yellow", 0xffff00},
        {"yellowgreen", 0x9acd32}
    };
    size_t low = 0;
    size_t high = sizeof(colors) / sizeof(colors[0]);
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        const char *name = colors[middle].name;
        size_t name_length = strlen(name);
        size_t compared = length < name_length ? length : name_length;
        int order = 0;
        for (size_t i = 0; i < compared && order == 0; i++) {
            order = tolower((unsigned char) text[i])
                    - (unsigned char) name[i];
        }
        if (order == 0) {
            order = length < name_length ? -1 : (length > name_length ? 1 : 0);
        }
        if (order == 0) {
            *color = colors[middle].value;
            if (span_case_equal(text, length, "transparent"))
                *color = *alpha = 0;
            return true;
        }
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return false;
}

bool style_parse_component_color(const Stylesheet *sheet, const char *text,
                                 size_t length, uint32_t *color,
                                 uint8_t *alpha)
{
    return style_parse_color_with_alpha_depth(sheet, text, length, color,
                                              alpha, 1);
}

bool style_parse_color_with_alpha(const Stylesheet *sheet, const char *text,
                                   size_t length, uint32_t *color,
                                   uint8_t *alpha)
{
    struct StyleLongValue *mark = sheet == NULL ? NULL : sheet->long_values;
    bool ok = style_parse_color_with_alpha_depth(
        sheet, text, length, color, alpha, 0);
    style_long_values_end(sheet, mark);
    return ok;
}

bool style_parse_color(const Stylesheet *sheet, const char *text,
                        size_t length, uint32_t *color)
{
    uint8_t alpha = 255;
    return style_parse_color_with_alpha(sheet, text, length, color, &alpha);
}

bool style_color_parse(const char *text, size_t length,
                       uint32_t *color, uint8_t *alpha)
{
    if (text == NULL || color == NULL || alpha == NULL) return false;
    /* Standalone consumers have no cascade in which to resolve custom
       properties. Reject var() before the internal resolver can consult a
       stylesheet. */
    for (size_t at = 0; at + 4 <= length; at++) {
        if (text[at] == 'v' && text[at + 1] == 'a'
            && text[at + 2] == 'r' && text[at + 3] == '(') return false;
    }
    return style_parse_color_with_alpha(NULL, text, length, color, alpha);
}

static const char *style_image_referrer_policy_name(uint8_t policy)
{
    return tilefinch_referrer_policy_name(policy);
}
_Static_assert(STYLE_IMAGE_REFERRER_UNSAFE_URL
                   == TILEFINCH_REFERRER_POLICY_COUNT,
               "image referrer policies are the shared referrer codes");

static bool style_image_referrer_policy_parse(const char *policy,
                                              uint8_t *parsed)
{
    if (policy == NULL || parsed == NULL) return false;
    uint8_t code = tilefinch_referrer_policy_code(policy, strlen(policy), true);
    if (code == TILEFINCH_REFERRER_POLICY_UNKNOWN) return false;
    *parsed = code;
    return true;
}

bool stylesheet_current_image_source_slot(Stylesheet *sheet,
                                                 uint8_t *slot)
{
    if (sheet == NULL || sheet->budget == NULL || slot == NULL) return false;
    if (sheet->resolve_scratch->current_image_source_base == NULL) {
        sheet->resolve_scratch->current_image_source_slot = 0;
        *slot = 0;
        return true;
    }
    if (sheet->resolve_scratch->current_image_source_slot != 0) {
        if (sheet->image_sources == NULL
            || sheet->resolve_scratch->current_image_source_slot
                   > sheet->image_sources->count) return false;
        *slot = sheet->resolve_scratch->current_image_source_slot;
        return true;
    }
    const char *base = sheet->resolve_scratch->current_image_source_base;
    size_t base_length = strlen(base);
    uint8_t policy = 0;
    if (base_length == 0 || base_length >= 4096
        || !style_image_referrer_policy_parse(
               sheet->resolve_scratch->current_image_source_referrer_policy, &policy)) {
        return false;
    }
    StyleImageSources *sources = sheet->image_sources;
    if (sources != NULL) {
        for (size_t i = 0; i < sources->count; i++) {
            if (sources->items[i].referrer_policy == policy
                && strcmp(sources->items[i].base_url, base) == 0) {
                sheet->resolve_scratch->current_image_source_slot = (uint8_t) (i + 1u);
                *slot = sheet->resolve_scratch->current_image_source_slot;
                return true;
            }
        }
    }
    if (sources == NULL) {
        sources = budget_calloc(sheet->budget, 1, sizeof(*sources));
        if (sources == NULL) return false;
        sheet->image_sources = sources;
    }
    if (sources->count >= STYLE_IMAGE_SOURCE_LIMIT) return false;
    if (sources->count == sources->capacity) {
        size_t capacity = sources->capacity == 0 ? 4u
                                                 : sources->capacity * 2u;
        if (capacity > STYLE_IMAGE_SOURCE_LIMIT) {
            capacity = STYLE_IMAGE_SOURCE_LIMIT;
        }
        StyleImageSourceContext *items = budget_realloc(
            sheet->budget, sources->items, capacity * sizeof(*items));
        if (items == NULL) return false;
        sources->items = items;
        sources->capacity = capacity;
    }
    char *base_copy = budget_malloc(sheet->budget, base_length + 1u);
    if (base_copy == NULL) return false;
    memcpy(base_copy, base, base_length + 1u);
    size_t index = sources->count++;
    sources->items[index] = (StyleImageSourceContext) {
        .base_url = base_copy,
        .referrer_policy = policy
    };
    sources->retained_base_bytes += base_length + 1u;
    sheet->resolve_scratch->current_image_source_slot = (uint8_t) (index + 1u);
    *slot = sheet->resolve_scratch->current_image_source_slot;
    return true;
}

bool stylesheet_select_image_source_slot(Stylesheet *sheet,
                                                uint8_t slot)
{
    if (sheet == NULL) return false;
    sheet->resolve_scratch->current_image_source_slot = slot;
    if (slot == 0) {
        sheet->resolve_scratch->current_image_source_base = NULL;
        sheet->resolve_scratch->current_image_source_referrer_policy = NULL;
        return true;
    }
    if (sheet->image_sources == NULL
        || slot > sheet->image_sources->count) return false;
    const StyleImageSourceContext *source =
        &sheet->image_sources->items[slot - 1u];
    const char *policy = style_image_referrer_policy_name(
        source->referrer_policy);
    if (source->base_url == NULL || policy == NULL) return false;
    sheet->resolve_scratch->current_image_source_base = source->base_url;
    sheet->resolve_scratch->current_image_source_referrer_policy = policy;
    return true;
}

_Static_assert(STYLE_IMAGE_LONG_URL_CAPACITY <= UINT16_MAX,
               "a stored address's length is sixteen bits");

static const char *store_image_url(Stylesheet *sheet, const char *text,
                                   size_t length)
{
    if (sheet == NULL || text == NULL || length == 0
        || length >= STYLE_IMAGE_LONG_URL_CAPACITY) return NULL;
    uint8_t source_slot = 0;
    if (!stylesheet_current_image_source_slot(sheet, &source_slot)) {
        return NULL;
    }
    for (size_t i = 0; i < sheet->image_url_count; i++) {
        const char *stored = sheet->image_urls[i];
        const StyleImageReference *reference =
            (const StyleImageReference *)
                ((const unsigned char *) stored
                 - offsetof(StyleImageReference, reference));
        if (reference->source_slot == source_slot
            && reference->length == length
            && memcmp(stored, text, length) == 0) {
            return stored;
        }
    }
    /* Icon sheets often name hundreds of short paths. Share the original
       worst-case storage (including the pointer table) among them, with
       a separate bound on the linear lookup above. */
    const size_t bytes = sizeof(StyleImageReference) + length + 1u;
    const size_t allowance = STYLE_IMAGE_FULL_LENGTH_REFERENCES
        * (sizeof(StyleImageReference) + STYLE_IMAGE_URL_CAPACITY + sizeof(char *));
    const bool long_url = length >= STYLE_IMAGE_URL_CAPACITY;
    const size_t short_bytes =
        sheet->image_url_bytes - sheet->image_url_long_bytes;
    if (sheet->image_url_count >= STYLE_IMAGE_REFERENCE_LIMIT) return NULL;
    size_t capacity = sheet->image_url_capacity;
    if (sheet->image_url_count == capacity) {
        size_t limit = capacity < STYLE_IMAGE_FULL_LENGTH_REFERENCES
            ? STYLE_IMAGE_FULL_LENGTH_REFERENCES : STYLE_IMAGE_REFERENCE_LIMIT;
        capacity = capacity == 0 ? 8 : capacity * 2u;
        if (capacity > limit) capacity = limit;
    }
    if (long_url
            ? bytes > STYLE_IMAGE_LONG_URL_BYTES - sheet->image_url_long_bytes
            : short_bytes > allowance - capacity * sizeof(char *) - bytes)
        return NULL;
    if (capacity != sheet->image_url_capacity) {
        char **urls = budget_realloc(
            sheet->budget, sheet->image_urls,
            capacity * sizeof(*sheet->image_urls));
        if (urls == NULL) return NULL;
        sheet->image_urls = urls;
        sheet->image_url_capacity = capacity;
    }
    StyleImageReference *reference = budget_malloc(sheet->budget, bytes);
    if (reference == NULL) return NULL;
    reference->source_slot = source_slot;
    reference->length = (uint16_t) length;
    memcpy(reference->reference, text, length);
    reference->reference[length] = '\0';
    sheet->image_urls[sheet->image_url_count++] = reference->reference;
    sheet->image_url_bytes += bytes;
    if (long_url) sheet->image_url_long_bytes += bytes;
    return reference->reference;
}

bool stylesheet_image_url_source(const Stylesheet *sheet,
                                 const char *reference,
                                 const char **source_base_url,
                                 const char **source_referrer_policy)
{
    if (source_base_url != NULL) *source_base_url = NULL;
    if (source_referrer_policy != NULL) *source_referrer_policy = NULL;
    if (sheet == NULL || reference == NULL) return false;
    for (size_t i = 0; i < sheet->image_url_count; i++) {
        if (sheet->image_urls[i] != reference) continue;
        const StyleImageReference *stored =
            (const StyleImageReference *)
                ((const unsigned char *) reference
                 - offsetof(StyleImageReference, reference));
        if (stored->length != strlen(reference)) return false;
        if (stored->source_slot == 0) return true;
        if (sheet->image_sources == NULL
            || stored->source_slot > sheet->image_sources->count) {
            return false;
        }
        const StyleImageSourceContext *source =
            &sheet->image_sources->items[stored->source_slot - 1u];
        const char *policy = style_image_referrer_policy_name(
            source->referrer_policy);
        if (source->base_url == NULL || policy == NULL) return false;
        if (source_base_url != NULL) *source_base_url = source->base_url;
        if (source_referrer_policy != NULL) {
            *source_referrer_policy = policy;
        }
        return true;
    }
    return false;
}

/* An address in a value: the span between the quotes, or between the
   parentheses without the blanks around it. */
typedef struct {
    const char *start, *end;
    /* Just past the closing parenthesis. */
    const char *after;
    char quote;
} StyleUrlSpan;

/* Reads the address after `url(`. An unterminated one ends the value. */
static bool style_url_span(const char *at, const char *end, StyleUrlSpan *span)
{
    while (at < end && isspace((unsigned char) *at)) at++;
    span->quote = at < end && (*at == '\'' || *at == '"') ? *at++ : '\0';
    span->start = at;
    const char stop = span->quote != '\0' ? span->quote : ')';
    while (at < end && *at != stop) at += *at == '\\' && at + 1 < end ? 2 : 1;
    if (at >= end && span->quote != '\0') return false;
    span->end = at < end ? at : end;
    if (span->quote != '\0') {
        at++;
        while (at < end && isspace((unsigned char) *at)) at++;
    }
    span->after = at < end && *at == ')' ? at + 1 : at < end ? at : end;
    return true;
}

/* Decodes a span's escapes into `output`, NUL-terminated. */
static bool style_url_decode(const StyleUrlSpan *span, char *output,
                             size_t output_size, size_t *output_length)
{
    size_t url_length = 0;
    const char *at = span->start, *const end = span->end;
    while (at < end) {
        uint32_t codepoint = (unsigned char) *at++;
        if (codepoint == '\\') {
            if (at == end) return false;
            if (*at == '\n' || *at == '\f') {
                at++;
                continue;
            }
            if (*at == '\r') {
                at++;
                if (at < end && *at == '\n') at++;
                continue;
            }
            if (isxdigit((unsigned char) *at)) {
                codepoint = 0;
                size_t digits = 0;
                while (digits < 6 && at < end
                       && isxdigit((unsigned char) *at)) {
                    unsigned char digit = (unsigned char) *at++;
                    codepoint = codepoint * 16u
                        + (digit >= '0' && digit <= '9'
                           ? (unsigned) (digit - '0')
                           : (unsigned) (tolower(digit) - 'a' + 10));
                    digits++;
                }
                if (at < end && isspace((unsigned char) *at)) {
                    if (*at == '\r' && at + 1 < end && at[1] == '\n') at++;
                    at++;
                }
                if (codepoint == 0 || codepoint > 0x10ffffu
                    || (codepoint >= 0xd800u && codepoint <= 0xdfffu)) {
                    codepoint = 0xfffdu;
                }
            } else {
                codepoint = (unsigned char) *at++;
            }
        }
        unsigned char encoded[4];
        size_t encoded_length;
        if (codepoint <= 0x7fu) {
            encoded[0] = (unsigned char) codepoint;
            encoded_length = 1;
        } else if (codepoint <= 0x7ffu) {
            encoded[0] = (unsigned char) (0xc0u | (codepoint >> 6));
            encoded[1] = (unsigned char) (0x80u | (codepoint & 0x3fu));
            encoded_length = 2;
        } else if (codepoint <= 0xffffu) {
            encoded[0] = (unsigned char) (0xe0u | (codepoint >> 12));
            encoded[1] = (unsigned char) (
                0x80u | ((codepoint >> 6) & 0x3fu));
            encoded[2] = (unsigned char) (0x80u | (codepoint & 0x3fu));
            encoded_length = 3;
        } else {
            encoded[0] = (unsigned char) (0xf0u | (codepoint >> 18));
            encoded[1] = (unsigned char) (
                0x80u | ((codepoint >> 12) & 0x3fu));
            encoded[2] = (unsigned char) (
                0x80u | ((codepoint >> 6) & 0x3fu));
            encoded[3] = (unsigned char) (0x80u | (codepoint & 0x3fu));
            encoded_length = 4;
        }
        if (encoded_length > output_size - 1u - url_length) return false;
        memcpy(output + url_length, encoded, encoded_length);
        url_length += encoded_length;
    }
    if (span->quote == '\0') {
        while (url_length != 0
               && isspace((unsigned char) output[url_length - 1])) {
            url_length--;
        }
    }
    output[url_length] = '\0';
    *output_length = url_length;
    return url_length != 0;
}

/* A kept address's token: this byte, which no address starts with, and four
   hex digits, its place in the sheet's table. */
#define STYLE_IMAGE_TOKEN_MARK '\x01'
#define STYLE_IMAGE_TOKEN_LENGTH 5u

static const char *style_image_token(const Stylesheet *sheet, const char *text,
                                     size_t length)
{
    if (length < STYLE_IMAGE_TOKEN_LENGTH || text[0] != STYLE_IMAGE_TOKEN_MARK)
        return NULL;
    size_t index = 0;
    for (size_t i = 1; i < STYLE_IMAGE_TOKEN_LENGTH; i++) {
        unsigned char digit = (unsigned char) text[i];
        if (!isxdigit(digit)) return NULL;
        index = index * 16u + (size_t) (digit <= '9' ? digit - '0'
                                        : tolower(digit) - 'a' + 10);
    }
    return index < sheet->image_url_count ? sheet->image_urls[index] : NULL;
}

/* The next `url(` outside quotes from *at, or NULL. */
static const char *style_next_url(const char *at, const char *end)
{
    char quote = '\0';
    for (const char *start = at; at < end; at++) {
        if (*at == '\\') at++;
        else if (quote != '\0') {
            if (*at == quote) quote = '\0';
        } else if (*at == '\'' || *at == '"') quote = *at;
        else if (end - at > 4 && strncasecmp(at, "url(", 4) == 0
                 && (at == start || !(isalnum((unsigned char) at[-1])
                                      || at[-1] == '-' || at[-1] == '_')))
            return at;
    }
    return NULL;
}

static __attribute__((noinline)) const char *style_keep_long_url(
    Stylesheet *sheet, const StyleUrlSpan *span)
{
    size_t length = (size_t) (span->end - span->start);
    if (length >= STYLE_IMAGE_LONG_URL_CAPACITY) return NULL;
    if (span->quote == '\0') {
        /* A quote, a parenthesis or an inner blank needs quotes or an
           escape; without, the address is malformed. */
        while (length != 0
               && isspace((unsigned char) span->start[length - 1u])) length--;
        for (size_t i = 0; i < length; i++) {
            unsigned char byte = (unsigned char) span->start[i];
            if (byte == '\\') {
                /* Hex digits take the one blank that ends them. */
                unsigned digits = 0;
                while (digits < 6u && i + 1u < length
                       && isxdigit((unsigned char) span->start[i + 1u])) {
                    i++;
                    digits++;
                }
                if (digits == 0
                    || (i + 1u < length
                        && isspace((unsigned char) span->start[i + 1u]))) i++;
            } else if (byte == '"' || byte == '\'' || byte == '('
                       || isspace(byte)) return NULL;
        }
    } else if (memchr(span->start, '\\', length) == NULL
               && memchr(span->start, '\n', length) != NULL) return NULL;
    if (memchr(span->start, '\\', length) == NULL)
        return store_image_url(sheet, span->start, length);
    /* Decoding never makes an address longer than three bytes for the two of
       an escaped NUL. */
    size_t capacity = length + length / 2u + 1u, decoded_length = 0;
    char *decoded = budget_malloc(sheet->budget, capacity);
    const char *stored = NULL;
    if (decoded != NULL
        && style_url_decode(span, decoded, capacity, &decoded_length))
        stored = store_image_url(sheet, decoded, decoded_length);
    budget_free(sheet->budget, decoded);
    return stored;
}

bool style_shorten_image_urls(Stylesheet *sheet, const char **text,
                              size_t *length, char *buffer, size_t size)
{
    if (sheet == NULL || sheet->budget == NULL
        || sheet->resolve_scratch == NULL) return false;
    const char *at = *text, *const end = at + *length;
    size_t written = 0;
    bool replaced = false;
    for (;;) {
        const char *url = style_next_url(at, end);
        size_t plain = (size_t) ((url == NULL ? end : url + 4) - at);
        if (plain >= size - written) return false;
        memcpy(buffer + written, at, plain);
        written += plain;
        if (url == NULL) break;
        StyleUrlSpan span;
        if (!style_url_span(url + 4, end, &span)) return false;
        size_t address = (size_t) (span.end - span.start);
        if (address <= STYLE_IMAGE_TOKEN_LENGTH
            || span.start[0] == STYLE_IMAGE_TOKEN_MARK) {
            size_t rest = (size_t) (span.after - (url + 4));
            if (rest >= size - written) return false;
            memcpy(buffer + written, url + 4, rest);
            written += rest;
        } else {
            const char *stored = style_keep_long_url(sheet, &span);
            if (stored == NULL) return false;
            size_t index = sheet->image_url_count;
            while (index != 0 && sheet->image_urls[index - 1u] != stored)
                index--;
            if (index == 0 || size - written < STYLE_IMAGE_TOKEN_LENGTH + 4u)
                return false;
            const char quote[2] = {span.quote, '\0'};
            written += (size_t) snprintf(
                buffer + written, size - written, "%s%c%04x%s)", quote,
                STYLE_IMAGE_TOKEN_MARK, (unsigned) (index - 1u), quote);
            replaced = true;
        }
        at = span.after;
    }
    if (!replaced) return false;
    buffer[written] = '\0';
    *text = buffer;
    *length = written;
    return true;
}

char *style_expand_image_urls(const Stylesheet *sheet, const char *text)
{
    if (sheet == NULL || text == NULL
        || strchr(text, STYLE_IMAGE_TOKEN_MARK) == NULL) return NULL;
    char *output = NULL;
    size_t written = 0;
    /* Measured, then written. */
    for (unsigned pass = 0; pass < 2; pass++) {
        written = 0;
        char before = '\0';
        for (const char *at = text; *at != '\0';) {
            const char *stored = style_image_token(sheet, at, strlen(at));
            if (stored == NULL) {
                if (pass != 0) output[written] = *at;
                written++;
                before = *at++;
                continue;
            }
            for (const char *c = stored; *c != '\0'; c++) {
                /* As it must be written where the token stands. */
                bool escaped = *c == '\\' || (before != '(' ? *c == before
                    : *c == ')' || *c == '(' || *c == '"' || *c == '\''
                      || *c == ' ');
                if (pass != 0 && escaped) output[written] = '\\';
                if (escaped) written++;
                if (pass != 0) output[written] = *c;
                written++;
            }
            at += STYLE_IMAGE_TOKEN_LENGTH;
        }
        if (pass == 0) {
            output = budget_malloc(sheet->budget, written + 1u);
            if (output == NULL) return NULL;
        }
    }
    output[written] = '\0';
    return output;
}

/* Whether the pictures of a MIME type are decoded; `length` counts the
   quotes around it in type(). */
static bool style_image_type_decodes(const char *type, size_t length)
{
    static const char *const types[] = {
        "image/png", "image/jpeg", "image/svg+xml",
#ifndef TILEFINCH_DISABLE_WEBP
        "image/webp",
#endif
    };
    if (length < 2) return false;
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
        if (span_case_equal(type + 1, length - 2, types[i])) return true;
    return false;
}

/* The url() or string of the image-set() option to show, of those whose
   type can be decoded: the lowest density from 1x up, else the highest.
   `text` follows the parenthesis; *end becomes the option's end. */
static const char *style_image_set_option(const char *text, const char **end)
{
    size_t length = (size_t) (*end - text), depth = 1, close = 0;
    char quote = '\0';
    for (; close < length; close++) {
        char c = text[close];
        if (quote != '\0') {
            if (c == '\\') close++;
            else if (c == quote) quote = '\0';
        } else if (c == '"' || c == '\'') quote = c;
        else if (c == '(') depth++;
        else if (c == ')' && --depth == 0) break;
    }
    if (close >= length) return NULL;
    const char *best = NULL;
    double best_density = 0.0;
    size_t cursor = 0, start = 0, stop = 0;
    while (style_next_top_level(text, close, ',', &cursor, &start, &stop)) {
        size_t at = start, word = 0, word_end = 0;
        const char *image = NULL;
        double density = 1.0;
        bool usable = true;
        while (style_next_top_level_token(text, stop, &at, &word,
                                          &word_end)) {
            const char *token = text + word;
            char *unit = NULL;
            if (image == NULL) image = token;
            else if (strncasecmp(token, "type(", 5) == 0)
                usable = word_end - word > 6
                    && style_image_type_decodes(token + 5,
                                                word_end - word - 6u);
            else {
                density = strtod(token, &unit);
                if (strncasecmp(unit, "dpi", 3) == 0) density /= 96.0;
            }
        }
        if (image == NULL || !usable
            || (best != NULL && (best_density < 1.0
                    ? density <= best_density
                    : density < 1.0 || density >= best_density))) continue;
        best = image;
        best_density = density;
        *end = text + stop;
    }
    return best;
}

bool style_parse_image_url(Stylesheet *sheet, const char *text,
                            size_t length, const char **output)
{
    if (output == NULL) return false;
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *resolved = style_resolve_text(sheet, text, length, small);
    if (resolved == NULL) {
        return false;
    }
    if (strcmp(resolved, "none") == 0) {
        *output = NULL;
        return true;
    }
    const char *start = resolved, *end = resolved + strlen(resolved);
    const char *set = strstr(resolved, "image-set(");
    if (set != NULL) {
        start = style_image_set_option(set + 10, &end);
        if (start == NULL) return false;
    }
    if (set == NULL || (*start != '"' && *start != '\'')) {
        start = style_find_ignoring_case(start, "url(");
        if (start == NULL || start >= end) return false;
        /* Inside another function it is that function's operand, and only
           the prefixed cross-fade() shows an image. */
        int nesting = 0;
        for (const char *at = resolved; set == NULL && at < start; at++)
            nesting += (*at == '(') - (*at == ')');
        if (nesting != 0 && strstr(resolved, "-webkit-cross-fade(") == NULL)
            return false;
        start += 4;
    }
    StyleUrlSpan span;
    if (!style_url_span(start, end, &span)) return false;
    const char *stored = style_image_token(
        sheet, span.start, (size_t) (span.end - span.start));
    if (stored == NULL) {
        char decoded[STYLE_IMAGE_URL_CAPACITY];
        size_t url_length = 0;
        if (!style_url_decode(&span, decoded, sizeof(decoded), &url_length))
            return false;
        stored = store_image_url(sheet, decoded, url_length);
    }
    if (stored == NULL) return false;
    *output = stored;
    return true;
}

/* Whether a layer before the last holds a color, which makes the whole
   (substituted) background shorthand invalid. */
static bool style_background_layers_invalid(const Stylesheet *sheet,
                                     const char *text, size_t length)
{
    size_t layer = 0, start = 0, end = 0;
    bool colored = false;
    while (style_next_top_level(text, length, ',', &layer, &start, &end)) {
        size_t cursor = 0, at = 0, stop = 0;
        while (style_next_top_level_token(text + start, end - start,
                                          &cursor, &at, &stop)) {
            uint32_t color = 0;
            uint8_t alpha = 0;
            const char *token = text + start + at;
            size_t size = stop - at;
            if (span_case_equal(token, size, "currentcolor")
                || style_parse_color_with_alpha(sheet, token, size,
                                                &color, &alpha)) {
                if (layer <= length || colored) return true;
                colored = true;
                continue;
            }
            /* A word is a keyword or no part of a background; a function
               makes an image, a color or a length. */
            size_t word = 0;
            while (word < size && (isalnum((unsigned char) token[word])
                                   || token[word] == '-'
                                   || token[word] == '_')) word++;
            if (word < size && token[word] == '(') {
                if (!style_names_image_function(token, size)
                    && !style_math_function(token, size)
                    && style_word_set(
                           token, word,
                           "rgb|rgba|hsl|hsla|hwb|lab|lch|oklab|oklch|color"
                           "|color-mix|light-dark|contrast-color|alpha"
                           "|device-cmyk|var|attr|if") == 0) return true;
            } else if (style_is_identifier(token, word)
                       && style_word_set(
                           token, word,
                           "none|repeat|repeat-x|repeat-y|no-repeat|space"
                           "|round|scroll|fixed|local|border-box|padding-box"
                           "|content-box|text|border-area|cover|contain|auto"
                           "|left|right|top|bottom|center|x-start|x-end"
                           "|y-start|y-end|inherit|initial|unset|revert"
                           "|revert-layer|revert-rule") == 0) {
                return true;
            }
        }
    }
    return false;
}

static bool style_parse_background_shorthand_color(
    const Stylesheet *sheet, const char *resolved, size_t length,
    uint32_t *color, uint8_t *alpha, bool *transparent, bool *current_color)
{
    bool found = false;
    *transparent = false;
    *current_color = false;
    size_t cursor = 0, at = 0, end = 0;
    /* Only the last layer may hold the color. */
    size_t layer = 0, last = 0;
    while (style_next_top_level(resolved, length, ',', &layer, &at, &end))
        last = at;
    cursor = last;
    while (style_next_top_level_token(resolved, length, &cursor, &at, &end)) {
        uint32_t candidate = 0;
        uint8_t candidate_alpha = 255;
        if (span_case_equal(resolved + at, end - at, "currentcolor")) {
            *current_color = true;
            *transparent = false;
            *alpha = 255;
            found = true;
        } else if (style_parse_color_with_alpha(sheet, resolved + at, end - at,
                                   &candidate, &candidate_alpha)) {
            *current_color = false;
            *color = candidate;
            *alpha = candidate_alpha;
            *transparent = candidate_alpha == 0;
            found = true;
        }
    }
    return found;
}

static bool background_position_keyword(const char *token, size_t length)
{
    return span_case_equal(token, length, "left")
        || span_case_equal(token, length, "right")
        || span_case_equal(token, length, "top")
        || span_case_equal(token, length, "bottom")
        || span_case_equal(token, length, "center");
}

static bool background_length_token(const char *token, size_t length)
{
    if (length == 0) return false;
    char c = token[0];
    return style_math_function(token, length) || c == '-' || c == '+'
        || c == '.' || isdigit((unsigned char) c);
}

/* Where the top-level segment starting at `at` ends: at `separator`, or at
   any whitespace when `separator` is zero, outside parentheses, quoted
   strings and backslash escapes (an escaped quote neither opens nor closes
   a string, as in layer_component_next).  The one CSS component scanner
   behind both iterators below. */
static size_t top_level_segment_end(const char *text, size_t length,
                                    size_t at, char separator)
{
    int depth = 0;
    char quote = 0;
    while (at < length) {
        char c = text[at];
        if (c == '\\' && at + 1u < length) { at += 2u; continue; }
        if (quote != 0) {
            if (c == quote) quote = 0;
            at++;
            continue;
        }
        if (c == '\'' || c == '"') { quote = c; at++; continue; }
        if (c == '(') depth++;
        else if (c == ')') {
            /* No space is needed after a function: rgb(1,2,3)solid is two
               tokens. */
            if (depth > 0 && --depth == 0 && separator == 0
                && at + 1u < length
                && strchr("),/", text[at + 1u]) == NULL) return at + 1u;
        }
        else if (depth == 0
                 && (separator == 0 ? isspace((unsigned char) c) != 0
                                    : c == separator)) break;
        at++;
    }
    return at;
}

/* Paren/quote-aware top-level list iterator, shared by the multi-layer
   background shorthand and by gradient argument parsing so the engine keeps
   exactly one CSS list splitter.  *cursor starts at zero; each call writes
   the next whitespace-trimmed segment and returns false once the list is
   exhausted.  A separator inside url()/rgb()/linear-gradient() or inside a
   quoted string never splits. */
bool style_next_top_level(const char *text, size_t length, char separator,
                          size_t *cursor, size_t *start, size_t *end)
{
    if (text == NULL || cursor == NULL || start == NULL || end == NULL) {
        return false;
    }
    if (*cursor > length) return false;
    size_t segment_start = *cursor;
    size_t segment_end = top_level_segment_end(
        text, length, segment_start, separator);
    *cursor = (separator == 0 && segment_end < length
               && !isspace((unsigned char) text[segment_end]))
        ? segment_end : segment_end + 1;
    while (segment_start < segment_end
           && isspace((unsigned char) text[segment_start])) segment_start++;
    while (segment_end > segment_start
           && isspace((unsigned char) text[segment_end - 1])) segment_end--;
    *start = segment_start;
    *end = segment_end;
    return true;
}

bool style_next_top_level_token(const char *text, size_t length,
                                size_t *cursor, size_t *start, size_t *end)
{
    if (text == NULL || cursor == NULL || start == NULL || end == NULL) {
        return false;
    }
    size_t at = *cursor;
    while (at < length && isspace((unsigned char) text[at])) at++;
    if (at >= length) {
        *cursor = length;
        return false;
    }
    *start = at;
    *end = top_level_segment_end(text, length, at, 0);
    *cursor = *end;
    return true;
}

/* Preserve a corner keyword until paint knows the tile's aspect ratio.
   A prefixed gradient names the side it starts from, without "to". */
static bool gradient_side_angle(const char *text, size_t length,
                                bool prefixed, uint16_t *angle)
{
    static const struct { const char *name; uint16_t angle; } sides[] = {
        {"to top", 0}, {"to right", 90}, {"to bottom", 180}, {"to left", 270},
        {"to top right", 45}, {"to right top", 45},
        {"to bottom right", 135}, {"to right bottom", 135},
        {"to bottom left", 225}, {"to left bottom", 225},
        {"to top left", 315}, {"to left top", 315}
    };
    /* Collapse internal whitespace runs so "to  top   right" compares. */
    char normalized[24];
    size_t out = 0;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char) text[i];
        if (isspace(c)) {
            if (out == 0 || normalized[out - 1] == ' ') continue;
            c = ' ';
        }
        if (out + 1 >= sizeof(normalized)) return false;
        normalized[out++] = (char) tolower(c);
    }
    while (out != 0 && normalized[out - 1] == ' ') out--;
    normalized[out] = '\0';
    for (size_t i = 0; i < sizeof(sides) / sizeof(sides[0]); i++) {
        if (strcmp(normalized, sides[i].name + (prefixed ? 3 : 0)) == 0) {
            *angle = (uint16_t) ((sides[i].angle + (prefixed ? 180u : 0u))
                                 % 360u);
            if (*angle % 90u) *angle |= STYLE_GRADIENT_CORNER;
            return true;
        }
    }
    return false;
}

static bool gradient_angle_value(const char *text, size_t length,
                                 uint16_t *angle)
{
    double parsed = 0.0;
    if (!style_parse_angle_degrees(text, length, true, &parsed)) return false;
    double normalized = fmod(parsed, 360.0);
    if (normalized < 0.0) normalized += 360.0;
    *angle = (uint16_t) (normalized + 0.5);
    if (*angle >= 360) *angle = 0;
    return true;
}

static int16_t gradient_fixed(double value, double scale)
{
    value *= scale;
    if (value > INT16_MAX) return INT16_MAX;
    if (value < INT16_MIN) return INT16_MIN;
    return (int16_t) (value < 0.0 ? value - 0.5 : value + 0.5);
}

/* A length, a percentage or a calc() of both; a bare number only where it is
   zero. */
static bool gradient_length(const Stylesheet *sheet, const char *text,
                            size_t length, double *percent, double *pixels)
{
    *percent = *pixels = 0.0;
    return style_math_length(sheet, text, length, NULL, pixels, percent);
}

typedef struct {
    int16_t position;
    int16_t pixels;
} GradientOffset;

static bool gradient_stop_offset(const Stylesheet *sheet, const char *text,
                                 size_t length, bool angles,
                                 GradientOffset *offset)
{
    double percent = 0.0, pixels = 0.0;
    if (angles && style_parse_angle_degrees(text, length, true, &percent))
        percent /= 3.6;
    else if (!gradient_length(sheet, text, length, &percent, &pixels)) return false;
    offset->position = gradient_fixed(percent * 255.0 / 100.0, 1.0);
    offset->pixels = gradient_fixed(pixels, 4.0);
    if (offset->pixels == STYLE_GRADIENT_STOP_AUTO) offset->pixels++;
    return !angles || pixels == 0.0;
}

/* The next word of a value; a function's arguments belong to its word, and
   the word ends with them. */
static bool gradient_next_word(const char *text, size_t length, size_t *at,
                               const char **word, size_t *word_length)
{
    while (*at < length && isspace((unsigned char) text[*at])) (*at)++;
    if (*at >= length) return false;
    size_t start = *at;
    unsigned depth = 0;
    while (*at < length) {
        char c = text[*at];
        if (depth == 0 && isspace((unsigned char) c)) break;
        (*at)++;
        if (c == '(') depth++;
        else if (c == ')' && depth != 0 && --depth == 0) break;
    }
    *word = text + start;
    *word_length = *at - start;
    return true;
}

/* The <position> after `at`: one to four words. */
static bool gradient_center(const Stylesheet *sheet, const char *text,
                            size_t length, StyleGradient *gradient)
{
    double percent[2] = {50.0, 50.0}, pixels[2] = {0.0, 0.0};
    bool set[2] = {false, false};
    const char *word;
    size_t word_length, at = 0;
    unsigned words = 0;
    int edge = -1;      /* The axis whose side keyword may take an offset. */
    bool far_edge = false, swapped = false;
    while (gradient_next_word(text, length, &at, &word, &word_length)) {
        if (++words > 4u) return false;
        int axis = -1;
        bool far = false;
        if (span_case_equal(word, word_length, "left")) axis = 0;
        else if (span_case_equal(word, word_length, "right"))
            axis = 0, far = true;
        else if (span_case_equal(word, word_length, "top")) axis = 1;
        else if (span_case_equal(word, word_length, "bottom"))
            axis = 1, far = true;
        if (axis >= 0) {
            if (set[axis]) {
                /* `center left`: the center was the other axis's. */
                if (words != 2u || swapped || axis != 0 || percent[0] != 50.0)
                    return false;
                set[1] = true;
            }
            set[axis] = true;
            swapped = swapped || (axis == 1 && words == 1u);
            percent[axis] = far ? 100.0 : 0.0;
            edge = axis;
            far_edge = far;
            continue;
        }
        double value_percent = 50.0, value_pixels = 0.0;
        bool center = span_case_equal(word, word_length, "center");
        if (!center && !gradient_length(sheet, word, word_length,
                                        &value_percent, &value_pixels))
            return false;
        if (!center && edge >= 0 && (words > 2u || at < length)) {
            percent[edge] = far_edge ? 100.0 - value_percent : value_percent;
            pixels[edge] = far_edge ? -value_pixels : value_pixels;
            edge = -1;
            continue;
        }
        axis = swapped ? 0 : set[0] ? 1 : 0;
        if (set[axis]) return false;
        set[axis] = true;
        percent[axis] = value_percent;
        pixels[axis] = value_pixels;
        edge = -1;
    }
    if (words == 0) return false;
    for (unsigned axis = 0; axis < 2u; axis++) {
        gradient->center[axis].percent_q6 = gradient_fixed(percent[axis], 64.0);
        gradient->center[axis].pixels_q2 = gradient_fixed(pixels[axis], 4.0);
    }
    return true;
}

/* `[from <angle>]? [at <position>]?` of a conic gradient. */
static bool gradient_conic_header(const Stylesheet *sheet, const char *text,
                                  size_t length, StyleGradient *gradient)
{
    const char *word;
    size_t word_length, at = 0;
    if (!gradient_next_word(text, length, &at, &word, &word_length))
        return false;
    if (span_case_equal(word, word_length, "from")) {
        if (!gradient_next_word(text, length, &at, &word, &word_length)
            || !gradient_angle_value(word, word_length, &gradient->angle))
            return false;
        if (!gradient_next_word(text, length, &at, &word, &word_length))
            return true;
    }
    return span_case_equal(word, word_length, "at")
        && gradient_center(sheet, text + at, length - at, gradient);
}

/* `[<shape> || <size>]? [at <position>]?` of a radial gradient. */
static bool gradient_radial_header(const Stylesheet *sheet, const char *text,
                                   size_t length, StyleGradient *gradient)
{
    static const char *const extents[] = {
        [STYLE_GRADIENT_FARTHEST_CORNER] = "farthest-corner",
        [STYLE_GRADIENT_CLOSEST_SIDE] = "closest-side",
        [STYLE_GRADIENT_CLOSEST_CORNER] = "closest-corner",
        [STYLE_GRADIENT_FARTHEST_SIDE] = "farthest-side"
    };
    const char *word;
    size_t word_length, at = 0;
    unsigned radii = 0;
    bool circle = false, ellipse = false, extent = false, any = false;
    while (gradient_next_word(text, length, &at, &word, &word_length)) {
        any = true;
        if (span_case_equal(word, word_length, "at")) {
            if (!gradient_center(sheet, text + at, length - at, gradient))
                return false;
            break;
        }
        if (span_case_equal(word, word_length, "circle")) {
            if (circle || ellipse) return false;
            circle = true;
            continue;
        }
        if (span_case_equal(word, word_length, "ellipse")) {
            if (circle || ellipse) return false;
            ellipse = true;
            continue;
        }
        bool matched = false;
        for (uint8_t i = 0; i < 4u && !matched; i++) {
            matched = span_case_equal(word, word_length, extents[i]);
            if (matched) gradient->flags |= i;
        }
        if (matched) {
            if (extent) return false;
            extent = true;
            continue;
        }
        double percent = 0.0, pixels = 0.0;
        if (radii == 2u || !gradient_length(sheet, word, word_length,
                                            &percent, &pixels)
            || percent < 0.0 || (percent == 0.0 && pixels < 0.0))
            return false;
        gradient->radius[radii].percent_q6 = gradient_fixed(percent, 64.0);
        gradient->radius[radii++].pixels_q2 = gradient_fixed(pixels, 4.0);
    }
    if (!any || (radii != 0 && extent) || (radii == 1u && ellipse)
        || (radii == 2u && circle)
        || (radii == 1u && gradient->radius[0].percent_q6 != 0)) return false;
    if (radii == 1u) {
        gradient->radius[1] = gradient->radius[0];
        circle = true;
    }
    if (radii != 0) gradient->flags |= STYLE_GRADIENT_RADII;
    if (circle) gradient->angle |= STYLE_GRADIENT_RADIAL_CIRCLE;
    return true;
}

/* A gradient header without its colour interpolation method (CSS Images 4:
   `to left in oklab`, `in oklch longer hue 45deg`), which may sit before or
   after the direction. The ramp is interpolated in sRGB whatever the
   method, as it always was for a header that is only `in <space>`.
   Tailwind v4 writes every gradient direction as `to <side> in oklab`.
   False when the header has no well-formed method. */
static bool gradient_header_without_interpolation(
    const char *text, size_t length, char *output, size_t output_size)
{
    bool found = false;
    size_t written = 0;
    for (size_t at = 0; at < length;) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        if (at >= length) break;
        size_t start = at;
        while (at < length && !isspace((unsigned char) text[at])) at++;
        const char *token = text + start;
        size_t token_length = at - start;
        if (!found && span_case_equal(token, token_length, "in")) {
            unsigned space = 0;
            size_t method = color_interpolation_method(
                text + start, length - start, &space);
            if (method == 0) return false;
            found = true;
            at = start + method;
            continue;
        }
        if (token_length + (written != 0) >= output_size - written)
            return false;
        if (written != 0) output[written++] = ' ';
        memcpy(output + written, token, token_length);
        written += token_length;
    }
    if (!found || output_size == 0) return false;
    output[written] = '\0';
    return true;
}

/* The color halfway between two stops, weighed by alpha as the ramp is. */
static uint32_t gradient_halfway(uint32_t from, uint32_t to)
{
    unsigned from_alpha = from >> 24, to_alpha = to >> 24;
    unsigned weight = from_alpha + to_alpha;
    if (weight == 0) return from & 0x00ffffffu;
    uint32_t color = (uint32_t) ((weight + 1u) / 2u) << 24;
    for (unsigned bits = 0; bits < 24u; bits += 8u)
        color |= (uint32_t) (((from >> bits & 255u) * from_alpha
                              + (to >> bits & 255u) * to_alpha
                              + weight / 2u) / weight) << bits;
    return color;
}

bool style_mix_blend_mode(const char *value, size_t length, unsigned *mode)
{
    static const char *const names[] = {
        "normal", "multiply", "screen", "darken", "lighten", "overlay",
        "hard-light", "soft-light", "color-dodge", "color-burn",
        "difference", "exclusion"
    };
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (!span_case_equal(value, length, names[i])) continue;
        *mode = i;
        return true;
    }
    return false;
}

/* The length of the gradient function's name with its parenthesis, or 0, and
   its STYLE_GRADIENT_RADIAL, _CONIC and _REPEATING bits.
   -webkit-linear-gradient() is the linear one with other directions. */
static size_t gradient_function(const char *text, size_t length,
                                uint16_t *kind, bool *prefixed)
{
    size_t at = 0;
    *prefixed = length > 8 && strncasecmp(text, "-webkit-", 8) == 0;
    if (*prefixed) at = 8;
    *kind = 0;
    if (length - at > 10 && strncasecmp(text + at, "repeating-", 10) == 0) {
        *kind = STYLE_GRADIENT_REPEATING;
        at += 10;
    }
    size_t word = 6;
    if (length - at >= 15 && strncasecmp(text + at, "conic", 5) == 0) {
        *kind |= STYLE_GRADIENT_CONIC;
        word = 5;
    } else if (length - at < 16) {
        return 0;
    } else if (strncasecmp(text + at, "radial", 6) == 0) {
        *kind |= STYLE_GRADIENT_RADIAL;
    } else if (strncasecmp(text + at, "linear", 6) != 0) {
        return 0;
    }
    if (strncasecmp(text + at + word, "-gradient(", 10) != 0
        || (*prefixed && (*kind & ~STYLE_GRADIENT_REPEATING) != 0)) return 0;
    return at + word + 10;
}

/* A number of -webkit-gradient(), or a side as a percentage; `unit` becomes
   '%' or 'p' unless the number is 0. */
static double legacy_gradient_number(const char *text, size_t length,
                                     char *unit)
{
    static const char *const sides[] = {"left", "top", "center", "center",
                                        "right", "bottom"};
    char *end = NULL;
    double number = strtod(text, &end);
    for (unsigned i = 0; i < 6u; i++) {
        if (!span_case_equal(text, length, sides[i])) continue;
        *unit = '%';
        return i / 2u * 50.0;
    }
    if (number != 0.0)
        *unit = end < text + length && *end == '%' ? '%' : 'p';
    return number;
}

/* -webkit-gradient(linear, from, to, stops) and (radial, center, radius,
   center, radius, stops) in the words of linear-gradient() along the longer
   axis between the points, and of radial-gradient() about the second center.
   Owned text, or NULL for anything else. */
static __attribute__((noinline)) char *legacy_gradient_text(
    Stylesheet *sheet, const char *value, size_t length)
{
    static const char name[] = "-webkit-gradient(";
    enum { NAME = sizeof(name) - 1 };
    if (length <= NAME || value[length - 1] != ')'
        || strncasecmp(value, name, NAME) != 0) return NULL;
    value += NAME;
    length -= NAME + 1u;
    double point[4] = {0}, radius[2] = {0};
    char unit[2] = {0};
    size_t cursor = 0, start = 0, end = 0;
    if (!style_next_top_level(value, length, ',', &cursor, &start, &end))
        return NULL;
    bool radial = span_case_equal(value + start, end - start, "radial");
    if (!radial && !span_case_equal(value + start, end - start, "linear"))
        return NULL;
    char center_unit[2] = {'%', '%'};
    for (unsigned i = 0; i < (radial ? 4u : 2u); i++) {
        if (!style_next_top_level(value, length, ',', &cursor, &start, &end))
            return NULL;
        if (radial && (i & 1u) != 0) {
            radius[i / 2u] = legacy_gradient_number(value + start, end - start,
                                                    &unit[0]);
            continue;
        }
        size_t at = start, from = 0, to = 0;
        for (unsigned axis = 0; axis < 2u; axis++) {
            if (!style_next_top_level_token(value, end, &at, &from, &to))
                return NULL;
            point[(radial ? i : 2u * i) + axis] = legacy_gradient_number(
                value + from, to - from,
                radial ? &center_unit[axis] : &unit[axis]);
        }
    }
    size_t room = 3u * length + 96u, used = 0;
    char *text = budget_malloc(sheet->budget, room);
    if (text == NULL) return NULL;
    double from = radius[0], to = radius[1];
    char measure = 'p';
    if (radial) {
        used = (size_t) snprintf(
            text, room, "radial-gradient(circle %gpx at %g%s %g%s", to,
            point[2], center_unit[0] == '%' ? "%" : "px",
            point[3], center_unit[1] == '%' ? "%" : "px");
    } else {
        double across = point[2] - point[0], down = point[3] - point[1];
        unsigned axis = fabs(across) > fabs(down) ? 0 : 1u;
        bool corner = across != 0.0 && fabs(across) == fabs(down);
        measure = unit[axis] == 'p' ? 'p' : '%';
        from = point[axis];
        to = point[axis + 2u];
        /* The line of a rising percentage counts from its other end. */
        if (to < from && measure == '%') {
            from = 100.0 - from;
            to = 100.0 - to;
        }
        used = (size_t) snprintf(
            text, room, "linear-gradient(to%s%s",
            axis == 0 && !corner ? "" : down < 0.0 ? " top" : " bottom",
            axis != 0 && !corner ? "" : across < 0.0 ? " left" : " right");
    }
    /* The stops in the order of their places. */
    double last = -1.0;
    size_t last_at = 0, stops = cursor;
    for (unsigned count = 0; count < STYLE_GRADIENT_STOP_LIMIT; count++) {
        double best = HUGE_VAL;
        size_t color = 0, color_end = 0, best_at = 0;
        cursor = stops;
        while (style_next_top_level(value, length, ',', &cursor, &start,
                                    &end)) {
            static const char *const names[] = {"from(", "to(", "color-stop("};
            unsigned kind = 0;
            while (kind < 3u && strncasecmp(value + start, names[kind],
                                            strlen(names[kind])) != 0) kind++;
            if (kind == 3u || value[end - 1u] != ')') {
                budget_free(sheet->budget, text);
                return NULL;
            }
            size_t inner = start + strlen(names[kind]), at = 0, a = 0, b = 0;
            size_t inner_length = end - 1u - inner;
            double place = kind;
            if (kind == 2u) {
                char percent = 0;
                (void) style_next_top_level(value + inner, inner_length, ',',
                                            &at, &a, &b);
                place = legacy_gradient_number(value + inner + a, b - a,
                                               &percent);
                if (percent == '%') place /= 100.0;
                place = place < 0.0 ? 0.0 : place > 1.0 ? 1.0 : place;
                if (at > inner_length) at = inner_length;
            }
            if (place < last || (place == last && start <= last_at)
                || place >= best) continue;
            best = place;
            best_at = start;
            color = inner + at;
            color_end = inner + inner_length;
        }
        if (best == HUGE_VAL) break;
        last = best;
        last_at = best_at;
        used += (size_t) snprintf(
            text + used, room - used, ",%.*s %.5g%s",
            (int) (color_end - color), value + color,
            from + (to - from) * best, measure == 'p' ? "px" : "%");
        if (used + 2u > room) break;
    }
    if (used + 2u > room) {
        budget_free(sheet->budget, text);
        return NULL;
    }
    memcpy(text + used, ")", 2);
    return text;
}

/* Whether a component value is a picture: url(), image-set(), a gradient or
   cross-fade(), which shows its first picture. */
static bool style_image_function(const char *text, size_t length)
{
    uint16_t kind = 0;
    bool prefixed = false;
    if (length > 4 && strncasecmp(text, "url(", 4) == 0) return true;
    if (length > 17 && strncasecmp(text, "-webkit-gradient(", 17) == 0)
        return true;
    if (gradient_function(text, length, &kind, &prefixed) != 0) return true;
    if (length > 8 && strncasecmp(text, "-webkit-", 8) == 0) {
        text += 8;
        length -= 8;
    }
    return length > 11 && (strncasecmp(text, "image-set(", 10) == 0
                           || strncasecmp(text, "cross-fade(", 11) == 0);
}

const void *style_paint_run(Stylesheet *sheet, const void *data, size_t size)
{
    if (sheet == NULL || sheet->budget == NULL || size == 0) return NULL;
    if (sheet->paint_storage == NULL) {
        sheet->paint_storage = budget_calloc(sheet->budget, 1,
                                             sizeof(*sheet->paint_storage));
        if (sheet->paint_storage == NULL) return NULL;
    }
    StylePaintStorage *storage = sheet->paint_storage;
    const uint8_t *bytes = data;
    uint32_t hash = 0;
    for (size_t at = 0; at < size; at += sizeof(hash)) {
        uint32_t word = 0;
        memcpy(&word, bytes + at, sizeof(word));
        hash = (hash ^ word) * UINT32_C(0x01000193);
        hash ^= hash >> 15;
    }
    StylePaintRun **bucket = &storage->runs[hash % STYLE_PAINT_RUN_BUCKETS];
    for (const StylePaintRun *run = *bucket; run != NULL; run = run->next)
        if (run->hash == hash && run->size == size
            && memcmp(run + 1, data, size) == 0) return run + 1;
    StylePaintRun *run = budget_malloc(sheet->budget, sizeof(*run) + size);
    if (run == NULL) return NULL;
    *run = (StylePaintRun) {*bucket, (uint32_t) size, hash};
    memcpy(run + 1, data, size);
    *bucket = run;
    storage->run_bytes += sizeof(*run) + size;
    return run + 1;
}

/* The entries of a comma-separated value: at least one. */
static size_t style_list_length(const char *text, size_t length)
{
    size_t cursor = 0, start = 0, end = 0, count = 0;
    while (style_next_top_level(text, length, ',', &cursor, &start, &end))
        count++;
    return count;
}

/* A gradient being read. */
typedef struct {
    StyleGradientStop stop;
    bool positioned;
    /* A midpoint: it takes the color halfway between its neighbours. */
    bool hint;
} GradientDraftStop;

/* One `<color> [offset]{0,2}` or midpoint, as one or two stops at
   stops[*count]. */
static bool gradient_parse_stop(const Stylesheet *sheet, const char *segment,
                                size_t length, bool angles,
                                GradientDraftStop *stops, size_t *count,
                                bool *lengths)
{
    size_t color_length = length;
    GradientOffset offsets[2];
    unsigned offset_count = 0;
    while (offset_count < 2u) {
        size_t split = color_length;
        unsigned depth = 0;
        while (split != 0) {
            char c = segment[split - 1];
            if (depth == 0 && (isspace((unsigned char) c)
                               || (c == ')' && split != color_length)))
                break;
            if (c == ')') depth++;
            else if (c == '(' && depth != 0) depth--;
            split--;
        }
        if (!gradient_stop_offset(sheet, segment + split,
                                  color_length - split, angles,
                                  &offsets[offset_count])) break;
        *lengths = *lengths || offsets[offset_count].pixels != 0;
        offset_count++;
        color_length = split;
        while (color_length != 0
               && isspace((unsigned char) segment[color_length - 1])) {
            color_length--;
        }
        if (color_length == 0) break;
    }
    GradientDraftStop *stop = &stops[*count];
    if (color_length == 0) {
        if (offset_count != 1u || *count == 0 || stop[-1].hint) return false;
        *stop = (GradientDraftStop) {
            {0, offsets[0].position, offsets[0].pixels}, true, true};
        (*count)++;
        return true;
    }
    uint32_t color = STYLE_GRADIENT_CURRENT_COLOR_ARGB;
    uint8_t alpha = 0;
    if (!span_case_equal(segment, color_length, "currentcolor")
        && !style_parse_component_color(sheet, segment, color_length,
                                         &color, &alpha)) return false;
    /* Two offsets duplicate the complete stop; they were read last to
       first. */
    for (unsigned i = offset_count == 2u ? 2u : 1u; i-- != 0; stop++) {
        *stop = (GradientDraftStop) {
            {((uint32_t) alpha << 24) | (color & 0x00ffffffu), 0, 0},
            offset_count != 0, false};
        if (offset_count != 0) {
            stop->stop.position = offsets[i].position;
            stop->stop.pixels = offsets[i].pixels;
        }
        (*count)++;
    }
    return true;
}

/* Fills in omitted offsets: the ends default to 0% and 100%, interior runs
   are distributed evenly between their bracketing neighbours, and the whole
   list is forced non-decreasing (CSS 'Coloring the Gradient Line'). Pixels
   compare with percentages only once the line's length is known, so a ramp
   that mixes them (`lengths`) is completed when painted. */
static void gradient_place_stops(GradientDraftStop *stops, size_t count,
                                 bool lengths)
{
    if (!stops[count - 1].positioned) stops[count - 1].stop.position = 255;
    stops[0].positioned = stops[count - 1].positioned = true;
    for (size_t i = 1; i < count; i++) {
        if (stops[i].hint)
            stops[i].stop.argb = gradient_halfway(stops[i - 1].stop.argb,
                                                  stops[i + 1].stop.argb);
        if (lengths) {
            if (!stops[i].positioned)
                stops[i].stop.pixels = STYLE_GRADIENT_STOP_AUTO;
            continue;
        }
        int low = stops[i - 1].stop.position;
        if (!stops[i].positioned) {
            size_t next = i + 1;
            while (!stops[next].positioned) next++;
            int high = stops[next].stop.position;
            for (size_t j = i; j < next; j++) {
                stops[j].stop.position = (int16_t) (low
                    + (high - low) * (int) (j - (i - 1))
                      / (int) (next - (i - 1)));
                stops[j].positioned = true;
            }
        }
        if (stops[i].stop.position < low) stops[i].stop.position = (int16_t) low;
    }
}

/* Colour interpolation clauses are accepted and resolved into the engine's
   sRGB ramp; a midpoint between two stops becomes a stop halfway in color. */
static bool gradient_parse_words(Stylesheet *sheet, const char *value,
                                 size_t value_length, StyleGradient *gradient)
{
    uint16_t kind = 0;
    bool prefixed = false;
    size_t prefix_length = gradient_function(value, value_length, &kind,
                                             &prefixed);
    if (prefix_length == 0 || value_length <= prefix_length
        || value[value_length - 1] != ')') return false;
    const char *inner = value + prefix_length;
    size_t inner_length = value_length - prefix_length - 1;
    bool centered =
        (kind & (STYLE_GRADIENT_RADIAL | STYLE_GRADIENT_CONIC)) != 0;
    bool conic = (kind & STYLE_GRADIENT_CONIC) != 0;
    StyleGradient head = {0};
    if (centered)
        head.center[0].percent_q6 = head.center[1].percent_q6 = 50 * 64;
    else
        head.angle = 180;

    size_t cursor = 0, start = 0, end = 0;
    (void) style_next_top_level(inner, inner_length, ',', &cursor, &start,
                                &end);
    char header[128];
    const char *text = inner + start;
    size_t length = end - start;
    if (gradient_header_without_interpolation(text, length, header,
                                              sizeof(header))) {
        text = header;
        length = strlen(header);
    }
    StyleGradient parsed = head;
    if (length == 0) {
        if (end == start) return false;
    } else if (!centered && gradient_side_angle(text, length, prefixed,
                                                &head.angle)) {
    } else if (!centered && gradient_angle_value(text, length, &head.angle)) {
        /* The prefixed angles count from the right, leftwards. */
        if (prefixed) head.angle = (uint16_t) ((450u - head.angle) % 360u);
    } else if (centered && (conic
                   ? gradient_conic_header(sheet, text, length, &parsed)
                   : gradient_radial_header(sheet, text, length, &parsed))) {
        head = parsed;
    } else {
        cursor = 0;
    }

    /* Each entry gives two stops at most. */
    GradientDraftStop small[12], *stops = small;
    size_t room = 2u * style_list_length(inner, inner_length);
    if (room > sizeof(small) / sizeof(small[0])) {
        stops = budget_malloc(sheet->budget, room * sizeof(*stops));
        /* The leading ones do without. */
        if (stops == NULL) {
            stops = small;
            room = sizeof(small) / sizeof(small[0]);
        }
    }
    size_t count = 0;
    bool lengths = false, valid = true;
    while (valid && count + 2u <= room
           && style_next_top_level(inner, inner_length, ',', &cursor,
                                   &start, &end))
        valid = end != start && gradient_parse_stop(
            sheet, inner + start, end - start, conic, stops, &count, &lengths);
    valid = valid && count >= 2u && !stops[count - 1].hint;
    if (valid) {
        gradient_place_stops(stops, count, lengths);
        size_t retained = count < STYLE_GRADIENT_STOP_LIMIT
            ? count : STYLE_GRADIENT_STOP_LIMIT;
        /* The list closes up in place: a stop is never longer than its
           draft. */
        StyleGradientStop *list = (StyleGradientStop *) stops;
        uint8_t current = 0;
        for (size_t i = 0; i < retained; i++) {
            StyleGradientStop stop =
                stops[i * (count - 1u) / (retained - 1u)].stop;
            if (stop.argb == STYLE_GRADIENT_CURRENT_COLOR_ARGB)
                current = STYLE_GRADIENT_CURRENT_COLOR;
            list[i] = stop;
        }
        *gradient = head;
        gradient->angle |= kind;
        gradient->flags |= current;
        if (lengths) gradient->flags |= STYLE_GRADIENT_PIXEL_STOPS;
        gradient->stop_count = (uint8_t) retained;
        gradient->stops = style_paint_run(sheet, list,
                                          retained * sizeof(*list));
        valid = gradient->stops != NULL;
    }
    if (stops != small) budget_free(sheet->budget, stops);
    return valid;
}

static bool gradient_parse_resolved(Stylesheet *sheet, const char *value,
                                    size_t length, StyleGradient *gradient)
{
    trim(&value, &length);
    char *legacy = legacy_gradient_text(sheet, value, length);
    if (legacy == NULL)
        return gradient_parse_words(sheet, value, length, gradient);
    bool valid = gradient_parse_words(sheet, legacy, strlen(legacy), gradient);
    budget_free(sheet->budget, legacy);
    return valid;
}

bool style_parse_gradient(Stylesheet *sheet, const char *text, size_t length,
                          StyleGradient *gradient)
{
    if (gradient == NULL || sheet == NULL) return false;
    char small_text[STYLE_CUSTOM_RESOLVED_CAPACITY];
    const char *value = style_resolve_text(sheet, text, length, small_text);
    bool valid = value != NULL
        && gradient_parse_resolved(sheet, value, strlen(value), gradient);
    return valid;
}

static int16_t box_shadow_clamp(double value)
{
    return gradient_fixed(value, 1.0);
}

/* One `<offset-x> <offset-y> [blur] [spread] [color] | inset` layer. A bad
   unit, a negative blur or a second colour makes the declaration invalid;
   a layer that paints nothing leaves *shows false. */
static bool box_shadow_layer(const Stylesheet *sheet, const char *layer,
                             size_t layer_length, bool text_shadow,
                             StyleBoxShadow *shadow, bool *shows)
{
    double lengths[4] = {0.0, 0.0, 0.0, 0.0};
    size_t length_count = 0;
    bool inset = false, has_color = false, current_color = false;
    uint32_t color = 0;
    uint8_t alpha = 255;
    size_t token_cursor = 0, token_start = 0, token_end = 0;
    while (style_next_top_level_token(layer, layer_length, &token_cursor,
                                      &token_start, &token_end)) {
        const char *token = layer + token_start;
        size_t token_length = token_end - token_start;
        if (span_case_equal(token, token_length, "inset")) {
            if (inset || text_shadow) return false;
            inset = true;
            continue;
        }
        double number = 0.0;
        if (style_math_length(sheet, token, token_length, NULL, &number,
                              NULL)) {
            /* The lengths are positional among themselves, but CSS lets
               the colour sit on either side of them. */
            if (length_count >= (text_shadow ? 3u : 4u)) return false;
            lengths[length_count++] = number;
            continue;
        }
        if (has_color) return false;
        has_color = true;
        current_color = span_case_equal(token, token_length, "currentcolor");
        if (!current_color
            && !style_parse_color_with_alpha(sheet, token, token_length,
                                             &color, &alpha)) return false;
    }
    /* CSS forbids a negative blur radius; a negative spread is legal and
       shrinks the shadow. */
    if (length_count < 2 || lengths[2] < 0.0) return false;
    *shows = !has_color || current_color || alpha != 0;
    /* A sparser blur spreads the same ink; it is drawn at most so wide. */
    double blur = lengths[2] < STYLE_BOX_SHADOW_BLUR_LIMIT
        ? lengths[2] : STYLE_BOX_SHADOW_BLUR_LIMIT;
    *shadow = (StyleBoxShadow) {
        .offset_x = box_shadow_clamp(lengths[0]),
        .offset_y = box_shadow_clamp(lengths[1]),
        .spread = box_shadow_clamp(lengths[3]),
        .blur = (uint8_t) (blur + 0.5)
    };
    if (inset) shadow->blur |= STYLE_BOX_SHADOW_INSET;
    /* The CSS initial shadow colour is currentColor, which is not settled
       until the cascade finishes. */
    if (has_color && !current_color)
        shadow->argb = ((uint32_t) alpha << 24) | (color & 0x00ffffffu);
    else
        shadow->blur |= STYLE_BOX_SHADOW_CURRENT_COLOR;
    return true;
}

bool style_parse_box_shadow(Stylesheet *sheet, const char *text,
                            size_t length, bool text_shadow,
                            const StyleBoxShadow **shadows, uint8_t *count)
{
    char small_text[STYLE_CUSTOM_RESOLVED_CAPACITY];
    const char *value = style_resolve_text(sheet, text, length, small_text);
    *shadows = NULL;
    *count = 0;
    if (value == NULL) return false;
    length = strlen(value);
    if (span_case_equal(value, length, "none")) {
        return true;
    }
    StyleBoxShadow small[4], *layers = small;
    size_t room = style_list_length(value, length), kept = 0;
    if (room > STYLE_PAINT_LIST_LIMIT) room = STYLE_PAINT_LIST_LIMIT;
    if (room > sizeof(small) / sizeof(small[0])) {
        layers = budget_malloc(sheet->budget, room * sizeof(*layers));
        /* The topmost ones do without. */
        if (layers == NULL) {
            layers = small;
            room = sizeof(small) / sizeof(small[0]);
        }
    }
    size_t cursor = 0, start = 0, end = 0;
    bool valid = true;
    while (valid && style_next_top_level(value, length, ',', &cursor,
                                         &start, &end)) {
        StyleBoxShadow layer;
        bool shows = false;
        valid = box_shadow_layer(sheet, value + start, end - start,
                                 text_shadow, &layer, &shows);
        if (shows && kept < room) layers[kept++] = layer;
    }
    if (valid && kept != 0) {
        *shadows = style_paint_run(sheet, layers, kept * sizeof(*layers));
        valid = *shadows != NULL;
        *count = valid ? (uint8_t) kept : 0;
    }
    if (layers != small) budget_free(sheet->budget, layers);
    return valid;
}

static StylePaintStack *style_paint_storage_prepare_slot(
    Stylesheet *sheet, StylePaintStorage *storage, size_t index)
{
    if (sheet == NULL || sheet->budget == NULL || storage == NULL
        || index >= STYLE_PAINT_STACK_LIMIT) return NULL;
    size_t block_index = index / STYLE_PAINT_STACK_BLOCK_SIZE;
    if (block_index >= storage->capacity) {
        size_t capacity = storage->capacity == 0
            ? 4u : storage->capacity * 2u;
        if (capacity <= block_index) capacity = block_index + 1u;
        if (capacity > STYLE_PAINT_STACK_BLOCK_COUNT) {
            capacity = STYLE_PAINT_STACK_BLOCK_COUNT;
        }
        size_t old_capacity = storage->capacity;
        uint16_t *hashes = budget_realloc(
            sheet->budget, storage->hashes,
            capacity * STYLE_PAINT_STACK_BLOCK_SIZE * sizeof(*hashes));
        if (hashes == NULL) return NULL;
        storage->hashes = hashes;
        StylePaintStack **blocks = budget_realloc(
            sheet->budget, storage->blocks,
            capacity * sizeof(*blocks));
        if (blocks == NULL) return NULL;
        memset(blocks + old_capacity, 0,
               (capacity - old_capacity) * sizeof(*blocks));
        storage->blocks = blocks;
        storage->capacity = capacity;
    }
    if (storage->blocks[block_index] == NULL) {
        storage->blocks[block_index] = budget_calloc(
            sheet->budget, STYLE_PAINT_STACK_BLOCK_SIZE,
            sizeof(*storage->blocks[block_index]));
        if (storage->blocks[block_index] == NULL) return NULL;
    }
    return style_paint_storage_slot(storage, index);
}

static uint16_t style_paint_stack_hash(const StylePaintStack *stack)
{
    uint32_t words[sizeof(*stack) / sizeof(uint32_t)];
    _Static_assert(sizeof(words) == sizeof(*stack),
                   "a paint stack is whole words");
    memcpy(words, stack, sizeof(words));
    uint32_t hash = 0;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        hash = (hash ^ words[i]) * UINT32_C(0x01000193);
        hash ^= hash >> 15;
    }
    return (uint16_t) (hash ^ hash >> 16);
}

StylePaintInternResult style_intern_paint_stack(
    Stylesheet *sheet, const StylePaintStack *stack, uint16_t *id)
{
    if (id != NULL) *id = 0;
    if (sheet == NULL || sheet->budget == NULL || stack == NULL
        || id == NULL) {
        return STYLE_PAINT_INTERN_INVALID;
    }
    StylePaintStorage *storage = sheet->paint_storage;
    uint16_t hash = style_paint_stack_hash(stack);
    for (size_t i = 0; storage != NULL && i < storage->count; i++) {
        if (storage->hashes[i] != hash) continue;
        const StylePaintStack *candidate =
            style_paint_storage_const_slot(storage, i);
        if (candidate != NULL
            && memcmp(candidate, stack, sizeof(*stack)) == 0) {
            *id = (uint16_t) (i + 1u);
            return STYLE_PAINT_INTERN_RETAINED;
        }
    }
    if (storage != NULL && storage->count >= STYLE_PAINT_STACK_LIMIT) {
        return STYLE_PAINT_INTERN_LIMIT;
    }
    if (storage == NULL) {
        storage = budget_calloc(sheet->budget, 1, sizeof(*storage));
        if (storage == NULL) return STYLE_PAINT_INTERN_OOM;
        sheet->paint_storage = storage;
    }
    size_t index = storage->count;
    StylePaintStack *retained =
        style_paint_storage_prepare_slot(sheet, storage, index);
    if (retained == NULL) return STYLE_PAINT_INTERN_OOM;
    *retained = *stack;
    storage->hashes[index] = hash;
    storage->count++;
    *id = (uint16_t) (index + 1u);
    return STYLE_PAINT_INTERN_RETAINED;
}

bool style_paint_inherits(const StylePaintStack *paint)
{
    return paint != NULL
        && ((paint->components & STYLE_PAINT_COMPONENT_TEXT_SHADOW) != 0
            || paint->text_stroke_width != 0
            || paint->text_stroke_color != STYLE_TEXT_STROKE_COLOR_UNSET
            || paint->text_fill == STYLE_TEXT_FILL_CLEAR
            || style_paint_decorates_text(paint));
}

StylePaintInternResult style_intern_inherited_paint(
    Stylesheet *sheet, const StylePaintStack *source, uint16_t *id)
{
    if (id != NULL) *id = 0;
    if (!style_paint_inherits(source)) return STYLE_PAINT_INTERN_INVALID;
    StylePaintStack inherited = {
        .components = source->components & STYLE_PAINT_COMPONENT_TEXT_SHADOW,
        .text_shadow_count = source->text_shadow_count,
        .text_shadows = source->text_shadows,
        .text_stroke_argb = source->text_stroke_argb,
        .text_stroke_width = source->text_stroke_width,
        .text_stroke_color = source->text_stroke_color,
        .text_fill = source->text_fill
    };
    if (style_paint_decorates_text(source)) {
        inherited.text_decoration_argb = source->text_decoration_argb;
        inherited.text_decoration_color = source->text_decoration_color;
        inherited.text_decoration_width = source->text_decoration_width;
        inherited.text_decoration_style = source->text_decoration_style;
        inherited.text_decoration_inherited = 1;
    }
    return style_intern_paint_stack(sheet, &inherited, id);
}

/* The geometry fields of ComputedStyle hold one unit for both axes: a lone
   pixel axis is kept and the other one starts at its edge. */
static void style_store_first_layer(ComputedStyle *style,
                                    const StylePaintLayer *layer)
{
    const uint8_t both = STYLE_PAINT_POSITION_X_PIXELS
        | STYLE_PAINT_POSITION_Y_PIXELS;
    uint8_t pixels = layer->position_edges & both;
    bool lone = pixels != 0 && pixels != both;
    style->background_position_x =
        lone && (pixels & STYLE_PAINT_POSITION_X_PIXELS) == 0
        ? 0 : layer->position_x;
    style->background_position_y =
        lone && (pixels & STYLE_PAINT_POSITION_Y_PIXELS) == 0
        ? 0 : layer->position_y;
    style->background_width = layer->width;
    style->background_height = layer->height;
    style->background_fit = layer->fit;
    style->background_size_flags = (uint8_t) (
        (layer->flags & ~STYLE_BACKGROUND_POSITION_PIXELS)
        | (pixels != 0 ? STYLE_BACKGROUND_POSITION_PIXELS : 0));
}

/* A full optional-paint table is a bounded-quality limit, not a stylesheet
   failure.  Keep the previously retained paint in that case.  A real
   allocation failure remains distinguishable and propagates to the caller. */
bool style_apply_paint_stack(
    Stylesheet *sheet, ComputedStyle *style, const StylePaintStack *stack,
    bool *retained)
{
    static const StylePaintStack empty;
    /* One ordinary geometry layer already fits in ComputedStyle. Retaining
       another catalog entry for each sprite offset can exhaust the rare-paint
       IDs before a later visible gradient is encountered. Rich lists, edge
       offsets, independent axis units and all other components stay retained. */
    if (stack != NULL && stack->backgrounds.count == 1
        && stack->components == 0) {
        const StylePaintLayer *layer = &stack->backgrounds.one;
        uint8_t pixels = layer->position_edges;
        StylePaintStack simple = {.backgrounds = {.count = 1, .one = {
            .width = layer->width, .height = layer->height,
            .position_x = layer->position_x, .position_y = layer->position_y,
            .fit = layer->fit, .flags = layer->flags,
            .origin = layer->origin, .position_edges = pixels}}};
        if ((pixels == 0 || pixels == (STYLE_PAINT_POSITION_X_PIXELS
                                       | STYLE_PAINT_POSITION_Y_PIXELS))
            && layer->origin <= STYLE_PAINT_BOX_PADDING
            && memcmp(stack, &simple, sizeof(simple)) == 0) {
            style_store_first_layer(style, layer);
            computed_style_set_paint_stack_id(style, 0);
            if (retained != NULL) *retained = true;
            return true;
        }
    }
    if (stack != NULL && memcmp(stack, &empty, sizeof(*stack)) == 0) {
        style_store_first_layer(style, &empty.backgrounds.one);
        computed_style_set_paint_stack_id(style, 0);
        if (retained != NULL) *retained = true;
        return true;
    }
    uint16_t id = 0;
    StylePaintInternResult result =
        style_intern_paint_stack(sheet, stack, &id);
    if (retained != NULL) {
        *retained = result == STYLE_PAINT_INTERN_RETAINED;
    }
    if (result == STYLE_PAINT_INTERN_RETAINED) {
        style_store_first_layer(style,
                                style_paint_layer(&stack->backgrounds, 0));
        computed_style_set_paint_stack_id(style, id);
        return true;
    }
    if (result != STYLE_PAINT_INTERN_LIMIT) return false;
    /* No room for another combination: a gradient is its average color. */
    for (unsigned i = 0; i < stack->backgrounds.count; i++) {
        const StylePaintLayer *layer = style_paint_layer(&stack->backgrounds,
                                                         i);
        if (layer->kind != STYLE_PAINT_IMAGE_GRADIENT) continue;
        uint32_t argb = style_gradient_average(&layer->gradient, 0);
        if (argb >> 24 == 0) continue;
        style->has_background = true;
        style->background_current_color = false;
        style->background = argb & UINT32_C(0x00ffffff);
        style->background_alpha = (uint8_t) (argb >> 24);
        break;
    }
    return true;
}

StylePaintLayer style_first_background_layer(const Stylesheet *sheet,
                                             const ComputedStyle *style)
{
    const StylePaintStack *stack = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (stack != NULL && stack->backgrounds.count != 0)
        return *style_paint_layer(&stack->backgrounds, 0);
    return (StylePaintLayer) {
        .width = style->background_width, .height = style->background_height,
        .position_x = style->background_position_x,
        .position_y = style->background_position_y,
        .fit = style->background_fit,
        .flags = style->background_size_flags
            & (uint8_t) ~STYLE_BACKGROUND_POSITION_PIXELS,
        .origin = STYLE_PAINT_BOX_PADDING,
        .position_edges = (style->background_size_flags
                           & STYLE_BACKGROUND_POSITION_PIXELS) != 0
            ? STYLE_PAINT_POSITION_X_PIXELS | STYLE_PAINT_POSITION_Y_PIXELS : 0
    };
}

uint32_t style_gradient_average(const StyleGradient *gradient,
                                uint32_t current)
{
    unsigned count = gradient->stop_count, alpha = 0;
    unsigned sums[3] = {0};
    for (unsigned i = 0; i < count; i++) {
        uint32_t argb = style_gradient_stop_color(gradient, i, current);
        alpha += argb >> 24;
        for (unsigned c = 0; c < 3u; c++)
            sums[c] += (argb >> 8u * c & 255u) * (argb >> 24);
    }
    if (alpha == 0) return 0;
    return sums[0] / alpha | sums[1] / alpha << 8 | sums[2] / alpha << 16
        | alpha / count << 24;
}

StylePaintStack style_paint_stack_copy(
    const Stylesheet *sheet, const ComputedStyle *style)
{
    uint16_t id = computed_style_paint_stack_id(style);
    if (sheet == NULL || sheet->paint_storage == NULL
        || id == 0 || id > sheet->paint_storage->count) {
        StylePaintStack result = {0};
        if (style->background_position_x != 0 || style->background_position_y != 0
            || style->background_width != 0 || style->background_height != 0
            || style->background_fit != 0 || style->background_size_flags != 0) {
            result.backgrounds.count = 1;
            result.backgrounds.one = style_first_background_layer(NULL, style);
        }
        return result;
    }
    const StylePaintStack *stack =
        style_paint_storage_const_slot(sheet->paint_storage, id - 1u);
    return stack == NULL ? (StylePaintStack) {0} : *stack;
}

static StylePaintBox style_parse_paint_box_keyword(
    const char *text, size_t length, bool allow_text, bool *valid)
{
    while (length != 0 && isspace((unsigned char) *text)) {
        text++;
        length--;
    }
    while (length != 0 && isspace((unsigned char) text[length - 1])) {
        length--;
    }
    *valid = true;
    if (length == 10 && memcmp(text, "border-box", 10) == 0) {
        return STYLE_PAINT_BOX_BORDER;
    }
    if (length == 11 && memcmp(text, "padding-box", 11) == 0) {
        return STYLE_PAINT_BOX_PADDING;
    }
    if (length == 11 && memcmp(text, "content-box", 11) == 0) {
        return STYLE_PAINT_BOX_CONTENT;
    }
    if (allow_text && length == 4 && memcmp(text, "text", 4) == 0) {
        return STYLE_PAINT_BOX_TEXT;
    }
    *valid = false;
    return STYLE_PAINT_BOX_BORDER;
}

static bool style_parse_paint_position_value(
    Stylesheet *sheet, const char *value, size_t length,
    StylePaintLayer *layer);

/* Copies one property of a layer. */
static void style_layer_copy(StylePaintLayer *to, const StylePaintLayer *from,
                             unsigned property)
{
    uint8_t flags = 0, edges = 0, tiling = 0;
    switch (property) {
    case STYLE_LAYER_IMAGE:
        to->image = from->image;
        to->gradient = from->gradient;
        to->kind = from->kind;
        return;
    case STYLE_LAYER_SIZE:
        to->width = from->width;
        to->height = from->height;
        to->fit = from->fit;
        flags = STYLE_BACKGROUND_SIZE_EXPLICIT
            | STYLE_BACKGROUND_WIDTH_AUTO | STYLE_BACKGROUND_HEIGHT_AUTO
            | STYLE_BACKGROUND_WIDTH_PERCENT | STYLE_BACKGROUND_HEIGHT_PERCENT;
        break;
    case STYLE_LAYER_POSITION_X:
        to->position_x = from->position_x;
        edges = STYLE_PAINT_POSITION_FROM_RIGHT | STYLE_PAINT_POSITION_X_PIXELS;
        break;
    case STYLE_LAYER_POSITION_Y:
        to->position_y = from->position_y;
        edges = STYLE_PAINT_POSITION_FROM_BOTTOM
            | STYLE_PAINT_POSITION_Y_PIXELS;
        break;
    case STYLE_LAYER_REPEAT:
        flags = STYLE_BACKGROUND_NO_REPEAT_X | STYLE_BACKGROUND_NO_REPEAT_Y;
        tiling = STYLE_LAYER_TILING_MASK;
        break;
    case STYLE_LAYER_ORIGIN: to->origin = from->origin; return;
    case STYLE_LAYER_CLIP: to->clip = from->clip; return;
    default: tiling = STYLE_LAYER_MODE_MASK; break;
    }
    to->flags = (uint8_t) ((to->flags & ~flags) | (from->flags & flags));
    to->position_edges = (uint8_t) ((to->position_edges & ~edges)
                                    | (from->position_edges & edges));
    to->tiling = (uint8_t) ((to->tiling & ~tiling) | (from->tiling & tiling));
}

void style_layers_take(Stylesheet *sheet, StylePaintLayers *into,
                       const StylePaintLayers *from, unsigned properties,
                       bool background)
{
    const StylePaintLayer initial = {
        .origin = background ? STYLE_PAINT_BOX_PADDING
                             : STYLE_PAINT_BOX_BORDER};
    StylePaintLayers result = {.count = 1};
    for (unsigned i = 0; i < STYLE_LAYER_PROPERTY_COUNT; i++) {
        const StylePaintLayers *source =
            (properties & STYLE_LAYER_BIT(i)) != 0 ? from : into;
        result.given[i] = source->given[i];
        if (result.given[i] > result.count) result.count = result.given[i];
    }
    StylePaintLayer small[2], *layers = small;
    if (result.count > sizeof(small) / sizeof(small[0]))
        layers = budget_calloc(sheet->budget, result.count, sizeof(*layers));
    for (unsigned attempt = 0; attempt < 2u; attempt++) {
        if (attempt != 0 || layers == NULL) {
            /* Without memory for the list the topmost layer stays. */
            layers = small;
            result.count = 1;
            for (unsigned i = 0; i < STYLE_LAYER_PROPERTY_COUNT; i++)
                if (result.given[i] > 1u) result.given[i] = 1;
        }
        for (unsigned at = 0; at < result.count; at++) {
            memset(&layers[at], 0, sizeof(layers[at]));
            for (unsigned i = 0; i < STYLE_LAYER_PROPERTY_COUNT; i++) {
                const StylePaintLayers *source =
                    (properties & STYLE_LAYER_BIT(i)) != 0 ? from : into;
                unsigned given = result.given[i] > 1u ? result.given[i] : 1u;
                style_layer_copy(&layers[at], source->count == 0 ? &initial
                    : style_paint_layer(source, at % given), i);
                /* The images are a list of their own: the others repeat. */
                if (i == STYLE_LAYER_IMAGE && at >= given)
                    style_layer_copy(&layers[at], &initial, i);
            }
        }
        if (result.count == 1u) break;
        result.list = style_paint_run(sheet, layers,
                                      result.count * sizeof(*layers));
        if (result.list != NULL) break;
        if (layers != small) budget_free(sheet->budget, layers);
    }
    if (result.count == 1u) result.one = small[0];
    else if (layers != small) budget_free(sheet->budget, layers);
    /* One layer with nothing declared is no layer at all. */
    if (result.count == 1u
        && (result.given[STYLE_LAYER_ORIGIN] | result.given[STYLE_LAYER_CLIP]
            | result.given[STYLE_LAYER_MODE]) == 0
        && memcmp(&result.one, &initial, sizeof(initial)) == 0)
        memset(&result, 0, sizeof(result));
    *into = result;
}

/* `no-repeat space` and the like: one or two words. */
static bool style_parse_layer_repeat(const char *text, size_t length,
                                     StylePaintLayer *layer)
{
    static const struct { const char *word; uint8_t flags, tiling; } words[] = {
        {"repeat", 0, 0},
        {"no-repeat",
         STYLE_BACKGROUND_NO_REPEAT_X | STYLE_BACKGROUND_NO_REPEAT_Y, 0},
        {"space", 0, STYLE_LAYER_SPACE_X | STYLE_LAYER_SPACE_Y},
        {"round", 0, STYLE_LAYER_ROUND_X | STYLE_LAYER_ROUND_Y},
        {"repeat-x", STYLE_BACKGROUND_NO_REPEAT_Y, 0},
        {"repeat-y", STYLE_BACKGROUND_NO_REPEAT_X, 0}
    };
    size_t cursor = 0, start = 0, end = 0;
    unsigned count = 0;
    uint8_t flags = 0, tiling = 0;
    while (style_next_top_level_token(text, length, &cursor, &start, &end)) {
        unsigned word = 0;
        while (word < 6u && !span_case_equal(text + start, end - start,
                                             words[word].word)) word++;
        if (word == 6u || count == 2u || (count != 0 && word > 3u))
            return false;
        /* The second word is the vertical one. */
        uint8_t axis = count == 0 ? 0xff : STYLE_BACKGROUND_NO_REPEAT_Y;
        uint8_t fill = count == 0 ? 0xff
            : STYLE_LAYER_SPACE_Y | STYLE_LAYER_ROUND_Y;
        flags = (uint8_t) ((flags & ~axis) | (words[word].flags & axis));
        tiling = (uint8_t) ((tiling & ~fill) | (words[word].tiling & fill));
        count += word > 3u ? 2u : 1u;
    }
    layer->flags = (uint8_t) (
        (layer->flags
         & ~(STYLE_BACKGROUND_NO_REPEAT_X | STYLE_BACKGROUND_NO_REPEAT_Y))
        | flags);
    layer->tiling = (uint8_t) ((layer->tiling & ~STYLE_LAYER_TILING_MASK)
                               | tiling);
    return count != 0;
}

/* One value of the list `property`, as it stands in its own longhand. */
static bool style_parse_layer_value(Stylesheet *sheet, const char *text,
                                    size_t length, unsigned property,
                                    bool background, StylePaintLayer *layer)
{
    switch (property) {
    case STYLE_LAYER_IMAGE: {
        if (gradient_parse_resolved(sheet, text, length, &layer->gradient)) {
            layer->kind = STYLE_PAINT_IMAGE_GRADIENT;
            return true;
        }
        const char *url = NULL;
        if (!style_parse_image_url(sheet, text, length, &url)) return false;
        layer->image = url;
        layer->kind = url == NULL ? STYLE_PAINT_IMAGE_NONE
                                  : STYLE_PAINT_IMAGE_URL;
        return true;
    }
    case STYLE_LAYER_SIZE: {
        uint8_t flags = 0;
        if (!style_parse_background_size_values(
                sheet, text, length, &layer->width, &layer->height,
                &layer->fit, &flags)) return false;
        layer->flags |= flags;
        return true;
    }
    case STYLE_LAYER_POSITION_X:
    case STYLE_LAYER_POSITION_Y: {
        /* One axis on its own: the other is written out for it. */
        char pair[192];
        bool horizontal = property == STYLE_LAYER_POSITION_X;
        size_t words = 0, word = 0, word_end = 0;
        bool compound =
            style_next_top_level_token(text, length, &words, &word, &word_end)
            && style_next_top_level_token(text, length, &words, &word,
                                          &word_end);
        const char *zero = compound ? " 0" : "";
        int written = snprintf(pair, sizeof(pair), "%s%s%s%.*s%s%s",
                               horizontal ? "" : "left",
                               horizontal ? "" : zero,
                               horizontal ? "" : " ",
                               (int) length, text,
                               horizontal ? " top" : "",
                               horizontal ? zero : "");
        return written > 0 && (size_t) written < sizeof(pair)
            && style_parse_paint_position_value(sheet, pair, (size_t) written,
                                                layer);
    }
    case STYLE_LAYER_REPEAT:
        return style_parse_layer_repeat(text, length, layer);
    case STYLE_LAYER_ORIGIN:
    case STYLE_LAYER_CLIP: {
        bool valid = false;
        StylePaintBox box = style_parse_paint_box_keyword(
            text, length, property == STYLE_LAYER_CLIP && background, &valid);
        if (!valid && !background && property == STYLE_LAYER_CLIP)
            valid = span_case_equal(text, length, "no-clip");
        if (property == STYLE_LAYER_ORIGIN) layer->origin = box;
        else layer->clip = box;
        return valid;
    }
    default:
        break;
    }
    if (background) {
        if (span_case_equal(text, length, "fixed"))
            layer->tiling |= STYLE_LAYER_FIXED;
        else return span_case_equal(text, length, "scroll")
            || span_case_equal(text, length, "local");
        return true;
    }
    if (span_case_equal(text, length, "exclude")
        || span_case_equal(text, length, "xor"))
        layer->tiling |= STYLE_LAYER_EXCLUDE;
    else if (span_case_equal(text, length, "intersect")
             || span_case_equal(text, length, "source-in"))
        layer->tiling |= STYLE_LAYER_INTERSECT;
    else if (span_case_equal(text, length, "subtract")
             || span_case_equal(text, length, "source-out"))
        layer->tiling |= STYLE_LAYER_SUBTRACT;
    else return span_case_equal(text, length, "add")
        || span_case_equal(text, length, "source-over");
    return true;
}

/* Names the pictures of the background of `paint` in `style`. A single url()
   stays in `style` alone, so that sprites do not each take a paint entry. */
static void style_mark_background_image(ComputedStyle *style,
                                        StylePaintStack *paint)
{
    StylePaintLayers *layers = &paint->backgrounds;
    style->background_image = NULL;
    style->background_image_kind = STYLE_BACKGROUND_IMAGE_NONE;
    paint->components &= (uint8_t) ~STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE;
    for (unsigned i = 0; i < layers->count; i++) {
        const StylePaintLayer *layer = style_paint_layer(layers, i);
        if (layer->kind == STYLE_PAINT_IMAGE_NONE) continue;
        paint->components |= STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE;
        if (layer->kind == STYLE_PAINT_IMAGE_URL) {
            style->background_image = layer->image;
            style->background_image_kind = STYLE_BACKGROUND_IMAGE_URL;
        } else if (style->background_image == NULL) {
            style->background_image_kind = STYLE_BACKGROUND_IMAGE_GRADIENT;
        }
    }
    if (layers->count == 1u && layers->one.kind == STYLE_PAINT_IMAGE_URL) {
        layers->one.kind = STYLE_PAINT_IMAGE_NONE;
        layers->one.image = NULL;
        paint->components &= (uint8_t) ~STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE;
    }
}

/* Layers being read, topmost first; those past the room are only checked. */
typedef struct {
    StylePaintLayers layers;
    StylePaintLayer small[3];
    StylePaintLayer *items;
    size_t room;
} StyleLayerDraft;

static void style_layer_draft_begin(Stylesheet *sheet, StyleLayerDraft *draft,
                                    size_t count)
{
    const size_t small = sizeof(draft->small) / sizeof(draft->small[0]);
    memset(draft, 0, sizeof(*draft));
    draft->items = draft->small;
    draft->room = small;
    if (count > STYLE_PAINT_LIST_LIMIT) count = STYLE_PAINT_LIST_LIMIT;
    if (count > small) {
        StylePaintLayer *items = budget_calloc(sheet->budget, count,
                                               sizeof(*items));
        if (items != NULL) {
            draft->items = items;
            draft->room = count;
        }
    }
    draft->layers.list = draft->items;
}

static StylePaintLayer *style_layer_draft_add(StyleLayerDraft *draft,
                                              StylePaintLayer *spare,
                                              bool background)
{
    StylePaintLayer *layer = draft->layers.count < draft->room
        ? &draft->items[draft->layers.count++] : spare;
    *layer = (StylePaintLayer) {
        .origin = background ? STYLE_PAINT_BOX_PADDING
                             : STYLE_PAINT_BOX_BORDER};
    return layer;
}

/* Ends a draft: the properties it was given go into the background or mask
   of `style`. */
static bool style_layer_draft_end(Stylesheet *sheet, StyleLayerDraft *draft,
                                  ComputedStyle *style, bool background,
                                  unsigned properties, unsigned declared,
                                  bool valid)
{
    if (valid) {
        StylePaintStack stack = style_paint_stack_copy(sheet, style);
        for (unsigned i = 0; i < STYLE_LAYER_PROPERTY_COUNT; i++)
            if ((declared & STYLE_LAYER_BIT(i)) != 0)
                draft->layers.given[i] = draft->layers.count;
        /* Only the boxes and the mode tell one value from none. */
        for (unsigned i = 0; i < STYLE_LAYER_ORIGIN; i++)
            if (draft->layers.given[i] == 1u) draft->layers.given[i] = 0;
        style_layers_take(sheet,
                          background ? &stack.backgrounds : &stack.masks,
                          &draft->layers, properties, background);
        if (background && (properties & STYLE_LAYER_BOXES) != 0) {
            const uint8_t *given = stack.backgrounds.given;
            stack.components &= (uint8_t)
                ~STYLE_PAINT_COMPONENT_BACKGROUND_BOX;
            if ((given[STYLE_LAYER_ORIGIN] | given[STYLE_LAYER_CLIP]
                 | given[STYLE_LAYER_MODE]) != 0)
                stack.components |= STYLE_PAINT_COMPONENT_BACKGROUND_BOX;
        }
        if ((properties & STYLE_LAYER_BIT(STYLE_LAYER_IMAGE)) != 0) {
            if (!background) {
                stack.components |= STYLE_PAINT_COMPONENT_MASK_IMAGE;
                style->mask_image = style_paint_layer(&stack.masks, 0)->image;
            } else {
                style_mark_background_image(style, &stack);
            }
        }
        bool retained = false;
        valid = style_apply_paint_stack(sheet, style, &stack, &retained)
            && retained;
    }
    if (draft->items != draft->small) budget_free(sheet->budget, draft->items);
    return valid;
}

bool style_parse_layer_list(Stylesheet *sheet, const char *text,
                            size_t length, ComputedStyle *style,
                            bool background, unsigned properties)
{
    char small_text[STYLE_CUSTOM_RESOLVED_CAPACITY];
    const char *value = style_resolve_text(sheet, text, length, small_text);
    if (value == NULL) return false;
    length = strlen(value);
    StyleLayerDraft draft;
    StylePaintLayer spare;
    style_layer_draft_begin(sheet, &draft, style_list_length(value, length));
    size_t cursor = 0, start = 0, end = 0;
    bool valid = true;
    while (valid && style_next_top_level(value, length, ',', &cursor,
                                         &start, &end)) {
        StylePaintLayer *layer =
            style_layer_draft_add(&draft, &spare, background);
        if (properties == STYLE_LAYER_POSITION) {
            valid = style_parse_paint_position_value(
                sheet, value + start, end - start, layer);
            continue;
        }
        for (unsigned i = 0; valid && i < STYLE_LAYER_PROPERTY_COUNT; i++)
            if ((properties & STYLE_LAYER_BIT(i)) != 0)
                valid = style_parse_layer_value(sheet, value + start,
                                                end - start, i, background,
                                                layer);
    }
    valid = style_layer_draft_end(sheet, &draft, style, background, properties,
                                  properties, valid);
    return valid;
}

/* The next component of one background or mask layer in text[*at, end):
   components are separated by whitespace and by '/', which is punctuation
   rather than a component, outside parentheses, quoted strings and
   backslash escapes, so a slash inside url() or a function never splits.
   *slash becomes true once a '/' has been passed (the size follows it).
   False once no component remains. */
static bool layer_component_next(const char *text, size_t end, size_t *at,
                                 size_t *start, size_t *stop, bool *slash)
{
    size_t i = *at;
    for (;;) {
        while (i < end && isspace((unsigned char) text[i])) i++;
        if (i >= end || text[i] != '/') break;
        *slash = true;
        i++;
    }
    if (i >= end) {
        *at = end;
        return false;
    }
    *start = i;
    unsigned depth = 0;
    char quote = 0;
    while (i < end) {
        char c = text[i];
        if (c == '\\' && i + 1u < end) { i += 2u; continue; }
        if (quote != 0) { if (c == quote) quote = 0; i++; continue; }
        if (c == '\'' || c == '"') { quote = c; i++; continue; }
        if (c == '(') depth++;
        else if (c == ')' && depth != 0) depth--;
        else if (depth == 0 && (c == '/' || isspace((unsigned char) c))) break;
        i++;
    }
    *stop = i;
    *at = i;
    return true;
}

static bool paint_position_edge_keyword(
    const char *text, size_t length, bool *horizontal, bool *from_end)
{
    if (length == 4 && memcmp(text, "left", 4) == 0) {
        *horizontal = true;
        *from_end = false;
        return true;
    }
    if (length == 5 && memcmp(text, "right", 5) == 0) {
        *horizontal = true;
        *from_end = true;
        return true;
    }
    if (length == 3 && memcmp(text, "top", 3) == 0) {
        *horizontal = false;
        *from_end = false;
        return true;
    }
    if (length == 6 && memcmp(text, "bottom", 6) == 0) {
        *horizontal = false;
        *from_end = true;
        return true;
    }
    return false;
}

static bool style_parse_paint_position_value(
    Stylesheet *sheet, const char *value, size_t length,
    StylePaintLayer *layer)
{
    const char *parts[4] = {0};
    size_t lengths[4] = {0};
    size_t count = 0, cursor = 0, start = 0, end = 0;
    char lower[192];
    if (length >= sizeof(lower)) return false;
    for (size_t i = 0; i < length; i++)
        lower[i] = (char) tolower((unsigned char) value[i]);
    lower[length] = '\0';
    value = lower;
    while (style_next_top_level_token(value, length, &cursor, &start, &end)) {
        if (count == 4) return false;
        parts[count] = value + start;
        lengths[count++] = end - start;
    }
    if (count == 0) return false;
    if (count <= 2) {
        ComputedStyle parsed = {0};
        uint8_t axes = 0;
        if (!background_position_axes(
                sheet, value, length, &parsed, &axes)) return false;
        layer->position_x = parsed.background_position_x;
        layer->position_y = parsed.background_position_y;
        if ((parsed.background_size_flags
             & STYLE_BACKGROUND_POSITION_PIXELS) != 0) {
            axes = STYLE_PAINT_POSITION_X_PIXELS
                | STYLE_PAINT_POSITION_Y_PIXELS;
        }
        layer->position_edges = axes;
        return true;
    }

    uint8_t edges = 0;
    int positions[2] = {50, 50};
    bool axes[2] = {false, false};
    size_t centers = 0;
    for (size_t at = 0; at < count;) {
        if (lengths[at] == 6
            && memcmp(parts[at], "center", 6) == 0) {
            centers++;
            at++;
            continue;
        }
        bool horizontal = false, from_end = false;
        if (!paint_position_edge_keyword(
                parts[at], lengths[at], &horizontal, &from_end)) {
            return false;
        }
        size_t axis = horizontal ? 0u : 1u;
        if (axes[axis]) return false;
        bool horizontal_next = false, end_next = false;
        if (at + 1u == count
            || (lengths[at + 1] == 6
                && memcmp(parts[at + 1], "center", 6) == 0)
            || paint_position_edge_keyword(parts[at + 1], lengths[at + 1],
                                           &horizontal_next, &end_next)) {
            /* An edge without an offset. */
            positions[axis] = from_end ? 100 : 0;
            axes[axis] = true;
            at++;
            continue;
        }
        bool pixels = background_position_pixel_component(
            sheet, parts[at + 1], lengths[at + 1], &positions[axis]);
        if (!pixels && !background_percentage(
                sheet, parts[at + 1], lengths[at + 1], &positions[axis]))
            return false;
        axes[axis] = true;
        if (from_end && horizontal) {
            edges |= STYLE_PAINT_POSITION_FROM_RIGHT;
        } else if (from_end) {
            edges |= STYLE_PAINT_POSITION_FROM_BOTTOM;
        }
        if (pixels) {
            edges |= horizontal ? STYLE_PAINT_POSITION_X_PIXELS
                                : STYLE_PAINT_POSITION_Y_PIXELS;
        }
        at += 2;
    }
    if (!axes[0] && centers != 0) {
        axes[0] = true;
        centers--;
    }
    if (!axes[1] && centers != 0) {
        axes[1] = true;
        centers--;
    }
    if (!axes[0] || !axes[1] || centers != 0) return false;
    layer->position_x = (int16_t) positions[0];
    layer->position_y = (int16_t) positions[1];
    layer->position_edges = edges;
    layer->flags &= (uint8_t) ~STYLE_BACKGROUND_POSITION_PIXELS;
    return true;
}

/* Adds a word to the position or the size of a layer. */
static bool layer_text_append(char *output, size_t capacity, size_t *length,
                              const char *word, size_t word_length)
{
    size_t separator = *length == 0 ? 0u : 1u;
    if (*length + separator >= capacity
        || word_length > capacity - 1u - *length - separator) return false;
    if (separator != 0) output[(*length)++] = ' ';
    memcpy(output + *length, word, word_length);
    *length += word_length;
    output[*length] = '\0';
    return true;
}

/* One layer of the `background` or `mask` shorthand. *declared gains the
   boxes and the mode where the layer names them. Words that are none of
   these are left to the caller for a background, whose last layer may hold
   the color, and make a mask invalid. */
static bool style_parse_layer_shorthand(Stylesheet *sheet, const char *text,
                                        size_t length, bool background,
                                        StylePaintLayer *layer,
                                        unsigned *declared)
{
    char position[96], size[96], repeat[24];
    size_t position_length = 0, size_length = 0, repeat_length = 0;
    bool after_slash = false, pictured = false;
    unsigned boxes = 0;
    size_t at = 0, start = 0, stop = 0;
    while (layer_component_next(text, length, &at, &start, &stop,
                                &after_slash)) {
        const char *word = text + start;
        size_t n = stop - start;
        if (span_case_equal(word, n, "none") || style_image_function(word, n)) {
            /* Only a url() that names nothing usable stays an empty layer. */
            if (pictured
                || (!style_parse_layer_value(sheet, word, n, STYLE_LAYER_IMAGE,
                                             background, layer)
                    && strncasecmp(word, "url(", 4) != 0)) return false;
            pictured = true;
            continue;
        }
        StylePaintLayer parsed = {0};
        if (style_parse_layer_value(sheet, word, n, STYLE_LAYER_CLIP,
                                    background, &parsed)) {
            /* The first box is the origin and the last the clip. */
            if (parsed.clip != STYLE_PAINT_BOX_TEXT && boxes == 0)
                layer->origin = parsed.clip;
            layer->clip = parsed.clip;
            if (++boxes > 2u) return false;
            *declared |= STYLE_LAYER_BIT(STYLE_LAYER_ORIGIN)
                | STYLE_LAYER_BIT(STYLE_LAYER_CLIP);
            continue;
        }
        if (style_parse_layer_value(sheet, word, n, STYLE_LAYER_MODE,
                                    background, &parsed)) {
            layer->tiling |= parsed.tiling;
            *declared |= STYLE_LAYER_BIT(STYLE_LAYER_MODE);
            continue;
        }
        if (style_parse_layer_repeat(word, n, &parsed)) {
            if (!layer_text_append(repeat, sizeof(repeat), &repeat_length,
                                   word, n)) return false;
            continue;
        }
        bool measure = background_length_token(word, n)
            || (after_slash
                    ? span_case_equal(word, n, "auto")
                        || span_case_equal(word, n, "cover")
                        || span_case_equal(word, n, "contain")
                    : background_position_keyword(word, n));
        if (!measure) {
            if (background) continue;
            if (span_case_equal(word, n, "alpha")
                || span_case_equal(word, n, "match-source")) continue;
            return false;
        }
        if (!(after_slash
                  ? layer_text_append(size, sizeof(size), &size_length, word,
                                      n)
                  : layer_text_append(position, sizeof(position),
                                      &position_length, word, n)))
            return false;
    }
    if (repeat_length != 0
        && !style_parse_layer_repeat(repeat, repeat_length, layer))
        return false;
    if (position_length != 0 && !style_parse_paint_position_value(
            sheet, position, position_length, layer)) return background;
    return size_length == 0
        || style_parse_layer_value(sheet, size, size_length, STYLE_LAYER_SIZE,
                                   background, layer)
        || background;
}

bool style_parse_layers_shorthand(Stylesheet *sheet, const char *value,
                                  size_t length, ComputedStyle *style,
                                  bool background)
{
    StyleLayerDraft draft;
    StylePaintLayer spare;
    style_layer_draft_begin(sheet, &draft, style_list_length(value, length));
    size_t cursor = 0, start = 0, end = 0;
    unsigned declared = STYLE_LAYER_BIT(STYLE_LAYER_PROPERTY_COUNT) - 1u
        - STYLE_LAYER_BOXES;
    bool valid = true;
    while (valid && style_next_top_level(value, length, ',', &cursor, &start,
                                         &end))
        valid = style_parse_layer_shorthand(
            sheet, value + start, end - start, background,
            style_layer_draft_add(&draft, &spare, background), &declared);
    return style_layer_draft_end(
        sheet, &draft, style, background,
        STYLE_LAYER_BIT(STYLE_LAYER_PROPERTY_COUNT) - 1u, declared, valid);
}

/* Whether a shorthand holds any component this engine understands. One made
   entirely of others (an unknown function, say) is taken as an invalid
   declaration. */
static bool style_background_shorthand_known(const char *text, size_t length)
{
    static const char *const keywords[] = {
        "none", "repeat", "repeat-x", "repeat-y", "no-repeat", "space",
        "round", "scroll", "fixed", "local", "border-box", "padding-box",
        "content-box", "text", "cover", "contain", "auto", "left", "right",
        "top", "bottom", "center", "inherit", "initial", "unset", "revert",
        "revert-layer", "/", ","
    };
    size_t cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(text, length, &cursor, &start, &end)) {
        const char *token = text + start;
        size_t size = end - start;
        if (style_image_function(token, size)) return true;
        for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++)
            if (span_case_equal(token, size, keywords[i])) return true;
        /* A leading digit, sign or dot marks a <length> or <percentage>. */
        if (size > 1 && (token[0] == '-' || token[0] == '+')) token++;
        if (token[0] == '.' || isdigit((unsigned char) token[0])) return true;
    }
    return false;
}

bool style_parse_background_shorthand(Stylesheet *sheet, const char *text,
                                      size_t length, ComputedStyle *style,
                                      bool fallback)
{
    char small_text[STYLE_CUSTOM_RESOLVED_CAPACITY];
    const char *value = style_resolve_text(sheet, text, length, small_text);
    if (value == NULL && fallback) return false;
    ComputedStyle work = *style;
    work.has_background = work.background_current_color = false;
    work.background_alpha = 0;
    bool known = false, valid = true;
    if (value != NULL) {
        length = strlen(value);
        valid = !style_background_layers_invalid(sheet, value, length);
        known = valid && style_background_shorthand_known(value, length)
            && style_parse_layers_shorthand(sheet, value, length, &work, true);
        bool transparent = false, current = false;
        if (valid && style_parse_background_shorthand_color(
                sheet, value, length, &work.background,
                &work.background_alpha, &transparent, &current)) {
            work.has_background = !transparent;
            work.background_current_color = current;
            if (!known) known = style_parse_layers_shorthand(
                sheet, "none", 4, &work, true);
        }
    }
    if (!valid || (!known && fallback)) return false;
    if (!known) (void) style_parse_layers_shorthand(sheet, "none", 4, &work,
                                                    true);
    *style = work;
    return true;
}

bool style_parse_mask_shorthand(Stylesheet *sheet, const char *text,
                                size_t length, ComputedStyle *style)
{
    char small_text[STYLE_CUSTOM_RESOLVED_CAPACITY];
    const char *value = style_resolve_text(sheet, text, length, small_text);
    if (value == NULL) return false;
    bool reset = style_reset_keyword(value, strlen(value));
    bool valid = style_parse_layers_shorthand(
        sheet, reset ? "none" : value, reset ? 4u : strlen(value), style,
        false);
    return valid;
}

static bool parse_style_length_components(Stylesheet *sheet,
                                          const char *text, size_t length,
                                          StyleLength *values,
                                          size_t capacity, size_t *count)
{
    if (sheet == NULL || text == NULL || values == NULL || capacity == 0
        || count == NULL) return false;
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(sheet, text, length, resolved, sizeof(resolved), 0)) {
        return false;
    }
    size_t program_count = sheet->math_program_count;
    size_t instruction_count = sheet->math_instruction_count;
    size_t resolved_length = strlen(resolved);
    size_t used = 0, cursor = 0, at = 0, end = 0;
    /* An unbalanced or over-deep component is one token here, and the
       length parser rejects it. */
    while (style_next_top_level_token(resolved, resolved_length, &cursor,
                                      &at, &end)) {
        if (used == capacity
            || !parse_style_length(sheet, resolved + at, end - at,
                                   &values[used], NULL)
            || values[used] < 0) {
            style_math_restore(sheet, program_count, instruction_count);
            return false;
        }
        used++;
    }
    if (used == 0) {
        style_math_restore(sheet, program_count, instruction_count);
        return false;
    }
    *count = used;
    return true;
}

uint64_t style_parse_padding_box(Stylesheet *sheet, const char *text,
                                  size_t length, StyleEdges *edges)
{
    trim(&text, &length);
    /* Padding is not inherited: these whole-shorthand keywords reset all
       four sides, including previously cascaded control/author padding. */
    if (span_case_equal(text, length, "initial")
        || span_case_equal(text, length, "unset")) {
        *edges = (StyleEdges) {0};
        return S_PADDING_ALL;
    }
    StyleLength values[4] = {0};
    size_t count = 0;
    if (!parse_style_length_components(sheet, text, length, values, 4,
                                       &count)) return 0;
    edges->top = values[0];
    edges->right = count > 1 ? values[1] : values[0];
    edges->bottom = count > 2 ? values[2] : values[0];
    edges->left = count > 3 ? values[3] : edges->right;
    return S_PADDING_ALL;
}

bool style_parse_padding_pair(Stylesheet *sheet, const char *text,
                               size_t length, int *first, int *second)
{
    StyleLength values[2] = {0};
    size_t count = 0;
    if (!parse_style_length_components(sheet, text, length, values, 2,
                                       &count)) return false;
    *first = values[0];
    *second = count > 1 ? values[1] : values[0];
    return true;
}

bool style_length_is_auto(const Stylesheet *sheet, const char *text,
                           size_t length)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    return style_resolve_value(sheet, text, length, resolved, sizeof(resolved), 0)
           && strcmp(resolved, "auto") == 0;
}

uint64_t style_parse_margin_box(const Stylesheet *sheet, const char *text,
                                 size_t length, ComputedStyle *style)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(
            sheet, text, length, resolved, sizeof(resolved), 0)) {
        return 0;
    }
    text = resolved;
    length = strlen(resolved);
    int values[4] = {0};
    bool automatic[4] = {false};
    bool percentages[4] = {false};
    size_t count = 0, cursor = 0, at = 0, end = 0;
    /* One to four components; a fifth makes the declaration invalid. */
    while (style_next_top_level_token(text, length, &cursor, &at, &end)) {
        if (count == 4) return 0;
        automatic[count] = style_length_is_auto(sheet, text + at, end - at);
        if (!automatic[count]
            && !style_parse_margin_length(sheet, text + at, end - at,
                                          &values[count], &percentages[count]))
            return 0;
        count++;
    }
    if (count == 0) return 0;
    style->margin.top = values[0];
    style->margin.right = count > 1 ? values[1] : values[0];
    style->margin.bottom = count > 2 ? values[2] : values[0];
    style->margin.left = count > 3 ? values[3] : style->margin.right;
    style->margin_top_auto = automatic[0];
    style->margin_right_auto = count > 1 ? automatic[1] : automatic[0];
    style->margin_bottom_auto = count > 2 ? automatic[2] : automatic[0];
    style->margin_left_auto = count > 3 ? automatic[3]
                              : style->margin_right_auto;
    style->margin_top_percent = percentages[0];
    style->margin_right_percent = count > 1
        ? percentages[1] : percentages[0];
    style->margin_bottom_percent = count > 2
        ? percentages[2] : percentages[0];
    style->margin_left_percent = count > 3
        ? percentages[3] : style->margin_right_percent;
    return S_MARGIN_ALL;
}

static void style_border_raw_color(
    const Stylesheet *sheet, const ComputedStyle *style,
    StyleBorderSide side, uint32_t *color, uint8_t *alpha)
{
    uint8_t one_based = computed_style_border_color_set(style);
    if (one_based != 0 && sheet != NULL
        && one_based <= sheet->border_color_set_count) {
        const StyleBorderColors *set =
            &sheet->border_color_sets[one_based - 1u];
        *color = set->colors[side];
        *alpha = set->alphas[side];
    } else {
        *color = style->border_color;
        *alpha = style->border_alpha;
    }
}

static uint8_t style_intern_border_colors(
    Stylesheet *sheet, const StyleBorderColors *colors)
{
    if (sheet == NULL || sheet->budget == NULL || colors == NULL) return 0;
    for (size_t i = 0; i < sheet->border_color_set_count; i++) {
        if (memcmp(&sheet->border_color_sets[i], colors, sizeof(*colors))
            == 0) return (uint8_t) (i + 1u);
    }
    if (sheet->border_color_set_count >= UINT8_MAX) return 0;
    if (sheet->border_color_set_count == sheet->border_color_set_capacity) {
        size_t capacity = sheet->border_color_set_capacity == 0
            ? 8u : sheet->border_color_set_capacity * 2u;
        if (capacity > UINT8_MAX) capacity = UINT8_MAX;
        StyleBorderColors *sets = budget_realloc(
            sheet->budget, sheet->border_color_sets,
            capacity * sizeof(*sets));
        if (sets == NULL) return 0;
        sheet->border_color_sets = sets;
        sheet->border_color_set_capacity = capacity;
    }
    size_t index = sheet->border_color_set_count++;
    sheet->border_color_sets[index] = *colors;
    return (uint8_t) (index + 1u);
}

static void style_border_sides(const Stylesheet *sheet,
                               const ComputedStyle *style,
                               StyleBorderColors *sides)
{
    for (unsigned at = 0; at < STYLE_BORDER_SIDE_COUNT; at++) {
        style_border_raw_color(sheet, style, (StyleBorderSide) at,
                               &sides->colors[at], &sides->alphas[at]);
        unsigned line = stylesheet_border_line(sheet, style,
                                               (StyleBorderSide) at);
        sides->lines[at] = (uint8_t) (line == style_border_line_plain(line)
                                      ? 0u : line);
    }
}

static bool style_store_border_sides(Stylesheet *sheet, ComputedStyle *style,
                                     const StyleBorderColors *sides)
{
    bool uniform = sides->lines[0] == 0;
    for (unsigned at = 1; at < STYLE_BORDER_SIDE_COUNT; at++) {
        if (sides->colors[at] != sides->colors[0]
            || sides->alphas[at] != sides->alphas[0]
            || sides->lines[at] != 0) uniform = false;
    }
    if (uniform) {
        style->border_color = sides->colors[0];
        style->border_alpha = sides->alphas[0];
        style->border_color_set = 0;
        return true;
    }
    uint8_t one_based = style_intern_border_colors(sheet, sides);
    if (one_based == 0) return false;
    style->border_color_set = one_based;
    return true;
}

bool style_set_border_color(
    Stylesheet *sheet, ComputedStyle *style, StyleBorderSide side,
    uint32_t color, uint8_t alpha)
{
    if (sheet == NULL || style == NULL || side >= STYLE_BORDER_SIDE_COUNT) {
        return false;
    }
    StyleBorderColors sides;
    style_border_sides(sheet, style, &sides);
    sides.colors[side] = color;
    sides.alphas[side] = alpha;
    return style_store_border_sides(sheet, style, &sides);
}

void style_set_border_colors(Stylesheet *sheet, ComputedStyle *style,
                             uint32_t color, uint8_t alpha)
{
    StyleBorderColors sides;
    style_border_sides(sheet, style, &sides);
    style->border_color = color;
    style->border_alpha = alpha;
    style->border_color_set = 0;
    for (unsigned at = 0; at < STYLE_BORDER_SIDE_COUNT; at++) {
        sides.colors[at] = color;
        sides.alphas[at] = alpha;
    }
    (void) style_store_border_sides(sheet, style, &sides);
}

unsigned stylesheet_border_line(const Stylesheet *sheet,
                                const ComputedStyle *style,
                                StyleBorderSide side)
{
    unsigned plain = computed_style_border_line(style, side);
    uint8_t one_based = computed_style_border_color_set(style);
    if (one_based == 0 || sheet == NULL || side >= STYLE_BORDER_SIDE_COUNT
        || one_based > sheet->border_color_set_count) return plain;
    unsigned line = sheet->border_color_sets[one_based - 1u].lines[side];
    /* A user-agent side may have replaced the plain line alone. */
    return line != 0 && style_border_line_plain(line) == plain ? line : plain;
}

void style_set_border_lines(Stylesheet *sheet, ComputedStyle *style,
                            unsigned sides, unsigned line)
{
    unsigned plain = style_border_line_plain(line);
    StyleBorderColors kept;
    style_border_sides(sheet, style, &kept);
    bool changed = false;
    for (unsigned side = 0; side < STYLE_BORDER_SIDE_COUNT; side++) {
        if ((sides >> side & 1u) == 0) continue;
        uint8_t word = (uint8_t) (line == plain ? 0u : line);
        changed |= kept.lines[side] != word;
        kept.lines[side] = word;
        computed_style_set_border_line(style, (StyleBorderSide) side, plain);
    }
    /* Without room for the word its plain line shows. */
    if (changed) (void) style_store_border_sides(sheet, style, &kept);
}

void style_set_border_line(Stylesheet *sheet, ComputedStyle *style,
                           StyleBorderSide side, unsigned line)
{
    style_set_border_lines(sheet, style, 1u << side, line);
}

bool style_copy_border_color(
    Stylesheet *sheet, ComputedStyle *target, const ComputedStyle *source,
    StyleBorderSide side)
{
    if (sheet == NULL || target == NULL || source == NULL
        || side >= STYLE_BORDER_SIDE_COUNT) return false;
    uint32_t color = 0;
    uint8_t alpha = 255;
    style_border_raw_color(sheet, source, side, &color, &alpha);
    return style_set_border_color(sheet, target, side, color, alpha);
}

bool stylesheet_border_color_current(const Stylesheet *sheet,
                                     const ComputedStyle *style,
                                     StyleBorderSide side)
{
    uint32_t color = 0;
    uint8_t alpha = 255;
    style_border_raw_color(sheet, style, side, &color, &alpha);
    return color == UINT32_MAX;
}

uint32_t stylesheet_border_color(
    const Stylesheet *sheet, const ComputedStyle *style,
    StyleBorderSide side, uint8_t *alpha)
{
    uint32_t color = 0;
    uint8_t resolved_alpha = 255;
    if (style != NULL && side < STYLE_BORDER_SIDE_COUNT) {
        style_border_raw_color(
            sheet, style, side, &color, &resolved_alpha);
        if (color == UINT32_MAX) {
            color = style->color;
            resolved_alpha = style->color_alpha;
        }
    }
    if (alpha != NULL) *alpha = resolved_alpha;
    return color;
}

bool style_line_width_keyword(const char *text, size_t length, int *width)
{
    if (span_case_equal(text, length, "thin")) *width = 1;
    else if (span_case_equal(text, length, "medium")) *width = 3;
    else if (span_case_equal(text, length, "thick")) *width = 5;
    else return false;
    return true;
}

int style_parse_line_width(const Stylesheet *sheet, const char *text,
                           size_t length)
{
    int width = 0;
    if (style_line_width_keyword(text, length, &width)) return width;
    bool percent = false;
    width = style_parse_length(sheet, text, length, INT_MIN, &percent);
    int16_t fixed = 0;
    if (width == INT_MIN || percent) return -1;
    /* Math clamps to the range. */
    int below = text[length - 1u] == ')' ? 0 : -1;
    if (width < 0) return below;
    /* A device pixel is the least width that shows; the rest rounds down. */
    if (width < 126
        && style_parse_letter_spacing(sheet, text, length, &fixed))
        return fixed < 0 ? below : fixed > 0 && fixed < 64 ? 1 : fixed / 64;
    return width;
}

const char *const style_border_line_names[] = {
    "none", "solid", "dashed", "dotted", "double", "groove", "ridge",
    "inset", "outset", "hidden"
};

unsigned style_border_line_style(const char *text, size_t length)
{
    for (unsigned line = 0; line <= STYLE_BORDER_HIDDEN; line++)
        if (span_case_equal(text, length, style_border_line_names[line]))
            return line;
    return UINT_MAX;
}

bool style_parse_border_color(const Stylesheet *sheet, const char *text,
                              size_t length, uint32_t *color, uint8_t *alpha)
{
    /* A variable can hold the keyword; everything else parses without
       resolving the value here first. */
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    trim(&text, &length);
    if (style_parse_color_with_alpha(sheet, text, length, color, alpha))
        return true;
    if (length > 4 && span_case_equal(text, 4, "var(")) {
        if (!style_resolve_value(sheet, text, length, resolved,
                                 sizeof(resolved), 0)) return false;
        text = resolved;
        length = strlen(resolved);
        trim(&text, &length);
    }
    if (!span_case_equal(text, length, "currentcolor")) return false;
    *color = UINT32_MAX;
    *alpha = 255;
    return true;
}

uint64_t style_parse_border(
    const Stylesheet *sheet, const char *text, size_t length,
    int *width, uint32_t *color, uint8_t *alpha, unsigned *line_style,
    uint64_t edge_mask)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    bool resolved_ok = style_resolve_value(
        sheet, text, length, resolved, sizeof(resolved), 0);
    if (resolved_ok) {
        text = resolved;
        length = strlen(resolved);
    }
    if (!resolved_ok || span_case_equal(text, length, "initial")
        || span_case_equal(text, length, "unset")) {
        /* Deferred variable substitution already won the cascade. Its
           invalid-value reset must also clear a native control's UA border,
           rather than exposing that earlier declaration again. Used width
           is zero for the initial `none` line style. */
        *width = 0;
        *color = UINT32_MAX;
        *alpha = 255;
        if (line_style != NULL) *line_style = STYLE_BORDER_NONE;
        return edge_mask;
    }
    int parsed_width = -1;
    bool has_color = false;
    unsigned parsed_style = STYLE_BORDER_NONE;
    bool has_style = false;
    /* CSS drops a declaration it cannot parse, leaving the previous cascaded
       value in force.  Track whether ANY component of this value was
       understood so a wholly unparseable `border` value (an unresolvable
       unsupported function, say) reports "no edges touched" instead of silently rewriting
       the border to the 1px default. */
    bool recognized = false;
    size_t cursor = 0, at = 0, end = 0;
    while (style_next_top_level_token(text, length, &cursor, &at, &end)) {
        uint32_t candidate;
        uint8_t candidate_alpha = 255;
        unsigned candidate_style = style_border_line_style(
            text + at, end - at);
        int candidate_width = -1;
        if (candidate_style != UINT_MAX) {
            if (has_style) return 0;
            parsed_style = candidate_style;
            has_style = true;
            recognized = true;
        } else if (style_parse_border_color(sheet, text + at, end - at,
                                   &candidate, &candidate_alpha)) {
            if (has_color) return 0;
            *color = candidate;
            *alpha = candidate_alpha;
            has_color = true;
            recognized = true;
        } else if ((candidate_width = style_parse_line_width(
                        sheet, text + at, end - at)) >= 0) {
            if (parsed_width >= 0) return 0;
            parsed_width = candidate_width;
            recognized = true;
        } else {
            return 0;
        }
    }
    if (!recognized) return 0;
    if (has_style && parsed_style == STYLE_BORDER_NONE) parsed_width = 0;
    else if (parsed_width < 0) parsed_width = 3;
    *width = parsed_width;
    *line_style = parsed_style;
    if (!has_color) {
        *color = UINT32_MAX;
        *alpha = 255;
    }
    return edge_mask;
}

bool style_parse_pair_with_auto(const Stylesheet *sheet, const char *text,
                                 size_t length, int values[2],
                                 bool automatic[2], bool percentages[2])
{
    size_t count = 0, cursor = 0, at = 0, end = 0;
    while (count < 2
           && style_next_top_level_token(text, length, &cursor, &at, &end)) {
        automatic[count] = style_length_is_auto(sheet, text + at, end - at);
        bool percent = false;
        values[count] = 0;
        if (!automatic[count]
            && !style_parse_margin_length(sheet, text + at, end - at,
                                          &values[count], &percent))
            return false;
        if (percentages != NULL) percentages[count] = percent;
        count++;
    }
    if (count == 0
        || style_next_top_level_token(text, length, &cursor, &at, &end)) {
        return false;
    }
    if (count == 1) {
        values[1] = values[0];
        automatic[1] = automatic[0];
        if (percentages != NULL) percentages[1] = percentages[0];
    }
    return true;
}

int style_parse_line_height(const Stylesheet *sheet, const char *text,
                             size_t length)
{
    char value[STYLE_MATH_SOURCE_CAPACITY];
    if (!style_resolve_value(sheet, text, length, value, sizeof(value), 0))
        return STYLE_LINE_HEIGHT_INVALID;
    if (strcasecmp(value, "normal") == 0) return 0;
    /* A multiple of the font size is kept as thousandths below zero; zero
       itself means `normal`. A function's result is brought into the
       range, where a number outside it is no line height. */
    size_t value_length = strlen(value);
    bool function = memchr(value, '(', value_length) != NULL;
    double number = 0.0;
    bool multiple = style_math_scalar(sheet, value, value_length,
                                      STYLE_MATH_TYPE_NUMBER, &number);
    /* A percentage or em computes against the element's own font size, and
       its pixels inherit. */
    bool relative = false;
    if (!multiple && style_math_scalar(sheet, value, value_length,
                                       STYLE_MATH_TYPE_PERCENT, &number)) {
        multiple = relative = true;
        number /= 100.0;
    }
    if (!multiple && !function) {
        char *end = NULL;
        number = strtod(value, &end);
        multiple = relative = end != value && strcasecmp(end, "em") == 0;
    }
    int result = 0;
    if (multiple) {
        result = -(int) (fmax(0.0, fmin(100.0, number)) * 1000.0 + 0.5);
        if (result != 0 && relative) result += STYLE_LINE_HEIGHT_RELATIVE;
    } else {
        int pixels = 0;
        if (!style_math_used_length(sheet, value, value_length,
                                    style_math_basis(sheet).em, &pixels))
            return STYLE_LINE_HEIGHT_INVALID;
        number = pixels;
        result = pixels < 0 ? 0 : pixels;
    }
    if (number < 0.0 && !function) return STYLE_LINE_HEIGHT_INVALID;
    return result == 0 ? STYLE_LINE_HEIGHT_ZERO : result;
}

bool style_parse_text_decoration_lines(const Stylesheet *sheet,
                                       const char *text, size_t length,
                                       bool *underline, bool *struck,
                                       bool *inherit)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (underline == NULL || struck == NULL || inherit == NULL
        || !style_resolve_value(sheet, text, length, resolved,
                          sizeof(resolved), 0)) return false;
    *inherit = span_case_equal(resolved, strlen(resolved), "inherit");
    *struck = false;
    if (*inherit) {
        *underline = false;
        return true;
    }
    bool saw_underline = false;
    bool saw_none = false;
    size_t value_length = strlen(resolved);
    for (size_t at = 0; at < value_length;) {
        while (at < value_length
               && isspace((unsigned char) resolved[at])) at++;
        size_t end = at;
        while (end < value_length
               && !isspace((unsigned char) resolved[end])) end++;
        if (end == at) break;
        if (span_case_equal(resolved + at, end - at, "underline")) {
            saw_underline = true;
        } else if (span_case_equal(resolved + at, end - at, "line-through")) {
            *struck = true;
        } else if (span_case_equal(resolved + at, end - at, "none")
                   || span_case_equal(resolved + at, end - at, "initial")
                   || span_case_equal(resolved + at, end - at, "unset")
                   || span_case_equal(resolved + at, end - at, "revert")
                   || span_case_equal(resolved + at, end - at,
                                      "revert-layer")) {
            saw_none = true;
        }
        at = end;
    }
    if (!saw_underline && !*struck && !saw_none) return false;
    *underline = saw_underline;
    return true;
}

/* Draw commands retain five spare text-only bits.  Keep this first
   implementation deliberately exact and bounded: auto, unitless zero, and
   absolute pixel lengths rounded into the representable -15..15px range. A
   length in em is kept in parts of one (`em`) until the font is known. */
bool style_parse_text_underline_offset(const Stylesheet *sheet,
                                        const char *text, size_t length,
                                        unsigned *offset_code, bool *em)
{
    char resolved[STYLE_MATH_SOURCE_CAPACITY];
    *em = false;
    if (offset_code == NULL
        || !style_resolve_value(sheet, text, length, resolved,
                          sizeof(resolved), 0)) return false;
    const char *value = resolved;
    size_t value_length = strlen(resolved);
    trim(&value, &value_length);
    if (span_case_equal(value, value_length, "auto")
        || span_case_equal(value, value_length, "initial")) {
        *offset_code = 0;
        return true;
    }
    if (value_length == 0) return false;
    char *end = NULL;
    double number = strtod(value, &end);
    if (end == value || !isfinite(number)) return false;
    const char *value_end = value + value_length;
    bool unitless_zero = end == value_end && number == 0.0;
    bool pixels = end + 2 == value_end
                  && tolower((unsigned char) end[0]) == 'p'
                  && tolower((unsigned char) end[1]) == 'x';
    double scale = end + 2 == value_end && strncasecmp(end, "em", 2) == 0
        ? 1.0 : end + 1 == value_end && *end == '%' ? 0.01 : 0.0;
    *em = scale != 0.0;
    if (*em) {
        number *= scale * STYLE_TEXT_OFFSET_EM_PARTS;
        if (number > 15.0) number = 15.0;
        if (number < -15.0) number = -15.0;
    } else if (!unitless_zero && !pixels) return false;
    if (number < -15.5 || number > 15.5) return false;
    int rounded = (int) (number < 0.0 ? number - 0.5 : number + 0.5);
    if (rounded < -15 || rounded > 15) return false;
    *offset_code = (unsigned) (rounded + 16);
    return true;
}

int style_font_size_from_fixed(int fixed, uint8_t *fraction)
{
    if (fixed < 0) fixed = 0;
    *fraction = (uint8_t) (fixed & 63);
    return fixed / 64;
}

static bool font_size_pixels_to_fixed(double pixels, int *fixed)
{
    if (fixed == NULL || !isfinite(pixels) || pixels < 0.0
        || pixels > (double) INT_MAX / 64.0) return false;
    *fixed = (int) floor(pixels * 64.0 + 0.5);
    return true;
}

/* CSS Fonts 4 2.5: absolute-size keywords use Chrome's medium=16px table
   (pixels); larger/smaller scale the parent's size by 1.2 (thousandths of
   an em). Shared by the font-size longhand and the font shorthand. */
static bool font_size_keyword(const char *text, size_t length, int *size,
                              uint8_t *unit)
{
    static const struct {
        const char *name;
        int pixels;
    } keywords[] = {
        {"xx-small", 9}, {"x-small", 10}, {"small", 13},
        {"medium", 16}, {"large", 18}, {"x-large", 24},
        {"xx-large", 32}, {"xxx-large", 48}
    };
    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
        if (span_case_equal(text, length, keywords[i].name)) {
            *size = keywords[i].pixels;
            *unit = FONT_SIZE_UNIT_ABSOLUTE;
            return true;
        }
    }
    bool larger = span_case_equal(text, length, "larger");
    if (!larger && !span_case_equal(text, length, "smaller"))
        return false;
    *size = larger ? 1200 : 833;
    *unit = FONT_SIZE_UNIT_EM;
    return true;
}

/* -1 when the value is not a font size. */
int style_parse_font_size(const Stylesheet *sheet, const char *text,
                           size_t length, uint8_t *unit,
                           uint8_t *fraction)
{
    char value[STYLE_MATH_SOURCE_CAPACITY];
    /* Relative to the parent's font, whatever the element's own is by now. */
    StyleMathBasis basis = style_math_basis(sheet);
    if (sheet != NULL && sheet->resolve_scratch != NULL
        && sheet->resolve_scratch->font_resolution_active
        && sheet->resolve_scratch->font_resolution_parent > 0) {
        basis.em = sheet->resolve_scratch->font_resolution_parent;
        if (!sheet->resolve_scratch->font_ch_basis_active)
            basis.ch = (basis.em + 1) / 2;
    }
    *unit = FONT_SIZE_UNIT_ABSOLUTE;
    *fraction = 0;
    if (!style_resolve_value(sheet, text, length, value, sizeof(value), 0)) return -1;
    const char *math = value;
    size_t math_length = strlen(value);
    trim(&math, &math_length);
    int fixed = 0;
    if (memchr(math, '(', math_length) != NULL) {
        int used = 0;
        double pixels = 0.0, percent = 0.0;
        if (style_math_length(sheet, math, math_length, &basis, &pixels,
                              &percent))
            pixels += percent * basis.em / 100.0;
        else if (style_math_used_length(sheet, math, math_length, basis.em,
                                        &used))
            pixels = used;
        else return -1;
        if (!font_size_pixels_to_fixed(fmax(0.0, pixels), &fixed)) return -1;
        return style_font_size_from_fixed(fixed, fraction);
    }
    int keyword_size = 0;
    if (font_size_keyword(math, math_length, &keyword_size, unit))
        return keyword_size;
    char *end = NULL;
    double number = strtod(value, &end);
    if (end == value || !isfinite(number) || number < 0.0) return -1;
    while (isspace((unsigned char) *end)) end++;
    if (strcmp(end, "%") == 0) {
        if (number > 10000.0) number = 10000.0;
        *unit = FONT_SIZE_UNIT_PERCENT;
        return (int) (number * 10.0 + 0.5);
    }
    if (strcmp(end, "em") == 0) {
        if (number > 100.0) number = 100.0;
        *unit = FONT_SIZE_UNIT_EM;
        return (int) (number * 1000.0 + 0.5);
    }
    if (strcmp(end, "rem") == 0) {
        if (number > 100.0) number = 100.0;
        *unit = FONT_SIZE_UNIT_REM;
        return (int) (number * 1000.0 + 0.5);
    }
    double factor = 1.0;
    if (*end != '\0' && !style_length_unit(sheet, &basis, end, strlen(end),
                                           &factor)) return -1;
    number *= factor;
    if (!font_size_pixels_to_fixed(number, &fixed)) return -1;
    return style_font_size_from_fixed(fixed, fraction);
}

/* Return one whitespace-delimited font component.  A top-level slash is a
   component of its own; quoted strings and functions remain intact. */
static bool next_font_component(const char **cursor, const char *limit,
                                const char **component, size_t *length)
{
    const char *at = *cursor;
    while (at < limit && isspace((unsigned char) *at)) at++;
    if (at == limit) {
        *cursor = at;
        *component = NULL;
        *length = 0;
        return true;
    }
    if (*at == '/') {
        *cursor = at + 1;
        *component = at;
        *length = 1;
        return true;
    }
    const char *start = at;
    char quote = 0;
    unsigned parentheses = 0;
    while (at < limit) {
        unsigned char character = (unsigned char) *at;
        if (quote != 0) {
            if (character == '\\' && at + 1 < limit) {
                at += 2;
                continue;
            }
            if (character == (unsigned char) quote) quote = 0;
            at++;
            continue;
        }
        if (character == '\'' || character == '"') {
            quote = (char) character;
        } else if (character == '(') {
            parentheses++;
        } else if (character == ')') {
            if (parentheses == 0) return false;
            parentheses--;
        } else if (parentheses == 0
                   && (isspace(character) || character == '/')) {
            break;
        }
        at++;
    }
    if (quote != 0 || parentheses != 0 || at == start) return false;
    *cursor = at;
    *component = start;
    *length = (size_t) (at - start);
    return true;
}

static bool parse_font_number(const char *text, size_t length,
                              double *number, const char **suffix)
{
    if (length == 0 || length >= 96) return false;
    char value[96];
    memcpy(value, text, length);
    value[length] = '\0';
    char *end = NULL;
    double parsed = strtod(value, &end);
    if (end == value || !isfinite(parsed)) return false;
    size_t offset = (size_t) (end - value);
    *number = parsed;
    *suffix = text + offset;
    return true;
}

static bool parse_font_size_component(const Stylesheet *sheet,
                                      const char *text, size_t length,
                                      int *size, uint8_t *unit,
                                      uint8_t *fraction)
{
    *unit = FONT_SIZE_UNIT_ABSOLUTE;
    *fraction = 0;
    double number = 0.0;
    /* The property itself takes a bare number in old documents. */
    if (style_math_scalar(sheet, text, length, STYLE_MATH_TYPE_NUMBER, &number)
        && number != 0.0) return false;
    *size = style_parse_font_size(sheet, text, length, unit, fraction);
    return *size >= 0;
}

static bool parse_font_line_height_component(const Stylesheet *sheet,
                                             const char *text, size_t length,
                                             int *line_height)
{
    *line_height = style_parse_line_height(sheet, text, length);
    return *line_height != STYLE_LINE_HEIGHT_INVALID;
}

bool style_parse_font_weight_component(const char *text, size_t length,
                                        uint16_t *weight)
{
    if (weight == NULL) return false;
    if (span_case_equal(text, length, "normal")) {
        *weight = 400;
        return true;
    }
    if (span_case_equal(text, length, "bold")
        || span_case_equal(text, length, "bolder")) {
        *weight = 700;
        return true;
    }
    if (span_case_equal(text, length, "lighter")) {
        *weight = 300;
        return true;
    }
    if (length > 5 && memchr(text, '(', length) != NULL) {
        /* `clamp(400, var(--weight), 700)`; math clamps to the range. */
        double number = 0.0;
        if (!style_math_scalar(NULL, text, length, STYLE_MATH_TYPE_NUMBER,
                               &number)) return false;
        *weight = (uint16_t) (fmax(1.0, fmin(1000.0, number)) + 0.5);
        return true;
    }
    double number = 0.0;
    const char *suffix = NULL;
    if (!parse_font_number(text, length, &number, &suffix)
        || suffix != text + length || number < 1.0 || number > 1000.0) {
        return false;
    }
    *weight = (uint16_t) (number + 0.5);
    return true;
}

static bool font_stretch_component(const char *text, size_t length)
{
    static const char *values[] = {
        "ultra-condensed", "extra-condensed", "condensed",
        "semi-condensed", "semi-expanded", "expanded",
        "extra-expanded", "ultra-expanded"
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        if (span_case_equal(text, length, values[i])) return true;
    }
    return false;
}

static bool select_platform_font_family(const char *text, size_t length,
                                        FontFamily *family)
{
    if (text == NULL || family == NULL) return false;
    trim(&text, &length);
    if (span_case_equal(text, length, "monospace")
        || span_case_equal(text, length, "ui-monospace")
        || span_case_equal(text, length, "menlo")
        || span_case_equal(text, length, "monaco")
        || span_case_equal(text, length, "consolas")
        || span_case_equal(text, length, "courier")
        || span_case_equal(text, length, "courier new")
        || span_case_equal(text, length, "liberation mono")
        || span_case_equal(text, length, "sfmono-regular")) {
        *family = FONT_MONOSPACE;
        return true;
    }
    if (span_case_equal(text, length, "serif")
        || span_case_equal(text, length, "ui-serif")
        || span_case_equal(text, length, "times")
        || span_case_equal(text, length, "times new roman")
        || span_case_equal(text, length, "liberation serif")) {
        *family = FONT_METRIC_SERIF;
        return true;
    }
    if (span_case_equal(text, length, "georgia")
        || span_case_equal(text, length, "dejavu serif")) {
        *family = FONT_SERIF;
        return true;
    }
    if (span_case_equal(text, length, "arial")
        || span_case_equal(text, length, "helvetica")
        || span_case_equal(text, length, "helvetica neue")
        || span_case_equal(text, length, "sans-serif")
        || span_case_equal(text, length, "ui-sans-serif")
        || span_case_equal(text, length, "liberation sans")
        || span_case_equal(text, length, "nimbus sans")
        || span_case_equal(text, length, "nimbus sans l")) {
        *family = FONT_METRIC_SANS;
        return true;
    }
    if (span_case_equal(text, length, "verdana")) {
        *family = FONT_HUMANIST_SANS;
        return true;
    }
    if (span_case_equal(text, length, "-apple-system")
        || span_case_equal(text, length, "blinkmacsystemfont")
        || span_case_equal(text, length, "system-ui")) {
        *family = FONT_SYSTEM_SANS;
        return true;
    }
    if (span_case_equal(text, length, "dejavu sans")) {
        *family = FONT_SANS;
        return true;
    }
    return false;
}

bool style_platform_font_family(const char *text, size_t length,
                                FontFamily *family)
{
    size_t start = 0;
    for (size_t i = 0; i <= length; i++) {
        if (i < length && text[i] != ',') continue;
        const char *name = text + start;
        size_t name_length = i - start;
        trim(&name, &name_length);
        if (name_length >= 2 && (*name == '"' || *name == '\'')
            && name[name_length - 1] == *name) {
            name++;
            name_length -= 2;
        }
        if (select_platform_font_family(name, name_length, family))
            return true;
        start = i + 1;
    }
    return false;
}

bool style_css_hex_digit(unsigned char character, unsigned *value)
{
    if (character >= '0' && character <= '9') {
        *value = character - '0';
        return true;
    }
    character = (unsigned char) tolower(character);
    if (character >= 'a' && character <= 'f') {
        *value = character - 'a' + 10u;
        return true;
    }
    return false;
}

bool style_font_family_append_codepoint(char *output, size_t capacity,
                                         size_t *written,
                                         unsigned codepoint)
{
    unsigned char bytes[4];
    size_t count = 0;
    if (codepoint <= 0x7fu) {
        bytes[count++] = (unsigned char) codepoint;
    } else if (codepoint <= 0x7ffu) {
        bytes[count++] = (unsigned char) (0xc0u | (codepoint >> 6));
        bytes[count++] = (unsigned char) (0x80u | (codepoint & 0x3fu));
    } else if (codepoint <= 0xffffu) {
        bytes[count++] = (unsigned char) (0xe0u | (codepoint >> 12));
        bytes[count++] = (unsigned char) (0x80u
                                          | ((codepoint >> 6) & 0x3fu));
        bytes[count++] = (unsigned char) (0x80u | (codepoint & 0x3fu));
    } else {
        bytes[count++] = (unsigned char) (0xf0u | (codepoint >> 18));
        bytes[count++] = (unsigned char) (0x80u
                                          | ((codepoint >> 12) & 0x3fu));
        bytes[count++] = (unsigned char) (0x80u
                                          | ((codepoint >> 6) & 0x3fu));
        bytes[count++] = (unsigned char) (0x80u | (codepoint & 0x3fu));
    }
    if (count > capacity - 1u - *written) return false;
    memcpy(output + *written, bytes, count);
    *written += count;
    return true;
}

/* The name without its quotes, escapes and spare spaces. Its case is the
   author's, for script: family names match without case. */
bool style_canonical_font_family_name(const char *text, size_t length,
                                       char output[
                                           STYLE_WEB_FONT_NAME_CAPACITY])
{
    if (text == NULL || output == NULL) return false;
    trim(&text, &length);
    if (length >= 2 && (text[0] == '\'' || text[0] == '"')
        && text[length - 1] == text[0]) {
        text++;
        length -= 2;
    }
    size_t written = 0;
    bool pending_space = false;
    for (size_t at = 0; at < length;) {
        unsigned char character = (unsigned char) text[at++];
        if (character == '\\' && at < length) {
            unsigned digit = 0;
            if (style_css_hex_digit((unsigned char) text[at], &digit)) {
                unsigned codepoint = 0;
                size_t digits = 0;
                while (at < length && digits < 6
                       && style_css_hex_digit((unsigned char) text[at], &digit)) {
                    codepoint = codepoint * 16u + digit;
                    at++;
                    digits++;
                }
                if (at < length
                    && isspace((unsigned char) text[at])) at++;
                if (codepoint == 0 || codepoint > 0x10ffffu
                    || (codepoint >= 0xd800u && codepoint <= 0xdfffu)) {
                    codepoint = 0xfffdu;
                }
                if (pending_space && written != 0) {
                    if (written + 1 >= STYLE_WEB_FONT_NAME_CAPACITY) {
                        return false;
                    }
                    output[written++] = ' ';
                }
                pending_space = false;
                if (!style_font_family_append_codepoint(
                        output, STYLE_WEB_FONT_NAME_CAPACITY, &written,
                        codepoint)) return false;
                continue;
            }
            character = (unsigned char) text[at++];
        }
        if (isspace(character)) {
            pending_space = true;
            continue;
        }
        if (pending_space && written != 0) {
            if (written + 1 >= STYLE_WEB_FONT_NAME_CAPACITY) return false;
            output[written++] = ' ';
        }
        pending_space = false;
        if (written + 1 >= STYLE_WEB_FONT_NAME_CAPACITY) return false;
        output[written++] = (char) character;
    }
    if (written == 0) return false;
    output[written] = '\0';
    return true;
}

static bool stylesheet_web_font_slot_named(const Stylesheet *sheet,
                                            const char *name,
                                            size_t name_length,
                                            unsigned *slot)
{
    char canonical[STYLE_WEB_FONT_NAME_CAPACITY];
    return sheet != NULL && sheet->web_fonts != NULL
        && style_canonical_font_family_name(name, name_length, canonical)
        && stylesheet_web_font_family_slot((Stylesheet *) sheet, canonical,
                                           slot);
}

/* The built-in face an @font-face rule without a downloadable source names. */
static bool stylesheet_local_font_named(const Stylesheet *sheet,
                                        const char *name, size_t name_length,
                                        FontFamily *family)
{
    char canonical[STYLE_WEB_FONT_NAME_CAPACITY];
    if (sheet == NULL || sheet->web_fonts == NULL
        || sheet->web_fonts->local_count == 0
        || !style_canonical_font_family_name(name, name_length, canonical))
        return false;
    for (size_t i = 0; i < sheet->web_fonts->local_count; i++) {
        if (strcasecmp(sheet->web_fonts->locals[i].name, canonical) == 0) {
            *family = sheet->web_fonts->locals[i].family;
            return true;
        }
    }
    return false;
}

static void consider_font_family(const Stylesheet *sheet,
                                 const char *name, size_t name_length,
                                 bool *selected, bool *selected_web,
                                 bool *fallback_selected,
                                 unsigned *web_slot, FontFamily *family)
{
    FontFamily platform = FONT_SANS;
    unsigned slot = 0;
    if (!*selected
        && stylesheet_web_font_slot_named(sheet, name, name_length, &slot)) {
        *selected = true;
        *selected_web = true;
        *web_slot = slot;
        return;
    }
    if (!stylesheet_local_font_named(sheet, name, name_length, &platform)
        && !select_platform_font_family(name, name_length, &platform)) return;
    if (!*selected) {
        *selected = true;
        *family = platform;
    } else if (*selected_web && !*fallback_selected) {
        *fallback_selected = true;
        *family = platform;
    }
}

bool style_font_family_component(const Stylesheet *sheet,
                                  const char *text, size_t length,
                                  FontFamily *generic)
{
    const char *value = text;
    trim(&value, &length);
    if (length == 0) return false;
    bool selected = false;
    bool selected_web = false;
    bool fallback_selected = false;
    unsigned web_slot = 0;
    *generic = FONT_SANS;
    for (size_t at = 0; at < length;) {
        while (at < length && isspace((unsigned char) value[at])) at++;
        if (at == length) return false;
        size_t start = at;
        bool quoted = value[at] == '\'' || value[at] == '"';
        if (quoted) {
            char quote = value[at++];
            size_t name_start = at;
            bool closed = false;
            while (at < length) {
                if (value[at] == '\\' && at + 1 < length) {
                    at += 2;
                    continue;
                }
                if (value[at++] == quote) {
                    closed = true;
                    break;
                }
            }
            if (!closed || at - start <= 2) return false;
            consider_font_family(
                sheet, value + name_start, at - name_start - 1,
                &selected, &selected_web, &fallback_selected,
                &web_slot, generic);
            while (at < length && isspace((unsigned char) value[at])) at++;
            if (at < length && value[at] != ',') return false;
        } else {
            while (at < length && value[at] != ',') at++;
            size_t end = at;
            while (end > start
                   && isspace((unsigned char) value[end - 1])) end--;
            if (end == start) return false;
            for (size_t i = start; i < end; i++) {
                unsigned char character = (unsigned char) value[i];
                /* A name that starts with a digit must be quoted. */
                size_t word = i + (character == '-');
                if ((i == start || isspace((unsigned char) value[i - 1]))
                    && word < end && isdigit((unsigned char) value[word]))
                    return false;
                if (character == '\\' && i + 1 < end) {
                    i++;
                    continue;
                }
                if (!(isalnum(character) || character == '-' || character == '_'
                      || isspace(character) || character >= 0x80)) return false;
            }
            size_t family_length = end - start;
            if (span_case_equal(value + start, family_length, "inherit")
                || span_case_equal(value + start, family_length, "initial")
                || span_case_equal(value + start, family_length, "unset")
                || span_case_equal(value + start, family_length, "revert")
                || span_case_equal(value + start, family_length,
                                   "revert-layer")) return false;
            consider_font_family(
                sheet, value + start, family_length,
                &selected, &selected_web, &fallback_selected,
                &web_slot, generic);
        }
        if (at == length) break;
        at++;
        size_t remaining = at;
        while (remaining < length
               && isspace((unsigned char) value[remaining])) remaining++;
        if (remaining == length) return false;
    }
    if (selected_web) {
        FontFamily encoded = FONT_SANS;
        if (!font_family_web(web_slot, *generic, &encoded)) return false;
        *generic = encoded;
    }
    return true;
}

bool style_font_family_is_monospace(const char *text, size_t length)
{
    trim(&text, &length);
    return span_case_equal(text, length, "monospace");
}

bool style_parse_font_shorthand(const Stylesheet *sheet, const char *text,
                                 size_t length, ComputedStyle *font)
{
    struct StyleLongValue *mark = sheet == NULL ? NULL : sheet->long_values;
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *resolved = style_resolve_text(sheet, text, length, small);
    bool ok = resolved != NULL
        && style_parse_resolved_font(sheet, resolved, font, NULL);
    style_long_values_end(sheet, mark);
    return ok;
}

bool style_parse_resolved_font(const Stylesheet *sheet, const char *resolved,
                               ComputedStyle *font, const char **family)
{
    const char *cursor = resolved;
    const char *limit = resolved + strlen(resolved);
    /* A system font is one word for a whole declaration. */
    unsigned system = style_word_set(
        resolved, (size_t) (limit - resolved),
        "caption|icon|menu|message-box|small-caption|status-bar"
        "|-webkit-control|-webkit-mini-control|-webkit-small-control");
    if (system != 0 && (system & (system - 1u)) == 0) {
        cursor = system < 64u ? "16px sans-serif" : "13.3333px sans-serif";
        limit = cursor + strlen(cursor);
    }
    ComputedStyle parsed = {0};
    parsed.font_family = FONT_SANS;
    parsed.font_weight = 400;
    unsigned categories = 0;
    unsigned normals = 0;
    unsigned oblique_angles = 0;
    bool style_seen = false;
    bool oblique_style = false;
    bool variant_seen = false;
    bool weight_seen = false;
    bool stretch_seen = false;
    for (;;) {
        const char *component = NULL;
        size_t component_length = 0;
        if (!next_font_component(&cursor, limit, &component,
                                 &component_length)
            || component == NULL || component_length == 0
            || (component_length == 1 && component[0] == '/')) return false;
        int size = 0;
        uint8_t unit = FONT_SIZE_UNIT_ABSOLUTE;
        uint8_t fraction = 0;
        if (parse_font_size_component(sheet, component, component_length,
                                      &size, &unit, &fraction)) {
            parsed.font_size = size;
            parsed.font_size_fraction = fraction;
            parsed.font_size_unit = unit;
            parsed.font_size_absolute =
                !span_case_equal(component, component_length, "medium");
            break;
        }
        if (span_case_equal(component, component_length, "normal")) {
            if (++normals + categories > 4) return false;
            continue;
        }
        if (span_case_equal(component, component_length, "italic")
            || span_case_equal(component, component_length, "oblique")) {
            if (style_seen) return false;
            style_seen = true;
            oblique_style = span_case_equal(component, component_length,
                                             "oblique");
            parsed.font_italic = true;
            categories++;
            if (normals + categories > 4) return false;
            continue;
        }
        if (oblique_style && oblique_angles < 2
            && style_parse_angle_degrees(component, component_length, false,
                                         &(double) {0.0})) {
            oblique_angles++;
            continue;
        }
        if (span_case_equal(component, component_length, "small-caps")) {
            if (variant_seen) return false;
            variant_seen = true;
            categories++;
        } else if (font_stretch_component(component, component_length)) {
            if (stretch_seen) return false;
            stretch_seen = true;
            categories++;
        } else {
            uint16_t weight = 400;
            if (weight_seen
                || !style_parse_font_weight_component(component, component_length,
                                                &weight)) return false;
            weight_seen = true;
            parsed.font_weight = weight;
            parsed.font_bold = weight >= 600;
            categories++;
        }
        if (normals + categories > 4) return false;
    }
    while (cursor < limit && isspace((unsigned char) *cursor)) cursor++;
    if (cursor < limit && *cursor == '/') {
        cursor++;
        const char *line_height = NULL;
        size_t line_height_length = 0;
        if (!next_font_component(&cursor, limit, &line_height,
                                 &line_height_length)
            || line_height == NULL || line_height_length == 0
            || (line_height_length == 1 && line_height[0] == '/')
            || !parse_font_line_height_component(
                   sheet, line_height, line_height_length,
                   &parsed.line_height)) return false;
    }
    while (cursor < limit && isspace((unsigned char) *cursor)) cursor++;
    if (cursor == limit
        || !style_font_family_component(sheet, cursor, (size_t) (limit - cursor),
                                  &parsed.font_family)) return false;
    parsed.font_monospace = style_font_family_is_monospace(
        cursor, (size_t) (limit - cursor));
    if (parsed.font_size_unit == FONT_SIZE_UNIT_ABSOLUTE) {
        int fixed = computed_style_font_size_fixed(&parsed);
        fixed = style_used_font_size_fixed(fixed);
        parsed.font_size = style_font_size_from_fixed(
            fixed, &parsed.font_size_fraction);
    }
    int fixed = computed_style_font_size_fixed(&parsed);
    parsed.font_scale = fixed >= 20 * 64 ? 3
                        : (fixed >= 13 * 64 ? 2 : 1);
    if (family != NULL) *family = cursor;
    *font = parsed;
    return true;
}

/* The content-sized minmax() floors, which leave the track minimum 0.
   CSS keywords are ASCII case-insensitive. */
static bool grid_track_keyword_floor(const char *text, size_t length)
{
    return span_case_equal(text, length, "auto")
        || span_case_equal(text, length, "min-content")
        || span_case_equal(text, length, "max-content");
}

/* A percentage or a math function as a track size: pixels as a fixed track,
   anything that depends on the container as a percentage one. */
static bool grid_track_length(const Stylesheet *sheet, const char *text,
                              size_t length, uint8_t *type, unsigned *value)
{
    StyleLength parsed = 0;
    /* As style_parse_margin_length does: the sheet is only written to by
       interning the program. */
    if (!parse_style_length((Stylesheet *) sheet, text, length, &parsed, NULL))
        return false;
    *type = GRID_TRACK_PERCENT;
    if (parsed >= STYLE_LENGTH_PROGRAM_TAG) {
        unsigned program = (unsigned) (parsed - STYLE_LENGTH_PROGRAM_TAG);
        *value = GRID_TRACK_PROGRAM_BASE + program;
        return program <= UINT16_MAX - GRID_TRACK_PROGRAM_BASE;
    }
    if (parsed >= STYLE_LENGTH_PERCENT_TAG) {
        int64_t q16 = (int64_t) parsed - STYLE_LENGTH_PERCENT_TAG
            - STYLE_LENGTH_PERCENT_BIAS;
        int64_t hundredths = q16 <= 0 ? 0
            : (q16 * 100 + STYLE_MATH_Q16 / 2) / STYLE_MATH_Q16;
        *value = hundredths >= GRID_TRACK_PROGRAM_BASE
            ? GRID_TRACK_PROGRAM_BASE - 1u : (unsigned) hundredths;
        return true;
    }
    *type = GRID_TRACK_FIXED;
    *value = parsed < 0 ? 0 : parsed > INT16_MAX ? INT16_MAX
        : (unsigned) parsed;
    return true;
}

/* The floor of minmax(<floor>, <ceiling>), given the text after
   "minmax(": the part before its top-level comma. False without one. */
static bool grid_minmax_floor(const char *text, size_t length,
                              const char **floor, size_t *floor_length)
{
    size_t cursor = 0, start = 0, end = 0;
    if (!style_next_top_level(text, length, ',', &cursor, &start, &end)
        || cursor > length) return false;
    *floor = text + start;
    *floor_length = end - start;
    return true;
}

bool style_parse_grid_track(const Stylesheet *sheet, const char *text,
                            size_t length, uint8_t *type,
                            unsigned *value, unsigned *minimum)
{
    trim(&text, &length);
    *type = GRID_TRACK_AUTO;
    *value = 0;
    *minimum = 0;
    if (length == 0) return false;
    if (length > 8 && memcmp(text, "minmax(", 7) == 0
        && text[length - 1] == ')') {
        /* minmax(<inflexible-breadth>, <track-breadth>): exactly two
           arguments. A floor that is not a non-negative length or
           percentage or an auto/min-content/max-content keyword, or a
           ceiling that is not a track breadth (a nested minmax() or
           fit-content() is not), makes the track invalid. */
        const char *inside = text + 7;
        size_t inside_length = length - 8;
        size_t cursor = 0, floor_start = 0, floor_end = 0;
        size_t ceiling_start = 0, ceiling_end = 0;
        if (!style_next_top_level(inside, inside_length, ',', &cursor,
                                  &floor_start, &floor_end)
            || !style_next_top_level(inside, inside_length, ',', &cursor,
                                     &ceiling_start, &ceiling_end)
            || cursor <= inside_length) return false;
        const char *floor_text = inside + floor_start;
        size_t floor_length = floor_end - floor_start;
        const char *ceiling_text = inside + ceiling_start;
        size_t ceiling_length = ceiling_end - ceiling_start;
        if (!grid_track_keyword_floor(floor_text, floor_length)) {
            uint8_t floor_type = GRID_TRACK_FIXED;
            if (floor_text[0] == '-'
                || !grid_track_length(sheet, floor_text, floor_length,
                                      &floor_type, minimum)) return false;
            if (floor_type == GRID_TRACK_PERCENT)
                *minimum |= GRID_TRACK_PERCENT_MINIMUM;
        }
        if ((ceiling_length > 7 && memcmp(ceiling_text, "minmax(", 7) == 0)
            || (ceiling_length > 12
                && memcmp(ceiling_text, "fit-content(", 12) == 0))
            return false;
        uint8_t maximum_type = GRID_TRACK_AUTO;
        unsigned maximum_value = 0;
        unsigned ignored_minimum = 0;
        if (!style_parse_grid_track(sheet, ceiling_text, ceiling_length,
                                    &maximum_type, &maximum_value,
                                    &ignored_minimum)) return false;
        *type = maximum_type;
        *value = maximum_value;
        if (*type == GRID_TRACK_FIXED && *minimum > *value
            && !(*minimum & GRID_TRACK_PERCENT_MINIMUM)) {
            *minimum = *value;
        }
        return true;
    }
    char token[96];
    if (length >= sizeof(token)) return false;
    memcpy(token, text, length);
    token[length] = '\0';
    char *end = NULL;
    double number = strtod(token, &end);
    while (end != NULL && isspace((unsigned char) *end)) end++;
    if (end != NULL && end != token && strcmp(end, "fr") == 0) {
        if (!isfinite(number) || number < 0.0) return false;
        /* Zero is meaningful: accordions and carousels commonly animate
           grid rows between 0fr and 1fr to collapse overflow exactly. */
        if (number > 0.0 && number < 0.001) number = 0.001;
        if (number > 65.535) number = 65.535;
        *type = GRID_TRACK_FLEX;
        *value = (unsigned) (number * 1000.0 + 0.5);
        return true;
    }
    if (*token != '-'
        && grid_track_length(sheet, text, length, type, value)) {
        if (*type == GRID_TRACK_FIXED) *minimum = *value;
        return true;
    }
    *type = GRID_TRACK_AUTO;
    *value = 0;
    if (strcmp(token, "auto") == 0) {
        *value = GRID_TRACK_AUTO_VALUE;
        return true;
    }
    if (strcmp(token, "min-content") == 0) {
        *value = GRID_TRACK_MIN_CONTENT_VALUE;
        return true;
    }
    if (strcmp(token, "max-content") == 0) {
        *value = GRID_TRACK_MAX_CONTENT_VALUE;
        return true;
    }
    if (length > 13 && memcmp(text, "fit-content(", 12) == 0
        && text[length - 1] == ')') {
        uint8_t cap_type = GRID_TRACK_FIXED;
        unsigned cap = 0;
        text += 12;
        length -= 13;
        trim(&text, &length);
        if (length == 0 || *text == '-'
            || !grid_track_length(sheet, text, length, &cap_type, &cap))
            return false;
        if (cap_type == GRID_TRACK_PERCENT && cap < GRID_TRACK_PROGRAM_BASE) {
            /* The value holds pixels or a program. */
            StyleLength program = 0;
            if (!parse_style_length_flags((Stylesheet *) sheet, text, length,
                                          STYLE_LENGTH_KEEP_PROGRAM, &program,
                                          NULL)
                || program - STYLE_LENGTH_PROGRAM_TAG
                    > UINT16_MAX - GRID_TRACK_PROGRAM_BASE) return false;
            cap = GRID_TRACK_PROGRAM_BASE
                + (unsigned) (program - STYLE_LENGTH_PROGRAM_TAG);
        } else if (cap_type == GRID_TRACK_FIXED
                   && cap >= (GRID_TRACK_PROGRAM_BASE
                              & GRID_TRACK_FIT_CONTENT_MASK)) {
            cap = (GRID_TRACK_PROGRAM_BASE & GRID_TRACK_FIT_CONTENT_MASK) - 1u;
        }
        *value = GRID_TRACK_FIT_CONTENT_FLAG | cap;
        return true;
    }
    return false;
}

bool style_parse_grid_line(const Stylesheet *sheet, const char *text,
                            size_t length, int *line, int *span)
{
    char value[STYLE_KEYWORD_RESOLVED_CAPACITY];
    *line = 0;
    *span = 0;
    if (!style_resolve_value(sheet, text, length, value, sizeof(value), 0)) {
        return false;
    }
    char *start = value;
    while (isspace((unsigned char) *start)) start++;
    char *tail = start + strlen(start);
    while (tail > start && isspace((unsigned char) tail[-1])) *--tail = '\0';
    if (strcmp(start, "auto") == 0) return true;
    if (strncmp(start, "span", 4) == 0
        && isspace((unsigned char) start[4])) {
        char *end = NULL;
        long parsed = strtol(start + 5, &end, 10);
        while (end != NULL && isspace((unsigned char) *end)) end++;
        if (end != NULL && end != start + 5 && *end == '\0' && parsed > 0) {
            /* Spans past the compact bound still cover every track the
               layout envelope can hold. */
            if (parsed > COMPUTED_GRID_SPAN_LIMIT) {
                parsed = COMPUTED_GRID_SPAN_LIMIT;
            }
            *span = (int) parsed;
            return true;
        }
        return false;
    }
    char *end = NULL;
    long parsed = strtol(start, &end, 10);
    while (end != NULL && isspace((unsigned char) *end)) end++;
    if (end == NULL || end == start || *end != '\0' || parsed == 0) {
        return false;
    }
    if (parsed < -COMPUTED_GRID_LINE_LIMIT) {
        parsed = -COMPUTED_GRID_LINE_LIMIT;
    }
    if (parsed > COMPUTED_GRID_LINE_LIMIT) parsed = COMPUTED_GRID_LINE_LIMIT;
    *line = (int) parsed;
    return true;
}

static bool grid_area_name_byte(unsigned char character)
{
    return isalnum(character) || character == '_' || character == '-'
           || character >= 0x80;
}

static StyleGridAreas *style_grid_areas(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return NULL;
    if (sheet->grid_areas == NULL) {
        sheet->grid_areas = budget_calloc(
            sheet->budget, 1, sizeof(*sheet->grid_areas));
    }
    return sheet->grid_areas;
}

bool style_table_reserve(Stylesheet *sheet, void **table, uint8_t *capacity,
                         unsigned needed, unsigned limit, size_t size)
{
    if (needed <= *capacity) return true;
    if (needed > limit) return false;
    unsigned grown = *capacity == 0 ? 8u : *capacity * 2u;
    if (grown < needed) grown = needed;
    if (grown > limit) grown = limit;
    void *moved = budget_realloc(sheet->budget, *table, grown * size);
    if (moved == NULL) return false;
    *table = moved;
    *capacity = (uint8_t) grown;
    return true;
}

/* The one-based id of a name, or 0. */
static uint8_t grid_find_name(const StyleGridName *names, unsigned count,
                              const char *name, size_t length)
{
    for (unsigned i = 0; i < count; i++) {
        if (strlen(names[i]) == length
            && memcmp(names[i], name, length) == 0) return (uint8_t) (i + 1u);
    }
    return 0;
}

static uint8_t grid_intern_name(Stylesheet *sheet, bool line,
                                const char *name, size_t length)
{
    StyleGridAreas *areas = length == 0
        || length >= STYLE_GRID_AREA_NAME_CAPACITY
        ? NULL : style_grid_areas(sheet);
    if (areas == NULL) return 0;
    StyleGridName **names = line ? &areas->line_names : &areas->names;
    uint8_t *count = line ? &areas->line_name_count : &areas->name_count;
    uint8_t *capacity = line ? &areas->line_name_capacity
                             : &areas->name_capacity;
    uint8_t id = grid_find_name(*names, *count, name, length);
    if (id != 0) return id;
    _Static_assert(STYLE_GRID_LINE_NAME_LIMIT == STYLE_GRID_AREA_NAME_LIMIT,
                   "both name tables share a limit");
    if (!style_table_reserve(sheet, (void **) names, capacity, *count + 1u,
                             STYLE_GRID_AREA_NAME_LIMIT, sizeof(**names)))
        return 0;
    char *copy = budget_malloc(sheet->budget, length + 1u);
    if (copy == NULL) return 0;
    memcpy(copy, name, length);
    copy[length] = '\0';
    (*names)[(*count)++] = copy;
    return *count;
}

static uint8_t style_find_grid_line_name(
    const StyleGridAreas *areas, const char *name, size_t length)
{
    return grid_find_name(areas->line_names, areas->line_name_count,
                          name, length);
}

static bool grid_line_name_valid(const char *name, size_t length)
{
    if (name == NULL || length == 0
        || length >= STYLE_GRID_AREA_NAME_CAPACITY) return false;
    size_t first = name[0] == '-' ? 1u : 0u;
    if (first >= length || isdigit((unsigned char) name[first])) return false;
    for (size_t i = 0; i < length; i++) {
        if (!grid_area_name_byte((unsigned char) name[i])) return false;
    }
    return !(length == 4 && memcmp(name, "auto", 4) == 0)
        && !(length == 4 && memcmp(name, "span", 4) == 0)
        && !(length == 7 && memcmp(name, "initial", 7) == 0)
        && !(length == 7 && memcmp(name, "inherit", 7) == 0)
        && !(length == 5 && memcmp(name, "unset", 5) == 0)
        && !(length == 6 && memcmp(name, "revert", 6) == 0)
        && !(length == 12 && memcmp(name, "revert-layer", 12) == 0);
}

bool style_parse_grid_line_or_name(
    Stylesheet *sheet, const char *text, size_t length,
    int *line, int *span, uint8_t *name_id)
{
    if (line == NULL || span == NULL || name_id == NULL) return false;
    *name_id = 0;
    if (style_parse_grid_line(sheet, text, length, line, span)) return true;
    char resolved[STYLE_GRID_AREA_NAME_CAPACITY];
    if (sheet == NULL
        || !style_resolve_value(
               sheet, text, length, resolved, sizeof(resolved), 0)) {
        return false;
    }
    const char *name = resolved;
    size_t name_length = strlen(resolved);
    trim(&name, &name_length);
    char canonical[STYLE_GRID_AREA_NAME_CAPACITY];
    if (!grid_line_name_valid(name, name_length)) {
        size_t first = 0, second;
        while (first < name_length && !isspace((unsigned char) name[first])) first++;
        second = first;
        while (second < name_length && isspace((unsigned char) name[second])) second++;
        if (!first || second == name_length) return false;
        const char *ordinal = name + second;
        size_t ordinal_length = name_length - second;
        if (grid_line_name_valid(name, first)) {
            name_length = first;
        } else if (grid_line_name_valid(name + second, name_length - second)) {
            ordinal = name;
            ordinal_length = first;
            name += second;
            name_length -= second;
        } else {
            return false;
        }
        int count = 0, ignored = 0;
        if (!style_parse_grid_line(sheet, ordinal, ordinal_length, &count, &ignored)
            || count == 0) return false;
        int used = snprintf(canonical, sizeof(canonical), "%.*s %d",
                            (int) name_length, name, count);
        if (used < 0 || (size_t) used >= sizeof(canonical)) return false;
        name = canonical;
        name_length = (size_t) used;
    }
    uint8_t id = grid_intern_name(sheet, true, name, name_length);
    if (id == 0) return false;
    *line = 0;
    *span = 0;
    *name_id = id;
    return true;
}

static bool grid_track_automatic_minimum(const char *text, size_t length)
{
    trim(&text, &length);
    /* A bare flexible track means minmax(auto, <flex>). Do not conflate
       it with minmax(0, <flex>), whose zero minimum deliberately shrinks. */
    if (length <= 7 || memcmp(text, "minmax(", 7) != 0) return true;
    const char *floor = NULL;
    size_t floor_length = 0;
    return grid_minmax_floor(text + 7, length - 7, &floor, &floor_length)
        && grid_track_keyword_floor(floor, floor_length);
}

#define GRID_TRACK_TYPE_PERCENT_FLOOR UINT8_C(0x80)
#define GRID_TRACK_TYPE_BOUNDED UINT8_C(0x40)
#define GRID_TRACK_TYPE_FLAGS \
    (GRID_TRACK_TYPE_PERCENT_FLOOR | GRID_TRACK_TYPE_BOUNDED)

static bool grid_track_is_minmax(const char *text, size_t length)
{
    trim(&text, &length);
    return length > 8 && memcmp(text, "minmax(", 7) == 0
        && text[length - 1] == ')';
}

static void grid_store_track(StyleGridTrackTemplate *parsed,
    uint8_t type, unsigned value, unsigned minimum, bool automatic_minimum,
    bool ranged)
{
    unsigned index = parsed->track_count++;
    bool percent_floor = (minimum & GRID_TRACK_PERCENT_MINIMUM) != 0;
    unsigned clamped_value = value > UINT16_MAX ? UINT16_MAX : value;
    unsigned clamped_minimum = percent_floor
        ? (minimum & ~GRID_TRACK_PERCENT_MINIMUM)
        : (minimum > UINT16_MAX ? UINT16_MAX : minimum);
    bool bounded = ranged
        && ((type == GRID_TRACK_FIXED
             && (percent_floor || clamped_minimum < clamped_value))
            || (type == GRID_TRACK_PERCENT
                && (!percent_floor || clamped_minimum != clamped_value)));
    parsed->track_types[index] = type
        | (percent_floor ? GRID_TRACK_TYPE_PERCENT_FLOOR : 0)
        | (bounded ? GRID_TRACK_TYPE_BOUNDED : 0);
    parsed->track_values[index] = (uint16_t) clamped_value;
    parsed->track_minimums[index] = (uint16_t) clamped_minimum;
    if (automatic_minimum)
        parsed->automatic_minimums[index / 8u] |= (uint8_t) (1u << (index % 8u));
}

/* A track list while it is read. Names point into the list's text. */
typedef struct {
    const Stylesheet *sheet;
    StyleGridTrackTemplate tracks;
    const char *names[GRID_TRACK_REPEAT_LIMIT + 1]
                     [STYLE_GRID_LINE_NAMES_PER_LINE];
    uint8_t name_lengths[GRID_TRACK_REPEAT_LIMIT + 1]
                        [STYLE_GRID_LINE_NAMES_PER_LINE];
    unsigned subgrid_line;
    /* grid-auto-rows/columns: sizes alone. */
    bool sizes_only;
    bool repeated;
    bool has_names;
    /* A track found no room: tracks from there on are only checked, and the
       lines before them keep their places. */
    bool dropped;
} GridTrackParse;

/* The names between brackets, from after the first to after the last. False
   when they are not names. A name that finds no room on its line is left
   out: only an item placed by it is placed automatically. */
static bool grid_parse_line_names(GridTrackParse *parse, const char *text,
                                  size_t length, size_t *at)
{
    unsigned line = parse->tracks.subgrid ? parse->subgrid_line++
                                          : parse->tracks.track_count;
    while (*at < length && text[*at] != ']') {
        if (isspace((unsigned char) text[*at])) {
            ++*at;
            continue;
        }
        size_t start = *at;
        while (*at < length && text[*at] != ']'
               && !isspace((unsigned char) text[*at])) ++*at;
        size_t used = *at - start;
        if (!grid_line_name_valid(text + start, used)) return false;
        if (parse->dropped || line > GRID_TRACK_REPEAT_LIMIT) continue;
        for (unsigned slot = 0; slot < STYLE_GRID_LINE_NAMES_PER_LINE;
             slot++) {
            const char *held = parse->names[line][slot];
            if (held != NULL && (parse->name_lengths[line][slot] != used
                                 || memcmp(held, text + start, used) != 0))
                continue;
            parse->names[line][slot] = text + start;
            parse->name_lengths[line][slot] = (uint8_t) used;
            parse->has_names = true;
            break;
        }
    }
    return (*at)++ < length;
}

/* Whether a stored track has a definite size to count repetitions by. */
static bool grid_track_definite(const StyleGridTrackTemplate *tracks,
                                unsigned index)
{
    uint8_t type = tracks->track_types[index] & ~GRID_TRACK_TYPE_FLAGS;
    return type == GRID_TRACK_FIXED || type == GRID_TRACK_PERCENT
        || (tracks->automatic_minimums[index / 8u] & (1u << (index % 8u)))
               == 0;
}

static bool grid_parse_tracks(GridTrackParse *parse, const char *text,
                              size_t length, unsigned limit);

/* repeat(<count> | auto-fill | auto-fit, <tracks>), given what the
   parentheses hold. */
static bool grid_parse_repeat(GridTrackParse *parse, const char *text,
                              size_t length, unsigned limit)
{
    size_t body = 0, start = 0, end = 0;
    if (parse->repeated || parse->sizes_only
        || !style_next_top_level(text, length, ',', &body, &start, &end)
        || body > length) return false;
    const char *count_text = text + start;
    size_t count_length = end - start;
    StyleGridTrackTemplate *tracks = &parse->tracks;
    bool fits = span_case_equal(count_text, count_length, "auto-fit");
    bool automatic = fits
        || span_case_equal(count_text, count_length, "auto-fill");
    double count = 2.0;
    if (automatic ? tracks->repeat_tracks != 0
                  : !style_math_scalar(parse->sheet, count_text, count_length,
                                       STYLE_MATH_TYPE_NUMBER, &count)
                      || (memchr(count_text, '(', count_length) == NULL
                          && (count < 1.0 || count != floor(count))))
        return false;
    /* A function's result is rounded and brought into the range. */
    count = floor(count + 0.5);
    if (tracks->subgrid) {
        if (fits) return false;
        unsigned first_line = parse->subgrid_line;
        parse->repeated = true;
        if (!grid_parse_tracks(parse, text + body, length - body, limit)
            || first_line == parse->subgrid_line) return false;
        parse->repeated = false;
        unsigned lines = parse->subgrid_line - first_line;
        if (automatic) {
            if (parse->subgrid_line > limit + 1u) return false;
            tracks->repeat_start = (uint8_t) first_line;
            tracks->repeat_tracks = (uint8_t) lines;
        } else {
            /* Even a huge count copies at most the retained line slots. */
            while (--count >= 1 && parse->subgrid_line <= limit) {
                for (unsigned i = 0; i < lines && parse->subgrid_line <= limit; i++) {
                    unsigned to = parse->subgrid_line++;
                    memcpy(parse->names[to], parse->names[first_line + i],
                           sizeof(parse->names[to]));
                    memcpy(parse->name_lengths[to], parse->name_lengths[first_line + i],
                           sizeof(parse->name_lengths[to]));
                }
            }
        }
        return true;
    }
    unsigned first = tracks->track_count;
    parse->repeated = true;
    do {
        unsigned before = tracks->track_count;
        if (!grid_parse_tracks(parse, text + body, length - body, limit)
            || (tracks->track_count == before && !parse->dropped))
            return false;
    } while (--count >= 1.0 && !parse->dropped);
    parse->repeated = false;
    if (automatic && !parse->dropped) {
        tracks->repeat_start = (uint8_t) first;
        tracks->repeat_tracks =
            (uint8_t) ((tracks->track_count - first) / 2u);
        tracks->repeat_fits = fits;
    }
    return true;
}

static bool grid_parse_tracks(GridTrackParse *parse, const char *text,
                              size_t length, unsigned limit)
{
    size_t at = 0;
    while (at < length) {
        if (isspace((unsigned char) text[at])) {
            at++;
            continue;
        }
        if (text[at] == '[') {
            at++;
            if (parse->sizes_only
                || !grid_parse_line_names(parse, text, length, &at))
                return false;
            continue;
        }
        size_t start = at;
        for (int depth = 0; at < length; at++) {
            char character = text[at];
            if (character == '(') depth++;
            else if (character == ')' && depth > 0) depth--;
            else if (depth == 0 && (character == '['
                     || isspace((unsigned char) character))) break;
        }
        const char *token = text + start;
        size_t used = at - start;
        if (used > 8u && strncasecmp(token, "repeat(", 7) == 0
            && token[used - 1u] == ')') {
            if (!grid_parse_repeat(parse, token + 7, used - 8u, limit))
                return false;
            continue;
        }
        if (parse->tracks.subgrid) return false;
        uint8_t type = GRID_TRACK_AUTO;
        unsigned value = 0, minimum = 0;
        if (!style_parse_grid_track(parse->sheet, token, used, &type, &value,
                                    &minimum)) return false;
        if (parse->tracks.track_count >= limit) parse->dropped = true;
        else grid_store_track(&parse->tracks, type, value, minimum,
                              grid_track_automatic_minimum(token, used),
                              grid_track_is_minmax(token, used));
    }
    return true;
}

static StyleGridTrackTemplate *style_grid_track_storage_prepare_slot(
    Stylesheet *sheet, StyleGridTrackStorage *storage, size_t index)
{
    if (sheet == NULL || sheet->budget == NULL || storage == NULL
        || index >= STYLE_GRID_TRACK_TEMPLATE_LIMIT) return NULL;
    size_t block_index = index / STYLE_GRID_TRACK_BLOCK_SIZE;
    if (block_index >= storage->capacity) {
        size_t capacity = storage->capacity == 0
            ? 2u : storage->capacity * 2u;
        if (capacity <= block_index) capacity = block_index + 1u;
        if (capacity > STYLE_GRID_TRACK_BLOCK_COUNT) {
            capacity = STYLE_GRID_TRACK_BLOCK_COUNT;
        }
        size_t old_capacity = storage->capacity;
        StyleGridTrackTemplate **blocks = budget_realloc(
            sheet->budget, storage->blocks,
            capacity * sizeof(*blocks));
        if (blocks == NULL) return NULL;
        memset(blocks + old_capacity, 0,
               (capacity - old_capacity) * sizeof(*blocks));
        storage->blocks = blocks;
        storage->capacity = capacity;
    }
    if (storage->blocks[block_index] == NULL) {
        storage->blocks[block_index] = budget_calloc(
            sheet->budget, STYLE_GRID_TRACK_BLOCK_SIZE,
            sizeof(*storage->blocks[block_index]));
        if (storage->blocks[block_index] == NULL) return NULL;
    }
    return style_grid_track_storage_slot(storage, index);
}

/* The one-based id of a track list, kept once per stylesheet. Zero when it
   is invalid or memory refuses. */
static unsigned grid_retain_tracks(Stylesheet *sheet, const char *value,
                                   unsigned limit, bool sizes_only,
                                   bool *subgrid)
{
    GridTrackParse parse = {.sheet = sheet, .sizes_only = sizes_only};
    StyleGridTrackTemplate *tracks = &parse.tracks;
    if (!sizes_only && strncasecmp(value, "subgrid", 7) == 0
        && (value[7] == '\0' || isspace((unsigned char) value[7])
            || value[7] == '[')) {
        tracks->subgrid = 1u;
        value += 7;
    }
    *subgrid = tracks->subgrid != 0;
    if (!grid_parse_tracks(&parse, value, strlen(value), limit)
        || (tracks->track_count == 0 && !*subgrid)) return 0;
    if (*subgrid) tracks->subgrid_lines = (uint8_t)
        (parse.subgrid_line > limit ? limit + 1u : parse.subgrid_line);
    for (unsigned i = 0; tracks->repeat_tracks != 0
                         && i < tracks->track_count; i++)
        if (!grid_track_definite(tracks, i)) return 0;
    /* A named line resolves to a positive placement line, which must stay
       exactly encodable rather than be silently clamped by the signed-byte
       placement representation. */
    _Static_assert(GRID_TRACK_REPEAT_LIMIT + 1 <= COMPUTED_GRID_LINE_LIMIT,
                   "named grid lines must remain encodable");

    StyleGridTrackStorage *storage = sheet->grid_tracks;
    if (storage == NULL) {
        storage = budget_calloc(sheet->budget, 1, sizeof(*storage));
        if (storage == NULL) return 0;
        sheet->grid_tracks = storage;
    }
    StyleGridTrackTemplate *retained = style_grid_track_storage_prepare_slot(
        sheet, storage, storage->count);
    if (retained == NULL
        && storage->count < STYLE_GRID_TRACK_TEMPLATE_LIMIT) return 0;
    for (unsigned line = 0; parse.has_names && line <= GRID_TRACK_REPEAT_LIMIT;
         line++) {
        for (unsigned slot = 0; slot < STYLE_GRID_LINE_NAMES_PER_LINE;
             slot++) {
            if (parse.names[line][slot] == NULL) break;
            tracks->line_names[line][slot] = grid_intern_name(
                sheet, true, parse.names[line][slot],
                parse.name_lengths[line][slot]);
            if (tracks->line_names[line][slot] == 0) return 0;
        }
    }
    for (size_t i = 0; i < storage->count; i++) {
        const StyleGridTrackTemplate *existing =
            style_grid_track_storage_const_slot(storage, i);
        if (existing != NULL
            && memcmp(existing, tracks, sizeof(*tracks)) == 0)
            return (unsigned) i + 1u;
    }
    if (retained == NULL) return 0;
    *retained = *tracks;
    return (unsigned) ++storage->count;
}

bool style_parse_grid_tracks(Stylesheet *sheet, const char *text,
                             size_t length, bool rows, ComputedStyle *style)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    /* A value that cannot be resolved is an invalid declaration, which CSS
       drops at parse time: the previously cascaded list survives. */
    char *value = style_resolve_text(sheet, text, length, small);
    if (sheet == NULL || style == NULL || value == NULL) return false;
    unsigned id = 0;
    bool subgrid = false;
    if (strcasecmp(value, "none") != 0) {
        id = grid_retain_tracks(sheet, value, GRID_TRACK_REPEAT_LIMIT, false,
                                &subgrid);
        if (id == 0) return false;
    }
    if (rows) {
        computed_style_set_grid_subgrid_rows(style, subgrid);
        computed_style_set_grid_row_template_id(style, id);
    } else {
        computed_style_set_grid_subgrid_columns(style, subgrid);
        computed_style_set_grid_column_template_id(style, id);
    }
    return true;
}

bool style_parse_grid_auto_tracks(Stylesheet *sheet, const char *text,
                                  size_t length, uint16_t *id)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *value = style_resolve_text(sheet, text, length, small);
    if (value == NULL) return false;
    size_t used = strlen(value);
    const char *list = value;
    trim(&list, &used);
    bool subgrid = false;
    unsigned template_id = 0;
    if (!style_reset_keyword(list, used)
        && !span_case_equal(list, used, "auto")) {
        template_id = grid_retain_tracks(sheet, value,
                                         GRID_TRACK_REPEAT_LIMIT, true,
                                         &subgrid);
        if (template_id == 0) return false;
    }
    *id = (uint16_t) template_id;
    return true;
}

/* An area while grid-template-areas is read; its name points into the text. */
typedef struct {
    const char *name;
    size_t length;
    StyleGridAreaRect rect;
} GridAreaParse;

/* Adds the cell at `row`, `column` to its area. An area is filled in reading
   order, so it is a rectangle when every cell continues its first row or
   starts the next one, and the last row is full. */
static bool grid_area_add_cell(StyleGridAreaRect *rect, unsigned *filled,
                               unsigned row, unsigned column)
{
    if (rect->row_end == 0) {
        rect->row_start = (uint8_t) row;
        rect->row_end = (uint8_t) (row + 1u);
        rect->column_start = (uint8_t) column;
        rect->column_end = (uint8_t) (column + 1u);
        *filled = 1;
        return true;
    }
    unsigned width = (unsigned) rect->column_end - rect->column_start;
    if (row + 1u == rect->row_end) {
        if (column != rect->column_start + *filled) return false;
        if (rect->row_start + 1u == rect->row_end) {
            rect->column_end = (uint8_t) (column + 1u);
        } else if (*filled == width) {
            return false;
        }
        ++*filled;
        return true;
    }
    if (row != rect->row_end || *filled != width
        || column != rect->column_start) return false;
    rect->row_end = (uint8_t) (row + 1u);
    *filled = 1;
    return true;
}

/* Reads the strings into `areas`, which holds `capacity`. A `count` past the
   capacity asks for more room. */
static bool grid_parse_area_strings(const char *value, size_t value_length,
    GridAreaParse *areas, unsigned *filled, unsigned capacity,
    unsigned *count, unsigned *rows, unsigned *columns)
{
    size_t at = 0;
    *count = *rows = *columns = 0;
    while (at < value_length) {
        if (isspace((unsigned char) value[at])) {
            at++;
            continue;
        }
        char quote = value[at];
        if ((quote != '"' && quote != '\'')
            || *rows >= STYLE_GRID_AREA_ROW_LIMIT) return false;
        at++;
        unsigned column = 0;
        for (; at < value_length && value[at] != quote; column++) {
            if (isspace((unsigned char) value[at])) {
                at++;
                column--;
                continue;
            }
            if (column >= GRID_TRACK_REPEAT_LIMIT) return false;
            if (value[at] == '.') {
                while (at < value_length && value[at] == '.') at++;
                continue;
            }
            size_t start = at;
            while (at < value_length
                   && grid_area_name_byte((unsigned char) value[at])) at++;
            size_t used = at - start;
            if (used == 0 || used >= STYLE_GRID_AREA_NAME_CAPACITY)
                return false;
            unsigned area = 0;
            while (area < *count && area < capacity
                   && (areas[area].length != used
                       || memcmp(areas[area].name, value + start, used) != 0))
                area++;
            if (area == *count) {
                if (area >= capacity) {
                    ++*count;
                    return true;
                }
                areas[area] = (GridAreaParse) {.name = value + start,
                                               .length = used};
                ++*count;
            }
            if (!grid_area_add_cell(&areas[area].rect, &filled[area], *rows,
                                    column)) return false;
        }
        if (at >= value_length || column == 0
            || (*rows != 0 && column != *columns)) return false;
        at++;
        *columns = column;
        ++*rows;
    }
    for (unsigned i = 0; i < *count; i++)
        if (filled[i] != (unsigned) areas[i].rect.column_end
                - areas[i].rect.column_start) return false;
    return *rows != 0;
}

bool style_parse_grid_template_areas(
    Stylesheet *sheet, const char *text, size_t length, ComputedStyle *style)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *value = style_resolve_text(sheet, text, length, small);
    if (sheet == NULL || style == NULL || value == NULL) return false;
    size_t value_length = strlen(value);
    const char *list = value;
    trim(&list, &value_length);
    if (span_case_equal(list, value_length, "none")) {
        computed_style_set_grid_template_area_id(style, 0);
        return true;
    }
    StyleGridAreas *areas = style_grid_areas(sheet);
    if (areas == NULL) return false;
    /* Most templates name a few areas; the rest read once more with room for
       as many as an id can number. */
    GridAreaParse few[12];
    unsigned few_filled[12];
    GridAreaParse *parsed = few;
    unsigned *filled = few_filled, count = 0, rows = 0, columns = 0;
    bool valid = grid_parse_area_strings(list, value_length, few, few_filled,
        12u, &count, &rows, &columns);
    if (valid && count > 12u) {
        parsed = (GridAreaParse *) (void *) style_long_value(sheet,
            STYLE_GRID_AREA_NAME_LIMIT * (sizeof(*parsed) + sizeof(*filled)));
        if (parsed == NULL) return false;
        filled = (unsigned *) (void *) (parsed + STYLE_GRID_AREA_NAME_LIMIT);
        valid = grid_parse_area_strings(list, value_length, parsed, filled,
            STYLE_GRID_AREA_NAME_LIMIT, &count, &rows, &columns)
            && count <= STYLE_GRID_AREA_NAME_LIMIT;
    }
    if (!valid) return false;
    for (unsigned i = 0; i < count; i++) {
        parsed[i].rect.name_id = grid_intern_name(sheet, false,
            parsed[i].name, parsed[i].length);
        if (parsed[i].rect.name_id == 0) return false;
    }
    for (unsigned id = 0; id < areas->template_count; id++) {
        const StyleGridAreaTemplate *held = &areas->templates[id];
        bool same = held->rows == rows && held->columns == columns
            && held->area_count == count;
        for (unsigned i = 0; same && i < count; i++)
            same = memcmp(&held->areas[i], &parsed[i].rect,
                          sizeof(parsed[i].rect)) == 0;
        if (!same) continue;
        computed_style_set_grid_template_area_id(style, (uint8_t) (id + 1u));
        return true;
    }
    if (!style_table_reserve(sheet, (void **) &areas->templates,
                            &areas->template_capacity,
                            areas->template_count + 1u,
                            STYLE_GRID_AREA_TEMPLATE_LIMIT,
                            sizeof(*areas->templates))) return false;
    StyleGridAreaTemplate added = {
        .rows = (uint8_t) rows, .columns = (uint8_t) columns,
        .area_count = (uint8_t) count,
        .areas = budget_calloc(sheet->budget, count + 1u,
                               sizeof(*added.areas))
    };
    if (added.areas == NULL) return false;
    for (unsigned i = 0; i < count; i++) added.areas[i] = parsed[i].rect;
    areas->templates[areas->template_count++] = added;
    computed_style_set_grid_template_area_id(style, areas->template_count);
    return true;
}

bool style_parse_grid_area_name(
    Stylesheet *sheet, const char *text, size_t length, ComputedStyle *style)
{
    char resolved[STYLE_GRID_AREA_NAME_CAPACITY];
    if (sheet == NULL || style == NULL
        || !style_resolve_value(
               sheet, text, length, resolved, sizeof(resolved), 0)) {
        return false;
    }
    const char *name = resolved;
    size_t name_length = strlen(name);
    trim(&name, &name_length);
    if (name_length == 0
        || (name_length == 4 && memcmp(name, "auto", 4) == 0)
        || (name_length == 4 && memcmp(name, "span", 4) == 0)
        || (name_length == 7 && memcmp(name, "initial", 7) == 0)
        || (name_length == 7 && memcmp(name, "inherit", 7) == 0)
        || (name_length == 5 && memcmp(name, "unset", 5) == 0)
        || (name_length == 6 && memcmp(name, "revert", 6) == 0)
        || (name_length == 12
            && memcmp(name, "revert-layer", 12) == 0)) {
        return false;
    }
    size_t first = name[0] == '-' ? 1u : 0u;
    if (first >= name_length
        || isdigit((unsigned char) name[first])
        || (name[first] == '-' && first + 1u >= name_length)) return false;
    for (size_t i = 0; i < name_length; i++) {
        if (!grid_area_name_byte((unsigned char) name[i])) return false;
    }
    uint8_t id = grid_intern_name(sheet, false, name, name_length);
    if (id == 0) return false;
    computed_style_set_grid_named_area_id(style, id);
    return true;
}

static const StyleGridAreaTemplate *style_grid_area_template(
    const Stylesheet *sheet, const ComputedStyle *container)
{
    uint8_t id = computed_style_grid_template_area_id(container);
    if (sheet == NULL || sheet->grid_areas == NULL || id == 0
        || id > sheet->grid_areas->template_count) return NULL;
    return &sheet->grid_areas->templates[id - 1u];
}

unsigned stylesheet_grid_template_area_rows(
    const Stylesheet *sheet, const ComputedStyle *container)
{
    const StyleGridAreaTemplate *areas =
        style_grid_area_template(sheet, container);
    return areas == NULL ? 0 : areas->rows;
}

unsigned stylesheet_grid_template_area_columns(
    const Stylesheet *sheet, const ComputedStyle *container)
{
    const StyleGridAreaTemplate *areas =
        style_grid_area_template(sheet, container);
    return areas == NULL ? 0 : areas->columns;
}

bool stylesheet_resolve_named_grid_area(
    const Stylesheet *sheet, const ComputedStyle *container,
    ComputedStyle *item)
{
    uint8_t name_id = computed_style_grid_named_area_id(item);
    const StyleGridAreaTemplate *areas =
        style_grid_area_template(sheet, container);
    if (name_id == 0 || areas == NULL) return false;
    for (uint8_t i = 0; i < areas->area_count; i++) {
        const StyleGridAreaRect *area = &areas->areas[i];
        if (area->name_id != name_id) continue;
        computed_style_set_grid_named_area_id(item, 0);
        computed_style_set_grid_row_start(
            item, computed_style_encode_grid_line(area->row_start + 1));
        computed_style_set_grid_row_end(
            item, computed_style_encode_grid_line(area->row_end + 1));
        computed_style_set_grid_column_start(
            item, computed_style_encode_grid_line(area->column_start + 1));
        computed_style_set_grid_column_end(
            item, computed_style_encode_grid_line(area->column_end + 1));
        return true;
    }
    return false;
}

static bool append_grid_area_serialization(
    char *output, size_t capacity, size_t *used,
    const char *text, size_t length)
{
    if (output == NULL || used == NULL || text == NULL || capacity == 0
        || length >= capacity - *used) return false;
    memcpy(output + *used, text, length);
    *used += length;
    output[*used] = '\0';
    return true;
}

bool stylesheet_serialize_grid_template_areas(
    const Stylesheet *sheet, const ComputedStyle *container,
    char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return false;
    output[0] = '\0';
    const StyleGridAreaTemplate *areas =
        style_grid_area_template(sheet, container);
    if (areas == NULL || sheet == NULL || sheet->grid_areas == NULL) {
        size_t used = 0;
        return append_grid_area_serialization(
            output, capacity, &used, "none", 4);
    }
    size_t used = 0;
    for (uint8_t row = 0; row < areas->rows; row++) {
        if (row != 0
            && !append_grid_area_serialization(
                   output, capacity, &used, " ", 1)) return false;
        if (!append_grid_area_serialization(
                output, capacity, &used, "\"", 1)) return false;
        for (uint8_t column = 0; column < areas->columns; column++) {
            if (column != 0
                && !append_grid_area_serialization(
                       output, capacity, &used, " ", 1)) return false;
            const char *name = ".";
            for (uint8_t i = 0; i < areas->area_count; i++) {
                const StyleGridAreaRect *area = &areas->areas[i];
                if (row >= area->row_start && row < area->row_end
                    && column >= area->column_start
                    && column < area->column_end
                    && area->name_id != 0
                    && area->name_id <= sheet->grid_areas->name_count) {
                    name = sheet->grid_areas->names[area->name_id - 1u];
                    break;
                }
            }
            if (!append_grid_area_serialization(
                    output, capacity, &used, name, strlen(name))) return false;
        }
        if (!append_grid_area_serialization(
                output, capacity, &used, "\"", 1)) return false;
    }
    return true;
}

static const StyleGridTrackTemplate *style_grid_track_template(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows)
{
    unsigned id = rows
        ? computed_style_grid_row_template_id(container)
        : computed_style_grid_column_template_id(container);
    return sheet == NULL || sheet->grid_tracks == NULL || id == 0
        || id > sheet->grid_tracks->count ? NULL
        : style_grid_track_storage_const_slot(sheet->grid_tracks, id - 1u);
}

static unsigned grid_used_repeats(const ComputedStyle *container, bool rows)
{
    unsigned repeats = computed_style_grid_repeats(container, rows);
    return repeats == 0 ? 1u : repeats;
}

/* Where the template holds a track, or the names of a line, of the list with
   its automatic repetitions written out. */
static unsigned grid_held_index(const StyleGridTrackTemplate *template,
                                const ComputedStyle *container, bool rows,
                                unsigned index, bool line)
{
    unsigned group = template->repeat_tracks;
    if (group == 0 || index < template->repeat_start) return index;
    unsigned offset = index - template->repeat_start;
    unsigned repeated = group * grid_used_repeats(container, rows);
    if (offset >= repeated)
        return template->repeat_start + 2u * group + offset - repeated;
    unsigned within = offset % group;
    return template->repeat_start + within
        + (line && within == 0 && offset != 0 ? group : 0);
}

unsigned stylesheet_grid_track_count(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows)
{
    const StyleGridTrackTemplate *template =
        style_grid_track_template(sheet, container, rows);
    if (template == NULL || template->subgrid) return 0;
    unsigned group = template->repeat_tracks;
    return group == 0 ? template->track_count : template->track_count
        - 2u * group + group * grid_used_repeats(container, rows);
}

bool stylesheet_grid_automatic_repeat(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows,
    unsigned *start, unsigned *tracks, bool *fits)
{
    const StyleGridTrackTemplate *template =
        style_grid_track_template(sheet, container, rows);
    if (template == NULL || template->subgrid || template->repeat_tracks == 0) return false;
    *start = template->repeat_start;
    *tracks = template->repeat_tracks;
    *fits = template->repeat_fits != 0;
    return true;
}

StyleGridTrack stylesheet_grid_track(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows,
    int index)
{
    StyleGridTrack track = {
        .type = GRID_TRACK_AUTO, .automatic_minimum = true
    };
    const StyleGridTrackTemplate *template =
        style_grid_track_template(sheet, container, rows);
    int count = (int) stylesheet_grid_track_count(sheet, container, rows);
    unsigned held;
    if (index >= 0 && index < count) {
        held = grid_held_index(template, container, rows, (unsigned) index,
                               false);
    } else {
        /* Implicit tracks repeat the list outward from the explicit ones. */
        unsigned id = rows ? container->grid_auto_row_template
                           : container->grid_auto_column_template;
        if (sheet == NULL || sheet->grid_tracks == NULL || id == 0
            || id > sheet->grid_tracks->count) return track;
        template = style_grid_track_storage_const_slot(sheet->grid_tracks,
                                                       id - 1u);
        int cycle = template->track_count;
        if (index >= 0) index -= count;
        held = (unsigned) ((index % cycle + cycle) % cycle);
    }
    uint8_t type = template->track_types[held];
    track.type = type & ~GRID_TRACK_TYPE_FLAGS;
    track.bounded = (type & GRID_TRACK_TYPE_BOUNDED) != 0;
    track.automatic_minimum = (template->automatic_minimums[held / 8u]
                               & (1u << (held % 8u))) != 0;
    track.value = template->track_values[held];
    track.minimum = template->track_minimums[held]
        | ((type & GRID_TRACK_TYPE_PERCENT_FLOOR)
           ? GRID_TRACK_PERCENT_MINIMUM : 0);
    return track;
}

int stylesheet_grid_track_percent(const Stylesheet *sheet, unsigned value,
                                  int basis)
{
    if (value < GRID_TRACK_PROGRAM_BASE)
        return tilefinch_mul_div_int(basis, (int) value, 10000);
    int pixels = 0;
    (void) style_length_resolve(sheet, STYLE_LENGTH_PROGRAM_TAG
        + (StyleLength) (value - GRID_TRACK_PROGRAM_BASE), basis, &pixels);
    return pixels < 0 ? 0 : pixels;
}

unsigned stylesheet_grid_track_fit_cap(const Stylesheet *sheet,
                                       unsigned value, int basis)
{
    if (value < GRID_TRACK_PROGRAM_BASE) return value;
    int cap = stylesheet_grid_track_percent(sheet, value, basis);
    return GRID_TRACK_FIT_CONTENT_FLAG
        | (unsigned) (cap > GRID_TRACK_FIT_CONTENT_MASK
                      ? GRID_TRACK_FIT_CONTENT_MASK : cap);
}

/* The names of a line of the list with its repetitions written out; a
   subgrid's list has names alone. */
static const uint8_t *grid_line_names(const Stylesheet *sheet,
                                      const ComputedStyle *container,
                                      bool rows, unsigned line)
{
    static const uint8_t none[STYLE_GRID_LINE_NAMES_PER_LINE];
    const StyleGridTrackTemplate *template =
        style_grid_track_template(sheet, container, rows);
    if (template == NULL || line > GRID_TRACK_REPEAT_LIMIT) return none;
    if (template->subgrid) {
        /* A subgrid borrows its tracks. Its repeat bits hold the inherited
           span, so auto-fill can reserve positions for trailing groups. */
        unsigned span = computed_style_grid_repeats(container, rows);
        if (span && line > span) return none;
        unsigned group = template->repeat_tracks;
        if (span && group && line >= template->repeat_start) {
            unsigned fixed = template->subgrid_lines - group;
            unsigned room = span + 1 > fixed ? span + 1 - fixed : 0;
            unsigned repeated = room - room % group;
            unsigned offset = line - template->repeat_start;
            line = template->repeat_start + (offset < repeated
                ? offset % group : group + offset - repeated);
        }
        return line < template->subgrid_lines ? template->line_names[line] : none;
    }
    return line > stylesheet_grid_track_count(sheet, container, rows)
        ? none : template->line_names[
            grid_held_index(template, container, rows, line, true)];
}

uint8_t stylesheet_grid_track_line_name(
    const Stylesheet *sheet, const ComputedStyle *container,
    bool rows, unsigned line, unsigned slot)
{
    return slot >= STYLE_GRID_LINE_NAMES_PER_LINE
        ? 0 : grid_line_names(sheet, container, rows, line)[slot];
}

int stylesheet_grid_line_reference(
    const Stylesheet *sheet, uint8_t *name)
{
    if (sheet == NULL || sheet->grid_areas == NULL || *name == 0
        || *name > sheet->grid_areas->line_name_count) return 0;
    const char *text = sheet->grid_areas->line_names[*name - 1u];
    const char *space = strchr(text, ' ');
    if (!space) return 0;
    *name = style_find_grid_line_name(sheet->grid_areas, text, (size_t) (space - text));
    return (int) strtol(space + 1, NULL, 10);
}

/* The `occurrence`th line (from the end when negative) named `name_id`.
   An area's implicit `<area>-start`/`<area>-end` line counts as one of the
   named lines (CSS Grid 7.3.2). For a numbered placement, any remainder
   counts implicit lines past the explicit grid (CSS Grid 8.3.1). */
static int style_grid_named_line(
    const Stylesheet *sheet, const ComputedStyle *container,
    bool rows, uint8_t name_id, int occurrence, bool use_implicit)
{
    if (sheet == NULL || sheet->grid_areas == NULL
        || name_id > sheet->grid_areas->line_name_count) return 0;
    int implicit = 0;
    const char *wanted = name_id ? sheet->grid_areas->line_names[name_id - 1u] : "";
    size_t wanted_length = strlen(wanted);
    const StyleGridAreaTemplate *areas =
        style_grid_area_template(sheet, container);
    for (uint8_t i = 0; areas != NULL && i < areas->area_count; i++) {
        const StyleGridAreaRect *area = &areas->areas[i];
        if (area->name_id == 0
            || area->name_id > sheet->grid_areas->name_count) continue;
        const char *area_name =
            sheet->grid_areas->names[area->name_id - 1u];
        size_t area_length = strlen(area_name);
        if (wanted_length <= area_length
            || memcmp(wanted, area_name, area_length) != 0) continue;
        const char *suffix = wanted + area_length;
        if (wanted_length == area_length + 6u && memcmp(suffix, "-start", 6) == 0) {
            implicit = (rows ? area->row_start : area->column_start) + 1;
            break;
        }
        if (wanted_length == area_length + 4u && memcmp(suffix, "-end", 4) == 0) {
            implicit = (rows ? area->row_end : area->column_end) + 1;
            break;
        }
    }
    int step = occurrence < 0 ? -1 : 1;
    if (name_id && style_grid_track_template(sheet, container, rows)) {
        int line = step < 0 ? GRID_TRACK_REPEAT_LIMIT : 0;
        for (; (unsigned) line <= GRID_TRACK_REPEAT_LIMIT; line += step) {
            bool named = line + 1 == implicit
                || memchr(grid_line_names(sheet, container, rows,
                                          (unsigned) line),
                          name_id, STYLE_GRID_LINE_NAMES_PER_LINE) != NULL;
            if (named && (occurrence -= step) == 0) return line + 1;
        }
    } else if (implicit && (occurrence -= step) == 0) {
        return implicit;
    }
    if (!use_implicit || (rows ? computed_style_grid_subgrid_rows(container)
                              : computed_style_grid_subgrid_columns(container)))
        return 0;
    unsigned tracks = stylesheet_grid_track_count(sheet, container, rows);
    unsigned area_tracks = rows ? stylesheet_grid_template_area_rows(sheet, container)
                                : stylesheet_grid_template_area_columns(sheet, container);
    if (area_tracks > tracks) tracks = area_tracks;
    return occurrence + step * ((int) tracks + 1);
}

/* CSS Grid 8.3.1: a <custom-ident> placement first looks for the implicit
   area lines `<ident>-start` (start edge) or `<ident>-end` (end edge), so
   `grid-column: title` spans [title-start]..[title-end] even without a
   named area; only then for a line named `<ident>` itself. */
static int style_grid_named_edge_line(
    const Stylesheet *sheet, const ComputedStyle *container,
    bool rows, uint8_t name_id, bool start)
{
    if (sheet == NULL || sheet->grid_areas == NULL || name_id == 0
        || name_id > sheet->grid_areas->line_name_count) return 0;
    int occurrence = stylesheet_grid_line_reference(sheet, &name_id);
    if (occurrence)
        return style_grid_named_line(sheet, container, rows, name_id, occurrence, true);
    const char *name = sheet->grid_areas->line_names[name_id - 1u];
    size_t length = strlen(name);
    const char *suffix = start ? "-start" : "-end";
    size_t suffix_length = strlen(suffix);
    if (length + suffix_length < STYLE_GRID_AREA_NAME_CAPACITY) {
        char edge[STYLE_GRID_AREA_NAME_CAPACITY];
        memcpy(edge, name, length);
        memcpy(edge + length, suffix, suffix_length);
        uint8_t edge_id = style_find_grid_line_name(
            sheet->grid_areas, edge, length + suffix_length);
        int line = edge_id == 0 ? 0 : style_grid_named_line(
            sheet, container, rows, edge_id, 1, false);
        if (line != 0) return line;
    }
    /* An area names its edge lines even when no rule spells them out. */
    const StyleGridAreaTemplate *areas = style_grid_area_template(sheet, container);
    for (uint8_t i = 0; areas != NULL && i < areas->area_count; i++) {
        const StyleGridAreaRect *area = &areas->areas[i];
        if (area->name_id == 0 || area->name_id > sheet->grid_areas->name_count
            || strcmp(sheet->grid_areas->names[area->name_id - 1u], name) != 0)
            continue;
        return 1 + (rows ? (start ? area->row_start : area->row_end)
                         : (start ? area->column_start : area->column_end));
    }
    return style_grid_named_line(sheet, container, rows, name_id, 1, false);
}

bool stylesheet_resolve_named_grid_lines(
    const Stylesheet *sheet, const ComputedStyle *container,
    ComputedStyle *item)
{
    if (item == NULL) return false;
    bool resolved = false;
#define RESOLVE_GRID_LINE_NAME(axis, field, rows_value)                     \
    do {                                                                    \
        uint8_t name = computed_style_grid_##axis##_##field##_name(item);    \
        if (name != 0) {                                                     \
            int line = style_grid_named_edge_line(                           \
                sheet, container, rows_value, name,                          \
                sizeof(#field) == sizeof("start"));                          \
            if (line != 0) {                                                 \
                computed_style_set_grid_##axis##_##field(                    \
                    item, computed_style_encode_grid_line(line));            \
                resolved = true;                                             \
                computed_style_set_grid_##axis##_##field##_name(item, 0);    \
            }                                                               \
        }                                                                   \
    } while (0)
    RESOLVE_GRID_LINE_NAME(row, start, true);
    RESOLVE_GRID_LINE_NAME(row, end, true);
    RESOLVE_GRID_LINE_NAME(column, start, false);
    RESOLVE_GRID_LINE_NAME(column, end, false);
#undef RESOLVE_GRID_LINE_NAME
    return resolved;
}

/* A fixed-point percentage (hundredths) or flex (thousandths) without
   trailing fractional zeros: 10%, 12.5%, 1.25fr. */
static void format_grid_scaled(const Stylesheet *sheet, char *token,
                               size_t size, unsigned value, bool percent)
{
    if (percent && value >= GRID_TRACK_PROGRAM_BASE) {
        computed_style_format_length(token, size, sheet,
            STYLE_LENGTH_PROGRAM_TAG
                + (StyleLength) (value - GRID_TRACK_PROGRAM_BASE), true);
        return;
    }
    unsigned scale = percent ? 100u : 1000u, digits = percent ? 2u : 3u;
    const char *suffix = percent ? "%" : "fr";
    unsigned remainder = value % scale;
    if (remainder == 0) {
        snprintf(token, size, "%u%s", value / scale, suffix);
        return;
    }
    char fractional[4];
    snprintf(fractional, sizeof(fractional), "%0*u", (int) digits, remainder);
    while (digits > 1u && fractional[digits - 1u] == '0')
        fractional[--digits] = '\0';
    snprintf(token, size, "%u.%s%s", value / scale, fractional, suffix);
}

typedef struct {
    char *output;
    size_t capacity, used;
    bool failed;
} GridTrackText;

static void grid_text_append(GridTrackText *text, const char *value)
{
    if (!append_grid_area_serialization(text->output, text->capacity,
                                        &text->used, value, strlen(value)))
        text->failed = true;
}

/* A track, or the names of a line, starts a new part of the list. */
static void grid_text_separate(GridTrackText *text)
{
    if (text->used != 0 && text->output[text->used - 1u] != ' ')
        grid_text_append(text, " ");
}

static void grid_text_track(const Stylesheet *sheet, GridTrackText *text,
                            const StyleGridTrack *track)
{
    char token[64];
    unsigned value = track->value, minimum = track->minimum;
    if (track->type == GRID_TRACK_FIXED) {
        snprintf(token, sizeof(token), "%upx", value);
    } else if (track->type == GRID_TRACK_PERCENT
               || track->type == GRID_TRACK_FLEX) {
        format_grid_scaled(sheet, token, sizeof(token), value,
                           track->type == GRID_TRACK_PERCENT);
    } else if (value == GRID_TRACK_MIN_CONTENT_VALUE) {
        snprintf(token, sizeof(token), "min-content");
    } else if (value == GRID_TRACK_MAX_CONTENT_VALUE) {
        snprintf(token, sizeof(token), "max-content");
    } else if (value >= GRID_TRACK_PROGRAM_BASE) {
        char cap[40];
        format_grid_scaled(sheet, cap, sizeof(cap), value, true);
        snprintf(token, sizeof(token), "fit-content(%s)", cap);
    } else if ((value & GRID_TRACK_FIT_CONTENT_FLAG) != 0) {
        snprintf(token, sizeof(token), "fit-content(%upx)",
                 value & GRID_TRACK_FIT_CONTENT_MASK);
    } else {
        snprintf(token, sizeof(token), "auto");
    }
    grid_text_separate(text);
    bool percent = (minimum & GRID_TRACK_PERCENT_MINIMUM) != 0;
    if (!percent && (track->type == GRID_TRACK_FIXED
            || (minimum == 0 && (track->type != GRID_TRACK_FLEX
                                 || track->automatic_minimum)))) {
        grid_text_append(text, token);
        return;
    }
    char floor[40];
    if (percent)
        format_grid_scaled(sheet, floor, sizeof(floor),
                           minimum & ~GRID_TRACK_PERCENT_MINIMUM, true);
    else snprintf(floor, sizeof(floor), "%upx", minimum);
    grid_text_append(text, "minmax(");
    grid_text_append(text, floor);
    grid_text_append(text, ", ");
    grid_text_append(text, token);
    grid_text_append(text, ")");
}

/* The bracketed names of a line. Beside an automatic repeat(), `seam` is the
   line between two repetitions, and only the names that `inside` puts on
   this side of the parenthesis are written. */
static void grid_text_names(const Stylesheet *sheet, GridTrackText *text,
                            const uint8_t *names, const uint8_t *seam,
                            bool inside, bool always)
{
    bool open = false;
    for (unsigned slot = 0; slot < STYLE_GRID_LINE_NAMES_PER_LINE; slot++) {
        uint8_t id = names[slot];
        if (id == 0 || sheet->grid_areas == NULL
            || id > sheet->grid_areas->line_name_count
            || (seam != NULL && (memchr(seam, id,
                    STYLE_GRID_LINE_NAMES_PER_LINE) != NULL) != inside))
            continue;
        if (!open) grid_text_separate(text);
        grid_text_append(text, open ? " " : "[");
        open = true;
        grid_text_append(text, sheet->grid_areas->line_names[id - 1u]);
    }
    if (open) grid_text_append(text, "]");
    else if (always) {
        grid_text_separate(text);
        grid_text_append(text, "[]");
    }
}

bool stylesheet_serialize_grid_template_tracks(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows,
    char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return false;
    output[0] = '\0';
    GridTrackText text = {.output = output, .capacity = capacity};
    const StyleGridTrackTemplate *template =
        style_grid_track_template(sheet, container, rows);
    if (template == NULL) {
        grid_text_append(&text, "none");
        return !text.failed;
    }
    if (template->subgrid) {
        grid_text_append(&text, "subgrid");
        unsigned first = template->repeat_start, group = template->repeat_tracks;
        for (unsigned i = 0; i < template->subgrid_lines; i++) {
            if (group && i == first) grid_text_append(&text, " repeat(auto-fill, ");
            grid_text_names(sheet, &text, template->line_names[i], NULL, false, true);
            if (group && i + 1 == first + group) grid_text_append(&text, ")");
        }
        return !text.failed;
    }
    /* One repetition of an automatic repeat() stands for all of them. */
    ComputedStyle once = *container;
    computed_style_set_grid_repeats(&once, rows, 1u);
    unsigned first = template->repeat_start, group = template->repeat_tracks;
    const uint8_t *seam = group == 0 ? NULL
        : template->line_names[first + group];
    unsigned count = stylesheet_grid_track_count(sheet, &once, rows);
    for (unsigned line = 0; line <= count; line++) {
        const uint8_t *names = grid_line_names(sheet, &once, rows, line);
        bool starts = group != 0 && line == first;
        bool ends = group != 0 && line == first + group;
        grid_text_names(sheet, &text, names, starts || ends ? seam : NULL,
                        ends, false);
        if (ends) grid_text_append(&text, ")");
        if (starts) {
            grid_text_separate(&text);
            grid_text_append(&text, template->repeat_fits
                             ? "repeat(auto-fit, " : "repeat(auto-fill, ");
        }
        if (starts || ends)
            grid_text_names(sheet, &text, names, seam, starts, false);
        if (line >= count) continue;
        StyleGridTrack track = stylesheet_grid_track(sheet, &once, rows,
                                                     (int) line);
        grid_text_track(sheet, &text, &track);
    }
    return !text.failed;
}

bool stylesheet_serialize_used_grid_columns(
    const Stylesheet *sheet, const ComputedStyle *container,
    const int *widths, unsigned count, unsigned origin,
    char *output, size_t capacity)
{
    if (widths == NULL || count > GRID_TRACK_REPEAT_LIMIT
        || output == NULL || capacity == 0) return false;
    output[0] = '\0';
    GridTrackText text = {.output = output, .capacity = capacity};
    bool subgrid = computed_style_grid_subgrid_columns(container);
    if (subgrid) grid_text_append(&text, "subgrid");
    unsigned start = 0, group = 0;
    bool fits = false;
    ComputedStyle used = *container;
    if (subgrid && count >= origin && count - origin <= GRID_TRACK_REPEAT_LIMIT)
        computed_style_set_grid_repeats(&used, false, count - origin);
    if (stylesheet_grid_automatic_repeat(sheet, container, false, &start,
                                         &group, &fits)) {
        unsigned once = stylesheet_grid_track_count(sheet, container, false);
        if (count > origin + once)
            computed_style_set_grid_repeats(
                &used, false, 1u + (count - origin - once) / group);
    }
    for (unsigned line = 0; line <= count; line++) {
        grid_text_names(sheet, &text, grid_line_names(sheet, &used, false,
                line >= origin ? line - origin : UINT_MAX), NULL, false,
            subgrid);
        if (line >= count || subgrid) continue;
        char token[32];
        snprintf(token, sizeof(token), "%dpx", widths[line]);
        grid_text_separate(&text);
        grid_text_append(&text, token);
    }
    return !text.failed;
}

size_t style_append_css_codepoint(char *output, size_t length,
                                   size_t capacity, unsigned codepoint)
{
    unsigned char bytes[4];
    size_t count = 0;
    if (codepoint <= 0x7f) {
        bytes[count++] = (unsigned char) codepoint;
    } else if (codepoint <= 0x7ff) {
        bytes[count++] = (unsigned char) (0xc0u | (codepoint >> 6));
        bytes[count++] = (unsigned char) (0x80u | (codepoint & 0x3fu));
    } else if (codepoint <= 0xffff) {
        bytes[count++] = (unsigned char) (0xe0u | (codepoint >> 12));
        bytes[count++] = (unsigned char) (0x80u | ((codepoint >> 6) & 0x3fu));
        bytes[count++] = (unsigned char) (0x80u | (codepoint & 0x3fu));
    } else if (codepoint <= 0x10ffff) {
        bytes[count++] = (unsigned char) (0xf0u | (codepoint >> 18));
        bytes[count++] = (unsigned char) (0x80u | ((codepoint >> 12) & 0x3fu));
        bytes[count++] = (unsigned char) (0x80u | ((codepoint >> 6) & 0x3fu));
        bytes[count++] = (unsigned char) (0x80u | (codepoint & 0x3fu));
    }
    if (count == 0 || length + count >= capacity) return length;
    memcpy(output + length, bytes, count);
    return length + count;
}

size_t style_decode_generated_text(const char *value, char *output,
                                    size_t capacity)
{
    if (capacity == 0 || value == NULL) return 0;
    output[0] = '\0';
    while (isspace((unsigned char) *value)) value++;
    char quote = *value;
    if (quote != '\'' && quote != '"') return 0;
    value++;
    size_t written = 0;
    while (*value != '\0' && *value != quote && written + 1 < capacity) {
        if (*value != '\\') {
            output[written++] = *value++;
            continue;
        }
        value++;
        if (*value == '\n' || *value == '\r' || *value == '\f') {
            if (*value == '\r' && value[1] == '\n') value++;
            value++;
            continue;
        }
        unsigned codepoint = 0;
        size_t digits = 0;
        while (digits < 6 && isxdigit((unsigned char) *value)) {
            unsigned char character = (unsigned char) *value++;
            unsigned digit = isdigit(character) ? (unsigned) (character - '0')
                             : (unsigned) (tolower(character) - 'a' + 10);
            codepoint = (codepoint << 4) | digit;
            digits++;
        }
        if (digits != 0) {
            if (isspace((unsigned char) *value)) value++;
            if (codepoint == 0 || (codepoint >= 0xd800 && codepoint <= 0xdfff)
                || codepoint > 0x10ffff) codepoint = 0xfffd;
            written = style_append_css_codepoint(output, written, capacity,
                                           codepoint);
        } else if (*value != '\0') {
            output[written++] = *value++;
        }
    }
    output[written] = '\0';
    return written;
}

size_t style_generated_text_fit(const char *text, size_t length)
{
    if (length <= STYLE_GENERATED_TEXT_LENGTH_LIMIT) return length;
    length = STYLE_GENERATED_TEXT_LENGTH_LIMIT;
    while (length != 0 && ((unsigned char) text[length] & 0xc0u) == 0x80u)
        length--;
    return length;
}

/* A kept text's header; Stylesheet.generated_texts points past it. */
typedef struct {
    size_t length;
    char text[];
} StyleGeneratedText;

static StyleGeneratedText *generated_text_header(char *text)
{
    return (StyleGeneratedText *) (void *)
        (text - offsetof(StyleGeneratedText, text));
}

void style_generated_texts_truncate(Stylesheet *sheet, size_t count)
{
    while (sheet->generated_text_count > count)
        budget_free(sheet->budget, generated_text_header(
            sheet->generated_texts[--sheet->generated_text_count]));
    budget_free(sheet->budget, sheet->generated_text_slots);
    sheet->generated_text_slots = NULL;
    sheet->generated_text_slot_count = 0;
}

/* The slot of a text, or the empty one it would take. */
static uint32_t *generated_text_slot(const Stylesheet *sheet,
                                     const void *text, size_t length)
{
    size_t mask = sheet->generated_text_slot_count - 1u;
    size_t at = style_fnv1a(STYLE_FNV1A_SEED, text, length, false) & mask;
    for (;; at = (at + 1u) & mask) {
        uint32_t *slot = &sheet->generated_text_slots[at];
        if (*slot == 0) return slot;
        char *kept = sheet->generated_texts[*slot - 1u];
        if (generated_text_header(kept)->length == length
            && memcmp(kept, text, length) == 0) return slot;
    }
}

/* Room for one more text in the table and a half-empty index over it. */
static bool generated_texts_reserve(Stylesheet *sheet)
{
    if (sheet->generated_text_count == sheet->generated_text_capacity) {
        size_t capacity = sheet->generated_text_capacity == 0
                          ? 8 : sheet->generated_text_capacity * 2;
        char **texts = budget_realloc(sheet->budget, sheet->generated_texts,
                                      capacity * sizeof(*texts));
        if (texts == NULL) return false;
        sheet->generated_texts = texts;
        sheet->generated_text_capacity = capacity;
    }
    size_t count = 16u;
    while (count / 2u <= sheet->generated_text_count) count *= 2u;
    if (sheet->generated_text_slot_count >= count) return true;
    uint32_t *slots = budget_calloc(sheet->budget, count, sizeof(*slots));
    if (slots == NULL) return false;
    budget_free(sheet->budget, sheet->generated_text_slots);
    sheet->generated_text_slots = slots;
    sheet->generated_text_slot_count = count;
    for (size_t i = 0; i < sheet->generated_text_count; i++) {
        char *text = sheet->generated_texts[i];
        *generated_text_slot(sheet, text,
            generated_text_header(text)->length) = (uint32_t) (i + 1u);
    }
    return true;
}

/* The one-based place of a text or record in the table, 0 when the page has
   no memory for it. */
static uint32_t style_intern(Stylesheet *sheet, const void *text,
                             size_t length)
{
    if (sheet == NULL || text == NULL || length == 0
        || length > STYLE_GENERATED_TEXT_LENGTH_LIMIT
        || !generated_texts_reserve(sheet)) return 0;
    uint32_t *slot = generated_text_slot(sheet, text, length);
    if (*slot != 0) return *slot;
    if (sheet->generated_text_count >= STYLE_GENERATED_TEXT_LIMIT) return 0;
    StyleGeneratedText *kept = budget_malloc(
        sheet->budget, sizeof(*kept) + length + 1u);
    if (kept == NULL) return 0;
    kept->length = length;
    memcpy(kept->text, text, length);
    kept->text[length] = '\0';
    sheet->generated_texts[sheet->generated_text_count++] = kept->text;
    sheet->generated_text_bytes += length + 1;
    return *slot = (uint32_t) sheet->generated_text_count;
}

const char *style_store_generated_text(Stylesheet *sheet, const char *text,
                                        size_t length)
{
    uint32_t place = style_intern(sheet, text, length);
    return place == 0 ? NULL : sheet->generated_texts[place - 1u];
}

typedef const char *StyleMarks[STYLE_MARK_COUNT];

static void style_marks_read(const Stylesheet *sheet, unsigned id,
                             StyleMarks marks)
{
    memset(marks, 0, sizeof(StyleMarks));
    if (sheet != NULL && id != 0 && id <= sheet->generated_text_count)
        memcpy(marks, sheet->generated_texts[id - 1u], sizeof(StyleMarks));
}

const char *style_mark(const Stylesheet *sheet, unsigned marks_id,
                       unsigned mark)
{
    if (marks_id == 0) return NULL;
    StyleMarks marks;
    style_marks_read(sheet, marks_id, marks);
    return marks[mark];
}

const char *style_list_type_name(unsigned type)
{
    static const char *const names[] = {
        NULL, "none", "disc", "circle", "square", "decimal",
        "decimal-leading-zero", "lower-alpha", "upper-alpha",
        "lower-roman", "upper-roman", "disclosure-closed",
        "disclosure-open"
    };
    return type < sizeof(names) / sizeof(names[0]) ? names[type] : NULL;
}

/* Gives `style` those of the record's marks that `which` has a bit for. False
   when memory refuses, with none of its own left. */
static bool style_merge_marks(Stylesheet *sheet, ComputedStyle *style,
                              const StyleMarks others, unsigned which)
{
    StyleMarks marks;
    style_marks_read(sheet, style->marks_id, marks);
    bool any = false;
    for (unsigned i = 0; i < STYLE_MARK_COUNT; i++) {
        if ((which & (1u << i)) != 0) marks[i] = others[i];
        any |= marks[i] != NULL;
    }
    uint32_t id = any ? style_intern(sheet, marks, sizeof(marks)) : 0;
    style->marks_id = (uint16_t) id;
    return id != 0 || !any;
}

void style_take_marks(const Stylesheet *sheet, ComputedStyle *style,
                      const ComputedStyle *from, unsigned which)
{
    if (style->marks_id == from->marks_id) return;
    StyleMarks marks;
    style_marks_read(sheet, from->marks_id, marks);
    (void) style_merge_marks((Stylesheet *) sheet, style, marks, which);
}

bool style_set_mark(Stylesheet *sheet, ComputedStyle *style, unsigned mark,
                    const char *text)
{
    StyleMarks marks = {NULL};
    marks[mark] = text;
    return style_merge_marks(sheet, style, marks, 1u << mark);
}

uint8_t computed_style_grid_placement_value(
    const ComputedStyle *style, unsigned field)
{
    if (style == NULL || field >= COMPUTED_GRID_PLACEMENT_FIELDS) return 0;
    if (computed_style_grid_area_is_named(style)) return 0;
    if (((uint32_t) style->grid_columns
         & computed_style_grid_placement_named_flag(field)) != 0) return 0;
    return style->grid_placement[field];
}

void computed_style_set_grid_placement_value(
    ComputedStyle *style, unsigned field, unsigned value)
{
    if (style == NULL || field >= COMPUTED_GRID_PLACEMENT_FIELDS) return;
    if (computed_style_grid_area_is_named(style)) {
        memset(style->grid_placement, 0, sizeof(style->grid_placement));
    }
    if ((field == COMPUTED_GRID_COLUMN_SPAN_FIELD
         || field == COMPUTED_GRID_ROW_SPAN_FIELD)
        && value > COMPUTED_GRID_SPAN_LIMIT) {
        value = COMPUTED_GRID_SPAN_LIMIT;
    }
    style->grid_placement[field] = (uint8_t) value;
    style->grid_columns = (int) (
        (uint32_t) style->grid_columns
        & ~computed_style_grid_placement_named_flag(field));
}

bool span_equal(const char *text, size_t length, const char *wanted)
{
    return strlen(wanted) == length && memcmp(text, wanted, length) == 0;
}

void style_border_picture_read(Stylesheet *sheet, const char *value,
                               unsigned section, void *output)
{
    StyleBorderPicture *picture = output;
    static const char *const fills[] = {"stretch", "repeat", "round", "space"};
    unsigned counts[3] = {0}, words = 0;
    size_t length = strlen(value), cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(value, length, &cursor, &start, &end)) {
        const char *word = value + start;
        size_t size = end - start;
        if (word[0] == '/') {
            section++;
            cursor = start + 1u;
            continue;
        }
        if (style_image_function(word, size)) {
            (void) style_parse_image_url(sheet, word, size, &picture->image);
            continue;
        }
        const char *slash = memchr(word, '/', size);
        if (slash != NULL && memchr(word, '(', size) == NULL) {
            size = (size_t) (slash - word);
            cursor = start + size;
        }
        if (span_case_equal(word, size, "fill")) {
            picture->center = 1;
            continue;
        }
        unsigned fill = 0;
        while (fill < 4u && !span_case_equal(word, size, fills[fill])) fill++;
        if (fill < 4u) {
            if (words++ == 0) picture->fill[0] = (uint8_t) fill;
            picture->fill[1] = (uint8_t) fill;
            continue;
        }
        double number = 0.0, percent = 0.0;
        unsigned unit = STYLE_BORDER_PICTURE_NUMBER;
        if (span_case_equal(word, size, "auto")) {
            unit = STYLE_BORDER_PICTURE_AUTO;
        } else if (!style_math_scalar(sheet, word, size, STYLE_MATH_TYPE_NUMBER,
                                      &number)) {
            if (!style_math_length(sheet, word, size, NULL, &number,
                                   &percent)) continue;
            unit = percent != 0.0 ? STYLE_BORDER_PICTURE_PERCENT
                                  : STYLE_BORDER_PICTURE_PIXELS;
            if (percent != 0.0) number = percent;
        }
        if (section > 2u || counts[section] > 3u || !(number >= 0.0)) continue;
        /* One to four values, which the missing sides take over. */
        static const uint8_t sides[4] = {15, 10, 4, 8};
        for (unsigned side = 0; side < 4u; side++) {
            if ((sides[counts[section]] >> side & 1u) == 0) continue;
            picture->length[section * 4u + side] =
                (float) (number < 32767.0 ? number : 32767.0);
            picture->unit[section * 4u + side] = (uint8_t) unit;
        }
        counts[section]++;
    }
}

bool style_border_image_gradient(Stylesheet *sheet, const char *value,
                                 size_t length, StyleGradient *gradient)
{
    size_t cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(value, length, &cursor, &start, &end)) {
        *gradient = (StyleGradient) {0};
        if (memchr(value + start, '(', end - start) != NULL
            && style_parse_gradient(sheet, value + start, end - start,
                                    gradient)
            && gradient->stop_count != 0) return true;
    }
    return false;
}
