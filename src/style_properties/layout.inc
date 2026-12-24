static bool parse_sizing_dimension_length(
    Stylesheet *sheet, const char *text, size_t length,
    StyleLength *value, bool *percent, int *em_thousandths);

/* The keywords that give a property that is not inherited its initial value. */
static bool style_reset_keyword(const char *value, size_t length)
{
    return span_case_equal(value, length, "initial")
        || span_case_equal(value, length, "unset")
        || span_case_equal(value, length, "revert")
        || span_case_equal(value, length, "revert-layer");
}

static bool style_property_grid_template_columns(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
        if (style_reset_keyword(value, value_length)) {
            computed_style_set_grid_column_count(style, 0);
            computed_style_set_grid_auto_fill(style, false);
            computed_style_set_grid_subgrid_columns(style, false);
            computed_style_set_grid_column_template_id(style, 0);
            style->grid_min_column_width = 0;
            *mask |= S_GRID_COLUMNS;
        } else if (style_parse_grid_columns(
                       sheet, value, value_length, style)) {
            *mask |= S_GRID_COLUMNS;
        }
    
    return true;
}

static bool style_property_grid_template_areas(
    const StylePropertyParse *parse)
{
    if (style_reset_keyword(parse->value, parse->value_length)) {
        computed_style_set_grid_template_area_id(parse->style, 0);
        *parse->mask_high |= S2_GRID_TEMPLATE_AREAS;
    } else if (style_parse_grid_template_areas(
                   parse->sheet, parse->value, parse->value_length,
                   parse->style)) {
        *parse->mask_high |= S2_GRID_TEMPLATE_AREAS;
    }
    return true;
}

static bool style_property_writing_mode(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    if (strcmp(resolved, "inherit") == 0
        || strcmp(resolved, "unset") == 0
        || strcmp(resolved, "revert") == 0
        || strcmp(resolved, "revert-layer") == 0) return true;
    unsigned mode = STYLE_WRITING_HORIZONTAL_TB;
    if (strcmp(resolved, "vertical-rl") == 0
        || strcmp(resolved, "sideways-rl") == 0) {
        mode = STYLE_WRITING_VERTICAL_RL;
    } else if (strcmp(resolved, "vertical-lr") == 0
               || strcmp(resolved, "sideways-lr") == 0) {
        mode = STYLE_WRITING_VERTICAL_LR;
    } else if (strcmp(resolved, "horizontal-tb") != 0
               && strcmp(resolved, "initial") != 0) {
        return true;
    }
    parse->style->filter_code = (uint8_t) (
        (parse->style->filter_code & ~STYLE_WRITING_MODE_MASK)
        | ((mode << STYLE_WRITING_MODE_SHIFT)
           & STYLE_WRITING_MODE_MASK));
    *parse->mask_high |= S2_WRITING_MODE;
    return true;
}

static bool style_property_direction(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) return true;
    if (strcmp(resolved, "inherit") == 0
        || strcmp(resolved, "unset") == 0
        || strcmp(resolved, "revert") == 0
        || strcmp(resolved, "revert-layer") == 0) return true;
    bool rtl = strcmp(resolved, "rtl") == 0;
    if (rtl) {
        parse->style->filter_code |= STYLE_DIRECTION_RTL;
    } else if (strcmp(resolved, "ltr") == 0
               || strcmp(resolved, "initial") == 0) {
        parse->style->filter_code &= (uint8_t) ~STYLE_DIRECTION_RTL;
    } else {
        return true;
    }
    *parse->mask_high |= S2_DIRECTION;
    /* Only an RTL direction can reorder text without RTL codepoints; the
       document's own text scan flags pages that have any. */
    if (rtl) parse->sheet->has_bidi_declarations = true;
    return true;
}

static bool style_property_unicode_bidi(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) return true;
    StyleUnicodeBidi value = STYLE_UNICODE_BIDI_NORMAL;
    if (strcmp(resolved, "embed") == 0) {
        value = STYLE_UNICODE_BIDI_EMBED;
    } else if (strcmp(resolved, "isolate") == 0) {
        value = STYLE_UNICODE_BIDI_ISOLATE;
    } else if (strcmp(resolved, "bidi-override") == 0) {
        value = STYLE_UNICODE_BIDI_OVERRIDE;
    } else if (strcmp(resolved, "isolate-override") == 0) {
        value = STYLE_UNICODE_BIDI_ISOLATE_OVERRIDE;
    } else if (strcmp(resolved, "plaintext") == 0) {
        value = STYLE_UNICODE_BIDI_PLAINTEXT;
    } else if (strcmp(resolved, "normal") != 0
               && strcmp(resolved, "initial") != 0
               && strcmp(resolved, "unset") != 0) {
        return true;
    }
    parse->style->unicode_bidi = value;
    *parse->mask_high |= S2_UNICODE_BIDI;
    /* Embedding, isolation and plaintext are no-ops on text without RTL
       codepoints or an RTL direction, both of which are flagged elsewhere.
       Overrides stay flagged conservatively. */
    if (value == STYLE_UNICODE_BIDI_OVERRIDE
        || value == STYLE_UNICODE_BIDI_ISOLATE_OVERRIDE)
        parse->sheet->has_bidi_declarations = true;
    return true;
}

static bool style_property_grid_auto_flow(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    bool column = false;
    bool dense = false;
    bool axis_seen = false;
    for (char *token = strtok(resolved, " \t\r\n");
         token != NULL; token = strtok(NULL, " \t\r\n")) {
        if (strcmp(token, "row") == 0 || strcmp(token, "column") == 0) {
            if (axis_seen) return true;
            axis_seen = true;
            column = token[0] == 'c';
        } else if (strcmp(token, "dense") == 0) {
            if (dense) return true;
            dense = true;
        } else {
            return true;
        }
    }
    parse->style->containing_block_reserved =
        (uint8_t) ((column ? STYLE_GRID_AUTO_FLOW_COLUMN : 0)
                   | (dense ? STYLE_GRID_AUTO_FLOW_DENSE : 0));
    *parse->mask_high |= S2_GRID_AUTO_FLOW;
    return true;
}

static bool style_parse_grid_auto_track_text(
    const Stylesheet *sheet, const char *text, size_t length,
    uint16_t *track_value, uint16_t *track_type)
{
    if (sheet == NULL || text == NULL
        || track_value == NULL || track_type == NULL) return false;
    uint8_t parsed_type = GRID_TRACK_AUTO;
    unsigned parsed_value = 0;
    unsigned minimum = 0;
    if (!style_parse_grid_track(
            sheet, text, length, &parsed_type, &parsed_value, &minimum)
        || (minimum != 0
            && !(parsed_type == GRID_TRACK_FIXED
                 && minimum == parsed_value))) {
        return false;
    }
    if (parsed_value > UINT16_MAX) parsed_value = UINT16_MAX;
    *track_type = parsed_type;
    *track_value = (uint16_t) parsed_value;
    return true;
}

/* grid-auto-rows/columns: a <track-size>+ list. ComputedStyle stores two
   tracks (the second packed into `second` by grid_auto_second_pack(),
   which implicit tracks alternate with the first). A longer list, a list
   holding any invalid track, and a second track the packing cannot hold
   (fit-content(), or a value over 14 bits) are rejected rather than
   truncated. */
static bool style_parse_grid_auto_tracks(
    const StylePropertyParse *parse, uint16_t *track_value,
    uint16_t *track_type, uint16_t *second)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    *second = 0;
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return false;
    }
    size_t length = strlen(resolved);
    size_t cursor = 0, at = 0, end = 0;
    if (!style_next_top_level_token(resolved, length, &cursor, &at, &end)
        || !style_parse_grid_auto_track_text(
               parse->sheet, resolved + at, end - at, track_value,
               track_type)) return false;
    if (!style_next_top_level_token(resolved, length, &cursor, &at, &end))
        return true;
    uint16_t second_type = 0;
    uint16_t second_value = 0;
    if (!style_parse_grid_auto_track_text(
            parse->sheet, resolved + at, end - at, &second_value,
            &second_type)
        || style_next_top_level_token(resolved, length, &cursor, &at, &end))
        return false;
    return grid_auto_second_pack((uint8_t) second_type, second_value, second);
}

static bool style_property_grid_auto_columns(
    const StylePropertyParse *parse)
{
    uint16_t type = 0, value = 0, second = 0;
    if (style_parse_grid_auto_tracks(
            parse, &value, &type, &second)) {
        parse->style->grid_auto_column_type = type;
        parse->style->grid_auto_column_value = value;
        parse->style->grid_auto_column_second = second;
        *parse->mask_high |= S2_GRID_AUTO_COLUMNS;
    }
    return true;
}

static bool style_property_grid_auto_rows(const StylePropertyParse *parse)
{
    uint16_t type = 0, value = 0, second = 0;
    if (style_parse_grid_auto_tracks(
            parse, &value, &type, &second)) {
        parse->style->grid_auto_row_type = type;
        parse->style->grid_auto_row_value = value;
        parse->style->grid_auto_row_second = second;
        *parse->mask_high |= S2_GRID_AUTO_ROWS;
    }
    return true;
}

static bool style_property_grid_template_rows(
    const StylePropertyParse *parse)
{
    if (style_reset_keyword(parse->value, parse->value_length)) {
        computed_style_set_grid_subgrid_rows(parse->style, false);
        computed_style_set_grid_row_template_id(parse->style, 0);
        *parse->mask_high |= S2_GRID_UNIFORM_ROWS;
    } else if (style_parse_grid_rows(
                   parse->sheet, parse->value, parse->value_length,
                   parse->style)) {
        *parse->mask_high |= S2_GRID_UNIFORM_ROWS;
    }
    return true;
}

/* The value's top-level `/`, or its length. */
static size_t grid_shorthand_slash(const char *text, size_t length)
{
    size_t cursor = 0, start = 0, end = 0;
    return style_next_top_level(text, length, '/', &cursor, &start, &end)
        && cursor <= length ? cursor - 1u : length;
}

/* grid-template's `[names]? "areas" <size>? [names]?` rows: the strings go
   to `areas`, the rest to `rows`, where a row without a size is auto. */
__attribute__((noinline))
static bool grid_split_area_rows(const char *text, size_t length,
                                 char *areas, char *rows, size_t capacity)
{
    size_t area_used = 0, row_used = 0, cursor = 0, at = 0, end = 0;
    bool sized = true;
    if (capacity < length + 8u) return false;
    while (style_next_top_level_token(text, length, &cursor, &at, &end)) {
        /* A line name list can hold spaces. */
        if (text[at] == '[') {
            while (end < length && text[end - 1u] != ']') end++;
            if (text[end - 1u] != ']') return false;
            cursor = end;
        }
        bool string = text[at] == '"' || text[at] == '\'';
        if (string) {
            /* Strings need no space between them or before a size. */
            size_t close = at + 1u;
            while (close < end && text[close] != text[at]) close++;
            if (close >= end) return false;
            cursor = end = close + 1u;
            if (area_used + 2u + end - at > capacity) return false;
            areas[area_used++] = ' ';
            memcpy(areas + area_used, text + at, end - at);
            area_used += end - at;
        }
        if (!sized && (string || text[at] == '[')) {
            if (row_used + 6u + length - at >= capacity) return false;
            memcpy(rows + row_used, " auto", 5);
            row_used += 5u;
            sized = true;
        }
        if (string) {
            sized = false;
            continue;
        }
        if (text[at] != '[') {
            if (sized) return false;
            sized = true;
        }
        rows[row_used++] = ' ';
        memcpy(rows + row_used, text + at, end - at);
        row_used += end - at;
    }
    if (!sized) {
        if (row_used + 6u > capacity) return false;
        memcpy(rows + row_used, " auto", 5);
        row_used += 5u;
    }
    areas[area_used] = rows[row_used] = '\0';
    return area_used != 0;
}

/* Fills `style` from a grid-template value: none, rows / columns, or area
   strings with row sizes and optional columns. */
__attribute__((noinline))
static bool grid_parse_template(Stylesheet *sheet, const char *text,
                                size_t length, ComputedStyle *style)
{
    trim(&text, &length);
    size_t slash = grid_shorthand_slash(text, length);
    bool strings = memchr(text, '"', slash) != NULL
        || memchr(text, '\'', slash) != NULL;
    computed_style_set_grid_template_area_id(style, 0);
    if (span_case_equal(text, length, "none"))
        return style_parse_grid_rows(sheet, "none", 4, style)
            && style_parse_grid_columns(sheet, "none", 4, style);
    if (strings) {
        char areas[STYLE_CUSTOM_RESOLVED_CAPACITY];
        char rows[STYLE_CUSTOM_RESOLVED_CAPACITY];
        if (!grid_split_area_rows(text, slash, areas, rows, sizeof(areas))
            || !style_parse_grid_template_areas(
                   sheet, areas, strlen(areas), style)
            || !style_parse_grid_rows(sheet, rows, strlen(rows), style))
            return false;
        return slash == length
            ? style_parse_grid_columns(sheet, "none", 4, style)
            : style_parse_grid_columns(sheet, text + slash + 1u,
                                       length - slash - 1u, style);
    }
    return slash != length
        && style_parse_grid_rows(sheet, text, slash, style)
        && style_parse_grid_columns(sheet, text + slash + 1u,
                                    length - slash - 1u, style);
}

static void grid_template_commit(const StylePropertyParse *parse,
                                 const ComputedStyle *candidate)
{
    *parse->style = *candidate;
    *parse->mask |= S_GRID_COLUMNS;
    *parse->mask_high |= S2_GRID_UNIFORM_ROWS | S2_GRID_TEMPLATE_AREAS;
}

static bool style_property_grid_template(const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    size_t length = strlen(resolved);
    const char *text = resolved;
    trim(&text, &length);
    if (style_reset_keyword(text, length)) {
        text = "none";
        length = 4;
    }
    ComputedStyle candidate = *parse->style;
    if (grid_parse_template(parse->sheet, text, length, &candidate))
        grid_template_commit(parse, &candidate);
    return true;
}

/* `auto-flow dense? <track-size>*` on one side of the grid shorthand's
   slash; false if the side is not that. */
static bool grid_parse_auto_flow(const StylePropertyParse *parse,
                                 const char *text, size_t length,
                                 bool column, ComputedStyle *style)
{
    size_t cursor = 0, at = 0, end = 0, tracks = 0;
    bool flow = false, dense = false;
    while (style_next_top_level_token(text, length, &cursor, &at, &end)) {
        if (!flow && span_case_equal(text + at, end - at, "auto-flow"))
            flow = true;
        else if (!dense && span_case_equal(text + at, end - at, "dense"))
            dense = true;
        else {
            tracks = at;
            break;
        }
    }
    if (!flow) return false;
    if (tracks != 0) {
        uint64_t mask = 0, mask_high = 0;
        StylePropertyParse part = *parse;
        part.value = text + tracks;
        part.value_length = length - tracks;
        part.style = style;
        part.mask = &mask;
        part.mask_high = &mask_high;
        (void) (column ? style_property_grid_auto_columns(&part)
                       : style_property_grid_auto_rows(&part));
        if (mask_high == 0) return false;
    }
    style->containing_block_reserved =
        (uint8_t) ((column ? STYLE_GRID_AUTO_FLOW_COLUMN : 0)
                   | (dense ? STYLE_GRID_AUTO_FLOW_DENSE : 0));
    return true;
}

static bool style_property_grid(const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    size_t length = strlen(resolved);
    const char *text = resolved;
    trim(&text, &length);
    if (style_reset_keyword(text, length)) {
        text = "none";
        length = 4;
    }
    ComputedStyle candidate = *parse->style;
    candidate.containing_block_reserved = 0;
    candidate.grid_auto_column_type = candidate.grid_auto_row_type =
        GRID_TRACK_AUTO;
    candidate.grid_auto_column_value = candidate.grid_auto_row_value = 0;
    candidate.grid_auto_column_second = candidate.grid_auto_row_second = 0;
    if (!grid_parse_template(parse->sheet, text, length, &candidate)) {
        size_t slash = grid_shorthand_slash(text, length);
        if (slash == length) return true;
        const char *after = text + slash + 1u;
        size_t after_length = length - slash - 1u;
        computed_style_set_grid_template_area_id(&candidate, 0);
        if (grid_parse_auto_flow(parse, text, slash, false, &candidate)) {
            if (!style_parse_grid_rows(parse->sheet, "none", 4, &candidate)
                || !style_parse_grid_columns(parse->sheet, after,
                                             after_length, &candidate))
                return true;
        } else if (!grid_parse_auto_flow(parse, after, after_length, true,
                                         &candidate)
                   || !style_parse_grid_columns(parse->sheet, "none", 4,
                                                &candidate)
                   || !style_parse_grid_rows(parse->sheet, text, slash,
                                             &candidate)) return true;
    }
    grid_template_commit(parse, &candidate);
    *parse->mask_high |= S2_GRID_AUTO_FLOW | S2_GRID_AUTO_COLUMNS
        | S2_GRID_AUTO_ROWS;
    return true;
}

static bool style_property_grid_area(const StylePropertyParse *parse)
{
    if (style_reset_keyword(parse->value, parse->value_length)) {
        memset(parse->style->grid_placement, 0,
               sizeof(parse->style->grid_placement));
        parse->style->grid_columns = (int) (
            (uint32_t) parse->style->grid_columns
            & ~COMPUTED_GRID_NAMED_LINE_MASK);
        *parse->mask_high |= S2_GRID_AREA_NAME
            | S2_GRID_ROW_START | S2_GRID_ROW_END | S2_GRID_ROW_SPAN
            | S2_GRID_COLUMN_START | S2_GRID_COLUMN_END
            | S2_GRID_COLUMN_SPAN;
        return true;
    }
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) {
        return true;
    }
    char *parts[4] = {resolved, NULL, NULL, NULL};
    size_t part_count = 1;
    for (char *at = resolved; *at != '\0'; at++) {
        if (*at != '/') continue;
        if (part_count >= 4) return true;
        *at = '\0';
        parts[part_count++] = at + 1;
    }
    int lines[4] = {0};
    int spans[4] = {0};
    if (part_count == 1
        && !style_parse_grid_line(parse->sheet, parts[0],
                                  strlen(parts[0]),
                                  &lines[0], &spans[0])) {
        if (!style_parse_grid_area_name(
                parse->sheet, parts[0], strlen(parts[0]), parse->style)) {
            return true;
        }
        *parse->mask_high |= S2_GRID_AREA_NAME
            | S2_GRID_ROW_START | S2_GRID_ROW_END | S2_GRID_ROW_SPAN
            | S2_GRID_COLUMN_START | S2_GRID_COLUMN_END
            | S2_GRID_COLUMN_SPAN;
        return true;
    }
    uint8_t names[4] = {0};
    for (size_t part = 0; part < part_count; part++) {
        if (!style_parse_grid_line_or_name(
                parse->sheet, parts[part], strlen(parts[part]),
                &lines[part], &spans[part], &names[part])) {
            return true;
        }
    }
    /*
     * grid-area expands in row-start / column-start / row-end / column-end
     * order. Missing components follow the CSS shorthand's auto fallback.
     */
    computed_style_set_grid_row_start(
        parse->style, lines[0] != 0
            ? computed_style_encode_grid_line(lines[0]) : 0);
    computed_style_set_grid_column_start(
        parse->style,
        part_count > 1 && lines[1] != 0
            ? computed_style_encode_grid_line(lines[1]) : 0);
    computed_style_set_grid_row_end(
        parse->style,
        part_count > 2 && lines[2] != 0
            ? computed_style_encode_grid_line(lines[2]) : 0);
    computed_style_set_grid_column_end(
        parse->style,
        part_count > 3 && lines[3] != 0
            ? computed_style_encode_grid_line(lines[3]) : 0);
    computed_style_set_grid_row_span(
        parse->style, spans[0] > 0 ? (unsigned) spans[0]
        : (part_count > 2 && spans[2] > 0 ? (unsigned) spans[2] : 0));
    computed_style_set_grid_column_span(
        parse->style, part_count > 1 && spans[1] > 0
        ? (unsigned) spans[1]
        : (part_count > 3 && spans[3] > 0 ? (unsigned) spans[3] : 0));
    computed_style_set_grid_row_start_name(parse->style, names[0]);
    computed_style_set_grid_column_start_name(
        parse->style, part_count > 1 ? names[1] : 0);
    computed_style_set_grid_row_end_name(
        parse->style, part_count > 2 ? names[2] : 0);
    computed_style_set_grid_column_end_name(
        parse->style, part_count > 3 ? names[3] : 0);
    *parse->mask_high |= S2_GRID_ROW_START | S2_GRID_ROW_END
                         | S2_GRID_ROW_SPAN | S2_GRID_COLUMN_START
                         | S2_GRID_COLUMN_END | S2_GRID_COLUMN_SPAN;
    return true;
}

static bool style_property_grid_column(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
            char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            char *slash = strchr(resolved, '/');
            int start_line = 0, end_line = 0;
            int start_span = 0, end_span = 0;
            uint8_t start_name = 0, end_name = 0;
            bool parsed = slash == NULL
                ? style_parse_grid_line_or_name(
                      sheet, resolved, strlen(resolved),
                      &start_line, &start_span, &start_name)
                : (style_parse_grid_line_or_name(
                       sheet, resolved, (size_t) (slash - resolved),
                       &start_line, &start_span, &start_name)
                   && style_parse_grid_line_or_name(
                          sheet, slash + 1, strlen(slash + 1),
                          &end_line, &end_span, &end_name));
            /* A lone <custom-ident> also names the end edge (CSS Grid
               8.4): `grid-column: title` is title / title. */
            if (parsed && slash == NULL && start_name != 0) {
                end_name = start_name;
            }
            if (parsed) {
                computed_style_set_grid_column_start(
                    style, start_line != 0
                        ? computed_style_encode_grid_line(start_line) : 0);
                computed_style_set_grid_column_end(
                    style, end_line != 0
                        ? computed_style_encode_grid_line(end_line) : 0);
                int span = end_span != 0 ? end_span : start_span;
                computed_style_set_grid_column_span(
                    style, span > 0 ? (unsigned) span : 0);
                computed_style_set_grid_column_start_name(
                    style, start_name);
                computed_style_set_grid_column_end_name(style, end_name);
                *mask_high |= S2_GRID_COLUMN_START
                              | S2_GRID_COLUMN_END
                              | S2_GRID_COLUMN_SPAN;
            }
        }
    
    return true;
}

static bool style_property_grid_column_start(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
            int line = 0, span = 0;
        uint8_t name = 0;
        if (style_parse_grid_line_or_name(
                sheet, value, value_length, &line, &span, &name)) {
            computed_style_set_grid_column_start(
                style, line != 0
                    ? computed_style_encode_grid_line(line) : 0);
            computed_style_set_grid_column_start_name(style, name);
            *mask_high |= S2_GRID_COLUMN_START;
            if (span > 0) {
                computed_style_set_grid_column_span(
                    style, (unsigned) span);
                *mask_high |= S2_GRID_COLUMN_SPAN;
            }
        }
    
    return true;
}

static bool style_property_grid_column_end(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
            int line = 0, span = 0;
        uint8_t name = 0;
        if (style_parse_grid_line_or_name(
                sheet, value, value_length, &line, &span, &name)) {
            computed_style_set_grid_column_end(
                style, line != 0
                    ? computed_style_encode_grid_line(line) : 0);
            computed_style_set_grid_column_end_name(style, name);
            *mask_high |= S2_GRID_COLUMN_END;
            if (span > 0) {
                computed_style_set_grid_column_span(
                    style, (unsigned) span);
                *mask_high |= S2_GRID_COLUMN_SPAN;
            }
        }
    
    return true;
}

static bool style_property_grid_row(const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)) {
        char *slash = strchr(resolved, '/');
        int start_line = 0, end_line = 0;
        int start_span = 0, end_span = 0;
        uint8_t start_name = 0, end_name = 0;
        bool parsed = slash == NULL
            ? style_parse_grid_line_or_name(
                  parse->sheet, resolved, strlen(resolved),
                  &start_line, &start_span, &start_name)
            : (style_parse_grid_line_or_name(
                   parse->sheet, resolved, (size_t) (slash - resolved),
                   &start_line, &start_span, &start_name)
               && style_parse_grid_line_or_name(
                      parse->sheet, slash + 1, strlen(slash + 1),
                      &end_line, &end_span, &end_name));
        if (parsed && slash == NULL && start_name != 0) {
            end_name = start_name;
        }
        if (parsed) {
            computed_style_set_grid_row_start(
                parse->style,
                start_line != 0
                    ? computed_style_encode_grid_line(start_line) : 0);
            computed_style_set_grid_row_end(
                parse->style,
                end_line != 0
                    ? computed_style_encode_grid_line(end_line) : 0);
            int span = end_span != 0 ? end_span : start_span;
            computed_style_set_grid_row_span(
                parse->style, span > 0 ? (unsigned) span : 0);
            computed_style_set_grid_row_start_name(
                parse->style, start_name);
            computed_style_set_grid_row_end_name(
                parse->style, end_name);
            *parse->mask_high |= S2_GRID_ROW_START
                                 | S2_GRID_ROW_END
                                 | S2_GRID_ROW_SPAN;
        }
    }
    return true;
}

static bool style_property_grid_row_start(const StylePropertyParse *parse)
{
    int line = 0, span = 0;
    uint8_t name = 0;
    if (style_parse_grid_line_or_name(
            parse->sheet, parse->value, parse->value_length,
            &line, &span, &name)) {
        computed_style_set_grid_row_start(
            parse->style, line != 0
                ? computed_style_encode_grid_line(line) : 0);
        computed_style_set_grid_row_start_name(parse->style, name);
        *parse->mask_high |= S2_GRID_ROW_START;
        if (span > 0) {
            computed_style_set_grid_row_span(
                parse->style, (unsigned) span);
            *parse->mask_high |= S2_GRID_ROW_SPAN;
        }
    }
    return true;
}

static bool style_property_grid_row_end(const StylePropertyParse *parse)
{
    int line = 0, span = 0;
    uint8_t name = 0;
    if (style_parse_grid_line_or_name(
            parse->sheet, parse->value, parse->value_length,
            &line, &span, &name)) {
        computed_style_set_grid_row_end(
            parse->style,
            line != 0 ? computed_style_encode_grid_line(line) : 0);
        computed_style_set_grid_row_end_name(parse->style, name);
        *parse->mask_high |= S2_GRID_ROW_END;
        if (span > 0) {
            computed_style_set_grid_row_span(
                parse->style, (unsigned) span);
            *parse->mask_high |= S2_GRID_ROW_SPAN;
        }
    }
    return true;
}

static bool style_property_flex_direction(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved, sizeof(resolved), 0)) {
            bool reverse = strstr(resolved, "reverse") != NULL;
            style->flex_direction = strstr(resolved, "column") != NULL
                ? (reverse ? FLEX_COLUMN_REVERSE : FLEX_COLUMN)
                : (reverse ? FLEX_ROW_REVERSE : FLEX_ROW);
            *mask |= S_FLEX_DIRECTION;
        }
    
    return true;
}

static bool style_property_flex_flow(const StylePropertyParse *parse)
{
    /* <'flex-direction'> || <'flex-wrap'> in either order.  Responsive skins
       can linearize infoboxes with flex-flow:column nowrap, so the shorthand
       carries real layout on live article pages. */
    Stylesheet *sheet = parse->sheet;
    ComputedStyle *style = parse->style;
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) {
        return true;
    }
    const char *at = resolved;
    while (*at != '\0') {
        while (*at == ' ' || *at == '\t') at++;
        if (*at == '\0') break;
        const char *end = at;
        while (*end != '\0' && *end != ' ' && *end != '\t') end++;
        size_t length = (size_t) (end - at);
        if (span_case_equal(at, length, "row")
            || span_case_equal(at, length, "row-reverse")
            || span_case_equal(at, length, "column")
            || span_case_equal(at, length, "column-reverse")) {
            bool column = length >= 6 && strncasecmp(at, "column", 6) == 0;
            bool reverse = length > 7
                           && strncasecmp(at + length - 7, "reverse", 7) == 0;
            style->flex_direction = column
                ? (reverse ? FLEX_COLUMN_REVERSE : FLEX_COLUMN)
                : (reverse ? FLEX_ROW_REVERSE : FLEX_ROW);
            *parse->mask |= S_FLEX_DIRECTION;
        } else if (span_case_equal(at, length, "nowrap")
                   || span_case_equal(at, length, "wrap")
                   || span_case_equal(at, length, "wrap-reverse")) {
            style->flex_wrap = !span_case_equal(at, length, "nowrap");
            style->flex_wrap_reverse =
                span_case_equal(at, length, "wrap-reverse");
            *parse->mask |= S_FLEX_WRAP;
        }
        at = end;
    }
    return true;
}

static bool style_property_flex_wrap(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            bool nowrap = strcmp(resolved, "nowrap") == 0
                || style_reset_keyword(resolved, strlen(resolved));
            bool wrap = strcmp(resolved, "wrap") == 0;
            bool reverse = strcmp(resolved, "wrap-reverse") == 0;
            if (nowrap || wrap || reverse) {
                style->flex_wrap = !nowrap;
                style->flex_wrap_reverse = reverse;
                *mask |= S_FLEX_WRAP;
            }
        }
    
    return true;
}

static bool style_property_flex_grow(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_MATH_SOURCE_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            if (style_reset_keyword(resolved, strlen(resolved)))
                memcpy(resolved, "0", 2);
            char *end = NULL;
            double grow = strtod(resolved, &end);
            while (end != NULL && isspace((unsigned char) *end)) end++;
            if (end != resolved && end != NULL && *end == '\0'
                && isfinite(grow) && grow >= 0.0) {
                if (grow > 100.0) grow = 100.0;
                style->flex_grow = (int) (grow * 1000.0 + 0.5);
                *mask |= S_FLEX_GROW;
            }
        }
    
    return true;
}

static bool style_property_flex_shrink(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_MATH_SOURCE_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            if (style_reset_keyword(resolved, strlen(resolved)))
                memcpy(resolved, "1", 2);
            char *end = NULL;
            double shrink = strtod(resolved, &end);
            while (end != NULL && isspace((unsigned char) *end)) end++;
            if (end != resolved && end != NULL && *end == '\0'
                && isfinite(shrink) && shrink >= 0.0) {
                if (shrink > 100.0) shrink = 100.0;
                style->flex_shrink =
                    (uint16_t) (shrink * 512.0 + 0.5);
                *mask |= S_FLEX_SHRINK;
            }
        }
    
    return true;
}

static bool style_property_flex_basis(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
        if (style_reset_keyword(value, value_length)
            || style_keyword(sheet, value, value_length, "auto")
            || style_keyword(sheet, value, value_length, "content")) {
            style->has_flex_basis = false;
            style->flex_basis = 0;
            style->flex_basis_percent = false;
            style->flex_basis_offset = 0;
            *mask |= S_FLEX_BASIS;
        } else if (style_keyword(sheet, value, value_length, "min-content")
                   || style_keyword(sheet, value, value_length, "max-content")
                   || style_keyword(sheet, value, value_length, "fit-content")) {
            style->has_flex_basis = true;
            style->flex_basis = style_keyword(
                sheet, value, value_length, "min-content")
                ? STYLE_LENGTH_MIN_CONTENT
                : (style_keyword(sheet, value, value_length, "max-content")
                   ? STYLE_LENGTH_MAX_CONTENT : STYLE_LENGTH_FIT_CONTENT);
            style->flex_basis_percent = false;
            style->flex_basis_offset = 0;
            *mask |= S_FLEX_BASIS;
        } else {
            StyleLength parsed = 0;
            bool percent = false;
            if (parse_dimension_length(sheet, value, value_length,
                                       &parsed, &percent)) {
                style->has_flex_basis = true;
                style->flex_basis = parsed;
                style->flex_basis_percent = percent;
                style->flex_basis_offset = 0;
                *mask |= S_FLEX_BASIS;
            }
        }
    
    return true;
}

static bool style_property_flex(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            char *cursor = resolved;
            char *end = NULL;
            while (isspace((unsigned char) *cursor)) cursor++;
            if (strcmp(cursor, "none") == 0
                || style_reset_keyword(cursor, strlen(cursor))
                || strcmp(cursor, "auto") == 0) {
                bool automatic = strcmp(cursor, "auto") == 0;
                style->flex_grow = automatic ? 1000 : 0;
                style->flex_shrink = strcmp(cursor, "none") == 0 ? 0 : 512;
                style->has_flex_basis = false;
                style->flex_basis = 0;
                style->flex_basis_percent = false;
                style->flex_basis_offset = 0;
                *mask |= S_FLEX_GROW | S_FLEX_SHRINK | S_FLEX_BASIS;
                return true;
            }
            size_t programs = sheet->math_program_count;
            size_t instructions = sheet->math_instruction_count;
            double grow = strtod(cursor, &end);
            char *leading_basis = NULL;
            if (end == cursor
                || (*end != '\0' && !isspace((unsigned char) *end))) {
                /* The basis may come first, and alone it means 1 1 basis. */
                leading_basis = cursor;
                size_t depth = 0;
                for (end = cursor; *end != '\0' && (depth != 0
                         || !isspace((unsigned char) *end)); end++) {
                    if (*end == '(') depth++;
                    else if (*end == ')' && depth != 0) depth--;
                }
                if (*end != '\0') *end++ = '\0';
                while (isspace((unsigned char) *end)) end++;
                cursor = end;
                grow = *cursor == '\0' ? 1.0 : strtod(cursor, &end);
                if (*leading_basis == '-'
                    || (*cursor != '\0' && end == cursor)) grow = -1.0;
            }
            if (isfinite(grow) && grow >= 0.0 && grow <= 100.0) {
                int parsed_grow = (int) (grow * 1000.0 + 0.5);
                uint16_t parsed_shrink = 512;
                bool parsed_basis = false;
                bool basis_percent = false;
                bool valid_basis = true;
                StyleLength basis = 0;
                cursor = end;
                while (isspace((unsigned char) *cursor)) cursor++;
                double shrink = strtod(cursor, &end);
                if (end != cursor && isfinite(shrink)
                    && shrink >= 0.0 && shrink <= 100.0
                    && (*end == '\0'
                        || isspace((unsigned char) *end))) {
                    parsed_shrink =
                        (uint16_t) (shrink * 512.0 + 0.5);
                    cursor = end;
                }
                while (isspace((unsigned char) *cursor)) cursor++;
                if (leading_basis != NULL) {
                    if (*cursor != '\0') return true;
                    cursor = leading_basis;
                }
                if (*cursor != '\0') {
                    if (strcmp(cursor, "auto") == 0
                        || strcmp(cursor, "content") == 0) {
                        parsed_basis = false;
                    } else if (strcmp(cursor, "min-content") == 0
                               || strcmp(cursor, "max-content") == 0
                               || strcmp(cursor, "fit-content") == 0) {
                        parsed_basis = true;
                        basis = strcmp(cursor, "min-content") == 0
                            ? STYLE_LENGTH_MIN_CONTENT
                            : (strcmp(cursor, "max-content") == 0
                               ? STYLE_LENGTH_MAX_CONTENT
                               : STYLE_LENGTH_FIT_CONTENT);
                    } else if (!parse_dimension_length(
                                   sheet, cursor, strlen(cursor),
                                   &basis, &basis_percent)) {
                        style_math_restore(sheet, programs,
                                           instructions);
                        valid_basis = false;
                    } else {
                        parsed_basis = true;
                    }
                } else {
                    /* The omitted flex-basis in the numeric shorthand
                       computes to 0%, not auto. */
                    parsed_basis = true;
                    basis_percent = true;
                    basis = 0;
                }
                if (valid_basis) {
                    style->flex_grow = parsed_grow;
                    style->flex_shrink = parsed_shrink;
                    style->has_flex_basis = parsed_basis;
                    style->flex_basis = basis;
                    style->flex_basis_percent = basis_percent;
                    style->flex_basis_offset = 0;
                    *mask |= S_FLEX_GROW | S_FLEX_SHRINK
                             | S_FLEX_BASIS;
                }
            }
        }
    
    return true;
}

static bool style_property_table_layout(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    if (strcmp(resolved, "fixed") == 0
        || strcmp(resolved, "auto") == 0
        || strcmp(resolved, "initial") == 0
        || strcmp(resolved, "unset") == 0
        || strcmp(resolved, "revert") == 0
        || strcmp(resolved, "revert-layer") == 0) {
        parse->style->table_layout_fixed = strcmp(resolved, "fixed") == 0;
        *parse->mask_high |= S2_TABLE_LAYOUT;
    }
    return true;
}

static bool style_property_caption_side(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    if (strcmp(resolved, "bottom") == 0) {
        parse->style->order = 200000;
        *parse->mask_high |= S2_ORDER;
    } else if (strcmp(resolved, "top") == 0
               || strcmp(resolved, "initial") == 0
               || strcmp(resolved, "unset") == 0
               || strcmp(resolved, "revert") == 0
               || strcmp(resolved, "revert-layer") == 0) {
        parse->style->order = -200000;
        *parse->mask_high |= S2_ORDER;
    }
    return true;
}

static bool style_property_width(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_MATH_SOURCE_CAPACITY] = {0};
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            bool automatic = strcmp(resolved, "auto") == 0
                || strcmp(resolved, "initial") == 0
                || strcmp(resolved, "unset") == 0
                || strcmp(resolved, "revert") == 0
                || strcmp(resolved, "revert-layer") == 0
                || strcmp(resolved, "inherit") == 0;
            /* All three modes share the intrinsic-layout dispatch bit while
               retaining distinct sentinels. Minerva, for example, narrows
               article tables with width:fit-content, whereas max-content is
               allowed to overflow the containing block. */
            bool min_content = strcmp(resolved, "min-content") == 0;
            bool max_content = strcmp(resolved, "max-content") == 0;
            bool fit_content = strcmp(resolved, "fit-content") == 0;
            bool intrinsic = min_content || max_content || fit_content;
            StyleLength parsed = 0;
            bool percent = false;
            int em_thousandths = 0;
            if (automatic || intrinsic
                || parse_sizing_dimension_length(
                    sheet, resolved, strlen(resolved), &parsed,
                    &percent, &em_thousandths)) {
                style->has_width = !automatic;
                style->width_max_content = intrinsic;
                style->width = min_content ? STYLE_LENGTH_MIN_CONTENT
                    : (max_content ? STYLE_LENGTH_MAX_CONTENT
                       : (fit_content ? STYLE_LENGTH_FIT_CONTENT
                          : (automatic ? 0 : parsed)));
                style->width_percent = !intrinsic && !automatic
                                       && percent;
                style->width_offset =
                    intrinsic || automatic ? 0 : em_thousandths;
                *mask |= S_WIDTH;
            }
        }
    
    return true;
}

static bool style_property_height(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_MATH_SOURCE_CAPACITY] = {0};
        if (!style_resolve_value(sheet, value, value_length, resolved,
                                 sizeof(resolved), 0)) {
            return true;
        }
        bool intrinsic = strcmp(resolved, "max-content") == 0
                         || strcmp(resolved, "min-content") == 0
                         || strcmp(resolved, "fit-content") == 0;
        if (style_noninherited_length_is_auto(
                sheet, resolved, strlen(resolved))) {
            style->has_height = false;
            style->height = 0;
            style->height_percent = false;
            *mask |= S_HEIGHT;
        } else if (intrinsic) {
            /* A retained sentinel distinguishes intrinsic/auto block sizing
               for grid stretch while the ordinary content-height path still
               derives the used height from descendants. */
            style->has_height = true;
            style->height = STYLE_LENGTH_NONE;
            style->height_percent = false;
            *mask |= S_HEIGHT;
        } else {
            StyleLength parsed = 0;
            bool percent = false;
            if (parse_dimension_length_flags(sheet, resolved, strlen(resolved),
                                             STYLE_MATH_ALLOW_ANCHOR_SIZE,
                                             &parsed, &percent)) {
                style->has_height = true;
                style->height = parsed;
                style->height_percent = percent;
                *mask |= S_HEIGHT;
            }
        }
    
    return true;
}

static bool style_property_aspect_ratio(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            char *start = resolved;
            while (isspace((unsigned char) *start)) start++;
            if (strncmp(start, "auto", 4) == 0
                && isspace((unsigned char) start[4])) {
                start += 4;
                while (isspace((unsigned char) *start)) start++;
            }
            char *end = NULL;
            double numerator = strtod(start, &end);
            while (end != NULL && isspace((unsigned char) *end)) end++;
            double denominator = 1.0;
            bool valid = end != start;
            if (valid && end != NULL && *end == '/') {
                char *after = NULL;
                denominator = strtod(end + 1, &after);
                while (after != NULL
                       && isspace((unsigned char) *after)) after++;
                valid = after != end + 1 && after != NULL
                        && *after == '\0';
            } else {
                valid = end != NULL && *end == '\0';
            }
            if (valid && numerator > 0.0 && numerator <= 10000.0
                && denominator > 0.0 && denominator <= 10000.0) {
                int width = (int) (numerator * 1000.0 + 0.5);
                int height = (int) (denominator * 1000.0 + 0.5);
                if (width < 1) width = 1;
                if (height < 1) height = 1;
                int first = width, second = height;
                while (second != 0) {
                    int remainder = first % second;
                    first = second;
                    second = remainder;
                }
                style->aspect_width = width / first;
                style->aspect_height = height / first;
                *mask |= S_ASPECT_RATIO;
            }
        }
    
    return true;
}

static bool style_property_overflow(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *name = parse->name;
    size_t name_length = parse->name_length;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (style_resolve_value(sheet, value, value_length, resolved,
                            sizeof(resolved), 0)) {
        const char *p = resolved;
        while (*p != '\0' && isspace((unsigned char) *p)) p++;
        const char *tok1 = p;
        while (*p != '\0' && !isspace((unsigned char) *p)) p++;
        size_t len1 = (size_t) (p - tok1);
        while (*p != '\0' && isspace((unsigned char) *p)) p++;
        const char *tok2 = p;
        while (*p != '\0' && !isspace((unsigned char) *p)) p++;
        size_t len2 = (size_t) (p - tok2);
        if (len2 == 0) {
            tok2 = tok1;
            len2 = len1;
        }
        bool x_clip_only = len1 == 4 && memcmp(tok1, "clip", 4) == 0;
        bool x_hidden = len1 == 6 && memcmp(tok1, "hidden", 6) == 0;
        bool x_scroll = x_clip_only || x_hidden
                        || (len1 == 4 && memcmp(tok1, "auto", 4) == 0)
                        || (len1 == 6 && memcmp(tok1, "scroll", 6) == 0);
        bool y_clip_only = len2 == 4 && memcmp(tok2, "clip", 4) == 0;
        bool y_hidden = len2 == 6 && memcmp(tok2, "hidden", 6) == 0;
        bool y_scroll = y_clip_only || y_hidden
                        || (len2 == 4 && memcmp(tok2, "auto", 4) == 0)
                        || (len2 == 6 && memcmp(tok2, "scroll", 6) == 0);
        if (!span_equal(name, name_length, "overflow-y")) {
            style->overflow_x_scroll = x_scroll;
            style->overflow_x_clip_only = x_clip_only;
            style->filter_code = (uint8_t) (
                (style->filter_code & ~STYLE_OVERFLOW_X_HIDDEN)
                | (x_hidden ? STYLE_OVERFLOW_X_HIDDEN : 0));
            *mask |= S_OVERFLOW_X;
        }
        if (!span_equal(name, name_length, "overflow-x")) {
            style->overflow_y_scroll = y_scroll;
            style->overflow_y_clip_only = y_clip_only;
            style->overflow_y_hidden = y_hidden;
            *mask |= S_OVERFLOW_Y;
        }
    }
    return true;
}

static bool style_property_scrollbar_gutter(
    const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    if (strcmp(resolved, "stable") == 0) {
        parse->style->scrollbar_gutter_stable = true;
        *parse->mask_high |= S2_SCROLLBAR_GUTTER;
    } else if (strcmp(resolved, "auto") == 0
               || strcmp(resolved, "initial") == 0
               || strcmp(resolved, "unset") == 0
               || strcmp(resolved, "revert") == 0) {
        parse->style->scrollbar_gutter_stable = false;
        *parse->mask_high |= S2_SCROLLBAR_GUTTER;
    }
    return true;
}

static bool style_property_border_collapse(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    if (strcmp(resolved, "collapse") != 0
        && strcmp(resolved, "separate") != 0
        && strcmp(resolved, "initial") != 0
        && strcmp(resolved, "unset") != 0
        && strcmp(resolved, "revert") != 0
        && strcmp(resolved, "revert-layer") != 0) {
        return true;
    }
    parse->style->table_border_collapse =
        strcmp(resolved, "collapse") == 0;
    *parse->mask_high |= S2_BORDER_COLLAPSE;
    return true;
}

static bool style_property_overflow_clip_margin(
    const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) return true;
    StyleOverflowClipBox box = STYLE_OVERFLOW_CLIP_PADDING_BOX;
    unsigned length = 0;
    bool em = false;
    for (char *at = resolved; *at != '\0';) {
        while (isspace((unsigned char) *at)) at++;
        if (*at == '\0') break;
        char *end = at;
        while (*end != '\0' && !isspace((unsigned char) *end)) end++;
        char saved = *end;
        *end = '\0';
        if (strcmp(at, "padding-box") == 0) {
            box = STYLE_OVERFLOW_CLIP_PADDING_BOX;
        } else if (strcmp(at, "content-box") == 0) {
            box = STYLE_OVERFLOW_CLIP_CONTENT_BOX;
        } else if (strcmp(at, "border-box") == 0) {
            box = STYLE_OVERFLOW_CLIP_BORDER_BOX;
        } else {
            char *unit = NULL;
            double number = strtod(at, &unit);
            if (unit == at || number < 0.0 || !isfinite(number)
                || (strcmp(unit, "px") != 0 && strcmp(unit, "em") != 0
                    && !(number == 0.0 && *unit == '\0'))) {
                return true;
            }
            em = strcmp(unit, "em") == 0;
            double rounded = number + 0.5;
            length = rounded > STYLE_OVERFLOW_CLIP_MARGIN_MASK
                ? STYLE_OVERFLOW_CLIP_MARGIN_MASK : (unsigned) rounded;
        }
        *end = saved;
        at = end;
    }
    parse->style->overflow_clip_margin = (uint8_t) (
        ((unsigned) box << STYLE_OVERFLOW_CLIP_BOX_SHIFT)
        | (em ? STYLE_OVERFLOW_CLIP_MARGIN_EM : 0u) | length);
    *parse->mask_high |= S2_OVERFLOW_CLIP_MARGIN;
    return true;
}

/* Width constraints resolve `em` against the element's own computed font,
   which is not known while declarations are compiled. Retain a bounded
   thousandth coefficient in the existing *_offset field and materialize it
   after the cascade resolves font-size. Other lengths keep the compact
   StyleLength representation. */
static bool parse_sizing_dimension_length(
    Stylesheet *sheet, const char *text, size_t length,
    StyleLength *value, bool *percent, int *em_thousandths)
{
    char resolved[STYLE_MATH_SOURCE_CAPACITY];
    if (value == NULL || percent == NULL || em_thousandths == NULL
        || !style_resolve_value(
            sheet, text, length, resolved, sizeof(resolved), 0)) {
        return false;
    }
    char *start = resolved;
    while (isspace((unsigned char) *start)) start++;
    char *end = NULL;
    double number = strtod(start, &end);
    if (end != start && isfinite(number)
        && end[0] == 'e' && end[1] == 'm') {
        char *tail = end + 2;
        while (isspace((unsigned char) *tail)) tail++;
        double scaled = number * 1000.0;
        if (*tail == '\0'
            && scaled >= -STYLE_LENGTH_DIRECT_LIMIT
            && scaled <= STYLE_LENGTH_DIRECT_LIMIT) {
            *value = 0;
            *percent = false;
            *em_thousandths = (int) (scaled < 0
                ? scaled - 0.5 : scaled + 0.5);
            return true;
        }
    }
    *em_thousandths = 0;
    return parse_dimension_length_flags(
        sheet, resolved, strlen(resolved), STYLE_MATH_ALLOW_ANCHOR_SIZE,
        value, percent);
}

/* min-/max-width and -height are not inherited, so the CSS-wide keywords
   initial/unset/revert yield their initial value (auto, or none for the
   maxima); MDN unsets its desktop sidebar's `max-height: calc(100vh - …)`
   on narrow screens and the kept cap clipped its table of contents. */
static bool style_property_min_width(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            if (style_noninherited_length_is_auto(sheet, value, value_length)) {
            style->min_width_auto = true;
            style->min_width = 0;
            style->min_width_percent = false;
            style->min_width_offset = 0;
            *mask |= S_MIN_WIDTH;
        } else if (style_keyword(sheet, value, value_length,
                                 "min-content")
                   || style_keyword(sheet, value, value_length,
                                    "max-content")
                   || style_keyword(sheet, value, value_length,
                                    "fit-content")) {
            style->min_width_auto = false;
            style->min_width = style_keyword(
                sheet, value, value_length, "min-content")
                ? STYLE_LENGTH_MIN_CONTENT
                : (style_keyword(sheet, value, value_length, "max-content")
                   ? STYLE_LENGTH_MAX_CONTENT : STYLE_LENGTH_FIT_CONTENT);
            style->min_width_percent = false;
            style->min_width_offset = 0;
            *mask |= S_MIN_WIDTH;
        } else {
            StyleLength parsed = 0;
            bool percent = false;
            int em_thousandths = 0;
            if (parse_sizing_dimension_length(
                    sheet, value, value_length, &parsed, &percent,
                    &em_thousandths)) {
                style->min_width_auto = false;
                style->min_width = parsed;
                style->min_width_percent = percent;
                style->min_width_offset = em_thousandths;
                *mask |= S_MIN_WIDTH;
            }
        }
    
    return true;
}

static bool style_property_min_height(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            if (style_noninherited_length_is_auto(sheet, value, value_length)) {
            style->min_height = 0;
            style->min_height_auto = true;
            style->min_height_percent = false;
            *mask |= S_MIN_HEIGHT;
        } else {
            StyleLength parsed = 0;
            bool percent = false;
            if (parse_dimension_length_flags(sheet, value, value_length,
                                             STYLE_MATH_ALLOW_ANCHOR_SIZE,
                                             &parsed, &percent)) {
                style->min_height = parsed;
                style->min_height_auto = false;
                style->min_height_percent = percent;
                *mask |= S_MIN_HEIGHT;
            }
        }
    
    return true;
}

static bool style_property_max_width(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            bool unbounded = style_noninherited_length_is_auto(sheet, value, value_length)
                         || style_keyword(sheet, value, value_length,
                                          "none");
        bool min_content = style_keyword(
            sheet, value, value_length, "min-content");
        bool max_content = style_keyword(
            sheet, value, value_length, "max-content");
        bool fit_content = style_keyword(
            sheet, value, value_length, "fit-content");
        if (unbounded) {
            style->max_width = STYLE_LENGTH_NONE;
            style->max_width_percent = false;
            style->max_width_offset = 0;
            *mask |= S_MAX_WIDTH;
        } else if (min_content) {
            /* This sentinel occupies otherwise-invalid StyleLength space, so
               the intrinsic constraint costs no retained per-node bytes. */
            style->max_width = STYLE_LENGTH_MIN_CONTENT;
            style->max_width_percent = false;
            style->max_width_offset = 0;
            *mask |= S_MAX_WIDTH;
        } else if (max_content || fit_content) {
            style->max_width = max_content ? STYLE_LENGTH_MAX_CONTENT
                                           : STYLE_LENGTH_FIT_CONTENT;
            style->max_width_percent = false;
            style->max_width_offset = 0;
            *mask |= S_MAX_WIDTH;
        } else {
            StyleLength parsed = 0;
            bool percent = false;
            int em_thousandths = 0;
            if (parse_sizing_dimension_length(
                    sheet, value, value_length, &parsed, &percent,
                    &em_thousandths)) {
                style->max_width = parsed;
                style->max_width_percent = percent;
                style->max_width_offset = em_thousandths;
                *mask |= S_MAX_WIDTH;
            }
        }
    
    return true;
}

static bool style_property_max_height(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
        bool unbounded = style_noninherited_length_is_auto(sheet, value, value_length)
                         || style_keyword(sheet, value, value_length,
                                          "none");
        bool min_content = style_keyword(
            sheet, value, value_length, "min-content");
        if (unbounded) {
            style->max_height = STYLE_LENGTH_NONE;
            style->max_height_percent = false;
            *mask |= S_MAX_HEIGHT;
        } else if (min_content) {
            style->max_height = STYLE_LENGTH_MIN_CONTENT;
            style->max_height_percent = false;
            *mask |= S_MAX_HEIGHT;
        } else {
            StyleLength parsed = 0;
            bool percent = false;
            if (parse_dimension_length_flags(sheet, value, value_length,
                                             STYLE_MATH_ALLOW_ANCHOR_SIZE,
                                             &parsed, &percent)) {
                style->max_height = parsed;
                style->max_height_percent = percent;
                *mask |= S_MAX_HEIGHT;
            }
        }
    
    return true;
}

static bool style_logical_vertical(const StylePropertyParse *parse)
{
    if (parse->sheet->resolve_scratch->logical_axes_locked) {
        return (parse->sheet->resolve_scratch->logical_axes
                & STYLE_WRITING_MODE_MASK) != 0;
    }
    return computed_style_writing_mode(parse->style)
           != STYLE_WRITING_HORIZONTAL_TB;
}

static bool style_property_inline_size(const StylePropertyParse *parse)
{
    return style_logical_vertical(parse)
        ? style_property_height(parse) : style_property_width(parse);
}

static bool style_property_block_size(const StylePropertyParse *parse)
{
    return style_logical_vertical(parse)
        ? style_property_width(parse) : style_property_height(parse);
}

static bool style_property_min_inline_size(const StylePropertyParse *parse)
{
    return style_logical_vertical(parse)
        ? style_property_min_height(parse) : style_property_min_width(parse);
}

static bool style_property_min_block_size(const StylePropertyParse *parse)
{
    return style_logical_vertical(parse)
        ? style_property_min_width(parse) : style_property_min_height(parse);
}

static bool style_property_max_inline_size(const StylePropertyParse *parse)
{
    return style_logical_vertical(parse)
        ? style_property_max_height(parse) : style_property_max_width(parse);
}

static bool style_property_max_block_size(const StylePropertyParse *parse)
{
    return style_logical_vertical(parse)
        ? style_property_max_width(parse) : style_property_max_height(parse);
}

static bool style_property_content_visibility(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    StyleContentVisibility visibility;
    if (strcmp(resolved, "auto") == 0) {
        visibility = STYLE_CONTENT_VISIBILITY_AUTO;
    } else if (strcmp(resolved, "hidden") == 0) {
        visibility = STYLE_CONTENT_VISIBILITY_HIDDEN;
    } else if (strcmp(resolved, "visible") == 0
               || strcmp(resolved, "initial") == 0
               || strcmp(resolved, "unset") == 0
               || strcmp(resolved, "revert") == 0
               || strcmp(resolved, "revert-layer") == 0) {
        visibility = STYLE_CONTENT_VISIBILITY_EXPLICIT_VISIBLE;
    } else {
        return true;
    }
    parse->style->content_visibility = visibility;
    /* Share contain's cascade slot to keep the common retained declaration
       record at 128 presence bits. apply_values() distinguishes the authored
       content-visibility marker from ordinary contain declarations. */
    *parse->mask_high |= S2_CONTAIN;
    return true;
}

static bool style_property_box_sizing(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (style_resolve_value(sheet, value, value_length, resolved,
                            sizeof(resolved), 0)) {
        const char *keyword = resolved;
        size_t length = strlen(keyword);
        trim(&keyword, &length);
        bool inherit = span_case_equal(keyword, length, "inherit");
        bool border_box = span_case_equal(keyword, length, "border-box");
        if (inherit || border_box
            || span_case_equal(keyword, length, "content-box")
            || span_case_equal(keyword, length, "initial")
            || span_case_equal(keyword, length, "unset")) {
            style->box_sizing_border_box = border_box;
            *mask |= S_BOX_SIZING;
            *parse->inherit_mask &= ~S_BOX_SIZING;
            if (inherit) *parse->inherit_mask |= S_BOX_SIZING;
        }
    }
    
    return true;
}

static bool style_property_z_index(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")) {
        *parse->inherit_mask |= S_Z_INDEX;
        *parse->mask |= S_Z_INDEX;
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_MATH_SOURCE_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            style->has_z_index = strcmp(resolved, "auto") != 0;
            style->z_index = style->has_z_index
                             ? (int) strtol(resolved, NULL, 10) : 0;
            if (style->z_index < -32768) style->z_index = -32768;
            if (style->z_index > 32767) style->z_index = 32767;
            *mask |= S_Z_INDEX;
        }
    
    return true;
}

static bool style_property_opacity(const StylePropertyParse *parse)
{
    if (span_case_equal(parse->value, parse->value_length, "inherit")) {
        *parse->inherit_mask |= S_OPACITY;
        *parse->mask |= S_OPACITY;
        return true;
    }
    if (style_reset_keyword(parse->value, parse->value_length)) {
        parse->style->opacity = 255;
        *parse->mask |= S_OPACITY;
        return true;
    }
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            char *end = NULL;
            double opacity = strtod(resolved, &end);
            if (end == resolved) {
                /* calc()/min()/max()/clamp() over numbers, commonly around
                   a custom property ("calc(1 - var(--progress))"). Values
                   outside [0, 1] clamp, as for a plain number. */
                int thousandths = 0;
                if (!style_math_resolve_number_thousandths_in(
                        sheet, resolved, strlen(resolved), -10000, 10000,
                        &thousandths)) return true;
                if (thousandths < 0) thousandths = 0;
                if (thousandths > 1000) thousandths = 1000;
                style->opacity = (uint8_t) ((thousandths * 255 + 500) / 1000);
                *mask |= S_OPACITY;
                return true;
            }
            while (isspace((unsigned char) *end)) end++;
            if (*end == '%') {
                opacity /= 100.0;
                end++;
                while (isspace((unsigned char) *end)) end++;
            }
            if (*end != '\0' || !isfinite(opacity)) return true;
            if (opacity < 0.0) opacity = 0.0;
            if (opacity > 1.0) opacity = 1.0;
            style->opacity = (uint8_t) (opacity * 255.0 + 0.5);
            *mask |= S_OPACITY;
        }
    
    return true;
}

static bool style_property_transform(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            style_parse_transform_translation(sheet, value, value_length,
                                    style);
        *mask |= S_TRANSFORM;
    
    return true;
}

/* A filter list (`text`, NUL-terminated) as operations. False for a value
   that is no filter list, which leaves the property as it was. */
static TILEFINCH_OUT_OF_LINE bool style_parse_filter_ops(
    const char *text, uint16_t ops[STYLE_FILTER_OP_LIMIT])
{
    static const char *const names[] = {
        "", "grayscale", "invert", "sepia", "brightness", "contrast",
        "saturate", "hue-rotate", "opacity"
    };
    size_t length = strlen(text), count = 0;
    for (size_t at = 0; at < length;) {
        if (isspace((unsigned char) text[at])) {
            at++;
            continue;
        }
        size_t open = at;
        while (open < length && text[open] != '('
               && !isspace((unsigned char) text[open])) open++;
        if (open == length || text[open] != '(') return false;
        size_t end = open;
        for (int depth = 0; end < length; end++) {
            if (text[end] == '(') depth++;
            else if (text[end] == ')' && --depth == 0) break;
        }
        if (end == length) return false;
        unsigned kind = 1;
        while (kind <= STYLE_FILTER_OPACITY
               && !span_case_equal(text + at, open - at, names[kind])) kind++;
        const char *argument = text + open + 1;
        size_t argument_length = end - open - 1;
        trim(&argument, &argument_length);
        at = end + 1;
        if (kind > STYLE_FILTER_OPACITY || count == STYLE_FILTER_OP_LIMIT)
            continue;
        unsigned amount = STYLE_FILTER_OP_ONE;
        double number = 0.0;
        if (kind == STYLE_FILTER_HUE_ROTATE) {
            if (argument_length != 0
                && !style_parse_angle_degrees(argument, argument_length, true,
                                              &number)) return false;
            number = fmod(number, 360.0);
            if (number < 0.0) number += 360.0;
            amount = (unsigned) (number + 0.5);
            if (amount >= 360u) amount = 0;
        } else if (argument_length != 0) {
            if (!style_parse_number_or_percent(argument, argument_length,
                                               &number)
                || number < 0.0) return false;
            bool fraction = kind <= STYLE_FILTER_SEPIA
                || kind == STYLE_FILTER_OPACITY;
            if (fraction && number > 1.0) number = 1.0;
            if (number > 31.99) number = 31.99;
            amount = (unsigned) (number * STYLE_FILTER_OP_ONE + 0.5);
        }
        ops[count++] = (uint16_t) (kind << STYLE_FILTER_OP_KIND_SHIFT
            | (amount & STYLE_FILTER_OP_AMOUNT_MASK));
    }
    return true;
}

static bool style_property_fixed_containing_block(
    const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    bool active = strcmp(resolved, "none") != 0
        && strcmp(resolved, "auto") != 0
        && strcmp(resolved, "normal") != 0
        && strcmp(resolved, "initial") != 0
        && strcmp(resolved, "unset") != 0
        && strcmp(resolved, "revert") != 0
        && strcmp(resolved, "revert-layer") != 0;
    if (span_equal(parse->name, parse->name_length, "perspective")) {
        parse->style->has_perspective = active;
        *parse->mask_high |= S2_PERSPECTIVE;
    } else if (span_equal(parse->name, parse->name_length, "filter")
               || span_equal(parse->name, parse->name_length, "-webkit-filter")) {
        uint16_t ops[STYLE_FILTER_OP_LIMIT] = {0};
        if (active && !style_parse_filter_ops(resolved, ops)) return true;
        parse->style->has_filter = active;
        parse->style->filter_code &= (uint8_t) ~STYLE_FILTER_COLORS;
        for (unsigned i = 0; i < STYLE_FILTER_OP_LIMIT; i++) {
            unsigned kind = style_filter_op_kind(ops[i]);
            if (kind != STYLE_FILTER_NONE && kind != STYLE_FILTER_OPACITY
                && !style_filter_op_is_identity(ops[i]))
                parse->style->filter_code |= STYLE_FILTER_COLORS;
        }
        StylePaintStack paint = style_paint_stack_copy(
            parse->sheet, parse->style);
        if (memcmp(paint.filter_ops, ops, sizeof(ops)) != 0) {
            memcpy(paint.filter_ops, ops, sizeof(ops));
            (void) style_apply_paint_stack(
                parse->sheet, parse->style, &paint, NULL);
        }
        *parse->mask_high |= S2_FILTER;
    } else if (span_equal(parse->name, parse->name_length, "contain")) {
        parse->style->has_layout_containment =
            active && (strstr(resolved, "layout") != NULL
                       || strstr(resolved, "paint") != NULL
                       || strcmp(resolved, "strict") == 0
                       || strcmp(resolved, "content") == 0);
        *parse->mask_high |= S2_CONTAIN;
    } else {
        parse->style->will_change_transform =
            active && (strstr(resolved, "transform") != NULL
                       || strstr(resolved, "perspective") != NULL
                       || strstr(resolved, "filter") != NULL);
        *parse->mask_high |= S2_WILL_CHANGE;
    }
    return true;
}

static bool style_property_pointer_events(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    parse->style->pointer_events_none = strcasecmp(resolved, "none") == 0;
    parse->style->pointer_events_inherit = strcasecmp(resolved, "inherit") == 0
        || strcasecmp(resolved, "unset") == 0;
    *parse->mask_high |= S2_POINTER_EVENTS;
    return true;
}

typedef bool (*StyleAlignmentParser)(const char *value, unsigned *result);

static const char *style_alignment_position(const char *value)
{
    if (strncmp(value, "safe ", 5) == 0) return value + 5;
    if (strncmp(value, "unsafe ", 7) == 0) return value + 7;
    return value;
}

typedef enum {
    STYLE_PARSE_ALIGN_ITEMS,
    STYLE_PARSE_JUSTIFY_ITEMS,
    STYLE_PARSE_ALIGN_SELF,
    STYLE_PARSE_JUSTIFY_SELF,
    STYLE_PARSE_ALIGN_CONTENT,
    STYLE_PARSE_JUSTIFY_CONTENT,
    STYLE_PARSE_ALIGNMENT_COUNT
} StyleAlignmentGrammar;

/* Grouped by first byte so a value only probes its own short group.
   Each column keeps its existing grammar and geometry result. */
enum {
    ALIGN_KW_ANCHOR_CENTER,
    ALIGN_KW_AUTO,
    ALIGN_KW_BASELINE,
    ALIGN_KW_CENTER,
    ALIGN_KW_CENTER_LEGACY,
    ALIGN_KW_END,
    ALIGN_KW_FIRST_BASELINE,
    ALIGN_KW_FLEX_END,
    ALIGN_KW_FLEX_START,
    ALIGN_KW_INITIAL,
    ALIGN_KW_LAST_BASELINE,
    ALIGN_KW_LEFT,
    ALIGN_KW_LEFT_LEGACY,
    ALIGN_KW_LEGACY,
    ALIGN_KW_NORMAL,
    ALIGN_KW_RIGHT,
    ALIGN_KW_RIGHT_LEGACY,
    ALIGN_KW_SELF_END,
    ALIGN_KW_SELF_START,
    ALIGN_KW_SPACE_AROUND,
    ALIGN_KW_SPACE_BETWEEN,
    ALIGN_KW_SPACE_EVENLY,
    ALIGN_KW_START,
    ALIGN_KW_STRETCH,
};
static const struct {
    const char *keyword;
    uint8_t value[STYLE_PARSE_ALIGNMENT_COUNT];
} style_alignment_keywords[] = {
    [ALIGN_KW_ANCHOR_CENTER] = {"anchor-center", {UINT8_MAX, UINT8_MAX,
        ALIGN_SELF_ANCHOR_CENTER, ALIGN_SELF_ANCHOR_CENTER, UINT8_MAX, UINT8_MAX}},
    [ALIGN_KW_AUTO] = {"auto", {UINT8_MAX, UINT8_MAX,
        ALIGN_SELF_AUTO, ALIGN_SELF_AUTO, UINT8_MAX, UINT8_MAX}},
    [ALIGN_KW_BASELINE] = {"baseline", {ALIGN_BASELINE, ALIGN_BASELINE,
        ALIGN_SELF_BASELINE, ALIGN_SELF_BASELINE, JUSTIFY_START, UINT8_MAX}},
    [ALIGN_KW_CENTER] = {"center", {ALIGN_CENTER, ALIGN_CENTER,
        ALIGN_SELF_CENTER, ALIGN_SELF_CENTER, JUSTIFY_CENTER, JUSTIFY_CENTER}},
    [ALIGN_KW_CENTER_LEGACY] = {"center legacy", {UINT8_MAX, ALIGN_CENTER,
        UINT8_MAX, UINT8_MAX, UINT8_MAX, UINT8_MAX}},
    [ALIGN_KW_END] = {"end", {ALIGN_END, ALIGN_END,
        ALIGN_SELF_END, ALIGN_SELF_END, JUSTIFY_END_LOGICAL, JUSTIFY_END_LOGICAL}},
    [ALIGN_KW_FIRST_BASELINE] = {"first baseline", {ALIGN_BASELINE, ALIGN_BASELINE,
        ALIGN_SELF_BASELINE, ALIGN_SELF_BASELINE, JUSTIFY_START, UINT8_MAX}},
    [ALIGN_KW_FLEX_END] = {"flex-end", {ALIGN_END, ALIGN_END,
        ALIGN_SELF_END, ALIGN_SELF_END, JUSTIFY_END, JUSTIFY_END}},
    [ALIGN_KW_FLEX_START] = {"flex-start", {ALIGN_START, ALIGN_START,
        ALIGN_SELF_START, ALIGN_SELF_START, JUSTIFY_START, JUSTIFY_FLEX_START}},
    [ALIGN_KW_INITIAL] = {"initial", {ALIGN_STRETCH, ALIGN_STRETCH,
        ALIGN_SELF_AUTO, ALIGN_SELF_AUTO, JUSTIFY_STRETCH, JUSTIFY_START}},
    [ALIGN_KW_LAST_BASELINE] = {"last baseline", {ALIGN_BASELINE, ALIGN_BASELINE,
        ALIGN_SELF_BASELINE, ALIGN_SELF_BASELINE, JUSTIFY_START, UINT8_MAX}},
    [ALIGN_KW_LEFT] = {"left", {UINT8_MAX, ALIGN_START,
        UINT8_MAX, ALIGN_SELF_START, UINT8_MAX, JUSTIFY_LEFT}},
    [ALIGN_KW_LEFT_LEGACY] = {"left legacy", {UINT8_MAX, ALIGN_START,
        UINT8_MAX, UINT8_MAX, UINT8_MAX, UINT8_MAX}},
    [ALIGN_KW_LEGACY] = {"legacy", {UINT8_MAX, ALIGN_STRETCH,
        UINT8_MAX, UINT8_MAX, UINT8_MAX, UINT8_MAX}},
    [ALIGN_KW_NORMAL] = {"normal", {ALIGN_STRETCH, ALIGN_STRETCH,
        ALIGN_SELF_AUTO, ALIGN_SELF_AUTO, JUSTIFY_STRETCH, JUSTIFY_START}},
    [ALIGN_KW_RIGHT] = {"right", {UINT8_MAX, ALIGN_END,
        UINT8_MAX, ALIGN_SELF_END, UINT8_MAX, JUSTIFY_RIGHT}},
    [ALIGN_KW_RIGHT_LEGACY] = {"right legacy", {UINT8_MAX, ALIGN_END,
        UINT8_MAX, UINT8_MAX, UINT8_MAX, UINT8_MAX}},
    [ALIGN_KW_SELF_END] = {"self-end", {ALIGN_END, ALIGN_END,
        ALIGN_SELF_END, ALIGN_SELF_END, UINT8_MAX, UINT8_MAX}},
    [ALIGN_KW_SELF_START] = {"self-start", {ALIGN_START, ALIGN_START,
        ALIGN_SELF_START, ALIGN_SELF_START, UINT8_MAX, UINT8_MAX}},
    [ALIGN_KW_SPACE_AROUND] = {"space-around", {UINT8_MAX, UINT8_MAX,
        UINT8_MAX, UINT8_MAX, JUSTIFY_SPACE_AROUND, JUSTIFY_SPACE_AROUND}},
    [ALIGN_KW_SPACE_BETWEEN] = {"space-between", {UINT8_MAX, UINT8_MAX,
        UINT8_MAX, UINT8_MAX, JUSTIFY_SPACE_BETWEEN, JUSTIFY_SPACE_BETWEEN}},
    [ALIGN_KW_SPACE_EVENLY] = {"space-evenly", {UINT8_MAX, UINT8_MAX,
        UINT8_MAX, UINT8_MAX, JUSTIFY_SPACE_EVENLY, JUSTIFY_SPACE_EVENLY}},
    [ALIGN_KW_START] = {"start", {ALIGN_START, ALIGN_START,
        ALIGN_SELF_START, ALIGN_SELF_START, JUSTIFY_START_EXPLICIT, JUSTIFY_START_EXPLICIT}},
    [ALIGN_KW_STRETCH] = {"stretch", {ALIGN_STRETCH, ALIGN_STRETCH,
        ALIGN_SELF_STRETCH, ALIGN_SELF_STRETCH, JUSTIFY_STRETCH, JUSTIFY_STRETCH}},
};
static const uint8_t style_alignment_first[26] = {
    ['a' - 'a'] = ALIGN_KW_ANCHOR_CENTER + 1,
    ['b' - 'a'] = ALIGN_KW_BASELINE + 1,
    ['c' - 'a'] = ALIGN_KW_CENTER + 1,
    ['e' - 'a'] = ALIGN_KW_END + 1,
    ['f' - 'a'] = ALIGN_KW_FIRST_BASELINE + 1,
    ['i' - 'a'] = ALIGN_KW_INITIAL + 1,
    ['l' - 'a'] = ALIGN_KW_LAST_BASELINE + 1,
    ['n' - 'a'] = ALIGN_KW_NORMAL + 1,
    ['r' - 'a'] = ALIGN_KW_RIGHT + 1,
    ['s' - 'a'] = ALIGN_KW_SELF_END + 1,
};

static TILEFINCH_OUT_OF_LINE bool style_parse_alignment_keyword(
    const char *value, StyleAlignmentGrammar grammar, unsigned *result)
{
    if (style_reset_keyword(value, strlen(value))) value = "initial";
    const bool content = grammar >= STYLE_PARSE_ALIGN_CONTENT;
    const bool unsafe = content && strncmp(value, "unsafe ", 7) == 0;
    const bool safe = content && strncmp(value, "safe ", 5) == 0;
    value = style_alignment_position(value);
    if (grammar == STYLE_PARSE_JUSTIFY_ITEMS
        && strncmp(value, "legacy ", 7) == 0) value += 7;

    const unsigned first = (unsigned char) *value - (unsigned) 'a';
    if (first >= sizeof(style_alignment_first)
        || style_alignment_first[first] == 0) return false;
    for (size_t i = style_alignment_first[first] - 1u;
         i < sizeof(style_alignment_keywords) / sizeof(style_alignment_keywords[0])
         && style_alignment_keywords[i].keyword[0] == *value; i++) {
        const uint8_t matched = style_alignment_keywords[i].value[grammar];
        if (matched != UINT8_MAX
            && strcmp(value, style_alignment_keywords[i].keyword) == 0) {
            *result = unsafe && matched == JUSTIFY_CENTER
                ? JUSTIFY_UNSAFE_CENTER
                : safe && (i == ALIGN_KW_FLEX_START || i == ALIGN_KW_START
                           || matched == JUSTIFY_CENTER || matched == JUSTIFY_END
                           || matched == JUSTIFY_END_LOGICAL
                           || matched == JUSTIFY_LEFT
                           || matched == JUSTIFY_RIGHT)
                ? matched | JUSTIFY_SAFE : matched;
            return true;
        }
    }
    return false;
}

static bool style_parse_align_items_keyword(const char *value,
                                            unsigned *result)
{
    return style_parse_alignment_keyword(value, STYLE_PARSE_ALIGN_ITEMS, result);
}

static bool style_parse_justify_items_keyword(const char *value,
                                              unsigned *result)
{
    return style_parse_alignment_keyword(value, STYLE_PARSE_JUSTIFY_ITEMS, result);
}

static bool style_parse_align_self_keyword(const char *value,
                                           unsigned *result)
{
    return style_parse_alignment_keyword(value, STYLE_PARSE_ALIGN_SELF, result);
}

static bool style_parse_justify_self_keyword(const char *value,
                                             unsigned *result)
{
    return style_parse_alignment_keyword(value, STYLE_PARSE_JUSTIFY_SELF, result);
}

static bool style_parse_align_content_keyword(const char *value,
                                             unsigned *result)
{
    return style_parse_alignment_keyword(value, STYLE_PARSE_ALIGN_CONTENT, result);
}

static bool style_parse_justify_content_keyword(const char *value,
                                                unsigned *result)
{
    return style_parse_alignment_keyword(value, STYLE_PARSE_JUSTIFY_CONTENT, result);
}

static bool style_parse_alignment_pair(
    char *resolved, StyleAlignmentParser first_parser,
    StyleAlignmentParser second_parser, unsigned *first, unsigned *second)
{
    unsigned first_value = 0, second_value = 0;
    if (first_parser(resolved, &first_value)
        && second_parser(resolved, &second_value)) {
        *first = first_value;
        *second = second_value;
        return true;
    }
    if (first_parser == style_parse_align_content_keyword
        && second_parser == style_parse_justify_content_keyword
        && (strcmp(resolved, "baseline") == 0
            || strcmp(resolved, "first baseline") == 0
            || strcmp(resolved, "last baseline") == 0)
        && first_parser(resolved, &first_value)) {
        *first = first_value;
        *second = JUSTIFY_START;
        return true;
    }
    size_t length = strlen(resolved);
    for (size_t at = 1; at < length; at++) {
        if (!isspace((unsigned char) resolved[at])) continue;
        size_t right = at;
        while (right < length
               && isspace((unsigned char) resolved[right])) right++;
        if (right >= length) break;
        char saved = resolved[at];
        resolved[at] = '\0';
        bool valid = first_parser(resolved, &first_value)
                     && second_parser(resolved + right, &second_value);
        resolved[at] = saved;
        if (valid) {
            *first = first_value;
            *second = second_value;
            return true;
        }
    }
    return false;
}

static bool style_property_align_items(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    unsigned value = 0;
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)
        && style_parse_align_items_keyword(resolved, &value)) {
        parse->style->align_items = (uint8_t) value;
        *parse->mask |= S_ALIGN_ITEMS;
    }
    return true;
}

static bool style_property_justify_items(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    unsigned value = 0;
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)
        && style_parse_justify_items_keyword(resolved, &value)) {
        parse->style->justify_items = (uint8_t) value;
        *parse->mask_high |= S2_JUSTIFY_ITEMS;
    }
    return true;
}

static bool style_property_place_items(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    unsigned align = 0, justify = 0;
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)
        && style_parse_alignment_pair(
               resolved, style_parse_align_items_keyword,
               style_parse_justify_items_keyword, &align, &justify)) {
        parse->style->align_items = (uint8_t) align;
        parse->style->justify_items = (uint8_t) justify;
        *parse->mask |= S_ALIGN_ITEMS;
        *parse->mask_high |= S2_JUSTIFY_ITEMS;
    }
    return true;
}

static bool style_property_order(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask_high = parse->mask_high;
            char resolved[STYLE_MATH_SOURCE_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            if (style_reset_keyword(resolved, strlen(resolved)))
                memcpy(resolved, "0", 2);
            char *end = NULL;
            long order = strtol(resolved, &end, 10);
            while (end != NULL && isspace((unsigned char) *end)) end++;
            if (end != resolved && end != NULL && *end == '\0') {
                if (order < INT_MIN) order = INT_MIN;
                if (order > INT_MAX) order = INT_MAX;
                style->order = (int) order;
                *mask_high |= S2_ORDER;
            }
        }
    
    return true;
}

static bool style_property_align_self(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    unsigned value = 0;
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)
        && style_parse_align_self_keyword(resolved, &value)) {
        parse->style->align_self = (AlignSelf) value;
        *parse->mask_high |= S2_ALIGN_SELF;
    }
    return true;
}

static bool style_property_justify_self(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) {
        return true;
    }
    unsigned value = 0;
    if (!style_parse_justify_self_keyword(resolved, &value)) return true;
    computed_style_set_justify_self(parse->style, (AlignSelf) value);
    *parse->mask_high |= S2_JUSTIFY_SELF;
    return true;
}

static bool style_property_align_content(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    unsigned value = 0;
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)
        && style_parse_align_content_keyword(resolved, &value)) {
        parse->style->align_content = (JustifyContent) value;
        *parse->mask_high |= S2_ALIGN_CONTENT;
    }
    return true;
}

static bool style_property_justify_content(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    unsigned value = 0;
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)
        && style_parse_justify_content_keyword(resolved, &value)) {
        parse->style->justify_content = (JustifyContent) value;
        *parse->mask |= S_JUSTIFY_CONTENT;
    }
    return true;
}

/* The 2009 WebKit box syntax remains common in mobile stylesheets, chiefly
   as the layout half of multiline line-clamp.  Map its bounded one-axis
   model onto the existing flex implementation instead of carrying a second
   layout algorithm.  The aliases intentionally share the canonical masks:
   a later modern declaration therefore wins in the ordinary cascade. */
static bool style_property_webkit_box_align(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    const char *mapped = strcmp(resolved, "start") == 0 ? "flex-start"
        : (strcmp(resolved, "end") == 0 ? "flex-end" : resolved);
    StylePropertyParse alias = *parse;
    alias.value = mapped;
    alias.value_length = strlen(mapped);
    return style_property_align_items(&alias);
}

static bool style_property_webkit_box_pack(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    const char *mapped = strcmp(resolved, "start") == 0 ? "flex-start"
        : (strcmp(resolved, "end") == 0 ? "flex-end"
           : (strcmp(resolved, "justify") == 0 ? "space-between" : resolved));
    StylePropertyParse alias = *parse;
    alias.value = mapped;
    alias.value_length = strlen(mapped);
    return style_property_justify_content(&alias);
}

static bool style_property_webkit_box_flex(const StylePropertyParse *parse)
{
    return style_property_flex_grow(parse);
}

static bool style_property_webkit_box_lines(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    const char *mapped = strcmp(resolved, "multiple") == 0 ? "wrap"
        : (strcmp(resolved, "single") == 0 ? "nowrap" : resolved);
    StylePropertyParse alias = *parse;
    alias.value = mapped;
    alias.value_length = strlen(mapped);
    return style_property_flex_wrap(&alias);
}

static bool style_property_webkit_box_orient(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    bool vertical = strcmp(resolved, "vertical") == 0
        || strcmp(resolved, "block-axis") == 0;
    bool horizontal = strcmp(resolved, "horizontal") == 0
        || strcmp(resolved, "inline-axis") == 0;
    if (!vertical && !horizontal) return true;
    bool reverse = parse->style->flex_direction == FLEX_ROW_REVERSE
        || parse->style->flex_direction == FLEX_COLUMN_REVERSE;
    parse->style->flex_direction = vertical
        ? (reverse ? FLEX_COLUMN_REVERSE : FLEX_COLUMN)
        : (reverse ? FLEX_ROW_REVERSE : FLEX_ROW);
    *parse->mask |= S_FLEX_DIRECTION;
    return true;
}

static bool style_property_webkit_box_direction(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    if (strcmp(resolved, "normal") != 0 && strcmp(resolved, "reverse") != 0) {
        return true;
    }
    bool column = parse->style->flex_direction == FLEX_COLUMN
        || parse->style->flex_direction == FLEX_COLUMN_REVERSE;
    bool reverse = strcmp(resolved, "reverse") == 0;
    parse->style->flex_direction = column
        ? (reverse ? FLEX_COLUMN_REVERSE : FLEX_COLUMN)
        : (reverse ? FLEX_ROW_REVERSE : FLEX_ROW);
    *parse->mask |= S_FLEX_DIRECTION;
    return true;
}

static bool style_property_webkit_box_ordinal_group(
    const StylePropertyParse *parse)
{
    char resolved[STYLE_MATH_SOURCE_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    char *end = NULL;
    unsigned long group = strtoul(resolved, &end, 10);
    while (end != NULL && isspace((unsigned char) *end)) end++;
    if (end == resolved || end == NULL || *end != '\0' || group == 0) {
        return true;
    }
    if (group - 1u > (unsigned long) INT_MAX) group = (unsigned long) INT_MAX + 1u;
    parse->style->order = (int) (group - 1u);
    *parse->mask_high |= S2_ORDER;
    return true;
}

static bool style_property_place_self(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    unsigned align = 0, justify = 0;
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)
        && style_parse_alignment_pair(
               resolved, style_parse_align_self_keyword,
               style_parse_justify_self_keyword, &align, &justify)) {
        parse->style->align_self = (AlignSelf) align;
        computed_style_set_justify_self(
            parse->style, (AlignSelf) justify);
        *parse->mask_high |= S2_ALIGN_SELF | S2_JUSTIFY_SELF;
    }
    return true;
}

static bool style_property_place_content(const StylePropertyParse *parse)
{
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    unsigned align = 0, justify = 0;
    if (style_resolve_value(parse->sheet, parse->value, parse->value_length,
                            resolved, sizeof(resolved), 0)
        && style_parse_alignment_pair(
               resolved, style_parse_align_content_keyword,
               style_parse_justify_content_keyword, &align, &justify)) {
        parse->style->align_content = (JustifyContent) align;
        parse->style->justify_content = (JustifyContent) justify;
        *parse->mask_high |= S2_ALIGN_CONTENT;
        *parse->mask |= S_JUSTIFY_CONTENT;
    }
    return true;
}

static bool style_property_mask_image(const StylePropertyParse *parse)
{
    if (style_parse_mask_image_layers(
            parse->sheet, parse->value, parse->value_length,
            parse->style)) {
        *parse->mask |= S_MASK_IMAGE;
    }
    return true;
}

static bool style_property_mask(const StylePropertyParse *parse)
{
    bool parsed = style_parse_mask_shorthand(
            parse->sheet, parse->value, parse->value_length,
            parse->style);
    if (parsed) {
        *parse->mask |= S_MASK_IMAGE;
        *parse->mask_high |= S2_MASK_SIZE | S2_MASK_POSITION
                             | S2_MASK_REPEAT;
    }
    return true;
}

static bool style_property_mask_size(const StylePropertyParse *parse)
{
    if (style_parse_mask_layer_size(
            parse->sheet, parse->value, parse->value_length,
            parse->style)) {
        *parse->mask_high |= S2_MASK_SIZE;
    }
    return true;
}

static bool style_property_mask_position(const StylePropertyParse *parse)
{
    if (style_parse_mask_layer_position(
            parse->sheet, parse->value, parse->value_length,
            parse->style)) {
        *parse->mask_high |= S2_MASK_POSITION;
    }
    return true;
}

static bool style_property_mask_repeat(const StylePropertyParse *parse)
{
    if (style_parse_mask_layer_repeat(
            parse->sheet, parse->value, parse->value_length,
            parse->style)) {
        *parse->mask_high |= S2_MASK_REPEAT;
    }
    return true;
}

static bool style_property_border_spacing(const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) return true;
    char *at = resolved;
    while (isspace((unsigned char) *at)) at++;
    char *end = NULL;
    double first = strtod(at, &end);
    if (end == at || first < 0.0 || !isfinite(first)) return true;
    if (strncasecmp(end, "px", 2) == 0) end += 2;
    else if (first != 0.0) return true;
    while (isspace((unsigned char) *end)) end++;
    double second = first;
    if (*end != '\0') {
        char *second_end = NULL;
        second = strtod(end, &second_end);
        if (second_end == end || second < 0.0 || !isfinite(second)) {
            return true;
        }
        if (strncasecmp(second_end, "px", 2) == 0) second_end += 2;
        else if (second != 0.0) return true;
        while (isspace((unsigned char) *second_end)) second_end++;
        if (*second_end != '\0') return true;
    }
    StylePaintStack stack = {0};
    uint16_t old_id = computed_style_paint_stack_id(parse->style);
    const StylePaintStack *old = stylesheet_paint_stack(
        parse->sheet, old_id);
    if (old != NULL) stack = *old;
    if (first > 255.0) first = 255.0;
    if (second > 255.0) second = 255.0;
    unsigned x = (unsigned) (first + 0.5);
    unsigned y = (unsigned) (second + 0.5);
    stack.table_spacing_x = (uint8_t) (x > 255u ? 255u : x);
    stack.table_spacing_y = (uint8_t) (y > 255u ? 255u : y);
    stack.components |= STYLE_PAINT_COMPONENT_TABLE_SPACING;
    uint16_t id = 0;
    StylePaintInternResult result =
        style_intern_paint_stack(parse->sheet, &stack, &id);
    if (result == STYLE_PAINT_INTERN_RETAINED) {
        computed_style_set_paint_stack_id(parse->style, id);
        *parse->mask_high |= S2_BACKGROUND_BOX;
    }
    return result == STYLE_PAINT_INTERN_RETAINED
        || result == STYLE_PAINT_INTERN_LIMIT;
}

static bool style_property_list_style(const StylePropertyParse *parse)
{
    Stylesheet *sheet = parse->sheet;
    const char *value = parse->value;
    size_t value_length = parse->value_length;
    ComputedStyle *style = parse->style;
    uint64_t *mask = parse->mask;
            char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
        if (style_resolve_value(sheet, value, value_length, resolved,
                          sizeof(resolved), 0)) {
            bool shorthand = parse->name_length == 10;
            bool position_only = parse->name_length == 19;
            if (shorthand || position_only) {
                if (strstr(resolved, "inside") != NULL) {
                    style->list_style_inside = true;
                } else if (strstr(resolved, "outside") != NULL
                           || position_only) {
                    style->list_style_inside = false;
                }
                *parse->mask_high |= S2_LIST_STYLE_POSITION;
            }
            if (!position_only) {
                ListStyleType type = LIST_STYLE_AUTO;
                if (strstr(resolved, "none") != NULL) {
                    type = LIST_STYLE_NONE;
                } else if (strstr(resolved, "decimal-leading-zero") != NULL) {
                    type = LIST_STYLE_DECIMAL_LEADING_ZERO;
                } else if (strstr(resolved, "lower-alpha") != NULL
                           || strstr(resolved, "lower-latin") != NULL) {
                    type = LIST_STYLE_LOWER_ALPHA;
                } else if (strstr(resolved, "upper-alpha") != NULL
                           || strstr(resolved, "upper-latin") != NULL) {
                    type = LIST_STYLE_UPPER_ALPHA;
                } else if (strstr(resolved, "lower-roman") != NULL) {
                    type = LIST_STYLE_LOWER_ROMAN;
                } else if (strstr(resolved, "upper-roman") != NULL) {
                    type = LIST_STYLE_UPPER_ROMAN;
                } else if (strstr(resolved, "decimal") != NULL) {
                    type = LIST_STYLE_DECIMAL;
                } else if (strstr(resolved, "circle") != NULL) {
                    type = LIST_STYLE_CIRCLE;
                } else if (strstr(resolved, "square") != NULL) {
                    type = LIST_STYLE_SQUARE;
                } else if (strstr(resolved, "disclosure-closed") != NULL) {
                    type = LIST_STYLE_DISCLOSURE_CLOSED;
                } else if (strstr(resolved, "disclosure-open") != NULL) {
                    type = LIST_STYLE_DISCLOSURE_OPEN;
                } else if (strstr(resolved, "disc") != NULL) {
                    type = LIST_STYLE_DISC;
                }
                style->list_style_type = (uint8_t) type;
                style->list_style_none = type == LIST_STYLE_NONE;
                *mask |= S_LIST_STYLE;
                *parse->mask_high |= S2_LIST_STYLE_TYPE;
            }
        }
    
    return true;
}

static bool parse_counter_operations(
    Stylesheet *sheet, const char *value, size_t value_length,
    int default_value, uint8_t *operation_id)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(sheet, value, value_length, resolved,
                             sizeof(resolved), 0)) return true;
    const char *at = resolved;
    while (isspace((unsigned char) *at)) at++;
    if (strcmp(at, "none") == 0 || strcmp(at, "initial") == 0
        || strcmp(at, "unset") == 0 || strcmp(at, "revert") == 0
        || strcmp(at, "revert-layer") == 0) {
        *operation_id = 0;
        return true;
    }
    StyleCounterOperations operations = {0};
    while (*at != '\0'
           && operations.count < STYLE_COUNTER_OPERATION_LIMIT) {
        while (isspace((unsigned char) *at)) at++;
        const char *name = at;
        while (isalnum((unsigned char) *at) || *at == '-'
               || *at == '_') at++;
        size_t name_length = (size_t) (at - name);
        if (name_length == 0 || name_length >= 32
            || (name_length == 4 && memcmp(name, "none", 4) == 0)) {
            return true;
        }
        const char *stored = style_store_generated_text(
            sheet, name, name_length);
        if (stored == NULL) return false;
        while (isspace((unsigned char) *at)) at++;
        int parsed_value = default_value;
        if (*at == '+' || *at == '-' || isdigit((unsigned char) *at)) {
            char *end = NULL;
            long number = strtol(at, &end, 10);
            if (end != at) {
                if (number > INT_MAX) number = INT_MAX;
                if (number < INT_MIN) number = INT_MIN;
                parsed_value = (int) number;
                at = end;
            }
        }
        operations.operations[operations.count++] =
            (StyleCounterOperation) {
                .name = stored,
                .value = parsed_value
            };
    }
    if (*at != '\0') {
        while (isspace((unsigned char) *at)) at++;
        if (*at != '\0') return true;
    }
    uint8_t id = style_store_counter_operations(sheet, &operations);
    if (operations.count != 0 && id == 0) return false;
    *operation_id = id;
    return true;
}

static bool style_property_counter_reset(const StylePropertyParse *parse)
{
    if (!parse_counter_operations(
            parse->sheet, parse->value, parse->value_length, 0,
            &parse->style->counter_reset_id)) return false;
    *parse->mask_high |= S2_COUNTER_RESET;
    return true;
}

static bool style_property_counter_increment(const StylePropertyParse *parse)
{
    if (!parse_counter_operations(
            parse->sheet, parse->value, parse->value_length, 1,
            &parse->style->counter_increment_id)) return false;
    *parse->mask_high |= S2_COUNTER_INCREMENT;
    return true;
}

static bool style_property_counter_set(const StylePropertyParse *parse)
{
    if (!parse_counter_operations(
            parse->sheet, parse->value, parse->value_length, 0,
            &parse->style->counter_set_id)) return false;
    *parse->mask_high |= S2_COUNTER_SET;
    return true;
}
