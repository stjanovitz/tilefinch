/* Lightweight bounded SVG <text> / <tspan> capture and rasterization.
   NanoSVG skips <text> elements; capturing them here keeps labels such as
   clock dials, badges, and diagrams visible on the PSP. Text is drawn with
   the application's faces, or with the 5x7 face below when none is loaded. */

#define SVG_TEXT_STACK_LIMIT 8u
/* How far a face without an italic leans, for each unit of height. */
#define SVG_TEXT_SLANT 0.2f

typedef struct {
    float x, y, dx, dy;
    float font_size;
    float xform[6];
    uint32_t color, stroke;
    uint8_t opacity, stroke_opacity;
    float stroke_width;
    SvgTextStyle style;
    /* textLength in user units, or 0: the width the text is spread to. */
    float text_length;
    bool visible;
    bool has_x;
    bool has_y;
    uint16_t group_id;
    const NSVGshape *after_shape;
    const NSVGshape *before_visible_shape;
    /* The lists of x and y, a place for each character, or NULL. */
    const char *places[2];
    /* textPath: the outlines the text runs along, and where it starts. */
    const NSVGpath *path;
    float path_start;
    char *text;
    size_t length, capacity;
} SvgTextRun;

typedef struct SvgTextList {
    SvgTextRun *items;
    size_t count, capacity;
    SvgTextRun style_stack[SVG_TEXT_STACK_LIMIT];
    unsigned depth_stack[SVG_TEXT_STACK_LIMIT];
    size_t stack_depth;
    uint16_t next_group_id;
    /* The run that content is added to, or none. */
    SvgTextRun *active;
    size_t paint_cursor;
    /* Shapes and the text between them are composited premultiplied; the
       rasterizer then converts the pixels, so the text after them is not. */
    bool straight_alpha;
    unsigned char *raster_pixels;
    int raster_width;
    int raster_height;
    float raster_scale;
    bool cursor_valid;
    uint16_t cursor_group;
    /* Where the next run of the same <text> goes on, in its units. */
    float cursor_x;
    float cursor_y;
} SvgTextList;

static size_t svg_text_count(const SvgViewportParser *context)
{
    return context->texts == NULL ? 0 : context->texts->count;
}

static void svg_text_move(SvgViewportParser *context, size_t from,
                          const float move[2])
{
    for (size_t i = from; i < svg_text_count(context); i++) {
        context->texts->items[i].xform[4] += move[0];
        context->texts->items[i].xform[5] += move[1];
    }
}

static const uint8_t svg_font5x7[96][7] = {
    [' '-' ']={0,0,0,0,0,0,0},       ['!'-' ']={4,4,4,4,4,0,4},
    ['"'-' ']={10,10,0,0,0,0,0},     ['#'-' ']={10,31,10,10,31,10,0},
    ['$'-' ']={4,15,20,14,5,30,4},   ['%'-' ']={25,26,2,4,8,11,19},
    ['&'-' ']={12,18,20,8,21,18,13}, ['\''-' ']={4,4,0,0,0,0,0},
    ['('-' ']={2,4,8,8,8,4,2},       [')'-' ']={8,4,2,2,2,4,8},
    ['*'-' ']={0,4,21,14,21,4,0},    ['+'-' ']={0,4,4,31,4,4,0},
    [','-' ']={0,0,0,0,6,6,4},       ['-'-' ']={0,0,0,31,0,0,0},
    ['.'-' ']={0,0,0,0,0,6,6},       ['/'-' ']={1,2,4,8,16,0,0},
    ['0'-' ']={14,17,19,21,25,17,14},['1'-' ']={4,12,4,4,4,4,14},
    ['2'-' ']={14,17,1,2,4,8,31},    ['3'-' ']={30,1,1,14,1,1,30},
    ['4'-' ']={2,6,10,18,31,2,2},    ['5'-' ']={31,16,16,30,1,1,30},
    ['6'-' ']={14,16,16,30,17,17,14},['7'-' ']={31,1,2,4,8,8,8},
    ['8'-' ']={14,17,17,14,17,17,14},['9'-' ']={14,17,17,15,1,1,14},
    [':'-' ']={0,6,6,0,6,6,0},       [';'-' ']={0,6,6,0,6,6,4},
    ['<'-' ']={2,4,8,16,8,4,2},      ['='-' ']={0,0,31,0,31,0,0},
    ['>'-' ']={8,4,2,1,2,4,8},       ['?'-' ']={14,17,1,2,4,0,4},
    ['@'-' ']={14,17,23,21,23,16,14},
    ['A'-' ']={14,17,17,31,17,17,17},['B'-' ']={30,17,17,30,17,17,30},
    ['C'-' ']={14,17,16,16,16,17,14},['D'-' ']={30,17,17,17,17,17,30},
    ['E'-' ']={31,16,16,30,16,16,31},['F'-' ']={31,16,16,30,16,16,16},
    ['G'-' ']={14,17,16,23,17,17,15},['H'-' ']={17,17,17,31,17,17,17},
    ['I'-' ']={14,4,4,4,4,4,14},     ['J'-' ']={7,2,2,2,2,18,12},
    ['K'-' ']={17,18,20,24,20,18,17},['L'-' ']={16,16,16,16,16,16,31},
    ['M'-' ']={17,27,21,21,17,17,17},['N'-' ']={17,25,21,19,17,17,17},
    ['O'-' ']={14,17,17,17,17,17,14},['P'-' ']={30,17,17,30,16,16,16},
    ['Q'-' ']={14,17,17,17,21,18,13},['R'-' ']={30,17,17,30,20,18,17},
    ['S'-' ']={15,16,16,14,1,1,30},  ['T'-' ']={31,4,4,4,4,4,4},
    ['U'-' ']={17,17,17,17,17,17,14},['V'-' ']={17,17,17,17,17,10,4},
    ['W'-' ']={17,17,17,21,21,21,10},['X'-' ']={17,17,10,4,10,17,17},
    ['Y'-' ']={17,17,10,4,4,4,4},    ['Z'-' ']={31,1,2,4,8,16,31},
    ['['-' ']={14,8,8,8,8,8,14},     ['\\'-' ']={16,8,4,2,1,0,0},
    [']'-' ']={14,2,2,2,2,2,14},     ['^'-' ']={4,10,17,0,0,0,0},
    ['_'-' ']={0,0,0,0,0,0,31},      ['`'-' ']={8,4,0,0,0,0,0},
    ['a'-' ']={0,0,14,1,15,17,15},   ['b'-' ']={16,16,22,25,17,17,30},
    ['c'-' ']={0,0,14,16,16,17,14},  ['d'-' ']={1,1,13,19,17,17,15},
    ['e'-' ']={0,0,14,17,31,16,14},  ['f'-' ']={6,9,8,28,8,8,8},
    ['g'-' ']={0,15,17,17,15,1,14},  ['h'-' ']={16,16,22,25,17,17,17},
    ['i'-' ']={4,0,12,4,4,4,14},     ['j'-' ']={2,0,6,2,2,18,12},
    ['k'-' ']={16,16,18,20,24,20,18},['l'-' ']={12,4,4,4,4,4,14},
    ['m'-' ']={0,0,26,21,21,17,17},  ['n'-' ']={0,0,22,25,17,17,17},
    ['o'-' ']={0,0,14,17,17,17,14},  ['p'-' ']={0,0,30,17,30,16,16},
    ['q'-' ']={0,0,13,19,15,1,1},    ['r'-' ']={0,0,22,25,16,16,16},
    ['s'-' ']={0,0,14,16,14,1,30},   ['t'-' ']={8,8,28,8,8,9,6},
    ['u'-' ']={0,0,17,17,17,19,13},  ['v'-' ']={0,0,17,17,17,10,4},
    ['w'-' ']={0,0,17,17,21,21,10},  ['x'-' ']={0,0,17,10,4,10,17},
    ['y'-' ']={0,0,17,17,15,1,14},   ['z'-' ']={0,0,31,2,4,8,31},
    ['{'-' ']={2,4,4,8,4,4,2},       ['|'-' ']={4,4,4,4,4,4,4},
    ['}'-' ']={8,4,4,2,4,4,8},       ['~'-' ']={0,8,21,2,0,0,0}
};

static void svg_text_style_apply(SvgTextStyle *style, const char *name,
                                 const char *value)
{
    while (isspace((unsigned char) *value)) value++;
    size_t length = strcspn(value, ";!");
    while (length != 0 && (value[length - 1] == ' '
                           || value[length - 1] == '\t')) length--;
    /* These properties inherit. */
    if ((length == 7u && strncasecmp(value, "inherit", length) == 0)
        || (length == 5u && strncasecmp(value, "unset", length) == 0)) return;
    FontFamily family;
    uint16_t weight;
    if (strcmp(name, "text-anchor") == 0) {
        style->anchor = strncmp(value, "middle", 6) == 0 ? SVG_ANCHOR_MIDDLE
            : strncmp(value, "end", 3) == 0 ? SVG_ANCHOR_END
            : SVG_ANCHOR_START;
    } else if (strcmp(name, "font-family") == 0) {
        if (strncmp(value, SVG_FONT_FAMILY_MARK, 3) == 0)
            style->family = (uint8_t) atoi(value + 3);
        else if (style_platform_font_family(value, length, &family))
            style->family = (uint8_t) family;
    } else if (strcmp(name, "font-weight") == 0) {
        if (style_parse_font_weight_component(value, length, &weight))
            style->bold = weight >= 600;
    } else if (strcmp(name, "font-style") == 0) {
        style->italic = strncasecmp(value, "italic", 6) == 0
            || strncasecmp(value, "oblique", 7) == 0;
    } else if (strcmp(name, "visibility") == 0) {
        style->hidden = strncasecmp(value, "hidden", 6) == 0
            || strncasecmp(value, "collapse", 8) == 0;
    } else if (strncmp(value, "middle", 6) == 0) {
        style->baseline = SVG_BASELINE_MIDDLE;
    } else if (strncmp(value, "central", 7) == 0) {
        style->baseline = SVG_BASELINE_CENTRAL;
    } else {
        style->baseline = strncmp(value, "hanging", 7) == 0
                || strncmp(value, "text-before-edge", 16) == 0
                || strncmp(value, "before-edge", 11) == 0
            ? SVG_BASELINE_HANGING : SVG_BASELINE_ALPHABETIC;
    }
}

/* These properties inherit through every element, <g> and <svg> included. */
static void svg_text_style_read(SvgTextStyle *style, const char **attributes)
{
    static const char *const names[] = {
        "text-anchor", "font-family", "font-weight", "font-style",
        "dominant-baseline", "alignment-baseline", "visibility"
    };
    const char *declarations = NULL;
    for (unsigned i = 0; attributes[i] != NULL; i += 2) {
        const char *key = attributes[i];
        if (strcmp(key, "style") == 0) declarations = attributes[i + 1];
        if (*key != 't' && *key != 'f' && *key != 'd' && *key != 'a'
            && *key != 'v') continue;
        for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); n++)
            if (strcmp(key, names[n]) == 0)
                svg_text_style_apply(style, key, attributes[i + 1]);
    }
    if (declarations == NULL || (strstr(declarations, "font") == NULL
            && strstr(declarations, "text-anchor") == NULL
            && strstr(declarations, "baseline") == NULL
            && strstr(declarations, "visibility") == NULL)) return;
    for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); n++) {
        bool in_style = false;
        const char *value = svg_clip_attribute_from(attributes, names[n],
                                                    &in_style);
        if (in_style) svg_text_style_apply(style, names[n], value);
    }
}

/* The outlines of the element a textPath names, or NULL. */
static const NSVGpath *svg_text_path(SvgViewportParser *context,
                                     const char **attributes)
{
    const char *href = svg_raster_href(attributes);
    size_t start = 0, end = 0;
    if (href == NULL || href[0] != '#' || context->markup == NULL
        || !svg_use_find(context->markup, context->markup_length, href + 1,
                         &start, &end)) return NULL;
    char *source = svg_malloc(end - start + 1u);
    NSVGparser *parser = source == NULL ? NULL : nsvg__createParser();
    if (parser == NULL) return NULL;
    memcpy(source, context->markup + start, end - start);
    source[end - start] = '\0';
    parser->dpi = 96;
    nsvg__parseXML(source, nsvg__startElement, nsvg__endElement, NULL, parser);
    /* The outlines last as long as the document. */
    const NSVGpath *path = parser->image->shapes == NULL ? NULL
        : parser->image->shapes->paths;
    parser->image = NULL;
    nsvg__deleteParser(parser);
    return path;
}

/* One color for a gradient, which text is not painted with. */
static unsigned svg_text_gradient_color(NSVGparser *p, const char *id)
{
    NSVGgradientData *gradient = nsvg__findGradientData(p, id);
    for (unsigned i = 0; i < 8u && gradient != NULL && gradient->nstops == 0;
         i++) gradient = nsvg__findGradientData(p, gradient->ref);
    return gradient == NULL || gradient->nstops == 0 ? 0
        : gradient->stops[gradient->nstops / 2].color;
}

static uint8_t svg_text_opacity(uint32_t color, float opacity)
{
    float alpha = opacity * (float) (color >> 24) + 0.5f;
    return alpha <= 0.0f ? 0 : alpha >= 255.0f ? 255 : (uint8_t) alpha;
}

static bool svg_text_start(SvgViewportParser *context, const char *name,
                           const char **attributes)
{
    bool is_text = strcmp(name, "text") == 0;
    bool is_path = strcmp(name, "textPath") == 0;
    bool is_tspan = is_path || strcmp(name, "tspan") == 0;
    /* Text in <defs> is there for others to use. */
    if (!(is_text && context->parser->defsFlag == 0)
        && !(is_tspan && context->texts != NULL
             && context->texts->stack_depth != 0)) {
        return false;
    }
    NSVGparser *p = context->parser;
    if (p->attrHead >= NSVG_MAX_ATTR - 1) return true;
    if (context->texts == NULL) {
        context->texts = svg_malloc(sizeof(*context->texts));
        if (context->texts == NULL) return true;
        memset(context->texts, 0, sizeof(*context->texts));
    }
    SvgTextList *list = context->texts;
    if (list->stack_depth >= SVG_TEXT_STACK_LIMIT) return true;
    nsvg__pushAttr(p);
    nsvg__parseAttribs(p, attributes);
    SvgTextRun tmpl;
    memset(&tmpl, 0, sizeof(tmpl));
    if (is_tspan) {
        const SvgTextRun *parent = &list->style_stack[list->stack_depth - 1u];
        tmpl.x = parent->x;
        tmpl.y = parent->y;
        tmpl.font_size = parent->font_size;
        tmpl.group_id = parent->group_id;
        tmpl.path = parent->path;
    } else {
        tmpl.font_size = 16.0f;
        tmpl.group_id = ++list->next_group_id;
        tmpl.has_x = true;
        tmpl.has_y = true;
    }
    tmpl.style = context->text_styles[context->element_depth - 1u];
    NSVGattrib *attr = nsvg__getAttr(p);
    if (attr->fontSize > 0.0f) tmpl.font_size = attr->fontSize;
    memcpy(tmpl.xform, attr->xform, sizeof(tmpl.xform));
    tmpl.color = attr->hasFill == 2
        ? svg_text_gradient_color(p, attr->fillGradient)
        : nsvg__paintAlpha(attr->hasFill == 3 ? attr->color : attr->fillColor,
                           attr->fillOpacity);
    tmpl.stroke = attr->hasStroke == 2
        ? svg_text_gradient_color(p, attr->strokeGradient)
        : nsvg__paintAlpha(attr->hasStroke == 3 ? attr->color
                                                : attr->strokeColor,
                           attr->strokeOpacity);
    if (attr->hasFill != 0)
        tmpl.opacity = svg_text_opacity(tmpl.color, attr->opacity);
    if (attr->hasStroke != 0 && attr->strokeWidth > 0.0f) {
        tmpl.stroke_opacity = svg_text_opacity(tmpl.stroke, attr->opacity);
        tmpl.stroke_width = attr->strokeWidth;
    }
    tmpl.visible = attr->visible != 0 && !tmpl.style.hidden
        && (tmpl.opacity != 0 || tmpl.stroke_opacity != 0);
    for (unsigned i = 0; attributes[i] != NULL; i += 2) {
        const char *key = attributes[i], *val = attributes[i + 1];
        bool list_of = strpbrk(val, " ,") != NULL;
        if (strcmp(key, "x") == 0) {
            tmpl.x = nsvg__parseCoordinate(p, val, 0.0f, p->viewWidth);
            tmpl.has_x = true;
            if (list_of) tmpl.places[0] = val;
        } else if (strcmp(key, "y") == 0) {
            tmpl.y = nsvg__parseCoordinate(p, val, 0.0f, p->viewHeight);
            tmpl.has_y = true;
            if (list_of) tmpl.places[1] = val;
        } else if (strcmp(key, "dx") == 0) {
            tmpl.dx = nsvg__parseCoordinate(p, val, 0.0f, tmpl.font_size);
        } else if (strcmp(key, "dy") == 0) {
            tmpl.dy = nsvg__parseCoordinate(p, val, 0.0f, tmpl.font_size);
        } else if (strcmp(key, "textLength") == 0) {
            tmpl.text_length = nsvg__parseCoordinate(p, val, 0.0f,
                                                     p->viewWidth);
        }
    }
    if (is_path) {
        tmpl.path = svg_text_path(context, attributes);
        tmpl.has_x = tmpl.has_y = true;
        tmpl.x = tmpl.y = 0.0f;
        tmpl.visible &= tmpl.path != NULL;
        const char *start = svg_clip_attribute(attributes, "startOffset");
        if (start != NULL)
            tmpl.path_start = nsvg__parseCoordinate(
                p, start, 0.0f, nsvg__pathsLength(tmpl.path));
    }
    list->style_stack[list->stack_depth] = tmpl;
    list->depth_stack[list->stack_depth] = context->element_depth;
    list->stack_depth++;
    list->active = NULL;
    return true;
}

static bool svg_text_end(SvgViewportParser *context, const char *name)
{
    SvgTextList *list = context->texts;
    if (list == NULL || list->stack_depth == 0) return false;
    bool is_tspan = strcmp(name, "tspan") == 0
        || strcmp(name, "textPath") == 0;
    bool is_text = strcmp(name, "text") == 0;
    if (!is_text && !is_tspan) return false;
    if (context->element_depth != list->depth_stack[list->stack_depth - 1u]) {
        return false;
    }
    nsvg__popAttr(context->parser);
    list->stack_depth--;
    if (is_text && list->count != 0) {
        SvgTextRun *last = &list->items[list->count - 1u];
        if (last->group_id == list->style_stack[list->stack_depth].group_id
            && last->length != 0 && last->text[last->length - 1u] == ' ')
            last->text[--last->length] = '\0';
    }
    /* Any text following a closing </tspan> resumes the parent's style at the
       current pen position rather than resetting x/y to the parent origin. */
    if (list->stack_depth != 0) {
        list->style_stack[list->stack_depth - 1u].has_x = false;
        list->style_stack[list->stack_depth - 1u].has_y = false;
        list->style_stack[list->stack_depth - 1u].dx = 0.0f;
        list->style_stack[list->stack_depth - 1u].dy = 0.0f;
        list->style_stack[list->stack_depth - 1u].places[0] = NULL;
        list->style_stack[list->stack_depth - 1u].places[1] = NULL;
    }
    list->active = NULL;
    return true;
}

/* Drops the open text elements deeper than the current element. */
static void svg_text_unwind(SvgViewportParser *context)
{
    SvgTextList *list = context->texts;
    if (list == NULL) return;
    while (list->stack_depth != 0
           && list->depth_stack[list->stack_depth - 1u]
                  > context->element_depth) list->stack_depth--;
    list->active = NULL;
}

static SvgTextRun *svg_text_add_run(SvgViewportParser *context)
{
    SvgTextList *list = context->texts;
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 8u : list->capacity * 2u;
        SvgTextRun *items = svg_realloc(list->items,
                                        capacity * sizeof(*items));
        if (items == NULL) return NULL;
        list->items = items;
        list->capacity = capacity;
    }
    SvgTextRun *run = &list->items[list->count++];
    *run = list->style_stack[list->stack_depth - 1u];
    run->after_shape = context->parser->shapesTail;
    return run;
}

/* `text` is the parser's own, which this collapses in place. */
static void svg_text_content(SvgViewportParser *context, char *text)
{
    SvgTextList *list = context->texts;
    if (list == NULL || list->stack_depth == 0) return;
    svg_decode_references(text);
    size_t length = 0;
    for (const char *s = text; *s != '\0'; s++) {
        char c = *s == '\r' || *s == '\n' || *s == '\t' ? ' ' : *s;
        if (c == ' ' && length != 0 && text[length - 1u] == ' ') continue;
        text[length++] = c;
    }
    SvgTextRun *run = list->active;
    /* Spaces at the start of a <text>, or after another, collapse. */
    SvgTextRun *last = run != NULL ? run
        : list->count != 0 ? &list->items[list->count - 1u] : NULL;
    if (last != NULL && last->group_id
            != list->style_stack[list->stack_depth - 1u].group_id) last = NULL;
    if (length != 0 && text[0] == ' '
        && (last == NULL || last->length == 0
            || last->text[last->length - 1u] == ' ')) {
        text++;
        length--;
    }
    if (length == 0) return;
    /* A space alone goes with the text before it. */
    if (run == NULL && length == 1u && text[0] == ' '
        && last->text_length == 0.0f) run = last;
    else if (run == NULL) run = list->active = svg_text_add_run(context);
    if (run == NULL) return;
    if (length >= run->capacity - run->length) {
        size_t capacity = run->length + length + 8u;
        char *grown = svg_realloc(run->text, capacity);
        if (grown == NULL) return;
        run->text = grown;
        run->capacity = capacity;
    }
    memcpy(run->text + run->length, text, length);
    run->length += length;
    run->text[run->length] = '\0';
}

/* The run's units to pixels of the picture. */
static void svg_text_matrix(const SvgViewportParser *context,
                            const SvgTextRun *run, float scale, float matrix[6])
{
    memcpy(matrix, run->xform, sizeof(run->xform));
    nsvg__xformMultiply(matrix, (float *) context->root_transform);
    for (unsigned i = 0; i < 6u; i++) matrix[i] *= scale;
}

static float svg_text_run_font_px(const SvgViewportParser *context,
                                  const SvgTextRun *run, float scale)
{
    float matrix[6];
    svg_text_matrix(context, run, scale, matrix);
    return run->font_size * hypotf(matrix[0], matrix[1]);
}

typedef struct {
    const FontFace *face;
    FontFamily metric_family;
    bool synthetic_bold, bold, synthetic_italic;
    int size_fixed;
} SvgTextFace;

/* False when no application face is loaded: the text is drawn with the 5x7
   face. */
static bool svg_text_face(const SvgTextRun *run, float font_px,
                          SvgTextFace *used)
{
    const FontSet *fonts = font_set_published();
    FontFamily family = (FontFamily) run->style.family;
    used->face = font_set_face_variant(fonts, family, run->style.italic,
                                       run->style.bold);
    if (used->face == NULL || !used->face->loaded) return false;
    used->synthetic_italic = run->style.italic
        && used->face == font_set_face_variant(fonts, family, false,
                                               run->style.bold);
    used->metric_family = font_context_metric_family(NULL, family, used->face);
    used->bold = run->style.bold;
    used->synthetic_bold = used->bold
        && !font_set_face_is_bold(fonts, used->face);
    used->size_fixed = (int) (font_px * 64.0f + 0.5f);
    return true;
}

/* The advance of the character at `at`, in pixels, and its byte length.
   `face` is NULL for the 5x7 face. */
static float svg_text_advance(const SvgTextRun *run, const SvgTextFace *face,
                              float font_px, size_t at, unsigned *codepoint,
                              size_t *bytes)
{
    *bytes = font_utf8_next(run->text + at, run->length - at, codepoint);
    if (*bytes == 0) *bytes = 1;
    if (face == NULL) return font_px * 0.72f * (6.0f / 7.0f);
    int width = font_text_width_for_family_at_size_fixed(
        face->face, face->metric_family, run->text + at, *bytes,
        face->size_fixed, face->synthetic_bold, face->bold);
    return width > 0 ? (float) width / 64.0f : 0.0f;
}

/* The run's advance, and the space textLength adds after each character. */
static float svg_text_width(const SvgViewportParser *context,
                            const SvgTextRun *run, float scale,
                            float *spacing)
{
    *spacing = 0.0f;
    float font_px = svg_text_run_font_px(context, run, scale);
    if (!(font_px >= 2.0f) || font_px > 256.0f) return 0.0f;
    SvgTextFace face;
    bool scalable = svg_text_face(run, font_px, &face);
    float width = 0.0f;
    unsigned count = 0, codepoint = 0;
    for (size_t at = 0, bytes = 0; at < run->length; at += bytes, count++)
        width += svg_text_advance(run, scalable ? &face : NULL, font_px, at,
                                  &codepoint, &bytes);
    float target = run->text_length * font_px / run->font_size;
    if (target > 0.0f && count > 1u) {
        *spacing = (target - width) / (float) (count - 1u);
        width = target;
    }
    return width;
}

static void svg_text_blend(unsigned char *dst, uint32_t color, unsigned a,
                           bool straight)
{
    if (a == 0) return;
    unsigned under = (dst[3] * (255u - a) + 127u) / 255u;
    for (unsigned i = 0; i < 3; i++) {
        unsigned source = (color >> (8u * i)) & 0xffu;
        dst[i] = (unsigned char) (straight
            ? (source * a + dst[i] * under + (a + under) / 2u) / (a + under)
            : (source * a + dst[i] * (255u - a) + 127u) / 255u);
    }
    dst[3] = (unsigned char) (a + under > 255u ? 255u : a + under);
}

static void svg_text_paint_glyph(const SvgTextList *list,
                                 const SvgTextRun *run,
                                 const SvgTextFace *face, unsigned codepoint,
                                 int pen, int baseline)
{
    /* What a face caches outlives the picture, so it is not its scratch. */
    BudgetAllocationOwner scratch = budget_allocation_owner_enter(
        svg_budget, svg_caller_owner);
    FontGlyph glyph = {0};
    if (font_glyph_load_at_size(face->face, codepoint, face->size_fixed,
                                face->synthetic_bold, &glyph)) {
        for (int row = 0; glyph.pixels != NULL && row < glyph.height; row++) {
            int y = baseline + glyph.y_offset + row;
            if (y < 0 || y >= list->raster_height) continue;
            for (int column = 0; column < glyph.width; column++) {
                int x = pen + glyph.x_offset + column;
                if (x < 0 || x >= list->raster_width) continue;
                unsigned coverage = glyph.pixels[
                    (size_t) row * (size_t) glyph.width + (size_t) column];
                svg_text_blend(list->raster_pixels
                    + ((size_t) y * (size_t) list->raster_width
                       + (size_t) x) * 4u, run->color,
                    (coverage * run->opacity + 127u) / 255u,
                    list->straight_alpha);
            }
        }
        font_glyph_destroy(face->face, &glyph);
    }
    budget_allocation_owner_leave(svg_budget, scratch);
}

static void svg_text_paint_bitmap(const SvgTextList *list,
                                  const SvgTextRun *run, unsigned codepoint,
                                  float cx, float top_y, float glyph_h)
{
    float cell_w = glyph_h * (5.0f / 7.0f);
    if (codepoint < ' ' || codepoint > '~') codepoint = '?';
    const uint8_t *rows = svg_font5x7[codepoint - ' '];
    int bx0 = (int) floorf(cx);
    int by0 = (int) floorf(top_y);
    int bx1 = (int) ceilf(cx + cell_w);
    int by1 = (int) ceilf(top_y + glyph_h);
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > list->raster_width) bx1 = list->raster_width;
    if (by1 > list->raster_height) by1 = list->raster_height;
    for (int y = by0; y < by1; y++) {
        int row = (int) floorf(((float) y + 0.5f - top_y) * 7.0f / glyph_h);
        if (row < 0 || row >= 7 || rows[row] == 0) continue;
        for (int x = bx0; x < bx1; x++) {
            int col = (int) floorf(((float) x + 0.5f - cx) * 5.0f / cell_w);
            if (col < 0 || col >= 5
                || (rows[row] & (1u << (4 - col))) == 0) continue;
            svg_text_blend(list->raster_pixels
                + ((size_t) y * (size_t) list->raster_width + (size_t) x) * 4u,
                run->color, run->opacity, list->straight_alpha);
        }
    }
}

typedef struct {
    const unsigned char *pixels;
    int width, height;
} SvgGlyphInk;

/* The ink at a point between pixel centers. */
static float svg_glyph_sample(const SvgGlyphInk *ink, float x, float y)
{
    float left = floorf(x), top = floorf(y);
    if (!(left >= -1.0f && left < (float) ink->width && top >= -1.0f
          && top < (float) ink->height)) return 0.0f;
    float sum = 0.0f;
    for (int row = 0; row < 2; row++)
        for (int column = 0; column < 2; column++) {
            int at_x = (int) left + column, at_y = (int) top + row;
            if (at_x < 0 || at_y < 0 || at_x >= ink->width
                || at_y >= ink->height) continue;
            sum += ink->pixels[(size_t) at_y * (size_t) ink->width
                               + (size_t) at_x]
                * (column == 0 ? 1.0f - (x - left) : x - left)
                * (row == 0 ? 1.0f - (y - top) : y - top);
        }
    return sum;
}

/* The outline of width 2 * radius: where ink and no ink are that near. */
static float svg_glyph_edge(const SvgGlyphInk *ink, float x, float y,
                            float radius)
{
    static const float ways[8][2] = {
        {1.0f, 0.0f}, {0.707f, 0.707f}, {0.0f, 1.0f}, {-0.707f, 0.707f},
        {-1.0f, 0.0f}, {-0.707f, -0.707f}, {0.0f, -1.0f}, {0.707f, -0.707f}
    };
    float most = svg_glyph_sample(ink, x, y), least = most;
    int steps = radius > 2.0f ? (int) fminf(ceilf(radius / 2.0f), 8.0f) : 1;
    for (int step = 1; step <= steps; step++)
        for (unsigned i = 0; i < 8u; i++) {
            float reach = radius * (float) step / (float) steps;
            float value = svg_glyph_sample(ink, x + ways[i][0] * reach,
                                           y + ways[i][1] * reach);
            most = fmaxf(most, value);
            least = fminf(least, value);
        }
    return most - least;
}

/* Paints a glyph whose origin is matrix[4], matrix[5]; the rest of `matrix`
   takes the pixels of its bitmap to those of the picture. */
static void svg_text_paint_turned(const SvgTextList *list,
                                  const SvgTextRun *run,
                                  const SvgTextFace *face, unsigned codepoint,
                                  float matrix[6], float radius)
{
    float inverse[6];
    float area = matrix[0] * matrix[3] - matrix[1] * matrix[2];
    if (!isfinite(area) || fabsf(area) < 1e-6f) return;
    nsvg__xformInverse(inverse, matrix);
    BudgetAllocationOwner scratch = budget_allocation_owner_enter(
        svg_budget, svg_caller_owner);
    FontGlyph glyph = {0};
    if (font_glyph_load_at_size(face->face, codepoint, face->size_fixed,
                                face->synthetic_bold, &glyph)) {
        SvgGlyphInk ink = {glyph.pixels, glyph.width, glyph.height};
        float margin = radius + 1.0f;
        float bounds[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
        for (unsigned corner = 0; corner < 4u; corner++) {
            float at[2];
            nsvg__xformPoint(&at[0], &at[1],
                (float) glyph.x_offset
                    + ((corner & 1u) ? (float) glyph.width + margin : -margin),
                (float) glyph.y_offset
                    + ((corner & 2u) ? (float) glyph.height + margin : -margin),
                matrix);
            for (unsigned axis = 0; axis < 2u; axis++) {
                bounds[axis] = fminf(bounds[axis], at[axis]);
                bounds[axis + 2u] = fmaxf(bounds[axis + 2u], at[axis]);
            }
        }
        if (isfinite(bounds[0]) && isfinite(bounds[1])
            && isfinite(bounds[2]) && isfinite(bounds[3])
            && bounds[0] < (float) list->raster_width
            && bounds[1] < (float) list->raster_height
            && bounds[2] > 0.0f && bounds[3] > 0.0f) {
            int left = (int) fminf((float) list->raster_width,
                                   fmaxf(0.0f, floorf(bounds[0])));
            int top = (int) fminf((float) list->raster_height,
                                  fmaxf(0.0f, floorf(bounds[1])));
            int right = (int) fmaxf(0.0f,
                                    fminf((float) list->raster_width,
                                          ceilf(bounds[2])));
            int bottom = (int) fmaxf(0.0f,
                                     fminf((float) list->raster_height,
                                           ceilf(bounds[3])));
            for (int y = top; glyph.pixels != NULL && y < bottom; y++)
                for (int x = left; x < right; x++) {
                    float at_x, at_y;
                    nsvg__xformPoint(&at_x, &at_y, (float) x + 0.5f,
                                     (float) y + 0.5f, inverse);
                    at_x -= (float) glyph.x_offset + 0.5f;
                    at_y -= (float) glyph.y_offset + 0.5f;
                    unsigned char *pixel = list->raster_pixels
                        + ((size_t) y * (size_t) list->raster_width
                           + (size_t) x) * 4u;
                    if (run->opacity != 0)
                        svg_text_blend(pixel, run->color, (unsigned) (
                            svg_glyph_sample(&ink, at_x, at_y)
                            * (float) run->opacity / 255.0f + 0.5f),
                            list->straight_alpha);
                    if (radius > 0.0f)
                        svg_text_blend(pixel, run->stroke, (unsigned) (
                            svg_glyph_edge(&ink, at_x, at_y, radius)
                            * (float) run->stroke_opacity / 255.0f + 0.5f),
                            list->straight_alpha);
                }
        }
        font_glyph_destroy(face->face, &glyph);
    }
    budget_allocation_owner_leave(svg_budget, scratch);
}

/* The number at `index` of a list of coordinates, or false past its end. */
static bool svg_text_place(const char *list, size_t index, float *value)
{
    for (size_t i = 0; list != NULL; i++) {
        list += strspn(list, " ,\t\r\n");
        if (strchr("+-.0123456789", *list) == NULL || *list == '\0')
            return false;
        if (i == index) {
            *value = nsvg__atof(list);
            return true;
        }
        list += strcspn(list, " ,\t\r\n\"'<");
    }
    return false;
}

/* The point `along` the outlines and the way they run there; false past
   their ends. */
static bool svg_text_path_point(const NSVGpath *path, float along,
                                float point[2], float way[2])
{
    enum { STEPS = 12 };
    if (!(along >= 0.0f)) return false;
    for (; path != NULL; path = path->next)
        for (int i = 0; i + 3 < path->npts; i += 3) {
            const float *c = path->pts + i * 2;
            float from[2] = {c[0], c[1]};
            for (int step = 1; step <= STEPS; step++) {
                float t = (float) step / STEPS, u = 1.0f - t, to[2];
                for (unsigned axis = 0; axis < 2u; axis++)
                    to[axis] = u * u * u * c[axis]
                        + 3.0f * u * u * t * c[2u + axis]
                        + 3.0f * u * t * t * c[4u + axis]
                        + t * t * t * c[6u + axis];
                float length = hypotf(to[0] - from[0], to[1] - from[1]);
                if (length > 0.0f && along <= length) {
                    for (unsigned axis = 0; axis < 2u; axis++) {
                        way[axis] = (to[axis] - from[axis]) / length;
                        point[axis] = from[axis] + way[axis] * along;
                    }
                    return true;
                }
                along -= length;
                from[0] = to[0];
                from[1] = to[1];
            }
        }
    return false;
}

static void svg_text_paint_run(const SvgViewportParser *context,
                               SvgTextList *list, size_t index)
{
    float scale = list->raster_scale;
    if (list->raster_pixels == NULL || list->raster_width <= 0
        || list->raster_height <= 0 || !(scale > 0.0f)) return;
    const SvgTextRun *run = &list->items[index];
    if (run->length == 0) return;
    float matrix[6];
    svg_text_matrix(context, run, scale, matrix);
    float unit = hypotf(matrix[0], matrix[1]);
    float font_px = run->font_size * unit;
    if (!(font_px >= 2.0f) || font_px > 256.0f) return;
    /* From here the pen is in the run's own units, and `unit` pixels make
       one of them. */
    float spacing = 0.0f;
    float width = svg_text_width(context, run, scale, &spacing);
    bool continues = list->cursor_valid && list->cursor_group == run->group_id;
    float x = run->has_x || !continues ? run->x : list->cursor_x;
    float y = run->has_y || !continues ? run->y : list->cursor_y;
    x += run->dx + run->path_start;
    y += run->dy;
    if ((run->has_x || !continues) && run->style.anchor != SVG_ANCHOR_START) {
        /* The runs that go on from this one are anchored with it. */
        float chunk = width;
        for (size_t j = index + 1u; j < list->count; j++) {
            const SvgTextRun *next = &list->items[j];
            if (next->group_id != run->group_id || next->has_x) break;
            float next_spacing = 0.0f;
            chunk += svg_text_width(context, next, scale, &next_spacing);
        }
        x -= (run->style.anchor == SVG_ANCHOR_MIDDLE ? chunk * 0.5f : chunk)
            / unit;
    }
    SvgTextFace face;
    bool scalable = svg_text_face(run, font_px, &face);
    float glyph_h = font_px * 0.72f, drop = 0.0f;
    unsigned baseline = run->style.baseline;
    if (scalable) {
        float ascent = (float) font_ascent_at_size(face.face, face.size_fixed);
        float height = (float) font_metric_height_at_size(face.face,
                                                          face.size_fixed);
        /* Middle is half the x-height, central half the em box. */
        if (baseline == SVG_BASELINE_MIDDLE) drop = font_px * 0.26f;
        else if (baseline == SVG_BASELINE_CENTRAL)
            drop = ascent - height * 0.5f;
        else if (baseline == SVG_BASELINE_HANGING) drop = ascent * 0.8f;
    } else if (baseline == SVG_BASELINE_ALPHABETIC) {
        drop = -glyph_h * 0.85f;
    } else if (baseline != SVG_BASELINE_HANGING) {
        drop = -glyph_h * 0.5f;
    }
    float radius = scalable && run->stroke_opacity != 0
        ? run->stroke_width * unit * 0.5f : 0.0f;
    if (!isfinite(radius) || radius < 0.0f) radius = 0.0f;
    else if (radius > 64.0f) radius = 64.0f;
    bool slanted = scalable && face.synthetic_italic;
    bool upright = !slanted
        && run->path == NULL && radius == 0.0f && matrix[0] > 0.0f
        && fabsf(matrix[1]) < unit * 0.001f && fabsf(matrix[2]) < unit * 0.001f
        && fabsf(matrix[3] - matrix[0]) < unit * 0.02f;
    unsigned codepoint = 0;
    size_t at = 0, character = 0;
    for (size_t bytes = 0; at < run->length; at += bytes, character++) {
        (void) svg_text_place(run->places[0], character, &x);
        (void) svg_text_place(run->places[1], character, &y);
        float advance = svg_text_advance(run, scalable ? &face : NULL,
                                         font_px, at, &codepoint, &bytes)
            + spacing;
        float place[6] = {matrix[0] / unit, matrix[1] / unit,
                          matrix[2] / unit, matrix[3] / unit, 0.0f, 0.0f};
        nsvg__xformPoint(&place[4], &place[5], x, y + drop / unit, matrix);
        bool shown = run->visible && codepoint != ' ';
        if (run->path != NULL) {
            /* The middle of a character stands on the outline, turned. */
            float point[2], way[2], half = advance / unit * 0.5f;
            shown &= svg_text_path_point(run->path, x + half, point, way);
            if (shown) {
                float turn[6] = {way[0], way[1], -way[1], way[0], 0.0f, 0.0f};
                nsvg__xformMultiply(turn, place);
                memcpy(place, turn, sizeof(place));
                float from[2] = {
                    point[0] - way[0] * half - way[1] * (y + drop / unit),
                    point[1] - way[1] * half + way[0] * (y + drop / unit)
                };
                nsvg__xformPoint(&place[4], &place[5], from[0], from[1],
                                 matrix);
            }
        }
        x += advance / unit;
        /* textLength can spread the characters out of any picture. */
        if (!shown || !(fabsf(place[4]) < 65536.0f)
            || !(fabsf(place[5]) < 65536.0f)) continue;
        if (!scalable)
            svg_text_paint_bitmap(list, run, codepoint, place[4], place[5],
                                  glyph_h);
        else if (upright)
            svg_text_paint_glyph(list, run, &face, codepoint,
                                 (int) floorf(place[4] + 0.5f),
                                 (int) floorf(place[5] + 0.5f));
        else {
            if (slanted) {
                place[2] -= place[0] * SVG_TEXT_SLANT;
                place[3] -= place[1] * SVG_TEXT_SLANT;
            }
            svg_text_paint_turned(list, run, &face, codepoint, place, radius);
        }
    }
    list->cursor_valid = true;
    list->cursor_group = run->group_id;
    list->cursor_x = x;
    list->cursor_y = y;
}

/* Map each captured text run to the first visible shape strictly following it
   in document order so text paints interleaved with shapes. */
static void svg_text_prepare_order(SvgViewportParser *context,
                                   const NSVGimage *svg,
                                   unsigned char *pixels,
                                   int width, int height, float scale)
{
    if (context == NULL || context->texts == NULL) return;
    SvgTextList *list = context->texts;
    list->raster_pixels = pixels;
    list->raster_width = width;
    list->raster_height = height;
    list->raster_scale = scale;
    list->paint_cursor = 0;
    list->cursor_valid = false;
    list->straight_alpha = false;
    if (svg == NULL || list->count == 0) return;
    const NSVGshape *first_visible = NULL;
    for (const NSVGshape *s = svg->shapes; s != NULL; s = s->next) {
        if ((s->flags & NSVG_FLAGS_VISIBLE) != 0) {
            first_visible = s;
            break;
        }
    }
    for (size_t i = 0; i < list->count; i++) {
        const NSVGshape *after = list->items[i].after_shape;
        const NSVGshape *before = NULL;
        if (after == NULL) {
            before = first_visible;
        } else {
            for (const NSVGshape *s = after->next; s != NULL; s = s->next) {
                if ((s->flags & NSVG_FLAGS_VISIBLE) != 0) {
                    before = s;
                    break;
                }
            }
        }
        list->items[i].before_visible_shape = before;
    }
}

static void svg_text_paint_before_shape(const SvgViewportParser *context,
                                        const NSVGshape *shape)
{
    if (context == NULL || context->texts == NULL
        || context->texts->raster_pixels == NULL || shape == NULL) return;
    SvgTextList *list = context->texts;
    while (list->paint_cursor < list->count
           && list->items[list->paint_cursor].before_visible_shape == shape) {
        svg_text_paint_run(context, list, list->paint_cursor++);
    }
}

static void svg_text_paint_remaining(const SvgViewportParser *context)
{
    if (context == NULL || context->texts == NULL) return;
    SvgTextList *list = context->texts;
    list->straight_alpha = true;
    while (list->paint_cursor < list->count) {
        svg_text_paint_run(context, list, list->paint_cursor++);
    }
    list->raster_pixels = NULL;
}
