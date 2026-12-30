/* CSS basic shapes for clip-path (see clip_shape.h). */
#include "clip_shape.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CLIP_SHAPE_AXIS_BITS 14u
#define CLIP_SHAPE_AXIS_MASK ((1u << CLIP_SHAPE_AXIS_BITS) - 1u)
#define CLIP_SHAPE_CENTER_MASK 0x1ffu
#define CLIP_SHAPE_RADIUS_MASK 0x3ffu
/* LayoutNodeBox keeps its clip insets in a byte each. */
#define CLIP_SHAPE_INSET_LIMIT 255
#define CLIP_SHAPE_ROOT_FONT_PX 16.0f
/* Far outside any layout coordinate, and still exact as an int. */
#define CLIP_SHAPE_LENGTH_LIMIT 1000000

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

/* A length in a unit of its own, or a math function of such. */
static bool take_other_length(const Stylesheet *sheet, const char **at,
                              ClipShapeLength *length)
{
    size_t count = 0, depth = 0;
    for (char c; (c = (*at)[count]) != '\0'; count++) {
        if (depth == 0 && !isalnum((unsigned char) c) && c != '.' && c != '('
            && !(count == 0 && (c == '-' || c == '+'))) break;
        if (c == '(') depth++;
        else if (c == ')' && --depth == 0) {
            count++;
            break;
        }
    }
    bool percent = false;
    int px = sheet == NULL || count == 0 || depth != 0 ? INT_MIN
        : style_parse_length(sheet, *at, count, INT_MIN, &percent);
    /* Anything larger is no length, but the style's name for a sum. */
    if (px < -CLIP_SHAPE_LENGTH_LIMIT || px > CLIP_SHAPE_LENGTH_LIMIT)
        return false;
    *length = (ClipShapeLength) {0};
    if (percent) length->percent = (float) px;
    else length->px = (float) px;
    *at += count;
    skip_space(at);
    return true;
}

static bool take_dimension(const Stylesheet *sheet, const char **at,
                           ClipShapeLength *length)
{
    char *end = NULL;
    const char *start = *at;
    float number = strtof(*at, &end);
    if (end == *at) return take_other_length(sheet, at, length);
    if (!isfinite(number)) return false;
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
    else if (isalpha((unsigned char) **at)) {
        *at = start;
        return take_other_length(sheet, at, length);
    } else if (number != 0.0f) return false;
    skip_space(at);
    return true;
}

/* A calc() sum of lengths without nested sums. */
static bool take_sum(const Stylesheet *sheet, const char **at,
                     ClipShapeLength *length)
{
    ClipShapeLength sum = {0};
    float sign = 1.0f;
    for (;;) {
        ClipShapeLength term;
        skip_space(at);
        if (!take_dimension(sheet, at, &term)) return false;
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

static bool take_length(const Stylesheet *sheet, const char **at,
                        ClipShapeLength *length)
{
    if (strncasecmp(*at, "calc(", 5) != 0)
        return take_dimension(sheet, at, length);
    const char *inside = *at + 5;
    if (!take_sum(sheet, &inside, length))
        return take_other_length(sheet, at, length);
    *at = inside;
    return true;
}

static bool length_is_zero(const ClipShapeLength *length)
{
    return length->px == 0.0f && length->percent == 0.0f
        && length->em == 0.0f;
}

/* A radius: a negative number is invalid, and a negative calc() is 0. */
static bool take_radius(const Stylesheet *sheet, const char **at, ClipShapeLength *length)
{
    bool sum = strncasecmp(*at, "calc(", 5) == 0;
    if (!take_length(sheet, at, length)) return false;
    return sum || (length->px >= 0.0f && length->percent >= 0.0f
                   && length->em >= 0.0f);
}

/* One to four radii, and after a slash one to four more. */
static bool parse_corners(const Stylesheet *sheet, const char **at,
                          ClipShapeLength corner[8])
{
    for (unsigned axis = 0; axis < 2; axis++) {
        ClipShapeLength *radius = corner + 4u * axis;
        unsigned count = 0;
        while (count < 4 && **at != ')' && **at != '/')
            if (!take_radius(sheet, at, &radius[count++])) return false;
        if (count == 0) return false;
        if (count < 2) radius[1] = radius[0];
        if (count < 3) radius[2] = radius[0];
        if (count < 4) radius[3] = radius[1];
        if (axis == 0) memcpy(corner + 4, corner, 4u * sizeof(*corner));
        if (**at != '/' || axis != 0) break;
        (*at)++;
        skip_space(at);
    }
    return true;
}

static bool length_equal(const ClipShapeLength *a, const ClipShapeLength *b)
{
    return a->px == b->px && a->percent == b->percent && a->em == b->em;
}

/* 100% less a length and, when given, one more. */
static ClipShapeLength length_from_end(const ClipShapeLength *length,
                                       const ClipShapeLength *more)
{
    return (ClipShapeLength) {
        .px = -length->px - (more == NULL ? 0.0f : more->px),
        .percent = 100.0f - length->percent
            - (more == NULL ? 0.0f : more->percent),
        .em = -length->em - (more == NULL ? 0.0f : more->em)
    };
}

/* inset(), or rect() or xywh() turned into one; `name` is its first
   letter. */
static bool parse_inset(const Stylesheet *sheet, const char **at,
                        ClipShape *shape, char name)
{
    ClipShapeLength *value = shape->value;
    unsigned count = 0;
    bool edges = name == 'r' || name == 'R', size = name == 'x' || name == 'X';
    while (**at != ')') {
        if (count != 0 && take_word(at, "round")) {
            shape->rounded = true;
            if (!parse_corners(sheet, at, value + 4)) return false;
            break;
        }
        if (count == 4) return false;
        if (edges && take_word(at, "auto"))
            value[count].percent = count == 1 || count == 2 ? 100.0f : 0.0f;
        else if (!(size && count > 1 ? take_radius(sheet, at, &value[count])
                   : take_length(sheet, at, &value[count]))) return false;
        count++;
    }
    if (count == 0 || ((edges || size) && count != 4)) return false;
    if (count < 2) value[1] = value[0];
    if (count < 3) value[2] = value[0];
    if (count < 4) value[3] = value[1];
    if (edges) {
        value[1] = length_from_end(&value[1], NULL);
        value[2] = length_from_end(&value[2], NULL);
    } else if (size) {
        ClipShapeLength x = value[0], y = value[1];
        value[1] = length_from_end(&value[2], &x);
        value[2] = length_from_end(&value[3], &y);
        value[0] = y;
        value[3] = x;
    }
    return true;
}

/* One or two parts; the four-part edge offsets are not read. */
static bool parse_position(const Stylesheet *sheet, const char **at, ClipShape *shape)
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
            if (!take_length(sheet, at, &value)) return false;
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

static bool parse_round(const Stylesheet *sheet, const char **at,
                        ClipShape *shape)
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
            else if (take_radius(sheet, at, &shape->value[i]))
                shape->radius[i] = CLIP_SHAPE_RADIUS_LENGTH;
            else return false;
        }
    }
    if (!positioned) positioned = take_word(at, "at");
    if (radii == 1u) {
        shape->radius[1] = shape->radius[0];
        shape->value[1] = shape->value[0];
    }
    return !positioned || (**at != ')' && parse_position(sheet, at, shape));
}

static float resolve_length(const ClipShapeLength *length, float basis,
                            float font_px)
{
    float limit = (float) CLIP_SHAPE_LENGTH_LIMIT;
    float value = length->px + length->percent * basis / 100.0f
        + length->em * font_px;
    if (!(value > -limit)) return -limit;
    return value < limit ? value : limit;
}

/* Reads the vertices, into `outline` when there is one: a box of `size`. */
static bool read_vertices(const Stylesheet *sheet, const char **at,
                          ClipShape *shape, ClipShapeOutline *outline,
                          const int size[2], float font_px)
{
    ClipShapeLength first[2] = {{0}, {0}}, vertex[2];
    bool same[2] = {true, true};
    for (size_t count = 0;; count++) {
        for (unsigned axis = 0; axis < 2; axis++) {
            if (!take_length(sheet, at, &vertex[axis])) return false;
            if (count == 0) first[axis] = vertex[axis];
            else same[axis] = same[axis]
                && length_equal(&vertex[axis], &first[axis]);
        }
        if (outline != NULL)
            clip_shape_outline_point(outline,
                resolve_length(&vertex[0], (float) size[0], font_px),
                resolve_length(&vertex[1], (float) size[1], font_px),
                count == 0);
        if (**at != ',') {
            if (shape != NULL) shape->flat = same[0] || same[1] || count < 2;
            return true;
        }
        (*at)++;
        skip_space(at);
    }
}

static bool take_fill_rule(const char **at, ClipShape *shape)
{
    shape->evenodd = take_word(at, "evenodd");
    if (!shape->evenodd && !take_word(at, "nonzero")) return true;
    if (**at != ',') return false;
    (*at)++;
    skip_space(at);
    return true;
}

/* A string, or for url() bare text, up to the closing bracket. */
static bool take_text(const char **at, ClipShape *shape)
{
    bool path = shape->kind == CLIP_SHAPE_PATH;
    char quote = '\0';
    if (**at == '"' || **at == '\'') quote = *(*at)++;
    if (quote == '\0' && path) return false;
    skip_space(at);
    const char *end = strchr(*at, quote == '\0' ? ')' : quote);
    if (end == NULL) return false;
    shape->text = *at;
    shape->length = (size_t) (end - *at);
    *at = quote == '\0' ? end : end + 1;
    skip_space(at);
    if (path)
        /* The data starts with a move, and is no markup. */
        return (*shape->text == 'M' || *shape->text == 'm')
            && memchr(shape->text, '<', shape->length) == NULL
            && memchr(shape->text, '"', shape->length) == NULL;
    if (shape->length < 2 || *shape->text != '#') return false;
    shape->text++;
    shape->length--;
    return true;
}

static bool take_box(const char **at, ClipShape *shape)
{
    static const struct { const char *name; ClipShapeBox box; } boxes[] = {
        {"border-box", CLIP_SHAPE_BORDER_BOX},
        {"padding-box", CLIP_SHAPE_PADDING_BOX},
        {"content-box", CLIP_SHAPE_CONTENT_BOX},
        {"margin-box", CLIP_SHAPE_MARGIN_BOX},
        /* What the boxes of SVG stand for on others. */
        {"fill-box", CLIP_SHAPE_CONTENT_BOX},
        {"stroke-box", CLIP_SHAPE_BORDER_BOX},
        {"view-box", CLIP_SHAPE_BORDER_BOX}
    };
    for (size_t i = 0; i < sizeof(boxes) / sizeof(boxes[0]); i++)
        if (take_word(at, boxes[i].name)) {
            shape->box = boxes[i].box;
            return true;
        }
    return false;
}

static bool parse_function(const Stylesheet *sheet, const char **at,
                           ClipShape *shape)
{
    static const struct { const char *name; ClipShapeKind kind; } shapes[] = {
        {"inset(", CLIP_SHAPE_INSET}, {"rect(", CLIP_SHAPE_INSET},
        {"xywh(", CLIP_SHAPE_INSET}, {"circle(", CLIP_SHAPE_CIRCLE},
        {"ellipse(", CLIP_SHAPE_ELLIPSE}, {"polygon(", CLIP_SHAPE_POLYGON},
        {"path(", CLIP_SHAPE_PATH}, {"url(", CLIP_SHAPE_REFERENCE}
    };
    const char *name = *at;
    size_t i = 0, length = 0;
    for (;; i++) {
        if (i == sizeof(shapes) / sizeof(shapes[0])) return false;
        length = strlen(shapes[i].name);
        if (strncasecmp(name, shapes[i].name, length) == 0) break;
    }
    shape->kind = shapes[i].kind;
    *at += length;
    skip_space(at);
    bool read = false;
    switch (shape->kind) {
    case CLIP_SHAPE_INSET:
        read = parse_inset(sheet, at, shape, *name);
        break;
    case CLIP_SHAPE_CIRCLE:
    case CLIP_SHAPE_ELLIPSE:
        read = parse_round(sheet, at, shape);
        break;
    case CLIP_SHAPE_POLYGON:
        read = take_fill_rule(at, shape);
        shape->text = *at;
        read = read && read_vertices(sheet, at, shape, NULL, NULL, 0.0f);
        break;
    case CLIP_SHAPE_PATH:
        read = take_fill_rule(at, shape) && take_text(at, shape);
        break;
    case CLIP_SHAPE_REFERENCE:
        read = take_text(at, shape);
        break;
    }
    if (!read || **at != ')') return false;
    (*at)++;
    skip_space(at);
    return true;
}

bool clip_shape_parse(const Stylesheet *sheet, const char *text,
                      ClipShape *shape)
{
    *shape = (ClipShape) {0};
    skip_space(&text);
    bool boxed = take_box(&text, shape);
    /* A box alone is its own edges. */
    if (*text == '\0') return boxed;
    if (!parse_function(sheet, &text, shape)) return false;
    if (shape->kind == CLIP_SHAPE_REFERENCE) return !boxed && *text == '\0';
    if (!boxed) (void) take_box(&text, shape);
    return *text == '\0';
}

static bool insets_close(const ClipShapeLength *a, const ClipShapeLength *b)
{
    return a->percent + b->percent >= 100.0f && a->px + b->px >= 0.0f
        && a->em + b->em >= 0.0f;
}

bool clip_shape_parse_rect(const Stylesheet *sheet, char *text,
                           ClipShape *shape)
{
    for (char *at = text; *at != '\0'; at++)
        if (*at == ',') *at = ' ';
    return strncasecmp(text, "rect(", 5) == 0
        && clip_shape_parse(sheet, text, shape);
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
    default:
        return false;
    }
}

static bool whole_px(const ClipShapeLength *length, unsigned limit,
                     unsigned *px)
{
    if (length->percent != 0.0f || length->em != 0.0f || length->px < 0.0f
        || length->px > (float) limit || length->px != floorf(length->px))
        return false;
    *px = (unsigned) length->px;
    return true;
}

bool clip_shape_uniform_inset(const ClipShape *shape, unsigned limit,
                              unsigned radius_limit, unsigned *inset,
                              bool *percent, unsigned *radius)
{
    if (shape->kind != CLIP_SHAPE_INSET
        || shape->box != CLIP_SHAPE_BORDER_BOX) return false;
    const ClipShapeLength *value = shape->value;
    for (unsigned i = 1; i < 12; i++)
        if (!length_equal(&value[i < 4 ? 0 : 4], &value[i])) return false;
    ClipShapeLength size = value[0];
    *percent = size.percent != 0.0f && size.px == 0.0f && size.em == 0.0f;
    if (*percent) size = (ClipShapeLength) {.px = size.percent};
    return whole_px(&size, limit, inset)
        && whole_px(&value[4], radius_limit, radius);
}

void clip_shape_outline_begin(ClipShapeOutline *outline, Budget *budget,
                              int width, int height)
{
    if (width <= 0 || height <= 0) {
        *outline = (ClipShapeOutline) {
            .budget = budget,
            .failed = true
        };
        return;
    }
    *outline = (ClipShapeOutline) {
        .budget = budget,
        .unit = {(float) CLIP_SHAPE_POLYGON_UNIT / (float) width,
                 (float) CLIP_SHAPE_POLYGON_UNIT / (float) height},
        .turn = {1.0f, 0.0f, 0.0f, 1.0f}
    };
}

static void outline_push(ClipShapeOutline *outline, const int32_t vertex[2])
{
    if (outline->failed) return;
    ClipShapePolygon *polygon = &outline->polygon;
    int32_t kept[2] = {vertex[0], vertex[1]};
    if (polygon->count == outline->capacity) {
        size_t capacity = outline->capacity == 0
            ? 16u : outline->capacity * 2u;
        void *grown = capacity > CLIP_SHAPE_VERTEX_LIMIT ? NULL
            : budget_realloc_array(outline->budget, polygon->vertex,
                                   capacity, sizeof(*polygon->vertex));
        if (grown == NULL) {
            outline->failed = true;
            return;
        }
        polygon->vertex = grown;
        outline->capacity = capacity;
    }
    memcpy(polygon->vertex[polygon->count++], kept, sizeof(kept));
}

/* The contours are one closed line: each after the first is reached from
   the first one's start and left the same way, which covers nothing. */
static void outline_close(ClipShapeOutline *outline)
{
    if (outline->failed || outline->polygon.count == 0
        || outline->contour >= outline->polygon.count) return;
    outline_push(outline, outline->polygon.vertex[outline->contour]);
    if (outline->contour != 0)
        outline_push(outline, outline->polygon.vertex[0]);
}

void clip_shape_outline_point(void *opaque, float x, float y, bool starts)
{
    enum { REACH = 32 * CLIP_SHAPE_POLYGON_UNIT };
    ClipShapeOutline *outline = opaque;
    if (outline->failed) return;
    float at[2] = {outline->turn[0] * x + outline->turn[2] * y,
                   outline->turn[1] * x + outline->turn[3] * y};
    int32_t vertex[2];
    for (unsigned axis = 0; axis < 2; axis++) {
        float unit = (at[axis] + outline->origin[axis]) * outline->unit[axis];
        vertex[axis] = !(unit > (float) -REACH) ? -REACH
            : unit < (float) REACH ? (int32_t) floorf(unit + 0.5f) : REACH;
    }
    if (starts) {
        outline_close(outline);
        outline->contour = outline->polygon.count;
    }
    outline_push(outline, vertex);
}

/* A row starts one stretch at most per place the outline turns downwards,
   and a column per place it turns right. */
static uint16_t polygon_runs(const ClipShapePolygon *polygon, unsigned axis)
{
    size_t count = polygon->count, turns = 0;
    int last = 0;
    for (size_t i = 0; i < 2u * count; i++) {
        int step = polygon->vertex[(i + 1u) % count][axis]
            - polygon->vertex[i % count][axis];
        if (step == 0) continue;
        if (step > 0 && last < 0 && i >= count) turns++;
        last = step;
    }
    return (uint16_t) (turns == 0 ? 1u : turns);
}

static size_t polygon_bytes(uint32_t count)
{
    return count * 3u * sizeof(int32_t);
}

bool clip_shape_outline_end(ClipShapeOutline *outline,
                            ClipShapePolygon *polygon)
{
    if (outline->contour != 0) outline_close(outline);
    *polygon = outline->polygon;
    void *sized = outline->failed || polygon->count == 0 ? NULL
        : budget_realloc(outline->budget, polygon->vertex,
                         polygon_bytes(polygon->count));
    if (sized == NULL) {
        budget_free(outline->budget, polygon->vertex);
        *polygon = (ClipShapePolygon) {0};
        return false;
    }
    polygon->vertex = sized;
    polygon->runs[0] = polygon_runs(polygon, 1u);
    polygon->runs[1] = polygon_runs(polygon, 0u);
    return true;
}

bool clip_shape_polygon_equal(const ClipShapePolygon *a,
                              const ClipShapePolygon *b)
{
    return a->count == b->count && a->evenodd == b->evenodd
        && a->mask_size == b->mask_size
        && (a->count == 0
            || memcmp(a->vertex, b->vertex,
                      a->count * sizeof(*a->vertex)) == 0)
        && (a->mask_size == 0
            || memcmp(a->mask, b->mask, a->mask_size) == 0);
}

void clip_shape_polygon_free(Budget *budget, ClipShapePolygon *polygon)
{
    budget_free(budget, polygon->vertex);
    budget_free(budget, polygon->mask);
    *polygon = (ClipShapePolygon) {0};
}

bool clip_shape_polygon_copy(Budget *budget, const ClipShapePolygon *from,
                             ClipShapePolygon *to)
{
    *to = *from;
    to->vertex = NULL;
    to->mask = NULL;
    if (from->count != 0) {
        to->vertex = budget_malloc(budget, polygon_bytes(from->count));
        if (to->vertex == NULL) return false;
        memcpy(to->vertex, from->vertex, from->count * sizeof(*from->vertex));
    }
    if (from->mask_size != 0) {
        to->mask = budget_malloc(budget, from->mask_size);
        if (to->mask == NULL) {
            clip_shape_polygon_free(budget, to);
            return false;
        }
        memcpy(to->mask, from->mask, from->mask_size);
    }
    return true;
}

static int round_px(float value)
{
    return (int) floorf(value + 0.5f);
}

static int smaller(int a, int b)
{
    return a < b ? a : b;
}

/* A quarter of an ellipse, clockwise from `quarter` right angles past its
   leftmost point; a corner without radii is a point. */
static void outline_quarter(ClipShapeOutline *outline, float cx, float cy,
                            float rx, float ry, unsigned quarter)
{
    float longer = fmaxf(rx, ry);
    unsigned steps = longer <= 0.0f ? 0u : fminf(rx, ry) < 0.5f ? 1u
        : longer < 64.0f ? 8u : 16u;
    for (unsigned i = 0; i <= steps; i++) {
        float angle = ((float) quarter
            + (steps == 0 ? 0.0f : (float) i / (float) steps)) * 1.57079633f;
        clip_shape_outline_point(outline, cx - rx * cosf(angle),
                                 cy - ry * sinf(angle),
                                 quarter == 0 && i == 0);
    }
}

/* An inset the codes do not hold: each corner is a quarter ellipse. */
static void outline_inset(const ClipShape *shape, const float side[4],
                          int width, int height, const float size[2],
                          float font_px, ClipShapeOutline *outline)
{
    float edge[4] = {side[0], (float) width - side[1],
                     (float) height - side[2], side[3]};
    float radius[8], fit = 1.0f;
    for (unsigned i = 0; i < 8; i++)
        radius[i] = fmaxf(0.0f, resolve_length(&shape->value[4u + i],
                                               size[i / 4u], font_px));
    /* Radii that do not fit along a side shrink together. */
    for (unsigned i = 0; i < 4; i++) {
        unsigned next = (i + 1u) % 4u, axis = i % 2u;
        float room = axis == 0 ? edge[1] - edge[3] : edge[2] - edge[0];
        float sum = radius[4u * axis + i] + radius[4u * axis + next];
        if (sum * fit > room) fit = room / sum;
    }
    for (unsigned i = 0; i < 4; i++) {
        float rx = radius[i] * fit, ry = radius[4u + i] * fit;
        bool right = i == 1u || i == 2u, bottom = i >= 2u;
        outline_quarter(outline, right ? edge[1] - rx : edge[3] + rx,
                        bottom ? edge[2] - ry : edge[0] + ry, rx, ry, i);
    }
}

static void resolve_inset(const ClipShape *shape, int width, int height,
                          const int box[4], const float size[2],
                          float font_px, ClipShapeOutline *outline,
                          ClipShapeRegion *region)
{
    float exact[4];
    int side[4];
    for (unsigned i = 0; i < 4; i++) {
        exact[i] = (float) box[i]
            + resolve_length(&shape->value[i], size[1u - i % 2u], font_px);
        side[i] = round_px(exact[i]);
        /* Past the box, overflow and shadows show. An axis clips both of
           its sides or none. */
        if (side[i] < 0) region->open[1u - i % 2u] = true;
    }
    int top = side[0], right = side[1], bottom = side[2], left = side[3];
    if ((left > 0 ? left : 0) >= width - (right > 0 ? right : 0)
        || (top > 0 ? top : 0) >= height - (bottom > 0 ? bottom : 0)) {
        region->empty = true;
        return;
    }
    if (region->open[0] && region->open[1]) return;
    region->clips = true;
    if (region->open[0]) left = right = 0;
    if (region->open[1]) top = bottom = 0;
    region->inset_x = smaller(smaller(left, right), CLIP_SHAPE_INSET_LIMIT);
    region->inset_y = smaller(smaller(top, bottom), CLIP_SHAPE_INSET_LIMIT);
    if (region->open[0] || region->open[1]) return;
    int limit = (int) (CLIP_SHAPE_AXIS_MASK >> 1);
    int extra[2] = {left - right, top - bottom};
    if (shape->rounded || smaller(left, right) > region->inset_x
        || smaller(top, bottom) > region->inset_y
        || abs(extra[0]) > limit || abs(extra[1]) > limit) {
        region->inset_x = region->inset_y = 0;
        outline_inset(shape, exact, width, height, size, font_px, outline);
    } else if (extra[0] != 0 || extra[1] != 0)
        region->code = (int) (((uint32_t) CLIP_SHAPE_CODE_INSET << 28)
            | ((uint32_t) extra[0] & CLIP_SHAPE_AXIS_MASK)
            | (((uint32_t) extra[1] & CLIP_SHAPE_AXIS_MASK)
               << CLIP_SHAPE_AXIS_BITS));
}

static void resolve_round(const ClipShape *shape, int width, int height,
                          const int box[4], const float box_size[2],
                          float font_px, ClipShapeOutline *outline,
                          ClipShapeRegion *region)
{
    float size[2] = {box_size[0], box_size[1]};
    float center[2], radius[2], near_side[2], far_side[2];
    for (unsigned i = 0; i < 2; i++) {
        center[i] = resolve_length(&shape->value[2u + i], size[i], font_px);
        float before = fabsf(center[i]), after = fabsf(size[i] - center[i]);
        near_side[i] = before < after ? before : after;
        far_side[i] = before < after ? after : before;
        center[i] += (float) box[i == 0 ? 3 : 0];
    }
    bool circle = shape->kind == CLIP_SHAPE_CIRCLE;
    if (circle) {
        near_side[0] = near_side[1] = fminf(near_side[0], near_side[1]);
        far_side[0] = far_side[1] = fmaxf(far_side[0], far_side[1]);
        size[0] = size[1] = sqrtf(
            (size[0] * size[0] + size[1] * size[1]) / 2.0f);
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
    region->clips = true;
    int rx = round_px(radius[0]), ry = round_px(radius[1]);
    if (rx <= (int) CLIP_SHAPE_AXIS_MASK && ry <= (int) CLIP_SHAPE_AXIS_MASK
        && fabsf(center[0] - (float) width / 2.0f) < 1.0f
        && fabsf(center[1] - (float) height / 2.0f) < 1.0f) {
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
    if (circle && cx >= 0 && cy >= 0 && cx <= (int) CLIP_SHAPE_CENTER_MASK
        && cy <= (int) CLIP_SHAPE_CENTER_MASK
        && rx <= (int) CLIP_SHAPE_RADIUS_MASK) {
        region->code = (int) (((uint32_t) CLIP_SHAPE_CODE_CIRCLE_AT << 28)
            | (uint32_t) cx | ((uint32_t) cy << 9) | ((uint32_t) rx << 18));
        return;
    }
    for (unsigned i = 0; i < 4; i++)
        outline_quarter(outline, center[0], center[1], radius[0], radius[1],
                        i);
}

void clip_shape_resolve(const Stylesheet *sheet, const ClipShape *shape,
                        int width, int height, const int box[4],
                        float font_px, Budget *budget,
                        ClipShapeRegion *region)
{
    *region = (ClipShapeRegion) {0};
    if (width <= 0 || height <= 0) return;
    int inner[2] = {width - box[1] - box[3], height - box[0] - box[2]};
    if (clip_shape_always_empty(shape) || inner[0] <= 0 || inner[1] <= 0) {
        region->empty = true;
        return;
    }
    float size[2] = {(float) inner[0], (float) inner[1]};
    ClipShapeOutline outline;
    clip_shape_outline_begin(&outline, budget, width, height);
    if (shape->kind == CLIP_SHAPE_INSET) {
        resolve_inset(shape, width, height, box, size, font_px, &outline,
                      region);
    } else if (shape->kind == CLIP_SHAPE_POLYGON) {
        const char *at = shape->text;
        outline.origin[0] = (float) box[3];
        outline.origin[1] = (float) box[0];
        outline.polygon.evenodd = shape->evenodd;
        region->clips = read_vertices(sheet, &at, NULL, &outline, inner,
                                      font_px);
    } else {
        resolve_round(shape, width, height, box, size, font_px, &outline,
                      region);
    }
    if (outline.polygon.count == 0) return;
    if (!clip_shape_outline_end(&outline, &region->polygon))
        region->clips = false;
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

bool clip_shape_contains(int code, int width, int height, int x, int y)
{
    if (x < 0 || y < 0 || x >= width || y >= height) return false;
    switch (clip_shape_code_kind(code)) {
    case CLIP_SHAPE_CODE_INSET: {
        int ex = inset_field(code, 0), ey = inset_field(code, 1);
        return x >= ex && y >= ey && x < width + (ex < 0 ? ex : 0)
            && y < height + (ey < 0 ? ey : 0);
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
static void polygon_vertex(const ClipShapePolygon *polygon, uint32_t index,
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
    if (polygon->count == 0) {
        if (*x0 < 0) *x0 = 0;
        if (*x1 > width) *x1 = width;
        return *x0 < *x1;
    }
    unsigned turns = ((uint32_t) code >> CLIP_SHAPE_TURN_SHIFT) & 3u;
    /* Where the outline crosses the row's centre line, left to right, as
       the first pixel whose centre is not left of it, with the way it goes
       in the low bit. */
    int32_t *crossing = (int32_t *) (polygon->vertex + polygon->count);
    uint32_t count = 0;
    /* Heights in half pixels times UNIT. */
    int64_t row = ((int64_t) y * 2 + 1) * UNIT;
    int64_t a[2], b[2];
    polygon_vertex(polygon, polygon->count - 1u, turns, a);
    for (uint32_t i = 0; i < polygon->count; i++, a[0] = b[0], a[1] = b[1]) {
        polygon_vertex(polygon, i, turns, b);
        int64_t from = a[1] * 2 * height, to = b[1] * 2 * height;
        if ((from <= row) == (to <= row)) continue;
        /* Measured from its upper end, a line passed both ways crosses at
           one place. */
        bool down = to > from;
        int64_t top = down ? from : to, end = down ? to : from;
        int64_t x = down ? a[0] : b[0], reach = down ? b[0] - x : a[0] - x;
        int64_t span = end - top;
        int64_t delta = row - top;
        int64_t step = (int64_t) ((double) reach * (double) delta
                                  / (double) span);
        int64_t at = (x + step) * 2 * width - UNIT;
        int pixel = at <= 0 ? 0 : at > (int64_t) width * 2 * UNIT ? width
            : (int) ((at + 2 * UNIT - 1) / (2 * UNIT));
        if (pixel > INT_MAX / 2 - 1) pixel = INT_MAX / 2 - 1;
        uint32_t slot = count++;
        for (; slot != 0 && crossing[slot - 1u] / 2 > pixel; slot--)
            crossing[slot] = crossing[slot - 1u];
        crossing[slot] = pixel * 2 + down;
    }
    int winding = 0, first = width, last = 0;
    unsigned seen = 0;
    for (uint32_t i = 0; i + 1u < count; i++) {
        int start = crossing[i] / 2, end = crossing[i + 1u] / 2;
        winding += polygon->evenodd || (crossing[i] & 1) != 0 ? 1 : -1;
        bool inside = polygon->evenodd ? (winding & 1) != 0 : winding != 0;
        if (!inside || start >= end) continue;
        /* Two stretches that touch are one. */
        if (seen == 0 || start != last) {
            if (run != 0 && seen == run) break;
            seen++;
            if (run != 0 || seen == 1u) first = start;
        }
        last = end;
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

bool clip_shape_outline_code(ClipShapeOutline *outline, int code,
                             const ClipShapePolygon *polygon, int width,
                             int height)
{
    float across = (float) width, down = (float) height;
    float left = 0.0f, top = 0.0f, rx[4] = {0.0f}, ry[4] = {0.0f};
    switch (clip_shape_code_kind(code)) {
    case CLIP_SHAPE_CODE_POLYGON:
        if (polygon == NULL || polygon->count == 0
            || (((uint32_t) code >> CLIP_SHAPE_TURN_SHIFT) & 3u) != 0)
            return false;
        outline->polygon.evenodd = polygon->evenodd;
        for (uint32_t i = 0; i < polygon->count; i++)
            clip_shape_outline_point(outline,
                (float) polygon->vertex[i][0] * across
                    / (float) CLIP_SHAPE_POLYGON_UNIT,
                (float) polygon->vertex[i][1] * down
                    / (float) CLIP_SHAPE_POLYGON_UNIT, i == 0);
        return true;
    case CLIP_SHAPE_CODE_INSET: {
        int x = inset_field(code, 0), y = inset_field(code, 1);
        left = x > 0 ? (float) x : 0.0f;
        top = y > 0 ? (float) y : 0.0f;
        across += x < 0 ? (float) x : 0.0f;
        down += y < 0 ? (float) y : 0.0f;
        break;
    }
    case CLIP_SHAPE_CODE_ELLIPSE:
    case CLIP_SHAPE_CODE_CIRCLE_AT: {
        bool circle = clip_shape_code_kind(code) == CLIP_SHAPE_CODE_CIRCLE_AT;
        float x = across / 2.0f, y = down / 2.0f;
        rx[0] = (float) axis_field(code, 0);
        ry[0] = (float) axis_field(code, 1);
        if (circle) {
            x = (float) ((uint32_t) code & CLIP_SHAPE_CENTER_MASK);
            y = (float) (((uint32_t) code >> 9) & CLIP_SHAPE_CENTER_MASK);
            rx[0] = ry[0] = (float) (((uint32_t) code >> 18)
                                     & CLIP_SHAPE_RADIUS_MASK);
        }
        for (unsigned i = 1; i < 4; i++) rx[i] = rx[0], ry[i] = ry[0];
        left = x - rx[0];
        across = x + rx[0];
        top = y - ry[0];
        down = y + ry[0];
        break;
    }
    default: {
        int radius[8];
        style_border_radius_resolve_corners(code, width, height, radius);
        for (unsigned i = 0; i < 4; i++) {
            rx[i] = (float) radius[i];
            ry[i] = (float) radius[i + 4u];
        }
        break;
    }
    }
    for (unsigned i = 0; i < 4; i++)
        outline_quarter(outline,
            i == 1u || i == 2u ? across - rx[i] : left + rx[i],
            i >= 2u ? down - ry[i] : top + ry[i], rx[i], ry[i], i);
    return true;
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
