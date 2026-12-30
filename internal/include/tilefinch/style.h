#ifndef TILEFINCH_STYLE_H
#define TILEFINCH_STYLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/document.h"
#include "tilefinch/viewport.h"

#define STYLE_BACKGROUND_SIZE_EXPLICIT  UINT8_C(1)
#define STYLE_BACKGROUND_WIDTH_PERCENT  UINT8_C(2)
#define STYLE_BACKGROUND_HEIGHT_PERCENT UINT8_C(4)
#define STYLE_BACKGROUND_WIDTH_AUTO     UINT8_C(8)
#define STYLE_BACKGROUND_HEIGHT_AUTO    UINT8_C(16)
#define STYLE_BACKGROUND_POSITION_PIXELS UINT8_C(32)
#define STYLE_BACKGROUND_NO_REPEAT_X    UINT8_C(64)
#define STYLE_BACKGROUND_NO_REPEAT_Y    UINT8_C(128)

/* A background size or position percentage may carry the pixels of a
   `calc(100% - 4px)`: such a pair is one 16-bit code from the base up. */
#define STYLE_PERCENT_OFFSET_BASE  0x1000
#define STYLE_PERCENT_OFFSET_LIMIT 280
#define STYLE_PERCENT_OFFSET_SPAN  (2 * STYLE_PERCENT_OFFSET_LIMIT + 1)

/* The percentage of a stored background size or position, and the pixels
   beside it. */
static inline int style_percent_offset_split(int value, int *offset)
{
    int code = (int) (uint16_t) value - STYLE_PERCENT_OFFSET_BASE;
    *offset = 0;
    if (code < 0 || code >= 101 * STYLE_PERCENT_OFFSET_SPAN) return value;
    *offset = code % STYLE_PERCENT_OFFSET_SPAN - STYLE_PERCENT_OFFSET_LIMIT;
    return code / STYLE_PERCENT_OFFSET_SPAN;
}
#include "tilefinch/font.h"

/* A ramp keeps up to this many stops; a longer one is sampled down to it. */
#define STYLE_GRADIENT_STOP_LIMIT 255u
/* StyleGradientStop.pixels of a stop placed between its neighbours when the
   ramp is painted. */
#define STYLE_GRADIENT_STOP_AUTO INT16_MIN
#define STYLE_GRADIENT_ANGLE_MASK UINT16_C(0x01ff)
#define STYLE_GRADIENT_CORNER UINT16_C(0x0200)
/* Around the center, from the angle in the low bits. */
#define STYLE_GRADIENT_CONIC UINT16_C(0x1000)
#define STYLE_GRADIENT_REPEATING UINT16_C(0x2000)
#define STYLE_GRADIENT_RADIAL_CIRCLE UINT16_C(0x4000)
#define STYLE_GRADIENT_RADIAL UINT16_C(0x8000)
/* StyleGradient.flags. */
#define STYLE_GRADIENT_EXTENT_MASK UINT8_C(0x03)
#define STYLE_GRADIENT_FARTHEST_CORNER UINT8_C(0)
#define STYLE_GRADIENT_CLOSEST_SIDE UINT8_C(1)
#define STYLE_GRADIENT_CLOSEST_CORNER UINT8_C(2)
#define STYLE_GRADIENT_FARTHEST_SIDE UINT8_C(3)
#define STYLE_GRADIENT_RADII UINT8_C(0x04)
#define STYLE_GRADIENT_PIXEL_STOPS UINT8_C(0x08)
/* A stop holds this for `currentcolor`. */
#define STYLE_GRADIENT_CURRENT_COLOR UINT8_C(0x10)
#define STYLE_GRADIENT_CURRENT_COLOR_ARGB UINT32_C(0x00010203)

/* The shadow rasteriser touches the box grown by the blur on every side, so
   only the blur is held to a drawing limit. A list keeps its topmost
   STYLE_PAINT_LIST_LIMIT layers. */
#define STYLE_BOX_SHADOW_BLUR_LIMIT 63
#define STYLE_PAINT_LIST_LIMIT 64u

/* blur packs two flag bits above its 0..STYLE_BOX_SHADOW_BLUR_LIMIT value. */
#define STYLE_BOX_SHADOW_BLUR_MASK UINT8_C(0x3f)
#define STYLE_BOX_SHADOW_CURRENT_COLOR UINT8_C(0x40)
#define STYLE_BOX_SHADOW_INSET UINT8_C(0x80)

/* Discriminants for the background-image union. */
#define STYLE_BACKGROUND_IMAGE_NONE UINT8_C(0)
#define STYLE_BACKGROUND_IMAGE_URL UINT8_C(1)
#define STYLE_BACKGROUND_IMAGE_GRADIENT UINT8_C(2)

#define STYLE_IMAGE_URL_CAPACITY 256
/* An address past STYLE_IMAGE_URL_CAPACITY (usually an icon's data: URL) is
   kept once, up to this length and within a sheet's allowance for them; the
   value naming it carries a short token in its place
   (style_shorten_image_urls), so the parsers' buffers stay small. */
#define STYLE_IMAGE_LONG_URL_CAPACITY (48u * 1024u)
#define STYLE_IMAGE_LONG_URL_BYTES (192u * 1024u)
#define STYLE_IMAGE_FULL_LENGTH_REFERENCES 128u
#define STYLE_IMAGE_REFERENCE_LIMIT 512u
#define STYLE_IMAGE_SOURCE_LIMIT 32
/* Rewriting/nesting scratch stays small, independently of the admission limit
   for ordinary selectors. Retained selectors charge only their actual bytes
   to the sheet arena; long :is()/ :where() lists need no larger stack buffer. */
#define STYLE_SELECTOR_CAPACITY 256
#define STYLE_FAST_KEY_CAPACITY 64
/* A cascade key holds a layer in one byte, whose last value is "none". */
#define STYLE_LAYER_LIMIT 254
#define STYLE_GENERATED_TEXT_CAPACITY 64
#define STYLE_DIAGNOSTIC_PROPERTY_CAPACITY 16
#define STYLE_DIAGNOSTIC_PROPERTY_NAME_CAPACITY 40
/* The page's memory bounds generated text; these stop a runaway page. Marks
   are named by a two-byte id into the same table. */
#define STYLE_GENERATED_TEXT_LIMIT 65535
#define STYLE_GENERATED_TEXT_LENGTH_LIMIT 32768
#define STYLE_WEB_FONT_NAME_CAPACITY 64
#define STYLE_WEB_FONT_SOURCE_LIMIT 2
#define STYLE_WEB_FONT_TOTAL_SOURCE_LIMIT \
    (TILEFINCH_WEB_FONT_FAMILY_LIMIT * TILEFINCH_WEB_FONT_WEIGHT_LIMIT \
     * STYLE_WEB_FONT_SOURCE_LIMIT)
#define STYLE_WEB_FONT_REFERRER_POLICY_CAPACITY 40

typedef struct {
    const char *reference;
    const char *source_base_url;
    /* NULL identifies an inline stylesheet, whose subresource policy remains
       the current document policy. External sources always expose a retained
       normalized value; an empty string is a known-empty policy. */
    const char *source_referrer_policy;
    unsigned family_slot;
    bool bold;
    uint8_t face_slot;
    uint16_t weight;
    /* How much of the document's text the source covers; higher first. */
    uint8_t text_priority;
    /* The font loader has asked for it. */
    bool tried;
    FontFaceAdjust adjust;
} StylesheetWebFontSource;

typedef struct {
    size_t declarations_discovered;
    size_t sources_selected;
    size_t unsupported_sources;
    size_t duplicate_sources;
    size_t skipped_family_limit;
    size_t skipped_source_limit;
} StylesheetWebFontStats;

/* Fixed pixel lengths remain their signed integer value.  Reference-dependent
   values use positive tags well outside the bounded layout coordinate range,
   so existing fixed-value storage stays four bytes per property. */
typedef int32_t StyleLength;
#define STYLE_LENGTH_NONE INT32_MAX
#define STYLE_LENGTH_MIN_CONTENT (INT32_MAX - 1)
#define STYLE_LENGTH_MAX_CONTENT (INT32_MAX - 2)
#define STYLE_LENGTH_FIT_CONTENT (INT32_MAX - 3)
/* `stretch`, until the cascade ends and it becomes a percentage. */
#define STYLE_LENGTH_STRETCH (INT32_MAX - 4)
#define STYLE_LENGTH_DIRECT_LIMIT INT32_C(1048575)

/* ComputedStyle.line_height: zero is the `normal` keyword, a negative value
   is a multiplier in thousandths awaiting the element's font size, and a
   positive value is device pixels. An authored zero (`0`, `0px`, `0%`) is a
   fourth case: it must serialize as `0px`, not `normal`, so it keeps this
   sentinel through the cascade and inheritance. Its glyph ink overflows a
   zero-height line box rather than advancing flow with normal metrics. */
#define STYLE_LINE_HEIGHT_ZERO INT32_MIN
#define STYLE_LINE_HEIGHT_INVALID (INT32_MIN + 1)
/* A percentage or em line height still to be resolved, in thousandths below
   this: its pixels inherit, where a plain number inherits as the number. */
#define STYLE_LINE_HEIGHT_RELATIVE (-0x1000000)

#define STYLE_INSET_TOP_PERCENT UINT8_C(1)
#define STYLE_INSET_RIGHT_PERCENT UINT8_C(2)
#define STYLE_INSET_BOTTOM_PERCENT UINT8_C(4)
#define STYLE_INSET_LEFT_PERCENT UINT8_C(8)

#define GRID_TRACK_AUTO UINT8_C(0)
/* Accessor returns a tagged hundredth-percent floor, or a fixed pixel floor. */
#define GRID_TRACK_PERCENT_MINIMUM UINT32_C(0x10000)
#define GRID_TRACK_FIXED UINT8_C(1)
#define GRID_TRACK_FLEX UINT8_C(2)
#define GRID_TRACK_PERCENT UINT8_C(3)
/* A percentage track, a percentage floor and a fit-content() cap hold
   hundredths of a percent (pixels for the cap); from here up they name a math
   program of the stylesheet instead, such as calc(50% - 8px). */
#define GRID_TRACK_PROGRAM_BASE UINT16_C(0xff00)
/*
 * GRID_TRACK_AUTO values retain the content-sizing function without adding
 * bytes to ComputedStyle. Zero remains the ordinary stretchable `auto`
 * track; the other forms are intrinsic and therefore do not participate in
 * justify-content:stretch. fit-content() uses the high bit plus a bounded
 * pixel cap.
 */
#define GRID_TRACK_AUTO_VALUE UINT16_C(0)
#define GRID_TRACK_MIN_CONTENT_VALUE UINT16_C(1)
#define GRID_TRACK_MAX_CONTENT_VALUE UINT16_C(2)
#define GRID_TRACK_FIT_CONTENT_FLAG UINT16_C(0x8000)
#define GRID_TRACK_FIT_CONTENT_MASK UINT16_C(0x7fff)
/* Explicit tracks per axis: as many as a 32-bit row of the placement bitmap
   holds, so that 24-column frameworks with edge tracks keep every one. The
   stylesheet track-template tables and the transient layout arrays scale
   with this bound, ComputedStyle does not. */
#define GRID_TRACK_REPEAT_LIMIT 31
/* Page-wide tables, grown as declarations need them and numbered from one in
   a byte. */
#define STYLE_GRID_AREA_TEMPLATE_LIMIT 255
#define STYLE_GRID_AREA_NAME_LIMIT 255
#define STYLE_GRID_AREA_NAME_CAPACITY 128
#define STYLE_GRID_AREA_ROW_LIMIT GRID_TRACK_REPEAT_LIMIT
#define STYLE_GRID_TRACK_TEMPLATE_LIMIT 1023
/* Distinct line names per stylesheet and names per line. Editorial grids
   name each line for several areas at once (Guardian's front sections use
   `[content-end title-end hide-end]` and ~20 names across their templates);
   a template over either bound is rejected whole. The name table lives only
   in grid-using stylesheets (StyleGridAreas). */
#define STYLE_GRID_LINE_NAME_LIMIT 255
#define STYLE_GRID_LINE_NAMES_PER_LINE 4

typedef uint8_t DisplayMode;
enum {
    DISPLAY_INLINE,
    DISPLAY_INLINE_BLOCK,
    DISPLAY_INLINE_FLEX,
    DISPLAY_INLINE_GRID,
    DISPLAY_BLOCK,
    DISPLAY_FLOW_ROOT,
    DISPLAY_FLEX,
    DISPLAY_GRID,
    DISPLAY_TABLE,
    DISPLAY_TABLE_ROW,
    DISPLAY_TABLE_CELL,
    DISPLAY_TABLE_ROW_GROUP,
    DISPLAY_TABLE_HEADER_GROUP,
    DISPLAY_TABLE_FOOTER_GROUP,
    DISPLAY_TABLE_COLUMN,
    DISPLAY_CONTENTS,
    DISPLAY_NONE
};

typedef uint8_t FlexDirection;
enum {
    FLEX_ROW,
    FLEX_ROW_REVERSE,
    FLEX_COLUMN,
    FLEX_COLUMN_REVERSE
};

typedef enum {
    ALIGN_START,
    ALIGN_CENTER,
    ALIGN_END,
    ALIGN_STRETCH,
    ALIGN_BASELINE
} AlignItems;

typedef uint8_t AlignSelf;
enum {
    ALIGN_SELF_AUTO,
    ALIGN_SELF_START,
    ALIGN_SELF_CENTER,
    ALIGN_SELF_END,
    ALIGN_SELF_STRETCH,
    ALIGN_SELF_BASELINE,
    ALIGN_SELF_ANCHOR_CENTER
};

typedef enum {
    STYLE_ANCHOR_SIDE_TOP = 0,
    STYLE_ANCHOR_SIDE_RIGHT,
    STYLE_ANCHOR_SIDE_BOTTOM,
    STYLE_ANCHOR_SIDE_LEFT,
    STYLE_ANCHOR_SIDE_INSIDE,
    STYLE_ANCHOR_SIDE_OUTSIDE,
    STYLE_ANCHOR_SIDE_START,
    STYLE_ANCHOR_SIDE_END,
    STYLE_ANCHOR_SIDE_SELF_START,
    STYLE_ANCHOR_SIDE_SELF_END,
    STYLE_ANCHOR_SIDE_CENTER,
    STYLE_ANCHOR_SIDE_PERCENT
} StyleAnchorSide;

typedef enum {
    STYLE_ANCHOR_SIZE_AUTO = 0,
    STYLE_ANCHOR_SIZE_WIDTH,
    STYLE_ANCHOR_SIZE_HEIGHT,
    STYLE_ANCHOR_SIZE_BLOCK,
    STYLE_ANCHOR_SIZE_INLINE,
    STYLE_ANCHOR_SIZE_SELF_BLOCK,
    STYLE_ANCHOR_SIZE_SELF_INLINE
} StyleAnchorSizeKind;

#define STYLE_ANCHOR_NAME_LIMIT 128u
#define STYLE_POSITION_TRY_LIMIT 32u

typedef struct StylePositionTryRule {
    const char *name;
    const char *declarations;
    uint32_t name_hash;
    uint16_t declarations_length;
    uint8_t name_length;
} StylePositionTryRule;

typedef uint8_t JustifyContent;
enum {
    JUSTIFY_START,
    JUSTIFY_CENTER,
    JUSTIFY_END,
    JUSTIFY_SPACE_BETWEEN,
    JUSTIFY_SPACE_AROUND,
    JUSTIFY_SPACE_EVENLY,
    JUSTIFY_STRETCH,
    /* JUSTIFY_START (0)
       is the initial "normal": flexbox packs both at the start, but a grid
       stretches its auto tracks for normal and must not for an explicit
       start. */
    JUSTIFY_START_EXPLICIT,
    JUSTIFY_END_LOGICAL,
    JUSTIFY_FLEX_START,
    JUSTIFY_LEFT,
    JUSTIFY_RIGHT,
    /* Lays out as JUSTIFY_CENTER; kept apart to serialize as written. */
    JUSTIFY_UNSAFE_CENTER,
    JUSTIFY_KEYWORD_COUNT,
    /* Set on a position written with `safe`: content that overflows is
       aligned to the start. Any other position lets it overflow the start
       edge too. */
    JUSTIFY_SAFE = 0x80,
    /* Set by style_align_content_in_axis on a reversed axis. */
    JUSTIFY_REVERSED = 0x40,
    JUSTIFY_FLAGS = JUSTIFY_SAFE | JUSTIFY_REVERSED
};
static inline JustifyContent style_align_content_in_axis(
    JustifyContent value, bool reversed)
{
    JustifyContent flags = (JustifyContent)
        ((value & JUSTIFY_SAFE) | (reversed ? JUSTIFY_REVERSED : 0));
    value &= (JustifyContent) ~JUSTIFY_FLAGS;
    if (value == JUSTIFY_START_EXPLICIT)
        value = reversed ? JUSTIFY_END : JUSTIFY_START;
    else if (value == JUSTIFY_END_LOGICAL)
        value = reversed ? JUSTIFY_START : JUSTIFY_END;
    else if (value == JUSTIFY_UNSAFE_CENTER) value = JUSTIFY_CENTER;
    return value | flags;
}
/* The alignment used once the free space is known, without flags. When the
   content overflows, `safe`, space-around and space-evenly fall back to the
   start of the writing mode, and space-between and stretch to the start of
   the axis. */
static inline JustifyContent style_align_content_for_space(
    JustifyContent value, int space)
{
    JustifyContent position = value & (JustifyContent) ~JUSTIFY_FLAGS;
    if (space >= 0) return position;
    if (position == JUSTIFY_SPACE_BETWEEN || position == JUSTIFY_STRETCH)
        return JUSTIFY_START;
    if ((value & JUSTIFY_SAFE) == 0 && position != JUSTIFY_SPACE_AROUND
        && position != JUSTIFY_SPACE_EVENLY) return position;
    return value & JUSTIFY_REVERSED ? JUSTIFY_END : JUSTIFY_START;
}

typedef uint8_t TextAlign;
enum {
    TEXT_ALIGN_START,
    TEXT_ALIGN_CENTER,
    TEXT_ALIGN_END,
    TEXT_ALIGN_LEFT,
    TEXT_ALIGN_RIGHT,
    /* Declared only: resolved against the parent when it is applied. */
    TEXT_ALIGN_MATCH_PARENT,
    TEXT_ALIGN_JUSTIFY,
    /* Declared only: a rule that sets text-align-last alone. */
    TEXT_ALIGN_UNSET,
    /* Flag on CENTER, LEFT or RIGHT: <center>, the HTML align attribute and
       the -webkit- keywords align block-level children too. Inherited with
       the alignment, but not by a table. */
    TEXT_ALIGN_BLOCKS = 8
};

/* Retained in one byte inside ComputedStyle.  The legacy `break-word`
   keyword is deliberately distinct from overflow-wrap: it creates
   emergency opportunities without changing min-content sizing. */
typedef uint8_t WordBreakMode;
enum {
    WORD_BREAK_NORMAL,
    WORD_BREAK_ALL,
    WORD_BREAK_KEEP_ALL,
    WORD_BREAK_LEGACY
};

#define STYLE_WORD_BREAK_MASK UINT8_C(0x03)
#define STYLE_HYPHENS_NONE UINT8_C(0x04)
#define STYLE_FONT_KERNING_NONE UINT8_C(0x08)
#define STYLE_TABULAR_NUMS UINT8_C(0x10)
#define STYLE_PROPORTIONAL_NUMS UINT8_C(0x20)

typedef uint8_t FloatMode;
enum {
    FLOAT_NONE,
    FLOAT_LEFT,
    FLOAT_RIGHT
};

typedef uint8_t ClearMode;
enum {
    CLEAR_NONE,
    CLEAR_LEFT,
    CLEAR_RIGHT,
    CLEAR_BOTH
};

/* Keep inherited wrapping state byte-sized: a C enum would normally occupy
   an int in every retained ComputedStyle. */
typedef uint8_t OverflowWrap;
enum {
    OVERFLOW_WRAP_NORMAL,
    OVERFLOW_WRAP_BREAK_WORD,
    OVERFLOW_WRAP_ANYWHERE
};

#define STYLE_OVERFLOW_WRAP_MASK UINT8_C(0x03)
#define STYLE_TEXT_WRAP_SHIFT 2
#define STYLE_TEXT_WRAP_MASK UINT8_C(0x0c)
#define STYLE_USER_SELECT_SHIFT 4
#define STYLE_USER_SELECT_MASK UINT8_C(0x30)
/* Declaration-only marker. It is consumed by apply_values() and is never
   retained in a resolved ComputedStyle. This lets line-clamp share the
   text-overflow cascade slot without an unrelated text-overflow rule
   resetting an authored clamp. */
#define STYLE_LINE_CLAMP_SPECIFIED UINT8_C(0x40)
#define STYLE_ISOLATION_ISOLATE UINT8_C(0x40)
#define STYLE_TEXT_OVERFLOW_ELLIPSIS UINT8_C(0x80)

typedef uint8_t StyleTextWrap;
enum {
    STYLE_TEXT_WRAP_NORMAL,
    STYLE_TEXT_WRAP_BALANCE,
    STYLE_TEXT_WRAP_PRETTY
};

typedef uint8_t StyleUserSelect;
enum {
    STYLE_USER_SELECT_AUTO,
    STYLE_USER_SELECT_TEXT,
    STYLE_USER_SELECT_NONE,
    STYLE_USER_SELECT_ALL
};

typedef uint8_t StyleTouchAction;
enum {
    STYLE_TOUCH_ACTION_AUTO,
    STYLE_TOUCH_ACTION_NONE,
    STYLE_TOUCH_ACTION_PAN_X,
    STYLE_TOUCH_ACTION_PAN_Y
};

typedef uint8_t StyleResize;
enum {
    STYLE_RESIZE_NONE,
    STYLE_RESIZE_BOTH,
    STYLE_RESIZE_HORIZONTAL,
    STYLE_RESIZE_VERTICAL
};

typedef enum {
    PSEUDO_NONE,
    PSEUDO_BEFORE,
    PSEUDO_AFTER,
    PSEUDO_PLACEHOLDER,
    PSEUDO_BACKDROP,
    PSEUDO_MARKER,
    PSEUDO_COUNT
} PseudoElement;

typedef uint8_t VerticalAlign;
enum {
    VERTICAL_BASELINE,
    VERTICAL_SUPER,
    VERTICAL_SUB,
    VERTICAL_MIDDLE,
    VERTICAL_TOP,
    VERTICAL_BOTTOM,
    /* Retained so CSSOM reports what was authored. Every layout consumer
       tests for the specific keywords above, so these two align as
       `baseline`, exactly as they did while they were stored as it. */
    VERTICAL_TEXT_TOP,
    VERTICAL_TEXT_BOTTOM,
    /* Raised off the baseline by `vertical_raise`. */
    VERTICAL_LENGTH
};

typedef uint8_t AppearanceMode;
enum {
    APPEARANCE_NONE,
    APPEARANCE_AUTO,
    APPEARANCE_BASE,
    APPEARANCE_BASE_SELECT,
    APPEARANCE_BUTTON,
    APPEARANCE_CHECKBOX,
    APPEARANCE_LISTBOX,
    APPEARANCE_MENULIST_BUTTON,
    APPEARANCE_METER,
    APPEARANCE_PROGRESS_BAR,
    APPEARANCE_RADIO,
    APPEARANCE_SEARCHFIELD,
    APPEARANCE_TEXTAREA,
    APPEARANCE_TEXTFIELD
};

/* Grid auto-flow consumes the two formerly reserved containing-block bits.
   justify-self shares the unused high nibble of the byte-sized appearance
   field.  Both keep the compact ComputedStyle envelope unchanged. */
#define STYLE_GRID_AUTO_FLOW_COLUMN UINT8_C(1)
#define STYLE_GRID_AUTO_FLOW_DENSE  UINT8_C(2)
#define STYLE_APPEARANCE_MASK       UINT8_C(0x0f)
#define STYLE_JUSTIFY_SELF_SHIFT    4
#define STYLE_JUSTIFY_SELF_MASK     UINT8_C(0x70)

typedef uint8_t TextTransformMode;
enum {
    TEXT_TRANSFORM_NONE,
    TEXT_TRANSFORM_UPPERCASE,
    TEXT_TRANSFORM_LOWERCASE,
    TEXT_TRANSFORM_CAPITALIZE,
    /* Only in declarations: application resolves it against the parent. */
    TEXT_TRANSFORM_INHERIT
};

typedef struct {
    int top;
    int right;
    int bottom;
    int left;
} StyleEdges;

/* A length of a gradient: a percentage of a reference only known when it is
   painted, plus pixels. */
typedef struct {
    int16_t percent_q6;
    int16_t pixels_q2;
} StyleGradientLength;

/* Colour and alpha share one word (0xAARRGGBB); a stop sits at `position`
   255ths of the gradient line plus `pixels` quarter pixels. */
typedef struct {
    uint32_t argb;
    int16_t position;
    int16_t pixels;
} StyleGradientStop;

/* A static colour ramp. `angle` stores CSS degrees in its low nine bits; the
   high bits distinguish radial/circular/conic/repeating ramps. The stops
   belong to the stylesheet that parsed the ramp, which holds one copy of
   equal lists, or to the layout that retains it. */
typedef struct {
    const StyleGradientStop *stops;
    /* Of a radial or conic ramp, zero otherwise. The center counts from the
       box's top left corner; the radii are set by STYLE_GRADIENT_RADII. */
    StyleGradientLength center[2];
    StyleGradientLength radius[2];
    uint16_t angle;
    uint8_t stop_count;
    uint8_t flags;
    /* What currentcolor is, once a layout knows. */
    uint32_t current;
} StyleGradient;

/* Shared by box-shadow and text-shadow. Text shadows keep spread at zero and
   never set the inset flag. */
typedef struct {
    uint32_t argb;
    int16_t offset_x;
    int16_t offset_y;
    int16_t spread;
    uint8_t blur;
    uint8_t reserved;
} StyleBoxShadow;

/* How a text line is drawn: the text-decoration-style keywords. */
enum {
    STYLE_TEXT_LINE_UNSET,
    STYLE_TEXT_LINE_SOLID,
    STYLE_TEXT_LINE_DOUBLE,
    STYLE_TEXT_LINE_DOTTED,
    STYLE_TEXT_LINE_DASHED,
    STYLE_TEXT_LINE_WAVY
};

/* The corners of a box in one word, in one of three forms.

   Plain: up to 32767 pixels, for four equal circles.

   Packed: four corners of seven bits, and above them the mask of those that
   were named (a longhand names one; the cascade merges them until all four
   are). A corner holds pixels up to STYLE_BORDER_RADIUS_PIXEL_LIMIT, then
   the percentages in style_radius.c, then the full round. The slot of a
   corner that is not named holds the second radius of one that is.

   Ellipse: from STYLE_BORDER_RADIUS_ELLIPSE up, two radii that some or all
   corners share, or the percentages of corners that fill every side. */
#define STYLE_BORDER_RADIUS_CORNER_MASK UINT32_C(0x7f)
#define STYLE_BORDER_RADIUS_PRESENT_SHIFT 28u
#define STYLE_BORDER_RADIUS_PRESENT_MASK UINT32_C(0xf0000000)
#define STYLE_BORDER_RADIUS_ELLIPSE UINT32_C(0x04000000)

#define STYLE_BORDER_RADIUS_PIXEL_LIMIT 103
#define STYLE_BORDER_RADIUS_FULL 127

/* Both radii of each corner, clockwise from the top left: pixels, or tenths
   of a percent of the box's own side as a negative. */
typedef struct {
    int16_t across[4];
    int16_t down[4];
} StyleCornerRadii;

static inline bool style_border_radius_value_is_percent(int value)
{
    return value > STYLE_BORDER_RADIUS_PIXEL_LIMIT
        && value < STYLE_BORDER_RADIUS_FULL;
}

static inline int style_border_radius_pixels(int64_t pixels)
{
    if (pixels <= 0) return 0;
    if (pixels <= STYLE_BORDER_RADIUS_PIXEL_LIMIT) return (int) pixels;
    return pixels < STYLE_BORDER_RADIUS_FULL
        ? STYLE_BORDER_RADIUS_PIXEL_LIMIT : STYLE_BORDER_RADIUS_FULL;
}

static inline bool style_border_radius_is_plain(int code)
{
    return (uint32_t) code < STYLE_BORDER_RADIUS_ELLIPSE;
}

static inline bool style_border_radius_is_packed(int code)
{
    return ((uint32_t) code & STYLE_BORDER_RADIUS_PRESENT_MASK) != 0;
}

static inline bool style_border_radius_is_ellipse(int code)
{
    return !style_border_radius_is_plain(code)
        && !style_border_radius_is_packed(code);
}

static inline unsigned style_border_radius_present(int code)
{
    return style_border_radius_is_packed(code)
        ? (unsigned) ((uint32_t) code >> STYLE_BORDER_RADIUS_PRESENT_SHIFT)
        : 15u;
}

static inline int style_border_radius_pack(
    int top_left, int top_right, int bottom_right, int bottom_left)
{
    int values[4] = {top_left, top_right, bottom_right, bottom_left};
    uint32_t packed = STYLE_BORDER_RADIUS_PRESENT_MASK;
    for (unsigned corner = 0; corner < 4; corner++) {
        int value = values[corner];
        if (value < 0) value = 0;
        if (value > 127) value = 127;
        packed |= (uint32_t) value << (corner * 7u);
    }
    return (int) packed;
}

void style_border_radius_read(int code, StyleCornerRadii *radii);
/* The word nearest to `radii`, of which the corners in `present` count. */
int style_border_radius_write(const StyleCornerRadii *radii, unsigned present);
/* One corner as a plain word's pixels or a packed corner value; the smaller
   radius of an ellipse. */
int style_border_radius_corner(int code, unsigned corner);
int style_border_radius_merge(int current, int incoming);
/* In pixels; a corner that needs its box for them counts as one. */
int style_border_radius_maximum(int code);
/* The pixels of a box's corners, fitted beside each other: the four radii
   across, then the four down. */
void style_border_radius_resolve_corners(int code, int width, int height,
                                         int radii[8]);
int style_border_radius_adjust(int code, int delta);
/* Grown by the CSS correction for an outset: sharp corners stay sharp. */
int style_border_radius_outset(int code, int outset, int edge_width,
                               int edge_height);
/* Rounded up. */
int style_border_radius_scale(int code, int numerator, int denominator);
/* The corners of the box after quarter turns clockwise, or after a flip
   left to right. */
int style_border_radius_turn(int code, unsigned quadrants, bool mirrored);

static inline int style_box_shadow_blur(const StyleBoxShadow *shadow)
{
    return shadow == NULL ? 0 : (shadow->blur & STYLE_BOX_SHADOW_BLUR_MASK);
}

static inline bool style_box_shadow_is_inset(const StyleBoxShadow *shadow)
{
    return shadow != NULL && (shadow->blur & STYLE_BOX_SHADOW_INSET) != 0;
}

static inline bool style_box_shadow_uses_current_color(
    const StyleBoxShadow *shadow)
{
    return shadow != NULL
           && (shadow->blur & STYLE_BOX_SHADOW_CURRENT_COLOR) != 0;
}

typedef struct StyleMathInstruction StyleMathInstruction;
typedef struct StyleMathProgram StyleMathProgram;

typedef enum {
    FONT_SIZE_UNIT_ABSOLUTE = 0,
    FONT_SIZE_UNIT_PERCENT,
    FONT_SIZE_UNIT_EM,
    FONT_SIZE_UNIT_REM
} FontSizeUnit;

typedef enum {
    LIST_STYLE_AUTO = 0,
    LIST_STYLE_NONE,
    LIST_STYLE_DISC,
    LIST_STYLE_CIRCLE,
    LIST_STYLE_SQUARE,
    LIST_STYLE_DECIMAL,
    LIST_STYLE_DECIMAL_LEADING_ZERO,
    LIST_STYLE_LOWER_ALPHA,
    LIST_STYLE_UPPER_ALPHA,
    LIST_STYLE_LOWER_ROMAN,
    LIST_STYLE_UPPER_ROMAN,
    LIST_STYLE_DISCLOSURE_CLOSED,
    LIST_STYLE_DISCLOSURE_OPEN,
    /* STYLE_MARK_LIST_TYPE holds a counter style's name, or a quote mark
       and the marker's text. */
    LIST_STYLE_NAMED
} ListStyleType;

/* What few boxes have beside their ComputedStyle (ComputedStyle.marks_id):
   a named list style, the marker's picture and the counter properties, each
   as "name value name value". A box's marks are one interned record. */
typedef enum {
    STYLE_MARK_LIST_TYPE = 0,
    STYLE_MARK_LIST_IMAGE,
    STYLE_MARK_COUNTER_RESET,
    STYLE_MARK_COUNTER_INCREMENT,
    STYLE_MARK_COUNTER_SET,
    STYLE_MARK_COUNT
} StyleMark;

#define WHITE_SPACE_NORMAL UINT8_C(0)
#define WHITE_SPACE_NOWRAP UINT8_C(1)
#define WHITE_SPACE_PRE UINT8_C(2)
#define WHITE_SPACE_PRE_WRAP UINT8_C(3)
#define WHITE_SPACE_PRE_LINE UINT8_C(4)
#define WHITE_SPACE_BREAK_SPACES UINT8_C(5)

#define STYLE_OBJECT_FIT_FILL UINT8_C(0)
#define STYLE_OBJECT_FIT_COVER UINT8_C(1)
#define STYLE_OBJECT_FIT_CONTAIN UINT8_C(2)
#define STYLE_OBJECT_FIT_NONE UINT8_C(7)
#define STYLE_OBJECT_FIT_SCALE_DOWN UINT8_C(8)
#define STYLE_OBJECT_POSITION_PERCENT_MASK UINT16_C(0x007f)
#define STYLE_OBJECT_POSITION_OFFSET_SHIFT 7u

static inline uint16_t style_object_position_encode(int percent, int offset)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    if (offset < -256) offset = -256;
    if (offset > 255) offset = 255;
    return (uint16_t) percent
        | (uint16_t) ((unsigned) offset & 0x1ffu)
          << STYLE_OBJECT_POSITION_OFFSET_SHIFT;
}

static inline int style_object_position_percent(uint16_t encoded)
{
    return encoded & STYLE_OBJECT_POSITION_PERCENT_MASK;
}

static inline int style_object_position_offset(uint16_t encoded)
{
    int value = (encoded >> STYLE_OBJECT_POSITION_OFFSET_SHIFT) & 0x1ff;
    return value >= 0x100 ? value - 0x200 : value;
}

typedef struct {
    DisplayMode display;
    uint32_t color;
    uint8_t color_alpha;
    uint32_t background;
    uint8_t background_alpha;
    /* Keep the unresolved currentColor identity through cascade/inheritance
       without growing this byte (or every cached style). */
    bool has_background : 1;
    bool background_current_color : 1;
    /* Which words has_layout_containment stands for, for getComputedStyle:
       0 for `content`, else 1 for layout and 2 for paint. Without it, 1 is
       style containment alone. */
    uint8_t contain_words : 2;
    /* Packed into the existing two-byte alignment hole.  This retains both
       the element's inherited underline offset and the offset belonging to
       an ancestor-originated decoration without growing ComputedStyle. */
    uint16_t text_decoration_state;
    /* background_image_kind distinguishes the common scalar URL from a
       gradient retained behind paint_stack_state. */
    const char *background_image;
    /* Grouped with the byte-sized background fields so the discriminant
       costs no padding of its own. */
    uint8_t background_image_kind;
    uint8_t background_fit;
    uint16_t background_width;
    uint16_t background_height;
    /* Percent of the paint area by default; device pixels (sprite-sheet
       crops such as background-position:0 -1323px) when
       STYLE_BACKGROUND_POSITION_PIXELS is set in background_size_flags. */
    int16_t background_position_x;
    int16_t background_position_y;
    uint8_t background_size_flags;
    uint8_t object_fit;
    int16_t font_scale;
    /* A unitless line-height inherits as the number, not the pixels it
       computed to (CSS 2.1 10.8.1): thousandths of the authored factor,
       zero for normal and length or percentage values. It shares the
       word font_scale (1-3) used to occupy alone. */
    uint16_t line_height_factor;
    int font_size;
    /* The used size is retained in 26.6 pixels without growing the PSP
       style record.  font_size_unit is nonzero only while a relative
       declaration is waiting for computed-value resolution. */
    uint8_t font_size_fraction;
    uint8_t font_size_unit;
    uint8_t root_font_size;
    uint8_t root_font_size_fraction;
    FontFamily font_family;
    uint16_t font_weight;
    uint8_t font_bold : 1;
    /* The size comes from a length, so the generic monospace family does not
       scale it. Inherits. */
    uint8_t font_size_absolute : 1;
    /* The family is `monospace` and nothing else. */
    uint8_t font_monospace : 1;
    /* caption-side, which inherits: 1 top, 2 bottom, 0 the initial top. */
    uint8_t caption_side : 2;
    /* text-align-last, which inherits: a TextAlign plus one, 0 auto. As a
       declaration MATCH_PARENT stands for auto. */
    uint8_t text_align_last : 3;
    bool font_italic : 1;
    /* CSSOM can recover the winning inline list without storing a string
       per style. The renderer only needs the selected face above. */
    bool font_family_inline : 1;
    VerticalAlign vertical_align;
    /* Signed 26.6 pixels. */
    int16_t word_spacing;
    /* Signed 26.6 pixels, for VERTICAL_LENGTH only. */
    int16_t vertical_raise;
    int line_height;
    StyleLength text_indent;
    TextAlign text_align;
    FloatMode float_mode;
    ClearMode clear_mode;
    /* Retaining the computed keyword costs the same byte as the former
       nowrap flag and lets CSSOM distinguish pre-wrap/pre-line correctly. */
    uint8_t white_space_mode;
    OverflowWrap overflow_wrap;
    WordBreakMode word_break_mode;
    /* Signed 26.6 pixels; replaces one byte and its alignment padding. */
    int16_t letter_spacing_fixed;
    StyleEdges margin;
    uint8_t margin_top_auto : 1;
    uint8_t margin_left_auto : 1;
    uint8_t margin_right_auto : 1;
    uint8_t margin_bottom_auto : 1;
    uint8_t margin_top_percent : 1;
    uint8_t margin_left_percent : 1;
    uint8_t margin_right_percent : 1;
    uint8_t margin_bottom_percent : 1;
    StyleEdges padding;
    StyleEdges border;
    uint32_t border_color;
    uint8_t border_alpha;
    /* -webkit-line-clamp is bounded to 31 lines and shares the otherwise
       unused byte beside border_alpha. */
    uint8_t line_clamp;
    /* Width/style/offset are packed into a two-byte visual word.  This lands
       in the existing alignment hole before border_radius. */
    uint16_t outline_state;
    int border_radius;
    int gap;
    int row_gap;
    /* The COMPUTED_GRID_* flags and automatic repetitions: packing them
       avoids growing every PSP ComputedStyle. */
    int grid_columns;
    FlexDirection flex_direction;
    bool flex_wrap : 1;
    bool flex_wrap_reverse : 1;
    /* The used color scheme, which inherits. */
    bool color_scheme_dark : 1;
    /* The one-based stylesheet id of grid-template-areas. */
    uint8_t grid_template_area;
    /* A five-bit integral length, a temporary em-unit bit, and a two-bit
       overflow visual-box selector. */
    uint8_t overflow_clip_margin;
    /* Bounded basic-shape clip-path state. */
    uint16_t clip_path_state;
    /* Six byte fields retain column/row placement: start line, end line
       and span for each axis (see COMPUTED_GRID_*_FIELD). Lines are signed
       bytes clamped to +/-COMPUTED_GRID_LINE_LIMIT, spans are clamped to
       COMPUTED_GRID_SPAN_LIMIT. The array fills the alignment hole that
       the three flex bytes above used to leave before flex_grow, so
       ComputedStyle does not grow. */
    uint8_t grid_placement[6];
    int flex_grow;
    int order;
    uint16_t flex_shrink;
    bool has_flex_basis;
    bool flex_basis_percent;
    int flex_basis;
    int flex_basis_offset;
    bool has_width;
    bool width_max_content;
    bool width_percent;
    bool min_width_auto;
    bool min_width_percent;
    bool max_width_percent;
    /* Uses padding before width; needed by column-flex automatic minima. */
    bool min_height_auto;
    int width;
    int width_offset;
    bool has_height;
    bool height_percent;
    bool min_height_percent;
    bool max_height_percent;
    int height;
    int aspect_width;
    int aspect_height;
    int min_width;
    int min_width_offset;
    int min_height;
    int max_width;
    int max_width_offset;
    int max_height;
    bool box_sizing_border_box;
    /* These two byte-sized container defaults replace the former four-byte
       AlignItems field, so Box Alignment's justify-items costs no retained
       per-node memory on PSP. */
    uint8_t align_items;
    uint8_t justify_items;
    AlignSelf align_self;
    JustifyContent align_content;
    JustifyContent justify_content;
    const char *mask_image;
    bool generated_content;
    bool table_layout_fixed;
    uint16_t generated_text_length;
    /* Authored outline colour uses the alignment slot before generated_text. */
    uint32_t outline_color;
    const char *generated_text;
    uint8_t generated_attr_length;
    uint8_t outline_alpha;
    /* One-based ID for uncommon per-side border colours. This consumes
       pointer-alignment padding before generated_attr. */
    uint8_t border_color_set;
    /* CSS content:url() replaces an element; shares generated_text storage
       and the alignment byte before generated_attr, not a new URL pointer. */
    bool generated_image;
    union {
        const char *generated_attr;
        /* A short UTF-8 scalar in an unmaterialized declaration. The
           generated_attr_length sentinel distinguishes it from attr(). */
        char generated_scalar[4];
    };
    bool has_top;
    bool has_right;
    bool has_bottom;
    bool has_left;
    int top;
    int right;
    int bottom;
    int left;
    uint8_t inset_percent_mask;
    uint16_t hidden : 1;
    uint16_t clip_rect_empty : 1;
    uint16_t out_of_flow : 1;
    uint16_t relative_position : 1;
    uint16_t sticky_position : 1;
    uint16_t fixed_position : 1;
    uint16_t overflow_x_scroll : 1;
    uint16_t overflow_y_scroll : 1;
    uint16_t overflow_x_clip_only : 1;
    uint16_t overflow_y_clip_only : 1;
    uint16_t has_z_index : 1;
    uint16_t visibility_hidden : 1;
    /* The element hosts a shadow root (it has a carrier child): its light
       children consult their slot (document_shadow_light_child_rendered). */
    uint16_t shadow_host : 1;
    /* Preserve the hidden keyword for CSSOM without enlarging the style. */
    uint16_t overflow_y_hidden : 1;
    /* tab-size: 0 is the initial value; see computed_style_tab_size(). */
    uint16_t tab_stop : 14;
    /* `clip` names an area with a size: layout reads the authored value. */
    uint16_t clip_rect : 1;
    /* One-based stylesheet track lists: the explicit tracks, and those that
       grid-auto-columns/rows repeat for implicit ones. */
    uint16_t grid_column_template;
    uint16_t grid_row_template;
    uint16_t grid_auto_column_template;
    uint16_t grid_auto_row_template;
    int z_index;
    uint8_t opacity;
    uint8_t has_transform : 1;
    uint8_t has_perspective : 1;
    uint8_t has_filter : 1;
    uint8_t has_layout_containment : 1;
    uint8_t will_change_transform : 1;
    uint8_t pointer_events_none : 1;
    uint8_t table_border_collapse : 1;
    /* display:list-item (the li default); the compact display enum folds it
       into DISPLAY_BLOCK, but only list items render markers. Uses the last
       free bit of this byte. */
    uint8_t list_item : 1;
    uint8_t containing_block_reserved : 2;
    /* This second bitfield byte already existed for grid-auto-flow.  The
       remaining six bits retain the bounded mobile interaction subset
       without growing every computed style on the PSP. */
    uint8_t individual_rotate_quadrants : 2;
    uint8_t resize_mode : 2;
    uint8_t touch_action : 2;
    uint8_t content_visibility : 2;
    /* In a declaration: pointer-events takes the parent's. In a computed
       style: the box is inert (computed_style_inert). */
    uint8_t pointer_events_inherit : 1;
    uint8_t has_anchor_name : 1;
    uint8_t has_anchor_positioned : 1;
    /* The box is mirrored left to right before its quarter turns. The second
       bit records that its transform shows its back; once resolved, that the
       boxes of its 3D scene start from there. */
    uint8_t transform_mirrored : 1;
    uint8_t transform_turned_over : 1;
    /* Nothing of the box or in it shows: a hidden back faces the reader, or
       the transform leaves no area. */
    uint8_t transform_hides : 1;
    /* Uniform CSS scale in Q2.14, reusing alignment padding before x/y. */
    uint16_t transform_scale_q14;
    bool transform_x_percent;
    bool transform_y_percent;
    int transform_x;
    int transform_y;
    /* Uses existing tail padding on 64-bit hosts and one byte on PSP. */
    AppearanceMode appearance;
    TextTransformMode text_transform;
    /* The low byte belongs to a one-based ID into the optional shared
       paint-stack table (its top bits are in filter_code). The high byte
       retains four two-bit border line styles without
       growing the PSP computed-style record. */
    uint16_t paint_stack_state;
    /* The low two bits top the paint-stack ID, bit 2 says that `filter`
       changes colors; bit 3 retains direction, bits 4..5
       retain writing-mode, bit 6 marks a layout-time `ch` re-resolution,
       and bit 7 retains overflow-x:hidden. */
    uint8_t filter_code;
    uint8_t list_style_type;
    /* One-based id of the box's StyleMark record; see style_mark(). */
    uint16_t marks_id;
    uint8_t list_style_inside : 1;
    uint8_t generated_expression : 1;
    /* contain: size, and inline-size: the content gives the box no size. */
    uint8_t contain_size : 1;
    uint8_t contain_inline_size : 1;
    uint8_t unicode_bidi : 3;
    /* Element scroll indicators overlay content on Tilefinch, so a stable
       gutter occupies no geometry while the computed keyword is retained. */
    uint8_t scrollbar_gutter_stable : 1;
    /* Layout only: this block is a flex or grid item, so its children's
       margins stay inside it. The display value stays the cascade's, which
       retained child styles are keyed by. */
    uint8_t margins_contained : 1;
    /* `field-sizing: content`: a form control is as large as its value. */
    uint8_t field_sizing_content : 1;
    /* Inherited `quotes: none`: <q> and open-quote make no marks. */
    uint8_t quotes_none : 1;
    /* `box-decoration-break: clone`: every line of an inline box has its
       edges on both sides. */
    uint8_t box_decoration_clone : 1;
    uint16_t object_position_x;
    uint16_t object_position_y;
} ComputedStyle;

_Static_assert(offsetof(ComputedStyle, margin)
                   - offsetof(ComputedStyle, letter_spacing_fixed)
                   == 2,
               "fractional tracking must reuse existing style alignment");

typedef uint8_t StyleUnicodeBidi;
enum {
    STYLE_UNICODE_BIDI_NORMAL = 0,
    STYLE_UNICODE_BIDI_EMBED,
    STYLE_UNICODE_BIDI_ISOLATE,
    STYLE_UNICODE_BIDI_OVERRIDE,
    STYLE_UNICODE_BIDI_ISOLATE_OVERRIDE,
    STYLE_UNICODE_BIDI_PLAINTEXT
};

static inline bool computed_style_bidi_override(const ComputedStyle *style)
{
    return style != NULL
        && (style->unicode_bidi == STYLE_UNICODE_BIDI_OVERRIDE
            || style->unicode_bidi == STYLE_UNICODE_BIDI_ISOLATE_OVERRIDE);
}

typedef uint8_t StyleContentVisibility;
enum {
    STYLE_CONTENT_VISIBILITY_VISIBLE = 0,
    STYLE_CONTENT_VISIBILITY_AUTO,
    STYLE_CONTENT_VISIBILITY_HIDDEN,
    /* Declaration-only marker, normalized to VISIBLE by apply_values(). */
    STYLE_CONTENT_VISIBILITY_EXPLICIT_VISIBLE
};

/* Nothing below the element is laid out, painted or fetched for painting. */
static inline bool computed_style_skips_content(const ComputedStyle *style)
{
    return style->content_visibility == STYLE_CONTENT_VISIBILITY_HIDDEN;
}

static inline bool computed_style_width_min_content(
    const ComputedStyle *style)
{
    return style != NULL && style->has_width
        && style->width == STYLE_LENGTH_MIN_CONTENT;
}

static inline bool computed_style_width_max_content(
    const ComputedStyle *style)
{
    return style != NULL && style->has_width
        && style->width == STYLE_LENGTH_MAX_CONTENT;
}

static inline bool computed_style_width_fit_content(
    const ComputedStyle *style)
{
    return style != NULL && style->has_width
        && style->width == STYLE_LENGTH_FIT_CONTENT;
}

/* How often repeat(auto-fill/auto-fit) repeats its tracks, once layout knows
   the space; zero counts as once. */
#define COMPUTED_GRID_REPEATS_MASK UINT32_C(0x0000001f)
#define COMPUTED_GRID_ROW_REPEATS_SHIFT 5u
#define COMPUTED_GRID_SUBGRID_COLUMNS UINT32_C(0x00004000)
#define COMPUTED_GRID_SUBGRID_ROWS UINT32_C(0x00008000)
#define COMPUTED_GRID_ROW_START_NAMED UINT32_C(0x04000000)
#define COMPUTED_GRID_ROW_END_NAMED UINT32_C(0x08000000)
#define COMPUTED_GRID_COLUMN_START_NAMED UINT32_C(0x10000000)
#define COMPUTED_GRID_COLUMN_END_NAMED UINT32_C(0x20000000)
#define COMPUTED_GRID_NAMED_LINE_MASK UINT32_C(0x3c000000)
#define COMPUTED_GRID_COLUMN_GAP_SPECIFIED UINT32_C(0x40000000)
#define COMPUTED_GRID_ROW_GAP_SPECIFIED UINT32_C(0x80000000)
/* A named grid-area reference stores its one-based id in the column-start
   byte and this marker in the row-span byte, which an ordinary span (at
   most COMPUTED_GRID_SPAN_LIMIT) never reaches. */
#define COMPUTED_GRID_NAMED_AREA_MARKER UINT8_C(0xff)

enum {
    /* Byte index of each placement component within grid_placement. */
    COMPUTED_GRID_COLUMN_START_FIELD = 0,
    COMPUTED_GRID_COLUMN_END_FIELD = 1,
    COMPUTED_GRID_COLUMN_SPAN_FIELD = 2,
    COMPUTED_GRID_ROW_START_FIELD = 3,
    COMPUTED_GRID_ROW_END_FIELD = 4,
    COMPUTED_GRID_ROW_SPAN_FIELD = 5,
    COMPUTED_GRID_PLACEMENT_FIELDS = 6,
    /* Encoded lines are signed bytes: 0 is auto, 1..127 are positive
       lines, and 128..255 are the negative lines -128..-1. Authored lines
       beyond +/-COMPUTED_GRID_LINE_LIMIT clamp to it; layout then clamps
       the resolved area into its own bounded track envelope. */
    COMPUTED_GRID_LINE_LIMIT = 127,
    COMPUTED_GRID_NEGATIVE_LINE_MIN = 128,
    COMPUTED_GRID_LINE_LAST = 255,
    COMPUTED_GRID_SPAN_LIMIT = 127
};

static inline unsigned computed_style_grid_repeats(
    const ComputedStyle *style, bool rows)
{
    return ((uint32_t) style->grid_columns
            >> (rows ? COMPUTED_GRID_ROW_REPEATS_SHIFT : 0u))
        & COMPUTED_GRID_REPEATS_MASK;
}

static inline void computed_style_set_grid_repeats(
    ComputedStyle *style, bool rows, unsigned count)
{
    unsigned shift = rows ? COMPUTED_GRID_ROW_REPEATS_SHIFT : 0u;
    style->grid_columns = (int) (
        ((uint32_t) style->grid_columns
         & ~(COMPUTED_GRID_REPEATS_MASK << shift))
        | ((count & COMPUTED_GRID_REPEATS_MASK) << shift));
}

static inline uint8_t computed_style_grid_template_area_id(
    const ComputedStyle *style)
{
    return style == NULL ? 0 : style->grid_template_area;
}

static inline void computed_style_set_grid_template_area_id(
    ComputedStyle *style, uint8_t id)
{
    if (style != NULL) style->grid_template_area = id;
}

static inline bool computed_style_grid_subgrid_columns(
    const ComputedStyle *style)
{
    return style != NULL
        && ((uint32_t) style->grid_columns
            & COMPUTED_GRID_SUBGRID_COLUMNS) != 0;
}

static inline bool computed_style_grid_subgrid_rows(
    const ComputedStyle *style)
{
    return style != NULL
        && ((uint32_t) style->grid_columns
            & COMPUTED_GRID_SUBGRID_ROWS) != 0;
}

static inline void computed_style_set_grid_subgrid_columns(
    ComputedStyle *style, bool enabled)
{
    if (style == NULL) return;
    uint32_t packed = (uint32_t) style->grid_columns;
    if (enabled) packed |= COMPUTED_GRID_SUBGRID_COLUMNS;
    else packed &= ~COMPUTED_GRID_SUBGRID_COLUMNS;
    style->grid_columns = (int) packed;
}

static inline void computed_style_set_grid_subgrid_rows(
    ComputedStyle *style, bool enabled)
{
    if (style == NULL) return;
    uint32_t packed = (uint32_t) style->grid_columns;
    if (enabled) packed |= COMPUTED_GRID_SUBGRID_ROWS;
    else packed &= ~COMPUTED_GRID_SUBGRID_ROWS;
    style->grid_columns = (int) packed;
}

static inline bool computed_style_grid_column_gap_specified(
    const ComputedStyle *style)
{
    return style != NULL
        && ((uint32_t) style->grid_columns
            & COMPUTED_GRID_COLUMN_GAP_SPECIFIED) != 0;
}

static inline bool computed_style_grid_row_gap_specified(
    const ComputedStyle *style)
{
    return style != NULL
        && ((uint32_t) style->grid_columns
            & COMPUTED_GRID_ROW_GAP_SPECIFIED) != 0;
}

static inline void computed_style_set_grid_column_gap_specified(
    ComputedStyle *style, bool specified)
{
    if (style == NULL) return;
    uint32_t packed = (uint32_t) style->grid_columns;
    if (specified) packed |= COMPUTED_GRID_COLUMN_GAP_SPECIFIED;
    else packed &= ~COMPUTED_GRID_COLUMN_GAP_SPECIFIED;
    style->grid_columns = (int) packed;
}

static inline void computed_style_set_grid_row_gap_specified(
    ComputedStyle *style, bool specified)
{
    if (style == NULL) return;
    uint32_t packed = (uint32_t) style->grid_columns;
    if (specified) packed |= COMPUTED_GRID_ROW_GAP_SPECIFIED;
    else packed &= ~COMPUTED_GRID_ROW_GAP_SPECIFIED;
    style->grid_columns = (int) packed;
}

static inline unsigned computed_style_grid_column_template_id(
    const ComputedStyle *style)
{
    return style == NULL ? 0 : style->grid_column_template;
}

static inline unsigned computed_style_grid_row_template_id(
    const ComputedStyle *style)
{
    return style == NULL ? 0 : style->grid_row_template;
}

static inline void computed_style_set_grid_column_template_id(
    ComputedStyle *style, unsigned id)
{
    if (style != NULL) style->grid_column_template = (uint16_t) id;
}

static inline void computed_style_set_grid_row_template_id(
    ComputedStyle *style, unsigned id)
{
    if (style != NULL) style->grid_row_template = (uint16_t) id;
}

static inline uint8_t computed_style_grid_line_name(
    const ComputedStyle *style, unsigned field, uint32_t named_flag)
{
    if (style == NULL || field >= COMPUTED_GRID_PLACEMENT_FIELDS
        || (((uint32_t) style->grid_columns & named_flag) == 0)) return 0;
    return style->grid_placement[field];
}

static inline void computed_style_set_grid_line_name(
    ComputedStyle *style, unsigned field,
    uint32_t named_flag, uint8_t id)
{
    if (style == NULL || field >= COMPUTED_GRID_PLACEMENT_FIELDS) return;
    if (id == 0) {
        style->grid_columns = (int) (
            (uint32_t) style->grid_columns & ~named_flag);
        return;
    }
    if (style->grid_placement[COMPUTED_GRID_ROW_SPAN_FIELD]
        == COMPUTED_GRID_NAMED_AREA_MARKER) {
        memset(style->grid_placement, 0, sizeof(style->grid_placement));
    }
    style->grid_placement[field] = id;
    uint32_t packed = (uint32_t) style->grid_columns;
    packed |= named_flag;
    style->grid_columns = (int) packed;
}

#define COMPUTED_GRID_LINE_NAME_ACCESSORS(                                  \
    axis, field, PLACEMENT_FIELD, NAMED_FLAG)                                \
    static inline uint8_t computed_style_grid_##axis##_##field##_name(       \
        const ComputedStyle *style)                                          \
    {                                                                        \
        return computed_style_grid_line_name(                                \
            style, PLACEMENT_FIELD, NAMED_FLAG);                             \
    }                                                                        \
    static inline void computed_style_set_grid_##axis##_##field##_name(      \
        ComputedStyle *style, uint8_t id)                                     \
    {                                                                        \
        computed_style_set_grid_line_name(                                   \
            style, PLACEMENT_FIELD, NAMED_FLAG, id);                         \
    }

COMPUTED_GRID_LINE_NAME_ACCESSORS(
    row, start, COMPUTED_GRID_ROW_START_FIELD,
    COMPUTED_GRID_ROW_START_NAMED)
COMPUTED_GRID_LINE_NAME_ACCESSORS(
    row, end, COMPUTED_GRID_ROW_END_FIELD,
    COMPUTED_GRID_ROW_END_NAMED)
COMPUTED_GRID_LINE_NAME_ACCESSORS(
    column, start, COMPUTED_GRID_COLUMN_START_FIELD,
    COMPUTED_GRID_COLUMN_START_NAMED)
COMPUTED_GRID_LINE_NAME_ACCESSORS(
    column, end, COMPUTED_GRID_COLUMN_END_FIELD,
    COMPUTED_GRID_COLUMN_END_NAMED)

#undef COMPUTED_GRID_LINE_NAME_ACCESSORS

#define STYLE_PAINT_ID_HIGH_MASK UINT8_C(0x03)
#define STYLE_FILTER_COLORS UINT8_C(0x04)
#define STYLE_DIRECTION_RTL UINT8_C(0x08)
#define STYLE_WRITING_MODE_SHIFT 4
#define STYLE_WRITING_MODE_MASK UINT8_C(0x30)
#define STYLE_FONT_CH_PENDING UINT8_C(0x40)
#define STYLE_OVERFLOW_X_HIDDEN UINT8_C(0x80)
#define STYLE_BACKGROUND_OVERLAY_MASK UINT16_C(0x00ff)
#define STYLE_BORDER_LINES_SHIFT 8

enum {
    STYLE_FILTER_NONE,
    STYLE_FILTER_GRAYSCALE,
    STYLE_FILTER_INVERT,
    STYLE_FILTER_SEPIA,
    STYLE_FILTER_BRIGHTNESS,
    STYLE_FILTER_CONTRAST,
    STYLE_FILTER_SATURATE,
    STYLE_FILTER_HUE_ROTATE,
    /* Only in a list of operations: the commands' opacity carries it. */
    STYLE_FILTER_OPACITY
};

/* One function of a filter list: its kind above a 12-bit amount, in 1/128
   (31.99 at most, which every kind has saturated by) or, for hue-rotate(),
   in degrees. A zero word ends a list; blur(), drop-shadow() and url() are
   not kept. */
#define STYLE_FILTER_OP_LIMIT 8u
#define STYLE_FILTER_OP_KIND_SHIFT 12
#define STYLE_FILTER_OP_AMOUNT_MASK 0x0fffu
#define STYLE_FILTER_OP_ONE 128u
static inline unsigned style_filter_op_kind(uint16_t op)
{
    return op >> STYLE_FILTER_OP_KIND_SHIFT;
}

static inline unsigned style_filter_op_amount(uint16_t op)
{
    return op & STYLE_FILTER_OP_AMOUNT_MASK;
}

/* Whether `op` leaves every color as it is. */
static inline bool style_filter_op_is_identity(uint16_t op)
{
    unsigned kind = style_filter_op_kind(op);
    unsigned amount = style_filter_op_amount(op);
    return kind == STYLE_FILTER_BRIGHTNESS || kind == STYLE_FILTER_CONTRAST
            || kind == STYLE_FILTER_SATURATE || kind == STYLE_FILTER_OPACITY
        ? amount == STYLE_FILTER_OP_ONE : amount == 0;
}

/* A tab stop is a length in pixels with the flag, else a number of spaces
   plus one. */
#define STYLE_TAB_STOP_LENGTH 0x2000u
#define STYLE_TAB_STOP_MAXIMUM 0x1ffeu

static inline unsigned computed_style_line_clamp(const ComputedStyle *style)
{
    return style == NULL ? 0u : style->line_clamp;
}

/* The value of tab-size, in pixels where *length is set and in spaces
   otherwise. */
static inline unsigned computed_style_tab_size(const ComputedStyle *style,
                                               bool *length)
{
    unsigned stop = style == NULL ? 0u : style->tab_stop;
    *length = (stop & STYLE_TAB_STOP_LENGTH) != 0;
    if (*length) return stop & ~STYLE_TAB_STOP_LENGTH;
    return stop == 0u ? 8u : stop - 1u;
}

static inline WordBreakMode computed_style_word_break(
    const ComputedStyle *style)
{
    return style == NULL ? WORD_BREAK_NORMAL
        : (WordBreakMode) (style->word_break_mode & STYLE_WORD_BREAK_MASK);
}

static inline bool computed_style_hyphens_none(const ComputedStyle *style)
{
    return style != NULL
        && (style->word_break_mode & STYLE_HYPHENS_NONE) != 0;
}

/* In an inert part of the page: no press, focus or find reaches it. */
static inline bool computed_style_inert(const ComputedStyle *style)
{
    return style->pointer_events_inherit;
}

static inline bool computed_style_kerning_none(const ComputedStyle *style)
{
    return style != NULL
        && (style->word_break_mode & STYLE_FONT_KERNING_NONE) != 0;
}

enum {
    STYLE_WRITING_HORIZONTAL_TB,
    STYLE_WRITING_VERTICAL_RL,
    STYLE_WRITING_VERTICAL_LR
};

static inline unsigned computed_style_writing_mode(
    const ComputedStyle *style)
{
    return style == NULL ? STYLE_WRITING_HORIZONTAL_TB
        : (style->filter_code & STYLE_WRITING_MODE_MASK)
          >> STYLE_WRITING_MODE_SHIFT;
}

static inline bool computed_style_direction_rtl(const ComputedStyle *style)
{
    return style != NULL && (style->filter_code & STYLE_DIRECTION_RTL) != 0;
}

/* The side `align` means in the direction of `style`. Justified text stands
   at the start. */
static inline TextAlign text_align_side(const ComputedStyle *style,
                                        TextAlign align)
{
    if (align == TEXT_ALIGN_START || align == TEXT_ALIGN_JUSTIFY) {
        return computed_style_direction_rtl(style)
            ? TEXT_ALIGN_RIGHT : TEXT_ALIGN_LEFT;
    }
    if (align == TEXT_ALIGN_END) {
        return computed_style_direction_rtl(style)
            ? TEXT_ALIGN_LEFT : TEXT_ALIGN_RIGHT;
    }
    return align & (TextAlign) ~TEXT_ALIGN_BLOCKS;
}

static inline TextAlign computed_style_used_text_align(
    const ComputedStyle *style)
{
    return style == NULL ? TEXT_ALIGN_LEFT
        : text_align_side(style, style->text_align);
}

typedef enum {
    STYLE_BORDER_TOP,
    STYLE_BORDER_RIGHT,
    STYLE_BORDER_BOTTOM,
    STYLE_BORDER_LEFT,
    STYLE_BORDER_SIDE_COUNT
} StyleBorderSide;

typedef enum {
    STYLE_BORDER_NONE,
    STYLE_BORDER_SOLID,
    STYLE_BORDER_DASHED,
    STYLE_BORDER_DOTTED,
    /* These take room as a solid line or, the last one, as none; the word
       itself is with the side colors (stylesheet_border_line). */
    STYLE_BORDER_DOUBLE,
    STYLE_BORDER_GROOVE,
    STYLE_BORDER_RIDGE,
    STYLE_BORDER_INSET,
    STYLE_BORDER_OUTSET,
    STYLE_BORDER_HIDDEN
} StyleBorderLine;

/* The four plain lines that a computed style tells apart. */
static inline unsigned style_border_line_plain(unsigned line)
{
    return line == STYLE_BORDER_HIDDEN ? STYLE_BORDER_NONE
        : line >= STYLE_BORDER_DOUBLE ? STYLE_BORDER_SOLID : line;
}

static inline unsigned computed_style_border_line(
    const ComputedStyle *style, StyleBorderSide side)
{
    if (style == NULL || side >= STYLE_BORDER_SIDE_COUNT) {
        return STYLE_BORDER_NONE;
    }
    return (unsigned) (
        (style->paint_stack_state
         >> (STYLE_BORDER_LINES_SHIFT + (unsigned) side * 2u)) & 3u);
}

static inline void computed_style_set_border_line(
    ComputedStyle *style, StyleBorderSide side, unsigned line)
{
    if (style == NULL || side >= STYLE_BORDER_SIDE_COUNT) return;
    unsigned shift = STYLE_BORDER_LINES_SHIFT + (unsigned) side * 2u;
    style->paint_stack_state = (uint16_t) (
        (style->paint_stack_state & ~(UINT16_C(3) << shift))
        | (((uint16_t) line & UINT16_C(3)) << shift));
}

static inline uint8_t computed_style_border_color_set(
    const ComputedStyle *style)
{
    return style == NULL ? 0u : style->border_color_set;
}

static inline uint16_t computed_style_paint_stack_id(
    const ComputedStyle *style)
{
    return style == NULL ? 0u
        : (uint16_t) ((style->paint_stack_state
                       & STYLE_BACKGROUND_OVERLAY_MASK)
                      | (style->filter_code & STYLE_PAINT_ID_HIGH_MASK) << 8);
}

static inline void computed_style_set_paint_stack_id(
    ComputedStyle *style, uint16_t one_based)
{
    if (style == NULL) return;
    style->paint_stack_state = (uint16_t) (
        (style->paint_stack_state
         & ~STYLE_BACKGROUND_OVERLAY_MASK)
        | (one_based & STYLE_BACKGROUND_OVERLAY_MASK));
    style->filter_code = (uint8_t) (
        (style->filter_code & ~STYLE_PAINT_ID_HIGH_MASK)
        | (one_based >> 8 & STYLE_PAINT_ID_HIGH_MASK));
}

static inline bool computed_style_overflow_x_hidden(
    const ComputedStyle *style)
{
    return style != NULL
        && (style->filter_code & STYLE_OVERFLOW_X_HIDDEN) != 0;
}

/* Whether `filter` changes any color; the paint stack holds its list. */
static inline bool computed_style_filters_colors(const ComputedStyle *style)
{
    return style != NULL && (style->filter_code & STYLE_FILTER_COLORS) != 0;
}

#define STYLE_OUTLINE_WIDTH_MASK UINT16_C(0x000f)
#define STYLE_OUTLINE_STYLE_SHIFT 4
#define STYLE_OUTLINE_STYLE_MASK UINT16_C(0x0030)
#define STYLE_OUTLINE_OFFSET_SHIFT 6
#define STYLE_OUTLINE_OFFSET_MASK UINT16_C(0x0fc0)
#define STYLE_OUTLINE_OFFSET_LIMIT 32
#define STYLE_OUTLINE_CURRENT_COLOR UINT16_C(0x1000)
/* Declaration-only markers let the packed width/style fields cascade as
   independent longhands without spending another property-mask word. They
   are never copied into the resolved ComputedStyle. */
#define STYLE_OUTLINE_DECL_WIDTH UINT16_C(0x2000)
#define STYLE_OUTLINE_DECL_STYLE UINT16_C(0x4000)

enum {
    STYLE_OUTLINE_NONE,
    STYLE_OUTLINE_SOLID,
    STYLE_OUTLINE_DASHED,
    STYLE_OUTLINE_DOTTED
};

static inline unsigned computed_style_outline_width(
    const ComputedStyle *style)
{
    return style == NULL ? 0u
        : style->outline_state & STYLE_OUTLINE_WIDTH_MASK;
}

static inline unsigned computed_style_outline_style(
    const ComputedStyle *style)
{
    return style == NULL ? STYLE_OUTLINE_NONE
        : (style->outline_state & STYLE_OUTLINE_STYLE_MASK)
          >> STYLE_OUTLINE_STYLE_SHIFT;
}

static inline int computed_style_outline_offset(const ComputedStyle *style)
{
    if (style == NULL) return 0;
    unsigned raw = (style->outline_state & STYLE_OUTLINE_OFFSET_MASK)
                   >> STYLE_OUTLINE_OFFSET_SHIFT;
    return raw >= 32u ? (int) raw - 64 : (int) raw;
}

#define STYLE_CLIP_PATH_TYPE_MASK UINT16_C(0x0003)
#define STYLE_CLIP_PATH_INSET_SHIFT 2
#define STYLE_CLIP_PATH_INSET_MASK UINT16_C(0x01fc)
#define STYLE_CLIP_PATH_INSET_PERCENT UINT16_C(0x0200)
#define STYLE_CLIP_PATH_RADIUS_SHIFT 10
#define STYLE_CLIP_PATH_RADIUS_MASK UINT16_C(0xfc00)

enum {
    STYLE_CLIP_PATH_NONE,
    STYLE_CLIP_PATH_INSET,
    STYLE_CLIP_PATH_CIRCLE,
    /* A shape these bits cannot hold: layout reads the authored value
       (clip_shape.h). */
    STYLE_CLIP_PATH_SHAPE
};

static inline unsigned computed_style_clip_path_type(
    const ComputedStyle *style)
{
    return style == NULL ? STYLE_CLIP_PATH_NONE
        : style->clip_path_state & STYLE_CLIP_PATH_TYPE_MASK;
}

static inline unsigned computed_style_clip_path_inset(
    const ComputedStyle *style)
{
    return style == NULL ? 0u
        : (style->clip_path_state & STYLE_CLIP_PATH_INSET_MASK)
          >> STYLE_CLIP_PATH_INSET_SHIFT;
}

static inline unsigned computed_style_clip_path_radius(
    const ComputedStyle *style)
{
    return style == NULL ? 0u
        : (style->clip_path_state & STYLE_CLIP_PATH_RADIUS_MASK)
          >> STYLE_CLIP_PATH_RADIUS_SHIFT;
}

static inline OverflowWrap computed_style_overflow_wrap(
    const ComputedStyle *style)
{
    return style == NULL ? OVERFLOW_WRAP_NORMAL
        : (OverflowWrap) (style->overflow_wrap & STYLE_OVERFLOW_WRAP_MASK);
}

static inline StyleTextWrap computed_style_text_wrap(
    const ComputedStyle *style)
{
    return style == NULL ? STYLE_TEXT_WRAP_NORMAL
        : (StyleTextWrap) ((style->overflow_wrap & STYLE_TEXT_WRAP_MASK)
                           >> STYLE_TEXT_WRAP_SHIFT);
}

static inline StyleUserSelect computed_style_user_select(
    const ComputedStyle *style)
{
    return style == NULL ? STYLE_USER_SELECT_AUTO
        : (StyleUserSelect) ((style->overflow_wrap & STYLE_USER_SELECT_MASK)
                             >> STYLE_USER_SELECT_SHIFT);
}

static inline bool computed_style_isolation_isolate(
    const ComputedStyle *style)
{
    return style != NULL
        && (style->overflow_wrap & STYLE_ISOLATION_ISOLATE) != 0;
}

static inline bool computed_style_text_overflow_ellipsis(
    const ComputedStyle *style)
{
    return style != NULL
        && (style->overflow_wrap & STYLE_TEXT_OVERFLOW_ELLIPSIS) != 0;
}

#define STYLE_OVERFLOW_CLIP_MARGIN_MASK UINT8_C(0x1f)
#define STYLE_OVERFLOW_CLIP_MARGIN_EM UINT8_C(0x20)
#define STYLE_OVERFLOW_CLIP_BOX_SHIFT 6
#define STYLE_OVERFLOW_CLIP_BOX_MASK UINT8_C(0xc0)

typedef enum {
    STYLE_OVERFLOW_CLIP_PADDING_BOX = 0,
    STYLE_OVERFLOW_CLIP_CONTENT_BOX = 1,
    STYLE_OVERFLOW_CLIP_BORDER_BOX = 2
} StyleOverflowClipBox;

static inline unsigned computed_style_overflow_clip_margin(
    const ComputedStyle *style)
{
    return style == NULL ? 0
        : style->overflow_clip_margin & STYLE_OVERFLOW_CLIP_MARGIN_MASK;
}

static inline StyleOverflowClipBox computed_style_overflow_clip_box(
    const ComputedStyle *style)
{
    return style == NULL ? STYLE_OVERFLOW_CLIP_PADDING_BOX
        : (StyleOverflowClipBox) (
            (style->overflow_clip_margin & STYLE_OVERFLOW_CLIP_BOX_MASK)
            >> STYLE_OVERFLOW_CLIP_BOX_SHIFT);
}

static inline bool computed_style_grid_auto_flow_column(
    const ComputedStyle *style)
{
    return style != NULL
        && (style->containing_block_reserved
            & STYLE_GRID_AUTO_FLOW_COLUMN) != 0;
}

static inline bool computed_style_grid_auto_flow_dense(
    const ComputedStyle *style)
{
    return style != NULL
        && (style->containing_block_reserved
            & STYLE_GRID_AUTO_FLOW_DENSE) != 0;
}

static inline AlignSelf computed_style_justify_self(
    const ComputedStyle *style)
{
    return style == NULL ? ALIGN_SELF_AUTO
        : (AlignSelf) ((style->appearance & STYLE_JUSTIFY_SELF_MASK)
                       >> STYLE_JUSTIFY_SELF_SHIFT);
}

static inline void computed_style_set_justify_self(
    ComputedStyle *style, AlignSelf value)
{
    if (style == NULL) return;
    style->appearance = (AppearanceMode) (
        (style->appearance & ~STYLE_JUSTIFY_SELF_MASK)
        | (((uint8_t) value << STYLE_JUSTIFY_SELF_SHIFT)
           & STYLE_JUSTIFY_SELF_MASK));
}

static inline bool computed_style_grid_area_is_named(
    const ComputedStyle *style)
{
    return style != NULL
        && style->grid_placement[COMPUTED_GRID_ROW_SPAN_FIELD]
           == COMPUTED_GRID_NAMED_AREA_MARKER;
}

static inline uint8_t computed_style_grid_named_area_id(
    const ComputedStyle *style)
{
    return computed_style_grid_area_is_named(style)
        ? style->grid_placement[COMPUTED_GRID_COLUMN_START_FIELD] : 0;
}

static inline void computed_style_set_grid_named_area_id(
    ComputedStyle *style, uint8_t id)
{
    if (style == NULL) return;
    memset(style->grid_placement, 0, sizeof(style->grid_placement));
    style->grid_columns = (int) (
        (uint32_t) style->grid_columns & ~COMPUTED_GRID_NAMED_LINE_MASK);
    if (id != 0) {
        style->grid_placement[COMPUTED_GRID_COLUMN_START_FIELD] = id;
        style->grid_placement[COMPUTED_GRID_ROW_SPAN_FIELD] =
            COMPUTED_GRID_NAMED_AREA_MARKER;
    }
}

static inline unsigned computed_style_encode_grid_line(int line)
{
    if (line < -COMPUTED_GRID_LINE_LIMIT) line = -COMPUTED_GRID_LINE_LIMIT;
    if (line < 0) return (unsigned) (256 + line);
    return line > COMPUTED_GRID_LINE_LIMIT
        ? (unsigned) COMPUTED_GRID_LINE_LIMIT : (unsigned) line;
}

static inline bool computed_style_grid_line_is_negative(unsigned line)
{
    return line >= COMPUTED_GRID_NEGATIVE_LINE_MIN;
}

static inline int computed_style_decode_grid_line(unsigned line)
{
    return computed_style_grid_line_is_negative(line)
        ? (int) line - 256 : (int) line;
}

static inline uint32_t computed_style_grid_placement_named_flag(
    unsigned field)
{
    switch (field) {
    case COMPUTED_GRID_ROW_START_FIELD: return COMPUTED_GRID_ROW_START_NAMED;
    case COMPUTED_GRID_ROW_END_FIELD: return COMPUTED_GRID_ROW_END_NAMED;
    case COMPUTED_GRID_COLUMN_START_FIELD:
        return COMPUTED_GRID_COLUMN_START_NAMED;
    case COMPUTED_GRID_COLUMN_END_FIELD:
        return COMPUTED_GRID_COLUMN_END_NAMED;
    default: return 0;
    }
}

uint8_t computed_style_grid_placement_value(const ComputedStyle *style,
                                            unsigned field);

void computed_style_set_grid_placement_value(ComputedStyle *style,
                                            unsigned field, unsigned value);

#define COMPUTED_GRID_PLACEMENT_ACCESSORS(axis, field, slot)                  \
    static inline uint8_t computed_style_grid_##axis##_##field(               \
        const ComputedStyle *style)                                            \
    {                                                                          \
        return computed_style_grid_placement_value(style, slot);               \
    }                                                                          \
    static inline void computed_style_set_grid_##axis##_##field(               \
        ComputedStyle *style, unsigned value)                                  \
    {                                                                          \
        computed_style_set_grid_placement_value(style, slot, value);           \
    }

COMPUTED_GRID_PLACEMENT_ACCESSORS(
    column, start, COMPUTED_GRID_COLUMN_START_FIELD)
COMPUTED_GRID_PLACEMENT_ACCESSORS(
    column, end, COMPUTED_GRID_COLUMN_END_FIELD)
COMPUTED_GRID_PLACEMENT_ACCESSORS(
    column, span, COMPUTED_GRID_COLUMN_SPAN_FIELD)
COMPUTED_GRID_PLACEMENT_ACCESSORS(
    row, start, COMPUTED_GRID_ROW_START_FIELD)
COMPUTED_GRID_PLACEMENT_ACCESSORS(
    row, end, COMPUTED_GRID_ROW_END_FIELD)
COMPUTED_GRID_PLACEMENT_ACCESSORS(
    row, span, COMPUTED_GRID_ROW_SPAN_FIELD)

#undef COMPUTED_GRID_PLACEMENT_ACCESSORS

/* Gaps reuse one signed integer. Non-negative values are fixed CSS pixels;
   a negative value losslessly retains an integral percentage as -(p + 1).
   This avoids growing every retained ComputedStyle for a relatively uncommon
   value while still resolving percentage column gaps against used width. */
static inline bool computed_style_gap_is_percent(int value)
{
    return value < 0;
}

static inline int computed_style_gap_percent(int value)
{
    return value < 0 ? -value - 1 : 0;
}

static inline int computed_style_resolve_gap(int value, int basis)
{
    if (value >= 0) return value;
    int percent = computed_style_gap_percent(value);
    return basis > 0 ? (int) ((int64_t) basis * percent / 100) : 0;
}

static inline unsigned computed_style_font_weight(const ComputedStyle *style)
{
    return style == NULL ? 400u : (style->font_weight != 0
        ? style->font_weight : (style->font_bold ? 700u : 400u));
}

/* whole * 64 + fraction (0..63) as 26.6 fixed point, saturated to int32.
   Kept in 32-bit arithmetic: |whole| below 2^25 cannot overflow. */
static inline int style_fixed_26_6(int whole, unsigned fraction)
{
    if (whole >= (1 << 25)) return INT32_MAX;
    if (whole < -(1 << 25)) return INT32_MIN;
    return whole * 64 + (int) fraction;
}

static inline int computed_style_font_size_fixed(const ComputedStyle *style)
{
    if (style == NULL) return 16 * 64;
    return style_fixed_26_6(style->font_size, style->font_size_fraction & 63u);
}

static inline int computed_style_root_font_size_fixed(
    const ComputedStyle *style)
{
    return style == NULL || style->root_font_size == 0 ? 16 * 64
           : (int) style->root_font_size * 64
             + (style->root_font_size_fraction & 63u);
}

typedef enum {
    SELECTOR_TAG,
    SELECTOR_CLASS,
    SELECTOR_ID,
    SELECTOR_ATTRIBUTE
} SelectorType;

/* One interned declaration block. Its parsed ComputedStyle is not stored
   inline: atomic-CSS bundles set one or two properties per block and a page
   applies only a fraction of its blocks, so a full ComputedStyle per block
   was mostly zero bytes that were never read. The values live as runs of
   nonzero 32-bit words in the stylesheet's declaration value pool and are
   decoded by stylesheet_declaration_values() into caller storage, exactly
   (bit for bit) as they were parsed. */
typedef struct {
    uint64_t mask;
    uint64_t mask_high;
    /* Properties explicitly set to the CSS-wide `inherit` keyword (S_*
       bits); resolution copies these from the parent's computed style
       after the declaration's concrete values apply. */
    uint64_t inherit_mask;
    char *deferred_declarations;
    size_t deferred_length;
    /* UINT32_MAX retains the exact declaration-string parser fallback.
       Otherwise this indexes the stylesheet's compact, order-preserving
       property/value program. */
    uint32_t deferred_program_offset;
    uint16_t deferred_program_count;
    uint16_t deferred_program_reserved;
    /* Byte span of the encoded values in Stylesheet.declaration_values. */
    uint32_t values_offset;
    uint16_t values_length;
    /* STYLE_DECLARATION_VALUES_* summaries of the encoded values, so the
       whole-sheet and per-pseudo scans need not decode every block. */
    uint16_t values_flags;
} StyleDeclaration;

/* StyleDeclaration.values_flags. */
#define STYLE_DECLARATION_VALUES_GENERATED_CONTENT UINT16_C(1)
#define STYLE_DECLARATION_VALUES_PAINT_STACK UINT16_C(2)
#define STYLE_DECLARATION_VALUES_GENERATED_ATTR UINT16_C(4)
/* Summary bits set by the single-pass lazy prescan so whole-sheet and
   per-pseudo filters never need to eagerly materialize unmatched rules. */
#define STYLE_DECLARATION_VALUES_PRESCANNED UINT16_C(8)
#define STYLE_DECLARATION_VALUES_MAY_DISCOVER UINT16_C(16)
#define STYLE_DECLARATION_VALUES_MAY_SVG_INHERIT UINT16_C(32)
#define STYLE_DECLARATION_VALUES_MAY_SVG_SIZE UINT16_C(64)
#define STYLE_DECLARATION_VALUES_MAY_CONTENT UINT16_C(128)
#define STYLE_DECLARATION_VALUES_MAY_ATTR UINT16_C(256)
#define STYLE_DECLARATION_VALUES_MAY_PSEUDO_IMAGE UINT16_C(512)
#define STYLE_DECLARATION_VALUES_DEFERRED_CONTENT UINT16_C(1024)
#define STYLE_DECLARATION_VALUES_DEFERRED_IMAGE UINT16_C(2048)
#define STYLE_DECLARATION_VALUES_HAS_IMAGE_URL UINT16_C(4096)
#define STYLE_DECLARATION_VALUES_MAY_BOX_SHADOW UINT16_C(8192)
/* The block declares an animation property: only elements such a rule
   reaches ask for their animations. */
#define STYLE_DECLARATION_VALUES_ANIMATION UINT16_C(16384)
/* The block declares a property that can show, hide, move or size a box
   (STYLE_PRESCAN_PROP_SHOWS): what a :hover or :active rule is kept for. */
#define STYLE_DECLARATION_VALUES_SHOWS UINT16_C(32768)
#define STYLE_DECLARATION_VALUES_PRESCAN_MASK \
    (STYLE_DECLARATION_VALUES_PRESCANNED \
     | STYLE_DECLARATION_VALUES_MAY_DISCOVER \
     | STYLE_DECLARATION_VALUES_MAY_SVG_INHERIT \
     | STYLE_DECLARATION_VALUES_MAY_SVG_SIZE \
     | STYLE_DECLARATION_VALUES_MAY_CONTENT \
     | STYLE_DECLARATION_VALUES_MAY_ATTR \
     | STYLE_DECLARATION_VALUES_MAY_PSEUDO_IMAGE \
     | STYLE_DECLARATION_VALUES_MAY_BOX_SHADOW \
     | STYLE_DECLARATION_VALUES_ANIMATION \
     | STYLE_DECLARATION_VALUES_SHOWS)

typedef struct {
    const char *selector;
    uint32_t declaration_index : 24;
    /* One-based, 0 outside @container. */
    uint32_t container_query : 8;
    unsigned specificity;
    unsigned order;
    /* One byte each for the rank and layer ID. UINT16_MAX is unlayered. */
    uint16_t layer;
    uint16_t selector_length;
    uint16_t fast_key_offset;
    uint16_t rightmost_compound_offset;
    uint8_t fast_key_length;
    uint8_t type : 2;
    uint8_t pseudo : 3;
    uint8_t origin : 3;
    /* Slot zero is the document/inline context. External stylesheets retain
       a compact source slot in the existing tail padding so declarations
       reparsed after var() substitution keep the consuming sheet's URL and
       Referrer-Policy without growing StyleRule. */
    uint8_t image_source_slot;
    bool has_fast_key : 1;
    bool important : 1;
    /* STYLE_SELECTOR_FACTS_* bits about the selector text, 0 until first
       asked for (style_rule_selector_facts). They move with the rule, so a
       rebuilt rule order or index rescans only rules added since. */
    uint8_t selector_facts : 6;
} StyleRule;

/* One @layer: its own name within the layer around it (arena text, NULL for
   an anonymous one), that layer's index or UINT8_MAX, and its place in the
   cascade. */
typedef struct {
    const char *name;
    uint16_t name_length;
    uint8_t parent;
    uint8_t rank;
} StyleLayer;

/* A custom property declared on :root, kept for var() lookups that have
   no element (parse-time resolution). Name and value are NUL-terminated
   text in the stylesheet's text arena, stable until it is destroyed. */
typedef struct {
    const char *name;
    const char *value;
    uint16_t value_length;
    uint8_t name_length;
} StyleVariable;

/* A custom property registered by @property (CSS Properties and Values
   API 1): what var() finds where no declaration reaches an element. Name
   and initial value are arena text; sorted by name hash. Only the
   registration's inheritance and initial value are honoured: values are
   not checked against its syntax. */
typedef struct {
    const char *name;
    /* NULL for the guaranteed-invalid initial value (syntax "*" without
       one). */
    const char *initial_value;
    uint32_t hash;
    uint16_t initial_length;
    uint8_t name_length;
    /* False: an element sees only its own declarations, never an
       ancestor's. */
    bool inherits : 1;
    bool length_syntax : 1;
    bool registered_by_api : 1;
    /* Registered by the STYLE_SOURCE_TABLES_LAST source. */
    bool last_source : 1;
} StyleRegisteredProperty;

/* Unique registrations kept per sheet, a stop for runaway pages: the table
   grows in the style budget. */
#define STYLE_REGISTERED_PROPERTY_LIMIT 8192u

/* Text limits of a StyleCustomRule, each including the terminating NUL. A
   longer selector, name or value is dropped (diagnostic_custom_property_
   drops). Values live in the stylesheet's text arena; the value limit is
   what a rule's 16-bit length holds. */
#define STYLE_CUSTOM_NAME_CAPACITY 128u
/* Decode an escaped custom-property identifier into caller-owned storage. */
bool style_decode_custom_name(const char *text, size_t length,
                              char output[STYLE_CUSTOM_NAME_CAPACITY]);
#define STYLE_CUSTOM_VALUE_CAPACITY 65536u
/* Custom-property values at least this long are "long": together with
   long transition values (STYLE_TRANSITION_SHORT_VALUE_CAPACITY) they may
   take at most STYLE_CUSTOM_LONG_VALUE_BYTES of one sheet's arena, a stop
   for runaway pages: a long declaration past that total is dropped like an
   oversized one. */
#define STYLE_CUSTOM_SHORT_VALUE_CAPACITY 96u
/* The value limit of a retained standard property (fill, cursor, the
   retained box shorthands, ...): only custom properties compose long
   values. A longer declaration is dropped. */
#define STYLE_RETAINED_VALUE_CAPACITY 96u
#define STYLE_CUSTOM_LONG_VALUE_BYTES (1024u * 1024u)
/* The buffer a property parser resolves an ordinary value into. The parsers
   of list values take longer ones from the style budget
   (style_resolve_text). */
#define STYLE_CUSTOM_RESOLVED_CAPACITY 512u

typedef struct {
    /* NUL-terminated text in the stylesheet's selector arena, stable until
       the sheet is destroyed. Most records are short atomic declarations,
       so fixed inline buffers were mostly unused bytes. */
    const char *selector;
    const char *name;
    const char *value;
    uint16_t selector_length;
    bool important : 1;
    /* As StyleRule.selector_facts, plus whether the structural bit is
       filled (style_custom_rule_structural). */
    uint8_t selector_facts : 7;
    uint8_t pseudo;
    /* One-based @container definition. */
    uint8_t container_query;
    /* Bytes after an allocation-free rightmost tag/class/id rejection key.
       Counting from the end supports long ancestor lists without enlarging
       this record. UINT8_MAX means no safe key. */
    uint8_t fast_key_suffix_bytes;
    /* Lengths of name, selector and fast key, so the per-node winner scan
       over these rules needs no strlen or identifier re-scan. The value is
       read only by the winner, as NUL-terminated text. */
    uint8_t name_length;
    uint8_t fast_key_length;
    unsigned origin;
    unsigned layer;
    unsigned specificity;
    unsigned order;
} StyleCustomRule;

/* Which transition or animation declaration a StyleTransitionRule retains;
   each group is its shorthand followed by its longhands. */
typedef enum {
    STYLE_TRANSITION_SHORTHAND,
    STYLE_TRANSITION_PROPERTY,
    STYLE_TRANSITION_DURATION,
    STYLE_TRANSITION_DELAY,
    STYLE_TRANSITION_TIMING,
    STYLE_ANIMATION_SHORTHAND,
    STYLE_ANIMATION_NAME,
    STYLE_ANIMATION_DURATION,
    STYLE_ANIMATION_DELAY,
    STYLE_ANIMATION_TIMING,
    STYLE_ANIMATION_ITERATIONS,
    STYLE_ANIMATION_DIRECTION,
    STYLE_ANIMATION_FILL,
    STYLE_ANIMATION_PLAY_STATE,
    STYLE_ANIMATION_TIMELINE,
    /* A @keyframes rule: the name in the selector's place, and the frames
       layout can show as its value (add_keyframes_rule). */
    STYLE_KEYFRAMES
} StyleTransitionKind;
#define STYLE_ANIMATION_LONGHANDS \
    ((unsigned) (STYLE_ANIMATION_TIMELINE - STYLE_ANIMATION_SHORTHAND))

#define STYLE_MOTION_KEYLESS UINT16_MAX
/* One authored transition or animation declaration, shorthand or longhand,
   or one @keyframes rule. The transition ones are retained only so
   getComputedStyle and the script transition lifecycle see the cascade. Selector and value text live in the
   stylesheet's selector arena, so a declaration costs this record plus its
   text rather than a StyleCustomRule's fixed buffers. */
typedef struct {
    const char *selector;
    const char *value;
    uint16_t selector_length;
    uint16_t value_length;
    uint8_t kind;
    uint8_t pseudo;
    uint8_t container_query;
    bool important;
    /* Conservative rightmost selector key, as for retained declarations.
       UINT8_MAX disables rejection for selectors without a safe key. */
    uint8_t fast_key_suffix_bytes;
    uint8_t fast_key_length;
    /* How far on the next motion rule is, or a step towards it; 0 for
       none (motion_rules_link). */
    uint16_t next_motion;
    /* The slot of a tag, class, id or attribute name every element the rule
       selects carries (stylesheet_custom_rule_gate_key), or
       STYLE_MOTION_KEYLESS. */
    uint16_t gate_slot;
    unsigned origin;
    unsigned layer;
    unsigned specificity;
    /* Rule order with the declaration's position in its block in the low
       eight bits, as for StyleCustomRule. */
    unsigned order;
} StyleTransitionRule;

#define STYLE_TRANSITION_LIST_LIMIT 8u
/* The longest serialized <easing-function>, with its NUL, that one timing
   item takes: a linear() of about 80 stops, which covers the generated
   spring and bounce curves pages use (tens of stops). A longer one is
   rejected rather than truncated, alike by transition-timing-function, CSS
   animations and Element.animate() (__tilefinchTimingFunction). */
#define STYLE_TIMING_FUNCTION_CAPACITY 1024u
/* The bytes all the serialized easings of one timing list share: room for
   two maximal linear() items, or eight of a quarter of that, beside the
   initial "ease" every list keeps at offset 0 (transition_initial). A list
   whose easings need more is rejected like an invalid one. */
#define STYLE_TIMING_LIST_TEXT_CAPACITY \
    (2u * STYLE_TIMING_FUNCTION_CAPACITY + (unsigned) sizeof("ease"))
/* The longest transition declaration value retained (longer ones are
   dropped as invalid); a value of STYLE_TRANSITION_SHORT_VALUE_CAPACITY
   bytes or more also draws on the sheet's long-value allowance
   (STYLE_CUSTOM_LONG_VALUE_BYTES). */
#define STYLE_TRANSITION_VALUE_CAPACITY 2048u
#define STYLE_TRANSITION_SHORT_VALUE_CAPACITY 256u

/* The computed transition longhands of one element. Lists keep their
   authored length up to STYLE_TRANSITION_LIST_LIMIT items; an element with
   nothing authored has the initial single item (all 0s ease 0s). Built on
   demand (getComputedStyle, the transition watcher), never stored per
   element: ComputedStyle holds no transition state. Timing item i is the
   string at timing_text + timing_offsets[i] (style_transition_timing), so a
   list of keywords takes a few bytes and only a long linear() takes more. */
typedef struct {
    uint8_t property_count;
    uint8_t duration_count;
    uint8_t delay_count;
    uint8_t timing_count;
    char properties[STYLE_TRANSITION_LIST_LIMIT][40];
    double duration_ms[STYLE_TRANSITION_LIST_LIMIT];
    double delay_ms[STYLE_TRANSITION_LIST_LIMIT];
    uint16_t timing_offsets[STYLE_TRANSITION_LIST_LIMIT];
    /* Bytes of timing_text in use; the rest is never read. */
    uint16_t timing_text_used;
    char timing_text[STYLE_TIMING_LIST_TEXT_CAPACITY];
} StyleTransitionComputed;

/* Timing item `index` of `transition`, serialized. */
static inline const char *style_transition_timing(
    const StyleTransitionComputed *transition, size_t index)
{
    return transition->timing_text + transition->timing_offsets[index];
}

typedef struct {
    char name[STYLE_DIAGNOSTIC_PROPERTY_NAME_CAPACITY];
    uint32_t count;
} StyleDiagnosticProperty;

typedef struct StyleRuleIndexBucket StyleRuleIndexBucket;
typedef struct StyleRuleFilter StyleRuleFilter;
typedef struct StyleCustomRuleIndexEntry StyleCustomRuleIndexEntry;
typedef struct StyleSelectorInstruction StyleSelectorInstruction;
typedef struct StyleDeferredInstruction StyleDeferredInstruction;
typedef struct StyleRevertRuleMask StyleRevertRuleMask;
typedef struct StyleTextChunk StyleTextChunk;
typedef struct StyleWebFonts StyleWebFonts;
typedef struct StyleResolveScratch StyleResolveScratch;
typedef struct StyleImageSources StyleImageSources;
typedef struct StyleGridAreas StyleGridAreas;
typedef struct StyleGridTrackStorage StyleGridTrackStorage;
typedef struct StyleConditionalQueries StyleConditionalQueries;
typedef struct StylePaintStorage StylePaintStorage;

typedef struct {
    uint32_t colors[STYLE_BORDER_SIDE_COUNT];
    uint8_t alphas[STYLE_BORDER_SIDE_COUNT];
    /* StyleBorderLine of a side whose line is not a plain one, else 0. */
    uint8_t lines[STYLE_BORDER_SIDE_COUNT];
} StyleBorderColors;

#define STYLE_RELATIVE_SELECTOR_CACHE_CAPACITY 8u

/* Selector-list arguments of :is(), :where(), :not() and the nth
   "of S" filters, prepared once per sheet build: each option's span, the
   offset of its rightmost compound and the fast key that compound needs.
   Shared by identical argument text. Only the sheet's selector arena
   supplies retained keys, valid for the current build generation. */
#define STYLE_FUNCTIONAL_ARGUMENT_CAPACITY 64u
#define STYLE_FUNCTIONAL_OPTION_CAPACITY 256u
typedef struct {
    uint16_t offset;
    uint16_t length;
    uint16_t rightmost;
    uint16_t key_offset;
    uint8_t key_length;
    uint8_t key_type;
} StyleFunctionalOption;

typedef struct {
    const char *text;
    uint16_t length;
    uint16_t first_option;
    uint8_t option_count;
    uint8_t state;
} StyleFunctionalArgument;

typedef struct {
    const char *text;
    lxb_dom_node_t *anchor;
    const lxb_dom_node_t *scope;
    uint32_t epoch;
    uint32_t hash;
    uint16_t length;
    uint8_t functional_depth;
    bool matched;
    /* A radio group's: it must have a checked member and has none. */
    bool group_missing;
} StyleRelativeSelectorCacheEntry;

#define STYLE_HAS_ATTRIBUTE_MEMO_NAME 40u
#define STYLE_HAS_ATTRIBUTE_MEMO_SLOTS 16u
/* Per-source parse policy. All zero (the default) admits every rule.
   Resource ingestion keeps a
   bounded head and tail from very large sheets, then spends the middle
   allowance on selectors whose simple class/ID tokens occur in the
   current DOM. The Bloom index can only admit false positives; it never
   drops a present token. */
typedef struct {
    size_t rule_limit_end;
    size_t rule_head_limit_end;
    size_t rule_secondary_limit_end;
    size_t rule_relevant_limit_end;
    const uint32_t *rule_priority_token_bloom;
    size_t rule_priority_token_bloom_words;
    const uint32_t *rule_token_bloom;
    size_t rule_token_bloom_words;
    uint32_t *rule_dropped_token_bloom;
    size_t rule_dropped_token_bloom_words;
    bool *rule_dropped_by_ceiling;
    const char *rule_tail_begin;
} StyleSourceOptions;

/* True when any admission-window field is set. */
static inline bool style_source_options_active(
    const StyleSourceOptions *options)
{
    return options != NULL
        && (options->rule_limit_end != 0
            || options->rule_head_limit_end != 0
            || options->rule_secondary_limit_end != 0
            || options->rule_relevant_limit_end != 0
            || options->rule_priority_token_bloom != NULL
            || options->rule_priority_token_bloom_words != 0
            || options->rule_token_bloom != NULL
            || options->rule_token_bloom_words != 0
            || options->rule_tail_begin != NULL);
}

/* Where adopted (constructed) and shadow-tree style sources apply: the
   state of src/style_scopes.c, kept in Stylesheet.scopes. */
typedef struct StyleScopes {
    /* The adopted (constructed) sheets ingested after the document's own
       sources (document_adopted_sheets_active), always the tail of
       style_source_nodes: how many, and the document_adopted_tier_hash fold
       of each with the text revision it was parsed at. */
    uint8_t adopted_source_count;
    /* Exclusive end of the adopted tail. Later native/user declarations
       have no source node and must not inherit the last source's scope. */
    unsigned adopted_rule_order_end;
    uint64_t adopted_sources_signature;
    /* Where those sources' rules apply (stylesheet_set_adopted_scopes);
       bit i is the i-th adopted source. One the document adopts applies to
       every element, as Tilefinch's cascade is document-wide. One that only
       shadow roots adopt applies only to elements inside an adopting root's
       carrier, as shadow encapsulation confines it in browsers: a
       component's sheet does not restyle the rest of the page. */
    uint64_t adopted_shadow_only_mask;
    /* Allocation-free document scope/order survives root-table refusal. */
    uint64_t adopted_document_mask;
    uint8_t adopted_document_order[64];
    struct StyleAdoptedScopeRoot *adopted_scope_roots;
    /* Up to DOCUMENT_ADOPTION_ROOT_LIMIT (2048) roots: a byte would wrap
       a full table to zero (asserted in style_scopes.c). */
    uint16_t adopted_scope_root_count;
    /* A refused scope update must never turn confined rules global. */
    bool adopted_scopes_failed;
    bool adopted_order_varies;
    /* Cascade-order ranges of the <style> elements inside shadow-root
       carriers, ascending: their rules apply only within that shadow tree
       (and to its host through :host, its assigned light children through
       ::slotted), as shadow encapsulation confines them. Allocated only on
       pages with such styles; bounded by STYLE_SHADOW_SCOPE_LIMIT. A shadow
       style whose scope cannot be recorded is skipped, never made global. */
    struct StyleShadowScope *shadow_scopes;
    uint16_t shadow_scope_count;
    uint16_t shadow_scope_capacity;
    /* Some rule was written with ::part(). */
    bool part_rules;
} StyleScopes;

/* Stylesheet.head_mark.state. */
enum {
    STYLE_HEAD_MARK_NONE,      /* every source so far is inside <head> */
    STYLE_HEAD_MARK_SET,       /* captured where the first other began */
    STYLE_HEAD_MARK_INVALID    /* a <head> source followed it */
};

#define STYLE_IMAGE_VARIABLE_HASH_LIMIT 64u
#define STYLE_IMAGE_VARIABLE_CLOSURE_LIMIT 128u

/* What the sheet held when its first source outside <head> began
   (stylesheet_note_style_source): the rule order and the length of every
   append-only pool, so stylesheet_truncate_to_head can hand the next
   document with the same <head> exactly the sheet a fresh build of that
   head makes. State that cannot be cut back is covered by `fixed`. */
typedef struct {
    unsigned next_order;
    uint8_t state;
    uint8_t modern_typography_mask;
    bool has_bidi_declarations;
    bool has_multicolumn_rules;
    bool has_container_relative_units;
    bool image_declarations_use_variables;
    bool image_variable_overflow;
    bool has_scroll_interaction_rules;
    bool has_cursor_rules;
    bool has_accent_rules;
    bool has_anchor_rules;
    bool has_intrinsic_size_rules;
    uint8_t image_variable_count;
    uint16_t anchor_name_count;
    uint16_t position_try_count;
    uint32_t modern_property_mask;
    size_t custom_rule_count;
    size_t transition_rule_count;
    size_t revert_rule_mask_count;
    size_t declaration_count;
    size_t declaration_value_bytes;
    size_t deferred_bytes;
    size_t deferred_instruction_count;
    size_t math_instruction_count;
    size_t math_program_count;
    size_t generated_text_count;
    size_t generated_text_bytes;
    size_t image_url_count;
    size_t image_url_bytes;
    /* The part of image_url_bytes held by long addresses. */
    size_t image_url_long_bytes;
    size_t image_source_count;
    size_t image_source_base_bytes;
    size_t border_color_set_count;
    size_t paint_stack_count;
    size_t custom_value_long_bytes;
    struct StyleTextChunk *text_tail;
    size_t text_tail_used;
    size_t selector_bytes;
    size_t selector_storage_bytes;
    uint64_t fixed;
} StyleHeadMark;

/* What a <style> source put in the sheet: more than its rules can take back
   out; rules alone; or rules with layers and property registrations, which
   can be undone while no other source has added to those tables. */
enum {
    STYLE_SOURCE_BOUND = 0,
    STYLE_SOURCE_PLAIN = 1,
    STYLE_SOURCE_TABLES_LAST = 2
};

typedef struct {
    Budget *budget;
    /* Monotonic identity for the sheet contents.  The NavigationPage keeps
       this structure at a stable address across transactional rebuilds, so
       pointer identity alone cannot safely key retained computed styles. */
    uint64_t build_generation;
    /* Geometry/query inputs change independently of authored CSS and DOM
       generations, including native layout rebuilds within one JS task. */
    uint64_t container_state_generation;
    /* Container queries and relative units consulted, monotonic: a
       resolution that moves it depends on container geometry. Outside the
       resolve scratch, which nested resolutions save and restore. */
    uint32_t container_consults;
    /* The var() lookup in progress, or one nested in it, was cut at the
       substitution or the nesting bound: its value depends on where in an
       expansion the lookup stood, so it answers this lookup and is not
       kept for another. Meaningful inside a lookup, which clears it on
       entry. Outside the resolve scratch, as the count above. */
    bool variable_bound_cut;
    /* The container geometry was measured by a complete (not preview)
       layout: the next complete layout of the same document normally
       measures the same, so it probes without the evaluation log. */
    bool container_state_complete;
    /* A resolved value used container units, including through var().
       Sticky for the sheet: warm layout entries can reuse that value
       without repeating the length conversion on a later pass. */
    bool container_units_used;
    /* CSP style-src applies independently to style attributes and <style>
       blocks. This bit survives transactional sheet moves without retaining
       a pointer into a movable PocDocument. */
    bool block_inline_style_attributes;
    /* Copied from PocDocument.noscript_rendered: the HTML UA rule
       "noscript { display: none }" applies only when scripting is enabled. */
    bool noscript_rendered;
    /* PocDocument.noscript_images, copied with the document's other facts;
       never kept by a sheet reused for another document. */
    ImageNoscriptStore *noscript_images;
    StyleRule *rules;
    size_t count;
    size_t capacity;
    /* The parse policy of the source being parsed, installed by the
       add-CSS entry points for one parse; zero between parses. */
    StyleSourceOptions source;
    /* When an author realm cannot finish within its bounded resources,
       unresolved custom-element light DOM remains useful static content.
       This suppresses content-hiding :not(:defined) fallbacks while keeping
       positive :defined rules standards-exact. */
    bool static_custom_element_fallback;
    /* Whether transition_rules holds a @keyframes rule. */
    bool has_motion_keyframes;
    /* Whether generated_texts holds a @counter-style rule: a byte 1, its
       name, "{" and its descriptors. */
    bool has_counter_styles;
    /* At least one declaration can establish a directional boundary. This
       lets layout skip bidi subtree probes on the overwhelmingly common
       sheets that never mention direction or unicode-bidi. */
    bool has_bidi_declarations;
    /* Style-attribute texts already scanned for this sheet (their sparse
       properties noted, their logical-property and font-relative-unit
       answers kept), by exact content; allocated on first use. */
    struct StyleInlineScanSlot *inline_scans;
    /* The memo gave its memory back to the page Budget's reclaim hook
       (stylesheet_yield_inline_scans): it stays off for this sheet. */
    bool inline_scans_yielded;
    /* Whether any ::before (bit PSEUDO_BEFORE) or ::after rule can supply
       content, built on the first style_pseudo_may_generate() query for
       this build generation and rule count. Most sheets of simple pages
       have none, and layout then skips every such lookup. */
    uint64_t pseudo_content_generation;
    size_t pseudo_content_rules;
    /* Per pseudo-element, whether some rule may generate it, and four bits
       up whether one may give it a picture; STYLE_PSEUDO_MARKER_BIT when
       some rule styles a ::marker. */
    uint8_t pseudo_content_bits;
    /* Some margin was parsed as a percentage. Stays set. */
    bool percent_margins;
    bool pseudo_content_ready;
    /* Lazily materialized exact indices for the uncommon focus-state
       classifier. A representative article retains 25 entries instead of
       rescanning roughly 1,300 rules on every d-pad move. */
    uint32_t *focus_rule_indices;
    size_t focus_rule_count;
    size_t focus_shadow_rule_count;
    uint32_t *focus_custom_rule_indices;
    size_t focus_custom_rule_count;
    bool focus_rule_index_ready;
    /* Some kept rule names :hover or :active: only then does the pointer
       mark elements. Stays set. */
    bool has_pointer_rules;
    /* Those of them that show or hide something, built on first use. */
    bool pointer_rule_index_ready;
    uint32_t *pointer_rule_indices;
    size_t pointer_rule_count;
    /* Rules and custom rules whose selector contains ":has(": an attribute
       change can only affect those relationally. Rebuilt when the rule set
       is reordered or grows. */
    uint32_t *has_rule_indices;
    size_t has_rule_count;
    uint32_t *has_custom_rule_indices;
    size_t has_custom_rule_count;
    size_t has_rule_index_rules;
    size_t has_rule_index_custom_rules;
    bool has_rule_index_ready;
    /* Hashes of the class names a :has() rule mentions in a relational
       position (sorted): a class change affects :has() only through them. */
    uint32_t *has_class_hashes;
    size_t has_class_hash_count;
    bool has_class_hashes_ready;
    /* Recent answers of stylesheet_attribute_change_may_affect_has for
       attribute names other than class and id, which depend on the :has()
       rules and the (lower-cased) name alone: a page writes the same few
       attributes (style, aria-*, data-*) thousands of times, and each
       answer otherwise scans every :has() rule's text. Emptied with the
       has-rule index. */
    struct {
        char name[STYLE_HAS_ATTRIBUTE_MEMO_NAME];
        uint8_t length;
        bool sensitive;
    } has_attribute_memo[STYLE_HAS_ATTRIBUTE_MEMO_SLOTS];
    uint8_t has_attribute_memo_count;
    uint8_t has_attribute_memo_next;
    /* The :has() rules classified for scoped cache invalidation (where a
       change can move an answer, and which elements that answer styles;
       style_has_invalidation.c). Rebuilt with the has-rule index. */
    struct StyleHasPlan *has_plan;
    bool has_plan_ready;
    StyleDeclaration *declarations;
    size_t declaration_count;
    size_t declaration_capacity;
    /* Encoded ComputedStyle values of every declaration (see
       StyleDeclaration). Only ever addressed by offset, so it may move. */
    uint8_t *declaration_values;
    size_t declaration_value_bytes;
    size_t declaration_value_capacity;
    /* Sparse, optional rollback masks for authored rules that use the
       CSS-wide `revert-rule` keyword. Ordinary pages pay only these three
       words in the sheet rather than two masks in every declaration. */
    StyleRevertRuleMask *revert_rule_masks;
    size_t revert_rule_mask_count;
    size_t revert_rule_mask_capacity;
    /* Once a rule uses `revert-layer`: the style of the element being
       resolved as the layers below the current one leave it. */
    struct StyleLayerBase *layer_base;
    uint32_t *declaration_index_slots;
    size_t declaration_index_slot_count;
    StyleTextChunk *selector_chunks;
    StyleTextChunk *selector_chunks_tail;
    size_t selector_bytes;
    size_t selector_storage_bytes;
    StyleVariable *variables;
    size_t variable_count;
    /* Resolved values too long for their parser's buffer
       (style_long_value), newest first. */
    struct StyleLongValue *long_values;
    size_t variable_capacity;
    StyleCustomRule *custom_rules;
    size_t custom_rule_count;
    size_t custom_rule_capacity;
    /* Arena bytes of custom-property values (custom rules, :root
       variables and registered initial values) at least
       STYLE_CUSTOM_SHORT_VALUE_CAPACITY long, and of transition values at
       least STYLE_TRANSITION_SHORT_VALUE_CAPACITY long, bounded by
       STYLE_CUSTOM_LONG_VALUE_BYTES. */
    size_t custom_value_long_bytes;
    StyleRegisteredProperty *registered_properties;
    size_t registered_property_count;
    size_t registered_property_capacity;
    StyleTransitionRule *transition_rules;
    size_t transition_rule_count;
    size_t transition_rule_capacity;
    /* The first animation rule, once the rules are linked. */
    size_t first_animation_rule;
    size_t first_transition_rule;
    size_t first_keyframes_rule;
    bool animation_rules_linked;
    size_t deferred_bytes;
    size_t important_rule_count;
    StyleLayer *layers;
    size_t layer_count;
    size_t layer_capacity;
    unsigned current_layer;
    uint8_t current_container_query;
    char **generated_texts;
    size_t generated_text_count;
    size_t generated_text_capacity;
    size_t generated_text_bytes;
    /* Hash index of the texts, one-based; built again after a rollback. */
    uint32_t *generated_text_slots;
    size_t generated_text_slot_count;
    char **image_urls;
    size_t image_url_count;
    size_t image_url_capacity;
    size_t image_url_bytes;
    /* The part of image_url_bytes held by long addresses. */
    size_t image_url_long_bytes;
    /* Allocated only when an external stylesheet actually contributes an
       image-bearing or deferred declaration. */
    StyleImageSources *image_sources;
    StylePaintStorage *paint_storage;
    /* Explicit Grid track lists are uncommon and interned lazily in stable
       small blocks instead of inflating every retained ComputedStyle. */
    StyleGridTrackStorage *grid_tracks;
    /* Allocated only when authored CSS uses named Grid areas. */
    StyleGridAreas *grid_areas;
    /* Allocated only when authored CSS contains @container rules. */
    StyleConditionalQueries *conditional_queries;
    /* Allocated only for declarations whose four border colours differ. */
    StyleBorderColors *border_color_sets;
    size_t border_color_set_count;
    size_t border_color_set_capacity;
    /* Allocated only when an active @font-face is discovered.  Keeping the
       page font state behind a stable pointer makes transactional page moves
       safe without growing every Stylesheet or retained ComputedStyle. */
    StyleWebFonts *web_fonts;
    uint64_t font_text_pages;
    uint8_t font_primary_page;
    /* Transient per-resolution scratch (the node being resolved, its
       font-relative bases, and image-source provenance for the declarations
       being parsed).  Allocated once per sheet in stylesheet_build_context;
       internal to the style subsystem and saved/restored around nested
       resolutions there. */
    StyleResolveScratch *resolve_scratch;
    /* Class-token sets for rule-candidate checks during a node cascade
       (style_subject_has_class), allocated on first use. */
    struct StyleClassTokenCache *class_tokens;
    bool class_tokens_refused;
    /* Sticky demand from font-relative geometry, including empty boxes:
       the web-font faces (TILEFINCH_WEB_FONT_WEIGHT_LIMIT bits per family
       slot) such geometry may use, and each one's primary face at its
       weight. Text-command admission alone must not omit these faces. */
    uint64_t metric_web_font_faces;
    uint64_t metric_web_font_primary_faces;
    /* Transient layout-owned cooperation state. Unlike resolve_scratch this
       is not saved/restored around nested property reparsing. */
    bool (*selector_cooperate)(
        void *opaque, lxb_dom_node_t *node, size_t completed_visits);
    void *selector_cooperate_opaque;
    size_t selector_cooperate_visits;
    size_t selector_cooperate_next;
    size_t selector_cooperate_quota;
    bool selector_cooperate_cancelled;
    int viewport_width;
    int viewport_height;
    /* The screen's size in CSS pixels (ViewportContext's device size), what
       the device-width and device-height media features read. */
    int device_width;
    int device_height;
    /* The prefers-color-scheme answer (night mode) its media queries were
       evaluated against; rules appended later must be evaluated the same
       way. */
    bool prefers_dark;
    /* A user sheet changed parse-wide state (layers, variables or bounded
       pools). Retain this with the sheet across cache moves: author inputs
       cannot safely be appended after that user sheet. */
    bool user_css_changes_context;
    /* Borrowed active element for the page Fullscreen API. The runtime owns
       the DOM handle and clears this pointer before that handle can retire;
       style matching uses it for :fullscreen without exposing a spoofable
       data attribute to author code. */
    lxb_dom_node_t *fullscreen_node;
    unsigned current_origin;
    unsigned next_order;
    size_t cascade_starts[4];
    size_t cascade_ends[4];
    StyleRuleIndexBucket *rule_index_buckets;
    /* One-based indices into dense occupied bucket payloads; zero is empty.
       Slot capacity and linear-probe order are unchanged. */
    uint32_t *rule_index_slots;
    size_t rule_index_payload_count;
    size_t rule_index_payload_capacity;
    /* Most buckets the index files: one per rule, plus further :is()
       option keys. */
    size_t rule_index_key_limit;
    uint32_t *rule_index_entries;
    /* Optional per-rule Bloom requirements for the directly matched
       compound and its ancestor chain. False positives fall through to the
       exact selector program; false negatives are forbidden. */
    StyleRuleFilter *rule_filters;
    uint32_t *rule_relational_tokens;
    size_t rule_relational_token_count;
    size_t rule_relational_token_capacity;
    /* Exact ancestor tokens of universal-range rules (with rule_filters),
       or NULL. */
    struct StyleRuleAncestorTokens *rule_ancestor_tokens;
    size_t rule_index_bucket_count;
    size_t rule_index_universal_count;
    /* Rules without a stored fast key indexed under the key their matcher
       requires anyway (escaped or long utility classes and IDs). */
    size_t rule_index_derived_keys;
    uint32_t rule_index_universal_ends[PSEUDO_COUNT];
    /* Ends of the unscoped head of each universal range (see
       StyleRuleIndexBucket.unscoped), and whether any rule is scoped. */
    uint32_t rule_index_universal_unscoped_ends[PSEUDO_COUNT];
    bool rule_index_scoped_split;
    bool rule_index_has_attributes;
    /* Each rule's tree group (see StyleRuleIndexBucket.unscoped): 0 for a
       rule any element may match, or one plus the rank of its shadow
       tree's carrier in `shadow_carriers` for a rule of a shadow tree's
       <style>. Owned by the rule index; NULL without a shadow-tree
       <style>, past STYLE_RULE_TREE_GROUP_RULE_LIMIT rules, or when
       refused (every rule then shares group 0). */
    uint16_t *rule_index_groups;
    size_t rule_index_bytes;
    StyleSelectorInstruction *selector_program;
    uint16_t *selector_program_offsets;
    size_t selector_program_instruction_count;
    size_t selector_program_rule_count;
    size_t selector_program_bytes;
    /* Transient, page-owned selector programs imported from immutable
       per-response cache fragments. Offsets are keyed by the stable
       (source-order, importance) identity, so the final cascade sort cannot
       detach a seed from its rule. These buffers are consumed and released
       when the authoritative selector program is prepared. */
    StyleSelectorInstruction *selector_fragment_program;
    uint16_t *selector_fragment_offsets;
    uint16_t *selector_fragment_counts;
    size_t selector_fragment_instruction_count;
    size_t selector_fragment_offset_count;
    /* Transient suffix-append map. Existing program instructions stay owned
       by the sheet while cascade sorting moves their rules; the map restores
       offsets by the stable (source-order, importance) identity. */
    uint16_t *selector_append_offsets;
    size_t selector_append_offset_count;
    bool selector_append_active;
    bool selector_append_restore_rule_index;
    uint64_t selector_append_reused_rules;
    uint64_t selector_append_compiled_rules;
    StyleCustomRuleIndexEntry *custom_rule_index;
    size_t custom_rule_index_count;
    size_t custom_rule_index_bytes;
    /* The distinct carriers of the shadow-tree <style> scopes, ascending
       by address: the tree groups of the custom rule index's keys and of
       rule_index_groups. Built by whichever index needs it first and freed
       when neither index is left, so both number groups alike; none
       without a scope or when refused (every rule then shares group 0). */
    const lxb_dom_node_t **shadow_carriers;
    size_t shadow_carrier_count;
    size_t shadow_carrier_bytes;
    /* Which retained standard properties (not custom properties) a rule
       could give an element, by a key every element the rule selects must
       carry: slot (key hash) -> one bit per property-name hash. A clear bit
       in every slot of an element's keys proves that no keyed rule of that
       property applies; retained_gate_keyless has the bits of properties
       that some rule without such a key declares. Built and dropped with
       the custom rule index (STYLE_RETAINED_GATE_SLOTS entries); the
       generation tells a resolve-scratch mask which build it came from. */
    uint64_t *retained_gate;
    uint64_t retained_gate_keyless;
    uint32_t retained_gate_generation;
    StyleMathInstruction *math_instructions;
    StyleMathProgram *math_programs;
    size_t math_instruction_count;
    size_t math_instruction_capacity;
    size_t math_program_count;
    size_t math_program_capacity;
    size_t math_pool_bytes;
    /* What rlh measures: the root element's line height, 26.6 pixels. */
    int root_line_height;
    StyleDeferredInstruction *deferred_instructions;
    size_t deferred_instruction_count;
    size_t deferred_instruction_capacity;
    size_t deferred_program_bytes;
    uint64_t rule_index_queries;
    uint64_t rule_index_candidates;
    uint64_t rule_compound_filter_rejections;
    uint64_t rule_ancestor_filter_rejections;
    uint64_t rule_index_fallbacks;
    uint64_t variable_lookup_calls;
    uint64_t variable_rule_candidates;
    uint64_t variable_cache_hits;
    uint64_t variable_cache_misses;
    uint64_t variable_cache_negative_hits;
    uint64_t variable_cache_evictions;
    /* Custom properties var() looked up since an owner last cleared this
       (stylesheet_custom_property_name_bits of each name), so a resolved
       style can record which inherited custom properties it read. */
    uint64_t variable_read_names;
    size_t variable_cache_peak_bytes;
    uint64_t deferred_rule_applications;
    /* Times an lh length read the line height of the element in progress. */
    uint32_t line_height_reads;
    /* Colors computed from the element's own color or scheme. */
    uint32_t color_basis_reads;
    uint64_t deferred_rule_us;
    uint64_t deferred_program_executions;
    uint64_t deferred_program_fallbacks;
    uint64_t deferred_program_instructions;
    uint64_t selector_match_calls;
    uint64_t selector_match_successes;
    uint64_t selector_match_characters;
    uint64_t head_script_selector_scans;
    uint64_t selector_compound_calls;
    uint64_t selector_attribute_checks;
    uint64_t selector_pseudo_checks;
    uint64_t selector_pseudo_state_checks;
    uint64_t selector_ancestor_visits;
    uint64_t selector_sibling_visits;
    /* Nodes a single-choice <select>'s options walked to find the one shown
       (option_is_displayed_by_default). */
    uint64_t select_option_visits;
    uint64_t selector_descendant_visits;
    uint64_t selector_relative_queries;
    uint64_t selector_relative_cache_hits;
    uint64_t selector_relative_walks;
    uint64_t selector_relative_visits;
    uint64_t selector_relative_max_visits;
    uint64_t selector_compiled_rule_calls;
    uint64_t selector_fallback_rule_calls;
    uint64_t selector_compiled_rule_matches;
    uint64_t selector_subject_cache_hits;
    uint64_t selector_subject_cache_misses;
    uint64_t selector_tag_id_checks;
    /* Class-list scans by the matcher: whole-list tokenizations for the
       class-token cache, and linear scans outside it. */
    uint64_t selector_class_token_builds;
    uint64_t selector_class_linear_scans;
    /* style_retained_property_value lookups of standard properties, and
       those the retained gate answered without matching a keyed rule
       (trace-enabled builds only). */
    uint64_t retained_lookup_calls;
    uint64_t retained_gate_skips;
    /* Lab and test diagnostics: what the cascade dropped or rejected. Only
       trace-enabled builds count them (always zero on the shipping PSP). */
    uint64_t diagnostic_declarations;
    uint64_t diagnostic_supported_declarations;
    uint64_t diagnostic_rejected_declarations;
    uint64_t diagnostic_deferred_declarations;
    uint64_t diagnostic_custom_property_drops;
    uint64_t diagnostic_selector_drops;
    uint64_t diagnostic_unknown_media_features;
    uint64_t diagnostic_supports_false_queries;
    StyleDiagnosticProperty diagnostic_rejected_properties[
        STYLE_DIAGNOSTIC_PROPERTY_CAPACITY];
    size_t diagnostic_rejected_property_count;
    /* Cached TILEFINCH_TRACE_* environment state, resolved once per build so
       rule ingestion and resolution never call getenv().  Zero when tracing
       is compiled out (TILEFINCH_NO_TRACE) or the variables are unset. */
    uint8_t trace_flags;
    bool rule_index_ready;
    bool rule_index_attempted;
    bool rule_ancestor_filter_active;
    bool rule_subject_attribute_filter_active;
    bool selector_program_ready;
    bool selector_program_attempted;
    bool custom_rule_index_ready;
    bool custom_rule_index_attempted;
    bool large_source_rules_dropped;
    bool has_viewport_media_query;
    /* Sorted class/id token hashes of the custom rules (custom properties,
       SVG presentation values) that can reach an inline SVG raster, built on
       the first stylesheet_tokens_may_affect_svg_raster() query for this
       build generation and custom-rule count. Opaque: some such selector's
       token dependency cannot be listed (or the list could not be built). */
    uint32_t *svg_raster_tokens;
    uint32_t svg_raster_token_count;
    /* The [class]/[id] tests other than an exact token that selectors make
       off their subject, each named by a token of its own (form and value),
       built on the first identity scan or class/id change of a build
       generation (style_sheet_invalidation.c). */
    struct StyleIdentityTests *identity_tests;
    size_t svg_raster_token_rules;
    uint64_t svg_raster_token_generation;
    bool svg_raster_tokens_ready;
    bool svg_raster_tokens_opaque;
    /* Sorted unique lower-cased attribute names that rule and custom-rule
       selectors test, built on the first
       stylesheet_selectors_reference_attribute_prefix() query for this build
       generation and rule counts: offsets, then NUL-terminated names, in one
       allocation. Opaque: some name cannot be listed (escaped, namespaced,
       unparsed) or the bounded list could not be built. */
    uint32_t *selector_attribute_names;
    uint32_t selector_attribute_name_count;
    size_t selector_attribute_name_bytes;
    size_t selector_attribute_rules;
    size_t selector_attribute_custom_rules;
    uint64_t selector_attribute_generation;
    bool selector_attribute_names_ready;
    bool selector_attribute_names_opaque;
    /* The attribute names declarations read through attr() (generated
       content, or a var()-dependent declaration naming attr()), listed on
       the first stylesheet_declarations_read_attribute() query for this
       build generation and declaration count as case-folded hashes.
       Opaque: a name that is not a plain identifier (attr(var(--n)), an
       escape) or more names than fit, so every name may be read. */
#define STYLE_ATTRIBUTE_READER_LIMIT 8u
    uint64_t attribute_reader_generation;
    size_t attribute_reader_declarations;
    uint32_t attribute_reader_hashes[STYLE_ATTRIBUTE_READER_LIMIT];
    uint8_t attribute_reader_count;
    bool attribute_readers_ready;
    bool attribute_readers_opaque;
    /* stylesheet_attribute_selectors_subject_only() answers for the last
       few attribute names, valid for one build generation and rule counts. */
    uint64_t subject_attribute_generation;
    size_t subject_attribute_rules;
    size_t subject_attribute_custom_rules;
    struct {
        char name[23];
        bool subject_only;
    } subject_attribute_memo[6];
    uint8_t subject_attribute_memo_count;
    uint8_t subject_attribute_memo_next;
    bool document_rules_deferred;
    const DocumentRegisteredProperty *api_registrations;
    bool rule_batch_active;
    bool rule_batch_dirty;
    bool has_multicolumn_rules;
    bool has_container_relative_units;
    /* Some image-bearing declaration (background, mask, list-style,
       border-image, content, cursor) takes its value through var(): a
       custom-property change can then reveal a new image.  The bounded
       hash sets record the exact custom-property hashes referenced by
       image declarations (append-only for head_mark rollback) and their
       lazily computed transitive closure over custom_rules. */
    bool image_declarations_use_variables;
    bool image_variable_overflow;
    bool image_variable_closure_overflow;
    bool has_scroll_interaction_rules;
    bool has_cursor_rules;
    bool has_accent_rules;
    bool has_anchor_rules;
    bool has_intrinsic_size_rules;
    uint8_t image_variable_count;
    uint8_t image_variable_closure_count;
    uint8_t image_variable_closure_seed_count;
    /* Lazily allocated CSS Anchor Positioning tables: zero heap bytes on
       sheets that never declare anchor-name / anchor() / @position-try. */
    uint32_t *anchor_name_hashes;
    uint16_t anchor_name_count;
    uint16_t anchor_name_capacity;
    StylePositionTryRule *position_try_rules;
    uint16_t position_try_count;
    uint16_t position_try_capacity;
    /* Cached direction-change rule indices for layout_bidi_prepare() and
       cached Lexbor attr_id for STYLE_FOCUS_MARKER on this sheet's document. */
    uint64_t direction_rules_generation;
    size_t direction_rules_sheet_count;
    uint32_t direction_rules_indices[8];
    uint8_t direction_rules_count;
    uint8_t direction_rules_state; /* 0=empty, 1=valid, 2=overflow */
    uint8_t direction_rules_rtl_absent;
    const void *focus_marker_attrs;
    size_t focus_marker_attrs_alloc;
    uintptr_t focus_marker_attr_id;
    /* Lexbor attr_ids of open, data-tilefinch-modal and
       data-tilefinch-popover-open (0: not in the table) for the :open,
       :modal and :popover-open checks, cached like the focus marker's. */
    const void *state_attrs;
    size_t state_attrs_alloc;
    uintptr_t state_attr_ids[5];
    size_t image_variable_closure_rules;
    /* One allocation, made when the first image var() hash is recorded:
       STYLE_IMAGE_VARIABLE_HASH_LIMIT hashes, then the closure's
       STYLE_IMAGE_VARIABLE_CLOSURE_LIMIT. NULL on most sheets. */
    uint32_t *image_variable_hashes;
    /* Bitset of sparse modern mobile declarations present in this sheet's
       rules or in a style attribute resolved against it (see
       style_sparse_note_inline). Nodes on ordinary pages skip the
       retained-property pass entirely. */
    uint32_t modern_property_mask;
    /* Per-property typography presence consumes the alignment byte that
       preceded relative_selector_cache_epoch.  It prevents one authored
       sparse property from making every node query the other three. */
    uint8_t modern_typography_mask;
    uint8_t relative_selector_cache_depth;
    uint32_t relative_selector_cache_epoch;
    StyleRelativeSelectorCacheEntry relative_selector_cache[
        STYLE_RELATIVE_SELECTOR_CACHE_CAPACITY];
    /* :focus-within memo for one relative-selector-cache window (the DOM
       does not change inside one): subtree-walk visits spent so far, then
       the root of the tree scanned and the focus-marked elements in it
       (count UINT8_MAX: more than fit). The scanned tree's size outlives
       the window as the next window's scan threshold. */
#define STYLE_FOCUS_WITHIN_MEMO_LIMIT 4u
    const lxb_dom_node_t *focus_within_root;
    const lxb_dom_node_t *focus_within_nodes[STYLE_FOCUS_WITHIN_MEMO_LIMIT];
    uint32_t focus_within_epoch;
    uint32_t focus_within_visits;
    uint32_t focus_within_tree_nodes;
    uint8_t focus_within_count;
    /* A memo, not sheet content: filled during matching through const
       sheets and cleared when build_generation moves. */
    uint64_t functional_argument_generation;
    uint16_t functional_option_count;
    StyleFunctionalArgument functional_arguments[
        STYLE_FUNCTIONAL_ARGUMENT_CAPACITY];
    StyleFunctionalOption functional_options[
        STYLE_FUNCTIONAL_OPTION_CAPACITY];
    /* The <style> elements and stylesheet <link> elements whose rules this
       sheet has ingested, in cascade order with the order of each one's
       first rule, so navigation can insert a later-added source without a
       rebuild. A link whose fetch failed or whose rules were deduplicated
       away may be absent: it contributes no rule. Bounded-out means
       "unknown": every later insertion rebuilds, and until then adopted
       rules apply by document scope alone (confined ones fail closed).
       Adopted (constructed) sheets are sources too, and one that does not
       fit is declined: its rules never apply. The bound therefore leaves
       room for the whole adopted tier (DOCUMENT_ADOPTED_TIER_LIMIT, one
       sheet per component class on Lit sites: the Internet Archive's
       search page adopts 54) beside the document's own sources. Each
       entry is a pointer and an order, 8 bytes on the PSP. */
#define STYLE_SOURCE_NODE_LIMIT 240u
    /* NULL: a removable <style> freed since
       (navigation_retire_style_sources); the next append takes it out. */
    const lxb_dom_node_t *style_source_nodes[STYLE_SOURCE_NODE_LIMIT];
    unsigned style_source_first_order[STYLE_SOURCE_NODE_LIMIT];
    /* For a constructed (adopted) source, the text revision its rules were
       parsed from, and whether that text was plain
       (stylesheet_constructed_text_plain): what an in-place replacement of
       the text (CSSStyleSheet.replaceSync) needs to take those rules out
       after the text itself is gone. Revision 0: not a constructed source,
       or unknown. For a <style>, one of STYLE_SOURCE_*
       (stylesheet_style_source_removable). */
    uint32_t style_source_revisions[STYLE_SOURCE_NODE_LIMIT];
    uint8_t style_source_plain[STYLE_SOURCE_NODE_LIMIT];
    /* The layers there were before the STYLE_SOURCE_TABLES_LAST source. */
    uint16_t style_source_last_layers;
    uint8_t style_source_count;
    bool style_sources_bounded_out;
    /* Bumped whenever rules or declarations already in the sheet are
       rewritten in place (a source inserted before others renumbers rule
       orders; @font-face fixups re-encode declarations): a head mark taken
       earlier then no longer describes a prefix of the sheet. */
    uint32_t rewrite_epoch;
    StyleHeadMark head_mark;
    /* Adopted and shadow style scopes (src/style_scopes.h). */
    StyleScopes scopes;
    /* Set while a shadow tree's <style> or a constructed sheet is parsed:
       :host and ::slotted() selectors are kept (rewritten to the matcher's
       :host form) only there; a document sheet's never match. */
    bool parsing_scoped_source;
    /* Set while a constructed (adopted) sheet is parsed. */
    bool parsing_adopted_sheet;
} Stylesheet;

bool stylesheet_build(Stylesheet *sheet, Budget *budget,
                      const PocDocument *document, int viewport_width);
bool stylesheet_register_api_property(Stylesheet *sheet,
                                      const DocumentRegisteredProperty *property);
bool stylesheet_build_context(Stylesheet *sheet, Budget *budget,
                              const PocDocument *document,
                              const ViewportContext *viewport);
/* Initializes a sheet at the document viewport without parsing inline author
   rules. Use when the resource pipeline will immediately consume all <style>
   and <link> inputs in DOM order, avoiding a throwaway inline parse. */
bool stylesheet_build_context_deferred(
    Stylesheet *sheet, Budget *budget, const PocDocument *document,
    const ViewportContext *viewport);
/* Reinitializes a built sheet at the same viewport with no author rules.
   The external-resource pipeline uses this before replaying <style> and
   <link> inputs in actual DOM order. Existing sheet contents are discarded. */
bool stylesheet_reset_document_rules(Stylesheet *sheet);
/* Resource discovery may append several document-ordered <style>/<link>
   sources before any resolver can observe the sheet. Batch mode preserves
   parsing and source order while sorting cascade storage only once. */
bool stylesheet_begin_rule_batch(Stylesheet *sheet);
bool stylesheet_end_rule_batch(Stylesheet *sheet);
/* Adds one inline <style> source at the current author-cascade position. */
bool stylesheet_add_style_element(
    Stylesheet *sheet, lxb_dom_node_t *element,
    const TilefinchContentSecurityPolicy *content_security_policy);
bool stylesheet_add_css(Stylesheet *sheet, const char *css, size_t length);
void stylesheet_enable_static_custom_element_fallback(Stylesheet *sheet);
bool stylesheet_add_css_from(Stylesheet *sheet, const char *css,
                             size_t length, const char *source_base_url);
/* `source` is this source's parse policy, installed for the parse and
   restored afterwards; NULL means the defaults (all zero). */
bool stylesheet_add_css_from_context(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source);
/* One CSS source parsed into `sheet` in bounded slices, so a large sheet
   need not monopolize the caller. Each step parses until `deadline_us`
   (tilefinch_platform_monotonic_time_us) passes, stopping only at a rule
   boundary outside container queries and anonymous layers, and always
   making progress. Once DONE the rules are exactly those
   stylesheet_add_css_from_context adds for the same source. `css` must stay
   valid, and nothing else may parse into or resolve style from `sheet`,
   until the parse is released. A parse released before DONE leaves the
   rules parsed so far; the caller discards or rebuilds the sheet. */
typedef struct StyleCssSlicedParse StyleCssSlicedParse;
typedef enum {
    STYLE_CSS_SLICE_FAILED = 0,
    STYLE_CSS_SLICE_MORE,
    STYLE_CSS_SLICE_DONE
} StyleCssSliceResult;
StyleCssSlicedParse *stylesheet_sliced_parse_begin(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source);
StyleCssSliceResult stylesheet_sliced_parse_step(
    StyleCssSlicedParse *parse, uint64_t deadline_us);
/* Consumed source position, not pump attempts: safe for stall watchdogs. */
size_t stylesheet_sliced_parse_progress(const StyleCssSlicedParse *parse);
void stylesheet_sliced_parse_release(StyleCssSlicedParse *parse);
/* Parses CSS normally while optionally retaining a bounded, pointer-free
   structural IR for the final selector/declaration operations. The IR is
   viewport-specific and is deliberately unavailable for constructs whose
   identities depend on the surrounding sheet (layers, container queries,
   and font faces). The caller owns successful output through the stylesheet
   budget. */
bool stylesheet_add_css_from_context_capture_ir(
    Stylesheet *sheet, const char *css, size_t length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source,
    unsigned char **ir_data, size_t *ir_length);
typedef enum {
    STYLE_PARSED_IR_REJECTED = 0,
    STYLE_PARSED_IR_APPLIED,
    STYLE_PARSED_IR_FAILED
} StyleParsedIrApplyResult;
/* Replays a validated structural IR into a fresh stylesheet context. This
   still parses declarations against the destination sheet's own intern
   tables, preserving cascade, URL provenance, variables, and bounded
   resource admission while skipping the recursive CSS structure walk.
   IR is never captured under an admission window, so a `source` with an
   active window is rejected. */
StyleParsedIrApplyResult stylesheet_add_parsed_ir_from_context(
    Stylesheet *sheet, const unsigned char *ir_data, size_t ir_length,
    const char *source_base_url, const char *source_referrer_policy,
    const StyleSourceOptions *source, size_t *operation_count);
bool stylesheet_parsed_ir_matches(
    const Stylesheet *sheet, const unsigned char *ir_data, size_t ir_length);
/* Appends parser-discovered inline <style> elements to an existing sheet in
   the supplied document order.  The caller must prove that the prior style
   and link inputs are an unchanged prefix; on failure the sheet is
   conservatively discard-only rather than transactionally restored. */
bool stylesheet_append_style_elements(
    Stylesheet *sheet, lxb_dom_node_t *const *elements, size_t count,
    const TilefinchContentSecurityPolicy *content_security_policy);
/* stylesheet_append_style_elements plus the bookkeeping a retained layout
   needs to survive the append in place: `remap` translates every prior rule
   index to its index after the cascade re-sort (NULL when that could not be
   established), `appended` lists the new rules' indices (budget-owned,
   released with the result; a bounded-out result means "unknown"), and
   `context_changed` reports a parse-context signature move (variables,
   layers, fonts): declaration values may differ from a clean rebuild, which
   the retained computed styles already discard, but selector answers do not
   depend on it. `cascade_unchanged`: the sources added no rule and left
   the parse context and every sheet-wide table a style resolution reads
   (custom properties, keyframes, transitions, fonts, layers) as they
   were, so no element's computed style can differ. */
typedef struct {
    uint16_t *remap;
    size_t old_count;
    uint32_t *appended;
    size_t appended_count;
    bool appended_bounded_out;
    bool context_changed;
    bool local_context; /* unchanged, or only generated text was appended */
    bool cascade_unchanged;
} StylesheetAppendResult;
/* `after_source` is the number of already ingested inline sources that
   precede `elements` in document order: the new rules take their cascade
   position there, later rules move up, and the retained lists are told
   the translation. */
bool stylesheet_append_style_elements_tracked(
    Stylesheet *sheet, lxb_dom_node_t *const *elements, size_t count,
    const TilefinchContentSecurityPolicy *content_security_policy,
    size_t after_source, StylesheetAppendResult *result);
/* The general form: `append` adds one or more sources (inline blocks,
   fetched link sheets) at the tail of the sheet, noting each source it
   ingests; they are then moved to `after_source` like the above. */
typedef bool (*StylesheetSourceAppender)(Stylesheet *sheet, void *opaque);
bool stylesheet_append_sources_tracked(
    Stylesheet *sheet, StylesheetSourceAppender append, void *opaque,
    size_t after_source, StylesheetAppendResult *result);
/* Whether document source `element` is a <style> whose text, as parsed, had
   no at-rule but conditions, scopes and keyframes: its rules can then be taken out
   by stylesheet_remove_sources_tracked. */
bool stylesheet_style_source_removable(const Stylesheet *sheet,
                                       const lxb_dom_node_t *element);
/* The layer and registration tables hold more than the last source's own:
   it can no longer be taken back out. */
void stylesheet_close_source_tables(Stylesheet *sheet);
void stylesheet_retire_subtree(Stylesheet *sheet, const lxb_dom_node_t *root);
/* Removes held sources (`nodes`, each one of style_source_nodes; NULL names
   every one whose element was freed) and every
   rule, custom-property, transition and
   revert record they parsed, closing the cascade-order gap they leave so
   the result is the sheet a build without them would order the same way.
   `remap` translates every prior rule index to its new index, UINT16_MAX
   for a removed rule; nothing is appended. :root variables take the value
   of the last declaration that stays. Other sheet-wide parse state the
   removed text may have contributed (layers, @property, fonts, container
   queries, the keyframes summary) is not undone: callers
   remove only sources that contributed none of it, or recompute it.
   `affects_discovery` reports removed rules that could hide an element or
   give it an image (stylesheet_rules_affect_discovery): what they leave
   visible needs image discovery. False, with the sheet unchanged, when the
   sources cannot be removed. */
bool stylesheet_remove_sources_tracked(
    Stylesheet *sheet, const lxb_dom_node_t *const *nodes, size_t count,
    StylesheetAppendResult *result, bool *affects_discovery);
/* Parses one adopted constructed sheet (a detached <style> the document's
   adoption registry knows) at the current cascade position, exempt from
   the page's style-src policy as constructed sheets are, and records it as
   the next adopted source at `revision`. Each adopted sheet is parsed once
   per build however many roots adopt it, and a rebuild replays the parsed
   form the document cached for that revision instead of reparsing. */
bool stylesheet_add_adopted_sheet(Stylesheet *sheet,
                                  const PocDocument *document,
                                  lxb_dom_node_t *node, uint32_t revision);
/* Recomputes where the adopted sources' rules apply from the document's
   adoption lists, without reparsing. The roots whose scope changed are
   written to `changed` (up to `capacity`, the count to `changed_count`;
   either may be NULL); `global` reports a change that can reach any
   element (a source gaining or losing document scope) or an overflowed
   `changed`. False on allocation failure: confined sources are declined;
   document-adopted rules remain available without a scope-table allocation. */
bool stylesheet_set_adopted_scopes(Stylesheet *sheet,
                                   const PocDocument *document,
                                   const lxb_dom_node_t **changed,
                                   size_t capacity, size_t *changed_count,
                                   bool *global);
/* Tracked insertion has already cleared computed values and invalidated
   selector lists for every appended rule. Compare the old scopes by source
   identity, not shifted bit positions, so a newly confined source does not
   discard unrelated selector lists. previous_sources is the pre-insertion
   adopted tier (at most 64 entries); NULL retains the conservative path. */
bool stylesheet_set_appended_adopted_scopes(Stylesheet *sheet,
    const PocDocument *document,
    const lxb_dom_node_t *const *previous_sources, size_t previous_count,
    const lxb_dom_node_t **changed, size_t capacity, size_t *changed_count,
    bool *global);
/* stylesheet_set_appended_adopted_scopes after sources were also removed:
   `removed` (the nodes passed to stylesheet_remove_sources_tracked)
   may be missing from the sheet without discarding the tracked diff. */
bool stylesheet_set_rescoped_adopted_scopes(Stylesheet *sheet,
    const PocDocument *document,
    const lxb_dom_node_t *const *previous_sources, size_t previous_count,
    const lxb_dom_node_t *const *removed, size_t removed_count,
    const lxb_dom_node_t **changed, size_t capacity, size_t *changed_count,
    bool *global);
/* The shadow hosts whose roots adopt held adopted source `source`, from
   the sheet's scope table as it stands: its rules can match only in those
   hosts' subtrees (the shadow tree, :host and ::slotted subjects). Writes
   up to `capacity` distinct hosts to `hosts` and returns their count, or
   SIZE_MAX when the rules may reach the document tree (the document adopts
   it, the sheet does not hold it as adopted, the table is not current) or
   the hosts do not fit. */
size_t stylesheet_adopted_source_hosts(const Stylesheet *sheet,
                                       const lxb_dom_node_t *source,
                                       lxb_dom_node_t **hosts,
                                       size_t capacity);
/* Parses the document's whole active adopted tier (inline-only builds; the
   external-resource pipeline admits each sheet itself). */
bool stylesheet_add_adopted_sheets(Stylesheet *sheet,
                                   const PocDocument *document);
/* Whether a <style>'s type is CSS and its media query matches: only then
   do its rules join the cascade, and only then are they parsed. */
bool stylesheet_style_element_applies(Stylesheet *sheet,
                                      lxb_dom_node_t *element);
/* Records a <style> or stylesheet <link> element as the source of the rules
   parsed next (see Stylesheet.style_source_nodes). */
void stylesheet_note_style_source(Stylesheet *sheet,
                                  const lxb_dom_node_t *element);
/* The same for a <style> about to be parsed, also recording whether its
   rules can be taken out again (stylesheet_style_source_removable). */
void stylesheet_note_style_element(Stylesheet *sheet,
                                   const lxb_dom_node_t *element);
size_t stylesheet_style_source_count(const Stylesheet *sheet);
/* Whether a constructed sheet's text contributes nothing to a sheet but
   its own rules (with their custom-property, transition and revert
   records) and the keyframes summary, so that removing those rules, or
   parsing them again at another position, leaves the sheet a build of the
   new tier would produce. Conservative: any at-rule but @media, @supports
   and @keyframes refuses (@layer and @font-face order sheet-wide tables
   by first appearance, @property registers, @container adds query
   scopes), as do :root rules (they set the sheet-wide variable table,
   last one wins) and right-to-left or override text (the sheet's bidi
   summary is never cleared). */
bool stylesheet_constructed_text_plain(const char *css, size_t length);
/* The same for `sheet` (a constructed sheet's detached <style>): false
   when its text cannot be read as one run. */
bool stylesheet_constructed_sheet_plain(const lxb_dom_node_t *sheet);
void stylesheet_append_result_release(Stylesheet *sheet,
                                      StylesheetAppendResult *result);
/* Whether a recorded document source is `root` or inside it. */
bool stylesheet_style_source_within(const Stylesheet *sheet,
                                    const lxb_dom_node_t *root);
bool stylesheet_style_source_known(const Stylesheet *sheet,
                                   const lxb_dom_node_t *element);
/* Whether any of the rules at these indices can affect display/visibility
   or supply an image (see stylesheet_tokens_may_affect_discovery). */
bool stylesheet_rules_affect_discovery(const Stylesheet *sheet,
                                       const uint32_t *indices, size_t count);
/* Adds the subject key (the class, id, tag or attribute every element the
   rule's subject compound matches carries) of each rule at these indices
   to keys[0..*key_count), once each. False when a subject carries no key
   or more than `capacity` distinct keys would be needed. */
bool stylesheet_rules_subject_keys(const Stylesheet *sheet,
                                   const uint32_t *indices, size_t count,
                                   uint32_t *keys, size_t capacity,
                                   size_t *key_count);
/* Whether a class/id change with these token hashes could change which
   elements match a rule able to affect display/visibility or supply an
   image; true whenever the rule filters cannot bound that. */
bool stylesheet_tokens_may_affect_discovery(
    const Stylesheet *sheet, const uint32_t *hashes, size_t count);
/* Whether a class/id change with these token hashes, made outside an
   inline <svg>, could change what an SVG beneath it resolves for its raster:
   its inherited colour, font size, SVG presentation values or a custom
   property, or its own width/height through an ancestor selector. True
   whenever that cannot be bounded. */
bool stylesheet_tokens_may_affect_svg_raster(
    const Stylesheet *sheet, const uint32_t *hashes, size_t count);
/* State which can change how a subsequently parsed stylesheet compiles.
   Incremental appenders compare this before/after their suffix and discard
   the fast path if variables, layer ordering, or web-font namespaces moved. */
uint64_t stylesheet_parse_context_signature(const Stylesheet *sheet);

/* Builds and consumes an immutable selector-program fragment for a single
   already-parsed CSS response. The binary representation owns no stylesheet
   pointers and is safe to retain in the RAM-only HTTP cache. Applying a
   fragment first verifies the exact rule/selector sequence; a context- or
   viewport-dependent mismatch is a normal miss and never changes the sheet. */
bool stylesheet_compiled_fragment_build(
    Stylesheet *sheet, size_t rule_begin, size_t rule_end,
    unsigned char **data, size_t *length);
size_t stylesheet_compiled_fragment_apply(
    Stylesheet *sheet, size_t rule_begin, size_t rule_end,
    const unsigned char *data, size_t length);

/* A box's StyleMark, in text the stylesheet keeps, or NULL. */
const char *style_mark(const Stylesheet *sheet, unsigned marks_id,
                       unsigned mark);
/* What LIST_STYLE_AUTO stands for on `node`: the default of the list that it
   is or stands in. */
unsigned style_auto_list_type(const lxb_dom_node_t *node);
/* The CSS name of a ListStyleType, NULL for one that has none of its own. */
const char *style_list_type_name(unsigned type);
/* The length of text that a generated box may hold, at a character's end. */
size_t style_generated_text_fit(const char *text, size_t length);
size_t style_decode_generated_text(const char *value, char *output,
                                   size_t capacity);
bool stylesheet_add_user_css(Stylesheet *sheet, const char *css, size_t length);
/* Starts an empty sheet with the working state that parsing and matching
   need. stylesheet_destroy releases it, also after a failure. */
bool stylesheet_initialize(
    Stylesheet *sheet, Budget *budget, int viewport_width, int viewport_height,
    int device_width, int device_height);
void stylesheet_destroy(Stylesheet *sheet);
/* Clears document-addressed transient matcher/layout state before a compiled
   sheet is moved into the RAM-only navigation cache. Authored rules and
   indices are retained; no source or compiled data is serialized. */
void stylesheet_prepare_for_document_reuse(Stylesheet *sheet);
/* How many rules style resolution tests on every element before its tag,
   id and classes add theirs: the rule index's unscoped universal rules,
   building the index first if it is missing (as resolution does); every
   rule when it cannot be built, as resolution then scans them all. The
   universal rules of shadow trees' <style>s are left out when the index
   groups them by tree: only their own trees' elements test them. */
size_t stylesheet_rules_tested_per_element(Stylesheet *sheet);
/* Cuts the sheet back to what it held when its first source outside <head>
   (or the user stylesheet) began (Stylesheet.head_mark): every rule, custom and transition
   rule, revert mask and intern-pool entry added since is released, and the
   derived indices are rebuilt or dropped, so the result is the sheet a
   fresh build of the <head> sources alone makes (pools that a fresh build
   fills lazily may hold entries that build has not reached yet). Without a
   mark the sheet is already head-only, which `body_sources` (the document
   has style sources outside <head>) contradicts. False, leaving the sheet
   unchanged, when the mark is invalid, when something the mark cannot
   undo changed after it (root variables, layers, @property, @container,
   @font-face, keyframes, grid templates, an in-place rewrite), and for a
   user-origin rule inside the head part, shadow or adopted scopes, or an
   open rule batch. */
bool stylesheet_truncate_to_head(Stylesheet *sheet, bool body_sources);
/* Records the current state as the head mark: for a sheet that
   stylesheet_truncate_to_head has just cut back, before a later document's
   own sources are appended to it. */
void stylesheet_set_head_mark(Stylesheet *sheet);
/* Budget reclaim: frees the sheet's style-attribute scan memo and keeps it
   off for the sheet's life (attribute texts are scanned again, as without
   the memo). Frees only, so it is safe inside any allocation. Returns the
   bytes released. */
size_t stylesheet_yield_inline_scans(Stylesheet *sheet);
/* Frees the memo without keeping it off, for a sheet that resolves
   nothing for a while (it is rebuilt on its next use). Returns the bytes
   released. */
size_t stylesheet_drop_inline_scans(Stylesheet *sheet);
/* The memo's bytes, for stylesheet_retained_bytes. */
size_t stylesheet_inline_scan_bytes(const Stylesheet *sheet);
size_t stylesheet_web_font_source_count(const Stylesheet *sheet);
bool stylesheet_web_font_source(const Stylesheet *sheet, size_t index,
                                StylesheetWebFontSource *source);
FontFace *stylesheet_web_font_face(Stylesheet *sheet, unsigned family_slot,
                                   bool bold);
FontFace *stylesheet_web_font_face_at(Stylesheet *sheet, unsigned family_slot,
                                     unsigned face_slot);
const WebFontSet *stylesheet_web_font_set(const Stylesheet *sheet);
/* The family a StylesheetWebFontSource.family_slot names. */
const char *stylesheet_web_font_family(const Stylesheet *sheet, unsigned slot);
void stylesheet_web_font_set_tried(Stylesheet *sheet, size_t index,
                                   bool tried);
/* Forgets what was tried for the faces that are not loaded. */
void stylesheet_web_fonts_restart(Stylesheet *sheet);
/* A page may declare more families, weights and sources than have slots; the
   others wait. These give a slot to what is asked for: the slot of a family
   named in canonical spelling, for one that no rule has named (false when
   there is none); the declared weight closest to `weight`, for a face that
   nothing in the mask `keep` stands for; and the next sources of faces whose
   own have all failed. */
bool stylesheet_web_font_family_slot(Stylesheet *sheet, const char *name,
                                     unsigned *slot);
void stylesheet_web_font_want_weight(Stylesheet *sheet, unsigned slot,
                                     unsigned weight, uint8_t keep);
bool stylesheet_web_font_refill(Stylesheet *sheet);
/* Has a face load that no laid out text uses: something measures with it. */
void stylesheet_use_web_font(Stylesheet *sheet, unsigned slot,
                             unsigned weight);
/* The source of a face that script made: this and the face's number. */
#define STYLE_SCRIPT_FONT_SCHEME "tilefinch-font:"
/* One @font-face of the page, those of script left out. family_slot is
   UINT_MAX for one that has no slot. */
typedef struct {
    const char *family;
    unsigned weight, weight_max;
    unsigned family_slot, face_slot;
    bool italic;
} StylesheetWebFontRule;
typedef bool (*StylesheetWebFontVisitor)(void *opaque,
                                         const StylesheetWebFontRule *rule);
/* False when the visitor stopped it. */
bool stylesheet_visit_web_font_rules(const Stylesheet *sheet,
                                     StylesheetWebFontVisitor visit,
                                     void *opaque);
WebFontSet *stylesheet_owned_web_font_set(Stylesheet *sheet);
/* Stylesheet rebuilds may retain decoded faces whose declaration and
   response provenance are unchanged. Shared ownership survives rollback. */
void stylesheet_share_unchanged_web_fonts(Stylesheet *target,
    const StyleWebFonts *source, size_t maximum_backend_bytes);
/* Release an owned, detached web_fonts registry. All its metadata and faces
   remain independently owned when the surrounding stylesheet is destroyed. */
void stylesheet_release_web_fonts(Budget *budget, StyleWebFonts *fonts);
bool stylesheet_web_font_stats(const Stylesheet *sheet,
                               StylesheetWebFontStats *stats);
/* Returns the request provenance attached to an interned CSS image
   reference. Inline/document references succeed with NULL source outputs;
   external references expose the retained final stylesheet response URL and
   normalized response Referrer-Policy. */
bool stylesheet_image_url_source(const Stylesheet *sheet,
                                 const char *reference,
                                 const char **source_base_url,
                                 const char **source_referrer_policy);
const StyleGradient *stylesheet_background_gradient(
    const Stylesheet *sheet, const ComputedStyle *style);
size_t stylesheet_box_shadow_count(
    const Stylesheet *sheet, const ComputedStyle *style);
const StyleBoxShadow *stylesheet_box_shadow(
    const Stylesheet *sheet, const ComputedStyle *style, size_t index);
/* Returns the uniform radius directly or a packed four-corner code
   understood by the display-list helpers in layout.h. */
int stylesheet_border_radius_code(
    const Stylesheet *sheet, const ComputedStyle *style);
/* Named Grid areas use a stylesheet-local bounded table and add no bytes to
   the per-node style record. The resolver mutates only the caller's style
   copy, translating a matching name into ordinary numeric placement. */
unsigned stylesheet_grid_template_area_rows(
    const Stylesheet *sheet, const ComputedStyle *container);
unsigned stylesheet_grid_template_area_columns(
    const Stylesheet *sheet, const ComputedStyle *container);
bool stylesheet_resolve_named_grid_area(
    const Stylesheet *sheet, const ComputedStyle *container,
    ComputedStyle *item);
bool stylesheet_serialize_grid_template_areas(
    const Stylesheet *sheet, const ComputedStyle *container,
    char *output, size_t capacity);
unsigned stylesheet_grid_track_count(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows);
/* A track's sizing function: minmax(minimum, type and value). */
typedef struct {
    uint8_t type;
    /* The minimum is content (auto, min-content, max-content or none). */
    bool automatic_minimum;
    /* A track whose ceiling is a length or percentage can be smaller than
       it, as minmax(0, 640px) or minmax(auto, 50%) can. */
    bool bounded;
    uint16_t value;
    uint32_t minimum;
} StyleGridTrack;
/* The track at `index` from the start of the explicit grid. Tracks before it
   and past its end are those of grid-auto-columns/rows. */
StyleGridTrack stylesheet_grid_track(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows,
    int index);
/* The tracks repeat(auto-fill/auto-fit) repeats, if the list has one. */
bool stylesheet_grid_automatic_repeat(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows,
    unsigned *start, unsigned *tracks, bool *fits);
/* The pixels of a percentage track or floor value against `basis`. */
int stylesheet_grid_track_percent(const Stylesheet *sheet, unsigned value,
                                  int basis);
/* An automatic track's value, with the cap of a fit-content() that depends
   on `basis` resolved to pixels. */
unsigned stylesheet_grid_track_fit_cap(const Stylesheet *sheet,
                                       unsigned value, int basis);
uint8_t stylesheet_grid_track_line_name(
    const Stylesheet *sheet, const ComputedStyle *container,
    bool rows, unsigned line, unsigned slot);
int stylesheet_grid_line_reference(const Stylesheet *sheet, uint8_t *name);
bool stylesheet_resolve_named_grid_lines(
    const Stylesheet *sheet, const ComputedStyle *container,
    ComputedStyle *item);
bool stylesheet_serialize_grid_template_tracks(
    const Stylesheet *sheet, const ComputedStyle *container, bool rows,
    char *output, size_t capacity);
bool stylesheet_serialize_used_grid_columns(
    const Stylesheet *sheet, const ComputedStyle *container,
    const int *widths, unsigned count, unsigned origin,
    char *output, size_t capacity);
/* The StyleBorderLine a side was declared with. */
unsigned stylesheet_border_line(const Stylesheet *sheet,
                                const ComputedStyle *style,
                                StyleBorderSide side);
/* Whether a side has the color of the text. */
bool stylesheet_border_color_current(const Stylesheet *sheet,
                                     const ComputedStyle *style,
                                     StyleBorderSide side);
uint32_t stylesheet_border_color(
    const Stylesheet *sheet, const ComputedStyle *style,
    StyleBorderSide side, uint8_t *alpha);
/* Generated-content prefilter: whether any ::before/::after rule that can
   generate content matches `node`. Returns true whenever the rule index
   cannot bound the candidates. */
bool style_node_pseudo_rules_may_affect_discovery(const Stylesheet *sheet,
                                                  lxb_dom_node_t *node);
/* Image discovery support: bitmask of `(1u << PSEUDO_BEFORE)` and
   `(1u << PSEUDO_AFTER)` for which `node` can both generate a pseudo-element
   and receive a CSS background/mask image URL. */
uint8_t style_node_pseudo_image_mask(const Stylesheet *sheet,
                                     lxb_dom_node_t *node);
ComputedStyle style_for_node(const Stylesheet *sheet, lxb_dom_node_t *node,
                             const ComputedStyle *parent);
/* Fast inherited style for non-element (text) nodes: skips rule matching,
   scratch scopes, and L1/L2 style caches (whose slots should hold elements). */
ComputedStyle style_for_non_element(const Stylesheet *sheet,
                                    lxb_dom_node_t *node,
                                    const ComputedStyle *parent);
/*
 * Resolves a node with and without Tilefinch's internal focus marker. True
 * means the two computed styles differ only in CSS outline fields and no
 * relational/pseudo-element focus selector can affect another box. The DOM
 * marker is restored before return.
 */
bool style_focus_change_is_outline_only(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const ComputedStyle *parent, ComputedStyle *normal,
    ComputedStyle *focused);
/* Mark the element under the resting or pressing pointer and everything that
   holds it, for :hover, and the same during a press, for :active
   (navigation_set_pointer_state). */
#define STYLE_HOVER_MARKER "data-tilefinch-hover"
#define STYLE_ACTIVE_MARKER "data-tilefinch-active"
/* Whether NODE, while it carries the :hover marker (ACTIVE: the :active one),
   is what a kept rule asks that state of, so that gaining or losing it can
   show, hide, move or size something. Only then is the page laid out. */
bool stylesheet_pointer_state_selects(Stylesheet *sheet, lxb_dom_node_t *node,
                                      bool active);
/* Conservative attribute-selector prefix query, including retained custom
   rules: true when some selector tests an attribute whose name begins with
   `name` (ASCII case-insensitive). Escaped/namespace-qualified or unparsed
   attribute names answer true. This does not classify semantic
   pseudo-classes such as :checked or :focus. Prefix matching safely accepts
   a mutation journal's truncated attribute name. Answers from a sorted name
   set cached per sheet generation, so each query is a binary search. */
bool stylesheet_selectors_reference_attribute_prefix(
    const Stylesheet *sheet, const char *name, size_t name_length);
/* Whether some selector contains `text`, a pseudo-class with its colon: a
   scan of every rule, for rare events. */
bool stylesheet_selectors_contain(const Stylesheet *sheet, const char *text);
/* Whether some declaration may read attribute `name` through attr(): a
   generated-content attr() naming it, or any var()-dependent declaration
   naming attr() (its final name is known only at match time). True without
   a sheet. A sheet with no attr() at all answers from a flag cached per
   build generation and declaration count. */
bool stylesheet_declarations_read_attribute(
    const Stylesheet *sheet, const char *name, size_t name_length);
/* Properties layout reads off the sheet itself, not ComputedStyle. */
bool style_layout_reads_property(const char *name, size_t length);
bool stylesheet_sets_layout_read_property(const Stylesheet *sheet,
                                          const char *inline_text,
                                          size_t length);
/* Whether every selector test of attribute `name` (exact, ASCII case
   folded) sits at the top level of a rule's subject compound: outside
   :is()/:not()/:has()/:nth-*(of), with no combinator after it and no
   pseudo-element, and in no custom-property rule. Then changing that
   attribute on an element can change only that element's own computed
   style. False for anything the scan cannot parse (escapes, namespaces)
   and without a sheet. */
bool stylesheet_attribute_selectors_subject_only(
    const Stylesheet *sheet, const char *name, size_t name_length);
/* Whether two resolved styles are the same computed values (paint stacks
   compared by content, not by interned slot). */
bool computed_style_same(const Stylesheet *sheet, const ComputedStyle *left,
                         const ComputedStyle *right);
/* Two bits of a 64-bit set for one custom-property name (ASCII case
   folded, so a journal's lowercased name finds the author's spelling). A
   set that lacks either bit of a name never read it. */
uint64_t stylesheet_custom_property_name_bits(const char *name,
                                              size_t length);
bool stylesheet_image_may_use_custom_property(const Stylesheet *sheet,
                                              const char *name,
                                              size_t length);
/* The name bits of every custom property an inline style declares. */
uint64_t stylesheet_inline_custom_property_bits(const char *text,
                                                size_t length);
/* True when changing one attribute value can alter any selector containing
   :has(), including a changed class/id token outside the relative selector.
   The caller supplies both values before mutating the DOM so removals are
   classified as precisely as additions. */
/* True only for a single class marker proven invisible to the cascade. */
bool stylesheet_unused_class_marker(const Stylesheet *sheet,
                                    const uint32_t *tokens, size_t count);

/* Hash of one class (`id` false) or id (`id` true) token, as used by the
   relational rule filters and by journaled attribute changes. */
uint32_t stylesheet_identity_token_hash(bool id, const char *text,
                                        size_t length);
/* For a class or id attribute change with exact before/after values (NULL:
   absent), write the hashes of the classes/ids that changed (absent and
   empty values carry the same tokens), plus, when the value or its presence
   changed, the kind's empty-name hash and the tokens of the
   sheet's other [class]/[id] tests whose answer differs between the two
   values, and return true. Returns false for other attributes, when more
   than `capacity` tokens changed, or without the sheet or when its tests
   could not be listed: those stay conservative. */
bool stylesheet_attribute_change_tokens(
    const Stylesheet *sheet, const char *name, size_t name_length,
    const char *old_value, size_t old_length,
    const char *new_value, size_t new_length, uint32_t *hashes,
    size_t capacity, size_t *count);
bool stylesheet_attribute_change_may_affect_has(
    const Stylesheet *sheet, const char *name, size_t name_length,
    const char *old_value, size_t old_length,
    const char *new_value, size_t new_length);
/* The same for a known element (NULL: any), whose kind decides whether an
   attribute such as type or name is form state. */
bool stylesheet_element_attribute_change_may_affect_has(
    const Stylesheet *sheet, const lxb_dom_node_t *element,
    const char *name, size_t name_length,
    const char *old_value, size_t old_length,
    const char *new_value, size_t new_length);
/* True when inserting `node` under `parent` (asked after the insertion),
   removing it (asked before), or changing a text node's data can move any
   :has() answer: an argument could end on an element of the node's subtree
   or on a sibling whose position moves, or read the parent's :empty, and an
   anchor it could concern is reachable from the parent. A move from another
   connected parent is not covered: ask for both positions or stay
   conservative. */
/* stylesheet_tree_change_may_affect_has, also summarizing which :has()
   plan entries the change can move: a 64-bit summary (UINT64_MAX when
   unknown) of the build `serial` names, for layout to note only those.
   With no `node`, every child of `parent` changing at once. */
bool stylesheet_tree_change_has_entries(const Stylesheet *sheet,
                                        lxb_dom_node_t *node,
                                        lxb_dom_node_t *parent,
                                        uint64_t *entries, uint32_t *serial);
bool stylesheet_tree_change_may_affect_has(const Stylesheet *sheet,
                                           lxb_dom_node_t *node,
                                           lxb_dom_node_t *parent);
/* stylesheet_tree_change_has_entries for every child of `parent` at once
   (innerHTML: asked for the old children before they leave and for the new
   ones after they arrive). With *serial a first probe's (not 0), the
   answer is merged into that probe's: the union of the entries, or
   everything (UINT64_MAX, serial 0, true) when the plan was rebuilt
   between them. */
bool stylesheet_children_change_has_entries(const Stylesheet *sheet,
                                            lxb_dom_node_t *parent,
                                            uint64_t *entries,
                                            uint32_t *serial);
typedef enum {
    STYLE_FOCUS_CHANGE_UNSAFE = 0,
    STYLE_FOCUS_CHANGE_OUTLINE_ONLY,
    /*
     * Geometry and every inherited/descendant-visible computed field are
     * unchanged. Only outline, a uniformly painted rounded border and at most
     * one zero-offset unblurred shadow differ. Layout must also prove a
     * retained slot exists before changing the ring.
     */
    STYLE_FOCUS_CHANGE_BORDER_PAINT_ONLY,
    STYLE_FOCUS_CHANGE_INSET_PAINT_ONLY,
    STYLE_FOCUS_CHANGE_OUTSET_PAINT_ONLY,
    STYLE_FOCUS_CHANGE_PSEUDO_TRANSLATION_ONLY,
    /* Plain link label. An inset/outset change may also toggle the
       underline: compare the two text_decoration_state fields. */
    STYLE_FOCUS_CHANGE_UNDERLINE_ONLY,
    /*
     * Only `color` and a solid background colour differ (with the outline),
     * and nothing else consumes the colour (no currentColor border, shadow,
     * mask or background). Layout recolours the retained text that follows
     * the colour (style_focus_color_texts) and the element's background.
     */
    STYLE_FOCUS_CHANGE_COLOR_PAINT_ONLY
} StyleFocusChange;
/* The text a COLOR_PAINT_ONLY focus change recolours: the focused element's
   text children and those of descendants that inherit its colour (`texts`),
   and the text of descendants that keep their own colour (`kept`). An img
   entry stands for its alt text. */
#define STYLE_FOCUS_COLOR_TEXT_LIMIT 32u
typedef struct {
    lxb_dom_node_t *texts[STYLE_FOCUS_COLOR_TEXT_LIMIT];
    lxb_dom_node_t *kept[STYLE_FOCUS_COLOR_TEXT_LIMIT];
    size_t text_count;
    size_t kept_count;
} StyleFocusColorTexts;
typedef struct {
    int dx[2];
    int dy[2];
    uint8_t visibility_changed;
    uint8_t normal_hidden;
    uint8_t focused_hidden;
    uint8_t visibility_alpha[2];
} StyleFocusPseudoTranslation;
static inline bool style_focus_pseudo_changes(
    const StyleFocusPseudoTranslation *change)
{
    return (change->visibility_changed | change->dx[0] | change->dx[1]
            | change->dy[0] | change->dy[1]) != 0;
}
/* A small, absolutely positioned punctuation decoration can retain one
   invisible text command for exact focus-only visibility changes. */
bool style_focus_pseudo_visibility_slot(const Stylesheet *sheet,
                                        const ComputedStyle *style);
StyleFocusChange style_focus_change_classify(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const ComputedStyle *parent, ComputedStyle *normal,
    ComputedStyle *focused);
/* On UNSAFE only the classification and `local` are meaningful. A proof
   may decline before resolving the two candidate styles. A non-null peer
   must be the other end of a journaled, opposite empty-marker change. */
StyleFocusChange style_focus_pseudo_change_classify(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const ComputedStyle *parent, ComputedStyle *normal,
    ComputedStyle *focused, StyleFocusPseudoTranslation *translation,
    bool *local, lxb_dom_node_t *peer);
/* For a COLOR_PAINT_ONLY change of `node` (its styles `normal` and
   `focused`): every descendant either keeps its style in both states or
   differs only by inheriting the colour, and none renders content the
   recolour cannot reach (replaced or form content, list markers, generated
   pseudo-elements). False when not proven within the bounded subtree. */
bool style_focus_color_texts(const Stylesheet *sheet, lxb_dom_node_t *node,
                             const ComputedStyle *normal,
                             const ComputedStyle *focused,
                             StyleFocusColorTexts *texts);
/* Both marker states leave other elements' selector answers unchanged.
   Concrete changes (including unsupported paint) still require full flow. */
bool style_focus_change_is_local(const Stylesheet *sheet, lxb_dom_node_t *node);
/* Conservative proof that toggling this focus marker cannot change any
   custom-property declaration, including inherited/relative effects. */
bool style_focus_custom_properties_unchanged(const Stylesheet *sheet,
                                            lxb_dom_node_t *node);
/* Whether toggling `node`'s focus can restyle no element outside `node`'s
   subtree that `settled` does not accept (it accepts an element only with
   its whole subtree). Proven from the focus rules that can reach other
   elements (rules and custom declarations): each must reach only forward,
   and select no unsettled element in its range in either focus state.
   False when not proven within a bounded walk. */
typedef bool (*StyleFocusSettled)(const lxb_dom_node_t *element,
                                  void *context);
bool style_focus_restyle_confined(const Stylesheet *sheet,
    lxb_dom_node_t *node, StyleFocusSettled settled, void *context);
/* Layout-only second pass for font-metric-dependent `ch` units. */
ComputedStyle style_for_node_with_ch_basis(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const ComputedStyle *parent, int ch_basis);
/* A shown element the browser draws over the page and gives a ::backdrop. */
typedef enum {
    STYLE_TOP_LAYER_NONE,
    STYLE_TOP_LAYER_MODAL,
    STYLE_TOP_LAYER_POPOVER
} StyleTopLayer;
StyleTopLayer style_top_layer(lxb_dom_node_t *node);
#define STYLE_PSEUDO_MARKER_BIT ((uint8_t) 0x80u)
_Static_assert(4u + PSEUDO_AFTER < 7u, "the marker bit is its own");
/* The generated text of a ::marker rule that sets no content. */
extern const char style_marker_default_text[];
/* The lowest z-index such an element is given: modal dialogs follow in the
   order they were shown, popovers are over them all. */
#define STYLE_TOP_LAYER_MODALS 64
#define STYLE_Z_INDEX_RESERVED 128
#define STYLE_TOP_LAYER_Z_INDEX (INT_MAX - STYLE_Z_INDEX_RESERVED + 1)
_Static_assert(STYLE_TOP_LAYER_MODALS + 2 < STYLE_Z_INDEX_RESERVED,
               "the top layer fits above every author's z-index");
/* An author's z-index. The few above it are kept as much lower, so that
   2147483647 stays over 2147483646 and under the top layer. */
#define STYLE_Z_INDEX_LIMIT (STYLE_TOP_LAYER_Z_INDEX - 1)

ComputedStyle style_for_pseudo(const Stylesheet *sheet, lxb_dom_node_t *node,
                               PseudoElement pseudo,
                               const ComputedStyle *parent);
/* Resolves the winning, inherited custom property for CSSOM inspection
   without retaining it in every ComputedStyle. */
bool style_custom_property_value(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, char *output, size_t output_size);
/* Substitutes the var() references in `text` as a declaration of the same
   value on this element would (nested references and fallbacks included).
   False when a reference is invalid or the result does not fit
   `output_size`; the result is never truncated. SVG presentation
   attributes are CSS values resolved through this. */
bool style_resolve_value_on_node(
    const Stylesheet *sheet, lxb_dom_node_t *node, const char *text,
    size_t length, char *output, size_t output_size);
/* Parses a border shorthand, or one part of it, for `edge_mask`; 0 when it is
   not one. A color of UINT32_MAX is currentcolor. */
uint64_t style_parse_border(
    const Stylesheet *sheet, const char *text, size_t length,
    int *width, uint32_t *color, uint8_t *alpha, unsigned *line_style,
    uint64_t edge_mask);

/* Resolves a retained presentation declaration on exactly this element.
   Tilefinch keeps the small SVG paint subset outside ComputedStyle so pages
   without inline SVG pay no per-node memory cost. Presentation attributes
   and SVG inheritance are applied by the inline-SVG consumer. */
bool style_retained_presentation_value(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size);
/* The element's computed transition longhands through the cascade: author
   rules, the style attribute, !important and layers, var() substitution.
   Always succeeds for a valid node; nothing authored yields the initial
   values. */
bool style_transition_computed(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    StyleTransitionComputed *output);
/* The same cascade for callers that read only the property, duration and
   delay lists (the transition watcher's snapshot and discovery): easings
   the stylesheet already validated are recognized but not validated again
   or serialized, and the timing list stays the initial `ease`. */
bool style_transition_computed_untimed(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    StyleTransitionComputed *output);
/* Resolves any declaration deliberately retained outside ComputedStyle.
   This includes the sparse scroll-container and pointer properties as well
   as SVG presentation values. Callers must use a property collected by the
   stylesheet parser; unknown properties deterministically return false. */
/* Drops the long resolved values taken since sheet->long_values was
   `mark`. */
void style_long_values_end(const Stylesheet *sheet,
                           struct StyleLongValue *mark);
/* An element's retained property or custom property of any length: in
   `small`, of STYLE_CUSTOM_RESOLVED_CAPACITY bytes, or kept until
   style_long_values_end. NULL when there is none. */
char *style_retained_property_text(const Stylesheet *sheet,
                                   lxb_dom_node_t *node, const char *name,
                                   size_t name_length, char *small);
char *style_custom_property_text(const Stylesheet *sheet,
                                 lxb_dom_node_t *node, PseudoElement pseudo,
                                 const char *name, size_t name_length,
                                 char *small);
bool style_retained_property_value(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *name, size_t name_length, char *output, size_t output_size);
/* The content size contain-intrinsic-size names in one axis, or 0. */
int style_contain_intrinsic_length(const Stylesheet *sheet,
                                   lxb_dom_node_t *node, bool block_axis);
bool style_retained_pseudo_property_value(
    const Stylesheet *sheet, lxb_dom_node_t *node, PseudoElement pseudo,
    const char *name, size_t name_length, char *output, size_t output_size);
#define STYLE_RETAINED_BOX_VALUE_CAPACITY STYLE_RETAINED_VALUE_CAPACITY
typedef struct {
    uint8_t present_mask;
    char values[4][STYLE_RETAINED_BOX_VALUE_CAPACITY];
} StyleRetainedBoxValues;
/* Resolves a retained physical box shorthand and its four longhands as one
   cascade. This preserves source order between shorthand and longhand rules
   without adding those uncommon values to every ComputedStyle. Values are
   ordered top, right, bottom, left. Optional aliases name an additional
   longhand per physical edge (for writing-mode-aware logical scroll values). */
bool style_retained_box_values(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *shorthand, const char *const aliases[4],
    StyleRetainedBoxValues *output);
typedef struct {
    uint8_t present_mask;
    char values[2][STYLE_RETAINED_BOX_VALUE_CAPACITY];
} StyleRetainedPairValues;
/* Resolves a retained one/two-value shorthand and two named longhands as one
   cascade. Values remain in the shorthand's authored first/second order. */
bool style_retained_pair_values(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    const char *shorthand, const char *first_longhand,
    const char *second_longhand, StyleRetainedPairValues *output);
#define STYLE_RETAINED_PRESENTATION_COUNT 23u
/* The names from this index on are not inherited. */
#define STYLE_RETAINED_PRESENTATION_INHERITED 14u
#define STYLE_RETAINED_PRESENTATION_VALUE_CAPACITY STYLE_RETAINED_VALUE_CAPACITY
typedef struct {
    uint32_t present_mask;
    char values[STYLE_RETAINED_PRESENTATION_COUNT]
               [STYLE_RETAINED_PRESENTATION_VALUE_CAPACITY];
} StyleRetainedPresentationValues;
const char *style_retained_presentation_name(size_t index);
/* Resolves the complete retained SVG paint subset in one bounded cascade
   pass. The inline-SVG consumer uses this to avoid a selector and inline
   declaration scan per property. The result is too large for the stack of a
   recursive caller. */
bool style_retained_presentation_values(
    const Stylesheet *sheet, lxb_dom_node_t *node,
    StyleRetainedPresentationValues *output);
/* Bounded size-container geometry is layout-owned transient scratch rather
   than retained per-node style state. */
bool stylesheet_has_container_queries(const Stylesheet *sheet);
bool style_container_layout_state_begin(Stylesheet *sheet, Budget *budget,
                                        size_t expected_containers);
bool style_container_layout_state_add(Stylesheet *sheet,
                                      lxb_dom_node_t *node,
                                      int content_width,
                                      int content_height,
                                      int padding_horizontal,
                                      int padding_vertical);
/* The same, for a box whose block size layout found auto: a `size`
   container is size-contained (CSS Containment 3), so its queries and cqh
   units answer against `size_contained_height` (its content height laid
   out without its children: min-height, or 0), not the measured content.
   < 0: the block size was definite; the measured height stands. */
bool style_container_layout_state_add_contained(Stylesheet *sheet,
                                                lxb_dom_node_t *node,
                                                int content_width,
                                                int content_height,
                                                int padding_horizontal,
                                                int padding_vertical,
                                                int size_contained_height);
void style_container_layout_state_clear(Stylesheet *sheet);
uint64_t style_container_layout_state_signature(const Stylesheet *sheet);
/* The last layout collected container geometry: the page has container
   queries or container-relative units, possibly only in style attributes. */
bool style_container_layout_state_present(const Stylesheet *sheet);
/* One-pass container queries. A probe layout records each container's
   content box as soon as layout knows it (before its descendants are
   styled), and logs every container-query evaluation it makes. If every
   logged result still holds against the geometry the pass measured, the
   pass is what a rebuild from that geometry would produce, and the rebuild
   is skipped. Evaluations made before a container's box was known, or
   from a measurement size, simply fail the check (the rebuild runs, as
   before). Container-relative units are not logged: such sheets keep the
   probe-and-rebuild. */
/* `owner` identifies the pass: another layout of the same sheet cannot
   take over (or end) a log that is running. */
bool style_container_log_begin(Stylesheet *sheet, Budget *budget,
                               const void *owner);
void style_container_log_end(Stylesheet *sheet, const void *owner);
/* Every logged evaluation agrees with the current geometry, none was
   dropped, and the log ran. Call after the measured geometry is collected. */
bool style_container_log_verified(const Stylesheet *sheet);
void style_container_log_release(Stylesheet *sheet);
bool style_container_log_active(const Stylesheet *sheet);
/* Record the content box of `node` if it establishes a size container.
   Its height stays the one the last measured pass recorded; without one,
   content_height (the size-contained height of a `size` container whose
   block size is auto, see style_container_layout_state_add_contained) is
   the first guess, and < 0 or any other container type answers 0. */
void style_container_live_update(Stylesheet *sheet, lxb_dom_node_t *node,
                                 int content_width, int content_height);
/* Monotonic count of container query and relative-unit consultations. */
uint32_t style_container_consults(const Stylesheet *sheet);
bool computed_style_has_text_underline(const ComputedStyle *style);
bool computed_style_has_ancestor_text_underline(const ComputedStyle *style);
/* A line through the text, declared here or by an ancestor. */
bool computed_style_text_struck(const ComputedStyle *style);
bool computed_style_declares_text_struck(const ComputedStyle *style);
/* Returns false for the computed `auto` value, otherwise writes the bounded
   signed pixel offset. */
bool computed_style_text_underline_offset(const ComputedStyle *style,
                                          int *pixels);
/* Selects the offset belonging to the decoration this compact renderer will
   paint.  An element-originated line wins over a propagated ancestor line. */
bool computed_style_effective_text_underline_offset(
    const ComputedStyle *style, int *pixels);
bool style_selector_matches(lxb_dom_node_t *node, const char *selector,
                            size_t selector_length);
/* Whether a :has() of the sheet can be anchored at the head or <html>, so a
   change inside the head could restyle rendered content (the :has() plan
   against the live head and <html>; true when the plan is bounded). With
   the changed `node` (connected, inside the head), only the :has()
   arguments that can see it count; NULL considers every :has(). */
bool stylesheet_head_scripts_affect_ancestors(
    const Stylesheet *sheet, lxb_dom_node_t *head, lxb_dom_node_t *node);
bool style_selector_matches_scoped(lxb_dom_node_t *node,
                                   const char *selector,
                                   size_t selector_length,
                                   const lxb_dom_node_t *scope);

/* A selector list prepared once for matching against many elements, as a
   querySelector walk does: split at top-level commas, each selector's
   rightmost compound located, and, where the stylesheet's fast-key rule
   finds one, a byte-exact tag, ID or class the element must carry.
   A complete key also proves a match for a single plain tag, ID or class.
   The first attribute the rightmost compound tests is kept too, lowercased
   as the matcher looks it up: an element without it cannot match, and a
   selector that is only `[name]` matches exactly the elements with it.
   Without one, a rightmost compound's `:is()`/`:where()` whose every
   argument's own rightmost compound tests an attribute keeps those names
   (offsets into the text, which spells them in lower case): an element
   carrying none of them cannot match. */
#define STYLE_QUERY_SELECTOR_LIMIT 16u
#define STYLE_QUERY_ATTRIBUTE_CAPACITY 64u
#define STYLE_QUERY_ANY_ATTRIBUTE_LIMIT 4u
typedef struct {
    const char *text;
    size_t length;
    size_t rightmost;
    const char *key;
    size_t key_length;
    SelectorType key_type;
    bool complete_key;
    bool complete_attribute;
    uint8_t attribute_length;
    char attribute[STYLE_QUERY_ATTRIBUTE_CAPACITY];
    uint8_t any_attribute_count;
    uint8_t any_attribute_length[STYLE_QUERY_ANY_ATTRIBUTE_LIMIT];
    uint16_t any_attribute_offset[STYLE_QUERY_ANY_ATTRIBUTE_LIMIT];
} StyleQuerySelector;
typedef struct {
    StyleQuerySelector items[STYLE_QUERY_SELECTOR_LIMIT];
    size_t count;
    /* Where the first selector that did not fit starts. */
    size_t rest;
} StyleQuerySelectorList;
/* False when the list has more selectors than the limit; the caller then
   prepares the text from `rest` on as another list, or matches it
   directly. `text` must outlive the list. */
bool style_query_selector_list_prepare(StyleQuerySelectorList *list,
                                       const char *text, size_t length);
bool style_query_selector_list_matches(const StyleQuerySelectorList *list,
                                       lxb_dom_node_t *node,
                                       const lxb_dom_node_t *scope);
/* The reader's colour-scheme preference, answered to prefers-color-scheme
   media queries (Tilefinch night mode). Process-wide; the parsed stylesheet
   IR cache is keyed on it. Defaults to light. */
void stylesheet_set_prefers_dark_color_scheme(bool dark);
bool stylesheet_prefers_dark_color_scheme(void);
bool stylesheet_media_matches(const Stylesheet *sheet, const char *query,
                              size_t query_length);
/* Like stylesheet_media_matches(), and records on `sheet` whether the query
   consulted the layout viewport (width/height/aspect-ratio/orientation/vw/vh)
   so a later <meta name=viewport> can retarget an unaffected sheet in place. */
bool stylesheet_media_matches_for_parse(Stylesheet *sheet, const char *query,
                                        size_t query_length);
/* Retargets a built sheet's layout viewport in place when no parsed rule or
   media attribute depended on the previous viewport dimensions. */
bool stylesheet_retarget_viewport(Stylesheet *sheet, int viewport_width,
                                  int viewport_height);
/* Same bounded evaluator without a cascade or authored font context. */
/* `device_width` and `device_height`: the screen's size in CSS pixels. */
bool stylesheet_media_matches_viewport(int width, int height, double resolution,
                                       int device_width, int device_height,
                                       const char *query, size_t query_length);
/* CSS.supports(name, value). */
bool stylesheet_supports_declaration(Stylesheet *sheet, const char *name,
                                     size_t name_length, const char *value,
                                     size_t value_length);
bool stylesheet_supports_matches(Stylesheet *sheet, const char *query,
                                 size_t query_length);
/* Parses a standalone CSS color without stylesheet variable resolution.
   Canvas and other non-cascade consumers use this entry point so they share
   the renderer's color grammar without constructing a throwaway sheet. */
bool style_color_parse(const char *text, size_t length,
                       uint32_t *color, uint8_t *alpha);
/* The number a standalone math function gives, to a thousandth; false for
   text without one. */
bool style_number_function_parse(const char *text, size_t length,
                                 double *number);
const StyleDeclaration *stylesheet_rule_declaration(
    const Stylesheet *sheet, const StyleRule *rule);
bool stylesheet_materialize_declaration(Stylesheet *sheet,
                                        uint32_t declaration_index,
                                        uint8_t image_source_slot);
/* Decodes a declaration's parsed values into `values`. A declaration that
   does not belong to `sheet` decodes as all-zero values (nothing set). */
void stylesheet_declaration_values(const Stylesheet *sheet,
                                   const StyleDeclaration *declaration,
                                   ComputedStyle *values);
/* Indices of the rules whose declarations can give an element an RTL
   direction or a bidi override (var()-deferred ones conservatively). With
   rtl_markup_absent (no element has dir="rtl"), rules whose selector
   requires [dir=rtl] outside a functional pseudo-class are left out: they
   cannot match. False when more than `capacity` exist. */
bool stylesheet_direction_change_rules(const Stylesheet *sheet,
                                       bool rtl_markup_absent,
                                       size_t *indices, size_t capacity,
                                       size_t *count);
/* Whether declaration text (a style attribute or a deferred block) can
   give an element an RTL direction or a bidi override: it declares
   `direction` with a value other than ltr or a CSS-wide keyword, or
   `unicode-bidi` with a value other than normal, embed, isolate,
   plaintext or a CSS-wide keyword. var() and unparsed values count. */
bool style_declarations_may_change_direction(const char *text, size_t length);
bool stylesheet_rule_index_matches(const Stylesheet *sheet, size_t index,
                                   lxb_dom_node_t *node);
bool stylesheet_rule_indices_match_node(const Stylesheet *sheet,
                                        const size_t *indices, size_t count,
                                        lxb_dom_node_t *node);
size_t stylesheet_retained_bytes(const Stylesheet *sheet);
/* Resolve a packed fixed/percentage/math length against its CSS percentage
   basis.  This is allocation-free and leaves keyword handling to the
   property-specific caller. */
bool style_length_resolve(const Stylesheet *sheet, StyleLength value,
                          int reference, int *pixels);
/* What rounding to a whole pixel took from a positive length that depends on
   a percentage, in 64ths of a pixel: negative when it was rounded up. */
int style_length_fraction(const Stylesheet *sheet, StyleLength value,
                          int reference);
/* Callback supplying CSS anchor() and anchor-size() values in Q8 pixels
   during layout of an anchor-positioned box. Return false when the target
   anchor is missing or invalid for the property axis. */
typedef bool (*StyleAnchorLengthResolver)(
    void *opaque, bool is_size, uint8_t anchor_name_id,
    uint8_t side_or_size, int32_t percent_q16, int64_t *pixels_q8);
bool style_length_resolve_anchor(
    const Stylesheet *sheet, StyleLength value, int reference,
    StyleAnchorLengthResolver resolver, void *resolver_opaque, int *pixels);
bool style_length_uses_anchor(const Stylesheet *sheet, StyleLength value);
uint32_t stylesheet_anchor_name_hash(const Stylesheet *sheet,
                                     uint8_t anchor_name_id);
uint32_t style_anchor_ident_hash(const char *name, size_t length);
const StylePositionTryRule *stylesheet_position_try_find(
    const Stylesheet *sheet, uint32_t name_hash);
/* Apply a @position-try rule's declarations to `style`, the computed style
   of `node`, the box the rule is tried on: var() reads that element's
   custom properties and font-relative lengths its font size. */
void stylesheet_position_try_apply(const Stylesheet *sheet,
                                   const StylePositionTryRule *rule,
                                   lxb_dom_node_t *node,
                                   ComputedStyle *style);
/* Translation percentages and bounded calc() lengths use the final border box. */
/* The rest of a transform (StylePaintStack.turn), or NULL for none. */
const float *style_transform_turn(const Stylesheet *sheet,
                                  const ComputedStyle *style);
void style_transform_resolve_translation(const Stylesheet *sheet,
    const ComputedStyle *style, int width, int height, int *x, int *y);
/* The whole transform as "matrix(a, b, c, d, x, y)" for a box of that size;
   returns what snprintf does. */
int style_transform_matrix_text(const Stylesheet *sheet,
                                const ComputedStyle *style, int width,
                                int height, char *value, size_t capacity);
/* Parses a CSS length into used pixels for sparse, non-cascade consumers.
   Percentages are returned as their numeric percentage and marked through
   percent; callers apply the property-specific reference basis. */
int style_parse_length(const Stylesheet *sheet, const char *text,
                       size_t length, int fallback, bool *percent);

#endif
