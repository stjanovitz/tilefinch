/* An <image> whose data: URL holds SVG markup, as badges embed their logos:
   its document is read as a nested viewport of the same picture. Raster
   pictures are image_svg_raster.inc's; an <image> of any other kind is not
   drawn. */
#define SVG_IMAGE_SOURCE_LIMIT (64u * 1024u)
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
                        SVG_IMAGE_SOURCE_LIMIT, &data, &length, media_type,
                        sizeof(media_type)) != DATA_URL_DECODED) return NULL;
    char *source = svg_malloc(length + 1u);
    if (source != NULL) {
        memcpy(source, data, length);
        source[length] = '\0';
    }
    budget_free(svg_budget, data);
    return source;
}

static void svg_image_start(SvgViewportParser *context,
                            const char **attributes)
{
    NSVGparser *p = context->parser;
    /* One level: a picture inside such a picture is not followed. */
    if (context->image_depth != 0 || p->attrHead >= NSVG_MAX_ATTR - 1) return;
    char *source = svg_image_source(attributes);
    if (source == NULL) return;
    const unsigned depth = context->depth;
    const unsigned element_depth = context->element_depth;
    const int attribute_head = p->attrHead;
    const char path_flag = p->pathFlag, defs_flag = p->defsFlag;
    nsvg__pushAttr(p);
    nsvg__parseAttribs(p, attributes);
    svg_image_paint_reset(nsvg__getAttr(p));
    context->text_styles[element_depth - 1u] =
        (SvgTextStyle) {.family = FONT_SANS,
            .hidden = context->text_styles[element_depth - 1u].hidden};
    context->image_depth = element_depth;
    context->image_attributes = attributes;
    nsvg__parseXML(source, svg_image_element, svg_viewport_end,
                   svg_viewport_content, context);
    context->image_depth = 0;
    context->image_attributes = NULL;
    context->image_refused = false;
    svg_free(source);
    if (context->failed) return;
    if (context->clip_parser != NULL) {
        context->failed = true;
        return;
    }
    /* Close what malformed markup left open. */
    while (context->element_depth > element_depth) {
        svg_shadow_end(context);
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
    p->attrHead = attribute_head;
    p->pathFlag = path_flag;
    p->defsFlag = defs_flag;
}
