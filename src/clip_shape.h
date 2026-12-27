#ifndef TILEFINCH_CLIP_SHAPE_H
#define TILEFINCH_CLIP_SHAPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/style.h"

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
    /* A row of the layout's outline table, and quarter turns. */
    CLIP_SHAPE_CODE_POLYGON,
    CLIP_SHAPE_CODE_COUNT
} ClipShapeCodeKind;

typedef enum {
    CLIP_SHAPE_INSET,
    CLIP_SHAPE_CIRCLE,
    CLIP_SHAPE_ELLIPSE,
    CLIP_SHAPE_POLYGON,
    /* An SVG path, and a clipPath element of the same document. */
    CLIP_SHAPE_PATH,
    CLIP_SHAPE_REFERENCE
} ClipShapeKind;

typedef enum {
    CLIP_SHAPE_RADIUS_LENGTH,
    CLIP_SHAPE_RADIUS_CLOSEST,
    CLIP_SHAPE_RADIUS_FARTHEST
} ClipShapeRadius;

/* The box a shape is measured in. */
typedef enum {
    CLIP_SHAPE_BORDER_BOX,
    CLIP_SHAPE_PADDING_BOX,
    CLIP_SHAPE_CONTENT_BOX,
    CLIP_SHAPE_MARGIN_BOX
} ClipShapeBox;

typedef struct {
    float px, percent, em;
} ClipShapeLength;

typedef struct {
    ClipShapeKind kind;
    ClipShapeBox box;
    /* Circle and ellipse radii, horizontal then vertical. */
    ClipShapeRadius radius[2];
    /* Every vertex shares one x, or one y: the polygon has no area. */
    bool flat;
    /* polygon() or path() named the evenodd fill rule. */
    bool evenodd;
    /* inset() named corner radii. */
    bool rounded;
    /* Polygon: its vertices, up to the bracket. Path: the path data.
       Reference: the id. Points into the parsed text. */
    const char *text;
    size_t length;
    /* Inset: top, right, bottom, left, then the corners from the top left
       clockwise, horizontal radii first. Circle and ellipse: the radii,
       then the centre's x and y. */
    ClipShapeLength value[12];
} ClipShape;

/* An outline no code can hold, or a mask, or both:
   LayoutDocument.clip_polygons keeps it. */
typedef struct ClipShapePolygon {
    /* x then y, in units of 1/CLIP_SHAPE_POLYGON_UNIT of the box; the
       polygon owns them. Room for the crossings of a row follows. Without
       any it covers the box. */
    int32_t (*vertex)[2];
    uint32_t count;
    /* The bytes of `mask`, which the polygon owns too, or none. */
    uint32_t mask_size;
    struct LayoutMask *mask;
    /* The most stretches of a row, and of a column, it can cover. */
    uint16_t runs[2];
    bool evenodd;
} ClipShapePolygon;

#define CLIP_SHAPE_POLYGON_UNIT 4096
/* Stops for a runaway page; memory decides before. */
#define CLIP_SHAPE_POLYGON_LIMIT 4096u
#define CLIP_SHAPE_VERTEX_LIMIT 16384u

typedef struct {
    /* No part of the box shows. */
    bool empty;
    /* The fields below describe the shape. When neither is set, the shape
       hides nothing of the box, or cannot be stored, and must not clip. */
    bool clips;
    /* The shape reaches past the box on this axis: what overflows there
       shows. */
    bool open[2];
    int inset_x, inset_y;
    int code;
    /* With vertices (count != 0), stands in for the code. The caller frees
       them or passes them on. */
    ClipShapePolygon polygon;
} ClipShapeRegion;

/* Collects the contours of an outline. */
typedef struct {
    Budget *budget;
    ClipShapePolygon polygon;
    size_t capacity;
    uint32_t contour;
    /* Units per pixel, and pixels from the box's corner, of each axis, for
       a point that has gone through `turn` (StylePaintStack.turn). */
    float unit[2], origin[2], turn[4];
    bool failed;
} ClipShapeOutline;

void clip_shape_outline_begin(ClipShapeOutline *outline, Budget *budget,
                              int width, int height);
/* The next vertex, in pixels; `starts` a contour. */
void clip_shape_outline_point(void *outline, float x, float y, bool starts);
/* False without memory, or without vertices; nothing is then left. */
bool clip_shape_outline_end(ClipShapeOutline *outline,
                            ClipShapePolygon *polygon);
bool clip_shape_polygon_equal(const ClipShapePolygon *a,
                              const ClipShapePolygon *b);
void clip_shape_polygon_free(Budget *budget, ClipShapePolygon *polygon);
bool clip_shape_polygon_copy(Budget *budget, const ClipShapePolygon *from,
                             ClipShapePolygon *to);

/* Reads a clip-path value but `none`: a shape, a box or both, or a local
   reference. False for anything else, including invalid shapes. `sheet`
   gives the lengths other than px, em, rem and percentages. */
bool clip_shape_parse(const Stylesheet *sheet, const char *text,
                      ClipShape *shape);
/* The same for the rect() of the older `clip`, whose commas `text` loses. */
bool clip_shape_parse_rect(const Stylesheet *sheet, char *text,
                           ClipShape *shape);
/* Whether the shape is empty whatever box it applies to. */
bool clip_shape_always_empty(const ClipShape *shape);
/* Whether it is inset() with four equal, whole, non-negative px or
   percentage values of at most `limit` and four equal corners of a whole px
   radius of at most `radius_limit`; also gives those values. */
bool clip_shape_uniform_inset(const ClipShape *shape, unsigned limit,
                              unsigned radius_limit, unsigned *inset,
                              bool *percent, unsigned *radius);
/* The shape in a border box of width by height; `box` tells how far inside
   it each side (top, right, bottom, left) of the shape's box lies. Not for
   a path or a reference. */
void clip_shape_resolve(const Stylesheet *sheet, const ClipShape *shape,
                        int width, int height, const int box[4],
                        float font_px, Budget *budget,
                        ClipShapeRegion *region);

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
#define CLIP_SHAPE_TURN_SHIFT 16u
/* The clockwise quarter turns the outline has made. */
static inline unsigned clip_shape_turns(int code)
{
    return ((uint32_t) code >> CLIP_SHAPE_TURN_SHIFT) & 3u;
}
static inline size_t clip_shape_polygon_index(int code)
{
    return (size_t) ((uint32_t) code & 0xffffu) - 1u;
}
unsigned clip_shape_polygon_runs(const ClipShapePolygon *polygon, int code);
bool clip_shape_polygon_span(const ClipShapePolygon *polygon, int code,
                             int width, int height, int y, unsigned run,
                             int *x0, int *x1);
/* The outline of a clip of width by height with this code (or packed corner
   radii) and polygon, seen through turn and origin of `outline`; false for
   one it cannot follow. */
bool clip_shape_outline_code(ClipShapeOutline *outline, int code,
                             const ClipShapePolygon *polygon, int width,
                             int height);
int clip_shape_scale_code(int code, int numerator, int denominator);
/* The code after `quadrants` clockwise quarter turns of its clip rectangle,
   which was width by height. CLIP_SHAPE_CODE_NONE when no code can say it:
   the box then clips to its rectangle alone. */
int clip_shape_rotate_code(int code, unsigned quadrants, int width,
                           int height);

#endif
