/* The <style> rules of an SVG document, var() and CSS transforms. What the
   rules and the element itself declare reaches the readers of attributes as
   one style attribute, after the presentation attributes it overrides. Names
   of types, classes and ids, :root, compounds, lists and the descendant and
   child combinators select; a rule with any other selector is left out. */
typedef struct {
    char *data;
    size_t length, capacity;
} SvgStyleText;

struct SvgStyleRule {
    struct SvgStyleRule *next;
    const char *selector, *body;
    size_t selector_length, body_length;
    unsigned weight;
    bool important;
};

/* An element whose transform turns about a point of its own box: known only
   once its content has been read, and then moved by the difference. */
struct SvgTurnedBox {
    struct SvgTurnedBox *next;
    unsigned depth;
    NSVGshape *tail;
    size_t texts;
    float parent[6], own[6];
    float origin[2];
    bool percent[2];
};

static bool svg_style_append(SvgStyleText *text, const char *from,
                             size_t length)
{
    if (length > SIZE_MAX / 2u - 1u
        || text->length > SIZE_MAX / 2u - 1u - length) return false;
    if (length >= text->capacity - text->length) {
        size_t capacity = (text->length + length + 1u) * 2u;
        char *grown = svg_realloc(text->data, capacity);
        if (grown == NULL) return false;
        text->data = grown;
        text->capacity = capacity;
    }
    if (length != 0) memcpy(text->data + text->length, from, length);
    text->length += length;
    text->data[text->length] = '\0';
    return true;
}

/* Replaces the character references XML defines, and &nbsp;, in place. */
static void svg_decode_references(char *text)
{
    static const struct { const char *name; unsigned char code; } names[] = {
        {"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'},
        {"apos;", '\''}, {"nbsp;", 0xa0}
    };
    char *to = strchr(text, '&');
    for (const char *from = to; from != NULL && *from != '\0';) {
        if (*from != '&') { *to++ = *from++; continue; }
        unsigned long code = 0;
        const char *after = from + 1;
        if (*after == '#') {
            char *end = NULL;
            bool hex = after[1] == 'x';
            code = strtoul(after + (hex ? 2 : 1), &end, hex ? 16 : 10);
            after = *end == ';' ? end + 1 : from;
            if (code == 0 || code > 0x10ffffu) after = from;
        } else {
            for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
                if (strncmp(after, names[i].name, strlen(names[i].name)) == 0) {
                    code = names[i].code;
                    after += strlen(names[i].name);
                    break;
                }
        }
        if (code == 0 || after == from) { *to++ = *from++; continue; }
        /* The bytes written are never more than those of the reference. */
        to += tilefinch_utf8_encode((unsigned) code, (unsigned char *) to);
        from = after;
    }
    if (to != NULL) *to = '\0';
}

static void svg_style_add_rule(SvgViewportParser *context,
                               const char *selector, size_t length,
                               const char *body, size_t body_length)
{
    while (length != 0 && nsvg__isspace(*selector)) { selector++; length--; }
    while (length != 0 && nsvg__isspace(selector[length - 1u])) length--;
    if (length == 0) return;
    unsigned weight = 0;
    for (size_t i = 0; i < length; i++) {
        char before = i == 0 ? ' ' : selector[i - 1u];
        if (selector[i] == '#') weight += 0x10000u;
        else if (selector[i] == '.' || selector[i] == ':') weight += 0x100u;
        else if (isalpha((unsigned char) selector[i])
                 && strchr(" >\t\r\n", before) != NULL) weight++;
    }
    struct SvgStyleRule *rule = svg_malloc(sizeof(*rule));
    if (rule == NULL) return;
    *rule = (struct SvgStyleRule) {
        .selector = selector, .selector_length = length,
        .body = body, .body_length = body_length, .weight = weight,
        .important = memchr(body, '!', body_length) != NULL
    };
    /* In the order they override: by weight, then by place. */
    struct SvgStyleRule **at = &context->style_rules;
    if (context->style_last != NULL && context->style_last->weight <= weight)
        at = &context->style_last->next;
    while (*at != NULL && (*at)->weight <= weight) at = &(*at)->next;
    rule->next = *at;
    *at = rule;
    if (rule->next == NULL) context->style_last = rule;
}

/* Reads `css`, which stays: the rules point into it. */
static void svg_style_sheet(SvgViewportParser *context, char *css,
                            const char **root)
{
    size_t length = strlen(css);
    for (char *at = css; (at = strstr(at, "/*")) != NULL;) {
        char *end = strstr(at + 2, "*/");
        end = end == NULL ? css + length : end + 2;
        memset(at, ' ', (size_t) (end - at));
        at = end;
    }
    float size[2] = {0.0f, 0.0f};
    for (unsigned i = 0; root[i] != NULL; i += 2) {
        if (strcmp(root[i], "width") == 0)
            size[0] = nsvg__parseCoordinate(context->parser, root[i + 1], 0, 0);
        else if (strcmp(root[i], "height") == 0)
            size[1] = nsvg__parseCoordinate(context->parser, root[i + 1], 0, 0);
    }
    int width = size[0] >= 1.0f && size[0] <= 32767.0f ? (int) size[0] : 300;
    int height = size[1] >= 1.0f && size[1] <= 32767.0f ? (int) size[1] : 150;
    for (size_t at = 0;;) {
        at += strspn(css + at, " \t\r\n\f};");
        if (css[at] == '\0') break;
        size_t open = at + strcspn(css + at, "{;");
        if (css[open] != '{') { at = open; continue; }
        if (css[at] == '@') {
            const char *name = css + at + 1;
            bool inside = strncmp(name, "supports", 8) == 0
                || strncmp(name, "layer", 5) == 0
                || (strncmp(name, "media", 5) == 0
                    && stylesheet_media_matches_viewport(
                           width, height, 1.0, width, height, name + 5,
                           (size_t) (css + open - name) - 5u));
            at = open + 1u;
            if (!inside)
                for (unsigned depth = 1; css[at] != '\0' && depth != 0; at++)
                    depth += css[at] == '{' ? 1u : css[at] == '}' ? -1u : 0u;
            continue;
        }
        size_t end = open + strcspn(css + open, "}");
        for (size_t start = at, stop; start < open; start = stop + 1u) {
            stop = start;
            while (stop < open && css[stop] != ',') stop++;
            svg_style_add_rule(context, css + start, stop - start,
                               css + open + 1u, end - open - 1u);
        }
        at = end;
    }
}

static const char *svg_style_find(const char *at, const char *end,
                                  const char *wanted)
{
    size_t length = strlen(wanted);
    while (at < end
           && (at = memchr(at, wanted[0], (size_t) (end - at))) != NULL) {
        if ((size_t) (end - at) < length) return NULL;
        if (memcmp(at, wanted, length) == 0) return at;
        at++;
    }
    return NULL;
}

/* The rules of every <style> of the document, which hold for the elements
   before it too. */
static void svg_style_collect(SvgViewportParser *context, const char *markup,
                              size_t length, const char **root)
{
    const char *end = markup + length;
    for (const char *at = markup;
         (at = svg_style_find(at, end, "<style")) != NULL;) {
        const char *open = memchr(at, '>', (size_t) (end - at));
        if (open == NULL) return;
        at = open + 1;
        if (open[-1] == '/') continue;
        const char *close = svg_style_find(at, end, "</style");
        if (close == NULL) return;
        SvgStyleText css = {0};
        if (!svg_style_append(&css, at, (size_t) (close - at))) return;
        at = close;
        char *data = strstr(css.data, "<![CDATA[");
        if (data != NULL) {
            memset(data, ' ', 9);
            data = strstr(data, "]]>");
            if (data != NULL) memset(data, ' ', 3);
        } else svg_decode_references(css.data);
        svg_style_sheet(context, css.data, root);
    }
}

static bool svg_style_has_class(const char *classes, const char *name,
                                size_t length)
{
    for (const char *at = classes; at != NULL && *at != '\0';) {
        while (nsvg__isspace(*at) && *at != '\0') at++;
        const char *start = at;
        while (*at != '\0' && !nsvg__isspace(*at)) at++;
        if ((size_t) (at - start) == length
            && memcmp(start, name, length) == 0) return true;
    }
    return false;
}

/* Whether the compound selector matches the open element at `depth`. */
static bool svg_style_compound(const SvgViewportParser *context,
                               const char *text, size_t length, unsigned depth)
{
    const struct SvgOpenElement *element = &context->elements[depth];
    for (size_t at = 0; at < length;) {
        char kind = text[at];
        if (kind == '*') { at++; continue; }
        if (kind == '.' || kind == '#' || kind == ':') at++;
        const char *name = text + at;
        while (at < length && strchr(".#:[*", text[at]) == NULL) at++;
        size_t size = (size_t) (text + at - name);
        const char *whole = kind == '#' ? element->id
            : kind == ':' ? (depth == 0 ? "root" : NULL) : element->name;
        if (size == 0) return false;
        if (kind == '.') {
            if (!svg_style_has_class(element->classes, name, size))
                return false;
        } else if (whole == NULL || strlen(whole) != size
                   || memcmp(whole, name, size) != 0) return false;
    }
    return length != 0;
}

static bool svg_style_matches(const SvgViewportParser *context,
                              const struct SvgStyleRule *rule, unsigned depth)
{
    const char *text = rule->selector;
    size_t end = rule->selector_length;
    /* The last descendant step taken: another ancestor may fit it. */
    size_t again_end = 0;
    unsigned again_depth = 0;
    for (;;) {
        size_t start = end;
        while (start != 0 && strchr(" \t\r\n\f>+~", text[start - 1u]) == NULL)
            start--;
        if (!svg_style_compound(context, text + start, end - start, depth)) {
            if (again_end == 0 || again_depth == 0) return false;
            end = again_end;
            depth = --again_depth;
            continue;
        }
        bool child = false;
        while (start != 0 && strchr(" \t\r\n\f>", text[start - 1u]) != NULL)
            child |= text[--start] == '>';
        if (start == 0) return true;
        if (depth == 0) return false;
        end = start;
        depth--;
        if (child) continue;
        again_end = end;
        again_depth = depth;
    }
}

/* The value of the custom property from the nearest element around that
   declares it. */
static const char *svg_style_variable(const SvgViewportParser *context,
                                      unsigned depth, const char *name,
                                      size_t length, size_t *size)
{
    for (unsigned i = depth + 1u; i-- != 0;) {
        const char *found = NULL;
        for (const char *at = context->elements[i].style; at != NULL
             && (at = strstr(at, "--")) != NULL; at += 2) {
            if (strncmp(at, name, length) != 0) continue;
            const char *value = at + length;
            while (nsvg__isspace(*value) && *value != '\0') value++;
            if (*value == ':') found = value + 1;
        }
        if (found == NULL) continue;
        *size = strcspn(found, ";");
        return found;
    }
    return NULL;
}

/* Puts the values in place of var(). The rounds end a circle, whose
   properties are then left without a value. */
static void svg_style_variables(SvgViewportParser *context, unsigned depth,
                                SvgStyleText *text)
{
    char *at;
    for (unsigned rounds = 0;
         (at = strstr(text->data, "var(")) != NULL; rounds++) {
        size_t start = (size_t) (at - text->data), end = start + 4u;
        size_t comma = 0, size = 0;
        unsigned open = 1u;
        for (; text->data[end] != '\0' && open != 0; end++) {
            char c = text->data[end];
            if (c == '(') open++;
            else if (c == ')') open--;
            else if (c == ',' && open == 1u && comma == 0) comma = end;
        }
        if (open != 0) break;
        const char *name = at + 4;
        while (*name == ' ') name++;
        const char *value = rounds > 256u || text->length > 65536u ? NULL
            : svg_style_variable(context, depth, name,
                                 strcspn(name, " ,)"), &size);
        if (value == NULL && comma != 0 && rounds <= 256u
            && end >= comma + 2u) {
            value = text->data + comma + 1u;
            size = end - comma - 2u;
        }
        SvgStyleText next = {0};
        if (!svg_style_append(&next, text->data, start)
            || (value != NULL && !svg_style_append(&next, value, size))
            || !svg_style_append(&next, text->data + end,
                                 text->length - end)) {
            svg_free(next.data);
            return;
        }
        svg_free(text->data);
        *text = next;
        context->elements[depth].style = text->data;
    }
}

static void svg_style_append_important(SvgStyleText *text,
                                       const struct SvgStyleRule *rule)
{
    const char *end = rule->body + rule->body_length;
    for (const char *at = rule->body; at < end;) {
        const char *stop = memchr(at, ';', (size_t) (end - at));
        if (stop == NULL) stop = end;
        if (memchr(at, '!', (size_t) (stop - at)) != NULL
            && svg_style_append(text, at, (size_t) (stop - at)))
            (void) svg_style_append(text, ";", 1);
        at = stop + 1;
    }
}

/* The `style` the rules and the element's own declarations make, in the
   order they override, or NULL when nothing but its own text applies. */
static char *svg_style_text(SvgViewportParser *context, unsigned depth,
                            const char **attributes, const char *own)
{
    bool wanted = own != NULL && (strstr(own, "--") != NULL
                                  || strstr(own, "var(") != NULL);
    SvgStyleText text = {0};
    for (unsigned i = 0; attributes[i] != NULL; i += 2)
        if (strncmp(attributes[i + 1], "var(", 4) == 0
            && (!svg_style_append(&text, attributes[i],
                                  strlen(attributes[i]))
                || !svg_style_append(&text, ":", 1)
                || !svg_style_append(&text, attributes[i + 1],
                                     strlen(attributes[i + 1]))
                || !svg_style_append(&text, ";", 1))) return NULL;
    const size_t attributes_end = text.length;
    bool important = false;
    for (const struct SvgStyleRule *rule = context->style_rules; rule != NULL;
         rule = rule->next) {
        if (!svg_style_matches(context, rule, depth)) continue;
        if (!svg_style_append(&text, rule->body, rule->body_length)
            || !svg_style_append(&text, ";", 1)) return NULL;
        important |= rule->important;
    }
    if (!wanted && text.length == 0) return NULL;
    if (own != NULL && (!svg_style_append(&text, own, strlen(own))
                        || !svg_style_append(&text, ";", 1))) return NULL;
    if (important)
        for (const struct SvgStyleRule *rule = context->style_rules;
             rule != NULL; rule = rule->next)
            if (rule->important && svg_style_matches(context, rule, depth))
                svg_style_append_important(&text, rule);
    /* "!important" has done its work: what is left of it is no property. */
    for (char *at = text.data + attributes_end;
         (at = strchr(at, '!')) != NULL;) *at = ';';
    context->elements[depth].style = text.data;
    svg_style_variables(context, depth, &text);
    return text.data;
}

/* One part of a transform-origin; false for a word of the other axis. */
static bool svg_origin_part(NSVGparser *p, const char *word, unsigned axis,
                            float *value, bool *percent)
{
    static const char *const words[2][2] = {{"left", "right"},
                                            {"top", "bottom"}};
    *percent = true;
    *value = 50.0f;
    if (strncmp(word, "center", 6) == 0) return true;
    for (unsigned end = 0; end < 2; end++) {
        if (strncmp(word, words[axis][end], strlen(words[axis][end])) != 0)
            continue;
        *value = end == 0 ? 0.0f : 100.0f;
        return true;
    }
    if (isalpha((unsigned char) *word)) return false;
    *percent = word[strcspn(word, " ;%,")] == '%';
    *value = *percent ? nsvg__atof(word)
        : nsvg__parseCoordinate(p, word, 0.0f, 0.0f);
    return true;
}

/* The style attribute overrides the presentation attributes, so it is read
   after them. */
static void svg_style_last(const char **attributes)
{
    unsigned last = 0, style = UINT_MAX;
    for (; attributes[last] != NULL; last += 2)
        if (strcmp(attributes[last], "style") == 0) style = last;
    if (style == UINT_MAX || style + 2u == last) return;
    const char *pair[2] = {attributes[style], attributes[style + 1u]};
    memmove(attributes + style, attributes + style + 2u,
            (last - style - 2u) * sizeof(*attributes));
    attributes[last - 2u] = pair[0];
    attributes[last - 1u] = pair[1];
}

/* Gives the element one transform attribute: the CSS one if it has one,
   about the transform-origin. */
static void svg_style_transform(SvgViewportParser *context, unsigned depth,
                                const char **attributes)
{
    NSVGparser *p = context->clip_parser != NULL
        ? context->clip_parser : context->parser;
    bool in_style = false;
    const char *transform = svg_clip_attribute_from(attributes, "transform",
                                                    &in_style);
    const char *place = svg_clip_attribute(attributes, "transform-origin");
    if (transform == NULL || (!in_style && place == NULL)) return;
    char text[256];
    size_t length = in_style ? strcspn(transform, ";") : strlen(transform);
    float own[6];
    nsvg__xformIdentity(own);
    /* A share of a box is not a number of units. */
    if (length < sizeof(text)
        && (!in_style || memchr(transform, '%', length) == NULL)) {
        memcpy(text, transform, length);
        text[length] = '\0';
        nsvg__parseTransform(own, text);
    }
    if (place != NULL) {
        float origin[2] = {50.0f, 50.0f};
        bool percent[2] = {true, true};
        const char *words[2] = {place, place + strcspn(place, " ,;")};
        words[1] += strspn(words[1], " ,");
        bool one = *words[1] == '\0' || *words[1] == ';';
        for (unsigned axis = 0; axis < 2; axis++) {
            if (axis == 1u && one) break;
            /* "top left" names the axes the other way round. */
            if (!svg_origin_part(p, words[axis], axis, &origin[axis],
                                 &percent[axis]))
                (void) svg_origin_part(p, words[axis], 1u - axis,
                                       &origin[1u - axis],
                                       &percent[1u - axis]);
        }
        const char *box = svg_clip_attribute(attributes, "transform-box");
        if (box != NULL && (strncmp(box, "fill-box", 8) == 0
                            || strncmp(box, "stroke-box", 10) == 0
                            || strncmp(box, "content-box", 11) == 0
                            || strncmp(box, "border-box", 10) == 0)) {
            struct SvgTurnedBox *turned = context->clip_parser != NULL
                ? NULL : svg_malloc(sizeof(*turned));
            if (turned != NULL) {
                *turned = (struct SvgTurnedBox) {
                    .next = context->turned_boxes, .depth = depth + 1u,
                    .tail = p->shapesTail,
                    .texts = svg_text_count(context),
                    .origin = {origin[0], origin[1]},
                    .percent = {percent[0], percent[1]}
                };
                memcpy(turned->parent, nsvg__getAttr(p)->xform,
                       sizeof(turned->parent));
                memcpy(turned->own, own, sizeof(turned->own));
                context->turned_boxes = turned;
            }
        } else {
            float about[6], back[6];
            const float start[2] = {p->viewMinx, p->viewMiny};
            const float size[2] = {p->viewWidth, p->viewHeight};
            for (unsigned axis = 0; axis < 2; axis++)
                if (percent[axis])
                    origin[axis] = start[axis]
                        + size[axis] * origin[axis] / 100.0f;
            nsvg__xformSetTranslation(about, -origin[0], -origin[1]);
            nsvg__xformSetTranslation(back, origin[0], origin[1]);
            nsvg__xformMultiply(about, own);
            nsvg__xformMultiply(about, back);
            memcpy(own, about, sizeof(own));
        }
    }
    int written = snprintf(text, sizeof(text), "matrix(%g %g %g %g %g %g)",
                           (double) own[0], (double) own[1], (double) own[2],
                           (double) own[3], (double) own[4], (double) own[5]);
    char *kept = written > 0 && (size_t) written < sizeof(text)
        ? svg_malloc((size_t) written + 1u) : NULL;
    if (kept == NULL) return;
    memcpy(kept, text, (size_t) written + 1u);
    context->elements[depth].transform = kept;
    unsigned at = 0, target = UINT_MAX;
    for (; attributes[at] != NULL; at += 2) {
        if (strcmp(attributes[at], "transform") == 0) {
            target = at;
            continue;
        }
        /* The declaration, read here, is not to be read again. */
        if (strcmp(attributes[at], "style") == 0) {
            const char *found;
            bool declared = false;
            const char *style[] = {"style", attributes[at + 1], NULL};
            while ((found = svg_clip_attribute_from(style, "transform",
                                                    &declared)) != NULL
                   && declared) {
                char *name = (char *) found;
                while (*--name != ':');
                while (*--name != 'm');
                *name = 'x';
            }
        }
    }
    if (target == UINT_MAX) {
        if (at + 3u > NSVG_XML_MAX_ATTRIBS - 4u) return;
        target = at;
        attributes[target] = "transform";
        attributes[target + 2u] = NULL;
    }
    attributes[target + 1u] = kept;
    svg_style_last(attributes);
}

/* Moves a finished element so that its transform turned about its box. */
static void svg_turned_box_end(SvgViewportParser *context)
{
    NSVGparser *p = context->parser;
    struct SvgTurnedBox *turned = context->turned_boxes;
    context->turned_boxes = turned->next;
    float all[6], inverse[6], bounds[4];
    memcpy(all, turned->own, sizeof(all));
    nsvg__xformMultiply(all, turned->parent);
    nsvg__xformInverse(inverse, all);
    NSVGshape *first = turned->tail != NULL ? turned->tail->next
        : p->image->shapes;
    bool any = false;
    for (NSVGshape *shape = first; shape != NULL; shape = shape->next) {
        float own[4];
        nsvg__getLocalBounds(own, shape, inverse);
        for (unsigned i = 0; i < 4; i++)
            bounds[i] = !any ? own[i] : i < 2 ? nsvg__minf(bounds[i], own[i])
                : nsvg__maxf(bounds[i], own[i]);
        any = true;
    }
    if (any) {
        float move[2] = {0.0f, 0.0f}, origin[2];
        for (unsigned axis = 0; axis < 2; axis++)
            origin[axis] = bounds[axis] + (turned->percent[axis]
                ? (bounds[axis + 2u] - bounds[axis]) * turned->origin[axis]
                      / 100.0f
                : turned->origin[axis]);
        /* The origin stays where the parent has it. */
        float still[2], moved[2];
        nsvg__xformPoint(&still[0], &still[1], origin[0], origin[1],
                         turned->parent);
        float linear[6];
        memcpy(linear, all, sizeof(linear));
        /* A translation of its own still moves the element. */
        linear[4] = turned->parent[4];
        linear[5] = turned->parent[5];
        nsvg__xformPoint(&moved[0], &moved[1], origin[0], origin[1], linear);
        move[0] = still[0] - moved[0];
        move[1] = still[1] - moved[1];
        for (NSVGshape *shape = first; shape != NULL; shape = shape->next) {
            for (unsigned i = 0; i < 4; i++) shape->bounds[i] += move[i & 1u];
            shape->xform[4] += move[0];
            shape->xform[5] += move[1];
            for (NSVGpath *path = shape->paths; path != NULL;
                 path = path->next) {
                for (unsigned i = 0; i < 4; i++)
                    path->bounds[i] += move[i & 1u];
                for (int i = 0; i < path->npts * 2; i++)
                    path->pts[i] += move[i & 1];
            }
        }
        svg_text_move(context, turned->texts, move);
    }
    svg_free(turned);
}

/* Records the element now opening and settles what its style is. */
static void svg_style_start(SvgViewportParser *context, const char *name,
                            const char **attributes)
{
    unsigned depth = context->element_depth, count = 0;
    struct SvgOpenElement *element = &context->elements[depth];
    svg_free(element->style);
    svg_free(element->transform);
    *element = (struct SvgOpenElement) {.name = name};
    const char *own = NULL;
    unsigned style = UINT_MAX;
    for (; attributes[count] != NULL; count += 2) {
        const char *key = attributes[count], *value = attributes[count + 1u];
        /* A copy: the document's own text is put back as it was. */
        size_t length = *key != 'd' && strchr(value, '&') != NULL
            ? strlen(value) + 1u : 0;
        char *copy = length == 0 ? NULL : svg_malloc(length);
        if (copy != NULL) {
            memcpy(copy, value, length);
            svg_decode_references(copy);
            attributes[count + 1u] = value = copy;
        }
        if (strcmp(key, "id") == 0) element->id = value;
        else if (strcmp(key, "class") == 0) element->classes = value;
        else if (strcmp(key, "style") == 0) {
            style = count;
            own = value;
        }
    }
    if (depth == 0)
        svg_style_collect(context, context->markup, context->markup_length,
                          attributes);
    const char *merged = svg_style_text(context, depth, attributes, own);
    if (merged != NULL
        && (style != UINT_MAX || count + 3u <= NSVG_XML_MAX_ATTRIBS - 4u)) {
        if (style == UINT_MAX) {
            style = count;
            attributes[style] = "style";
            attributes[style + 2u] = NULL;
        }
        attributes[style + 1u] = merged;
    }
    svg_style_last(attributes);
    svg_style_transform(context, depth, attributes);
}
