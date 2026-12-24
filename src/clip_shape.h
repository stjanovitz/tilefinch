#ifndef TILEFINCH_CLIP_SHAPE_H
#define TILEFINCH_CLIP_SHAPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* CSS basic shapes for clip-path that a uniform inset with round corners
   cannot express. A box keeps one word for its clip corners
   (LayoutDocument.node_clip_radius_codes); a shape is stored in the same
   word. Packed corner radii set all four high bits once cascaded, so a
   smaller non-zero value there names a shape instead. Only a clip-path box
   stores one. */
typedef enum {
    CLIP_SHAPE_CODE_NONE = 0,
    /* Extra inset of one side per axis past the box's own symmetric ones. */
    CLIP_SHAPE_CODE_INSET,
    /* Centred on the box. */
    CLIP_SHAPE_CODE_ELLIPSE,
    CLIP_SHAPE_CODE_CIRCLE_AT,
    /* Convex, with vertices on a coarse grid over the box. */
    CLIP_SHAPE_CODE_TRIANGLE,
    CLIP_SHAPE_CODE_QUAD,
    /* More inset of both sides of each axis than a box's own can hold. */
    CLIP_SHAPE_CODE_INSET_BOTH,
    /* A row of the layout's outline table, and quarter turns. */
    CLIP_SHAPE_CODE_POLYGON,
    CLIP_SHAPE_CODE_COUNT
} ClipShapeCodeKind;

typedef enum {
    CLIP_SHAPE_INSET,
    CLIP_SHAPE_CIRCLE,
    CLIP_SHAPE_ELLIPSE,
    CLIP_SHAPE_POLYGON
} ClipShapeKind;

typedef enum {
    CLIP_SHAPE_RADIUS_LENGTH,
    CLIP_SHAPE_RADIUS_CLOSEST,
    CLIP_SHAPE_RADIUS_FARTHEST
} ClipShapeRadius;

#define CLIP_SHAPE_VERTEX_LIMIT 16u

typedef struct {
    float px, percent, em;
} ClipShapeLength;

typedef struct {
    ClipShapeKind kind;
    /* Circle and ellipse radii, horizontal then vertical. */
    ClipShapeRadius radius[2];
    /* Vertices read; only the first CLIP_SHAPE_VERTEX_LIMIT are kept. */
    unsigned count;
    /* Every vertex shares one x, or one y: the polygon has no area. */
    bool flat;
    /* polygon() named the evenodd fill rule. */
    bool evenodd;
    /* inset() named corner radii. */
    bool rounded;
    /* Inset: top, right, bottom, left. Circle and ellipse: the radii, then
       the centre's x and y. Polygon: x then y of each kept vertex. */
    ClipShapeLength value[2u * CLIP_SHAPE_VERTEX_LIMIT];
} ClipShape;

/* A polygon no code can hold: LayoutDocument.clip_polygons keeps it. */
typedef struct ClipShapePolygon {
    /* x then y, in units of 1/CLIP_SHAPE_POLYGON_UNIT of the box. */
    int16_t vertex[CLIP_SHAPE_VERTEX_LIMIT][2];
    uint8_t count;
    bool evenodd;
    /* The most stretches of a row, and of a column, it can cover. */
    uint8_t runs[2];
} ClipShapePolygon;

#define CLIP_SHAPE_POLYGON_UNIT 4096
#define CLIP_SHAPE_POLYGON_LIMIT 256u

typedef struct {
    /* No part of the box shows. */
    bool empty;
    /* The fields below describe the shape. When neither is set, the shape
       hides nothing of the box, or cannot be stored, and must not clip. */
    bool clips;
    int inset_x, inset_y;
    int code;
    /* With vertices (count != 0), stands in for the code. */
    ClipShapePolygon polygon;
} ClipShapeRegion;

/* Reads inset(), circle(), ellipse() or polygon() with px, em, rem and
   percentage lengths, or calc() sums of them. False for anything else,
   including invalid shapes. */
bool clip_shape_parse(const char *text, ClipShape *shape);
/* Whether the shape is empty whatever box it applies to. */
bool clip_shape_always_empty(const ClipShape *shape);
/* Whether it is inset() with four equal, whole, non-negative px or
   percentage values of at most `limit`; also gives that value. */
bool clip_shape_uniform_inset(const ClipShape *shape, unsigned limit,
                              unsigned *inset, bool *percent);
void clip_shape_resolve(const ClipShape *shape, int width, int height,
                        float font_px, ClipShapeRegion *region);

static inline ClipShapeCodeKind clip_shape_code_kind(int code)
{
    unsigned tag = (uint32_t) code >> 28;
    return tag < CLIP_SHAPE_CODE_COUNT ? (ClipShapeCodeKind) tag
                                       : CLIP_SHAPE_CODE_NONE;
}

/* Whether the pixel at (x, y) from the clip rectangle's corner is inside. */
bool clip_shape_contains(int code, int width, int height, int x, int y);
/* Narrows the half-open span [*x0, *x1) of row y, in the same coordinates,
   to the shape. Every shape a code holds covers one interval of a row. */
bool clip_shape_row_span(int code, int width, int height, int y,
                         int *x0, int *x1);
/* The same for CLIP_SHAPE_CODE_POLYGON and the outline it names, which can
   cover several stretches of a row: `run` picks one, counted from 1, or their
   hull when 0. */
static inline int clip_shape_polygon_code(size_t index)
{
    /* Counted from 1: zero below the kind reads as no clip at all. */
    return (int) (((uint32_t) CLIP_SHAPE_CODE_POLYGON << 28)
                  | (uint32_t) (index + 1u));
}
static inline size_t clip_shape_polygon_index(int code)
{
    return (size_t) ((uint32_t) code & 0xffffu) - 1u;
}
unsigned clip_shape_polygon_runs(const ClipShapePolygon *polygon, int code);
bool clip_shape_polygon_span(const ClipShapePolygon *polygon, int code,
                             int width, int height, int y, unsigned run,
                             int *x0, int *x1);
int clip_shape_scale_code(int code, int numerator, int denominator);
/* The code after `quadrants` clockwise quarter turns of its clip rectangle,
   which was width by height. CLIP_SHAPE_CODE_NONE when no code can say it:
   the box then clips to its rectangle alone. */
int clip_shape_rotate_code(int code, unsigned quadrants, int width,
                           int height);

#endif
