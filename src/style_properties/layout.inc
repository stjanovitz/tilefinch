static bool parse_sizing_dimension_length(
    Stylesheet *sheet, const char *text, size_t length,
    StyleLength *value, bool *percent, int *em_thousandths);

static bool style_property_grid_template_columns(const StylePropertyParse *parse)
{
    bool reset = style_reset_keyword(parse->value, parse->value_length);
    if (style_parse_grid_tracks(
            parse->sheet, reset ? "none" : parse->value,
            reset ? 4u : parse->value_length, false, parse->style))
        *parse->mask |= S_GRID_COLUMNS;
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
    if (style_inherited_in_place(parse, S2_WRITING_MODE)
        || (parse->value_length >= 6u
            && strncasecmp(parse->value, "revert", 6) == 0)) return true;
    int keyword = style_declared_keyword(
        parse, "horizontal-tb|vertical-rl|sideways-rl|vertical-lr"
               "|sideways-lr");
    if (keyword < 0) return true;
    unsigned mode = keyword == 0 ? STYLE_WRITING_HORIZONTAL_TB
        : keyword <= 2 ? STYLE_WRITING_VERTICAL_RL
        : STYLE_WRITING_VERTICAL_LR;
    parse->style->filter_code = (uint8_t) (
        (parse->style->filter_code & ~STYLE_WRITING_MODE_MASK)
        | ((mode << STYLE_WRITING_MODE_SHIFT)
           & STYLE_WRITING_MODE_MASK));
    *parse->mask_high |= S2_WRITING_MODE;
    return true;
}

static bool style_property_direction(const StylePropertyParse *parse)
{
    if (style_inherited_in_place(parse, S2_DIRECTION)
        || (parse->value_length >= 6u
            && strncasecmp(parse->value, "revert", 6) == 0)) return true;
    int keyword = style_declared_keyword(parse, "ltr|rtl");
    if (keyword < 0) return true;
    parse->style->filter_code = (uint8_t) (
        (parse->style->filter_code & ~STYLE_DIRECTION_RTL)
        | (keyword == 1 ? STYLE_DIRECTION_RTL : 0));
    *parse->mask_high |= S2_DIRECTION;
    /* Only an RTL direction can reorder text without RTL codepoints; the
       document's own text scan flags pages that have any. */
    if (keyword == 1) parse->sheet->has_bidi_declarations = true;
    return true;
}

static bool style_property_unicode_bidi(const StylePropertyParse *parse)
{
    static const uint8_t values[] = {
        STYLE_UNICODE_BIDI_NORMAL, STYLE_UNICODE_BIDI_EMBED,
        STYLE_UNICODE_BIDI_ISOLATE, STYLE_UNICODE_BIDI_OVERRIDE,
        STYLE_UNICODE_BIDI_ISOLATE_OVERRIDE, STYLE_UNICODE_BIDI_PLAINTEXT
    };
    int keyword = style_declared_keyword(
        parse, "normal|embed|isolate|bidi-override|isolate-override"
               "|plaintext");
    if (keyword < 0) return true;
    parse->style->unicode_bidi = values[keyword];
    *parse->mask_high |= S2_UNICODE_BIDI;
    /* Embedding, isolation and plaintext are no-ops on text without RTL
       codepoints or an RTL direction, both of which are flagged elsewhere.
       Overrides stay flagged conservatively. */
    if (keyword == 3 || keyword == 4)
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

static bool style_property_grid_auto_columns(
    const StylePropertyParse *parse)
{
    if (style_parse_grid_auto_tracks(
            parse->sheet, parse->value, parse->value_length,
            &parse->style->grid_auto_column_template))
        *parse->mask_high |= S2_GRID_AUTO_COLUMNS;
    return true;
}

static bool style_property_grid_auto_rows(const StylePropertyParse *parse)
{
    if (style_parse_grid_auto_tracks(
            parse->sheet, parse->value, parse->value_length,
            &parse->style->grid_auto_row_template))
        *parse->mask_high |= S2_GRID_AUTO_ROWS;
    return true;
}

static bool style_property_grid_template_rows(
    const StylePropertyParse *parse)
{
    bool reset = style_reset_keyword(parse->value, parse->value_length);
    if (style_parse_grid_tracks(
            parse->sheet, reset ? "none" : parse->value,
            reset ? 4u : parse->value_length, true, parse->style))
        *parse->mask_high |= S2_GRID_UNIFORM_ROWS;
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
        return style_parse_grid_tracks(sheet, "none", 4, true, style)
            && style_parse_grid_tracks(sheet, "none", 4, false, style);
    if (strings) {
        /* Each row adds a separator to one or an "auto" to the other. */
        size_t room = slash * 4u + 16u;
        char *areas = style_long_value(sheet, room * 2u);
        char *rows = areas == NULL ? NULL : areas + room;
        if (rows == NULL
            || !grid_split_area_rows(text, slash, areas, rows, room)
            || !style_parse_grid_template_areas(
                   sheet, areas, strlen(areas), style)
            || !style_parse_grid_tracks(sheet, rows, strlen(rows), true,
                                        style))
            return false;
        return slash == length
            ? style_parse_grid_tracks(sheet, "none", 4, false, style)
            : style_parse_grid_tracks(sheet, text + slash + 1u,
                                      length - slash - 1u, false, style);
    }
    return slash != length
        && style_parse_grid_tracks(sheet, text, slash, true, style)
        && style_parse_grid_tracks(sheet, text + slash + 1u,
                                   length - slash - 1u, false, style);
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
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *resolved = style_resolve_text(
        parse->sheet, parse->value, parse->value_length, small);
    if (resolved == NULL) return true;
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
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *resolved = style_resolve_text(
        parse->sheet, parse->value, parse->value_length, small);
    if (resolved == NULL) return true;
    size_t length = strlen(resolved);
    const char *text = resolved;
    trim(&text, &length);
    if (style_reset_keyword(text, length)) {
        text = "none";
        length = 4;
    }
    ComputedStyle candidate = *parse->style;
    candidate.containing_block_reserved = 0;
    candidate.grid_auto_column_template = 0;
    candidate.grid_auto_row_template = 0;
    if (!grid_parse_template(parse->sheet, text, length, &candidate)) {
        size_t slash = grid_shorthand_slash(text, length);
        if (slash == length) return true;
        const char *after = text + slash + 1u;
        size_t after_length = length - slash - 1u;
        computed_style_set_grid_template_area_id(&candidate, 0);
        if (grid_parse_auto_flow(parse, text, slash, false, &candidate)) {
            if (!style_parse_grid_tracks(parse->sheet, "none", 4, true,
                                         &candidate)
                || !style_parse_grid_tracks(parse->sheet, after, after_length,
                                            false, &candidate))
                return true;
        } else if (!grid_parse_auto_flow(parse, after, after_length, true,
                                         &candidate)
                   || !style_parse_grid_tracks(parse->sheet, "none", 4, false,
                                               &candidate)
                   || !style_parse_grid_tracks(parse->sheet, text, slash,
                                               true, &candidate))
            return true;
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
    static const uint8_t directions[] = {
        FLEX_ROW, FLEX_ROW_REVERSE, FLEX_COLUMN, FLEX_COLUMN_REVERSE
    };
    int keyword = style_declared_keyword(
        parse, "row|row-reverse|column|column-reverse");
    if (keyword < 0) return true;
    parse->style->flex_direction = directions[keyword];
    *parse->mask |= S_FLEX_DIRECTION;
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
    int keyword = style_declared_keyword(parse, "nowrap|wrap|wrap-reverse");
    if (keyword < 0) return true;
    parse->style->flex_wrap = keyword != 0;
    parse->style->flex_wrap_reverse = keyword == 2;
    *parse->mask |= S_FLEX_WRAP;
    return true;
}

/* Stored in thousandths, summed over a line's items. */
#define STYLE_FLEX_GROW_MAX 10000.0

/* The value of flex-grow or flex-shrink, or below zero when it is not one.
   A function's result is brought into the range. */
static double style_flex_factor(const Stylesheet *sheet, const char *text,
                                size_t length, double limit)
{
    double factor = 0.0;
    if (!style_math_scalar(sheet, text, length, STYLE_MATH_TYPE_NUMBER,
                           &factor)) return -1.0;
    if (factor < 0.0 && memchr(text, '(', length) != NULL) factor = 0.0;
    return fmin(factor, limit);
}

static bool style_property_flex_factor(const StylePropertyParse *parse,
                                       bool grows)
{
    char resolved[STYLE_MATH_SOURCE_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    size_t length = strlen(resolved);
    double factor = style_reset_keyword(resolved, length)
        ? (grows ? 0.0 : 1.0)
        : style_flex_factor(parse->sheet, resolved, length,
                            grows ? STYLE_FLEX_GROW_MAX : 100.0);
    if (factor < 0.0) return true;
    if (grows) {
        parse->style->flex_grow = (int) (factor * 1000.0 + 0.5);
        *parse->mask |= S_FLEX_GROW;
    } else {
        parse->style->flex_shrink = (uint16_t) (factor * 512.0 + 0.5);
        *parse->mask |= S_FLEX_SHRINK;
    }
    return true;
}

static bool style_property_flex_grow(const StylePropertyParse *parse)
{
    return style_property_flex_factor(parse, true);
}

static bool style_property_flex_shrink(const StylePropertyParse *parse)
{
    return style_property_flex_factor(parse, false);
}

/* A length and whether it is a percentage, which 0% stays: it sizes a column
   of automatic height by its content, as no 0px does. */
static bool style_parse_flex_basis(Stylesheet *sheet, const char *value,
                                   size_t length, StyleLength *basis,
                                   bool *percent)
{
    if (!parse_dimension_length(sheet, value, length, basis, percent))
        return false;
    while (length != 0 && isspace((unsigned char) value[length - 1u])) length--;
    if (*basis == 0 && length != 0 && value[length - 1u] == '%')
        *percent = true;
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
            if (style_parse_flex_basis(sheet, value, value_length,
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
            /* Up to two numbers in a row and a basis on either side; without
               one of them the numbers are 1 and the basis is 0%. */
            double factors[2] = {1.0, 1.0};
            size_t numbers = 0, at = 0, start = 0, stop = 0;
            size_t room = strlen(cursor);
            bool has_basis = false, open = true, parsed_basis = true;
            bool basis_percent = true, valid = true;
            StyleLength basis = 0;
            while (valid && style_next_top_level_token(cursor, room, &at,
                                                       &start, &stop)) {
                const char *token = cursor + start;
                size_t token_length = stop - start;
                double factor = style_flex_factor(
                    sheet, token, token_length,
                    numbers == 0 ? STYLE_FLEX_GROW_MAX : 100.0);
                if (factor >= 0.0 && numbers < 2u) {
                    valid = open;
                    factors[numbers++] = factor;
                    continue;
                }
                open = numbers == 0;
                valid = !has_basis && *token != '-';
                has_basis = true;
                parsed_basis = true;
                basis_percent = false;
                if (span_case_equal(token, token_length, "auto")
                    || span_case_equal(token, token_length, "content"))
                    parsed_basis = false;
                else if (span_case_equal(token, token_length, "min-content"))
                    basis = STYLE_LENGTH_MIN_CONTENT;
                else if (span_case_equal(token, token_length, "max-content"))
                    basis = STYLE_LENGTH_MAX_CONTENT;
                else if (span_case_equal(token, token_length, "fit-content"))
                    basis = STYLE_LENGTH_FIT_CONTENT;
                else if (valid && !style_parse_flex_basis(
                             sheet, token, token_length,
                                                 &basis, &basis_percent))
                    valid = false;
            }
            if (!valid || (numbers == 0 && !has_basis)) {
                style_math_restore(sheet, programs, instructions);
                return true;
            }
            style->flex_grow = (int) (factors[0] * 1000.0 + 0.5);
            style->flex_shrink = (uint16_t) (factors[1] * 512.0 + 0.5);
            style->has_flex_basis = parsed_basis;
            style->flex_basis = basis;
            style->flex_basis_percent = basis_percent;
            style->flex_basis_offset = 0;
            *mask |= S_FLEX_GROW | S_FLEX_SHRINK | S_FLEX_BASIS;
        }
    return true;
}

static bool style_property_table_layout(const StylePropertyParse *parse)
{
    int keyword = style_declared_keyword(parse, "auto|fixed");
    if (keyword < 0) return true;
    parse->style->table_layout_fixed = keyword == 1;
    *parse->mask_high |= S2_TABLE_LAYOUT;
    return true;
}

static bool style_property_caption_side(const StylePropertyParse *parse)
{
    int keyword = style_declared_keyword(parse, "top|bottom");
    if (keyword < 0) return true;
    if (style_inherits_keyword(parse)) {
        parse->style->caption_side = 0;
        return true;
    }
    /* Shares the bit of `order`; INT_MIN is a rule that sets none. */
    if ((*parse->mask_high & S2_ORDER) == 0) parse->style->order = INT_MIN;
    parse->style->caption_side = keyword == 1 ? 2u : 1u;
    *parse->mask_high |= S2_ORDER;
    return true;
}

/* A value of width, height or one of their limits. */
typedef struct {
    StyleLength value;
    /* `auto`, or `none` for a maximum. */
    bool automatic;
    /* One of the STYLE_LENGTH_*_CONTENT words. */
    bool content;
    bool percent;
    int em_thousandths;
} StyleSizeValue;

/* The six sizing properties take the same words. None of them is inherited,
   so every CSS-wide keyword gives the initial value; pages unset a limit on
   narrow screens and must lose it. */
static bool style_size_value(const StylePropertyParse *parse, bool block_axis,
                             bool maximum, StyleSizeValue *size)
{
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    *size = (StyleSizeValue) {0};
    StylePropertyParse word = *parse;
    word.value = style_resolve_text(parse->sheet, parse->value,
                                    parse->value_length, small);
    if (word.value == NULL) return false;
    word.value_length = strlen(word.value);
    int keyword = style_declared_keyword(&word,
        "initial|none|auto|stretch|-webkit-fill-available"
        "|fit-content|-webkit-fit-content|max-content|-webkit-max-content"
        "|min-content|-webkit-min-content");
    if (keyword == (maximum ? 2 : 1)) return false;
    if (keyword >= 3) {
        static const StyleLength words[] = {
            STYLE_LENGTH_STRETCH, STYLE_LENGTH_FIT_CONTENT,
            STYLE_LENGTH_MAX_CONTENT, STYLE_LENGTH_MIN_CONTENT};
        size->value = words[(keyword - 3) / 2];
        size->content = keyword >= 5;
        return true;
    }
    size->automatic = keyword >= 0;
    if (size->automatic) return true;
    if (!block_axis)
        return parse_sizing_dimension_length(
            parse->sheet, word.value, word.value_length, &size->value,
            &size->percent, &size->em_thousandths);
    return parse_dimension_length_flags(
        parse->sheet, word.value, word.value_length,
        STYLE_MATH_ALLOW_ANCHOR_SIZE, &size->value, &size->percent);
}

static bool style_property_width(const StylePropertyParse *parse)
{
    ComputedStyle *style = parse->style;
    StyleSizeValue size;
    if (!style_size_value(parse, false, false, &size)) return true;
    style->has_width = !size.automatic;
    style->width_max_content = size.content;
    style->width = size.value;
    style->width_percent = size.percent;
    style->width_offset = size.em_thousandths;
    *parse->mask |= S_WIDTH;
    return true;
}

static bool style_property_height(const StylePropertyParse *parse)
{
    ComputedStyle *style = parse->style;
    StyleSizeValue size;
    if (!style_size_value(parse, true, false, &size)) return true;
    style->has_height = !size.automatic;
    /* Every content word is the content's height; the sentinel tells them
       from `auto`, which stretches in a grid. */
    style->height = size.content ? STYLE_LENGTH_NONE : size.value;
    style->height_percent = size.percent;
    *parse->mask |= S_HEIGHT;
    return true;
}

/* A positive number of up to 10000, in thousandths; 0 for anything else. */
static int style_ratio_term(const char *text, size_t length)
{
    trim(&text, &length);
    double number = 0.0;
    if (!style_math_scalar(NULL, text, length, STYLE_MATH_TYPE_NUMBER,
                           &number)) return 0;
    if (!(number > 0.0 && number <= 10000.0)) return 0;
    int thousandths = (int) (number * 1000.0 + 0.5);
    return thousandths < 1 ? 1 : thousandths;
}

static bool style_property_aspect_ratio(const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    const char *value = resolved;
    size_t length = strlen(resolved);
    trim(&value, &length);
    /* `auto` stands on either side of a ratio, which then only serves a
       picture without one of its own: kept as a negative width. */
    size_t whole = length;
    if (length >= 4u && strncasecmp(value, "auto", 4) == 0
        && (length == 4u || isspace((unsigned char) value[4]))) {
        value += 4;
        length -= 4u;
    } else if (length > 4u
               && strncasecmp(value + length - 4u, "auto", 4) == 0
               && isspace((unsigned char) value[length - 5u])) {
        length -= 4u;
    }
    trim(&value, &length);
    bool automatic = length != whole;
    int width = 0, height = 0;
    if (length != 0) {
        /* A slash inside calc() divides there. */
        size_t slash = 0;
        for (int depth = 0; slash < length; slash++) {
            if (value[slash] == '(') depth++;
            else if (value[slash] == ')') depth--;
            else if (value[slash] == '/' && depth == 0) break;
        }
        width = style_ratio_term(value, slash);
        height = slash == length ? 1000
            : style_ratio_term(value + slash + 1u, length - slash - 1u);
        if (width == 0 || height == 0) return true;
        int first = width, second = height;
        while (second != 0) {
            int remainder = first % second;
            first = second;
            second = remainder;
        }
        width /= automatic ? -first : first;
        height /= first;
    }
    parse->style->aspect_width = width;
    parse->style->aspect_height = height;
    *parse->mask |= S_ASPECT_RATIO;
    return true;
}

/* One or two values of `overflow`, as places in this list. */
static const char style_overflow_words[] =
    "visible|hidden|clip|scroll|auto|overlay";

static bool style_property_overflow(const StylePropertyParse *parse)
{
    ComputedStyle *style = parse->style;
    char resolved[STYLE_KEYWORD_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value, parse->value_length,
                             resolved, sizeof(resolved), 0)) return true;
    StylePropertyParse word = *parse;
    size_t cursor = 0, start = 0, end = 0;
    int axes[2] = {-1, -1};
    unsigned count = 0;
    while (style_next_top_level_token(resolved, strlen(resolved), &cursor,
                                      &start, &end)) {
        if (count == 2) return true;
        word.value = resolved + start;
        word.value_length = end - start;
        axes[count] = style_declared_keyword(&word, style_overflow_words);
        if (axes[count++] < 0) return true;
    }
    if (count == 0) return true;
    if (count == 1) axes[1] = axes[0];
    if (!span_equal(parse->name, parse->name_length, "overflow-y")) {
        style->overflow_x_scroll = axes[0] != 0;
        style->overflow_x_clip_only = axes[0] == 2;
        style->filter_code = (uint8_t) (
            (style->filter_code & ~STYLE_OVERFLOW_X_HIDDEN)
            | (axes[0] == 1 ? STYLE_OVERFLOW_X_HIDDEN : 0));
        *parse->mask |= S_OVERFLOW_X;
    }
    if (!span_equal(parse->name, parse->name_length, "overflow-x")) {
        style->overflow_y_scroll = axes[1] != 0;
        style->overflow_y_clip_only = axes[1] == 2;
        style->overflow_y_hidden = axes[1] == 1;
        *parse->mask |= S_OVERFLOW_Y;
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
    if (style_inherited_in_place(parse, S2_BORDER_COLLAPSE)) return true;
    int keyword = style_declared_keyword(parse, "separate|collapse");
    if (keyword < 0) return true;
    parse->style->table_border_collapse = keyword == 1;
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
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    const char *resolved = style_resolve_text(sheet, text, length, small);
    if (value == NULL || percent == NULL || em_thousandths == NULL
        || resolved == NULL) return false;
    const char *start = resolved;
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

static bool style_property_min_width(const StylePropertyParse *parse)
{
    ComputedStyle *style = parse->style;
    StyleSizeValue size;
    if (!style_size_value(parse, false, false, &size)) return true;
    style->min_width_auto = size.automatic;
    style->min_width = size.value;
    style->min_width_percent = size.percent;
    style->min_width_offset = size.em_thousandths;
    *parse->mask |= S_MIN_WIDTH;
    return true;
}

static bool style_property_min_height(const StylePropertyParse *parse)
{
    ComputedStyle *style = parse->style;
    StyleSizeValue size;
    if (!style_size_value(parse, true, false, &size)) return true;
    style->min_height_auto = size.automatic;
    /* The content words mean the same height. */
    style->min_height = size.content ? STYLE_LENGTH_MIN_CONTENT : size.value;
    style->min_height_percent = size.percent;
    *parse->mask |= S_MIN_HEIGHT;
    return true;
}

static bool style_property_max_width(const StylePropertyParse *parse)
{
    ComputedStyle *style = parse->style;
    StyleSizeValue size;
    if (!style_size_value(parse, false, true, &size)) return true;
    style->max_width = size.automatic ? STYLE_LENGTH_NONE : size.value;
    style->max_width_percent = size.percent;
    style->max_width_offset = size.em_thousandths;
    *parse->mask |= S_MAX_WIDTH;
    return true;
}

static bool style_property_max_height(const StylePropertyParse *parse)
{
    ComputedStyle *style = parse->style;
    StyleSizeValue size;
    if (!style_size_value(parse, true, true, &size)) return true;
    style->max_height = size.automatic ? STYLE_LENGTH_NONE
        : size.content ? STYLE_LENGTH_MIN_CONTENT : size.value;
    style->max_height_percent = size.percent;
    *parse->mask |= S_MAX_HEIGHT;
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

/* A resolved <integer>. A math function rounds to one. */
static bool style_integer_value(const char *text, int *integer)
{
    double number = 0.0;
    if (style_number_function_parse(text, strlen(text), &number)) {
        number = floor(number + 0.5);
    } else {
        char *end = NULL;
        long value = strtol(text, &end, 10);
        while (isspace((unsigned char) *end)) end++;
        if (end == text || *end != '\0') return false;
        number = (double) value;
    }
    *integer = number < INT_MIN ? INT_MIN : number > INT_MAX ? INT_MAX
        : (int) number;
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
            int z_index = 0;
            bool number = style_integer_value(resolved, &z_index);
            if (!number && strcmp(resolved, "auto") != 0
                && !style_reset_keyword(resolved, strlen(resolved)))
                return true;
            if (z_index > STYLE_Z_INDEX_LIMIT)
                z_index -= STYLE_Z_INDEX_RESERVED;
            style->has_z_index = number;
            style->z_index = z_index;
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
            double opacity = 0.0;
            if (!style_parse_number_or_percent(resolved, strlen(resolved),
                                               &opacity)) return true;
            opacity = fmax(0.0, fmin(1.0, opacity));
            style->opacity = (uint8_t) (opacity * 255.0 + 0.5);
            *mask |= S_OPACITY;
        }
    
    return true;
}

static bool style_property_transform(const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (style_declared_keyword(parse, "none") < 0
        && (!style_resolve_value(parse->sheet, parse->value,
                                 parse->value_length, resolved,
                                 sizeof(resolved), 0)
            || !style_transform_valid(parse->sheet, resolved))) return true;
    style_parse_transform_translation(parse->sheet, parse->value,
                                      parse->value_length, parse->style);
    *parse->mask |= S_TRANSFORM;
    return true;
}

/* A filter list (`text`, NUL-terminated) as operations. False for a value
   that is no filter list, which leaves the property as it was. */
TILEFINCH_OUT_OF_LINE bool style_parse_filter_ops(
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
        size_t open = at, name = at;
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
        if (kind > STYLE_FILTER_OPACITY
            && !span_case_equal(text + name, open - name, "blur")
            && !span_case_equal(text + name, open - name, "drop-shadow")
            && !span_case_equal(text + name, open - name, "url"))
            return false;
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

/* The drop-shadow() of a filter list with the largest blur, as the box shadow
   an opaque box casts the same way: its blur names a standard deviation, half
   of what a box shadow's does. */
static TILEFINCH_OUT_OF_LINE StyleBoxShadow style_filter_drop_shadow(
    Stylesheet *sheet, const char *text)
{
    StyleBoxShadow softest = {0};
    static const char name[] = "drop-shadow(";
    for (const char *at = text; *at != '\0'; at++) {
        if (strncasecmp(at, name, sizeof(name) - 1u) != 0) continue;
        at += sizeof(name) - 1u;
        size_t length = 0;
        for (int depth = 1; at[length] != '\0'; length++) {
            if (at[length] == '(') depth++;
            else if (at[length] == ')' && --depth == 0) break;
        }
        const StyleBoxShadow *shadows = NULL;
        uint8_t count = 0;
        if (!style_parse_box_shadow(sheet, at, length, true, &shadows, &count)
            || count != 1) continue;
        StyleBoxShadow shadow = shadows[0];
        int blur = 2 * style_box_shadow_blur(&shadow);
        if (blur > STYLE_BOX_SHADOW_BLUR_LIMIT)
            blur = STYLE_BOX_SHADOW_BLUR_LIMIT;
        shadow.blur = (uint8_t) (
            (shadow.blur & ~STYLE_BOX_SHADOW_BLUR_MASK) | (unsigned) blur);
        if (softest.argb == 0
            || blur > style_box_shadow_blur(&softest)) softest = shadow;
    }
    return softest;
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
        StyleBoxShadow shadow = style_filter_drop_shadow(parse->sheet,
                                                         resolved);
        if (memcmp(paint.filter_ops, ops, sizeof(ops)) != 0
            || memcmp(&paint.drop_shadow, &shadow, sizeof(shadow)) != 0) {
            memcpy(paint.filter_ops, ops, sizeof(ops));
            paint.drop_shadow = shadow;
            (void) style_apply_paint_stack(
                parse->sheet, parse->style, &paint, NULL);
        }
        *parse->mask_high |= S2_FILTER;
    } else if (span_equal(parse->name, parse->name_length, "contain")) {
        unsigned kinds = !active ? 1u : style_word_set(
            resolved, strlen(resolved),
            "none|strict|content|size|inline-size|layout|style|paint");
        if (kinds == 0 || ((kinds & 7u) != 0 && (kinds & (kinds - 1u)) != 0)
            || (kinds & 0x18u) == 0x18u) return true;
        ComputedStyle *style = parse->style;
        style->contain_size = (kinds & 0xau) != 0;
        style->contain_inline_size = (kinds & 0x10u) != 0;
        style->has_layout_containment = (kinds & 0xa6u) != 0;
        style->contain_words = (kinds & 0xe6u) == 0xe0u ? 0
            : (kinds & 0xa0u) == 0 ? (kinds & 0x40u) != 0
            : ((kinds & 0x20u) != 0) | ((kinds & 0x80u) != 0) << 1;
        *parse->mask_high |= S2_CONTAIN;
    } else {
        size_t length = strlen(resolved), cursor = 0, start = 0, end = 0;
        if (!active && style_word_set(resolved, length, "none|normal") != 0)
            return true;
        while (active && style_next_top_level(resolved, length, ',', &cursor,
                                              &start, &end)) {
            const char *item = resolved + start;
            size_t size = end - start;
            trim(&item, &size);
            if (!style_is_identifier(item, size)
                || style_word_set(item, size, "auto|none|will-change") != 0)
                return true;
        }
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
    bool inherits = span_case_equal(parse->value, parse->value_length,
                                    "inherit")
        || span_case_equal(parse->value, parse->value_length, "unset");
    int keyword = style_declared_keyword(
        parse, "auto|none|all|visible|fill|stroke|painted|visiblepainted"
               "|visiblefill|visiblestroke|bounding-box");
    if (keyword < 0) return true;
    parse->style->pointer_events_none = keyword == 1;
    parse->style->pointer_events_inherit = inherits;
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
            int order = 0;
            if (style_integer_value(resolved, &order)) {
                style->order = order;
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

static bool style_property_mask(const StylePropertyParse *parse)
{
    if (style_parse_mask_shorthand(
            parse->sheet, parse->value, parse->value_length, parse->style)) {
        *parse->mask |= S_MASK_IMAGE;
        *parse->mask_high |= S2_MASK_SIZE | S2_MASK_POSITION
            | S2_MASK_REPEAT | S2_BACKGROUND_BOX;
    }
    return true;
}

static bool style_property_border_spacing(const StylePropertyParse *parse)
{
    char resolved[STYLE_CUSTOM_RESOLVED_CAPACITY];
    if (!style_resolve_value(parse->sheet, parse->value,
                             parse->value_length, resolved,
                             sizeof(resolved), 0)) return true;
    double sides[2] = {0.0, 0.0};
    size_t length = strlen(resolved), cursor = 0, at = 0, end = 0, count = 0;
    while (style_next_top_level_token(resolved, length, &cursor, &at, &end)) {
        double *side = &sides[count];
        if (count++ == 2u
            || !style_math_length(parse->sheet, resolved + at, end - at, NULL,
                                  side, NULL)) return true;
        if (*side < 0.0) {
            if (resolved[end - 1u] != ')') return true;
            *side = 0.0;
        }
    }
    if (count == 0) return true;
    double first = sides[0], second = sides[count - 1u];
    StylePaintStack stack = style_paint_stack_copy(parse->sheet, parse->style);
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

/* A list-style-type value: a ListStyleType, or -1 for a word that names
   none. */
static int style_list_style_type(const StylePropertyParse *word)
{
    static const uint8_t types[] = {
        LIST_STYLE_DISC, LIST_STYLE_NONE, LIST_STYLE_DECIMAL,
        LIST_STYLE_DECIMAL_LEADING_ZERO, LIST_STYLE_LOWER_ALPHA,
        LIST_STYLE_LOWER_ALPHA, LIST_STYLE_UPPER_ALPHA,
        LIST_STYLE_UPPER_ALPHA, LIST_STYLE_LOWER_ROMAN,
        LIST_STYLE_UPPER_ROMAN, LIST_STYLE_CIRCLE, LIST_STYLE_SQUARE,
        LIST_STYLE_DISCLOSURE_CLOSED, LIST_STYLE_DISCLOSURE_OPEN
    };
    /* `revert` is the element's own default marker. */
    if (word->value_length >= 6u
        && strncasecmp(word->value, "revert", 6) == 0) return LIST_STYLE_AUTO;
    int keyword = style_declared_keyword(
        word, "disc|none|decimal|decimal-leading-zero|lower-alpha"
              "|lower-latin|upper-alpha|upper-latin|lower-roman|upper-roman"
              "|circle|square|disclosure-closed|disclosure-open");
    if (keyword >= 0) return types[keyword];
    unsigned char first = (unsigned char) word->value[0];
    return first == '"' || first == '\''
        || style_is_identifier(word->value, word->value_length)
        ? LIST_STYLE_NAMED : -1;
}

/* The STYLE_MARK_LIST_TYPE of a counter style's name or a marker string. */
static const char *style_list_type_mark(Stylesheet *sheet, const char *text,
                                        size_t length)
{
    if (text[0] != '"' && text[0] != '\'')
        return style_store_generated_text(sheet, text, length);
    char small[STYLE_GENERATED_TEXT_CAPACITY];
    size_t room = length * 2u + 2u;
    char *mark = room <= sizeof(small) ? small : style_long_value(sheet, room);
    if (mark == NULL) return NULL;
    mark[0] = '"';
    return style_store_generated_text(
        sheet, mark,
        1u + style_decode_generated_text(text, mark + 1, room - 1u));
}

static bool style_property_list_style(const StylePropertyParse *parse)
{
    bool shorthand = parse->name_length == 10;
    bool position_only = parse->name_length == 19;
    bool image_only = parse->name_length == 16;
    bool typed = !position_only && !image_only;
    if (style_inherited_in_place(
            parse, (shorthand || position_only ? S2_LIST_STYLE_POSITION : 0)
                | (shorthand || image_only ? S2_LIST_STYLE_IMAGE : 0))) {
        if (typed) *parse->inherit_mask |= S_LIST_STYLE;
        return true;
    }
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *resolved = style_resolve_text(parse->sheet, parse->value,
                                        parse->value_length, small);
    if (resolved == NULL) return true;
    int type = LIST_STYLE_DISC, inside = -1;
    unsigned positions = 0, types = 0, images = 0, none = 0;
    const char *image = NULL, *mark = NULL;
    StylePropertyParse word = *parse;
    size_t cursor = 0, start = 0, end = 0;
    while (style_next_top_level_token(resolved, strlen(resolved), &cursor,
                                      &start, &end)) {
        word.value = resolved + start;
        word.value_length = end - start;
        int position = position_only || shorthand
            ? style_declared_keyword(&word, "outside|inside") : -1;
        if (position >= 0) inside = position;
        else if (position_only) return true;
        if (position >= 0
            && !style_reset_keyword(word.value, word.value_length)) {
            positions++;
            continue;
        }
        if (!typed || shorthand) {
            if (style_names_image_function(word.value, word.value_length)) {
                images++;
                /* A gradient stays a marker without a picture. */
                (void) style_parse_image_url(parse->sheet, word.value,
                                             word.value_length, &image);
                continue;
            }
            if (image_only && style_declared_keyword(&word, "none") < 0)
                return true;
        }
        int parsed = image_only ? LIST_STYLE_NONE
            : style_list_style_type(&word);
        if (parsed < 0) return true;
        /* `none` beside a type names the image. */
        if (parsed == LIST_STYLE_NONE) none++;
        else types++;
        if (types == 0 || parsed != LIST_STYLE_NONE) type = parsed;
        if (parsed == LIST_STYLE_NAMED) {
            mark = style_list_type_mark(parse->sheet, word.value,
                                        word.value_length);
            if (mark == NULL) return true;
        }
    }
    if (positions > 1u || types > 1u || images > 1u
        || none + types + images > 1u + shorthand) return true;
    if (shorthand || position_only) {
        parse->style->list_style_inside = inside == 1;
        *parse->mask_high |= S2_LIST_STYLE_POSITION;
    }
    if (shorthand || image_only) {
        if (!style_set_mark(parse->sheet, parse->style, STYLE_MARK_LIST_IMAGE,
                            image)) return false;
        *parse->mask_high |= S2_LIST_STYLE_IMAGE;
    }
    if (typed) {
        if (!style_set_mark(parse->sheet, parse->style, STYLE_MARK_LIST_TYPE,
                            mark)) return false;
        parse->style->list_style_type = (uint8_t) type;
        *parse->mask |= S_LIST_STYLE;
        *parse->inherit_mask &= ~S_LIST_STYLE;
    }
    return true;
}

/* Whether quote marks are made at all; the pairs a page names are not kept. */
static bool style_property_quotes(const StylePropertyParse *parse)
{
    if (style_inherited_in_place(parse, S2_QUOTES)) return true;
    int keyword = style_declared_keyword(parse, "auto|none");
    if (keyword < 0
        && memchr(parse->value, '"', parse->value_length) == NULL
        && memchr(parse->value, '\'', parse->value_length) == NULL
        && memchr(parse->value, '(', parse->value_length) == NULL) return true;
    parse->style->quotes_none = keyword == 1;
    *parse->mask_high |= S2_QUOTES;
    return true;
}

/* Keeps a counter property as "name value name value". False only when memory
   refuses; an invalid value sets nothing. */
static bool style_property_counters(const StylePropertyParse *parse)
{
    static const char spaces[] = " \t\r\n\f";
    /* counter-set, counter-reset, counter-increment */
    bool increment = parse->name_length == 17;
    unsigned mark = increment ? STYLE_MARK_COUNTER_INCREMENT
        : parse->name_length == 11 ? STYLE_MARK_COUNTER_SET
        : STYLE_MARK_COUNTER_RESET;
    char small[STYLE_CUSTOM_RESOLVED_CAPACITY];
    char *at = style_resolve_text(parse->sheet, parse->value,
                                  parse->value_length, small);
    if (at == NULL) return true;
    at += strspn(at, spaces);
    const char *stored = NULL;
    size_t length = strlen(at);
    if (!span_case_equal(at, length, "none")
        && !style_reset_keyword(at, length)) {
        /* Each name may take a value of eleven characters. */
        size_t names = 1u, written = 0;
        for (const char *c = at; *c != '\0'; c++)
            names += strchr(spaces, *c) != NULL;
        size_t room = length + names * 13u + 1u;
        char *text = style_long_value(parse->sheet, room);
        if (text == NULL) return false;
        while (*at != '\0') {
            size_t name = strcspn(at, spaces);
            if (!style_is_identifier(at, name)
                || span_case_equal(at, name, "none")) return true;
            const char *spelled = at;
            at += name;
            at += strspn(at, spaces);
            int value = increment;
            char *end = at;
            long number = strtol(at, &end, 10);
            if (end != at && (*end == '\0' || strchr(spaces, *end) != NULL)) {
                value = number > INT_MAX ? INT_MAX
                    : number < INT_MIN ? INT_MIN : (int) number;
                at = end + strspn(end, spaces);
            }
            int wrote = snprintf(text + written, room - written, "%s%.*s %d",
                                 written == 0 ? "" : " ", (int) name, spelled,
                                 value);
            if (wrote < 0 || (size_t) wrote >= room - written) return true;
            written += (size_t) wrote;
        }
        if (written == 0) return true;
        stored = style_store_generated_text(parse->sheet, text, written);
        if (stored == NULL) return false;
    }
    if (!style_set_mark(parse->sheet, parse->style, mark, stored))
        return false;
    *parse->mask_high |= S2_COUNTER_RESET
        << (mark - STYLE_MARK_COUNTER_RESET);
    return true;
}
