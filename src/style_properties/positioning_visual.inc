static const char *generated_content_string_end(const char *at)
{
    char quote = *at++;
    while (*at != '\0') {
        if (*at == '\\' && at[1] != '\0') {
            at += 2;
        } else if (*at++ == quote) {
            break;
        }
    }
    return at;
}

static bool compile_literal_generated_content(
    const char *resolved, char *output, size_t capacity, size_t *length)
{
    size_t written = 0;
    const char *at = resolved;
    while (*at != '\0') {
        while (isspace((unsigned char) *at)) at++;
        if (*at == '\0') break;
        if (*at == '\'' || *at == '"') {
            char decoded[STYLE_GENERATED_TEXT_CAPACITY];
            size_t decoded_length = style_decode_generated_text(
                at, decoded, sizeof(decoded));
            if (decoded_length > capacity - written - 1) return false;
            memcpy(output + written, decoded, decoded_length);
            written += decoded_length;
            at = generated_content_string_end(at);
            continue;
        }
        static const char no_open[] = "no-open-quote";
        static const char no_close[] = "no-close-quote";
        size_t token_length = 0;
        while (at[token_length] != '\0'
               && !isspace((unsigned char) at[token_length])) {
            token_length++;
        }
        if ((token_length == sizeof(no_open) - 1
             && memcmp(at, no_open, token_length) == 0)
            || (token_length == sizeof(no_close) - 1
                && memcmp(at, no_close, token_length) == 0)) {
            at += token_length;
            continue;
        }
        /* attr(), counter(s)(), quotes, URLs, and newer content tokens are
           evaluated against the originating node at layout time. */
        return false;
    }
    output[written] = '\0';
    *length = written;
    return true;
}

/* Cuts `content` before the alternative text (`"*" / "new"`), which is read
   out and never drawn. */
static void style_content_drop_alternative(char *value)
{
    unsigned depth = 0;
    for (char *at = value; *at != '\0';) {
        if (depth == 0 && (*at == '\'' || *at == '"')) {
            at = (char *) generated_content_string_end(at);
            continue;
        }
        if (*at == '(') depth++;
        else if (*at == ')' && depth != 0) depth--;
        else if (*at == '/' && depth == 0) {
            while (at != value && isspace((unsigned char) at[-1])) at--;
            if (at != value) *at = '\0';
            return;
        }
        at++;
    }
}

static bool style_property_content(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            style_content_drop_alternative(resolved);
            static const char *const no_content[] = {
                "none", "normal", "unset", "initial", "revert", "revert-layer"
            };
            style->generated_content = true;
            for (size_t i = 0;
                 i < sizeof(no_content) / sizeof(no_content[0]); i++)
                if (strcmp(resolved, no_content[i]) == 0)
                    style->generated_content = false;
            style->generated_attr = NULL;
            style->generated_attr_length = 0;
            style->generated_expression = false;
            style->generated_image = false;
            const char *image = NULL;
            if (style->generated_content
                && style_parse_image_url(sheet, resolved, strlen(resolved), &image)
                && image != NULL) {
                style->generated_image = true;
                style->generated_text = image;
                style->generated_text_length = 0;
                *mask |= S_CONTENT;
                return true;
            }
            char decoded[STYLE_GENERATED_TEXT_CAPACITY];
            const char *attribute = resolved;
            size_t attribute_length = strlen(resolved);
            trim(&attribute, &attribute_length);
            if (style->generated_content && attribute_length > 6
                && memcmp(attribute, "attr(", 5) == 0
                && attribute[attribute_length - 1] == ')') {
                attribute += 5;
                attribute_length -= 6;
                trim(&attribute, &attribute_length);
                bool valid = attribute_length != 0
                             && attribute_length < 32;
                for (size_t i = 0; valid && i < attribute_length; i++) {
                    unsigned char character =
                        (unsigned char) attribute[i];
                    valid = isalnum(character) || character == '-'
                            || character == '_' || character == ':';
                }
                style->generated_attr = valid ? style_store_generated_text(
                    sheet, attribute, attribute_length) : NULL;
                style->generated_attr_length =
                    style->generated_attr == NULL
                    ? 0 : (uint8_t) attribute_length;
            }
            size_t decoded_length = 0;
            bool literal = style->generated_content
                && style->generated_attr == NULL
                && compile_literal_generated_content(
                    resolved, decoded, sizeof(decoded), &decoded_length);
            style->generated_text_length = literal
                ? (uint8_t) decoded_length : 0;
            bool scalar = literal && decoded_length == 3
                && (unsigned char) decoded[0] >= 0xe0u
                && (unsigned char) decoded[0] <= 0xefu
                && ((unsigned char) decoded[1] & 0xc0u) == 0x80u
                && ((unsigned char) decoded[2] & 0xc0u) == 0x80u;
            style->generated_text = style->generated_text_length == 0 || scalar
                ? NULL : style_store_generated_text(
                      sheet, decoded, style->generated_text_length);
            /* Symbol dictionaries often contain thousands of unused BMP
               scalars. Keep their three UTF-8 bytes in the unused attr slot;
               the winning cascade materializes only symbols actually read.
               No ComputedStyle growth or larger literal quota is needed. */
            if (scalar) {
                style->generated_text = NULL;
                memset(&style->generated_attr, 0, sizeof(style->generated_attr));
                memcpy(style->generated_scalar, decoded, 3);
                style->generated_attr_length = STYLE_GENERATED_SCALAR_LENGTH;
            }
            if (!literal && style->generated_content && style->generated_attr == NULL) {
                size_t expression_length = strlen(resolved);
                if (expression_length < STYLE_GENERATED_TEXT_CAPACITY) {
                    style->generated_text = style_store_generated_text(
                        sheet, resolved, expression_length);
                    style->generated_text_length =
                        style->generated_text == NULL
                        ? 0 : (uint8_t) expression_length;
                    style->generated_expression =
                        style->generated_text != NULL;
                }
            }
            if (style->generated_attr_length != STYLE_GENERATED_SCALAR_LENGTH
                && style->generated_text == NULL) {
                style->generated_text_length = 0;
                style->generated_expression = false;
            }
            *mask |= S_CONTENT;
        }
    
    return true;
}

static bool style_property_clip_path(const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    char *text = resolved;
    while (isspace((unsigned char) *text)) text++;
    uint16_t state = 0;
    if (strcmp(text, "none") == 0 || strcmp(text, "initial") == 0
        || strcmp(text, "unset") == 0 || strcmp(text, "revert") == 0
        || strcmp(text, "revert-layer") == 0) {
        state = STYLE_CLIP_PATH_NONE;
    } else {
        /* path() and geometry boxes are not approximated: an incorrect
           security/visibility clip is worse than dropping it. */
        ClipShape shape;
        if (!clip_shape_parse(text, &shape)) return true;
        unsigned inset = 0;
        bool percent = false;
        if (clip_shape_always_empty(&shape)) {
            state = STYLE_CLIP_PATH_INSET | STYLE_CLIP_PATH_INSET_PERCENT
                | (UINT16_C(50) << STYLE_CLIP_PATH_INSET_SHIFT);
        } else if (shape.kind == CLIP_SHAPE_CIRCLE
                   && strncasecmp(text, "circle()", 8) == 0) {
            state = STYLE_CLIP_PATH_CIRCLE
                | (UINT16_C(63) << STYLE_CLIP_PATH_RADIUS_SHIFT);
        } else if (clip_shape_uniform_inset(&shape, 127u, &inset, &percent)) {
            unsigned radius = 0;
            const char *round = strstr(text, "round");
            if (round != NULL) {
                round += 5;
                while (isspace((unsigned char) *round)) round++;
                char *radius_unit = NULL;
                double parsed = strtod(round, &radius_unit);
                if (radius_unit != round && isfinite(parsed) && parsed > 0.0) {
                    radius = parsed >= 63.0 ? 63u : (unsigned) (parsed + 0.5);
                    if (radius > 63u) radius = 63u;
                }
            }
            state = (uint16_t) (
                STYLE_CLIP_PATH_INSET
                | (inset << STYLE_CLIP_PATH_INSET_SHIFT)
                | (percent ? STYLE_CLIP_PATH_INSET_PERCENT : 0u)
                | (radius << STYLE_CLIP_PATH_RADIUS_SHIFT));
        } else {
            state = STYLE_CLIP_PATH_SHAPE;
        }
    }
    parse->style->clip_path_state = state;
    *parse->mask_high |= S2_CLIP_PATH;
    return true;
}

/* Insets accept the same bounded <length-percentage> programs as sizing and
   spacing. Keeping the compact integer-percentage representation means this
   adds no bytes to ComputedStyle, while mixed calc() expressions retain a
   program reference until the containing block is known. */
static bool style_parse_inset_component(
    Stylesheet *sheet, const char *text, size_t length,
    int *value, bool *automatic, bool *percent)
{
    if (value == NULL || automatic == NULL || percent == NULL) return false;
    *automatic = style_length_is_auto(sheet, text, length);
    *percent = false;
    *value = 0;
    if (*automatic) return true;
    StyleLength parsed = 0;
    if (!parse_dimension_length_flags(
            sheet, text, length,
            STYLE_MATH_ALLOW_ANCHOR | STYLE_MATH_ALLOW_ANCHOR_SIZE,
            &parsed, percent)) {
        return false;
    }
    *value = parsed;
    return true;
}

static bool style_parse_inset_components(
    Stylesheet *sheet, const char *text, size_t length, size_t capacity,
    int values[4], bool automatic[4], bool percentages[4], size_t *count)
{
    if (text == NULL || values == NULL || automatic == NULL
        || percentages == NULL || count == NULL || capacity == 0
        || capacity > 4) return false;
    *count = 0;
    /* A component holding a quote or an unbalanced parenthesis is one
       token here, and the length parser rejects it. */
    size_t cursor = 0, at = 0, end = 0;
    while (style_next_top_level_token(text, length, &cursor, &at, &end)) {
        if (*count == capacity
            || !style_parse_inset_component(
                   sheet, text + at, end - at, &values[*count],
                   &automatic[*count], &percentages[*count])) {
            return false;
        }
        (*count)++;
    }
    return *count != 0;
}

static bool style_property_inset(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            int values[4] = {0};
        bool automatic[4] = {false};
        bool percentages[4] = {false};
        size_t count = 0;
        if (style_parse_inset_components(
                sheet, value, value_length, 4, values, automatic,
                percentages, &count)) {
            size_t right = count > 1 ? 1 : 0;
            size_t bottom = count > 2 ? 2 : 0;
            size_t left = count > 3 ? 3 : right;
            style->has_top = !automatic[0];
            style->has_right = !automatic[right];
            style->has_bottom = !automatic[bottom];
            style->has_left = !automatic[left];
            style->top = values[0]; style->right = values[right];
            style->bottom = values[bottom]; style->left = values[left];
            style->inset_percent_mask =
                (percentages[0] ? STYLE_INSET_TOP_PERCENT : 0)
                | (percentages[right]
                   ? STYLE_INSET_RIGHT_PERCENT : 0)
                | (percentages[bottom]
                   ? STYLE_INSET_BOTTOM_PERCENT : 0)
                | (percentages[left]
                   ? STYLE_INSET_LEFT_PERCENT : 0);
            *mask |= S_TOP | S_RIGHT | S_BOTTOM | S_LEFT;
        }
    
    return true;
}

_Static_assert(S_RIGHT == (S_TOP << 1) && S_BOTTOM == (S_TOP << 2)
               && S_LEFT == (S_TOP << 3)
               && STYLE_INSET_RIGHT_PERCENT == (STYLE_INSET_TOP_PERCENT << 1)
               && STYLE_INSET_BOTTOM_PERCENT == (STYLE_INSET_TOP_PERCENT << 2)
               && STYLE_INSET_LEFT_PERCENT == (STYLE_INSET_TOP_PERCENT << 3),
               "inset masks must follow the physical edge order");

static TILEFINCH_OUT_OF_LINE void style_set_inset_side(
    const StylePropertyParse *parse, unsigned edge, int pixels,
    bool automatic, bool percent)
{
    ComputedStyle *style = parse->style;
    switch (edge) {
    case STYLE_PHYSICAL_TOP:
        style->top = pixels;
        style->has_top = !automatic;
        break;
    case STYLE_PHYSICAL_RIGHT:
        style->right = pixels;
        style->has_right = !automatic;
        break;
    case STYLE_PHYSICAL_BOTTOM:
        style->bottom = pixels;
        style->has_bottom = !automatic;
        break;
    default:
        style->left = pixels;
        style->has_left = !automatic;
        break;
    }
    uint8_t percent_bit = (uint8_t) (STYLE_INSET_TOP_PERCENT << edge);
    style->inset_percent_mask &= (uint8_t) ~percent_bit;
    if (percent) style->inset_percent_mask |= percent_bit;
    *parse->mask |= S_TOP << edge;
}

static STYLE_EDGE_BODY bool style_property_inset_pair(
    const StylePropertyParse *parse, bool inline_axis)
{
    int values[4] = {0};
    bool automatic[4] = {false}, percentages[4] = {false};
    size_t count = 0;
    if (style_parse_inset_components(parse->sheet, parse->value,
            parse->value_length, 2, values, automatic, percentages, &count)) {
        unsigned start, end;
        style_logical_edge_indices(parse->sheet, parse->style, inline_axis,
                                   &start, &end);
        size_t last = count - 1;
        style_set_inset_side(parse, start, values[0], automatic[0], percentages[0]);
        style_set_inset_side(parse, end, values[last], automatic[last],
                             percentages[last]);
    }
    return true;
}

static STYLE_EDGE_BODY bool style_property_inset_side(
    const StylePropertyParse *parse, unsigned edge)
{
    bool automatic, percent;
    int pixels;
    if (style_parse_inset_component(parse->sheet, parse->value,
            parse->value_length, &pixels, &automatic, &percent)) {
        style_set_inset_side(parse, style_box_physical_edge(parse, edge),
                             pixels, automatic, percent);
    }
    return true;
}

STYLE_EDGE_HANDLER(top, inset_side, STYLE_PHYSICAL_TOP)
STYLE_EDGE_HANDLER(right, inset_side, STYLE_PHYSICAL_RIGHT)
STYLE_EDGE_HANDLER(bottom, inset_side, STYLE_PHYSICAL_BOTTOM)
STYLE_EDGE_HANDLER(left, inset_side, STYLE_PHYSICAL_LEFT)
STYLE_EDGE_HANDLER(inset_inline_start, inset_side, STYLE_LOGICAL_INLINE_START)
STYLE_EDGE_HANDLER(inset_inline_end, inset_side, STYLE_LOGICAL_INLINE_END)
STYLE_EDGE_HANDLER(inset_block_start, inset_side, STYLE_LOGICAL_BLOCK_START)
STYLE_EDGE_HANDLER(inset_block_end, inset_side, STYLE_LOGICAL_BLOCK_END)
STYLE_EDGE_HANDLER(inset_inline, inset_pair, true)
STYLE_EDGE_HANDLER(inset_block, inset_pair, false)

static bool style_property_clip(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
            bool empty = false;
        if (parse_empty_clip_rect(sheet, value, value_length,
                                  &empty)) {
            style->clip_rect_empty = empty;
            *mask_high |= S2_CLIP_RECT;
        }
    
    return true;
}

static bool style_property_visibility(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset")) {
        *parse->inherit_mask |= S_VISIBILITY;
        *parse->mask |= S_VISIBILITY;
        return true;
    }
    if (span_case_equal(parse->value, parse->value_length, "initial")
        || span_case_equal(parse->value, parse->value_length, "revert")
        || span_case_equal(parse->value, parse->value_length,
                           "revert-layer")) {
        parse->style->visibility_hidden = false;
        *parse->mask |= S_VISIBILITY;
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            if (strcmp(resolved, "visible") != 0
                && strcmp(resolved, "hidden") != 0
                && strcmp(resolved, "collapse") != 0) return true;
            style->visibility_hidden = strcmp(resolved, "hidden") == 0
                                       || strcmp(resolved, "collapse") == 0;
            *mask |= S_VISIBILITY;
        }
    
    return true;
}

static bool style_property_position(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            style->fixed_position = strcmp(resolved, "fixed") == 0;
            style->out_of_flow = strcmp(resolved, "absolute") == 0;
            style->relative_position = strcmp(resolved, "relative") == 0;
            style->sticky_position = strcmp(resolved, "sticky") == 0
                                     || strcmp(resolved,
                                               "-webkit-sticky") == 0;
            *mask |= S_POSITION;
        }
    
    return true;
}

static bool style_property_float(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
            char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            style->float_mode = strcmp(resolved, "left") == 0
                || strcmp(resolved, "inline-start") == 0
                ? FLOAT_LEFT
                : (strcmp(resolved, "right") == 0
                   || strcmp(resolved, "inline-end") == 0
                   ? FLOAT_RIGHT : FLOAT_NONE);
            *mask_high |= S2_FLOAT;
        }
    
    return true;
}

static bool style_property_clear(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
            char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            if (strcmp(resolved, "left") == 0
                || strcmp(resolved, "inline-start") == 0) {
                style->clear_mode = CLEAR_LEFT;
            } else if (strcmp(resolved, "right") == 0
                       || strcmp(resolved, "inline-end") == 0) {
                style->clear_mode = CLEAR_RIGHT;
            } else if (strcmp(resolved, "both") == 0) {
                style->clear_mode = CLEAR_BOTH;
            } else {
                style->clear_mode = CLEAR_NONE;
            }
            *mask_high |= S2_CLEAR;
        }
    
    return true;
}

static bool style_radius_tokens(const Stylesheet *sheet,
                                const char *text, size_t length,
                                int radii[4], size_t *count)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (count == NULL
        || !style_resolve_value(
            sheet, text, length, resolved, sizeof(resolved), 0)
        || strchr(resolved, '/') != NULL) return false;
    *count = 0;
    size_t resolved_length = strlen(resolved);
    /* Radii split at the top level, so `calc(4px + 2px)` is one radius. */
    size_t cursor = 0, at = 0, end = 0;
    while (*count < 4 && style_next_top_level_token(
               resolved, resolved_length, &cursor, &at, &end)) {
        bool percent = false;
        int radius = style_parse_length(
            sheet, resolved + at, end - at, -1, &percent);
        if (radius < 0) return false;
        /* The compact radius code has no per-box percentage payload. The
           overwhelmingly common circular/pill spelling is losslessly
           represented by an intentionally oversized uniform radius; used
           value resolution already caps that to half the smaller side. */
        if (percent) {
            if (radius < 50) return false;
            radius = 32767;
        }
        radii[(*count)++] = radius;
    }
    if (*count == 0) return false;
    if (*count == 1) {
        radii[1] = radii[2] = radii[3] = radii[0];
    } else if (*count == 2) {
        radii[2] = radii[0];
        radii[3] = radii[1];
    } else if (*count == 3) {
        radii[3] = radii[1];
    }
    return !style_next_top_level_token(
        resolved, resolved_length, &cursor, &at, &end);
}

static bool style_property_border_radius(const StylePropertyParse *parse)
{
    /* Not inherited by default, but `inherit` is common on a pseudo-element
       that fills its box (chatgpt.com's round send button). */
    if (span_case_equal(parse->value, parse->value_length, "inherit")) {
        *parse->inherit_mask |= S_BORDER_RADIUS;
        *parse->mask |= S_BORDER_RADIUS;
        return true;
    }
    if (span_case_equal(parse->value, parse->value_length, "initial")
        || span_case_equal(parse->value, parse->value_length, "unset")) {
        parse->style->border_radius = 0;
        *parse->mask |= S_BORDER_RADIUS;
        return true;
    }
    int radii[4] = {0};
    size_t count = 0;
    if (!style_radius_tokens(parse->sheet, parse->value,
                             parse->value_length, radii, &count)) {
        return true;
    }
    parse->style->border_radius = radii[0] == radii[1]
                                  && radii[0] == radii[2]
                                  && radii[0] == radii[3]
        ? radii[0]
        : style_border_radius_pack(
              radii[0], radii[1], radii[2], radii[3]);
    *parse->mask |= S_BORDER_RADIUS;
    return true;
}

static bool style_property_border_corner_radius(
    const StylePropertyParse *parse)
{
    int radii[4] = {0};
    size_t count = 0;
    if (!style_radius_tokens(parse->sheet, parse->value,
                             parse->value_length, radii, &count)
        || count > 2 || radii[0] != radii[1]) {
        /* Elliptical corners need two radii in every raster predicate. Do not
           collapse them to a circle and silently alter authored geometry. */
        return true;
    }
    size_t corner = parse->name[7] == 't'
        ? (parse->name[11] == 'l' ? 0u : 1u)
        : (parse->name[14] == 'r' ? 2u : 3u);
    uint8_t present = (*parse->mask & S_BORDER_RADIUS) != 0
        ? style_border_radius_present(parse->style->border_radius) : 0;
    parse->style->border_radius = style_border_radius_set_corner_present(
        parse->style->border_radius, present, corner, radii[0]);
    *parse->mask |= S_BORDER_RADIUS;
    return true;
}

/* An unparseable box-shadow leaves both style and mask untouched, so the P1
   invalid-value fallback keeps whatever shadow was cascaded before it. */
static bool style_property_box_shadow(const StylePropertyParse *parse)
{
    StyleBoxShadow shadows[STYLE_BOX_SHADOW_LIMIT] = {0};
    uint8_t count = 0;
    if (!style_parse_box_shadow(parse->sheet, parse->value,
                                parse->value_length, shadows, &count)) {
        return true;
    }
    StylePaintStack stack = style_paint_stack_copy(
        parse->sheet, parse->style);
    memset(stack.box_shadows, 0, sizeof(stack.box_shadows));
    memcpy(stack.box_shadows, shadows, sizeof(shadows));
    stack.box_shadow_count = count;
    stack.components |= STYLE_PAINT_COMPONENT_BOX_SHADOW;
    bool retained = false;
    if (!style_apply_paint_stack(
            parse->sheet, parse->style, &stack, &retained)) return false;
    if (!retained) return true;
    *parse->mask_high |= S2_BOX_SHADOW;
    return true;
}

static bool style_property_text_shadow(const StylePropertyParse *parse)
{
    const char *value = parse->value;
    size_t length = parse->value_length;
    while (length != 0 && isspace((unsigned char) *value)) {
        value++;
        length--;
    }
    while (length != 0
           && isspace((unsigned char) value[length - 1])) {
        length--;
    }
    /* text-shadow is inherited. Leaving inherit/unset absent from this
       declaration preserves the inherited paint component already seeded
       by default_style(). */
    if (span_case_equal(value, length, "inherit")
        || span_case_equal(value, length, "unset")) {
        return true;
    }

    StyleBoxShadow shadows[STYLE_BOX_SHADOW_LIMIT] = {0};
    uint8_t count = 0;
    bool reset = span_case_equal(value, length, "initial");
    if (!reset
        && !style_parse_text_shadow(
               parse->sheet, value, length, shadows, &count)) {
        return true;
    }
    StylePaintStack stack = {0};
    const StylePaintStack *current = stylesheet_paint_stack(
        parse->sheet, computed_style_paint_stack_id(parse->style));
    if (current != NULL) stack = *current;
    memset(stack.text_shadows, 0, sizeof(stack.text_shadows));
    memcpy(stack.text_shadows, shadows, sizeof(shadows));
    stack.text_shadow_count = count;
    stack.components |= STYLE_PAINT_COMPONENT_TEXT_SHADOW;
    uint16_t id = 0;
    StylePaintInternResult result =
        style_intern_paint_stack(parse->sheet, &stack, &id);
    if (result == STYLE_PAINT_INTERN_LIMIT) return true;
    if (result != STYLE_PAINT_INTERN_RETAINED) return false;
    computed_style_set_paint_stack_id(parse->style, id);
    /* Optional paint components share one presence lane; apply_paint_values
       merges only the component bits present in this declaration. */
    *parse->mask_high |= S2_BACKGROUND_BOX;
    return true;
}

/* -webkit-text-stroke and its two longhands. All inherit. */
static bool style_property_text_stroke(const StylePropertyParse *parse)
{
    char value[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             value, sizeof(value), 0)) return true;
    size_t length = strlen(value);
    if (span_case_equal(value, length, "inherit")
        || span_case_equal(value, length, "unset")) return true;
    bool shorthand = parse->name_length == strlen("-webkit-text-stroke");
    bool takes_width = shorthand || span_case_equal(
        parse->name, parse->name_length, "-webkit-text-stroke-width");
    bool takes_color = shorthand || !takes_width;
    uint16_t width = 0;
    uint8_t color = STYLE_TEXT_STROKE_COLOR_UNSET;
    uint32_t argb = 0;
    size_t cursor = 0, at = 0, end = 0;
    bool initial = span_case_equal(value, length, "initial");
    while (!initial
           && style_next_top_level_token(value, length, &cursor, &at, &end)) {
        const char *token = value + at;
        size_t token_length = end - at;
        uint32_t rgb = 0;
        uint8_t alpha = 255;
        int16_t fixed = 0;
        int keyword = 0;
        if (takes_width && width == 0
            && style_line_width_keyword(token, token_length, &keyword)) {
            width = (uint16_t) (keyword * 64 + 1);
        } else if (takes_width && width == 0
                   && style_parse_letter_spacing(parse->sheet, token,
                                                 token_length, &fixed)
                   && fixed >= 0) {
            width = (uint16_t) (fixed + 1);
        } else if (!takes_color || color != STYLE_TEXT_STROKE_COLOR_UNSET) {
            return true;
        } else if (span_case_equal(token, token_length, "currentcolor")) {
            color = STYLE_TEXT_STROKE_COLOR_CURRENT;
        } else if (style_parse_color_with_alpha(
                       parse->sheet, token, token_length, &rgb, &alpha)) {
            color = STYLE_TEXT_STROKE_COLOR_ARGB;
            argb = ((uint32_t) alpha << 24) | (rgb & UINT32_C(0x00ffffff));
        } else {
            return true;
        }
    }
    StylePaintStack stack = {0};
    const StylePaintStack *current = stylesheet_paint_stack(
        parse->sheet, computed_style_paint_stack_id(parse->style));
    if (current != NULL) stack = *current;
    if (takes_width) stack.text_stroke_width = width == 0 ? 1u : width;
    if (takes_color) {
        stack.text_stroke_color = color == STYLE_TEXT_STROKE_COLOR_UNSET
            ? STYLE_TEXT_STROKE_COLOR_CURRENT : color;
        stack.text_stroke_argb = argb;
    }
    uint16_t id = 0;
    StylePaintInternResult result =
        style_intern_paint_stack(parse->sheet, &stack, &id);
    if (result == STYLE_PAINT_INTERN_LIMIT) return true;
    if (result != STYLE_PAINT_INTERN_RETAINED) return false;
    computed_style_set_paint_stack_id(parse->style, id);
    *parse->mask_high |= S2_BACKGROUND_BOX;
    return true;
}

static bool style_property_background_repeat(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(sheet, value, value_length, resolved,
                             sizeof(resolved), 0)) return true;
    uint8_t cleared = (uint8_t) ~(STYLE_BACKGROUND_NO_REPEAT_X
                                  | STYLE_BACKGROUND_NO_REPEAT_Y);
    style->background_size_flags &= cleared;
    if (strcmp(resolved, "no-repeat") == 0) {
        style->background_size_flags |= STYLE_BACKGROUND_NO_REPEAT_X
                                        | STYLE_BACKGROUND_NO_REPEAT_Y;
    } else if (strcmp(resolved, "repeat-x") == 0) {
        style->background_size_flags |= STYLE_BACKGROUND_NO_REPEAT_Y;
    } else if (strcmp(resolved, "repeat-y") == 0) {
        style->background_size_flags |= STYLE_BACKGROUND_NO_REPEAT_X;
    }
    const StylePaintStack *paint = stylesheet_paint_stack(
        sheet, computed_style_paint_stack_id(style));
    if (paint != NULL && paint->background_count != 0) {
        StylePaintStack stack = *paint;
        for (size_t i = 0; i < stack.background_count
                           && i < STYLE_PAINT_LAYER_LIMIT; i++) {
            stack.backgrounds[i].flags = (uint8_t) (
                (stack.backgrounds[i].flags & cleared)
                | (style->background_size_flags & (uint8_t) ~cleared));
        }
        (void) style_apply_paint_stack(sheet, style, &stack, NULL);
    }
    *parse->mask_high |= S2_BACKGROUND_REPEAT;
    return true;
}
