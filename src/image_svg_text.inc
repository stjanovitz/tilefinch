/* Lightweight bounded SVG <text> / <tspan> capture and rasterization.
   NanoSVG skips <text> elements; capturing them here keeps labels such as
   clock dials, badges, and diagrams visible on the PSP without extra font
   state or retained heap allocations. */

#define SVG_TEXT_LIMIT 64u
#define SVG_TEXT_CHAR_LIMIT 64u
#define SVG_TEXT_STACK_LIMIT 8u

typedef struct {
    float x, y, dx, dy;
    float font_size;
    float xform[6];
    uint32_t color;
    uint8_t opacity;
    uint8_t anchor;   /* 0=start, 1=middle, 2=end */
    uint8_t baseline; /* 0=alphabetic, 1=middle/central, 2=hanging/top */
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

static uint8_t svg_text_parse_anchor(const char *value)
{
    if (value == NULL) return 0u;
    if (strstr(value, "middle") != NULL) return 1u;
    if (strstr(value, "end") != NULL) return 2u;
    return 0u;
}

static uint8_t svg_text_parse_baseline(const char *value)
{
    if (value == NULL) return 0u;
    if (strstr(value, "middle") != NULL || strstr(value, "central") != NULL)
        return 1u;
    if (strstr(value, "hanging") != NULL || strstr(value, "before-edge") != NULL)
        return 2u;
    return 0u;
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
        tmpl.anchor = parent->anchor;
        tmpl.baseline = parent->baseline;
        tmpl.group_id = parent->group_id;
    } else {
        tmpl.font_size = 12.0f;
        tmpl.group_id = ++list->next_group_id;
        tmpl.has_x = true;
        tmpl.has_y = true;
    }
    NSVGattrib *attr = nsvg__getAttr(p);
    if (attr->fontSize > 0.0f) tmpl.font_size = attr->fontSize;
    memcpy(tmpl.xform, attr->xform, sizeof(tmpl.xform));
    tmpl.color = attr->fillColor;
    float alpha_f = attr->opacity * attr->fillOpacity;
    if (alpha_f < 0.0f) alpha_f = 0.0f;
    if (alpha_f > 1.0f) alpha_f = 1.0f;
    tmpl.opacity = (uint8_t) (alpha_f * 255.0f + 0.5f);
    tmpl.visible = attr->visible != 0 && attr->hasFill != 0 && tmpl.opacity != 0;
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
        } else if (strcmp(key, "text-anchor") == 0) {
            tmpl.anchor = svg_text_parse_anchor(val);
        } else if (strcmp(key, "dominant-baseline") == 0
                   || strcmp(key, "alignment-baseline") == 0) {
            tmpl.baseline = svg_text_parse_baseline(val);
        } else if (strcmp(key, "style") == 0) {
            const char *ta = strstr(val, "text-anchor:");
            if (ta != NULL) tmpl.anchor = svg_text_parse_anchor(ta + 12);
            const char *db = strstr(val, "dominant-baseline:");
            if (db != NULL) tmpl.baseline = svg_text_parse_baseline(db + 18);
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
        if (c == ' '
            && (cleaned_len == 0 || cleaned[cleaned_len - 1u] == ' ')) {
            continue;
        }
        cleaned[cleaned_len++] = (char) c;
    }
    while (cleaned_len > 0 && cleaned[cleaned_len - 1u] == ' ') cleaned_len--;
    if (cleaned_len == 0) return;
    if (list->active_index >= SVG_TEXT_LIMIT) {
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
        if (cleaned[i] == ' '
            && (run->length == 0 || run->text[run->length - 1u] == ' ')) {
            continue;
        }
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

static void svg_text_paint_run(const SvgViewportParser *context,
                               SvgTextList *list, size_t index)
{
    unsigned char *pixels = list->raster_pixels;
    int width = list->raster_width;
    int height = list->raster_height;
    float scale = list->raster_scale;
    if (pixels == NULL || width <= 0 || height <= 0 || !(scale > 0.0f)) return;
    const SvgTextRun *run = &list->items[index];
    if (run->length == 0) return;
    const float *rt = context->root_transform;
    float root_sx = fabsf(rt[0]) > 0.0f ? fabsf(rt[0]) : 1.0f;
    float root_sy = fabsf(rt[3]) > 0.0f ? fabsf(rt[3]) : 1.0f;
    float font_px = svg_text_run_font_px(context, run, scale);
    if (!(font_px >= 2.0f) || font_px > 256.0f) return;
    float glyph_h = font_px * 0.72f;
    float cell_w = glyph_h * (5.0f / 7.0f);
    float adv = glyph_h * (6.0f / 7.0f);
    float total_w = (float) run->length * adv - (adv - cell_w);
    bool continues_group = list->cursor_valid
        && list->cursor_group == run->group_id;
    float px, py;
    if (run->has_x || !continues_group) {
        float lx = run->x + run->dx;
        float ly = run->y + run->dy;
        float gx = lx * run->xform[0] + ly * run->xform[2] + run->xform[4];
        float ix = gx * rt[0] + rt[4];
        px = ix * scale;
        if (run->anchor != 0u) {
            /* Measure contiguous unpositioned runs in the same <text> group so
               middle/end anchoring aligns the combined text chunk. */
            float chunk_w = total_w;
            for (size_t j = index + 1u; j < list->count; j++) {
                const SvgTextRun *next = &list->items[j];
                if (next->group_id != run->group_id || next->has_x
                    || next->length == 0) break;
                float nfp = svg_text_run_font_px(context, next, scale);
                if (!(nfp >= 2.0f) || nfp > 256.0f) continue;
                float nadv = nfp * 0.72f * (6.0f / 7.0f);
                chunk_w += (float) next->length * nadv;
            }
            if (run->anchor == 1u) px -= chunk_w * 0.5f;
            else if (run->anchor == 2u) px -= chunk_w;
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
    float start_x = px;
    list->cursor_valid = true;
    list->cursor_group = run->group_id;
    list->cursor_x = start_x + (float) run->length * adv;
    list->cursor_y = py;
    if (!run->visible) return;
    float top_y = py;
    if (run->baseline == 0u) top_y -= glyph_h * 0.85f;
    else if (run->baseline == 1u) top_y -= glyph_h * 0.5f;
    unsigned r = run->color & 0xffu;
    unsigned g = (run->color >> 8) & 0xffu;
    unsigned b = (run->color >> 16) & 0xffu;
    unsigned a = run->opacity;
    for (size_t c = 0; c < run->length; c++) {
        unsigned char ch = (unsigned char) run->text[c];
        if (ch < ' ' || ch > '~') ch = '?';
        const uint8_t *rows = svg_font5x7[ch - ' '];
        float cx = start_x + (float) c * adv;
        int bx0 = (int) floorf(cx);
        int by0 = (int) floorf(top_y);
        int bx1 = (int) ceilf(cx + cell_w);
        int by1 = (int) ceilf(top_y + glyph_h);
        if (bx0 < 0) bx0 = 0;
        if (by0 < 0) by0 = 0;
        if (bx1 > width) bx1 = width;
        if (by1 > height) by1 = height;
        for (int y = by0; y < by1; y++) {
            float fy = ((float) y + 0.5f - top_y) * 7.0f / glyph_h;
            int row = (int) floorf(fy);
            if (row < 0 || row >= 7) continue;
            uint8_t bits = rows[row];
            if (bits == 0) continue;
            for (int x = bx0; x < bx1; x++) {
                float fx = ((float) x + 0.5f - cx) * 5.0f / cell_w;
                int col = (int) floorf(fx);
                if (col < 0 || col >= 5) continue;
                if ((bits & (1u << (4 - col))) == 0) continue;
                unsigned char *dst = pixels
                    + ((size_t) y * (size_t) width + (size_t) x) * 4u;
                if (a == 255u) {
                    dst[0] = (unsigned char) r;
                    dst[1] = (unsigned char) g;
                    dst[2] = (unsigned char) b;
                    dst[3] = 255u;
                } else {
                    unsigned inv = 255u - a;
                    dst[0] = (unsigned char) ((r * a + dst[0] * inv + 127u) / 255u);
                    dst[1] = (unsigned char) ((g * a + dst[1] * inv + 127u) / 255u);
                    dst[2] = (unsigned char) ((b * a + dst[2] * inv + 127u) / 255u);
                    unsigned out_a = a + (dst[3] * inv + 127u) / 255u;
                    dst[3] = (unsigned char) (out_a > 255u ? 255u : out_a);
                }
            }
        }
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
    while (list->paint_cursor < list->count) {
        svg_text_paint_run(context, list, list->paint_cursor++);
    }
    list->raster_pixels = NULL;
}
