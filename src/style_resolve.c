/* Per-node style resolution: UA defaults, presentational attributes,
   cascade application over matched rules, font-size resolution, and the
   public style_for_node / style_for_pseudo entry points.
   Split out of style.c. */

#include "style_budget_category.h"
#include "style_internal.h"
#include "style_cache_internal.h"
#include "style_animations.h"
#include "tilefinch_test_faults.h"
#include "tilefinch/platform.h"
#include "tilefinch/resources.h"
#include "tilefinch_compiler.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Exact checked common path for bounded style arithmetic. Authored values can
   still reach the wide fallback, but ordinary font and geometry values stay
   on Allegrex's hardware 32-bit divider. */
static int style_multiply_add_divide(int value, int multiplier, int addition,
                                     int denominator)
{
    if (denominator <= 0) return 0;
    int product = 0;
    int adjusted = 0;
#if defined(__GNUC__) || defined(__clang__)
    if (!__builtin_mul_overflow(value, multiplier, &product)
        && !__builtin_add_overflow(product, addition, &adjusted)) {
        return adjusted / denominator;
    }
#endif
    int64_t wide = (int64_t) value * multiplier + addition;
    wide /= denominator;
    if (wide > INT_MAX) return INT_MAX;
    if (wide < INT_MIN) return INT_MIN;
    return (int) wide;
}

static bool presentational_nonnegative_pixels(lxb_dom_node_t *node,
                                              const char *name,
                                              int *pixels)
{
    if (node == NULL || name == NULL || pixels == NULL) return false;
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    if (value == NULL || length == 0 || length >= 32) return false;
    char text[32];
    memcpy(text, value, length);
    text[length] = '\0';
    char *end = NULL;
    long parsed = strtol(text, &end, 10);
    while (end != NULL && isspace((unsigned char) *end)) end++;
    if (end == text || end == NULL || *end != '\0' || parsed < 0) {
        return false;
    }
    if (parsed > 256) parsed = 256;
    *pixels = (int) parsed;
    return true;
}

void style_table_spacing(const Stylesheet *sheet, lxb_dom_node_t *table,
                         const ComputedStyle *style, int *x, int *y)
{
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    *x = *y = 0;
    if (paint != NULL
        && (paint->components & STYLE_PAINT_COMPONENT_TABLE_SPACING) != 0) {
        *x = paint->table_spacing_x;
        *y = paint->table_spacing_y;
    } else if (table != NULL && style_tag_is(table, "table")) {
        /* The HTML UA sheet's border-spacing, or the attribute's. */
        if (!presentational_nonnegative_pixels(table, "cellspacing", x))
            *x = 2;
        *y = *x;
    }
}

/* The `border` attribute of a table: 1 without a number. */
static int presentational_table_border(lxb_dom_node_t *table)
{
    size_t length = 0;
    int width = 1;
    if (document_attribute(table, "border", &length) == NULL) return 0;
    return length != 0
        && !presentational_nonnegative_pixels(table, "border", &width)
        ? 1 : width;
}

static bool style_input_is_push_button(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    return type != NULL
        && ((length == 6 && strncasecmp(type, "submit", 6) == 0)
            || (length == 6 && strncasecmp(type, "button", 6) == 0)
            || (length == 5 && strncasecmp(type, "reset", 5) == 0));
}

static bool style_input_is_hidden(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    return type != NULL && length == 6 && strncasecmp(type, "hidden", 6) == 0;
}

/* A field that holds typed text sizes its content box, so padding and
   borders add to an authored width; every other control, a search field and
   any field of a quirks-mode document size their border box (HTML 15.5.1 and
   Chromium's UA sheets). */
static bool style_field_is_content_box(lxb_dom_node_t *node)
{
    static const char border_box[][9] = {
        "search", "checkbox", "radio", "button", "submit", "reset", "color",
        "range", "file"
    };
    if (node->owner_document != NULL
        && node->owner_document->compat_mode
               == LXB_DOM_DOCUMENT_CMODE_QUIRKS) return false;
    size_t length = 0;
    const char *type = document_node_is_tag(node, LXB_TAG_INPUT)
        ? document_attribute(node, "type", &length) : NULL;
    for (size_t i = 0; type != NULL
             && i < sizeof(border_box) / sizeof(border_box[0]); i++) {
        if (length == strlen(border_box[i])
            && strncasecmp(type, border_box[i], length) == 0) return false;
    }
    return true;
}

static bool style_input_has_special_appearance(lxb_dom_node_t *node)
{
    size_t length = 0;
    const char *value = document_attribute(node, "type", &length);
    return value != NULL
           && ((length == 8 && strncasecmp(value, "checkbox", 8) == 0)
               || (length == 5 && strncasecmp(value, "radio", 5) == 0)
               || (length == 5 && strncasecmp(value, "range", 5) == 0));
}

/* Where the modern-properties pass reads retained declarations: `node`
   (NULL for a node no rule or style attribute can reach), and the gate
   bits of names no rule that can select it declares
   (style_retained_gate_absent_bits; 0 when unknown). */
typedef struct {
    lxb_dom_node_t *node;
    uint64_t absent;
} StyleModernLookup;

static bool retained_modern_value(const Stylesheet *sheet,
                                  const StyleModernLookup *lookup,
                                  const char *name,
                                  char output[STYLE_RETAINED_VALUE_CAPACITY])
{
    if (lookup->node == NULL) return false;
    size_t length = strlen(name);
    if ((lookup->absent & style_retained_gate_name_bit(name, length)) != 0)
        return false;
    return style_retained_property_value(
        sheet, lookup->node, name, length, output,
        STYLE_RETAINED_VALUE_CAPACITY);
}

/* Keeps the picture that border-image and its longhands name; false when
   they name none. `value` is room for one of them. */
static __attribute__((noinline)) bool border_picture_style(
    Stylesheet *sheet, const StyleModernLookup *lookup,
    char value[STYLE_RETAINED_VALUE_CAPACITY], StylePaintStack *paint)
{
    static const struct { const char *name; uint8_t section; } parts[] = {
        {"border-image", 0}, {"border-image-source", 3},
        {"border-image-slice", 0}, {"border-image-width", 1},
        {"border-image-outset", 2}, {"border-image-repeat", 3}
    };
    StyleBorderPicture picture;
    memset(&picture, 0, sizeof(picture));
    for (unsigned side = 0; side < 4u; side++) {
        picture.length[side] = 100.0f;
        picture.unit[side] = STYLE_BORDER_PICTURE_PERCENT;
        picture.length[side + 4u] = 1.0f;
    }
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        if (!retained_modern_value(sheet, lookup, parts[i].name, value))
            continue;
        if (i == 1u) picture.image = NULL;
        style_border_picture_read(sheet, value, parts[i].section, &picture);
    }
    if (picture.image == NULL) return false;
    paint->border_picture = style_paint_run(sheet, &picture, sizeof(picture));
    return paint->border_picture != NULL;
}

static bool modern_keyword(const char *value, const char *keyword)
{
    return value != NULL && strcasecmp(value, keyword) == 0;
}

void style_transform_mirror(ComputedStyle *style, bool x, bool y)
{
    if (x == y) {
        if (x) style->individual_rotate_quadrants ^= 2u;
        return;
    }
    /* A mirror after a turn is the opposite turn after the mirror; an
       upside-down mirror is a sideways one turned halfway. */
    style->individual_rotate_quadrants = (uint8_t) (
        (4u - style->individual_rotate_quadrants + (y ? 2u : 0u)) & 3u);
    style->transform_mirrored ^= 1u;
}

bool style_scale_value(const char *value, double scale[2])
{
    scale[0] = scale[1] = 1.0;
    if (modern_keyword(value, "none")) return true;
    unsigned count = 0;
    while (*value != '\0') {
        char *end = NULL;
        double factor = strtod(value, &end);
        if (end == value || !isfinite(factor) || count == 3) return false;
        if (*end == '%') { factor /= 100.0; end++; }
        while (isspace((unsigned char) *end)) end++;
        value = end;
        /* The third axis does not show. */
        if (count < 2) scale[count] = factor;
        if (count++ == 0) scale[1] = factor;
    }
    return count != 0;
}

static bool modern_translation_component(const Stylesheet *sheet,
    const char **cursor, int *value, bool *percent)
{
    const char *start = *cursor;
    while (isspace((unsigned char) *start)) start++;
    const char *end = start;
    unsigned depth = 0;
    while (*end != '\0' && (depth != 0 || !isspace((unsigned char) *end))) {
        if ((size_t) (end - start) >= STYLE_RETAINED_VALUE_CAPACITY) return false;
        if (*end == '(') {
            if (++depth > 16u) return false;
        } else if (*end == ')') {
            if (depth == 0) return false;
            depth--;
        }
        end++;
    }
    StyleLength length = 0;
    if (depth != 0 || end == start
        || !parse_dimension_length((Stylesheet *) sheet, start,
                                   (size_t) (end - start), &length, percent))
        return false;
    *value = length;
    *cursor = end;
    return true;
}

bool style_rotate_value_degrees(const char *value, double *angle)
{
    while (isspace((unsigned char) *value)) value++;
    if ((value[0] == 'z' || value[0] == 'Z')
        && isspace((unsigned char) value[1])) {
        value += 2;
    }
    return style_parse_angle_degrees(value, strlen(value), true, angle);
}

bool style_rotate_value_quadrants(const char *value, uint8_t *quadrants)
{
    if (modern_keyword(value, "none")) {
        *quadrants = 0;
        return true;
    }
    double angle = 0.0;
    if (!style_rotate_value_degrees(value, &angle)) return false;
    double quarter = angle / 90.0;
    /* Quarter turns are exact in the compact axis-aligned display list. */
    if (fabs(remainder(quarter, 1.0)) > 0.000001) return false;
    double turn = remainder(round(quarter), 4.0);
    *quadrants = (uint8_t) (turn < 0.0 ? turn + 4.0 : turn);
    return true;
}

static unsigned modern_logical_corner(const ComputedStyle *style,
                                      bool block_start, bool inline_start)
{
    unsigned mode = computed_style_writing_mode(style);
    bool rtl = computed_style_direction_rtl(style);
    unsigned block_edge = mode == STYLE_WRITING_HORIZONTAL_TB
        ? (block_start ? 0u : 2u)
        : (mode == STYLE_WRITING_VERTICAL_RL
           ? (block_start ? 1u : 3u)
           : (block_start ? 3u : 1u));
    unsigned inline_edge = mode == STYLE_WRITING_HORIZONTAL_TB
        ? ((inline_start ^ rtl) ? 3u : 1u)
        : ((inline_start ^ rtl) ? 0u : 2u);
    /* Physical corners are TL, TR, BR, BL. */
    if ((block_edge == 0u && inline_edge == 3u)
        || (block_edge == 3u && inline_edge == 0u)) return 0u;
    if ((block_edge == 0u && inline_edge == 1u)
        || (block_edge == 1u && inline_edge == 0u)) return 1u;
    if ((block_edge == 2u && inline_edge == 1u)
        || (block_edge == 1u && inline_edge == 2u)) return 2u;
    return 3u;
}

/* The scheme an element with this color-scheme uses: dark where it takes no
   other, or where the reader asked for it. */
static bool style_scheme_is_dark(const char *value,
                                 const ComputedStyle *parent)
{
    if (modern_keyword(value, "inherit") || modern_keyword(value, "unset"))
        return parent != NULL && parent->color_scheme_dark;
    return style_find_ignoring_case(value, "dark") != NULL
        && (style_find_ignoring_case(value, "light") == NULL
            || stylesheet_prefers_dark_color_scheme());
}

/* `lookup` says where retained declarations are read; the inherited and
   initial parts run whatever it finds. */
static void style_apply_modern_properties(const Stylesheet *sheet,
                                          lxb_dom_node_t *node,
                                          const StyleModernLookup *lookup,
                                          const ComputedStyle *parent,
                                          ComputedStyle *style,
                                          bool root_element)
{
    if (sheet == NULL || node == NULL || style == NULL
        || sheet->modern_property_mask == 0) return;
    uint32_t mask = sheet->modern_property_mask;
    char value[STYLE_RETAINED_VALUE_CAPACITY];
    bool paint_dirty = false;
    StylePaintStack paint;
    bool paint_loaded = false;

    if ((mask & STYLE_MODERN_TYPOGRAPHY) != 0) {
        uint8_t typography = sheet->modern_typography_mask;
        if ((typography & STYLE_MODERN_TYPOGRAPHY_NUMERIC) != 0
            && retained_modern_value(sheet, lookup, "font-variant-numeric", value)
            && !modern_keyword(value, "inherit") && !modern_keyword(value, "unset")) {
            style->word_break_mode &= (uint8_t) ~(STYLE_TABULAR_NUMS | STYLE_PROPORTIONAL_NUMS);
            if (modern_keyword(value, "tabular-nums"))
                style->word_break_mode |= STYLE_TABULAR_NUMS;
            else if (modern_keyword(value, "proportional-nums"))
                style->word_break_mode |= STYLE_PROPORTIONAL_NUMS;
        }
        if ((typography & STYLE_MODERN_TYPOGRAPHY_HYPHENS) != 0
            && retained_modern_value(sheet, lookup, "hyphens", value)) {
            if (modern_keyword(value, "none")) {
                style->word_break_mode |= STYLE_HYPHENS_NONE;
            } else if (modern_keyword(value, "manual")
                       || modern_keyword(value, "auto")
                       || modern_keyword(value, "initial")) {
                style->word_break_mode &= (uint8_t) ~STYLE_HYPHENS_NONE;
            }
        }
        if ((typography & STYLE_MODERN_TYPOGRAPHY_KERNING) != 0
            && retained_modern_value(sheet, lookup, "font-kerning", value)) {
            if (modern_keyword(value, "none")
                || modern_keyword(value, "optimizeSpeed")) {
                style->word_break_mode |= STYLE_FONT_KERNING_NONE;
            } else if (modern_keyword(value, "normal")
                       || modern_keyword(value, "auto")
                       || modern_keyword(value, "initial")) {
                style->word_break_mode &= (uint8_t) ~STYLE_FONT_KERNING_NONE;
            }
        }
        if ((typography & STYLE_MODERN_TYPOGRAPHY_TEXT_RENDERING) != 0
            && retained_modern_value(sheet, lookup, "text-rendering", value)) {
            if (modern_keyword(value, "optimizeSpeed")) {
                style->word_break_mode |= STYLE_FONT_KERNING_NONE;
            } else if (modern_keyword(value, "optimizeLegibility")
                       || modern_keyword(value, "geometricPrecision")) {
                style->word_break_mode &= (uint8_t) ~STYLE_FONT_KERNING_NONE;
            }
        }
        style->tab_stop = parent == NULL ? 0u : parent->tab_stop;
        if ((typography & STYLE_MODERN_TYPOGRAPHY_TAB_SIZE) != 0
            && retained_modern_value(sheet, lookup, "tab-size", value)) {
            char *end = NULL;
            double parsed = strtod(value, &end);
            const char *cursor = value;
            int length = 0;
            bool percent = false;
            if (end != value && *end == '\0') {
                style->tab_stop = (uint16_t) (
                    (parsed < STYLE_TAB_STOP_MAXIMUM
                         ? (unsigned) (fmax(0.0, parsed) + 0.5)
                         : STYLE_TAB_STOP_MAXIMUM) + 1u);
            } else if (modern_keyword(value, "initial")) {
                style->tab_stop = 0;
            } else if (modern_translation_component(sheet, &cursor, &length,
                                                    &percent)
                       && !percent
                       && style_length_resolve(sheet, length, 0, &length)
                       && length >= 0) {
                style->tab_stop = (uint16_t) (STYLE_TAB_STOP_LENGTH
                    | (length < (int) STYLE_TAB_STOP_MAXIMUM
                           ? (unsigned) length : STYLE_TAB_STOP_MAXIMUM));
            }
        }
    }

    if ((mask & STYLE_MODERN_MIX_BLEND) != 0) {
        unsigned mode = 0;
        if (retained_modern_value(sheet, lookup, "mix-blend-mode", value)) {
            (void) style_mix_blend_mode(value, strlen(value), &mode);
            if (mode != 0) {
                if (!paint_loaded) {
                    paint = style_paint_stack_copy(sheet, style);
                    paint_loaded = true;
                }
                paint.reserved = (uint8_t) (
                    (paint.reserved & ~STYLE_PAINT_MIX_BLEND_MASK) | mode);
                paint_dirty = true;
            }
        }
    }
    if ((mask & STYLE_MODERN_BACKDROP_FILTER) != 0) {
        /* -webkit-backdrop-filter is retained under this name. */
        bool found = retained_modern_value(
            sheet, lookup, "backdrop-filter", value);
        if (found) {
            unsigned radius = 0;
            const char *blur = strstr(value, "blur(");
            if (blur != NULL) {
                char *end = NULL;
                double parsed = strtod(blur + 5, &end);
                if (end != blur + 5 && isfinite(parsed) && parsed > 0.0) {
                    radius = parsed >= 3.0 ? 3u
                        : (parsed >= 2.0 ? 2u : 1u);
                }
            }
            /* A darker backdrop is a black fill, whatever the position; other
               color changes are not drawn. */
            unsigned light = STYLE_FILTER_OP_ONE;
            uint16_t ops[STYLE_FILTER_OP_LIMIT] = {0};
            if (style_parse_filter_ops(value, ops)) {
                for (unsigned i = 0; i < STYLE_FILTER_OP_LIMIT; i++) {
                    unsigned amount = style_filter_op_amount(ops[i]);
                    if (style_filter_op_kind(ops[i]) == STYLE_FILTER_BRIGHTNESS
                        && amount < STYLE_FILTER_OP_ONE)
                        light = light * amount / STYLE_FILTER_OP_ONE;
                }
            }
            uint8_t dim = (uint8_t) (255u - light * 255u / STYLE_FILTER_OP_ONE);
            if (radius != 0u || dim != 0) {
                if (!paint_loaded) {
                    paint = style_paint_stack_copy(sheet, style);
                    paint_loaded = true;
                }
                paint.backdrop_dim = dim;
                paint.reserved = (uint8_t) (
                    (paint.reserved & ~STYLE_PAINT_BACKDROP_BLUR_MASK)
                    | (radius << STYLE_PAINT_BACKDROP_BLUR_SHIFT));
                style->has_filter = true;
                paint_dirty = true;
            }
        }
    }

    if ((mask & STYLE_MODERN_USER_SELECT) != 0) {
        /* `user-select` is not inherited. Its `auto` used value may be
           constrained by an ancestor, but getComputedStyle still reports
           the computed `auto`; keep that distinction for the interaction
           policy rather than baking it into every descendant. */
        StyleUserSelect mode = STYLE_USER_SELECT_AUTO;
        if (retained_modern_value(sheet, lookup, "user-select", value)) {
            if (modern_keyword(value, "auto")) mode = STYLE_USER_SELECT_AUTO;
            else if (modern_keyword(value, "text")) mode = STYLE_USER_SELECT_TEXT;
            else if (modern_keyword(value, "none")) mode = STYLE_USER_SELECT_NONE;
            else if (modern_keyword(value, "all")) mode = STYLE_USER_SELECT_ALL;
            else if (modern_keyword(value, "initial")) mode = STYLE_USER_SELECT_AUTO;
            else if (modern_keyword(value, "inherit") && parent != NULL) {
                mode = computed_style_user_select(parent);
            }
        }
        style->overflow_wrap = (uint8_t) (
            (style->overflow_wrap & ~STYLE_USER_SELECT_MASK)
            | ((mode << STYLE_USER_SELECT_SHIFT) & STYLE_USER_SELECT_MASK));
    }
    if ((mask & STYLE_MODERN_TEXT_WRAP) != 0) {
        StyleTextWrap mode = parent == NULL ? STYLE_TEXT_WRAP_NORMAL
            : computed_style_text_wrap(parent);
        bool found = retained_modern_value(
            sheet, lookup, "text-wrap-style", value);
        if (!found) found = retained_modern_value(
            sheet, lookup, "text-wrap", value);
        if (found) {
            if (strstr(value, "balance") != NULL)
                mode = STYLE_TEXT_WRAP_BALANCE;
            else if (strstr(value, "pretty") != NULL)
                mode = STYLE_TEXT_WRAP_PRETTY;
            else if (!modern_keyword(value, "inherit")
                     && !modern_keyword(value, "unset"))
                mode = STYLE_TEXT_WRAP_NORMAL;
        }
        style->overflow_wrap = (uint8_t) (
            (style->overflow_wrap & ~STYLE_TEXT_WRAP_MASK)
            | ((mode << STYLE_TEXT_WRAP_SHIFT) & STYLE_TEXT_WRAP_MASK));
    }
    if ((mask & STYLE_MODERN_TOUCH_ACTION) != 0
        && retained_modern_value(sheet, lookup, "touch-action", value)) {
        unsigned kinds = style_word_set(
            value, strlen(value), "none|pan-x|pan-left|pan-right|pan-y|pan-up"
                                  "|pan-down|pinch-zoom");
        bool pan_x = (kinds & 0x0eu) != 0, pan_y = (kinds & 0x70u) != 0;
        style->touch_action = (kinds & 1u) != 0 ? STYLE_TOUCH_ACTION_NONE
            : pan_x == pan_y ? STYLE_TOUCH_ACTION_AUTO
            : pan_x ? STYLE_TOUCH_ACTION_PAN_X : STYLE_TOUCH_ACTION_PAN_Y;
    }
    if ((mask & STYLE_MODERN_RESIZE) != 0
        && retained_modern_value(sheet, lookup, "resize", value)) {
        style->resize_mode = modern_keyword(value, "both")
            ? STYLE_RESIZE_BOTH
            : ((modern_keyword(value, "horizontal")
                || modern_keyword(value, "inline"))
               ? STYLE_RESIZE_HORIZONTAL
               : ((modern_keyword(value, "vertical")
                   || modern_keyword(value, "block"))
                  ? STYLE_RESIZE_VERTICAL : STYLE_RESIZE_NONE));
    }
    if ((mask & STYLE_MODERN_FIELD_SIZING) != 0
        && retained_modern_value(sheet, lookup, "field-sizing", value)) {
        style->field_sizing_content = modern_keyword(value, "content")
            || (modern_keyword(value, "inherit") && parent != NULL
                && parent->field_sizing_content);
    }
    if ((mask & STYLE_MODERN_BOX_BREAK) != 0
        && retained_modern_value(sheet, lookup, "box-decoration-break",
                                 value)) {
        style->box_decoration_clone = modern_keyword(value, "clone")
            || (modern_keyword(value, "inherit") && parent != NULL
                && parent->box_decoration_clone);
    }
    if ((mask & STYLE_MODERN_ISOLATION) != 0
        && retained_modern_value(sheet, lookup, "isolation", value)) {
        if (modern_keyword(value, "isolate")) {
            style->overflow_wrap |= STYLE_ISOLATION_ISOLATE;
        } else if (modern_keyword(value, "auto")
                   || modern_keyword(value, "initial")) {
            style->overflow_wrap &= (uint8_t) ~STYLE_ISOLATION_ISOLATE;
        }
    }
    /* `translate` moves the turned box, so only a `transform` that moves it
       too is in the way of `rotate`. */
    bool transform_moves = style->transform_x != 0 || style->transform_y != 0;
    if ((mask & STYLE_MODERN_TRANSLATE) != 0
        && retained_modern_value(sheet, lookup, "translate", value)
        && !modern_keyword(value, "none")) {
        const char *cursor = value;
        int x = 0, y = 0;
        bool xp = false, yp = false;
        if (modern_translation_component(sheet, &cursor, &x, &xp)) {
            while (isspace((unsigned char) *cursor)) cursor++;
            if (*cursor != '\0'
                && !modern_translation_component(sheet, &cursor, &y, &yp)) {
                x = y = 0;
            }
            while (isspace((unsigned char) *cursor)) cursor++;
            /* The third moves it towards the reader, which nothing shows. */
            int z = 0;
            bool zp = false;
            if (*cursor != '\0')
                (void) modern_translation_component(sheet, &cursor, &z, &zp);
            if (*cursor == '\0') {
                bool compatible_x = style->transform_x <= STYLE_LENGTH_DIRECT_LIMIT
                    && (x <= STYLE_LENGTH_DIRECT_LIMIT || style->transform_x == 0)
                    && (style->transform_x == 0 || style->transform_x_percent == xp);
                bool compatible_y = style->transform_y <= STYLE_LENGTH_DIRECT_LIMIT
                    && (y <= STYLE_LENGTH_DIRECT_LIMIT || style->transform_y == 0)
                    && (style->transform_y == 0 || style->transform_y_percent == yp);
                /* The compact transform record holds one unit kind per
                   axis. Preserve an earlier transform instead of adding a
                   percentage to pixels when an uncommon mixed-unit
                   composition cannot be represented exactly. */
                if (compatible_x && compatible_y) {
                    style->transform_x += x;
                    style->transform_y += y;
                    style->transform_x_percent |= xp;
                    style->transform_y_percent |= yp;
                    style->has_transform = true;
                }
            }
        }
    }
    if ((mask & STYLE_MODERN_SCALE) != 0
        && retained_modern_value(sheet, lookup, "scale", value)) {
        double scale[2];
        if (style_scale_value(value, scale)) {
            double used = style->transform_scale_q14 * fabs(scale[0]);
            if (scale[0] == 0.0 || scale[1] == 0.0) {
                style->transform_scale_q14 = 0;
            } else if (fabs(scale[0]) == fabs(scale[1])
                       && style_transform_turn(sheet, style) == NULL
                       && used <= (double) STYLE_TRANSFORM_SCALE_Q14_MAX) {
                style_transform_mirror(style, scale[0] < 0.0, scale[1] < 0.0);
                style->transform_scale_q14 = (uint16_t) (used + 0.5);
            } else {
                const double by[4] = {scale[0], 0.0, 0.0, scale[1]};
                if (!paint_loaded) paint = style_paint_stack_copy(sheet, style);
                paint_loaded = paint_dirty = true;
                style_paint_turn_by(&paint, by);
            }
            style->has_transform |= !modern_keyword(value, "none");
        }
    }
    /* A half turn shows the back, unless an ancestor of the same scene turns
       it to the front again. */
    if ((mask & (STYLE_MODERN_BACKFACE_VISIBILITY
                 | STYLE_MODERN_TRANSFORM_STYLE)) != 0) {
        bool back = style->transform_turned_over
            != (parent != NULL && parent->transform_turned_over);
        if (back && retained_modern_value(sheet, lookup,
                                          "backface-visibility", value)
            && modern_keyword(value, "hidden")) style->transform_hides = true;
        style->transform_turned_over = back
            && retained_modern_value(sheet, lookup, "transform-style", value)
            && modern_keyword(value, "preserve-3d");
    }
    if ((mask & STYLE_MODERN_COLOR_SCHEME) != 0
        && retained_modern_value(sheet, lookup, "color-scheme", value))
        style->color_scheme_dark = style_scheme_is_dark(value, parent);
    if (root_element && style->color_scheme_dark) {
        if (!style->has_background) {
            style->background = UINT32_C(0x121212);
            style->background_alpha = 255u;
            style->has_background = true;
        }
        if (style->color == 0u && style->color_alpha != 0u) {
            style->color = UINT32_C(0xe8e8e8);
        }
    }
    if ((mask & STYLE_MODERN_BORDER_IMAGE) != 0) {
        struct StyleLongValue *long_mark = sheet->long_values;
        bool found = retained_modern_value(
            sheet, lookup, "border-image-source", value);
        if (!found) found = retained_modern_value(
            sheet, lookup, "border-image", value);
        if (found) {
            StyleGradient gradient = {0};
            if (style_border_image_gradient(
                    (Stylesheet *) sheet, value, strlen(value), &gradient)) {
                /* Straight sides of a block take their part of the ramp
                   (layout_border_image); any other border is solid, in the
                   ramp's first color. */
                uint32_t argb = gradient.stops[0].argb;
                style->border_color = argb & UINT32_C(0x00ffffff);
                style->border_alpha = (uint8_t) (argb >> 24);
                style->border_color_set = 0;
                if (!paint_loaded) {
                    paint = style_paint_stack_copy(sheet, style);
                    paint_loaded = true;
                }
                paint.border_image = gradient;
                paint_dirty = true;
            }
            if (!paint_loaded) {
                StylePaintStack probe = style_paint_stack_copy(sheet, style);
                if (border_picture_style((Stylesheet *) sheet, lookup,
                                         value, &probe)) {
                    paint = probe;
                    paint_loaded = paint_dirty = true;
                }
            } else {
                paint_dirty |= border_picture_style((Stylesheet *) sheet,
                                                    lookup, value, &paint);
            }
        }
        style_long_values_end((Stylesheet *) sheet, long_mark);
    }
    if ((mask & STYLE_MODERN_ROTATE) != 0
        && retained_modern_value(sheet, lookup, "rotate", value)) {
        uint8_t quadrants = 0;
        double angle = 0.0;
        bool turned = paint_loaded
            ? (paint.components & STYLE_PAINT_COMPONENT_TURN) != 0
            : style_transform_turn(sheet, style) != NULL;
        if (!turned && style_rotate_value_quadrants(value, &quadrants)) {
            style->individual_rotate_quadrants = (uint8_t) (
                (style->individual_rotate_quadrants + quadrants) & 3u);
            style->has_transform |= quadrants != 0;
        } else if (style_rotate_value_degrees(value, &angle)
                   && !transform_moves) {
            /* Other angles turn whatever `transform` leaves in place. */
            double cosine = cos(angle * 0.017453292519943295);
            double sine = sin(angle * 0.017453292519943295);
            const double by[4] = {cosine, sine, -sine, cosine};
            if (!paint_loaded) paint = style_paint_stack_copy(sheet, style);
            paint_loaded = paint_dirty = true;
            style_paint_turn_by(&paint, by);
            style->has_transform = true;
        }
    }
    if ((mask & STYLE_MODERN_LOGICAL_RADIUS) != 0) {
        static const char *const names[4] = {
            "border-start-start-radius", "border-start-end-radius",
            "border-end-start-radius", "border-end-end-radius"
        };
        for (unsigned logical = 0; logical < 4; logical++) {
            if (!retained_modern_value(sheet, lookup, names[logical], value)) {
                continue;
            }
            int code = 0;
            if (style_radius_tokens(sheet, value, strlen(value),
                    modern_logical_corner(style, logical < 2u,
                                          (logical & 1u) == 0), &code))
                style->border_radius = style_border_radius_merge(
                    style->border_radius, code);
        }
    }
    if ((mask & STYLE_MODERN_TEXT_SIZE_ADJUST) != 0) {
        /* resolve_font_size has already consumed the ordinary unit enum.
           Reuse the byte afterward as a 1-based text-size-adjust percentage
           so 0% remains distinguishable from the inactive `auto` state. */
        unsigned percent = parent != NULL && parent->font_size_unit != 0u
            ? (unsigned) parent->font_size_unit - 1u : 100u;
        bool active = parent != NULL && parent->font_size_unit != 0u;
        if (retained_modern_value(sheet, lookup, "text-size-adjust", value)) {
            if (modern_keyword(value, "auto")
                || modern_keyword(value, "none")
                || modern_keyword(value, "initial")) {
                active = false;
                percent = 100u;
            } else {
                char *end = NULL;
                double parsed = strtod(value, &end);
                if (end != value && *end == '%' && end[1] == '\0'
                    && isfinite(parsed) && parsed >= 0.0) {
                    if (parsed > 250.0) parsed = 250.0;
                    percent = (unsigned) (parsed + 0.5);
                    active = true;
                }
            }
        }
        int current = computed_style_font_size_fixed(style);
        int inherited = parent == NULL ? STYLE_DEFAULT_FONT_PX * 64
            : computed_style_font_size_fixed(parent);
        if (active && (root_element || current != inherited)) {
            /* current is already clamped to 128px in 26.6 fixed point and
               percent is capped at 250 above. */
            int adjusted = current * (int) percent / 100;
            adjusted = style_used_font_size_fixed(adjusted);
            style->font_size = style_font_size_from_fixed(
                adjusted, &style->font_size_fraction);
            style->font_scale = adjusted >= 20 * 64 ? 3
                : (adjusted >= 13 * 64 ? 2 : 1);
        }
        style->font_size_unit = active
            ? (uint8_t) (1u + (percent > 250u ? 250u : percent)) : 0u;
    }
    if ((mask & STYLE_MODERN_ANCHOR) != 0) {
        if (retained_modern_value(sheet, lookup, "anchor-name", value)
            && value[0] != '\0' && !modern_keyword(value, "none")) {
            style->has_anchor_name = 1u;
        }
        if (style->out_of_flow || style->fixed_position) {
            if ((retained_modern_value(sheet, lookup, "position-anchor", value)
                 && value[0] != '\0' && !modern_keyword(value, "auto"))
                || (retained_modern_value(sheet, lookup, "position-area", value)
                    && value[0] != '\0' && !modern_keyword(value, "none"))
                || (retained_modern_value(sheet, lookup, "position-visibility",
                                          value)
                    && value[0] != '\0' && !modern_keyword(value, "always"))) {
                style->has_anchor_positioned = 1u;
            }
        }
    }
    if (paint_dirty) {
        (void) style_apply_paint_stack(
            (Stylesheet *) sheet, style, &paint, NULL);
    }
}

/* Bounded first-strong resolution for the HTML `dir=auto` presentation
   hint. Digits and punctuation are neutral for this decision. */
static int presentational_auto_direction(lxb_dom_node_t *root)
{
    lxb_dom_node_t *node = root == NULL ? NULL : root->first_child;
    for (size_t visited = 0; node != NULL && visited < 512; visited++) {
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            size_t length = 0;
            const char *text = document_text_data(node, &length);
            for (size_t at = 0; text != NULL && at < length;) {
                unsigned codepoint = 0;
                size_t used = font_utf8_next(
                    text + at, length - at, &codepoint);
                if (used == 0) break;
                if ((codepoint >= 0x0590u && codepoint <= 0x08ffu)
                    || (codepoint >= 0xfb1du && codepoint <= 0xfdffu)
                    || (codepoint >= 0xfe70u && codepoint <= 0xfeffu)) {
                    return 1;
                }
                if ((codepoint >= 'A' && codepoint <= 'Z')
                    || (codepoint >= 'a' && codepoint <= 'z')
                    || (codepoint >= 0x00c0u && codepoint <= 0x02afu)
                    || (codepoint >= 0x0370u && codepoint <= 0x058fu)
                    || (codepoint >= 0x0900u && codepoint <= 0x1fffu)
                    || (codepoint >= 0x2e80u && codepoint <= 0xd7a3u)) {
                    return -1;
                }
                at += used;
            }
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != root && node->next == NULL) {
            node = node->parent;
        }
        node = node == NULL || node == root ? NULL : node->next;
    }
    return 0;
}

/* HTML's rules for parsing dimension values: optional leading whitespace,
   decimal digits with an optional fraction, then "%" for a percentage;
   anything else after the number is ignored. Returns 0 when there is no
   number. Clamped like the CSS length parser. */
static int presentational_dimension(const char *text, size_t length,
                                    bool *percent)
{
    size_t at = 0;
    *percent = false;
    while (at < length && (text[at] == ' ' || text[at] == '\t'
                           || text[at] == '\n' || text[at] == '\f'
                           || text[at] == '\r')) at++;
    double number = 0.0;
    size_t digits = 0;
    while (at < length && text[at] >= '0' && text[at] <= '9') {
        if (number < 32767.0) number = number * 10.0 + (text[at] - '0');
        at++;
        digits++;
    }
    if (digits == 0) return -1;
    if (at < length && text[at] == '.') {
        double scale = 0.1;
        for (at++; at < length && text[at] >= '0' && text[at] <= '9'; at++) {
            number += (text[at] - '0') * scale;
            scale *= 0.1;
        }
    }
    if (at < length && text[at] == '%') *percent = true;
    if (number > 32767.0) number = 32767.0;
    return (int) (number + 0.5);
}

/* A width or height attribute into *size. False, leaving the size to the
   content, for text that is no length, and for a zero unless `zero`. */
static TILEFINCH_OUT_OF_LINE bool presentational_size(
    const Stylesheet *sheet, const char *text, size_t length, bool svg,
    bool zero, int *size, bool *percent)
{
    *size = svg ? style_parse_length(sheet, text, length, -1, percent)
                : presentational_dimension(text, length, percent);
    if (*size > 0 || (zero && *size == 0)) return true;
    *size = 0;
    *percent = false;
    return false;
}

/* <font>: a size of 1 to 7, or steps from 3, and a family list. */
static TILEFINCH_OUT_OF_LINE void presentational_font(
    const Stylesheet *sheet, lxb_dom_node_t *node, ComputedStyle *style)
{
    static const uint8_t sizes[7] = {10, 13, 16, 18, 24, 32, 48};
    size_t length = 0;
    const char *value = document_attribute(node, "size", &length);
    size_t at = 0;
    while (at < length && isspace((unsigned char) value[at])) at++;
    char sign = at < length && (value[at] == '+' || value[at] == '-')
        ? value[at++] : '\0';
    bool percent = false;
    if (at < length && isdigit((unsigned char) value[at])) {
        int step = presentational_dimension(value + at, length - at, &percent);
        step = sign == '+' ? 3 + step : sign == '-' ? 3 - step : step;
        step = step < 1 ? 1 : step > 7 ? 7 : step;
        style->font_size = sizes[step - 1];
        style->font_size_fraction = 0;
        style->font_size_absolute = step != 3;
        style->font_scale = step >= 5 ? 3 : step >= 2 ? 2 : 1;
    }
    value = document_attribute(node, "face", &length);
    FontFamily family = FONT_SANS;
    if (value != NULL && length != 0
        && style_font_family_component(sheet, value, length, &family)) {
        style->font_family = family;
        style->font_monospace = style_font_family_is_monospace(value, length);
    }
}

/* The attributes of a table that draw lines: `rules` between the cells,
   `frame` around them. The result has a bit for each side of the box, the
   table or a cell, that has one. */
static TILEFINCH_OUT_OF_LINE unsigned presentational_table_lines(
    lxb_dom_node_t *table, bool cell)
{
    static const struct { const char name[7]; uint8_t sides; } lines[] = {
        {"all", 31u}, {"rows", 16u | 5u}, {"cols", 16u | 10u},
        {"border", 15u}, {"box", 15u}, {"above", 1u}, {"below", 4u},
        {"lhs", 8u}, {"rhs", 2u}, {"hsides", 5u}, {"vsides", 10u}
    };
    size_t length = 0;
    const char *value = document_attribute(table, cell ? "rules" : "frame",
                                           &length);
    for (size_t i = 0; value != NULL
                       && i < sizeof(lines) / sizeof(lines[0]); i++)
        if (cell == (lines[i].sides > 15u)
            && span_case_equal(value, length, lines[i].name))
            return lines[i].sides & 15u;
    return 0;
}

/* Attributes of single elements that set a border, a margin or wrapping. */
static TILEFINCH_OUT_OF_LINE void presentational_box(
    const Stylesheet *sheet, lxb_dom_node_t *node, lxb_tag_id_t tag,
    ComputedStyle *style)
{
    size_t length = 0;
    int pixels = 0;
    lxb_dom_node_t *table = node;
    while (table != NULL && !document_node_is_tag(table, LXB_TAG_TABLE))
        table = table->parent;
    if (tag == LXB_TAG_CAPTION) {
        const char *align = document_attribute(node, "align", &length);
        if (align != NULL && span_case_equal(align, length, "bottom"))
            style->caption_side = 2u;
    } else if (tag == LXB_TAG_IMG || tag == LXB_TAG_OBJECT) {
        if (presentational_nonnegative_pixels(node, "border", &pixels)) {
            style->border = (StyleEdges) {pixels, pixels, pixels, pixels};
            style->border_color = UINT32_MAX;
            style_set_border_lines((Stylesheet *) sheet, style, 15u,
                                   STYLE_BORDER_SOLID);
        }
        if (presentational_nonnegative_pixels(node, "hspace", &pixels))
            style->margin.left = style->margin.right = pixels;
        if (presentational_nonnegative_pixels(node, "vspace", &pixels))
            style->margin.top = style->margin.bottom = pixels;
    } else if (table != NULL) {
        bool cell = tag != LXB_TAG_TABLE;
        if (cell && lxb_dom_element_has_attribute(
                lxb_dom_interface_element(node),
                (const lxb_char_t *) "nowrap", 6))
            style->white_space_mode = WHITE_SPACE_NOWRAP;
        if (!cell && presentational_table_lines(table, true) != 0)
            style->table_border_collapse = true;
        unsigned sides = presentational_table_lines(table, cell);
        if (sides != 0) {
            style->border = (StyleEdges) {
                (int) (sides & 1u), (int) (sides >> 1 & 1u),
                (int) (sides >> 2 & 1u), (int) (sides >> 3 & 1u)};
            style->border_color = UINT32_MAX;
            style_set_border_lines((Stylesheet *) sheet, style, 15u,
                                   STYLE_BORDER_SOLID);
        } else if (!cell && style->table_border_collapse
                   && presentational_table_lines(table, true) != 0
                   && !lxb_dom_element_has_attribute(
                       lxb_dom_interface_element(node),
                       (const lxb_char_t *) "border", 6)) {
            style_set_border_lines((Stylesheet *) sheet, style, 15u,
                                   STYLE_BORDER_HIDDEN);
        }
        const char *color = document_attribute(table, "bordercolor", &length);
        uint32_t rgb = 0;
        if (color == NULL || !style_parse_color(sheet, color, length, &rgb))
            return;
        style->border_color = rgb;
        /* The colour draws no line of its own. */
        if (computed_style_border_line(style, STYLE_BORDER_TOP)
            == STYLE_BORDER_NONE) return;
        style_set_border_lines((Stylesheet *) sheet, style, 15u,
                               STYLE_BORDER_SOLID);
        for (unsigned side = 0; side < STYLE_BORDER_SIDE_COUNT; side++)
            (void) style_set_border_color((Stylesheet *) sheet, style,
                                          (StyleBorderSide) side, rgb, 255);
    }
}

static void apply_presentational_attributes(const Stylesheet *sheet,
                                            lxb_dom_node_t *node,
                                            ComputedStyle *style)
{
    lxb_tag_id_t tag = node->local_name;
    /* These common attribute lists cannot contain a presentation hint.
       A cell can still inherit cellpadding from its table. */
    const lxb_dom_element_t *element = lxb_dom_interface_element(node);
    if (tag != LXB_TAG_TD && tag != LXB_TAG_TH
        && (element->first_attr == NULL || (element->first_attr == element->last_attr
            && element->first_attr == element->attr_class))) return;
    /* Single pass over element->first_attr instead of 7+ Lexbor hash lookups. */
    const char *a_hidden = NULL, *a_bgcolor = NULL, *a_color = NULL;
    const char *a_width = NULL, *a_height = NULL, *a_align = NULL;
    const char *a_dir = NULL, *a_valign = NULL;
    size_t l_hidden = 0, l_bgcolor = 0, l_color = 0;
    size_t l_width = 0, l_height = 0, l_align = 0;
    size_t l_dir = 0, l_valign = 0;
    bool has_hidden = false, has_inert = false, has_noshade = false;
    bool has_nowrap = false, has_size = false;
    bool want_text_color = tag == LXB_TAG_BODY;
    for (lxb_dom_attr_t *attr = element->first_attr; attr != NULL;
         attr = attr->next) {
        size_t nlen = 0;
        const lxb_char_t *name = lxb_dom_attr_local_name(attr, &nlen);
        if (name == NULL || nlen < 3u || nlen > 7u) continue;
        size_t vlen = 0;
        const lxb_char_t *v;
        switch (nlen) {
        case 3u:
            if (a_dir == NULL && memcmp(name, "dir", 3u) == 0) {
                v = lxb_dom_attr_value(attr, &vlen);
                a_dir = v != NULL ? (const char *) v : "";
                l_dir = vlen;
            }
            break;
        case 4u:
            if (want_text_color && a_color == NULL
                && memcmp(name, "text", 4u) == 0) {
                v = lxb_dom_attr_value(attr, &vlen);
                a_color = v != NULL ? (const char *) v : "";
                l_color = vlen;
            } else if (tag == LXB_TAG_HR && !has_size
                       && memcmp(name, "size", 4u) == 0) {
                has_size = true;
            }
            break;
        case 5u:
            if (!has_inert && memcmp(name, "inert", 5u) == 0) {
                has_inert = true;
            } else if (!want_text_color && a_color == NULL
                       && memcmp(name, "color", 5u) == 0) {
                v = lxb_dom_attr_value(attr, &vlen);
                a_color = v != NULL ? (const char *) v : "";
                l_color = vlen;
            } else if (a_align == NULL && memcmp(name, "align", 5u) == 0) {
                v = lxb_dom_attr_value(attr, &vlen);
                a_align = v != NULL ? (const char *) v : "";
                l_align = vlen;
            } else if (a_width == NULL && memcmp(name, "width", 5u) == 0) {
                v = lxb_dom_attr_value(attr, &vlen);
                a_width = v != NULL ? (const char *) v : "";
                l_width = vlen;
            }
            break;
        case 6u:
            if (!has_hidden && memcmp(name, "hidden", 6u) == 0) {
                has_hidden = true;
                v = lxb_dom_attr_value(attr, &vlen);
                a_hidden = v != NULL ? (const char *) v : "";
                l_hidden = vlen;
            } else if (a_height == NULL && memcmp(name, "height", 6u) == 0) {
                v = lxb_dom_attr_value(attr, &vlen);
                a_height = v != NULL ? (const char *) v : "";
                l_height = vlen;
            } else if (!has_nowrap && memcmp(name, "nowrap", 6u) == 0) {
                has_nowrap = true;
            } else if (a_valign == NULL && memcmp(name, "valign", 6u) == 0) {
                v = lxb_dom_attr_value(attr, &vlen);
                a_valign = v != NULL ? (const char *) v : "";
                l_valign = vlen;
            }
            break;
        case 7u:
            if (a_bgcolor == NULL && memcmp(name, "bgcolor", 7u) == 0) {
                v = lxb_dom_attr_value(attr, &vlen);
                a_bgcolor = v != NULL ? (const char *) v : "";
                l_bgcolor = vlen;
            } else if (tag == LXB_TAG_HR && !has_noshade
                       && memcmp(name, "noshade", 7u) == 0) {
                has_noshade = true;
            }
            break;
        default:
            break;
        }
    }
    size_t length = 0;
    /* UA rule [hidden] { display: none } -- mobile section togglers can
       collapse article sections purely via the hidden
       attribute.  Author display declarations still override, matching
       the spec's UA-origin placement. */
    if (has_hidden) {
        if (l_hidden == 11u && strncasecmp(a_hidden, "until-found", 11) == 0)
            style->content_visibility = STYLE_CONTENT_VISIBILITY_HIDDEN;
        else
            style->display = DISPLAY_NONE;
    }
    if (has_inert) style->pointer_events_inherit = true;
    uint32_t color = 0;
    if (a_bgcolor != NULL
        && style_parse_color(sheet, a_bgcolor, l_bgcolor, &color)) {
        style->background = color;
        style->background_alpha = 255;
        style->has_background = true;
    }
    if (a_color != NULL
        && style_parse_color(sheet, a_color, l_color, &color)) {
        style->color = color;
        style->color_alpha = 255;
    }
    if (tag == LXB_TAG_HR) {
        /* A color, or `noshade`, makes the rule a bar of one color. */
        bool colored = a_color != NULL;
        if (colored || has_noshade) {
            style_set_border_lines((Stylesheet *) sheet, style, 15u,
                                   STYLE_BORDER_SOLID);
            style->background = colored ? style->color : 0x808080;
            style->background_alpha = 255;
            style->has_background = true;
        }
        int size = 0;
        if (has_size && presentational_nonnegative_pixels(node, "size", &size)) {
            if (size <= 1) style->border.bottom = 0;
            else style->height = size - 2;
            style->has_height |= size > 1;
        }
    }
    /* HTML maps width/height to the dimension properties only on replaced
       and table elements, and parses them with the "rules for parsing
       dimension values": digits, then an optional %, anything after
       ignored ("10 em" is 10px). Applying them to every element broke
       Cloudflare's Turnstile widget, whose <div height="10 em"> became a
       140px flex container and pushed its checkbox out of the 65px frame.
       SVG width/height are SVG presentation attributes and take CSS
       lengths. */
    bool replaced = tag == LXB_TAG_IMG
                    || tag == LXB_TAG_IFRAME
                    || tag == LXB_TAG_EMBED
                    || tag == LXB_TAG_OBJECT
                    || tag == LXB_TAG_VIDEO
                    || tag == LXB_TAG_INPUT;
    bool svg = tag == LXB_TAG_SVG;
    bool cell = tag == LXB_TAG_TD || tag == LXB_TAG_TH;
    bool width_mapped = replaced || svg || cell
                        || tag == LXB_TAG_TABLE
                        || tag == LXB_TAG_COL
                        || tag == LXB_TAG_COLGROUP
                        || tag == LXB_TAG_HR;
    bool height_mapped = replaced || svg || cell
                         || tag == LXB_TAG_TABLE
                         || tag == LXB_TAG_TR
                         || tag == LXB_TAG_THEAD
                         || tag == LXB_TAG_TBODY
                         || tag == LXB_TAG_TFOOT;
    lxb_dom_node_t *sized = node;
    if (tag == LXB_TAG_IMG && node->parent != NULL
        && node->parent->local_name == LXB_TAG_PICTURE)
        sized = image_dimension_element(sheet, node);
    const char *value = NULL;
    if (width_mapped) {
        if (sized == node) { value = a_width; length = l_width; }
        else value = document_attribute(sized, "width", &length);
    }
    if (value != NULL && length != 0)
        style->has_width = presentational_size(
            sheet, value, length, svg, replaced || svg, &style->width,
            &style->width_percent);
    if (cell && has_nowrap) style->white_space_mode = WHITE_SPACE_NOWRAP;
    value = NULL;
    if (height_mapped) {
        if (sized == node) { value = a_height; length = l_height; }
        else value = document_attribute(sized, "height", &length);
    }
    if (value != NULL && length != 0)
        style->has_height = presentational_size(
            sheet, value, length, svg, replaced || svg, &style->height,
            &style->height_percent);
    if (a_align != NULL) {
        TextAlign align = span_case_equal(a_align, l_align, "center")
            || span_case_equal(a_align, l_align, "middle") ? TEXT_ALIGN_CENTER
            : span_case_equal(a_align, l_align, "right") ? TEXT_ALIGN_RIGHT
            : span_case_equal(a_align, l_align, "left") ? TEXT_ALIGN_LEFT
            : tag != LXB_TAG_HR && tag != LXB_TAG_TABLE
                && span_case_equal(a_align, l_align, "justify")
            ? TEXT_ALIGN_JUSTIFY
            : TEXT_ALIGN_START;
        if (align == TEXT_ALIGN_START) {
            /* Not a horizontal alignment. */
        } else if (tag == LXB_TAG_HR) {
            style->margin_left_auto = align != TEXT_ALIGN_LEFT;
            style->margin_right_auto = align != TEXT_ALIGN_RIGHT;
        } else if (tag == LXB_TAG_TABLE) {
            /* The table itself is placed, not its text. */
            if (align == TEXT_ALIGN_CENTER)
                style->margin_left_auto = style->margin_right_auto = true;
            else
                style->float_mode = align == TEXT_ALIGN_LEFT
                    ? FLOAT_LEFT : FLOAT_RIGHT;
        } else {
            style->text_align = align;
            if (align != TEXT_ALIGN_JUSTIFY
                && (cell || tag == LXB_TAG_DIV || tag == LXB_TAG_P
                    || tag == LXB_TAG_TR || tag == LXB_TAG_THEAD
                    || tag == LXB_TAG_TBODY || tag == LXB_TAG_TFOOT))
                style->text_align |= TEXT_ALIGN_BLOCKS;
        }
    }
    if (a_dir != NULL) {
        if (span_case_equal(a_dir, l_dir, "rtl")) {
            style->filter_code |= STYLE_DIRECTION_RTL;
        } else if (span_case_equal(a_dir, l_dir, "ltr")) {
            style->filter_code &= (uint8_t) ~STYLE_DIRECTION_RTL;
        } else if (span_case_equal(a_dir, l_dir, "auto")) {
            int direction = presentational_auto_direction(node);
            if (direction > 0) {
                style->filter_code |= STYLE_DIRECTION_RTL;
            } else if (direction < 0) {
                style->filter_code &= (uint8_t) ~STYLE_DIRECTION_RTL;
            }
        }
    }
    bool table_vertical_hint = tag == LXB_TAG_THEAD
                               || tag == LXB_TAG_TBODY
                               || tag == LXB_TAG_TFOOT
                               || tag == LXB_TAG_TR
                               || tag == LXB_TAG_TD
                               || tag == LXB_TAG_TH;
    if (table_vertical_hint && a_valign != NULL) {
        if (span_equal(a_valign, l_valign, "top")) {
            style->vertical_align = VERTICAL_TOP;
        } else if (span_equal(a_valign, l_valign, "middle")) {
            style->vertical_align = VERTICAL_MIDDLE;
        } else if (span_equal(a_valign, l_valign, "bottom")) {
            style->vertical_align = VERTICAL_BOTTOM;
        } else if (span_equal(a_valign, l_valign, "baseline")) {
            style->vertical_align = VERTICAL_BASELINE;
        }
    }
    int border = tag == LXB_TAG_TABLE ? presentational_table_border(node) : 0;
    if (cell) {
        for (lxb_dom_node_t *ancestor = node->parent;
             ancestor != NULL; ancestor = ancestor->parent) {
            if (!style_tag_is(ancestor, "table")) continue;
            int cell_padding = 0;
            if (presentational_nonnegative_pixels(
                    ancestor, "cellpadding", &cell_padding)) {
                style->padding = (StyleEdges) {
                    cell_padding, cell_padding,
                    cell_padding, cell_padding
                };
            }
            border = presentational_table_border(ancestor) != 0;
            break;
        }
    }
    if (border != 0) {
        style->border = (StyleEdges) {border, border, border, border};
        style->border_color = UINT32_MAX;
        style->border_alpha = 255;
        style_set_border_lines((Stylesheet *) sheet, style, 15u,
                               cell ? STYLE_BORDER_INSET
                                    : STYLE_BORDER_OUTSET);
    }
    if (cell || tag == LXB_TAG_TABLE || tag == LXB_TAG_CAPTION
        || tag == LXB_TAG_IMG || tag == LXB_TAG_OBJECT)
        presentational_box(sheet, node, tag, style);
    else if (tag == LXB_TAG_FONT)
        presentational_font(sheet, node, style);
}

/* Lexbor interns built-in local names at parse and element creation time. */
static bool style_element_is_ua_block(lxb_tag_id_t tag)
{
    switch (tag) {
    case LXB_TAG_P: case LXB_TAG_H1: case LXB_TAG_H2: case LXB_TAG_H3:
    case LXB_TAG_H4: case LXB_TAG_H5: case LXB_TAG_H6: case LXB_TAG_UL:
    case LXB_TAG_OL: case LXB_TAG_LI: case LXB_TAG_HR: case LXB_TAG_DL:
    case LXB_TAG_DT: case LXB_TAG_DD: case LXB_TAG_NAV: case LXB_TAG_DIV:
    case LXB_TAG_HGROUP: case LXB_TAG_SEARCH: case LXB_TAG_DIR: case LXB_TAG_MENU: case LXB_TAG_HTML:
    case LXB_TAG_BODY: case LXB_TAG_MAIN: case LXB_TAG_FORM: case LXB_TAG_ASIDE:
    case LXB_TAG_HEADER: case LXB_TAG_FOOTER: case LXB_TAG_FIGURE: case LXB_TAG_LEGEND:
    case LXB_TAG_CENTER: case LXB_TAG_SECTION: case LXB_TAG_ADDRESS: case LXB_TAG_ARTICLE:
    case LXB_TAG_DETAILS: case LXB_TAG_SUMMARY: case LXB_TAG_FIELDSET:
    case LXB_TAG_FIGCAPTION: case LXB_TAG_BLOCKQUOTE:
        return true;
    default:
        return false;
    }
}

static void inherit_text_paint(const Stylesheet *sheet,
                               ComputedStyle *style,
                               const ComputedStyle *parent)
{
    if (sheet == NULL || style == NULL || parent == NULL) return;
    const StylePaintStack *parent_paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(parent));
    if (!style_paint_inherits(parent_paint)) return;
    uint16_t id = 0;
    if (style_intern_inherited_paint(
            (Stylesheet *) sheet, parent_paint, &id)
        == STYLE_PAINT_INTERN_RETAINED) {
        computed_style_set_paint_stack_id(style, id);
    }
}

static bool style_tag_is_preformatted(lxb_tag_id_t tag)
{
    return tag == LXB_TAG_PRE || tag == LXB_TAG_LISTING
        || tag == LXB_TAG_XMP || tag == LXB_TAG_PLAINTEXT;
}

static bool style_element_is_ua_list(lxb_tag_id_t tag)
{
    return tag == LXB_TAG_UL || tag == LXB_TAG_OL || tag == LXB_TAG_MENU
        || tag == LXB_TAG_DIR || tag == LXB_TAG_DL;
}

/* HTML's UA sheet drops the block margins of a list nested anywhere inside
   another list (":is(dir, dl, menu, ol, ul) :is(dir, dl, menu, ol, ul)"). */
static bool style_ua_list_is_nested(lxb_dom_node_t *node)
{
    unsigned depth = 0;
    for (lxb_dom_node_t *ancestor = node == NULL ? NULL : node->parent;
         ancestor != NULL && depth < DOCUMENT_ANCESTOR_LIMIT;
         ancestor = ancestor->parent, depth++) {
        if (ancestor->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        if (style_element_is_ua_list(ancestor->local_name)) return true;
    }
    return false;
}

/* A side without a line has no width; one whose width was never declared
   is still negative and gets `medium`. */
static void style_finish_border_widths(ComputedStyle *style)
{
    int *widths[STYLE_BORDER_SIDE_COUNT] = {
        &style->border.top, &style->border.right,
        &style->border.bottom, &style->border.left
    };
    for (unsigned side = 0; side < STYLE_BORDER_SIDE_COUNT; side++)
        if (computed_style_border_line(style, (StyleBorderSide) side)
            == STYLE_BORDER_NONE) *widths[side] = 0;
        else if (*widths[side] < 0) *widths[side] = 3;
}

/* Every property at its initial value, inherited ones taken from `parent`
   when there is one: an element's style before any user-agent or author
   rule, and the baseline `all: unset` (with a parent) and `all: initial`
   (without one) reset to. */
static ComputedStyle style_initial_inherited(const Stylesheet *sheet,
                                             const ComputedStyle *parent)
{
    ComputedStyle style = {.display = DISPLAY_INLINE, .color = 0x000000,
                           .color_alpha = 255, .background_alpha = 255,
                           .font_scale = 2, .font_size = 16,
                           .root_font_size = 16,
                           .font_family = FONT_SANS,
                           .font_weight = 400,
                           .border = {-1, -1, -1, -1},
                           .border_color = UINT32_MAX,
                           .border_alpha = 255,
                           .opacity = 255,
                           .transform_scale_q14 = 16384,
                           .min_width_auto = true,
                           .min_height_auto = true,
                           .max_width = STYLE_LENGTH_NONE,
                           .max_height = STYLE_LENGTH_NONE,
                           .object_position_x =
                               style_object_position_encode(50, 0),
                           .object_position_y =
                               style_object_position_encode(50, 0),
                           .flex_direction = FLEX_ROW, .flex_shrink = 512,
                           .align_items = ALIGN_STRETCH,
                           .justify_items = ALIGN_STRETCH,
                           .align_content = JUSTIFY_STRETCH};
    if (parent != NULL) {
        style.color = parent->color;
        style.color_alpha = parent->color_alpha;
        style.font_scale = parent->font_scale;
        style.font_size = parent->font_size;
        style.font_size_fraction = parent->font_size_fraction;
        style.font_size_unit = parent->font_size_unit;
        style.root_font_size = parent->root_font_size;
        style.root_font_size_fraction = parent->root_font_size_fraction;
        style.font_size_absolute = parent->font_size_absolute;
        style.font_family = parent->font_family;
        style.font_monospace = parent->font_monospace;
        style.caption_side = parent->caption_side;
        style.font_weight = parent->font_weight;
        style.font_bold = parent->font_bold;
        style.font_italic = parent->font_italic;
        style.text_transform = parent->text_transform;
        unsigned inherited_offset = style_text_offset_code(
            parent, STYLE_TEXT_OFFSET_SHIFT, STYLE_TEXT_OFFSET_MASK);
        style_set_text_offset_code(&style, inherited_offset,
                                   STYLE_TEXT_OFFSET_SHIFT,
                                   STYLE_TEXT_OFFSET_MASK);
        style_inherit_text_struck(&style, parent);
        if (computed_style_has_text_underline(parent)) {
            style_set_ancestor_text_decoration(
                &style, true, inherited_offset);
        } else if (computed_style_has_ancestor_text_underline(parent)) {
            style_set_ancestor_text_decoration(
                &style, true, style_text_offset_code(
                    parent, STYLE_ANCESTOR_TEXT_OFFSET_SHIFT,
                    STYLE_ANCESTOR_TEXT_OFFSET_MASK));
        }
        style.color_scheme_dark = parent->color_scheme_dark;
        style.word_spacing = parent->word_spacing;
        style.letter_spacing_fixed = parent->letter_spacing_fixed;
        style.line_height = parent->line_height_factor != 0
            ? -(int) parent->line_height_factor : parent->line_height;
        style.line_height_factor = parent->line_height_factor;
        style.text_indent = parent->text_indent;
        style.text_align = parent->text_align;
        style.text_align_last = parent->text_align_last;
        style.white_space_mode = parent->white_space_mode;
        style.overflow_wrap = computed_style_overflow_wrap(parent);
        style.word_break_mode = parent->word_break_mode;
        style.list_style_type = parent->list_style_type;
        style_take_marks(sheet, &style, parent,
                         1u << STYLE_MARK_LIST_TYPE
                             | 1u << STYLE_MARK_LIST_IMAGE);
        style.list_style_inside = parent->list_style_inside;
        style.quotes_none = parent->quotes_none;
        style.visibility_hidden = parent->visibility_hidden;
        style.pointer_events_none = parent->pointer_events_none;
        style.pointer_events_inherit = parent->pointer_events_inherit;
        style.table_border_collapse = parent->table_border_collapse;
        style.filter_code = (uint8_t) (
            (style.filter_code
             & ~(STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL))
            | (parent->filter_code
               & (STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL)));
        inherit_text_paint(sheet, &style, parent);
    }
    return style;
}

/* Applies declarations outside the cascade's own passes. The declaration
   parser resolves against the element the scratch names, as the cascade sets
   it up for that element, so name it here. Lengths take the element's
   present font. */
static void style_apply_declaration_text(const Stylesheet *sheet,
                                         lxb_dom_node_t *node,
                                         ComputedStyle *style,
                                         const char *text, size_t length)
{
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    StyleResolveScratch saved = *scratch;
    scratch->resolution_node = node;
    scratch->resolution_pseudo = PSEUDO_NONE;
    scratch->font_resolution_inherited =
        (computed_style_font_size_fixed(style) + 32) / 64;
    scratch->font_resolution_parent = scratch->font_resolution_inherited;
    scratch->font_resolution_root =
        (computed_style_root_font_size_fixed(style) + 32) / 64;
    scratch->font_resolution_active = true;
    scratch->font_resolution_locked = true;
    style_container_units_for_node(mutable_sheet, node, PSEUDO_NONE);
    uint64_t mask = 0, mask_high = 0;
    (void) style_parse_declarations(
        mutable_sheet, text, length, style,
        &mask, &mask_high, NULL, false, 0, NULL, NULL);
    *scratch = saved;
}

StyleTopLayer style_top_layer(lxb_dom_node_t *node)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT)
        return STYLE_TOP_LAYER_NONE;
    lxb_dom_element_t *element = lxb_dom_interface_element(node);
    if (element->first_attr == NULL) return STYLE_TOP_LAYER_NONE;
    if (document_modal_order(node) != 0) return STYLE_TOP_LAYER_MODAL;
    if (element->first_attr == element->last_attr) return STYLE_TOP_LAYER_NONE;
    return lxb_dom_element_has_attribute(
               element, (const lxb_char_t *) "popover", 7)
        && lxb_dom_element_has_attribute(
               element, (const lxb_char_t *) "data-tilefinch-popover-open",
               sizeof("data-tilefinch-popover-open") - 1u)
        ? STYLE_TOP_LAYER_POPOVER : STYLE_TOP_LAYER_NONE;
}

/* The HTML UA sheet's boxes for a shown <dialog> and popover: as wide and
   high as their content, centered by auto margins. */
static TILEFINCH_OUT_OF_LINE void style_default_dialog(
    const Stylesheet *sheet, lxb_dom_node_t *node, ComputedStyle *style,
    bool popover)
{
    static const char box[] =
        "width:fit-content;height:fit-content;margin:auto;border:solid;"
        "color:#000;background:#fff";
    static const char modal[] =
        "position:fixed;inset:0;overflow:auto;padding:16px;"
        "max-width:calc(100% - 38px);max-height:calc(100% - 38px)";
    static const char shown[] =
        "position:absolute;left:0;right:0;padding:16px";
    static const char over[] =
        "position:fixed;inset:0;overflow:auto;padding:4px";
    StyleTopLayer layer = style_top_layer(node);
    if (popover && layer == STYLE_TOP_LAYER_NONE) {
        style->display = DISPLAY_NONE;
        return;
    }
    style->display = DISPLAY_BLOCK;
    /* An inert part of the page does not reach into a modal dialog. */
    if (layer == STYLE_TOP_LAYER_MODAL) style->pointer_events_inherit = false;
    if (sheet == NULL || sheet->resolve_scratch == NULL) return;
    style_apply_declaration_text(sheet, node, style, box, sizeof(box) - 1u);
    if (popover)
        style_apply_declaration_text(sheet, node, style, over,
                                     sizeof(over) - 1u);
    else if (layer == STYLE_TOP_LAYER_MODAL)
        style_apply_declaration_text(sheet, node, style, modal,
                                     sizeof(modal) - 1u);
    else
        style_apply_declaration_text(sheet, node, style, shown,
                                     sizeof(shown) - 1u);
}

bool style_list_box_row(const lxb_dom_node_t *node)
{
    lxb_dom_node_t *parent = node->parent;
    return document_select_list_box(
        document_node_is_tag(parent, LXB_TAG_OPTGROUP)
            ? parent->parent : parent);
}

/* The rows of a list box, one block for each option (HTML 15.5.16). An
   optgroup's own row is its label. */
static TILEFINCH_OUT_OF_LINE void style_default_list_row(
    lxb_dom_node_t *node, ComputedStyle *style)
{
    if (!style_list_box_row(node)) return;
    style->display = DISPLAY_BLOCK;
    if (document_node_is_tag(node, LXB_TAG_OPTGROUP)) {
        style->font_bold = true;
        style->font_weight = 700;
        style->text_indent = 2;
        return;
    }
    style->font_bold = false;
    style->font_weight = 400;
    style->text_indent = 0;
    style->min_height =
        (computed_style_font_size_fixed(style) * 6 / 5 + 32) / 64;
    style->padding = (StyleEdges) {
        .right = 2, .bottom = 1,
        .left = document_node_is_tag(node->parent, LXB_TAG_OPTGROUP) ? 17 : 2
    };
    if (document_option_selected(node)) {
        style->has_background = true;
        style->background = 0xcecece;
        style->background_alpha = 255;
    }
}

/* The inputs that look like neither a field nor a push button. An image
   button is a picture, whose missing pixels give way to a button
   with its alternative text. */
static TILEFINCH_OUT_OF_LINE void style_default_input_parts(
    const Stylesheet *sheet, lxb_dom_node_t *node, ComputedStyle *style)
{
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    if (type == NULL) return;
    if (span_case_equal(type, length, "file")) {
        /* Its button and its file name are parts inside a plain box. */
        style->padding = style->border = (StyleEdges) {0};
        style->has_background = false;
        return;
    }
    if (span_case_equal(type, length, "color")) {
        style->border = (StyleEdges) {1, 1, 1, 1};
        style->border_color = 0;
        style->background = 0xefefef;
        style->has_width = style->has_height = true;
        style->width = 50;
        style->height = 27;
        return;
    }
    if (length != 5 || strncasecmp(type, "image", 5) != 0) return;
    style->padding = style->border = (StyleEdges) {0};
    style->has_background = false;
    const char *source = document_attribute(node, "src", &length);
    if (source == NULL || length == 0 || sheet == NULL
        || sheet->resolve_scratch == NULL) return;
    char content[320];
    if (length >= sizeof(content) || strpbrk(source, "\\\n\r\f") != NULL)
        return;
    char quote = strchr(source, '"') == NULL ? '"' : '\'';
    if (quote == '\'' && strchr(source, quote) != NULL) return;
    int written = snprintf(content, sizeof(content), "content:url(%c%s%c)",
                           quote, source, quote);
    if (written > 0 && (size_t) written < sizeof(content))
        style_apply_declaration_text(sheet, node, style, content,
                                     (size_t) written);
}

/* A textarea is an inline-block that keeps the line breaks and spaces of its
   value, wraps it and scrolls what does not fit (HTML 15.5.17). */
static void style_default_textarea(lxb_dom_node_t *node, ComputedStyle *style)
{
    size_t length = 0;
    const char *wrap = document_attribute(node, "wrap", &length);
    style->display = DISPLAY_INLINE_BLOCK;
    style->white_space_mode = wrap != NULL && length == 3
        && strncasecmp(wrap, "off", 3) == 0
        ? WHITE_SPACE_PRE : WHITE_SPACE_PRE_WRAP;
    style->overflow_wrap = (uint8_t) (
        (style->overflow_wrap & ~STYLE_OVERFLOW_WRAP_MASK)
        | OVERFLOW_WRAP_BREAK_WORD);
    style->overflow_x_scroll = style->overflow_y_scroll = true;
}

/* The marker of a list and what its `type` attribute, or an item's, asks
   for instead. */
static __attribute__((noinline)) void style_default_list_type(
    lxb_dom_node_t *node, lxb_tag_id_t tag, ComputedStyle *style)
{
    if (tag != LXB_TAG_LI) style->list_style_type = LIST_STYLE_AUTO;
    size_t length = 0;
    const char *type = document_attribute(node, "type", &length);
    if (type == NULL) return;
    static const char letters[] = "1aAiI";
    static const uint8_t types[] = {
        LIST_STYLE_DECIMAL, LIST_STYLE_LOWER_ALPHA, LIST_STYLE_UPPER_ALPHA,
        LIST_STYLE_LOWER_ROMAN, LIST_STYLE_UPPER_ROMAN
    };
    const char *letter = length != 1u ? NULL : strchr(letters, type[0]);
    if (letter != NULL && *letter != '\0' && tag != LXB_TAG_UL) {
        style->list_style_type = types[letter - letters];
    } else if (tag != LXB_TAG_OL) {
        for (unsigned i = LIST_STYLE_NONE; i <= LIST_STYLE_SQUARE; i++) {
            const char *name = style_list_type_name(i);
            if (strlen(name) == length
                && strncasecmp(name, type, length) == 0)
                style->list_style_type = (uint8_t) i;
        }
    }
}

/* What Chromium's sheet gives a control that is disabled, by itself or by a
   fieldset. The painted toggles and sliders have colors of their own. */
static TILEFINCH_OUT_OF_LINE void style_default_disabled(
    lxb_dom_node_t *node, lxb_tag_id_t tag, ComputedStyle *style)
{
    if (!style_node_effectively_disabled(node)) return;
    if (tag == LXB_TAG_INPUT && style_input_has_special_appearance(node)) {
        style->opacity = 128;
        return;
    }
    style->border_alpha = 77;
    if (tag == LXB_TAG_SELECT || tag == LXB_TAG_OPTION
        || tag == LXB_TAG_OPTGROUP) {
        style->color = 0x808080;
        if (tag == LXB_TAG_SELECT) style->opacity = 179;
        return;
    }
    if (style->has_background) {
        style->background = 0xefefef;
        style->background_alpha = 77;
    }
    style->border_color = 0x767676;
    bool button = tag == LXB_TAG_BUTTON
        || (tag == LXB_TAG_INPUT && style_input_is_push_button(node));
    style->color = button ? 0x101010 : 0x545454;
    style->color_alpha = button ? 77 : 255;
}

static void style_record_logical_axes(const Stylesheet *sheet,
                                      const ComputedStyle *style);

static void style_inherit_row_group(ComputedStyle *style, const ComputedStyle *parent)
{
    if (parent != NULL
        && (parent->display == DISPLAY_TABLE_ROW_GROUP
            || parent->display == DISPLAY_TABLE_HEADER_GROUP
            || parent->display == DISPLAY_TABLE_FOOTER_GROUP)) {
        style->order = parent->order;
        if (parent->has_background) {
            style->has_background = true;
            style->background = parent->background;
            style->background_alpha = parent->background_alpha;
        }
    }
}

static ComputedStyle default_style(const Stylesheet *sheet,
                                   lxb_dom_node_t *node,
                                   const ComputedStyle *parent)
{
    lxb_tag_id_t tag = node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        ? node->local_name : LXB_TAG__UNDEF;
    ComputedStyle style = style_initial_inherited(sheet, parent);
    if (tag == LXB_TAG_INPUT || tag == LXB_TAG_TEXTAREA
        || tag == LXB_TAG_SELECT || tag == LXB_TAG_BUTTON) {
        style.appearance = APPEARANCE_AUTO;
    }
    style_inherit_row_group(&style, parent);
    if (style_element_is_ua_block(tag)) {
        style.display = DISPLAY_BLOCK;
        style.list_item = tag == LXB_TAG_LI;
    }
    if (tag == LXB_TAG_SUMMARY && node->ns == LXB_NS_HTML
        && document_details_summary(node->parent) == node) {
        style.list_item = true;
        style.list_style_inside = true;
        style.list_style_type = lxb_dom_element_has_attribute(
                lxb_dom_interface_element(node->parent),
                (const lxb_char_t *) "open", 4)
            ? LIST_STYLE_DISCLOSURE_OPEN : LIST_STYLE_DISCLOSURE_CLOSED;
    }
    /* What `list-style: revert` goes back to. */
    if (tag == LXB_TAG_UL || tag == LXB_TAG_OL || tag == LXB_TAG_MENU
        || tag == LXB_TAG_DIR || tag == LXB_TAG_LI)
        style_default_list_type(node, tag, &style);
    if (tag == LXB_TAG_OPTION && !option_is_displayed_by_default(sheet, node)) {
        style.display = DISPLAY_NONE;
    } else if (tag == LXB_TAG_OPTION || tag == LXB_TAG_OPTGROUP) {
        style_default_list_row(node, &style);
    }
    if (tag == LXB_TAG_TABLE) {
        style.display = DISPLAY_TABLE;
        style.box_sizing_border_box = true;
        /* An alignment inherited from <center> or an align attribute, and in
           a quirks document any alignment, stops at a table. */
        if ((style.text_align & TEXT_ALIGN_BLOCKS) != 0
            || (node->owner_document != NULL
                && node->owner_document->compat_mode
                       == LXB_DOM_DOCUMENT_CMODE_QUIRKS))
            style.text_align = TEXT_ALIGN_START;
    }
    const lxb_dom_element_t *default_el = tag != LXB_TAG__UNDEF
        ? lxb_dom_interface_element(node) : NULL;
    bool popover = default_el != NULL && default_el->first_attr != NULL
        && !(default_el->first_attr == default_el->last_attr
             && (default_el->first_attr == default_el->attr_class
                 || default_el->first_attr == default_el->attr_id))
        && lxb_dom_element_has_attribute(
               (lxb_dom_element_t *) default_el,
               (const lxb_char_t *) "popover", 7);
    if (popover) {
        style_default_dialog(sheet, node, &style, true);
    } else if (tag == LXB_TAG_DIALOG) {
        if (lxb_dom_element_has_attribute(
                lxb_dom_interface_element(node),
                (const lxb_char_t *) "open", 4))
            style_default_dialog(sheet, node, &style, false);
        else
            style.display = DISPLAY_NONE;
    }
    if (tag == LXB_TAG_CAPTION) {
        style.display = DISPLAY_BLOCK;
        style.text_align = TEXT_ALIGN_CENTER | TEXT_ALIGN_BLOCKS;
    }
    if (tag == LXB_TAG_THEAD || tag == LXB_TAG_TBODY
        || tag == LXB_TAG_TFOOT) {
        style.display = tag == LXB_TAG_THEAD ? DISPLAY_TABLE_HEADER_GROUP
                        : (tag == LXB_TAG_TFOOT
                           ? DISPLAY_TABLE_FOOTER_GROUP
                           : DISPLAY_TABLE_ROW_GROUP);
        style.order = tag == LXB_TAG_THEAD ? -100000
                      : (tag == LXB_TAG_TFOOT ? 100000 : 0);
        /* The HTML UA sheet centers table-row groups on the block axis.
           These nodes are flattened during layout, so retain the used value
           for the row and cell styles resolved through that flat ancestry. */
        style.vertical_align = VERTICAL_MIDDLE;
    }
    if (tag == LXB_TAG_COLGROUP || tag == LXB_TAG_COL) {
        style.display = DISPLAY_TABLE_COLUMN;
    }
    if (tag == LXB_TAG_TR) {
        style.display = DISPLAY_TABLE_ROW;
        /* vertical-align itself is not inherited.  The HTML UA sheet makes
           row and cell boxes inherit it explicitly from their table
           ancestry; inline descendants return to the initial baseline. */
        if (parent != NULL) style.vertical_align = parent->vertical_align;
        if (parent != NULL
            && (parent->display == DISPLAY_TABLE_ROW_GROUP
                || parent->display == DISPLAY_TABLE_HEADER_GROUP
                || parent->display == DISPLAY_TABLE_FOOTER_GROUP)) {
            style.order = parent->order;
            if (parent->has_background) {
                /* Row-group backgrounds form a layer behind their rows.
                   Painting the same solid layer on each non-overlapping row
                   is exact and avoids retaining a separate group box. */
                style.has_background = true;
                style.background = parent->background;
                style.background_alpha = parent->background_alpha;
            }
        }
    }
    if (tag == LXB_TAG_TD || tag == LXB_TAG_TH) {
        style.display = DISPLAY_TABLE_CELL;
        style.padding = (StyleEdges) {1, 1, 1, 1};
        /* Heading cells center their text where none was asked for. */
        if (tag == LXB_TAG_TH && style.text_align == TEXT_ALIGN_START)
            style.text_align = TEXT_ALIGN_CENTER;
        if (parent != NULL) style.vertical_align = parent->vertical_align;
    }
    if (tag == LXB_TAG_SLOT) {
        /* HTML's UA sheet: a slot generates no box; its assigned nodes (or
           fallback content) take its place in the flat tree. */
        style.display = DISPLAY_CONTENTS;
    }
    if (tag == LXB_TAG_BUTTON) {
        /* Replaced form controls are atomic inline-level boxes in the UA
           display sheet.  Treating them as ordinary inline containers lets
           large text indents and positioned icons leak into surrounding
           line layout. */
        style.display = DISPLAY_INLINE_BLOCK;
    }
    if (tag == LXB_TAG_SVG) {
        /* It cuts its picture (inline_svg_box), but needs no clip in
           layout: hidden without being a scroll container. */
        style.overflow_y_hidden = true;
        style.filter_code |= STYLE_OVERFLOW_X_HIDDEN;
    }
    if (tag == LXB_TAG_VIDEO || tag == LXB_TAG_AUDIO
        || tag == LXB_TAG_CANVAS
        || tag == LXB_TAG_IFRAME) {
        /* Both are replaced inline-level elements.  Hiding video in the
           historical UA defaults also hid its poster and made intrinsic
           media sizing impossible before playback began. */
        style.display = DISPLAY_INLINE_BLOCK;
        if (tag == LXB_TAG_VIDEO) style.object_fit = STYLE_OBJECT_FIT_CONTAIN;
    }
    if (tag == LXB_TAG_PROGRESS || tag == LXB_TAG_METER) {
        /* A bar one em tall that hangs a fifth of one below the baseline. */
        int size = computed_style_font_size_fixed(&style);
        style.display = DISPLAY_INLINE_BLOCK;
        style.appearance = APPEARANCE_AUTO;
        style.box_sizing_border_box = true;
        style.has_width = style.has_height = true;
        style.width = (size * (tag == LXB_TAG_METER ? 5 : 10) + 32) / 64;
        style.height = (size + 32) / 64;
    }
    if (tag == LXB_TAG_AUDIO) {
        bool controls = lxb_dom_element_has_attribute(
            lxb_dom_interface_element(node),
            (const lxb_char_t *) "controls", 8);
        style.display = controls ? DISPLAY_INLINE_BLOCK : DISPLAY_NONE;
        if (controls) {
            style.box_sizing_border_box = true;
            style.has_background = true;
            style.background = 0xe8eaed;
            style.border = (StyleEdges) {1, 1, 1, 1};
            style.border_color = 0x8a9099;
            for (unsigned side = 0; side < STYLE_BORDER_SIDE_COUNT; side++) {
                computed_style_set_border_line(
                    &style, (StyleBorderSide) side, STYLE_BORDER_SOLID);
            }
        }
    }
    if (tag == LXB_TAG_SELECT || tag == LXB_TAG_BUTTON
        || ((tag == LXB_TAG_INPUT || tag == LXB_TAG_TEXTAREA)
            && !style_field_is_content_box(node))) {
        style.box_sizing_border_box = true;
    }
    if (tag == LXB_TAG_SCRIPT || tag == LXB_TAG_STYLE
        || tag == LXB_TAG_HEAD || tag == LXB_TAG_META
        || tag == LXB_TAG_LINK || tag == LXB_TAG_TITLE
        || tag == LXB_TAG_SOURCE || tag == LXB_TAG_DATALIST
        || tag == LXB_TAG_TEMPLATE || tag == LXB_TAG_NOEMBED
        || tag == LXB_TAG_NOFRAMES || tag == LXB_TAG_AREA
        || (tag == LXB_TAG_INPUT && style_input_is_hidden(node))
        || (tag == LXB_TAG_NOSCRIPT
            && (sheet == NULL || !sheet->noscript_rendered))) {
        style.display = DISPLAY_NONE;
    }
    /* The HTML UA sheet gives body an 8px margin, not padding.  Keeping the
       two distinct matters when an author resets body margin to let page
       backgrounds and full-bleed headers reach the viewport edge. */
    if (tag == LXB_TAG_BODY) style.margin = (StyleEdges) {8, 8, 8, 8};
    if (tag == LXB_TAG_INPUT || tag == LXB_TAG_TEXTAREA
        || tag == LXB_TAG_SELECT || tag == LXB_TAG_BUTTON) {
        style.padding = (StyleEdges) {
            .top = 1, .right = 2, .bottom = 1, .left = 2
        };
        style.border = (StyleEdges) {2, 2, 2, 2};
        if (tag == LXB_TAG_TEXTAREA) {
            style.padding = (StyleEdges) {2, 2, 2, 2};
            style.border = (StyleEdges) {1, 1, 1, 1};
            style_default_textarea(node, &style);
        }
        style.border_color = tag == LXB_TAG_BUTTON
            || (tag == LXB_TAG_INPUT && style_input_is_push_button(node))
            ? 0x000000 : 0x767676;
        for (unsigned side = 0; side < STYLE_BORDER_SIDE_COUNT; side++) {
            computed_style_set_border_line(
                &style, (StyleBorderSide) side, STYLE_BORDER_SOLID);
        }
        style.has_background = true;
        style.background = 0xffffff;
        /* Chromium's UA sheet gives controls `font: -webkit-small-control`:
           13.333px with a normal line-height rather than the page's;
           `font: inherit` (Bootstrap and most resets) restores both. */
        style.font_size = style_font_size_from_fixed(
            853, &style.font_size_fraction);
        style.font_size_absolute = true;
        style.font_monospace = tag == LXB_TAG_TEXTAREA;
        style.font_scale = 2;
        style.line_height = 0;
        style.line_height_factor = 0;
        /* The same sheet starts the rest of a control's text over: a dark or
           spaced-out page would otherwise write white on its white field. */
        style.color = 0x000000;
        style.color_alpha = 255;
        style.font_family = tag == LXB_TAG_TEXTAREA
            ? FONT_MONOSPACE : FONT_METRIC_SANS;
        style.font_weight = 400;
        style.font_bold = false;
        style.font_italic = false;
        style.letter_spacing_fixed = 0;
        style.word_spacing = 0;
        style.text_indent = 0;
        style.text_transform = TEXT_TRANSFORM_NONE;
        style.text_align = TEXT_ALIGN_START;
        /* Only an inherited text shadow is in the stack this early. */
        computed_style_set_paint_stack_id(&style, 0);
    }
    if (tag == LXB_TAG_BUTTON
        || (tag == LXB_TAG_INPUT && style_input_is_push_button(node))) {
        /* input[type=submit|button|reset] shares the button face and its
           1px 6px padding (HTML 15.5.x, Chromium's UA sheet). */
        style.background = 0xefefef;
        style.padding.left = 6;
        style.padding.right = 6;
        style.text_align = TEXT_ALIGN_CENTER;
    }
    if (tag == LXB_TAG_SELECT) {
        /* Reserve the native menulist affordance without changing authored
           padding once the author cascade runs. */
        style.border = (StyleEdges) {1, 1, 1, 1};
        style.padding = (StyleEdges) {1, 16, 1, 4};
        /* A menulist is an atomic inline-block (Chromium's UA sheet), which
           is also the layout path that paints its drop-down affordance. */
        style.display = DISPLAY_INLINE_BLOCK;
        if (document_select_list_box(node)) {
            style.padding = (StyleEdges) {0};
            style.white_space_mode = WHITE_SPACE_NOWRAP;
            style.vertical_align = VERTICAL_TEXT_BOTTOM;
            style.overflow_x_scroll = style.overflow_y_scroll = true;
        }
    }
    if (tag == LXB_TAG_INPUT) style_default_input_parts(sheet, node, &style);
    if (tag == LXB_TAG_INPUT && style_input_has_special_appearance(node)) {
        /* Toggle/range appearance paints its own shell. Generic text-field
           borders around that shell produce the familiar tiny boxed slider
           seen when these controls become flex/grid items. */
        style.padding = (StyleEdges) {0, 0, 0, 0};
        style.border = (StyleEdges) {0, 0, 0, 0};
        style.has_background = false;
    }
    if (tag == LXB_TAG_INPUT || tag == LXB_TAG_TEXTAREA
        || tag == LXB_TAG_SELECT || tag == LXB_TAG_BUTTON
        || tag == LXB_TAG_OPTION || tag == LXB_TAG_OPTGROUP)
        style_default_disabled(node, tag, &style);
    if (tag == LXB_TAG_IFRAME) {
        size_t length = 0;
        const char *frame = document_attribute(node, "frameborder", &length);
        int width = 0;
        if (frame == NULL || (!span_case_equal(frame, length, "no")
                && (!presentational_nonnegative_pixels(node, "frameborder",
                                                       &width)
                    || width != 0))) {
            style.border = (StyleEdges) {2, 2, 2, 2};
            style.border_color = UINT32_MAX;
            style_set_border_lines((Stylesheet *) sheet, &style, 15u,
                                   STYLE_BORDER_INSET);
        }
    }
    /* Chromium's quirks-mode UA sheet retains the historical one-em
       block-end form margin.  Standards and limited-quirks documents do
       not.  Keep an unresolved sentinel until this form's own font size has
       cascaded; any author margin declaration replaces it normally. */
    if (tag == LXB_TAG_FORM && node != NULL
        && node->owner_document != NULL
        && node->owner_document->compat_mode
               == LXB_DOM_DOCUMENT_CMODE_QUIRKS) {
        style.margin.bottom = STYLE_LENGTH_NONE;
    }
    if (tag == LXB_TAG_LI) {
        style.margin = (StyleEdges) {0, 0, 0, 0};
    }
    if (tag == LXB_TAG_HR || tag == LXB_TAG_FIELDSET) {
        bool rule = tag == LXB_TAG_HR;
        if (rule) style.color = 0x808080;
        int width = rule ? 1 : 2;
        style.border = (StyleEdges) {width, width, width, width};
        style.border_color = rule ? UINT32_MAX : 0xefefef;
        style_set_border_lines((Stylesheet *) sheet, &style, 15u,
                               rule ? STYLE_BORDER_INSET
                                    : STYLE_BORDER_GROOVE);
        if (rule) {
            style.margin.top = style.margin.bottom = STYLE_LENGTH_NONE;
            style.margin_left_auto = style.margin_right_auto = true;
        } else {
            int size = style.font_size;
            style.margin = (StyleEdges) {.left = 2, .right = 2};
            style.margins_contained = 1;
            style.min_width = STYLE_LENGTH_MIN_CONTENT;
            style.min_width_auto = false;
            style.padding = (StyleEdges) {
                .top = (size * 35 + 50) / 100, .right = (size * 3 + 2) / 4,
                .bottom = (size * 5 + 4) / 8, .left = (size * 3 + 2) / 4};
        }
    }
    if (tag == LXB_TAG_LEGEND) style.padding.left = style.padding.right = 2;
    /* HTML 15.3.7/15.3.8: lists get one em of block spacing (none when
       nested in another list) and a 40px inline-start padding, so outside
       markers hang in the padding beside the text. dd, blockquote and
       figure indent by a 40px margin. Sentinels let author margins win and
       resolve against the element's final font size. */
    bool ua_rtl = (style.filter_code & STYLE_DIRECTION_RTL) != 0;
    if (sheet != NULL
        && ((style_element_is_ua_list(tag) && tag != LXB_TAG_DL)
            || tag == LXB_TAG_DD)) {
        /* The start is that of the element's own direction, which the
           cascade settles later. */
        if (sheet->resolve_scratch->logical_axes_locked)
            ua_rtl = (sheet->resolve_scratch->logical_axes
                      & STYLE_DIRECTION_RTL) != 0;
        style_record_logical_axes(sheet, &style);
    }
    if (style_element_is_ua_list(tag)) {
        if (!style_ua_list_is_nested(node)) {
            style.margin.top = STYLE_LENGTH_NONE;
            style.margin.bottom = STYLE_LENGTH_NONE;
        }
        if (tag != LXB_TAG_DL) {
            if (ua_rtl) style.padding.right = 40;
            else style.padding.left = 40;
        }
    } else if (tag == LXB_TAG_DD) {
        if (ua_rtl) style.margin.right = 40;
        else style.margin.left = 40;
    } else if (tag == LXB_TAG_BLOCKQUOTE || tag == LXB_TAG_FIGURE) {
        style.margin = (StyleEdges) {
            .top = STYLE_LENGTH_NONE, .right = 40,
            .bottom = STYLE_LENGTH_NONE, .left = 40
        };
    }
    /* UA spacing for paragraphs and headings is block-axis spacing.  Inline
       margins here would indent the element even when the author has made a
       full-width mobile content column. */
    if (tag == LXB_TAG_P) {
        /* HTML's UA sheet gives paragraphs one em of block spacing.  Retain
           sentinels through the author cascade so an author margin still
           replaces them, then resolve against this paragraph's final font
           size below. */
        style.margin = (StyleEdges) {
            .top = STYLE_LENGTH_NONE, .bottom = STYLE_LENGTH_NONE
        };
    }
    if (tag >= LXB_TAG_H1 && tag <= LXB_TAG_H6) {
        /* HTML's rendering section: hundredths of the parent's size. */
        static const uint8_t sizes[6] = {200, 150, 117, 100, 83, 67};
        int fixed = style_used_font_size_fixed(
            (computed_style_font_size_fixed(&style)
             * sizes[tag - LXB_TAG_H1] + 50) / 100);
        style.font_size = style_font_size_from_fixed(
            fixed, &style.font_size_fraction);
        style.font_scale = fixed >= 20 * 64 ? 3 : fixed >= 13 * 64 ? 2 : 1;
        style.font_weight = 700; style.font_bold = true;
        style.margin = (StyleEdges) {
            .top = STYLE_LENGTH_NONE, .bottom = STYLE_LENGTH_NONE};
    }
    if (style_tag_is_preformatted(tag)) {
        style.display = DISPLAY_BLOCK;
        style.white_space_mode = tag == LXB_TAG_PRE
            && lxb_dom_element_has_attribute(
                   lxb_dom_interface_element(node),
                   (const lxb_char_t *) "wrap", 4)
            ? WHITE_SPACE_PRE_WRAP : WHITE_SPACE_PRE;
        style.margin.top = style.margin.bottom = STYLE_LENGTH_NONE;
    }
    if (tag == LXB_TAG_CODE || tag == LXB_TAG_KBD
        || tag == LXB_TAG_SAMP || tag == LXB_TAG_TT
        || style_tag_is_preformatted(tag)) {
        style.font_family = FONT_MONOSPACE;
        style.font_monospace = true;
    }
    if (tag == LXB_TAG_NOBR) style.white_space_mode = WHITE_SPACE_NOWRAP;
    if (tag == LXB_TAG_B || tag == LXB_TAG_STRONG || tag == LXB_TAG_TH) {
        style.font_weight = 700;
        style.font_bold = true;
    }
    if (tag == LXB_TAG_A) {
        size_t href_length = 0;
        if (document_attribute(node, "href", &href_length) != NULL) {
            /* The UA :link color is a declaration on the anchor, not an
               inherited body color. Author color (including inherit) is
               applied later by the normal cascade. No history-dependent
               visited state is exposed here. */
            style.color = 0x0000ff;
            style.color_alpha = 255;
            style_set_text_underline(&style, true);
        }
    }
    if (tag == LXB_TAG_CENTER)
        style.text_align = TEXT_ALIGN_CENTER | TEXT_ALIGN_BLOCKS;
    if (tag == LXB_TAG_I || tag == LXB_TAG_EM || tag == LXB_TAG_CITE
        || tag == LXB_TAG_DFN || tag == LXB_TAG_VAR
        || tag == LXB_TAG_ADDRESS) style.font_italic = true;
    if (tag == LXB_TAG_U || tag == LXB_TAG_INS)
        style_set_text_underline(&style, true);
    if (tag == LXB_TAG_S || tag == LXB_TAG_DEL || tag == LXB_TAG_STRIKE)
        style_set_text_struck(&style, true);
    if (tag == LXB_TAG_MARK) {
        style.has_background = true;
        style.background = 0xffff00;
        style.color = 0x000000;
        style.color_alpha = 255;
    }
    if (tag == LXB_TAG_RP) style.display = DISPLAY_NONE;
    if (tag == LXB_TAG_RT) {
        style.line_height = 0;
        style.white_space_mode = WHITE_SPACE_NOWRAP;
    }
    if (tag == LXB_TAG_SUP) style.vertical_align = VERTICAL_SUPER;
    if (tag == LXB_TAG_SUB) style.vertical_align = VERTICAL_SUB;
    if (tag == LXB_TAG_BDI) style.unicode_bidi = STYLE_UNICODE_BIDI_ISOLATE;
    if (tag == LXB_TAG_BDO)
        style.unicode_bidi = STYLE_UNICODE_BIDI_ISOLATE_OVERRIDE;
    if (tag == LXB_TAG_SUP || tag == LXB_TAG_SUB || tag == LXB_TAG_SMALL
        || tag == LXB_TAG_BIG || tag == LXB_TAG_RT) {
        /* `font-size: smaller` and `larger`: one step of a 1.2 scale. */
        int fixed = computed_style_font_size_fixed(&style);
        fixed = tag == LXB_TAG_RT ? fixed / 2
            : tag == LXB_TAG_BIG ? fixed * 6 / 5 : fixed * 5 / 6;
        fixed = style_used_font_size_fixed(fixed);
        style.font_size = style_font_size_from_fixed(
            fixed, &style.font_size_fraction);
        style.font_scale = fixed >= 13 * 64 ? 2 : 1;
    }
    return style;
}

typedef struct {
    uint32_t begin;
    uint32_t end;
} StyleRuleIndexRange;

/* Utility-class elements (atomic CSS: one rule per class) can carry more
   keyed classes than `ranges` holds. Their class buckets' rule indices are
   then merged, ascending and unique, into a caller's buffer of this many
   entries instead of scanning the whole rule range. */
#define STYLE_RULE_INDEX_LIST_CAPACITY 256u

typedef struct {
    StyleRuleIndexRange ranges[STYLE_RULE_INDEX_MAX_SOURCES];
    size_t count;
    /* The class candidates merged into the caller's buffer when the
       subject's buckets overflow `ranges`, or NULL. */
    const uint32_t *list;
    size_t list_count;
    StyleTokenBloom compound_bloom;
    const StyleWideBloom *ancestor_bloom;
    StyleWideBloom ancestor_bloom_storage;
    bool attribute_bloom_ready;
    bool ancestor_bloom_ready;
    bool ready;
} StyleRuleIndexPlan;

enum {
    STYLE_RULE_ANCESTOR_FILTER_MIN_CANDIDATES = 64,
    STYLE_RULE_ANCESTOR_FILTER_SMALL_SHEET = 128
};

static StyleTokenBloom style_match_subject_bloom(
    const StyleMatchSubject *subject)
{
    if (subject == NULL) return style_token_bloom_empty();
    StyleTokenBloom bloom = style_token_bloom_empty();
    if (subject->tag != NULL) {
        /* One token per tag: compiled numeric tags use this same canonical
           name in rule filters. Duplicating IDs saturates ancestor summaries. */
        style_token_bloom_merge(
            &bloom, style_compound_token_bloom(
                STYLE_SELECTOR_TAG, subject->tag, subject->tag_length));
    }
    if (subject->id != NULL) {
        style_token_bloom_merge(
            &bloom, style_compound_token_bloom(
                STYLE_SELECTOR_ID, subject->id, subject->id_length));
    }
    size_t at = 0;
    while (subject->classes != NULL && at < subject->classes_length) {
        while (at < subject->classes_length
               && isspace((unsigned char) subject->classes[at])) at++;
        size_t begin = at;
        while (at < subject->classes_length
               && !isspace((unsigned char) subject->classes[at])) at++;
        if (at != begin) {
            style_token_bloom_merge(
                &bloom, style_compound_token_bloom(
                    STYLE_SELECTOR_CLASS, subject->classes + begin,
                    at - begin));
        }
    }
    return bloom;
}

static bool style_subject_attribute_bloom(lxb_dom_node_t *node,
                                          StyleTokenBloom *bloom)
{
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || node->ns != LXB_NS_HTML) return false;
    StyleTokenBloom attrs = style_token_bloom_empty();
    unsigned count = 0;
    for (const lxb_dom_attr_t *attr = lxb_dom_interface_element(node)->first_attr;
         attr != NULL; attr = attr->next) {
        /* Foreign/qualified lookup and wide elements use the exact matcher. */
        if (++count > 16u || attr->node.prefix != 0
            || (attr->node.ns != 0 && attr->node.ns != LXB_NS_HTML))
            return false;
        size_t length = 0;
        const char *name = (const char *) lxb_dom_attr_local_name(
            (lxb_dom_attr_t *) attr, &length);
        if (name == NULL || length > 63u) return false;
        style_token_bloom_merge(&attrs, style_compound_token_bloom(
            STYLE_SELECTOR_ATTRIBUTE_NAME, name, length));
        size_t value_length = 0;
        const char *value = (const char *) lxb_dom_attr_value(
            (lxb_dom_attr_t *) attr, &value_length);
        /* The compiled selector cannot test an exact value this long. */
        if (value_length <= 128u)
            style_token_bloom_merge(&attrs, style_attribute_exact_bloom(
                name, length, value == NULL ? "" : value,
                value == NULL ? 0u : value_length));
    }
    style_token_bloom_merge(bloom, attrs);
    return true;
}

static size_t style_ancestor_cache_slot(const lxb_dom_node_t *node)
{
    uintptr_t key = (uintptr_t) node >> 4;
    key ^= key >> 11;
    return key & (STYLE_ANCESTOR_BLOOM_CACHE_CAPACITY - 1u);
}

static void style_match_subject_add_wide_bloom(
    StyleWideBloom *bloom, const StyleMatchSubject *subject)
{
    if (subject == NULL) return;
    if (subject->tag != NULL) {
        style_wide_bloom_add_token(
            bloom, STYLE_SELECTOR_TAG, subject->tag, subject->tag_length);
    }
    if (subject->id != NULL) {
        style_wide_bloom_add_token(
            bloom, STYLE_SELECTOR_ID, subject->id, subject->id_length);
    }
    size_t at = 0;
    while (subject->classes != NULL && at < subject->classes_length) {
        while (at < subject->classes_length
               && isspace((unsigned char) subject->classes[at])) at++;
        size_t begin = at;
        while (at < subject->classes_length
               && !isspace((unsigned char) subject->classes[at])) at++;
        if (at != begin) {
            style_wide_bloom_add_token(
                bloom, STYLE_SELECTOR_CLASS, subject->classes + begin,
                at - begin);
        }
    }
}

static const StyleWideBloom *style_match_ancestor_bloom(
    const Stylesheet *sheet, const StyleMatchSubject *subject,
    StyleWideBloom *storage)
{
    lxb_dom_node_t *at = subject == NULL || subject->node == NULL
        ? NULL : subject->node->parent;
    lxb_dom_node_t *first = at;
    StyleAncestorBloomCache *cache = sheet->resolve_scratch == NULL
        ? NULL : sheet->resolve_scratch->ancestor_bloom_cache;
    size_t first_slot = 0;
    if (cache != NULL && first != NULL) {
        first_slot = style_ancestor_cache_slot(first);
        if (cache->entries[first_slot].node == first) {
            return &cache->entries[first_slot].bloom;
        }
    }
    StyleWideBloom *out = storage;
    if (cache != NULL && first != NULL) {
        /* Invalidate before writing so an ancestor aliasing first_slot cannot
           mistake the half-built entry for a cached hit. */
        cache->entries[first_slot].node = NULL;
        out = &cache->entries[first_slot].bloom;
    }
    *out = style_wide_bloom_empty();
    size_t visits = 0;
    for (; at != NULL && visits < 64u; at = at->parent, visits++) {
        if (cache != NULL && visits != 0) {
            size_t slot = style_ancestor_cache_slot(at);
            if (cache->entries[slot].node == at) {
                style_wide_bloom_merge(out, &cache->entries[slot].bloom);
                at = NULL;
                break;
            }
        }
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        StyleMatchSubject ancestor = {0};
        style_match_subject_prepare(at, &ancestor);
        style_match_subject_add_wide_bloom(out, &ancestor);
    }
    /* Truncation must fail open: a required token may exist above the bound. */
    if (at != NULL) {
        for (size_t w = 0; w < STYLE_ANCESTOR_BLOOM_WORDS; w++) {
            out->words[w] = UINT64_MAX;
        }
    }
    /* Only enabled inside an immutable layout/cooperation scope. No DOM or
       attribute pointers survive the build; collisions merely lose a hit. */
    if (cache != NULL && first != NULL) {
        cache->entries[first_slot].node = first;
        return out;
    }
    return NULL;
}

/* The bits of the sheet's exact ancestor tokens that `subject` carries. */
static uint64_t style_subject_ancestor_token_bits(
    const struct StyleRuleAncestorTokens *tokens,
    const StyleMatchSubject *subject)
{
    uint64_t bits = 0;
    if (subject->id != NULL) {
        unsigned found = style_rule_ancestor_token_find(
            tokens, style_token_hash(STYLE_SELECTOR_ID, subject->id,
                                     subject->id_length));
        if (found != 0)
            bits |= UINT64_C(1) << (style_rule_ancestor_token_bit(found) - 1u);
    }
    size_t at = 0;
    while (subject->classes != NULL && at < subject->classes_length) {
        while (at < subject->classes_length
               && isspace((unsigned char) subject->classes[at])) at++;
        size_t begin = at;
        while (at < subject->classes_length
               && !isspace((unsigned char) subject->classes[at])) at++;
        if (at == begin) continue;
        unsigned found = style_rule_ancestor_token_find(
            tokens, style_token_hash(STYLE_SELECTOR_CLASS,
                                     subject->classes + begin, at - begin));
        if (found != 0)
            bits |= UINT64_C(1) << (style_rule_ancestor_token_bit(found) - 1u);
    }
    return bits;
}

/* Which of the sheet's exact ancestor tokens some ancestor of `node`
   carries; every bit past the walk bound (the matchers' own descendant
   walks are bounded no tighter, and a truncated answer must fail open).
   Cached per ancestor chain like the Bloom above, inside a build scope. */
static uint64_t style_ancestor_token_mask(const Stylesheet *sheet,
                                          const lxb_dom_node_t *node)
{
    const struct StyleRuleAncestorTokens *tokens = sheet->rule_ancestor_tokens;
    lxb_dom_node_t *at = node->parent;
    lxb_dom_node_t *first = at;
    StyleAncestorBloomCache *cache = sheet->resolve_scratch == NULL
        ? NULL : sheet->resolve_scratch->ancestor_bloom_cache;
    uint64_t mask = 0;
    size_t visits = 0;
    for (; at != NULL && visits < 64u; at = at->parent, visits++) {
        if (cache != NULL) {
            size_t slot = style_ancestor_cache_slot(at);
            if (cache->token_entries[slot].node == at
                && cache->token_entries[slot].stamp == tokens->stamp) {
                mask |= cache->token_entries[slot].mask;
                at = NULL;
                break;
            }
        }
        if (at->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        StyleMatchSubject ancestor = {0};
        style_match_subject_prepare(at, &ancestor);
        mask |= style_subject_ancestor_token_bits(tokens, &ancestor);
    }
    if (at != NULL) mask = UINT64_MAX;
    if (cache != NULL && first != NULL) {
        size_t slot = style_ancestor_cache_slot(first);
        cache->token_entries[slot].node = first;
        cache->token_entries[slot].mask = mask;
        cache->token_entries[slot].stamp = tokens->stamp;
    }
    return mask;
}

/* False when `candidate` names an exact ancestor token no ancestor of
   `node` carries; `mask` is computed on first need. */
static bool style_candidate_ancestor_token_possible(
    const Stylesheet *sheet, uint32_t candidate, lxb_dom_node_t *node,
    uint64_t *mask, bool *ready)
{
    if (sheet->rule_ancestor_tokens == NULL || sheet->rule_filters == NULL)
        return true;
    unsigned token = sheet->rule_filters[candidate].ancestor_token;
    if (token == 0) return true;
    if (!*ready) {
        *mask = style_ancestor_token_mask(sheet, node);
        *ready = true;
    }
    return (*mask & (UINT64_C(1) << (token - 1u))) != 0;
}

static void apply_style_rule(const Stylesheet *sheet, const StyleRule *rule,
                             ComputedStyle *style,
                             const ComputedStyle *parent,
                             lxb_dom_node_t *node);
static void apply_values(Stylesheet *sheet, ComputedStyle *style,
                         const ComputedStyle *values,
                         uint64_t mask, uint64_t mask_high,
                         const ComputedStyle *parent);
static void apply_inherited(const Stylesheet *sheet, lxb_dom_node_t *node,
                            ComputedStyle *style, const ComputedStyle *parent,
                            uint64_t inherit_mask, uint64_t mask,
                            uint64_t mask_high);
static void style_apply_all(const Stylesheet *sheet, lxb_dom_node_t *node,
                            uint16_t all, ComputedStyle *style,
                            const ComputedStyle *parent);

static uint32_t style_rule_range_lower_bound(const uint32_t *entries,
                                             uint32_t begin, uint32_t end,
                                             size_t wanted)
{
    while (begin < end) {
        uint32_t middle = begin + (end - begin) / 2u;
        if ((size_t) entries[middle] < wanted) begin = middle + 1u;
        else end = middle;
    }
    return begin;
}

static bool style_rule_add_range(StyleRuleIndexPlan *plan, uint32_t begin,
                                 uint32_t end)
{
    if (begin >= end) return true;
    for (size_t i = 0; i < plan->count; i++) {
        if (plan->ranges[i].begin == begin && plan->ranges[i].end == end) {
            return true;
        }
    }
    if (plan->count >= STYLE_RULE_INDEX_MAX_SOURCES) return false;
    plan->ranges[plan->count++] = (StyleRuleIndexRange) {
        .begin = begin,
        .end = end
    };
    return true;
}

/* The first entry of [begin, end), a tail sorted by (tree group, rule
   index), whose group is at least `group`. */
static uint32_t style_rule_tail_lower_bound(const Stylesheet *sheet,
                                            uint32_t begin, uint32_t end,
                                            uint32_t group)
{
    const uint32_t *entries = sheet->rule_index_entries;
    const uint16_t *groups = sheet->rule_index_groups;
    while (begin < end) {
        uint32_t middle = begin + (end - begin) / 2u;
        if (groups[entries[middle]] < group) begin = middle + 1u;
        else end = middle;
    }
    return begin;
}

/* The parts of the tail [begin, end) of a bucket or universal range (see
   StyleRuleIndexBucket.unscoped) whose rules may apply to the subject,
   into `parts`: the scoped rules unless `outside_scopes`, and the runs of
   the subject's tree groups, each ascending by rule index; returns how
   many. Out of line, so the planning code stays small: it runs only for
   a tail that holds grouped rules. */
__attribute__((noinline))
static size_t style_rule_grouped_tail_parts(const Stylesheet *sheet,
                                            uint32_t begin, uint32_t end,
                                            bool outside_scopes,
                                            StyleShadowGroups *groups,
                                            StyleRuleIndexRange parts[4])
{
    const uint32_t *entries = sheet->rule_index_entries;
    const uint16_t *group_of = sheet->rule_index_groups;
    uint32_t grouped = style_rule_tail_lower_bound(sheet, begin, end, 1u);
    size_t count = 0;
    if (!outside_scopes && begin < grouped)
        parts[count++] = (StyleRuleIndexRange) {.begin = begin, .end = grouped};
    if (!groups->known) style_shadow_groups_find(sheet, groups);
    for (size_t i = 0; i < 3u; i++) {
        uint32_t group = groups->group[i];
        if (group == 0) continue;
        uint32_t at = style_rule_tail_lower_bound(sheet, grouped, end, group);
        uint32_t stop = at;
        /* A run is one tree's rules of one key: a few entries. */
        while (stop < end && group_of[entries[stop]] == group) stop++;
        if (stop != at)
            parts[count++] = (StyleRuleIndexRange) {.begin = at, .end = stop};
    }
    return count;
}

/* The same for any tail; one part, or none, without grouped rules. */
static inline size_t style_rule_tail_parts(const Stylesheet *sheet,
                                           uint32_t begin, uint32_t end,
                                           bool outside_scopes,
                                           StyleShadowGroups *groups,
                                           StyleRuleIndexRange parts[4])
{
    if (begin >= end) return 0;
    if (sheet->rule_index_groups != NULL
        && sheet->rule_index_groups[sheet->rule_index_entries[end - 1u]] != 0)
        return style_rule_grouped_tail_parts(sheet, begin, end,
                                             outside_scopes, groups, parts);
    if (outside_scopes) return 0;
    parts[0] = (StyleRuleIndexRange) {.begin = begin, .end = end};
    return 1;
}

/* A bucket's or universal range's candidates: its unscoped rules and the
   parts of its tail the subject may match (style_rule_tail_parts). */
static bool style_rule_add_split_range(const Stylesheet *sheet,
                                       StyleRuleIndexPlan *plan,
                                       uint32_t begin, uint32_t unscoped,
                                       uint32_t end, bool outside_scopes,
                                       StyleShadowGroups *groups)
{
    if (!style_rule_add_range(plan, begin, unscoped)) return false;
    StyleRuleIndexRange parts[4];
    size_t count = style_rule_tail_parts(sheet, unscoped, end,
                                         outside_scopes, groups, parts);
    for (size_t i = 0; i < count; i++)
        if (!style_rule_add_range(plan, parts[i].begin, parts[i].end))
            return false;
    return true;
}

static bool style_rule_add_key_source(const Stylesheet *sheet,
                                      StyleRuleIndexPlan *plan,
                                      SelectorType type, const char *text,
                                      size_t length, PseudoElement pseudo,
                                      bool outside_scopes,
                                      StyleShadowGroups *groups)
{
    if (text == NULL || length == 0) return true;
    StyleRuleIndexBucket *bucket = style_rule_find_bucket(
        sheet, type, text, length, false, pseudo);
    if (bucket == NULL) return true;
    return style_rule_add_split_range(
        sheet, plan, bucket->first, bucket->first + bucket->unscoped,
        bucket->first + bucket->count, outside_scopes, groups);
}

static StyleMatchedRangeCacheEntry *style_matched_range_slot(
    const Stylesheet *sheet, const lxb_dom_node_t *node,
    PseudoElement pseudo, size_t start, size_t end)
{
    if (pseudo == PSEUDO_NONE) return NULL;
    StyleAncestorBloomCache *cache = sheet->resolve_scratch == NULL
        ? NULL : sheet->resolve_scratch->ancestor_bloom_cache;
    /* Container geometry changes during a build, unlike selector subjects. */
    if (cache == NULL || stylesheet_has_container_queries(sheet)
        || sheet->selector_cooperate_cancelled || end > UINT32_MAX) return NULL;
    size_t slot = (((uintptr_t) node >> 4) ^ (start * 97u)
        ^ ((unsigned) pseudo * 193u)) & (STYLE_MATCHED_RANGE_CACHE_CAPACITY - 1u);
    return &cache->matched_ranges[slot];
}

static bool style_matched_range_current(const StyleMatchedRangeCacheEntry *entry,
    const lxb_dom_node_t *node, PseudoElement pseudo, size_t start, size_t end)
{
    return entry != NULL && entry->node == node && entry->start == start
        && entry->end == end && entry->pseudo == pseudo;
}

const char style_marker_default_text[] = "";

static uint8_t style_pseudo_summary_bits(const Stylesheet *sheet)
{
    if (sheet == NULL) {
        return (uint8_t) ((1u << PSEUDO_BEFORE) | (1u << PSEUDO_AFTER)
                          | (1u << (4u + PSEUDO_BEFORE))
                          | (1u << (4u + PSEUDO_AFTER)));
    }
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    if (!sheet->pseudo_content_ready
        || sheet->pseudo_content_generation != sheet->build_generation
        || sheet->pseudo_content_rules != sheet->count) {
        uint8_t bits = 0;
        for (size_t i = 0; i < sheet->count; i++) {
            const StyleRule *rule = &sheet->rules[i];
            if (rule->pseudo == PSEUDO_MARKER) bits |= STYLE_PSEUDO_MARKER_BIT;
            if (rule->pseudo != PSEUDO_BEFORE && rule->pseudo != PSEUDO_AFTER)
                continue;
            const StyleDeclaration *declaration =
                stylesheet_rule_declaration(sheet, rule);
            if (declaration == NULL || style_declaration_may_generate(declaration))
                bits |= (uint8_t) (1u << rule->pseudo);
            if (style_declaration_may_supply_pseudo_image(sheet, declaration))
                bits |= (uint8_t) (1u << (4u + rule->pseudo));
        }
        mutable_sheet->pseudo_content_bits = bits;
        mutable_sheet->pseudo_content_generation = sheet->build_generation;
        mutable_sheet->pseudo_content_rules = sheet->count;
        mutable_sheet->pseudo_content_ready = true;
    }
    return sheet->pseudo_content_bits;
}

bool style_pseudo_may_generate(const Stylesheet *sheet, PseudoElement pseudo)
{
    if (sheet != NULL && pseudo == PSEUDO_MARKER)
        return (style_pseudo_summary_bits(sheet) & STYLE_PSEUDO_MARKER_BIT) != 0;
    if (sheet == NULL || (pseudo != PSEUDO_BEFORE && pseudo != PSEUDO_AFTER))
        return true;
    return (style_pseudo_summary_bits(sheet) & (1u << pseudo)) != 0;
}

unsigned style_auto_list_type(const lxb_dom_node_t *node)
{
    unsigned lists = 0;
    for (; node != NULL; node = node->parent) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT
            || node->ns != LXB_NS_HTML
            || (node->local_name != LXB_TAG_OL
                && node->local_name != LXB_TAG_UL
                && node->local_name != LXB_TAG_MENU
                && node->local_name != LXB_TAG_DIR)) continue;
        if (lists == 0 && node->local_name == LXB_TAG_OL)
            return LIST_STYLE_DECIMAL;
        if (lists == 0 && node->local_name != LXB_TAG_UL)
            return LIST_STYLE_DISC;
        if (++lists == 3u) return LIST_STYLE_SQUARE;
    }
    return lists == 2u ? LIST_STYLE_CIRCLE : LIST_STYLE_DISC;
}

bool style_pseudo_counts(const Stylesheet *sheet)
{
    for (size_t i = 0; i < sheet->count; i++) {
        PseudoElement pseudo = (PseudoElement) sheet->rules[i].pseudo;
        if (pseudo != PSEUDO_BEFORE && pseudo != PSEUDO_AFTER) continue;
        const StyleDeclaration *declaration =
            stylesheet_rule_declaration(sheet, &sheet->rules[i]);
        /* What is parsed only when used may hold them too. */
        if (declaration != NULL
            && (style_declaration_is_lazy(declaration)
                || style_declaration_has_deferred(declaration)
                || (declaration->mask_high
                    & (S2_COUNTER_RESET | S2_COUNTER_INCREMENT
                       | S2_COUNTER_SET)) != 0)) return true;
    }
    return false;
}

bool style_pseudo_known_absent(const Stylesheet *sheet,
    const lxb_dom_node_t *node, PseudoElement pseudo)
{
    if (sheet == NULL || node == NULL || !sheet->rule_index_ready
        || sheet->resolve_scratch == NULL
        || sheet->resolve_scratch->ancestor_bloom_cache == NULL
        || (pseudo != PSEUDO_BEFORE && pseudo != PSEUDO_AFTER)) return false;
    if (stylesheet_has_container_queries(sheet) || sheet->selector_cooperate_cancelled)
        return false;
    for (size_t phase = 0; phase < 4; phase++) {
        size_t start = sheet->cascade_starts[phase], end = sheet->cascade_ends[phase];
        if (start >= end) continue;
        const StyleMatchedRangeCacheEntry *entry =
            style_matched_range_slot(sheet, node, pseudo, start, end);
        if (!style_matched_range_current(entry, node, pseudo, start, end)) return false;
        for (size_t i = 0; i < entry->count; i++) {
            if (style_declaration_may_generate(stylesheet_rule_declaration(
                    sheet, &sheet->rules[entry->rules[i]]))) return false;
        }
    }
    return true;
}

/* Every rule index of the subject's class and attribute buckets, ascending
   and unique, into `list`; false when they do not fit. */
static bool style_rule_gather_bucket_into_list(
    const Stylesheet *sheet, const StyleRuleIndexBucket *bucket,
    bool outside_scopes, StyleShadowGroups *groups,
    uint32_t *list, size_t capacity, size_t *used)
{
    if (bucket == NULL) return true;
    StyleRuleIndexRange parts[5];
    parts[0] = (StyleRuleIndexRange) {
        .begin = bucket->first, .end = bucket->first + bucket->unscoped
    };
    size_t part_count = 1u + style_rule_tail_parts(
        sheet, bucket->first + bucket->unscoped,
        bucket->first + bucket->count, outside_scopes, groups, parts + 1);
    for (size_t part = 0; part < part_count; part++)
    for (uint32_t entry = parts[part].begin; entry < parts[part].end;
         entry++) {
        uint32_t index = sheet->rule_index_entries[entry];
        size_t slot = *used;
        while (slot != 0 && list[slot - 1] > index) slot--;
        if (slot != 0 && list[slot - 1] == index) continue;
        if (*used == capacity) return false;
        memmove(list + slot + 1, list + slot,
                (*used - slot) * sizeof(*list));
        list[slot] = index;
        (*used)++;
    }
    return true;
}

static bool style_rule_gather_class_candidates(
    const Stylesheet *sheet, const StyleMatchSubject *subject,
    PseudoElement pseudo, bool outside_scopes, StyleShadowGroups *groups,
    uint32_t *list, size_t capacity, size_t *count)
{
    size_t used = 0;
    size_t at = 0;
    while (subject->classes != NULL && at < subject->classes_length) {
        while (at < subject->classes_length
               && isspace((unsigned char) subject->classes[at])) at++;
        size_t begin = at;
        while (at < subject->classes_length
               && !isspace((unsigned char) subject->classes[at])) at++;
        if (at == begin) continue;
        StyleRuleIndexBucket *bucket = style_rule_find_bucket(
            sheet, SELECTOR_CLASS, subject->classes + begin, at - begin,
            false, pseudo);
        if (!style_rule_gather_bucket_into_list(
                sheet, bucket, outside_scopes, groups, list, capacity, &used))
            return false;
    }
    if (sheet->rule_index_has_attributes && subject->node != NULL
        && subject->node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        for (const lxb_dom_attr_t *attr =
                 lxb_dom_interface_element(subject->node)->first_attr;
             attr != NULL; attr = attr->next) {
            size_t attr_length = 0;
            const char *attr_name = (const char *) lxb_dom_attr_local_name(
                (lxb_dom_attr_t *) attr, &attr_length);
            if (attr_name == NULL || attr_length == 0) continue;
            StyleRuleIndexBucket *bucket = style_rule_find_bucket(
                sheet, SELECTOR_ATTRIBUTE, attr_name, attr_length,
                false, pseudo);
            if (!style_rule_gather_bucket_into_list(
                    sheet, bucket, outside_scopes, groups, list, capacity,
                    &used))
                return false;
        }
    }
    *count = used;
    return true;
}

static void style_rule_index_plan_reset(StyleRuleIndexPlan *plan)
{
    plan->count = 0;
    plan->list = NULL;
    plan->list_count = 0;
    plan->ancestor_bloom = NULL;
    plan->attribute_bloom_ready = false;
    plan->ancestor_bloom_ready = false;
    plan->ready = false;
}

static void style_rule_index_plan(
    const Stylesheet *sheet, const StyleMatchSubject *subject,
    PseudoElement pseudo, uint32_t *list, size_t list_capacity,
    StyleRuleIndexPlan *plan)
{
    style_rule_index_plan_reset(plan);
    bool retained = pseudo != PSEUDO_NONE;
    for (size_t phase = 0; retained && phase < 4; phase++) {
        size_t start = sheet->cascade_starts[phase], end = sheet->cascade_ends[phase];
        if (start < end && !style_matched_range_current(
                style_matched_range_slot(sheet, subject->node, pseudo, start, end),
                subject->node, pseudo, start, end)) {
            retained = false;
            break;
        }
    }
    /* A cache hit needs neither bucket merging nor bloom preparation. If a
       nested resolution evicts a range later, the unready plan safely falls
       back to the ordinary bounded rule scan. */
    if (retained) return;
    if (!sheet->rule_index_ready || sheet->rule_index_entries == NULL
        || (unsigned) pseudo >= PSEUDO_COUNT) {
        return;
    }
    /* Shadow-scoped rules are left out for an element outside every
       adopting carrier: the matcher would refuse each of them anyway. */
    bool outside = style_subject_outside_adopted_scopes(sheet, subject);
    /* The subject's tree groups, found once for every range that needs
       them. */
    StyleShadowGroups groups = {.node = subject->node};
    uint32_t universal_begin = pseudo == PSEUDO_NONE ? 0
        : sheet->rule_index_universal_ends[pseudo - 1];
    if (!style_rule_add_split_range(
            sheet, plan, universal_begin,
            sheet->rule_index_universal_unscoped_ends[pseudo],
            sheet->rule_index_universal_ends[pseudo], outside, &groups)
        || !style_rule_add_key_source(
            sheet, plan, SELECTOR_TAG, subject->tag, subject->tag_length,
            pseudo, outside, &groups)
        || !style_rule_add_key_source(
            sheet, plan, SELECTOR_ID, subject->id,
            subject->id_length, pseudo, outside, &groups)) {
        style_rule_index_plan_reset(plan);
        return;
    }
    size_t keyed_count = plan->count;
    bool overflowed = false;
    size_t at = 0;
    while (subject->classes != NULL && at < subject->classes_length) {
        while (at < subject->classes_length
               && isspace((unsigned char) subject->classes[at])) at++;
        size_t begin = at;
        while (at < subject->classes_length
               && !isspace((unsigned char) subject->classes[at])) at++;
        if (at != begin && !style_rule_add_key_source(
                sheet, plan, SELECTOR_CLASS, subject->classes + begin,
                at - begin, pseudo, outside, &groups)) {
            overflowed = true;
            break;
        }
    }
    if (!overflowed && sheet->rule_index_has_attributes
        && subject->node != NULL
        && subject->node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        for (const lxb_dom_attr_t *attr =
                 lxb_dom_interface_element(subject->node)->first_attr;
             attr != NULL; attr = attr->next) {
            size_t attr_length = 0;
            const char *attr_name = (const char *) lxb_dom_attr_local_name(
                (lxb_dom_attr_t *) attr, &attr_length);
            if (attr_name != NULL && attr_length != 0
                && !style_rule_add_key_source(
                       sheet, plan, SELECTOR_ATTRIBUTE, attr_name,
                       attr_length, pseudo, outside, &groups)) {
                overflowed = true;
                break;
            }
        }
    }
    if (overflowed) {
        /* Too many class/attribute buckets for `ranges`: merge them all into
           the caller's list, keeping the universal/tag/id ranges. */
        size_t listed = 0;
        if (list == NULL || !style_rule_gather_class_candidates(
                sheet, subject, pseudo, outside, &groups, list,
                list_capacity, &listed)) {
            style_rule_index_plan_reset(plan);
            return;
        }
        plan->count = keyed_count;
        plan->list = list;
        plan->list_count = listed;
    }
    if (plan->count == 0 && plan->list_count == 0) {
        /* Negative answers are common for pseudos. Preserve the empty rule
           set too, while still constructing inherited values on each call. */
        for (size_t phase = 0; phase < 4; phase++) {
            size_t start = sheet->cascade_starts[phase];
            size_t end = sheet->cascade_ends[phase];
            StyleMatchedRangeCacheEntry *entry =
                style_matched_range_slot(sheet, subject->node, pseudo, start, end);
            if (start < end && entry != NULL) {
                *entry = (StyleMatchedRangeCacheEntry) {
                    .node = subject->node, .start = (uint32_t) start,
                    .end = (uint32_t) end, .pseudo = (uint8_t) pseudo
                };
            }
        }
        plan->ready = true;
        return;
    }
    plan->compound_bloom = style_match_subject_bloom(subject);
    if (sheet->rule_subject_attribute_filter_active)
        plan->attribute_bloom_ready = style_subject_attribute_bloom(
            subject->node, &plan->compound_bloom);
    size_t candidate_upper_bound = plan->list_count;
    for (size_t i = 0; i < plan->count; i++) {
        size_t range_count = plan->ranges[i].end - plan->ranges[i].begin;
        if (range_count > SIZE_MAX - candidate_upper_bound) {
            candidate_upper_bound = SIZE_MAX;
            break;
        }
        candidate_upper_bound += range_count;
    }
    /* Walking the ancestor chain costs more than it saves for a sparse
       bucket on a large stylesheet. Small sheets remain enabled because the
       exact-selector work and the walk are both tightly bounded. This gate
       depends only on representation density, never on a site or selector. */
    if (sheet->rule_ancestor_filter_active
        && ((sheet->resolve_scratch != NULL
             && sheet->resolve_scratch->ancestor_bloom_cache != NULL)
            || sheet->count <= STYLE_RULE_ANCESTOR_FILTER_SMALL_SHEET
            || candidate_upper_bound
                >= STYLE_RULE_ANCESTOR_FILTER_MIN_CANDIDATES)) {
        plan->ancestor_bloom = style_match_ancestor_bloom(
            sheet, subject, &plan->ancestor_bloom_storage);
        plan->ancestor_bloom_ready = true;
    }
    plan->ready = true;
}

static void style_trace_position_match(const Stylesheet *sheet,
                                       const StyleRule *rule,
                                       lxb_dom_node_t *node)
{
    if (!STYLE_TRACE(sheet, LAYOUT)) return;
    const StyleDeclaration *declaration = stylesheet_rule_declaration(
        sheet, rule);
    if (declaration == NULL) return;
    if (style_declaration_is_lazy(declaration)) {
        (void) stylesheet_materialize_declaration(
            (Stylesheet *) sheet, rule->declaration_index,
            rule->image_source_slot);
        declaration = stylesheet_rule_declaration(sheet, rule);
    }
    if (declaration == NULL
        || (declaration->mask & S_POSITION) == 0) return;
    ComputedStyle values;
    stylesheet_declaration_values(sheet, declaration, &values);
    size_t class_length = 0;
    const char *class_name = document_attribute(node, "class",
                                                &class_length);
    if (class_name == NULL
        || strstr(class_name, "wm-fallback-layout") == NULL) return;
    fprintf(stderr,
            "style-position-match selector=%s fixed=%d out=%d relative=%d\n",
            rule->selector, values.fixed_position, values.out_of_flow,
            values.relative_position);
}

static void style_retained_note(const Stylesheet *sheet, size_t rule_index)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    if (scratch == NULL || !scratch->retained_pending_valid) return;
    if (scratch->retained_pending_count >= STYLE_RETAINED_MATCH_RULE_LIMIT
        || rule_index > UINT16_MAX) {
        scratch->retained_pending_valid = false;
        return;
    }
    scratch->retained_pending_rules[scratch->retained_pending_count++] =
        (uint16_t) rule_index;
}

typedef struct {
    uint32_t rules[128];
    uint64_t orders[128];
    size_t count;
    bool overflow;
    /* Set for the dense fallback: apply only the rules of apply_rank. */
    bool applying;
    uint8_t apply_rank;
    StyleAdoptedOrderContext adopted;
} StyleCascadeMatches;

/* A rule's place among encapsulation contexts, applied in ascending order:
   outer normal declarations come last, so they win, and inner important
   ones come last. */
static uint8_t style_rule_context_rank(const Stylesheet *sheet,
                                       const StyleRule *rule, bool contexts)
{
    unsigned context = contexts ? style_rule_shadow_context(
        sheet, rule->selector, rule->selector_length) : 1u;
    return (uint8_t) (rule->important ? context : 3u - context);
}

static void style_apply_or_collect(const Stylesheet *sheet,
    const StyleRule *rule, ComputedStyle *style, const ComputedStyle *parent,
    lxb_dom_node_t *node, StyleCascadeMatches *matches)
{
    if (matches == NULL) {
        apply_style_rule(sheet, rule, style, parent, node);
    } else if (matches->applying) {
        if (style_rule_context_rank(sheet, rule, true) == matches->apply_rank)
            apply_style_rule(sheet, rule, style, parent, node);
    } else if (matches->count < 128u) {
        size_t at = matches->count++;
        matches->rules[at] = (uint32_t) (rule - sheet->rules);
        matches->orders[at] = style_adopted_cascade_order_in(
            sheet, node, &matches->adopted, rule->order);
    } else matches->overflow = true;
}

#ifndef TILEFINCH_NO_TRACE
/* TILEFINCH_TRACE_STYLE_INDEX_VERIFY=1 (host only): every indexed query
   is checked against a full scan of the same rule range, and the process
   prints `style-index-verify queries=N mismatches=M skipped=K` at exit
   (with up to eight `style-index-verify-diff` lines). The plan's ranges,
   merged as the candidate loop merges them, must select the same matching
   rules in the same order as the scan; an empty plan must match nothing.
   Each query is matched twice: for proving equality, never for timing. */
#define STYLE_INDEX_VERIFY_MATCH_LIMIT 1024u
static int style_index_verify_state = -1;
static unsigned long long style_index_verify_queries;
static unsigned long long style_index_verify_mismatches;
static unsigned long long style_index_verify_skipped;

static void style_index_verify_report(void)
{
    fprintf(stderr, "style-index-verify queries=%llu mismatches=%llu "
            "skipped=%llu\n", style_index_verify_queries,
            style_index_verify_mismatches, style_index_verify_skipped);
}

static bool style_index_verify_enabled(void)
{
    if (style_index_verify_state < 0) {
        style_index_verify_state =
            getenv("TILEFINCH_TRACE_STYLE_INDEX_VERIFY") != NULL;
        if (style_index_verify_state) atexit(style_index_verify_report);
    }
    return style_index_verify_state != 0;
}

static bool style_index_verify_matches(const Stylesheet *sheet, size_t index,
                                       lxb_dom_node_t *node,
                                       const StyleMatchSubject *subject,
                                       PseudoElement pseudo)
{
    const StyleRule *rule = &sheet->rules[index];
    return rule->pseudo == pseudo
        && style_rule_selector_matches_subject(sheet, index, node, subject)
        && style_container_query_matches(
               sheet, rule->container_query, node, pseudo);
}

static void style_index_verify(const Stylesheet *sheet, lxb_dom_node_t *node,
                               const StyleMatchSubject *subject,
                               const StyleRuleIndexPlan *plan,
                               PseudoElement pseudo, size_t start, size_t end)
{
    if (end > sheet->count) end = sheet->count;
    uint32_t indexed[STYLE_INDEX_VERIFY_MATCH_LIMIT];
    uint32_t scanned[STYLE_INDEX_VERIFY_MATCH_LIMIT];
    size_t indexed_count = 0, scanned_count = 0;
    bool overflow = false, unsorted = false;
    /* The candidate loop's merge: the smallest next index of any source. */
    size_t sources = plan->count + (plan->list_count != 0);
    uint32_t at[STYLE_RULE_INDEX_MAX_SOURCES + 1u];
    for (size_t i = 0; i < sources; i++) {
        bool listed = i == plan->count;
        const uint32_t *entries = listed ? plan->list
                                         : sheet->rule_index_entries;
        uint32_t begin = listed ? 0 : plan->ranges[i].begin;
        uint32_t stop = listed ? (uint32_t) plan->list_count
                               : plan->ranges[i].end;
        for (uint32_t k = begin; k + 1u < stop; k++)
            if (entries[k] >= entries[k + 1u]) unsorted = true;
        at[i] = begin;
    }
    uint32_t previous = STYLE_RULE_INDEX_EMPTY;
    for (;;) {
        uint32_t candidate = STYLE_RULE_INDEX_EMPTY;
        for (size_t i = 0; i < sources; i++) {
            bool listed = i == plan->count;
            const uint32_t *entries = listed ? plan->list
                                             : sheet->rule_index_entries;
            uint32_t stop = listed ? (uint32_t) plan->list_count
                                   : plan->ranges[i].end;
            while (at[i] < stop && entries[at[i]] < start) at[i]++;
            if (at[i] < stop && entries[at[i]] < end
                && (candidate == STYLE_RULE_INDEX_EMPTY
                    || entries[at[i]] < candidate))
                candidate = entries[at[i]];
        }
        if (candidate == STYLE_RULE_INDEX_EMPTY) break;
        for (size_t i = 0; i < sources; i++) {
            bool listed = i == plan->count;
            const uint32_t *entries = listed ? plan->list
                                             : sheet->rule_index_entries;
            uint32_t stop = listed ? (uint32_t) plan->list_count
                                   : plan->ranges[i].end;
            while (at[i] < stop && entries[at[i]] == candidate) at[i]++;
        }
        if (candidate == previous) continue;
        previous = candidate;
        if (!style_index_verify_matches(sheet, candidate, node, subject,
                                        pseudo)) continue;
        if (indexed_count == STYLE_INDEX_VERIFY_MATCH_LIMIT) overflow = true;
        else indexed[indexed_count++] = candidate;
    }
    for (size_t i = start; i < end; i++) {
        if (!style_index_verify_matches(sheet, i, node, subject, pseudo))
            continue;
        if (scanned_count == STYLE_INDEX_VERIFY_MATCH_LIMIT) overflow = true;
        else scanned[scanned_count++] = (uint32_t) i;
    }
    if (sheet->selector_cooperate_cancelled || overflow) {
        style_index_verify_skipped++;
        return;
    }
    style_index_verify_queries++;
    bool same = !unsorted && indexed_count == scanned_count
        && memcmp(indexed, scanned, indexed_count * sizeof(*indexed)) == 0;
    if (same) return;
    if (style_index_verify_mismatches++ >= 8u) return;
    size_t first = 0;
    while (first < indexed_count && first < scanned_count
           && indexed[first] == scanned[first]) first++;
    uint32_t rule = first < scanned_count ? scanned[first]
        : first < indexed_count ? indexed[first] : STYLE_RULE_INDEX_EMPTY;
    const StyleRule *differing = rule < sheet->count ? &sheet->rules[rule]
                                                     : NULL;
    fprintf(stderr, "style-index-verify-diff pseudo=%d indexed=%zu "
            "scanned=%zu unsorted=%d ranges=%zu listed=%zu rule=%u "
            "selector=%.*s\n", (int) pseudo, indexed_count, scanned_count,
            unsorted ? 1 : 0, plan->count, plan->list_count, (unsigned) rule,
            differing == NULL ? 0 : (int) differing->selector_length,
            differing == NULL ? "" : differing->selector);
}
#endif

static void style_apply_matching_ordered_range(const Stylesheet *sheet,
                                       const ComputedStyle *parent,
                                       lxb_dom_node_t *node,
                                       const StyleMatchSubject *subject,
                                       const StyleRuleIndexPlan *plan,
                                       PseudoElement pseudo,
                                       size_t start, size_t end,
                                       ComputedStyle *style,
                                       bool trace_position,
                                       const StyleRetainedMatchEntry *retained_entry,
                                       bool record,
                                       StyleCascadeMatches *collected)
{
    if (sheet == NULL || start >= end) return;
    if (retained_entry != NULL) {
        /* Selector answers are exact under the same DOM/cascade. Container
           admission is not retained: geometry may change between passes. */
        for (size_t i = 0; i < retained_entry->count; i++) {
            size_t index = retained_entry->rules[i];
            if (index < start || index >= end || index >= sheet->count) continue;
            const StyleRule *rule = &sheet->rules[index];
            if (!style_container_query_matches(
                    sheet, rule->container_query, node, pseudo)) continue;
            if (trace_position) style_trace_position_match(sheet, rule, node);
            style_apply_or_collect(sheet, rule, style, parent, node, collected);
        }
        return;
    }
#ifndef TILEFINCH_NO_TRACE
    if (plan != NULL && plan->ready && style_index_verify_enabled())
        style_index_verify(sheet, node, subject, plan, pseudo, start, end);
#endif
    if (plan != NULL && plan->ready && plan->count == 0
        && plan->list_count == 0) return;
    /* Diagnostics counters only; the match result never depends on them. */
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    /* Container geometry can change during a build. Do not memoize its
       admission, or publish partial results after a cooperative cancel. */
    StyleMatchedRangeCacheEntry *retained =
        style_matched_range_slot(sheet, node, pseudo, start, end);
    StyleMatchedRangeCacheEntry matches = {0};
    if (retained != NULL) {
        if (style_matched_range_current(retained, node, pseudo, start, end)) {
            matches = *retained;
            for (size_t i = 0; i < matches.count; i++) {
                const StyleRule *rule = &sheet->rules[matches.rules[i]];
                if (trace_position) style_trace_position_match(sheet, rule, node);
                style_apply_or_collect(sheet, rule, style, parent, node, collected);
                if (record) style_retained_note(sheet, matches.rules[i]);
            }
            return;
        }
        matches.node = node;
        matches.start = (uint32_t) start;
        matches.end = (uint32_t) end;
        matches.pseudo = (uint8_t) pseudo;
    }
    mutable_sheet->rule_index_queries++;
    TILEFINCH_WORK_ADD(style_rule_queries, 1);
    StyleRuleIndexSource sources[STYLE_RULE_INDEX_MAX_SOURCES + 1u];
    size_t source_count = plan != NULL && plan->ready
        ? plan->count + (plan->list_count != 0) : 0;
    if (source_count == 0) {
        mutable_sheet->rule_index_fallbacks++;
        mutable_sheet->rule_index_candidates += end - start;
        TILEFINCH_WORK_ADD(style_rule_candidates, end - start);
        for (size_t i = start; i < end; i++) {
            const StyleRule *rule = &sheet->rules[i];
            if (rule->pseudo != pseudo) continue;
            if (record) {
                if (!rule_fast_matches(sheet, rule, subject)
                    || !style_rule_selector_matches_subject(
                        sheet, i, node, subject)) continue;
                /* Keep inactive conditions too: a later resize can activate
                   this rule without changing its selector answer. */
                style_retained_note(sheet, i);
                if (!style_container_query_matches(
                        sheet, rule->container_query, node, pseudo)) continue;
            } else if (!rule_matches(sheet, i, rule, node, subject)) continue;
            if (trace_position) style_trace_position_match(sheet, rule, node);
            style_apply_or_collect(sheet, rule, style, parent, node, collected);
            if (retained != NULL) {
                if (matches.count < STYLE_MATCHED_RANGE_RULE_LIMIT)
                    matches.rules[matches.count++] = (uint32_t) i;
                else retained = NULL;
            }
        }
        if (retained != NULL && !sheet->selector_cooperate_cancelled)
            *retained = matches;
        return;
    }
    for (size_t i = 0; i < plan->count; i++) {
        sources[i] = (StyleRuleIndexSource) {
            .entries = sheet->rule_index_entries,
            .at = style_rule_range_lower_bound(
                sheet->rule_index_entries, plan->ranges[i].begin,
                plan->ranges[i].end, start),
            .end = plan->ranges[i].end
        };
    }
    if (plan->list_count != 0) {
        sources[plan->count] = (StyleRuleIndexSource) {
            .entries = plan->list,
            .at = style_rule_range_lower_bound(
                plan->list, 0, (uint32_t) plan->list_count, start),
            .end = (uint32_t) plan->list_count
        };
    }

    uint32_t previous = STYLE_RULE_INDEX_EMPTY;
    const StyleWideBloom *ancestor_bloom = !plan->ancestor_bloom_ready ? NULL
        : (plan->ancestor_bloom != NULL
            ? plan->ancestor_bloom : &plan->ancestor_bloom_storage);
    bool is_root = subject->tag_id == LXB_TAG_HTML
        || (subject->tag != NULL
            && span_equal(subject->tag, subject->tag_length, "html"));
    int has_focus = -1;
    int is_host = -1;
    int attribute_bits = -1;
    uint64_t ancestor_tokens = 0;
    bool ancestor_tokens_ready = false;
    for (;;) {
        uint32_t candidate = STYLE_RULE_INDEX_EMPTY;
        for (size_t i = 0; i < source_count; i++) {
            if (sources[i].at >= sources[i].end) continue;
            uint32_t index = sources[i].entries[sources[i].at];
            if ((size_t) index >= end) continue;
            if (candidate == STYLE_RULE_INDEX_EMPTY || index < candidate) {
                candidate = index;
            }
        }
        if (candidate == STYLE_RULE_INDEX_EMPTY) break;
        for (size_t i = 0; i < source_count; i++) {
            while (sources[i].at < sources[i].end
                   && sources[i].entries[sources[i].at] == candidate) {
                sources[i].at++;
            }
        }
        if (candidate == previous || (size_t) candidate < start
            || (size_t) candidate >= end || candidate >= sheet->count) {
            previous = candidate;
            continue;
        }
        previous = candidate;
        mutable_sheet->rule_index_candidates++;
        TILEFINCH_WORK_ADD(style_rule_candidates, 1);
        const StyleRuleFilter *filter = sheet->rule_filters == NULL ? NULL
            : &sheet->rule_filters[candidate];
        if (filter != NULL) {
            if (filter->requires_root && !is_root) continue;
            if (filter->requires_focus) {
                if (has_focus < 0)
                    has_focus = style_node_has_focus_marker(node) ? 1 : 0;
                if (!has_focus) continue;
            }
            if (filter->requires_host) {
                if (is_host < 0)
                    is_host = document_shadow_carrier_of_host(node) != NULL
                        ? 1 : 0;
                if (!is_host) continue;
            }
            uint8_t alternatives = filter->attribute_alternatives;
            if (alternatives != 0) {
                if (attribute_bits < 0)
                    attribute_bits = style_subject_attribute_bits(node);
                if (!(alternatives & attribute_bits)) continue;
            }
            if ((!filter->subject_attributes || plan->attribute_bloom_ready)
                && style_token_bloom_missing(filter->compound,
                                             plan->compound_bloom)) {
#ifndef TILEFINCH_NO_TRACE
                mutable_sheet->rule_compound_filter_rejections++;
#endif
                continue;
            }
            if ((ancestor_bloom != NULL
                 && style_ancestor_filter_missing(filter->ancestors,
                                                  ancestor_bloom))
                || !style_candidate_ancestor_token_possible(
                       sheet, candidate, node, &ancestor_tokens,
                       &ancestor_tokens_ready)) {
#ifndef TILEFINCH_NO_TRACE
                mutable_sheet->rule_ancestor_filter_rejections++;
#endif
                continue;
            }
        }
        const StyleRule *rule = &sheet->rules[candidate];
        /* Every indexed rule came either from the universal range or from a
           tag/id/class bucket already selected for this subject. Repeating
           rule_fast_matches here only rescans the element's class list. */
        if (rule->pseudo != pseudo) continue;
        if (record) {
            if (!style_rule_selector_matches_subject(
                    sheet, candidate, node, subject)) continue;
            style_retained_note(sheet, candidate);
            if (!style_container_query_matches(
                    sheet, rule->container_query, node, pseudo)) continue;
        } else if (!style_rule_selector_matches_subject(
                sheet, candidate, node, subject)
            || !style_container_query_matches(
                sheet, rule->container_query, node, pseudo)) continue;
        if (trace_position) style_trace_position_match(sheet, rule, node);
        style_apply_or_collect(sheet, rule, style, parent, node, collected);
        if (retained != NULL) {
            if (matches.count < STYLE_MATCHED_RANGE_RULE_LIMIT)
                matches.rules[matches.count++] = candidate;
            else retained = NULL;
        }
    }
    if (retained != NULL && !sheet->selector_cooperate_cancelled)
        *retained = matches;
}

/* Rules are stored once, globally sorted. Only roots whose list differs
   need this path: reorder contiguous source spans inside equal-priority
   groups, never across specificity, origin, importance or layer. The
   existing matcher/retained lists still visit each candidate once. */
static bool style_rules_same_priority(const StyleRule *a, const StyleRule *b)
{
    return a->origin == b->origin && a->important == b->important
        && a->specificity == b->specificity
        && (a->layer == b->layer
            || (a->layer != UINT16_MAX && b->layer != UINT16_MAX
                && (a->layer >> 8) == (b->layer >> 8)));
}

/* A shadow host meets its own tree's :host rules, a host's light child its
   parent's ::slotted() rules, and a part the ::part() rules of the trees
   outside, beside the rules of the tree it lives in; the cascade orders
   those contexts before specificity. */
static bool style_node_meets_shadow_contexts(const Stylesheet *sheet,
                                             const lxb_dom_node_t *node)
{
    if (sheet == NULL || node == NULL
        || (sheet->scopes.shadow_scope_count == 0
            && sheet->scopes.adopted_source_count == 0)) return false;
    if (document_shadow_carrier_of_host(node) != NULL) return true;
    if (style_node_is_part(sheet, node)) return true;
    const lxb_dom_node_t *host = node->parent;
    if (host == NULL) return false;
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    const StyleClassTokenCache *tokens = sheet->class_tokens;
    bool memo = scratch != NULL && tokens != NULL
        && scratch->class_tokens_depth != 0;
    if (memo && scratch->shadow_parent_node == host
        && scratch->shadow_parent_tokens_scope == tokens->scope)
        return scratch->shadow_parent_is_host;
    bool hosts = document_shadow_carrier_of_host(host) != NULL;
    if (memo) {
        scratch->shadow_parent_node = host;
        scratch->shadow_parent_tokens_scope = tokens->scope;
        scratch->shadow_parent_is_host = hosts;
    }
    return hosts;
}

/* Applies [start, end) in this root's sheet order through bounded source
   spans inside each equal-priority group. only_rank, when set, limits it to
   one encapsulation context. */
static void style_apply_source_spans(const Stylesheet *sheet,
                                     const ComputedStyle *parent,
                                     lxb_dom_node_t *node,
                                     const StyleMatchSubject *subject,
                                     const StyleRuleIndexPlan *plan,
                                     PseudoElement pseudo,
                                     size_t start, size_t end,
                                     ComputedStyle *style,
                                     const StyleRetainedMatchEntry *retained_entry,
                                     StyleCascadeMatches *only_rank)
{
    while (start < end) {
        const StyleRule *first = &sheet->rules[start];
        size_t stop = start + 1u;
        while (stop < end) {
            const StyleRule *next = &sheet->rules[stop];
            if (!style_rules_same_priority(next, first)) break;
            stop++;
        }
        struct { size_t begin, end; uint64_t order; } spans[65];
        size_t count = 0;
        bool overflow = false;
        for (size_t at = start; at < stop;) {
            uint64_t source = style_adopted_source_bit(sheet,
                                                       sheet->rules[at].order);
            size_t next = at + 1u;
            while (next < stop && source == style_adopted_source_bit(
                    sheet, sheet->rules[next].order)) next++;
            if (count == sizeof(spans) / sizeof(spans[0])) {
                overflow = true;
                break;
            }
            spans[count].begin = at;
            spans[count].end = next;
            spans[count].order = style_adopted_cascade_order(
                sheet, node, sheet->rules[at].order);
            count++;
            at = next;
        }
        /* Valid sorted groups fit the source bound. If an inconsistent
           order ever violates it, apply this whole group in global order;
           no rule has been applied from this group yet. */
        if (overflow) {
            style_apply_matching_ordered_range(sheet, parent, node, subject,
                plan, pseudo, start, stop, style, false,
                retained_entry, false, only_rank);
            start = stop;
            continue;
        }
        for (size_t i = 1; i < count; i++) {
            size_t j = i;
            while (j != 0 && spans[j].order < spans[j - 1u].order) {
                size_t begin = spans[j].begin, finish = spans[j].end;
                uint64_t order = spans[j].order;
                spans[j] = spans[j - 1u];
                spans[j - 1u].begin = begin;
                spans[j - 1u].end = finish;
                spans[j - 1u].order = order;
                j--;
            }
        }
        for (size_t i = 0; i < count; i++)
            style_apply_matching_ordered_range(sheet, parent, node, subject,
                plan, pseudo, spans[i].begin, spans[i].end, style,
                false, retained_entry, false, only_rank);
        start = stop;
    }
}

/* An element's own important declarations belong to the tree it lives in, so
   they follow that tree's important rules and precede those of an inner
   context: the element's own :host and its parent's ::slotted() (rank > 0). */
typedef struct {
    const ComputedStyle *values;
    uint64_t mask;
    uint64_t mask_high;
    uint64_t inherit;
    uint16_t all;
} StyleInlineImportant;

static void style_apply_inline_important(const Stylesheet *sheet,
                                         lxb_dom_node_t *node,
                                         const StyleInlineImportant *important,
                                         ComputedStyle *style,
                                         const ComputedStyle *parent)
{
    if (important == NULL) return;
    if (important->all != 0)
        style_apply_all(sheet, node, important->all, style, parent);
    apply_values((Stylesheet *) sheet, style, important->values,
                 important->mask, important->mask_high, parent);
    if (important->mask & S_FONT_FAMILY) style->font_family_inline = true;
    apply_inherited(sheet, node, style, parent, important->inherit,
                    important->mask, important->mask_high);
}

static void style_apply_matching_range(const Stylesheet *sheet,
                                       const ComputedStyle *parent,
                                       lxb_dom_node_t *node,
                                       const StyleMatchSubject *subject,
                                       const StyleRuleIndexPlan *plan,
                                       PseudoElement pseudo,
                                       size_t start, size_t end,
                                       ComputedStyle *style,
                                       bool trace_position,
                                       const StyleRetainedMatchEntry *retained_entry,
                                       bool record,
                                       bool contexts,
                                       const StyleInlineImportant *inline_important)
{
    if (sheet == NULL || (!sheet->scopes.adopted_order_varies && !contexts)) {
        style_apply_matching_ordered_range(sheet, parent, node, subject, plan,
            pseudo, start, end, style, trace_position, retained_entry, record, NULL);
        style_apply_inline_important(sheet, node, inline_important, style,
                                     parent);
        return;
    }
    StyleCascadeMatches collected = {0};
    style_apply_matching_ordered_range(sheet, parent, node, subject, plan,
        pseudo, start, end, style, trace_position, retained_entry, record,
        &collected);
    if (!collected.overflow) {
        /* Sort only actual matches, preserving the index and retained fast
           paths: first by context, then equal-priority matches by this
           root's sheet order. Both passes are stable. */
        uint8_t rank[128];
        for (size_t i = 0; i < collected.count; i++) {
            rank[i] = style_rule_context_rank(
                sheet, &sheet->rules[collected.rules[i]], contexts);
        }
        for (size_t i = 1; i < collected.count; i++) {
            size_t j = i;
            while (j != 0 && (rank[j] < rank[j - 1u]
                || (rank[j] == rank[j - 1u]
                    && sheet->scopes.adopted_order_varies
                    && style_rules_same_priority(
                        &sheet->rules[collected.rules[j]],
                        &sheet->rules[collected.rules[j - 1u]])
                    && collected.orders[j] < collected.orders[j - 1u]))) {
                uint32_t rule = collected.rules[j];
                uint64_t order = collected.orders[j];
                uint8_t context = rank[j];
                collected.rules[j] = collected.rules[j - 1u];
                collected.orders[j] = collected.orders[j - 1u];
                rank[j] = rank[j - 1u];
                collected.rules[j - 1u] = rule;
                collected.orders[j - 1u] = order;
                rank[j - 1u] = context;
                j--;
            }
        }
        for (size_t i = 0; i < collected.count; i++) {
            /* The style attribute belongs to the element's own tree. */
            if (rank[i] > 1u) {
                style_apply_inline_important(
                    sheet, node, inline_important, style, parent);
                inline_important = NULL;
            }
            apply_style_rule(sheet, &sheet->rules[collected.rules[i]], style,
                             parent, node);
        }
        style_apply_inline_important(sheet, node, inline_important, style,
                                     parent);
        return;
    }
    /* An exceptionally dense match set uses bounded source spans instead.
       The collection pass applied nothing, and traced and recorded each match
       once. Each context rank gets its own walk over the spans, so the order
       is the one the sort above gives: at most four selector passes, only
       for an element that meets shadow contexts. */
    collected.applying = true;
    for (uint8_t rank = 0; rank < (contexts ? 4u : 1u); rank++) {
        collected.apply_rank = rank;
        style_apply_source_spans(sheet, parent, node, subject, plan, pseudo,
            start, end, style, retained_entry,
            contexts ? &collected : NULL);
        if (rank == (contexts ? 1u : 0u))
            style_apply_inline_important(sheet, node, inline_important, style,
                                     parent);
    }
}

/* Drops the look of text lines set so far, unless `values` brings its own. */
static TILEFINCH_OUT_OF_LINE void style_reset_text_lines(
    Stylesheet *sheet, ComputedStyle *style, const ComputedStyle *values)
{
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    const StylePaintStack *incoming = values == NULL
        ? NULL : stylesheet_paint_stack(
              sheet, computed_style_paint_stack_id(values));
    if (paint == NULL
        || (paint->text_decoration_color | paint->text_decoration_width
            | paint->text_decoration_style) == 0) return;
    StylePaintStack stack = *paint;
    style_paint_clear_text_decoration(&stack);
    if (incoming != NULL) {
        stack.text_decoration_argb = incoming->text_decoration_argb;
        stack.text_decoration_color = incoming->text_decoration_color;
        stack.text_decoration_width = incoming->text_decoration_width;
        stack.text_decoration_style = incoming->text_decoration_style;
    }
    (void) style_apply_paint_stack(sheet, style, &stack, NULL);
}

static void apply_paint_values(Stylesheet *sheet, ComputedStyle *style,
                               const ComputedStyle *values,
                               uint64_t mask, uint64_t mask_high)
{
    uint64_t paint_high = S2_BACKGROUND_BOX
        | S2_BACKGROUND_POSITION | S2_BACKGROUND_REPEAT
        | S2_MASK_POSITION | S2_MASK_REPEAT | S2_MASK_SIZE
        | S2_BOX_SHADOW | S2_FILTER;
    if ((mask & (S_BACKGROUND_IMAGE | S_MASK_IMAGE | S_BACKGROUND_SIZE
                 | S_TRANSFORM)) == 0
        && (mask_high & paint_high) == 0) {
        return;
    }
    const StylePaintStack *current = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    const StylePaintStack *incoming = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(values));
    StylePaintStack compact;
    if (incoming == NULL) {
        if ((mask & S_MASK_IMAGE) != 0) style->mask_image = NULL;
        if ((mask & (S_BACKGROUND_IMAGE | S_TRANSFORM)) == 0
            && (mask_high & (S2_BOX_SHADOW | S2_FILTER
                             | S2_BACKGROUND_REPEAT)) == 0
            && current == NULL) return;
        compact = style_paint_stack_copy(sheet, values);
        incoming = &compact;
    }
    StylePaintStack merged = style_paint_stack_copy(sheet, style);
    if ((mask & S_TRANSFORM) != 0) {
        memset(merged.turn, 0, sizeof(merged.turn));
        memset(merged.turn_shift, 0, sizeof(merged.turn_shift));
        merged.components &= (uint8_t) ~STYLE_PAINT_COMPONENT_TURN;
        if (incoming != NULL
            && (incoming->components & STYLE_PAINT_COMPONENT_TURN) != 0) {
            memcpy(merged.turn, incoming->turn, sizeof(merged.turn));
            memcpy(merged.turn_shift, incoming->turn_shift,
                   sizeof(merged.turn_shift));
            merged.components |= STYLE_PAINT_COMPONENT_TURN;
        }
    }
    if ((mask_high & S2_FILTER) != 0) {
        if (incoming == NULL)
            memset(merged.filter_ops, 0, sizeof(merged.filter_ops));
        else
            memcpy(merged.filter_ops, incoming->filter_ops,
                   sizeof(merged.filter_ops));
        merged.drop_shadow = incoming == NULL
            ? (StyleBoxShadow) {0} : incoming->drop_shadow;
    }
    unsigned background = 0, masked = 0;
    if ((mask & S_BACKGROUND_IMAGE) != 0) {
        background |= STYLE_LAYER_BIT(STYLE_LAYER_IMAGE);
        merged.components = (uint8_t) (
            (merged.components & ~STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE)
            | (incoming->components & STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE));
    }
    if ((mask & S_BACKGROUND_SIZE) != 0)
        background |= STYLE_LAYER_BIT(STYLE_LAYER_SIZE);
    if ((mask_high & S2_BACKGROUND_POSITION) != 0)
        background |= STYLE_LAYER_POSITION;
    if ((mask_high & S2_BACKGROUND_REPEAT) != 0)
        background |= STYLE_LAYER_BIT(STYLE_LAYER_REPEAT);
    /* Only the shorthand declares all of these at once; it resets the boxes
       with them. */
    if (background == STYLE_LAYER_BIT(STYLE_LAYER_ORIGIN) - 1u
        && (mask & S_BACKGROUND) != 0 && (mask_high & S2_BACKGROUND_BOX) != 0)
        background |= STYLE_LAYER_BOXES;
    if ((mask & S_MASK_IMAGE) != 0) {
        masked |= STYLE_LAYER_BIT(STYLE_LAYER_IMAGE);
        merged.components |= STYLE_PAINT_COMPONENT_MASK_IMAGE;
        style->mask_image = style_paint_layer(&incoming->masks, 0)->image;
    }
    if ((mask_high & S2_MASK_SIZE) != 0)
        masked |= STYLE_LAYER_BIT(STYLE_LAYER_SIZE);
    if ((mask_high & S2_MASK_POSITION) != 0) masked |= STYLE_LAYER_POSITION;
    if ((mask_high & S2_MASK_REPEAT) != 0)
        masked |= STYLE_LAYER_BIT(STYLE_LAYER_REPEAT);
    if (masked == STYLE_LAYER_BIT(STYLE_LAYER_ORIGIN) - 1u)
        masked |= STYLE_LAYER_BOXES;
    for (unsigned i = STYLE_LAYER_ORIGIN;
         (mask_high & S2_BACKGROUND_BOX) != 0
         && i < STYLE_LAYER_PROPERTY_COUNT; i++) {
        if (incoming->backgrounds.given[i] != 0)
            background |= STYLE_LAYER_BIT(i);
        if (incoming->masks.given[i] != 0) masked |= STYLE_LAYER_BIT(i);
    }
    if (background != 0) {
        style_layers_take(sheet, &merged.backgrounds, &incoming->backgrounds,
                          background, true);
        merged.components &= (uint8_t) ~STYLE_PAINT_COMPONENT_BACKGROUND_BOX;
        for (unsigned i = STYLE_LAYER_ORIGIN; i < STYLE_LAYER_PROPERTY_COUNT;
             i++)
            if (merged.backgrounds.given[i] != 0)
                merged.components |= STYLE_PAINT_COMPONENT_BACKGROUND_BOX;
    }
    if (masked != 0)
        style_layers_take(sheet, &merged.masks, &incoming->masks, masked,
                          false);
    if (incoming != NULL && (mask_high & S2_BACKGROUND_BOX) != 0) {
        if ((incoming->components
             & STYLE_PAINT_COMPONENT_TABLE_SPACING) != 0) {
            merged.table_spacing_x = incoming->table_spacing_x;
            merged.table_spacing_y = incoming->table_spacing_y;
            merged.components |= STYLE_PAINT_COMPONENT_TABLE_SPACING;
        }
        if ((incoming->components
             & STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN) != 0) {
            merged.transform_origin_x = incoming->transform_origin_x;
            merged.transform_origin_y = incoming->transform_origin_y;
            merged.components |= STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN;
        }
        if ((incoming->components
             & STYLE_PAINT_COMPONENT_TEXT_SHADOW) != 0) {
            merged.text_shadows = incoming->text_shadows;
            merged.text_shadow_count = incoming->text_shadow_count;
            merged.components |= STYLE_PAINT_COMPONENT_TEXT_SHADOW;
        }
        if (incoming->text_stroke_width != 0)
            merged.text_stroke_width = incoming->text_stroke_width;
        if (incoming->text_stroke_color != STYLE_TEXT_STROKE_COLOR_UNSET) {
            merged.text_stroke_color = incoming->text_stroke_color;
            merged.text_stroke_argb = incoming->text_stroke_argb;
        }
        if (incoming->text_fill != STYLE_TEXT_FILL_UNSET)
            merged.text_fill = incoming->text_fill;
        if (merged.text_decoration_inherited != 0
            && (incoming->text_decoration_color != 0
                || incoming->text_decoration_width != 0
                || incoming->text_decoration_style != 0))
            style_paint_clear_text_decoration(&merged);
        if (incoming->text_decoration_color != 0) {
            merged.text_decoration_color = incoming->text_decoration_color;
            merged.text_decoration_argb = incoming->text_decoration_argb;
        }
        if (incoming->text_decoration_width != 0)
            merged.text_decoration_width = incoming->text_decoration_width;
        if (incoming->text_decoration_style != 0)
            merged.text_decoration_style = incoming->text_decoration_style;
    }
    if ((mask_high & S2_BOX_SHADOW) != 0) {
        merged.box_shadows = NULL;
        merged.box_shadow_count = 0;
        if (incoming != NULL
            && (incoming->components
                & STYLE_PAINT_COMPONENT_BOX_SHADOW) != 0) {
            merged.box_shadows = incoming->box_shadows;
            merged.box_shadow_count = incoming->box_shadow_count;
        }
        merged.components |= STYLE_PAINT_COMPONENT_BOX_SHADOW;
    }
    (void) style_apply_paint_stack(sheet, style, &merged, NULL);
}

/* The marks the declarations set, those they set to none included. */
static __attribute__((noinline)) void apply_marks(
    const Stylesheet *sheet, ComputedStyle *style,
    const ComputedStyle *values, uint64_t mask, uint64_t mask_high)
{
    unsigned which = 0;
    if (mask & S_LIST_STYLE) which |= 1u << STYLE_MARK_LIST_TYPE;
    if (mask_high & S2_LIST_STYLE_IMAGE) which |= 1u << STYLE_MARK_LIST_IMAGE;
    if (mask_high & S2_COUNTER_RESET) which |= 1u << STYLE_MARK_COUNTER_RESET;
    if (mask_high & S2_COUNTER_INCREMENT)
        which |= 1u << STYLE_MARK_COUNTER_INCREMENT;
    if (mask_high & S2_COUNTER_SET) which |= 1u << STYLE_MARK_COUNTER_SET;
    if (which != 0) style_take_marks(sheet, style, values, which);
}

static void apply_values(Stylesheet *sheet, ComputedStyle *style,
                         const ComputedStyle *values,
                         uint64_t mask, uint64_t mask_high,
                         const ComputedStyle *parent)
{
    apply_paint_values(sheet, style, values, mask, mask_high);
    if (mask & S_DISPLAY) {
        style->display = values->display;
        style->list_item = values->list_item;
    }
    if (mask & S_COLOR) {
        style->color = values->color;
        style->color_alpha = values->color_alpha;
    }
    if (mask & S_BACKGROUND) {
        style->background = values->background;
        style->background_alpha = values->background_alpha;
        style->has_background = values->has_background;
        style->background_current_color = values->background_current_color;
    }
    if (mask & S_BACKGROUND_IMAGE) {
        /* Gradient payloads travel through the shared paint stack. */
        style->background_image = values->background_image;
        style->background_image_kind = values->background_image_kind;
    }
    if (mask & S_BACKGROUND_SIZE) {
        style->background_fit = values->background_fit;
        style->background_width = values->background_width;
        style->background_height = values->background_height;
        const uint8_t size_flags = STYLE_BACKGROUND_SIZE_EXPLICIT
            | STYLE_BACKGROUND_WIDTH_AUTO | STYLE_BACKGROUND_HEIGHT_AUTO
            | STYLE_BACKGROUND_WIDTH_PERCENT | STYLE_BACKGROUND_HEIGHT_PERCENT;
        style->background_size_flags = (uint8_t) (
            (style->background_size_flags & ~size_flags)
            | (values->background_size_flags & size_flags));
    }
    if (mask & S_OBJECT_FIT) style->object_fit = values->object_fit;
    if (mask_high & S2_OBJECT_POSITION) {
        style->object_position_x = values->object_position_x;
        style->object_position_y = values->object_position_y;
    }
    if (mask & S_FONT_SCALE) {
        style->font_scale = values->font_scale;
        style->font_size = values->font_size;
        style->font_size_fraction = values->font_size_fraction;
        style->font_size_unit = values->font_size_unit;
        /* A size relative to the parent's is as absolute as that is. */
        style->font_size_absolute =
            values->font_size_unit == FONT_SIZE_UNIT_PERCENT
            || values->font_size_unit == FONT_SIZE_UNIT_EM
            ? parent != NULL && parent->font_size_absolute
            : values->font_size_absolute;
    }
    if (mask & S_FONT_FAMILY) {
        style->font_family = values->font_family;
        style->font_family_inline = false;
        style->font_monospace = values->font_monospace;
    }
    if (mask & S_FONT_WEIGHT) {
        style->font_weight = values->font_weight;
        style->font_bold = values->font_bold;
    }
    if (mask & S_FONT_STYLE) style->font_italic = values->font_italic;
    if (mask & S_VERTICAL_ALIGN) {
        style->vertical_align = values->vertical_align;
        style->vertical_raise = values->vertical_raise;
    }
    if (mask & S_WORD_SPACING) style->word_spacing = values->word_spacing;
    if (mask & S_LETTER_SPACING) {
        style->letter_spacing_fixed = values->letter_spacing_fixed;
    }
    if (mask & S_LINE_HEIGHT) {
        style->line_height = values->line_height;
        style->line_height_factor = 0;
    }
    if (mask & S_TEXT_ALIGN) {
        if (values->text_align_last != 0)
            style->text_align_last =
                values->text_align_last == TEXT_ALIGN_MATCH_PARENT + 1u
                ? 0 : values->text_align_last;
        if (values->text_align != TEXT_ALIGN_UNSET)
            style->text_align = values->text_align;
        if (values->text_align == TEXT_ALIGN_MATCH_PARENT)
            style->text_align = parent == NULL ? TEXT_ALIGN_START
                : parent->text_align <= TEXT_ALIGN_END
                  && parent->text_align != TEXT_ALIGN_CENTER
                ? computed_style_used_text_align(parent) : parent->text_align;
    }
    if (mask & S_WHITE_SPACE) {
        style->white_space_mode = values->white_space_mode;
    }
    if (mask & S_OVERFLOW_WRAP) {
        style->overflow_wrap = (OverflowWrap) (
            (style->overflow_wrap & ~STYLE_OVERFLOW_WRAP_MASK)
            | computed_style_overflow_wrap(values));
    }
    if (mask & S_WORD_BREAK) {
        style->word_break_mode = (uint8_t) (
            (style->word_break_mode & ~STYLE_WORD_BREAK_MASK)
            | (values->word_break_mode & STYLE_WORD_BREAK_MASK));
    }
    if (mask & S_MARGIN_TOP) {
        style->margin.top = values->margin.top;
        style->margin_top_auto = values->margin_top_auto;
        style->margin_top_percent = values->margin_top_percent;
    }
    if (mask & S_MARGIN_RIGHT) {
        style->margin.right = values->margin.right;
        style->margin_right_auto = values->margin_right_auto;
        style->margin_right_percent = values->margin_right_percent;
    }
    if (mask & S_MARGIN_BOTTOM) {
        style->margin.bottom = values->margin.bottom;
        style->margin_bottom_auto = values->margin_bottom_auto;
        style->margin_bottom_percent = values->margin_bottom_percent;
    }
    if (mask & S_MARGIN_LEFT) {
        style->margin.left = values->margin.left;
        style->margin_left_auto = values->margin_left_auto;
        style->margin_left_percent = values->margin_left_percent;
    }
    if (mask & S_PADDING_TOP) style->padding.top = values->padding.top;
    if (mask & S_PADDING_RIGHT) style->padding.right = values->padding.right;
    if (mask & S_PADDING_BOTTOM) style->padding.bottom = values->padding.bottom;
    if (mask & S_PADDING_LEFT) style->padding.left = values->padding.left;
    if (mask & S_BORDER_TOP) style->border.top = values->border.top;
    if (mask & S_BORDER_RIGHT) style->border.right = values->border.right;
    if (mask & S_BORDER_BOTTOM) style->border.bottom = values->border.bottom;
    if (mask & S_BORDER_LEFT) style->border.left = values->border.left;
    if (mask & S_BORDER_COLOR) {
        style->border_color = values->border_color;
        style->border_alpha = values->border_alpha;
    }
    if ((mask_high & S2_BORDER_COLOR_ALL) == S2_BORDER_COLOR_ALL
        && computed_style_border_color_set(values) == 0) {
        style_set_border_colors(sheet, style, values->border_color,
                                values->border_alpha);
    } else {
        if (mask_high & S2_BORDER_COLOR_TOP) {
            style_copy_border_color(
                sheet, style, values, STYLE_BORDER_TOP);
        }
        if (mask_high & S2_BORDER_COLOR_RIGHT) {
            style_copy_border_color(
                sheet, style, values, STYLE_BORDER_RIGHT);
        }
        if (mask_high & S2_BORDER_COLOR_BOTTOM) {
            style_copy_border_color(
                sheet, style, values, STYLE_BORDER_BOTTOM);
        }
        if (mask_high & S2_BORDER_COLOR_LEFT) {
            style_copy_border_color(
                sheet, style, values, STYLE_BORDER_LEFT);
        }
    }
    for (unsigned side = 0; side < STYLE_BORDER_SIDE_COUNT; side++)
        if (mask_high & (S2_BORDER_LINE_TOP << side))
            style_set_border_line(sheet, style, (StyleBorderSide) side,
                stylesheet_border_line(sheet, values, (StyleBorderSide) side));
    if (mask & S_BORDER_RADIUS) {
        style->border_radius = style_border_radius_merge(
            style->border_radius, values->border_radius);
    }
    if (mask_high & S2_APPEARANCE) {
        style->appearance = (AppearanceMode) (
            (style->appearance & STYLE_JUSTIFY_SELF_MASK)
            | (values->appearance & STYLE_APPEARANCE_MASK));
    }
    if (mask_high & S2_GRID_UNIFORM_ROWS) {
        computed_style_set_grid_subgrid_rows(
            style, computed_style_grid_subgrid_rows(values));
        computed_style_set_grid_row_template_id(
            style, computed_style_grid_row_template_id(values));
    }
    if (mask_high & S2_TABLE_LAYOUT) {
        style->table_layout_fixed = values->table_layout_fixed;
    }
    if (mask_high & S2_PERSPECTIVE) {
        style->has_perspective = values->has_perspective;
    }
    if (mask_high & S2_FILTER) {
        style->has_filter = values->has_filter;
        style->filter_code = (uint8_t) (
            (style->filter_code & ~STYLE_FILTER_COLORS)
            | (values->filter_code & STYLE_FILTER_COLORS));
    }
    if (mask_high & S2_CONTAIN) {
        if (values->content_visibility != STYLE_CONTENT_VISIBILITY_VISIBLE) {
            style->content_visibility = values->content_visibility
                    == STYLE_CONTENT_VISIBILITY_EXPLICIT_VISIBLE
                ? STYLE_CONTENT_VISIBILITY_VISIBLE
                : values->content_visibility;
        }
        if (values->content_visibility == STYLE_CONTENT_VISIBILITY_VISIBLE
            || values->has_layout_containment || values->contain_size
            || values->contain_inline_size) {
            style->has_layout_containment = values->has_layout_containment;
            style->contain_words = values->contain_words;
            style->contain_size = values->contain_size;
            style->contain_inline_size = values->contain_inline_size;
        }
    }
    if (mask_high & S2_WILL_CHANGE) {
        style->will_change_transform = values->will_change_transform;
    }
    if (mask_high & S2_POINTER_EVENTS) {
        style->pointer_events_none = values->pointer_events_inherit
            ? parent != NULL && parent->pointer_events_none
            : values->pointer_events_none;
    }
    if (mask_high & S2_OVERFLOW_CLIP_MARGIN) {
        style->overflow_clip_margin = values->overflow_clip_margin;
    }
    if (mask_high & S2_TEXT_OVERFLOW) {
        bool clamp_authored = (values->overflow_wrap
            & STYLE_LINE_CLAMP_SPECIFIED) != 0;
        /* A line-clamp declaration must not clear an independently-cascaded
           ellipsis. If the same declaration explicitly asks for ellipsis,
           retain both. */
        if (!clamp_authored
            || (values->overflow_wrap & STYLE_TEXT_OVERFLOW_ELLIPSIS) != 0) {
            style->overflow_wrap = (OverflowWrap) (
                (style->overflow_wrap & ~STYLE_TEXT_OVERFLOW_ELLIPSIS)
                | (values->overflow_wrap & STYLE_TEXT_OVERFLOW_ELLIPSIS));
        }
        if (clamp_authored) {
            style->line_clamp = values->line_clamp;
        }
    }
    if (mask_high & S2_OUTLINE_COLOR) {
        style->outline_color = values->outline_color;
        style->outline_alpha = values->outline_alpha;
        style->outline_state = (uint16_t) (
            (style->outline_state & ~STYLE_OUTLINE_CURRENT_COLOR)
            | (values->outline_state & STYLE_OUTLINE_CURRENT_COLOR));
    }
    if (mask_high & S2_OUTLINE_STYLE) {
        uint16_t declarations = (uint16_t) (
            values->outline_state
            & (STYLE_OUTLINE_DECL_WIDTH | STYLE_OUTLINE_DECL_STYLE));
        /* CSS-wide declarations arrive through the generic cascade path and
           have no declaration marker; they reset the complete packed pair.
           Ordinary longhands carry a marker and replace only their field. */
        if (declarations == 0
            || (declarations & STYLE_OUTLINE_DECL_WIDTH) != 0) {
            style->outline_state = (uint16_t) (
                (style->outline_state & ~STYLE_OUTLINE_WIDTH_MASK)
                | (values->outline_state & STYLE_OUTLINE_WIDTH_MASK));
        }
        if (declarations == 0
            || (declarations & STYLE_OUTLINE_DECL_STYLE) != 0) {
            style->outline_state = (uint16_t) (
                (style->outline_state & ~STYLE_OUTLINE_STYLE_MASK)
                | (values->outline_state & STYLE_OUTLINE_STYLE_MASK));
        }
    }
    if (mask_high & S2_OUTLINE_OFFSET) {
        style->outline_state = (uint16_t) (
            (style->outline_state & ~STYLE_OUTLINE_OFFSET_MASK)
            | (values->outline_state & STYLE_OUTLINE_OFFSET_MASK));
    }
    if (mask_high & S2_CLIP_PATH) {
        style->clip_path_state = values->clip_path_state;
    }
    if (mask_high & S2_BORDER_COLLAPSE) {
        style->table_border_collapse = values->table_border_collapse;
    }
    if (mask_high & S2_WRITING_MODE) {
        style->filter_code = (uint8_t) (
            (style->filter_code & ~STYLE_WRITING_MODE_MASK)
            | (values->filter_code & STYLE_WRITING_MODE_MASK));
    }
    if (mask_high & S2_DIRECTION) {
        style->filter_code = (uint8_t) (
            (style->filter_code & ~STYLE_DIRECTION_RTL)
            | (values->filter_code & STYLE_DIRECTION_RTL));
    }
    if (mask_high & S2_UNICODE_BIDI) {
        style->unicode_bidi = values->unicode_bidi;
    }
    if (mask & S_GAP) {
        style->gap = values->gap;
        computed_style_set_grid_column_gap_specified(
            style, computed_style_grid_column_gap_specified(values));
    }
    if (mask & S_ROW_GAP) {
        style->row_gap = values->row_gap;
        computed_style_set_grid_row_gap_specified(
            style, computed_style_grid_row_gap_specified(values));
    }
    if (mask & S_GRID_COLUMNS) {
        computed_style_set_grid_subgrid_columns(
            style, computed_style_grid_subgrid_columns(values));
        computed_style_set_grid_column_template_id(
            style, computed_style_grid_column_template_id(values));
    }
    if (mask & S_FLEX_DIRECTION) style->flex_direction = values->flex_direction;
    if (mask & S_FLEX_WRAP) {
        style->flex_wrap = values->flex_wrap;
        style->flex_wrap_reverse = values->flex_wrap_reverse;
    }
    if (mask & S_FLEX_GROW) style->flex_grow = values->flex_grow;
    if (mask & S_FLEX_SHRINK) style->flex_shrink = values->flex_shrink;
    if (mask & S_FLEX_BASIS) {
        style->has_flex_basis = values->has_flex_basis;
        style->flex_basis = values->flex_basis;
        style->flex_basis_percent = values->flex_basis_percent;
        style->flex_basis_offset = values->flex_basis_offset;
    }
    if (mask & S_WIDTH) {
        style->has_width = values->has_width;
        style->width_max_content = values->width_max_content;
        style->width = values->width;
        style->width_percent = values->width_percent;
        style->width_offset = values->width_offset;
    }
    if (mask & S_HEIGHT) {
        style->has_height = values->has_height;
        style->height_percent = values->height_percent;
        style->height = values->height;
    }
    if (mask & S_ASPECT_RATIO) {
        style->aspect_width = values->aspect_width;
        style->aspect_height = values->aspect_height;
    }
    if (mask & S_MIN_WIDTH) {
        style->min_width = values->min_width;
        style->min_width_auto = values->min_width_auto;
        style->min_width_percent = values->min_width_percent;
        style->min_width_offset = values->min_width_offset;
    }
    if (mask & S_MIN_HEIGHT) {
        style->min_height = values->min_height;
        style->min_height_auto = values->min_height_auto;
        style->min_height_percent = values->min_height_percent;
    }
    if (mask & S_OVERFLOW_X) {
        style->overflow_x_scroll = values->overflow_x_scroll;
        style->overflow_x_clip_only = values->overflow_x_clip_only;
        style->filter_code = (uint8_t) (
            (style->filter_code & ~STYLE_OVERFLOW_X_HIDDEN)
            | (values->filter_code & STYLE_OVERFLOW_X_HIDDEN));
    }
    if (mask & S_OVERFLOW_Y) {
        style->overflow_y_scroll = values->overflow_y_scroll;
        style->overflow_y_clip_only = values->overflow_y_clip_only;
        style->overflow_y_hidden = values->overflow_y_hidden;
    }
    if (mask & S_MAX_WIDTH) {
        style->max_width = values->max_width;
        style->max_width_percent = values->max_width_percent;
        style->max_width_offset = values->max_width_offset;
    }
    if (mask & S_MAX_HEIGHT) {
        style->max_height = values->max_height;
        style->max_height_percent = values->max_height_percent;
    }
    if (mask & S_BOX_SIZING) {
        style->box_sizing_border_box = values->box_sizing_border_box;
    }
    if (mask & S_Z_INDEX) {
        style->has_z_index = values->has_z_index;
        style->z_index = values->z_index;
    }
    if (mask & S_OPACITY) style->opacity = values->opacity;
    if (mask & S_TRANSFORM) {
        style->has_transform = values->has_transform;
        style->transform_scale_q14 = values->transform_scale_q14;
        style->individual_rotate_quadrants =
            values->individual_rotate_quadrants;
        style->transform_mirrored = values->transform_mirrored;
        style->transform_turned_over = values->transform_turned_over;
        style->transform_x_percent = values->transform_x_percent;
        style->transform_y_percent = values->transform_y_percent;
        style->transform_x = values->transform_x;
        style->transform_y = values->transform_y;
    }
    if (mask & S_ALIGN_ITEMS) style->align_items = values->align_items;
    if (mask_high & S2_JUSTIFY_ITEMS) {
        style->justify_items = values->justify_items;
    }
    if (mask_high & S2_ALIGN_SELF) style->align_self = values->align_self;
    if (mask_high & S2_JUSTIFY_SELF) {
        computed_style_set_justify_self(
            style, computed_style_justify_self(values));
    }
    if (mask_high & S2_GRID_AUTO_FLOW) {
        style->containing_block_reserved =
            values->containing_block_reserved;
    }
    if (mask_high & S2_SCROLLBAR_GUTTER) {
        style->scrollbar_gutter_stable =
            values->scrollbar_gutter_stable;
    }
    if (mask_high & S2_GRID_AUTO_COLUMNS) {
        style->grid_auto_column_template = values->grid_auto_column_template;
    }
    if (mask_high & S2_GRID_AUTO_ROWS) {
        style->grid_auto_row_template = values->grid_auto_row_template;
    }
    if (mask_high & S2_ALIGN_CONTENT) {
        style->align_content = values->align_content;
    }
    if (mask_high & S2_ORDER) {
        if (values->caption_side != 0)
            style->caption_side = values->caption_side;
        if (values->order != INT_MIN) style->order = values->order;
    }
    if (mask_high & S2_GRID_COLUMN_START) {
        computed_style_set_grid_column_start(
            style, computed_style_grid_column_start(values));
        computed_style_set_grid_column_start_name(
            style, computed_style_grid_column_start_name(values));
    }
    if (mask_high & S2_GRID_COLUMN_END) {
        computed_style_set_grid_column_end(
            style, computed_style_grid_column_end(values));
        computed_style_set_grid_column_end_name(
            style, computed_style_grid_column_end_name(values));
    }
    if (mask_high & S2_GRID_COLUMN_SPAN) {
        computed_style_set_grid_column_span(
            style, computed_style_grid_column_span(values));
    }
    if (mask_high & S2_GRID_ROW_START) {
        computed_style_set_grid_row_start(
            style, computed_style_grid_row_start(values));
        computed_style_set_grid_row_start_name(
            style, computed_style_grid_row_start_name(values));
    }
    if (mask_high & S2_GRID_ROW_END) {
        computed_style_set_grid_row_end(
            style, computed_style_grid_row_end(values));
        computed_style_set_grid_row_end_name(
            style, computed_style_grid_row_end_name(values));
    }
    if (mask_high & S2_GRID_ROW_SPAN) {
        computed_style_set_grid_row_span(
            style, computed_style_grid_row_span(values));
    }
    if (mask_high & S2_GRID_TEMPLATE_AREAS) {
        computed_style_set_grid_template_area_id(
            style, computed_style_grid_template_area_id(values));
    }
    if (mask_high & S2_GRID_AREA_NAME) {
        computed_style_set_grid_named_area_id(
            style, computed_style_grid_named_area_id(values));
    }
    if (mask_high & S2_FLOAT) style->float_mode = values->float_mode;
    if (mask_high & S2_CLEAR) style->clear_mode = values->clear_mode;
    if (mask_high & S2_CLIP_RECT) {
        style->clip_rect_empty = values->clip_rect_empty;
        style->clip_rect = values->clip_rect;
    }
    if (mask_high & S2_BACKGROUND_POSITION) {
        style->background_position_x = values->background_position_x;
        style->background_position_y = values->background_position_y;
        /* The pixel/percent interpretation travels with the position. */
        style->background_size_flags = (uint8_t) (
            (style->background_size_flags
             & ~STYLE_BACKGROUND_POSITION_PIXELS)
            | (values->background_size_flags
               & STYLE_BACKGROUND_POSITION_PIXELS));
    }
    /* Optional background/mask layers were merged property-by-property
       before copying the hot first-layer fields above. */
    if (mask_high & S2_BACKGROUND_REPEAT) {
        style->background_size_flags = (uint8_t) (
            (style->background_size_flags
             & ~(STYLE_BACKGROUND_NO_REPEAT_X
                 | STYLE_BACKGROUND_NO_REPEAT_Y))
            | (values->background_size_flags
               & (STYLE_BACKGROUND_NO_REPEAT_X
                  | STYLE_BACKGROUND_NO_REPEAT_Y)));
    }
    if (mask_high & S2_TEXT_TRANSFORM) {
        style->text_transform =
            values->text_transform != TEXT_TRANSFORM_INHERIT
                ? values->text_transform
                : parent == NULL ? TEXT_TRANSFORM_NONE
                : parent->text_transform;
    }
    if (mask_high & S2_TEXT_INDENT) {
        style->text_indent = values->text_indent == STYLE_LENGTH_NONE
            ? (parent == NULL ? 0 : parent->text_indent) : values->text_indent;
    }
    if (mask_high & S2_TEXT_DECORATION) {
        const ComputedStyle *from = (values->text_decoration_state
                                     & STYLE_TEXT_DECORATION_INHERIT) != 0
            ? parent : values;
        style_set_text_underline(
            style, computed_style_has_text_underline(from));
        style_set_text_struck(
            style, from != NULL && (from->text_decoration_state
                                    & STYLE_TEXT_STRUCK_OWN) != 0);
        if ((values->text_decoration_state & STYLE_TEXT_DECORATION_SHORTHAND)
                != 0 && computed_style_paint_stack_id(style) != 0)
            style_reset_text_lines(sheet, style, values);
    }
    if (mask_high & S2_TEXT_UNDERLINE_OFFSET) {
        style_set_text_offset_code(
            style, style_text_offset_code(values, STYLE_TEXT_OFFSET_SHIFT,
                                          STYLE_TEXT_OFFSET_MASK),
            STYLE_TEXT_OFFSET_SHIFT, STYLE_TEXT_OFFSET_MASK);
        style->text_decoration_state = (uint16_t) (
            (style->text_decoration_state & ~STYLE_TEXT_OFFSET_EM)
            | (values->text_decoration_state & STYLE_TEXT_OFFSET_EM));
    }
    if (mask & S_JUSTIFY_CONTENT) {
        style->justify_content = values->justify_content;
    }
    if (mask & S_MASK_IMAGE) {
        style->mask_image = values->mask_image;
        const StylePaintStack *paint = stylesheet_paint_stack(
            sheet, computed_style_paint_stack_id(style));
        if (paint != NULL && paint->masks.count != 0
            && style_paint_layer(&paint->masks, 0)->kind
                == STYLE_PAINT_IMAGE_URL) {
            style->mask_image = style_paint_layer(&paint->masks, 0)->image;
        }
    }
    if (mask & S_LIST_STYLE) {
        style->list_style_type = values->list_style_type;
    }
    if (mask & S_CONTENT) {
        style->generated_content = values->generated_content;
        style->generated_text_length = values->generated_text_length;
        style->generated_text = values->generated_text;
        style->generated_attr_length = values->generated_attr_length;
        memcpy(&style->generated_attr, &values->generated_attr,
               sizeof(style->generated_attr));
        style->generated_expression = values->generated_expression;
        style->generated_image = values->generated_image;
    }
    if (values->marks_id != style->marks_id)
        apply_marks(sheet, style, values, mask, mask_high);
    if (mask_high & S2_QUOTES) style->quotes_none = values->quotes_none;
    if (mask_high & S2_LIST_STYLE_POSITION) {
        style->list_style_inside = values->list_style_inside;
    }
    if (mask & S_TOP) {
        style->has_top = values->has_top;
        style->top = values->top;
        style->inset_percent_mask =
            (style->inset_percent_mask & ~STYLE_INSET_TOP_PERCENT)
            | (values->inset_percent_mask & STYLE_INSET_TOP_PERCENT);
    }
    if (mask & S_RIGHT) {
        style->has_right = values->has_right;
        style->right = values->right;
        style->inset_percent_mask =
            (style->inset_percent_mask & ~STYLE_INSET_RIGHT_PERCENT)
            | (values->inset_percent_mask & STYLE_INSET_RIGHT_PERCENT);
    }
    if (mask & S_BOTTOM) {
        style->has_bottom = values->has_bottom;
        style->bottom = values->bottom;
        style->inset_percent_mask =
            (style->inset_percent_mask & ~STYLE_INSET_BOTTOM_PERCENT)
            | (values->inset_percent_mask & STYLE_INSET_BOTTOM_PERCENT);
    }
    if (mask & S_LEFT) {
        style->has_left = values->has_left;
        style->left = values->left;
        style->inset_percent_mask =
            (style->inset_percent_mask & ~STYLE_INSET_LEFT_PERCENT)
            | (values->inset_percent_mask & STYLE_INSET_LEFT_PERCENT);
    }
    if (mask & S_VISIBILITY) {
        style->visibility_hidden = values->visibility_hidden;
    }
    if (mask & S_POSITION) {
        style->out_of_flow = values->out_of_flow;
        style->relative_position = values->relative_position;
        style->sticky_position = values->sticky_position;
        style->fixed_position = values->fixed_position;
    }
}

/* Apply the CSS-wide `inherit` bits recorded on a declaration after its
   concrete values. Shared paint payloads must merge through the same bounded
   interning path as ordinary declarations; copying only their scalar
   discriminants would detach a gradient from its retained ramp. The border
   sides in `mask_high` have a colour of their own. */
static void apply_inherit_mask(Stylesheet *sheet, ComputedStyle *style,
                               const ComputedStyle *parent,
                               uint64_t inherit_mask, uint64_t mask_high)
{
    if (inherit_mask == 0 || parent == NULL) return;
    if ((inherit_mask & S_INHERIT_COPIED) != 0)
        apply_values(sheet, style, parent, inherit_mask & S_INHERIT_COPIED, 0,
                     parent);
    if (inherit_mask & S_BORDER_COLOR)
        apply_values(sheet, style, parent, 0,
                     S2_BORDER_COLOR_ALL & ~mask_high, parent);
    if (inherit_mask & S_DISPLAY) {
        style->display = parent->display;
        style->list_item = parent->list_item;
    }
    if (inherit_mask & S_FONT_SCALE) {
        style->font_size = parent->font_size;
        style->font_size_fraction = parent->font_size_fraction;
        style->font_size_unit = FONT_SIZE_UNIT_ABSOLUTE;
        style->font_size_absolute = parent->font_size_absolute;
        style->font_scale = parent->font_scale;
    }
    if (inherit_mask & S_FONT_FAMILY) {
        style->font_family = parent->font_family;
        style->font_family_inline = false;
        style->font_monospace = parent->font_monospace;
    }
    if (inherit_mask & S_FONT_WEIGHT) {
        style->font_weight = parent->font_weight;
        style->font_bold = parent->font_bold;
    }
    if (inherit_mask & S_FONT_STYLE) {
        style->font_italic = parent->font_italic;
    }
    if (inherit_mask & S_LETTER_SPACING) {
        style->letter_spacing_fixed = parent->letter_spacing_fixed;
    }
    if (inherit_mask & S_WORD_SPACING) {
        style->word_spacing = parent->word_spacing;
    }
    if (inherit_mask & S_TEXT_ALIGN) style->text_align = parent->text_align;
    if (inherit_mask & S_LINE_HEIGHT) {
        style->line_height = parent->line_height_factor != 0
            ? -(int) parent->line_height_factor : parent->line_height;
        style->line_height_factor = parent->line_height_factor;
    }
    if (inherit_mask & S_WHITE_SPACE) {
        style->white_space_mode = parent->white_space_mode;
    }
    if (inherit_mask & S_Z_INDEX) {
        style->has_z_index = parent->has_z_index;
        style->z_index = parent->z_index;
    }
    if (inherit_mask & S_BOX_SIZING) {
        style->box_sizing_border_box = parent->box_sizing_border_box;
    }
    if (inherit_mask & S_COLOR) {
        style->color = parent->color;
        style->color_alpha = parent->color_alpha;
    }
    if (inherit_mask & S_OPACITY) {
        style->opacity = parent->opacity;
    }
    if (inherit_mask & S_BORDER_RADIUS) {
        style->border_radius = parent->border_radius;
    }
    if (inherit_mask & S_VISIBILITY) {
        style->visibility_hidden = parent->visibility_hidden;
    }
    if (inherit_mask & S_BACKGROUND) {
        style->has_background = parent->has_background;
        style->background_current_color = parent->background_current_color;
        style->background = parent->background;
        style->background_alpha = parent->background_alpha;
    }
    if (inherit_mask & (S_BACKGROUND_IMAGE | S_BACKGROUND_SIZE)) {
        /* Both bits: the shorthand, which takes the boxes with the rest. */
        uint64_t all = S_BACKGROUND_IMAGE | S_BACKGROUND_SIZE;
        bool shorthand = (inherit_mask & all) == all;
        apply_paint_values(
            sheet, style, parent,
            (inherit_mask & all) | (shorthand ? S_BACKGROUND : 0),
            shorthand ? (S2_BACKGROUND_POSITION | S2_BACKGROUND_REPEAT)
                & ~mask_high : 0);
        /* A lone picture is not in the paint record. */
        if ((inherit_mask & S_BACKGROUND_IMAGE) != 0) {
            style->background_image = parent->background_image;
            style->background_image_kind = parent->background_image_kind;
        }
    }
}

/* The properties a declaration block reverts, from the browser's own style
   of the element. A generated box has none (see style_apply_all). */
static __attribute__((noinline)) void apply_reverted(
    const Stylesheet *sheet, lxb_dom_node_t *node, ComputedStyle *style,
    const ComputedStyle *parent, uint64_t reverted)
{
    ComputedStyle own = node != NULL ? default_style(sheet, node, parent)
                                     : style_initial_inherited(sheet, parent);
    own.text_decoration_state |= STYLE_TEXT_DECORATION_SHORTHAND;
    apply_values((Stylesheet *) sheet, style, &own,
                 reverted & S_REVERTED & ~S_LINE_HEIGHT,
                 (reverted & S_REVERT_DECORATION) != 0
                     ? S2_TEXT_DECORATION : 0, parent);
    apply_inherit_mask((Stylesheet *) sheet, style, &own,
                       reverted & S_LINE_HEIGHT, 0);
}

/* `rule` is about to apply: keeps the style the layers below it left, and
   gives back from it what the rule's `revert-layer` names. An important
   rule goes back past the normal rules too, to the browser's own style:
   what the normal rules of lower layers gave is no longer held. */
static __attribute__((noinline)) void apply_layer_base(
    const Stylesheet *sheet, const StyleRule *rule, lxb_dom_node_t *node,
    ComputedStyle *style, const ComputedStyle *parent)
{
    struct StyleLayerBase *base = sheet->layer_base;
    uint32_t key = (uint32_t) rule->layer << 8 | (uint32_t) rule->origin << 1
        | 1u;
    if (!rule->important && (base->key != key || base->node != node)) {
        base->style = *style;
        base->node = node;
        base->key = key;
        return;
    }
    const StyleRevertRuleMask *entry =
        stylesheet_rule_revert_entry(sheet, rule);
    if (entry == NULL || (entry->layer_lanes & (rule->important ? 2u : 1u)) == 0)
        return;
    ComputedStyle own = !rule->important ? base->style
        : node != NULL ? default_style(sheet, node, parent)
        : style_initial_inherited(sheet, parent);
    own.text_decoration_state |= STYLE_TEXT_DECORATION_SHORTHAND;
    apply_values((Stylesheet *) sheet, style, &own,
                 entry->layer_mask & ~S_LINE_HEIGHT, entry->layer_mask_high,
                 parent);
    apply_inherit_mask((Stylesheet *) sheet, style, &own,
                       entry->layer_mask & S_LINE_HEIGHT, 0);
}

/* The root element has no parent and inherits the initial values. */
static __attribute__((noinline)) void apply_inherit_initial(
    const Stylesheet *sheet, ComputedStyle *style, uint64_t inherit_mask,
    uint64_t mask_high)
{
    ComputedStyle initial = style_initial_inherited(sheet, NULL);
    apply_inherit_mask((Stylesheet *) sheet, style, &initial, inherit_mask,
                       mask_high);
}

/* What a declaration block of `mask` takes from elsewhere: the parent, or
   the browser's own style. */
static void apply_inherited(const Stylesheet *sheet, lxb_dom_node_t *node,
                            ComputedStyle *style, const ComputedStyle *parent,
                            uint64_t inherit_mask, uint64_t mask,
                            uint64_t mask_high)
{
    if ((inherit_mask & S_REVERT_MARK) != 0) {
        apply_reverted(sheet, node, style, parent, inherit_mask & ~mask);
        inherit_mask &= mask;
    }
    if (parent == NULL && inherit_mask != 0)
        apply_inherit_initial(sheet, style, inherit_mask, mask_high);
    else apply_inherit_mask((Stylesheet *) sheet, style, parent, inherit_mask,
                            mask_high);
}

static void style_record_logical_axes(const Stylesheet *sheet,
                                      const ComputedStyle *style)
{
    uint8_t axes = sheet->resolve_scratch->logical_axes_locked
        ? sheet->resolve_scratch->logical_axes
        : (uint8_t) (style->filter_code
                     & (STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL));
    if (!sheet->resolve_scratch->logical_applied) {
        sheet->resolve_scratch->logical_axes = axes;
    } else if (sheet->resolve_scratch->logical_axes != axes) {
        sheet->resolve_scratch->logical_axes_mismatch = true;
    }
    sheet->resolve_scratch->logical_applied = true;
}

/* The cascade baseline a CSS `all` declaration leaves. `node` is NULL for a
   generated box, which has no user-agent style to go back to. */
__attribute__((noinline))
static void style_apply_all(const Stylesheet *sheet, lxb_dom_node_t *node,
                            uint16_t all, ComputedStyle *style,
                            const ComputedStyle *parent)
{
    if (parent == NULL && all == STYLE_DECLARATION_ALL_INHERIT) return;
    /* `all` excludes direction and unicode-bidi. Direction is the only
       excluded value retained by this compact ComputedStyle; the root font
       size is document state, not a property. */
    uint8_t direction = style->filter_code & STYLE_DIRECTION_RTL;
    uint8_t root_font_size = style->root_font_size;
    uint8_t root_font_size_fraction = style->root_font_size_fraction;
    if (all == STYLE_DECLARATION_ALL_INHERIT) *style = *parent;
    else if (all == STYLE_DECLARATION_ALL_REVERT && node != NULL)
        *style = default_style(sheet, node, parent);
    else
        *style = style_initial_inherited(
            sheet, all == STYLE_DECLARATION_ALL_INITIAL ? NULL : parent);
    style->filter_code = (uint8_t) (
        (style->filter_code & ~STYLE_DIRECTION_RTL) | direction);
    style->root_font_size = root_font_size;
    style->root_font_size_fraction = root_font_size_fraction;
    style->font_family_inline = false;
    /* These mark the element's own retained anchor declarations, which
       layout reads; `all` does not reach retained properties, so the
       parent's marks must not come along with `all: inherit`. */
    style->has_anchor_name = 0u;
    style->has_anchor_positioned = 0u;
}

/* Cold fallback when a lazy declaration block could not be cached into the
   sheet's values pool (OOM): parse the retained raw declaration text onto the
   stack so a transient caching refusal never drops a matched rule. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static void apply_lazy_rule_fallback(
    const Stylesheet *sheet, const StyleRule *rule,
    const StyleDeclaration *declaration, ComputedStyle *style,
    const ComputedStyle *parent, lxb_dom_node_t *node)
{
    if ((declaration->values_flags
         & STYLE_DECLARATION_VALUES_MAY_CONTENT) != 0) {
        style->generated_text = NULL;
        style->generated_text_length = 0;
        style->generated_attr = NULL;
        style->generated_attr_length = 0;
        return;
    }
    const char *raw = declaration->deferred_declarations;
    size_t raw_length = declaration->deferred_length;
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    StyleResolveScratch saved_scratch = *sheet->resolve_scratch;
    ComputedStyle resolved = *style;
    uint64_t mask = 0;
    uint64_t mask_high = 0;
    uint64_t inherit_mask = 0;
    bool parsed = raw != NULL && raw_length != 0
        && stylesheet_select_image_source_slot(
            mutable_sheet, rule->image_source_slot)
        && style_parse_declarations(
            mutable_sheet, raw, raw_length, &resolved, &mask, &mask_high,
            &inherit_mask, false, rule->important ? 1 : 0, NULL, NULL);
    *sheet->resolve_scratch = saved_scratch;
    if (parsed) {
        uint64_t revert_mask = 0;
        uint64_t revert_mask_high = 0;
        stylesheet_rule_revert_mask(
            sheet, rule, &revert_mask, &revert_mask_high);
        apply_values(mutable_sheet, style, &resolved,
                     mask & ~revert_mask,
                     mask_high & ~revert_mask_high, parent);
        apply_inherited(sheet, node, style, parent,
                        inherit_mask & ~revert_mask, mask,
                        mask_high & ~revert_mask_high);
    }
}

static void apply_style_rule(const Stylesheet *sheet, const StyleRule *rule,
                             ComputedStyle *style,
                             const ComputedStyle *parent,
                             lxb_dom_node_t *node)
{
    const StyleDeclaration *declaration = stylesheet_rule_declaration(
        sheet, rule);
    if (declaration == NULL) return;
    if (sheet->layer_base != NULL)
        apply_layer_base(sheet, rule, node, style, parent);
    if (style_declaration_is_lazy(declaration)) {
        if (!stylesheet_materialize_declaration(
                (Stylesheet *) sheet, rule->declaration_index,
                rule->image_source_slot)) {
            apply_lazy_rule_fallback(sheet, rule, declaration, style, parent,
                                     node);
            return;
        }
        declaration = stylesheet_rule_declaration(sheet, rule);
        if (declaration == NULL) return;
    }
    uint64_t revert_rule_mask = 0;
    uint64_t revert_rule_mask_high = 0;
    stylesheet_rule_revert_mask(
        sheet, rule, &revert_rule_mask, &revert_rule_mask_high);
    if ((declaration->values_flags & STYLE_DECLARATION_VALUES_ANIMATION) != 0)
        sheet->resolve_scratch->animation_seen = true;
    if ((declaration->deferred_program_reserved
         & STYLE_DEFERRED_FONT_RELATIVE) != 0) {
        sheet->resolve_scratch->font_relative_applied = true;
    }
    if ((declaration->deferred_program_reserved
         & STYLE_DEFERRED_NON_FONT_RELATIVE) != 0) {
        sheet->resolve_scratch->non_font_relative_applied = true;
    }
    if ((declaration->deferred_program_reserved & STYLE_DEFERRED_CH) != 0
        && !sheet->resolve_scratch->font_ch_basis_active) {
        sheet->resolve_scratch->font_ch_pending = true;
    }
    if ((declaration->deferred_program_reserved
         & STYLE_DEFERRED_LOGICAL) != 0) {
        style_record_logical_axes(sheet, style);
    }
    uint16_t all = declaration->deferred_program_reserved
        & STYLE_DECLARATION_ALL_MASK;
    if (all != 0) style_apply_all(sheet, node, all, style, parent);
    uint64_t apply_mask = declaration->mask & ~revert_rule_mask;
    uint64_t apply_mask_high = declaration->mask_high & ~revert_rule_mask_high;
    if ((apply_mask | apply_mask_high) != 0) {
        ComputedStyle declared;
        stylesheet_declaration_values(sheet, declaration, &declared);
        apply_values((Stylesheet *) sheet, style,
                     &declared, apply_mask, apply_mask_high, parent);
    }
    apply_inherited(
        sheet, node, style, parent,
        declaration->inherit_mask & ~revert_rule_mask, declaration->mask,
        declaration->mask_high & ~revert_rule_mask_high);
    if (!style_declaration_has_deferred(declaration)) return;
    if ((declaration->deferred_program_reserved & STYLE_DEFERRED_LOGICAL) != 0
        && (declaration->deferred_program_reserved
            & STYLE_DEFERRED_DYNAMIC) == 0) {
        uint8_t axes = sheet->resolve_scratch->logical_axes_locked
            ? sheet->resolve_scratch->logical_axes
            : (uint8_t) (style->filter_code
                         & (STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL));
        if (axes == 0) return;
    }
    /* Deferred declarations are reparsed against the sheet's append-only
       interning pools; the cast is confined to that parse. */
    Stylesheet *mutable_sheet = (Stylesheet *) sheet;
    mutable_sheet->deferred_rule_applications++;
#ifndef TILEFINCH_NO_TRACE
    uint64_t deferred_started_ns = tilefinch_platform_monotonic_time_ns();
#endif
    StyleResolveScratch saved_scratch = *sheet->resolve_scratch;
    if (!stylesheet_select_image_source_slot(
            mutable_sheet, rule->image_source_slot)) {
        *sheet->resolve_scratch = saved_scratch;
#ifndef TILEFINCH_NO_TRACE
        mutable_sheet->deferred_rule_us +=
            (tilefinch_platform_monotonic_time_ns() - deferred_started_ns)
            / UINT64_C(1000);
#endif
        return;
    }
    ComputedStyle resolved = *style;
    uint64_t mask = 0;
    uint64_t mask_high = 0;
    uint64_t deferred_inherit = 0;
    bool parsed;
    if (declaration->deferred_program_offset != UINT32_MAX
        && !sheet->resolve_scratch->font_ch_basis_active) {
        if (mutable_sheet->deferred_program_executions != UINT64_MAX) {
            mutable_sheet->deferred_program_executions++;
        }
        uint64_t instructions = declaration->deferred_program_count;
        if (instructions
            > UINT64_MAX - mutable_sheet->deferred_program_instructions) {
            mutable_sheet->deferred_program_instructions = UINT64_MAX;
        } else {
            mutable_sheet->deferred_program_instructions += instructions;
        }
        parsed = style_apply_deferred_program_basis(
            mutable_sheet, declaration->deferred_declarations,
            declaration->deferred_length,
            declaration->deferred_program_offset,
            declaration->deferred_program_count, rule->important,
            (declaration->deferred_program_reserved
             & STYLE_DEFERRED_NO_FONT_SIZE) == 0,
            &resolved, &mask, &mask_high, &deferred_inherit);
    } else {
        if (mutable_sheet->deferred_program_fallbacks != UINT64_MAX) {
            mutable_sheet->deferred_program_fallbacks++;
        }
        parsed = style_parse_declarations(
            mutable_sheet, declaration->deferred_declarations,
            declaration->deferred_length, &resolved, &mask, &mask_high,
            &deferred_inherit, false, rule->important ? 1 : 0, NULL, NULL);
    }
    bool font_ch_pending = sheet->resolve_scratch->font_ch_pending;
    if (parsed
        && (declaration->deferred_program_reserved
            & STYLE_DEFERRED_LOGICAL) != 0) {
        unsigned initial_axes = style->filter_code
            & (STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL);
        unsigned final_axes = resolved.filter_code
            & (STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL);
        if (final_axes != initial_axes) {
            resolved = *style;
            resolved.filter_code = (uint8_t) (
                (resolved.filter_code
                 & ~(STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL))
                | final_axes);
            mask = 0;
            mask_high = 0;
            deferred_inherit = 0;
            if (declaration->deferred_program_offset != UINT32_MAX
                && !sheet->resolve_scratch->font_ch_basis_active) {
                parsed = style_apply_deferred_program_basis(
                    mutable_sheet, declaration->deferred_declarations,
                    declaration->deferred_length,
                    declaration->deferred_program_offset,
                    declaration->deferred_program_count, rule->important,
                    (declaration->deferred_program_reserved
                     & STYLE_DEFERRED_NO_FONT_SIZE) == 0,
                    &resolved, &mask, &mask_high, &deferred_inherit);
            } else {
                parsed = style_parse_declarations(
                    mutable_sheet, declaration->deferred_declarations,
                    declaration->deferred_length, &resolved, &mask, &mask_high,
                    &deferred_inherit, false, rule->important ? 1 : 0,
                    NULL, NULL);
            }
            font_ch_pending =
                font_ch_pending || sheet->resolve_scratch->font_ch_pending;
        }
    }
    *sheet->resolve_scratch = saved_scratch;
    sheet->resolve_scratch->font_ch_pending =
        sheet->resolve_scratch->font_ch_pending || font_ch_pending;
    if (parsed) {
        mask &= ~revert_rule_mask;
        mask_high &= ~revert_rule_mask_high;
        deferred_inherit &= ~revert_rule_mask;
        apply_values((Stylesheet *) sheet, style, &resolved, mask, mask_high,
                     parent);
        /* A CSS-wide 'inherit' inside a var()-deferred rule sets its
           mask bit with no value in the freshly-zeroed scratch style;
           without this, font-size:inherit in such a rule applied zero
           (clamped to the 6px floor).  A load-more control can mix
           color:var(...) with font-size:inherit. */
        apply_inherited(sheet, node, style, parent, deferred_inherit, mask,
                        mask_high);
    }
#ifndef TILEFINCH_NO_TRACE
    mutable_sheet->deferred_rule_us +=
        (tilefinch_platform_monotonic_time_ns() - deferred_started_ns)
        / UINT64_C(1000);
#endif
}

static bool style_is_root_element(lxb_dom_node_t *node)
{
    if (!style_tag_is(node, "html")) return false;
    for (lxb_dom_node_t *parent = node->parent; parent != NULL;
         parent = parent->parent) {
        if (parent->type == LXB_DOM_NODE_TYPE_ELEMENT) return false;
    }
    return true;
}

static void resolve_font_size(ComputedStyle *style,
                              const ComputedStyle *parent,
                              bool root_element)
{
    /* Percentages and em on the root use the CSS initial font size.  rem on
       the root does too; descendant rem values use the computed root size
       carried in inherited state. */
    int inherited_fixed = root_element ? STYLE_DEFAULT_FONT_PX * 64
        : computed_style_font_size_fixed(parent);
    int root_fixed = root_element ? STYLE_DEFAULT_FONT_PX * 64
        : (style->root_font_size != 0
           ? computed_style_root_font_size_fixed(style)
           : computed_style_root_font_size_fixed(parent));
    int size_fixed = computed_style_font_size_fixed(style);
    if (style->font_size_unit == FONT_SIZE_UNIT_REM) {
        size_fixed = style_multiply_add_divide(
            root_fixed, style->font_size, 500, 1000);
    } else if (style->font_size_unit == FONT_SIZE_UNIT_PERCENT
               || style->font_size_unit == FONT_SIZE_UNIT_EM) {
        size_fixed = style_multiply_add_divide(
            inherited_fixed, style->font_size, 500, 1000);
    }
    style->font_size_unit = FONT_SIZE_UNIT_ABSOLUTE;
    /* The default size of monospace text is 13px, not 16px: a size that no
       length sets changes with the family. */
    bool monospace = parent != NULL && !root_element && parent->font_monospace;
    if (!style->font_size_absolute && style->font_monospace != monospace)
        size_fixed = monospace ? (size_fixed * 16 + 6) / 13
                               : (size_fixed * 13 + 8) / 16;
    size_fixed = style_used_font_size_fixed(size_fixed);
    style->font_size = style_font_size_from_fixed(
        size_fixed, &style->font_size_fraction);
    style->font_scale = size_fixed >= 20 * 64 ? 3
                       : (size_fixed >= 13 * 64 ? 2 : 1);
    if (root_element) root_fixed = size_fixed;
    style->root_font_size = (uint8_t) (root_fixed / 64);
    style->root_font_size_fraction = (uint8_t) (root_fixed & 63);
}

static void resolve_sizing_em_length(int *value, int *coefficient,
                                     int font_size_fixed)
{
    if (value == NULL || coefficient == NULL || *coefficient == 0) return;
    int fixed = style_multiply_add_divide(
        font_size_fixed, *coefficient, 0, 1000);
    int pixels;
    if (fixed > STYLE_LENGTH_DIRECT_LIMIT * 64) {
        pixels = STYLE_LENGTH_DIRECT_LIMIT;
    } else if (fixed < -STYLE_LENGTH_DIRECT_LIMIT * 64) {
        pixels = -STYLE_LENGTH_DIRECT_LIMIT;
    } else {
        pixels = fixed < 0 ? (fixed - 32) / 64
                           : (fixed + 32) / 64;
    }
    if (pixels > STYLE_LENGTH_DIRECT_LIMIT) {
        pixels = STYLE_LENGTH_DIRECT_LIMIT;
    } else if (pixels < -STYLE_LENGTH_DIRECT_LIMIT) {
        pixels = -STYLE_LENGTH_DIRECT_LIMIT;
    }
    *value = (int) pixels;
    *coefficient = 0;
}

static void resolve_sizing_em_lengths(ComputedStyle *style)
{
    int font_size_fixed = computed_style_font_size_fixed(style);
    resolve_sizing_em_length(
        &style->width, &style->width_offset, font_size_fixed);
    resolve_sizing_em_length(
        &style->min_width, &style->min_width_offset, font_size_fixed);
    resolve_sizing_em_length(
        &style->max_width, &style->max_width_offset, font_size_fixed);
}

/* `stretch` as the percentage it stands for: the whole containing block less
   this box's margins and insets, and in a content-box less its edges too. A percentage
   of nothing definite is `auto`, `none` or zero, as `stretch` is. */
TILEFINCH_OUT_OF_LINE
static void style_resolve_stretch(const Stylesheet *sheet,
                                  const ComputedStyle *parent,
                                  ComputedStyle *style, bool block_axis)
{
    int *sizes[3] = {&style->width, &style->min_width, &style->max_width};
    bool *percents[3] = {&style->width_percent, &style->min_width_percent,
                         &style->max_width_percent};
    if (block_axis) {
        sizes[0] = &style->height; percents[0] = &style->height_percent;
        sizes[1] = &style->min_height;
        percents[1] = &style->min_height_percent;
        sizes[2] = &style->max_height;
        percents[2] = &style->max_height_percent;
    }
    StyleLength used = 100;
    bool percent = true, measured = false;
    for (unsigned i = 0; i < 3; i++) {
        if (*sizes[i] != STYLE_LENGTH_STRETCH) continue;
        if (!measured) {
            const StyleEdges *edges[] = {&style->margin, &style->padding,
                                         &style->border};
            /* In a plain block the vertical margins collapse with the
               parent's and take nothing. */
            bool positioned = style->out_of_flow || style->fixed_position;
            unsigned edge = block_axis && !positioned
                && style->float_mode == FLOAT_NONE
                && (parent == NULL || parent->display == DISPLAY_BLOCK);
            int64_t pixels = 0, percent_q16 = 0;
            const uint8_t mask = style->inset_percent_mask;
            if (positioned && !block_axis)
                pixels = (style->has_left && !(mask & STYLE_INSET_LEFT_PERCENT)
                          ? style->left : 0)
                    + (style->has_right && !(mask & STYLE_INSET_RIGHT_PERCENT)
                       ? style->right : 0);
            else if (positioned)
                pixels = (style->has_top && !(mask & STYLE_INSET_TOP_PERCENT)
                          ? style->top : 0)
                    + (style->has_bottom
                       && !(mask & STYLE_INSET_BOTTOM_PERCENT)
                       ? style->bottom : 0);
            for (; edge < (style->box_sizing_border_box ? 1u : 3u); edge++) {
                const int sides[2] = {
                    block_axis ? edges[edge]->top : edges[edge]->left,
                    block_axis ? edges[edge]->bottom : edges[edge]->right};
                for (unsigned side = 0; side < 2; side++) {
                    if (sides[side] < STYLE_LENGTH_PERCENT_TAG)
                        pixels += sides[side];
                    else if (sides[side] <= STYLE_LENGTH_PERCENT_END
                             && !block_axis)
                        percent_q16 += (int64_t) sides[side]
                            - STYLE_LENGTH_PERCENT_TAG
                            - STYLE_LENGTH_PERCENT_BIAS;
                }
            }
            if (pixels != 0 || percent_q16 != 0) {
                char text[64];
                int length = snprintf(text, sizeof(text),
                    "calc(100%% - %d%%/1000 - %dpx)",
                    (int) (percent_q16 * 1000 / 65536), (int) pixels);
                if (length <= 0 || (size_t) length >= sizeof(text)
                    || !parse_dimension_length((Stylesheet *) sheet, text,
                                               (size_t) length, &used,
                                               &percent)) {
                    used = 100;
                    percent = true;
                }
            }
            measured = true;
        }
        *sizes[i] = used;
        *percents[i] = percent;
    }
}

static void style_resolve_stretches(const Stylesheet *sheet,
                                    const ComputedStyle *parent,
                                    ComputedStyle *style)
{
    if (style->width == STYLE_LENGTH_STRETCH
        || style->min_width == STYLE_LENGTH_STRETCH
        || style->max_width == STYLE_LENGTH_STRETCH)
        style_resolve_stretch(sheet, parent, style, false);
    if (style->height == STYLE_LENGTH_STRETCH
        || style->min_height == STYLE_LENGTH_STRETCH
        || style->max_height == STYLE_LENGTH_STRETCH)
        style_resolve_stretch(sheet, parent, style, true);
}

void stylesheet_position_try_apply(const Stylesheet *sheet,
                                   const StylePositionTryRule *rule,
                                   lxb_dom_node_t *node,
                                   ComputedStyle *style)
{
    if (sheet == NULL || rule == NULL || sheet->resolve_scratch == NULL)
        return;
    style_apply_declaration_text(sheet, node, style, rule->declarations,
                                 rule->declarations_length);
    /* An em width is kept as a coefficient for the end of the cascade. */
    resolve_sizing_em_lengths(style);
}

static void resolve_overflow_clip_margin(ComputedStyle *style)
{
    if (style == NULL
        || (style->overflow_clip_margin
            & STYLE_OVERFLOW_CLIP_MARGIN_EM) == 0) return;
    unsigned em = computed_style_overflow_clip_margin(style);
    int pixels = style_multiply_add_divide(
        computed_style_font_size_fixed(style), (int) em, 32, 64);
    if (pixels > STYLE_OVERFLOW_CLIP_MARGIN_MASK) {
        pixels = STYLE_OVERFLOW_CLIP_MARGIN_MASK;
    }
    style->overflow_clip_margin = (uint8_t) (
        (style->overflow_clip_margin & STYLE_OVERFLOW_CLIP_BOX_MASK)
        | (unsigned) pixels);
}

static void resolve_overflow_axes(ComputedStyle *style)
{
    if (style == NULL) return;
    bool x_non_clip = style->overflow_x_scroll
                      && !style->overflow_x_clip_only;
    bool y_non_clip = style->overflow_y_scroll
                      && !style->overflow_y_clip_only;
    /* CSS Overflow computes visible to auto when the other axis is neither
       visible nor clip. Normalize after the cascade so separately declared
       axes are independent of declaration order. Keep the authored clip bit:
       even where its computed keyword pairs like hidden, it is still the
       signal that script scrolling on that axis is disabled and reset. */
    if (x_non_clip && !style->overflow_y_scroll) {
        style->overflow_y_scroll = true;
    }
    if (y_non_clip && !style->overflow_x_scroll) {
        style->overflow_x_scroll = true;
    }
}

/* Clear text over `background-clip: text` shows the background: its glyphs
   take one opaque color of it, which layout refines for a gradient. A
   background that cannot be drawn leaves the parent's color, so the text
   never disappears. */
static TILEFINCH_OUT_OF_LINE void style_fill_clipped_text(
    const Stylesheet *sheet, ComputedStyle *style, const ComputedStyle *parent)
{
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (!style_paint_fills_text(paint)
        || (style->color_alpha != 0
            && paint->text_fill != STYLE_TEXT_FILL_CLEAR)) return;
    const StyleGradient *gradient =
        style->background_image_kind == STYLE_BACKGROUND_IMAGE_GRADIENT
        ? stylesheet_background_gradient(sheet, style) : NULL;
    if (gradient != NULL) {
        uint32_t current = (uint32_t) style->color_alpha << 24
            | (style->color & UINT32_C(0x00ffffff));
        uint32_t argb = style_gradient_stop_color(
            gradient, gradient->stop_count / 2u, current);
        for (unsigned i = 0; i < gradient->stop_count; i++) {
            uint32_t stop = style_gradient_stop_color(gradient, i, current);
            if (stop >> 24 > argb >> 24) argb = stop;
        }
        style->color = argb & UINT32_C(0x00ffffff);
    } else if (style->has_background && style->background_alpha != 0) {
        style->color = style->background;
    } else if (parent != NULL) {
        style->color = parent->color;
    }
    style->color_alpha = 255;
}

/* An underline offset in em, against the font of the finished style. */
static TILEFINCH_OUT_OF_LINE void style_finish_underline_offset(
    ComputedStyle *style)
{
    int parts = (int) style_text_offset_code(
        style, STYLE_TEXT_OFFSET_SHIFT, STYLE_TEXT_OFFSET_MASK) - 16;
    int fixed = style->font_size * 64 + style->font_size_fraction;
    int unit = 64 * STYLE_TEXT_OFFSET_EM_PARTS;
    int64_t scaled = (int64_t) parts * fixed;
    int64_t pixels = (scaled + (scaled < 0 ? -unit : unit) / 2) / unit;
    if (pixels > 15) pixels = 15;
    if (pixels < -15) pixels = -15;
    style_set_text_offset_code(style, (unsigned) (pixels + 16),
                               STYLE_TEXT_OFFSET_SHIFT,
                               STYLE_TEXT_OFFSET_MASK);
    style->text_decoration_state &= (uint16_t) ~STYLE_TEXT_OFFSET_EM;
}

/* What the paint record says of text, once the cascade is over. */
static void style_finish_text_paint(Stylesheet *sheet, ComputedStyle *style,
                                    const ComputedStyle *parent)
{
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    /* A line of the element's own does not take an ancestor's look. */
    if (paint != NULL && paint->text_decoration_inherited != 0
        && (style->text_decoration_state
            & (STYLE_TEXT_DECORATION_OWN | STYLE_TEXT_STRUCK_OWN)) != 0)
        style_reset_text_lines(sheet, style, NULL);
    style_fill_clipped_text(sheet, style, parent);
}

static bool text_decoration_propagation_boundary(
    lxb_dom_node_t *node, const ComputedStyle *style)
{
    if (style == NULL) return false;
    if (style->display == DISPLAY_INLINE_BLOCK
        || style->display == DISPLAY_INLINE_FLEX
        || style->display == DISPLAY_INLINE_GRID
        || style->out_of_flow || style->fixed_position
        || style->float_mode != FLOAT_NONE) return true;
    return style_tag_is(node, "img") || style_tag_is(node, "input")
           || style_tag_is(node, "textarea") || style_tag_is(node, "select")
           || style_tag_is(node, "button") || style_tag_is(node, "video")
           || style_tag_is(node, "canvas") || style_tag_is(node, "svg");
}

static bool style_text_has_font_relative_unit(const char *text, size_t length)
{
    if (text == NULL) return false;
    for (size_t i = 1; i + 2 <= length; i++) {
        size_t unit_length = 0;
        if (i + 3 <= length
            && tolower((unsigned char) text[i]) == 'r'
            && tolower((unsigned char) text[i + 1]) == 'e'
            && tolower((unsigned char) text[i + 2]) == 'm') {
            unit_length = 3;
        } else if (tolower((unsigned char) text[i]) == 'e'
                   && tolower((unsigned char) text[i + 1]) == 'm') {
            unit_length = 2;
        } else if (tolower((unsigned char) text[i]) == 'c'
                   && tolower((unsigned char) text[i + 1]) == 'h') {
            unit_length = 2;
        } else if (tolower((unsigned char) text[i]) == 'l'
                   && tolower((unsigned char) text[i + 1]) == 'h') {
            unit_length = 2;
        }
        if (unit_length == 0) continue;
        unsigned char before = (unsigned char) text[i - 1];
        unsigned char after = i + unit_length < length
            ? (unsigned char) text[i + unit_length] : 0;
        if ((isdigit(before) || before == '.' || before == ')')
            && !(isalnum(after) || after == '-' || after == '_'
                 || after >= 0x80u)) return true;
    }
    return false;
}

static bool style_text_has_logical_property(const char *text, size_t length)
{
    if (text == NULL) return false;
    for (size_t at = 0; at < length;) {
        while (at < length && isspace((unsigned char) text[at])) at++;
        size_t end = at;
        int parentheses = 0;
        while (end < length) {
            if (text[end] == '(') parentheses++;
            else if (text[end] == ')' && parentheses > 0) parentheses--;
            if (text[end] == ';' && parentheses == 0) break;
            end++;
        }
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            trim(&name, &name_length);
            if (style_property_name_is_logical(name, name_length)) {
                return true;
            }
        }
        at = end + (end < length);
    }
    return false;
}

/* The last `all` declaration of a style attribute at one importance, as its
   STYLE_DECLARATION_ALL_* flag. */
static uint16_t style_inline_all(const char *text, size_t length,
                                 bool important)
{
    static const struct { const char *name; uint16_t flag; } values[] = {
        {"unset", STYLE_DECLARATION_ALL_UNSET},
        {"initial", STYLE_DECLARATION_ALL_INITIAL},
        {"inherit", STYLE_DECLARATION_ALL_INHERIT},
        {"revert", STYLE_DECLARATION_ALL_REVERT}
    };
    uint16_t all = 0;
    for (size_t at = 0, end; at < length; at = end + 1u) {
        at = skip_css_space_and_comments(text, length, at);
        end = find_declaration_end(text, length, at);
        const char *value = memchr(text + at, ':', end - at);
        if (value == NULL) continue;
        const char *name = text + at;
        size_t name_length = (size_t) (value - name);
        trim(&name, &name_length);
        if (!span_case_equal(name, name_length, "all")) continue;
        size_t value_length = (size_t) (text + end - ++value);
        if (declaration_is_important(value, value_length) != important)
            continue;
        value_length = declaration_value_length(value, value_length);
        trim(&value, &value_length);
        for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
            if (span_case_equal(value, value_length, values[i].name))
                all = values[i].flag;
    }
    return all;
}

/* Scanning a style attribute's text (style_sparse_note_inline and the
   scans above) depends on nothing but the text, and noting only ever sets
   sheet flags. Each relayout resolves an element afresh on a reuse miss,
   so the same text is scanned again and again: keep the answers for
   recent texts, by exact content. A text found here was already noted on
   this sheet, so noting it again could change nothing. */
#define STYLE_INLINE_SCAN_SLOTS 32u
#define STYLE_INLINE_SCAN_TEXT 96u
enum {
    STYLE_INLINE_SCANNED = 1u << 0,
    STYLE_INLINE_LOGICAL = 1u << 1,
    STYLE_INLINE_FONT_RELATIVE = 1u << 2,
    STYLE_INLINE_ALL = 1u << 3,
    STYLE_INLINE_ANIMATION = 1u << 4,
    STYLE_INLINE_MODERN = 1u << 5
};
struct StyleInlineScanSlot {
    uint32_t hash;
    uint8_t length;
    uint8_t facts;
    char text[STYLE_INLINE_SCAN_TEXT];
};

size_t stylesheet_inline_scan_bytes(const Stylesheet *sheet)
{
    return sheet == NULL || sheet->inline_scans == NULL ? 0
        : STYLE_INLINE_SCAN_SLOTS * sizeof(struct StyleInlineScanSlot);
}

size_t stylesheet_drop_inline_scans(Stylesheet *sheet)
{
    size_t released = stylesheet_inline_scan_bytes(sheet);
    if (released == 0) return 0;
    budget_free(sheet->budget, sheet->inline_scans);
    sheet->inline_scans = NULL;
    return released;
}

size_t stylesheet_yield_inline_scans(Stylesheet *sheet)
{
    if (sheet == NULL) return 0;
    sheet->inline_scans_yielded = true;
    return stylesheet_drop_inline_scans(sheet);
}

static unsigned style_inline_text_facts(const Stylesheet *sheet,
                                        const char *text, size_t length)
{
    struct StyleInlineScanSlot *slot = NULL;
    uint32_t hash = UINT32_C(2166136261);
    if (length != 0 && length <= STYLE_INLINE_SCAN_TEXT) {
        for (size_t i = 0; i < length; i++)
            hash = (hash ^ (unsigned char) text[i]) * UINT32_C(16777619);
        Stylesheet *mutable_sheet = (Stylesheet *) sheet;
        if (mutable_sheet->inline_scans == NULL
            && !mutable_sheet->inline_scans_yielded) {
            struct StyleInlineScanSlot *table = budget_calloc(sheet->budget,
                STYLE_INLINE_SCAN_SLOTS, sizeof(*sheet->inline_scans));
            /* The allocation can run the Budget's reclaim hook, which may
               yield this very memo: then it stays off. */
            if (table != NULL && mutable_sheet->inline_scans_yielded)
                budget_free(sheet->budget, table);
            else
                mutable_sheet->inline_scans = table;
        }
        if (sheet->inline_scans != NULL) {
            slot = &sheet->inline_scans[hash & (STYLE_INLINE_SCAN_SLOTS - 1u)];
            if ((slot->facts & STYLE_INLINE_SCANNED) != 0
                && slot->hash == hash && slot->length == length
                && memcmp(slot->text, text, length) == 0) return slot->facts;
        }
    }
    bool has_modern = style_sparse_note_inline(sheet, text, length);
    unsigned facts = STYLE_INLINE_SCANNED
        | (has_modern ? STYLE_INLINE_MODERN : 0u)
        | (style_text_has_logical_property(text, length)
           ? STYLE_INLINE_LOGICAL : 0u)
        | (style_text_has_font_relative_unit(text, length)
           ? STYLE_INLINE_FONT_RELATIVE : 0u)
        | ((style_inline_all(text, length, false)
            | style_inline_all(text, length, true)) != 0
           ? STYLE_INLINE_ALL : 0u)
        | (style_find_ignoring_case(text, "animation") != NULL
           ? STYLE_INLINE_ANIMATION : 0u);
    /* Nothing above allocates, so the memo the slot points into is still
       the sheet's; test anyway rather than rely on that. */
    if (slot != NULL && sheet->inline_scans != NULL) {
        slot->hash = hash;
        slot->length = (uint8_t) length;
        slot->facts = (uint8_t) facts;
        memcpy(slot->text, text, length);
    }
    return facts;
}

/* The animation layer: over every normal declaration of the author's and
   under the important ones. */
__attribute__((noinline))
static void style_apply_animations(const Stylesheet *sheet,
                                   lxb_dom_node_t *node, PseudoElement pseudo,
                                   ComputedStyle *style,
                                   const ComputedStyle *parent,
                                   bool root_element)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    size_t length = 0;
    /* A style asked for as if the focus were elsewhere starts nothing. */
    const char *text = scratch->animation_ready || style_focus_overridden()
        ? style_animation_text(sheet, node, pseudo, &length)
        : style_animation_layer(sheet, node, pseudo, &length);
    scratch->animation_ready = true;
    if (text == NULL) return;
    /* The modern properties read this text after the style attribute's. */
    if (pseudo == PSEUDO_NONE) scratch->inline_modern_present = true;
    if (style_text_has_logical_property(text, length))
        style_record_logical_axes(sheet, style);
    if (style_text_has_font_relative_unit(text, length)) {
        scratch->font_relative_applied = true;
        scratch->non_font_relative_applied = true;
    }
    ComputedStyle values = *style;
    if (!scratch->font_resolution_locked) {
        resolve_font_size(&values, parent, root_element);
        scratch->font_resolution_inherited =
            (computed_style_font_size_fixed(&values) + 32) / 64;
        scratch->font_resolution_active = true;
        values = *style;
    }
    uint64_t mask = 0, mask_high = 0, inherit = 0;
    (void) style_parse_declarations((Stylesheet *) sheet, text, length,
                                    &values, &mask, &mask_high, &inherit,
                                    false, 0, NULL, NULL);
    apply_values((Stylesheet *) sheet, style, &values, mask, mask_high,
                 parent);
    apply_inherited(sheet, node, style, parent, inherit, mask, mask_high);
    /* A ticker waits outside its box behind a padding as wide as the box.
       Standing still it would never come in. */
    int wide = 0;
    size_t tail = sizeof(STYLE_ANIMATION_STILL) - 1u;
    if (length >= tail
        && memcmp(text + length - tail, STYLE_ANIMATION_STILL, tail) == 0
        && style_length_resolve(sheet, style->padding.left, 1000, &wide)
        && wide >= 1000
        && style_length_resolve(sheet, style->padding.left, 0, &wide)
        && wide == 0) style->padding.left = 0;
}

static ComputedStyle style_apply_node_cascade_inner(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const ComputedStyle *parent, bool root_element, bool trace_position);

/* One node's cascade: the DOM is fixed for its duration, so class lists
   tokenized during it stay valid; a fresh outermost scope forgets them. */
static ComputedStyle style_apply_node_cascade(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const ComputedStyle *parent, bool root_element, bool trace_position)
{
    style_class_tokens_scope_begin(sheet);
    ComputedStyle style = style_apply_node_cascade_inner(
        sheet, node, parent, root_element, trace_position);
    style_class_tokens_scope_end(sheet);
    return style;
}

static ComputedStyle style_apply_node_cascade_inner(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const ComputedStyle *parent, bool root_element, bool trace_position)
{
    ComputedStyle style = default_style(sheet, node, parent);
    if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        apply_presentational_attributes(sheet, node, &style);
    }
    if (sheet != NULL && sheet->resolve_scratch->logical_axes_locked) {
        style.filter_code = (uint8_t) (
            (style.filter_code
             & ~(STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL))
            | sheet->resolve_scratch->logical_axes);
    }
    if (sheet == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return style;
    struct StyleLayerBase saved_layer_base;
    bool had_layer_base = sheet->layer_base != NULL;
    bool saved_layer_valid = had_layer_base && sheet->layer_base->key != 0;
    if (saved_layer_valid) saved_layer_base = *sheet->layer_base;
    if (had_layer_base) sheet->layer_base->key = 0;

    /* A retained exact match list skips subject preparation, index planning
       and every candidate evaluation; the rules are replayed per range. */
    const StyleRetainedMatchEntry *retained =
        style_retained_lookup(sheet, node, PSEUDO_NONE);
    /* Resolving declarations can recurse into another node's style and grow
       the dense payload array. Keep this exact list independent of that
       optional allocation (and of nested cache invalidation). */
    StyleRetainedMatchEntry retained_copy;
    if (retained != NULL) {
        retained_copy = *retained;
        retained = &retained_copy;
    }
    bool record = retained == NULL && style_retained_begin(sheet);
    StyleMatchSubject subject = {0};
    StyleRuleIndexPlan index_plan;
    style_rule_index_plan_reset(&index_plan);
    uint32_t candidate_list[STYLE_RULE_INDEX_LIST_CAPACITY];
    if (retained == NULL) {
        subject = style_match_subject(sheet, node);
        style_rule_index_plan(
            sheet, &subject, PSEUDO_NONE, candidate_list,
            STYLE_RULE_INDEX_LIST_CAPACITY, &index_plan);
    }
    bool shadow_contexts = style_node_meets_shadow_contexts(sheet, node);
    style_apply_matching_range(
        sheet, parent, node, &subject, &index_plan, PSEUDO_NONE,
        sheet->cascade_starts[CASCADE_AUTHOR_NORMAL],
        sheet->cascade_ends[CASCADE_AUTHOR_NORMAL], &style, trace_position,
        retained, record, shadow_contexts, NULL);
    size_t length = 0;
    const char *inline_css = sheet->block_inline_style_attributes
            && !document_style_attribute_cssom_authorized(node)
        ? NULL : document_attribute(node, "style", &length);
    uint64_t inline_important_mask = 0;
    uint64_t inline_important_mask_high = 0;
    uint64_t inline_important_inherit = 0;
    uint64_t inline_normal_revert_rule_mask[2] = {0};
    uint64_t inline_normal_revert_rule_mask_high[2] = {0};
    uint64_t inline_important_revert_rule_mask[2] = {0};
    uint64_t inline_important_revert_rule_mask_high[2] = {0};
    /* Only elements with a style attribute need this snapshot of the
       cascade so far (344 bytes); it is read under the same condition. */
    ComputedStyle inline_important_values;
    uint16_t inline_important_all = 0;
    if (inline_css != NULL) {
        unsigned facts = style_inline_text_facts(sheet, inline_css, length);
        if ((facts & STYLE_INLINE_MODERN) != 0)
            sheet->resolve_scratch->inline_modern_present = true;
        if ((facts & STYLE_INLINE_ANIMATION) != 0)
            sheet->resolve_scratch->animation_seen = true;
        if ((facts & STYLE_INLINE_ALL) != 0) {
            /* The parser drops what precedes it at its importance. */
            uint16_t all = style_inline_all(inline_css, length, false);
            if (all != 0) style_apply_all(sheet, node, all, &style, parent);
            inline_important_all = style_inline_all(inline_css, length, true);
        }
        inline_important_values = style;
        if ((facts & STYLE_INLINE_LOGICAL) != 0) {
            style_record_logical_axes(sheet, &style);
        }
        if ((facts & STYLE_INLINE_FONT_RELATIVE) != 0) {
            sheet->resolve_scratch->font_relative_applied = true;
            sheet->resolve_scratch->non_font_relative_applied = true;
        }
        /* Inline non-font em values use the element font selected by the
           cascade. During the correction pass that final basis is locked;
           otherwise use the cascade-so-far basis. The split parser's own
           declaration pre-scan still wins for an absolute font-size in the
           style attribute itself. */
        if (!sheet->resolve_scratch->font_resolution_locked) {
            ComputedStyle inline_basis_style = style;
            resolve_font_size(&inline_basis_style, parent, root_element);
            sheet->resolve_scratch->font_resolution_inherited =
                (computed_style_font_size_fixed(&inline_basis_style) + 32)
                / 64;
            sheet->resolve_scratch->font_resolution_active = true;
        }
        uint64_t mask = 0;
        uint64_t mask_high = 0;
        uint64_t inherit_mask = 0;
        ComputedStyle values = style;
        (void) style_parse_declarations_split(
            (Stylesheet *) sheet, inline_css, length, &values, &mask,
            &mask_high, &inherit_mask, &inline_important_values,
            &inline_important_mask, &inline_important_mask_high,
            &inline_important_inherit,
            inline_normal_revert_rule_mask,
            inline_normal_revert_rule_mask_high,
            inline_important_revert_rule_mask,
            inline_important_revert_rule_mask_high);
        uint64_t inline_revert_rule_mask =
            inline_important_revert_rule_mask[0]
            | (inline_normal_revert_rule_mask[0]
               & ~(inline_important_mask
                   | inline_important_inherit));
        uint64_t inline_revert_rule_mask_high =
            inline_important_revert_rule_mask_high[0]
            | (inline_normal_revert_rule_mask_high[0]
               & ~inline_important_mask_high);
        mask &= ~inline_revert_rule_mask;
        mask_high &= ~inline_revert_rule_mask_high;
        inherit_mask &= ~inline_revert_rule_mask;
        inline_important_mask &= ~inline_revert_rule_mask;
        inline_important_mask_high &= ~inline_revert_rule_mask_high;
        inline_important_inherit &= ~inline_revert_rule_mask;
        apply_values((Stylesheet *) sheet, &style, &values, mask, mask_high,
                     parent);
        if (mask & S_FONT_FAMILY) style.font_family_inline = true;
        apply_inherited(sheet, node, &style, parent, inherit_mask, mask,
                        mask_high);
    }
    if (sheet->has_motion_keyframes && sheet->resolve_scratch->animation_seen)
        style_apply_animations(sheet, node, PSEUDO_NONE, &style, parent,
                               root_element);
    style_apply_matching_range(
        sheet, parent, node, &subject, &index_plan, PSEUDO_NONE,
        sheet->cascade_starts[CASCADE_USER_NORMAL],
        sheet->cascade_ends[CASCADE_USER_NORMAL], &style, false,
        retained, record, shadow_contexts, NULL);
    StyleInlineImportant inline_important = {
        &inline_important_values, inline_important_mask,
        inline_important_mask_high, inline_important_inherit,
        inline_important_all
    };
    style_apply_matching_range(
        sheet, parent, node, &subject, &index_plan, PSEUDO_NONE,
        sheet->cascade_starts[CASCADE_AUTHOR_IMPORTANT],
        sheet->cascade_ends[CASCADE_AUTHOR_IMPORTANT], &style, false,
        retained, record, shadow_contexts,
        inline_css != NULL ? &inline_important : NULL);
    style_apply_matching_range(
        sheet, parent, node, &subject, &index_plan, PSEUDO_NONE,
        sheet->cascade_starts[CASCADE_USER_IMPORTANT],
        sheet->cascade_ends[CASCADE_USER_IMPORTANT], &style, false,
        retained, record, shadow_contexts, NULL);
    if (record) style_retained_commit(sheet, node, PSEUDO_NONE);
    /* The root element is blockified (CSS Display 2.8). */
    if (style.display == DISPLAY_INLINE && node->local_name == LXB_TAG_HTML
        && node->parent != NULL
        && node->parent->type == LXB_DOM_NODE_TYPE_DOCUMENT)
        style.display = DISPLAY_BLOCK;
    /* A shadow root's carrier has no box. It hands `inherit` in its tree the
       host's values; its own position would make it a containing block. */
    if (parent != NULL && style.display == DISPLAY_CONTENTS
        && document_node_is_shadow_carrier(node))
        apply_values((Stylesheet *) sheet, &style, parent,
                     S_INHERIT_COPIED
                         & ~(S_POSITION | S_TOP | S_RIGHT | S_BOTTOM | S_LEFT
                             | S_OVERFLOW_X | S_OVERFLOW_Y), 0, parent);
    if (style.display != DISPLAY_NONE) {
        /* Over everything on the page, whatever z-index the author gave. */
        StyleTopLayer layer = style_top_layer(node);
        if (layer != STYLE_TOP_LAYER_NONE) {
            style.has_z_index = true;
            unsigned order = document_modal_order(node);
            style.z_index = STYLE_TOP_LAYER_Z_INDEX
                + (layer == STYLE_TOP_LAYER_POPOVER ? STYLE_TOP_LAYER_MODALS + 1
                   : order < STYLE_TOP_LAYER_MODALS ? (int) order
                   : STYLE_TOP_LAYER_MODALS);
            if (!style.out_of_flow) style.fixed_position = true;
        }
    }
    if (sheet->fullscreen_node == node) {
        /* The PSP has no compositor top layer. Apply the bounded equivalent
           after the author cascade so a fullscreen request always owns the
           existing 480x272 page viewport without rewriting author styles. */
        style.display = DISPLAY_BLOCK;
        style.hidden = false;
        style.visibility_hidden = false;
        style.fixed_position = true;
        style.relative_position = false;
        style.sticky_position = false;
        style.out_of_flow = true;
        style.has_top = true;
        style.has_right = true;
        style.has_bottom = true;
        style.has_left = true;
        style.top = style.right = style.bottom = style.left = 0;
        style.inset_percent_mask = 0;
        style.margin.top = style.margin.right = 0;
        style.margin.bottom = style.margin.left = 0;
        style.has_width = true;
        style.width_percent = true;
        style.width = 100;
        style.has_height = true;
        style.height_percent = true;
        style.height = 100;
        style.has_z_index = true;
        style.z_index = INT_MAX;
        style.opacity = UINT8_MAX;
    }
    if (saved_layer_valid) *sheet->layer_base = saved_layer_base;
    else if (had_layer_base) sheet->layer_base->key = 0;
    return style;
}

/* True when a candidate rule that can generate `pseudo` (and, when
   `require_image` is true, also a candidate rule that can supply a
   background/mask image URL) matches `node`. Because selector matching here
   does not gate on @container state, it stays sound even when container
   queries are present in the stylesheet. */
static bool style_plan_check_pseudo(const Stylesheet *sheet,
                                    lxb_dom_node_t *node,
                                    const StyleMatchSubject *subject,
                                    const StyleRuleIndexPlan *plan,
                                    PseudoElement pseudo,
                                    bool require_image)
{
    if (!plan->ready) return true;
    const StyleWideBloom *ancestor_bloom = !plan->ancestor_bloom_ready ? NULL
        : (plan->ancestor_bloom != NULL
            ? plan->ancestor_bloom : &plan->ancestor_bloom_storage);
    bool is_root = subject->tag_id == LXB_TAG_HTML
        || (subject->tag != NULL
            && span_equal(subject->tag, subject->tag_length, "html"));
    int has_focus = -1;
    int is_host = -1;
    uint64_t ancestor_tokens = 0;
    bool ancestor_tokens_ready = false;
    bool has_generate = false;
    bool has_image = !require_image;
    for (size_t i = 0; i <= plan->count; i++) {
        bool listed = i == plan->count;
        uint32_t begin = listed ? 0 : plan->ranges[i].begin;
        uint32_t end = listed ? (uint32_t) plan->list_count
            : plan->ranges[i].end;
        for (uint32_t at = begin; at < end; at++) {
            uint32_t index = listed ? plan->list[at]
                : sheet->rule_index_entries[at];
            if (index >= sheet->count) return true;
            const StyleRuleFilter *filter = &sheet->rule_filters[index];
            bool want_generate = !has_generate && filter->pseudo_generate;
            bool want_image = !has_image && filter->pseudo_image;
            if (!want_generate && !want_image) continue;
            const StyleRule *rule = &sheet->rules[index];
            if (rule->pseudo != pseudo) continue;
            if (filter->requires_root && !is_root) continue;
            if (filter->requires_focus) {
                if (has_focus < 0)
                    has_focus = style_node_has_focus_marker(node) ? 1 : 0;
                if (!has_focus) continue;
            }
            if (filter->requires_host) {
                if (is_host < 0)
                    is_host = document_shadow_carrier_of_host(node) != NULL
                        ? 1 : 0;
                if (!is_host) continue;
            }
            if ((!filter->subject_attributes || plan->attribute_bloom_ready)
                && style_token_bloom_missing(
                    filter->compound, plan->compound_bloom))
                continue;
            if (ancestor_bloom != NULL
                && style_ancestor_filter_missing(
                    filter->ancestors, ancestor_bloom))
                continue;
            if (!style_candidate_ancestor_token_possible(
                    sheet, index, node, &ancestor_tokens,
                    &ancestor_tokens_ready))
                continue;
            if (style_rule_selector_matches_subject(sheet, index, node, subject)) {
                if (filter->pseudo_generate) has_generate = true;
                if (filter->pseudo_image) has_image = true;
                if (has_generate && has_image) return true;
            }
        }
    }
    return false;
}

bool style_node_pseudo_rules_may_affect_discovery(const Stylesheet *sheet,
                                                  lxb_dom_node_t *node)
{
    if (sheet == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return true;
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    uint8_t summary = style_pseudo_summary_bits(sheet);
    uint8_t possible = (uint8_t) (
        summary & ((1u << PSEUDO_BEFORE) | (1u << PSEUDO_AFTER)));
    if (possible == 0) return false;
    if (!sheet->rule_index_ready || sheet->rule_index_entries == NULL
        || sheet->rule_filters == NULL) return true;
    StyleMatchSubject subject = style_match_subject(sheet, node);
    uint32_t list[STYLE_RULE_INDEX_LIST_CAPACITY];
    for (PseudoElement p = PSEUDO_BEFORE; p <= PSEUDO_AFTER; p++) {
        if ((possible & (1u << p)) == 0) continue;
        StyleRuleIndexPlan plan;
        style_rule_index_plan(
            sheet, &subject, p, list, STYLE_RULE_INDEX_LIST_CAPACITY, &plan);
        if (style_plan_check_pseudo(sheet, node, &subject, &plan, p, false))
            return true;
    }
    return false;
}

uint8_t style_node_pseudo_image_mask(const Stylesheet *sheet,
                                     lxb_dom_node_t *node)
{
    uint8_t all = (uint8_t) ((1u << PSEUDO_BEFORE) | (1u << PSEUDO_AFTER));
    if (sheet == NULL || node == NULL
        || node->type != LXB_DOM_NODE_TYPE_ELEMENT) return all;
    stylesheet_prepare_rule_index((Stylesheet *) sheet);
    uint8_t summary = style_pseudo_summary_bits(sheet);
    uint8_t possible = (uint8_t) (summary & (summary >> 4) & all);
    if (possible == 0) return 0;
    if (!sheet->rule_index_ready || sheet->rule_index_entries == NULL
        || sheet->rule_filters == NULL) return possible;
    StyleMatchSubject subject = style_match_subject(sheet, node);
    uint32_t list[STYLE_RULE_INDEX_LIST_CAPACITY];
    uint8_t mask = 0;
    for (PseudoElement p = PSEUDO_BEFORE; p <= PSEUDO_AFTER; p++) {
        if ((possible & (1u << p)) == 0) continue;
        StyleRuleIndexPlan plan;
        style_rule_index_plan(
            sheet, &subject, p, list, STYLE_RULE_INDEX_LIST_CAPACITY, &plan);
        if (style_plan_check_pseudo(sheet, node, &subject, &plan, p, true))
            mask |= (uint8_t) (1u << p);
    }
    return mask;
}

/* A multiplier, percentage or em line-height is parsed as negative
   thousandths and becomes device pixels here, once the element's own used
   font size is known. Shared by elements and pseudo-elements: a consumer sees
   either pixels, zero for `normal`, or STYLE_LINE_HEIGHT_ZERO. */
static void resolve_relative_line_height(ComputedStyle *style)
{
    if (style->line_height >= 0
        || style->line_height == STYLE_LINE_HEIGHT_ZERO) return;
    int64_t factor = -(int64_t) style->line_height;
    bool number = style->line_height > STYLE_LINE_HEIGHT_RELATIVE;
    if (!number) factor += STYLE_LINE_HEIGHT_RELATIVE;
    style->line_height_factor = !number ? 0
        : (uint16_t) (factor > UINT16_MAX ? UINT16_MAX : factor);
    /* Computed unitless line-height can land just below an integer after
       its bounded thousandth representation (for example GOV.UK's
       21px * 1.190476...). Round the used device-pixel height instead of
       systematically shaving the final pixel from every such line. */
    style->line_height = style_multiply_add_divide(
        computed_style_font_size_fixed(style), (int) factor, 32000, 64000);
}

/* The line height of a resolved style, 26.6 pixels. The fonts are the
   layout's, so `normal` is what the common ones come to. */
static int style_line_height_basis(const ComputedStyle *style)
{
    if (style == NULL) return STYLE_DEFAULT_FONT_PX * 64 * 23 / 20;
    if (style->line_height == STYLE_LINE_HEIGHT_ZERO) return 1;
    if (style->line_height > 0) return style->line_height * 64;
    return computed_style_font_size_fixed(style) / 20 * 23;
}

static uint32_t style_own_color(const ComputedStyle *style)
{
    return style == NULL ? UINT32_C(0xff000000)
        : (uint32_t) style->color_alpha << 24 | style->color;
}

/* Colors that depend on the element's own were first computed from its
   parent's. Whether they have to be again, from the cascaded ones. */
static TILEFINCH_OUT_OF_LINE bool style_settle_color_basis(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const ComputedStyle *style, const ComputedStyle *parent)
{
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    uint32_t color = style_own_color(style);
    bool dark = scratch->color_scheme_dark;
    char value[STYLE_RETAINED_VALUE_CAPACITY];
    if (pseudo == PSEUDO_NONE && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && (sheet->modern_property_mask & STYLE_MODERN_COLOR_SCHEME) != 0
        && style_retained_property_value(
               sheet, node, "color-scheme", sizeof("color-scheme") - 1u,
               value, sizeof(value)))
        dark = style_scheme_is_dark(value, parent);
    if (color == scratch->color_basis && dark == scratch->color_scheme_dark)
        return false;
    scratch->color_basis = color;
    scratch->color_scheme_dark = dark;
    return true;
}

/* The same of a style still in the cascade. */
static TILEFINCH_OUT_OF_LINE int style_cascaded_line_height_basis(
    const ComputedStyle *style, const ComputedStyle *parent, bool root)
{
    ComputedStyle resolved = *style;
    resolve_font_size(&resolved, parent, root);
    resolve_relative_line_height(&resolved);
    return style_line_height_basis(&resolved);
}

static ComputedStyle style_for_node_scoped(const Stylesheet *sheet,
                                           lxb_dom_node_t *node,
                                           const ComputedStyle *parent);

static void style_materialize_generated_scalar(
    const Stylesheet *sheet, ComputedStyle *style)
{
    if (style->generated_attr_length != STYLE_GENERATED_SCALAR_LENGTH) return;
    style->generated_text = style_store_generated_text(
        (Stylesheet *) sheet, style->generated_scalar, 3);
    memset(&style->generated_attr, 0, sizeof(style->generated_attr));
    style->generated_attr_length = 0;
    if (style->generated_text == NULL) style->generated_text_length = 0;
}

static void style_finish_node_paint(const Stylesheet *sheet, ComputedStyle *style,
                                    const ComputedStyle *parent, bool box)
{
    if (style->border_color == UINT32_MAX) {
        style->border_color = style->color;
        style->border_alpha = style->color_alpha;
    }
    if (box && style->background_current_color) {
        style->background = style->color;
        style->background_alpha = style->color_alpha;
        style->has_background = style->color_alpha != 0;
    }
    if (computed_style_paint_stack_id(style) != 0)
        style_finish_text_paint((Stylesheet *) sheet, style, parent);
    if ((style->text_decoration_state & STYLE_TEXT_OFFSET_EM) != 0)
        style_finish_underline_offset(style);
}

/* Fast inherited style for non-element (text) nodes: no CSS selector or
   presentational attribute can match them, so computing inherited fields
   directly avoids rule-index setup and keeps them out of L1/L2 style caches. */
ComputedStyle style_for_non_element(const Stylesheet *sheet,
                                    lxb_dom_node_t *node,
                                    const ComputedStyle *parent)
{
    ComputedStyle style = style_initial_inherited(sheet, parent);
    style_inherit_row_group(&style, parent);
    resolve_font_size(&style, parent, false);
    if (sheet != NULL && node != NULL && sheet->modern_property_mask != 0) {
        StyleModernLookup lookup = {0};
        style_apply_modern_properties(
            sheet, node, &lookup, parent, &style, false);
    }
    resolve_overflow_axes(&style);
    resolve_relative_line_height(&style);
    style_finish_node_paint(sheet, &style, parent, false);
    return style;
}

/* The whole resolution (cascade, retained modern properties, var() walks)
   is one class-token scope: those later steps test the same class lists
   against hundreds of candidate rules. */
ComputedStyle style_for_node(const Stylesheet *sheet, lxb_dom_node_t *node,
                             const ComputedStyle *parent)
{
#ifdef TILEFINCH_TEST_FAULTS
    tilefinch_test_faults()->style_for_node_calls++;
#endif
    if (node == NULL || node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        return style_for_non_element(sheet, node, parent);
    }
    style_class_tokens_scope_begin(sheet);
    ComputedStyle style = style_for_node_scoped(sheet, node, parent);
    style_materialize_generated_scalar(sheet, &style);
    style_class_tokens_scope_end(sheet);
    return style;
}

bool computed_style_same(const Stylesheet *sheet, const ComputedStyle *left,
                         const ComputedStyle *right)
{
    if (left == NULL || right == NULL) return false;
    StylePaintStack paint_left = style_paint_stack_copy(sheet, left);
    StylePaintStack paint_right = style_paint_stack_copy(sheet, right);
    if (memcmp(&paint_left, &paint_right, sizeof(paint_left)) != 0)
        return false;
    ComputedStyle a = *left, b = *right;
    computed_style_set_paint_stack_id(&a, 0);
    computed_style_set_paint_stack_id(&b, 0);
    return memcmp(&a, &b, sizeof(a)) == 0;
}

static ComputedStyle style_for_node_scoped(const Stylesheet *sheet,
                                           lxb_dom_node_t *node,
                                           const ComputedStyle *parent)
{
    /* The rule index is deliberately lazy: stylesheet_add_css* invalidates
       it and the next resolution rebuilds it here (tests assert this
       contract).  The cast covers only that idempotent build. */
    if (sheet != NULL) stylesheet_prepare_rule_index((Stylesheet *) sheet);
    if (sheet != NULL) {
        style_relative_selector_cache_begin((Stylesheet *) sheet);
    }
    bool root_element = style_is_root_element(node);
    StyleResolveScratch saved_scratch;
    if (sheet != NULL) {
        saved_scratch = *sheet->resolve_scratch;
        sheet->resolve_scratch->resolution_node = node;
        sheet->resolve_scratch->resolution_pseudo = PSEUDO_NONE;
        sheet->resolve_scratch->font_resolution_parent =
            root_element ? STYLE_DEFAULT_FONT_PX
            : (computed_style_font_size_fixed(parent) + 32) / 64;
        sheet->resolve_scratch->font_resolution_inherited =
            sheet->resolve_scratch->font_resolution_parent;
        sheet->resolve_scratch->font_resolution_root =
            root_element ? STYLE_DEFAULT_FONT_PX
            : (computed_style_root_font_size_fixed(parent) + 32) / 64;
        sheet->resolve_scratch->font_resolution_active = true;
        sheet->resolve_scratch->font_resolution_locked = false;
        sheet->resolve_scratch->font_ch_pending = false;
        sheet->resolve_scratch->line_height_basis =
            sheet->resolve_scratch->line_height_parent =
                style_line_height_basis(parent);
        sheet->resolve_scratch->color_basis =
            sheet->resolve_scratch->color_parent = style_own_color(parent);
        sheet->resolve_scratch->color_property = false;
        sheet->resolve_scratch->color_scheme_dark =
            parent != NULL && parent->color_scheme_dark;
        sheet->resolve_scratch->font_relative_applied = false;
        sheet->resolve_scratch->non_font_relative_applied = false;
        sheet->resolve_scratch->animation_seen = false;
        sheet->resolve_scratch->animation_ready = false;
        sheet->resolve_scratch->inline_modern_present = false;
        sheet->resolve_scratch->logical_applied = false;
        sheet->resolve_scratch->logical_axes_locked = false;
        sheet->resolve_scratch->logical_axes_mismatch = false;
        sheet->resolve_scratch->logical_axes = 0;
        /* Style attributes and presentational declarations are document
           sources even if style resolution is nested beneath an external
           deferred declaration. */
        sheet->resolve_scratch->current_image_source_base = NULL;
        sheet->resolve_scratch->current_image_source_referrer_policy = NULL;
        sheet->resolve_scratch->current_image_source_slot = 0;
        sheet->resolve_scratch->container_basis_active = false;
        sheet->resolve_scratch->container_basis_resolved = false;
    }
    uint32_t line_height_reads = sheet != NULL ? sheet->line_height_reads : 0;
    uint32_t color_basis_reads = sheet != NULL ? sheet->color_basis_reads : 0;
    ComputedStyle style = style_apply_node_cascade(
        sheet, node, parent, root_element, true);
    if (sheet != NULL && sheet->has_motion_keyframes) {
        if (!sheet->resolve_scratch->animation_seen)
            style_animation_drop(node, PSEUDO_NONE);
        else if (!sheet->resolve_scratch->animation_ready)
            /* Only an important rule declares it: its layer lies under what
               the cascade has just applied. */
            style = style_apply_node_cascade(
                sheet, node, parent, root_element, false);
    }
    if (sheet != NULL && sheet->resolve_scratch->logical_applied) {
        uint8_t final_axes = (uint8_t) (
            style.filter_code
            & (STYLE_WRITING_MODE_MASK | STYLE_DIRECTION_RTL));
        if (sheet->resolve_scratch->logical_axes_mismatch
            || sheet->resolve_scratch->logical_axes != final_axes) {
            sheet->resolve_scratch->logical_axes = final_axes;
            sheet->resolve_scratch->logical_axes_locked = true;
            sheet->resolve_scratch->logical_applied = false;
            sheet->resolve_scratch->logical_axes_mismatch = false;
            style = style_apply_node_cascade(
                sheet, node, parent, root_element, false);
        }
    }
    if (sheet != NULL
        && sheet->resolve_scratch->non_font_relative_applied) {
        ComputedStyle resolved_basis = style;
        resolve_font_size(&resolved_basis, parent, root_element);
        int final_basis =
            (computed_style_font_size_fixed(&resolved_basis) + 32) / 64;
        if (final_basis
            != sheet->resolve_scratch->font_resolution_parent) {
            /* Only nodes combining a non-font em/rem property with a changed
               computed font pay this second cascade. Locking the known final
               basis keeps the common inherited-font path single-pass while
               making cross-rule order irrelevant. */
            sheet->resolve_scratch->font_resolution_inherited = final_basis;
            sheet->resolve_scratch->font_resolution_locked = true;
            sheet->resolve_scratch->font_relative_applied = false;
            sheet->resolve_scratch->non_font_relative_applied = false;
            style = style_apply_node_cascade(
                sheet, node, parent, root_element, false);
        }
    }
    if (sheet != NULL && sheet->line_height_reads != line_height_reads) {
        int basis = style_cascaded_line_height_basis(&style, parent,
                                                     root_element);
        if (basis != sheet->resolve_scratch->line_height_basis) {
            sheet->resolve_scratch->line_height_basis = basis;
            style = style_apply_node_cascade(
                sheet, node, parent, root_element, false);
        }
    }
    if (sheet != NULL && root_element)
        ((Stylesheet *) sheet)->root_line_height =
            style_cascaded_line_height_basis(&style, parent, true);
    if (sheet != NULL && sheet->color_basis_reads != color_basis_reads
        && style_settle_color_basis(sheet, node, PSEUDO_NONE, &style, parent))
        style = style_apply_node_cascade(
            sheet, node, parent, root_element, false);
    resolve_font_size(&style, parent, root_element);
    if (sheet != NULL && sheet->modern_property_mask != 0) {
        /* No rule selects a text node, and most elements carry no key of
           a rule for most of these properties (the retained gate); those
           lookups could only miss. A style attribute is read whatever the
           gate says. */
        StyleModernLookup lookup = {0};
        StyleRetainedGate gate = {0};
        bool gated = false;
        if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            lookup.node = node;
            bool inline_modern = sheet->resolve_scratch->inline_modern_present;
            if (sheet->custom_rule_count == 0) {
                if (!inline_modern) lookup.node = NULL;
            } else {
                gate = style_retained_gate_begin(sheet, node);
                gated = true;
                if (!inline_modern)
                    lookup.absent = style_retained_gate_absent_bits(sheet, node);
            }
        }
        style_apply_modern_properties(
            sheet, node, &lookup, parent, &style, root_element);
        if (gated) style_retained_gate_end(sheet, gate);
    }
    resolve_sizing_em_lengths(&style);
    resolve_overflow_clip_margin(&style);
    resolve_overflow_axes(&style);
    int ua_block_margin = style.font_size;
    if ((style.margin.top == STYLE_LENGTH_NONE
         || style.margin.bottom == STYLE_LENGTH_NONE)
        && node->local_name == LXB_TAG_HR) {
        ua_block_margin = style.font_size / 2;
    } else if (
        (style.margin.top == STYLE_LENGTH_NONE
         || style.margin.bottom == STYLE_LENGTH_NONE)
        && node->local_name >= LXB_TAG_H1 && node->local_name <= LXB_TAG_H6) {
        static const uint8_t ratios[6] = {67, 83, 100, 133, 167, 233};
        unsigned ratio = ratios[node->local_name - LXB_TAG_H1];
        ua_block_margin = (int) (((int64_t) computed_style_font_size_fixed(&style)
                                 * ratio + 3200) / 6400);
    }
    if (style.margin.top == STYLE_LENGTH_NONE) {
        style.margin.top = ua_block_margin;
    }
    if (style.margin.right == STYLE_LENGTH_NONE) {
        style.margin.right = style.font_size;
    }
    if (style.margin.bottom == STYLE_LENGTH_NONE) {
        style.margin.bottom = ua_block_margin;
    }
    if (style.margin.left == STYLE_LENGTH_NONE) {
        style.margin.left = style.font_size;
    }
    resolve_relative_line_height(&style);
    /* Negative gap values retain an integral percentage until layout has
       the appropriate inline/block percentage basis. */
    style_finish_border_widths(&style);
    style_finish_node_paint(sheet, &style, parent, true);
    /* Shadow composition: a host's light child that the flat tree leaves
       out (unassigned, or assigned to a slot that does not render) has no
       box. Like closed <details> content this is a rendering constraint,
       applied after author CSS; getComputedStyle reports it as display
       none, where a browser would report the cascaded value. */
    if (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
        style.shadow_host =
            document_shadow_carrier_of_host(node) != NULL;
        if (parent != NULL && parent->shadow_host
            && style.display != DISPLAY_NONE) {
            const lxb_dom_node_t *carrier =
                document_shadow_carrier_of_host(node->parent);
            if (carrier != NULL && carrier != node
                && !document_shadow_light_child_rendered(carrier, node))
                style.display = DISPLAY_NONE;
        }
    }
    /* Closed disclosure content cannot be made visible by author display
       or positioning rules. This is a post-cascade rendering constraint. */
    if (node != NULL && node->parent != NULL
        && style_tag_is(node->parent, "details")
        && !lxb_dom_element_has_attribute(
               lxb_dom_interface_element(node->parent),
               (const lxb_char_t *) "open", 4)
        && document_details_summary(node->parent) != node)
        style.display = DISPLAY_NONE;
    /* `open` is a boolean attribute: Lexbor reports no value for the
       common valueless `<dialog open>`, so test presence, not a value.
       The HTML UA sheet's input[type=hidden i] display:none is
       !important, so no author rule gives a hidden input a box (layout
       skips it unconditionally). <template>'s display:none is an ordinary
       UA default (default_style) that author CSS overrides. */
    if ((style_tag_is(node, "dialog")
         && !lxb_dom_element_has_attribute(
                lxb_dom_interface_element(node),
                (const lxb_char_t *) "open", 4))
        || (node != NULL && node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->ns == LXB_NS_HTML && node->local_name == LXB_TAG_INPUT
            && style_input_is_hidden(node))) {
        style.display = DISPLAY_NONE;
    }
    /* SVG metadata elements never generate a rendering box.  This is a
       semantic constraint, rather than a user-agent display declaration, so
       author CSS must not turn them into ordinary HTML flow content. */
    if (style_tag_is(node, "title") || style_tag_is(node, "desc")) {
        for (lxb_dom_node_t *ancestor = node == NULL ? NULL : node->parent;
             ancestor != NULL; ancestor = ancestor->parent) {
            if (style_tag_is(ancestor, "svg")) {
                style.display = DISPLAY_NONE;
                break;
            }
        }
    }
    style_resolve_stretches(sheet, parent, &style);
    if (style.min_width < 0) style.min_width = 0;
    if (style.min_height < 0) style.min_height = 0;
    if (style.max_width < 0 && style.max_width != STYLE_LENGTH_NONE
        && style.max_width != STYLE_LENGTH_MIN_CONTENT) {
        style.max_width = 0;
    }
    if (style.max_height < 0 && style.max_height != STYLE_LENGTH_NONE) {
        style.max_height = 0;
    }
    if (style.has_height && style.height < 0
        && style.height != STYLE_LENGTH_NONE) style.height = 0;
    if (style.clip_rect_empty
        && (style.out_of_flow || style.fixed_position)) style.hidden = true;
    if ((style.has_transform && style.transform_scale_q14 == 0)
        || (parent != NULL && parent->transform_hides))
        style.transform_hides = true;
    style_compat_post_cascade(sheet, node, parent, &style);
    if (text_decoration_propagation_boundary(node, &style)) {
        style_set_ancestor_text_decoration(&style, false, 0);
        style.text_decoration_state &= ~STYLE_TEXT_STRUCK_ANCESTOR;
    }
    if (sheet != NULL) {
        if (sheet->resolve_scratch->font_ch_pending) {
            style.filter_code |= STYLE_FONT_CH_PENDING;
            unsigned font_slot = font_family_web_slot(style.font_family);
            if (font_slot < TILEFINCH_WEB_FONT_FAMILY_LIMIT) {
                stylesheet_use_web_font((Stylesheet *) sheet, font_slot,
                                        computed_style_font_weight(&style));
            }
        }
        *sheet->resolve_scratch = saved_scratch;
        style_relative_selector_cache_end((Stylesheet *) sheet);
    }
    return style;
}

ComputedStyle style_for_node_with_ch_basis(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const ComputedStyle *parent, int ch_basis)
{
    if (sheet == NULL || sheet->resolve_scratch == NULL || ch_basis <= 0) {
        return style_for_node(sheet, node, parent);
    }
    StyleResolveScratch saved = *sheet->resolve_scratch;
    sheet->resolve_scratch->font_ch_basis = ch_basis;
    sheet->resolve_scratch->font_ch_basis_active = true;
    ComputedStyle style = style_for_node(sheet, node, parent);
    *sheet->resolve_scratch = saved;
    style.filter_code &= ~STYLE_FONT_CH_PENDING;
    return style;
}

static ComputedStyle style_resolve_pseudo(const Stylesheet *sheet, lxb_dom_node_t *node,
                                        PseudoElement pseudo,
                                        const ComputedStyle *parent, bool layout_only)
{
    StyleMatchSubject subject = {0};
    StyleRuleIndexPlan index_plan;
    style_rule_index_plan_reset(&index_plan);
    uint32_t candidate_list[STYLE_RULE_INDEX_LIST_CAPACITY];
    const StyleRetainedMatchEntry *retained = NULL;
    StyleRetainedMatchEntry retained_copy;
    bool quotes = (parent == NULL || !parent->quotes_none)
        && style_pseudo_quotes(node, pseudo);
    if (quotes) layout_only = false;
    if (sheet != NULL && node != NULL && pseudo != PSEUDO_NONE) {
        retained = style_retained_lookup(sheet, node, pseudo);
        if (retained != NULL) {
            retained_copy = *retained;
            retained = &retained_copy;
        }
    }
    if (layout_only && sheet != NULL && node != NULL && pseudo != PSEUDO_NONE) {
        stylesheet_prepare_rule_index((Stylesheet *) sheet);
        if (retained != NULL) {
            if (pseudo == PSEUDO_MARKER ? retained->count == 0
                : style_retained_pseudo_absent(sheet, retained))
                return (ComputedStyle) {0};
        } else {
            if (style_pseudo_known_absent(sheet, node, pseudo))
                return (ComputedStyle) {0};
            subject = style_match_subject(sheet, node);
            style_rule_index_plan(
                sheet, &subject, pseudo, candidate_list,
                STYLE_RULE_INDEX_LIST_CAPACITY, &index_plan);
            /* This early exit belongs only to layout. Computed-style callers
               still receive inherited/default values for an absent pseudo.
               No candidate rule exists, so the exact retained list is
               empty: keep that answer across builds. */
            if (index_plan.ready && index_plan.count == 0
                && index_plan.list_count == 0) {
                if (style_retained_begin(sheet)) {
                    style_retained_commit(sheet, node, pseudo);
                }
                return (ComputedStyle) {0};
            }
            /* A universal reset such as `*, ::before, ::after { box-sizing }`
               leaves non-empty candidates that never set `content`. Skip the
               full cascade for layout when no candidate can generate a box. */
            if (index_plan.ready
                && (pseudo == PSEUDO_BEFORE || pseudo == PSEUDO_AFTER)) {
                bool may_generate = false;
                size_t checked = 0;
                for (size_t r = 0; r < index_plan.count && !may_generate; r++) {
                    for (uint32_t e = index_plan.ranges[r].begin;
                         e < index_plan.ranges[r].end; e++) {
                        if (++checked > 64u) {
                            may_generate = true;
                            break;
                        }
                        uint32_t idx = sheet->rule_index_entries[e];
                        if (style_declaration_may_generate(
                                stylesheet_rule_declaration(
                                    sheet, &sheet->rules[idx]))) {
                            may_generate = true;
                            break;
                        }
                    }
                }
                for (size_t l = 0; l < index_plan.list_count && !may_generate;
                     l++) {
                    if (++checked > 64u) {
                        may_generate = true;
                        break;
                    }
                    uint32_t idx = index_plan.list[l];
                    if (style_declaration_may_generate(
                            stylesheet_rule_declaration(
                                sheet, &sheet->rules[idx]))) {
                        may_generate = true;
                        break;
                    }
                }
                if (!may_generate) return (ComputedStyle) {0};
            }
        }
    }
    ComputedStyle style = style_initial_inherited(sheet, parent);
    if (style.root_font_size == 0) style.root_font_size = 16;
    if (pseudo == PSEUDO_PLACEHOLDER) style.color = 0x70757a;
    if (pseudo == PSEUDO_MARKER) {
        style.generated_content = true;
        style.generated_text = style_marker_default_text;
    }
    if (quotes) {
        static const char marks[4][4] = {
            "\xe2\x80\x9c", "\xe2\x80\x9d", "\xe2\x80\x98", "\xe2\x80\x99"
        };
        unsigned mark = pseudo == PSEUDO_AFTER;
        for (const lxb_dom_node_t *at = node->parent; at != NULL;
             at = at->parent)
            if (document_node_is_tag(at, LXB_TAG_Q)) mark |= 2u;
        style.generated_content = true;
        style.generated_text = marks[mark];
        style.generated_text_length = 3u;
    }
    if (pseudo == PSEUDO_BACKDROP
        && style_top_layer(node) == STYLE_TOP_LAYER_MODAL) {
        style.has_background = true;
        style.background = 0x000000;
        style.background_alpha = 26;
    }
    if (sheet == NULL || node == NULL || pseudo == PSEUDO_NONE) return style;
    if (!layout_only) stylesheet_prepare_rule_index((Stylesheet *) sheet);
    style_relative_selector_cache_begin((Stylesheet *) sheet);
    StyleResolveScratch saved_scratch = *sheet->resolve_scratch;
    sheet->resolve_scratch->resolution_node = node;
    sheet->resolve_scratch->resolution_pseudo = pseudo;
    sheet->resolve_scratch->container_basis_active = false;
    sheet->resolve_scratch->container_basis_resolved = false;
    sheet->resolve_scratch->font_resolution_parent =
        sheet->resolve_scratch->font_resolution_inherited =
            (computed_style_font_size_fixed(parent) + 32) / 64;
    sheet->resolve_scratch->font_resolution_root =
        (computed_style_root_font_size_fixed(parent) + 32) / 64;
    sheet->resolve_scratch->font_resolution_active = true;
    sheet->resolve_scratch->line_height_basis =
        sheet->resolve_scratch->line_height_parent =
            style_line_height_basis(parent);
    if (!sheet->resolve_scratch->color_basis_final) {
        sheet->resolve_scratch->color_basis = style_own_color(parent);
        sheet->resolve_scratch->color_scheme_dark =
            parent != NULL && parent->color_scheme_dark;
    }
    sheet->resolve_scratch->color_parent = style_own_color(parent);
    sheet->resolve_scratch->color_property = false;
    uint32_t color_basis_reads = sheet->color_basis_reads;
    sheet->resolve_scratch->current_image_source_base = NULL;
    sheet->resolve_scratch->current_image_source_referrer_policy = NULL;
    sheet->resolve_scratch->current_image_source_slot = 0;
    if (!layout_only && retained == NULL) {
        subject = style_match_subject(sheet, node);
        style_rule_index_plan(
            sheet, &subject, pseudo, candidate_list,
            STYLE_RULE_INDEX_LIST_CAPACITY, &index_plan);
    }
    bool record = retained == NULL && style_retained_begin(sheet);
    bool shadow_contexts = style_node_meets_shadow_contexts(sheet, node);
    struct StyleLayerBase saved_layer_base;
    bool had_layer_base = sheet->layer_base != NULL;
    bool saved_layer_valid = had_layer_base && sheet->layer_base->key != 0;
    if (saved_layer_valid) saved_layer_base = *sheet->layer_base;
    if (had_layer_base) sheet->layer_base->key = 0;
    const ComputedStyle initial_style = style;
    sheet->resolve_scratch->animation_seen = false;
    sheet->resolve_scratch->animation_ready = false;
    for (unsigned pass = 0; pass < 2u; pass++) {
        if (pass != 0) {
            style = initial_style;
            if (had_layer_base) sheet->layer_base->key = 0;
        }
        for (size_t phase = 0; phase < 4; phase++) {
            if (phase == CASCADE_AUTHOR_IMPORTANT && sheet->has_motion_keyframes
                && sheet->resolve_scratch->animation_seen)
                style_apply_animations(sheet, node, pseudo, &style, parent,
                                       false);
            style_apply_matching_range(
                sheet, parent, node, &subject, &index_plan, pseudo,
                sheet->cascade_starts[phase], sheet->cascade_ends[phase],
                &style, false, retained, pass == 0 && record, shadow_contexts,
                NULL);
        }
        if (!(sheet->has_motion_keyframes
              && sheet->resolve_scratch->animation_seen
              && !sheet->resolve_scratch->animation_ready))
            break;
    }
    if (record) style_retained_commit(sheet, node, pseudo);
    if (sheet->color_basis_reads != color_basis_reads
        && !sheet->resolve_scratch->color_basis_final
        && style_settle_color_basis(sheet, node, pseudo, &style, parent)) {
        sheet->resolve_scratch->color_basis_final = true;
        style = style_resolve_pseudo(sheet, node, pseudo, parent, false);
        if (saved_layer_valid) *sheet->layer_base = saved_layer_base;
        else if (had_layer_base) sheet->layer_base->key = 0;
        *sheet->resolve_scratch = saved_scratch;
        style_relative_selector_cache_end((Stylesheet *) sheet);
        return style;
    }
    if (sheet->has_motion_keyframes
        && !sheet->resolve_scratch->animation_seen)
        style_animation_drop(node, pseudo);
    resolve_font_size(&style, parent, false);
    resolve_sizing_em_lengths(&style);
    resolve_relative_line_height(&style);
    resolve_overflow_clip_margin(&style);
    style_materialize_generated_scalar(sheet, &style);
    if (!style.generated_expression && style.generated_attr != NULL
        && style.generated_attr_length != 0) {
        size_t attribute_length = 0;
        const char *attribute = document_attribute(
            node, style.generated_attr, &attribute_length);
        if (attribute != NULL && attribute_length != 0) {
            style.generated_text = attribute;
            style.generated_text_length = (uint16_t)
                style_generated_text_fit(attribute, attribute_length);
        } else {
            style.generated_text = NULL;
            style.generated_text_length = 0;
        }
    }
    style_finish_border_widths(&style);
    style_resolve_stretches(sheet, parent, &style);
    style_finish_node_paint(sheet, &style, parent, true);
    if (text_decoration_propagation_boundary(NULL, &style)) {
        style_set_ancestor_text_decoration(&style, false, 0);
        style.text_decoration_state &= ~STYLE_TEXT_STRUCK_ANCESTOR;
    }
    if (saved_layer_valid) *sheet->layer_base = saved_layer_base;
    else if (had_layer_base) sheet->layer_base->key = 0;
    *sheet->resolve_scratch = saved_scratch;
    style_relative_selector_cache_end((Stylesheet *) sheet);
    return style;
}

ComputedStyle style_for_pseudo(const Stylesheet *sheet, lxb_dom_node_t *node,
                               PseudoElement pseudo, const ComputedStyle *parent)
{
    style_class_tokens_scope_begin(sheet);
    ComputedStyle style = style_resolve_pseudo(
        sheet, node, pseudo, parent, false);
    style_class_tokens_scope_end(sheet);
    return style;
}

ComputedStyle style_for_layout_pseudo(const Stylesheet *sheet, lxb_dom_node_t *node,
                                      PseudoElement pseudo, const ComputedStyle *parent)
{
    style_class_tokens_scope_begin(sheet);
    ComputedStyle style = style_resolve_pseudo(
        sheet, node, pseudo, parent, true);
    style_class_tokens_scope_end(sheet);
    return style;
}

bool rule_fast_matches(const Stylesheet *sheet, const StyleRule *rule,
                       const StyleMatchSubject *subject)
{
    if (!rule->has_fast_key) return true;
    const char *fast_key = style_rule_fast_key(rule);
    if (fast_key == NULL) return true;
    return style_subject_key_matches(sheet, subject, rule->type, fast_key,
                                     rule->fast_key_length);
}
