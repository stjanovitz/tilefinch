#ifndef TILEFINCH_LAYOUT_H
#define TILEFINCH_LAYOUT_H

#include <stdbool.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/resources.h"
#include "tilefinch/style.h"
#include "tilefinch/viewport.h"

/* Elements whose hidden content still reaches the page outside the box
   tree: the head (viewport and other metadata), inline SVG (rasterized
   from its DOM), form option lists, media and picture sources, plugins,
   and image maps. */
static inline bool layout_hidden_content_escapes(const lxb_dom_node_t *element)
{
    switch (element->local_name) {
    case LXB_TAG_HEAD: case LXB_TAG_SVG: case LXB_TAG_SELECT:
    case LXB_TAG_DATALIST: case LXB_TAG_OPTION: case LXB_TAG_OPTGROUP:
    case LXB_TAG_VIDEO: case LXB_TAG_AUDIO: case LXB_TAG_PICTURE:
    case LXB_TAG_OBJECT: case LXB_TAG_EMBED: case LXB_TAG_MAP:
        return true;
    default:
        return false;
    }
}

#define LAYOUT_SPATIAL_BAND_HEIGHT 128
/* A stop against runaway pages; memory decides before it. */
#define LAYOUT_GRADIENT_LIMIT 4096
/* Distinct looks of underlines and strikes (LayoutDocument.text_lines), and
   the spare byte of a text command's color that names the first one. */
#define LAYOUT_TEXT_LINE_LIMIT 16
#define LAYOUT_TEXT_LINE_CODE 128u
#define LAYOUT_GRADIENT_CODE 127u
/* Distinct `filter` lists of a page (LayoutDocument.color_filters). */
#define LAYOUT_COLOR_FILTER_LIMIT 15
#define LAYOUT_VISUAL_PRIORITY_LIMIT 128
/* A stop against runaway pages; memory bounds the text before it. */
#define LAYOUT_GENERATED_TEXT_LIMIT (1024u * 1024u)
/* A stop against runaway pages; memory decides before it. */
#define LAYOUT_STICKY_RANGE_LIMIT 16384u
/* Table entries summarized by one LayoutRunBounds value. */
#define LAYOUT_BOUND_RUN 64u
#define LAYOUT_FIXED_RANGE_LIMIT 64u
#define LAYOUT_EMPTY_FIXED_LIMIT 16u
#define LAYOUT_COMMAND_FIXED UINT8_C(1)
#define LAYOUT_COMMAND_OVERFLOW UINT8_C(2)
#define LAYOUT_COMMAND_DYNAMIC_OVERFLOW UINT8_C(4)
#define LAYOUT_COMMAND_CLIPPED_X UINT8_C(8)
#define LAYOUT_COMMAND_CLIPPED_Y UINT8_C(64)
/* A positioned command whose authored paint order follows intersecting
   overflow content. It joins that bounded per-frame stream rather than being
   baked underneath it in a cached tile. */
#define LAYOUT_COMMAND_LATE_POSITIONED UINT8_C(16)
/* A command of a position:sticky range. It never enters a cached tile: the
   frame compositor paints it at its static position until the range sticks
   and offset after, so a stuck bar with a transparent background does not
   show its own tile copy (a ghost) scrolling beneath it. */
#define LAYOUT_COMMAND_STICKY UINT8_C(32)
/* Commands painted by the frame compositor rather than baked into tiles.
   The tile builder and the compositor must agree on this exactly: a
   command in both shows as a ghost. */
#define LAYOUT_COMMAND_UNTILED \
    (LAYOUT_COMMAND_FIXED | LAYOUT_COMMAND_STICKY)
/* A command painted over a fixed or sticky layer its stacking context
   follows: a header above its own drawer. The compositor paints it, and
   every layer command after it, last and in paint order. */
#define LAYOUT_COMMAND_RAISED UINT8_C(128)
/* What the tiles and the per-frame overflow stream leave out. */
#define LAYOUT_COMMAND_LAYERED \
    (LAYOUT_COMMAND_UNTILED | LAYOUT_COMMAND_RAISED)
#define LAYOUT_IMAGE_FIT_STRETCH UINT8_C(0)
#define LAYOUT_IMAGE_FIT_COVER UINT8_C(1)
#define LAYOUT_IMAGE_FIT_CONTAIN UINT8_C(2)
/* Natural-size background modes: the image paints 1:1 at a source
   offset and the command box clips it; the tiled variants repeat along
   the named axes (CSS background-repeat initial is repeat). */
#define LAYOUT_IMAGE_FIT_SPRITE UINT8_C(3)
#define LAYOUT_IMAGE_FIT_SPRITE_TILE_X UINT8_C(4)
#define LAYOUT_IMAGE_FIT_SPRITE_TILE_Y UINT8_C(5)
#define LAYOUT_IMAGE_FIT_SPRITE_TILE_XY UINT8_C(6)
#define LAYOUT_IMAGE_FIT_NONE UINT8_C(7)
#define LAYOUT_IMAGE_FIT_SCALE_DOWN UINT8_C(8)
/* Internal paint encoding: a stretch canvas with the rotated-fill payload. */
#define LAYOUT_IMAGE_FIT_ROTATED UINT8_C(9)
/* As DRAW_TURNED. */
#define LAYOUT_IMAGE_FIT_TURNED UINT8_C(10)
/* Alpha-only copy of a replaced image; low bits retain object-fit,
   font_weight stores the blur extent. Shares the original image slot. */
#define LAYOUT_IMAGE_DROP_SHADOW UINT8_C(0x80)
/* Image commands do not use the text-family bits. One bit identifies an
   empty, fixed-size inline mask's native paint-only publication slot. */
#define LAYOUT_IMAGE_SLOT_MASK UINT8_C(1)
/* Another marks an unloaded <img> boxed by the ratio of its width and
   height attributes (layout_ratio_image_slot), which paints in place only
   at exactly that natural size (layout_ratio_image_matches). */
#define LAYOUT_IMAGE_SLOT_RATIO UINT8_C(2)
/* A pending single inline background. text borrows the node, while the
   sprite fields already hold the geometry for a square image. */
#define LAYOUT_IMAGE_SLOT_BACKGROUND UINT8_C(4)
#define LAYOUT_STROKE_SOLID UINT8_C(0)
#define LAYOUT_STROKE_DASHED UINT8_C(1)
#define LAYOUT_STROKE_DOTTED UINT8_C(2)
/* Solid stroke with stable identity for one retained, simple inset shadow. */
#define LAYOUT_STROKE_FOCUS_INSET UINT8_C(3)
/* Solid unequal sides: top/right in text_length, bottom/left in font_size,
   two bounded unsigned 16-bit widths per word. letter_spacing is 0 when one
   command paints them all, else one more than the only side it paints, out
   to where that side meets its neighbors in the corners. */
#define LAYOUT_STROKE_SIDES UINT8_C(4)
/* A DRAW_SHADOW_RECT that paints only outside its element's border box.
   text_length packs its signed 16-bit x/y offsets, font_size its spread. */
#define LAYOUT_SHADOW_OUTSIDE_BOX UINT8_C(1)
/* Layout-internal: a hard single-axis offset shadow that the decoration
   patch converts to the visible fill strip; never reaches the painter. */
#define LAYOUT_SHADOW_OFFSET_STRIP UINT8_C(2)
/* A DRAW_SHADOW_RECT for a soft `inset` layer. Its bounds are the padding
   box, not a shadow rect; offsets, spread and blur are kept as above. */
#define LAYOUT_SHADOW_INSIDE_BOX UINT8_C(3)
/* image_fit is otherwise unused by text commands, so the retained underline
   bit costs no display-list bytes on the PSP. */
#define LAYOUT_TEXT_DECORATION_UNDERLINE UINT8_C(4)
/* Text-only low bits identify a retained focus decoration's before/after
   pseudo; image borrows its owner, never an ImageResource. */
#define LAYOUT_TEXT_FOCUS_PSEUDO_MASK UINT8_C(3)
/* The remaining text-only bits encode auto (zero) or an integer offset from
   -15px through +14px. The last code marks struck text, with or without an
   automatic underline. Image fit values never use these bits. */
#define LAYOUT_TEXT_UNDERLINE_OFFSET_SHIFT 3
#define LAYOUT_TEXT_UNDERLINE_OFFSET_MASK UINT8_C(0xf8)
#define LAYOUT_TEXT_DECORATION_STRUCK UINT8_C(0xf8)
#define LAYOUT_TEXT_X_FRACTION_MASK 63
#define LAYOUT_TEXT_FONT_SIZE_FRACTION_SHIFT 6
#define LAYOUT_TEXT_FONT_SIZE_FRACTION_MASK (63 << 6)
#define LAYOUT_TEXT_TRANSFORM_SHIFT 12
#define LAYOUT_TEXT_TRANSFORM_MASK (3 << LAYOUT_TEXT_TRANSFORM_SHIFT)
/* Nested atomic inline boxes flush their own line before the containing line.
   Mark those text commands so the outer baseline pass remains linear and
   does not translate child-box contents a second time. */
#define LAYOUT_TEXT_BASELINE_ALIGNED (1 << 14)
/* A bounded bidi run is rasterized in visual RTL order. The bit occupies the
   last text-only radius bit and does not grow the display list. */
#define LAYOUT_TEXT_RTL (1 << 15)
/* Text-shadow commands reuse the otherwise vacant high radius bits. They
   remain ordinary DRAW_TEXT entries so glyph caching, transforms, clipping,
   bidi and fallback fonts stay on one path without growing DrawCommand. */
#define LAYOUT_TEXT_SHADOW (1 << 16)
#define LAYOUT_TEXT_SHADOW_BLUR_SHIFT 17
#define LAYOUT_TEXT_SHADOW_BLUR_MASK (63 << LAYOUT_TEXT_SHADOW_BLUR_SHIFT)
/* Find-in-page reconstructs collapsed whitespace from retained text runs.
   These text-only bits preserve the two boundaries that geometry cannot:
   authored whitespace before a run and the start of a block flow. */
#define LAYOUT_TEXT_FIND_SPACE_BEFORE (1 << 23)
#define LAYOUT_TEXT_FIND_BLOCK_START (1 << 24)
/* font-kerning:none is a text-only paint/measurement flag in the remaining
   radius bits; it does not consume the compositing bits in font_italic. */
#define LAYOUT_TEXT_KERNING_NONE (1 << 25)
/* Engine-owned presentation labels remain paintable but are not page text.
   In particular, Find-in-page must not expose a declared-media recovery
   card that Reader/Basic extraction and history serialization omit. */
#define LAYOUT_TEXT_FIND_EXCLUDED (1 << 26)
/* Glyph ink may overflow a zero-height CSS line box without advancing flow. */
#define LAYOUT_TEXT_ZERO_LINE_HEIGHT (1 << 27)
/* Retain the sixth family bit separately from the three compositing filter
   bits. This is text-only metadata, not another display-list word. */
#define LAYOUT_TEXT_FONT_FAMILY_HIGH (1 << 28)
/* A replaced image's fallback text borrows its node identity in image.
   Fixed-box image arrival can retire this ink without rebuilding flow. */
#define LAYOUT_TEXT_IMAGE_ALT (1 << 29)
/* Text of an absolutely positioned or fixed ::before/::after. A generated
   box has no node box to mark it out of flow, so the first-baseline scan
   reads this bit instead (CSS Flexbox 8.5). */
#define LAYOUT_TEXT_OUT_OF_FLOW (1 << 30)
/* Editable values and placeholders are not ordinary article text. */
#define LAYOUT_TEXT_CONTROL UINT32_C(0x80000000)
/* Authored font-weight is retained divided by ten and is bounded at 100.
   Its spare high bit carries the positioned paint phase without growing the
   PSP display list. */
#define LAYOUT_COMMAND_FONT_WEIGHT_MASK UINT8_C(0x7f)
#define LAYOUT_COMMAND_POSITIONED_PHASE UINT8_C(0x80)
#define LAYOUT_COMMAND_FONT_FAMILY_MASK UINT8_C(0x1f)
#define LAYOUT_COMMAND_FILTER_SHIFT 5
#define LAYOUT_COMMAND_FILTER_MASK UINT8_C(0xe0)
#define LAYOUT_FILL_GRADIENT_AS_MASK UINT8_C(1)

typedef enum {
    DRAW_FILL_RECT,
    DRAW_TEXT,
    DRAW_IMAGE,
    DRAW_STROKE_RECT,
    /* One `box-shadow` layer.  x/y/width/height are the OUTER bounds -- the
       spread-adjusted shadow rect already inflated by the blur radius -- so
       the existing intersects()/tile cull sees the full painted extent
       without a shadow special case.  scale carries the blur radius, and
       radius is the shadow rect's corner radius; the rasteriser recovers the
       shadow rect by deflating the command box by scale on every side. */
    DRAW_SHADOW_RECT,
    /* Another command seen through a matrix: text_length is its entry in
       LayoutDocument.turned, the box is what it covers. A picture stays a
       DRAW_IMAGE, with LAYOUT_IMAGE_FIT_TURNED. */
    DRAW_TURNED,
    /* Rotated solid: text_length packs local uint16 width/height;
       font_size packs signed Q14 cosine/sine; radius/scale locate its
       original top-left in Q10 relative to the retained bounding box. */
    DRAW_ROTATED_FILL,
    /* A zero-content CSS border side. The full border box is retained;
       text_length/font_size locate the inner join, image_fit selects side. */
    DRAW_BORDER_TRIANGLE
} DrawCommandType;

typedef struct {
    /* DRAW_TEXT borrows UTF-8; fixed raster DRAW_IMAGE slots may instead
       borrow native node identity here, with text_length zero (document
       image); an unloaded ratio-boxed <img> does too, marked by
       LAYOUT_IMAGE_SLOT_RATIO. Fixed empty inline masks also borrow their
       node here, marked by LAYOUT_IMAGE_SLOT_MASK in the otherwise unused
       font-family bits.
       While its image is NULL, text_length keeps the stable paint-stack ID;
       after binding it contains the usual sprite geometry. A solid
       generated-pseudo fill borrows its owner here, with text_length equal
       to PSEUDO_BEFORE/AFTER, for exact paint-only focus translation.
       Its otherwise unused font_weight records the painted focus state.
       An unblurred DRAW_SHADOW_RECT also borrows its owner identity
       and retains its spread in font_size for paint-only focus changes.
       A reserved focus layer records its one-based shadow index in the low
       font_weight bits (the positioned-phase bit remains independent).
       Rounded borders and reserved inset DRAW_STROKE_RECT slots borrow
       their owner too; their formatter geometry can precede flex stretching. */
    const char *text;
    /* DRAW_TEXT + LAYOUT_TEXT_IMAGE_ALT or FOCUS_PSEUDO_MASK borrows a DOM
       node here, never an ImageResource. Image consumers must check
       DRAW_IMAGE before reading. Detached previews clear these identities. */
    const ImageResource *image;
    uint32_t text_length;
    uint32_t color;
    int x;
    int y;
    int width;
    int height;
    int radius;
    int z_index;
    /* Text uses the low 24 bits for the bitmap fallback scale, and six
       high bits for fractional letter spacing. Other commands keep the
       complete word for their own geometry. Use the text accessors. */
    int scale;
    int font_size;
    uint16_t opacity_scale;
    uint8_t type;
    uint8_t font_family;
    uint8_t font_weight;
    /* Bit 0 is authored italic. Bits 1..2 carry an optional quarter-turn
       paint transform, reusing padding in the PSP display command. */
    uint8_t font_italic;
    int8_t letter_spacing;
    uint8_t image_fit;
} DrawCommand;

_Static_assert(sizeof(DrawCommand) == 2 * sizeof(void *) + 48,
               "text tracking must not grow the retained command");

/* What a turned command draws. The point (u, v) of `drawn`, whose box starts
   at the origin, lands at (x + a u + c v, y + b u + d v) from the command's
   corner, with `matrix` a, b, c, d. */
typedef struct {
    DrawCommand drawn;
    float matrix[4];
    float x;
    float y;
} LayoutTurned;

/* The gradients of a box's mask, from back to front, placed from the corner
   of a clip region of width by height. */
typedef struct {
    DrawCommand fill;
    /* A STYLE_LAYER_ mode: what it does with the layers below it. */
    unsigned mode;
} LayoutMaskLayer;

typedef struct LayoutMask {
    int width, height;
    unsigned count;
    LayoutMaskLayer layer[];
} LayoutMask;

static inline void draw_command_set_shadow_offset(DrawCommand *command,
                                                  int x, int y)
{
    if (x < INT16_MIN) x = INT16_MIN;
    if (x > INT16_MAX) x = INT16_MAX;
    if (y < INT16_MIN) y = INT16_MIN;
    if (y > INT16_MAX) y = INT16_MAX;
    command->text_length = (uint16_t) (int16_t) x
        | ((uint32_t) (uint16_t) (int16_t) y << 16);
}

#define LAYOUT_TEXT_TABULAR (1 << 30)

static inline int draw_command_text_scale(const DrawCommand *command)
{
    return command->scale & 0x00ffffff;
}

static inline int draw_command_text_letter_spacing_fixed(
    const DrawCommand *command)
{
    return (int) command->letter_spacing * 64
        + (int) (((uint32_t) command->scale >> 24) & 63u);
}

static inline void draw_command_set_text_letter_spacing_fixed(
    DrawCommand *command, int fixed)
{
    if (fixed < -128 * 64) fixed = -128 * 64;
    if (fixed > 127 * 64 + 63) fixed = 127 * 64 + 63;
    int whole = fixed / 64;
    if (fixed < 0 && fixed % 64 != 0) whole--;
    command->letter_spacing = (int8_t) whole;
    command->scale = draw_command_text_scale(command)
        | (command->scale & LAYOUT_TEXT_TABULAR)
        | ((fixed - whole * 64) << 24);
}

static inline void draw_command_set_text_scale(DrawCommand *command, int scale)
{
    command->scale = (command->scale & 0x7f000000) | (scale & 0x00ffffff);
}

/* Sparse visual-order data exists only for commands in paragraphs that need
   bidi analysis. DrawCommand keeps logical UTF-8 and its stable PSP size;
   these glyphs supply shaped codepoints and exact visual positions to paint,
   hit testing, and find geometry without duplicating ordinary LTR text.
   They grow under the Budget as right-to-left text is laid out; these
   document totals only stop runaway input. */
#define LAYOUT_BIDI_GLYPH_LIMIT 1048576u
#define LAYOUT_BIDI_COMMAND_LIMIT 262144u
typedef struct {
    uint32_t codepoint;
    int32_t x_fixed;
    uint16_t logical_byte_offset;
    uint16_t advance_fixed;
    uint8_t logical_byte_length;
    uint8_t level;
} LayoutBidiGlyph;

_Static_assert(sizeof(LayoutBidiGlyph) == 16,
               "bidi glyph sidecar must remain compact");

typedef struct {
    uint32_t command_index;
    uint32_t glyph_start;
    uint16_t glyph_count;
    uint8_t level;
    uint8_t reserved;
} LayoutBidiCommand;

struct LayoutDocument;
struct ClipShapePolygon;
const LayoutBidiCommand *layout_bidi_command_for_index(
    const struct LayoutDocument *layout, size_t command_index);
/* Map a visual x position to the nearest logical UTF-8 caret boundary. The
   returned x is an exact retained glyph edge. These allocation-free helpers
   are the shared seam for page-text selection, caret movement, and hit
   testing; ordinary LTR commands stay on their existing direct path. */
bool layout_bidi_visual_hit_test(
    const struct LayoutDocument *layout, size_t command_index, int x_fixed,
    size_t *logical_byte_offset, int *caret_x_fixed);
bool layout_bidi_visual_step(
    const struct LayoutDocument *layout, size_t command_index,
    int current_x_fixed, int visual_direction,
    size_t *logical_byte_offset, int *caret_x_fixed);

#define LAYOUT_COMMAND_FONT_ITALIC UINT8_C(1)
#define LAYOUT_COMMAND_ROTATION_SHIFT 1
#define LAYOUT_COMMAND_ROTATION_MASK UINT8_C(6)
/* Bits 3..7 are paint metadata for all commands.  Text italic/rotation stay
   in bits 0..2, so these additions do not grow the display list. */
#define LAYOUT_COMMAND_BLEND_SHIFT 3
#define LAYOUT_COMMAND_BLEND_MASK UINT8_C(0x18)
/* The high bit of the filter code (draw_command_filter_code). */
#define LAYOUT_COMMAND_FILTER_HIGH UINT8_C(0x20)
#define LAYOUT_COMMAND_BACKDROP_BLUR_SHIFT 6
#define LAYOUT_COMMAND_BACKDROP_BLUR_MASK UINT8_C(0xc0)

/* In the order of the keywords in style_mix_blend_mode. */
typedef enum {
    LAYOUT_MIX_BLEND_NORMAL,
    LAYOUT_MIX_BLEND_MULTIPLY,
    LAYOUT_MIX_BLEND_SCREEN,
    LAYOUT_MIX_BLEND_DARKEN,
    LAYOUT_MIX_BLEND_LIGHTEN,
    LAYOUT_MIX_BLEND_OVERLAY,
    LAYOUT_MIX_BLEND_HARD_LIGHT,
    LAYOUT_MIX_BLEND_SOFT_LIGHT,
    LAYOUT_MIX_BLEND_COLOR_DODGE,
    LAYOUT_MIX_BLEND_COLOR_BURN,
    LAYOUT_MIX_BLEND_DIFFERENCE,
    LAYOUT_MIX_BLEND_EXCLUSION
} LayoutMixBlendMode;
/* One channel of a mode other than normal, `over` on an opaque `under`. */
unsigned layout_mix_blend_channel(unsigned under, unsigned over, unsigned mode);
/* Distinct blend modes of a page (LayoutDocument.mix_blend_modes); a further
   one takes the nearest of them. */
#define LAYOUT_MIX_BLEND_LIMIT 3u

static inline bool draw_command_font_italic(const DrawCommand *command)
{
    return command != NULL && command->type != DRAW_IMAGE
        && (command->font_italic & LAYOUT_COMMAND_FONT_ITALIC) != 0;
}

static inline unsigned draw_command_rotation_quadrants(
    const DrawCommand *command)
{
    return command == NULL ? 0u
        : (command->font_italic & LAYOUT_COMMAND_ROTATION_MASK)
          >> LAYOUT_COMMAND_ROTATION_SHIFT;
}

static inline void draw_command_set_rotation_quadrants(
    DrawCommand *command, unsigned quadrants)
{
    if (command == NULL) return;
    command->font_italic = (uint8_t) (
        (command->font_italic & ~LAYOUT_COMMAND_ROTATION_MASK)
        | ((quadrants << LAYOUT_COMMAND_ROTATION_SHIFT)
           & LAYOUT_COMMAND_ROTATION_MASK));
}

/* A picture has no slant: its italic bit mirrors it left to right before
   its quarter turns. */
static inline bool draw_command_image_mirrored(const DrawCommand *command)
{
    return command->type == DRAW_IMAGE
        && (command->font_italic & LAYOUT_COMMAND_FONT_ITALIC) != 0;
}

static inline bool draw_command_image_turned(const DrawCommand *command)
{
    return draw_command_image_mirrored(command)
        || draw_command_rotation_quadrants(command) != 0u;
}

static inline unsigned draw_command_stroke_side(const DrawCommand *command,
                                                unsigned side)
{
    uint32_t widths = side < 2 ? command->text_length
                              : (uint32_t) command->font_size;
    return (widths >> ((side & 1u) * 16u)) & 65535u;
}

static inline void draw_command_set_stroke_sides(DrawCommand *command,
                                                const unsigned sides[4])
{
    command->text_length = sides[0] | (sides[1] << 16);
    command->font_size = (int) (sides[2] | (sides[3] << 16));
}

/* The side a LAYOUT_STROKE_SIDES command alone paints becomes `side`. */
static inline void draw_command_set_only_stroke_side(DrawCommand *command,
                                                     unsigned side)
{
    if (command->letter_spacing != 0)
        command->letter_spacing = (int8_t) ((side & 3u) + 1u);
}

/* DRAW_ROTATED_FILL: the unrotated local width/height (uint16 each, packed
   in text_length) and the Q14 cosine/sine basis (int16 each, packed in
   font_size). */
static inline bool draw_command_has_rotated_basis(const DrawCommand *command)
{
    return command->type == DRAW_ROTATED_FILL
        || (command->type == DRAW_IMAGE && command->image_fit == LAYOUT_IMAGE_FIT_ROTATED);
}

static inline bool draw_command_turned(const DrawCommand *command)
{
    return command->type == DRAW_TURNED
        || (command->type == DRAW_IMAGE
            && command->image_fit == LAYOUT_IMAGE_FIT_TURNED);
}

static inline unsigned draw_command_rotated_width(const DrawCommand *command)
{
    return command->text_length & 65535u;
}

static inline unsigned draw_command_rotated_height(const DrawCommand *command)
{
    return command->text_length >> 16;
}

static inline void draw_command_set_rotated_extent(DrawCommand *command,
                                                   unsigned width,
                                                   unsigned height)
{
    command->text_length = (uint32_t) (width & 65535u)
        | ((uint32_t) (height & 65535u) << 16);
}

static inline int draw_command_rotated_cosine(const DrawCommand *command)
{
    return (int16_t) ((uint32_t) command->font_size & 65535u);
}

static inline int draw_command_rotated_sine(const DrawCommand *command)
{
    return (int16_t) ((uint32_t) command->font_size >> 16);
}

static inline void draw_command_set_rotated_basis(DrawCommand *command,
                                                  int cosine, int sine)
{
    command->font_size = (int32_t) ((uint32_t) (uint16_t) cosine
        | ((uint32_t) (uint16_t) sine << 16));
}

/* One-based index into LayoutDocument.mix_blend_modes; 0 for normal. */
static inline unsigned draw_command_blend_code(const DrawCommand *command)
{
    return command == NULL ? 0u
        : (command->font_italic & LAYOUT_COMMAND_BLEND_MASK)
          >> LAYOUT_COMMAND_BLEND_SHIFT;
}

static inline void draw_command_set_blend_code(
    DrawCommand *command, unsigned code)
{
    if (command == NULL) return;
    command->font_italic = (uint8_t) (
        (command->font_italic & ~LAYOUT_COMMAND_BLEND_MASK)
        | ((code << LAYOUT_COMMAND_BLEND_SHIFT)
           & LAYOUT_COMMAND_BLEND_MASK));
}

static inline unsigned draw_command_backdrop_blur(
    const DrawCommand *command)
{
    return command == NULL || command->type != DRAW_FILL_RECT ? 0u
        : (command->font_italic & LAYOUT_COMMAND_BACKDROP_BLUR_MASK)
          >> LAYOUT_COMMAND_BACKDROP_BLUR_SHIFT;
}

static inline void draw_command_set_backdrop_blur(
    DrawCommand *command, unsigned radius)
{
    if (command == NULL || command->type != DRAW_FILL_RECT) return;
    command->font_italic = (uint8_t) (
        (command->font_italic & ~LAYOUT_COMMAND_BACKDROP_BLUR_MASK)
        | ((radius << LAYOUT_COMMAND_BACKDROP_BLUR_SHIFT)
           & LAYOUT_COMMAND_BACKDROP_BLUR_MASK));
}

static inline FontFamily draw_command_font_family(
    const DrawCommand *command)
{
    return command == NULL ? FONT_SANS
        : (FontFamily) ((command->font_family
                         & LAYOUT_COMMAND_FONT_FAMILY_MASK)
                        | (command->type == DRAW_TEXT
                           ? ((unsigned) command->radius >> 23) & 32u
                           : 0u));
}

_Static_assert(TILEFINCH_WEB_FONT_BASE
                   + TILEFINCH_WEB_FONT_FAMILY_LIMIT
                     * TILEFINCH_WEB_FONT_FAMILY_STRIDE <= 64,
               "web-font families must fit the retained text encoding");

/* Like the other text-payload setters, this requires a DRAW_TEXT command. */
static inline void draw_command_set_text_font_family(
    DrawCommand *command, FontFamily family)
{
    if (command == NULL) return;
    command->font_family = (uint8_t) (
        (command->font_family & LAYOUT_COMMAND_FILTER_MASK)
        | (family & LAYOUT_COMMAND_FONT_FAMILY_MASK));
    command->radius = (command->radius & ~LAYOUT_TEXT_FONT_FAMILY_HIGH)
        | ((family & 32u) != 0 ? LAYOUT_TEXT_FONT_FAMILY_HIGH : 0);
}

/* One-based index into LayoutDocument.color_filters; 0 for none. */
static inline unsigned draw_command_filter_code(
    const DrawCommand *command)
{
    return command == NULL ? 0u
        : (unsigned) ((command->font_family & LAYOUT_COMMAND_FILTER_MASK)
                      >> LAYOUT_COMMAND_FILTER_SHIFT)
          | ((command->font_italic & LAYOUT_COMMAND_FILTER_HIGH) != 0
             ? 8u : 0u);
}

static inline void draw_command_set_filter_code(
    DrawCommand *command, unsigned code)
{
    if (command == NULL) return;
    command->font_family = (uint8_t) (
        (command->font_family & LAYOUT_COMMAND_FONT_FAMILY_MASK)
        | ((code << LAYOUT_COMMAND_FILTER_SHIFT)
           & LAYOUT_COMMAND_FILTER_MASK));
    command->font_italic = (uint8_t) (
        (command->font_italic & ~LAYOUT_COMMAND_FILTER_HIGH)
        | ((code & 8u) != 0 ? LAYOUT_COMMAND_FILTER_HIGH : 0));
}

static inline uint8_t draw_command_font_weight_code(
    const DrawCommand *command)
{
    return command == NULL ? 0
           : command->font_weight & LAYOUT_COMMAND_FONT_WEIGHT_MASK;
}

static inline unsigned draw_command_font_weight(const DrawCommand *command)
{
    unsigned code = draw_command_font_weight_code(command);
    return code == 0 ? 400u : code * 10u;
}

/* A command whose weight reaches the bold boundary selects the bold face. */
static inline bool draw_uses_bold_face(const DrawCommand *command)
{
    return draw_command_font_weight(command) >= TILEFINCH_FONT_BOLD_FACE_WEIGHT;
}

/* A retained focus decoration's generated pseudo (PSEUDO_BEFORE or
   PSEUDO_AFTER) when the command is one owned by node. Two command kinds
   carry that identity in different borrowed fields, because a text command's
   text pointer holds its UTF-8: a solid pseudo fill (paint-only focus
   translation) keeps the owner in text and the pseudo in text_length, and
   generated pseudo text (paint-only focus visibility) keeps the owner in
   image and the pseudo in the LAYOUT_TEXT_FOCUS_PSEUDO_MASK bits. */
static inline unsigned draw_command_focus_pseudo(const DrawCommand *command,
                                                 const lxb_dom_node_t *node)
{
    unsigned pseudo;
    if (command->type == DRAW_FILL_RECT
        && command->text == (const char *) node) {
        pseudo = command->text_length;
    } else if (command->type == DRAW_TEXT
               && command->image == (const ImageResource *) node) {
        pseudo = command->image_fit & LAYOUT_TEXT_FOCUS_PSEUDO_MASK;
    } else {
        return PSEUDO_NONE;
    }
    return pseudo == PSEUDO_BEFORE || pseudo == PSEUDO_AFTER
        ? pseudo : PSEUDO_NONE;
}

static inline bool draw_command_has_positioned_phase(
    const DrawCommand *command)
{
    return command != NULL
           && (command->font_weight & LAYOUT_COMMAND_POSITIONED_PHASE) != 0;
}

/* font_size is unused by DRAW_FILL_RECT (only DRAW_TEXT ever writes it), so
   a fill rect retains its axial-gradient slot there rather than growing the
   PSP display list.  Zero means a plain solid fill; otherwise the value is
   one past the index into LayoutDocument.gradients. */
static inline bool draw_command_fill_gradient(const DrawCommand *command,
                                              size_t *slot)
{
    if (command == NULL || command->type != DRAW_FILL_RECT
        || command->font_size <= 0) return false;
    if (slot != NULL) *slot = (size_t) command->font_size - 1u;
    return true;
}

static inline void draw_command_set_fill_gradient(DrawCommand *command,
                                                  size_t slot)
{
    if (command == NULL) return;
    command->font_size = (int) slot + 1;
}

/* How an underline or strike looks when it is not a thin solid line in the
   color of its text: `width` 0 is the usual one, `style` a STYLE_TEXT_LINE_*,
   and without `colored` the color is the text's. */
typedef struct {
    uint32_t argb;
    uint8_t width;
    uint8_t style;
    uint8_t colored;
    uint8_t reserved;
} LayoutTextLine;

/* Colors take 24 bits. With LAYOUT_GRADIENT_CODE in the spare byte the rest
   is a slot of LayoutDocument.gradients: what the glyphs of a text or the
   ink of a mask shows, or how the tiles of any other picture are spaced.
   From LAYOUT_TEXT_LINE_CODE it is the look of a text's lines. */
static inline unsigned draw_command_text_paint_code(
    const DrawCommand *command)
{
    return command->type == DRAW_TEXT ? command->color >> 24 : 0u;
}

static inline bool draw_command_color_gradient(const DrawCommand *command,
                                               size_t *slot)
{
    if ((command->type != DRAW_TEXT && command->type != DRAW_IMAGE)
        || command->color >> 24 != LAYOUT_GRADIENT_CODE) return false;
    if (slot != NULL) *slot = command->color & UINT32_C(0x00ffffff);
    return true;
}

static inline void draw_command_set_color_gradient(DrawCommand *command,
                                                   size_t slot)
{
    command->color = (uint32_t) slot | LAYOUT_GRADIENT_CODE << 24;
}

static inline bool draw_command_mask_gradient(const DrawCommand *command,
                                              size_t *slot)
{
    return command->type == DRAW_IMAGE && command->image != NULL
        && command->image->is_mask
        && draw_command_color_gradient(command, slot);
}

/* radius and font_size are unused by DRAW_IMAGE; sprite commands retain
   the source-pixel offset in them.  text_length is likewise unused by image
   commands, so scaled sprite sheets pack their authored CSS width/height in
   its two 16-bit halves.  Zero keeps the image's natural CSS size. */
static inline int draw_command_image_offset_x(const DrawCommand *command)
{
    return command == NULL ? 0 : command->radius;
}

static inline int draw_command_image_offset_y(const DrawCommand *command)
{
    return command == NULL ? 0 : command->font_size;
}

static inline void draw_command_set_image_offset(DrawCommand *command,
                                                 int offset_x, int offset_y)
{
    if (command == NULL) return;
    command->radius = offset_x;
    command->font_size = offset_y;
}

static inline int draw_command_image_sprite_width(
    const DrawCommand *command)
{
    return command == NULL ? 0
        : (int) (command->text_length & UINT32_C(0xffff));
}

static inline int draw_command_image_sprite_height(
    const DrawCommand *command)
{
    return command == NULL ? 0 : (int) (command->text_length >> 16);
}

static inline void draw_command_set_image_sprite_size(
    DrawCommand *command, int width, int height)
{
    if (command == NULL) return;
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    if (width > UINT16_MAX) width = UINT16_MAX;
    if (height > UINT16_MAX) height = UINT16_MAX;
    command->text_length = (uint32_t) (uint16_t) width
                           | ((uint32_t) (uint16_t) height << 16);
}

/* scale is otherwise unused by DRAW_IMAGE. Background and mask commands
   retain their paint-box corner radius there because sprite positioning
   already occupies radius/font_size. */
static inline int draw_command_image_clip_radius(const DrawCommand *command)
{
    return command == NULL || command->type != DRAW_IMAGE ? 0
        : command->scale;
}

/* radius/font_size are also free on ordinary replaced-image commands.
   Percent object positions use them only for fit modes below the sprite
   range or the explicit none/scale-down modes. */
static inline void draw_command_set_object_position(
    DrawCommand *command, uint16_t x_position, uint16_t y_position)
{
    if (command == NULL) return;
    command->radius = x_position;
    command->font_size = y_position;
}

/* image_fit doubles as the DRAW_TEXT decoration bit set (see
   LAYOUT_TEXT_DECORATION_* above); use these accessors rather than testing
   the overloaded field directly. */
static inline bool draw_command_text_has_underline(const DrawCommand *command)
{
    return command != NULL
           && (command->image_fit & LAYOUT_TEXT_DECORATION_UNDERLINE) != 0;
}

static inline bool draw_command_text_is_struck(const DrawCommand *command)
{
    return command != NULL
           && (command->image_fit & LAYOUT_TEXT_UNDERLINE_OFFSET_MASK)
                  == LAYOUT_TEXT_DECORATION_STRUCK;
}

static inline void draw_command_set_text_underline_offset(
    DrawCommand *command, int pixels)
{
    if (command == NULL) return;
    if (pixels < -15) pixels = -15;
    if (pixels > 14) pixels = 14;
    command->image_fit = (uint8_t) (
        (command->image_fit & ~LAYOUT_TEXT_UNDERLINE_OFFSET_MASK)
        | ((pixels + 16) << LAYOUT_TEXT_UNDERLINE_OFFSET_SHIFT));
}

static inline bool draw_command_text_underline_offset(
    const DrawCommand *command, int *pixels)
{
    if (command == NULL || draw_command_text_is_struck(command)) return false;
    unsigned code = (command->image_fit
                     & LAYOUT_TEXT_UNDERLINE_OFFSET_MASK)
                    >> LAYOUT_TEXT_UNDERLINE_OFFSET_SHIFT;
    if (code == 0) return false;
    if (pixels != NULL) *pixels = (int) code - 16;
    return true;
}

/* radius is unused by DRAW_TEXT. Its low six bits retain the command's 26.6
   x fraction without changing the PSP display-list footprint. */
static inline int draw_command_text_x_fixed(const DrawCommand *command)
{
    if (command == NULL) return 0;
    return style_fixed_26_6(command->x, command->type == DRAW_TEXT
        ? (unsigned) command->radius & LAYOUT_TEXT_X_FRACTION_MASK : 0u);
}

static inline TextTransformMode draw_command_text_transform(
    const DrawCommand *command)
{
    return command == NULL || command->type != DRAW_TEXT
        ? TEXT_TRANSFORM_NONE
        : (TextTransformMode) ((command->radius
                               & LAYOUT_TEXT_TRANSFORM_MASK)
                              >> LAYOUT_TEXT_TRANSFORM_SHIFT);
}

static inline bool draw_command_text_baseline_aligned(
    const DrawCommand *command)
{
    return command != NULL && command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_BASELINE_ALIGNED) != 0;
}

static inline bool draw_command_text_out_of_flow(const DrawCommand *command)
{
    return command != NULL && command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_OUT_OF_FLOW) != 0;
}

static inline bool draw_command_text_rtl(const DrawCommand *command)
{
    return command != NULL && command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_RTL) != 0;
}

static inline bool draw_command_is_text_shadow(
    const DrawCommand *command)
{
    return command != NULL && command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_SHADOW) != 0;
}

static inline bool draw_command_text_find_space_before(
    const DrawCommand *command)
{
    return command != NULL && command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_FIND_SPACE_BEFORE) != 0;
}

static inline bool draw_command_text_kerning_none(
    const DrawCommand *command)
{
    return command != NULL && command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_KERNING_NONE) != 0;
}

static inline bool draw_command_text_find_block_start(
    const DrawCommand *command)
{
    return command != NULL && command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_FIND_BLOCK_START) != 0;
}

static inline bool draw_command_text_find_excluded(
    const DrawCommand *command)
{
    return command != NULL && command->type == DRAW_TEXT
        && (command->radius & LAYOUT_TEXT_FIND_EXCLUDED) != 0;
}

static inline int draw_command_text_shadow_blur(
    const DrawCommand *command)
{
    return !draw_command_is_text_shadow(command) ? 0
        : (command->radius & LAYOUT_TEXT_SHADOW_BLUR_MASK)
          >> LAYOUT_TEXT_SHADOW_BLUR_SHIFT;
}

static inline void draw_command_set_text_shadow_blur(
    DrawCommand *command, int blur)
{
    if (command == NULL || command->type != DRAW_TEXT) return;
    if (blur < 0) blur = 0;
    if (blur > 63) blur = 63;
    command->radius = (command->radius
                       & ~LAYOUT_TEXT_SHADOW_BLUR_MASK)
        | LAYOUT_TEXT_SHADOW
        | (blur << LAYOUT_TEXT_SHADOW_BLUR_SHIFT);
}

/* text-transform's one-to-one case mapping for Latin, Greek and Cyrillic.
   A mapped letter takes as many UTF-8 bytes as the original; others (a
   sharp s, a dotless i) stay as they are. */
unsigned layout_text_case_beyond_ascii(unsigned codepoint, bool upper);
/* The same over UTF-8 text in place; `first` as for CAPITALIZE. */
void layout_text_case_in_place(char *text, size_t length,
                               TextTransformMode mode, bool first);

static inline unsigned layout_text_case(unsigned codepoint,
                                        TextTransformMode mode, bool first)
{
    bool upper = mode == TEXT_TRANSFORM_UPPERCASE
        || (mode == TEXT_TRANSFORM_CAPITALIZE && first);
    if (!upper && mode != TEXT_TRANSFORM_LOWERCASE) return codepoint;
    if (codepoint >= 0x80u)
        return layout_text_case_beyond_ascii(codepoint, upper);
    if (upper) return codepoint >= 'a' && codepoint <= 'z'
        ? codepoint - 32u : codepoint;
    return codepoint >= 'A' && codepoint <= 'Z' ? codepoint + 32u : codepoint;
}

static inline unsigned draw_command_transform_codepoint(
    const DrawCommand *command, unsigned codepoint, bool word_start)
{
    return layout_text_case(codepoint, draw_command_text_transform(command),
                            word_start);
}

static inline int draw_command_text_font_size_fixed(
    const DrawCommand *command)
{
    if (command == NULL) return 0;
    return style_fixed_26_6(command->font_size, command->type == DRAW_TEXT
        ? ((unsigned) command->radius & LAYOUT_TEXT_FONT_SIZE_FRACTION_MASK)
          >> LAYOUT_TEXT_FONT_SIZE_FRACTION_SHIFT : 0u);
}

static inline void draw_command_set_text_x_fixed(DrawCommand *command,
                                                  int fixed)
{
    if (command == NULL) return;
    /* Floor division: the arithmetic shift rounds toward negative infinity,
       leaving the low six bits as the non-negative fraction. */
    command->x = fixed >> 6;
    unsigned fraction = (unsigned) fixed & 63u;
    command->radius = (command->radius & ~LAYOUT_TEXT_X_FRACTION_MASK)
                      | (int) fraction;
}

static inline void draw_command_set_text_font_size_fixed(
    DrawCommand *command, int fixed)
{
    if (command == NULL) return;
    if (fixed < 0) fixed = 0;
    command->font_size = fixed / 64;
    command->radius =
        (command->radius & ~LAYOUT_TEXT_FONT_SIZE_FRACTION_MASK)
        | ((fixed & 63) << LAYOUT_TEXT_FONT_SIZE_FRACTION_SHIFT);
}

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(DrawCommand) == 56,
               "32-bit DrawCommand layout changed for PSP display lists");
#elif UINTPTR_MAX == UINT64_MAX
_Static_assert(sizeof(DrawCommand) == 64,
               "64-bit DrawCommand host layout changed");
#else
#error "Unsupported pointer width for DrawCommand layout"
#endif

/* A position:sticky box. An inset of INT_MAX is auto. The limits hold the
   box's margins until its containing block has bound the range. An inset in
   `percent_mask` (STYLE_INSET_*_PERCENT) is as authored until the size of
   its scrollport is known. */
typedef struct {
    size_t command_start;
    size_t command_end;
    int origin_y;
    int top;
    int bottom_y;
    int maximum_offset;
    int minimum_offset;
    int bottom_inset;
    int origin_x;
    int left;
    int right_x;
    int maximum_x;
    int minimum_x;
    int right_inset;
    bool bound, in_scrollport;
    uint8_t percent_mask;
    uint32_t outer_plus_one;      /* the sticky range around this one */
    const lxb_dom_node_t *node;
    size_t scrollport_box_plus_one;
} StickyRange;

/* How far a command's sticky boxes move it, and the box that decides each
   axis (NULL: not moved). */
typedef struct {
    const StickyRange *range_x, *range_y;
    int dx, dy;
} StickyMove;

typedef struct {
    size_t command_start;
    size_t command_end;
    size_t link_start;
    size_t link_end;
    size_t control_start;
    size_t control_end;
    int origin_y;
    int height;
    int inset;
    int scroll_end;
    bool from_bottom;
    lxb_dom_node_t *node;
    /* Its boxes: [box_start, box_end) of node_boxes. */
    size_t box_start;
    size_t box_end;
    /* Insets place it on the axis, so moving a box around it does not. */
    bool placed_x;
    bool placed_y;
    /* A ::before or ::after of `node`. It has no box, so its presses are
       found here: its left edge and width, and the pointer order of the
       last box painted before it. */
    bool generated;
    bool generated_beneath;       /* A negative z-index: under its flow. */
    bool pointer_transparent;
    uint16_t pointer_order;
    int x;
    int width;
    /* Nearest clip-path ancestor. clip-path clips every descendant, but a
       viewport-fixed one paints in viewport space, so the compositor
       intersects it with that ancestor's clip box at the current scroll
       (scroll_end is the clip box's document bottom). NULL when none. */
    const lxb_dom_node_t *clip_node;
} FixedRange;

typedef struct {
    const char *url;
    lxb_dom_node_t *node;
    int x;
    int y;
    int width;
    int height;
    int z_index;
    uint32_t url_length : 29;
    /* pointer-events: none on what the region covers. */
    uint32_t pointer_transparent : 1;
    /* A line under construction keeps the link's draw command in z_index,
       as a one-based negative index (layout_add_link). */
    uint32_t transient_command : 1;
    /* The box of a generated ::before or ::after stretched beyond the link
       (layout_stretched_link). It takes presses. Focus and its outline keep
       to the link's other regions, if it has any. */
    uint32_t stretched : 1;
} LinkRegion;

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(LinkRegion) == 32,
               "32-bit LinkRegion layout changed for PSP hit testing");
#else
_Static_assert(sizeof(LinkRegion) == 40,
               "64-bit LinkRegion host layout changed");
#endif

typedef enum {
    CONTROL_INPUT,
    CONTROL_TEXTAREA,
    CONTROL_EDITABLE,
    CONTROL_BUTTON,
    CONTROL_SELECT,
    CONTROL_TOGGLE,
    CONTROL_RANGE,
    CONTROL_RESIZE,
    /* Browser-owned activation surface for an embedded browsing context.
       The parent never receives a pointer to the child control. */
    CONTROL_FRAME
} ControlType;

typedef struct {
    int x;
    int y;
    int width;
    int height;
    ControlType type : 31;
    /* pointer-events: none. */
    uint32_t pointer_transparent : 1;
    lxb_dom_node_t *node;
    int z_index;
} ControlRegion;

/* LayoutNodeBox.pointer_order_high's width: the pointer order is that many
   bits above an 8-bit low byte. Past the limit the units painted first
   share the lowest order: what covers a page is painted last. */
#define LAYOUT_POINTER_ORDER_HIGH_BITS 2
#define LAYOUT_POINTER_ORDER_LIMIT \
    ((1u << (LAYOUT_POINTER_ORDER_HIGH_BITS + 8)) - 1u)

typedef struct {
    lxb_dom_node_t *node;
    int x;
    int y;
    int width;
    int height;
    int client_width;
    int client_height;
    int content_width;
    int content_height;
    int scroll_x;
    int scroll_y;
    uint32_t command_start;
    uint32_t command_end;
    uint32_t scroll_command_start;
    uint32_t scroll_command_end;
    uint16_t clip_radius;
    uint8_t clips_x : 1;
    uint8_t clips_y : 1;
    uint8_t clip_only_x : 1;
    uint8_t clip_only_y : 1;
    uint8_t cssom_geometry_authoritative : 1;
    /* The clip comes from clip-path, which clips all descendants rather
       than only those whose containing block chain includes the box. */
    uint8_t clip_path_clip : 1;
    uint8_t clip_flags_reserved : 2;
    /* Zero for normal-flow boxes. For positioned boxes this is the bounded
       DOM-ancestor distance to their containing block; 255 denotes the
       initial containing block. It reuses trailing structure padding on
       both PSP and host builds. */
    uint8_t positioned_ancestor_distance;
    /* The overflow clip edge is the padding box, not the border box.  These
       bounded offsets occupy bytes recovered by packing the boolean flags,
       so LayoutNodeBox remains 68 bytes on PSP. */
    uint8_t clip_inset_left;
    uint8_t clip_inset_top;
    /* This layout pass left a descendant height unresolved until flex
       cross sizing. Fits the existing alignment padding. */
    uint8_t unresolved_descendant_height : 1;
    uint8_t scroll_rtl : 1;
    /* overflow-y:hidden: scripts may scroll the box, the reader may not. */
    uint8_t scroll_hidden_y : 1;
    /* The same for overflow-x:hidden, set by flow from the style it laid
       the box out with (only on a box that clips x). */
    uint8_t scroll_hidden_x : 1;
    /* `pointer-events: none` or `visibility: hidden`: presses pass through. */
    uint8_t pointer_transparent : 1;
    /* A stacking context with a negative z-index: under its parent's flow. */
    uint8_t pointer_beneath : 1;
    /* When a stacking context or positioned box paints, counting to
       LAYOUT_POINTER_ORDER_LIMIT (layout_paint_compare). Zero for every
       other box, and for all of them when memory refused the box index. */
    uint8_t pointer_order_high : LAYOUT_POINTER_ORDER_HIGH_BITS;
    /* Until layout ends, 1 for an inline element's box on a line that is
       still open: that line's baseline places it. */
    uint8_t pointer_order_low;
} LayoutNodeBox;

static inline unsigned layout_box_pointer_order(const LayoutNodeBox *box)
{
    return ((unsigned) box->pointer_order_high << 8) | box->pointer_order_low;
}

typedef struct LayoutUntransformedBox LayoutUntransformedBox;
typedef struct LayoutInlineFragments LayoutInlineFragments;
typedef struct {
    lxb_dom_node_t *node;
    int x, y, width, height;
    uint32_t command;
    uint32_t next : 20, line : 12;
} LayoutInlineFragment;

#define LAYOUT_SCROLL_CONTAINER_LIMIT 128u
#define LAYOUT_SCROLL_SNAP_CANDIDATE_LIMIT 256u

typedef enum {
    LAYOUT_SCROLLBAR_AUTO = 0,
    LAYOUT_SCROLLBAR_THIN,
    LAYOUT_SCROLLBAR_NONE
} LayoutScrollbarWidth;

typedef enum {
    LAYOUT_CURSOR_AUTO = 0,
    LAYOUT_CURSOR_POINTER,
    LAYOUT_CURSOR_TEXT,
    LAYOUT_CURSOR_CROSSHAIR,
    LAYOUT_CURSOR_MOVE,
    LAYOUT_CURSOR_WAIT,
    LAYOUT_CURSOR_NOT_ALLOWED,
    LAYOUT_CURSOR_RESIZE_HORIZONTAL,
    LAYOUT_CURSOR_RESIZE_VERTICAL,
    LAYOUT_CURSOR_HIDDEN
} LayoutCursor;

typedef struct {
    uint32_t node_box_index;
    int16_t padding_top;
    int16_t padding_right;
    int16_t padding_bottom;
    int16_t padding_left;
    uint16_t thumb_rgb565;
    uint16_t track_rgb565;
    /* bits 0..1 axis (x/y), bit 2 mandatory, bit 3 smooth, bits 4..5
       overscroll-x, bits 6..7 overscroll-y, bits 8..9 scrollbar width,
       bit 10 overflow-x:hidden (not user-scrollable). */
    uint16_t flags;
} LayoutScrollContainer;

typedef struct {
    uint32_t node_box_index;
    uint16_t container_index;
    int16_t margin_top;
    int16_t margin_right;
    int16_t margin_bottom;
    int16_t margin_left;
    uint8_t align_x;
    uint8_t align_y;
    uint8_t stop_always;
    uint8_t reserved;
} LayoutScrollSnapCandidate;

#define LAYOUT_CLIP_RADIUS_MASK UINT16_C(0x03ff)
#define LAYOUT_CLIP_MARGIN_SHIFT 10
#define LAYOUT_CLIP_MARGIN_MASK UINT16_C(0xfc00)

static inline unsigned layout_node_box_clip_radius(
    const LayoutNodeBox *box)
{
    return box == NULL ? 0 : box->clip_radius & LAYOUT_CLIP_RADIUS_MASK;
}

static inline unsigned layout_node_box_clip_margin(
    const LayoutNodeBox *box)
{
    return box == NULL ? 0
        : (box->clip_radius & LAYOUT_CLIP_MARGIN_MASK)
          >> LAYOUT_CLIP_MARGIN_SHIFT;
}

/* The fourth packed clip-box value represents an empty clip-path. It is
   never an authored overflow-clip box and adds no per-node storage. */
#define LAYOUT_NODE_CLIP_EMPTY 3u

/* On a scroll container without a clip-path the same value says that it
   scrolls up from its end (a column-reverse flex container). */
static inline bool layout_node_box_scrolls_up(const LayoutNodeBox *box)
{
    return box->clips_y && !box->clip_only_y && !box->clip_path_clip
        && box->clip_flags_reserved == LAYOUT_NODE_CLIP_EMPTY;
}

static inline StyleOverflowClipBox layout_node_box_clip_box(
    const LayoutNodeBox *box)
{
    return box == NULL ? STYLE_OVERFLOW_CLIP_PADDING_BOX
        : (StyleOverflowClipBox) (box->clip_flags_reserved & 3u);
}

/* The caller supplies a document or scroll-adjusted origin; painting and
   hit testing must otherwise use exactly the same overflow geometry. */
static inline void layout_node_box_clip_rect(
    const LayoutNodeBox *box, int origin_x, int origin_y,
    int *left, int *top, int *right, int *bottom)
{
    if (box->clip_path_clip
        && box->clip_flags_reserved == LAYOUT_NODE_CLIP_EMPTY) {
        *left = *right = origin_x;
        *top = *bottom = origin_y;
        return;
    }
    StyleOverflowClipBox clip_box = layout_node_box_clip_box(box);
    int margin = (int) layout_node_box_clip_margin(box);
    /* A border-box clip-path region is the border box inset by the path's
       own symmetric insets. */
    bool inset_border_box = clip_box == STYLE_OVERFLOW_CLIP_CONTENT_BOX
        || (clip_box == STYLE_OVERFLOW_CLIP_BORDER_BOX && box->clip_path_clip);
    int width = inset_border_box ? box->width - 2 * box->clip_inset_left
        : (clip_box == STYLE_OVERFLOW_CLIP_BORDER_BOX
           ? box->width : box->client_width);
    int height = inset_border_box ? box->height - 2 * box->clip_inset_top
        : (clip_box == STYLE_OVERFLOW_CLIP_BORDER_BOX
           ? box->height : box->client_height);
    if (width < 0) width = 0;
    if (height < 0) height = 0;
    *left = origin_x + box->clip_inset_left - margin;
    *top = origin_y + box->clip_inset_top - margin;
    *right = *left + width + 2 * margin;
    *bottom = *top + height + 2 * margin;
}

static inline void layout_node_box_set_clip_geometry(
    LayoutNodeBox *box, unsigned radius, unsigned margin,
    StyleOverflowClipBox clip_box)
{
    if (box == NULL) return;
    if (radius > LAYOUT_CLIP_RADIUS_MASK) radius = LAYOUT_CLIP_RADIUS_MASK;
    if (margin > 63u) margin = 63u;
    box->clip_radius = (uint16_t) (
        radius | (margin << LAYOUT_CLIP_MARGIN_SHIFT));
    box->clip_flags_reserved = (uint8_t) clip_box & 3u;
}

typedef struct LayoutNodeIndexEntry LayoutNodeIndexEntry;
typedef struct LayoutGridColumns LayoutGridColumns;
typedef struct LayoutFocusIndexEntry LayoutFocusIndexEntry;
typedef struct LayoutReuseCache LayoutReuseCache;

typedef struct {
    size_t retained_bytes;
    size_t style_hits;
    size_t style_misses;
    /* Attribution only; zero in ordinary TILEFINCH_NO_TRACE builds. */
    size_t style_parent_misses;
    size_t style_evictions;
    size_t intrinsic_hits;
    size_t intrinsic_misses;
    size_t table_row_hits;
    size_t table_row_misses;
    size_t scoped_invalidations;
    size_t full_resets;
    size_t counter_index_builds;
    size_t counter_index_hits;
    size_t counter_lookup_visits;
    /* Retained exact matched-rule lists (page caches only). */
    size_t matched_hits;
    size_t matched_misses;
    size_t matched_stores;
    size_t matched_token_invalidations;
    size_t matched_token_fallbacks;
    size_t matched_token_dropped;
    size_t matched_token_affected_rules;
    size_t stylesheet_appends;
    /* Selector facts restored from an earlier scan of the same sheet. */
    size_t selector_fact_reuses;
    size_t retired_subtrees;
    /* :has() changes handled by scoped invalidation, and those that fell
       back to a full reset; elements whose cached style and retained list
       they dropped (walked anchors plus keyed scans), and the table scans. */
    size_t has_scoped;
    size_t has_fallbacks;
    size_t has_dropped;
    size_t has_scans;
    /* Inline-style writes scoped to the element and the styles that read
       one of its changed custom properties. */
    size_t inline_style_scoped;
    /* Attribute writes no selector reads: the element alone. */
    size_t own_attribute_scoped;
    /* ... and those selectors read, reaching the element and the elements
       carrying those rules' subject keys. */
    size_t own_attribute_keyed;
    /* Overflowed journals' subtrees restyled instead of a reset. */
    size_t overflow_scoped;
    /* Class/id changes whose tokens no selector reads off its subject. */
    size_t class_scoped;
    /* ... and those some selectors do, reaching only elements carrying
       those rules' subject keys. */
    size_t class_keyed;
    /* Run measurements answered from the retained table, measured and
       stored, and stored over a live entry; the table's bytes (also in
       retained_bytes). */
    size_t text_measure_hits;
    size_t text_measure_misses;
    size_t text_measure_evictions;
    size_t text_measure_bytes;
    /* Of text_measure_hits, the shaped widths of whole Arabic words that
       intrinsic sizing took instead of shaping the word's node. */
    size_t text_measure_shaped_hits;
    /* Builds of a cache following a streaming parse that found content
       the parser added since the previous one (layout_reuse_cache_follow_parser). */
    size_t parser_growths;
    /* ::before/::after cascades layout ran on this cache's sheet (one the
       cache knows generates nothing runs none). Test attribution only;
       zero in TILEFINCH_NO_TRACE builds. */
    size_t pseudo_cascades;
} LayoutReuseStats;

/* Exclusive flow attribution; native placement includes unclassified flow
   work. Timers are compiled out of ordinary PSP builds. */
typedef enum {
    LAYOUT_FLOW_OTHER,
    LAYOUT_FLOW_STYLE,
    LAYOUT_FLOW_PSEUDO,
    LAYOUT_FLOW_INTRINSIC,
    LAYOUT_FLOW_MARGIN,
    LAYOUT_FLOW_INLINE,
    LAYOUT_FLOW_COOPERATE,
    LAYOUT_FLOW_PHASE_COUNT
} LayoutFlowPhase;

typedef struct {
    uint64_t total_us;
    uint64_t root_style_us;
    uint64_t flow_us;
    uint64_t compact_us;
    uint64_t focus_index_us;
    uint64_t paint_order_us;
    uint64_t spatial_index_us;
    uint64_t finalize_us;
    uint64_t style_resolutions;
    uint64_t style_cache_hits;
    uint64_t style_cache_misses;
    /* Segment proofs reused by inline flow; validation/host builds only. */
    uint64_t ascii_text_segments;
    uint64_t style_resolve_us;
    uint64_t style_rule_queries;
    uint64_t style_rule_candidates;
    uint64_t style_variable_lookups;
    uint64_t style_variable_rule_candidates;
    uint64_t style_variable_cache_hits;
    uint64_t style_variable_cache_misses;
    uint64_t style_variable_cache_negative_hits;
    uint64_t style_variable_cache_evictions;
    size_t style_variable_cache_bytes;
    uint64_t style_deferred_rule_applications;
    uint64_t style_deferred_rule_us;
    uint64_t intrinsic_width_visits;
    uint64_t intrinsic_min_visits;
    uint64_t intrinsic_cache_hits;
    uint64_t intrinsic_cache_misses;
    uint64_t intrinsic_paired_text_measurements;
    uint64_t margin_collapse_visits;
    uint64_t margin_cache_hits;
    uint64_t margin_cache_misses;
    uint64_t flat_iterator_passes;
    uint64_t flat_iterator_yields;
    uint64_t flex_iterator_passes;
    uint64_t flex_iterator_yields;
    uint64_t flex_basis_requests;
    uint64_t flex_minimum_requests;
    uint64_t float_band_queries;
    uint64_t float_exclusion_probes;
    /* Boxes, links and controls examined while shifting vertically aligned
       table cell contents; proportional to the shifted cells' content. */
    uint64_t table_cell_shift_visits;
    /* Node boxes, links and stacking contexts examined while fixing up
       indices after a command insertion (border strokes and other
       decorations inserted ahead of a box's content). */
    uint64_t command_insert_visits;
    /* Siblings examined while placing out-of-flow flex and grid children
       in tree order among their containers' items; proportional to the
       children, not to children times siblings. */
    size_t positioned_paint_visits;
    /* List children stepped over while numbering ordered-list markers;
       proportional to the lists' children, not to items times position. */
    uint64_t list_marker_steps;
    uint64_t coordinate_clamps;
    uint64_t coordinate_containments;
    uint64_t bidi_paragraphs;
    uint64_t bidi_line_fallbacks;
    uint64_t bidi_limit_degradations;
    /* Inline subtrees scanned for a possible direction change (each one a
       walk of the block's inline content). */
    uint64_t bidi_subtree_scans;
    uint32_t bidi_prepare_nodes; /* host/validation: nodes in the document preflight */
    uint64_t bidi_us;
    size_t bidi_peak_transient_bytes;
    int first_coordinate_clamp_y;
    size_t resumable_phases;
    size_t resumable_passes;
    uint64_t maximum_resumable_phase_us;
    uint64_t flow_phase_us[LAYOUT_FLOW_PHASE_COUNT];
    uint32_t flow_phase_transitions;
    /* The build stopped because the platform's cooperate hook declined to
       continue (or a job was cancelled), not because a resource was refused.
       Owners can retry such a build; a refused build must not be retried. */
    bool cancelled;
    /* Failed synchronous job phase, one-based; 0 means no failure and
       LAYOUT_BUILD_FAILED_AT_STARTUP means the job could not be created.
       Retained after the failed job releases its allocations. */
    unsigned failed_phase;
} LayoutPerformance;

/* LayoutPerformance.failed_phase when the build job itself could not be
   created. It lies above every one-based job phase. */
#define LAYOUT_BUILD_FAILED_AT_STARTUP 255u

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(LayoutNodeBox) == 68,
               "32-bit LayoutNodeBox layout changed for PSP indices");
#else
_Static_assert(sizeof(LayoutNodeBox) == 72,
               "64-bit LayoutNodeBox host layout changed");
#endif

/*
 * Build-only summary of a table that holds draw-command indices: for each
 * run of LAYOUT_BOUND_RUN entries, an upper bound of the largest index any
 * entry of the run holds. A command insertion examines only the runs whose
 * bound reaches the insertion point. Lost after a refused
 * growth and at compaction; insertion then examines every entry.
 */
typedef struct LayoutRunBounds {
    uint32_t *bounds;
    size_t capacity;
    bool lost;
} LayoutRunBounds;

/* The box one image of a gradient takes, from its command's top left corner,
   and the room between two. Zero width: the command's own box. One that does
   not repeat covers the command. */
typedef struct {
    int x, y, width, height;
    int gap_x, gap_y;
    int repeats;
} LayoutGradientTile;

/* The stops lie behind the record. A ramp without stops only spaces the
   tiles of a picture. */
typedef struct {
    StyleGradient ramp;
    LayoutGradientTile tile;
} LayoutGradient;

typedef struct LayoutDocument {
    Budget *budget;
    DrawCommand *commands;
    size_t count;
    size_t capacity;
    LinkRegion *links;
    size_t link_count;
    size_t link_capacity;
    ControlRegion *controls;
    size_t control_count;
    size_t control_capacity;
    /* A region's tabindex is positive: focus does not follow the page. */
    bool ordered_tabindex;
    /*
     * Build-only [link start/end, control start/end] ranges parallel to
     * node_boxes. Flex/grid translations use them to touch only one item's
     * interactions; compact_layout_storage releases them before retention.
     */
    uint32_t *node_interaction_ranges;
    size_t node_interaction_capacity;
    /* Lazily allocated, fixed-capacity arena for runtime-expanded generated
       content and list markers referenced by retained draw commands. */
    /* Generated text its commands point into (layout_counters.c). */
    struct LayoutGeneratedTexts *generated_texts;
    LayoutBidiGlyph *bidi_glyphs;
    size_t bidi_glyph_count;
    size_t bidi_glyph_capacity;
    LayoutBidiCommand *bidi_commands;
    size_t bidi_command_count;
    size_t bidi_command_capacity;
    int width;
    int scroll_width;
    int height;
    /* Nonzero for a provisional layout that covers only the page above this
       y (the rest follows later): rows below it render as a placeholder,
       and height keeps the previous page's scroll extent. */
    int content_limit_y;
    /* Where a provisional build first stopped at its limit: the links,
       controls and node boxes recorded until then are the complete
       layout's own (same index, same geometry). Entries past these counts
       were laid out after the cut (positioned content) and their geometry
       can differ from the complete layout's. preview_inexact marks a cut
       that also changed geometry above the limit (a table whose columns
       were measured from its first rows only). Zero for a complete build. */
    size_t preview_cut_link_count;
    size_t preview_cut_control_count;
    size_t preview_cut_box_count;
    /* The draw commands recorded before the cut, likewise. */
    size_t preview_cut_command_count;
    bool preview_inexact;
    /* A cut inside a container that can move content it laid out before
       the cut (an inexact cut, a flex row aligning its items to a cut
       sibling, a table row, a transform): preview_moved_top is the highest
       such container's top. Content above it is the complete layout's own
       wherever it was recorded before the cut. */
    bool preview_moved;
    int preview_moved_top;
    /* Build-only (layout_build_context_through): NULL outside such a
       build and once the box it waits for is recorded. */
    struct LayoutPreviewThrough *preview_through;
    ViewportContext viewport;
    uint32_t page_background;
    /* True when this layout encountered an external image, mask, or
       background image whose decoded pixels were not available.  A bounded
       provisional layout can use this aggregate bit to avoid presenting an
       incomplete above-the-fold shell without retaining another flag on
       every node (which would be disproportionately expensive on PSP). */
    bool unresolved_external_visuals;
    /* Monotonic build identity; render caches check this alongside pointer
       identity so an in-place layout rebuild cannot alias stale indices. */
    uint64_t build_generation;
    /* Fixed-image paint publication is valid only against this exact DOM
       and cascade. No image-table pointer is retained across its growth. */
    uint64_t image_content_generation;
    /* The reuse cache build that produced this layout, when every element
       style it resolved stayed in the cache (layout_reuse_proof_*); 0
       otherwise. */
    uint32_t reuse_serial;
    /* With reuse_serial: the image table's state it was laid out with
       (images_layout_fingerprint). */
    uint32_t image_fingerprint;
    uint64_t image_style_generation;
    uint64_t image_sheet_generation;
    size_t image_resource_count;
    bool visual_priority_overflow;
    ImagePriorityTarget *visual_priority_targets;
    size_t visual_priority_count;
    size_t visual_priority_capacity;
    /* What commands name by slot. Boxes with one look share an entry. */
    LayoutGradient **gradients;
    size_t gradient_count;
    size_t gradient_capacity;
    /* One entry for each turned command. */
    LayoutTurned *turned;
    size_t turned_count;
    size_t turned_capacity;
    /* The filters commands name, deduplicated: one past the cap is not
       applied. */
    uint16_t color_filters[LAYOUT_COLOR_FILTER_LIMIT][STYLE_FILTER_OP_LIMIT];
    size_t color_filter_count;
    LayoutTextLine text_lines[LAYOUT_TEXT_LINE_LIMIT];
    size_t text_line_count;
    /* The blend modes commands name (LayoutMixBlendMode), 0 for a free
       entry; one past the cap is not applied. */
    uint8_t mix_blend_modes[LAYOUT_MIX_BLEND_LIMIT];
    const FontSet *fonts;
    const WebFontSet *web_fonts;
    StickyRange *sticky_ranges;
    size_t sticky_count;
    size_t sticky_capacity;
    FixedRange *fixed_ranges;
    size_t fixed_count;
    size_t fixed_capacity;
    /* Viewport-fixed boxes that paint nothing (a portal or overlay root,
       a feature-probe host). They own no FixedRange, which would wake the
       fixed-layer cache and every other range consumer for no paint.
       Layout places each at its viewport position in document space, and
       script geometry keeps it and its subtree there at every scroll
       (fixed_box_offset). Bounded and inline; a box past the limit reads
       as one that scrolls with the page. */
    const lxb_dom_node_t *empty_fixed_nodes[LAYOUT_EMPTY_FIXED_LIMIT];
    uint8_t empty_fixed_count;
    /* Fixed bars that scroll with the page (layout_unpin_tall_fixed_stacks).
       Script geometry still reports them pinned: a page that places its own
       parts by a header's rectangle must not see it leave. */
    const lxb_dom_node_t *unpinned_nodes[LAYOUT_EMPTY_FIXED_LIMIT];
    uint8_t unpinned_count;
    LayoutNodeBox *node_boxes;
    LayoutUntransformedBox *untransformed_boxes;
    size_t untransformed_capacity;
    size_t untransformed_count;
    LayoutInlineFragments *inline_fragments;
    bool inline_fragments_disabled, untransformed_disabled;
    size_t node_box_count;
    size_t node_box_capacity;
    /* Build-only bounds of the command indices held by node boxes (the
       four command fields) and by links (a transient command index), so a
       command insertion visits only the entries it can move. */
    LayoutRunBounds node_box_command_bounds;
    LayoutRunBounds link_command_bounds;
    /* Optional, bounded used grid tracks; no per-node/style expansion. */
    LayoutGridColumns *grid_columns;
    size_t grid_column_count;
    size_t grid_column_capacity;
    bool grid_columns_refused;
    /* Sparse retained scroll metadata. Ordinary pages allocate neither
       table; hostile pages degrade after deterministic hard caps. */
    LayoutScrollContainer *scroll_containers;
    size_t scroll_container_count;
    LayoutScrollSnapCandidate *scroll_snap_candidates;
    size_t scroll_snap_candidate_count;
    bool scroll_metadata_truncated;
    /* True when the viewport overflow (html if scrollable, else body) hides
       or clips vertical scroll, cached during layout_build_start so scroll
       input does not re-cascade root styles. */
    bool viewport_overflow_hidden;
    /* Boxes before this index cannot represent html or body. A clone or
       unfinished layout starts at zero, retaining the full search. */
    uint16_t root_scroll_start;
    /* Probe-only packed horizontal/vertical padding sums. Allocated only
       when container geometry is being collected, rather than growing every
       PSP LayoutNodeBox. */
    uint32_t *node_container_padding_sums;
    /* Beside them (same capacity): a box's content height laid out without
       its children when its block size was auto, the height a `size`
       container's queries read (style_container_layout_state_add_contained);
       -1 when the block size was definite or a flex/grid stretch set it. */
    int32_t *node_container_contained_heights;
    size_t node_container_padding_capacity;
    bool retain_container_padding;
    /* Lazily allocated only when an overflow clip has asymmetric circular
       corners. Zero entries use LayoutNodeBox's compact uniform radius. */
    int32_t *node_clip_radius_codes;
    /* The outlines those codes name (clip_shape.h). */
    struct ClipShapePolygon *clip_polygons;
    size_t clip_polygon_count;
    /* Cached TILEFINCH_TRACE_* environment state, resolved once per build in
       layout_build_context so hot paths never call getenv().  Zero/NULL when
       tracing is compiled out (TILEFINCH_NO_TRACE) or the variables are unset. */
    uint32_t trace_flags;
    const char *trace_flex_class;
    const char *trace_layout_class;
    const char *trace_pseudo_class;
    const char *trace_range_class;
    LayoutNodeIndexEntry *node_index;
    size_t node_index_capacity;
    size_t node_index_count;
    bool node_index_growth_disabled;
    LayoutFocusIndexEntry *focus_index;
    size_t focus_index_capacity;
    /* Command indices of the generated pseudo text that paint-only focus
       visibility toggles (draw_command_focus_pseudo on a DRAW_TEXT),
       recorded once per build so a focus move visits only these instead of
       the whole display list. Layouts that were not indexed (clones, or a
       refused allocation) are scanned in full. */
    uint32_t *focus_pseudo_texts;
    uint32_t focus_pseudo_text_count;
    bool focus_pseudo_texts_indexed;
    uint32_t *paint_order;
    size_t paint_order_count;
    uint8_t *command_flags;
    size_t *spatial_band_offsets;
    uint32_t *spatial_band_orders;
    size_t spatial_band_count;
    size_t spatial_band_order_count;
    uint32_t *spatial_global_orders;
    size_t spatial_global_count;
    uint32_t *overflow_orders;
    size_t overflow_order_count;
    /* Authored after an intersecting overflow command. These remain outside
       cached tiles so the final overlay pass can preserve exact paint order. */
    uint32_t *late_positioned_orders;
    size_t late_positioned_order_count;
    uint64_t max_work_slice_us;
    /* Final retained-text fingerprint. Find-in-page uses it to refresh only
       match geometry after animation relayouts whose text is unchanged. */
    uint64_t text_fingerprint;
    size_t max_work_slice_units;
    size_t layout_work_units;
    size_t cooperative_yields;
    lxb_dom_node_t *max_work_slice_node;
    LayoutPerformance performance;
    /* Bumped whenever an overflow box's scroll offset changes after the
       build, so per-frame consumers can skip unchanged scroll state. */
    uint32_t scroll_generation;
    /* How far overflow boxes have scrolled since the build, in CSS pixels
       summed over both axes (wraps; compare by subtraction), so a consumer
       can wait for a given distance rather than react to every step. */
    uint32_t scroll_travel;
} LayoutDocument;

/* Whether `left` paints over `right` (1), under it (-1), or both paint in
   the flow of one unit (0). */
int layout_paint_compare(const LayoutDocument *layout,
                         const lxb_dom_node_t *left,
                         const lxb_dom_node_t *right);

/* How far a box in viewport-fixed content is from its document position at
   scroll_y. False for any other box; *matched also says that it is fixed
   content which has left the screen with its scroll scene. */
bool layout_fixed_box_offset(const LayoutDocument *layout,
                             lxb_dom_node_t *node,
                             const LayoutNodeBox *box, int viewport_height,
                             int scroll_y, bool *matched, int *dy);

bool layout_build(LayoutDocument *layout, Budget *budget,
                  const PocDocument *document, const Stylesheet *stylesheet,
                  const FontSet *fonts, const ImageResources *images,
                  int viewport_width);
bool layout_build_context(LayoutDocument *layout, Budget *budget,
                          const PocDocument *document,
                          const Stylesheet *stylesheet,
                          const FontSet *fonts,
                          const ImageResources *images,
                          const ViewportContext *viewport);
bool layout_build_context_reuse(LayoutDocument *layout, Budget *budget,
                                const PocDocument *document,
                                const Stylesheet *stylesheet,
                                const FontSet *fonts,
                                const ImageResources *images,
                                const ViewportContext *viewport,
                                LayoutReuseCache *reuse);
/* Builds an ephemeral top-of-document display list through y_limit CSS
   pixels. A true truncated result is suitable for first paint only; callers
   must subsequently build the authoritative full layout. The same bounded
   reuse cache may be passed to both builds so preview style/intrinsic work is
   useful during completion rather than duplicated. */
bool layout_build_context_preview(LayoutDocument *layout, Budget *budget,
                                  const PocDocument *document,
                                  const Stylesheet *stylesheet,
                                  const FontSet *fonts,
                                  const ImageResources *images,
                                  const ViewportContext *viewport,
                                  LayoutReuseCache *reuse, int y_limit,
                                  bool *truncated);
/* layout_build_context_preview without a limit until a box is recorded
   for one of the `through_count` nodes (at most LAYOUT_THROUGH_TARGETS),
   or for one of its nearest ancestors when it records none, then limited
   to that box's y plus `depth` CSS pixels. A truncated result's boxes
   recorded before the cut are the complete layout's own except below
   preview_moved_top; the node lies among them unless it was laid out
   after the cut (positioned) or the limit came from a box recorded before
   its final placement. */
#define LAYOUT_THROUGH_TARGETS 4u
bool layout_build_context_through(LayoutDocument *layout, Budget *budget,
                                  const PocDocument *document,
                                  const Stylesheet *stylesheet,
                                  const FontSet *fonts,
                                  const ImageResources *images,
                                  const ViewportContext *viewport,
                                  LayoutReuseCache *reuse,
                                  const lxb_dom_node_t *const *through,
                                  size_t through_count, int depth,
                                  bool *truncated);

/* A transactional, resumable authoritative layout build.  The job owns its
   in-progress display list and transient selector/layout caches; callers see
   no partial LayoutDocument.  Each pump advances at most one externally
   resumable phase.  Recursive block/flex/grid/table formatting contexts are
   currently atomic within the flow phase, but retain the ordinary bounded
   cooperate checkpoints while they run.  The document, stylesheet, fonts,
   images, viewport, and optional reuse cache are borrowed and must remain
   immutable and alive until the job is destroyed. */
typedef struct LayoutBuildJob LayoutBuildJob;

typedef enum {
    LAYOUT_BUILD_PENDING = 0,
    LAYOUT_BUILD_COMPLETE,
    LAYOUT_BUILD_FAILED,
    LAYOUT_BUILD_CANCELLED
} LayoutBuildStatus;

LayoutBuildJob *layout_build_job_begin(
    Budget *budget, const PocDocument *document,
    const Stylesheet *stylesheet, const FontSet *fonts,
    const ImageResources *images, const ViewportContext *viewport,
    LayoutReuseCache *reuse);
LayoutBuildStatus layout_build_job_pump(LayoutBuildJob *job);
/* Fixed numeric phase only; no document/author data. Zero until failure. */
unsigned layout_build_job_failure_phase(const LayoutBuildJob *job);
/* Moves a completed result into `layout`.  `layout` must be empty; the job
   remains destroyable after the move. */
bool layout_build_job_take(LayoutBuildJob *job, LayoutDocument *layout);
void layout_build_job_cancel(LayoutBuildJob *job);
void layout_build_job_destroy(LayoutBuildJob *job);
LayoutReuseCache *layout_reuse_cache_create(Budget *budget);
/* Optional slot admission only; off-window focus retains full-flow fallback. */
void layout_reuse_cache_set_focus_scroll(LayoutReuseCache *cache, int top);
void layout_reuse_cache_destroy(LayoutReuseCache *cache);
/* Budget headroom the retained style cache leaves for the layout that
   uses it: working bytes for the build plus a reserve. Navigation reclaims
   (and then drops) the cache when less than both remain; layout admits new
   resolved-value pages, and resumes storing values after a reclaim, only
   with the same headroom left over, so trimming and resuming agree. Growing
   the table keeps the larger growth reserve, so a grown table is not
   immediately trimmed again. */
#define LAYOUT_REUSE_STYLE_WORKING_BYTES (384u * 1024u)
#define LAYOUT_REUSE_STYLE_RESERVE_BYTES (512u * 1024u)
#define LAYOUT_REUSE_STYLE_GROWTH_RESERVE_BYTES (2048u * 1024u)
/* Release bulky resolved values without discarding exact selector results.
   Resolved-value storage resumes only after layout has working headroom. */
size_t layout_reuse_cache_reclaim_styles(LayoutReuseCache *cache);
/* Frees the retained run measurements (src/layout_text_cache.c) and keeps
   them off for this cache's lifetime: another allocation, the script heap
   growing toward its ceiling, needs the room more than a relayout
   accelerator does. Safe from a Budget reclaim hook (frees only, during
   any allocation, including one made while measuring). Returns the bytes
   released. */
size_t layout_reuse_cache_yield_text_measures(LayoutReuseCache *cache);
void layout_reuse_cache_reset(LayoutReuseCache *cache);
/* Moves whenever the cache drops its entries wholesale (a reset, a changed
   sheet, fonts or viewport) or is rebound to a moved sheet: invalidations
   applied before an epoch change are moot or must be applied again. No
   two caches share an epoch. */
uint64_t layout_reuse_cache_epoch(const LayoutReuseCache *cache);
/* Allow the cache to retain each element's exact matched author rules across
   builds (and across the image traversal), sized for a whole document. Only
   the committed page cache opts in: its DOM mutations are journaled, so the
   invalidation applied to retained computed styles also covers the lists. */
void layout_reuse_cache_enable_retained_matches(LayoutReuseCache *cache);
/* Marks the cache as a streaming preview's until the page adopts it
   (layout_reuse_cache_enable_retained_matches clears the mark): the
   invalidation verifier counts what such a cache serves apart from its
   bar. Host builds only. */
#ifndef TILEFINCH_NO_TRACE
void layout_reuse_cache_mark_streaming_preview(LayoutReuseCache *cache);
#else
#define layout_reuse_cache_mark_streaming_preview(cache) ((void) (cache))
#endif
/* Builds using this cache record their unresolved external visuals in
   LayoutDocument.visual_priority_targets, as bounded previews do. */
void layout_reuse_cache_record_unresolved_visuals(LayoutReuseCache *cache,
                                                  bool record);
/* Bracket background extension of already-published screens. An awaited
   extension may reuse a result but must not pay to collect a new one. */
void layout_reuse_cache_set_extending(LayoutReuseCache *cache, bool extending);
/* A journaled class/id attribute change on `node` whose changed tokens are
   `changed_tokens` (from stylesheet_attribute_change_tokens; NULL keeps the
   conservative subtree path). Retained computed styles are invalidated as
   for layout_reuse_cache_invalidate_node_scoped; the retained matched-rule
   lists are queued and settled by layout_reuse_cache_flush_invalidations,
   which drops only the lists that a token-dependent rule could change. */
void layout_reuse_cache_invalidate_attribute(
    LayoutReuseCache *cache, lxb_dom_node_t *node,
    const uint32_t *changed_tokens, size_t changed_token_count,
    bool text_or_structure_sensitive, bool relational_selector_sensitive);
void layout_reuse_cache_flush_invalidations(LayoutReuseCache *cache);
/* The page stylesheet gained rules in place (see
   stylesheet_append_style_elements_tracked). Retained computed styles and
   sizing entries are discarded because values may change; the retained
   matched-rule lists survive, remapped, except for elements the new rules
   can select. `lists_valid` false discards the lists too. The cache then
   accepts the sheet's new generation. */
void layout_reuse_cache_note_stylesheet_appended(
    LayoutReuseCache *cache, const Stylesheet *sheet, const uint16_t *remap,
    size_t old_count, const uint32_t *appended, size_t appended_count,
    bool lists_valid);
/* layout_reuse_cache_note_stylesheet_appended that keeps the retained
   computed styles: for a change whose rules can reach only known subtrees.
   The caller must then call layout_reuse_cache_drop_styles_within for
   them (or for the whole cache) before the next style resolution. */
void layout_reuse_cache_note_stylesheet_appended_keeping_styles(
    LayoutReuseCache *cache, const Stylesheet *sheet, const uint16_t *remap,
    size_t old_count, const uint32_t *appended, size_t appended_count,
    bool lists_valid);
/* Discards the retained computed styles of every node in the subtrees of
   `roots` (`count` of them), or of every node when `roots` is NULL; the
   retained matched-rule lists stay. */
void layout_reuse_cache_drop_styles_within(LayoutReuseCache *cache,
                                           lxb_dom_node_t *const *roots,
                                           size_t count);
/* Discards the retained computed styles of the elements carrying one of
   `keys` (subject keys, stylesheet_rules_subject_keys; sorted in place):
   the only elements rules with those subjects can match. Their
   descendants re-key off their new styles. */
void layout_reuse_cache_drop_styles_carrying(LayoutReuseCache *cache,
                                             uint32_t *keys, size_t count);
/* Attach the cache's retained matched-rule table to `sheet` for the caller's
   own style resolutions (pseudo-element styles resolved outside
   layout_reuse_cache_resolve_style); returns the previous attachment. */
void *layout_reuse_cache_attach_matches(LayoutReuseCache *cache,
                                        const Stylesheet *sheet);
void layout_reuse_cache_detach_matches(const Stylesheet *sheet,
                                       void *previous);
/* Font faces changed in place. Discard all sizing and ch-dependent styles,
   retain font-independent styles without walk-order eviction until end.
   Call end after either success or refusal; rollback must then reset cache. */
void layout_reuse_cache_begin_font_publication(LayoutReuseCache *cache);
void layout_reuse_cache_end_font_publication(LayoutReuseCache *cache);
/* Bind retained styles to one immutable stylesheet/font/viewport state.
   Image discovery uses the same binding before resolving nodes, allowing its
   complete document walk to seed the subsequent authoritative layout. */
/* The next prepare should hold about this many element styles: the walk
   about to start covers the document's elements, not only the evictions
   an earlier, shorter walk saw. */
void layout_reuse_cache_expect_elements(LayoutReuseCache *cache,
                                        size_t elements);
void layout_reuse_cache_prepare(LayoutReuseCache *cache,
                                const Stylesheet *sheet,
                                const FontSet *fonts,
                                const ImageResources *images,
                                int viewport_width);
/* Returns true on a retained hit. On a miss, resolves the canonical
   layout-safe style (including ch metrics and focus-neutral outlines), stores
   it when a cache is present, and always writes result. */
bool layout_reuse_cache_resolve_style(LayoutReuseCache *cache,
                                      const Stylesheet *sheet,
                                      const FontSet *fonts,
                                      lxb_dom_node_t *node,
                                      const ComputedStyle *parent,
                                      ComputedStyle *result);
/* Shared inheritance seed for the html/body root. Resource discovery must
   use the same seed when it hands computed styles to layout. */
ComputedStyle layout_initial_root_style(void);
/* Safe only while node and cached nodes belong to a live, non-destructively
   mutated DOM. Tree replacement/removal callers must reset the cache. */
void layout_reuse_cache_invalidate_node(LayoutReuseCache *cache,
                                        lxb_dom_node_t *node,
                                        bool text_or_structure_sensitive);
/* invalidate_node for a change a :has() rule may observe, named by the
   (possibly truncated, lower-case) attribute it wrote, or NULL when unknown:
   only :has() rules reading that attribute (or the pseudo-class it drives)
   move answers, and only at the anchors the change can reach. */
void layout_reuse_cache_invalidate_relational(
    LayoutReuseCache *cache, lxb_dom_node_t *node, const char *attribute,
    bool text_or_structure_sensitive);
/* Node retirement: once the runtime promises to call retire_subtree for
   every subtree it frees, removals, moves and innerHTML replacements no
   longer have to reset the cache. */
void layout_reuse_cache_enable_node_retirement(LayoutReuseCache *cache);
bool layout_reuse_cache_node_retirement(const LayoutReuseCache *cache);
/* Drops every entry naming a node inside `root` (inclusive) while those
   nodes are still valid. Structural effects on the surrounding tree are the
   caller's, through the ordinary scoped invalidation. */
void layout_reuse_cache_retire_subtree(LayoutReuseCache *cache,
                                       const lxb_dom_node_t *root);
/* The cache serves builds of a document a streaming parser is still
   adding to. `root` is the Document node, which outlives the cache: the
   record of what the parser had added is only ever reached from it. Each
   build first restyles what arrived since the previous one, as a script
   append after the last sibling would (styles, :has() answers,
   measurements); a change the parser makes anywhere else on the path to
   its current node (foster parenting, the adoption agency) restyles below
   it. False when the bounded record cannot be allocated: the cache must
   then not serve a later build of the growing document. */
bool layout_reuse_cache_follow_parser(LayoutReuseCache *cache,
                                      lxb_dom_node_t *root);
/* The parser's current node (document_parser_current_node), handed over
   just before a build of the growing document: that build records the path
   to it. Without one, the build records the document's last-child chain. */
void layout_reuse_cache_parser_at(LayoutReuseCache *cache,
                                  lxb_dom_node_t *current);
/* The parse finished: the next build (layout_reuse_cache_prepare), or
   style read before one, restyles what arrived since the last build, then
   the cache stops following. The work waits for that build because the
   commit often adds rules first, and a new sheet generation clears the
   styles it would have restyled. */
void layout_reuse_cache_settle_parser(LayoutReuseCache *cache);

/* What `command` draws: itself, or what it shows turned. */
const DrawCommand *layout_drawn_command(const LayoutDocument *layout,
                                        const DrawCommand *command);
/* Whether what a command names by slot is the same in both layouts. */
bool layout_command_looks_equal(const LayoutDocument *left,
                                const DrawCommand *command,
                                const LayoutDocument *right);
/* The tables that commands name by slot: gradients and turned commands. */
bool layout_gradients_equal(const LayoutDocument *left,
                            const LayoutDocument *right);

/* Geometry read proofs: whether the layout a script reads still holds after
   journaled writes, without a build. The cache vouches for the last build
   that stored every element style it resolved (LayoutDocument.reuse_serial,
   until an entry is lost other than by a proof). `begin` opens a proof for
   `layout` (false when the cache does not vouch for it); while it is open
   every entry the invalidations drop is kept as a row, and nothing new is
   stored. `finish` re-resolves the rows root first and holds when each
   either equals its row (same values, same parent), computes display:none
   both before and now, lies inside a display:none ancestor now, or left
   the document; equal rows go back into the cache. It always closes the
   proof; a failed one leaves the cache as invalidation alone would. */
typedef enum {
    LAYOUT_REUSE_PROOF_HOLDS = 0,
    LAYOUT_REUSE_PROOF_NOT_COVERED,
    LAYOUT_REUSE_PROOF_OVERFLOW,
    LAYOUT_REUSE_PROOF_RESET,
    LAYOUT_REUSE_PROOF_DIFFERS,
    LAYOUT_REUSE_PROOF_PSEUDO,
    LAYOUT_REUSE_PROOF_PATH
} LayoutReuseProofOutcome;
bool layout_reuse_proof_begin(LayoutReuseCache *cache,
                              const LayoutDocument *layout);
LayoutReuseProofOutcome layout_reuse_proof_finish(
    LayoutReuseCache *cache, const Stylesheet *sheet, const FontSet *fonts);
/* Whether the cache vouches for `layout` (a proof could begin). */
bool layout_reuse_proof_covers(const LayoutReuseCache *cache,
                               const LayoutDocument *layout);
/* Whether the open proof re-checks `node`'s own style and pseudo-elements
   (a row or held row names it). */
bool layout_reuse_proof_checks(const LayoutReuseCache *cache,
                               const lxb_dom_node_t *node);
/* Closes an open proof without verifying it (the caller refused it). */
void layout_reuse_proof_abort(LayoutReuseCache *cache);
/* Brackets a freed subtree's retirement: its entries are no loss. */
void layout_reuse_proof_retiring(LayoutReuseCache *cache, bool retiring);
/* `node` was inserted, removed or moved, or its child list changed, and
   every freed node already left the cache: invalidate the parent scope,
   plus the elements whose :has()-dependent matches the change can move. */
void layout_reuse_cache_invalidate_structure(LayoutReuseCache *cache,
                                             lxb_dom_node_t *node);
/* invalidate_structure for a change already classified against the
   sheet's :has() rules (stylesheet_tree_change_may_affect_has, or true
   when it could not be): a non-relational one skips the :has() walk. */
/* invalidate_children for `parent` whose last element child `removed`
   left: the remaining children keep their styles unless a test counting
   from the end can see them (the trailing keys); otherwise as
   invalidate_children. */
void layout_reuse_cache_invalidate_removed_last(LayoutReuseCache *cache,
                                                const Stylesheet *sheet,
                                                lxb_dom_node_t *parent,
                                                const lxb_dom_node_t *removed,
                                                bool relational);
/* invalidate_tree for `node` inserted this turn after every sibling that
   existed before it, when layout_insertion_reaches_siblings proved no
   sibling test can see it from one of those: they keep their styles. */
void layout_reuse_cache_invalidate_appended(LayoutReuseCache *cache,
                                            lxb_dom_node_t *node,
                                            bool relational);
/* invalidate_tree for `node` inserted from a detached tree under `parent`
   when later siblings exist: when no earlier sibling is reached by trailing
   structural tests (:last-child, :nth-last-child, :only-child), earlier
   siblings keep their styles and only `parent`, `node` and later siblings
   are invalidated. Falls back to invalidate_tree otherwise. */
void layout_reuse_cache_invalidate_inserted(LayoutReuseCache *cache,
                                            const Stylesheet *sheet,
                                            lxb_dom_node_t *node,
                                            bool relational);
void layout_reuse_cache_invalidate_tree(LayoutReuseCache *cache,
                                        lxb_dom_node_t *node, bool relational);
/* `parent`'s child list changed (`removed` left it, NULL when unknown or
   destroyed; or innerHTML replaced them) and every freed node already
   left the cache: invalidates the parent and its children (their
   descendants too when a sibling test reaches them, the parent's siblings
   when an :empty test can see it), plus, when `relational`, what the
   :has() rules can move. */
void layout_reuse_cache_invalidate_children(LayoutReuseCache *cache,
                                            lxb_dom_node_t *parent,
                                            const lxb_dom_node_t *removed,
                                            bool relational);
/* `node` (an element) was inserted under its parent this turn and renders
   nothing. Whether the insertion can still change a selector answer of an
   element that existed before it through a sibling-position test (only
   tests counting from the end of an earlier sibling, when every later
   element sibling satisfies `is_new`, i.e. was inserted this turn too;
   any positional or sibling test otherwise). The parent's :empty and
   :has() are the caller's. Uses the selector facts of `sheet`'s current
   build (the cache's, or remembered ones); true when there are none. */
bool layout_insertion_reaches_siblings(
    LayoutReuseCache *cache, const Stylesheet *sheet,
    const lxb_dom_node_t *node,
    bool (*is_new)(void *context, const lxb_dom_node_t *node),
    void *context);
/* A tree change at `node` (an inserted node, or the element whose
   children changed) that may be visible to :has() rules, with the
   journal's has_entries/serial for it: true when the sheet's :has() plan
   finds no element whose answer the change can move. */
bool layout_has_tree_change_inert(const Stylesheet *sheet,
                                  lxb_dom_node_t *node, uint64_t entries,
                                  uint32_t serial);
/* layout_has_tree_change_inert for a tree change under element `parent`
   (`subtree`: the inserted subtree in place, the removed one detached, or
   NULL for a text change or children whose keys are not at hand), first
   trying the plan-independent facts of `sheet`'s current build (the
   cache's, or remembered ones): no :has() argument can match an element
   that joined or left, and no argument the change's position can affect is
   anchored on `parent`, above it, or on an earlier sibling. Those hold even
   when the sheet has more :has() rules than the plan classifies. */
bool layout_tree_change_has_inert(
    LayoutReuseCache *cache, const Stylesheet *sheet,
    lxb_dom_node_t *subtree, lxb_dom_node_t *parent, uint64_t entries,
    uint32_t serial);
/* Mutation journal proved that this change cannot affect a :has() selector;
   invalidate the ordinary subtree/sizing scope without discarding the cache
   merely because unrelated relational rules exist elsewhere in the sheet. */
void layout_reuse_cache_invalidate_node_scoped(
    LayoutReuseCache *cache, lxb_dom_node_t *node,
    bool text_or_structure_sensitive);
/* `root` (detached) changed where no connected element could see it:
   drop the subtree's own styles, retained match lists and measurements,
   with no relational or structural invalidation outside it. */
void layout_reuse_cache_invalidate_detached(LayoutReuseCache *cache,
                                            lxb_dom_node_t *root);
/* A non-semantic attribute with no selector dependency preserves computed
   styles. Generated content may still read attr(), so measurements of this
   subtree and its ancestors must be invalidated. */
void layout_reuse_cache_invalidate_measurements(
    LayoutReuseCache *cache, lxb_dom_node_t *node);
/* Focus/focus-within can change styles on the focused node and any ancestor.
   Retain the cache allocation and dependency metadata, but discard entries
   whose focus-state assumptions are no longer valid. */
/* A journal that overflowed names subtrees holding the changes it could
   not record (ScriptMutationJournal overflow_roots): restyle each. */
void layout_reuse_cache_invalidate_overflow_root(LayoutReuseCache *cache,
                                                 lxb_dom_node_t *root);
/* A change at or below `node` inside a shadow tree: the host's light
   children, whose rendering depends on its slots, restyle. A no-op outside
   shadow trees. */
void layout_reuse_cache_invalidate_shadow_composition(
    LayoutReuseCache *cache, lxb_dom_node_t *node);
/* The :has() plan entries the structure changes invalidated next can
   move, as the journal's record summarizes them (ScriptMutationRecord
   has_entries, of plan build `serial`); UINT64_MAX restores "all". Only
   structural notes (insertions, removals, text) read it. */
void layout_reuse_cache_set_structure_filter(LayoutReuseCache *cache,
                                             uint64_t entries,
                                             uint32_t serial);
/* A write to an attribute of `node` that no :has() reads (`attribute`
   lowercased, possibly a journal's truncated prefix). */
void layout_reuse_cache_invalidate_own_attribute(
    LayoutReuseCache *cache, lxb_dom_node_t *node, const char *attribute);
/* A script write to `node`'s inline style: the whole style attribute
   (`property` NULL) or one declaration (`property` names it). `relational`
   is the journal's :has() classification of the write. */
void layout_reuse_cache_invalidate_inline_style(
    LayoutReuseCache *cache, lxb_dom_node_t *node, const char *property,
    bool relational);
void layout_reuse_cache_invalidate_focus(
    LayoutReuseCache *cache, lxb_dom_node_t *node);
/* The caller has just proved locality for both marker states against this
   same stylesheet and DOM. This still invalidates geometry and measurements. */
void layout_reuse_cache_invalidate_local_focus(
    LayoutReuseCache *cache, lxb_dom_node_t *node);
/* A paint-only focus skip moved focus onto or off this element without a
   relayout. Drops only its own retained style and matched-rule lists (its
   pseudo-elements' included), which were resolved in the other focus
   state, so a later relayout re-resolves it from the live marker. */
void layout_reuse_cache_forget_focus_state(
    LayoutReuseCache *cache, lxb_dom_node_t *node);
/* The checked state of the given checkboxes/radios changed (attribute and
   checkedness together). Drops the retained matched-rule lists of those
   controls and of every element a checked-state rule can select, plus all
   computed styles and measurements; resets when the sheet has :has() or
   too many state rules to track. */
void layout_reuse_cache_invalidate_checked(
    LayoutReuseCache *cache, lxb_dom_node_t *const *nodes, size_t count);
/* Whether some rule reads a control's value, `emptied` when the value became
   empty or stopped being so. True without a cache, which has not looked. */
bool layout_reuse_cache_reads_value(const LayoutReuseCache *cache,
                                    bool emptied);
/* Computed CSS is independent of decoded image resources. Preserve it when
   provisional layout hands off to an image-complete authoritative pass,
   while invalidating only intrinsic/table measurements whose subtrees gained
   an image. */
void layout_reuse_cache_update_images(LayoutReuseCache *cache,
                                      const ImageResources *images);
/* Complete paint geometry of a retained fixed inline mask. Requires an
   unchanged stylesheet generation; does not allocate or change its box. */
bool layout_bind_fixed_mask_image(const Stylesheet *sheet,
                                  DrawCommand *command,
                                  const ImageResource *image);
/* Whether `image`, now decoded, has exactly the natural size that the
   width and height attributes of `node` gave its ratio slot
   (LAYOUT_IMAGE_SLOT_RATIO): only then is the slot's box the box a layout
   with the image loaded gives. */
bool layout_ratio_image_matches(const Stylesheet *sheet,
                                lxb_dom_node_t *node,
                                const ImageResource *image);
/* Rebind image pointers retained by an already-committed display list after
   append-only growth moved the bounded ImageResources table. Capture the old
   numeric base before growth; no access to the retired allocation is needed.
   A rolled-back suffix is cleared, while prefix indices stay unchanged. */
size_t layout_rebind_image_resources(LayoutDocument *layout,
                                     uintptr_t previous_base,
                                     size_t previous_count,
                                     const ImageResources *images);
/* The same for images_evict_farthest, which keeps the table's allocation but
   renumbers its survivors. `remap` has `previous_count` entries. */
size_t layout_remap_image_resources(LayoutDocument *layout,
                                    const uint8_t *remap,
                                    size_t previous_count,
                                    const ImageResources *images);
/* Rebinds an unchanged stylesheet after transactional struct ownership
   moves. Content rebuilds must use the ordinary invalidation path. */
void layout_reuse_cache_rebind_stylesheet(
    LayoutReuseCache *cache, const Stylesheet *previous,
    const Stylesheet *replacement);
void layout_reuse_cache_stats(const LayoutReuseCache *cache,
                              LayoutReuseStats *stats);
bool layout_reuse_cache_can_reuse_mutations(const LayoutReuseCache *cache);
bool layout_build_viewport(LayoutDocument *layout, Budget *budget,
                           const PocDocument *document,
                           const Stylesheet *stylesheet,
                           const FontSet *fonts,
                           const ImageResources *images,
                           int css_viewport_width,
                           int css_viewport_height,
                           int device_width, int device_height);
bool layout_clone_visual(LayoutDocument *visual,
                         const LayoutDocument *source);
int layout_css_to_visual(const LayoutDocument *layout, int value);
int layout_visual_to_css(const LayoutDocument *layout, int value);
void layout_destroy(LayoutDocument *layout);
const LinkRegion *layout_link_at(const LayoutDocument *layout, int x, int y);
/* Deepest visible box, with its origin adjusted for ancestor scrolling. */
lxb_dom_node_t *layout_pointer_node_at(const LayoutDocument *layout, int x, int y,
                                       int *left, int *top);
const ControlRegion *layout_control_at(const LayoutDocument *layout,
                                       int x, int y);
/* An element whose parts take presses of their own: an inline <svg>, or an
   <img> with an image map. */
bool layout_node_has_shapes(const lxb_dom_node_t *node);
/* The <area> of IMAGE's map at a point of the layout, or NULL. */
lxb_dom_node_t *layout_map_area_at(const LayoutDocument *layout,
                                   const lxb_dom_node_t *image, int x, int y);
/* The part of NODE's picture at (X, Y) of its box that takes presses, or
   NULL: a shape of an inline <svg>, the <area> of an image map. NODE is a
   layout_node_has_shapes element. An <svg> is serialized and parsed for it. */
lxb_dom_node_t *images_shape_at(PocDocument *document,
                                Stylesheet *sheet,
                                const LayoutDocument *layout,
                                lxb_dom_node_t *node, int x, int y);
const LayoutNodeBox *layout_box_for_node(const LayoutDocument *layout,
                                         const lxb_dom_node_t *node);
/* Use the pre-transform layout coordinates and dimensions of a retained
   visual box. An ordinary (untransformed) box needs no side storage. */
void layout_box_untransformed(const LayoutDocument *layout,
                              const LayoutNodeBox *box, LayoutNodeBox *result);
const LayoutInlineFragment *layout_inline_fragment_first(
    const LayoutDocument *layout, const lxb_dom_node_t *node);
const LayoutInlineFragment *layout_inline_fragment_next(
    const LayoutDocument *layout, const LayoutInlineFragment *fragment);
/* The layout's inline fragments in the order they were recorded: index
   `at` of layout_inline_fragment_count. An element whose fragments were
   dropped at the table's limit leaves entries no lookup reaches; callers
   wanting only live ones check layout_inline_fragment_first. */
size_t layout_inline_fragment_count(const LayoutDocument *layout);
const LayoutInlineFragment *layout_inline_fragment_at(
    const LayoutDocument *layout, size_t at);
/* Every inline element of the layout has its fragments: none were dropped
   at the table's limit or for memory, and recording was on (a script realm
   holds the document). Only then does an element without fragments have no
   boxes. */
bool layout_inline_fragments_complete(const LayoutDocument *layout);
/* Whether `text` lies in the texts the layout itself keeps (generated
   content, list markers), rather than in the document. */
bool layout_owns_text(const LayoutDocument *layout, const char *text);
/* A layout's element boxes lent to image loading (images_set_layout_boxes):
   a view of a live layout, or the box array taken from one about to be
   released (a full rebuild releases its layout before it loads images). */
#define LAYOUT_IMAGE_BOXES_FLOATING_SPANS 8
struct ImageLayoutBoxes {
    const LayoutDocument *layout;
    LayoutNodeBox *taken;
    size_t taken_count;
    Budget *budget;
    int scale_numerator;
    int scale_denominator;
    /* The page's next layout decodes, before it is painted, what this load
       leaves for it (images_retarget_decode_awaiting): a WebP background
       with no known box keeps its encoded bytes until then instead of
       decoding at its source size. */
    bool decode_after_layout;
    /* Where the reader is when the boxes are of a live page (layout
       coordinates): a large SVG background whose every box is shown more
       than reader_near beyond [reader_top, reader_bottom) is not
       rasterized by this load (layout_image_box_far). */
    bool reader_known;
    int reader_top;
    int reader_bottom;
    int reader_near;
    /* Command spans of the viewport-fixed and sticky layers, kept with the
       boxes when their layout is released (past the last slot, the rest
       widen it), so such a box is never taken for a far one. */
    struct {
        size_t start;
        size_t end;
    } floating[LAYOUT_IMAGE_BOXES_FLOATING_SPANS];
    size_t floating_count;
};
void layout_lend_image_boxes(const LayoutDocument *layout,
                             ImageLayoutBoxes *boxes);
/* Only the CSS-to-device scale of `viewport`, no boxes: for loads whose
   targets carry their own areas (ImagePriorityTarget background_sized). */
void layout_lend_image_scale(const ViewportContext *viewport,
                             ImageLayoutBoxes *boxes);
/* Before `layout` is destroyed: keep the boxes a lend views (no copy). */
void layout_keep_image_boxes(LayoutDocument *layout, ImageLayoutBoxes *boxes);
void layout_release_image_boxes(ImageLayoutBoxes *boxes);
/* The border box (CSS pixels) of `node` in the lent boxes. */
bool layout_image_box_size(const ImageLayoutBoxes *boxes,
                           const lxb_dom_node_t *node, int *width,
                           int *height);
/* Whether the lent boxes know the reader and `node` has a box lying more
   than reader_near beyond the reader's viewport where it is shown: moved
   by the scroll containers around it, and only what their clips can show
   (widened by reader_near), so a box scrolled out of a scroller beside the
   reader is far and one a scroller shows is near. */
bool layout_image_box_far(const ImageLayoutBoxes *boxes,
                          const lxb_dom_node_t *node);
/* The device-pixel raster that paints a single-layer CSS background of
   source_width x source_height in an area of area_width x area_height CSS
   pixels, under the style's background-size (cover, contain, explicit or
   auto) and the layout's CSS-to-device scale: the size layout and paint
   draw one tile at. False when it cannot be decided. */
bool layout_background_raster_size(
    uint8_t fit, uint8_t size_flags, int size_width, int size_height,
    int area_width, int area_height, int scale_numerator,
    int scale_denominator, int source_width, int source_height,
    int *width, int *height);
/* The border box a style declares in pixels: a fixed width and height
   (reference is the percentage basis of calc() terms), with the padding
   and border inside them or none at all. False when layout alone decides
   it. A masked box waiting for its mask is not laid out, so this is the
   size its mask will paint in. */
bool layout_declared_box_size(const Stylesheet *sheet,
                              const ComputedStyle *style, int reference,
                              int *width, int *height);
/* The face a DRAW_TEXT command measures and paints with. Measurement and
   paint both resolve through here so they always agree on the face. */
const FontFace *draw_command_face(const LayoutDocument *layout,
                                  const DrawCommand *command);
size_t layout_text_cluster_length(const char *text, size_t available);
typedef struct {
    const FontFace *face;
    FontFamily metric_family;
    unsigned weight;        /* decoded CSS font-weight */
    bool bold_face;         /* the weight selects the bold face */
    bool synthetic_bold;    /* the face lacks the weight: embolden */
} DrawTextFace;
DrawTextFace draw_command_text_face(const LayoutDocument *layout,
                                    const DrawCommand *command);
/* Maximum byte count for the bounded case-transform scratch. */
#define LAYOUT_TEXT_TRANSFORM_LIMIT 511u
/* Logical edge from the start of a non-shaped text command. DOM ranges
   include trailing tracking; highlights stop at the command edge.
   Only exact edges may be retained across frames. */
int layout_text_prefix_width(const LayoutDocument *layout,
                             const DrawCommand *command, size_t bytes,
                             bool trailing, bool *exact);
/* Exact final column widths, if admitted by the bounded optional sidecar. */
size_t layout_grid_columns_for_node(const LayoutDocument *layout,
    const lxb_dom_node_t *node, const int **widths, unsigned *origin);
bool layout_focus_for_node(const LayoutDocument *layout,
                           const lxb_dom_node_t *node,
                           bool *control, size_t *index);
/*
 * Recolour a rounded border or its retained simple focus-shadow slot.
 * This is deliberately narrower than arbitrary paint mutation: callers must
 * first pass style_focus_change_classify(), and dry_run lets a multi-node
 * focus transition prove every patch before changing any command.
 */
bool layout_apply_focus_border_paint(
    LayoutDocument *layout, const Stylesheet *stylesheet,
    lxb_dom_node_t *node, const ComputedStyle *style, StyleFocusChange change, bool dry_run,
    int *left, int *top, int *right, int *bottom);
bool layout_apply_focus_pseudo_translation(
    LayoutDocument *layout, lxb_dom_node_t *node,
    const StyleFocusPseudoTranslation *translation, bool focused, bool dry_run,
    int *left, int *top, int *right, int *bottom);
bool layout_apply_focus_pseudo_visibility(
    LayoutDocument *layout, lxb_dom_node_t *node,
    const StyleFocusPseudoTranslation *change, bool focused, bool dry_run,
    int *left, int *top, int *right, int *bottom);
bool layout_apply_focus_underline(
    LayoutDocument *layout, lxb_dom_node_t *node, bool underline, bool dry_run,
    int *left, int *top, int *right, int *bottom);
/*
 * A COLOR_PAINT_ONLY focus change: recolour the retained text borrowed from
 * texts->texts and, when the background colour changed, the element's own
 * solid background fill, from `other` (the painted state) to `style`. Text
 * in the element's area that no listed node owns, or any command not
 * painted in either state's colour, refuses. dry_run proves the patch.
 * `runs` (optional) carries the dry run's owned text commands to the apply,
 * which then recolours them without scanning the display list again; the
 * caller passes it to the apply only when nothing but colours changed in
 * between.
 */
#define LAYOUT_FOCUS_COLOR_RUN_LIMIT 64u
typedef struct {
    uint32_t owned[LAYOUT_FOCUS_COLOR_RUN_LIMIT];
    uint32_t count;
    bool complete;  /* every owned command is listed */
} LayoutFocusColorRuns;
bool layout_apply_focus_color_paint(
    LayoutDocument *layout, lxb_dom_node_t *node,
    const ComputedStyle *style, const ComputedStyle *other,
    const StyleFocusColorTexts *texts, LayoutFocusColorRuns *runs,
    bool dry_run, int *left, int *top, int *right, int *bottom);
bool layout_scroll_node(LayoutDocument *layout, lxb_dom_node_t *node,
                        int scroll_x, int scroll_y);
void layout_resolve_sticky(LayoutDocument *layout, const Stylesheet *sheet);
bool layout_build_scroll_metadata(LayoutDocument *layout,
                                  const Stylesheet *stylesheet);
/* The pointer order of the unit that paints the node; 0 for the page's. */
unsigned layout_paint_order_of(const LayoutDocument *layout,
                               const lxb_dom_node_t *node);
/* Whether the node is in a fixed bar that scrolls with the page. */
bool layout_node_unpinned(const LayoutDocument *layout,
                          const lxb_dom_node_t *node);
int layout_sticky_offset(const LayoutDocument *layout, const StickyRange *range,
                         int viewport_scroll, int viewport_height);
int layout_sticky_offset_x(const LayoutDocument *layout,
                           const StickyRange *range);
/* The innermost sticky range that holds a command, or NULL. Its
   `outer_plus_one` leads to the ones around it. */
const StickyRange *layout_sticky_range_at(const LayoutDocument *layout,
                                          size_t command);
StickyMove layout_sticky_move(const LayoutDocument *layout, size_t command,
                              int viewport_scroll, int viewport_height);
/* Apply both sticky axes to a scrolled point or displacement. The
   scrollport clip itself stays in the ancestor's coordinates. */
void layout_apply_node_sticky(const LayoutDocument *layout,
                              const lxb_dom_node_t *node,
                              int viewport_scroll, int viewport_height,
                              int *x, int *y);
/* The scroll offsets a box can take. */
void layout_scroll_range(const LayoutNodeBox *box, int *minimum_x,
                         int *maximum_x, int *minimum_y, int *maximum_y);
/* Snaps node when it is a scroll container itself (CSS Scroll Snap 6.2). */
bool layout_scroll_node_snap(LayoutDocument *layout, lxb_dom_node_t *node);
/* The box a snapping container rests at, or NULL. */
const LayoutNodeBox *layout_scroll_snapped_box(const LayoutDocument *layout,
                                               const LayoutNodeBox *scroller);
/* Rests a snapping container at `target` again after a relayout. */
void layout_scroll_snap_to(LayoutDocument *layout, lxb_dom_node_t *scroller,
                           const lxb_dom_node_t *target);
/* Applies a delta to the deepest scroll container containing/focusing node,
   then chains through ancestors according to overscroll-behavior. */
bool layout_scroll_node_chain(LayoutDocument *layout, lxb_dom_node_t *node,
                              int delta_x, int delta_y,
                              int *remaining_x, int *remaining_y);
/* Snaps every affected axis of node's nearest scroll container after input
   settles. The candidate scan is capped by
   LAYOUT_SCROLL_SNAP_CANDIDATE_LIMIT. */
bool layout_scroll_node_settle(LayoutDocument *layout, lxb_dom_node_t *node);
bool layout_scroll_node_reveal(LayoutDocument *layout,
                               lxb_dom_node_t *node);
/* Scrolls the containers enclosing node, innermost first, until the given
   rect (node's laid-out geometry, before any scroll offset) is inside each
   one's scrollport, as scrollIntoView({block:"nearest"}) does. Containers
   node escapes as positioned content are left alone. */
bool layout_scroll_rect_reveal(LayoutDocument *layout, lxb_dom_node_t *node,
                               int x, int y, int width, int height);

/* Where a node's laid-out geometry is presented once the scroll containers
   around it have scrolled, matching paint: geometry retained for node (a
   link or control region, its node box) moves by (dx, dy), and what of it
   is visible lies inside the clip_* edges of every enclosing scroll
   container (on the axes clipped_x/clipped_y say are bounded), in the same
   document space as the moved geometry, before any position:fixed shift.
   Only scroll containers are counted, not every overflow clip. A scroll
   container node escapes as positioned content (its containing block lies
   above the container) neither moves nor clips it. */
typedef struct {
    int dx;
    int dy;
    int clip_left;
    int clip_top;
    int clip_right;
    int clip_bottom;
    bool clipped_x;
    bool clipped_y;
} LayoutScrollPlacement;
/* A per-pass snapshot of the scroll containers, so a caller placing many
   regions in one pass skips the ancestor walk for regions outside them. */
#define LAYOUT_SCROLL_PLACEMENT_INDEX_LIMIT 16u
typedef struct {
    const LayoutDocument *layout;
    size_t node_box_count;
    size_t count;
    bool complete;
    const lxb_dom_node_t *containers[LAYOUT_SCROLL_PLACEMENT_INDEX_LIMIT];
} LayoutScrollPlacementIndex;
void layout_scroll_placement_prepare(const LayoutDocument *layout,
                                     LayoutScrollPlacementIndex *index);
/* Directional focus needs only dx/dy, not enclosure or clipping. This
   index omits stationary containers. Rebuild after any scroll change. */
void layout_scroll_offsets_prepare(const LayoutDocument *layout,
                                   LayoutScrollPlacementIndex *index);
/* Whether any scroll container encloses node; false leaves an identity
   placement. index may be NULL or one prepared for this layout. With an
   offsets-only index only the resulting dx/dy are authoritative. */
bool layout_node_scroll_placement(const LayoutDocument *layout,
                                  const LayoutScrollPlacementIndex *index,
                                  const lxb_dom_node_t *node,
                                  LayoutScrollPlacement *placement);
/* Text can belong directly to a container, with no child layout box. */
bool layout_scroll_command_reveal(LayoutDocument *layout, size_t command,
                                  int x, int y, int width, int height);
bool layout_command_scroll_placement(const LayoutDocument *layout, size_t command,
                                     LayoutScrollPlacement *placement);
/* The same placement, but clipped by every overflow clip around node that
   it does not escape, scrolling or not (what paint clips it to). */
bool layout_node_overflow_placement(const LayoutDocument *layout,
                                    const lxb_dom_node_t *node,
                                    LayoutScrollPlacement *placement);
typedef struct {
    /* Fixed 1/64 px or 1/64 percentage points (top/right/bottom/left). */
    int values[4];
    unsigned percent_mask;
} LayoutObserverMargin;

bool layout_node_observer_placement(const LayoutDocument *layout,
                                    const lxb_dom_node_t *node,
                                    const lxb_dom_node_t *root,
                                    const LayoutObserverMargin *margin,
                                    LayoutScrollPlacement *placement);
LayoutCursor layout_cursor_for_node(const Stylesheet *stylesheet,
                                    lxb_dom_node_t *node);
LayoutScrollbarWidth layout_root_scrollbar_width(
    const LayoutDocument *layout, const Stylesheet *stylesheet);
void layout_transfer_scroll_state(const LayoutDocument *previous,
                                  LayoutDocument *replacement);
bool layout_positioned_command_escapes_clip(
    const LayoutDocument *layout, size_t command_index,
    const LayoutNodeBox *clip_box);
/* Stack-owned snapshot for one immutable layout/overflow preparation pass.
   Excess boxes use a grouped bitmap covering the whole layout. */
#define LAYOUT_POSITIONED_CLIP_INDEX_LIMIT 64u
typedef struct {
    const LayoutDocument *layout;
    size_t node_box_count;
    size_t count;
    size_t candidates_visited; /* trace-only hot-loop writes */
    /* Sorted indices when complete; otherwise each bit marks a group
       of 2^group_shift boxes containing at least one positioned box. */
    uint32_t boxes[LAYOUT_POSITIONED_CLIP_INDEX_LIMIT];
    /* Every command in [owner_command, owner_until) has the same candidates. */
    const LayoutNodeBox *command_owner;
    size_t owner_command;
    size_t owner_until;
    bool owner_ready;
    uint8_t group_shift;
    bool complete;
} LayoutPositionedClipIndex;
_Static_assert(sizeof(LayoutPositionedClipIndex) <= 320u,
               "positioned clip lookup must keep its bounded stack footprint");
void layout_positioned_clip_index_prepare(
    const LayoutDocument *layout, LayoutPositionedClipIndex *index);
bool layout_positioned_command_escapes_clip_indexed(
    const LayoutDocument *layout, size_t command_index,
    const LayoutNodeBox *clip_box, LayoutPositionedClipIndex *index);
int layout_node_box_clip_radius_code(
    const LayoutDocument *layout, const LayoutNodeBox *box);
int layout_node_box_effective_clip_radius_code(
    const LayoutDocument *layout, const LayoutNodeBox *box);
/* The outline a clip code names, or NULL when the code says it all. */
const struct ClipShapePolygon *layout_clip_polygon(
    const LayoutDocument *layout, int code);
bool layout_clip_polygons_equal(const LayoutDocument *a,
                                const LayoutDocument *b);

/* Settles a style's percentage margins against the containing width. */
void resolve_margin(const Stylesheet *sheet, ComputedStyle *style,
                    int containing_inline_width);

#endif
