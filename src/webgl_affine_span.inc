/* Included by js_webgl_bridge.c after the scalar edge/sample helpers. */

static inline void webgl_white_over(uint8_t *dst, const uint8_t src[4],
                                    bool transparent)
{
    unsigned keep = 255u - src[3];
    if (keep == 0u) {
        dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = 255u;
        return;
    }
    for (unsigned i = 0; i < 3u; i++) {
        unsigned value = src[i] + tilefinch_div255_u16(dst[i] * keep + 127u);
        dst[i] = value > 255u ? 255u : (uint8_t)value;
    }
    dst[3] = transparent
        ? (uint8_t)(src[3] + tilefinch_div255_u16(dst[3] * keep + 127u))
        : 255u;
}

/* Solve e(x) + bias >= 0 for the integer centre positions on one row.
   Work is still charged for the same bounding rectangle as the reference. */
static bool webgl_centre_span(const int64_t row[3], const WebglEdge edge[3],
                              int *lo, int *hi)
{
    for (unsigned k = 0; k < 3u; k++) {
        int64_t first = row[k] + edge[k].bias;
        int64_t step = edge[k].step_x;
        if (step > 0 && first < 0) {
            int64_t start = (-first + step - 1) / step;
            if (start >= *hi) return false;
            if (start > *lo) *lo = (int)start;
        } else if (step <= 0) {
            if (first < 0) return false;
            if (step < 0) {
                int64_t end = first / -step + 1;
                if (end <= *lo) return false;
                if (end < *hi) *hi = (int)end;
            }
        }
    }
    return *lo < *hi;
}

#define WEBGL_SPAN_SHIFT 16
#define WEBGL_SPAN_ONE ((unsigned) WEBGL_TEXEL_ONE)

/* With unit W and UVs in [0,1], reference texture coordinates differ
   from the affine plane by less than 0.002 texel at 1024px. A Q16 origin
   and at most 480 rounded steps add less than 0.004 texel; the extra room
   also covers the float origin calculation. Near a nearest-sampling edge
   run the original calculation, so ties keep the same texel. */
static inline bool webgl_span_near_edge(int32_t coord)
{
    unsigned fraction = (uint32_t)coord & (WEBGL_SPAN_ONE - 1u);
    return fraction < WEBGL_SPAN_ONE / 64u
        || fraction > WEBGL_SPAN_ONE - WEBGL_SPAN_ONE / 64u;
}

static inline void webgl_span_sample_exact(
    const int64_t row[3], const WebglEdge edge[3], int x, float inverse_area,
    const WebglVertex *a, const WebglVertex *b, const WebglVertex *c,
    const WebglTexture *texture, const WebglSource *sources, uint8_t rgba[4])
{
    float wa = (float)(int32_t)(row[0] + x * edge[0].step_x) * inverse_area;
    float wb = (float)(int32_t)(row[1] + x * edge[1].step_x) * inverse_area;
    float wc = (float)(int32_t)(row[2] + x * edge[2].step_x) * inverse_area;
    float sum = wa + wb + wc;
    float pa = wa/sum, pb = wb/sum, pc = wc/sum;
    webgl_sample_texture(texture, sources,
        pa*a->u + pb*b->u + pc*c->u, pa*a->v + pb*b->v + pc*c->v, false, rgba);
}

static inline void webgl_span_row_texel(uint8_t *dst, const uint8_t *src,
                                        bool premultiply, bool transparent)
{
    unsigned alpha = src[3];
    if (alpha == 255u) {
        uint32_t pixel;
        memcpy(&pixel, src, sizeof(pixel));
        memcpy(dst, &pixel, sizeof(pixel));
    } else if (alpha == 0u
               && (premultiply || (src[0] | src[1] | src[2]) == 0u)) {
        /* Raw RGBA with nonzero RGB at alpha zero can still add color
           under GL_ONE. Only skip a genuinely zero source. */
        if (!transparent) dst[3] = 255u;
    } else if (premultiply) {
        uint8_t rgba[4] = {0, 0, 0, (uint8_t)alpha};
        for (unsigned i = 0; i < 3u; i++)
            rgba[i] = (uint8_t)tilefinch_div255_u16(src[i] * alpha + 127u);
        webgl_white_over(dst, rgba, transparent);
    } else {
        webgl_white_over(dst, src, transparent);
    }
}

static bool webgl_raster_affine_span(uint8_t *surface, int width,
                                      int left, int top, int right, int bottom,
                                      const WebglVertex *a, const WebglVertex *b,
                                      const WebglVertex *c, const WebglEdge edge[3],
                                      int32_t area, float inverse_area,
                                      const WebglRasterState *state,
                                      const WebglTexture *texture,
                                      const WebglSource *sources, bool linear)
{
    if (state->stencil != NULL || state->depth || texture == NULL
        || texture->repeat_s || texture->repeat_t || right - left < 12)
        return false;
    const WebglVertex *vertices[] = {a, b, c};
    float u[3], v[3];
    double du = 0.0, dv = 0.0;
    for (unsigned k = 0; k < 3u; k++) {
        const WebglVertex *vertex = vertices[k];
        if (edge[k].step_x < -1048576 || edge[k].step_x > 1048576
            || !(vertex->u >= 0.0f && vertex->u <= 1.0f
              && vertex->v >= 0.0f && vertex->v <= 1.0f)) return false;
        u[k] = vertex->u * (float)texture->width;
        v[k] = vertex->v * (float)texture->height;
        /* Use unscaled UVs in the step so the float products above cannot
           compound rounding on a thin triangle. Double is setup-only. */
        du += (double)edge[k].step_x * (double)vertex->u;
        dv += (double)edge[k].step_x * (double)vertex->v;
    }
    du *= ((double)texture->width * WEBGL_SPAN_ONE) / area;
    dv *= ((double)texture->height * WEBGL_SPAN_ONE) / area;
    /* Refuse needle triangles whose per-pixel step could overflow, even
       on the one increment that passes the last covered pixel. */
    if (fabs(du) > (double)(1024u * WEBGL_SPAN_ONE)
        || fabs(dv) > (double)(1024u * WEBGL_SPAN_ONE)) return false;
    int32_t step_u = (int32_t)(du + (du < 0.0 ? -0.5 : 0.5));
    int32_t step_v = (int32_t)(dv + (dv < 0.0 ? -0.5 : 0.5));
    const uint8_t *pixels = sources[texture->source].bytes;
    const uint32_t u_end = (uint32_t)texture->width * WEBGL_SPAN_ONE;
    const uint32_t v_end = (uint32_t)texture->height * WEBGL_SPAN_ONE;
    int64_t row[3] = {edge[0].row, edge[1].row, edge[2].row};
    for (int y = top; y < bottom; y++) {
        int lo = 0, hi = right - left;
        if (webgl_centre_span(row, edge, &lo, &hi)) {
            float w[3];
            for (unsigned k = 0; k < 3u; k++)
                w[k] = (float)(int32_t)(row[k] + lo * edge[k].step_x) * inverse_area;
            int32_t tu = (int32_t)((w[0]*u[0] + w[1]*u[1] + w[2]*u[2]) * WEBGL_SPAN_ONE + 0.5f);
            int32_t tv = (int32_t)((w[0]*v[0] + w[1]*v[1] + w[2]*v[2]) * WEBGL_SPAN_ONE + 0.5f);
            uint8_t *dst = surface + ((size_t)y * (size_t)width + (size_t)(left+lo)) * 4u;
            /* When V doesn't step and is safely inside one texel, every
               fast sample on this scanline reads the same source row.
               U still takes the original exact path at a texel boundary. */
            if (linear) {
                for (int x = lo; x < hi; x++, dst += 4, tu += step_u, tv += step_v) {
                    int u = tu < 0 ? 0 : tu > (int)u_end ? (int)u_end : tu;
                    int v = tv < 0 ? 0 : tv > (int)v_end ? (int)v_end : tv;
                    uint8_t rgba[4];
                    webgl_sample_linear(texture, pixels, u, v, rgba);
                    webgl_white_over(dst, rgba, state->transparent);
                }
            } else if (step_v == 0 && (uint32_t)tv < v_end && !webgl_span_near_edge(tv)) {
                const uint8_t *source_row = pixels +
                    ((size_t)((uint32_t)tv >> WEBGL_SPAN_SHIFT) *
                     (size_t)texture->width) * 4u;
                for (int x = lo; x < hi; x++, dst += 4, tu += step_u) {
                    if ((uint32_t)tu < u_end && !webgl_span_near_edge(tu)) {
                        unsigned sx = (uint32_t)tu >> WEBGL_SPAN_SHIFT;
                        webgl_span_row_texel(dst, source_row + sx * 4u,
                            texture->premultiply_on_sample, state->transparent);
                    } else {
                        uint8_t rgba[4];
                        webgl_span_sample_exact(row, edge, x, inverse_area,
                            a, b, c, texture, sources, rgba);
                        webgl_white_over(dst, rgba, state->transparent);
                    }
                }
            } else for (int x = lo; x < hi; x++, dst += 4, tu += step_u, tv += step_v) {
                uint8_t rgba[4];
                if ((uint32_t)tu >= u_end || (uint32_t)tv >= v_end
                    || webgl_span_near_edge(tu) || webgl_span_near_edge(tv)) {
                    webgl_span_sample_exact(row, edge, x, inverse_area,
                        a, b, c, texture, sources, rgba);
                } else {
                    /* Roundoff at the edge of the texture was guarded
                       above; the interval is strictly inside the image. */
                    unsigned sx = (uint32_t)tu >> WEBGL_SPAN_SHIFT;
                    unsigned sy = (uint32_t)tv >> WEBGL_SPAN_SHIFT;
                    const uint8_t *src = pixels
                        + ((size_t)sy * (size_t)texture->width + sx) * 4u;
                    for (unsigned i = 0; i < 4u; i++) rgba[i] = src[i];
                    if (texture->premultiply_on_sample && rgba[3] != 255u)
                        for (unsigned i = 0; i < 3u; i++)
                            rgba[i] = (uint8_t)tilefinch_div255_u16(rgba[i]*rgba[3] + 127u);
                }
                webgl_white_over(dst, rgba, state->transparent);
            }
        }
        for (unsigned k = 0; k < 3u; k++) row[k] += edge[k].step_y;
    }
    return true;
}
