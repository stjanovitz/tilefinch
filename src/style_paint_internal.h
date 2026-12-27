#ifndef TILEFINCH_STYLE_PAINT_INTERNAL_H
#define TILEFINCH_STYLE_PAINT_INTERNAL_H

#include "tilefinch/style.h"

/* Uncommon retained paint state shared by style resolution and layout. */
/* Ten bits of ComputedStyle name an entry. */
#define STYLE_PAINT_STACK_LIMIT 1023u
#define STYLE_PAINT_STACK_BLOCK_SIZE 4u
#define STYLE_PAINT_STACK_BLOCK_COUNT \
    ((STYLE_PAINT_STACK_LIMIT + STYLE_PAINT_STACK_BLOCK_SIZE - 1u) \
     / STYLE_PAINT_STACK_BLOCK_SIZE)
#define STYLE_PAINT_COMPONENT_BACKGROUND_IMAGE UINT8_C(1)
#define STYLE_PAINT_COMPONENT_BACKGROUND_BOX   UINT8_C(2)
#define STYLE_PAINT_COMPONENT_MASK_IMAGE       UINT8_C(4)
#define STYLE_PAINT_COMPONENT_TABLE_SPACING    UINT8_C(8)
#define STYLE_PAINT_COMPONENT_TRANSFORM_ORIGIN UINT8_C(16)
#define STYLE_PAINT_COMPONENT_TEXT_SHADOW      UINT8_C(32)
#define STYLE_PAINT_COMPONENT_BOX_SHADOW       UINT8_C(64)
#define STYLE_PAINT_COMPONENT_TURN             UINT8_C(128)
#define STYLE_PAINT_POSITION_FROM_RIGHT UINT8_C(1)
#define STYLE_PAINT_POSITION_FROM_BOTTOM UINT8_C(2)
#define STYLE_PAINT_POSITION_X_PIXELS UINT8_C(4)
#define STYLE_PAINT_POSITION_Y_PIXELS UINT8_C(8)

typedef struct StylePaintStack StylePaintStack;

typedef enum {
    STYLE_PAINT_IMAGE_NONE,
    STYLE_PAINT_IMAGE_URL,
    STYLE_PAINT_IMAGE_GRADIENT
} StylePaintImageKind;

typedef enum {
    STYLE_PAINT_BOX_BORDER,
    STYLE_PAINT_BOX_PADDING,
    STYLE_PAINT_BOX_CONTENT,
    STYLE_PAINT_BOX_TEXT
} StylePaintBox;

/* The list-valued properties of a background or mask. */
typedef enum {
    STYLE_LAYER_IMAGE,
    STYLE_LAYER_SIZE,
    STYLE_LAYER_POSITION_X,
    STYLE_LAYER_POSITION_Y,
    STYLE_LAYER_REPEAT,
    STYLE_LAYER_ORIGIN,
    STYLE_LAYER_CLIP,
    /* background-attachment, or mask-composite. */
    STYLE_LAYER_MODE,
    STYLE_LAYER_PROPERTY_COUNT
} StyleLayerProperty;

#define STYLE_LAYER_BIT(property) (1u << (property))
#define STYLE_LAYER_POSITION \
    (STYLE_LAYER_BIT(STYLE_LAYER_POSITION_X) \
     | STYLE_LAYER_BIT(STYLE_LAYER_POSITION_Y))
#define STYLE_LAYER_BOXES \
    (STYLE_LAYER_BIT(STYLE_LAYER_ORIGIN) | STYLE_LAYER_BIT(STYLE_LAYER_CLIP) \
     | STYLE_LAYER_BIT(STYLE_LAYER_MODE))

/* StylePaintLayer.tiling: how repeats fill each axis, then the mode. */
enum {
    STYLE_LAYER_SPACE_X = 1,
    STYLE_LAYER_ROUND_X = 2,
    STYLE_LAYER_SPACE_Y = 4,
    STYLE_LAYER_ROUND_Y = 8,
    STYLE_LAYER_TILING_MASK = 15,
    STYLE_LAYER_FIXED = 16,
    /* mask-composite, in place of the background's modes. */
    STYLE_LAYER_EXCLUDE = 16,
    STYLE_LAYER_INTERSECT = 32,
    STYLE_LAYER_SUBTRACT = 48,
    /* Set by layout on a layer of the canvas, which repeats past the root. */
    STYLE_LAYER_CANVAS = 32,
    STYLE_LAYER_MODE_MASK = 0xf0
};

typedef struct {
    const char *image;
    StyleGradient gradient;
    uint16_t width;
    uint16_t height;
    int16_t position_x;
    int16_t position_y;
    uint8_t kind;
    uint8_t fit;
    uint8_t flags;
    uint8_t origin;
    uint8_t clip;
    uint8_t position_edges;
    uint8_t tiling;
    uint8_t reserved;
} StylePaintLayer;

/* The layers of a background or mask, topmost first. `list` holds two or
   more and is shared by every equal list of the sheet; one layer is kept in
   place. `given` counts the values each property was declared with: a shorter
   list repeats. Zero is none, or one of a property that is not a box. */
typedef struct {
    const StylePaintLayer *list;
    StylePaintLayer one;
    uint8_t count;
    uint8_t given[STYLE_LAYER_PROPERTY_COUNT];
    uint8_t reserved[7];
} StylePaintLayers;

/* A border image that is a picture. The lengths run slice, width, outset,
   each clockwise from the top. */
typedef struct {
    const char *image;
    float length[12];
    uint8_t unit[12];
    /* STYLE_BORDER_PICTURE_* across, then down. */
    uint8_t fill[2];
    uint8_t center;
    uint8_t reserved;
} StyleBorderPicture;

enum {
    STYLE_BORDER_PICTURE_STRETCH,
    STYLE_BORDER_PICTURE_REPEAT,
    STYLE_BORDER_PICTURE_ROUND,
    STYLE_BORDER_PICTURE_SPACE
};
enum {
    STYLE_BORDER_PICTURE_NUMBER,
    STYLE_BORDER_PICTURE_PIXELS,
    STYLE_BORDER_PICTURE_PERCENT,
    STYLE_BORDER_PICTURE_AUTO
};

struct StylePaintStack {
    /* The alpha of the black that stands in for a `backdrop-filter` that
       darkens. */
    uint8_t backdrop_dim;
    uint8_t flags;
    uint8_t table_spacing_x;
    uint8_t table_spacing_y;
    uint8_t components;
    uint8_t text_shadow_count;
    uint8_t box_shadow_count;
    uint8_t reserved;
    uint16_t transform_origin_x;
    uint16_t transform_origin_y;
    StylePaintLayers backgrounds;
    StylePaintLayers masks;
    /* Shared by equal lists of the sheet, as the layers are. */
    const StyleBoxShadow *text_shadows;
    const StyleBoxShadow *box_shadows;
    /* The `border-image` gradient, or its picture. */
    StyleGradient border_image;
    const StyleBorderPicture *border_picture;
    /* -webkit-text-stroke: the color, and the width in 1/64 px plus one so
       that zero means undeclared. */
    uint32_t text_stroke_argb;
    uint16_t text_stroke_width;
    uint8_t text_stroke_color;
    /* -webkit-text-fill-color (STYLE_TEXT_FILL_*); a color it names is kept
       as the element's `color`. */
    uint8_t text_fill;
    /* How the element's own text lines look. Zero in a field is undeclared;
       a width is one past its pixels, and one is `auto`. `inherited` marks a
       line that an ancestor draws. */
    uint32_t text_decoration_argb;
    uint8_t text_decoration_color;
    uint8_t text_decoration_width;
    uint8_t text_decoration_style;
    uint8_t text_decoration_inherited;
    /* `filter`, in order (style_filter_op_kind). */
    uint16_t filter_ops[STYLE_FILTER_OP_LIMIT];
    /* The softest drop-shadow() of `filter`; no color for none. */
    StyleBoxShadow drop_shadow;
    /* STYLE_PAINT_COMPONENT_TURN: the part of a transform that the mirror,
       quarter turns and one scale of ComputedStyle leave, applied after
       them: x' = turn[0] x + turn[2] y, y' = turn[1] x + turn[3] y. */
    float turn[4];
    /* Percentages of the box's height that move it sideways, and of its
       width that move it down. */
    float turn_shift[2];
};

enum {
    STYLE_TEXT_FILL_UNSET,
    STYLE_TEXT_FILL_COLOR,
    STYLE_TEXT_FILL_CLEAR
};

/* The STYLE_TEXT_LINE_* in order. */
#define STYLE_TEXT_LINE_KEYWORDS "solid|double|dotted|dashed|wavy"

/* text_decoration_color shares these. */
enum {
    STYLE_TEXT_STROKE_COLOR_UNSET,
    STYLE_TEXT_STROKE_COLOR_CURRENT,
    STYLE_TEXT_STROKE_COLOR_ARGB
};

/* Rare compositing state shares the optional paint stack instead of growing
   every ComputedStyle.  The backdrop radius is deliberately capped at three
   pixels: it is a compatibility effect for small fixed/sticky chrome, not an
   unbounded full-page post-processing pass. */
#define STYLE_PAINT_MIX_BLEND_MASK UINT8_C(0x0f)
#define STYLE_PAINT_BACKDROP_BLUR_SHIFT 4
#define STYLE_PAINT_BACKDROP_BLUR_MASK UINT8_C(0x30)

/* A filter list as operations, or false for a value that is none. blur(),
   drop-shadow() and url() are accepted without one. */
bool style_parse_filter_ops(const char *text,
                            uint16_t ops[STYLE_FILTER_OP_LIMIT]);

/* The LayoutMixBlendMode a `mix-blend-mode` keyword names, or false. */
bool style_mix_blend_mode(const char *value, size_t length, unsigned *mode);

/* One list of layers, shadows or gradient stops, shared by all its users.
   Lists that point to others are equal exactly when their bytes are. */
typedef struct StylePaintRun {
    struct StylePaintRun *next;
    uint32_t size;
    uint32_t hash;
} StylePaintRun;

#define STYLE_PAINT_RUN_BUCKETS 32u

struct StylePaintStorage {
    StylePaintRun *runs[STYLE_PAINT_RUN_BUCKETS];
    size_t run_bytes;
    /* Layout can retain a resolved stack pointer while lazy pseudo-style
       resolution interns more paint. Small fixed blocks keep those addresses
       stable without eagerly charging the PSP for every entry. */
    StylePaintStack **blocks;
    /* One hash per entry of the blocks `capacity` covers, so that a lookup
       reads the entries themselves only where they can match. */
    uint16_t *hashes;
    size_t count;
    size_t capacity;
};

static inline StylePaintStack *style_paint_storage_slot(
    StylePaintStorage *storage, size_t index)
{
    if (storage == NULL || index >= STYLE_PAINT_STACK_LIMIT) return NULL;
    size_t block_index = index / STYLE_PAINT_STACK_BLOCK_SIZE;
    if (storage->blocks == NULL || block_index >= storage->capacity) {
        return NULL;
    }
    StylePaintStack *block = storage->blocks[block_index];
    return block == NULL
        ? NULL : &block[index % STYLE_PAINT_STACK_BLOCK_SIZE];
}

static inline const StylePaintStack *style_paint_storage_const_slot(
    const StylePaintStorage *storage, size_t index)
{
    return style_paint_storage_slot((StylePaintStorage *) storage, index);
}

/* The topmost background layer, with or without a paint entry. */
StylePaintLayer style_first_background_layer(const Stylesheet *sheet,
                                             const ComputedStyle *style);
/* 0xAARRGGBB of a stop, for an element whose color is `current`. */
static inline uint32_t style_gradient_stop_color(
    const StyleGradient *gradient, unsigned index, uint32_t current)
{
    uint32_t argb = gradient->stops[index].argb;
    return (gradient->flags & STYLE_GRADIENT_CURRENT_COLOR) != 0
        && argb == STYLE_GRADIENT_CURRENT_COLOR_ARGB ? current : argb;
}

/* The colors of the stops as one, weighed by their alpha. */
uint32_t style_gradient_average(const StyleGradient *gradient,
                                uint32_t current);

static inline const StylePaintLayer *style_paint_layer(
    const StylePaintLayers *layers, size_t index)
{
    return layers->list != NULL ? &layers->list[index] : &layers->one;
}

/* Whether `background-clip: text` paints the background as the text. */
static inline bool style_paint_fills_text(const StylePaintStack *paint)
{
    return paint != NULL && paint->backgrounds.count != 0
        && (paint->components & STYLE_PAINT_COMPONENT_BACKGROUND_BOX) != 0
        && style_paint_layer(&paint->backgrounds, 0)->clip
            == STYLE_PAINT_BOX_TEXT;
}

/* Whether text lines differ from solid, thin ones in the text's color. */
static inline bool style_paint_decorates_text(const StylePaintStack *paint)
{
    return paint != NULL
        && (paint->text_decoration_color == STYLE_TEXT_STROKE_COLOR_ARGB
            || paint->text_decoration_width > 1u
            || paint->text_decoration_style > STYLE_TEXT_LINE_SOLID);
}

static inline void style_paint_clear_text_decoration(StylePaintStack *paint)
{
    paint->text_decoration_argb = 0;
    paint->text_decoration_color = paint->text_decoration_width = 0;
    paint->text_decoration_style = paint->text_decoration_inherited = 0;
}

/* A table's border-spacing: its own, else the HTML default of a <table>. */
void style_table_spacing(const Stylesheet *sheet, lxb_dom_node_t *table,
                         const ComputedStyle *style, int *x, int *y);
const StylePaintStack *stylesheet_paint_stack(
    const Stylesheet *sheet, uint16_t one_based_id);

#endif
