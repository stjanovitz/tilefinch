/* An <image> whose data: URL holds SVG markup, as badges embed their logos:
   its document is read as a nested viewport of the same picture. Raster
   pictures are image_svg_raster.inc's; an <image> of any other kind is not
   drawn. */
/* Room kept for the five attributes below and the terminator. */
#define SVG_IMAGE_ATTRIBUTE_LIMIT (NSVG_XML_MAX_ATTRIBS - 12)

/* Places the document's root where the <image> is, scaled from its own
   size when it has no viewBox. */
static void svg_image_root(SvgViewportParser *context,
                           const char **attributes)
{
    static const char *const names[] = {"x", "y", "width", "height"};
    const char **placed = context->image_attributes;
    const char *root[NSVG_XML_MAX_ATTRIBS];
    const char *own[4] = {"0", "0", NULL, NULL};
    char view[64];
    unsigned count = 0;
    bool has_view = false;
    context->image_attributes = NULL;
    for (unsigned i = 0; attributes[i] != NULL; i += 2) {
        unsigned n = 0;
        while (n < 4 && strcmp(attributes[i], names[n]) != 0) n++;
        if (n < 4) {
            if (n >= 2) own[n] = attributes[i + 1];
            continue;
        }
        if (strcmp(attributes[i], "viewBox") == 0) has_view = true;
        if (count >= SVG_IMAGE_ATTRIBUTE_LIMIT) continue;
        root[count++] = attributes[i];
        root[count++] = attributes[i + 1];
    }
    if (!has_view && own[2] != NULL && own[3] != NULL) {
        float width = nsvg__parseCoordinate(context->parser, own[2], 0, 0);
        float height = nsvg__parseCoordinate(context->parser, own[3], 0, 0);
        if (width > 0.0f && width < 65536.0f && height > 0.0f
            && height < 65536.0f) {
            snprintf(view, sizeof(view), "0 0 %.3f %.3f", (double) width,
                     (double) height);
            root[count++] = "viewBox";
            root[count++] = view;
        }
    }
    for (unsigned n = 0; n < 4; n++) {
        const char *value = own[n];
        for (unsigned i = 0; placed[i] != NULL; i += 2)
            if (strcmp(placed[i], names[n]) == 0) value = placed[i + 1];
        if (value == NULL) continue;
        root[count++] = names[n];
        root[count++] = value;
    }
    root[count] = NULL;
    svg_viewport_start(context, "svg", root);
}

static void svg_image_element(void *opaque, const char *name,
                              const char **attributes)
{
    SvgViewportParser *context = opaque;
    if (context->failed || context->image_refused) return;
    if (!svg_image_outside_root(context))
        svg_viewport_start(context, name, attributes);
    /* Only one <svg> element makes the document a picture. */
    else if (context->image_attributes != NULL && strcmp(name, "svg") == 0)
        svg_image_root(context, attributes);
    else context->image_refused = true;
}

/* The markup of an <image>, NUL-terminated scratch, or NULL. */
static char *svg_image_source(const char **attributes)
{
    const char *href = svg_raster_href(attributes);
    if (href == NULL || strncasecmp(href, "data:image/svg+xml", 18) != 0)
        return NULL;
    unsigned char *data = NULL;
    size_t length = 0;
    char media_type[64];
    if (data_url_decode(svg_budget, href, strlen(href),
                        SVG_RASTER_SOURCE_LIMIT, &data, &length, media_type,
                        sizeof(media_type)) != DATA_URL_DECODED) return NULL;
    char *source = svg_malloc(length + 1u);
    if (source != NULL) {
        memcpy(source, data, length);
        source[length] = '\0';
    }
    budget_free(svg_budget, data);
    return source;
}

/* Reads `source` as content of the current element, which has pushed one set
   of attributes, and takes back whatever it left open. */
static void svg_nested_parse(
    SvgViewportParser *context, char *source,
    void (*element)(void *, const char *, const char **))
{
    NSVGparser *clip_parser = context->clip_parser;
    NSVGparser *p = clip_parser != NULL ? clip_parser : context->parser;
    const unsigned depth = context->depth;
    const unsigned element_depth = context->element_depth;
    const unsigned pattern_depth = context->pattern_depth;
    const int attribute_head = p->attrHead - 1;
    const char path_flag = p->pathFlag;
    const int defs_flag = p->defsFlag;
    nsvg__parseXML(source, element, svg_viewport_end, svg_viewport_content,
                   context);
    context->image_attributes = NULL;
    if (context->failed) return;
    if (context->clip_parser != clip_parser) {
        context->failed = true;
        return;
    }
    /* Close what malformed markup left open. */
    while (context->element_depth > element_depth) {
        svg_shadow_end(context);
        if (context->turned_boxes != NULL
            && context->turned_boxes->depth == context->element_depth)
            svg_turned_box_end(context);
        context->element_depth--;
    }
    if (context->depth > depth) {
        const SvgViewportState *state = &context->states[depth];
        p->viewMinx = state->min_x;
        p->viewMiny = state->min_y;
        p->viewWidth = state->width;
        p->viewHeight = state->height;
        p->alignX = state->align_x;
        p->alignY = state->align_y;
        p->alignType = state->align_type;
        context->depth = depth;
    }
    svg_text_unwind(context);
    context->discard_depth = 0;
    context->pattern_depth = pattern_depth;
    p->attrHead = attribute_head;
    p->pathFlag = path_flag;
    p->defsFlag = defs_flag;
}

static void svg_image_start(SvgViewportParser *context,
                            const char **attributes)
{
    NSVGparser *p = context->parser;
    /* One level: a picture inside such a picture is not followed. */
    if (context->image_depth != 0 || p->attrHead >= NSVG_MAX_ATTR - 1) return;
    char *source = svg_image_source(attributes);
    if (source == NULL) return;
    const unsigned element_depth = context->element_depth;
    nsvg__pushAttr(p);
    nsvg__parseAttribs(p, attributes);
    svg_image_paint_reset(nsvg__getAttr(p));
    context->text_styles[element_depth - 1u] =
        (SvgTextStyle) {.family = FONT_SANS,
            .hidden = context->text_styles[element_depth - 1u].hidden};
    context->image_depth = element_depth;
    context->image_attributes = attributes;
    /* Its rules are its own too. */
    struct SvgStyleRule *rules = context->style_rules;
    struct SvgStyleRule *last = context->style_last;
    context->style_rules = context->style_last = NULL;
    svg_style_collect(context, source, strlen(source), attributes);
    svg_nested_parse(context, source, svg_image_element);
    context->style_rules = rules;
    context->style_last = last;
    context->image_depth = 0;
    context->image_refused = false;
    /* `source` stays until the picture is drawn: a text's list of places is
       read from it then. */
}

/* <use href="#id"> of the same document: its target's markup is read again
   as content of the <use>, under a limit on nesting and this one on the
   bytes read again, to which each search for a target adds a share. Past
   them a <use> draws nothing. */
#define SVG_USE_BYTES (2u * 1024u * 1024u)
#define SVG_USE_SEARCH_SHARE 32u

/* Whether the tag in [tag, end), whose '>' is at `end`, has this id. */
static bool svg_use_names(const char *tag, const char *end, const char *id)
{
    size_t length = strlen(id);
    for (const char *at = tag;
         (at = memchr(at + 1, 'i', (size_t) (end - at) - 1u)) != NULL;) {
        if (!nsvg__isspace(at[-1]) || at[1] != 'd') continue;
        const char *value = at + 2;
        while (nsvg__isspace(*value)) value++;
        if (*value != '=') continue;
        value++;
        while (nsvg__isspace(*value)) value++;
        char quote = *value;
        if ((quote == '"' || quote == '\'')
            && (size_t) (end - value) > length + 1u
            && memcmp(value + 1, id, length) == 0
            && value[length + 1u] == quote) return true;
    }
    return false;
}

/* The element with this id in the document's markup, as [*start, *end). */
static bool svg_use_find(const char *data, size_t length, const char *id,
                         size_t *start, size_t *end)
{
    size_t depth = 0;
    for (size_t at = 0; at < length;) {
        const char *open = memchr(data + at, '<', length - at);
        const char *close = open == NULL ? NULL
            : memchr(open, '>', length - (size_t) (open - data));
        if (close == NULL) return false;
        at = (size_t) (close - data) + 1u;
        if (open[1] == '!' || open[1] == '?') {
            if (open[2] == '-')
                while (at < length && !(data[at - 1u] == '>'
                           && data[at - 2u] == '-' && data[at - 3u] == '-'))
                    at++;
            continue;
        }
        if (depth == 0) {
            if (open[1] == '/' || !svg_use_names(open, close, id)) continue;
            *start = (size_t) (open - data);
        }
        if (open[1] == '/') depth--;
        else if (close[-1] != '/') depth++;
        if (depth == 0) {
            *end = at;
            return true;
        }
    }
    return false;
}

/* A copy, cut up by the parser, of the element with this id. It is released
   with the document: a raster picture keeps its address. */
static char *svg_use_read(SvgViewportParser *context, const char *id)
{
    size_t start = context->use_start, end = context->use_end;
    if (end == 0 || !svg_use_names(context->markup + start,
                         memchr(context->markup + start, '>', end - start),
                         id)) {
        context->use_bytes += context->markup_length / SVG_USE_SEARCH_SHARE;
        if (context->use_bytes > SVG_USE_BYTES
            || !svg_use_find(context->markup, context->markup_length, id,
                             &start, &end)) return NULL;
        context->use_start = start;
        context->use_end = end;
    }
    if (context->use_bytes > SVG_USE_BYTES
        || end - start > SVG_USE_BYTES - context->use_bytes) return NULL;
    /* A target around an open <use> is a circle, which draws nothing. */
    for (unsigned i = 0; i <= context->use_depth; i++)
        if (context->use_places[i] >= start && context->use_places[i] < end)
            return NULL;
    char *source = svg_malloc(end - start + 1u);
    if (source == NULL) return NULL;
    memcpy(source, context->markup + start, end - start);
    source[end - start] = '\0';
    /* Small targets cost more than their bytes. */
    context->use_bytes += end - start + 128u;
    return source;
}

static void svg_use_element(void *opaque, const char *name,
                            const char **attributes)
{
    SvgViewportParser *context = opaque;
    if (context->failed) return;
    const char **placed = context->image_attributes;
    if (placed != NULL && context->clip_parser == NULL
        && (strcmp(name, "symbol") == 0 || strcmp(name, "svg") == 0)) {
        svg_image_root(context, attributes);
        return;
    }
    context->image_attributes = NULL;
    if (placed != NULL) {
        NSVGparser *p = context->clip_parser != NULL
            ? context->clip_parser : context->parser;
        float place[6] = {1, 0, 0, 1, 0, 0};
        for (unsigned i = 0; placed[i] != NULL; i += 2) {
            if (strcmp(placed[i], "x") == 0)
                place[4] = nsvg__parseCoordinate(p, placed[i + 1], 0,
                                                 p->viewWidth);
            else if (strcmp(placed[i], "y") == 0)
                place[5] = nsvg__parseCoordinate(p, placed[i + 1], 0,
                                                 p->viewHeight);
        }
        nsvg__xformPremultiply(nsvg__getAttr(p)->xform, place);
    }
    svg_viewport_start(context, name, attributes);
}

/* Pushes the attributes of a <use> that can be drawn. */
static bool svg_use_open(SvgViewportParser *context, const char **attributes)
{
    NSVGparser *p = context->clip_parser != NULL
        ? context->clip_parser : context->parser;
    const char *href = svg_raster_href(attributes);
    if (href == NULL || href[0] != '#' || href[1] == '\0'
        || context->markup == NULL || context->image_depth != 0
        || context->pattern_depth != 0 || p->defsFlag
        || context->use_depth == SVG_USE_DEPTH
        || p->attrHead >= NSVG_MAX_ATTR - 1) return false;
    nsvg__pushAttr(p);
    nsvg__parseAttribs(p, attributes);
    return true;
}

/* Draws the target and pops what svg_use_open pushed. */
static TILEFINCH_OUT_OF_LINE void svg_use_draw(SvgViewportParser *context,
                                              const char **attributes)
{
    const char *href = svg_raster_href(attributes), *reading = context->reading;
    const size_t reading_start = context->reading_start;
    /* A value that held a reference is a copy; its name stands in the text. */
    unsigned at = 0;
    while (attributes[at + 1u] != href) at += 2u;
    context->use_places[context->use_depth] =
        reading_start + (size_t) (attributes[at] - reading);
    char *source = svg_use_read(context, href + 1);
    if (source == NULL) {
        nsvg__popAttr(context->clip_parser != NULL
                      ? context->clip_parser : context->parser);
        return;
    }
    context->use_depth++;
    context->reading = source;
    context->reading_start = context->use_start;
    context->image_attributes = attributes;
    svg_nested_parse(context, source, svg_use_element);
    context->reading = reading;
    context->reading_start = reading_start;
    context->use_depth--;
}

/* Where a line puts a <marker>: the point, the direction there in radians,
   the width of the line's stroke and its scale. */
struct SvgMarkerPlace {
    float x, y, angle, stroke, scale;
    bool start, open;
};

/* The <marker> itself becomes a group with its place as the transform. */
static void svg_marker_element(void *opaque, const char *name,
                               const char **attributes)
{
    SvgViewportParser *context = opaque;
    if (context->failed) return;
    struct SvgMarkerPlace *place = (struct SvgMarkerPlace *) context->marker;
    if (place->open) {
        svg_viewport_start(context, name, attributes);
        return;
    }
    NSVGparser *p = context->parser;
    static const char *const names[] = {
        "refX", "refY", "markerWidth", "markerHeight"
    };
    float size[4] = {0.0f, 0.0f, 3.0f, 3.0f}, box[4] = {0};
    float scale = place->stroke, angle = 0.0f;
    const char *overflow = NULL;
    for (unsigned i = 0; attributes[i] != NULL; i += 2) {
        const char *key = attributes[i], *value = attributes[i + 1];
        for (unsigned n = 0; n < 4u; n++)
            if (strcmp(key, names[n]) == 0)
                size[n] = nsvg__parseCoordinate(p, value, 0.0f, 0.0f);
        if (strcmp(key, "viewBox") == 0) {
            char *next = (char *) value;
            for (unsigned n = 0; n < 4u; n++) {
                while (*next == ',' || nsvg__isspace(*next)) next++;
                box[n] = strtof(next, &next);
            }
        } else if (strcmp(key, "markerUnits") == 0
                   && strcmp(value, "userSpaceOnUse") == 0) {
            scale = place->scale;
        } else if (strcmp(key, "orient") == 0) {
            angle = strncmp(value, "auto", 4) != 0
                ? strtof(value, NULL) * NSVG_PI / 180.0f
                : place->angle + (place->start && value[4] == '-'
                                  ? NSVG_PI : 0.0f);
        } else if (strcmp(key, "overflow") == 0) {
            overflow = value;
        }
    }
    if (box[2] > 0.0f && box[3] > 0.0f)
        scale *= fminf(size[2] / box[2], size[3] / box[3]);
    else {
        box[2] = size[2];
        box[3] = size[3];
    }
    place->open = true;
    float *xform = nsvg__getAttr(p)->xform;
    xform[0] = xform[3] = cosf(angle) * scale;
    xform[1] = sinf(angle) * scale;
    xform[2] = -xform[1];
    xform[4] = place->x - xform[0] * size[0] - xform[2] * size[1];
    xform[5] = place->y - xform[1] * size[0] - xform[3] * size[1];
    float cut[6];
    memcpy(cut, xform, sizeof(cut));
    svg_viewport_start(context, "g", attributes);
    if (context->failed || (overflow != NULL
            && (strcmp(overflow, "visible") == 0
                || strcmp(overflow, "auto") == 0))) return;
    SvgClipUse **clip = &context->clip_stack[context->element_depth - 1u];
    SvgClipUse *use = svg_clip_use(context, *clip);
    if (use == NULL) return;
    use->viewport = true;
    memcpy(use->rectangle, box, sizeof(box));
    memcpy(use->transform, cut, sizeof(cut));
    *clip = use;
}

static void svg_marker_draw(SvgViewportParser *context, const char *id,
                            struct SvgMarkerPlace place)
{
    NSVGparser *p = context->parser;
    if (p->attrHead >= NSVG_MAX_ATTR - 1) return;
    context->use_places[context->use_depth] = SIZE_MAX;
    char *source = svg_use_read(context, id);
    if (source == NULL || strncmp(source, "<marker", 7) != 0) return;
    const char *reading = context->reading;
    const size_t reading_start = context->reading_start;
    /* Its paint is its own, not the line's. */
    nsvg__pushAttr(p);
    svg_image_paint_reset(nsvg__getAttr(p));
    nsvg__getAttr(p)->id[0] = '\0';
    context->marker = &place;
    context->reading = source;
    context->reading_start = context->use_start;
    context->use_depth++;
    svg_nested_parse(context, source, svg_marker_element);
    context->use_depth--;
    context->reading = reading;
    context->reading_start = reading_start;
    context->marker = NULL;
}

/* The direction from one of a path's points to the next (step 1) or from the
   one before to it (step -1), past the points that lie on it. */
static bool svg_marker_direction(const NSVGpath *path, int at, int step,
                                 float direction[2])
{
    const float *from = path->pts + at * 2;
    for (int i = at + step; i >= 0 && i < path->npts; i += step) {
        float x = (path->pts[i * 2] - from[0]) * (float) step;
        float y = (path->pts[i * 2 + 1] - from[1]) * (float) step;
        float length = sqrtf(x * x + y * y);
        if (!(length > 1e-4f)) continue;
        direction[0] += x / length;
        direction[1] += y / length;
        return true;
    }
    return false;
}

/* The markers at the start, at the end and between the segments of a line. */
static TILEFINCH_OUT_OF_LINE void svg_markers_draw(
    SvgViewportParser *context, const char **attributes,
    const NSVGshape *shape)
{
    static const char *const names[] = {
        "marker-start", "marker-mid", "marker-end"
    };
    if (context->marker != NULL || context->use_depth == SVG_USE_DEPTH
        || context->pattern_depth != 0 || context->parser->defsFlag
        || context->markup == NULL || context->image_depth != 0) return;
    const char *every = svg_clip_attribute(attributes, "marker");
    for (unsigned n = 0; n < 3u; n++) {
        const char *value = svg_clip_attribute(attributes, names[n]);
        char id[64];
        if (!svg_clip_local_id(value != NULL ? value : every, id)) continue;
        /* The last subpath is the first of the list. */
        for (const NSVGpath *path = shape->paths; path != NULL;
             path = path->next) {
            for (int at = 0; at < path->npts; at += 3) {
                bool first = at == 0 && path->next == NULL;
                bool last = at + 3 >= path->npts && path == shape->paths;
                if (n == 0 ? !first : n == 2u ? !last : first || last)
                    continue;
                float direction[2] = {0.0f, 0.0f};
                (void) svg_marker_direction(path, at, -1, direction);
                (void) svg_marker_direction(path, at, 1, direction);
                svg_marker_draw(context, id, (struct SvgMarkerPlace) {
                    .x = path->pts[at * 2], .y = path->pts[at * 2 + 1],
                    .angle = atan2f(direction[1], direction[0]),
                    .stroke = shape->strokeWidth,
                    .scale = nsvg__getAverageScale(
                        nsvg__getAttr(context->parser)->xform),
                    .start = n == 0
                });
                if (context->failed) return;
            }
        }
    }
}
