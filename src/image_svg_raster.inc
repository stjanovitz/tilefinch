/* An <image> whose data: URL holds a PNG, JPEG or other raster picture. It
   is a rectangle of the document, so it takes its place among the shapes,
   their clips and their text; the rasterizer's coverage of that rectangle is
   painted from the picture. The picture is decoded when its rectangle is
   reached and released after it, so only one is held at a time. */
#define SVG_RASTER_LIMIT 1024u
#define SVG_RASTER_SOURCE_LIMIT (1024u * 1024u)
#define SVG_RASTER_PIXEL_LIMIT (1024u * 1024u)
/* Samples along one side of a device pixel of a reduced picture. */
#define SVG_RASTER_SAMPLES 8

struct SvgRaster {
    const NSVGshape *shape;
    /* The href within the parsed source, which outlives this. */
    const char *href;
    size_t length;
    float width, height;
    /* preserveAspectRatio: the share of the spare room before the picture,
       and whether it fills (none), fits or covers its rectangle. */
    float align[2];
    enum { SVG_RASTER_FILL, SVG_RASTER_FIT, SVG_RASTER_COVER } fit;
    struct SvgRaster *next;
};

/* The picture being painted; no pixels when it could not be decoded. */
typedef struct {
    unsigned char *pixels;
    int width, height;
    /* Picture coordinates of a device point: u = [0]x + [1]y + [2]. */
    float u[3], v[3];
    int samples[2];
    unsigned opacity;
    /* The picture leaves part of its rectangle empty. */
    bool letterbox;
} SvgRasterPaint;
static SvgRasterPaint svg_raster_paint;

static const char *svg_raster_href(const char **attributes)
{
    const char *href = NULL;
    for (unsigned i = 0; attributes[i] != NULL; i += 2) {
        if (strcmp(attributes[i], "href") == 0
            || (href == NULL && strcmp(attributes[i], "xlink:href") == 0))
            href = attributes[i + 1];
    }
    return href;
}

/* Decodes the href's bytes, and their picture's size. The caller frees
   *data under the caller's owner. */
static bool svg_raster_open(const char *href, size_t length,
                            unsigned char **data, size_t *data_length,
                            int *width, int *height)
{
    char media_type[64];
    int components = 0;
    *data = NULL;
    if (image_decode_busy()) {
        svg_picture_busy = true;
        return false;
    }
    if (data_url_decode(svg_budget, href, length, SVG_RASTER_SOURCE_LIMIT,
                        data, data_length, media_type, sizeof(media_type))
        != DATA_URL_DECODED) return false;
    ImageDecodeProbeResult probe = image_decode_probe_info(
        svg_budget, *data, *data_length, width, height, &components, NULL);
    /* Bound source pixels to block decompression bombs inside SVG <image>
       data URLs before raster downscaling runs. */
    if (probe == IMAGE_DECODE_PROBE_SUPPORTED && *width > 0 && *height > 0
        && (uint64_t) *width * (uint64_t) *height <= 8u * 1024u * 1024u)
        return true;
    budget_free(svg_budget, *data);
    *data = NULL;
    return false;
}

/* The picture's own size, for an <image> that does not give both of its. */
static bool svg_raster_natural_size(const char *href, size_t length,
                                    float *width, float *height)
{
    unsigned char *data;
    size_t data_length = 0;
    int natural_width = 0, natural_height = 0;
    BudgetAllocationOwner scratch = budget_allocation_owner_enter(
        svg_budget, svg_caller_owner);
    bool opened = svg_raster_open(href, length, &data, &data_length,
                                  &natural_width, &natural_height);
    if (opened) budget_free(svg_budget, data);
    budget_allocation_owner_leave(svg_budget, scratch);
    if (!opened) return false;
    float ratio = (float) natural_width / (float) natural_height;
    if (*width < 0.0f && *height < 0.0f) {
        *width = (float) natural_width;
        *height = (float) natural_height;
    } else if (*width < 0.0f) *width = *height * ratio;
    else *height = *width / ratio;
    return true;
}

static void svg_raster_aspect(struct SvgRaster *raster, const char *value)
{
    raster->fit = SVG_RASTER_FIT;
    raster->align[0] = raster->align[1] = 0.5f;
    if (value == NULL) return;
    if (strstr(value, "none") != NULL) raster->fit = SVG_RASTER_FILL;
    else if (strstr(value, "slice") != NULL) raster->fit = SVG_RASTER_COVER;
    if (strstr(value, "xMin") != NULL) raster->align[0] = 0.0f;
    else if (strstr(value, "xMax") != NULL) raster->align[0] = 1.0f;
    if (strstr(value, "YMin") != NULL) raster->align[1] = 0.0f;
    else if (strstr(value, "YMax") != NULL) raster->align[1] = 1.0f;
}

/* Adds the <image>'s rectangle to the shapes when it holds such a picture. */
static void svg_raster_start(SvgViewportParser *context,
                             const char **attributes)
{
    NSVGparser *p = context->parser;
    const char *href = svg_raster_href(attributes);
    if (href == NULL || context->image_depth != 0
        || context->pattern_depth != 0 || p->defsFlag || p->pathFlag
        || context->raster_count == SVG_RASTER_LIMIT
        || strncasecmp(href, "data:image/", 11) != 0
        || strncasecmp(href + 11, "svg", 3) == 0
        || p->attrHead >= NSVG_MAX_ATTR - 1) return;
    size_t length = strlen(href);
    float x = 0.0f, y = 0.0f, width = -1.0f, height = -1.0f;
    const char *aspect = NULL;
    for (unsigned i = 0; attributes[i] != NULL; i += 2) {
        const char *key = attributes[i], *value = attributes[i + 1];
        if (strcmp(key, "x") == 0)
            x = nsvg__parseCoordinate(p, value, nsvg__actualOrigX(p),
                                      nsvg__actualWidth(p));
        else if (strcmp(key, "y") == 0)
            y = nsvg__parseCoordinate(p, value, nsvg__actualOrigY(p),
                                      nsvg__actualHeight(p));
        else if (strcmp(key, "width") == 0 && strcmp(value, "auto") != 0)
            width = nsvg__parseCoordinate(p, value, 0.0f,
                                          nsvg__actualWidth(p));
        else if (strcmp(key, "height") == 0 && strcmp(value, "auto") != 0)
            height = nsvg__parseCoordinate(p, value, 0.0f,
                                           nsvg__actualHeight(p));
        else if (strcmp(key, "preserveAspectRatio") == 0) aspect = value;
    }
    if ((width < 0.0f || height < 0.0f)
        && !svg_raster_natural_size(href, length, &width, &height)) {
        if (svg_picture_busy) context->failed = true;
        return;
    }
    if (!isfinite(x) || !isfinite(y) || !isfinite(width)
        || !isfinite(height) || width <= 0.0f || height <= 0.0f) return;
    struct SvgRaster *raster = svg_malloc(sizeof(*raster));
    if (raster == NULL) { context->failed = true; return; }
    memset(raster, 0, sizeof(*raster));
    raster->href = href;
    raster->length = length;
    raster->width = width;
    raster->height = height;
    svg_raster_aspect(raster, aspect);
    const NSVGshape *tail = p->shapesTail;
    nsvg__pushAttr(p);
    nsvg__parseAttribs(p, attributes);
    svg_image_paint_reset(nsvg__getAttr(p));
    nsvg__resetPath(p);
    nsvg__moveTo(p, x, y);
    nsvg__lineTo(p, x + width, y);
    nsvg__lineTo(p, x + width, y + height);
    nsvg__lineTo(p, x, y + height);
    nsvg__addPath(p, 1);
    nsvg__addShape(p);
    nsvg__popAttr(p);
    if (p->shapesTail == tail) return;
    raster->shape = p->shapesTail;
    if (context->rasters_tail != NULL) context->rasters_tail->next = raster;
    else context->rasters = raster;
    context->rasters_tail = raster;
    context->raster_count++;
}

static void svg_raster_finish(void)
{
    if (svg_raster_paint.pixels != NULL)
        image_resource_free_decoded(svg_budget, svg_raster_paint.pixels);
    svg_raster_paint = (SvgRasterPaint) {0};
}

/* Where the picture lies: from the rectangle's corners, which hold every
   transform the document applied to it. */
static bool svg_raster_place(const struct SvgRaster *raster, float scale,
                             int natural_width, int natural_height)
{
    SvgRasterPaint *paint = &svg_raster_paint;
    const NSVGpath *path = raster->shape->paths;
    if (path == NULL || path->npts < 10) return false;
    /* Corners are three points apart, as each side is a curve. */
    const float *points = path->pts;
    float origin[2] = {points[0] * scale, points[1] * scale};
    float across[2] = {points[6] * scale - origin[0],
                       points[7] * scale - origin[1]};
    float down[2] = {points[18] * scale - origin[0],
                     points[19] * scale - origin[1]};
    float area = across[0] * down[1] - across[1] * down[0];
    if (!isfinite(area) || fabsf(area) < 1e-6f) return false;
    float size[2] = {raster->width, raster->height};
    if (raster->fit != SVG_RASTER_FILL) {
        float by_width = raster->width / (float) natural_width;
        float by_height = raster->height / (float) natural_height;
        float factor = (raster->fit == SVG_RASTER_FIT)
                == (by_width < by_height) ? by_width : by_height;
        size[0] = (float) natural_width * factor;
        size[1] = (float) natural_height * factor;
    }
    if (!(size[0] > 0.0f && size[1] > 0.0f)) return false;
    paint->letterbox = size[0] < raster->width * 0.999f
        || size[1] < raster->height * 0.999f;
    float u = raster->width / size[0] * (float) paint->width;
    float v = raster->height / size[1] * (float) paint->height;
    paint->u[0] = down[1] / area * u;
    paint->u[1] = -down[0] / area * u;
    paint->v[0] = -across[1] / area * v;
    paint->v[1] = across[0] / area * v;
    paint->u[2] = -(origin[0] * paint->u[0] + origin[1] * paint->u[1])
        - (raster->width - size[0]) * raster->align[0] / size[0]
              * (float) paint->width;
    paint->v[2] = -(origin[0] * paint->v[0] + origin[1] * paint->v[1])
        - (raster->height - size[1]) * raster->align[1] / size[1]
              * (float) paint->height;
    for (unsigned axis = 0; axis < 2; axis++) {
        float step = fmaxf(fabsf(paint->u[axis]), fabsf(paint->v[axis]));
        if (!isfinite(step) || !isfinite(paint->u[2])
            || !isfinite(paint->v[2])) return false;
        paint->samples[axis] = step >= (float) SVG_RASTER_SAMPLES
            ? SVG_RASTER_SAMPLES : (int) ceilf(step - 0.01f);
        if (paint->samples[axis] < 1) paint->samples[axis] = 1;
    }
    return true;
}

static void svg_raster_decode(const struct SvgRaster *raster, float scale)
{
    SvgRasterPaint *paint = &svg_raster_paint;
    unsigned char *data;
    size_t length = 0;
    int width = 0, height = 0;
    if (!svg_raster_open(raster->href, raster->length, &data, &length,
                         &width, &height)) return;
    int divisor = 1;
    uint64_t source_pixels = (uint64_t) width * (uint64_t) height;
    if (source_pixels > SVG_RASTER_PIXEL_LIMIT) {
        double ratio = (double) source_pixels / (double) SVG_RASTER_PIXEL_LIMIT;
        divisor = (int) ceil(sqrt(ratio));
        if (divisor < 1) divisor = 1;
        while ((uint64_t) (width / divisor > 0 ? width / divisor : 1)
               * (uint64_t) (height / divisor > 0 ? height / divisor : 1)
               > SVG_RASTER_PIXEL_LIMIT) divisor++;
    }
    ImageResource image = {
        .encoded = data,
        .encoded_length = length,
        .source_width = width,
        .source_height = height,
        .width = width / divisor > 0 ? width / divisor : 1,
        .height = height / divisor > 0 ? height / divisor : 1
    };
    paint->width = image.width;
    paint->height = image.height;
    if (svg_raster_place(raster, scale, width, height)
        && image_decode_with_poll(&image, svg_budget, &paint->pixels, NULL,
                                  NULL) != IMAGE_DECODE_SUCCEEDED)
        paint->pixels = NULL;
    budget_free(svg_budget, data);
}

/* The rasterizer reaches a shape: the picture before it is done with, and
   its own is made ready. */
static void svg_raster_shape_start(SvgViewportParser *context,
                                   const NSVGshape *shape, float scale)
{
    if (context->raster != NULL) {
        svg_raster_finish();
        context->raster = NULL;
    }
    struct SvgRaster *raster = context->raster_cursor;
    while (raster != NULL && raster->shape != shape) raster = raster->next;
    if (raster == NULL) return;
    context->raster_cursor = raster->next;
    context->raster = raster;
    svg_raster_paint.opacity = (unsigned) (shape->opacity <= 0.0f ? 0.0f
        : shape->opacity >= 1.0f ? 255.0f : shape->opacity * 255.0f + 0.5f);
    /* Its allocations are not this document's scratch: decoding may run
       cooperation hooks, and it releases what it took. */
    BudgetAllocationOwner scratch = budget_allocation_owner_enter(
        svg_budget, svg_caller_owner);
    svg_raster_decode(raster, scale);
    budget_allocation_owner_leave(svg_budget, scratch);
}

/* Whether a picture coordinate is painted. The rectangle's coverage ends a
   picture that fills it, whose edge pixels may be centred just outside. */
static bool svg_raster_inside(float u, float v)
{
    const SvgRasterPaint *paint = &svg_raster_paint;
    if (paint->letterbox) return u >= 0.0f && v >= 0.0f
        && u < (float) paint->width && v < (float) paint->height;
    return fabsf(u) < 1e6f && fabsf(v) < 1e6f;
}

static void svg_raster_add(uint32_t sum[4], int x, int y, uint32_t weight)
{
    const SvgRasterPaint *paint = &svg_raster_paint;
    x = x < 0 ? 0 : x >= paint->width ? paint->width - 1 : x;
    y = y < 0 ? 0 : y >= paint->height ? paint->height - 1 : y;
    const unsigned char *pixel = paint->pixels
        + ((size_t) y * (size_t) paint->width + (size_t) x) * 4u;
    uint32_t alpha = pixel[3] * weight;
    sum[0] += pixel[0] * alpha;
    sum[1] += pixel[1] * alpha;
    sum[2] += pixel[2] * alpha;
    sum[3] += alpha;
}

static inline int svg_fast_floor(float v)
{
    int i = (int) v;
    return (float) i > v ? i - 1 : i;
}

static inline uint32_t svg_div255_round(uint32_t v)
{
    return ((v + 128u) * 257u) >> 16;
}

/* The picture under one device pixel, premultiplied and scaled by the
   returned total weight; the colours by a further 255. */
static uint32_t svg_raster_sample(float x, float y, uint32_t sum[4])
{
    const SvgRasterPaint *paint = &svg_raster_paint;
    sum[0] = sum[1] = sum[2] = sum[3] = 0;
    const int across = paint->samples[0], down = paint->samples[1];
    if (across == 1 && down == 1) {
        float u = paint->u[0] * x + paint->u[1] * y + paint->u[2];
        float v = paint->v[0] * x + paint->v[1] * y + paint->v[2];
        if (!svg_raster_inside(u, v)) return 1;
        u -= 0.5f;
        v -= 0.5f;
        int left = svg_fast_floor(u), top = svg_fast_floor(v);
        uint32_t right = (uint32_t) ((u - (float) left) * 256.0f);
        uint32_t below = (uint32_t) ((v - (float) top) * 256.0f);
        svg_raster_add(sum, left, top, (256u - right) * (256u - below));
        if (right != 0)
            svg_raster_add(sum, left + 1, top, right * (256u - below));
        if (below != 0)
            svg_raster_add(sum, left, top + 1, (256u - right) * below);
        if (right != 0 && below != 0)
            svg_raster_add(sum, left + 1, top + 1, right * below);
        return 65536u;
    }
    float inv_across = 1.0f / (float) across;
    float inv_down = 1.0f / (float) down;
    float start_x = x - 0.5f + 0.5f * inv_across;
    float start_y = y - 0.5f + 0.5f * inv_down;
    float row_u = paint->u[0] * start_x + paint->u[1] * start_y + paint->u[2];
    float row_v = paint->v[0] * start_x + paint->v[1] * start_y + paint->v[2];
    float du_i = paint->u[0] * inv_across, dv_i = paint->v[0] * inv_across;
    float du_j = paint->u[1] * inv_down, dv_j = paint->v[1] * inv_down;
    for (int j = 0; j < down; j++) {
        float u = row_u, v = row_v;
        for (int i = 0; i < across; i++) {
            if (svg_raster_inside(u, v))
                svg_raster_add(sum, svg_fast_floor(u), svg_fast_floor(v), 1);
            u += du_i;
            v += dv_i;
        }
        row_u += du_j;
        row_v += dv_j;
    }
    return (uint32_t) (across * down);
}

/* Paints the current picture under a row's coverage. */
static void svg_raster_row(NSVGrasterizer *r, const unsigned char *coverage,
                           int first, int last, int row)
{
    if (svg_raster_paint.pixels == NULL) return;
    unsigned char *target = r->bitmap + (size_t) row * (size_t) r->stride
        + (size_t) first * 4u;
    float fy = (float) row + 0.5f;
    for (int x = first; x <= last; x++, target += 4) {
        uint32_t cover = (uint32_t) nsvg__div255(
            (int) (coverage[x] * svg_raster_paint.opacity));
        if (cover == 0) continue;
        uint32_t sum[4];
        uint32_t weight = svg_raster_sample((float) x + 0.5f, fy, sum);
        if (sum[3] == 0) continue;
        uint32_t s3 = weight == 65536u ? (sum[3] >> 16) : (sum[3] / weight);
        uint32_t alpha = svg_div255_round(s3 * cover);
        uint32_t inv_alpha = 255u - alpha;
        for (unsigned i = 0; i < 3; i++) {
            uint32_t si = weight == 65536u ? (sum[i] >> 16) : (sum[i] / weight);
            uint32_t colour = (uint32_t) (((uint64_t) (si * cover + 32512u)
                                           * UINT64_C(16909061)) >> 40);
            /* Rounding must not take a premultiplied colour past its alpha:
               undoing that would wrap. */
            if (colour > alpha) colour = alpha;
            colour += svg_div255_round(target[i] * inv_alpha);
            target[i] = (unsigned char) (colour > 255u ? 255u : colour);
        }
        target[3] = (unsigned char) (alpha
            + svg_div255_round(target[3] * inv_alpha));
    }
}
