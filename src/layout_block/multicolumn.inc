#define LAYOUT_MULTICOLUMN_LIMIT 1000u
#define LAYOUT_MULTICOLUMN_ITEM_LIMIT 2048u

typedef struct {
    size_t item_count;
    int column_width;
    int gap;
    /* The room for the columns without their gaps. */
    int available;
    uint16_t count;
    bool active;
    /* A child reaches across the columns. */
    bool spanned;
    /* Columns fill one after the other instead of evenly. */
    bool sequential;
} MulticolumnLayout;

static void multicolumn_trim(const char **text, size_t *length)
{
    while (*length != 0 && isspace((unsigned char) (*text)[0])) {
        (*text)++;
        (*length)--;
    }
    while (*length != 0
           && isspace((unsigned char) (*text)[*length - 1])) {
        (*length)--;
    }
}

static bool multicolumn_case_equal(const char *text, size_t length,
                                   const char *wanted)
{
    return strlen(wanted) == length
        && strncasecmp(text, wanted, length) == 0;
}

static bool multicolumn_parse_count(const char *text, size_t length,
                                    int *count)
{
    multicolumn_trim(&text, &length);
    if (length == 0 || length >= 16
        || multicolumn_case_equal(text, length, "auto")) return false;
    char copy[16];
    memcpy(copy, text, length);
    copy[length] = '\0';
    char *end = NULL;
    long parsed = strtol(copy, &end, 10);
    if (end == copy || *end != '\0' || parsed < 1
        || parsed > (long) LAYOUT_MULTICOLUMN_LIMIT) return false;
    *count = (int) parsed;
    return true;
}

/* `reference` is what a percentage is a part of, or -1 where there are
   none. */
static bool multicolumn_parse_length(const ComputedStyle *style,
                                     const char *text, size_t length,
                                     int reference, int *pixels)
{
    multicolumn_trim(&text, &length);
    if (length == 0 || length >= 48
        || multicolumn_case_equal(text, length, "auto")
        || multicolumn_case_equal(text, length, "normal")) return false;
    char copy[48];
    memcpy(copy, text, length);
    copy[length] = '\0';
    char *end = NULL;
    double value = strtod(copy, &end);
    if (end == copy || !isfinite(value) || value < 0.0) return false;
    double scale = 1.0;
    if (*end == '\0' || strcasecmp(end, "px") == 0) {
        scale = 1.0;
    } else if (strcasecmp(end, "em") == 0) {
        scale = (double) computed_style_font_size_fixed(style) / 64.0;
    } else if (strcasecmp(end, "rem") == 0) {
        scale = (double) computed_style_root_font_size_fixed(style) / 64.0;
    } else if (strcasecmp(end, "ch") == 0) {
        scale = (double) computed_style_font_size_fixed(style) / 128.0;
    } else if (strcmp(end, "%") == 0 && reference >= 0) {
        scale = (double) reference / 100.0;
    } else {
        return false;
    }
    double used = value * scale;
    if (!isfinite(used) || used > (double) LAYOUT_COORDINATE_LIMIT) return false;
    *pixels = (int) (used + 0.5);
    return true;
}

static bool multicolumn_inline_candidate(const Stylesheet *sheet,
                                         lxb_dom_node_t *node)
{
    if (sheet != NULL && sheet->block_inline_style_attributes
        && !document_style_attribute_cssom_authorized(node)) return false;
    size_t length = 0;
    const char *style = document_attribute(node, "style", &length);
    if (style == NULL) return false;
    static const char wanted[] = "column";
    for (size_t i = 0; i + sizeof(wanted) - 1u <= length; i++) {
        size_t j = 0;
        while (j < sizeof(wanted) - 1u
               && tolower((unsigned char) style[i + j])
                  == wanted[j]) j++;
        if (j == sizeof(wanted) - 1u) return true;
    }
    return false;
}

static void multicolumn_parse_shorthand(const ComputedStyle *style,
                                        const char *value,
                                        int *count, int *width)
{
    size_t length = strlen(value);
    for (size_t at = 0; at < length;) {
        while (at < length && isspace((unsigned char) value[at])) at++;
        size_t start = at;
        unsigned nesting = 0;
        while (at < length) {
            if (value[at] == '(') nesting++;
            else if (value[at] == ')' && nesting != 0) nesting--;
            else if (nesting == 0
                     && isspace((unsigned char) value[at])) break;
            at++;
        }
        if (at == start) break;
        int parsed = 0;
        if (multicolumn_parse_count(value + start, at - start, &parsed)) {
            *count = parsed;
        } else if (multicolumn_parse_length(
                       style, value + start, at - start, -1, &parsed)) {
            *width = parsed;
        }
    }
}

/* Whether the element's `name` has this keyword. */
static bool multicolumn_keyword(const Stylesheet *sheet, lxb_dom_node_t *node,
                                const char *name, const char *wanted)
{
    char value[96];
    if (node->type != LXB_DOM_NODE_TYPE_ELEMENT
        || !style_retained_presentation_value(
               sheet, node, name, strlen(name), value, sizeof(value)))
        return false;
    const char *text = value;
    size_t length = strlen(value);
    multicolumn_trim(&text, &length);
    return multicolumn_case_equal(text, length, wanted);
}

/* The width a child of the columns is laid out in. */
__attribute__((noinline))
static int multicolumn_child_width(const LayoutContext *context,
                                   const MulticolumnLayout *multi,
                                   lxb_dom_node_t *child, int content_width)
{
    return multi->spanned && multicolumn_keyword(context->sheet, child,
                                                 "column-span", "all")
        ? content_width : multi->column_width;
}

/* Where column `index` starts: the columns share the room to the pixel, and
   those past the last one, beside a box that is full, follow on. */
static int multicolumn_start(const MulticolumnLayout *multi, unsigned index)
{
    return layout_clamp_coordinate((int64_t) multi->available * index
                                       / multi->count
                                   + (int64_t) multi->gap * index);
}

/* Out of line: inlined, its frame would join the recursive block frame. */
__attribute__((noinline))
static MulticolumnLayout multicolumn_prepare(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, int content_width)
{
    MulticolumnLayout result = {0};
    if (context == NULL || context->sheet == NULL || node == NULL
        || style == NULL || content_width <= 0
        || (style->display != DISPLAY_BLOCK
            && style->display != DISPLAY_FLOW_ROOT
            && style->display != DISPLAY_INLINE_BLOCK)
        || (!context->sheet->has_multicolumn_rules
            && !multicolumn_inline_candidate(context->sheet, node))) {
        return result;
    }

    char shorthand[96] = {0};
    char count_value[96] = {0};
    char width_value[96] = {0};
    char gap_value[96] = {0};
    int requested_count = 0;
    int requested_width = 0;
    if (style_retained_presentation_value(
            context->sheet, node, "columns", 7,
            shorthand, sizeof(shorthand))) {
        multicolumn_parse_shorthand(
            style, shorthand, &requested_count, &requested_width);
    }
    if (style_retained_presentation_value(
            context->sheet, node, "column-count", 12,
            count_value, sizeof(count_value))) {
        int parsed = 0;
        requested_count = multicolumn_parse_count(
            count_value, strlen(count_value), &parsed) ? parsed : 0;
    }
    if (style_retained_presentation_value(
            context->sheet, node, "column-width", 12,
            width_value, sizeof(width_value))) {
        int parsed = 0;
        requested_width = multicolumn_parse_length(
            style, width_value, strlen(width_value), -1, &parsed) ? parsed : 0;
    }
    if (requested_count == 0 && requested_width == 0) return result;

    int gap = (computed_style_font_size_fixed(style) + 32) / 64;
    if (style_retained_presentation_value(
            context->sheet, node, "column-gap", 10,
            gap_value, sizeof(gap_value))) {
        int parsed = 0;
        if (multicolumn_parse_length(
                style, gap_value, strlen(gap_value), content_width,
                &parsed)) gap = parsed;
    }
    if (gap < 0) gap = 0;
    int64_t fit64 = requested_width > 0
        ? ((int64_t) content_width + (int64_t) gap)
              / ((int64_t) requested_width + (int64_t) gap)
        : (int64_t) requested_count;
    int fit = fit64 < 1 ? 1
        : fit64 > (int64_t) LAYOUT_MULTICOLUMN_LIMIT
            ? (int) LAYOUT_MULTICOLUMN_LIMIT : (int) fit64;
    int count = requested_count > 0
        ? requested_count : fit;
    if (requested_width > 0 && count > fit) count = fit;
    if (count < 2) return result;

    FlexItemIterator iterator;
    FlatItem item;
    flex_iterator_init(&iterator, context, node, style, NULL);
    iterator.source.include_whitespace = false;
    while (flex_iterator_next(&iterator, &item)) {
        if (item.style.out_of_flow || item.style.fixed_position) continue;
        if (item.anonymous_text || item.style.float_mode != FLOAT_NONE
            || !is_block_display(item.style.display)) {
            return (MulticolumnLayout) {0};
        }
        if (++result.item_count > LAYOUT_MULTICOLUMN_ITEM_LIMIT) {
            return (MulticolumnLayout) {0};
        }
        result.spanned = result.spanned || multicolumn_keyword(
            context->sheet, item.node, "column-span", "all");
        if ((result.item_count & 31u) == 0
            && !layout_cooperate(context, item.node)) {
            return (MulticolumnLayout) {0};
        }
    }
    if (result.item_count < 2) return (MulticolumnLayout) {0};
    if ((size_t) count > result.item_count) count = (int) result.item_count;
    int64_t available64 = (int64_t) content_width
        - (int64_t) gap * (int64_t) (count - 1);
    if (available64 < (int64_t) count) return (MulticolumnLayout) {0};
    result.column_width = (int) (available64 / count);
    result.gap = gap;
    result.available = (int) available64;
    result.count = (uint16_t) count;
    result.sequential = multicolumn_keyword(context->sheet, node,
                                            "column-fill", "auto");
    result.active = true;
    return result;
}

/* A balanced height must fit whole, non-fragmented items, not merely their
   average height. Keep the feasibility passes on cached integer heights so
   balancing does not repeatedly resolve styles or walk the DOM. */
static bool multicolumn_items_fit(const int *heights, size_t count,
                                  unsigned columns, int target)
{
    unsigned used_columns = 1;
    int used = 0;
    for (size_t i = 0; i < count; i++) {
        int height = heights[i];
        if (height > target) return false;
        if (used > target - height) {
            if (++used_columns > columns) return false;
            used = 0;
        }
        used += height;
    }
    return true;
}

/* The lines between the columns, down the middle of each gap. A dotted or
   dashed one is drawn solid. */
__attribute__((noinline))
static bool multicolumn_rules(LayoutContext *context, lxb_dom_node_t *node,
                              const ComputedStyle *style,
                              const MulticolumnLayout *multi,
                              unsigned columns, int x, int y, int height)
{
    static const char *const names[] = {
        "column-rule", "column-rule-width", "column-rule-style",
        "column-rule-color"
    };
    int width = 3;
    uint32_t color = UINT32_MAX;
    uint8_t alpha = 255;
    unsigned line = STYLE_BORDER_NONE;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char value[96];
        if (!style_retained_presentation_value(
                context->sheet, node, names[i], strlen(names[i]),
                value, sizeof(value))) continue;
        int part_width = 0;
        uint32_t part_color = UINT32_MAX;
        uint8_t part_alpha = 255;
        unsigned part_line = STYLE_BORDER_NONE;
        if (style_parse_border(context->sheet, value, strlen(value),
                &part_width, &part_color, &part_alpha, &part_line, 1u) == 0)
            continue;
        if (i == 0 || i == 1) width = part_width;
        if (i == 0 || i == 2) line = style_border_line_plain(part_line);
        if (i == 0 || i == 3) {
            color = part_color;
            alpha = part_alpha;
        }
    }
    if (line == STYLE_BORDER_NONE || width <= 0 || height <= 0) return true;
    if (color == UINT32_MAX) {
        color = style->color;
        alpha = style->color_alpha;
    }
    for (unsigned i = 1; i < columns; i++) {
        DrawCommand rule = {
            .type = DRAW_FILL_RECT,
            .x = x + multicolumn_start(multi, i)
                 - (multi->gap + width) / 2,
            .y = y, .width = width, .height = height,
            .color = color, .opacity_scale = alpha_opacity_scale(alpha)
        };
        if (layout_add_command(context->layout, rule) == NULL) return false;
    }
    return true;
}

/* The next item of the columns with its margins, if it was laid out. */
static LayoutNodeBox *multicolumn_next(LayoutContext *context,
                                       const MulticolumnLayout *multi,
                                       FlexItemIterator *iterator,
                                       FlatItem *item, int *outer,
                                       bool *spans)
{
    while (flex_iterator_next(iterator, item)) {
        if (item->style.out_of_flow || item->style.fixed_position) continue;
        LayoutNodeBox *box = layout_box_for_node_mutable(
            context->layout, item->node);
        if (box == NULL) continue;
        *spans = multi->spanned && multicolumn_keyword(
            context->sheet, item->node, "column-span", "all");
        resolve_margin(context->sheet, &item->style, multi->column_width);
        *outer = item->style.margin.top + box->height
                 + item->style.margin.bottom;
        if (*outer < 0) *outer = 0;
        return box;
    }
    return NULL;
}

/* The height of the columns that hold the items from the one `outer` high,
   which `iterator` stands behind, up to the next that reaches across them. */
static int multicolumn_balance(LayoutContext *context,
                               const MulticolumnLayout *multi,
                               FlexItemIterator iterator, int outer,
                               size_t count)
{
    int total = 0;
    int largest = 0;
    size_t height_count = 0;
    int *heights = budget_malloc(context->layout->budget,
                                 count * sizeof(*heights));
    FlatItem item;
    bool spans = false;
    do {
        total = layout_add_coordinate(total, outer);
        if (outer > largest) largest = outer;
        if (heights != NULL && height_count < count)
            heights[height_count++] = outer;
    } while (multicolumn_next(context, multi, &iterator, &item, &outer, &spans)
                 != NULL && !spans);
    int target = (int) (((int64_t) total + multi->count - 1) / multi->count);
    if (target < 1) target = 1;
    if (heights != NULL && height_count != 0) {
        int low = target > largest ? target : largest;
        int high = total > low ? total : low;
        /* At most 31 passes for the signed coordinate range, each bounded
           by LAYOUT_MULTICOLUMN_ITEM_LIMIT. An optional allocation refusal
           retains the prior conservative average-height placement. */
        while (low < high) {
            int middle = low + (high - low) / 2;
            if (multicolumn_items_fit(heights, height_count,
                                      multi->count, middle)) high = middle;
            else low = middle + 1;
        }
        target = low;
    }
    budget_free(context->layout->budget, heights);
    return target;
}

__attribute__((noinline))
static bool multicolumn_redistribute(
    LayoutContext *context, lxb_dom_node_t *node,
    const ComputedStyle *style, const MulticolumnLayout *multi,
    int content_x, int content_top, int definite_height, int *flow_bottom)
{
    if (multi == NULL || !multi->active || flow_bottom == NULL) return true;
    bool rtl = computed_style_direction_rtl(style);
    size_t item_index = 0;
    int top = content_top;
    int bottom = content_top;
    FlexItemIterator iterator;
    FlatItem item;
    int outer = 0;
    bool spans = false;
    flex_iterator_init(&iterator, context, node, style, NULL);
    iterator.source.include_whitespace = false;
    LayoutNodeBox *box = multicolumn_next(context, multi, &iterator, &item,
                                          &outer, &spans);
    while (box != NULL) {
        if (spans) {
            translate_node_subtree(
                context->layout, item.node,
                content_x + item.style.margin.left - box->x,
                top + item.style.margin.top - box->y);
            top = bottom = layout_add_coordinate(top, outer);
            item_index++;
            box = multicolumn_next(context, multi, &iterator, &item, &outer,
                                   &spans);
            continue;
        }
        int room = definite_height <= 0 ? 0 : layout_subtract_coordinate(
            layout_add_coordinate(content_top, definite_height), top);
        if (definite_height > 0 && room < 1) room = 1;
        int target = room > 0 && multi->sequential ? room
            : multicolumn_balance(context, multi, iterator, outer,
                                  multi->item_count > item_index
                                      ? multi->item_count - item_index : 1u);
        if (room > 0 && target > room) target = room;
        unsigned column = 0;
        int used = 0;
        int maximum = 0;
        while (box != NULL && !spans) {
            /* The last columns stay empty when the earlier ones hold it
               all. What a full box has no column for goes beside it. */
            if ((column + 1u < multi->count || room > 0) && used != 0
                && (outer > target || used > target - outer)) {
                if (used > maximum) maximum = used;
                column++;
                used = 0;
            }
            int start = multicolumn_start(multi, column);
            int target_x = content_x + item.style.margin.left
                + (rtl ? multicolumn_start(multi, multi->count - 1u) - start
                       : start);
            int target_y = top + used + item.style.margin.top;
            int dx = target_x - box->x;
            int dy = target_y - box->y;
            if (dx != 0 || dy != 0)
                translate_node_subtree(context->layout, item.node, dx, dy);
            used = layout_add_coordinate(used, outer);
            item_index++;
            if ((item_index & 31u) == 0
                && !layout_cooperate(context, item.node)) return false;
            box = multicolumn_next(context, multi, &iterator, &item, &outer,
                                   &spans);
        }
        if (used > maximum) maximum = used;
        bottom = layout_add_coordinate(top, maximum);
        /* Columns fill from the other side in right-to-left text. */
        int first = rtl
            ? multicolumn_start(multi, multi->count - 1u)
                  - multicolumn_start(multi, column)
            : 0;
        if (!multicolumn_rules(
                context, node, style, multi, column + 1u, content_x + first,
                top, room > 0 && box == NULL ? room : maximum)) return false;
        top = bottom;
    }
    *flow_bottom = bottom;
    return true;
}
