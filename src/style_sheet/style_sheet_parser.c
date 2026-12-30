/* Stylesheet CSS parser: the rule walk with nesting, @layer,
   @font-face, @keyframes and the parsed-IR builder, the @media and
   @supports conditions it evaluates, and property-value support
   checks. Part of the style_sheet owner
   (src/style_sheet/style_sheet_private.h). */

#include "clip_shape.h"
#include "style_sheet_private.h"
#include "tilefinch/selector_syntax.h"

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
static bool supports_variable_syntax(const char *text, size_t length);
static bool web_font_format_supported(const char *text, size_t length);

static bool retained_presentation_length(Stylesheet *sheet,
                                         const char *value,
                                         size_t value_length,
                                         bool negative_allowed,
                                         bool percent_allowed)
{
    if (sheet == NULL) return false;
    StyleLength parsed = 0;
    bool percent = false;
    size_t programs = sheet->math_program_count;
    size_t instructions = sheet->math_instruction_count;
    /* A stroke is measured in user units: a number needs no unit there. */
    double number = 0.0;
    if (percent_allowed && style_math_scalar(NULL, value, value_length,
                                             STYLE_MATH_TYPE_NUMBER, &number))
        return negative_allowed || number >= 0.0;
    bool valid = parse_style_length(
        sheet, value, value_length, &parsed, &percent);
    style_math_restore(sheet, programs, instructions);
    return valid && (negative_allowed || parsed >= 0)
        && (percent_allowed || !percent);
}

static bool retained_presentation_value_supported(
    Stylesheet *sheet, const char *name, size_t name_length,
    const char *value, size_t value_length)
{
    trim(&value, &value_length);
    static const char *const css_wide[] = {
        "inherit", "initial", "unset", "revert", "revert-layer"
    };
    for (size_t i = 0; i < sizeof(css_wide) / sizeof(css_wide[0]); i++) {
        if (span_case_equal(value, value_length, css_wide[i])) return true;
    }
    bool paint = span_equal(name, name_length, "fill")
        || span_equal(name, name_length, "stroke");
    if (paint || span_equal(name, name_length, "stop-color")) {
        if ((paint && span_case_equal(value, value_length, "none"))
            || span_case_equal(value, value_length, "currentcolor")) {
            return true;
        }
        uint32_t color = 0;
        uint8_t alpha = 0;
        if (style_parse_color_with_alpha(
                sheet, value, value_length, &color, &alpha)) return true;
        /* NanoSVG resolves local paint servers after Tilefinch has applied
           the element cascade.  Keep the accepted grammar deliberately
           local: external paint-server URLs are not implemented. */
        return paint && value_length > 6
            && strncasecmp(value, "url(#", 5) == 0
            && value[value_length - 1] == ')'
            && memchr(value + 5, ')', value_length - 6) == NULL;
    }
    if (span_equal(name, name_length, "fill-opacity")
        || span_equal(name, name_length, "stroke-opacity")
        || span_equal(name, name_length, "stop-opacity")
        || span_equal(name, name_length, "opacity")) {
        /* Clamped when it is used. */
        double number = 0.0;
        return style_parse_number_or_percent(value, value_length, &number);
    }
    if (span_equal(name, name_length, "fill-rule")
        || span_equal(name, name_length, "clip-rule")) {
        return span_case_equal(value, value_length, "nonzero")
            || span_case_equal(value, value_length, "evenodd");
    }
    if (span_equal(name, name_length, "stroke-linecap")) {
        return span_case_equal(value, value_length, "butt")
            || span_case_equal(value, value_length, "round")
            || span_case_equal(value, value_length, "square");
    }
    if (span_equal(name, name_length, "stroke-linejoin")) {
        return span_case_equal(value, value_length, "miter")
            || span_case_equal(value, value_length, "round")
            || span_case_equal(value, value_length, "bevel");
    }
    if (span_equal(name, name_length, "stroke-miterlimit")) {
        double number = 0.0;
        return style_math_scalar(NULL, value, value_length,
                                 STYLE_MATH_TYPE_NUMBER, &number)
            && number >= 1.0;
    }
    if (span_equal(name, name_length, "stroke-width")) {
        return retained_presentation_length(
            sheet, value, value_length, false, true);
    }
    if (span_equal(name, name_length, "stroke-dashoffset")) {
        return retained_presentation_length(
            sheet, value, value_length, true, true);
    }
    if (span_equal(name, name_length, "stroke-dasharray")) {
        if (span_case_equal(value, value_length, "none")) return true;
        size_t count = 0;
        for (size_t at = 0; at < value_length;) {
            while (at < value_length
                   && (isspace((unsigned char) value[at])
                       || value[at] == ',')) at++;
            size_t start = at;
            while (at < value_length
                   && !isspace((unsigned char) value[at])
                   && value[at] != ',') at++;
            if (start == at
                || ++count > 32
                || !retained_presentation_length(
                    sheet, value + start, at - start, false, true)) {
                return false;
            }
        }
        return count != 0;
    }
    static const struct { const char *name, *values; } keywords[] = {
        {"text-anchor", "start|middle|end"},
        {"dominant-baseline", "auto|alphabetic|middle|central|hanging|"
         "mathematical|ideographic|text-before-edge|text-after-edge|"
         "text-top|text-bottom"},
        {"vector-effect", "none|non-scaling-stroke"},
        {"transform-box", "view-box|fill-box|stroke-box|content-box|"
         "border-box"}
    };
    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++)
        if (span_equal(name, name_length, keywords[i].name)) {
            unsigned words = style_word_set(value, value_length,
                                            keywords[i].values);
            return words != 0 && (words & (words - 1u)) == 0;
        }
    if (name_length > 7 && strncasecmp(name, "marker-", 7) == 0)
        return span_case_equal(value, value_length, "none")
            || (value_length > 4 && strncasecmp(value, "url(", 4) == 0);
    return span_equal(name, name_length, "paint-order")
        && (span_case_equal(value, value_length, "normal")
            || style_word_set(value, value_length, "fill|stroke|markers")
                != 0);
}

/* The stored (standard) name of a retained layout property, or NULL. */
static const char *retained_layout_property(const char *name,
                                            size_t name_length)
{
    int index = style_sparse_property_index(name, name_length);
    return index < 0 ? NULL : style_sparse_properties[index].name;
}

/* A value @supports denies, since nothing draws it, that is one all the
   same: an earlier declaration does not come back for it. */
__attribute__((noinline))
static bool sparse_valid_undrawn(Stylesheet *sheet, const char *name,
                                 const char *value, size_t length)
{
    if (strcmp(name, "mix-blend-mode") == 0)
        return style_word_set(value, length, "hue|saturation|color|luminosity"
                                             "|plus-lighter|plus-darker") != 0;
    if (strcmp(name, "container-type") == 0) {
        unsigned kinds = style_word_set(value, length,
                                        "scroll-state|size|inline-size");
        return (kinds & 1u) != 0 && kinds != 7u;
    }
    if (strcmp(name, "tab-size") == 0)
        return retained_presentation_length(sheet, value, length, false,
                                            false);
    bool clip = strcmp(name, "clip-path") == 0;
    bool rotate = strcmp(name, "rotate") == 0;
    if (!clip && !rotate && strcmp(name, "scale") != 0) return false;
    unsigned tokens = 0, numbers = 0, angles = 0, axes = 0, shapes = 0;
    size_t cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(value, length, &cursor, &start, &end)) {
        const char *word = value + start;
        size_t size = end - start, open = 0;
        double number = 0.0;
        tokens++;
        while (open < size && word[open] != '(') open++;
        if (clip) {
            shapes += open == size
                ? style_word_set(word, size,
                                 "border-box|padding-box|content-box"
                                 "|margin-box|fill-box|stroke-box|view-box")
                      != 0
                : style_word_set(word, open,
                                 "path|url|xywh|rect|shape|circle|ellipse"
                                 "|inset|polygon") != 0;
        } else if (style_parse_number_or_percent(word, size, &number)) {
            numbers++;
        } else if (rotate) {
            axes += style_word_set(word, size, "x|y|z") != 0;
            angles += style_parse_angle_degrees(word, size, false, &number);
        }
    }
    if (clip) return tokens == shapes && tokens <= 2u
        && (tokens == 2u
            || style_word_set(value, strcspn(value, "("),
                              "circle|ellipse|inset|polygon") == 0);
    if (!rotate) return numbers == tokens && tokens <= 3u;
    return angles == 1u && ((numbers == 3u && tokens == 4u)
                            || (axes == 1u && tokens == 2u));
}

/* Whether a declaration of sparse row `sparse` enters the cascade: an
   invalid one is dropped and cannot hide an earlier valid one. CSS-wide
   keywords pass, and so does a var() value, which is checked once
   substituted (style_retained_property_value). */
bool style_sparse_declaration_valid(const Stylesheet *owner, int sparse,
                                    const char *value, size_t value_length)
{
    if (sparse < 0 || supports_variable_syntax(value, value_length))
        return true;
    Stylesheet *sheet = (Stylesheet *) owner;
    char *normal = NULL;
    if (style_value_is_odd(value, value_length, true)) {
        size_t room = value_length * 2u + 16u;
        normal = budget_malloc(sheet->budget, room);
        if (normal == NULL) return true;
        size_t length = style_normalize_value(value, value_length, true,
                                              normal, room);
        if (length != 0) {
            value = normal;
            value_length = length;
        }
    }
    bool valid = style_supports_retained_layout_value(
            sheet, (size_t) sparse, value, value_length)
        || sparse_valid_undrawn(sheet, style_sparse_properties[sparse].name,
                                value, value_length);
    budget_free(sheet->budget, normal);
    return valid;
}
static bool stylesheet_prefers_dark;

void stylesheet_set_prefers_dark_color_scheme(bool dark)
{
    /* Media queries are evaluated when a sheet is built, so the page's
       rebuild is what restyles; retained computed styles must not wait for
       it to be noticed. */
    if (stylesheet_prefers_dark != dark) document_style_changed();
    stylesheet_prefers_dark = dark;
}

bool stylesheet_prefers_dark_color_scheme(void)
{
    return stylesheet_prefers_dark;
}

#ifdef TILEFINCH_HOST_VIEWS
#include "../host_scope.h"
#include "tilefinch/view.h"
#endif
#include "media_queries.inc"

static bool media_matches(const Stylesheet *sheet, const char *text, size_t length)
{
    return media_evaluate(sheet, text, length, 1.0,
                           sheet->viewport_width, sheet->viewport_height,
                           sheet->device_width, sheet->device_height);
}

static bool media_matches_for_parse(Stylesheet *sheet, const char *text,
                                    size_t length)
{
    bool viewport_dependent = false;
    bool matched = media_evaluate_tracked(
        sheet, text, length, 1.0,
        sheet->viewport_width, sheet->viewport_height,
        sheet->device_width, sheet->device_height, &viewport_dependent);
    if (viewport_dependent) sheet->has_viewport_media_query = true;
    return matched;
}

bool stylesheet_media_matches(const Stylesheet *sheet, const char *query,
                              size_t query_length)
{
    return sheet != NULL && query != NULL
           && media_matches(sheet, query, query_length);
}

bool stylesheet_media_matches_for_parse(Stylesheet *sheet, const char *query,
                                        size_t query_length)
{
    return sheet != NULL && query != NULL
           && media_matches_for_parse(sheet, query, query_length);
}

bool stylesheet_media_matches_viewport(int width, int height, double resolution,
                                       int device_width, int device_height,
                                       const char *query, size_t length)
{
    return width > 0 && height > 0 && isfinite(resolution) && resolution > 0
        && media_evaluate(NULL, query, length, resolution, width, height,
                          device_width, device_height);
}

size_t find_matching_brace(const char *css, size_t open, size_t length)
{
    int depth = 1;
    for (size_t i = open + 1; i < length;) {
        uint8_t cls = style_css_special[(unsigned char) css[i]];
        if (cls == 0) {
            i++;
        } else if (cls == 1u) {
            i = style_css_string_end(css, length, i);
        } else if (cls == 6u) {
            /* Escaped punctuation in generated selectors and declaration
               values is syntax-neutral. Without this, content:\"\" opens a
               phantom quote and the scan consumes the stylesheet suffix. */
            i += 2;
        } else if (cls == 2u && i + 1 < length && css[i + 1] == '*') {
            i += 2;
            while (i + 1 < length && !(css[i] == '*' && css[i + 1] == '/')) i++;
            i += 2;
        } else {
            if (cls == 3u) i = style_css_url_end(css, length, i);
            else if (css[i] == '{') depth++;
            else if (css[i] == '}' && --depth == 0) return i;
            i++;
        }
    }
    return length;
}

static bool supports_variable_syntax(const char *text, size_t length)
{
    if (text == NULL || length == 0) return false;
    unsigned parentheses = 0;
    char quote = 0;
    bool found = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char character = (unsigned char) text[i];
        if (quote != 0) {
            if (character == '\\' && i + 1 < length) i++;
            else if (character == (unsigned char) quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') {
            quote = (char) character;
            continue;
        }
        if (character == '/' && i + 1 < length && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < length
                   && !(text[i] == '*' && text[i + 1] == '/')) i++;
            if (i + 1 >= length) return false;
            i++;
            continue;
        }
        if (character == ';' || character == '{' || character == '}') {
            return false;
        }
        bool identifier_before = i != 0
            && (isalnum((unsigned char) text[i - 1])
                || text[i - 1] == '-' || text[i - 1] == '_');
        if (!identifier_before && i + 4 <= length
            && strncasecmp(text + i, "var(", 4) == 0) {
            size_t name = i + 4;
            while (name < length
                   && isspace((unsigned char) text[name])) name++;
            if (name + 2 >= length || text[name] != '-'
                || text[name + 1] != '-') return false;
            size_t end = name + 2;
            while (end < length) {
                unsigned char part = (unsigned char) text[end];
                if (isalnum(part) || part == '-' || part == '_'
                    || part >= 0x80u) {
                    end++;
                } else if (part == '\\' && end + 1 < length) {
                    end += 2;
                } else {
                    break;
                }
            }
            if (end == name + 2) return false;
            while (end < length
                   && isspace((unsigned char) text[end])) end++;
            if (end >= length || (text[end] != ',' && text[end] != ')')) {
                return false;
            }
            found = true;
        }
        if (character == '(') {
            if (++parentheses > 16) return false;
        } else if (character == ')') {
            if (parentheses == 0) return false;
            parentheses--;
        }
    }
    return found && quote == 0 && parentheses == 0;
}

static bool supports_implemented_property(const char *name,
                                          size_t name_length)
{
    return (name_length > 2 && name[0] == '-' && name[1] == '-')
        || style_retained_presentation_property(name, name_length) != NULL
        || retained_layout_property(name, name_length) != NULL
        || style_property_known(name, name_length);
}

static bool supports_ascii_identifier_list(const char *value, size_t length)
{
    bool in_identifier = false;
    bool saw_identifier = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char) value[i];
        if (isspace(c)) {
            in_identifier = false;
            continue;
        }
        if (!(isalnum(c) || c == '-' || c == '_') || (!in_identifier
            && isdigit(c))) return false;
        in_identifier = true;
        saw_identifier = true;
    }
    return saw_identifier;
}

static bool supports_positive_integer(const char *value, size_t length)
{
    if (length == 0 || length > 9) return false;
    unsigned result = 0;
    for (size_t i = 0; i < length; i++) {
        if (!isdigit((unsigned char) value[i])) return false;
        result = result * 10u + (unsigned) (value[i] - '0');
        if (result > 1000000u) return false;
    }
    return result != 0;
}

/* Keyword-only validators share the same bounded, exact match. */
static TILEFINCH_OUT_OF_LINE bool sparse_matches_keywords(
    const char *value, size_t length, const char *const *words, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (span_case_equal(value, length, words[i])) return true;
    }
    return false;
}

#define SPARSE_KEYWORDS(name, ...) \
    static bool sparse_supports_##name( \
        Stylesheet *sheet, const char *value, size_t length) \
    { \
        (void) sheet; \
        static const char *const words[] = { __VA_ARGS__ }; \
        return sparse_matches_keywords(value, length, words, \
                                       sizeof(words) / sizeof(words[0])); \
    }

/* @supports value checks for the sparse properties, one per validator
   named in STYLE_SPARSE_PROPERTIES. Each accepts exactly what the
   retained consumer of that property understands. */
static bool sparse_supports_clip_path(
    Stylesheet *sheet, const char *value, size_t length)
{
    char text[STYLE_CUSTOM_RESOLVED_CAPACITY];
    ClipShape shape;
    if (span_case_equal(value, length, "none")) return true;
    if (length >= sizeof(text)) return false;
    memcpy(text, value, length);
    text[length] = '\0';
    return clip_shape_parse(sheet, text, &shape);
}

static bool sparse_supports_clip(
    Stylesheet *sheet, const char *value, size_t length)
{
    char text[STYLE_RETAINED_VALUE_CAPACITY];
    ClipShape shape;
    if (span_case_equal(value, length, "auto")) return true;
    if (length >= sizeof(text)) return false;
    memcpy(text, value, length);
    text[length] = '\0';
    return clip_shape_parse_rect(sheet, text, &shape);
}

static bool sparse_supports_perspective(
    Stylesheet *sheet, const char *value, size_t length)
{
    return span_case_equal(value, length, "none")
        || retained_presentation_length(sheet, value, length, false, false);
}

SPARSE_KEYWORDS(user_select, "auto", "text", "none", "all")

static bool sparse_supports_touch_action(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    unsigned kinds = style_word_set(
        value, value_length, "auto|none|manipulation|pan-x|pan-left|pan-right"
                             "|pan-y|pan-up|pan-down|pinch-zoom");
    unsigned x = kinds & 0x38u, y = kinds & 0x1c0u;
    return kinds != 0 && (x & (x - 1u)) == 0 && (y & (y - 1u)) == 0
        && ((kinds & 7u) == 0 || (kinds & (kinds - 1u)) == 0);
}

static bool sparse_supports_text_size_adjust(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    double number = 0.0;
    return style_word_set(value, value_length, "auto|none") != 0
        || (value_length > 1u && value[value_length - 1u] == '%'
            && style_parse_number_or_percent(value, value_length, &number)
            && number >= 0.0);
}

SPARSE_KEYWORDS(resize, "none", "both", "horizontal", "vertical", "block",
                "inline")

SPARSE_KEYWORDS(field_sizing, "fixed", "content")

SPARSE_KEYWORDS(box_break, "slice", "clone")

static bool sparse_supports_text_wrap(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    unsigned kinds = style_word_set(value, value_length,
                                    "wrap|nowrap|auto|balance|pretty|stable");
    unsigned style = kinds & ~3u;
    return kinds != 0 && (kinds & 3u) != 3u && (style & (style - 1u)) == 0;
}

/* `[auto? [none | <length>]]`, up to `limit` times. */
static bool sparse_intrinsic_sizes(Stylesheet *sheet, const char *value,
                                   size_t value_length, size_t limit)
{
    size_t cursor = 0, start = 0, end = 0, lengths = 0;
    bool automatic = false;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        if (!automatic && span_case_equal(value + start, end - start,
                                          "auto")) {
            automatic = true;
            continue;
        }
        automatic = false;
        if (++lengths > limit
            || (!span_case_equal(value + start, end - start, "none")
                && !retained_presentation_length(
                    sheet, value + start, end - start, false, false))) {
            return false;
        }
    }
    return lengths != 0 && !automatic;
}

static bool sparse_supports_contain_intrinsic_size(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return sparse_intrinsic_sizes(sheet, value, value_length, 2);
}

static bool sparse_supports_contain_intrinsic_side(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return sparse_intrinsic_sizes(sheet, value, value_length, 1);
}

SPARSE_KEYWORDS(isolation, "auto", "isolate")

static bool sparse_supports_logical_radius(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    int code = 0;
    return style_radius_tokens(sheet, value, value_length, 0, &code);
}

static bool sparse_supports_translate(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "none")) return true;
    size_t cursor = 0, start = 0, end = 0, count = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        if (++count > 3
            || !retained_presentation_length(
                   sheet, value + start, end - start, true, count < 3))
            return false;
    }
    return count != 0;
}

/* Exactly what the retained display list applies. */
static bool sparse_supports_scale(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    char text[STYLE_RETAINED_VALUE_CAPACITY];
    if (value_length == 0 || value_length >= sizeof(text)) return false;
    memcpy(text, value, value_length);
    text[value_length] = '\0';
    double scale[2];
    return style_scale_value(text, scale);
}

static bool sparse_supports_rotate(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    char text[STYLE_RETAINED_VALUE_CAPACITY];
    if (value_length == 0 || value_length >= sizeof(text)) return false;
    memcpy(text, value, value_length);
    text[value_length] = '\0';
    uint8_t quadrants = 0;
    double angle = 0.0;
    return style_rotate_value_quadrants(text, &quadrants)
        || style_rotate_value_degrees(text, &angle);
}

static bool sparse_supports_cursor(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    static const char *const values[] = {
        "auto", "default", "none", "context-menu", "help", "pointer",
        "progress", "wait", "cell", "crosshair", "text",
        "vertical-text", "alias", "copy", "move", "no-drop",
        "not-allowed", "grab", "grabbing", "e-resize", "n-resize",
        "ne-resize", "nw-resize", "s-resize", "se-resize",
        "sw-resize", "w-resize", "ew-resize", "ns-resize",
        "nesw-resize", "nwse-resize", "col-resize", "row-resize",
        "all-scroll", "zoom-in", "zoom-out", "-webkit-grab",
        "-webkit-grabbing", "-webkit-zoom-in", "-webkit-zoom-out"
    };
    /* Images, each with an optional hot spot, before the keyword. */
    size_t item = 0, start = 0, end = 0;
    while (style_next_top_level(value, value_length, ',', &item, &start,
                                &end) && item <= value_length) {
        size_t cursor = 0, at = 0, stop = 0, words = 0;
        while (style_next_top_level_token(value + start, end - start, &cursor,
                                          &at, &stop)) {
            double number = 0.0;
            if (words++ == 0
                    ? !style_names_image_function(value + start + at,
                                                  stop - at)
                    : !style_parse_number_or_percent(value + start + at,
                                                     stop - at, &number))
                return false;
        }
        if (words != 1u && words != 3u) return false;
    }
    value += start;
    value_length = end - start;
    trim(&value, &value_length);
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        if (span_case_equal(value, value_length, values[i])) return true;
    }
    return false;
}

SPARSE_KEYWORDS(scroll_behavior, "auto", "smooth")

SPARSE_KEYWORDS(overflow_anchor, "auto", "none")

SPARSE_KEYWORDS(scrollbar_width, "auto", "thin", "none")

static bool sparse_supports_scrollbar_color(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "auto")) return true;
    size_t cursor = 0, start = 0, end = 0, colors = 0;
    while (style_next_top_level_token(value, value_length, &cursor, &start,
                                      &end)) {
        uint32_t color = 0;
        uint8_t alpha = 0;
        if (++colors > 2
            || (!span_case_equal(value + start, end - start, "currentcolor")
                && !style_parse_color_with_alpha(
                    sheet, value + start, end - start, &color, &alpha)))
            return false;
    }
    return colors == 2;
}

static bool sparse_overscroll_keyword(const char *value, size_t length)
{
    return span_case_equal(value, length, "auto")
        || span_case_equal(value, length, "contain")
        || span_case_equal(value, length, "none")
        || span_case_equal(value, length, "chain");
}

static bool sparse_supports_overscroll_behavior_axis(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return sparse_overscroll_keyword(value, value_length);
}

/* The shorthand takes one or two keywords. */
static bool sparse_supports_overscroll_behavior(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t split = 0;
    while (split < value_length
           && !isspace((unsigned char) value[split])) split++;
    size_t first_length = split;
    while (split < value_length
           && isspace((unsigned char) value[split])) split++;
    return sparse_overscroll_keyword(value, first_length)
        && (split >= value_length
            || sparse_overscroll_keyword(
                   value + split, value_length - split));
}

static bool sparse_supports_scroll_snap_type(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t split = 0;
    while (split < value_length
           && !isspace((unsigned char) value[split])) split++;
    bool axis = span_case_equal(value, split, "none")
        || span_case_equal(value, split, "x")
        || span_case_equal(value, split, "y")
        || span_case_equal(value, split, "block")
        || span_case_equal(value, split, "inline")
        || span_case_equal(value, split, "both");
    while (split < value_length
           && isspace((unsigned char) value[split])) split++;
    return axis && (split == value_length
        || span_case_equal(value + split, value_length - split,
                           "mandatory")
        || span_case_equal(value + split, value_length - split,
                           "proximity"));
}

static bool sparse_snap_alignment(const char *value, size_t length)
{
    return span_case_equal(value, length, "none")
        || span_case_equal(value, length, "start")
        || span_case_equal(value, length, "end")
        || span_case_equal(value, length, "center");
}

static bool sparse_supports_scroll_snap_align(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t split = 0;
    while (split < value_length
           && !isspace((unsigned char) value[split])) split++;
    bool first = sparse_snap_alignment(value, split);
    while (split < value_length
           && isspace((unsigned char) value[split])) split++;
    return first && (split == value_length
        || sparse_snap_alignment(value + split, value_length - split));
}

SPARSE_KEYWORDS(scroll_snap_stop, "normal", "always")

/* One to four lengths; scroll-padding also takes `auto`, scroll-margin
   also takes negative lengths. */
static bool sparse_scroll_box_lengths(
    Stylesheet *sheet, const char *value, size_t value_length,
    bool padding)
{
    size_t cursor = 0, start = 0, end = 0, count = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        if (++count > 4
            || (!(padding
                  && span_case_equal(value + start, end - start, "auto"))
                && !retained_presentation_length(
                    sheet, value + start, end - start, !padding, padding))) {
            return false;
        }
    }
    return count != 0;
}

static bool sparse_supports_scroll_padding(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return sparse_scroll_box_lengths(sheet, value, value_length, true);
}

static bool sparse_supports_scroll_margin(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return sparse_scroll_box_lengths(sheet, value, value_length, false);
}

static bool sparse_supports_scroll_padding_side(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return span_case_equal(value, value_length, "auto")
        || retained_presentation_length(
            sheet, value, value_length, false, true);
}

static bool sparse_supports_scroll_margin_side(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return retained_presentation_length(sheet, value, value_length, true,
                                        false);
}

static bool sparse_container_type_keyword(const char *value, size_t length)
{
    return span_case_equal(value, length, "normal")
        || span_case_equal(value, length, "size")
        || span_case_equal(value, length, "inline-size");
}

static bool sparse_supports_container_type(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return sparse_container_type_keyword(value, value_length);
}

static bool sparse_supports_container_name(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return span_case_equal(value, value_length, "none")
        || supports_ascii_identifier_list(value, value_length);
}

static bool sparse_supports_container(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    if (span_case_equal(value, value_length, "none")) return true;
    const char *slash = memchr(value, '/', value_length);
    /* Without a slash the token is a container name, even when it is
       spelled `inline-size`; the type remains its initial `normal`. */
    if (slash == NULL) {
        return supports_ascii_identifier_list(value, value_length);
    }
    const char *container_name = value;
    size_t container_name_length = (size_t) (slash - value);
    const char *container_type = slash + 1;
    size_t container_type_length =
        value_length - container_name_length - 1u;
    trim(&container_name, &container_name_length);
    trim(&container_type, &container_type_length);
    return supports_ascii_identifier_list(
               container_name, container_name_length)
        && sparse_container_type_keyword(
               container_type, container_type_length);
}

static bool sparse_supports_column_count(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return span_case_equal(value, value_length, "auto")
        || supports_positive_integer(value, value_length);
}

static bool sparse_supports_column_width(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return span_case_equal(value, value_length, "auto")
        || retained_presentation_length(
            sheet, value, value_length, false, true);
}

static bool sparse_supports_column_gap(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return span_case_equal(value, value_length, "normal")
        || retained_presentation_length(
            sheet, value, value_length, false, true);
}

SPARSE_KEYWORDS(column_span, "none", "all")

SPARSE_KEYWORDS(column_fill, "auto", "balance", "balance-all")

static bool sparse_supports_accent_color(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    uint32_t color = 0;
    return span_case_equal(value, value_length, "auto")
        || span_case_equal(value, value_length, "currentcolor")
        || style_parse_color(sheet, value, value_length, &color);
}

/* The longhands take one part of what the shorthand takes. */
static bool sparse_supports_column_rule(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    int width = 0;
    uint32_t color = 0;
    uint8_t alpha = 255;
    unsigned line_style = 0;
    return style_parse_border(sheet, value, value_length, &width, &color,
                              &alpha, &line_style, 1u) != 0;
}

/* A count, a width, or one of each in either order. */
static bool sparse_supports_columns(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    size_t separator = 0;
    while (separator < value_length
           && !isspace((unsigned char) value[separator])) separator++;
    const char *first = value;
    size_t first_length = separator;
    while (separator < value_length
           && isspace((unsigned char) value[separator])) separator++;
    if (separator == value_length) {
        return span_case_equal(first, first_length, "auto")
            || supports_positive_integer(first, first_length)
            || retained_presentation_length(
                sheet, first, first_length, false, true);
    }
    const char *second = value + separator;
    size_t second_length = value_length - separator;
    return (sparse_supports_column_count(sheet, first, first_length)
            && sparse_supports_column_width(sheet, second, second_length))
        || (sparse_supports_column_count(sheet, second, second_length)
            && sparse_supports_column_width(sheet, first, first_length));
}

/* The values below are those the modern resolver
   (style_apply_modern_properties) acts on, or accepts and resolves to a
   stable flat equivalent. */
SPARSE_KEYWORDS(hyphens, "none", "manual", "auto")

SPARSE_KEYWORDS(font_kerning, "auto", "normal", "none")
SPARSE_KEYWORDS(font_variant_numeric, "normal", "tabular-nums", "proportional-nums")

SPARSE_KEYWORDS(text_rendering, "auto", "optimizeSpeed", "optimizeLegibility",
                "geometricPrecision")

static bool sparse_supports_tab_size(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    double number = 0.0;
    if (value_length == 0 || value[value_length - 1u] == '%') return false;
    if (style_parse_number_or_percent(value, value_length, &number))
        return number >= 0.0;
    return retained_presentation_length(sheet, value, value_length, false,
                                        false);
}

static bool sparse_supports_mix_blend_mode(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    unsigned mode;
    (void) sheet;
    return style_mix_blend_mode(value, value_length, &mode);
}

static bool sparse_supports_backdrop_filter(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    char list[128];
    uint16_t ops[STYLE_FILTER_OP_LIMIT];
    if (span_case_equal(value, value_length, "none")) return true;
    if (value_length == 0 || value_length >= sizeof(list)) return false;
    memcpy(list, value, value_length);
    list[value_length] = '\0';
    const char *blur = style_find_ignoring_case(list, "blur(");
    if (blur != NULL) {
        size_t length = 0;
        for (unsigned depth = 1; blur[5 + length] != '\0'; length++) {
            if (blur[5 + length] == '(') depth++;
            else if (blur[5 + length] == ')' && --depth == 0) break;
        }
        if (length != 0 && !retained_presentation_length(
                sheet, blur + 5, length, false, false)) return false;
    }
    return style_parse_filter_ops(list, ops);
}

SPARSE_KEYWORDS(backface_visibility, "visible", "hidden")

SPARSE_KEYWORDS(transform_style, "flat", "preserve-3d")

static bool sparse_supports_color_scheme(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t cursor = 0, start = 0, end = 0, count = 0, only = 0;
    if (span_case_equal(value, value_length, "normal")) return true;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        const char *word = value + start;
        size_t word_length = end - start;
        if (!style_is_identifier(word, word_length)
            || span_case_equal(word, word_length, "normal")) return false;
        count++;
        /* `only` goes first or last. */
        if (span_case_equal(word, word_length, "only")
            && (++only > 1u || (start != 0 && end != value_length)))
            return false;
    }
    return count > only;
}

static bool sparse_supports_border_image(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    static const char *const words[] = {
        "none", "auto", "fill", "stretch", "repeat", "round", "space", "/"
    };
    size_t cursor = 0, start = 0, end = 0;
    unsigned images = 0, numbers = 0;
    while (style_next_top_level_token(value, value_length, &cursor,
                                      &start, &end)) {
        const char *word = value + start;
        size_t length = end - start;
        StyleGradient gradient = {0};
        images += memchr(word, '(', length) != NULL;
        const char *slash = memchr(word, '(', length) != NULL ? NULL
            : memchr(word, '/', length);
        if (slash != NULL) numbers = slash + 1 < word + length;
        else numbers += isdigit((unsigned char) *word) || *word == '.';
        if (images > 1u || numbers > 4u) return false;
        if (!isdigit((unsigned char) *word) && *word != '.' && *word != '/'
            && strncasecmp(word, "url(", 4) != 0
            && !sparse_matches_keywords(word, length, words,
                                        sizeof(words) / sizeof(words[0]))
            && !style_border_image_gradient(sheet, word, length, &gradient))
            return false;
    }
    return value_length != 0;
}

SPARSE_KEYWORDS(break_inside, "auto", "avoid", "avoid-page", "avoid-column")

static bool sparse_is_dashed_ident(const char *text, size_t length)
{
    if (length < 3u || text[0] != '-' || text[1] != '-') return false;
    for (size_t i = 2u; i < length; i++) {
        unsigned char c = (unsigned char) text[i];
        if (isspace(c) || c == ',' || c == ';' || c == ':' || c == '('
            || c == ')' || c == '{' || c == '}' || c == '[' || c == ']') {
            return false;
        }
    }
    return true;
}

static bool sparse_is_dashed_ident_list(const char *value, size_t length)
{
    size_t count = 0;
    size_t at = 0;
    while (at < length) {
        size_t start = at;
        while (at < length && value[at] != ',') at++;
        const char *item = value + start;
        size_t item_length = at - start;
        trim(&item, &item_length);
        if (!sparse_is_dashed_ident(item, item_length)) return false;
        count++;
        if (at < length) {
            at++;
            if (at == length) return false;
        }
    }
    return count != 0 && count <= 16u;
}

static bool sparse_supports_anchor_name(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return span_case_equal(value, value_length, "none")
        || sparse_is_dashed_ident_list(value, value_length);
}

static bool sparse_supports_anchor_scope(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return span_case_equal(value, value_length, "none")
        || span_case_equal(value, value_length, "all")
        || sparse_is_dashed_ident_list(value, value_length);
}

static bool sparse_supports_position_anchor(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return span_case_equal(value, value_length, "auto")
        || sparse_is_dashed_ident(value, value_length);
}

/* Returns axis group mask: 1 = horizontal/x, 2 = vertical/y, 4 = inline,
   8 = block, 16 = neutral (center/span-all), 32 = ambiguous logical
   (start/end/span-start/span-end/self-start/self-end), 0 = invalid. */
static unsigned sparse_position_area_token_group(const char *t, size_t n)
{
    if (span_case_equal(t, n, "center") || span_case_equal(t, n, "span-all"))
        return 16u;
    if (span_case_equal(t, n, "left") || span_case_equal(t, n, "right")
        || span_case_equal(t, n, "span-left")
        || span_case_equal(t, n, "span-right")
        || span_case_equal(t, n, "x-start") || span_case_equal(t, n, "x-end")
        || span_case_equal(t, n, "span-x-start")
        || span_case_equal(t, n, "span-x-end")
        || span_case_equal(t, n, "x-self-start")
        || span_case_equal(t, n, "x-self-end")
        || span_case_equal(t, n, "span-x-self-start")
        || span_case_equal(t, n, "span-x-self-end")) return 1u;
    if (span_case_equal(t, n, "top") || span_case_equal(t, n, "bottom")
        || span_case_equal(t, n, "span-top")
        || span_case_equal(t, n, "span-bottom")
        || span_case_equal(t, n, "y-start") || span_case_equal(t, n, "y-end")
        || span_case_equal(t, n, "span-y-start")
        || span_case_equal(t, n, "span-y-end")
        || span_case_equal(t, n, "y-self-start")
        || span_case_equal(t, n, "y-self-end")
        || span_case_equal(t, n, "span-y-self-start")
        || span_case_equal(t, n, "span-y-self-end")) return 2u;
    if (span_case_equal(t, n, "inline-start")
        || span_case_equal(t, n, "inline-end")
        || span_case_equal(t, n, "span-inline-start")
        || span_case_equal(t, n, "span-inline-end")
        || span_case_equal(t, n, "self-inline-start")
        || span_case_equal(t, n, "self-inline-end")
        || span_case_equal(t, n, "span-self-inline-start")
        || span_case_equal(t, n, "span-self-inline-end")) return 4u;
    if (span_case_equal(t, n, "block-start")
        || span_case_equal(t, n, "block-end")
        || span_case_equal(t, n, "span-block-start")
        || span_case_equal(t, n, "span-block-end")
        || span_case_equal(t, n, "self-block-start")
        || span_case_equal(t, n, "self-block-end")
        || span_case_equal(t, n, "span-self-block-start")
        || span_case_equal(t, n, "span-self-block-end")) return 8u;
    if (span_case_equal(t, n, "start") || span_case_equal(t, n, "end")
        || span_case_equal(t, n, "span-start")
        || span_case_equal(t, n, "span-end")
        || span_case_equal(t, n, "self-start")
        || span_case_equal(t, n, "self-end")
        || span_case_equal(t, n, "span-self-start")
        || span_case_equal(t, n, "span-self-end")) return 32u;
    return 0u;
}

static bool sparse_is_position_area_value(const char *value, size_t length)
{
    const char *tokens[3];
    size_t lengths[3];
    size_t count = 0;
    size_t at = 0;
    while (at < length) {
        while (at < length && isspace((unsigned char) value[at])) at++;
        if (at >= length) break;
        size_t start = at;
        while (at < length && !isspace((unsigned char) value[at])) at++;
        if (count >= 2u) return false;
        tokens[count] = value + start;
        lengths[count] = at - start;
        count++;
    }
    if (count == 0) return false;
    unsigned g0 = sparse_position_area_token_group(tokens[0], lengths[0]);
    if (g0 == 0) return false;
    if (count == 1u) return true;
    unsigned g1 = sparse_position_area_token_group(tokens[1], lengths[1]);
    if (g1 == 0) return false;
    /* Reject conflicting tokens on the same axis or mixing physical & logical. */
    if ((g0 == 1u || g0 == 2u) && (g1 == 4u || g1 == 8u || g1 == 32u)) return false;
    if ((g1 == 1u || g1 == 2u) && (g0 == 4u || g0 == 8u || g0 == 32u)) return false;
    if ((g0 == 1u && g1 == 1u) || (g0 == 2u && g1 == 2u)
        || (g0 == 4u && g1 == 4u) || (g0 == 8u && g1 == 8u)) return false;
    if ((g0 == 4u || g0 == 8u) && g1 == 32u) return false;
    if ((g1 == 4u || g1 == 8u) && g0 == 32u) return false;
    return true;
}

static bool sparse_supports_position_area(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    return span_case_equal(value, value_length, "none")
        || sparse_is_position_area_value(value, value_length);
}

SPARSE_KEYWORDS(position_try_order, "normal", "most-width", "most-height",
                "most-block-size", "most-inline-size")

static unsigned sparse_try_tactic_bit(const char *t, size_t n)
{
    if (span_case_equal(t, n, "flip-block")) return 1u;
    if (span_case_equal(t, n, "flip-inline")) return 2u;
    if (span_case_equal(t, n, "flip-start")) return 4u;
    return 0u;
}

static bool sparse_is_try_fallback_item(const char *item, size_t length)
{
    trim(&item, &length);
    if (length == 0) return false;
    if (sparse_is_position_area_value(item, length)) return true;
    unsigned tactics = 0;
    bool has_ident = false;
    size_t count = 0;
    size_t at = 0;
    while (at < length) {
        while (at < length && isspace((unsigned char) item[at])) at++;
        if (at >= length) break;
        size_t start = at;
        while (at < length && !isspace((unsigned char) item[at])) at++;
        const char *tok = item + start;
        size_t tok_len = at - start;
        unsigned bit = sparse_try_tactic_bit(tok, tok_len);
        if (bit != 0) {
            if ((tactics & bit) != 0) return false;
            tactics |= bit;
        } else if (sparse_is_dashed_ident(tok, tok_len)) {
            if (has_ident) return false;
            has_ident = true;
        } else {
            return false;
        }
        count++;
    }
    return count != 0 && (has_ident || tactics != 0);
}

static bool sparse_supports_position_try_fallbacks(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    if (span_case_equal(value, value_length, "none")) return true;
    size_t count = 0;
    size_t at = 0;
    while (at < value_length) {
        size_t start = at;
        while (at < value_length && value[at] != ',') at++;
        if (!sparse_is_try_fallback_item(value + start, at - start))
            return false;
        count++;
        if (at < value_length) {
            at++;
            if (at == value_length) return false;
        }
    }
    return count != 0 && count <= 16u;
}

static bool sparse_supports_position_try(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    size_t first_end = 0;
    while (first_end < value_length
           && !isspace((unsigned char) value[first_end])
           && value[first_end] != ',') first_end++;
    if (first_end < value_length && isspace((unsigned char) value[first_end])
        && sparse_supports_position_try_order(sheet, value, first_end)) {
        const char *rest = value + first_end;
        size_t rest_len = value_length - first_end;
        trim(&rest, &rest_len);
        if (rest_len != 0
            && sparse_supports_position_try_fallbacks(sheet, rest, rest_len)) {
            return true;
        }
    }
    return sparse_supports_position_try_fallbacks(sheet, value, value_length);
}

/* Rewrites `value`, a position-try shorthand value, to the part that its
   longhand `part` takes (1: position-try-order, 2: position-try-fallbacks).
   False when it is not a valid shorthand value. */
bool style_position_try_part(char *value, size_t capacity, int part)
{
    const char *text = value;
    size_t length = strlen(value);
    trim(&text, &length);
    if (!sparse_supports_position_try(NULL, text, length)) return false;
    size_t first_end = 0;
    while (first_end < length && !isspace((unsigned char) text[first_end])
           && text[first_end] != ',') first_end++;
    bool has_order = first_end < length
        && sparse_supports_position_try_order(NULL, text, first_end);
    const char *kept = text;
    size_t kept_length = has_order ? first_end : 6u;
    if (part == 1 && !has_order) kept = "normal";
    if (part == 2) {
        kept_length = length;
        if (has_order) {
            kept = text + first_end;
            kept_length = length - first_end;
            trim(&kept, &kept_length);
        }
    }
    if (kept_length >= capacity) return false;
    memmove(value, kept, kept_length);
    value[kept_length] = '\0';
    return true;
}

static bool sparse_supports_position_visibility(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    if (span_case_equal(value, value_length, "always")) return true;
    unsigned seen = 0;
    size_t at = 0;
    while (at < value_length) {
        while (at < value_length && isspace((unsigned char) value[at])) at++;
        if (at >= value_length) break;
        size_t start = at;
        while (at < value_length && !isspace((unsigned char) value[at])) at++;
        const char *tok = value + start;
        size_t tok_len = at - start;
        unsigned bit = 0;
        if (span_case_equal(tok, tok_len, "anchors-valid")) bit = 1u;
        else if (span_case_equal(tok, tok_len, "anchors-visible")) bit = 2u;
        else if (span_case_equal(tok, tok_len, "no-overflow")) bit = 4u;
        else return false;
        if ((seen & bit) != 0) return false;
        seen |= bit;
    }
    return seen != 0;
}

#undef SPARSE_KEYWORDS

typedef bool (*StyleSparseSupports)(
    Stylesheet *sheet, const char *value, size_t value_length);

static const StyleSparseSupports style_sparse_supports[] = {
#define STYLE_SPARSE_SUPPORTS(name, alias, modern, typography, presence, \
                              validator) \
    sparse_supports_##validator,
    STYLE_SPARSE_PROPERTIES(STYLE_SPARSE_SUPPORTS)
#undef STYLE_SPARSE_SUPPORTS
};

/* `property` is a STYLE_SPARSE_PROPERTIES row index. */
bool style_supports_retained_layout_value(
    Stylesheet *sheet, size_t property,
    const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "inherit")
        || span_case_equal(value, value_length, "initial")
        || span_case_equal(value, value_length, "unset")
        || span_case_equal(value, value_length, "revert")
        || span_case_equal(value, value_length, "revert-layer")) {
        return true;
    }
    return property < sizeof(style_sparse_supports)
                          / sizeof(style_sparse_supports[0])
        && style_sparse_supports[property](sheet, value, value_length);
}

static bool supports_selector_syntax(Stylesheet *sheet, const char *text,
                                     size_t length)
{
    trim(&text, &length);
    char *normal = NULL;
    if (!selector_text_is_normal(text, length, false)
        && length < STYLE_SELECTOR_CHUNK_MAX_BYTES) {
        normal = budget_alloc_mul_add(sheet->budget, length, 6u, 1u);
        if (normal == NULL) return false;
        length = selector_text_normalize(text, length, normal, false);
        text = normal;
    }
    bool valid = selector_syntax_valid_mode(text, length,
                                            SELECTOR_SYNTAX_SUPPORTS);
    budget_free(sheet->budget, normal);
    return valid;
}

/* The index of the parenthesis that closes the one at `open`, or `length`:
   the end closes what is open. */
static size_t supports_closing_parenthesis(const char *text, size_t length,
                                           size_t open)
{
    size_t nesting = 0;
    char quote = 0;
    for (size_t at = open; at < length; at++) {
        char character = text[at];
        if (character == '\\') {
            at++;
        } else if (quote != 0) {
            if (character == quote) quote = 0;
        } else if (character == '\'' || character == '"') {
            quote = character;
        } else if (character == '(') {
            nesting++;
        } else if (character == ')' && --nesting == 0) {
            return at;
        }
    }
    return length;
}

/* Whether a lone number is one the property refuses: a length without its
   unit, or one below zero where a size is asked for. The cascade is more
   lenient, for documents in quirks mode. */
static bool supports_refused_number(const char *name, size_t name_length,
                                    const char *value, size_t value_length)
{
    bool margin = name_length >= 6u && memcmp(name, "margin", 6u) == 0;
    unsigned size = style_word_set(
        name, name_length,
        "width|height|min-width|min-height|max-width|max-height|font-size"
        "|flex-basis|column-gap|row-gap|gap|outline-width|outline-offset"
        "|background-size|background-position");
    bool border = name_length >= 12u && memcmp(name, "border-", 7u) == 0
        && memcmp(name + name_length - 6u, "-width", 6u) == 0
        && (name_length != 18u || value[0] == '-'
            || memcmp(name, "border-image", 12u) != 0);
    if (!margin && !border && size == 0) return false;
    if ((size & 0x30u) != 0 && span_case_equal(value, value_length, "auto"))
        return true;
    size_t at = value[0] == '-' || value[0] == '+' ? 1u : 0u;
    size_t digits = at;
    bool zero = true;
    while (digits < value_length
           && (isdigit((unsigned char) value[digits])
               || value[digits] == '.')) {
        zero = zero && (value[digits] == '0' || value[digits] == '.');
        digits++;
    }
    if (digits == at || zero) return false;
    return digits == value_length
        || (value[0] == '-' && !margin && (size & 0x5000u) == 0
            && memchr(value, ' ', value_length) == NULL);
}

/* `text` is "name:value", the name in lower case. */
static bool supports_property_value(Stylesheet *sheet, const char *text,
                                    size_t name_length, size_t length)
{
    const char *name = text;
    const char *value = text + name_length + 1u;
    size_t value_length = length - name_length - 1u;
    trim(&value, &value_length);
    if (name_length > 2 && name[0] == '-' && name[1] == '-') return true;
    if (value_length == 0) return false;
    if (span_case_equal(name, name_length, "font-variation-settings")) {
        return span_case_equal(value, value_length, "normal");
    }
    int motion = style_motion_value_supported(name, name_length,
                                              value, value_length);
    if (motion >= 0) return motion != 0;
    if (style_reset_keyword(value, value_length)
        || span_case_equal(value, value_length, "inherit")
        || span_case_equal(value, value_length, "revert-rule")) {
        return span_equal(name, name_length, "all")
            || supports_implemented_property(name, name_length);
    }
    /* A valid image, though nothing can come of it. */
    if (span_case_equal(value, value_length, "url()")
        && (span_equal(name, name_length, "mask")
            || span_equal(name, name_length, "-webkit-mask"))) return true;
    if (!span_equal(name, name_length, "transform-origin")
        && style_retained_presentation_property(name, name_length) != NULL) {
        return retained_presentation_value_supported(
            sheet, name, name_length, value, value_length);
    }
    if (supports_refused_number(name, name_length, value, value_length))
        return false;
    int sparse = style_sparse_property_index(name, name_length);
    if (sparse >= 0) {
        /* A var() value is valid at parse time for any property. */
        return supports_variable_syntax(value, value_length)
            || style_supports_retained_layout_value(
                sheet, (size_t) sparse, value, value_length);
    }
    if (supports_variable_syntax(value, value_length)) {
        return supports_implemented_property(name, name_length);
    }
    if (span_equal(name, name_length, "display")) {
        char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (!style_resolve_value(sheet, value, value_length, resolved,
                           sizeof(resolved), 0)) return false;
        static const char *supported[] = {
            "none", "inline", "inline-block", "block", "contents",
            "flow-root", "list-item", "flex", "inline-flex", "grid",
            "inline-grid", "table", "inline-table", "table-row", "table-cell",
            "table-row-group", "table-header-group", "table-footer-group",
            "table-column", "table-column-group", "table-caption",
            "-webkit-box", "-webkit-inline-box", "-webkit-flex",
            "-webkit-inline-flex"
        };
        for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); i++) {
            if (strcasecmp(resolved, supported[i]) == 0) return true;
        }
        return false;
    }
    ComputedStyle ignored = {0};
    uint64_t mask = 0;
    uint64_t mask_high = 0;
    size_t program_count = sheet->math_program_count;
    size_t instruction_count = sheet->math_instruction_count;
    size_t track_count = sheet->grid_tracks == NULL
        ? 0 : sheet->grid_tracks->count;
    uint16_t anchor_name_count = sheet->anchor_name_count;
    bool had_anchor_rules = sheet->has_anchor_rules;
    bool parsed = style_parse_declarations(
        sheet, text, length, &ignored, &mask, &mask_high,
        NULL, false, -1, NULL, NULL);
    /* Capability and diagnostic probes are observational.  Retaining their
       packed programs can starve the fixed pool before a matching rule is
       ever resolved. */
    style_math_restore(sheet, program_count, instruction_count);
    if (sheet->grid_tracks != NULL) sheet->grid_tracks->count = track_count;
    sheet->anchor_name_count = anchor_name_count;
    sheet->has_anchor_rules = had_anchor_rules;
    return parsed && (mask != 0 || mask_high != 0);
}


bool stylesheet_supports_declaration(Stylesheet *sheet, const char *name,
                                     size_t name_length, const char *value,
                                     size_t value_length)
{
    if (sheet == NULL || name_length == 0 || name_length > UINT16_MAX
        || value_length > UINT16_MAX
        || declaration_value_length(value, value_length) != value_length)
        return false;
    size_t room = value_length * 2u + 16u;
    char *text = budget_malloc(sheet->budget, name_length + 1u + room);
    if (text == NULL) return false;
    bool named = true;
    for (size_t i = 0; i < name_length; i++) {
        unsigned char character = (unsigned char) name[i];
        text[i] = (char) tolower(character);
        named = named && (isalnum(character) || character == '-'
                          || character == '_' || character == '\\'
                          || character >= 0x80u);
    }
    text[name_length] = ':';
    /* Math and joined signs of a value kept as text read as they do in the
       cascade; any other property sees to its own. */
    size_t normal = style_value_is_odd(value, value_length, true)
            && (style_sparse_property_index(text, name_length) >= 0
                || style_retained_presentation_property(text, name_length)
                    != NULL)
        ? style_normalize_value(value, value_length, true,
                                text + name_length + 1u, room) : 0;
    if (normal != 0) value_length = normal;
    else memcpy(text + name_length + 1u, value, value_length);
    text[name_length + 1u + value_length] = '\0';
    struct StyleLongValue *long_mark = sheet->long_values;
    bool supported = named && supports_property_value(
        sheet, text, name_length, name_length + 1u + value_length);
    style_long_values_end(sheet, long_mark);
    budget_free(sheet->budget, text);
    return supported;
}

/* -1 when `text` does not start with a name and a colon. */
static int supports_declaration_text(Stylesheet *sheet, const char *text,
                                     size_t length)
{
    size_t name_length = 0;
    while (name_length < length
           && (isalnum((unsigned char) text[name_length])
               || strchr("-_\\", text[name_length]) != NULL
               || (unsigned char) text[name_length] >= 0x80u)) name_length++;
    size_t colon = name_length;
    while (colon < length && isspace((unsigned char) text[colon])) colon++;
    if (name_length == 0 || colon == length || text[colon] != ':') return -1;
    const char *value = text + colon + 1u;
    size_t value_length = declaration_value_length(value, length - colon - 1u);
    return stylesheet_supports_declaration(sheet, text, name_length,
                                           value, value_length);
}

/* The test functions of css-conditional-5. A false one is as good as an
   unknown one. */
static bool supports_function(Stylesheet *sheet, const char *name,
                              size_t name_length, const char *argument,
                              size_t length)
{
    trim(&argument, &length);
    if (span_case_equal(name, name_length, "selector"))
        return supports_selector_syntax(sheet, argument, length);
    if (span_case_equal(name, name_length, "font-format"))
        return length != 0 && argument[0] != '"' && argument[0] != '\''
            && web_font_format_supported(argument, length);
    if (!span_case_equal(name, name_length, "at-rule")) return false;
    static const char *const rules[] = {
        "@media", "@supports", "@import", "@layer", "@container",
        "@keyframes", "@-webkit-keyframes", "@font-face", "@property",
        "@scope", "@position-try", "@counter-style"
    };
    return sparse_matches_keywords(argument, length, rules,
                                   sizeof(rules) / sizeof(rules[0]));
}

/* A <supports-condition>: 1 or 0, or -1 when it does not parse, which
   makes the whole condition false. Each level reads one parenthesized
   part, so `depth` is the author's nesting. */
static int supports_condition(Stylesheet *sheet, const char *text,
                              size_t length, unsigned depth)
{
    if (depth > STYLE_BLOCK_DEPTH) return -1;
    size_t at = skip_css_space_and_comments(text, length, 0);
    int result = -1;
    char joined = 0;
    bool negated = false;
    bool need_operator = false;
    while (at < length) {
        size_t word = at;
        while (at < length && (isalnum((unsigned char) text[at])
                               || text[at] == '-' || text[at] == '_')) at++;
        size_t word_length = at - word;
        if (at == length || text[at] != '(') {
            /* An operator: `not` first, then one of the other two. */
            at = skip_css_space_and_comments(text, length, at);
            char kind = span_case_equal(text + word, word_length, "not") ? 'n'
                : span_case_equal(text + word, word_length, "and") ? 'a'
                : span_case_equal(text + word, word_length, "or") ? 'o' : 0;
            if (kind == 0 || at == length || negated
                || (kind == 'n') != (result < 0)
                || (kind != 'n' && !need_operator)
                || (joined != 0 && joined != kind)
                || !isspace((unsigned char) text[word + word_length]))
                return -1;
            if (kind == 'n') negated = true;
            else {
                joined = kind;
                need_operator = false;
            }
            if (kind != 'n') {
                size_t next = at;
                while (next < length && isalpha((unsigned char) text[next]))
                    next++;
                if (next < length && text[next] != '('
                    && text[next] != '-') return -1;
            }
        } else if (need_operator) {
            return -1;
        } else {
            size_t close = supports_closing_parenthesis(text, length, at);
            const char *inside = text + at + 1u;
            size_t inside_length = close - at - 1u;
            int part = 0;
            if (word_length != 0) {
                part = supports_function(sheet, text + word, word_length,
                                         inside, inside_length);
            } else {
                trim(&inside, &inside_length);
                part = supports_declaration_text(sheet, inside,
                                                 inside_length);
                if (part < 0)
                    part = supports_condition(sheet, inside, inside_length,
                                              depth + 1u);
                /* Anything else in parentheses is an unknown feature. */
                if (part < 0) part = 0;
            }
            if (negated && result < 0) part = !part;
            result = joined == 'a' ? result && part
                : joined == 'o' ? result || part : part;
            need_operator = true;
            at = close + (close < length);
        }
        at = skip_css_space_and_comments(text, length, at);
    }
    return need_operator ? result : -1;
}

static bool supports_matches(Stylesheet *sheet, const char *text,
                             size_t length)
{
    return supports_condition(sheet, text, length, 0) > 0;
}

/* CSS.supports() and @import also take a declaration on its own. */
bool stylesheet_supports_matches(Stylesheet *sheet, const char *query,
                                 size_t query_length)
{
    if (sheet == NULL || query == NULL) return false;
    trim(&query, &query_length);
    int declaration = supports_declaration_text(sheet, query, query_length);
    return declaration >= 0 ? declaration != 0
        : supports_matches(sheet, query, query_length);
}

#ifndef TILEFINCH_NO_TRACE
static void diagnostic_record_rejected_property(Stylesheet *sheet,
                                                 const char *name,
                                                 size_t name_length)
{
    if (sheet == NULL || name == NULL || name_length == 0) return;
    size_t retained = name_length;
    if (retained >= STYLE_DIAGNOSTIC_PROPERTY_NAME_CAPACITY) {
        retained = STYLE_DIAGNOSTIC_PROPERTY_NAME_CAPACITY - 1;
    }
    for (size_t i = 0; i < sheet->diagnostic_rejected_property_count; i++) {
        StyleDiagnosticProperty *entry =
            &sheet->diagnostic_rejected_properties[i];
        if (strlen(entry->name) == retained
            && memcmp(entry->name, name, retained) == 0) {
            if (entry->count != UINT32_MAX) entry->count++;
            return;
        }
    }
    if (sheet->diagnostic_rejected_property_count
        >= STYLE_DIAGNOSTIC_PROPERTY_CAPACITY) return;
    StyleDiagnosticProperty *entry =
        &sheet->diagnostic_rejected_properties[
            sheet->diagnostic_rejected_property_count++];
    memcpy(entry->name, name, retained);
    entry->name[retained] = '\0';
    entry->count = 1;
}

static void diagnose_declarations(Stylesheet *sheet, const char *text,
                                  size_t length)
{
    if (sheet == NULL || text == NULL) return;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            const char *value = text + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&name, &name_length);
            trim(&value, &value_length);
            if (name_length > 2 && name[0] == '-' && name[1] == '-') {
                at = end + (end < length);
                continue;
            }
            STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_declarations);
            if (declaration_is_important(value, value_length)) {
                value_length = declaration_value_length(value, value_length);
                trim(&value, &value_length);
            }
            if (style_find_var(value, value_length) != value + value_length) {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_deferred_declarations);
                at = end + (end < length);
                continue;
            }
            bool supported = stylesheet_supports_declaration(
                sheet, name, name_length, value, value_length);
            if (supported) {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_supported_declarations);
            } else {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_rejected_declarations);
                diagnostic_record_rejected_property(
                    sheet, name, name_length);
            }
        }
        at = end + (end < length);
    }
}
#else
static void diagnose_declarations(Stylesheet *sheet, const char *text,
                                  size_t length)
{
    (void) sheet;
    (void) text;
    (void) length;
}
#endif

static unsigned register_layer(Stylesheet *sheet, const char *name,
                               size_t name_length)
{
    trim(&name, &name_length);
    unsigned parent = sheet->current_layer == UINT_MAX
        ? UINT8_MAX : (sheet->current_layer & UINT8_MAX);
    size_t at = 0;
    do {
        /* A name is a path of layers, each within the one before. */
        const char *part = name + at;
        size_t length = 0;
        while (at + length < name_length && part[length] != '.')
            length += part[length] == '\\' ? 2u : 1u;
        at += length + 1u;
        if (at > name_length) length = (size_t) (name + name_length - part);
        trim(&part, &length);
        size_t found = 0;
        while (found < sheet->layer_count
               && (length == 0 || sheet->layers[found].parent != parent
                   || sheet->layers[found].name_length != length
                   || memcmp(sheet->layers[found].name, part, length) != 0))
            found++;
        if (found == sheet->layer_count) {
            if (found == sheet->layer_capacity
                && found < STYLE_LAYER_LIMIT) {
                size_t capacity = found == 0 ? 16u : found * 2u;
                StyleLayer *layers = budget_realloc(
                    sheet->budget, sheet->layers, capacity * sizeof(*layers));
                if (layers != NULL) {
                    sheet->layers = layers;
                    sheet->layer_capacity = capacity;
                }
            }
            const char *stored = NULL;
            if (found >= STYLE_LAYER_LIMIT || found >= sheet->layer_capacity
                || (length != 0
                    && (stored = stylesheet_store_text(
                            sheet, part, length)) == NULL)) {
                /* Without a record its rules join the layer around it, or
                   the last one there is. */
                return parent != UINT8_MAX ? parent
                    : found != 0 ? (unsigned) found - 1u : UINT_MAX;
            }
            if (sheet->current_origin != 0)
                stylesheet_close_source_tables(sheet);
            sheet->layers[sheet->layer_count++] = (StyleLayer) {
                .name = stored, .name_length = (uint16_t) length,
                .parent = (uint8_t) parent
            };
        }
        parent = (unsigned) found;
    } while (at < name_length);
    return parent;
}

static void register_layer_list(Stylesheet *sheet, const char *text,
                                size_t length)
{
    for (size_t at = 0; at < length;) {
        size_t end = at;
        while (end < length && text[end] != ',') end++;
        (void) register_layer(sheet, text + at, end - at);
        at = end + (end < length);
    }
}

static StyleWebFonts *stylesheet_web_fonts_get(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->budget == NULL) return NULL;
    if (sheet->web_fonts != NULL) return sheet->web_fonts;
    sheet->web_fonts = budget_calloc(sheet->budget, 1,
                                     sizeof(*sheet->web_fonts));
    return sheet->web_fonts;
}

static bool css_header_rule(const char *header, size_t header_length,
                            const char *keyword,
                            const char **remainder,
                            size_t *remainder_length)
{
    size_t keyword_length = strlen(keyword);
    if (header_length < keyword_length) return false;
    for (size_t i = 0; i < keyword_length; i++) {
        if (tolower((unsigned char) header[i])
            != tolower((unsigned char) keyword[i])) return false;
    }
    if (header_length > keyword_length) {
        unsigned char boundary = (unsigned char) header[keyword_length];
        if (!(isspace(boundary) || boundary == '(')) return false;
    }
    if (remainder != NULL) *remainder = header + keyword_length;
    if (remainder_length != NULL) {
        *remainder_length = header_length - keyword_length;
    }
    return true;
}

bool style_css_unescape_value(const char *text, size_t length,
                               char *output, size_t capacity)
{
    if (text == NULL || output == NULL || capacity == 0) return false;
    trim(&text, &length);
    if (length >= 2 && (text[0] == '\'' || text[0] == '"')
        && text[length - 1] == text[0]) {
        text++;
        length -= 2;
    }
    size_t written = 0;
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
                if (!style_font_family_append_codepoint(
                        output, capacity, &written, codepoint)) return false;
                continue;
            }
            character = (unsigned char) text[at++];
            if (character == '\n' || character == '\r' || character == '\f') {
                continue;
            }
        }
        if (written + 1 >= capacity || character == 0) return false;
        output[written++] = (char) character;
    }
    if (written == 0) return false;
    output[written] = '\0';
    return true;
}

bool style_decode_custom_name(const char *text, size_t length,
                              char output[STYLE_CUSTOM_NAME_CAPACITY])
{
    /* Six hex digits, backslash and optional whitespace per byte. */
    return length >= 2 && length < STYLE_CUSTOM_NAME_CAPACITY * 8u
        && (text[0] == '\\' || (text[0] == '-'
            && (text[1] == '-' || text[1] == '\\')))
        && memchr(text, '\\', length) != NULL
        && skip_selector_identifier(text, length, 0) == length
        && style_css_unescape_value(text, length, output, STYLE_CUSTOM_NAME_CAPACITY)
        && output[0] == '-' && output[1] == '-' && output[2] != '\0';
}

static size_t css_function_close(const char *text, size_t length,
                                 size_t open)
{
    int depth = 1;
    char quote = 0;
    for (size_t at = open + 1; at < length; at++) {
        char character = text[at];
        if (quote != 0) {
            if (character == '\\' && at + 1 < length) at++;
            else if (character == quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') quote = character;
        else if (character == '\\' && at + 1 < length) at++;
        else if (character == '(') depth++;
        else if (character == ')' && --depth == 0) return at;
    }
    return length;
}

static bool css_function_at(const char *text, size_t length,
                            const char *name, size_t *open)
{
    size_t at = skip_css_space_and_comments(text, length, 0);
    size_t name_length = strlen(name);
    if (at + name_length > length) return false;
    for (size_t i = 0; i < name_length; i++) {
        if (tolower((unsigned char) text[at + i])
            != tolower((unsigned char) name[i])) return false;
    }
    at += name_length;
    while (at < length && isspace((unsigned char) text[at])) at++;
    if (at >= length || text[at] != '(') return false;
    *open = at;
    return true;
}

static bool web_font_format_supported(const char *text, size_t length)
{
    char format[32];
    if (!style_css_unescape_value(text, length, format, sizeof(format))) {
        return false;
    }
    size_t end = 0;
    for (; format[end] != '\0'; end++) {
        format[end] = (char) tolower((unsigned char) format[end]);
    }
    /* The older spelling of tech(variations). */
    if (end > 11u && strcmp(format + end - 11u, "-variations") == 0)
        format[end - 11u] = '\0';
    return strcmp(format, "woff") == 0
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
        || strcmp(format, "woff2") == 0
#endif
        || strcmp(format, "truetype") == 0
        || strcmp(format, "opentype") == 0;
}

enum {
    WEB_FONT_INLINE_REFERENCE_LIMIT = 128u * 1024u,
    /* The previous worst case was 64 pairs of 2 KiB URL/base strings. */
    WEB_FONT_RETAINED_SOURCE_LIMIT = STYLE_WEB_FONT_TOTAL_SOURCE_LIMIT * 4096u
};

static bool web_font_inline_reference(const char *reference)
{
    return reference != NULL && strncasecmp(reference, "data:", 5) == 0;
}

static char *web_font_copy(Stylesheet *sheet, const char *text,
                           size_t *retained_bytes);

static char *web_font_source_item(Stylesheet *sheet, const char *text,
                                  size_t length)
{
    size_t url_open = 0;
    if (!css_function_at(text, length, "url", &url_open)) return NULL;
    size_t url_close = css_function_close(text, length, url_open);
    if (url_close == length) return NULL;
    size_t tail = skip_css_space_and_comments(text, length, url_close + 1);
    size_t format_open = 0;
    if (tail != length
        && !css_function_at(text + tail, length - tail, "tech",
                            &format_open)) {
        if (!css_function_at(text + tail, length - tail, "format",
                             &format_open)) return NULL;
        format_open += tail;
        size_t format_close = css_function_close(text, length, format_open);
        if (format_close == length
            || !web_font_format_supported(text + format_open + 1,
                                          format_close - format_open - 1))
            return NULL;
        tail = skip_css_space_and_comments(text, length, format_close + 1);
    }
    if (tail != length) {
        if (!css_function_at(text + tail, length - tail, "tech",
                             &format_open)) return NULL;
        format_open += tail;
        size_t close = css_function_close(text, length, format_open);
        const char *technology = text + format_open + 1;
        size_t technology_length = close - format_open - 1;
        if (close == length
            || skip_css_space_and_comments(text, length, close + 1) != length)
            return NULL;
        trim(&technology, &technology_length);
        if (!span_case_equal(technology, technology_length, "variations")
            && !span_case_equal(technology, technology_length,
                                "features-opentype")) return NULL;
    }
    const char *url = text + url_open + 1;
    size_t url_length = url_close - url_open - 1;
    char small[2048];
    char *reference = NULL;
    if (style_css_unescape_value(url, url_length, small, sizeof(small))) {
        reference = web_font_copy(sheet, small, NULL);
    } else if (url_length >= sizeof(small)
               && url_length < WEB_FONT_INLINE_REFERENCE_LIMIT) {
        /* Keep ordinary URLs on the existing stack/one-allocation path.
           Only embedded sources need a larger Budget-owned decoding buffer. */
        reference = budget_malloc(sheet->budget, url_length + 1u);
        if (reference != NULL
            && (!style_css_unescape_value(url, url_length, reference, url_length + 1u)
                || !web_font_inline_reference(reference))) {
            budget_free(sheet->budget, reference);
            reference = NULL;
        }
    }
    if (web_font_inline_reference(reference)) {
        const char *comma = strchr(reference, ',');
        /* Even an sfnt header needs twelve decoded bytes. Do not let an
           obviously malformed inline source displace a usable fallback. */
        if (comma == NULL || strlen(comma + 1) < 12u) {
            budget_free(sheet->budget, reference);
            reference = NULL;
        }
    }
    return reference;
}

/* The next source that can be used, from *CURSOR on; NULL at the end. */
static char *web_font_next_source(Stylesheet *sheet, const char *text,
                                  size_t length, size_t *cursor)
{
    char *candidate = NULL;
    for (size_t at = *cursor; at < length && candidate == NULL;) {
        size_t end = at;
        int parentheses = 0;
        char quote = 0;
        while (end < length) {
            char character = text[end];
            if (quote != 0) {
                if (character == '\\' && end + 1 < length) end++;
                else if (character == quote) quote = 0;
            } else if (character == '\'' || character == '"') {
                quote = character;
            } else if (character == '/' && end + 1 < length
                       && text[end + 1] == '*') {
                end += 2;
                while (end + 1 < length
                       && !(text[end] == '*' && text[end + 1] == '/')) end++;
                if (end + 1 < length) end++;
            } else if (character == '(') {
                parentheses++;
            } else if (character == ')' && parentheses > 0) {
                parentheses--;
            } else if (character == ',' && parentheses == 0) {
                break;
            }
            end++;
        }
        /* An unterminated comment ending the value steps past length. */
        if (end > length) end = length;
        candidate = web_font_source_item(sheet, text + at, end - at);
        at = end + (end < length);
        *cursor = at;
    }
    return candidate;
}

static char *web_font_copy(Stylesheet *sheet, const char *text,
                           size_t *retained_bytes)
{
    if (sheet == NULL || sheet->budget == NULL || text == NULL) return NULL;
    size_t length = strlen(text);
    if (length >= 2048
        || (retained_bytes != NULL
            && (*retained_bytes > WEB_FONT_RETAINED_SOURCE_LIMIT
                || length + 1u > WEB_FONT_RETAINED_SOURCE_LIMIT
                    - *retained_bytes))) return NULL;
    char *copy = budget_malloc(sheet->budget, length + 1u);
    if (copy == NULL) return NULL;
    memcpy(copy, text, length + 1u);
    if (retained_bytes != NULL) {
        *retained_bytes += length + 1u;
    }
    return copy;
}

/* This bloom is an admission hint, not a character-coverage test. Collisions
   and unknown/malformed descriptors stay conservative. Do not discard a
   subset solely because the current document has not used it yet. */
static uint64_t web_font_unicode_pages(const char *text, size_t length)
{
    if (length > 2048u) return UINT64_MAX;
    uint64_t pages = 0;
    size_t at = 0;
    for (unsigned item = 0; item < 64u; item++) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length || length - at < 3u || (text[at] != 'U' && text[at] != 'u')
            || text[at + 1u] != '+') return UINT64_MAX;
        at += 2;
        unsigned first = 0, last = 0, digits = 0, wildcards = 0, digit = 0;
        while (at < length && digits < 6u
               && style_css_hex_digit((unsigned char) text[at], &digit)) {
            first = first * 16u + digit;
            at++; digits++;
        }
        while (at < length && text[at] == '?' && digits < 6u) {
            first *= 16u;
            at++; digits++; wildcards++;
        }
        if (digits == 0) return UINT64_MAX;
        last = first + (wildcards == 0 ? 0u : (1u << (4u * wildcards)) - 1u);
        if (wildcards == 0 && at < length && text[at] == '-') {
            at++; digits = 0; last = 0;
            while (at < length && digits < 6u
                   && style_css_hex_digit((unsigned char) text[at], &digit)) {
                last = last * 16u + digit;
                at++; digits++;
            }
            if (digits == 0) return UINT64_MAX;
        }
        if (last < first || last > 0x10ffffu) return UINT64_MAX;
        unsigned begin = first >> 8u, end = last >> 8u;
        if (end - begin >= 63u) return UINT64_MAX;
        for (unsigned page = begin; page <= end; page++)
            pages |= UINT64_C(1) << (page & 63u);
        at = skip_css_space_and_comments(text, length, at);
        if (at == length) return pages;
        if (at > length) return UINT64_MAX;
        if (text[at++] != ',') return UINT64_MAX;
    }
    return UINT64_MAX;
}

static bool web_font_normal_style(const char *text, size_t length)
{
    if (span_case_equal(text, length, "normal")) return true;
    size_t at = 0;
    while (at < length && !isspace((unsigned char) text[at])
           && !(text[at] == '/' && at + 1u < length && text[at + 1u] == '*')) at++;
    if (!span_case_equal(text, at, "oblique")) return false;
    double angles[2] = {0};
    unsigned count = 0;
    while (count < 2u) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = at;
        while (end < length && !isspace((unsigned char) text[end])
               && !(text[end] == '/' && end + 1u < length
                    && text[end + 1u] == '*')) end++;
        double angle = 0.0;
        if (!style_parse_angle_degrees(text + at, end - at, false, &angle)
            || angle < -90.0 || angle > 90.0) return false;
        angles[count++] = angle;
        at = end;
    }
    if (skip_css_space_and_comments(text, length, at) != length || count == 0)
        return false;
    if (count == 1) return angles[0] == 0.0;
    return angles[0] <= 0.0 && angles[1] >= 0.0;
}

/* Remember `family` as another name for the first built-in face its local()
   sources name. Sites declare their fallback faces this way. */
static bool register_local_font(StyleWebFonts *fonts, const char *family,
                                const char *text, size_t length)
{
    for (size_t i = 0; i < fonts->local_count; i++)
        if (strcasecmp(fonts->locals[i].name, family) == 0) return true;
    if (fonts->local_count == STYLE_LOCAL_FONT_LIMIT) return false;
    for (size_t at = 0; at + 6u < length; at++) {
        if (strncasecmp(text + at, "local(", 6) != 0) continue;
        const char *name = text + at + 6u;
        size_t size = 0;
        while (size < length - at - 6u && name[size] != ')') size++;
        trim(&name, &size);
        if (size >= 2u && (*name == '"' || *name == '\'')
            && name[size - 1u] == *name) {
            name++;
            size -= 2u;
        }
        if (size > 5u && strncasecmp(name + size - 5u, " bold", 5) == 0)
            size -= 5u;
        StyleLocalFont *local = &fonts->locals[fonts->local_count];
        if (!style_platform_font_family(name, size, &local->family)) continue;
        memcpy(local->name, family, strlen(family) + 1u);
        fonts->local_count++;
        return true;
    }
    return false;
}

/* What a @font-face rule says of the face its sources hold. */
typedef struct {
    char family[STYLE_WEB_FONT_NAME_CAPACITY];
    const char *base, *policy;
    uint16_t weight, weight_max;
    FontFaceAdjust adjust;
    bool italic;
    uint8_t text_priority;
} WebFontRule;

typedef enum {
    WEB_FONT_FULL,
    WEB_FONT_KNOWN,
    WEB_FONT_REFUSED,
    WEB_FONT_KEPT
} WebFontPlacement;

/* Gives a face the source *REFERENCE, which it takes when kept. One that
   covers more of the text takes the place of another where `replaces`. */
static WebFontPlacement web_font_place(Stylesheet *sheet,
                                       StyleWebFontFaceSource *face,
                                       const WebFontRule *rule,
                                       bool replaces, char **reference)
{
    StyleWebFonts *fonts = sheet->web_fonts;
    for (size_t i = 0; i < face->source_count; i++) {
        const char *base = face->source_bases[i];
        if ((base == NULL) == (rule->base == NULL)
            && (base == NULL
                || (strcmp(base, rule->base) == 0
                    && strcmp(face->source_referrer_policies[i],
                              rule->policy) == 0))
            && strcmp(face->references[i], *reference) == 0) {
            fonts->stats.duplicate_sources++;
            return WEB_FONT_KNOWN;
        }
    }
    size_t index = face->source_count;
    uint8_t lowest = rule->text_priority;
    for (size_t i = 0; replaces && i < face->source_count
             && face->source_count == STYLE_WEB_FONT_SOURCE_LIMIT; i++) {
        if (face->text_priority[i] >= lowest) continue;
        index = i;
        lowest = face->text_priority[i];
    }
    if (index == STYLE_WEB_FONT_SOURCE_LIMIT) return WEB_FONT_FULL;
    size_t bytes = budget_usable_size(*reference);
    char *base = NULL;
    bool fits = fonts->retained_source_bytes <= WEB_FONT_RETAINED_SOURCE_LIMIT
        && bytes <= WEB_FONT_RETAINED_SOURCE_LIMIT
            - fonts->retained_source_bytes;
    if (fits) {
        fonts->retained_source_bytes += bytes;
        if (rule->base != NULL) {
            base = web_font_copy(sheet, rule->base,
                                 &fonts->retained_source_bytes);
            if (base == NULL) fonts->retained_source_bytes -= bytes;
        }
    }
    if (!fits || (rule->base != NULL && base == NULL)) {
        fonts->stats.skipped_source_limit++;
        return WEB_FONT_REFUSED;
    }
    if (index == face->source_count) {
        face->source_count++;
    } else {
        fonts->retained_source_bytes -=
            budget_usable_size(face->references[index]);
        budget_free(sheet->budget, face->references[index]);
        if (face->source_bases[index] != NULL) {
            fonts->retained_source_bytes -=
                budget_usable_size(face->source_bases[index]);
            budget_free(sheet->budget, face->source_bases[index]);
        }
        face->tried &= (uint8_t) ~(1u << index);
        fonts->stats.skipped_source_limit++;
    }
    face->adjust = rule->adjust;
    face->text_priority[index] = rule->text_priority;
    face->references[index] = *reference;
    *reference = NULL;
    face->source_bases[index] = base;
    memset(face->source_referrer_policies[index], 0,
           sizeof(face->source_referrer_policies[index]));
    if (rule->base != NULL)
        memcpy(face->source_referrer_policies[index], rule->policy,
               strlen(rule->policy) + 1u);
    fonts->stats.sources_selected++;
    return WEB_FONT_KEPT;
}

/* Has the source wait for a slot of its family or a place in its face. */
static void web_font_wait(Stylesheet *sheet, const WebFontRule *rule,
                          char **reference)
{
    StyleWebFonts *fonts = sheet->web_fonts;
    for (StyleWaitingFontFace *at = fonts->waiting; at != NULL;
         at = at->next) {
        if (at->italic == rule->italic && at->weight == rule->weight
            && at->weight_max == rule->weight_max
            && strcasecmp(at->name, rule->family) == 0
            && web_font_place(sheet, &at->source, rule, false, reference)
                != WEB_FONT_FULL) return;
    }
    StyleWebFontFaceSource source = {0};
    if (web_font_place(sheet, &source, rule, false, reference)
        != WEB_FONT_KEPT) return;
    StyleWaitingFontFace *face = style_web_font_wait(
        sheet->budget, fonts, rule->family, rule->weight, rule->weight_max,
        rule->italic);
    if (face != NULL) face->source = source;
    else style_web_font_release_sources(sheet->budget, fonts, &source);
}

/* Whether the family has a face that is not italic. */
static bool web_font_has_upright(const StyleWebFonts *fonts,
                                 const char *family)
{
    for (size_t i = 0; i < fonts->family_count; i++)
        if (!fonts->families[i].italic
            && strcasecmp(fonts->families[i].name, family) == 0) return true;
    for (const StyleWaitingFontFace *at = fonts->waiting; at != NULL;
         at = at->next)
        if (!at->italic && strcasecmp(at->name, family) == 0) return true;
    return false;
}

/* A metric descriptor's percentage in tenths, or -1. */
static int web_font_percentage(const char *text, size_t length)
{
    double value = 0.0;
    if (length < 2u || text[length - 1u] != '%'
        || !style_parse_number_or_percent(text, length, &value)
        || value < 0.0) return -1;
    return value > 60.0 ? 60000 : (int) (value * 1000.0 + 0.5);
}

static void register_font_face(Stylesheet *sheet, const char *declarations,
                               size_t length, const char *source_base_url,
                               const char *source_referrer_policy)
{
    StyleWebFonts *fonts = stylesheet_web_fonts_get(sheet);
    if (fonts == NULL) return;
    fonts->stats.declarations_discovered++;
    const char *family_value = NULL;
    size_t family_length = 0;
    const char *source_value = NULL;
    size_t source_length = 0;
    WebFontRule rule = {
        .base = source_base_url,
        .policy = source_referrer_policy == NULL ? "" : source_referrer_policy,
        .weight = 400
    };
    bool valid = true;
    uint64_t unicode_pages = UINT64_MAX;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(declarations, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(declarations, length, at);
        size_t colon = at;
        while (colon < end && declarations[colon] != ':') colon++;
        if (colon < end) {
            const char *name = declarations + at;
            size_t name_length = colon - at;
            const char *value = declarations + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&name, &name_length);
            trim(&value, &value_length);
            uint16_t *metric =
                span_case_equal(name, name_length, "ascent-override")
                    ? &rule.adjust.ascent
                : span_case_equal(name, name_length, "descent-override")
                    ? &rule.adjust.descent
                : span_case_equal(name, name_length, "line-gap-override")
                    ? &rule.adjust.line_gap : NULL;
            if (metric != NULL) {
                /* `normal` and what is invalid leave the font's own. */
                *metric = (uint16_t) (web_font_percentage(value, value_length)
                                      + 1);
            } else if (span_case_equal(name, name_length, "size-adjust")) {
                int size = web_font_percentage(value, value_length);
                if (size >= 0) rule.adjust.size = (int16_t) (
                    size > 10000 ? 9000 : size - 1000);
            } else if (span_case_equal(name, name_length, "font-family")) {
                family_value = value;
                family_length = value_length;
            } else if (span_case_equal(name, name_length, "src")) {
                source_value = value;
                source_length = value_length;
            } else if (span_case_equal(name, name_length, "unicode-range")) {
                unicode_pages = web_font_unicode_pages(value, value_length);
            } else if (span_case_equal(name, name_length, "font-weight")) {
                size_t start = skip_css_space_and_comments(value, value_length, 0), split = start;
                while (split < value_length && !isspace((unsigned char)value[split])
                    && !(value[split] == '/' && split+1 < value_length && value[split+1] == '*')) split++;
                if (!style_parse_font_weight_component(value+start, split-start, &rule.weight)) valid = false;
                start = skip_css_space_and_comments(value, value_length, split);
                split = start;
                while (split < value_length && !isspace((unsigned char)value[split])
                    && !(value[split] == '/' && split+1 < value_length && value[split+1] == '*')) split++;
                if (start != value_length
                    && (!style_parse_font_weight_component(value+start, split-start, &rule.weight_max)
                        || rule.weight_max < rule.weight
                        || skip_css_space_and_comments(value,value_length,split) != value_length)) valid = false;
            } else if (span_case_equal(name, name_length, "font-style")) {
                rule.italic = !web_font_normal_style(value, value_length);
            }
        }
        at = end + (end < length);
    }
    if (!valid || family_value == NULL || source_value == NULL
        || !style_canonical_font_family_name(family_value, family_length,
                                             rule.family)) {
        fonts->stats.unsupported_sources++;
        return;
    }
    /* An italic face serves the upright text of a family that has no other,
       and italic text is slanted from the upright one. */
    if (rule.italic) {
        fonts->stats.unsupported_sources++;
        if (web_font_has_upright(fonts, rule.family)) return;
    }
    size_t cursor = 0;
    char *reference = web_font_next_source(sheet, source_value, source_length,
                                           &cursor);
    if (reference == NULL) {
        if (!rule.italic
            && !register_local_font(fonts, rule.family, source_value,
                                    source_length))
            fonts->stats.unsupported_sources++;
        return;
    }
    /* Head-time streaming discovery can precede the text census. Give the
       common Latin subset priority then, but keep other sources as ordinary
       fallbacks. A known non-Latin document uses its actual page bloom. */
    uint64_t demanded_pages = sheet->font_text_pages != 0
        ? sheet->font_text_pages : UINT64_C(1);
    for (uint64_t shared = unicode_pages & demanded_pages; shared != 0;
         shared &= shared - 1u) rule.text_priority++;
    /* One face loads one file. The one with most of the text comes before
       any that shares more pages through a few symbols or accents. */
    if (unicode_pages & (UINT64_C(1) << (sheet->font_primary_page & 63u)))
        rule.text_priority += 64u;

    StyleWebFontFaceSource *destination = NULL;
    bool replaces = false;
    size_t slot = 0;
    while (slot < fonts->family_count
           && (fonts->families[slot].italic
               || strcasecmp(fonts->families[slot].name, rule.family) != 0))
        slot++;
    if (rule.italic) {
        slot = TILEFINCH_WEB_FONT_FAMILY_LIMIT;
    } else if (slot == TILEFINCH_WEB_FONT_FAMILY_LIMIT) {
        fonts->stats.skipped_family_limit++;
    } else {
        if (slot == fonts->family_count) {
            memcpy(fonts->families[slot].name, rule.family,
                   strlen(rule.family) + 1u);
            fonts->family_count++;
        }
        WebFontFamilyFaces *faces = &fonts->loaded.families[slot];
        size_t face = style_web_font_face_slot(faces, rule.weight,
                                               rule.weight_max);
        if (face == TILEFINCH_WEB_FONT_WEIGHT_LIMIT) {
            fonts->stats.skipped_source_limit++;
        } else {
            faces->weights[face] = rule.weight;
            faces->weight_max[face] = rule.weight_max;
            destination = &fonts->families[slot].faces[face];
            replaces = !faces->faces[face].loaded;
        }
    }
    for (; reference != NULL;
         reference = web_font_next_source(sheet, source_value, source_length,
                                          &cursor)) {
        WebFontPlacement placement = destination == NULL ? WEB_FONT_FULL
            : web_font_place(sheet, destination, &rule, replaces, &reference);
        /* A subset without any of the text would only stand in for others. */
        if (placement == WEB_FONT_FULL && rule.text_priority != 0)
            web_font_wait(sheet, &rule, &reference);
        else if (placement == WEB_FONT_FULL)
            fonts->stats.skipped_source_limit++;
        budget_free(sheet->budget, reference);
    }
}

static size_t css_selector_item_end(const char *text, size_t length,
                                    size_t begin)
{
    int round = 0;
    int square = 0;
    char quote = 0;
    for (size_t at = begin; at < length; at++) {
        char character = text[at];
        if (quote != 0) {
            if (character == '\\' && at + 1 < length) at++;
            else if (character == quote) quote = 0;
        } else if (character == '\\' && at + 1 < length) {
            /* Utility-class selectors escape commas inside their literal
               class token (for example clamp(...\,...)). They are not
               selector-list separators. Keep the escape pair intact for the
               matcher and skip its punctuation here. */
            at++;
        } else if (character == '\'' || character == '"') {
            quote = character;
        } else if (character == '(') {
            round++;
        } else if (character == ')' && round > 0) {
            round--;
        } else if (character == '[') {
            square++;
        } else if (character == ']' && square > 0) {
            square--;
        } else if (character == ',' && round == 0 && square == 0) {
            return at;
        }
    }
    return length;
}

/* A block's prelude as the rest of the parser reads it: a selector list in
   its normal spelling, emptied when any of it is invalid (the rule then
   does not apply), or an at-rule with its comments blanked. The text stays
   where it is unless it changes. False when memory refuses. */
static bool css_prelude_prepare(Stylesheet *sheet, const char **text,
                                size_t *length, bool nested)
{
    const char *source = *text;
    size_t source_length = *length;
    if (source_length == 0) return true;
    bool at_rule = source[0] == '@';
    if (at_rule) {
        const char *comment = source;
        do {
            comment = memchr(comment, '/', source_length
                                 - (size_t) (comment - source));
            if (comment == NULL) return true;
            comment++;
        } while (comment != source + source_length && *comment != '*');
        if (comment == source + source_length) return true;
    } else if (selector_syntax_plain(source, source_length)) {
        return true;
    }
    if (at_rule || !selector_text_is_normal(source, source_length, nested)) {
        if (source_length > (SIZE_MAX - 1u) / 6u) return false;
        char *normal = budget_alloc_mul_add(sheet->budget, source_length, 6u, 1u);
        if (normal == NULL) return false;
        if (at_rule) {
            char quote = 0;
            source_length = 0;
            for (size_t at = 0; at < *length;) {
                char c = source[at];
                if (quote == 0 && c == '/' && at + 1u < *length
                    && source[at + 1u] == '*') {
                    at = skip_css_space_and_comments(source, *length, at);
                    c = ' ';
                } else {
                    at++;
                    if (quote != 0 ? c == quote : c == '"' || c == '\'')
                        quote = quote != 0 ? 0 : c;
                }
                normal[source_length++] = c;
            }
        } else {
            source_length = selector_text_normalize(
                source, source_length, normal, nested);
        }
        source = stylesheet_store_text(sheet, normal, source_length);
        budget_free(sheet->budget, normal);
        if (source == NULL) {
            /* Longer than any stored text: the rule goes, not the sheet. */
            *length = 0;
            return source_length >= STYLE_SELECTOR_CHUNK_MAX_BYTES;
        }
        trim(&source, &source_length);
    }
    if (!at_rule && !selector_syntax_valid_mode(source, source_length,
            SELECTOR_SYNTAX_FORGIVING
                | (nested ? SELECTOR_SYNTAX_RELATIVE : 0))) {
        STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_selector_drops);
        source_length = 0;
    }
    *text = source;
    *length = source_length;
    return true;
}

/* Writes out the escapes in a declaration block that stand for a letter, a
   digit, `-` or `_`, where that spells the same name; the others mean what
   the plain character would not. Custom properties keep their text. */
__attribute__((noinline))
static bool css_declarations_unescape(Stylesheet *sheet, const char **text,
                                      size_t *text_length)
{
    const char *source = *text;
    size_t length = *text_length, written = 0;
    char *plain = budget_malloc(sheet->budget, length + 1u);
    if (plain == NULL) return false;
    for (size_t at = 0; at < length;) {
        size_t start = skip_css_space_and_comments(source, length, at);
        size_t end = find_declaration_end(source, length, start);
        if (end < length) end++;
        bool custom = end - start > 2 && source[start] == '-'
            && source[start + 1] == '-';
        size_t copied = custom ? end : start;
        memcpy(plain + written, source + at, copied - at);
        written += copied - at;
        /* A digit after an escape left alone would join it. */
        bool kept = false;
        for (at = copied; at < end;) {
            size_t next = at + 1u;
            unsigned digit = 0, code = 0;
            if (source[at] != '\\' || next >= end) {
                plain[written++] = source[at++];
                kept = false;
                continue;
            }
            while (next < end && next < at + 7u
                   && style_css_hex_digit((unsigned char) source[next],
                                          &digit)) {
                code = code * 16u + digit;
                next++;
            }
            if (next == at + 1u) code = (unsigned char) source[next++];
            else if (next < end && isspace((unsigned char) source[next]))
                next++;
            bool name = code < 0x80u && code != 0 && !kept
                && name_character((char) code)
                && (!isdigit((int) code)
                    || (written != 0 && name_character(plain[written - 1])));
            if (name) {
                plain[written++] = (char) code;
            } else {
                memcpy(plain + written, source + at, next - at);
                written += next - at;
                kept = true;
            }
            at = next;
        }
    }
    const char *stored = written == length ? NULL
        : stylesheet_store_text(sheet, plain, written);
    budget_free(sheet->budget, plain);
    if (stored != NULL) {
        *text = stored;
        *text_length = written;
    }
    return true;
}

static bool selector_list_to_rules(StyleCssParseContext *context,
                                   const char *selectors,
                                   size_t selector_length,
                                   const char *declarations,
                                   size_t declaration_length)
{
    Stylesheet *sheet = context == NULL ? NULL : context->sheet;
    if (sheet != NULL && declaration_length != 0
        && memchr(declarations, '\\', declaration_length) != NULL
        && !css_declarations_unescape(sheet, &declarations,
                                      &declaration_length)) return false;
    if (!style_parsed_ir_builder_record(
            context, selectors, selector_length,
            declarations, declaration_length)) return false;
    diagnose_declarations(sheet, declarations, declaration_length);
    StyleParsedRuleDeclarations declaration_set = {0};
    size_t parsed_selectors = 0;
    for (size_t at = 0; at < selector_length;) {
        if ((parsed_selectors++ & 7u) == 0
            && !tilefinch_platform_cooperate(
                "stylesheet-selectors", at)) return false;
        size_t end = css_selector_item_end(selectors, selector_length, at);
        /* Shadow-tree selectors: :host and ::slotted() reach outside the
           tree; they are rewritten for the matcher in shadow sources and
           never match in document ones (CSS Scoping 3). */
        char shadow_selector[STYLE_SELECTOR_CAPACITY];
        bool shadow_rewritten = false;
        const char *item = selectors + at;
        size_t item_length = end - at;
        trim(&item, &item_length);
        if (!style_shadow_selector_rewrite(
                sheet, item, item_length, shadow_selector,
                sizeof(shadow_selector), &shadow_rewritten)) {
            at = end + (end < selector_length);
            continue;
        }
        if (!style_selector_to_rule(context,
                              shadow_rewritten ? shadow_selector : selectors + at,
                              shadow_rewritten ? strlen(shadow_selector)
                                               : end - at,
                              declarations, declaration_length,
                              &declaration_set)) {
            return false;
        }
        at = end + (end < selector_length);
    }
    return true;
}

/* Selector text being written for a rule inside another one. */
typedef struct {
    Budget *budget;
    char *text;
    size_t length;
    size_t capacity;
    bool failed;
} StyleSelectorText;

static void selector_text_append(StyleSelectorText *out, const char *text,
                                 size_t length)
{
    size_t needed = out->length + length + 1u;
    if (needed > out->capacity) {
        size_t capacity = needed < 256u ? 256u : needed + needed / 2u;
        char *grown = out->failed ? NULL
            : budget_realloc(out->budget, out->text, capacity);
        if (grown == NULL) {
            out->failed = true;
            return;
        }
        out->text = grown;
        out->capacity = capacity;
    }
    memcpy(out->text + out->length, text, length);
    out->length += length;
    out->text[out->length] = '\0';
}

/* Appends one selector of a nested rule with `parent` for each `&`, or as
   its descendant when it has none. Inside a longer selector the parent has
   to stay one unit, as :is() keeps it. */
static void nested_selector_expand(StyleSelectorText *out, const char *parent,
                                   size_t parent_length, const char *child,
                                   size_t child_length)
{
    trim(&parent, &parent_length);
    trim(&child, &child_length);
    size_t split = 0, parent_at = out->length;
    char combinator = 0;
    bool complex = style_selector_last_combinator(
        parent, parent_length, &split, &combinator);
    bool replaced = false, alone = true;
    char quote = 0;
    int square = 0;
    size_t kept = 0;
    selector_text_append(out, parent, parent_length);
    selector_text_append(out, " ", 1);
    size_t child_begin = out->length;
    for (size_t at = 0; at < child_length; at++) {
        char character = child[at];
        if (character == '\\') {
            at++;
            alone = false;
        } else if (quote != 0) {
            if (character == quote) quote = 0;
        } else if (character == '\'' || character == '"') {
            quote = character;
        } else if (character == '[') {
            square++;
        } else if (character == ']') {
            square--;
        } else if (character == '&' && square == 0) {
            char before = at == 0 ? ' ' : child[at - 1u];
            bool plain = alone || (!complex
                && (isspace((unsigned char) before) || before == '>'
                    || before == '+' || before == '~'));
            selector_text_append(out, child + kept, at - kept);
            if (!plain) selector_text_append(out, ":is(", 4);
            selector_text_append(out, parent, parent_length);
            if (!plain) selector_text_append(out, ")", 1);
            kept = at + 1u;
            replaced = true;
        }
        if (character == '(' || character == ',') alone = true;
        else if (!isspace((unsigned char) character)) alone = false;
    }
    selector_text_append(out, child + kept, child_length - kept);
    if (replaced && !out->failed) {
        memmove(out->text + parent_at, out->text + child_begin,
                out->length - child_begin + 1u);
        out->length -= child_begin - parent_at;
    }
}

/* Keeps the subject of the selector written from `begin` on out of what the
   scope's limit holds. */
static void scope_limit_apply(const StyleCssParseContext *context,
                              StyleSelectorText *out, size_t begin)
{
    if (context->scope_limit == NULL || out->failed
        || out->text == NULL || out->length <= begin) return;
    /* The limit is a condition on the subject, after its type selector. */
    size_t total = out->length - begin, at = 0;
    const char *text = out->text + begin;
    char combinator = 0;
    at = style_selector_last_combinator(text, total, &at, &combinator)
        ? at + 1u : 0;
    while (at < total && isspace((unsigned char) text[at])) at++;
    while (at < total && text[at] != ':' && text[at] != '.'
           && text[at] != '#' && text[at] != '[')
        at += text[at] == '\\' ? 2u : 1u;
    if (at > total) at = total;
    char *tail = budget_malloc(out->budget, total - at + 1u);
    if (tail == NULL) {
        out->failed = true;
        return;
    }
    memcpy(tail, text + at, total - at + 1u);
    out->length = begin + at;
    const char *const parts[] = {
        ":where(" STYLE_SCOPE_LIMIT_MARK, context->scope_start, ",",
        context->scope_limit, ",", context->scope_start, " *,",
        context->scope_limit, " *)", tail
    };
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        selector_text_append(out, parts[i], strlen(parts[i]));
    budget_free(out->budget, tail);
}

/* Appends one selector of an @scope block as a plain one: `&` and `:scope`
   are the scope's start, and a selector with neither is a descendant of it
   (CSS Cascade 6, 2.5). Only `:scope` weighs anything. */
static void scope_selector_expand(const StyleCssParseContext *context,
                                  const char *item, size_t length,
                                  StyleSelectorText *out)
{
    static const char scope_class[] = "&:not(.-tilefinch-scope)";
    StyleSelectorText child = {.budget = out->budget};
    size_t begin = out->length;
    for (size_t at = 0; at < length;) {
        size_t next = at;
        while (next < length && !(item[next] == ':' && length - next >= 6u
                   && memcmp(item + next, ":scope", 6) == 0
                   && (next + 6u == length
                       || !name_character(item[next + 6u]))))
            next += item[next] == '\\' ? 2u : 1u;
        if (next > length) next = length;
        selector_text_append(&child, item + at, next - at);
        at = next;
        if (at < length) {
            selector_text_append(&child, scope_class, sizeof(scope_class) - 1u);
            at += 6u;
        }
    }
    if (child.failed) out->failed = true;
    else if (child.length != 0)
        nested_selector_expand(out, context->scope_start,
                               strlen(context->scope_start), child.text,
                               child.length);
    budget_free(out->budget, child.text);
    scope_limit_apply(context, out, begin);
}

/* The list as `:where(...)`, each item written for the enclosing scope. */
static bool scope_boundary(const StyleCssParseContext *context,
                           const char *list, size_t length,
                           StyleSelectorText *out)
{
    if (!css_prelude_prepare(context->sheet, &list, &length,
                             context->scope_start != NULL)) {
        out->failed = true;
        return false;
    }
    selector_text_append(out, ":where(", 7);
    for (size_t at = 0; at < length;) {
        size_t end = css_selector_item_end(list, length, at);
        if (at != 0) selector_text_append(out, ",", 1);
        if (context->scope_start != NULL)
            scope_selector_expand(context, list + at, end - at, out);
        else selector_text_append(out, list + at, end - at);
        at = end + (end < length);
    }
    selector_text_append(out, ")", 1);
    return length != 0;
}

/* `(start) to (limit)`. A scope without a start is rooted at the style
   element's parent, which no selector names: its rules are left out. */
static bool scope_prelude(StyleCssParseContext *context, const char *text,
                          size_t length, StyleSelectorText *start,
                          StyleSelectorText *limit)
{
    trim(&text, &length);
    size_t close = css_function_close(text, length, 0);
    if (length == 0 || text[0] != '(' || close >= length
        || !scope_boundary(context, text + 1, close - 1u, start)) return false;
    text += close + 1u;
    length -= close + 1u;
    trim(&text, &length);
    if (length == 0) return true;
    if (length < 4u || strncasecmp(text, "to", 2) != 0) return false;
    text += 2;
    length -= 2u;
    trim(&text, &length);
    close = css_function_close(text, length, 0);
    if (length == 0 || text[0] != '(' || close + 1u != length
        || start->failed) return false;
    StyleCssParseContext inner = {
        .sheet = context->sheet, .scope_start = start->text
    };
    return scope_boundary(&inner, text + 1, close - 1u, limit);
}

static bool parse_nested_style_block(StyleCssParseContext *context,
                                     const char *css,
                                     size_t begin, size_t end,
                                     const char *selectors,
                                     size_t selector_length,
                                     unsigned depth);

/* A style rule of an @scope block, one selector at a time. */
__attribute__((noinline))
static bool parse_scoped_style_block(StyleCssParseContext *context,
                                     const char *css, size_t begin,
                                     size_t end, const char *selectors,
                                     size_t selector_length, unsigned depth)
{
    StyleSelectorText one = {.budget = context->sheet->budget};
    bool parsed = true;
    for (size_t at = 0; parsed && at < selector_length;) {
        size_t item_end = css_selector_item_end(selectors, selector_length, at);
        const char *item = selectors + at;
        size_t item_length = item_end - at;
        trim(&item, &item_length);
        if (item_length != 0) {
            one.length = 0;
            scope_selector_expand(context, item, item_length, &one);
            parsed = !one.failed
                && (one.length == 0
                    || parse_nested_style_block(context, css, begin, end,
                                                one.text, one.length, depth));
        }
        at = item_end + (item_end < selector_length);
    }
    budget_free(one.budget, one.text);
    return parsed;
}

static bool parse_css_range_nested(StyleCssParseContext *context,
                                   const char *css,
                                   size_t begin, size_t length,
                                   unsigned depth, bool font_faces_allowed);

__attribute__((noinline))
static bool parse_scope_block(StyleCssParseContext *context, const char *css,
                              size_t begin, size_t end, const char *prelude,
                              size_t prelude_length, unsigned depth)
{
    StyleSelectorText start = {.budget = context->sheet->budget};
    StyleSelectorText limit = {.budget = context->sheet->budget};
    bool scoped = scope_prelude(context, prelude, prelude_length, &start,
                                &limit);
    bool parsed = !start.failed && !limit.failed;
    if (!scoped || !parsed) {
        budget_free(start.budget, start.text);
        budget_free(limit.budget, limit.text);
        return parsed;
    }
    const char *outer_start = context->scope_start;
    const char *outer_limit = context->scope_limit;
    context->scope_start = start.text;
    context->scope_limit = limit.text;
    /* The rules replayed from a parsed IR would lose their proximity. */
    style_parsed_ir_builder_disqualify(context);
    /* A resumed parse would come back without the scope. */
    context->unsplittable_depth++;
    parsed = parse_css_range_nested(context, css, begin, end, depth, false);
    context->unsplittable_depth--;
    context->scope_start = outer_start;
    context->scope_limit = outer_limit;
    budget_free(start.budget, start.text);
    budget_free(limit.budget, limit.text);
    return parsed;
}

/* Keeps the rule's text, which layout reads (layout_counters.c). Without
   memory for it, numbers in that style are decimal. */
static TILEFINCH_OUT_OF_LINE void register_counter_style(
    Stylesheet *sheet, const char *name, size_t name_length,
    const char *body, size_t body_length)
{
    trim(&name, &name_length);
    if (!style_is_identifier(name, name_length)
        || body_length > STYLE_GENERATED_TEXT_LENGTH_LIMIT) return;
    static const char initial[] = "{system:symbolic;";
    char *rule = budget_malloc(
        sheet->budget, name_length + body_length + sizeof(initial) + 1u);
    if (rule == NULL) return;
    size_t length = name_length + sizeof(initial);
    rule[0] = '\1';
    memcpy(rule + 1, name, name_length);
    memcpy(rule + 1u + name_length, initial, sizeof(initial) - 1u);
    char quote = 0;
    for (size_t at = 0; at < body_length; at++) {
        char c = body[at];
        if (quote == 0 && c == '/' && at + 1u < body_length
            && body[at + 1u] == '*') {
            at = skip_css_space_and_comments(body, body_length, at) - 1u;
            c = ' ';
        } else if (c == '\\' && at + 1u < body_length) {
            rule[length++] = c;
            c = body[++at];
        } else if (quote != 0 ? c == quote : c == '"' || c == '\'') {
            quote = quote != 0 ? 0 : c;
        }
        rule[length++] = c;
    }
    if (style_store_generated_text(sheet, rule, length) != NULL)
        sheet->has_counter_styles = true;
    budget_free(sheet->budget, rule);
}

static bool css_header_is_keyframes(const char *header, size_t length,
                                    const char **name, size_t *name_length)
{
    return css_header_rule(header, length, "@keyframes", name, name_length)
        || css_header_rule(header, length, "@-webkit-keyframes",
                           name, name_length);
}

/* `name` is the header after its keyword. */
static bool parse_keyframes_block(StyleCssParseContext *context,
                                  const char *name, size_t name_length,
                                  const char *body, size_t body_length)
{
    return stylesheet_add_keyframes(context->sheet, name, name_length,
                                    body, body_length)
        && style_parsed_ir_builder_append(context, STYLE_PARSED_IR_KEYFRAMES,
               name, name_length, body, body_length);
}

/* Share the statement scan, preserving the prelude's separate outside-
   string escape rule for arbitrary-value selectors. */
static TILEFINCH_OUT_OF_LINE size_t css_block_delimiter(
    const char *css, size_t at, size_t end, bool prelude)
{
    int round = 0, square = 0;
    for (; at < end; at++) {
        char c = css[at];
        if (prelude && c == '\\' && at + 1 < end) {
            at++;
        } else if (c == '\'' || c == '"') {
            at = style_css_string_end(css, end, at) - 1u;
        } else if (c == '/' && at + 1 < end && css[at + 1] == '*') {
            at += 2;
            while (at + 1 < end && !(css[at] == '*' && css[at + 1] == '/'))
                at++;
            if (at + 1 < end) at++;
        } else if (c == '(') {
            size_t url = style_css_url_end(css, end, at);
            if (url == at) round++;
            else if (url >= end) return end;
            at = url;
        } else if (c == ')' && round > 0) round--;
        else if (c == '[') square++;
        else if (c == ']' && square > 0) square--;
        else if (round == 0 && square == 0 && (c == ';' || c == '{')) break;
    }
    return at;
}

/* The selectors past which a nested rule keeps its parent list as :is()
   rather than writing out every combination. */
#define STYLE_NESTED_SELECTOR_COMBINATIONS 32u
/* The most text one nested rule's selectors may come to. */
#define STYLE_NESTED_SELECTOR_BYTES (64u * 1024u)

/* A style rule inside another. Written out, each combination keeps an index
   key of its own; but the parents then have to weigh the same, as `&` weighs
   what the heaviest of them does. */
__attribute__((noinline))
static bool parse_nested_style_rule(StyleCssParseContext *context,
                                    const char *css, size_t begin, size_t end,
                                    const char *selectors,
                                    size_t selector_length,
                                    const char *header, size_t header_length,
                                    unsigned depth)
{
    size_t parents = 0, children = 0;
    unsigned weight = 0;
    bool even = true;
    for (size_t at = 0; at < header_length; children++)
        at = css_selector_item_end(header, header_length, at) + 1u;
    for (size_t at = 0; at < selector_length; parents++) {
        size_t item_end = css_selector_item_end(selectors, selector_length, at);
        if (at != 0 || item_end < selector_length) {
            unsigned item = style_selector_specificity(
                selectors + at, item_end - at, 0);
            even = even && (at == 0 || item == weight);
            weight = item;
        }
        at = item_end + 1u;
    }
    if (parents == 0 || children == 0) return true;
    StyleSelectorText list = {.budget = context->sheet->budget};
    StyleSelectorText out = {.budget = context->sheet->budget};
    if (!even || parents > STYLE_NESTED_SELECTOR_COMBINATIONS
        || children > STYLE_NESTED_SELECTOR_COMBINATIONS / parents) {
        selector_text_append(&list, ":is(", 4);
        selector_text_append(&list, selectors, selector_length);
        selector_text_append(&list, ")", 1);
        selectors = list.text;
        selector_length = list.length;
    }
    for (size_t at = 0; !list.failed && at < selector_length;) {
        size_t item_end = css_selector_item_end(selectors, selector_length, at);
        for (size_t child = 0; child < header_length;) {
            size_t child_end = css_selector_item_end(
                header, header_length, child);
            if (out.length != 0) selector_text_append(&out, ",", 1);
            size_t item = out.length;
            nested_selector_expand(&out, selectors + at, item_end - at,
                                   header + child, child_end - child);
            scope_limit_apply(context, &out, item);
            child = child_end + 1u;
        }
        at = item_end + 1u;
        /* Deeply nested lists double it at every level. */
        if (out.length > STYLE_NESTED_SELECTOR_BYTES) break;
    }
    bool dropped = out.length > STYLE_NESTED_SELECTOR_BYTES;
    if (dropped)
        STYLE_DIAGNOSTIC_COUNT(context->sheet, diagnostic_selector_drops);
    bool parsed = !list.failed && !out.failed
        && (dropped || parse_nested_style_block(context, css, begin, end,
                                                out.text, out.length, depth));
    budget_free(list.budget, list.text);
    budget_free(out.budget, out.text);
    return parsed;
}

/* Whether what stands before a brace is `--name:`: a declaration whose value
   holds the brace, not a nested rule. */
static bool css_custom_declaration(const char *text, size_t length)
{
    size_t at = 2;
    if (length < 3 || text[0] != '-' || text[1] != '-') return false;
    while (at < length && (name_character(text[at]) || text[at] == '\\'))
        at += text[at] == '\\' ? 2u : 1u;
    at = skip_css_space_and_comments(text, length, at < length ? at : length);
    return at < length && text[at] == ':';
}

static bool parse_nested_style_block(StyleCssParseContext *context,
                                     const char *css,
                                     size_t begin, size_t end,
                                     const char *selectors,
                                     size_t selector_length,
                                     unsigned depth)
{
    Stylesheet *sheet = context == NULL ? NULL : context->sheet;
    if (depth > STYLE_BLOCK_DEPTH) return true;
    /* With no opening brace the nested-statement walk can only reach its
       final declaration span. Quotes and comments containing a brace keep
       the ordinary parser; the fast path does not interpret syntax. */
    if (begin < end && memchr(css + begin, '{', end - begin) == NULL)
        return selector_list_to_rules(context, selectors, selector_length,
                                      css + begin, end - begin);
    size_t declaration_start = begin;
    size_t item_start = begin;
    while (item_start < end) {
        item_start = skip_css_space_and_comments(css, end, item_start);
        if (item_start >= end) break;
        size_t delimiter = css_block_delimiter(css, item_start, end, false);
        if (delimiter >= end) break;
        if (css[delimiter] == '{'
            && css_custom_declaration(css + item_start,
                                      delimiter - item_start))
            delimiter = find_declaration_end(css, end, item_start);
        if (delimiter >= end || css[delimiter] != '{') {
            item_start = delimiter + 1;
            continue;
        }

        if (item_start > declaration_start
            && !selector_list_to_rules(
                   context, selectors, selector_length,
                   css + declaration_start, item_start - declaration_start)) {
            return false;
        }
        /* An open block ends with the one that holds it, as at EOF. */
        size_t close = find_matching_brace(css, delimiter, end);
        const char *header = css + item_start;
        size_t header_length = delimiter - item_start;
        trim(&header, &header_length);
        if (!css_prelude_prepare(sheet, &header, &header_length, true))
            return false;
        const char *condition = NULL;
        size_t condition_length = 0;
        if (css_header_is_keyframes(header, header_length,
                                    &condition, &condition_length)) {
            if (!parse_keyframes_block(context, condition, condition_length,
                    css + delimiter + 1, close - delimiter - 1)) return false;
        } else if (css_header_rule(header, header_length, "@media",
                            &condition, &condition_length)) {
            if (media_matches_for_parse(sheet, condition, condition_length)
                && !parse_nested_style_block(
                       context, css, delimiter + 1, close, selectors,
                       selector_length, depth + 1)) return false;
        } else if (css_header_rule(header, header_length, "@supports",
                                   &condition, &condition_length)) {
            bool supported = supports_matches(
                sheet, condition, condition_length);
            if (!supported) {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_supports_false_queries);
            }
            if (supported
                && !parse_nested_style_block(
                       context, css, delimiter + 1, close, selectors,
                       selector_length, depth + 1)) return false;
        } else if (css_header_rule(header, header_length, "@container",
                                   &condition, &condition_length)) {
            style_parsed_ir_builder_disqualify(context);
            uint8_t previous_query = sheet->current_container_query;
            uint8_t query = 0;
            if (!style_register_container_query(
                    sheet, condition, condition_length, previous_query,
                    &query)) return false;
            if (query != 0) {
                sheet->current_container_query = query;
                bool parsed = parse_nested_style_block(
                    context, css, delimiter + 1, close, selectors,
                    selector_length, depth + 1);
                sheet->current_container_query = previous_query;
                if (!parsed) return false;
            }
        } else if (css_header_rule(header, header_length, "@layer",
                                   &condition, &condition_length)) {
            style_parsed_ir_builder_disqualify(context);
            unsigned previous_layer = sheet->current_layer;
            sheet->current_layer = register_layer(
                sheet, condition, condition_length);
            bool parsed = parse_nested_style_block(
                context, css, delimiter + 1, close, selectors,
                selector_length, depth + 1);
            sheet->current_layer = previous_layer;
            if (!parsed) return false;
        } else if (header_length != 0 && header[0] != '@') {
            if (!parse_nested_style_rule(
                    context, css, delimiter + 1, close, selectors,
                    selector_length, header, header_length, depth + 1))
                return false;
        }
        declaration_start = item_start = close + 1;
    }
    if (declaration_start < end) {
        return selector_list_to_rules(
            context, selectors, selector_length,
            css + declaration_start, end - declaration_start);
    }
    return true;
}

static bool parse_css_range_nested(StyleCssParseContext *context,
                                   const char *css,
                                   size_t begin, size_t length,
                                   unsigned depth, bool font_faces_allowed)
{
    Stylesheet *sheet = context == NULL ? NULL : context->sheet;
    if (sheet == NULL || depth > STYLE_BLOCK_DEPTH) return true;
    if (begin == 0) {
        size_t start = skip_css_space_and_comments(css, length, 0);
        size_t end = length;
        while (end > start && isspace((unsigned char) css[end - 1])) end--;
        if (end >= start + 12
            && memcmp(css + start, "<![CDATA[", 9) == 0
            && memcmp(css + end - 3, "]]>", 3) == 0) {
            begin = start + 9;
            length = end - 3;
        }
    }
    /* A sliced parse resumes by descending the recorded group rules again:
       each level starts at its recorded item, and an enclosing group rule
       reuses its recorded closing brace rather than scanning to it. */
    bool resume_item = false;
    if (context->resuming && depth < context->resume_levels) {
        begin = context->resume_at[depth];
        if (depth + 1u == context->resume_levels) context->resuming = false;
        else resume_item = true;
    }
    size_t parsed_rules = 0;
    for (size_t at = begin; at < length;) {
        if ((parsed_rules++ & 15u) == 0
            && !tilefinch_platform_cooperate(
                "stylesheet-parse", at)) return false;
        if (context->slice_deadline_us != 0 && !resume_item
            && context->slice_items != 0 && depth < STYLE_CSS_RESUME_DEPTH
            && context->unsplittable_depth == 0
            && tilefinch_platform_monotonic_time_us()
                   >= context->slice_deadline_us) {
            context->suspended = true;
            context->resume_levels = depth + 1u;
            context->resume_at[depth] = at;
            return true;
        }
        if (!resume_item) context->slice_items++;
        at = skip_css_space_and_comments(css, length, at);
        if (at >= length) break;
        if (depth == 0 && length - at >= 4u
            && (memcmp(css + at, "<!--", 4) == 0
                || memcmp(css + at, "-->", 3) == 0)) {
            at += css[at] == '<' ? 4u : 3u;
            continue;
        }
        size_t prelude = at;
        size_t brace = css_block_delimiter(css, at, length, true);
        /* A semicolon ends an at-rule. Outside @scope, which reads its block
           as a style rule does, it spoils any other prelude it is in, and
           the rule goes with its block. */
        while (brace < length && css[brace] == ';' && css[prelude] != '@'
               && context->scope_start == NULL)
            brace = css_block_delimiter(css, brace + 1u, length, true);
        /* An unterminated comment ending the input steps past length. */
        if (brace >= length) break;
        if (css[brace] == ';') {
            const char *statement = css + prelude;
            size_t statement_length = brace - prelude;
            trim(&statement, &statement_length);
            if (statement_length != 0 && statement[0] == '@'
                && !css_prelude_prepare(sheet, &statement, &statement_length,
                                        false)) return false;
            const char *layer_list = NULL;
            size_t layer_list_length = 0;
            if (css_header_rule(statement, statement_length, "@layer",
                            &layer_list, &layer_list_length)) {
                style_parsed_ir_builder_disqualify(context);
                register_layer_list(
                    sheet, layer_list, layer_list_length);
            }
            at = brace + 1;
            continue;
        }
        size_t close = resume_item ? context->resume_close[depth]
                                   : find_matching_brace(css, brace, length);
        resume_item = false;
        /* CSS Syntax closes an open block at EOF.  Minified production
           sheets use this recovery in practice (notably a final @layer
           utilities block); dropping the whole block leaves raw SVG and
           desktop fallbacks visible on a mobile viewport.  The recursive
           parser remains bounded and treats `length` as the implicit close. */
        const char *header = css + prelude;
        size_t header_length = brace - prelude;
        trim(&header, &header_length);
        if (!css_prelude_prepare(sheet, &header, &header_length,
                                 context->scope_start != NULL)) return false;
        const char *condition = NULL;
        size_t condition_length = 0;
        if (header_length != 0 && header[0] != '@') {
            if (!(context->scope_start != NULL
                  ? parse_scoped_style_block : parse_nested_style_block)(
                    context, css, brace + 1, close, header,
                    header_length, depth + 1)) return false;
        } else if (css_header_rule(header, header_length, "@scope",
                                      &condition, &condition_length)) {
            if (!parse_scope_block(context, css, brace + 1, close, condition,
                                   condition_length, depth + 1)) return false;
        } else if (font_faces_allowed && context->discover_font_faces
            && css_header_rule(header, header_length, "@font-face",
                               &condition, &condition_length)) {
            style_parsed_ir_builder_disqualify(context);
            trim(&condition, &condition_length);
            if (condition_length == 0) {
                register_font_face(
                    sheet, css + brace + 1, close - brace - 1,
                    sheet->resolve_scratch->current_image_source_base,
                    sheet->resolve_scratch
                        ->current_image_source_referrer_policy);
            }
        } else if (css_header_rule(header, header_length, "@property",
                                      &condition, &condition_length)) {
            /* Registrations are not replayed from a parsed IR. */
            style_parsed_ir_builder_disqualify(context);
            if (!stylesheet_register_property(
                    sheet, condition, condition_length, css + brace + 1,
                    close - brace - 1)) return false;
        } else if (css_header_rule(header, header_length, "@position-try",
                                      &condition, &condition_length)) {
            style_parsed_ir_builder_disqualify(context);
            if (!stylesheet_register_position_try(
                    sheet, condition, condition_length, css + brace + 1,
                    close - brace - 1)) return false;
        } else if (css_header_rule(header, header_length, "@counter-style",
                                   &condition, &condition_length)) {
            style_parsed_ir_builder_disqualify(context);
            register_counter_style(sheet, condition, condition_length,
                                   css + brace + 1, close - brace - 1);
        } else if (css_header_is_keyframes(header, header_length,
                                           &condition, &condition_length)) {
            if (!parse_keyframes_block(context, condition, condition_length,
                    css + brace + 1, close - brace - 1)) return false;
        } else if (css_header_rule(header, header_length, "@media",
                            &condition, &condition_length)) {
            if (media_matches_for_parse(sheet, condition, condition_length)
                && !parse_css_range_nested(
                       context, css, brace + 1, close,
                       depth + 1, font_faces_allowed)) return false;
            if (context->suspended) {
                context->resume_at[depth] = prelude;
                context->resume_close[depth] = close;
                return true;
            }
        } else if (css_header_rule(header, header_length, "@supports",
                                   &condition, &condition_length)) {
            bool supported = supports_matches(
                sheet, condition, condition_length);
            if (!supported) {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_supports_false_queries);
            }
            if (supported
                && !parse_css_range_nested(
                       context, css, brace + 1, close,
                       depth + 1, font_faces_allowed)) return false;
            if (context->suspended) {
                context->resume_at[depth] = prelude;
                context->resume_close[depth] = close;
                return true;
            }
        } else if (css_header_rule(header, header_length, "@container",
                                   &condition, &condition_length)) {
            uint8_t previous_query = sheet->current_container_query;
            uint8_t query = 0;
            if (!style_register_container_query(
                    sheet, condition, condition_length, previous_query,
                    &query)) return false;
            /* A replay re-registers the scope; one this sheet could not
               register is not replayable as the same rules. */
            if (query == 0) style_parsed_ir_builder_disqualify(context);
            else style_parsed_ir_builder_container(
                     context, condition, condition_length);
            if (query != 0) {
                sheet->current_container_query = query;
                /* Registering the query again on resume would add a
                   second scope: a container block is parsed whole. */
                context->unsplittable_depth++;
                bool parsed = parse_css_range_nested(
                    context, css, brace + 1, close, depth + 1, false);
                context->unsplittable_depth--;
                sheet->current_container_query = previous_query;
                style_parsed_ir_builder_container(context, NULL, 0);
                if (!parsed) return false;
            }
        } else if (css_header_rule(header, header_length, "@layer",
                                   &condition, &condition_length)) {
            style_parsed_ir_builder_disqualify(context);
            unsigned previous_layer = sheet->current_layer;
            sheet->current_layer = register_layer(
                sheet, condition, condition_length);
            /* A named layer resolves to the same layer when a sliced parse
               enters it again; an anonymous one would be a new layer. */
            const char *layer_name = condition;
            size_t layer_name_length = condition_length;
            trim(&layer_name, &layer_name_length);
            bool anonymous = layer_name_length == 0;
            if (anonymous) context->unsplittable_depth++;
            bool parsed = parse_css_range_nested(
                context, css, brace + 1, close, depth + 1,
                font_faces_allowed);
            if (anonymous) context->unsplittable_depth--;
            sheet->current_layer = previous_layer;
            if (!parsed) return false;
            if (context->suspended) {
                context->resume_at[depth] = prelude;
                context->resume_close[depth] = close;
                return true;
            }
        }
        at = close < length ? close + 1 : length;
    }
    return true;
}

bool style_parse_css_range(StyleCssParseContext *context, const char *css,
                            size_t begin, size_t length)
{
    return parse_css_range_nested(
        context, css, begin, length, 0, true);
}

static void style_css_font_fixup_property(
    StyleCssParseContext *context, StyleFontDeclarationFixup *fixup,
    const char *name, size_t name_length, const char *value,
    size_t value_length, bool important)
{
    if (context == NULL || context->sheet == NULL || fixup == NULL) return;
    size_t slot = important ? 1u : 0u;
    if ((fixup->slots & (1u << slot)) == 0) return;
    uint32_t declaration_index = fixup->declaration_indices[slot];
    Stylesheet *sheet = context->sheet;
    if (declaration_index >= sheet->declaration_count) return;
    StyleDeclaration *declaration = &sheet->declarations[declaration_index];
    if ((declaration->mask & S_FONT_FAMILY) == 0
        || (declaration->inherit_mask & S_FONT_FAMILY) != 0) return;
    if (important) {
        value_length = declaration_value_length(value, value_length);
        trim(&value, &value_length);
    }
    FontFamily family = FONT_SANS;
    bool parsed = false;
    if (span_case_equal(name, name_length, "font-family")) {
        char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        parsed = style_resolve_value(
            sheet, value, value_length, resolved, sizeof(resolved), 0);
        if (parsed) {
            for (size_t i = 0; resolved[i] != '\0'; i++) {
                resolved[i] = (char) tolower((unsigned char) resolved[i]);
            }
            parsed = style_font_family_component(
                sheet, resolved, strlen(resolved), &family);
        }
    } else if (span_case_equal(name, name_length, "font")) {
        ComputedStyle font = {0};
        parsed = style_parse_font_shorthand(
            sheet, value, value_length, &font);
        family = font.font_family;
    }
    if (!parsed) return;
    ComputedStyle values;
    stylesheet_declaration_values(sheet, declaration, &values);
    if (values.font_family == family) return;
    values.font_family = family;
    /* A refused append keeps the earlier, still-valid family resolution. */
    (void) style_declaration_values_replace(sheet, declaration, &values);
}

static void style_css_font_fixup_apply(
    StyleCssParseContext *context, StyleFontDeclarationFixup *fixup)
{
    const char *text = fixup->declarations;
    size_t length = fixup->declaration_length;
    for (size_t at = 0; text != NULL && at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            const char *value = text + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&name, &name_length);
            trim(&value, &value_length);
            if (span_case_equal(name, name_length, "font-family")
                || span_case_equal(name, name_length, "font")) {
                style_css_font_fixup_property(
                    context, fixup, name, name_length, value, value_length,
                    declaration_is_important(value, value_length));
            }
        }
        at = end + (end < length);
    }
}

void style_css_parse_context_dispose(StyleCssParseContext *context)
{
    if (context == NULL) return;
    if (context->sheet != NULL) {
        budget_free(context->sheet->budget, context->font_fixups);
    }
    context->font_fixups = NULL;
    context->font_fixup_count = 0;
    context->font_fixup_capacity = 0;
}

static void style_css_reintern_declarations(Stylesheet *sheet)
{
    if (sheet == NULL || sheet->declaration_count == 0) return;
    size_t old_count = sheet->declaration_count;
    if (old_count > UINT32_MAX
        || old_count > SIZE_MAX / sizeof(uint32_t)) return;
    uint32_t *mapping = budget_malloc(
        sheet->budget, old_count * sizeof(*mapping));
    if (mapping == NULL
        || !style_declaration_index_prepare(sheet, old_count)
        || sheet->declaration_index_slots == NULL) {
        budget_free(sheet->budget, mapping);
        return;
    }
    for (size_t i = 0; i < sheet->declaration_index_slot_count; i++) {
        sheet->declaration_index_slots[i] = UINT32_MAX;
    }
    size_t retained = 0;
    size_t table_mask = sheet->declaration_index_slot_count - 1u;
    for (size_t old = 0; old < old_count; old++) {
        /* Compaction rewrites the table in place and must finish, but a
           large bundle takes 0.1 s on the PSP: present and sample input.
           A cancel request persists to the next parse checkpoint. */
        if ((old & 255u) == 255u)
            (void) tilefinch_platform_cooperate("stylesheet-reintern", old);
        StyleDeclaration candidate = sheet->declarations[old];
        uint32_t hash = style_stored_declaration_hash(sheet, &candidate);
        size_t slot = (size_t) hash & table_mask;
        uint32_t duplicate = UINT32_MAX;
        for (size_t probes = 0;
             probes < sheet->declaration_index_slot_count;
             probes++, slot = (slot + 1u) & table_mask) {
            uint32_t indexed = sheet->declaration_index_slots[slot];
            if (indexed == UINT32_MAX) break;
            if (indexed < retained
                && style_declarations_equal(
                    sheet, &sheet->declarations[indexed], &candidate)) {
                duplicate = indexed;
                break;
            }
        }
        if (duplicate != UINT32_MAX) {
            mapping[old] = duplicate;
            if (candidate.deferred_declarations != NULL
                && (candidate.deferred_program_reserved
                    & STYLE_DEFERRED_ARENA_BACKED) == 0) {
                size_t bytes = candidate.deferred_length + 1u;
                if (bytes <= sheet->deferred_bytes) {
                    sheet->deferred_bytes -= bytes;
                }
                budget_free(sheet->budget, candidate.deferred_declarations);
            }
            continue;
        }
        if (retained != old) sheet->declarations[retained] = candidate;
        mapping[old] = (uint32_t) retained;
        size_t insert = (size_t) hash & table_mask;
        while (sheet->declaration_index_slots[insert] != UINT32_MAX) {
            insert = (insert + 1u) & table_mask;
        }
        sheet->declaration_index_slots[insert] = (uint32_t) retained;
        retained++;
    }
    for (size_t i = 0; i < sheet->count; i++) {
        uint32_t old = sheet->rules[i].declaration_index;
        if (old < old_count) sheet->rules[i].declaration_index = mapping[old];
    }
    sheet->declaration_count = retained;
    style_declaration_values_compact(sheet);
    size_t declaration_capacity = 32u;
    while (declaration_capacity < retained
           && declaration_capacity <= SIZE_MAX / 2u) {
        declaration_capacity *= 2u;
    }
    if (declaration_capacity >= retained
        && declaration_capacity < sheet->declaration_capacity) {
        StyleDeclaration *smaller = budget_realloc(
            sheet->budget, sheet->declarations,
            declaration_capacity * sizeof(*smaller));
        if (smaller != NULL) {
            sheet->declarations = smaller;
            sheet->declaration_capacity = declaration_capacity;
        }
    }
    size_t index_slots = 64u;
    while (retained > index_slots / 2u
           && index_slots <= SIZE_MAX / 2u) index_slots *= 2u;
    if (index_slots < sheet->declaration_index_slot_count) {
        uint32_t *smaller = budget_realloc(
            sheet->budget, sheet->declaration_index_slots,
            index_slots * sizeof(*smaller));
        if (smaller != NULL) {
            sheet->declaration_index_slots = smaller;
            sheet->declaration_index_slot_count = index_slots;
        }
    }
    for (size_t i = 0; i < sheet->declaration_index_slot_count; i++) {
        sheet->declaration_index_slots[i] = UINT32_MAX;
    }
    for (size_t i = 0; i < retained; i++) {
        if (!style_declaration_index_insert(sheet, (uint32_t) i)) break;
    }
    budget_free(sheet->budget, mapping);
}

bool style_css_parse_context_finish(StyleCssParseContext *context)
{
    if (context == NULL || context->sheet == NULL) return false;
    Stylesheet *sheet = context->sheet;
    bool completed = true;
    /* Fixups re-encode declarations parsed before their @font-face. */
    if (context->font_fixup_count != 0) sheet->rewrite_epoch++;
    for (size_t i = 0; i < context->font_fixup_count; i++) {
        if ((i & 15u) == 0
            && !tilefinch_platform_cooperate("stylesheet-font-fixup", i)) {
            completed = false;
            break;
        }
        style_css_font_fixup_apply(context, &context->font_fixups[i]);
    }
    if (completed && context->font_fixup_count != 0) {
        /* Forward references were deliberately unique while their family
           identity was unresolved. Compact equivalent final declarations
           and rewrite rule indices so the optimization does not increase
           retained page memory. Failure of this optional pass merely keeps
           the already-correct declarations separate. */
        tilefinch_platform_trace_step("css-reintern");
        style_css_reintern_declarations(sheet);
    }
    tilefinch_platform_trace_step("css-parse-dispose");
    style_css_parse_context_dispose(context);
    return completed;
}

bool stylesheet_style_element_applies(Stylesheet *sheet,
                                      lxb_dom_node_t *element)
{
    size_t length = 0;
    const char *type = document_attribute(element, "type", &length);
    if (type != NULL && length != 0
        && !(length == 8u && strncasecmp(type, "text/css", 8u) == 0))
        return false;
    const char *media = document_attribute(element, "media", &length);
    return media == NULL || length == 0
        || stylesheet_media_matches_for_parse(sheet, media, length);
}

/* One <style> element, for a full build and for an appended batch alike:
   it is recorded as a style source, then, when the policy allows inline
   style, its CSSOM override (if script set one) or else its Text children
   are parsed, confined to its shadow tree when it is inside one. False
   only when parsing fails. */
bool stylesheet_parse_style_element(
    StyleCssParseContext *context, lxb_dom_node_t *element,
    const TilefinchContentSecurityPolicy *content_security_policy)
{
    Stylesheet *sheet = context->sheet;
    size_t override_length = 0;
    const char *override = document_cssom_sheet_text(element, &override_length);
    stylesheet_note_style_element(sheet, element);
    if (!tilefinch_csp_allows_inline_style(content_security_policy, element)
        || !stylesheet_style_element_applies(sheet, element)) return true;
    unsigned scope_begin = sheet->next_order;
    bool scoped = document_shadow_carrier_containing(element) != NULL;
    /* Do not parse a confined source unless its order range can be
       recorded. Otherwise an allocation refusal makes it global. */
    if (scoped && !stylesheet_reserve_shadow_scope(sheet)) return true;
    sheet->parsing_scoped_source = scoped;
    bool parsed = true;
    if (override != NULL) {
        TILEFINCH_WORK_ADD(css_bytes, override_length);
        parsed = style_parse_css_range(context, override, 0, override_length);
    }
    for (lxb_dom_node_t *child = override == NULL ? element->first_child : NULL;
         parsed && child != NULL; child = child->next) {
        size_t length = 0;
        const char *css = document_text_data(child, &length);
        if (css == NULL) continue;
        TILEFINCH_WORK_ADD(css_bytes, length);
        parsed = style_parse_css_range(context, css, 0, length);
    }
    sheet->parsing_scoped_source = false;
    /* Whatever a failed parse appended stays confined too. */
    if (scoped)
        stylesheet_note_shadow_scope(sheet, element, scope_begin,
                                     sheet->next_order);
    return parsed;
}

bool stylesheet_parse_ir_body(StyleCssParseContext *parse,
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
            parsed = stylesheet_add_keyframes(sheet, selectors,
                operation.selector_length, declarations,
                operation.declaration_length);
            continue;
        }
        parsed = selector_list_to_rules(
            parse, selectors, operation.selector_length,
            declarations, operation.declaration_length);
    }
    sheet->current_container_query = outer_query;
    return parsed;
}
