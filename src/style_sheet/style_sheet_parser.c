/* Stylesheet CSS parser: the rule walk with nesting, @layer,
   @font-face, @keyframes and the parsed-IR builder, the @media and
   @supports conditions it evaluates, and property-value support
   checks. Part of the style_sheet owner
   (src/style_sheet/style_sheet_private.h). */

#include "style_sheet_private.h"

/* Whether `text` holds "animation" in any ASCII case. Every declaration
   name the motion scan keeps contains it, so a rule without it is skipped
   in one byte pass instead of a declaration-by-declaration parse. */
bool stylesheet_text_mentions_animation(const char *text, size_t length)
{
    static const char rest[] = "nimation";
    for (size_t at = 0; length >= 9u && at <= length - 9u; at++) {
        if ((text[at] | 0x20) != 'a') continue;
        size_t i = 0;
        while (i < 8u && (text[at + 1u + i] | 0x20) == rest[i]) i++;
        if (i == 8u) return true;
    }
    return false;
}

/* Bounds of the motion scheduler's CSS source: all of it, one rule's
   header or (animation-only) body, and how many keyframes blocks and
   animated style rules it keeps. Past any of them it is bounded out. */
#define STYLE_MOTION_CSS_MAXIMUM_BYTES (64u * 1024u)
#define STYLE_MOTION_CSS_MAXIMUM_RULE_BYTES 4096u

/* Optional scheduler metadata. Refusal leaves ordinary styling intact and
   the bootstrap can still discover inline motion from the DOM. Anything
   not kept sets motion_css_bounded_out: the source is then incomplete. */
static void stylesheet_note_motion_source(
    Stylesheet *sheet, const char *header, size_t header_length,
    const char *body, size_t body_length, bool keyframes)
{
    enum {
        maximum_bytes = STYLE_MOTION_CSS_MAXIMUM_BYTES,
        maximum_rule_bytes = STYLE_MOTION_CSS_MAXIMUM_RULE_BYTES
    };
    if (sheet == NULL || sheet->budget == NULL
        || sheet->motion_css_bounded_out
        || sheet->source.motion_source_blocked
        || sheet->parsing_scoped_source
        || sheet->current_container_query != 0) {
        if (keyframes && !sheet->parsing_adopted_sheet)
            sheet->motion_keyframes_untracked = true;
        return;
    }
    if (!keyframes && !stylesheet_text_mentions_animation(body, body_length))
        return;
    char declarations[maximum_rule_bytes];
    size_t kept = 0;
    if (!keyframes) {
        for (size_t at = 0; at < body_length;) {
            at = skip_css_space_and_comments(body, body_length, at);
            if (at == body_length) break;
            size_t end = find_declaration_end(body, body_length, at);
            const char *item = body + at;
            size_t length = end - at;
            trim(&item, &length);
            const char *colon = memchr(item, ':', length);
            if (colon != NULL) {
                const char *name = item;
                size_t name_length = (size_t) (colon - item);
                trim(&name, &name_length);
                bool animation = (name_length == 9
                    && span_case_equal(name, name_length, "animation"))
                    || (name_length > 10
                        && span_case_equal(name, 10, "animation-"))
                    || ((name_length == 17
                         || (name_length > 17 && name[17] == '-'))
                        && span_case_equal(name, 17, "-webkit-animation"));
                if (animation) {
                    if (length >= sizeof(declarations) - kept) {
                        sheet->motion_css_bounded_out = true;
                        return;
                    }
                    memcpy(declarations + kept, item, length);
                    kept += length;
                    declarations[kept++] = ';';
                }
            }
            at = end + (end < body_length);
        }
        if (kept == 0) return;
        body = declarations;
        body_length = kept;
    }
    if (header_length > maximum_rule_bytes
        || body_length > maximum_rule_bytes
        || (keyframes
            ? sheet->motion_css_keyframes >= STYLE_MOTION_CSS_MAXIMUM_KEYFRAMES
            : sheet->motion_css_rules >= STYLE_MOTION_CSS_MAXIMUM_RULES)) {
        sheet->motion_css_bounded_out = true;
        return;
    }
    size_t added = header_length + body_length + 3u;
    if (added > maximum_bytes - sheet->motion_css_length) {
        sheet->motion_css_bounded_out = true;
        return;
    }
    size_t needed = sheet->motion_css_length + added + 1u;
    if (needed > sheet->motion_css_capacity) {
        size_t capacity = sheet->motion_css_capacity != 0
            ? sheet->motion_css_capacity : 512u;
        while (capacity < needed && capacity < maximum_bytes + 1u) {
            capacity = capacity > (maximum_bytes + 1u) / 2u
                ? maximum_bytes + 1u : capacity * 2u;
        }
        char *source = budget_realloc(sheet->budget, sheet->motion_css, capacity);
        if (source == NULL) {
            sheet->motion_css_bounded_out = true;
            return;
        }
        sheet->motion_css = source;
        sheet->motion_css_capacity = capacity;
    }
    char *out = sheet->motion_css + sheet->motion_css_length;
    memcpy(out, header, header_length);
    out[header_length] = '{';
    memcpy(out + header_length + 1u, body, body_length);
    out[header_length + body_length + 1u] = '}';
    out[header_length + body_length + 2u] = '\n';
    /* A plain <style>'s first piece numbers it; with the numbers used up,
       only a rebuild takes it out. */
    uint8_t *plain = sheet->motion_source_known
        ? &sheet->style_source_plain[sheet->style_source_count - 1u] : NULL;
    if (plain != NULL && *plain == 1u)
        *plain = sheet->motion_source_last == UINT8_MAX - 1u
            ? 0 : ++sheet->motion_source_last + 1u;
    size_t chunk = (size_t) sheet->motion_css_rules
        + sheet->motion_css_keyframes;
    sheet->motion_css_lengths[chunk] = (uint16_t) added;
    sheet->motion_css_sources[chunk] = plain == NULL ? 0 : *plain;
    sheet->motion_css_length += added;
    sheet->motion_css[sheet->motion_css_length] = '\0';
    if (keyframes) sheet->motion_css_keyframes++;
    else sheet->motion_css_rules++;
}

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

static bool retained_presentation_number(const char *value,
                                         size_t value_length,
                                         double minimum, double maximum,
                                         bool allow_percent)
{
    char copy[64];
    if (value_length == 0 || value_length >= sizeof(copy)) return false;
    memcpy(copy, value, value_length);
    copy[value_length] = '\0';
    char *end = NULL;
    double parsed = strtod(copy, &end);
    if (end == copy) return false;
    if (allow_percent && *end == '%' && end[1] == '\0') {
        parsed /= 100.0;
        end++;
    }
    return *end == '\0' && parsed >= minimum && parsed <= maximum;
}

static bool retained_presentation_length(Stylesheet *sheet,
                                         const char *value,
                                         size_t value_length,
                                         bool negative_allowed)
{
    StyleLength parsed = 0;
    bool percent = false;
    size_t programs = sheet->math_program_count;
    size_t instructions = sheet->math_instruction_count;
    bool valid = parse_style_length(
        sheet, value, value_length, &parsed, &percent);
    style_math_restore(sheet, programs, instructions);
    return valid && (negative_allowed || parsed >= 0);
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
    if (span_equal(name, name_length, "fill")
        || span_equal(name, name_length, "stroke")) {
        if (span_case_equal(value, value_length, "none")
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
        return value_length > 6
            && strncasecmp(value, "url(#", 5) == 0
            && value[value_length - 1] == ')'
            && memchr(value + 5, ')', value_length - 6) == NULL;
    }
    if (span_equal(name, name_length, "fill-opacity")
        || span_equal(name, name_length, "stroke-opacity")
        || span_equal(name, name_length, "opacity")) {
        return retained_presentation_number(
            value, value_length, 0.0, 1.0, true);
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
        return retained_presentation_number(
            value, value_length, 1.0, 1000000.0, false);
    }
    if (span_equal(name, name_length, "stroke-width")) {
        return retained_presentation_length(
            sheet, value, value_length, false);
    }
    if (span_equal(name, name_length, "stroke-dashoffset")) {
        return retained_presentation_length(
            sheet, value, value_length, true);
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
                    sheet, value + start, at - start, false)) {
                return false;
            }
        }
        return count != 0;
    }
    return false;
}

/* The stored (standard) name of a retained layout property, or NULL. */
static const char *retained_layout_property(const char *name,
                                            size_t name_length)
{
    int index = style_sparse_property_index(name, name_length);
    return index < 0 ? NULL : style_sparse_properties[index].name;
}

/* Whether a declaration of sparse row `sparse` enters the cascade. An
   anchor-positioning value must pass its @supports check, so an invalid
   one is dropped and cannot hide an earlier valid one. CSS-wide keywords
   pass, and so does a var() value, which is checked once substituted
   (style_retained_property_value). Other sparse properties keep any
   value. */
bool style_sparse_declaration_valid(int sparse, const char *value,
                                           size_t value_length)
{
    if (sparse < 0 || style_sparse_properties[sparse].presence
                          != STYLE_SPARSE_PRESENCE_ANCHOR) return true;
    return supports_variable_syntax(value, value_length)
        || style_supports_retained_layout_value(NULL, (size_t) sparse, value,
                                          value_length);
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

static size_t find_matching_brace(const char *css, size_t open, size_t length)
{
    int depth = 1;
    char quote = 0;
    for (size_t i = open + 1; i < length; i++) {
        if (quote != 0) {
            if (css[i] == '\\' && i + 1 < length) i++;
            else if (css[i] == quote) quote = 0;
            continue;
        }
        /* Escaped punctuation in generated selectors and declaration values
           is syntax-neutral.  Without this, content:\"\" opens a phantom
           quote and the matching-brace scan consumes the stylesheet suffix. */
        if (css[i] == '\\' && i + 1 < length) { i++; continue; }
        if (css[i] == '\'' || css[i] == '"') { quote = css[i]; continue; }
        if (css[i] == '/' && i + 1 < length && css[i + 1] == '*') {
            i += 2;
            while (i + 1 < length && !(css[i] == '*' && css[i + 1] == '/')) i++;
            i++;
            continue;
        }
        if (css[i] == '{') depth++;
        else if (css[i] == '}' && --depth == 0) return i;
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

static bool supports_implemented_property(Stylesheet *sheet,
                                          const char *name,
                                          size_t name_length)
{
    if (name_length > 2 && name[0] == '-' && name[1] == '-') return true;
    if (style_retained_presentation_property(name, name_length) != NULL) {
        return true;
    }
    if (retained_layout_property(name, name_length) != NULL) return true;
    static const char *const probes[] = {
        "0", "1", "0px", "none", "auto", "normal", "block",
        "visible", "static", "row", "nowrap", "start", "stretch",
        "contain", "serif", "solid", "#000"
    };
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++) {
        char declaration[160];
        int written = snprintf(declaration, sizeof(declaration), "%.*s:%s",
                               (int) name_length, name, probes[i]);
        if (written < 0 || (size_t) written >= sizeof(declaration)) {
            return false;
        }
        size_t program_count = sheet->math_program_count;
        size_t instruction_count = sheet->math_instruction_count;
        ComputedStyle ignored = {0};
        uint64_t mask = 0, mask_high = 0;
        bool parsed = style_parse_declarations(
            sheet, declaration, (size_t) written, &ignored, &mask,
            &mask_high, NULL, false, -1, NULL, NULL);
        style_math_restore(sheet, program_count, instruction_count);
        if (parsed && (mask != 0 || mask_high != 0)) return true;
    }
    return false;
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
    (void) sheet;
    return span_case_equal(value, length, "none")
        || (length > 7 && value[length - 1] == ')'
            && (strncasecmp(value, "inset(", 6) == 0
                || strncasecmp(value, "circle(", 7) == 0));
}

SPARSE_KEYWORDS(user_select, "auto", "text", "none", "all")

SPARSE_KEYWORDS(touch_action, "auto", "none", "manipulation", "pan-x",
                "pan-y", "pan-x pan-y", "pan-y pan-x")

static bool sparse_supports_text_size_adjust(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    if (span_case_equal(value, value_length, "auto")
        || span_case_equal(value, value_length, "none")) return true;
    char text[32];
    if (value_length < 2 || value_length >= sizeof(text)) return false;
    memcpy(text, value, value_length);
    text[value_length] = '\0';
    char *end = NULL;
    double number = strtod(text, &end);
    return end != text && *end == '%' && end[1] == '\0'
        && isfinite(number) && number >= 0.0 && number <= 250.0;
}

SPARSE_KEYWORDS(resize, "none", "both", "horizontal", "vertical", "block",
                "inline")

SPARSE_KEYWORDS(text_wrap, "wrap", "auto", "balance", "pretty")

static bool sparse_supports_contain_intrinsic_size(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    size_t cursor = 0, start = 0, end = 0, lengths = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        if (span_case_equal(value + start, end - start, "auto")) {
            continue;
        }
        if (++lengths > 2
            || !retained_presentation_length(
                sheet, value + start, end - start, false)) {
            return false;
        }
    }
    return lengths == 1 || lengths == 2;
}

SPARSE_KEYWORDS(isolation, "auto", "isolate")

static bool sparse_supports_logical_radius(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return retained_presentation_length(sheet, value, value_length, false);
}

static bool sparse_supports_translate(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "none")) return true;
    size_t cursor = 0, start = 0, end = 0, count = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        if (++count > 2
            || !retained_presentation_length(
                   sheet, value + start, end - start, true)) return false;
    }
    return count == 1 || count == 2;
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
    uint16_t scale = 0;
    bool mirror[2];
    return style_scale_value_q14(text, &scale, mirror);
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
    int16_t rotation = 0;
    return style_rotate_value_quadrants(text, &quadrants)
        || style_rotate_value_q6(text, &rotation);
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
        "all-scroll", "zoom-in", "zoom-out"
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        if (span_case_equal(value, value_length, values[i])) return true;
    }
    return false;
}

SPARSE_KEYWORDS(scroll_behavior, "auto", "smooth")

SPARSE_KEYWORDS(scrollbar_width, "auto", "thin", "none")

static bool sparse_supports_scrollbar_color(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "auto")) return true;
    size_t split = 0;
    while (split < value_length
           && !isspace((unsigned char) value[split])) split++;
    while (split < value_length
           && isspace((unsigned char) value[split])) split++;
    if (split == 0 || split >= value_length) return false;
    uint32_t ignored_color = 0;
    uint8_t ignored_alpha = 0;
    return style_parse_color_with_alpha(
               sheet, value, split, &ignored_color, &ignored_alpha)
        && style_parse_color_with_alpha(
               sheet, value + split, value_length - split,
               &ignored_color, &ignored_alpha);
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
                    sheet, value + start, end - start, !padding))) {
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
            sheet, value, value_length, false);
}

static bool sparse_supports_scroll_margin_side(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return retained_presentation_length(sheet, value, value_length, true);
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
            sheet, value, value_length, false);
}

static bool sparse_supports_column_gap(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    return span_case_equal(value, value_length, "normal")
        || retained_presentation_length(
            sheet, value, value_length, false);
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
                sheet, first, first_length, false);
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

SPARSE_KEYWORDS(text_rendering, "auto", "optimizeSpeed", "optimizeLegibility",
                "geometricPrecision")

static bool sparse_supports_tab_size(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    if (value_length == 0 || value_length > 6) return false;
    for (size_t i = 0; i < value_length; i++)
        if (!isdigit((unsigned char) value[i])) return false;
    return true;
}

SPARSE_KEYWORDS(mix_blend_mode, "normal", "multiply", "screen", "darken")

static bool sparse_supports_backdrop_filter(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "none")) return true;
    if (value_length < 7 || strncasecmp(value, "blur(", 5) != 0
        || value[value_length - 1] != ')') return false;
    return retained_presentation_length(
        sheet, value + 5, value_length - 6, false);
}

SPARSE_KEYWORDS(backface_visibility, "visible", "hidden")

SPARSE_KEYWORDS(transform_style, "flat", "preserve-3d")

static bool sparse_supports_color_scheme(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    size_t cursor = 0, start = 0, end = 0, count = 0;
    while (style_next_top_level_token(
               value, value_length, &cursor, &start, &end)) {
        const char *word = value + start;
        size_t word_length = end - start;
        if (!span_case_equal(word, word_length, "normal")
            && !span_case_equal(word, word_length, "light")
            && !span_case_equal(word, word_length, "dark")
            && !span_case_equal(word, word_length, "only")) return false;
        count++;
    }
    return count != 0;
}

static bool sparse_supports_border_image_source(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    if (span_case_equal(value, value_length, "none")) return true;
    StyleGradient gradient = {0};
    size_t gradient_length = value_length;
    unsigned nesting = 0;
    for (size_t at = 0; at < value_length; at++) {
        if (value[at] == '(') nesting++;
        else if (value[at] == ')' && nesting != 0 && --nesting == 0) {
            gradient_length = at + 1u;
            break;
        }
    }
    return style_parse_gradient(sheet, value, gradient_length, &gradient)
        && gradient.stop_count != 0;
}

/* Retained for getComputedStyle; the flat border approximation takes its
   geometry from the ordinary border properties. */
static bool sparse_supports_border_image_geometry(
    Stylesheet *sheet, const char *value, size_t value_length)
{
    (void) sheet;
    (void) value;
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

static bool supports_word_at(const char *text, size_t length, size_t at,
                             const char *word)
{
    size_t word_length = strlen(word);
    if (at + word_length > length) return false;
    for (size_t i = 0; i < word_length; i++) {
        if (tolower((unsigned char) text[at + i])
            != tolower((unsigned char) word[i])) return false;
    }
    return true;
}

static bool supports_selector_pseudo(const char *name, size_t length)
{
    static const char *const supported[] = {
        "active", "any-link", "checked", "defined", "disabled", "empty",
        "enabled", "first-child", "first-of-type", "focus",
        "focus-visible", "focus-within", "fullscreen", "has", "hover", "is", "lang",
        "last-child", "last-of-type", "link", "modal", "not", "nth-child",
        "nth-last-child", "nth-last-of-type", "nth-of-type", "only-child",
        "only-of-type", "open", "optional", "popover-open", "required",
        "root", "scope", "visited", "where", "-moz-any", "-webkit-any", "host",
        "before", "after", "placeholder", "marker"
    };
    for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); i++) {
        if (strlen(supported[i]) == length
            && strncasecmp(name, supported[i], length) == 0) return true;
    }
    return false;
}

static bool supports_selector_syntax(const char *text, size_t length)
{
    trim(&text, &length);
    if (length == 0 || length >= STYLE_SELECTOR_TEXT_CAPACITY) return false;
    unsigned round = 0, square = 0;
    char quote = 0;
    bool token = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char character = (unsigned char) text[i];
        if (quote != 0) {
            if (character == '\\' && i + 1 < length) i++;
            else if (character == (unsigned char) quote) quote = 0;
            continue;
        }
        if (character == '\'' || character == '"') {
            quote = (char) character;
        } else if (character == '[') {
            if (++square > 8) return false;
            token = true;
        } else if (character == ']') {
            if (square == 0) return false;
            square--;
        } else if (character == '(') {
            if (++round > 8) return false;
        } else if (character == ')') {
            if (round == 0) return false;
            round--;
        } else if (character == '{' || character == '}' || character == ';'
                   || character == '@') {
            return false;
        } else if (character == ':') {
            size_t name = i + 1;
            if (name < length && text[name] == ':') name++;
            size_t end = name;
            while (end < length
                   && (isalnum((unsigned char) text[end])
                       || text[end] == '-' || text[end] == '_')) end++;
            if (end == name
                || !supports_selector_pseudo(
                       text + name, end - name)) return false;
            i = end - 1;
            token = true;
        } else if (!isspace(character) && character != ','
                   && character != '>' && character != '+'
                   && character != '~' && character != '&') {
            token = true;
        }
    }
    return token && quote == 0 && round == 0 && square == 0;
}

static bool supports_matches_depth(Stylesheet *sheet, const char *text,
                                   size_t length, unsigned depth)
{
    trim(&text, &length);
    if (depth >= 8 || length == 0) return false;
    if (length > 3 && supports_word_at(text, length, 0, "not")
        && isspace((unsigned char) text[3])) {
        return !supports_matches_depth(sheet, text + 4, length - 4,
                                       depth + 1);
    }
    if (text[0] == '(' && text[length - 1] == ')') {
        int nesting = 0;
        bool encloses_all = true;
        char quote = 0;
        for (size_t i = 0; i < length; i++) {
            if (quote != 0) {
                if (text[i] == '\\' && i + 1 < length) i++;
                else if (text[i] == quote) quote = 0;
                continue;
            }
            if (text[i] == '\'' || text[i] == '"') {
                quote = text[i];
            } else if (text[i] == '(') {
                nesting++;
            } else if (text[i] == ')' && --nesting == 0
                       && i + 1 < length) {
                encloses_all = false;
                break;
            }
        }
        if (encloses_all && quote == 0 && nesting == 0) {
            return supports_matches_depth(sheet, text + 1, length - 2,
                                           depth + 1);
        }
    }
    int nesting = 0, square = 0;
    char quote = 0;
    size_t operator_at = SIZE_MAX;
    size_t operator_length = 0;
    unsigned operator_kind = 0;
    for (size_t i = 0; i < length; i++) {
        if (quote != 0) {
            if (text[i] == '\\' && i + 1 < length) i++;
            else if (text[i] == quote) quote = 0;
            continue;
        }
        if (text[i] == '\'' || text[i] == '"') {
            quote = text[i];
        } else if (text[i] == '(') {
            nesting++;
        } else if (text[i] == ')') {
            if (nesting == 0) return false;
            nesting--;
        } else if (text[i] == '[') {
            square++;
        } else if (text[i] == ']') {
            if (square == 0) return false;
            square--;
        }
        if (nesting != 0 || square != 0 || !isspace((unsigned char) text[i])) {
            continue;
        }
        size_t word = i;
        while (word < length && isspace((unsigned char) text[word])) word++;
        unsigned kind = supports_word_at(text, length, word, "or")
                        && word + 2 < length
                        && isspace((unsigned char) text[word + 2])
            ? 1u
            : (supports_word_at(text, length, word, "and")
               && word + 3 < length
               && isspace((unsigned char) text[word + 3])
                   ? 2u : 0u);
        if (kind == 0) continue;
        if (operator_kind != 0 && operator_kind != kind) return false;
        operator_kind = kind;
        if (operator_at == SIZE_MAX) {
            operator_at = i;
            operator_length = (word - i) + (kind == 1 ? 2u : 3u);
        }
    }
    if (quote != 0 || nesting != 0 || square != 0) return false;
    if (operator_at != SIZE_MAX) {
        size_t right = operator_at + operator_length;
        while (right < length
               && isspace((unsigned char) text[right])) right++;
        bool left_result = supports_matches_depth(
            sheet, text, operator_at, depth + 1);
        bool right_result = supports_matches_depth(
            sheet, text + right, length - right, depth + 1);
        return operator_kind == 1
            ? left_result || right_result
            : left_result && right_result;
    }
    if (length > 10 && supports_word_at(text, length, 0, "selector")
        && text[8] == '(' && text[length - 1] == ')') {
        return supports_selector_syntax(text + 9, length - 10);
    }
    const char *colon = memchr(text, ':', length);
    if (colon == NULL) return false;
    const char *name = text;
    size_t name_length = (size_t) (colon - text);
    const char *value = colon + 1;
    size_t value_length = length - name_length - 1;
    trim(&name, &name_length);
    trim(&value, &value_length);
    char normalized_name[96];
    if (name_length == 0 || name_length >= sizeof(normalized_name)) {
        return false;
    }
    for (size_t i = 0; i < name_length; i++) {
        normalized_name[i] =
            (char) tolower((unsigned char) name[i]);
    }
    normalized_name[name_length] = '\0';
    name = normalized_name;
    if (span_case_equal(name, name_length, "font-variation-settings")) {
        return span_case_equal(value, value_length, "normal");
    }
    if (span_case_equal(value, value_length, "revert-rule")) {
        return supports_implemented_property(sheet, name, name_length);
    }
    if (style_retained_presentation_property(name, name_length) != NULL) {
        return retained_presentation_value_supported(
            sheet, name, name_length, value, value_length);
    }
    int sparse = style_sparse_property_index(name, name_length);
    if (sparse >= 0) {
        /* A var() value is valid at parse time for any property. */
        return supports_variable_syntax(value, value_length)
            || style_supports_retained_layout_value(
                sheet, (size_t) sparse, value, value_length);
    }
    if (supports_variable_syntax(value, value_length)) {
        return supports_implemented_property(sheet, name, name_length);
    }
    if (span_equal(name, name_length, "display")) {
        char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (!style_resolve_value(sheet, value, value_length, resolved,
                           sizeof(resolved), 0)) return false;
        static const char *supported[] = {
            "none", "inline", "inline-block", "block", "contents",
            "flow-root", "list-item", "flex", "inline-flex", "grid",
            "inline-grid", "table", "table-row", "table-cell",
            "table-row-group", "table-header-group", "table-footer-group",
            "table-column", "table-column-group", "table-caption"
        };
        for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); i++) {
            if (strcmp(resolved, supported[i]) == 0) return true;
        }
        return false;
    }
    char declaration[320];
    int written = snprintf(declaration, sizeof(declaration), "%.*s:%.*s",
                           (int) name_length, name, (int) value_length, value);
    if (written < 0 || (size_t) written >= sizeof(declaration)) return false;
    ComputedStyle ignored = {0};
    uint64_t mask = 0;
    uint64_t mask_high = 0;
    size_t program_count = sheet->math_program_count;
    size_t instruction_count = sheet->math_instruction_count;
    uint16_t anchor_name_count = sheet->anchor_name_count;
    bool had_anchor_rules = sheet->has_anchor_rules;
    bool parsed = style_parse_declarations(
        sheet, declaration, (size_t) written, &ignored, &mask, &mask_high,
        NULL, false, -1, NULL, NULL);
    /* Capability and diagnostic probes are observational.  Retaining their
       packed programs can starve the fixed pool before a matching rule is
       ever resolved. */
    style_math_restore(sheet, program_count, instruction_count);
    sheet->anchor_name_count = anchor_name_count;
    sheet->has_anchor_rules = had_anchor_rules;
    return parsed && (mask != 0 || mask_high != 0);
}

static bool supports_matches(Stylesheet *sheet, const char *text,
                             size_t length)
{
    return supports_matches_depth(sheet, text, length, 0);
}

bool stylesheet_supports_matches(Stylesheet *sheet, const char *query,
                                 size_t query_length)
{
    return sheet != NULL && query != NULL
           && supports_matches(sheet, query, query_length);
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
            if (span_contains_text(value, value_length, "var(")) {
                STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_deferred_declarations);
                at = end + (end < length);
                continue;
            }
            char condition[320];
            int written = snprintf(condition, sizeof(condition), "%.*s:%.*s",
                                   (int) name_length, name,
                                   (int) value_length, value);
            bool supported = written >= 0
                             && (size_t) written < sizeof(condition)
                             && supports_matches_depth(
                                    sheet, condition, (size_t) written, 0);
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
    _Static_assert(STYLE_LAYER_CAPACITY < UINT8_MAX,
                   "layer IDs must fit in the packed cascade key");
    unsigned parent = sheet->current_layer == UINT_MAX
        ? UINT8_MAX : (sheet->current_layer & UINT8_MAX);
    if (name_length == 0) {
        if (sheet->layer_count >= STYLE_LAYER_CAPACITY) {
            return STYLE_LAYER_CAPACITY - 1;
        }
        size_t anonymous = sheet->layer_count++;
        sheet->layer_parents[anonymous] = (uint8_t) parent;
        return (unsigned) anonymous;
    }

    /* A layer's durable identity is its qualified path.  Register every
       path component so nested order can be flattened according to the
       cascade spec without adding a heap-backed layer tree. */
    char qualified[STYLE_LAYER_NAME_CAPACITY];
    size_t qualified_length = 0;
    if (parent != UINT8_MAX && parent < sheet->layer_count) {
        qualified_length = strlen(sheet->layer_names[parent]);
        if (qualified_length != 0
            && qualified_length + 1 < sizeof(qualified)) {
            memcpy(qualified, sheet->layer_names[parent], qualified_length);
            qualified[qualified_length++] = '.';
        }
    }
    unsigned result = parent;
    for (size_t at = 0; at < name_length;) {
        while (at < name_length
               && isspace((unsigned char) name[at])) at++;
        size_t end = at;
        while (end < name_length && name[end] != '.') end++;
        size_t component_end = end;
        while (component_end > at
               && isspace((unsigned char) name[component_end - 1])) {
            component_end--;
        }
        size_t component_length = component_end - at;
        if (component_length == 0
            || qualified_length + component_length
                   >= sizeof(qualified)) {
            return result == UINT8_MAX ? STYLE_LAYER_CAPACITY - 1 : result;
        }
        memcpy(qualified + qualified_length, name + at, component_length);
        qualified_length += component_length;
        qualified[qualified_length] = '\0';

        size_t found = sheet->layer_count;
        for (size_t i = 0; i < sheet->layer_count; i++) {
            if (strlen(sheet->layer_names[i]) == qualified_length
                && memcmp(sheet->layer_names[i], qualified,
                          qualified_length) == 0) {
                found = i;
                break;
            }
        }
        if (found == sheet->layer_count) {
            if (sheet->layer_count >= STYLE_LAYER_CAPACITY) {
                return result == UINT8_MAX
                    ? STYLE_LAYER_CAPACITY - 1 : result;
            }
            found = sheet->layer_count++;
            memcpy(sheet->layer_names[found], qualified,
                   qualified_length + 1u);
            sheet->layer_parents[found] = (uint8_t) result;
        }
        result = (unsigned) found;
        if (end < name_length) {
            if (qualified_length + 1 >= sizeof(qualified)) return result;
            qualified[qualified_length++] = '.';
            at = end + 1;
        } else {
            at = end;
        }
    }
    return result;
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
    for (size_t i = 0; format[i] != '\0'; i++) {
        format[i] = (char) tolower((unsigned char) format[i]);
    }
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
    if (tail != length) {
        size_t format_open = 0;
        if (!css_function_at(text + tail, length - tail, "format",
                             &format_open)) return NULL;
        format_open += tail;
        size_t format_close = css_function_close(text, length, format_open);
        if (format_close == length
            || !web_font_format_supported(text + format_open + 1,
                                          format_close - format_open - 1)
            || skip_css_space_and_comments(text, length, format_close + 1)
                != length) return NULL;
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

static size_t web_font_sources(Stylesheet *sheet, const char *text, size_t length,
                               char *references[STYLE_WEB_FONT_SOURCE_LIMIT])
{
    size_t count = 0;
    for (size_t at = 0; at < length;) {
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
        char *candidate = web_font_source_item(sheet, text + at, end - at);
        if (candidate != NULL) {
            bool duplicate = false;
            for (size_t i = 0; i < count; i++) {
                if (strcmp(references[i], candidate) == 0) duplicate = true;
            }
            if (!duplicate && count < STYLE_WEB_FONT_SOURCE_LIMIT) {
                references[count] = candidate;
                count++;
                if (count == STYLE_WEB_FONT_SOURCE_LIMIT) break;
            } else {
                budget_free(sheet->budget, candidate);
            }
        }
        at = end + (end < length);
    }
    return count;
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
        if (strcmp(fonts->locals[i].name, family) == 0) return true;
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
    uint16_t weight = 400, weight_max = 0;
    bool normal_style = true;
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
            if (span_case_equal(name, name_length, "font-family")) {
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
                if (!style_parse_font_weight_component(value+start, split-start, &weight)) normal_style = false;
                start = skip_css_space_and_comments(value, value_length, split);
                split = start;
                while (split < value_length && !isspace((unsigned char)value[split])
                    && !(value[split] == '/' && split+1 < value_length && value[split+1] == '*')) split++;
                if (start != value_length
                    && (!style_parse_font_weight_component(value+start, split-start, &weight_max)
                        || weight_max < weight
                        || skip_css_space_and_comments(value,value_length,split) != value_length)) normal_style = false;
            } else if (span_case_equal(name, name_length, "font-style")) {
                normal_style = normal_style && web_font_normal_style(value, value_length);
            }
        }
        at = end + (end < length);
    }
    char family[STYLE_WEB_FONT_NAME_CAPACITY];
    if (!normal_style || family_value == NULL || source_value == NULL
        || !style_canonical_font_family_name(family_value, family_length,
                                       family)) {
        fonts->stats.unsupported_sources++;
        return;
    }
    char *references[STYLE_WEB_FONT_SOURCE_LIMIT] = {0};
    size_t source_count = web_font_sources(sheet, source_value, source_length,
                                           references);
    if (source_count == 0) {
        if (!register_local_font(fonts, family, source_value, source_length))
            fonts->stats.unsupported_sources++;
        return;
    }
    size_t family_slot = fonts->family_count;
    for (size_t i = 0; i < fonts->family_count; i++) {
        if (strcmp(fonts->families[i].name, family) == 0) {
            family_slot = i;
            break;
        }
    }
    if (family_slot == fonts->family_count) {
        if (fonts->family_count == TILEFINCH_WEB_FONT_FAMILY_LIMIT) {
            fonts->stats.skipped_family_limit++;
            goto font_sources_done;
        }
        memcpy(fonts->families[family_slot].name, family,
               strlen(family) + 1u);
        fonts->family_count++;
    }
    uint16_t *weights = fonts->loaded.families[family_slot].weights;
    uint16_t *maxima = fonts->loaded.families[family_slot].weight_max;
    size_t face_slot = weight >= 600 ? 1u : 0u;
    for (size_t i = 0; i < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; i++) {
        if (weights[i] == weight && maxima[i] == weight_max) { face_slot = i; break; }
    }
    if (weights[face_slot] != 0
        && (weights[face_slot] != weight || maxima[face_slot] != weight_max)) {
        for (face_slot = 2; face_slot < TILEFINCH_WEB_FONT_WEIGHT_LIMIT;
             face_slot++) if (weights[face_slot] == 0) break;
        if (face_slot == TILEFINCH_WEB_FONT_WEIGHT_LIMIT) {
            fonts->stats.skipped_source_limit++;
            goto font_sources_done;
        }
    }
    weights[face_slot] = weight;
    maxima[face_slot] = weight_max;
    StyleWebFontFaceSource *destination =
        &fonts->families[family_slot].faces[face_slot];
    /* Head-time streaming discovery can precede the text census. Give the
       common Latin subset priority then, but keep other sources as ordinary
       fallbacks. A known non-Latin document uses its actual page bloom. */
    uint64_t demanded_pages = sheet->font_text_pages != 0
        ? sheet->font_text_pages : UINT64_C(1);
    uint8_t text_priority = 0;
    for (uint64_t shared = unicode_pages & demanded_pages; shared != 0;
         shared &= shared - 1u) text_priority++;
    /* One face loads one file. The one with most of the text comes before
       any that shares more pages through a few symbols or accents. */
    if (unicode_pages & (UINT64_C(1) << (sheet->font_primary_page & 63u)))
        text_priority += 64u;
    for (size_t source = 0; source < source_count; source++) {
        bool duplicate = false;
        for (size_t i = 0; i < destination->source_count; i++) {
            const char *retained_base = destination->source_bases[i];
            bool same_base = (retained_base == NULL
                              && source_base_url == NULL)
                || (retained_base != NULL && source_base_url != NULL
                    && strcmp(retained_base, source_base_url) == 0);
            bool same_policy = retained_base == NULL
                ? source_base_url == NULL
                : source_base_url != NULL
                  && source_referrer_policy != NULL
                  && strcmp(destination->source_referrer_policies[i],
                            source_referrer_policy) == 0;
            if (same_base && same_policy
                && strcmp(destination->references[i], references[source])
                       == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            fonts->stats.duplicate_sources++;
            continue;
        }
        size_t replace = destination->source_count;
        if (text_priority && destination->source_count == STYLE_WEB_FONT_SOURCE_LIMIT
            && !fonts->loaded.families[family_slot].faces[face_slot].loaded) {
            uint8_t lowest = text_priority;
            for (size_t i = 0; i < destination->source_count; i++) {
                if (destination->text_priority[i] < lowest) {
                    replace = i;
                    lowest = destination->text_priority[i];
                }
            }
        }
        if (replace == destination->source_count
            && (destination->source_count == STYLE_WEB_FONT_SOURCE_LIMIT
                || stylesheet_web_font_source_count(sheet)
                    >= STYLE_WEB_FONT_TOTAL_SOURCE_LIMIT)) {
            fonts->stats.skipped_source_limit++;
            continue;
        }
        char *reference = references[source];
        size_t reference_bytes = budget_usable_size(reference);
        if (fonts->retained_source_bytes > WEB_FONT_RETAINED_SOURCE_LIMIT
            || reference_bytes > WEB_FONT_RETAINED_SOURCE_LIMIT
                - fonts->retained_source_bytes) {
            fonts->stats.skipped_source_limit++;
            continue;
        }
        fonts->retained_source_bytes += reference_bytes;
        char *base = NULL;
        if (reference != NULL && source_base_url != NULL) {
            base = web_font_copy(sheet, source_base_url,
                                 &fonts->retained_source_bytes);
        }
        if (reference == NULL
            || (source_base_url != NULL && base == NULL)) {
            if (reference != NULL) {
                size_t bytes = reference_bytes;
                if (bytes <= fonts->retained_source_bytes) {
                    fonts->retained_source_bytes -= bytes;
                }
            }
            fonts->stats.skipped_source_limit++;
            continue;
        }
        size_t index = replace;
        if (index == destination->source_count) destination->source_count++;
        else {
            fonts->retained_source_bytes -= budget_usable_size(destination->references[index]);
            budget_free(sheet->budget, destination->references[index]);
            if (destination->source_bases[index] != NULL) {
                fonts->retained_source_bytes -= budget_usable_size(destination->source_bases[index]);
                budget_free(sheet->budget, destination->source_bases[index]);
            }
            memset(destination->source_referrer_policies[index], 0,
                   sizeof(destination->source_referrer_policies[index]));
            fonts->stats.skipped_source_limit++;
        }
        destination->text_priority[index] = text_priority;
        destination->references[index] = reference;
        references[source] = NULL;
        destination->source_bases[index] = base;
        if (source_base_url != NULL) {
            memcpy(destination->source_referrer_policies[index],
                   source_referrer_policy,
                   strlen(source_referrer_policy) + 1u);
        }
        fonts->stats.sources_selected++;
    }
font_sources_done:
    for (size_t source = 0; source < source_count; source++)
        budget_free(sheet->budget, references[source]);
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

static bool selector_list_to_rules(StyleCssParseContext *context,
                                   const char *selectors,
                                   size_t selector_length,
                                   const char *declarations,
                                   size_t declaration_length)
{
    Stylesheet *sheet = context == NULL ? NULL : context->sheet;
    stylesheet_note_motion_source(sheet, selectors, selector_length,
                                   declarations, declaration_length, false);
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

static bool nested_selector_expand_one(const char *parent,
                                       size_t parent_length,
                                       const char *child,
                                       size_t child_length,
                                       char output[STYLE_SELECTOR_CAPACITY])
{
    trim(&parent, &parent_length);
    trim(&child, &child_length);
    if (parent_length == 0 || child_length == 0) return false;
    size_t used = 0;
    bool replaced = false;
    char quote = 0;
    int square = 0;
    for (size_t at = 0; at < child_length; at++) {
        char character = child[at];
        if (quote != 0) {
            if (character == '\\' && at + 1 < child_length) {
                if (used + 2 >= STYLE_SELECTOR_CAPACITY) return false;
                output[used++] = character;
                output[used++] = child[++at];
                continue;
            }
            if (character == quote) quote = 0;
        } else if (character == '\'' || character == '"') {
            quote = character;
        } else if (character == '[') {
            square++;
        } else if (character == ']' && square > 0) {
            square--;
        } else if (character == '&' && square == 0) {
            if (used + parent_length >= STYLE_SELECTOR_CAPACITY) return false;
            memcpy(output + used, parent, parent_length);
            used += parent_length;
            replaced = true;
            continue;
        }
        if (used + 1 >= STYLE_SELECTOR_CAPACITY) return false;
        output[used++] = character;
    }
    if (!replaced) {
        if (parent_length + 1 + child_length
            >= STYLE_SELECTOR_CAPACITY) return false;
        memmove(output + parent_length + 1, output, used);
        memcpy(output, parent, parent_length);
        output[parent_length] = ' ';
        used += parent_length + 1;
    }
    output[used] = '\0';
    return quote == 0 && square == 0;
}

/* Keeps the subject of a selector out of what the scope's limit holds. */
static bool scope_limit_apply(const StyleCssParseContext *context,
                              char output[STYLE_SELECTOR_CAPACITY])
{
    if (context->scope_limit == NULL) return true;
    /* The limit is a condition on the subject, after its type selector. */
    size_t total = strlen(output), at = 0;
    char combinator = 0;
    at = style_selector_last_combinator(output, total, &at, &combinator)
        ? at + 1u : 0;
    while (at < total && isspace((unsigned char) output[at])) at++;
    while (at < total && output[at] != ':' && output[at] != '.'
           && output[at] != '#' && output[at] != '[')
        at += output[at] == '\\' ? 2u : 1u;
    if (at > total) return false;
    char tail[STYLE_SELECTOR_CAPACITY];
    memcpy(tail, output + at, total - at + 1u);
    int written = snprintf(output + at, STYLE_SELECTOR_CAPACITY - at,
        ":where(" STYLE_SCOPE_LIMIT_MARK "%s,%s,%s *,%s *)%s",
        context->scope_start, context->scope_limit, context->scope_start,
        context->scope_limit, tail);
    return written > 0 && (size_t) written < STYLE_SELECTOR_CAPACITY - at;
}

/* Writes one selector of an @scope block as a plain one: `&` and `:scope`
   are the scope's start, and a selector with neither is a descendant of it
   (CSS Cascade 6, 2.5). Only `:scope` weighs anything. False if the result
   does not fit. */
static bool scope_selector_expand(const StyleCssParseContext *context,
                                  const char *item, size_t length,
                                  char output[STYLE_SELECTOR_CAPACITY])
{
    static const char scope_class[] = "&:not(.-tilefinch-scope)";
    char child[STYLE_SELECTOR_CAPACITY];
    size_t used = 0;
    trim(&item, &length);
    for (size_t at = 0; at < length;) {
        const char *piece = item + at;
        size_t piece_length = 1, consumed = 1;
        if (item[at] == ':' && length - at >= 6u
            && strncasecmp(item + at, ":scope", 6) == 0
            && (at + 6u == length
                || !(isalnum((unsigned char) item[at + 6u])
                     || item[at + 6u] == '-' || item[at + 6u] == '_'))) {
            piece = scope_class;
            piece_length = sizeof(scope_class) - 1u;
            consumed = 6u;
        } else if (item[at] == '\\' && at + 1u < length) {
            piece_length = consumed = 2u;
        }
        if (used + piece_length >= sizeof(child)) return false;
        memcpy(child + used, piece, piece_length);
        used += piece_length;
        at += consumed;
    }
    if (!nested_selector_expand_one(
            context->scope_start, strlen(context->scope_start), child, used,
            output)) return false;
    return scope_limit_apply(context, output);
}

/* The list as `:where(...)`, each item written for the enclosing scope. */
static bool scope_boundary(const StyleCssParseContext *context,
                           const char *list, size_t length,
                           char output[STYLE_SELECTOR_CAPACITY])
{
    size_t used = (size_t) snprintf(output, STYLE_SELECTOR_CAPACITY, ":where(");
    for (size_t at = 0; at < length;) {
        size_t end = css_selector_item_end(list, length, at);
        char one[STYLE_SELECTOR_CAPACITY];
        const char *item = list + at;
        size_t item_length = end - at;
        trim(&item, &item_length);
        if (context->scope_start != NULL) {
            if (!scope_selector_expand(context, item, item_length, one))
                return false;
            item = one;
            item_length = strlen(one);
        }
        if (item_length == 0
            || used + item_length + 3u > STYLE_SELECTOR_CAPACITY) return false;
        if (at != 0) output[used++] = ',';
        memcpy(output + used, item, item_length);
        used += item_length;
        at = end + (end < length);
    }
    memcpy(output + used, ")", 2);
    return length != 0;
}

/* `(start) to (limit)`. A scope without a start is rooted at the style
   element's parent, which no selector names: its rules are left out, as is
   anything too long for a selector. */
static bool scope_prelude(StyleCssParseContext *context, const char *text,
                          size_t length, char start[STYLE_SELECTOR_CAPACITY],
                          char limit[STYLE_SELECTOR_CAPACITY], bool *limited)
{
    trim(&text, &length);
    *limited = false;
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
    if (length == 0 || text[0] != '(' || close + 1u != length) return false;
    StyleCssParseContext inner = {.scope_start = start};
    *limited = true;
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
    for (size_t at = 0; at < selector_length;) {
        size_t item_end = css_selector_item_end(selectors, selector_length, at);
        char one[STYLE_SELECTOR_CAPACITY];
        if (scope_selector_expand(context, selectors + at, item_end - at, one)
            && !parse_nested_style_block(context, css, begin, end, one,
                                         strlen(one), depth)) return false;
        at = item_end + (item_end < selector_length);
    }
    return true;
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
    char start[STYLE_SELECTOR_CAPACITY], limit[STYLE_SELECTOR_CAPACITY];
    bool limited = false;
    if (!scope_prelude(context, prelude, prelude_length, start, limit,
                       &limited)) return true;
    const char *outer_start = context->scope_start;
    const char *outer_limit = context->scope_limit;
    context->scope_start = start;
    context->scope_limit = limited ? limit : NULL;
    /* The rules replayed from a parsed IR would lose their proximity. */
    style_parsed_ir_builder_disqualify(context);
    /* A resumed parse would come back without the scope. */
    context->unsplittable_depth++;
    bool parsed = parse_css_range_nested(context, css, begin, end, depth,
                                         false);
    context->unsplittable_depth--;
    context->scope_start = outer_start;
    context->scope_limit = outer_limit;
    return parsed;
}

static bool css_header_is_keyframes(const char *header, size_t length)
{
    const char *name = NULL;
    size_t name_length = 0;
    return css_header_rule(header, length, "@keyframes", &name, &name_length)
        || css_header_rule(header, length, "@-webkit-keyframes",
                           &name, &name_length);
}

/* A @keyframes block feeds only the motion scheduler's source (the
   bootstrap runs keyframe animations) and the parsed IR, which replays it
   into that source. */
static bool parse_keyframes_block(StyleCssParseContext *context,
                                  const char *header, size_t header_length,
                                  const char *body, size_t body_length)
{
    Stylesheet *sheet = context->sheet;
    if (context->parsed_ir != NULL)
        context->parsed_ir->has_motion_keyframes = true;
    sheet->has_motion_keyframes = true;
    if (!sheet->parsing_adopted_sheet)
        sheet->motion_keyframes_outside_adopted = true;
    stylesheet_note_motion_source(sheet, header, header_length,
                                  body, body_length, true);
    return style_parsed_ir_builder_append(context, STYLE_PARSED_IR_KEYFRAMES,
        header, header_length, body, body_length);
}

/* Share the statement scan, preserving the prelude's separate outside-
   string escape rule for arbitrary-value selectors. */
static TILEFINCH_OUT_OF_LINE size_t css_block_delimiter(
    const char *css, size_t at, size_t end, bool prelude)
{
    int round = 0, square = 0;
    char quote = 0;
    for (; at < end; at++) {
        char c = css[at];
        if (quote != 0) {
            if (c == '\\' && at + 1 < end) at++;
            else if (c == quote) quote = 0;
        } else if (prelude && c == '\\' && at + 1 < end) {
            at++;
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '/' && at + 1 < end && css[at + 1] == '*') {
            at += 2;
            while (at + 1 < end && !(css[at] == '*' && css[at + 1] == '/'))
                at++;
            if (at + 1 < end) at++;
        } else if (c == '(') round++;
        else if (c == ')' && round > 0) round--;
        else if (c == '[') square++;
        else if (c == ']' && square > 0) square--;
        else if (round == 0 && square == 0 && (c == ';' || c == '{')) break;
    }
    return at;
}

static bool parse_nested_style_block(StyleCssParseContext *context,
                                     const char *css,
                                     size_t begin, size_t end,
                                     const char *selectors,
                                     size_t selector_length,
                                     unsigned depth)
{
    Stylesheet *sheet = context == NULL ? NULL : context->sheet;
    if (depth > 8) return true;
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
        if (css[delimiter] == ';') {
            item_start = delimiter + 1;
            continue;
        }

        if (item_start > declaration_start
            && !selector_list_to_rules(
                   context, selectors, selector_length,
                   css + declaration_start, item_start - declaration_start)) {
            return false;
        }
        size_t close = find_matching_brace(css, delimiter, end);
        if (close == end) return false;
        const char *header = css + item_start;
        size_t header_length = delimiter - item_start;
        trim(&header, &header_length);
        const char *condition = NULL;
        size_t condition_length = 0;
        if (css_header_is_keyframes(header, header_length)) {
            if (!parse_keyframes_block(context, header, header_length,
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
            char expanded[STYLE_SELECTOR_CAPACITY * 8];
            size_t expanded_length = 0;
            size_t combinations = 0;
            bool combination_limit = false;
            for (size_t parent_at = 0; parent_at < selector_length;) {
                size_t parent_end = css_selector_item_end(
                    selectors, selector_length, parent_at);
                for (size_t child_at = 0; child_at < header_length;) {
                    size_t child_end = css_selector_item_end(
                        header, header_length, child_at);
                    char one[STYLE_SELECTOR_CAPACITY];
                    if (++combinations > 32) {
                        STYLE_DIAGNOSTIC_COUNT(sheet, diagnostic_selector_drops);
                        combination_limit = true;
                        break;
                    }
                    if (!nested_selector_expand_one(
                               selectors + parent_at, parent_end - parent_at,
                               header + child_at, child_end - child_at, one)) {
                        return false;
                    }
                    if (!scope_limit_apply(context, one)) {
                        child_at = child_end + (child_end < header_length);
                        continue;
                    }
                    size_t one_length = strlen(one);
                    if (expanded_length + one_length
                            + (expanded_length != 0) + 1
                        > sizeof(expanded)) {
                        /* Flush a bounded selector batch instead of making
                           a long but otherwise valid cartesian expansion
                           invalidate the complete stylesheet. */
                        expanded[expanded_length] = '\0';
                        if (expanded_length == 0
                            || !parse_nested_style_block(
                                context, css, delimiter + 1, close, expanded,
                                expanded_length, depth + 1)) return false;
                        expanded_length = 0;
                    }
                    if (expanded_length != 0) {
                        expanded[expanded_length++] = ',';
                    }
                    memcpy(expanded + expanded_length, one, one_length);
                    expanded_length += one_length;
                    child_at = child_end + (child_end < header_length);
                }
                if (combination_limit) break;
                parent_at = parent_end + (parent_end < selector_length);
            }
            expanded[expanded_length] = '\0';
            if (expanded_length != 0 && !parse_nested_style_block(
                    context, css, delimiter + 1, close, expanded,
                    expanded_length, depth + 1)) return false;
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
    if (sheet == NULL || depth > 16) return true;
    bool parse_style_rules = depth <= 8;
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
            && context->slice_items != 0 && parse_style_rules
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
        size_t prelude = at;
        size_t brace = css_block_delimiter(css, at, length, true);
        /* An unterminated comment ending the input steps past length. */
        if (brace >= length) break;
        if (css[brace] == ';') {
            const char *statement = css + prelude;
            size_t statement_length = brace - prelude;
            trim(&statement, &statement_length);
            const char *layer_list = NULL;
            size_t layer_list_length = 0;
            if (parse_style_rules
                && css_header_rule(statement, statement_length, "@layer",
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
        const char *condition = NULL;
        size_t condition_length = 0;
        if (header_length != 0 && header[0] != '@') {
            if (parse_style_rules
                && !(context->scope_start != NULL
                     ? parse_scoped_style_block : parse_nested_style_block)(
                        context, css, brace + 1, close, header,
                        header_length, depth + 1)) return false;
        } else if (parse_style_rules
                   && css_header_rule(header, header_length, "@scope",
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
        } else if (parse_style_rules
                   && css_header_rule(header, header_length, "@property",
                                      &condition, &condition_length)) {
            /* Registrations are not replayed from a parsed IR. */
            style_parsed_ir_builder_disqualify(context);
            if (!stylesheet_register_property(
                    sheet, condition, condition_length, css + brace + 1,
                    close - brace - 1)) return false;
        } else if (parse_style_rules
                   && css_header_rule(header, header_length, "@position-try",
                                      &condition, &condition_length)) {
            style_parsed_ir_builder_disqualify(context);
            if (!stylesheet_register_position_try(
                    sheet, condition, condition_length, css + brace + 1,
                    close - brace - 1)) return false;
        } else if (parse_style_rules
                   && css_header_is_keyframes(header, header_length)) {
            if (!parse_keyframes_block(context, header, header_length,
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
            if (parse_style_rules && !supported) {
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
            if (!parse_style_rules) {
                style_parsed_ir_builder_disqualify(context);
                at = close < length ? close + 1 : length;
                continue;
            }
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
            if (!parse_style_rules) {
                if (!parse_css_range_nested(
                        context, css, brace + 1, close, depth + 1,
                        font_faces_allowed)) return false;
                at = close < length ? close + 1 : length;
                continue;
            }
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
            stylesheet_note_motion_source(sheet, selectors,
                operation.selector_length, declarations,
                operation.declaration_length, true);
            continue;
        }
        parsed = selector_list_to_rules(
            parse, selectors, operation.selector_length,
            declarations, operation.declaration_length);
    }
    sheet->current_container_query = outer_query;
    return parsed;
}
