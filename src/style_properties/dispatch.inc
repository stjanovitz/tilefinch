static const StylePropertyEntry style_property_table[] = {
    { "gap", 3, style_property_gap },
    { "top", 3, style_property_top },
    { "clip", 4, style_property_clip },
    { "flex", 4, style_property_flex },
    { "font", 4, style_property_font },
    { "grid", 4, style_property_grid },
    { "left", 4, style_property_left },
    { "mask", 4, style_property_mask },
    { "clear", 5, style_property_clear },
    { "color", 5, style_property_color },
    { "float", 5, style_property_float },
    { "inset", 5, style_property_inset },
    { "order", 5, style_property_order },
    { "right", 5, style_property_right },
    { "width", 5, style_property_width },
    { "border", 6, style_property_border },
    { "bottom", 6, style_property_bottom },
    { "filter", 6, style_property_fixed_containing_block },
    { "height", 6, style_property_height },
    { "margin", 6, style_property_margin },
    { "quotes", 6, style_property_quotes },
    { "contain", 7, style_property_fixed_containing_block },
    { "content", 7, style_property_content },
    { "display", 7, style_property_display },
    { "opacity", 7, style_property_opacity },
    { "outline", 7, style_property_outline },
    { "padding", 7, style_property_padding },
    { "row-gap", 7, style_property_row_gap },
    { "z-index", 7, style_property_z_index },
    { "grid-gap", 8, style_property_gap },
    { "grid-row", 8, style_property_grid_row },
    { "overflow", 8, style_property_overflow },
    { "position", 8, style_property_position },
    { "clip-path", 9, style_property_clip_path },
    { "direction", 9, style_property_direction },
    { "flex-flow", 9, style_property_flex_flow },
    { "flex-grow", 9, style_property_flex_grow },
    { "flex-wrap", 9, style_property_flex_wrap },
    { "font-size", 9, style_property_font_size },
    { "grid-area", 9, style_property_grid_area },
    { "mask-clip", 9, style_property_layers },
    { "mask-size", 9, style_property_layers },
    { "max-width", 9, style_property_max_width },
    { "min-width", 9, style_property_min_width },
    { "text-wrap", 9, style_property_text_wrap_mode },
    { "transform", 9, style_property_transform },
    { "word-wrap", 9, style_property_overflow_wrap },
    { "align-self", 10, style_property_align_self },
    { "appearance", 10, style_property_appearance },
    { "background", 10, style_property_background },
    { "block-size", 10, style_property_block_size },
    { "border-top", 10, style_property_border_top },
    { "box-shadow", 10, style_property_shadow },
    { "box-sizing", 10, style_property_box_sizing },
    { "column-gap", 10, style_property_column_gap },
    { "flex-basis", 10, style_property_flex_basis },
    { "font-style", 10, style_property_font_style },
    { "line-break", 10, style_property_line_break },
    { "list-style", 10, style_property_list_style },
    { "margin-top", 10, style_property_margin_top },
    { "mask-image", 10, style_property_layers },
    { "max-height", 10, style_property_max_height },
    { "min-height", 10, style_property_min_height },
    { "object-fit", 10, style_property_object_fit },
    { "overflow-x", 10, style_property_overflow },
    { "overflow-y", 10, style_property_overflow },
    { "place-self", 10, style_property_place_self },
    { "text-align", 10, style_property_text_align },
    { "visibility", 10, style_property_visibility },
    { "word-break", 10, style_property_word_break },
    { "align-items", 11, style_property_align_items },
    { "border-left", 11, style_property_border_left },
    { "counter-set", 11, style_property_counters },
    { "flex-shrink", 11, style_property_flex_shrink },
    { "font-family", 11, style_property_font_family },
    { "font-weight", 11, style_property_font_weight },
    { "grid-column", 11, style_property_grid_column },
    { "inline-size", 11, style_property_inline_size },
    { "inset-block", 11, style_property_inset_block },
    { "line-height", 11, style_property_line_height },
    { "margin-left", 11, style_property_margin_left },
    { "mask-origin", 11, style_property_layers },
    { "mask-repeat", 11, style_property_layers },
    { "padding-top", 11, style_property_padding_top },
    { "perspective", 11, style_property_fixed_containing_block },
    { "place-items", 11, style_property_place_items },
    { "text-indent", 11, style_property_text_indent },
    { "text-shadow", 11, style_property_shadow },
    { "white-space", 11, style_property_white_space },
    { "will-change", 11, style_property_fixed_containing_block },
    { "-webkit-mask", 12, style_property_mask },
    { "aspect-ratio", 12, style_property_aspect_ratio },
    { "border-block", 12, style_property_border_inline },
    { "border-color", 12, style_property_border_color },
    { "border-right", 12, style_property_border_right },
    { "border-style", 12, style_property_border_style },
    { "border-width", 12, style_property_border_width },
    { "caption-side", 12, style_property_caption_side },
    { "grid-row-end", 12, style_property_grid_row_end },
    { "grid-row-gap", 12, style_property_row_gap },
    { "inset-inline", 12, style_property_inset_inline },
    { "justify-self", 12, style_property_justify_self },
    { "margin-block", 12, style_property_margin_block },
    { "margin-right", 12, style_property_margin_right },
    { "padding-left", 12, style_property_padding_left },
    { "table-layout", 12, style_property_table_layout },
    { "unicode-bidi", 12, style_property_unicode_bidi },
    { "word-spacing", 12, style_property_word_spacing },
    { "writing-mode", 12, style_property_writing_mode },
    { "align-content", 13, style_property_align_content },
    { "border-bottom", 13, style_property_border_bottom },
    { "border-inline", 13, style_property_border_inline },
    { "border-radius", 13, style_property_border_radius },
    { "counter-reset", 13, style_property_counters },
    { "grid-template", 13, style_property_grid_template },
    { "justify-items", 13, style_property_justify_items },
    { "margin-bottom", 13, style_property_margin_bottom },
    { "margin-inline", 13, style_property_margin_inline },
    { "mask-position", 13, style_property_layers },
    { "outline-color", 13, style_property_outline_component },
    { "outline-style", 13, style_property_outline_component },
    { "outline-width", 13, style_property_outline_component },
    { "overflow-wrap", 13, style_property_overflow_wrap },
    { "padding-block", 13, style_property_padding_block },
    { "padding-right", 13, style_property_padding_right },
    { "place-content", 13, style_property_place_content },
    { "text-overflow", 13, style_property_text_overflow },
    { "border-spacing", 14, style_property_border_spacing },
    { "flex-direction", 14, style_property_flex_direction },
    { "grid-auto-flow", 14, style_property_grid_auto_flow },
    { "grid-auto-rows", 14, style_property_grid_auto_rows },
    { "grid-row-start", 14, style_property_grid_row_start },
    { "letter-spacing", 14, style_property_letter_spacing },
    { "mask-composite", 14, style_property_layers },
    { "max-block-size", 14, style_property_max_block_size },
    { "min-block-size", 14, style_property_min_block_size },
    { "outline-offset", 14, style_property_outline_component },
    { "padding-bottom", 14, style_property_padding_bottom },
    { "padding-inline", 14, style_property_padding_inline },
    { "pointer-events", 14, style_property_pointer_events },
    { "text-transform", 14, style_property_text_transform },
    { "text-wrap-mode", 14, style_property_text_wrap_mode },
    { "vertical-align", 14, style_property_vertical_align },
    { "background-clip", 15, style_property_layers },
    { "background-size", 15, style_property_layers },
    { "border-collapse", 15, style_property_border_collapse },
    { "grid-column-end", 15, style_property_grid_column_end },
    { "grid-column-gap", 15, style_property_column_gap },
    { "inset-block-end", 15, style_property_inset_block_end },
    { "justify-content", 15, style_property_justify_content },
    { "list-style-type", 15, style_property_list_style },
    { "mask-position-x", 15, style_property_layers },
    { "mask-position-y", 15, style_property_layers },
    { "max-inline-size", 15, style_property_max_inline_size },
    { "min-inline-size", 15, style_property_min_inline_size },
    { "object-position", 15, style_property_object_position },
    { "text-align-last", 15, style_property_text_align_last },
    { "text-decoration", 15, style_property_text_decoration },
    { "-webkit-box-flex", 16, style_property_webkit_box_flex },
    { "-webkit-box-pack", 16, style_property_webkit_box_pack },
    { "background-color", 16, style_property_background_color },
    { "background-image", 16, style_property_layers },
    { "border-block-end", 16, style_property_border_bottom },
    { "border-top-color", 16, style_property_border_color },
    { "border-top-style", 16, style_property_border_style },
    { "border-top-width", 16, style_property_border_top_width },
    { "inset-inline-end", 16, style_property_inset_inline_end },
    { "list-style-image", 16, style_property_list_style },
    { "margin-block-end", 16, style_property_margin_block_end },
    { "scrollbar-gutter", 16, style_property_scrollbar_gutter },
    { "transform-origin", 16, style_property_transform_origin },
    { "-webkit-box-align", 17, style_property_webkit_box_align },
    { "-webkit-box-lines", 17, style_property_webkit_box_lines },
    { "background-origin", 17, style_property_layers },
    { "background-repeat", 17, style_property_layers },
    { "border-inline-end", 17, style_property_border_right },
    { "border-left-color", 17, style_property_border_color },
    { "border-left-style", 17, style_property_border_style },
    { "border-left-width", 17, style_property_border_left_width },
    { "counter-increment", 17, style_property_counters },
    { "grid-auto-columns", 17, style_property_grid_auto_columns },
    { "grid-column-start", 17, style_property_grid_column_start },
    { "inset-block-start", 17, style_property_inset_block_start },
    { "margin-inline-end", 17, style_property_margin_inline_end },
    { "padding-block-end", 17, style_property_padding_block_end },
    { "-webkit-appearance", 18, style_property_appearance },
    { "-webkit-box-orient", 18, style_property_webkit_box_orient },
    { "-webkit-line-clamp", 18, style_property_webkit_line_clamp },
    { "border-block-color", 18, style_property_border_color },
    { "border-block-start", 18, style_property_border_top },
    { "border-block-style", 18, style_property_border_style },
    { "border-block-width", 18, style_property_border_block_width },
    { "border-right-color", 18, style_property_border_color },
    { "border-right-style", 18, style_property_border_style },
    { "border-right-width", 18, style_property_border_right_width },
    { "content-visibility", 18, style_property_content_visibility },
    { "grid-template-rows", 18, style_property_grid_template_rows },
    { "inset-inline-start", 18, style_property_inset_inline_start },
    { "margin-block-start", 18, style_property_margin_block_start },
    { "padding-inline-end", 18, style_property_padding_inline_end },
    { "-webkit-text-stroke", 19, style_property_text_stroke },
    { "background-position", 19, style_property_layers },
    { "border-bottom-color", 19, style_property_border_color },
    { "border-bottom-style", 19, style_property_border_style },
    { "border-bottom-width", 19, style_property_border_bottom_width },
    { "border-inline-color", 19, style_property_border_color },
    { "border-inline-start", 19, style_property_border_left },
    { "border-inline-style", 19, style_property_border_style },
    { "border-inline-width", 19, style_property_border_inline_width },
    { "grid-template-areas", 19, style_property_grid_template_areas },
    { "list-style-position", 19, style_property_list_style },
    { "margin-inline-start", 19, style_property_margin_inline_start },
    { "padding-block-start", 19, style_property_padding_block_start },
    { "overflow-clip-margin", 20, style_property_overflow_clip_margin },
    { "padding-inline-start", 20, style_property_padding_inline_start },
    { "text-decoration-line", 20, style_property_text_decoration },
    { "-webkit-box-direction", 21, style_property_webkit_box_direction },
    { "background-attachment", 21, style_property_layers },
    { "background-position-x", 21, style_property_layers },
    { "background-position-y", 21, style_property_layers },
    { "grid-template-columns", 21, style_property_grid_template_columns },
    { "text-decoration-color", 21, style_property_text_line_look },
    { "text-decoration-style", 21, style_property_text_line_look },
    { "text-underline-offset", 21, style_property_text_underline_offset },
    { "border-block-end-color", 22, style_property_border_color },
    { "border-block-end-style", 22, style_property_border_style },
    { "border-block-end-width", 22, style_property_border_block_end_width },
    { "border-top-left-radius", 22, style_property_border_corner_radius },
    { "-webkit-text-fill-color", 23, style_property_webkit_text_fill_color },
    { "border-inline-end-color", 23, style_property_border_color },
    { "border-inline-end-style", 23, style_property_border_style },
    { "border-inline-end-width", 23, style_property_border_inline_end_width },
    { "border-top-right-radius", 23, style_property_border_corner_radius },
    { "font-variation-settings", 23, style_property_font_variation_settings },
    { "border-block-start-color", 24, style_property_border_color },
    { "border-block-start-style", 24, style_property_border_style },
    { "border-block-start-width", 24, style_property_border_block_start_width },
    { "-webkit-box-ordinal-group", 25, style_property_webkit_box_ordinal_group },
    { "-webkit-text-stroke-color", 25, style_property_text_stroke },
    { "-webkit-text-stroke-width", 25, style_property_text_stroke },
    { "border-bottom-left-radius", 25, style_property_border_corner_radius },
    { "border-inline-start-color", 25, style_property_border_color },
    { "border-inline-start-style", 25, style_property_border_style },
    { "border-inline-start-width", 25, style_property_border_inline_start_width },
    { "text-decoration-thickness", 25, style_property_text_line_look },
    { "border-bottom-right-radius", 26, style_property_border_corner_radius },
};

/* The next box-shadow value of `declaration`'s compiled deferred program
   (from instruction *at, which advances), as a span of its deferred text.
   False past the last or for a program out of the sheet's bounds. */
static bool style_deferred_box_shadow_next(const Stylesheet *sheet,
    const StyleDeclaration *declaration, size_t *at,
    const char **value, size_t *length)
{
    size_t offset = declaration->deferred_program_offset;
    size_t count = declaration->deferred_program_count;
    if (offset > sheet->deferred_instruction_count
        || count > sheet->deferred_instruction_count - offset) return false;
    while (*at < count) {
        const StyleDeferredInstruction *op =
            &sheet->deferred_instructions[offset + (*at)++];
        if (op->property_index >= sizeof(style_property_table) / sizeof(style_property_table[0])
            || style_property_table[op->property_index].handler != style_property_shadow
            || op->value_offset > declaration->deferred_length
            || op->value_length > declaration->deferred_length - op->value_offset) continue;
        *value = declaration->deferred_declarations + op->value_offset;
        *length = op->value_length;
        return true;
    }
    return false;
}

bool style_deferred_focus_shadow(const Stylesheet *sheet,
    const StyleDeclaration *declaration, bool outset)
{
    const char *value = NULL;
    size_t length = 0;
    for (size_t at = 0; style_deferred_box_shadow_next(
             sheet, declaration, &at, &value, &length);) {
        bool inset = false;
        length = declaration_value_length(value, length);
        trim(&value, &length);
        if (span_case_equal(value, length, "none")) continue;
        if (outset) for (size_t i = 0; i + 5u <= length; i++) {
            if (strncasecmp(value + i, "inset", 5) == 0) { inset = true; break; }
        }
        if (!inset) return true;
    }
    /* Uncompiled programs simply keep full-layout focus fallback. */
    return false;
}

bool style_deferred_focus_shadow_exceeds(const Stylesheet *sheet,
    const StyleDeclaration *declaration, lxb_dom_node_t *node, size_t layers)
{
    StyleResolveScratch saved = *sheet->resolve_scratch;
    sheet->resolve_scratch->resolution_node = node;
    sheet->resolve_scratch->resolution_pseudo = PSEUDO_NONE;
    bool exceeds = false;
    const char *text = NULL;
    size_t text_length = 0;
    for (size_t at = 0; !exceeds && style_deferred_box_shadow_next(
             sheet, declaration, &at, &text, &text_length);) {
        const StyleBoxShadow *shadows = NULL;
        uint8_t shadow_count = 0;
        struct StyleLongValue *mark = sheet->long_values;
        exceeds = style_parse_box_shadow((Stylesheet *) sheet, text,
                                         text_length, false, &shadows,
                                         &shadow_count)
            && shadow_count > layers;
        style_long_values_end((Stylesheet *) sheet, mark);
    }
    *sheet->resolve_scratch = saved;
    return exceeds;
}

/* The longest prefixed name, its two bars and the end. */
#define STYLE_PROPERTY_ALIAS_CAPACITY 32u

static const StylePropertyEntry *style_property_lookup(const char *name,
                                                       size_t name_length)
{
    char normalized[64];
    if (name_length >= sizeof(normalized)) return NULL;
    size_t written = 0;
    for (size_t at = 0; at < name_length;) {
        if (at + 1 < name_length && name[at] == '/'
            && name[at + 1] == '*') {
            at += 2;
            while (at + 1 < name_length
                   && !(name[at] == '*' && name[at + 1] == '/')) at++;
            if (at + 1 >= name_length) return NULL;
            at += 2;
            if (written == 0 || normalized[written - 1] != ' ') {
                normalized[written++] = ' ';
            }
            continue;
        }
        normalized[written++] =
            (char) tolower((unsigned char) name[at++]);
    }
    while (written > 0 && normalized[written - 1] == ' ') written--;
    name = normalized;
    name_length = written;
    /* Older mobile stylesheets emit prefixed filters and several flexbox generations in
       declaration order. Map the 2012 vendor spellings onto the canonical
       compact flex implementation so the last supported declaration wins,
       without retaining a second layout model. Canonical properties stay on
       the binary-search hot path; only vendor-prefixed names pay this small
       bounded scan. */
    char alias[STYLE_PROPERTY_ALIAS_CAPACITY];
    if (name_length > 4 && name[0] == '-') {
        static const char *const legacy_aliases[][2] = {
            { "-ms-flex", "flex" },
            { "-ms-flex-direction", "flex-direction" },
            { "-ms-flex-wrap", "flex-wrap" },
            { "-ms-flex-positive", "flex-grow" },
            { "-ms-flex-negative", "flex-shrink" },
            { "-ms-flex-preferred-size", "flex-basis" },
            { "-ms-flex-pack", "-webkit-box-pack" },
            { "-ms-flex-align", "-webkit-box-align" },
            { "-ms-flex-item-align", "align-self" },
            { "-ms-flex-order", "order" },
            { "-webkit-margin-start", "margin-inline-start" },
            { "-webkit-margin-end", "margin-inline-end" },
            { "-webkit-margin-before", "margin-block-start" },
            { "-webkit-margin-after", "margin-block-end" },
            { "-webkit-padding-start", "padding-inline-start" },
            { "-webkit-padding-end", "padding-inline-end" },
            { "-webkit-padding-before", "padding-block-start" },
            { "-webkit-padding-after", "padding-block-end" }
        };
        /* These take the prefix and mean the same without it. */
        static const char prefixed[] =
            "|filter|flex|flex-direction|flex-wrap|flex-grow|flex-shrink"
            "|flex-basis|flex-flow|justify-content|align-items|align-self"
            "|align-content|order|transform|transform-origin"
            "|perspective|box-shadow|box-sizing|border-radius"
            "|border-top-left-radius|border-top-right-radius"
            "|border-bottom-left-radius|border-bottom-right-radius"
            "|background-size|background-origin|writing-mode|";
        if (name_length > 8 && name_length < sizeof(alias) + 6u
            && memcmp(name, "-webkit-", 8) == 0) {
            size_t length = name_length - 8u;
            alias[0] = '|';
            memcpy(alias + 1, name + 8, length);
            memcpy(alias + 1u + length, "|", 2);
            if (strstr(prefixed, alias) != NULL) {
                name += 8;
                name_length = length;
            }
        }
        for (size_t at = 0; name[0] == '-'
             && at < sizeof(legacy_aliases) / sizeof(legacy_aliases[0]);
             at++) {
            if (span_equal(name, name_length, legacy_aliases[at][0])) {
                /* Deferred programs store an index into the canonical table,
                   so an alias must not have an entry of its own. */
                name = legacy_aliases[at][1];
                name_length = strlen(name);
                break;
            }
        }
    }
    if (name_length > 13u && (memcmp(name, "-webkit-mask-", 13) == 0
                              || memcmp(name, "-webkit-background-",
                                        name_length < 19u ? name_length : 19u)
                                 == 0)) {
        name += 8;
        name_length -= 8;
    }
    size_t low = 0;
    size_t high = sizeof(style_property_table)
                  / sizeof(style_property_table[0]);
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        const StylePropertyEntry *entry = &style_property_table[mid];
        int order = name_length < entry->name_length ? -1
                    : (name_length > entry->name_length ? 1
                       : memcmp(name, entry->name, name_length));
        if (order == 0) return entry;
        if (order < 0) high = mid;
        else low = mid + 1;
    }
    return NULL;
}

uint16_t style_property_prescan_flags(const char *name, size_t name_length)
{
    if (name == NULL || name_length == 0) return 0;
    if (name_length == 3 && (name[0] | 0x20) == 'a'
        && (name[1] | 0x20) == 'l' && (name[2] | 0x20) == 'l') {
        return STYLE_PRESCAN_PROP_ALL;
    }
    const StylePropertyEntry *entry = style_property_lookup(name, name_length);
    if (entry == NULL) return 0;
    uint16_t flags = STYLE_PRESCAN_PROP_KNOWN;
    const char *canonical = entry->name;
    size_t len = entry->name_length;
    switch (canonical[0]) {
    case 'b':
        if (len >= 10 && memcmp(canonical, "background", 10) == 0) {
            flags |= STYLE_PRESCAN_PROP_DISCOVER;
            if (len == 10 || (len == 16 && memcmp(canonical + 10, "-image", 6) == 0))
                flags |= STYLE_PRESCAN_PROP_IMAGE;
        } else if (len == 10 && memcmp(canonical, "block-size", 10) == 0) {
            flags |= STYLE_PRESCAN_PROP_SVG_SIZE;
        } else if (len == 10 && memcmp(canonical, "box-shadow", 10) == 0) {
            flags |= STYLE_PRESCAN_PROP_BOX_SHADOW;
        } else if (len >= 12 && memcmp(canonical, "border-image", 12) == 0) {
            flags |= STYLE_PRESCAN_PROP_IMAGE;
        } else if (len == 6 && memcmp(canonical, "bottom", 6) == 0) {
            flags |= STYLE_PRESCAN_PROP_SHOWS;
        }
        break;
    case 'c':
        if (len >= 4 && memcmp(canonical, "clip", 4) == 0) {
            flags |= STYLE_PRESCAN_PROP_SHOWS;
        } else if (len == 5 && memcmp(canonical, "color", 5) == 0) {
            flags |= STYLE_PRESCAN_PROP_SVG_INHERIT;
        } else if (len == 7 && memcmp(canonical, "content", 7) == 0) {
            flags |= STYLE_PRESCAN_PROP_DISCOVER | STYLE_PRESCAN_PROP_CONTENT
                | STYLE_PRESCAN_PROP_IMAGE;
        }
        break;
    case 'd':
        if (len == 7 && memcmp(canonical, "display", 7) == 0) {
            flags |= STYLE_PRESCAN_PROP_DISCOVER | STYLE_PRESCAN_PROP_SHOWS;
        } else if (len == 9 && memcmp(canonical, "direction", 9) == 0) {
            flags |= STYLE_PRESCAN_PROP_BIDI;
        }
        break;
    case 'f':
        if (len >= 4 && memcmp(canonical, "font", 4) == 0) {
            flags |= STYLE_PRESCAN_PROP_SVG_INHERIT;
        }
        break;
    case 'h':
        if (len == 6 && memcmp(canonical, "height", 6) == 0) {
            flags |= STYLE_PRESCAN_PROP_SVG_SIZE | STYLE_PRESCAN_PROP_SHOWS;
        }
        break;
    case 'i':
        if (len == 11 && memcmp(canonical, "inline-size", 11) == 0) {
            flags |= STYLE_PRESCAN_PROP_SVG_SIZE;
        } else if (memcmp(canonical, "inset", 5) == 0) {
            flags |= STYLE_PRESCAN_PROP_SHOWS;
        }
        break;
    case 'l':
        if (len >= 10 && memcmp(canonical, "list-style", 10) == 0) {
            flags |= STYLE_PRESCAN_PROP_IMAGE;
        } else if (len == 4) { /* left */
            flags |= STYLE_PRESCAN_PROP_SHOWS;
        }
        break;
    case 'm':
        if (len >= 4 && memcmp(canonical, "mask", 4) == 0) {
            flags |= STYLE_PRESCAN_PROP_DISCOVER | STYLE_PRESCAN_PROP_IMAGE;
        } else if (memcmp(canonical, "max-", 4) == 0) {
            flags |= STYLE_PRESCAN_PROP_SHOWS;
        }
        break;
    case 'o':
        if (len == 7 && memcmp(canonical, "opacity", 7) == 0)
            flags |= STYLE_PRESCAN_PROP_SHOWS;
        break;
    case 'p':
        if (len == 8 && memcmp(canonical, "position", 8) == 0)
            flags |= STYLE_PRESCAN_PROP_SHOWS;
        break;
    case 'r':
        if (len == 5) flags |= STYLE_PRESCAN_PROP_SHOWS; /* right */
        break;
    case 't':
        if (len == 3 || (len == 9 && canonical[1] == 'r')) /* top, transform */
            flags |= STYLE_PRESCAN_PROP_SHOWS;
        break;
    case 'u':
        if (len == 12 && memcmp(canonical, "unicode-bidi", 12) == 0) {
            flags |= STYLE_PRESCAN_PROP_BIDI;
        }
        break;
    case 'v':
        if (len == 10 && memcmp(canonical, "visibility", 10) == 0) {
            flags |= STYLE_PRESCAN_PROP_DISCOVER | STYLE_PRESCAN_PROP_SHOWS;
        }
        break;
    case 'w':
        if (len == 5 && memcmp(canonical, "width", 5) == 0) {
            flags |= STYLE_PRESCAN_PROP_SVG_SIZE | STYLE_PRESCAN_PROP_SHOWS;
        }
        break;
    case '-':
        if (len >= 12 && memcmp(canonical, "-webkit-mask", 12) == 0) {
            flags |= STYLE_PRESCAN_PROP_DISCOVER | STYLE_PRESCAN_PROP_IMAGE;
        }
        break;
    default:
        break;
    }
    return flags;
}

bool style_property_name_is_logical(const char *name, size_t length)
{
    #define LOGICAL_EDGE(prefix) \
        (span_case_equal(name, length, prefix) \
         || (length == sizeof(prefix "-start") - 1u \
             && strncasecmp(name, prefix "-start", length) == 0) \
         || (length == sizeof(prefix "-end") - 1u \
             && strncasecmp(name, prefix "-end", length) == 0))
    return span_case_equal(name, length, "inline-size")
        || span_case_equal(name, length, "block-size")
        || span_case_equal(name, length, "min-inline-size")
        || span_case_equal(name, length, "max-inline-size")
        || span_case_equal(name, length, "min-block-size")
        || span_case_equal(name, length, "max-block-size")
        || LOGICAL_EDGE("margin-inline")
        || LOGICAL_EDGE("padding-inline")
        || LOGICAL_EDGE("margin-block")
        || LOGICAL_EDGE("padding-block")
        || LOGICAL_EDGE("inset-inline")
        || LOGICAL_EDGE("inset-block");
    #undef LOGICAL_EDGE
}

typedef struct {
    size_t declaration_count;
    bool has_variable;
    bool has_logical;
    bool has_font_shorthand;
} StyleDeferredBlockInfo;

static bool style_deferred_block_info(const char *text, size_t length,
                                      StyleDeferredBlockInfo *info)
{
    if (text == NULL || info == NULL) return false;
    info->has_variable = style_find_var(text, length) != text + length;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            trim(&name, &name_length);
            info->has_logical = info->has_logical
                || style_property_name_is_logical(name, name_length);
            info->has_font_shorthand |= span_case_equal(name, name_length, "font");
            if (info->declaration_count == SIZE_MAX) return false;
            info->declaration_count++;
        }
        at = end + (end < length);
    }
    return true;
}

/* One bit for the family of properties `name` belongs to, whose members may
   set the same longhand: a shared bit may be chance, never the reverse. */
static uint64_t style_property_family_bit(const char *name, size_t length)
{
    static const struct { const char *name; char family; } aliases[] = {
        {"top", 'i'}, {"right", 'i'}, {"bottom", 'i'}, {"left", 'i'},
        {"inset", 'i'}, {"gap", 'g'}, {"row-gap", 'g'}, {"column-gap", 'g'},
        {"grid-gap", 'g'}, {"grid-row-gap", 'g'}, {"grid-column-gap", 'g'},
        {"columns", 'c'}, {"column-width", 'c'}, {"column-count", 'c'}
    };
    for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++)
        if (span_case_equal(name, length, aliases[i].name))
            return UINT64_C(1) << ((unsigned) aliases[i].family & 63u);
    if (length > 8u && strncasecmp(name, "-webkit-", 8) == 0) {
        name += 8;
        length -= 8u;
    }
    /* The members of these set no common longhand, or the whole block is
       replayed (`font`). */
    bool whole = (length > 5u && strncasecmp(name, "font-", 5) == 0)
        || (length > 4u && (strncasecmp(name, "min-", 4) == 0
                            || strncasecmp(name, "max-", 4) == 0));
    if (length > 6u && strncasecmp(name + length - 6u, "radius", 6) == 0) {
        name += length - 6u;
        length = 6u;
    }
    unsigned hash = 0;
    for (size_t i = 0; i < length && (whole || name[i] != '-'); i++)
        hash = hash * 31u + ((unsigned char) name[i] | 0x20u);
    return UINT64_C(1) << ((hash ^ hash >> 6 ^ hash >> 12) & 63u);
}

static bool style_all_value_applies(const char *value, size_t length)
{
    return span_case_equal(value, length, "unset")
        || span_case_equal(value, length, "initial")
        || span_case_equal(value, length, "inherit")
        || span_case_equal(value, length, "revert")
        || span_case_equal(value, length, "revert-layer");
}

/* A percentage of the element's own line height. */
bool style_property_of_line_height(const char *name, size_t name_length,
                                   const char *value, size_t value_length)
{
    return span_case_equal(name, name_length, "vertical-align")
        && memchr(value, '%', value_length) != NULL;
}

static bool style_deferred_program_scan(
    const char *text, size_t length, bool block_has_variable,
    bool block_has_logical, bool block_has_font_shorthand,
    StyleDeferredInstruction *instructions,
    size_t instruction_capacity, size_t *instruction_count)
{
    if (text == NULL || instruction_count == NULL) return false;
    size_t count = 0;
    uint64_t deferred_families = 0;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        if (text[at] == '}') {
            at++;
            continue;
        }
        if (text[at] == '{') {
            int depth = 1;
            for (at++; at < length && depth > 0; at++) {
                if (text[at] == '{') depth++;
                else if (text[at] == '}') depth--;
            }
            continue;
        }
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            const char *value = text + colon + 1;
            size_t value_length = end - colon - 1u;
            trim(&name, &name_length);
            trim(&value, &value_length);
            if (name_length == 3 && span_case_equal(name, 3, "all")) {
                /* Nothing before it at its importance is replayed. */
                bool important = declaration_is_important(value, value_length);
                if (instructions != NULL && style_all_value_applies(
                        value, declaration_value_length(value, value_length))) {
                    size_t kept = 0;
                    for (size_t i = 0; i < count; i++)
                        if ((instructions[i].important != 0) != important)
                            instructions[kept++] = instructions[i];
                    count = kept;
                }
            }
            const StylePropertyEntry *entry = style_property_lookup(
                name, name_length);
            /* var() fallback is declaration-block scoped in the compact
               parser: replay the whole block so an invalid later value can
               retain an earlier declaration of the same property. Pure
               em/rem deferral can replay only its affected properties. */
            bool needs_runtime_basis =
                block_has_variable || block_has_logical || block_has_font_shorthand
                || span_case_equal(name, name_length, "font-family")
                || span_case_equal(name, name_length, "font")
                || style_property_of_line_height(name, name_length, value,
                                                 value_length)
                || style_value_uses_element_color(value, value_length)
                || style_find_var(value, value_length)
                    != value + value_length
                || style_value_relative_units(value, value_length) != 0;
            if (!needs_runtime_basis
                && (span_case_equal(name, name_length, "font-size")
                    || span_case_equal(name, name_length, "font"))) {
                needs_runtime_basis =
                    memchr(value, '(', value_length) != NULL;
            }
            /* A later value of a property already deferred still replaces
               it. */
            if (entry != NULL && !needs_runtime_basis
                && deferred_families != 0)
                needs_runtime_basis = (deferred_families
                    & style_property_family_bit(name, name_length)) != 0;
            if (entry != NULL && needs_runtime_basis) {
                deferred_families |= style_property_family_bit(
                    name, name_length);
                size_t value_offset = (size_t) (value - text);
                size_t property_index =
                    (size_t) (entry - style_property_table);
                if (value_offset > UINT32_MAX || value_length > UINT16_MAX
                    || property_index > UINT8_MAX || count >= UINT16_MAX) {
                    return false;
                }
                if (instructions != NULL) {
                    if (count >= instruction_capacity) return false;
                    instructions[count] = (StyleDeferredInstruction) {
                        .value_offset = (uint32_t) value_offset,
                        .value_length = (uint16_t) value_length,
                        .property_index = (uint8_t) property_index,
                        .important =
                            declaration_is_important(value, value_length)
                                ? 1u : 0u
                    };
                }
                count++;
            }
        }
        at = end + (end < length);
    }
    *instruction_count = count;
    return true;
}

bool style_compile_deferred_program(Stylesheet *sheet, const char *text,
                                    size_t length, uint32_t *program_offset,
                                    uint16_t *program_count)
{
    if (sheet == NULL || text == NULL || program_offset == NULL
        || program_count == NULL) return false;
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_DISABLE_COMPILED_DEFERRED") != NULL) return false;
#endif
    _Static_assert(
        sizeof(style_property_table) / sizeof(style_property_table[0])
            <= UINT8_MAX + 1u,
        "deferred property indices must fit in one byte");
    StyleDeferredBlockInfo info = {0};
    if (!style_deferred_block_info(text, length, &info)
        || info.declaration_count > UINT16_MAX
        || sheet->deferred_instruction_count > UINT32_MAX
        || info.declaration_count
            > UINT32_MAX - sheet->deferred_instruction_count) {
        return false;
    }
    size_t offset = sheet->deferred_instruction_count;
    size_t maximum_required = offset + info.declaration_count;
    if (maximum_required > sheet->deferred_instruction_capacity) {
        size_t capacity =
            sheet->deferred_instruction_capacity == 0
                ? 64u : sheet->deferred_instruction_capacity;
        while (capacity < maximum_required) {
            if (capacity > SIZE_MAX / 2u) return false;
            capacity *= 2u;
        }
        if (capacity
            > SIZE_MAX / sizeof(*sheet->deferred_instructions)) {
            return false;
        }
        StyleDeferredInstruction *instructions = budget_realloc(
            sheet->budget, sheet->deferred_instructions,
            capacity * sizeof(*instructions));
        if (instructions == NULL) return false;
        sheet->deferred_instructions = instructions;
        sheet->deferred_instruction_capacity = capacity;
    }
    size_t emitted = 0;
    if (!style_deferred_program_scan(
            text, length, info.has_variable, info.has_logical, info.has_font_shorthand,
            info.declaration_count == 0
                ? NULL : sheet->deferred_instructions + offset,
            info.declaration_count, &emitted)
        || emitted > info.declaration_count) {
        return false;
    }
    size_t required = offset + emitted;
    sheet->deferred_instruction_count = required;
    sheet->deferred_program_bytes =
        required * sizeof(*sheet->deferred_instructions);
    *program_offset = (uint32_t) offset;
    *program_count = (uint16_t) emitted;
    return true;
}

static bool span_has_em_unit(const char *text, size_t length)
{
    for (size_t i = 0; i + 2 <= length; i++) {
        if (tolower((unsigned char) text[i]) == 'e'
            && tolower((unsigned char) text[i + 1]) == 'm') return true;
    }
    return false;
}

static bool declaration_absolute_font_basis(
    Stylesheet *sheet, const char *text, size_t length,
    int important_filter, int *basis, int *important_basis);

static bool style_parse_property_declaration(
    const StylePropertyEntry *entry, StylePropertyParse *parse,
    uint64_t *revert_rule_mask, uint64_t *revert_rule_mask_high);

/* The initial value of a property that is not inherited and whose handler
   does not know the CSS-wide keywords; NULL for the others. */
static const char *style_property_initial(const char *name, size_t length)
{
    static const struct { const char *name, *value; } values[] = {
        {"aspect-ratio", "auto"}, {"background", "none"},
        {"background-attachment", "scroll"},
        {"background-clip", "border-box"}, {"background-color", "transparent"},
        {"background-image", "none"}, {"background-origin", "padding-box"},
        {"background-position", "0 0"}, {"background-repeat", "repeat"},
        {"background-size", "auto"}, {"box-shadow", "none"},
        {"column-count", "auto"}, {"column-width", "auto"},
        {"columns", "auto"}, {"flex-flow", "row nowrap"},
        {"grid-area", "auto"},
        {"grid-auto-columns", "auto"}, {"grid-auto-flow", "row"},
        {"grid-auto-rows", "auto"}, {"grid-column", "auto"},
        {"grid-column-end", "auto"}, {"grid-column-start", "auto"},
        {"grid-row", "auto"}, {"grid-row-end", "auto"},
        {"grid-row-start", "auto"}, {"mask-image", "none"},
        {"object-position", "50% 50%"}, {"outline", "none"},
        {"outline-style", "none"}, {"outline-width", "medium"},
        {"z-index", "auto"}
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        if (strlen(values[i].name) == length
            && memcmp(values[i].name, name, length) == 0)
            return values[i].value;
    /* border-color, border-top-width, border-inline-style, ... */
    if (length > 12u && memcmp(name, "border-image", 12) == 0) return NULL;
    if (length <= 11u || memcmp(name, "border-", 7) != 0) return NULL;
    const char *tail = name + length - 6u;
    return memcmp(tail, "-color", 6) == 0 ? "currentcolor"
        : memcmp(tail, "-width", 6) == 0 ? "medium"
        : memcmp(tail, "-style", 6) == 0 ? "none" : NULL;
}

/* The longhands a declaration of `entry` sets, asked of its own handler by
   parsing a value into scratch state: shorthand expansion stays in one
   place. The value is `parse`'s own, or else the initial one: handlers of
   plain lengths know no `initial`; those take 0. */
static __attribute__((noinline)) bool style_property_affects(
    const StylePropertyEntry *entry, const StylePropertyParse *parse,
    bool own, uint64_t *affected, uint64_t *affected_high,
    uint64_t *affected_inherit, bool *plain_length)
{
    const char *initial = style_property_initial(parse->name,
                                                 parse->name_length);
    const char *const values[2] = {initial != NULL ? initial : "initial", "0"};
    ComputedStyle scratch = *parse->style;
    StylePropertyParse probe = *parse;
    probe.style = &scratch;
    probe.mask = affected;
    probe.mask_high = affected_high;
    probe.inherit_mask = affected_inherit;
    *plain_length = false;
    for (unsigned i = 0; i < (own ? 1u : 2u); i++) {
        if (!own) {
            probe.value = values[i];
            probe.value_length = strlen(values[i]);
        }
        if (!entry->handler(&probe)) return false;
        if ((*affected | *affected_high | *affected_inherit) != 0) {
            *plain_length = i != 0;
            return true;
        }
    }
    return true;
}

/* Whether a property that notes what it sets notes nothing for this value:
   the value is not valid. */
static TILEFINCH_OUT_OF_LINE bool style_property_refuses(
    const StylePropertyEntry *entry, const StylePropertyParse *parse)
{
    for (unsigned own = 1;; own = 0) {
        uint64_t affected[3] = {0};
        bool plain = false;
        bool any = style_property_affects(entry, parse, own != 0,
                                          &affected[0], &affected[1],
                                          &affected[2], &plain)
            && (affected[0] | affected[1] | affected[2]) != 0;
        if (own == 0 || any) return own == 0 && any;
    }
}

/* What the browser's own rules set on some element: `revert` keeps being
   ignored there. */
#define S_REVERT_IGNORED \
    (S_DISPLAY | S_COLOR | S_BACKGROUND | S_FONT_SCALE | S_FONT_FAMILY \
     | S_FONT_WEIGHT | S_FONT_STYLE | S_MARGIN_ALL | S_PADDING_ALL \
     | S_BORDER_ALL | S_BORDER_COLOR | S_VERTICAL_ALIGN | S_TEXT_ALIGN \
     | S_WHITE_SPACE | S_LIST_STYLE | S_BOX_SIZING | S_LINE_HEIGHT)

static bool style_property_handle(const StylePropertyEntry *entry,
                                  const StylePropertyParse *parse);

/* style_property_handle for a value to normalize first: 1 or
   0 for its answer, -1 for any other value. Kept apart for its buffer. */
static __attribute__((noinline)) int style_property_handle_normalized(
    const StylePropertyEntry *entry, const StylePropertyParse *parse)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    size_t room = parse->value_length * 2u + 16u;
    char *normal = room <= sizeof(small)
        ? small : style_long_value(parse->sheet, room);
    if (normal == NULL) return 1;
    if (normal == small) room = sizeof(small);
    StylePropertyParse whole = *parse;
    whole.value = normal;
    whole.value_length = style_normalize_value(
        parse->value, parse->value_length,
        style_property_keeps_case(parse->name, parse->name_length),
        normal, room);
    return whole.value_length == 0 ? -1
        : style_property_handle(entry, &whole);
}

/* Notes that `affected` go back to the browser's own style (S_REVERT_MARK).
   False when they do not all have one kept to go back to. */
static bool style_property_note_revert(const StylePropertyParse *parse,
                                       uint64_t affected,
                                       uint64_t affected_high)
{
    if (affected == 0 && (affected_high & S2_TEXT_DECORATION) != 0)
        affected = S_REVERT_DECORATION;
    else if (affected == 0 || (affected & ~S_REVERTED) != 0) return false;
    if ((*parse->inherit_mask & S_REVERT_MARK) == 0)
        *parse->mask |= *parse->inherit_mask;
    *parse->inherit_mask |= affected | S_REVERT_MARK;
    *parse->mask &= ~affected;
    *parse->mask_high &= ~affected_high;
    return true;
}

bool style_property_known(const char *name, size_t length)
{
    return style_property_lookup(name, length) != NULL;
}

/* Runs a property's handler. `inherit` is answered here for the longhands
   S_INHERIT_COPIED names: they take the parent's value when the declaration
   is applied, unless a later declaration of the block takes the longhand
   back. So are `initial` and `unset` for the handlers of plain lengths. */
static bool style_property_handle(const StylePropertyEntry *entry,
                                  const StylePropertyParse *parse)
{
    const char *value = parse->value;
    size_t length = parse->value_length;
    const StyleResolveScratch *scratch = parse->sheet == NULL
        ? NULL : parse->sheet->resolve_scratch;
    bool keep_case = scratch != NULL && scratch->resolving_property_value
        ? scratch->resolving_keeps_case
        : style_property_keeps_case(parse->name, parse->name_length);
    if (style_value_is_odd(value, length, keep_case)) {
        int handled = style_property_handle_normalized(entry, parse);
        if (handled >= 0) return handled != 0;
    }
    bool inherit = span_case_equal(value, length, "inherit");
    bool revert = span_case_equal(value, length, "revert")
        || span_case_equal(value, length, "revert-layer");
    bool reset = revert || span_case_equal(value, length, "initial")
        || span_case_equal(value, length, "unset");
    StylePropertyParse initial;
    if (reset) {
        const char *text = style_property_initial(parse->name,
                                                  parse->name_length);
        if (text != NULL && !(revert && parse->name[0] == 'b'
                              && parse->name[1] == 'o'
                              && parse->name[2] == 'r')) {
            initial = *parse;
            initial.value = text;
            initial.value_length = strlen(text);
            parse = &initial;
            reset = revert = false;
        }
    }
    if (!inherit && !reset
        && (*parse->inherit_mask & (S_INHERIT_COPIED | S_INHERIT_KEPT
                                    | S_BORDER_COLOR | S_REVERT_MARK)) == 0)
        return entry->handler(parse);
    uint64_t affected = 0, affected_high = 0, affected_inherit = 0;
    bool plain_length = false;
    if (style_property_affects(entry, parse, !inherit && !reset, &affected,
                               &affected_high, &affected_inherit,
                               &plain_length)) {
        /* `unset` inherits these as `inherit` does. */
        if (reset && !revert && affected != 0 && affected_high == 0
            && (affected & ~(S_OVERFLOW_WRAP | S_WORD_BREAK)) == 0
            && span_case_equal(value, length, "unset")) {
            inherit = true;
        }
        /* An invalid value replaces nothing. */
        if (!inherit && !reset
            && (affected | affected_high | affected_inherit) == 0)
            return true;
        if (span_case_equal(value, length, "revert")
            && style_property_note_revert(parse, affected, affected_high))
            return true;
        if (revert && (affected & S_REVERT_IGNORED) == 0
            && (affected | affected_high) != 0) {
            initial = *parse;
            initial.value = "initial";
            initial.value_length = 7;
            parse = &initial;
        }
        if ((*parse->inherit_mask & S_REVERT_MARK) != 0) {
            /* What a later declaration sets or inherits reverts no more. */
            *parse->inherit_mask &= ~(affected
                | ((affected_high & S2_TEXT_DECORATION) != 0
                       ? S_REVERT_DECORATION : 0));
            bool handled = true;
            if (inherit && (affected & ~S_INHERIT_COPIED) == 0
                && affected_high == 0)
                *parse->inherit_mask |= affected;
            else handled = entry->handler(parse);
            *parse->mask |= *parse->inherit_mask & affected;
            return handled;
        }
        *parse->inherit_mask &=
            ~(affected & (S_INHERIT_COPIED | S_INHERIT_KEPT));
        if (inherit && affected == 0
            && affected_high == S2_BORDER_COLOR_ALL) {
            /* The sides set again later keep what they are set to. */
            *parse->mask_high &= ~S2_BORDER_COLOR_ALL;
            *parse->mask |= S_BORDER_COLOR;
            *parse->inherit_mask |= S_BORDER_COLOR;
            return true;
        }
        if ((inherit || (reset && plain_length
                         && (!revert || parse == &initial))) && affected != 0
            && affected_high == 0 && affected_inherit == 0
            && (affected & ~S_INHERIT_COPIED) == 0) {
            if (inherit) {
                *parse->mask |= affected;
                *parse->inherit_mask |= affected;
                return true;
            }
            StylePropertyParse plain = *parse;
            bool inset = (affected & (S_TOP | S_RIGHT | S_BOTTOM | S_LEFT))
                != 0;
            plain.value = inset ? "auto" : "0";
            plain.value_length = inset ? 4u : 1u;
            return entry->handler(&plain);
        }
    }
    return entry->handler(parse);
}

/* As style_parse_property_declaration, for a long value: 1 or 0 for its
   answer, -1 when the value holds no address to shorten. Kept apart for its
   buffer. */
static __attribute__((noinline)) int style_parse_shortened_declaration(
    const StylePropertyEntry *entry, const StylePropertyParse *parse,
    uint64_t *revert_rule_mask, uint64_t *revert_rule_mask_high)
{
    StylePropertyParse whole = *parse;
    struct StyleLongValue *mark =
        whole.sheet == NULL ? NULL : whole.sheet->long_values;
    char *shortened = style_long_value(whole.sheet, whole.value_length);
    int result = shortened == NULL
            || !style_shorten_image_urls(whole.sheet, &whole.value,
                                         &whole.value_length, shortened,
                                         whole.value_length)
        ? -1
        : style_parse_property_declaration(
              entry, &whole, revert_rule_mask, revert_rule_mask_high);
    style_long_values_end(whole.sheet, mark);
    return result;
}

static bool style_parse_property_declaration(
    const StylePropertyEntry *entry, StylePropertyParse *parse,
    uint64_t *revert_rule_mask, uint64_t *revert_rule_mask_high)
{
    if (entry == NULL || parse == NULL) return false;
    if (parse->value_length >= STYLE_IMAGE_SHORTEN_LENGTH) {
        int parsed = style_parse_shortened_declaration(
            entry, parse, revert_rule_mask, revert_rule_mask_high);
        if (parsed >= 0) return parsed != 0;
    }
    bool layer = revert_rule_mask != NULL && span_case_equal(
        parse->value, parse->value_length, "revert-layer");
    if (!layer && !span_case_equal(
            parse->value, parse->value_length, "revert-rule")) {
        StyleResolveScratch *scratch = parse->sheet == NULL
            ? NULL : parse->sheet->resolve_scratch;
        if (scratch != NULL) {
            scratch->resolving_property_value = true;
            scratch->resolving_keeps_case = style_property_keeps_case(
                parse->name, parse->name_length);
        }
        struct StyleLongValue *mark =
            parse->sheet == NULL ? NULL : parse->sheet->long_values;
        bool handled = style_property_handle(entry, parse);
        style_long_values_end(parse->sheet, mark);
        if (scratch != NULL) scratch->resolving_property_value = false;
        if (!handled) return false;
        for (int i = 0; revert_rule_mask != NULL && i < 2; i++) {
            revert_rule_mask[i] &= ~(*parse->mask | *parse->inherit_mask);
            revert_rule_mask_high[i] &= ~*parse->mask_high;
        }
        return true;
    }

    /* `revert-rule` removes this property's declarations from the complete
       qualified rule, rather than supplying a computed value; so does
       `revert-layer`, and the rule then takes what lower layers gave. */
    uint64_t affected = 0;
    uint64_t affected_high = 0;
    uint64_t affected_inherit = 0;
    bool plain_length = false;
    if (!style_property_affects(entry, parse, false, &affected,
                                &affected_high, &affected_inherit,
                                &plain_length))
        return false;

    *parse->mask &= ~affected;
    *parse->mask_high &= ~affected_high;
    *parse->inherit_mask &= ~affected;
    if (revert_rule_mask != NULL) {
        affected |= affected_inherit;
        revert_rule_mask[0] |= affected;
        revert_rule_mask_high[0] |= affected_high;
        revert_rule_mask[1] = layer ? revert_rule_mask[1] | affected
                                    : revert_rule_mask[1] & ~affected;
        revert_rule_mask_high[1] = layer
            ? revert_rule_mask_high[1] | affected_high
            : revert_rule_mask_high[1] & ~affected_high;
    }
    return true;
}

/* `lh` in a font size or a line height is the parent's line height, also
   once the element's own is known, and currentcolor in `color` the parent's
   color. */
static void style_select_property_basis(StyleResolveScratch *scratch,
                                        const StylePropertyEntry *entry,
                                        int own)
{
    if (scratch == NULL) return;
    scratch->color_property =
        span_case_equal(entry->name, entry->name_length, "color");
    if (own == scratch->line_height_parent) return;
    scratch->line_height_basis =
        span_case_equal(entry->name, entry->name_length, "font-size")
            || span_case_equal(entry->name, entry->name_length, "font")
            || span_case_equal(entry->name, entry->name_length, "line-height")
        ? scratch->line_height_parent : own;
}

/* `font_size_possible` false (the text is proven to have no font-size)
   skips the absolute font-basis scan, which would find nothing. */
bool style_apply_deferred_program_basis(
    Stylesheet *sheet, const char *text, size_t length,
    uint32_t program_offset, uint16_t program_count, bool important,
    bool font_size_possible, ComputedStyle *style, uint64_t *mask,
    uint64_t *mask_high, uint64_t *inherit_mask)
{
    if (sheet == NULL || text == NULL || style == NULL || mask == NULL
        || mask_high == NULL || inherit_mask == NULL
        || program_offset > sheet->deferred_instruction_count
        || program_count
            > sheet->deferred_instruction_count - program_offset) {
        return false;
    }
    StyleResolveScratch *scratch = sheet->resolve_scratch;
    bool saved_font_active = scratch->font_resolution_active;
    int saved_font_inherited = scratch->font_resolution_inherited;
    int saved_line_height_basis = scratch->line_height_basis;
    bool saved_color_property = scratch->color_property;
    int font_basis = STYLE_DEFAULT_FONT_PX;
    if (font_size_possible
        && declaration_absolute_font_basis(
            sheet, text, length, important ? 1 : 0, &font_basis, NULL)) {
        scratch->font_resolution_active = true;
        scratch->font_resolution_inherited = font_basis;
    }
    for (size_t i = 0; i < program_count; i++) {
        const StyleDeferredInstruction *instruction =
            &sheet->deferred_instructions[program_offset + i];
        if ((instruction->important != 0) != important) continue;
        if (instruction->property_index
                >= sizeof(style_property_table)
                    / sizeof(style_property_table[0])
            || instruction->value_offset > length
            || instruction->value_length
                > length - instruction->value_offset) {
            scratch->font_resolution_active = saved_font_active;
            scratch->font_resolution_inherited = saved_font_inherited;
            scratch->line_height_basis = saved_line_height_basis;
            scratch->color_property = saved_color_property;
            return false;
        }
        const StylePropertyEntry *entry =
            &style_property_table[instruction->property_index];
        style_select_property_basis(scratch, entry, saved_line_height_basis);
        const char *value = text + instruction->value_offset;
        size_t value_length = instruction->value_length;
        char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
        struct StyleLongValue *mark = sheet->long_values;
        const char unset_value[] = "unset";
        /* An unresolved var(), or one that leaves nothing, makes the
           declaration invalid at computed-value time.  It has already won
           the cascade, so the affected longhands are unset instead of
           exposing an older declaration.
           Route that reset through the ordinary property handler so shorthand
           expansion stays centralized. */
        if (memchr(value, '(', value_length) != NULL
            || memchr(value, '/', value_length) != NULL) {
            /* For this text alone: what the handler resolves again of it is
               in that form already. */
            sheet->resolve_scratch->resolving_property_value = true;
            sheet->resolve_scratch->resolving_keeps_case =
                style_property_keeps_case(entry->name, entry->name_length);
            char *resolved_value = style_resolve_text(sheet, value,
                                                      value_length, small);
            sheet->resolve_scratch->resolving_property_value = false;
            if (resolved_value == NULL
                || resolved_value[strspn(resolved_value, " \t\r\n\f")]
                       == '\0') {
                value = unset_value;
                value_length = sizeof(unset_value) - 1u;
            } else {
                /* Use the expansion just computed. Passing the original var() text made property/shorthand handlers repeat
                   the same ancestor-scoped lookups, often once per component. */
                value = resolved_value;
                value_length = strlen(resolved_value);
            }
        }
        StylePropertyParse parse = {
            .sheet = sheet,
            .name = entry->name,
            .name_length = entry->name_length,
            .value = value,
            .value_length = value_length,
            .style = style,
            .mask = mask,
            .mask_high = mask_high,
            .inherit_mask = inherit_mask,
            .important = important
        };
        int saved_font_basis =
            sheet->resolve_scratch->font_resolution_inherited;
        bool font_sized_property =
            span_case_equal(
                entry->name, entry->name_length, "font-size")
            || span_case_equal(
                entry->name, entry->name_length, "font");
        /*
         * A corrected cascade locks non-font em lengths to this element's
         * final computed font. A relative font-size itself remains relative
         * to the parent, however. Switch basis only around that instruction;
         * switching it for the entire deferred declaration block made an
         * earlier letter-spacing:1em depend on source order when a later
         * font shorthand changed the element font.
         */
        if (font_sized_property
            && sheet->resolve_scratch->font_resolution_locked) {
            sheet->resolve_scratch->font_resolution_inherited =
                sheet->resolve_scratch->font_resolution_parent;
        }
        uint64_t before = *mask, before_high = *mask_high;
        uint64_t before_inherit = *inherit_mask;
        bool handled = style_property_handle(entry, &parse);
        if (handled && value != unset_value && *mask == before
            && *mask_high == before_high && *inherit_mask == before_inherit
            && style_find_var(text + instruction->value_offset,
                              instruction->value_length)
                != text + instruction->value_offset
                   + instruction->value_length
            && style_property_refuses(entry, &parse)) {
            parse.value = unset_value;
            parse.value_length = sizeof(unset_value) - 1u;
            handled = style_property_handle(entry, &parse);
        }
        style_long_values_end(sheet, mark);
        if (!handled) {
            scratch->font_resolution_active = saved_font_active;
            scratch->font_resolution_inherited = saved_font_inherited;
            scratch->line_height_basis = saved_line_height_basis;
            scratch->color_property = saved_color_property;
            return false;
        }
        scratch->font_resolution_inherited = saved_font_basis;
    }
    scratch->font_resolution_active = saved_font_active;
    scratch->font_resolution_inherited = saved_font_inherited;
    scratch->line_height_basis = saved_line_height_basis;
    scratch->color_property = saved_color_property;
    return true;
}

/* Non-font em lengths use the element's computed font size, including when
   font-size appears later in the same declaration block.  Rules are compiled
   once, so discover an absolute winning font-size before parsing the other
   properties rather than making source order observable.  Relative
   font-sizes remain deferred to normal computed-value resolution. */
static bool declaration_absolute_font_basis(
    Stylesheet *sheet, const char *text, size_t length,
    int important_filter, int *basis, int *important_basis)
{
    if (basis == NULL) return false;
    bool found = false;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        size_t end = find_declaration_end(text, length, at);
        size_t colon = at;
        while (colon < end && text[colon] != ':') colon++;
        if (colon < end) {
            const char *name = text + at;
            size_t name_length = colon - at;
            trim(&name, &name_length);
            if (name_length != sizeof("font-size") - 1
                || memcmp(name, "font-size", name_length) != 0) {
                at = end + (end < length);
                continue;
            }
            const char *value = text + colon + 1;
            size_t value_length = end - colon - 1;
            trim(&value, &value_length);
            bool important = declaration_is_important(value, value_length);
            if (important) {
                value_length = declaration_value_length(
                    value, value_length);
                trim(&value, &value_length);
            }
            if ((important_filter < 0
                 || important == (important_filter != 0))
                && memchr(value, '(', value_length) == NULL
                && memchr(value, '%', value_length) == NULL
                && !span_has_em_unit(value, value_length)) {
                uint8_t unit = FONT_SIZE_UNIT_ABSOLUTE;
                uint8_t fraction = 0;
                int pixels = style_parse_font_size(
                    sheet, value, value_length, &unit, &fraction);
                if (pixels >= 0 && unit == FONT_SIZE_UNIT_ABSOLUTE) {
                    int fixed = pixels * 64 + fraction;
                    fixed = style_used_font_size_fixed(fixed);
                    int *result = important && important_basis != NULL
                        ? important_basis : basis;
                    *result = (fixed + 32) / 64;
                    found = true;
                }
            }
        }
        at = end + (end < length);
    }
    return found;
}

typedef struct {
    ComputedStyle *style;
    uint64_t *mask, *mask_high, *inherit_mask;
    uint64_t *revert_rule_mask, *revert_rule_mask_high;
    int absolute_basis;
} StyleDeclarationLane;

/* Both entry points recover and tokenize the same declaration blocks.
   The output lane only changes where the declaration's bits are applied. */
static TILEFINCH_OUT_OF_LINE bool style_parse_declaration_list(
    Stylesheet *sheet, const char *text, size_t length,
    const StyleDeclarationLane *normal, const StyleDeclarationLane *important,
    bool collect_variables, int important_filter)
{
    StyleResolveScratch *scratch = sheet != NULL ? sheet->resolve_scratch : NULL;
    int line_height = scratch != NULL ? scratch->line_height_basis : 0;
    for (size_t at = 0; at < length;) {
        at = skip_css_space_and_comments(text, length, at);
        if (at >= length) break;
        if (text[at] == '}') {
            at++;
            continue;
        }
        if (text[at] == '{') {
            int depth = 1;
            for (at++; at < length && depth > 0; at++) {
                if (text[at] == '{') depth++;
                else if (text[at] == '}') depth--;
            }
            continue;
        }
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
            bool prioritized = declaration_is_important(value, value_length);
            if (prioritized) {
                value_length = declaration_value_length(
                    value, value_length);
                trim(&value, &value_length);
            }
            if (important_filter >= 0
                && prioritized != (important_filter != 0)) {
                at = end + (end < length);
                continue;
            }
            if (collect_variables && name_length > 2
                && name[0] == '-' && name[1] == '-') {
                if (!style_set_variable(
                        sheet, name, name_length, value, value_length))
                    return false;
            } else if (name_length == 3 && span_case_equal(name, 3, "all")
                       && style_all_value_applies(value, value_length)) {
                /* Resets what the block set before it; the reset itself is
                   the declaration's STYLE_DECLARATION_ALL_* baseline. */
                const StyleDeclarationLane *lane =
                    prioritized ? important : normal;
                *lane->mask = *lane->mask_high = *lane->inherit_mask = 0;
                if (lane->revert_rule_mask != NULL) {
                    bool layer = span_case_equal(value, value_length,
                                                 "revert-layer");
                    for (int i = 0; i < 2; i++) {
                        lane->revert_rule_mask[i] = layer ? UINT64_MAX : 0;
                        lane->revert_rule_mask_high[i] = layer
                            ? ~(S2_DIRECTION | S2_UNICODE_BIDI) : 0;
                    }
                }
            } else {
                const StylePropertyEntry *entry = style_property_lookup(
                    name, name_length);
                if (entry != NULL) {
                    const StyleDeclarationLane *lane =
                        prioritized ? important : normal;
                    style_select_property_basis(scratch, entry,
                                                line_height);
                    if (scratch != NULL && lane->absolute_basis > 0) {
                        scratch->font_resolution_active = true;
                        scratch->font_resolution_inherited = lane->absolute_basis;
                    }
                    StylePropertyParse parse = {
                        .sheet = sheet,
                        .name = entry->name,
                        .name_length = entry->name_length,
                        .value = value,
                        .value_length = value_length,
                        .style = lane->style,
                        .mask = lane->mask,
                        .mask_high = lane->mask_high,
                        .inherit_mask = lane->inherit_mask,
                        .important = prioritized,
                    };
                    if (!style_parse_property_declaration(
                            entry, &parse, lane->revert_rule_mask,
                            lane->revert_rule_mask_high)) return false;
                }
            }
        }
        at = end + (end < length);
    }
    return true;
}

/* Inline attributes route normal and important rules into independent cascade
   accumulators without scanning the declaration block twice. */
bool style_parse_declarations_split(Stylesheet *sheet, const char *text,
                                    size_t length,
                                    ComputedStyle *normal_style,
                                    uint64_t *normal_mask,
                                    uint64_t *normal_mask_high,
                                    uint64_t *normal_inherit_mask,
                                    ComputedStyle *important_style,
                                    uint64_t *important_mask,
                                    uint64_t *important_mask_high,
                                    uint64_t *important_inherit_mask,
                                    uint64_t *normal_revert_rule_mask,
                                    uint64_t *normal_revert_rule_mask_high,
                                    uint64_t *important_revert_rule_mask,
                                    uint64_t *important_revert_rule_mask_high)
{
    StyleDeclarationLane normal = {
        normal_style, normal_mask, normal_mask_high, normal_inherit_mask,
        normal_revert_rule_mask, normal_revert_rule_mask_high, 0,
    };
    StyleDeclarationLane important = {
        important_style, important_mask, important_mask_high,
        important_inherit_mask, important_revert_rule_mask,
        important_revert_rule_mask_high, 0,
    };
    /* Only absolute literal sizes participate, so the last match in each
       priority can be found in the same scan without resolving variables. */
    (void) declaration_absolute_font_basis(
        sheet, text, length, -1, &normal.absolute_basis, &important.absolute_basis);
    StyleResolveScratch saved_scratch;
    const bool restore_scratch = sheet != NULL && sheet->resolve_scratch != NULL;
    if (restore_scratch) saved_scratch = *sheet->resolve_scratch;
    bool ok = style_parse_declaration_list(
        sheet, text, length, &normal, &important, false, -1);
    if (restore_scratch) *sheet->resolve_scratch = saved_scratch;
    return ok;
}

bool style_parse_declarations(Stylesheet *sheet, const char *text,
                               size_t length, ComputedStyle *style,
                               uint64_t *mask, uint64_t *mask_high,
                               uint64_t *inherit_mask,
                               bool collect_variables,
                               int important_filter,
                               uint64_t *revert_rule_mask,
                               uint64_t *revert_rule_mask_high)
{
    uint64_t local_inherit = 0;
    if (inherit_mask == NULL) inherit_mask = &local_inherit;
    StyleResolveScratch saved_scratch;
    bool restore_scratch = sheet != NULL && sheet->resolve_scratch != NULL;
    int font_basis = STYLE_DEFAULT_FONT_PX;
    bool have_font_basis = declaration_absolute_font_basis(
        sheet, text, length, important_filter, &font_basis, NULL);
    if (restore_scratch) {
        saved_scratch = *sheet->resolve_scratch;
        if (have_font_basis) {
            sheet->resolve_scratch->font_resolution_active = true;
            sheet->resolve_scratch->font_resolution_inherited = font_basis;
        }
    }
    const StyleDeclarationLane lane = {
        style, mask, mask_high, inherit_mask,
        revert_rule_mask, revert_rule_mask_high, 0,
    };
    bool ok = style_parse_declaration_list(
        sheet, text, length, &lane, &lane, collect_variables, important_filter);
    if (restore_scratch) *sheet->resolve_scratch = saved_scratch;
    return ok;
}
