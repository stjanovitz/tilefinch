/* `inherit` and `unset` on an inherited text property. Inheriting is not the
   same as saying nothing: an earlier rule, or a form control's own defaults,
   may have set the property. Resolved against the parent on application. */
static bool style_text_inherits(const StylePropertyParse *parse, uint64_t bit)
{
    if (!span_case_equal(parse->value, parse->value_length, "inherit")
        && !span_case_equal(parse->value, parse->value_length, "unset")) {
        return false;
    }
    *parse->inherit_mask |= bit;
    *parse->mask &= ~bit;
    return true;
}

/* A value of its own, which also ends an `inherit` earlier in the block
   (`font: inherit; font-weight: 700`). */
static void style_text_own_value(const StylePropertyParse *parse,
                                 uint64_t bits)
{
    *parse->mask |= bits;
    *parse->inherit_mask &= ~bits;
}

static bool style_property_font(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset")) {
        /* CSS-wide keyword on the shorthand: every font sub-property
           inherits.  Recorded as inherit bits and resolved against the
           parent's computed style at application time (the classic
           h1 { font: inherit } reset). */
        *parse->inherit_mask |= S_FONT_SCALE | S_FONT_FAMILY
                                | S_FONT_WEIGHT | S_FONT_STYLE
                                | S_LINE_HEIGHT;
        *parse->mask |= S_FONT_SCALE | S_FONT_FAMILY | S_FONT_WEIGHT
                        | S_FONT_STYLE | S_LINE_HEIGHT;
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    if (span_case_equal(value, value_length, "initial")) {
        value = "16px sans-serif";
        value_length = strlen(value);
    }
    ComputedStyle *style = parse->style;
            ComputedStyle font = {0};
        if (style_parse_font_shorthand(sheet, value, value_length, &font)) {
            style->font_scale = font.font_scale;
            style->font_size = font.font_size;
            style->font_size_fraction = font.font_size_fraction;
            style->font_size_unit = font.font_size_unit;
            style->font_size_absolute = font.font_size_absolute;
            style->font_family = font.font_family;
            style->font_monospace = font.font_monospace;
            style->font_weight = font.font_weight;
            style->font_bold = font.font_bold;
            style->font_italic = font.font_italic;
            style->line_height = font.line_height;
            style_text_own_value(parse, S_FONT_SCALE | S_FONT_FAMILY
                | S_FONT_WEIGHT | S_FONT_STYLE | S_LINE_HEIGHT);
        }
    
    return true;
}

static bool style_property_font_size(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset")) {
        /* CSS-wide keyword on the longhand (for example,
           .heading h2 { font-size: inherit } as a rhythm reset); font-size
           is inherited, so unset behaves the same way. */
        *parse->inherit_mask |= S_FONT_SCALE;
        *parse->mask |= S_FONT_SCALE;
        return true;
    }
    if (span_case_equal(parse->value, parse->value_length, "initial")
        || span_case_equal(parse->value, parse->value_length, "revert")
        || span_case_equal(parse->value, parse->value_length,
                           "revert-layer")) {
        /* initial resets to the CSS initial size.  revert targets the UA
           style, which this engine folds into element defaults before
           author rules apply, so the initial size is the closest honest
           stand-in -- better than falling through to the unknown-value
           14px path. */
        parse->style->font_size = STYLE_DEFAULT_FONT_PX;
        parse->style->font_size_fraction = 0;
        parse->style->font_size_unit = FONT_SIZE_UNIT_ABSOLUTE;
        parse->style->font_size_absolute = false;
        parse->style->font_scale = 2;
        style_text_own_value(parse, S_FONT_SCALE);
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
        uint8_t unit = FONT_SIZE_UNIT_ABSOLUTE, fraction = 0;
        int pixels = style_parse_font_size(
            sheet, value, value_length, &unit,
            &fraction);
        if (pixels < 0) return true;
        style->font_size_unit = unit;
        style->font_size_absolute =
            !span_case_equal(value, value_length, "medium");
        style->font_size_fraction = fraction;
        if (style->font_size_unit == FONT_SIZE_UNIT_ABSOLUTE) {
            int fixed = pixels * 64 + style->font_size_fraction;
            fixed = style_used_font_size_fixed(fixed);
            pixels = style_font_size_from_fixed(
                fixed, &style->font_size_fraction);
        }
        style->font_size = pixels;
        int fixed = computed_style_font_size_fixed(style);
        style->font_scale = fixed >= 20 * 64 ? 3
                            : (fixed >= 13 * 64 ? 2 : 1);
        style_text_own_value(parse, S_FONT_SCALE);
    
    return true;
}

static bool style_property_text_indent(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset")) {
        /* The length sentinel is only retained in declarations; computed
           styles resolve it against the parent before layout sees it. */
        parse->style->text_indent = STYLE_LENGTH_NONE;
        *parse->mask_high |= S2_TEXT_INDENT;
        return true;
    }
    if (span_case_equal(parse->value, parse->value_length, "initial")) {
        parse->style->text_indent = 0;
        *parse->mask_high |= S2_TEXT_INDENT;
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
    StyleLength indent = 0;
    if (parse_style_length(sheet, value, value_length, &indent, NULL)) {
        style->text_indent = indent;
        *mask_high |= S2_TEXT_INDENT;
    }
    
    return true;
}

static bool style_property_font_family(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset")) {
        /* A heading reset must override an earlier explicit family, not
           merely leave that value in the cascade. Resolve against the
           actual parent when this declaration is applied. */
        parse->style->font_family = FONT_SANS;
        *parse->mask |= S_FONT_FAMILY;
        *parse->inherit_mask |= S_FONT_FAMILY;
        return true;
    }
    if (span_case_equal(parse->value, parse->value_length, "initial")) {
        parse->style->font_family = FONT_SANS;
        parse->style->font_monospace = false;
        *parse->mask |= S_FONT_FAMILY;
        *parse->inherit_mask &= ~S_FONT_FAMILY;
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *resolved = style_resolve_text(sheet, value, value_length, small);
        if (resolved != NULL) {
            for (size_t i = 0; resolved[i] != '\0'; i++) {
                resolved[i] = (char) tolower((unsigned char) resolved[i]);
            }
            FontFamily family = FONT_SANS;
            if (style_font_family_component(sheet, resolved,
                                      strlen(resolved),
                                      &family)) {
                style->font_family = family;
                style->font_monospace = style_font_family_is_monospace(
                    resolved, strlen(resolved));
                *mask |= S_FONT_FAMILY;
                *parse->inherit_mask &= ~S_FONT_FAMILY;
            }
        }
    
    return true;
}

/* A signed length, or a percentage of `unit`: the element's own line height
   for vertical-align, its font size for letter-spacing. */
static bool style_parse_text_offset(const Stylesheet *sheet, const char *text,
                                    const char *unit, int16_t *offset)
{
    size_t length = strlen(text);
    char scaled[32];
    if (length > 1u && length < 16u && text[length - 1u] == '%') {
        char *end = NULL;
        double percent = strtod(text, &end);
        if (end != text + length - 1u || !isfinite(percent)) return false;
        if (percent < -10000.0) percent = -10000.0;
        if (percent > 10000.0) percent = 10000.0;
        length = (size_t) snprintf(scaled, sizeof(scaled), "%.4f%s",
                                   percent / 100.0, unit);
        text = scaled;
    }
    return style_parse_letter_spacing(sheet, text, length, offset);
}

static bool style_property_word_spacing(const StylePropertyParse *parse)
{
    if (style_text_inherits(parse, S_WORD_SPACING)) return true;
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
            char resolved[STYLE_MATH_SOURCE_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            /* A percentage refers to the space of the used font, which the
               cascade does not know. */
            int16_t spacing = 0;
            if (strchr(resolved, '%') != NULL
                || (strcmp(resolved, "normal") != 0
                    && strcmp(resolved, "initial") != 0
                    && !style_parse_text_offset(sheet, resolved, "em",
                                                &spacing))) return true;
            style->word_spacing = spacing;
            style_text_own_value(parse, S_WORD_SPACING);
        }

    return true;
}

static bool style_property_letter_spacing(const StylePropertyParse *parse)
{
    if (style_text_inherits(parse, S_LETTER_SPACING)) return true;
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    char resolved[STYLE_MATH_SOURCE_CAPACITY];
    if (style_resolve_value(sheet, value, value_length, resolved,
                            sizeof(resolved), 0)) {
        int16_t spacing = 0;
        if (strcmp(resolved, "normal") == 0
            || strcmp(resolved, "initial") == 0
            || style_parse_text_offset(sheet, resolved, "em", &spacing)) {
            style->letter_spacing_fixed = spacing;
            style_text_own_value(parse, S_LETTER_SPACING);
        }
    }

    return true;
}

static bool style_property_font_weight(const StylePropertyParse *parse)
{
    if (style_text_inherits(parse, S_FONT_WEIGHT)) return true;
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
            char resolved[STYLE_MATH_SOURCE_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            uint16_t weight = 400;
            const char *weight_text = resolved;
            size_t weight_length = strlen(resolved);
            trim(&weight_text, &weight_length);
            if (span_case_equal(weight_text, weight_length, "initial")
                || style_parse_font_weight_component(
                    weight_text, weight_length, &weight)) {
                style->font_weight = weight;
                style->font_bold = weight >= 600;
                style_text_own_value(parse, S_FONT_WEIGHT);
            }
        }
    
    return true;
}

static bool style_property_font_style(const StylePropertyParse *parse)
{
    if (style_text_inherits(parse, S_FONT_STYLE)) return true;
    int keyword = style_declared_keyword(parse, "normal|italic|oblique");
    /* An oblique angle changes nothing here: there is one slanted face. */
    if (keyword < 0 && !(parse->value_length > 8u
            && strncasecmp(parse->value, "oblique ", 8) == 0)) return true;
    parse->style->font_italic = keyword != 0;
    style_text_own_value(parse, S_FONT_STYLE);
    return true;
}

/* Explicit variation overrides are not exposed yet. The initial value uses
   the existing bounded weight/optical-size selection and needs no storage. */
static bool style_property_font_variation_settings(const StylePropertyParse *parse)
{
    (void) parse;
    /* Like the other declaration handlers, ignore unsupported values rather
       than failing the whole stylesheet. @supports validates normal only. */
    return true;
}

static bool style_property_vertical_align(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_MATH_SOURCE_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            if (strcmp(resolved, "super") == 0) {
                style->vertical_align = VERTICAL_SUPER;
            } else if (strcmp(resolved, "sub") == 0) {
                style->vertical_align = VERTICAL_SUB;
            } else if (strcmp(resolved, "middle") == 0) {
                style->vertical_align = VERTICAL_MIDDLE;
            } else if (strcmp(resolved, "top") == 0) {
                style->vertical_align = VERTICAL_TOP;
            } else if (strcmp(resolved, "bottom") == 0) {
                style->vertical_align = VERTICAL_BOTTOM;
            } else if (strcmp(resolved, "text-top") == 0) {
                style->vertical_align = VERTICAL_TEXT_TOP;
            } else if (strcmp(resolved, "text-bottom") == 0) {
                style->vertical_align = VERTICAL_TEXT_BOTTOM;
            } else if (strcmp(resolved, "baseline") == 0
                       || strcmp(resolved, "inherit") == 0
                       || style_reset_keyword(resolved, strlen(resolved))) {
                style->vertical_align = VERTICAL_BASELINE;
            } else if (style_parse_text_offset(sheet, resolved, "lh",
                                               &style->vertical_raise)) {
                style->vertical_align = VERTICAL_LENGTH;
            } else {
                return true;
            }
            *mask |= S_VERTICAL_ALIGN;
        }
    
    return true;
}

static bool style_property_line_height(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset")) {
        *parse->inherit_mask |= S_LINE_HEIGHT;
        *parse->mask |= S_LINE_HEIGHT;
        return true;
    }
    if (span_case_equal(parse->value, parse->value_length, "initial")
        || span_case_equal(parse->value, parse->value_length, "revert")
        || span_case_equal(parse->value, parse->value_length,
                           "revert-layer")) {
        /* The initial line-height is `normal`, represented by zero until
           layout resolves it against the selected face. */
        parse->style->line_height = 0;
        style_text_own_value(parse, S_LINE_HEIGHT);
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    int parsed = style_parse_line_height(sheet, value, value_length);
    if (parsed == STYLE_LINE_HEIGHT_INVALID) return true;
    style->line_height = parsed;
    style_text_own_value(parse, S_LINE_HEIGHT);
    
    return true;
}

/* The color, thickness and style of text lines: one of them for a longhand,
   any of them, the others reset, for the shorthand. */
static bool style_property_text_line_look(const StylePropertyParse *parse)
{
    char value[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             value, sizeof(value), 0)) return true;
    size_t length = strlen(value);
    /* text-decoration, -color, -style, -thickness */
    char wanted = parse->name_length > 16 ? parse->name[16] : '\0';
    StylePaintStack stack = style_paint_stack_copy(parse->sheet, parse->style);
    if (wanted == '\0') style_paint_clear_text_decoration(&stack);
    size_t cursor = 0, at = 0, end = 0;
    bool look = false;
    while (style_next_top_level_token(value, length, &cursor, &at, &end)) {
        const char *token = value + at;
        size_t token_length = end - at;
        uint32_t rgb = 0;
        uint8_t alpha = 255;
        int16_t fixed = 0;
        StylePropertyParse word = *parse;
        word.value = token;
        word.value_length = token_length;
        int style = style_declared_keyword(&word, STYLE_TEXT_LINE_KEYWORDS);
        bool reset = wanted != '\0'
            && (style_reset_keyword(token, token_length)
                || span_case_equal(token, token_length, "auto")
                || span_case_equal(token, token_length, "from-font"));
        if ((wanted == 's' && reset) || (wanted != 'c' && wanted != 't'
                                         && style >= 0)) {
            stack.text_decoration_style = (uint8_t) (
                reset ? STYLE_TEXT_LINE_SOLID : style + STYLE_TEXT_LINE_SOLID);
        } else if ((wanted == 't' && reset)
                   || (wanted != 'c' && wanted != 's'
                       && style_parse_letter_spacing(
                              parse->sheet, token, token_length, &fixed)
                       && fixed >= 0)) {
            int pixels = (fixed + 32) / 64;
            if (pixels < 1) pixels = 1;
            if (pixels > 32) pixels = 32;
            stack.text_decoration_width = (uint8_t) (reset ? 1 : pixels + 1);
        } else if (wanted == 't' || wanted == 's') {
            return true;
        } else if (reset || span_case_equal(token, token_length,
                                            "currentcolor")) {
            stack.text_decoration_color = STYLE_TEXT_STROKE_COLOR_CURRENT;
        } else if (style_parse_color_with_alpha(
                       parse->sheet, token, token_length, &rgb, &alpha)) {
            stack.text_decoration_color = STYLE_TEXT_STROKE_COLOR_ARGB;
            stack.text_decoration_argb = (uint32_t) alpha << 24
                | (rgb & UINT32_C(0x00ffffff));
        } else {
            if (wanted == 'c') return true;
            continue;
        }
        look = true;
    }
    if (!look && computed_style_paint_stack_id(parse->style) == 0) return true;
    bool retained = false;
    if (!style_apply_paint_stack(parse->sheet, parse->style, &stack,
                                 &retained)) return false;
    if (retained && look) *parse->mask_high |= S2_BACKGROUND_BOX;
    return true;
}

static bool style_property_text_decoration(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
        bool underline = false, struck = false, inherit = false;
        if (style_parse_text_decoration_lines(
                sheet, value, value_length, &underline, &struck, &inherit)) {
            style_set_text_underline(style, underline);
            style_set_text_struck(style, struck);
            style->text_decoration_state = (uint16_t) (
                (style->text_decoration_state
                 & ~(STYLE_TEXT_DECORATION_INHERIT
                     | STYLE_TEXT_DECORATION_SHORTHAND))
                | (inherit ? STYLE_TEXT_DECORATION_INHERIT : 0));
            *mask_high |= S2_TEXT_DECORATION;
            if (parse->name_length == strlen("text-decoration")) {
                style->text_decoration_state |=
                    STYLE_TEXT_DECORATION_SHORTHAND;
                return style_property_text_line_look(parse);
            }
        }
    
    return true;
}

static bool style_property_text_underline_offset(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
            unsigned offset_code = 0;
            bool em = false;
        if (style_parse_text_underline_offset(
                sheet, value, value_length, &offset_code, &em)) {
            style->text_decoration_state = (uint16_t) (
                (style->text_decoration_state & ~STYLE_TEXT_OFFSET_EM)
                | (em ? STYLE_TEXT_OFFSET_EM : 0));
            style_set_text_offset_code(
                style, offset_code, STYLE_TEXT_OFFSET_SHIFT,
                STYLE_TEXT_OFFSET_MASK);
            *mask_high |= S2_TEXT_UNDERLINE_OFFSET;
        }
    
    return true;
}

static bool style_property_text_align(const StylePropertyParse *parse)
{
    static const uint8_t alignments[] = {
        TEXT_ALIGN_START, TEXT_ALIGN_END, TEXT_ALIGN_LEFT,
        TEXT_ALIGN_BLOCKS | TEXT_ALIGN_LEFT, TEXT_ALIGN_RIGHT,
        TEXT_ALIGN_BLOCKS | TEXT_ALIGN_RIGHT, TEXT_ALIGN_CENTER,
        TEXT_ALIGN_BLOCKS | TEXT_ALIGN_CENTER, TEXT_ALIGN_JUSTIFY,
        TEXT_ALIGN_MATCH_PARENT, TEXT_ALIGN_MATCH_PARENT
    };
    if (style_text_inherits(parse, S_TEXT_ALIGN)) return true;
    int keyword = style_declared_keyword(
        parse, "start|end|left|-webkit-left|right|-webkit-right|center"
               "|-webkit-center|justify|match-parent|-webkit-match-parent");
    if (keyword < 0) return true;
    parse->style->text_align = alignments[keyword];
    style_text_own_value(parse, S_TEXT_ALIGN);
    return true;
}

static bool style_property_text_align_last(const StylePropertyParse *parse)
{
    static const uint8_t alignments[] = {
        TEXT_ALIGN_MATCH_PARENT, TEXT_ALIGN_START, TEXT_ALIGN_END,
        TEXT_ALIGN_LEFT, TEXT_ALIGN_RIGHT, TEXT_ALIGN_CENTER,
        TEXT_ALIGN_JUSTIFY
    };
    int keyword = style_declared_keyword(
        parse, "auto|start|end|left|right|center|justify");
    if (keyword < 0) return true;
    if (style_inherits_keyword(parse)) {
        parse->style->text_align_last = 0;
        return true;
    }
    if ((*parse->mask & S_TEXT_ALIGN) == 0)
        parse->style->text_align = TEXT_ALIGN_UNSET;
    parse->style->text_align_last = alignments[keyword] + 1u;
    style_text_own_value(parse, S_TEXT_ALIGN);
    return true;
}

static bool style_property_white_space(const StylePropertyParse *parse)
{
    /* Each mode is a way to collapse and whether lines wrap; the one-word
       and the two-word spellings name the same modes. */
    static const uint8_t modes[] = {
        WHITE_SPACE_NORMAL, WHITE_SPACE_NOWRAP, WHITE_SPACE_PRE,
        WHITE_SPACE_PRE_WRAP, WHITE_SPACE_PRE_LINE,
        WHITE_SPACE_BREAK_SPACES, WHITE_SPACE_NORMAL, WHITE_SPACE_NORMAL,
        WHITE_SPACE_NOWRAP, WHITE_SPACE_PRE_WRAP, WHITE_SPACE_PRE,
        WHITE_SPACE_PRE, WHITE_SPACE_PRE_LINE
    };
    if (style_text_inherits(parse, S_WHITE_SPACE)) return true;
    int keyword = style_declared_keyword(
        parse, "normal|nowrap|pre|pre-wrap|pre-line|break-spaces|collapse"
               "|wrap|collapse nowrap|preserve|preserve nowrap"
               "|nowrap preserve|preserve-breaks");
    if (keyword < 0) return true;
    parse->style->white_space_mode = modes[keyword];
    style_text_own_value(parse, S_WHITE_SPACE);
    return true;
}

/* CSS Text 4 splits white-space into white-space-collapse and
   text-wrap-mode; `text-wrap` is the shorthand for text-wrap-mode and
   text-wrap-style.  Tilefinch keeps the combined white-space mode, so a
   wrap-mode declaration rewrites that mode's wrapping half.  When the
   same block also set white-space its collapse half is kept (pre + nowrap
   is pre); otherwise collapsing is assumed.  A wrapping value is applied
   only over a same-block white-space: it cannot then erase an inherited
   `pre` on a `text-wrap: pretty` block.  The style half stays retained
   for balance/pretty (style_resolve.c). */
static bool style_property_text_wrap_mode(const StylePropertyParse *parse)
{
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    bool shorthand = parse->name_length == 9;
    bool nowrap = false, wrap = false;
    size_t cursor = 0, start = 0, end = 0, words = 0;
    while (style_next_top_level_token(value, value_length, &cursor, &start,
                                      &end)) {
        if (++words > 2) return true;
        const char *word = value + start;
        size_t length = end - start;
        if (span_case_equal(word, length, "nowrap")) nowrap = true;
        else if (span_case_equal(word, length, "wrap")) wrap = true;
        else if (!shorthand
                 || !(span_case_equal(word, length, "auto")
                      || span_case_equal(word, length, "balance")
                      || span_case_equal(word, length, "pretty")
                      || span_case_equal(word, length, "stable"))) {
            return true;
        } else {
            wrap = true;
        }
    }
    if (nowrap == wrap) return true;
    ComputedStyle *style = parse->style;
    bool same_block = (*parse->mask & S_WHITE_SPACE) != 0;
    uint8_t mode = same_block ? style->white_space_mode
                                     : WHITE_SPACE_NORMAL;
    if (nowrap) {
        mode = mode == WHITE_SPACE_PRE_WRAP || mode == WHITE_SPACE_PRE
                   || mode == WHITE_SPACE_BREAK_SPACES
               ? WHITE_SPACE_PRE : WHITE_SPACE_NOWRAP;
    } else {
        if (!same_block) return true;
        mode = mode == WHITE_SPACE_PRE ? WHITE_SPACE_PRE_WRAP
               : mode == WHITE_SPACE_NOWRAP ? WHITE_SPACE_NORMAL : mode;
    }
    style->white_space_mode = mode;
    *parse->mask |= S_WHITE_SPACE;
    return true;
}

static bool style_property_overflow_wrap(const StylePropertyParse *parse)
{
    static const uint8_t wraps[] = {
        OVERFLOW_WRAP_NORMAL, OVERFLOW_WRAP_BREAK_WORD, OVERFLOW_WRAP_ANYWHERE
    };
    int keyword = style_declared_keyword(parse, "normal|break-word|anywhere");
    if (keyword < 0) return true;
    parse->style->overflow_wrap = (OverflowWrap) (
        (parse->style->overflow_wrap & ~STYLE_OVERFLOW_WRAP_MASK)
        | wraps[keyword]);
    *parse->mask |= S_OVERFLOW_WRAP;
    return true;
}

static bool style_property_text_overflow(const StylePropertyParse *parse)
{
    int keyword = style_declared_keyword(parse, "clip|ellipsis");
    if (keyword < 0) return true;
    parse->style->overflow_wrap = (OverflowWrap) (
        (parse->style->overflow_wrap & ~STYLE_TEXT_OVERFLOW_ELLIPSIS)
        | (keyword == 1 ? STYLE_TEXT_OVERFLOW_ELLIPSIS : 0));
    *parse->mask_high |= S2_TEXT_OVERFLOW;
    return true;
}

static bool style_property_webkit_line_clamp(const StylePropertyParse *parse)
{
    char resolved[STYLE_MATH_SOURCE_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    const char *value = resolved;
    size_t length = strlen(resolved);
    trim(&value, &length);
    int clamp = 0;
    if (!span_case_equal(value, length, "none")
        && !style_reset_keyword(value, length)) {
        if (!style_integer_value(value, &clamp) || clamp < 1) return true;
        if (clamp > UINT8_MAX) clamp = UINT8_MAX;
    }
    parse->style->line_clamp = (uint8_t) clamp;
    parse->style->overflow_wrap = (OverflowWrap) (
        parse->style->overflow_wrap | STYLE_LINE_CLAMP_SPECIFIED);
    /* Clamp and ellipsis are applied by the same inline-overflow stage. */
    *parse->mask_high |= S2_TEXT_OVERFLOW;
    return true;
}

static bool style_property_word_break(const StylePropertyParse *parse)
{
    static const uint8_t breaks[] = {
        0, WORD_BREAK_ALL, WORD_BREAK_KEEP_ALL, WORD_BREAK_LEGACY, 0
    };
    int keyword = style_declared_keyword(
        parse, "normal|break-all|keep-all|break-word|auto-phrase");
    if (keyword < 0) return true;
    parse->style->word_break_mode = (uint8_t) (
        (parse->style->word_break_mode & ~STYLE_WORD_BREAK_MASK)
        | breaks[keyword]);
    *parse->mask |= S_WORD_BREAK;
    return true;
}

/* Only `anywhere` changes how these lines break: as break-all does. */
static bool style_property_line_break(const StylePropertyParse *parse)
{
    if (style_declared_keyword(parse, "anywhere") != 0) return true;
    parse->style->word_break_mode = (uint8_t) (
        (parse->style->word_break_mode & ~STYLE_WORD_BREAK_MASK)
        | WORD_BREAK_ALL);
    *parse->mask |= S_WORD_BREAK;
    return true;
}

static bool style_property_text_transform(const StylePropertyParse *parse)
{
    static const uint8_t modes[] = {
        TEXT_TRANSFORM_NONE, TEXT_TRANSFORM_UPPERCASE,
        TEXT_TRANSFORM_LOWERCASE, TEXT_TRANSFORM_CAPITALIZE
    };
    int keyword = style_declared_keyword(
        parse, "none|uppercase|lowercase|capitalize");
    if (keyword < 0) return true;
    parse->style->text_transform =
        span_case_equal(parse->value, parse->value_length, "inherit")
            || span_case_equal(parse->value, parse->value_length, "unset")
        ? TEXT_TRANSFORM_INHERIT : modes[keyword];
    *parse->mask_high |= S2_TEXT_TRANSFORM;
    return true;
}
