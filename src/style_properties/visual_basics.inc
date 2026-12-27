static bool style_property_display(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved, sizeof(resolved), 0)) {
            bool recognized = true;
            bool inherit = strcmp(resolved, "inherit") == 0;
            if (strcmp(resolved, "none") == 0) style->display = DISPLAY_NONE;
            else if (strcmp(resolved, "table") == 0) {
                style->display = DISPLAY_TABLE;
            }
            else if (strcmp(resolved, "table-row") == 0) {
                style->display = DISPLAY_TABLE_ROW;
            }
            else if (strcmp(resolved, "table-cell") == 0) {
                style->display = DISPLAY_TABLE_CELL;
            }
            else if (strcmp(resolved, "table-column") == 0
                     || strcmp(resolved, "table-column-group") == 0) {
                style->display = DISPLAY_TABLE_COLUMN;
            }
            else if (strcmp(resolved, "table-row-group") == 0) {
                style->display = DISPLAY_TABLE_ROW_GROUP;
            }
            else if (strcmp(resolved, "table-header-group") == 0) {
                style->display = DISPLAY_TABLE_HEADER_GROUP;
                style->order = -100000;
                *parse->mask_high |= S2_ORDER;
            }
            else if (strcmp(resolved, "table-footer-group") == 0) {
                style->display = DISPLAY_TABLE_FOOTER_GROUP;
                style->order = 100000;
                *parse->mask_high |= S2_ORDER;
            }
            else if (strcmp(resolved, "contents") == 0) {
                style->display = DISPLAY_CONTENTS;
            }
            else if (strcmp(resolved, "inline-block") == 0) {
                style->display = DISPLAY_INLINE_BLOCK;
            }
            else if (strcmp(resolved, "inline-table") == 0) {
                /*
                 * The compact layout model has no separate inline-table
                 * enum. Its outer display behavior is nevertheless atomic,
                 * so retain that standards-visible half instead of silently
                 * falling back to an ordinary inline box.
                 */
                style->display = DISPLAY_INLINE_BLOCK;
            }
            else if (strcmp(resolved, "inline-flex") == 0
                     || strcmp(resolved, "-webkit-inline-box") == 0
                     || strcmp(resolved, "-webkit-inline-flex") == 0
                     || strcmp(resolved, "-ms-inline-flexbox") == 0
                     || strcmp(resolved, "-moz-inline-box") == 0) {
                style->display = DISPLAY_INLINE_FLEX;
            }
            else if (strcmp(resolved, "inline-grid") == 0) {
                style->display = DISPLAY_INLINE_GRID;
            }
            else if (strcmp(resolved, "flow-root") == 0) {
                style->display = DISPLAY_FLOW_ROOT;
            }
            else if (strcmp(resolved, "block") == 0
                     || strcmp(resolved, "list-item") == 0
                     || strcmp(resolved, "table-caption") == 0) {
                style->display = DISPLAY_BLOCK;
            }
            else if (strcmp(resolved, "flex") == 0
                     || strcmp(resolved, "-webkit-box") == 0
                     || strcmp(resolved, "-webkit-flex") == 0
                     || strcmp(resolved, "-ms-flexbox") == 0
                     || strcmp(resolved, "-moz-box") == 0) {
                style->display = DISPLAY_FLEX;
            }
            else if (strcmp(resolved, "grid") == 0) style->display = DISPLAY_GRID;
            else if (strcmp(resolved, "inline") == 0
                     || strcmp(resolved, "initial") == 0
                     || strcmp(resolved, "unset") == 0
                     || inherit) {
                style->display = DISPLAY_INLINE;
            } else {
                recognized = false;
            }
            if (recognized) {
                style->list_item = strcmp(resolved, "list-item") == 0;
                *mask |= S_DISPLAY;
                *parse->inherit_mask &= ~S_DISPLAY;
                if (inherit) *parse->inherit_mask |= S_DISPLAY;
            }
        }
    
    return true;
}

static bool style_property_appearance(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    static const char *const names[] = {
        "none", "auto", "base", "base-select", "button", "checkbox",
        "listbox", "menulist-button", "meter", "progress-bar", "radio",
        "searchfield", "textarea", "textfield"
    };
    if (strcmp(resolved, "initial") == 0
        || strcmp(resolved, "unset") == 0
        || strcmp(resolved, "revert") == 0
        || strcmp(resolved, "revert-layer") == 0) {
        parse->style->appearance = (AppearanceMode) (
            parse->style->appearance & STYLE_JUSTIFY_SELF_MASK);
        *parse->mask_high |= S2_APPEARANCE;
        return true;
    }
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(resolved, names[i]) != 0) continue;
        parse->style->appearance = (AppearanceMode) (
            (parse->style->appearance & STYLE_JUSTIFY_SELF_MASK)
            | (uint8_t) i);
        *parse->mask_high |= S2_APPEARANCE;
        break;
    }
    return true;
}

static bool style_property_color(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "initial")
        || span_case_equal(parse->value, parse->value_length, "revert")
        || span_case_equal(parse->value, parse->value_length,
                           "revert-layer")) {
        parse->style->color = 0x000000;
        parse->style->color_alpha = 255;
        *parse->mask |= S_COLOR;
        return true;
    }
    if (span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset")
        /* On `color` itself this is the parent's color (CSS Color 4.4). */
        || span_case_equal(parse->value, parse->value_length,
                           "currentcolor")) {
        *parse->inherit_mask |= S_COLOR;
        *parse->mask |= S_COLOR;
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            if (style_parse_color_with_alpha(sheet, value, value_length,
                                   &style->color,
                                   &style->color_alpha)) {
            *mask |= S_COLOR;
        }
    
    return true;
}

static bool style_property_webkit_text_fill_color(
    const StylePropertyParse *parse)
{
    /* The inherited glyph color doubles as the fill, so a fill color is
       that color. A clear fill is only noted: it shows a background
       clipped to the text (style_fill_clipped_text), and elsewhere the
       text keeps its color. */
    if (span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset"))
        return style_property_color(parse);
    uint32_t color = 0;
    uint8_t alpha = 255;
    /* The initial value is the element's own color, not its parent's. */
    bool current = span_case_equal(parse->value, parse->value_length,
                                   "currentcolor")
        || span_case_equal(parse->value, parse->value_length, "initial");
    if (!current && !style_parse_color_with_alpha(
            parse->sheet, parse->value, parse->value_length, &color, &alpha))
        return true;
    if (!current && alpha != 0) {
        parse->style->color = color;
        parse->style->color_alpha = alpha;
        *parse->mask |= S_COLOR;
    }
    StylePaintStack stack = style_paint_stack_copy(parse->sheet, parse->style);
    stack.text_fill = alpha == 0 ? STYLE_TEXT_FILL_CLEAR
                                 : STYLE_TEXT_FILL_COLOR;
    bool retained = false;
    if (!style_apply_paint_stack(parse->sheet, parse->style, &stack,
                                 &retained)) return false;
    if (retained) *parse->mask_high |= S2_BACKGROUND_BOX;
    return true;
}

static bool style_property_background_color(const StylePropertyParse *parse)
{
    ComputedStyle *style = parse->style;
    *parse->mask |= S_BACKGROUND;
    if (span_case_equal(parse->value, parse->value_length, "inherit")) {
        *parse->inherit_mask |= S_BACKGROUND;
        return true;
    }
    char keyword[STYLE_KEYWORD_RESOLVED_CAPACITY];
    bool current = false;
    if (!style_parse_color_with_alpha(parse->sheet, parse->value,
                                      parse->value_length, &style->background,
                                      &style->background_alpha)) {
        current = style_resolve_value(parse->sheet, parse->value,
                                      parse->value_length, keyword,
                                      sizeof(keyword), 0)
            && strcasecmp(keyword, "currentcolor") == 0;
        if (!current) {
            *parse->mask &= ~S_BACKGROUND;
            return true;
        }
        style->background_alpha = 255;
    }
    style->background_current_color = current;
    style->has_background = style->background_alpha != 0;
    return true;
}

static bool style_property_background(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")) {
        *parse->inherit_mask |= S_BACKGROUND_IMAGE | S_BACKGROUND
            | S_BACKGROUND_SIZE;
        *parse->mask |= S_BACKGROUND_IMAGE | S_BACKGROUND | S_BACKGROUND_SIZE;
        return true;
    }
    /* "Unparseable" means here "this engine could not parse it", which is a
       larger set than "invalid CSS". Within one block the earlier background
       stays then, as in `background:#ff9770` followed by a value the engine
       does not know; without one the declaration still resets the
       background, so that no lower-priority rule's shows. */
    bool has_background = (*parse->mask & (S_BACKGROUND | S_BACKGROUND_IMAGE))
        != 0;
    if (style_parse_background_shorthand(
            parse->sheet, parse->value, parse->value_length, parse->style,
            has_background)) {
        *parse->mask |= S_BACKGROUND_IMAGE | S_BACKGROUND | S_BACKGROUND_SIZE;
        *parse->mask_high |= S2_BACKGROUND_POSITION
            | S2_BACKGROUND_REPEAT | S2_BACKGROUND_BOX;
    }
    return true;
}

/* A longhand of the background or the mask that lists a value for each
   layer. */
static bool style_property_layers(const StylePropertyParse *parse)
{
    static const struct {
        const char *name;
        unsigned properties;
        uint64_t background, background_high, mask, mask_high;
    } longhands[] = {
        {"image", STYLE_LAYER_BIT(STYLE_LAYER_IMAGE),
         S_BACKGROUND_IMAGE, 0, S_MASK_IMAGE, 0},
        {"size", STYLE_LAYER_BIT(STYLE_LAYER_SIZE),
         S_BACKGROUND_SIZE, 0, 0, S2_MASK_SIZE},
        {"position", STYLE_LAYER_POSITION,
         0, S2_BACKGROUND_POSITION, 0, S2_MASK_POSITION},
        {"position-x", STYLE_LAYER_BIT(STYLE_LAYER_POSITION_X),
         0, S2_BACKGROUND_POSITION, 0, S2_MASK_POSITION},
        {"position-y", STYLE_LAYER_BIT(STYLE_LAYER_POSITION_Y),
         0, S2_BACKGROUND_POSITION, 0, S2_MASK_POSITION},
        {"repeat", STYLE_LAYER_BIT(STYLE_LAYER_REPEAT),
         0, S2_BACKGROUND_REPEAT, 0, S2_MASK_REPEAT},
        {"origin", STYLE_LAYER_BIT(STYLE_LAYER_ORIGIN),
         0, S2_BACKGROUND_BOX, 0, S2_BACKGROUND_BOX},
        {"clip", STYLE_LAYER_BIT(STYLE_LAYER_CLIP),
         0, S2_BACKGROUND_BOX, 0, S2_BACKGROUND_BOX},
        {"attachment", STYLE_LAYER_BIT(STYLE_LAYER_MODE),
         0, S2_BACKGROUND_BOX, 0, 0},
        {"composite", STYLE_LAYER_BIT(STYLE_LAYER_MODE),
         0, 0, 0, S2_BACKGROUND_BOX}
    };
    const char *name = parse->name;
    size_t length = parse->name_length;
    if (name[0] == '-') {
        name += 8;
        length -= 8;
    }
    bool background = name[0] == 'b';
    size_t prefix = background ? 11 : 5;
    unsigned at = 0;
    while (!span_equal(name + prefix, length - prefix, longhands[at].name))
        at++;
    unsigned image = STYLE_LAYER_BIT(STYLE_LAYER_IMAGE);
    if (background && longhands[at].properties == image
        && span_case_equal(parse->value, parse->value_length, "inherit")) {
        *parse->inherit_mask |= S_BACKGROUND_IMAGE;
    } else if (!style_parse_layer_list(
                   parse->sheet, parse->value, parse->value_length,
                   parse->style, background, longhands[at].properties)) {
        return true;
    }
    /* A gradient that found no room became the color. */
    if (background && longhands[at].properties == image
        && parse->style->has_background
        && (*parse->mask & S_BACKGROUND) == 0) *parse->mask |= S_BACKGROUND;
    *parse->mask |= background ? longhands[at].background : longhands[at].mask;
    *parse->mask_high |= background ? longhands[at].background_high
                                    : longhands[at].mask_high;
    return true;
}

static bool style_property_object_fit(const StylePropertyParse *parse)
{
    static const uint8_t fits[] = {
        STYLE_OBJECT_FIT_FILL, STYLE_OBJECT_FIT_CONTAIN,
        STYLE_OBJECT_FIT_COVER, STYLE_OBJECT_FIT_NONE,
        STYLE_OBJECT_FIT_SCALE_DOWN
    };
    int keyword = style_declared_keyword(
        parse, "fill|contain|cover|none|scale-down");
    if (keyword < 0) return true;
    parse->style->object_fit = fits[keyword];
    *parse->mask |= S_OBJECT_FIT;
    return true;
}

static int object_position_keyword(const char *text)
{
    if (strcmp(text, "left") == 0) return 1;
    if (strcmp(text, "right") == 0) return 2;
    if (strcmp(text, "top") == 0) return 3;
    if (strcmp(text, "bottom") == 0) return 4;
    if (strcmp(text, "center") == 0) return 5;
    return 0;
}

/* A position: one component, or one of each axis, where two keywords may
   stand in either order; of an object, also two edges with a distance
   from each; of an origin, also its depth, which nothing flat shows. */
static TILEFINCH_OUT_OF_LINE bool style_position_axes(
    const StylePropertyParse *parse, bool origin, uint16_t *x, uint16_t *y)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return false;
    size_t length = strlen(resolved), cursor = 0, at = 0, end = 0, count = 0;
    int keywords[4] = {0}, percents[2] = {50, 50}, offsets[2] = {0, 0};
    double pixels[4], shares[4];
    while (style_next_top_level_token(resolved, length, &cursor, &at, &end)) {
        if (count == 4u) return false;
        const char separator = resolved[end];
        resolved[end] = '\0';
        keywords[count] = object_position_keyword(resolved + at);
        resolved[end] = separator;
        if (keywords[count] == 0
            && !style_math_length(parse->sheet, resolved + at, end - at, NULL,
                                  &pixels[count], &shares[count]))
            return false;
        count++;
    }
    if (origin && count == 3u && keywords[2] == 0 && shares[2] == 0.0)
        count = 2;
    size_t step = count == 4u && !origin ? 2u : 1u;
    if (count == 0 || (count > 2u && step == 1u)) return false;
    /* Whether the first component is of the vertical axis. */
    bool swapped = keywords[0] == 3 || keywords[0] == 4
        || (count > 1u && (keywords[step] == 1 || keywords[step] == 2));
    if (swapped && step == 1u && count > 1u
        && (keywords[0] == 0 || keywords[1] == 0)) return false;
    for (size_t i = 0; i < count; i += step) {
        size_t axis = (i != 0) != swapped ? 1u : 0u;
        int keyword = keywords[i];
        if (keyword != 0 && keyword != 5 && (keyword > 2) != (axis == 1u))
            return false;
        double percent = shares[i], offset = pixels[i];
        if (keyword != 0) {
            percent = keyword == 5 ? 50.0 : (keyword & 1) != 0 ? 0.0 : 100.0;
            offset = 0.0;
            if (step == 2u) {
                if (keyword == 5 || keywords[i + 1u] != 0) return false;
                double sign = (keyword & 1) != 0 ? 1.0 : -1.0;
                percent += sign * shares[i + 1u];
                offset = sign * pixels[i + 1u];
            }
        } else if (step == 2u) return false;
        percents[axis] = (int) lround(percent);
        offsets[axis] = (int) lround(fmax(-1000.0, fmin(1000.0, offset)));
    }
    *x = style_object_position_encode(percents[0], offsets[0]);
    *y = style_object_position_encode(percents[1], offsets[1]);
    return true;
}

static bool style_property_object_position(const StylePropertyParse *parse)
{
    uint16_t x = 0, y = 0;
    if (!style_position_axes(parse, false, &x, &y)) return true;
    parse->style->object_position_x = x;
    parse->style->object_position_y = y;
    *parse->mask_high |= S2_OBJECT_POSITION;
    return true;
}

static bool style_property_transform_origin(const StylePropertyParse *parse)
{
    uint16_t x = 0, y = 0;
    if (!style_position_axes(parse, true, &x, &y)) return true;
    StylePaintStack stack = style_paint_stack_copy(parse->sheet, parse->style);
    stack.transform_origin_x = x;
    stack.transform_origin_y = y;
    stack.components |= STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN;
    uint16_t id = 0;
    StylePaintInternResult result =
        style_intern_paint_stack(parse->sheet, &stack, &id);
    if (result == STYLE_PAINT_INTERN_LIMIT) return true;
    if (result != STYLE_PAINT_INTERN_RETAINED) return false;
    computed_style_set_paint_stack_id(parse->style, id);
    /* S2_BACKGROUND_BOX is the existing independently merged optional-paint
       lane. apply_paint_values checks component bits, so this does not reset
       an unrelated background-origin/clip declaration. */
    *parse->mask_high |= S2_BACKGROUND_BOX;
    return true;
}
