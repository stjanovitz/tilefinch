/* Bounded CSS basic shapes for clip-path (see clip_shape.h). */
#include "clip_shape.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CLIP_SHAPE_AXIS_BITS 14u
#define CLIP_SHAPE_AXIS_MASK ((1u << CLIP_SHAPE_AXIS_BITS) - 1u)
#define CLIP_SHAPE_CENTER_MASK 0x1ffu
#define CLIP_SHAPE_RADIUS_MASK 0x3ffu
/* Vertex grids; both hold the box's edges and middle exactly. */
#define CLIP_SHAPE_TRIANGLE_STEPS 14
#define CLIP_SHAPE_QUAD_STEPS 6
#define CLIP_SHAPE_CODE_VERTICES 4u
#define CLIP_SHAPE_TURN_SHIFT 16u
/* LayoutNodeBox keeps its clip insets in a byte each. */
#define CLIP_SHAPE_INSET_LIMIT 255
#define CLIP_SHAPE_ROOT_FONT_PX 16.0f

static void skip_space(const char **at)
{
    while (isspace((unsigned char) **at)) (*at)++;
}

static bool take_word(const char **at, const char *word)
{
    size_t length = strlen(word);
    if (strncasecmp(*at, word, length) != 0) return false;
    unsigned char next = (unsigned char) (*at)[length];
    if (isalnum(next) || next == '-' || next == '_' || next == '%')
        return false;
    *at += length;
    skip_space(at);
    return true;
}

static bool take_dimension(const char **at, ClipShapeLength *length)
{
    char *end = NULL;
    float number = strtof(*at, &end);
    if (end == *at || !isfinite(number)) return false;
    *length = (ClipShapeLength) {0};
    *at = end;
    if (**at == '%') {
        length->percent = number;
        (*at)++;
        skip_space(at);
        return true;
    }
    if (take_word(at, "px")) length->px = number;
    else if (take_word(at, "em")) length->em = number;
    else if (take_word(at, "rem"))
        length->px = number * CLIP_SHAPE_ROOT_FONT_PX;
    else if (isalpha((unsigned char) **at) || number != 0.0f) return false;
    skip_space(at);
    return true;
}

/* A length, or a calc() sum of lengths without nested functions. */
static bool take_length(const char **at, ClipShapeLength *length)
{
    if (strncasecmp(*at, "calc(", 5) != 0) return take_dimension(at, length);
    *at += 5;
    ClipShapeLength sum = {0};
    float sign = 1.0f;
    for (;;) {
        ClipShapeLength term;
        skip_space(at);
        if (!take_dimension(at, &term)) return false;
        sum.px += sign * term.px;
        sum.percent += sign * term.percent;
        sum.em += sign * term.em;
        if (**at == ')') break;
        if (**at != '+' && **at != '-') return false;
        sign = **at == '-' ? -1.0f : 1.0f;
        (*at)++;
    }
    (*at)++;
    skip_space(at);
    *length = sum;
    return true;
}

static bool length_is_zero(const ClipShapeLength *length)
{
    return length->px == 0.0f && length->percent == 0.0f
        && length->em == 0.0f;
}

/* A radius: a negative number is invalid, and a negative calc() is 0. */
static bool take_radius(const char **at, ClipShapeLength *length)
{
    bool sum = strncasecmp(*at, "calc(", 5) == 0;
    if (!take_length(at, length)) return false;
    return sum || (length->px >= 0.0f && length->percent >= 0.0f
                   && length->em >= 0.0f);
}

/* One to four radii, and after a slash one to four more. The corners
   themselves are not kept. */
static bool parse_corners(const char **at)
{
    for (unsigned axis = 0; axis < 2; axis++) {
        ClipShapeLength radius;
        unsigned count = 0;
        while (count < 4 && **at != ')' && **at != '/') {
            if (!take_radius(at, &radius)) return false;
            count++;
        }
        if (count == 0) return false;
        if (**at != '/' || axis != 0) break;
        (*at)++;
        skip_space(at);
    }
    return true;
}

static bool length_is_negative(const ClipShapeLength *length)
{
    return length->px < 0.0f || length->percent < 0.0f || length->em < 0.0f;
}

static bool length_equal(const ClipShapeLength *a, const ClipShapeLength *b)
{
    return a->px == b->px && a->percent == b->percent && a->em == b->em;
}

static bool parse_inset(const char **at, ClipShape *shape)
{
    unsigned count = 0;
    while (**at != ')') {
        if (count != 0 && take_word(at, "round")) {
            shape->rounded = true;
            if (!parse_corners(at)) return false;
            break;
        }
        if (count == 4 || !take_length(at, &shape->value[count])) return false;
        count++;
    }
    if (count == 0) return false;
    if (count < 2) shape->value[1] = shape->value[0];
    if (count < 3) shape->value[2] = shape->value[0];
    if (count < 4) shape->value[3] = shape->value[1];
    return true;
}

/* One or two parts; the four-part edge offsets are not read. */
static bool parse_position(const char **at, ClipShape *shape)
{
    ClipShapeLength *x = &shape->value[2], *y = &shape->value[3];
    bool have_x = false, have_y = false;
    for (unsigned part = 0; part < 2 && **at != ')'; part++) {
        ClipShapeLength value = {0};
        bool right = false, bottom = false;
        if (take_word(at, "left") || (right = take_word(at, "right"))) {
            if (have_x) return false;
            have_x = true;
            if (right) value.percent = 100.0f;
            *x = value;
        } else if (take_word(at, "top")
                   || (bottom = take_word(at, "bottom"))) {
            if (have_y) return false;
            have_y = true;
            if (bottom) value.percent = 100.0f;
            *y = value;
        } else if (!take_word(at, "center")) {
            /* `center` leaves its axis at the default, the middle. */
            if (!take_length(at, &value)) return false;
            if (part == 0) {
                have_x = true;
                *x = value;
            } else if (!have_y) {
                have_y = true;
                *y = value;
            } else return false;
        }
    }
    return true;
}

static bool parse_round(const char **at, ClipShape *shape)
{
    unsigned radii = shape->kind == CLIP_SHAPE_CIRCLE ? 1u : 2u;
    shape->radius[0] = shape->radius[1] = CLIP_SHAPE_RADIUS_CLOSEST;
    shape->value[2] = shape->value[3] = (ClipShapeLength) {.percent = 50.0f};
    bool positioned = take_word(at, "at");
    if (**at != ')' && !positioned) {
        for (unsigned i = 0; i < radii; i++) {
            if (take_word(at, "closest-side"))
                shape->radius[i] = CLIP_SHAPE_RADIUS_CLOSEST;
            else if (take_word(at, "farthest-side"))
                shape->radius[i] = CLIP_SHAPE_RADIUS_FARTHEST;
            else if (take_radius(at, &shape->value[i]))
                shape->radius[i] = CLIP_SHAPE_RADIUS_LENGTH;
            else return false;
        }
    }
    if (!positioned) positioned = take_word(at, "at");
    if (radii == 1u) {
        shape->radius[1] = shape->radius[0];
        shape->value[1] = shape->value[0];
    }
    return !positioned || (**at != ')' && parse_position(at, shape));
}

static bool parse_polygon(const char **at, ClipShape *shape)
{
    shape->evenodd = take_word(at, "evenodd");
    if (shape->evenodd || take_word(at, "nonzero")) {
        if (**at != ',') return false;
        (*at)++;
        skip_space(at);
    }
    bool flat_x = true, flat_y = true;
    for (;;) {
        ClipShapeLength x, y;
        if (!take_length(at, &x) || !take_length(at, &y)) return false;
        if (shape->count != 0) {
            flat_x = flat_x && length_equal(&x, &shape->value[0]);
            flat_y = flat_y && length_equal(&y, &shape->value[1]);
        }
        if (shape->count < CLIP_SHAPE_VERTEX_LIMIT) {
            shape->value[2u * shape->count] = x;
            shape->value[2u * shape->count + 1u] = y;
        }
        shape->count++;
        if (**at == ')') break;
        if (**at != ',') return false;
        (*at)++;
        skip_space(at);
    }
    shape->flat = flat_x || flat_y || shape->count < 3;
    return true;
}

bool clip_shape_parse(const char *text, ClipShape *shape)
{
    static const struct {
        const char *name;
        ClipShapeKind kind;
        bool (*parse)(const char **at, ClipShape *shape);
    } shapes[] = {
        {"inset(", CLIP_SHAPE_INSET, parse_inset},
        {"circle(", CLIP_SHAPE_CIRCLE, parse_round},
        {"ellipse(", CLIP_SHAPE_ELLIPSE, parse_round},
        {"polygon(", CLIP_SHAPE_POLYGON, parse_polygon}
    };
    skip_space(&text);
    for (size_t i = 0; i < sizeof(shapes) / sizeof(shapes[0]); i++) {
        size_t length = strlen(shapes[i].name);
        if (strncasecmp(text, shapes[i].name, length) != 0) continue;
        *shape = (ClipShape) {.kind = shapes[i].kind};
        text += length;
        skip_space(&text);
        if (!shapes[i].parse(&text, shape) || *text != ')') return false;
        text++;
        skip_space(&text);
        return *text == '\0';
    }
    return false;
}

static bool insets_close(const ClipShapeLength *a, const ClipShapeLength *b)
{
    return a->percent + b->percent >= 100.0f && a->px + b->px >= 0.0f
        && a->em + b->em >= 0.0f;
}

bool clip_shape_always_empty(const ClipShape *shape)
{
    switch (shape->kind) {
    case CLIP_SHAPE_INSET:
        return insets_close(&shape->value[0], &shape->value[2])
            || insets_close(&shape->value[1], &shape->value[3]);
    case CLIP_SHAPE_CIRCLE:
    case CLIP_SHAPE_ELLIPSE:
        return (shape->radius[0] == CLIP_SHAPE_RADIUS_LENGTH
                && length_is_zero(&shape->value[0]))
            || (shape->radius[1] == CLIP_SHAPE_RADIUS_LENGTH
                && length_is_zero(&shape->value[1]));
    case CLIP_SHAPE_POLYGON:
        return shape->flat;
    }
    return false;
}

bool clip_shape_uniform_inset(const ClipShape *shape, unsigned limit,
                              unsigned *inset, bool *percent)
{
    if (shape->kind != CLIP_SHAPE_INSET) return false;
    const ClipShapeLength *value = shape->value;
    for (unsigned i = 1; i < 4; i++)
        if (!length_equal(&value[0], &value[i])) return false;
    if (length_is_negative(value) || value->em != 0.0f
        || (value->percent != 0.0f && value->px != 0.0f)) return false;
    *percent = value->percent != 0.0f;
    float number = *percent ? value->percent : value->px;
    if (number > (float) limit || number != floorf(number)) return false;
    *inset = (unsigned) number;
    return true;
}

static float resolve_length(const ClipShapeLength *length, float basis,
                            float font_px)
{
    float value = length->px + length->percent * basis / 100.0f
        + length->em * font_px;
    /* Far outside any layout coordinate, and still exact as an int. */
    if (!(value > -1000000.0f)) return -1000000.0f;
    return value < 1000000.0f ? value : 1000000.0f;
}

static int round_px(float value)
{
    return (int) floorf(value + 0.5f);
}

static int smaller(int a, int b)
{
    return a < b ? a : b;
}

static void resolve_inset(const ClipShape *shape, int width, int height,
                          float font_px, ClipShapeRegion *region)
{
    int side[4];
    bool outside = false;
    for (unsigned i = 0; i < 4; i++) {
        side[i] = round_px(resolve_length(&shape->value[i],
            (float) (i % 2u == 0 ? height : width), font_px));
        outside = outside || side[i] < 0;
    }
    int top = side[0], right = side[1], bottom = side[2], left = side[3];
    if ((left > 0 ? left : 0) >= width - (right > 0 ? right : 0)
        || (top > 0 ? top : 0) >= height - (bottom > 0 ? bottom : 0)) {
        region->empty = true;
        return;
    }
    /* A side outside the box lets overflow and shadows show there. */
    if (outside) return;
    region->clips = true;
    region->inset_x = smaller(smaller(left, right), CLIP_SHAPE_INSET_LIMIT);
    region->inset_y = smaller(smaller(top, bottom), CLIP_SHAPE_INSET_LIMIT);
    int limit = (int) (CLIP_SHAPE_AXIS_MASK >> 1);
    int raw_x = left - right, raw_y = top - bottom;
    bool asymmetric_overflow = raw_x > limit || raw_x < -limit
        || raw_y > limit || raw_y < -limit;
    int extra[2] = {raw_x, raw_y};
    for (unsigned i = 0; i < 2; i++) {
        if (extra[i] > limit) extra[i] = limit;
        if (extra[i] < -limit) extra[i] = -limit;
    }
    if ((extra[0] != 0 || extra[1] != 0)
        && (asymmetric_overflow
            || smaller(left, right) > region->inset_x
            || smaller(top, bottom) > region->inset_y)) {
        /* More than a code holds: the rectangle, as an outline. */
        ClipShapePolygon *polygon = &region->polygon;
        int x[2] = {left, width - right}, y[2] = {top, height - bottom};
        for (unsigned i = 0; i < 4; i++) {
            polygon->vertex[i][0] = (int16_t) (((int64_t)
                x[i == 1u || i == 2u] * CLIP_SHAPE_POLYGON_UNIT + width / 2)
                / width);
            polygon->vertex[i][1] = (int16_t) (((int64_t)
                y[i / 2u] * CLIP_SHAPE_POLYGON_UNIT + height / 2) / height);
        }
        polygon->count = 4u;
        polygon->runs[0] = polygon->runs[1] = 1u;
        region->inset_x = region->inset_y = 0;
        return;
    }
    if (extra[0] == 0 && extra[1] == 0) {
        int more_x = smaller(left - region->inset_x,
                             (int) CLIP_SHAPE_AXIS_MASK);
        int more_y = smaller(top - region->inset_y,
                             (int) CLIP_SHAPE_AXIS_MASK);
        if (more_x != 0 || more_y != 0)
            region->code = (int) (((uint32_t) CLIP_SHAPE_CODE_INSET_BOTH << 28)
                | (uint32_t) more_x
                | ((uint32_t) more_y << CLIP_SHAPE_AXIS_BITS));
        return;
    }
    region->code = (int) (((uint32_t) CLIP_SHAPE_CODE_INSET << 28)
        | ((uint32_t) extra[0] & CLIP_SHAPE_AXIS_MASK)
        | (((uint32_t) extra[1] & CLIP_SHAPE_AXIS_MASK)
           << CLIP_SHAPE_AXIS_BITS));
}

static void resolve_round(const ClipShape *shape, int width, int height,
                          float font_px, ClipShapeRegion *region)
{
    float size[2] = {(float) width, (float) height};
    float center[2], radius[2], near_side[2], far_side[2];
    for (unsigned i = 0; i < 2; i++) {
        center[i] = resolve_length(&shape->value[2u + i], size[i], font_px);
        float before = fabsf(center[i]), after = fabsf(size[i] - center[i]);
        near_side[i] = before < after ? before : after;
        far_side[i] = before < after ? after : before;
    }
    bool circle = shape->kind == CLIP_SHAPE_CIRCLE;
    if (circle) {
        near_side[0] = near_side[1] = fminf(near_side[0], near_side[1]);
        far_side[0] = far_side[1] = fmaxf(far_side[0], far_side[1]);
        size[0] = size[1] = sqrtf(
            ((float) width * (float) width
             + (float) height * (float) height) / 2.0f);
    }
    for (unsigned i = 0; i < 2; i++) {
        radius[i] = shape->radius[i] == CLIP_SHAPE_RADIUS_CLOSEST
            ? near_side[i]
            : shape->radius[i] == CLIP_SHAPE_RADIUS_FARTHEST ? far_side[i]
            : resolve_length(&shape->value[i], size[i], font_px);
        if (radius[i] < 0.5f) {
            region->empty = true;
            return;
        }
    }
    /* The box's nearest and farthest points from the centre, in units of
       the radii: nothing of it is inside, or all of it is. */
    float nearest = 0.0f, farthest = 0.0f;
    for (unsigned i = 0; i < 2; i++) {
        float limit = i == 0 ? (float) width : (float) height;
        float gap = center[i] < 0.0f ? -center[i]
            : center[i] > limit ? center[i] - limit : 0.0f;
        float reach = fmaxf(fabsf(center[i]), fabsf(limit - center[i]));
        nearest += gap / radius[i] * (gap / radius[i]);
        farthest += reach / radius[i] * (reach / radius[i]);
    }
    if (nearest >= 1.0f) {
        region->empty = true;
        return;
    }
    if (farthest <= 1.0f) return;
    int rx = round_px(radius[0]), ry = round_px(radius[1]);
    if (rx > (int) CLIP_SHAPE_AXIS_MASK || ry > (int) CLIP_SHAPE_AXIS_MASK)
        return;
    if (fabsf(center[0] - (float) width / 2.0f) < 1.0f
        && fabsf(center[1] - (float) height / 2.0f) < 1.0f) {
        region->clips = true;
        if (2 * rx < width)
            region->inset_x = smaller((width - 2 * rx) / 2,
                                      CLIP_SHAPE_INSET_LIMIT);
        if (2 * ry < height)
            region->inset_y = smaller((height - 2 * ry) / 2,
                                      CLIP_SHAPE_INSET_LIMIT);
        region->code = (int) (((uint32_t) CLIP_SHAPE_CODE_ELLIPSE << 28)
            | (uint32_t) rx | ((uint32_t) ry << CLIP_SHAPE_AXIS_BITS));
        return;
    }
    int cx = round_px(center[0]), cy = round_px(center[1]);
    if (!circle || cx < 0 || cy < 0 || cx > (int) CLIP_SHAPE_CENTER_MASK
        || cy > (int) CLIP_SHAPE_CENTER_MASK
        || rx > (int) CLIP_SHAPE_RADIUS_MASK) return;
    region->clips = true;
    region->code = (int) (((uint32_t) CLIP_SHAPE_CODE_CIRCLE_AT << 28)
        | (uint32_t) cx | ((uint32_t) cy << 9) | ((uint32_t) rx << 18));
}

static int turn(const int a[2], const int b[2], const int c[2])
{
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

/* A row starts one stretch at most per place the outline turns downwards,
   and a column per place it turns right. */
static uint8_t polygon_runs(const ClipShapePolygon *polygon, unsigned axis)
{
    unsigned count = polygon->count, turns = 0;
    int last = 0;
    for (unsigned i = 0; i < 2u * count; i++) {
        int step = polygon->vertex[(i + 1u) % count][axis]
            - polygon->vertex[i % count][axis];
        if (step == 0) continue;
        if (step > 0 && last < 0 && i >= count) turns++;
        last = step;
    }
    return (uint8_t) (turns == 0 ? 1u : turns);
}

/* Any outline of up to CLIP_SHAPE_VERTEX_LIMIT vertices near the box. */
static void resolve_outline(const ClipShape *shape, int width, int height,
                            float font_px, ClipShapeRegion *region)
{
    ClipShapePolygon *polygon = &region->polygon;
    for (unsigned i = 0; i < 2u * shape->count; i++) {
        float size = (float) (i % 2u == 0 ? width : height);
        float at = resolve_length(&shape->value[i], size, font_px)
            * (float) CLIP_SHAPE_POLYGON_UNIT / size;
        if (!(fabsf(at) < (float) INT16_MAX)) return;
        polygon->vertex[i / 2u][i % 2u] = (int16_t) round_px(at);
    }
    polygon->count = (uint8_t) shape->count;
    polygon->evenodd = shape->evenodd;
    polygon->runs[0] = polygon_runs(polygon, 1u);
    polygon->runs[1] = polygon_runs(polygon, 0u);
    region->clips = true;
}

static void resolve_polygon(const ClipShape *shape, int width, int height,
                            float font_px, ClipShapeRegion *region)
{
    if (shape->count > CLIP_SHAPE_VERTEX_LIMIT) return;
    if (shape->count > CLIP_SHAPE_CODE_VERTICES) {
        resolve_outline(shape, width, height, font_px, region);
        return;
    }
    unsigned count = shape->count;
    int steps = count == 3u ? CLIP_SHAPE_TRIANGLE_STEPS
                            : CLIP_SHAPE_QUAD_STEPS;
    unsigned bits = count == 3u ? 4u : 3u;
    int vertex[CLIP_SHAPE_CODE_VERTICES][2];
    uint32_t code = 0;
    for (unsigned i = 0; i < 2u * count; i++) {
        float size = (float) (i % 2u == 0 ? width : height);
        float value = resolve_length(&shape->value[i], size, font_px);
        int step = round_px(value * (float) steps / size);
        /* Only a vertex the grid holds to the pixel is drawn there. */
        if (step < 0 || step > steps
            || fabsf((float) step * size / (float) steps - value) > 1.0f) {
            resolve_outline(shape, width, height, font_px, region);
            return;
        }
        vertex[i / 2u][i % 2u] = step;
        code |= (uint32_t) step << (i * bits);
    }
    bool left = false, right = false;
    for (unsigned i = 0; i < count; i++) {
        int side = turn(vertex[i], vertex[(i + 1u) % count],
                        vertex[(i + 2u) % count]);
        if (side > 0) left = true;
        if (side < 0) right = true;
    }
    if (!left && !right) {
        region->empty = true;
        return;
    }
    /* A row can cross a concave or crossed outline more than once. */
    if (left && right) {
        resolve_outline(shape, width, height, font_px, region);
        return;
    }
    region->clips = true;
    region->code = (int) (code | ((uint32_t) (count == 3u
        ? CLIP_SHAPE_CODE_TRIANGLE : CLIP_SHAPE_CODE_QUAD) << 28));
}

void clip_shape_resolve(const ClipShape *shape, int width, int height,
                        float font_px, ClipShapeRegion *region)
{
    *region = (ClipShapeRegion) {0};
    if (width <= 0 || height <= 0) return;
    if (clip_shape_always_empty(shape)) region->empty = true;
    else if (shape->kind == CLIP_SHAPE_INSET)
        resolve_inset(shape, width, height, font_px, region);
    else if (shape->kind == CLIP_SHAPE_POLYGON)
        resolve_polygon(shape, width, height, font_px, region);
    else resolve_round(shape, width, height, font_px, region);
}

static int axis_field(int code, unsigned axis)
{
    return (int) (((uint32_t) code >> (axis * CLIP_SHAPE_AXIS_BITS))
                  & CLIP_SHAPE_AXIS_MASK);
}

/* An inset field is two's complement within its bits. */
static int inset_field(int code, unsigned axis)
{
    int value = axis_field(code, axis);
    int sign = (int) ((CLIP_SHAPE_AXIS_MASK >> 1) + 1u);
    return value >= sign ? value - 2 * sign : value;
}

static bool polygon_contains(int code, unsigned count, unsigned bits,
                             int steps, int width, int height, int x, int y)
{
    /* Pixel centre and vertices, in half pixels times `steps`. */
    int64_t px = ((int64_t) x * 2 + 1) * steps;
    int64_t py = ((int64_t) y * 2 + 1) * steps;
    int64_t vertex[CLIP_SHAPE_CODE_VERTICES][2];
    uint32_t mask = (1u << bits) - 1u;
    for (unsigned i = 0; i < 2u * count; i++)
        vertex[i / 2u][i % 2u] = (int64_t)
            (((uint32_t) code >> (i * bits)) & mask) * 2
            * (i % 2u == 0 ? width : height);
    bool left = false, right = false;
    for (unsigned i = 0; i < count; i++) {
        const int64_t *a = vertex[i], *b = vertex[(i + 1u) % count];
        int64_t side = (b[0] - a[0]) * (py - a[1])
            - (b[1] - a[1]) * (px - a[0]);
        if (side > 0) left = true;
        if (side < 0) right = true;
    }
    return !(left && right);
}

bool clip_shape_contains(int code, int width, int height, int x, int y)
{
    if (x < 0 || y < 0 || x >= width || y >= height) return false;
    switch (clip_shape_code_kind(code)) {
    case CLIP_SHAPE_CODE_INSET: {
        int ex = inset_field(code, 0), ey = inset_field(code, 1);
        return x >= ex && y >= ey && x < width + (ex < 0 ? ex : 0)
            && y < height + (ey < 0 ? ey : 0);
    }
    case CLIP_SHAPE_CODE_INSET_BOTH: {
        int ex = axis_field(code, 0), ey = axis_field(code, 1);
        return x >= ex && y >= ey && x < width - ex && y < height - ey;
    }
    case CLIP_SHAPE_CODE_ELLIPSE: {
        int64_t rx = axis_field(code, 0), ry = axis_field(code, 1);
        int64_t dx = (int64_t) x * 2 + 1 - width;
        int64_t dy = (int64_t) y * 2 + 1 - height;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        /* The radii have 14 bits, so past here every product fits 60. */
        if (dx > 2 * rx || dy > 2 * ry) return false;
        return dx * dx * ry * ry + dy * dy * rx * rx
            <= 4 * rx * rx * ry * ry;
    }
    case CLIP_SHAPE_CODE_CIRCLE_AT: {
        int64_t radius = ((uint32_t) code >> 18) & CLIP_SHAPE_RADIUS_MASK;
        int64_t dx = (int64_t) x * 2 + 1
            - 2 * (int64_t) ((uint32_t) code & CLIP_SHAPE_CENTER_MASK);
        int64_t dy = (int64_t) y * 2 + 1
            - 2 * (int64_t) (((uint32_t) code >> 9) & CLIP_SHAPE_CENTER_MASK);
        return dx * dx + dy * dy <= 4 * radius * radius;
    }
    case CLIP_SHAPE_CODE_TRIANGLE:
        return polygon_contains(code, 3u, 4u, CLIP_SHAPE_TRIANGLE_STEPS,
                                width, height, x, y);
    case CLIP_SHAPE_CODE_QUAD:
        return polygon_contains(code, 4u, 3u, CLIP_SHAPE_QUAD_STEPS,
                                width, height, x, y);
    default:
        return true;
    }
}

bool clip_shape_row_span(int code, int width, int height, int y,
                         int *x0, int *x1)
{
    if (*x0 < 0) *x0 = 0;
    if (*x1 > width) *x1 = width;
    while (*x0 < *x1 && !clip_shape_contains(code, width, height, *x0, y))
        (*x0)++;
    while (*x0 < *x1 && !clip_shape_contains(code, width, height, *x1 - 1, y))
        (*x1)--;
    return *x0 < *x1;
}

unsigned clip_shape_polygon_runs(const ClipShapePolygon *polygon, int code)
{
    return polygon->runs[((uint32_t) code >> CLIP_SHAPE_TURN_SHIFT) & 1u];
}

/* A vertex after the code's clockwise turns; each takes (x, y) to
   (1 - y, x). */
static void polygon_vertex(const ClipShapePolygon *polygon, unsigned index,
                           unsigned turns, int64_t vertex[2])
{
    int x = polygon->vertex[index][0], y = polygon->vertex[index][1];
    for (; turns != 0; turns--) {
        int turned = CLIP_SHAPE_POLYGON_UNIT - y;
        y = x;
        x = turned;
    }
    vertex[0] = x;
    vertex[1] = y;
}

bool clip_shape_polygon_span(const ClipShapePolygon *polygon, int code,
                             int width, int height, int y, unsigned run,
                             int *x0, int *x1)
{
    enum { UNIT = CLIP_SHAPE_POLYGON_UNIT };
    if (y < 0 || y >= height || width <= 0) return false;
    unsigned turns = ((uint32_t) code >> CLIP_SHAPE_TURN_SHIFT) & 3u;
    /* Where the outline crosses the row's centre line, left to right, as
       the first pixel whose centre is not left of it. */
    int crossing[CLIP_SHAPE_VERTEX_LIMIT];
    int8_t direction[CLIP_SHAPE_VERTEX_LIMIT];
    unsigned count = 0;
    /* Heights in half pixels times UNIT. */
    int64_t row = ((int64_t) y * 2 + 1) * UNIT;
    int64_t a[2], b[2];
    polygon_vertex(polygon, polygon->count - 1u, turns, a);
    for (unsigned i = 0; i < polygon->count; i++, a[0] = b[0], a[1] = b[1]) {
        polygon_vertex(polygon, i, turns, b);
        int64_t from = a[1] * 2 * height, to = b[1] * 2 * height;
        if ((from <= row) == (to <= row)) continue;
        int64_t at = (a[0] + (b[0] - a[0]) * (row - from) / (to - from))
            * 2 * width - UNIT;
        int pixel = at <= 0 ? 0 : at > (int64_t) width * 2 * UNIT ? width
            : (int) ((at + 2 * UNIT - 1) / (2 * UNIT));
        unsigned slot = count++;
        for (; slot != 0 && crossing[slot - 1u] > pixel; slot--) {
            crossing[slot] = crossing[slot - 1u];
            direction[slot] = direction[slot - 1u];
        }
        crossing[slot] = pixel;
        direction[slot] = to > from ? 1 : -1;
    }
    int winding = 0, first = width, last = 0;
    unsigned seen = 0;
    for (unsigned i = 0; i + 1u < count; i++) {
        winding += polygon->evenodd ? 1 : direction[i];
        bool inside = polygon->evenodd ? (winding & 1) != 0 : winding != 0;
        if (!inside || crossing[i] >= crossing[i + 1u]) continue;
        /* Two stretches that touch are one. */
        if (seen == 0 || crossing[i] != last) {
            if (run != 0 && seen == run) break;
            seen++;
            if (run != 0 || seen == 1u) first = crossing[i];
        }
        last = crossing[i + 1u];
    }
    if (seen == 0 || seen < run) return false;
    if (first > *x0) *x0 = first;
    if (last < *x1) *x1 = last;
    return *x0 < *x1;
}

static uint32_t scale_field(int value, int numerator, int denominator,
                            int limit)
{
    int64_t scaled = (int64_t) value * numerator;
    scaled = (scaled + (scaled < 0 ? -denominator : denominator) / 2)
        / denominator;
    /* A field must not vanish: an all-zero code would turn the clip off. */
    if (scaled == 0 && value != 0) scaled = value < 0 ? -1 : 1;
    if (scaled > limit) scaled = limit;
    if (scaled < -limit) scaled = -limit;
    return (uint32_t) (int32_t) scaled;
}

int clip_shape_scale_code(int code, int numerator, int denominator)
{
    if (numerator <= 0 || denominator <= 0) return code;
    uint32_t bits = (uint32_t) code;
    uint32_t scaled = bits & UINT32_C(0xf0000000);
    switch (clip_shape_code_kind(code)) {
    case CLIP_SHAPE_CODE_INSET:
        for (unsigned axis = 0; axis < 2; axis++)
            scaled |= (scale_field(inset_field(code, axis), numerator,
                                   denominator,
                                   (int) (CLIP_SHAPE_AXIS_MASK >> 1))
                       & CLIP_SHAPE_AXIS_MASK)
                << (axis * CLIP_SHAPE_AXIS_BITS);
        return (int) scaled;
    case CLIP_SHAPE_CODE_INSET_BOTH:
    case CLIP_SHAPE_CODE_ELLIPSE:
        for (unsigned axis = 0; axis < 2; axis++)
            scaled |= scale_field(axis_field(code, axis), numerator,
                                  denominator, (int) CLIP_SHAPE_AXIS_MASK)
                << (axis * CLIP_SHAPE_AXIS_BITS);
        return (int) scaled;
    case CLIP_SHAPE_CODE_CIRCLE_AT:
        scaled |= scale_field((int) (bits & CLIP_SHAPE_CENTER_MASK),
                              numerator, denominator,
                              (int) CLIP_SHAPE_CENTER_MASK);
        scaled |= scale_field((int) ((bits >> 9) & CLIP_SHAPE_CENTER_MASK),
                              numerator, denominator,
                              (int) CLIP_SHAPE_CENTER_MASK) << 9;
        scaled |= scale_field((int) ((bits >> 18) & CLIP_SHAPE_RADIUS_MASK),
                              numerator, denominator,
                              (int) CLIP_SHAPE_RADIUS_MASK) << 18;
        return (int) scaled;
    default:
        /* Polygon vertices are fractions of the box. */
        return code;
    }
}

/* One clockwise quarter turn takes (x, y) to (height - y, x). */
static int rotate_code_once(int code, int height)
{
    uint32_t bits = (uint32_t) code;
    uint32_t turned = bits & UINT32_C(0xf0000000);
    switch (clip_shape_code_kind(code)) {
    case CLIP_SHAPE_CODE_INSET:
        return (int) (turned
            | ((uint32_t) -inset_field(code, 1) & CLIP_SHAPE_AXIS_MASK)
            | ((bits & CLIP_SHAPE_AXIS_MASK) << CLIP_SHAPE_AXIS_BITS));
    case CLIP_SHAPE_CODE_INSET_BOTH:
    case CLIP_SHAPE_CODE_ELLIPSE:
        return (int) (turned | (uint32_t) axis_field(code, 1)
            | ((bits & CLIP_SHAPE_AXIS_MASK) << CLIP_SHAPE_AXIS_BITS));
    case CLIP_SHAPE_CODE_CIRCLE_AT: {
        int x = height - (int) ((bits >> 9) & CLIP_SHAPE_CENTER_MASK);
        if (x < 0 || x > (int) CLIP_SHAPE_CENTER_MASK)
            return CLIP_SHAPE_CODE_NONE;
        return (int) (turned | (uint32_t) x
            | ((bits & CLIP_SHAPE_CENTER_MASK) << 9)
            | (bits & (CLIP_SHAPE_RADIUS_MASK << 18)));
    }
    case CLIP_SHAPE_CODE_TRIANGLE:
    case CLIP_SHAPE_CODE_QUAD: {
        bool triangle = clip_shape_code_kind(code) == CLIP_SHAPE_CODE_TRIANGLE;
        unsigned width = triangle ? 4u : 3u, count = triangle ? 3u : 4u;
        uint32_t mask = (1u << width) - 1u;
        uint32_t steps = triangle ? CLIP_SHAPE_TRIANGLE_STEPS
                                  : CLIP_SHAPE_QUAD_STEPS;
        for (unsigned i = 0; i < count; i++) {
            uint32_t x = (bits >> (2u * i * width)) & mask;
            uint32_t y = (bits >> ((2u * i + 1u) * width)) & mask;
            turned |= (steps - y) << (2u * i * width)
                | x << ((2u * i + 1u) * width);
        }
        return (int) turned;
    }
    case CLIP_SHAPE_CODE_POLYGON: {
        uint32_t turns = ((bits >> CLIP_SHAPE_TURN_SHIFT) + 1u) & 3u;
        return (int) ((bits & ~(UINT32_C(3) << CLIP_SHAPE_TURN_SHIFT))
                      | turns << CLIP_SHAPE_TURN_SHIFT);
    }
    default:
        return code;
    }
}

int clip_shape_rotate_code(int code, unsigned quadrants, int width,
                           int height)
{
    for (quadrants &= 3u; quadrants != 0; quadrants--) {
        code = rotate_code_once(code, height);
        int turned = width;
        width = height;
        height = turned;
    }
    return code;
}
