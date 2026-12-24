/* Lightweight bounded SVG <text> / <tspan> capture and rasterization.
   NanoSVG skips <text> elements; capturing them here keeps labels such as
   clock dials, badges, and diagrams visible on the PSP. Text is drawn with
   the application's faces, or with the 5x7 face below when none is loaded. */

#define SVG_TEXT_LIMIT 64u
#define SVG_TEXT_CHAR_LIMIT 64u
#define SVG_TEXT_STACK_LIMIT 8u

typedef struct {
    float x, y, dx, dy;
    float font_size;
    float xform[6];
    uint32_t color;
    uint8_t opacity;
    SvgTextStyle style;
    /* textLength in user units, or 0: the width the text is spread to. */
    float text_length;
    bool visible;
    bool has_x;
    bool has_y;
    uint16_t group_id;
    const NSVGshape *after_shape;
    const NSVGshape *before_visible_shape;
    char text[SVG_TEXT_CHAR_LIMIT];
    size_t length;
} SvgTextRun;

typedef struct SvgTextList {
    SvgTextRun items[SVG_TEXT_LIMIT];
    size_t count;
    SvgTextRun style_stack[SVG_TEXT_STACK_LIMIT];
    unsigned depth_stack[SVG_TEXT_STACK_LIMIT];
    size_t stack_depth;
    uint16_t next_group_id;
    size_t active_index;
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
    float cursor_x;
    float cursor_y;
} SvgTextList;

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
        if (style_platform_font_family(value, length, &family))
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

static bool svg_text_start(SvgViewportParser *context, const char *name,
                           const char **attributes)
{
    bool is_text = strcmp(name, "text") == 0;
    bool is_tspan = strcmp(name, "tspan") == 0;
    if (!is_text
        && !(is_tspan && context->texts != NULL
             && context->texts->stack_depth != 0)) {
        return false;
    }
    NSVGparser *p = context->parser;
    if (p->attrHead >= NSVG_MAX_ATTR - 1) return true;
    nsvg__pushAttr(p);
    nsvg__parseAttribs(p, attributes);
    if (context->texts == NULL) {
        context->texts = svg_malloc(sizeof(*context->texts));
        if (context->texts == NULL) return true;
        memset(context->texts, 0, sizeof(*context->texts));
        context->texts->active_index = SVG_TEXT_LIMIT;
    }
    SvgTextList *list = context->texts;
    if (list->stack_depth >= SVG_TEXT_STACK_LIMIT) return true;
    SvgTextRun tmpl;
    memset(&tmpl, 0, sizeof(tmpl));
    if (is_tspan && list->stack_depth != 0) {
        const SvgTextRun *parent = &list->style_stack[list->stack_depth - 1u];
        tmpl.x = parent->x;
        tmpl.y = parent->y;
        tmpl.font_size = parent->font_size;
        tmpl.group_id = parent->group_id;
    } else {
        tmpl.font_size = 12.0f;
        tmpl.group_id = ++list->next_group_id;
        tmpl.has_x = true;
        tmpl.has_y = true;
    }
    tmpl.style = context->text_styles[context->element_depth - 1u];
    NSVGattrib *attr = nsvg__getAttr(p);
    if (attr->fontSize > 0.0f) tmpl.font_size = attr->fontSize;
    memcpy(tmpl.xform, attr->xform, sizeof(tmpl.xform));
    tmpl.color = attr->fillColor;
    float alpha_f = attr->opacity * attr->fillOpacity;
    if (alpha_f < 0.0f) alpha_f = 0.0f;
    if (alpha_f > 1.0f) alpha_f = 1.0f;
    tmpl.opacity = (uint8_t) (alpha_f * 255.0f + 0.5f);
    tmpl.visible = attr->visible != 0 && attr->hasFill != 0
        && tmpl.opacity != 0 && !tmpl.style.hidden;
    for (unsigned i = 0; attributes[i] != NULL; i += 2) {
        const char *key = attributes[i], *val = attributes[i + 1];
        if (strcmp(key, "x") == 0) {
            tmpl.x = nsvg__parseCoordinate(p, val, 0.0f, p->viewWidth);
            tmpl.has_x = true;
        } else if (strcmp(key, "y") == 0) {
            tmpl.y = nsvg__parseCoordinate(p, val, 0.0f, p->viewHeight);
            tmpl.has_y = true;
        } else if (strcmp(key, "dx") == 0) {
            tmpl.dx = nsvg__parseCoordinate(p, val, 0.0f, tmpl.font_size);
        } else if (strcmp(key, "dy") == 0) {
            tmpl.dy = nsvg__parseCoordinate(p, val, 0.0f, tmpl.font_size);
        } else if (strcmp(key, "font-size") == 0) {
            float sz = nsvg__parseCoordinate(p, val, 0.0f, p->viewHeight);
            if (sz > 0.0f) tmpl.font_size = sz;
        } else if (strcmp(key, "textLength") == 0) {
            tmpl.text_length = nsvg__parseCoordinate(p, val, 0.0f,
                                                     p->viewWidth);
        }
    }
    list->style_stack[list->stack_depth] = tmpl;
    list->depth_stack[list->stack_depth] = context->element_depth;
    list->stack_depth++;
    list->active_index = SVG_TEXT_LIMIT;
    return true;
}

static bool svg_text_end(SvgViewportParser *context, const char *name)
{
    SvgTextList *list = context->texts;
    if (list == NULL || list->stack_depth == 0) return false;
    bool is_tspan = strcmp(name, "tspan") == 0;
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
    }
    list->active_index = SVG_TEXT_LIMIT;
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
    list->active_index = SVG_TEXT_LIMIT;
}

static void svg_text_content(SvgViewportParser *context, const char *text)
{
    SvgTextList *list = context->texts;
    if (list == NULL || list->stack_depth == 0 || text == NULL) return;
    char cleaned[SVG_TEXT_CHAR_LIMIT];
    size_t cleaned_len = 0;
    for (const char *s = text; *s != '\0'
         && cleaned_len + 1u < sizeof(cleaned); s++) {
        unsigned char c = (unsigned char) *s;
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c == ' ' && cleaned_len != 0
            && cleaned[cleaned_len - 1u] == ' ') continue;
        cleaned[cleaned_len++] = (char) c;
    }
    if (cleaned_len == 0) return;
    if (list->active_index >= SVG_TEXT_LIMIT) {
        /* Spaces at the start of a <text>, or after another, collapse. */
        const SvgTextRun *last = list->count != 0
            ? &list->items[list->count - 1u] : NULL;
        if (cleaned[0] == ' '
            && (last == NULL || last->length == 0
                || last->group_id
                       != list->style_stack[list->stack_depth - 1u].group_id
                || last->text[last->length - 1u] == ' ')) {
            memmove(cleaned, cleaned + 1, --cleaned_len);
            if (cleaned_len == 0) return;
        }
        /* A space alone goes with the text before it. */
        if (cleaned_len == 1u && cleaned[0] == ' '
            && last->text_length == 0.0f
            && last->length + 1u < sizeof(last->text)) {
            SvgTextRun *run = &list->items[list->count - 1u];
            run->text[run->length++] = ' ';
            run->text[run->length] = '\0';
            return;
        }
        if (list->count >= SVG_TEXT_LIMIT) return;
        SvgTextRun *run = &list->items[list->count];
        *run = list->style_stack[list->stack_depth - 1u];
        run->after_shape = context->parser != NULL
            ? context->parser->shapesTail : NULL;
        run->before_visible_shape = NULL;
        run->length = 0;
        run->text[0] = '\0';
        list->active_index = list->count++;
    }
    SvgTextRun *run = &list->items[list->active_index];
    for (size_t i = 0; i < cleaned_len && run->length + 1u < sizeof(run->text);
         i++) {
        if (cleaned[i] == ' ' && run->length != 0
            && run->text[run->length - 1u] == ' ') continue;
        run->text[run->length++] = cleaned[i];
    }
    run->text[run->length] = '\0';
}

static float svg_text_run_font_px(const SvgViewportParser *context,
                                  const SvgTextRun *run, float scale)
{
    const float *rt = context->root_transform;
    float root_sx = fabsf(rt[0]) > 0.0f ? fabsf(rt[0]) : 1.0f;
    float root_sy = fabsf(rt[3]) > 0.0f ? fabsf(rt[3]) : 1.0f;
    float xform_scale = sqrtf(run->xform[0] * run->xform[0]
                              + run->xform[1] * run->xform[1]);
    if (!(xform_scale > 0.0f)) xform_scale = 1.0f;
    return run->font_size * xform_scale
        * (root_sx < root_sy ? root_sx : root_sy) * scale;
}

typedef struct {
    const FontFace *face;
    FontFamily metric_family;
    bool synthetic_bold, bold;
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

static void svg_text_paint_run(const SvgViewportParser *context,
                               SvgTextList *list, size_t index)
{
    float scale = list->raster_scale;
    if (list->raster_pixels == NULL || list->raster_width <= 0
        || list->raster_height <= 0 || !(scale > 0.0f)) return;
    const SvgTextRun *run = &list->items[index];
    if (run->length == 0) return;
    const float *rt = context->root_transform;
    float root_sx = fabsf(rt[0]) > 0.0f ? fabsf(rt[0]) : 1.0f;
    float root_sy = fabsf(rt[3]) > 0.0f ? fabsf(rt[3]) : 1.0f;
    float font_px = svg_text_run_font_px(context, run, scale);
    if (!(font_px >= 2.0f) || font_px > 256.0f) return;
    float spacing = 0.0f;
    float total_w = svg_text_width(context, run, scale, &spacing);
    bool continues_group = list->cursor_valid
        && list->cursor_group == run->group_id;
    float px, py;
    if (run->has_x || !continues_group) {
        float lx = run->x + run->dx;
        float ly = run->y + run->dy;
        float gx = lx * run->xform[0] + ly * run->xform[2] + run->xform[4];
        float ix = gx * rt[0] + rt[4];
        px = ix * scale;
        if (run->style.anchor != SVG_ANCHOR_START) {
            /* Measure contiguous unpositioned runs in the same <text> group so
               middle/end anchoring aligns the combined text chunk. */
            float chunk_w = total_w;
            for (size_t j = index + 1u; j < list->count; j++) {
                const SvgTextRun *next = &list->items[j];
                if (next->group_id != run->group_id || next->has_x) break;
                float next_spacing = 0.0f;
                chunk_w += svg_text_width(context, next, scale, &next_spacing);
            }
            px -= run->style.anchor == SVG_ANCHOR_MIDDLE ? chunk_w * 0.5f
                                                         : chunk_w;
        }
    } else {
        float xform_sx = sqrtf(run->xform[0] * run->xform[0]
                               + run->xform[1] * run->xform[1]);
        if (!(xform_sx > 0.0f)) xform_sx = 1.0f;
        px = list->cursor_x + run->dx * xform_sx * root_sx * scale;
    }
    if (run->has_y || !continues_group) {
        float lx = run->x + run->dx;
        float ly = run->y + run->dy;
        float gy = lx * run->xform[1] + ly * run->xform[3] + run->xform[5];
        float iy = gy * rt[3] + rt[5];
        py = iy * scale;
    } else {
        float xform_sy = sqrtf(run->xform[2] * run->xform[2]
                               + run->xform[3] * run->xform[3]);
        if (!(xform_sy > 0.0f)) xform_sy = 1.0f;
        py = list->cursor_y + run->dy * xform_sy * root_sy * scale;
    }
    list->cursor_valid = true;
    list->cursor_group = run->group_id;
    list->cursor_x = px + total_w;
    list->cursor_y = py;
    if (!run->visible || !(fabsf(px) < 65536.0f) || !(fabsf(py) < 65536.0f))
        return;
    SvgTextFace face;
    bool scalable = svg_text_face(run, font_px, &face);
    float glyph_h = font_px * 0.72f;
    unsigned baseline = run->style.baseline;
    if (scalable) {
        float ascent = (float) font_ascent_at_size(face.face, face.size_fixed);
        float height = (float) font_metric_height_at_size(face.face,
                                                          face.size_fixed);
        /* Middle is half the x-height, central half the em box. */
        if (baseline == SVG_BASELINE_MIDDLE) py += font_px * 0.26f;
        else if (baseline == SVG_BASELINE_CENTRAL) py += ascent - height * 0.5f;
        else if (baseline == SVG_BASELINE_HANGING) py += ascent * 0.8f;
    } else if (baseline == SVG_BASELINE_ALPHABETIC) {
        py -= glyph_h * 0.85f;
    } else if (baseline != SVG_BASELINE_HANGING) {
        py -= glyph_h * 0.5f;
    }
    unsigned codepoint = 0;
    for (size_t at = 0, bytes = 0; at < run->length; at += bytes) {
        /* textLength can spread the characters out of any picture. */
        if (!(fabsf(px) < 65536.0f)) break;
        float advance = svg_text_advance(run, scalable ? &face : NULL,
                                         font_px, at, &codepoint, &bytes);
        if (!scalable)
            svg_text_paint_bitmap(list, run, codepoint, px, py, glyph_h);
        else if (codepoint != ' ')
            svg_text_paint_glyph(list, run, &face, codepoint,
                                 (int) floorf(px + 0.5f),
                                 (int) floorf(py + 0.5f));
        px += advance + spacing;
    }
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
