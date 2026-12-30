/* Bounded SVG shadow subset. Keep the normal unfiltered image if the graph,
   geometry, or scratch memory cannot be represented. No intermediate RGBA
   images: for a filter covering the sole visible shape, alpha is sufficient. */
#define SVG_SHADOW_FILTERS 8u
#define SVG_SHADOW_LAYERS 4u
#define SVG_SHADOW_PIXELS (384u * 1024u)

typedef struct {
    float dx, dy, sigma_x, sigma_y;
    uint32_t rgb;
    unsigned char opacity;
    bool inset;
} SvgShadowLayer;

typedef struct {
    char id[64];
    float region[4], hard_alpha;
    SvgShadowLayer layers[SVG_SHADOW_LAYERS], pending;
    unsigned count, step, depth;
    bool valid, source_drawn, shorthand, srgb;
    char previous[64], hard[64];
} SvgShadowFilter;

struct SvgShadowScan {
    SvgShadowFilter definitions[SVG_SHADOW_FILTERS];
    unsigned count, target_depth;
    SvgShadowFilter *active;
    NSVGshape *shape;
    bool disqualified;
    char reference[64];
    float transform[6];
};

static bool svg_shadow_name(char out[64], const char *name)
{
    if (name == NULL || name[0] == '\0' || strlen(name) >= 64u)
        return false;
    memcpy(out, name, strlen(name) + 1u);
    return true;
}

/* Accept only scalar numeric attributes of the subset, including numbers
   separated by commas or spaces in a matrix / standard deviation. */
static unsigned svg_shadow_numbers(const char *value, float *out, unsigned limit)
{
    if (value == NULL || strlen(value) > 512u) return 0;
    unsigned count = 0;
    while (*value && count < limit) {
        while (*value && nsvg__isspace(*value)) value++;
        if (*value == '\0') break;
        char *end = NULL;
        float n = strtof(value, &end);
        if (end == value || !isfinite(n) || fabsf(n) > 65536.0f) return 0;
        out[count++] = n;
        value = end;
        while (*value && nsvg__isspace(*value)) value++;
        if (*value == ',') {
            if (value[1] == '\0') return 0;
            value++;
        }
    }
    return *value == '\0' ? count : 0;
}

static bool svg_shadow_scalar(const char **attrs, const char *name,
                              float fallback, float *out)
{
    const char *value = svg_clip_attribute(attrs, name);
    *out = fallback;
    return value == NULL || svg_shadow_numbers(value, out, 1) == 1;
}

static bool svg_shadow_input(const char **attrs, const char *name,
                             const char *expected, bool optional)
{
    const char *value = svg_clip_attribute(attrs, name);
    return value != NULL ? strcmp(value, expected) == 0 : optional;
}

static bool svg_shadow_blur(SvgShadowLayer *layer, const char **attrs, bool shorthand)
{
    const char *value = svg_clip_attribute(attrs, "stdDeviation");
    float sigma[2] = {2.0f, 2.0f};
    unsigned count = svg_shadow_numbers(value, sigma, 2);
    if ((!count && !(shorthand && value == NULL)) || sigma[0] < 0 || sigma[1] < 0)
        return false;
    layer->sigma_x = sigma[0];
    layer->sigma_y = count == 1 ? sigma[0] : sigma[1];
    return true;
}

static bool svg_shadow_matrix(const char **attrs, float values[20], bool source)
{
    if (!svg_shadow_input(attrs, "type", "matrix", true)
        || !svg_shadow_input(attrs, "in", source ? "SourceAlpha" : "", !source)
        || svg_shadow_numbers(svg_clip_attribute(attrs, "values"), values, 20) != 20)
        return false;
    for (unsigned i = 0; i < 20; i++) {
        if (i == 18 || (!source && i < 15 && i % 5 == 4)) continue;
        if (values[i] != 0) return false;
    }
    return values[18] >= 0 && (source || values[18] <= 1);
}

static unsigned svg_shadow_channel(float value)
{
    return (unsigned)(fminf(fmaxf(value, 0.0f), 1.0f) * 255.0f + 0.5f);
}

/* Recognize SourceAlpha -> offset -> (blur) -> mask -> color -> over.
   Design tools use this graph to put multiple drop shadows behind the
   source, followed by optional offset-only inset shadows. Require the
   actual input references and equations, not any particular result names. */
static bool svg_shadow_primitive(SvgShadowFilter *f, const char *name,
                                 const char **attrs)
{
    static const char *const subregions[] = {
        "x", "y", "width", "height", "style", "color-interpolation-filters"
    };
    for (unsigned i = 0; i < sizeof(subregions)/sizeof(*subregions); i++)
        if (svg_clip_attribute(attrs, subregions[i])) return false;
    if (f->shorthand) return false;
    const char *result = svg_clip_attribute(attrs, "result");
    float matrix[20], number;
    bool matrix_kind = strcmp(name, "feColorMatrix") == 0;
    bool blend = strcmp(name, "feBlend") == 0;
    bool composite = strcmp(name, "feComposite") == 0;
    bool rgb_over = blend && svg_shadow_input(attrs, "mode", "normal", true);
    bool implicit = svg_clip_attribute(attrs, "in") == NULL;
    SvgShadowLayer *layer = &f->pending;
    switch (f->step) {
    case 0:
        if (!f->count && !f->previous[0] && strcmp(name, "feDropShadow") == 0) {
            const char *color = svg_clip_attribute(attrs, "flood-color");
            uint8_t alpha = 255;
            if (!svg_shadow_input(attrs, "in", "SourceGraphic", true)
                || !svg_shadow_scalar(attrs, "dx", 2, &layer->dx)
                || !svg_shadow_scalar(attrs, "dy", 2, &layer->dy)
                || !svg_shadow_blur(layer, attrs, true)
                || !svg_shadow_scalar(attrs, "flood-opacity", 1, &number)
                || (color && !style_color_parse(color, strlen(color), &layer->rgb, &alpha)))
                return false;
            layer->opacity = (alpha * svg_shadow_channel(number) + 127u) / 255u;
            f->layers[f->count++] = *layer;
            f->shorthand = f->source_drawn = true;
            return true;
        }
        if (!f->srgb || strcmp(name, "feFlood") != 0 || f->previous[0]
            || !svg_shadow_scalar(attrs, "flood-opacity", 1, &number) || number != 0)
            return false;
        if (!svg_shadow_name(f->previous, result)) return false;
        break;
    case 1:
        if (rgb_over && !f->source_drawn && f->count
            && svg_shadow_input(attrs, "in", "SourceGraphic", false)
            && svg_shadow_input(attrs, "in2", f->previous, false)) {
            if (!svg_shadow_name(f->previous, result)) return false;
            f->source_drawn = true;
            return true;
        }
        if (f->count == SVG_SHADOW_LAYERS || !matrix_kind
            || !svg_shadow_matrix(attrs, matrix, true)
            || !svg_shadow_name(f->hard, result)
            || strcmp(f->hard, f->previous) == 0) return false;
        /* A single hard-alpha multiplier must be used throughout. */
        if (f->count && matrix[18] != f->hard_alpha) return false;
        f->hard_alpha = matrix[18];
        *layer = (SvgShadowLayer) {.inset = f->source_drawn};
        break;
    case 2:
        if (strcmp(name, "feOffset") != 0
            || !svg_shadow_input(attrs, "in", f->hard, true)
            || !svg_shadow_scalar(attrs, "dx", 0, &layer->dx)
            || !svg_shadow_scalar(attrs, "dy", 0, &layer->dy)) return false;
        break;
    case 3:
        if (!layer->inset && implicit && strcmp(name, "feGaussianBlur") == 0) {
            if (!svg_shadow_blur(layer, attrs, false)) return false;
            break;
        }
        if (!layer->inset) return false;
        /* An unblurred inset shadow goes directly from offset to mask. */
        /* fall through */
    case 4:
        if (!composite || !implicit || !svg_shadow_input(attrs, "in2", f->hard, false))
            return false;
        if (layer->inset) {
            float k[4];
            if (!svg_shadow_input(attrs, "operator", "arithmetic", false)
                || !svg_shadow_scalar(attrs, "k1", 0, &k[0]) || k[0] != 0
                || !svg_shadow_scalar(attrs, "k2", 0, &k[1]) || k[1] != -1
                || !svg_shadow_scalar(attrs, "k3", 0, &k[2]) || k[2] != 1
                || !svg_shadow_scalar(attrs, "k4", 0, &k[3]) || k[3] != 0) return false;
        } else if (!svg_shadow_input(attrs, "operator", "out", false)) return false;
        f->step = 5;
        return true;
    case 5:
        if (!matrix_kind || !implicit || !svg_shadow_matrix(attrs, matrix, false))
            return false;
        layer->rgb = svg_shadow_channel(matrix[4]) << 16
            | svg_shadow_channel(matrix[9]) << 8 | svg_shadow_channel(matrix[14]);
        layer->opacity = svg_shadow_channel(matrix[18]);
        break;
    case 6:
        if (!rgb_over || !implicit || !svg_shadow_input(attrs, "in2", f->previous, false)
            || !svg_shadow_name(f->previous, result)) return false;
        f->layers[f->count++] = *layer;
        f->step = 1;
        return true;
    default: return false;
    }
    f->step++;
    return true;
}

static void svg_shadow_scan(SvgViewportParser *context, const char *name,
                             const char **attrs)
{
    const char *reference = svg_clip_attribute(attrs, "filter");
    bool definition = strcmp(name, "filter") == 0;
    if (!context->shadows && (reference || definition))
        context->shadows = budget_calloc_category(
            svg_budget, BUDGET_CATEGORY_RESOURCE, 1, sizeof(*context->shadows));
    SvgShadowScan *scan = context->shadows;
    if (!scan) return;
    if (scan->active) {
        SvgShadowFilter *filter = scan->active;
        if (filter->valid)
            filter->valid = context->element_depth == filter->depth + 1
                && svg_shadow_primitive(filter, name, attrs);
        return;
    }
    if (definition && scan->count < SVG_SHADOW_FILTERS) {
        SvgShadowFilter *f = &scan->definitions[scan->count++];
        f->depth = context->element_depth;
        f->srgb = svg_shadow_input(attrs, "color-interpolation-filters", "sRGB", false);
        scan->active = f;
        f->valid = svg_shadow_name(f->id, svg_clip_attribute(attrs, "id"))
            && svg_shadow_input(attrs, "filterUnits", "userSpaceOnUse", false)
            && svg_shadow_input(attrs, "primitiveUnits", "userSpaceOnUse", true)
            && svg_shadow_scalar(attrs, "x", NAN, &f->region[0])
            && svg_shadow_scalar(attrs, "y", NAN, &f->region[1])
            && svg_shadow_scalar(attrs, "width", NAN, &f->region[2])
            && svg_shadow_scalar(attrs, "height", NAN, &f->region[3])
            && isfinite(f->region[0]) && isfinite(f->region[1])
            && f->region[2] > 0 && f->region[3] > 0;
    } else if (reference) {
        if (scan->reference[0] || !svg_clip_local_id(reference, scan->reference))
            scan->disqualified = true;
        else scan->target_depth = context->element_depth;
    }
}

static void svg_shadow_bind(SvgViewportParser *context, NSVGshape *first)
{
    SvgShadowScan *scan = context->shadows;
    if (!scan || !scan->target_depth || scan->active || scan->disqualified) return;
    if (context->element_depth == scan->target_depth)
        memcpy(scan->transform, first ? first->xform : nsvg__getAttr(context->parser)->xform,
               sizeof(scan->transform));
    if (first) scan->shape = first;
}

static void svg_shadow_end(SvgViewportParser *context)
{
    SvgShadowScan *scan = context->shadows;
    if (!scan) return;
    if (scan->active && scan->active->depth == context->element_depth) {
        SvgShadowFilter *f = scan->active;
        f->valid = f->valid && f->source_drawn && (f->shorthand || f->step == 1);
        scan->active = NULL;
    }
    if (scan->target_depth == context->element_depth) scan->target_depth = 0;
}

/* Three running box filters approximate a Gaussian. One line of scratch
   preserves original samples when blurring a row/column in place. */
static void svg_shadow_box_line(unsigned char *plane, unsigned char *line,
                                 int stride, int length, int low, int high)
{
    unsigned divisor = (unsigned)(low + high + 1), sum = 0;
    unsigned reciprocal = ((1u << 20) + divisor / 2u) / divisor;
    for (int i = 0; i < length; i++)
        line[i] = plane[(size_t)i * (size_t)stride];
    for (int i = 0; i <= high && i < length; i++) sum += line[i];
    for (int i = 0; i < length; i++) {
        plane[(size_t)i * (size_t)stride] =
            (unsigned char)((sum * reciprocal + (1u << 19)) >> 20);
        if (i >= low) sum -= line[i - low];
        if (i + high + 1 < length) sum += line[i + high + 1];
    }
}

static void svg_shadow_blur_axis(unsigned char *plane, unsigned char *line,
                                  int width, int height, float sigma, bool vertical)
{
    int diameter = (int)(sigma * 1.8799712f + 0.5f);
    if (diameter <= 1) return;
    for (int pass = 0; pass < 3; pass++) {
        int low = (diameter - 1) / 2, high = diameter / 2;
        if (!(diameter & 1)) {
            if (pass == 1) { int t = low; low = high; high = t; }
            else if (pass == 2) low++;
        }
        int lines = vertical ? width : height;
        for (int at = 0; at < lines; at++) {
            svg_cooperate();
            svg_shadow_box_line(plane + (vertical ? (size_t)at : (size_t)at * width),
                line, vertical ? width : 1, vertical ? height : width, low, high);
        }
    }
}

static uint32_t svg_shadow_recip[256];
static bool svg_shadow_recip_ready;

static inline unsigned svg_shadow_div255(unsigned v)
{
    return ((v + 128u) * 257u) >> 16;
}

static void svg_shadow_pixel(unsigned char *pixel, uint32_t rgb,
                              unsigned alpha, bool inset)
{
    unsigned retained = pixel[3];
    unsigned keep = inset ? svg_shadow_div255(retained * (255u - alpha)) : retained;
    unsigned add = inset ? alpha : svg_shadow_div255(alpha * (255u - retained));
    if (!add) return;
    unsigned combined = keep + add;
    uint32_t recip = svg_shadow_recip[combined];
    unsigned half = combined >> 1;
    for (unsigned c = 0; c < 3; c++) {
        unsigned channel = rgb >> (16u - c * 8u) & 255u;
        pixel[c] = (unsigned char)(((uint64_t)(keep * pixel[c] + add * channel + half)
                                    * recip) >> 24);
    }
    pixel[3] = (unsigned char)combined;
}

static void svg_shadow_paint(SvgViewportParser *context, const NSVGimage *svg,
                              unsigned char *pixels, int width, int height, float scale)
{
    SvgShadowScan *scan = context->shadows;
    if (!scan || scan->disqualified || !scan->shape || context->binding_count
        || svg->shapes != scan->shape || scan->shape->next != NULL) return;
    SvgShadowFilter *f = NULL;
    for (unsigned i = 0; i < scan->count; i++)
        if (strcmp(scan->definitions[i].id, scan->reference) == 0) {
            f = &scan->definitions[i]; break;
        }
    if (!f || !f->valid || !f->count) return;
    const float *t = scan->transform, *r = context->root_transform;
    float sx = t[0] * r[0] * scale, sy = t[3] * r[3] * scale;
    if (t[1] != 0 || t[2] != 0 || !(sx > 0 && sy > 0) || !isfinite(sx) || !isfinite(sy))
        return;
    float ox = (t[4] * r[0] + r[4]) * scale, oy = (t[5] * r[3] + r[5]) * scale;
    float left = f->region[0]*sx + ox, top = f->region[1]*sy + oy;
    float right = left + f->region[2]*sx, bottom = top + f->region[3]*sy;
    const float *bounds = scan->shape->bounds;
    if (!isfinite(left) || !isfinite(top) || !isfinite(right) || !isfinite(bottom)
        || left > bounds[0]*scale || top > bounds[1]*scale
        || right < bounds[2]*scale || bottom < bounds[3]*scale) return;
    int x0 = (int)fminf(width, fmaxf(0, floorf(left)));
    int y0 = (int)fminf(height, fmaxf(0, floorf(top)));
    int x1 = (int)fminf(width, fmaxf(0, ceilf(right)));
    int y1 = (int)fminf(height, fmaxf(0, ceilf(bottom)));
    if (x0 >= x1 || y0 >= y1) return;
    for (unsigned i = 0; i < f->count; i++) {
        const SvgShadowLayer *layer = &f->layers[i];
        if (layer->sigma_x*sx > 24 || layer->sigma_y*sy > 24
            || fabsf(layer->dx*sx) > 256 || fabsf(layer->dy*sy) > 256) return;
    }
    size_t count = (size_t)width * height, span = width > height ? width : height;
    size_t mask_bytes = 0;
    if (count > SVG_SHADOW_PIXELS
        || !budget_checked_mul_size(count, 2u, &mask_bytes)
        || mask_bytes > SIZE_MAX - span
        || mask_bytes + span > budget_remaining(svg_budget) / 2u)
        return;
    unsigned char *mask = budget_malloc_category(
        svg_budget, BUDGET_CATEGORY_RESOURCE, mask_bytes + span);
    if (!mask) return;
    unsigned char *blurred = mask + count, *line = blurred + count;
    float hard = f->shorthand ? 1.0f : f->hard_alpha;
    for (size_t i = 0; i < count; i++)
        mask[i] = (unsigned char)fminf(255.0f, pixels[4*i+3] * hard + 0.5f);
    if (!svg_shadow_recip_ready) {
        for (uint32_t d = 1u; d <= 255u; d++)
            svg_shadow_recip[d] = ((UINT32_C(1) << 24) + d - 1u) / d;
        svg_shadow_recip_ready = true;
    }
    unsigned drops = 0;
    while (drops < f->count && !f->layers[drops].inset) drops++;
    for (unsigned i = 0; i < f->count; i++) {
        /* External layers go behind the already-drawn shape, nearest first;
           inset layers go in front in document order. */
        const SvgShadowLayer *layer = &f->layers[i < drops ? drops - i - 1 : i];
        if (!layer->opacity) continue;
        const unsigned char *source = mask;
        if (layer->sigma_x > 0 || layer->sigma_y > 0) {
            memcpy(blurred, mask, count);
            svg_shadow_blur_axis(blurred, line, width, height, layer->sigma_x*sx, false);
            svg_shadow_blur_axis(blurred, line, width, height, layer->sigma_y*sy, true);
            source = blurred;
        }
        int dx = (int)roundf(layer->dx*sx), dy = (int)roundf(layer->dy*sy);
        for (int y = y0; y < y1; y++) {
            svg_cooperate();
            int from_y = y - dy;
            if (!layer->inset && (from_y < y0 || from_y >= y1)) continue;
            const unsigned char *src_row =
                (from_y < y0 || from_y >= y1) ? NULL
                : source + (size_t)from_y * width;
            for (int x = x0; x < x1; x++) {
                size_t at = (size_t)y*width + x;
                int from_x = x - dx;
                unsigned coverage = src_row == NULL || from_x < x0 || from_x >= x1
                    ? 0u : src_row[from_x];
                if (layer->inset) coverage = mask[at] > coverage ? mask[at] - coverage : 0u;
                else if (!f->shorthand) coverage = svg_shadow_div255(coverage * (255u - mask[at]));
                if (coverage == 0u) continue;
                unsigned alpha = svg_shadow_div255(coverage * layer->opacity);
                if (alpha == 0u) continue;
                svg_shadow_pixel(pixels + 4*at, layer->rgb, alpha, layer->inset);
            }
        }
    }
    budget_free(svg_budget, mask);
}
