#ifndef TILEFINCH_STYLE_VALUES_INTERNAL_H
#define TILEFINCH_STYLE_VALUES_INTERNAL_H

/* Value-parser internals of the style subsystem: property-presence masks,
   the packed length/math tags and math programs, image-source and
   text-decoration encodings, the span helpers, Grid template storage, and
   the prototypes of the value parsers (style_math.c, style_values.c).
   Part of style_internal.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tilefinch/style.h"
#include "style_cssom.h"

#include <ctype.h>
#include <string.h>

typedef enum {
    STYLE_IMAGE_REFERRER_DEFAULT = 0,
    STYLE_IMAGE_REFERRER_NO_REFERRER,
    STYLE_IMAGE_REFERRER_NO_REFERRER_WHEN_DOWNGRADE,
    STYLE_IMAGE_REFERRER_ORIGIN,
    STYLE_IMAGE_REFERRER_ORIGIN_WHEN_CROSS_ORIGIN,
    STYLE_IMAGE_REFERRER_SAME_ORIGIN,
    STYLE_IMAGE_REFERRER_STRICT_ORIGIN,
    STYLE_IMAGE_REFERRER_STRICT_ORIGIN_WHEN_CROSS_ORIGIN,
    STYLE_IMAGE_REFERRER_UNSAFE_URL
} StyleImageReferrerPolicy;

typedef struct {
    char *base_url;
    uint8_t referrer_policy;
} StyleImageSourceContext;

struct StyleImageSources {
    StyleImageSourceContext *items;
    size_t count;
    size_t capacity;
    size_t retained_base_bytes;
};

/* ComputedStyle continues to expose a plain NUL-terminated pointer. The
   bytes immediately before it retain the bounded length and source slot. */
typedef struct {
    uint16_t length;
    uint8_t source_slot;
    char reference[];
} StyleImageReference;

struct StyleMathProgram {
    uint16_t first;
    uint8_t count;
    uint8_t stack_depth;
    uint32_t hash;
};

#define STYLE_LENGTH_PERCENT_TAG INT32_C(0x20000000)
#define STYLE_LENGTH_PROGRAM_TAG INT32_C(0x40000000)
#define STYLE_LENGTH_PERCENT_BIAS INT32_C(0x10000000)
#define STYLE_LENGTH_PERCENT_END INT32_C(0x3fffffff)
#define STYLE_LENGTH_PROGRAM_END INT32_C(0x4000ffff)
#define STYLE_MATH_Q16 INT64_C(65536)
#define STYLE_MATH_SOURCE_CAPACITY 256u
/* style_resolve_value() buffers. A declaration whose var()-substituted
   value does not fit its buffer is dropped, so each parser resolves into
   the class of the longest value its property can take:
   - STYLE_CUSTOM_RESOLVED_CAPACITY (style.h): open-ended values, i.e.
     shorthands, lists, several components, functions (colours, images,
     shapes, transforms), strings and names;
   - STYLE_MATH_SOURCE_CAPACITY: one number, length or angle, which a math
     function may spell (the math compiler refuses longer source), or one
     of the property's keywords;
   - STYLE_KEYWORD_RESOLVED_CAPACITY: values made of keywords only (the
     longest, such as text-transform's `full-width full-size-kana
     capitalize`, are under 40 bytes), and comparisons against a keyword.
   Narrower named classes tied to storage (STYLE_GRID_AREA_NAME_CAPACITY,
   STYLE_RETAINED_VALUE_CAPACITY) document their own bound. These are
   stack buffers in leaf parsers reached through the property table, so a
   buffer is live only for its own declaration. */
#define STYLE_KEYWORD_RESOLVED_CAPACITY 96u
/* ComputedStyle.transform_scale_q14 is Q14 (16384 = 1.0) and clamps at
   255/64 (3.98x), the largest factor the retained display list draws. */
#define STYLE_TRANSFORM_SCALE_Q14_ONE 16384u
#define STYLE_TRANSFORM_SCALE_Q14_MAX 65280u

/* Property-presence masks for ComputedStyle/StyleDeclaration.  The low
   64 bits live in `mask`, the S2_* bits in `mask_high`. */
#define S_DISPLAY        (UINT64_C(1) << 0)
#define S_COLOR          (UINT64_C(1) << 1)
#define S_BACKGROUND     (UINT64_C(1) << 2)
#define S_FONT_SCALE     (UINT64_C(1) << 3)
#define S_LINE_HEIGHT    (UINT64_C(1) << 4)
#define S_MARGIN_TOP     (UINT64_C(1) << 5)
#define S_MARGIN_RIGHT   (UINT64_C(1) << 6)
#define S_MARGIN_BOTTOM  (UINT64_C(1) << 7)
#define S_MARGIN_LEFT    (UINT64_C(1) << 8)
#define S_PADDING_TOP    (UINT64_C(1) << 9)
#define S_PADDING_RIGHT  (UINT64_C(1) << 10)
#define S_PADDING_BOTTOM (UINT64_C(1) << 11)
#define S_PADDING_LEFT   (UINT64_C(1) << 12)
#define S_GAP            (UINT64_C(1) << 13)
#define S_FLEX_DIRECTION (UINT64_C(1) << 14)
#define S_FLEX_WRAP      (UINT64_C(1) << 15)
#define S_WIDTH          (UINT64_C(1) << 16)
#define S_VISIBILITY     (UINT64_C(1) << 17)
#define S_POSITION       (UINT64_C(1) << 18)
#define S_FONT_FAMILY    (UINT64_C(1) << 19)
#define S_FONT_WEIGHT    (UINT64_C(1) << 20)
#define S_FLEX_GROW      (UINT64_C(1) << 21)
#define S_FLEX_SHRINK    (UINT64_C(1) << 22)
#define S_FLEX_BASIS     (UINT64_C(1) << 23)
#define S_BORDER_TOP     (UINT64_C(1) << 24)
#define S_BORDER_RIGHT   (UINT64_C(1) << 25)
#define S_BORDER_BOTTOM  (UINT64_C(1) << 26)
#define S_BORDER_LEFT    (UINT64_C(1) << 27)
#define S_BORDER_COLOR   (UINT64_C(1) << 28)
#define S_HEIGHT         (UINT64_C(1) << 29)
#define S_MIN_WIDTH      (UINT64_C(1) << 30)
#define S_MIN_HEIGHT     (UINT64_C(1) << 31)
#define S_ALIGN_ITEMS    (UINT64_C(1) << 32)
#define S_MASK_IMAGE     (UINT64_C(1) << 33)
#define S_LIST_STYLE     (UINT64_C(1) << 34)
#define S_JUSTIFY_CONTENT (UINT64_C(1) << 35)
#define S_CONTENT         (UINT64_C(1) << 36)
#define S_TOP             (UINT64_C(1) << 37)
#define S_RIGHT           (UINT64_C(1) << 38)
#define S_BOTTOM          (UINT64_C(1) << 39)
#define S_LEFT            (UINT64_C(1) << 40)
#define S_FONT_STYLE      (UINT64_C(1) << 41)
#define S_WORD_SPACING    (UINT64_C(1) << 42)
#define S_VERTICAL_ALIGN  (UINT64_C(1) << 43)
#define S_BORDER_RADIUS   (UINT64_C(1) << 44)
#define S_OVERFLOW_X      (UINT64_C(1) << 45)
#define S_OVERFLOW_Y      (UINT64_C(1) << 46)
#define S_MAX_WIDTH       (UINT64_C(1) << 47)
#define S_MAX_HEIGHT      (UINT64_C(1) << 48)
#define S_BOX_SIZING      (UINT64_C(1) << 49)
#define S_Z_INDEX         (UINT64_C(1) << 50)
#define S_OPACITY         (UINT64_C(1) << 51)
#define S_TRANSFORM       (UINT64_C(1) << 52)
#define S_TEXT_ALIGN      (UINT64_C(1) << 53)
#define S_WHITE_SPACE     (UINT64_C(1) << 54)
#define S_ROW_GAP         (UINT64_C(1) << 55)
#define S_GRID_COLUMNS    (UINT64_C(1) << 56)
#define S_ASPECT_RATIO    (UINT64_C(1) << 57)
#define S_BACKGROUND_IMAGE (UINT64_C(1) << 58)
#define S_BACKGROUND_SIZE  (UINT64_C(1) << 59)
#define S_OBJECT_FIT       (UINT64_C(1) << 60)
#define S_OVERFLOW_WRAP    (UINT64_C(1) << 61)
#define S_WORD_BREAK       (UINT64_C(1) << 62)
#define S_LETTER_SPACING   (UINT64_C(1) << 63)

#define S2_ALIGN_SELF      (UINT64_C(1) << 0)
#define S2_ALIGN_CONTENT   (UINT64_C(1) << 1)
#define S2_ORDER           (UINT64_C(1) << 2)
#define S2_GRID_COLUMN_START (UINT64_C(1) << 3)
#define S2_GRID_COLUMN_END   (UINT64_C(1) << 4)
#define S2_GRID_COLUMN_SPAN  (UINT64_C(1) << 5)
#define S2_FLOAT             (UINT64_C(1) << 6)
#define S2_CLEAR             (UINT64_C(1) << 7)
#define S2_CLIP_RECT         (UINT64_C(1) << 8)
#define S2_BACKGROUND_POSITION (UINT64_C(1) << 9)
#define S2_TEXT_INDENT         (UINT64_C(1) << 10)
#define S2_TEXT_DECORATION     (UINT64_C(1) << 11)
#define S2_TEXT_UNDERLINE_OFFSET (UINT64_C(1) << 12)
#define S2_BACKGROUND_REPEAT     (UINT64_C(1) << 13)
#define S2_BOX_SHADOW            (UINT64_C(1) << 14)
#define S2_APPEARANCE            (UINT64_C(1) << 15)
#define S2_TEXT_TRANSFORM         (UINT64_C(1) << 16)
#define S2_GRID_UNIFORM_ROWS      (UINT64_C(1) << 17)
#define S2_GRID_ROW_START         (UINT64_C(1) << 18)
#define S2_GRID_ROW_END           (UINT64_C(1) << 19)
#define S2_GRID_ROW_SPAN          (UINT64_C(1) << 20)
#define S2_TABLE_LAYOUT           (UINT64_C(1) << 21)
#define S2_PERSPECTIVE            (UINT64_C(1) << 22)
#define S2_FILTER                 (UINT64_C(1) << 23)
#define S2_CONTAIN                (UINT64_C(1) << 24)
#define S2_WILL_CHANGE            (UINT64_C(1) << 25)
#define S2_POINTER_EVENTS         (UINT64_C(1) << 26)
#define S2_GRID_AUTO_FLOW         (UINT64_C(1) << 27)
#define S2_JUSTIFY_SELF           (UINT64_C(1) << 28)
#define S2_GRID_AUTO_COLUMNS      (UINT64_C(1) << 29)
#define S2_GRID_AUTO_ROWS         (UINT64_C(1) << 30)
#define S2_OVERFLOW_CLIP_MARGIN   (UINT64_C(1) << 31)
#define S2_TEXT_OVERFLOW          (UINT64_C(1) << 32)
#define S2_OUTLINE_COLOR          (UINT64_C(1) << 33)
#define S2_OUTLINE_STYLE          (UINT64_C(1) << 34)
#define S2_OUTLINE_OFFSET         (UINT64_C(1) << 35)
#define S2_CLIP_PATH              (UINT64_C(1) << 36)
#define S2_LIST_STYLE_IMAGE       (UINT64_C(1) << 37)
#define S2_BORDER_COLLAPSE        (UINT64_C(1) << 38)
#define S2_BORDER_COLOR_TOP       (UINT64_C(1) << 39)
#define S2_BORDER_COLOR_RIGHT     (UINT64_C(1) << 40)
#define S2_BORDER_COLOR_BOTTOM    (UINT64_C(1) << 41)
#define S2_BORDER_COLOR_LEFT      (UINT64_C(1) << 42)
#define S2_BORDER_LINE_TOP        (UINT64_C(1) << 43)
#define S2_BORDER_LINE_RIGHT      (UINT64_C(1) << 44)
#define S2_BORDER_LINE_BOTTOM     (UINT64_C(1) << 45)
#define S2_BORDER_LINE_LEFT       (UINT64_C(1) << 46)
#define S2_WRITING_MODE           (UINT64_C(1) << 47)
#define S2_COUNTER_RESET          (UINT64_C(1) << 48)
#define S2_COUNTER_INCREMENT      (UINT64_C(1) << 49)
#define S2_COUNTER_SET            (UINT64_C(1) << 50)
#define S2_QUOTES                 (UINT64_C(1) << 51)
#define S2_LIST_STYLE_POSITION    (UINT64_C(1) << 52)
#define S2_OBJECT_POSITION        (UINT64_C(1) << 53)
#define S2_DIRECTION              (UINT64_C(1) << 54)
#define S2_UNICODE_BIDI           (UINT64_C(1) << 55)
#define S2_SCROLLBAR_GUTTER       (UINT64_C(1) << 56)
#define S2_JUSTIFY_ITEMS          (UINT64_C(1) << 57)
#define S2_GRID_TEMPLATE_AREAS    (UINT64_C(1) << 58)
#define S2_GRID_AREA_NAME         (UINT64_C(1) << 59)
#define S2_BACKGROUND_BOX         (UINT64_C(1) << 60)
#define S2_MASK_POSITION          (UINT64_C(1) << 61)
#define S2_MASK_REPEAT            (UINT64_C(1) << 62)
#define S2_MASK_SIZE              (UINT64_C(1) << 63)
#define S2_BORDER_COLOR_ALL \
    (S2_BORDER_COLOR_TOP | S2_BORDER_COLOR_RIGHT \
     | S2_BORDER_COLOR_BOTTOM | S2_BORDER_COLOR_LEFT)
#define S2_BORDER_LINE_ALL \
    (S2_BORDER_LINE_TOP | S2_BORDER_LINE_RIGHT \
     | S2_BORDER_LINE_BOTTOM | S2_BORDER_LINE_LEFT)

#define STYLE_TEXT_DECORATION_OWN UINT16_C(0x0001)
#define STYLE_TEXT_DECORATION_ANCESTOR UINT16_C(0x0002)
/* Properties that `inherit` copies from the parent's computed value field for
   field; the others with an inherit bit have their own rule. */
#define S_INHERIT_COPIED \
    (S_MARGIN_TOP | S_MARGIN_RIGHT | S_MARGIN_BOTTOM | S_MARGIN_LEFT \
     | S_PADDING_TOP | S_PADDING_RIGHT | S_PADDING_BOTTOM | S_PADDING_LEFT \
     | S_GAP | S_ROW_GAP | S_FLEX_DIRECTION | S_FLEX_WRAP | S_FLEX_GROW \
     | S_FLEX_SHRINK | S_FLEX_BASIS | S_WIDTH | S_HEIGHT | S_MIN_WIDTH \
     | S_MIN_HEIGHT | S_MAX_WIDTH | S_MAX_HEIGHT | S_POSITION | S_TOP \
     | S_RIGHT | S_BOTTOM | S_LEFT | S_OVERFLOW_X | S_OVERFLOW_Y \
     | S_ALIGN_ITEMS | S_JUSTIFY_CONTENT | S_ASPECT_RATIO \
     | S_VERTICAL_ALIGN | S_OBJECT_FIT | S_GRID_COLUMNS | S_OVERFLOW_WRAP \
     | S_WORD_BREAK | S_LIST_STYLE)
/* Those of the others whose handlers leave an earlier `inherit` standing. */
#define S_INHERIT_KEPT \
    (S_COLOR | S_BACKGROUND | S_BACKGROUND_IMAGE | S_Z_INDEX | S_OPACITY \
     | S_BORDER_RADIUS)
/* `revert` takes these back from the browser's own style of the element.
   S_REVERT_MARK in an inherit mask, a bit no inheriting declaration sets,
   says the block holds one: the properties of that mask that are not in the
   declaration's own revert, and the others inherit. text-decoration-line has
   no inherit bit, so it has a second unused one. */
#define S_REVERTED \
    (S_DISPLAY | S_COLOR | S_FONT_SCALE | S_FONT_FAMILY | S_FONT_WEIGHT \
     | S_FONT_STYLE | S_LINE_HEIGHT | S_MARGIN_ALL | S_PADDING_ALL \
     | S_VERTICAL_ALIGN | S_TEXT_ALIGN | S_WHITE_SPACE | S_LIST_STYLE \
     | S_BOX_SIZING)
#define S_REVERT_MARK S_TRANSFORM
#define S_REVERT_DECORATION S_BACKGROUND_SIZE
/* Declaration-only CSS-wide value; resolved before publication. */
#define STYLE_TEXT_DECORATION_INHERIT UINT16_C(0x1000)
/* Declaration-only as well: the shorthand, which resets the line's look. */
#define STYLE_TEXT_DECORATION_SHORTHAND UINT16_C(0x0080)
/* The own offset counts STYLE_TEXT_OFFSET_EM_PARTS of an em, until the end
   of the cascade. */
#define STYLE_TEXT_OFFSET_EM UINT16_C(0x8000)
#define STYLE_TEXT_OFFSET_EM_PARTS 24
#define STYLE_TEXT_STRUCK_OWN UINT16_C(0x2000)
#define STYLE_TEXT_STRUCK_ANCESTOR UINT16_C(0x4000)
#define STYLE_TEXT_OFFSET_SHIFT 2
#define STYLE_TEXT_OFFSET_MASK UINT16_C(0x007c)
#define STYLE_ANCESTOR_TEXT_OFFSET_SHIFT 7
#define STYLE_ANCESTOR_TEXT_OFFSET_MASK UINT16_C(0x0f80)

#define S_MARGIN_ALL (S_MARGIN_TOP | S_MARGIN_RIGHT | S_MARGIN_BOTTOM | S_MARGIN_LEFT)
#define S_PADDING_ALL (S_PADDING_TOP | S_PADDING_RIGHT | S_PADDING_BOTTOM | S_PADDING_LEFT)
#define S_BORDER_ALL (S_BORDER_TOP | S_BORDER_RIGHT | S_BORDER_BOTTOM | S_BORDER_LEFT)

/* Small helpers shared across the style translation units. */

/* The looping span helpers are defined once, out of line, in
   style_spans.c: as static inline functions every style object laid out
   its own copy (seven of trim), spreading one hot routine across the
   I-cache. The short names below forward to them. span_equal and
   span_starts stay inline: their callers pass literals whose strlen()
   folds away. */
void style_trim(const char **text, size_t *length);
bool style_span_case_equal(const char *text, size_t length,
                           const char *wanted);
bool style_span_contains_text(const char *text, size_t length,
                              const char *wanted);

/* Text kept until style_long_values_end; NULL when memory refuses. */
char *style_long_value(const Stylesheet *sheet, size_t size);
/* A value's resolved text: in `small`, of STYLE_CUSTOM_RESOLVED_CAPACITY
   bytes, or a style_long_value when it is longer. NULL when it is invalid. */
char *style_resolve_text(const Stylesheet *sheet, const char *text,
                         size_t length, char *small);
/* The first place in text that holds the lower-case ASCII `wanted` in any
   case, or NULL. The PSP's C library declares no strcasestr. */
const char *style_find_ignoring_case(const char *text, const char *wanted);
/* Whether a value has a color that depends on the element's own color or
   color scheme and is not just the keyword. */
bool style_value_uses_element_color(const char *text, size_t length);
/* A color inside another value, where currentcolor is read as a color. */
bool style_parse_component_color(const Stylesheet *sheet, const char *text,
                                 size_t length, uint32_t *color,
                                 uint8_t *alpha);

bool span_equal(const char *text, size_t length, const char *wanted);

/* snprintf(output, size, "%s", text) without the formatter: copies at most
   size - 1 bytes and always terminates (nothing when size is 0). */
static inline void style_copy_text(char *output, size_t size,
                                   const char *text)
{
    if (output == NULL || size == 0) return;
    size_t length = text == NULL ? 0 : strlen(text);
    if (length >= size) length = size - 1u;
    if (length != 0) memcpy(output, text, length);
    output[length] = '\0';
}

/* The span's first "var(" of a custom property, in any case, or its end. */
const char *style_find_var(const char *text, size_t length);

/* Whether the exact bytes of `wanted` occur anywhere in the span. */
static inline bool span_contains_text(const char *text, size_t length,
                                      const char *wanted)
{
    return style_span_contains_text(text, length, wanted);
}

/* ASCII case-insensitive equality of the span and `wanted`. */
static inline bool span_case_equal(const char *text, size_t length,
                                   const char *wanted)
{
    return style_span_case_equal(text, length, wanted);
}

static inline bool span_starts(const char *text, size_t length,
                                     const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    return length >= wanted_length && memcmp(text, wanted, wanted_length) == 0;
}

/* Drops leading and trailing white space from the span. */
static inline void trim(const char **text, size_t *length)
{
    style_trim(text, length);
}

static inline bool name_character(char value)
{
    return isalnum((unsigned char) value) || value == '-' || value == '_'
           || (unsigned char) value >= 0x80u;
}

static inline unsigned style_text_offset_code(const ComputedStyle *style,
                                              unsigned shift, uint16_t mask)
{
    return style == NULL ? 0u
        : (unsigned) ((style->text_decoration_state & mask) >> shift);
}

static inline void style_set_text_offset_code(ComputedStyle *style,
                                              unsigned code, unsigned shift,
                                              uint16_t mask)
{
    if (style == NULL) return;
    style->text_decoration_state = (uint16_t) (
        (style->text_decoration_state & ~mask)
        | (((uint16_t) code << shift) & mask));
}

static inline void style_set_text_underline(ComputedStyle *style,
                                            bool underline)
{
    if (style == NULL) return;
    if (underline) {
        style->text_decoration_state |= STYLE_TEXT_DECORATION_OWN;
    } else {
        style->text_decoration_state &= ~STYLE_TEXT_DECORATION_OWN;
    }
}

static inline void style_set_text_struck(ComputedStyle *style, bool struck)
{
    if (style == NULL) return;
    if (struck) {
        style->text_decoration_state |= STYLE_TEXT_STRUCK_OWN;
    } else {
        style->text_decoration_state &= ~STYLE_TEXT_STRUCK_OWN;
    }
}

static inline void style_inherit_text_struck(ComputedStyle *style,
                                             const ComputedStyle *parent)
{
    if (computed_style_text_struck(parent))
        style->text_decoration_state |= STYLE_TEXT_STRUCK_ANCESTOR;
}

static inline void style_set_ancestor_text_decoration(ComputedStyle *style,
                                                      bool underline,
                                                      unsigned offset_code)
{
    if (style == NULL) return;
    if (underline) {
        style->text_decoration_state |= STYLE_TEXT_DECORATION_ANCESTOR;
    } else {
        style->text_decoration_state &= ~STYLE_TEXT_DECORATION_ANCESTOR;
        offset_code = 0;
    }
    style_set_text_offset_code(style, offset_code,
                               STYLE_ANCESTOR_TEXT_OFFSET_SHIFT,
                               STYLE_ANCESTOR_TEXT_OFFSET_MASK);
}

static inline bool style_decode_text_offset(unsigned code, int *pixels)
{
    if (code == 0) return false;
    if (pixels != NULL) *pixels = (int) code - 16;
    return true;
}

typedef struct {
    uint8_t name_id;
    uint8_t row_start;
    uint8_t row_end;
    uint8_t column_start;
    uint8_t column_end;
} StyleGridAreaRect;

typedef struct {
    uint8_t rows;
    uint8_t columns;
    uint8_t area_count;
    StyleGridAreaRect *areas;
} StyleGridAreaTemplate;

typedef struct {
    uint8_t track_count;
    uint8_t subgrid;
    /* The tracks repeat(auto-fill/auto-fit) repeats: held twice, so that the
       line between two repetitions exists. Zero tracks when there are none. */
    uint8_t repeat_start;
    uint8_t repeat_tracks;
    union {
        uint8_t repeat_fits;
        uint8_t subgrid_lines; /* One copy of a name-only auto-fill group. */
    };
    uint8_t line_names[GRID_TRACK_REPEAT_LIMIT + 1]
                      [STYLE_GRID_LINE_NAMES_PER_LINE];
    uint8_t track_types[GRID_TRACK_REPEAT_LIMIT];
    uint16_t track_values[GRID_TRACK_REPEAT_LIMIT];
    uint16_t track_minimums[GRID_TRACK_REPEAT_LIMIT];
    uint8_t automatic_minimums[(GRID_TRACK_REPEAT_LIMIT + 7u) / 8u];
} StyleGridTrackTemplate;

#define STYLE_GRID_TRACK_BLOCK_SIZE 4u
#define STYLE_GRID_TRACK_BLOCK_COUNT \
    ((STYLE_GRID_TRACK_TEMPLATE_LIMIT + STYLE_GRID_TRACK_BLOCK_SIZE - 1u) \
     / STYLE_GRID_TRACK_BLOCK_SIZE)

struct StyleGridTrackStorage {
    /* Blocks preserve template addresses while keeping ordinary non-Grid
       stylesheets at zero track-storage cost. */
    StyleGridTrackTemplate **blocks;
    size_t count;
    size_t capacity;
};

static inline StyleGridTrackTemplate *style_grid_track_storage_slot(
    StyleGridTrackStorage *storage, size_t index)
{
    if (storage == NULL || index >= STYLE_GRID_TRACK_TEMPLATE_LIMIT) {
        return NULL;
    }
    size_t block_index = index / STYLE_GRID_TRACK_BLOCK_SIZE;
    if (storage->blocks == NULL || block_index >= storage->capacity) {
        return NULL;
    }
    StyleGridTrackTemplate *block = storage->blocks[block_index];
    return block == NULL
        ? NULL : &block[index % STYLE_GRID_TRACK_BLOCK_SIZE];
}

static inline const StyleGridTrackTemplate *
style_grid_track_storage_const_slot(
    const StyleGridTrackStorage *storage, size_t index)
{
    return style_grid_track_storage_slot(
        (StyleGridTrackStorage *) storage, index);
}

typedef char *StyleGridName;

struct StyleGridAreas {
    /* Grown as declarations add entries; each name and each template's
       areas are allocations of their own. */
    StyleGridName *names;
    StyleGridName *line_names;
    StyleGridAreaTemplate *templates;
    uint8_t name_count, name_capacity;
    uint8_t line_name_count, line_name_capacity;
    uint8_t template_count, template_capacity;
};

_Static_assert(sizeof(StyleGridAreaRect) == 5,
               "named Grid area rectangles must remain compact");
/* 31 tracks with up to four names per line, allocated four at a time only by
   stylesheets that declare track lists. */
_Static_assert(sizeof(StyleGridTrackTemplate) == 292,
               "Grid track templates must remain compact");
/* CSS initial font size and the engine's used-font-size clamp (px). */
#define STYLE_DEFAULT_FONT_PX 16
#define STYLE_GENERATED_SCALAR_LENGTH UINT8_MAX
#define STYLE_FONT_MIN_PX 6
#define STYLE_FONT_MAX_PX TILEFINCH_FONT_RASTER_PIXEL_LIMIT

/* The used size of a 26.6 computed one. Zero is a size of its own: the text
   has no ink and no advance, while a child can set its own size. */
static inline int style_used_font_size_fixed(int fixed)
{
    if (fixed <= 0) return 0;
    if (fixed < STYLE_FONT_MIN_PX * 64) return STYLE_FONT_MIN_PX * 64;
    return fixed > STYLE_FONT_MAX_PX * 64 ? STYLE_FONT_MAX_PX * 64 : fixed;
}

/* ComputedStyle is retained per cached node; its packing is a PSP memory
   commitment (see the field comments in tilefinch/style.h). */
_Static_assert(STYLE_LAYER_LIMIT < UINT8_MAX && SELECTOR_ID < 4
               && PSEUDO_COUNT <= 8, "check packed rule fields");
#if UINTPTR_MAX == UINT64_MAX
_Static_assert(sizeof(ComputedStyle) == 368,
               "ComputedStyle packing changed; update the PSP budget notes");
_Static_assert(sizeof(StyleRule) == 32, "check retained rule size");
#else
_Static_assert(sizeof(ComputedStyle) == 344,
               "ComputedStyle PSP packing changed; remeasure the style budget");
_Static_assert(sizeof(StyleRule) == 28, "check retained rule size");
#endif

/* Cross-translation-unit prototypes.  These functions were file-local
   statics before the style.c decomposition; they remain internal to the
   style subsystem. */

bool style_resolve_value(const Stylesheet *sheet, const char *text,
                         size_t length, char *output, size_t output_size,
                         unsigned depth);

/* style_math.c */
bool parse_style_length(Stylesheet *sheet, const char *text, size_t length,
                        StyleLength *value, bool *has_percent);
bool parse_style_length_flags(Stylesheet *sheet, const char *text,
                              size_t length, uint8_t allow_anchor,
                              StyleLength *value, bool *has_percent);
bool parse_dimension_length(Stylesheet *sheet, const char *text,
                            size_t length, StyleLength *value,
                            bool *has_percent);
bool parse_dimension_length_flags(Stylesheet *sheet, const char *text,
                                  size_t length, uint8_t allow_anchor,
                                  StyleLength *value, bool *has_percent);
void style_math_restore(Stylesheet *sheet, size_t program_count,
                        size_t instruction_count);
void computed_style_format_length(char *output, size_t output_size,
                                  const Stylesheet *sheet, int length,
                                  bool percent);
bool style_keyword(const Stylesheet *sheet, const char *text, size_t length,
                   const char *keyword);
bool style_math_resolve_instructions(const StyleMathInstruction *instructions,
                                     size_t count, uint8_t stack_depth,
                                     int reference, int *pixels);

/* A container condition (the @container prelude after its name) for the
   element `node` and its content box of width x height, with the media
   condition grammar; vw/vh lengths resolve against the viewport. A
   top-level comma separates alternatives. A condition with an unknown
   feature is false, whatever else it holds: no container answers it. */
bool style_container_condition_matches(const Stylesheet *sheet,
                                       lxb_dom_node_t *node,
                                       const char *text, size_t length,
                                       int width, int height,
                                       int viewport_width, int viewport_height);
bool style_math_resolve_media_length(const char *text, size_t length,
                                      int width, int height, int32_t *pixels_q8);
bool style_parse_letter_spacing(const Stylesheet *sheet, const char *text,
                               size_t length, int16_t *fixed);
/* A margin or inset side: whole pixels, a whole percentage, or the packed
   length that resolve_margin settles against the containing width. */
bool style_parse_margin_length(const Stylesheet *sheet, const char *text,
                               size_t length, int *value, bool *percent);
int style_parse_length(const Stylesheet *sheet, const char *text,
                       size_t length, int fallback, bool *percent);

/* style_values.c */
bool style_length_is_auto(const Stylesheet *sheet, const char *text, size_t length);
/* A border color; `currentcolor` gives UINT32_MAX, resolved when used. */
bool style_parse_border_color(const Stylesheet *sheet, const char *text,
                              size_t length, uint32_t *color, uint8_t *alpha);

/* The one <line-width> keyword map (thin 1, medium 3, thick 5 px, as
   Chrome draws them), shared by border-width, outline-width and the
   border and outline shorthands; ASCII case-insensitive. */
bool style_line_width_keyword(const char *text, size_t length, int *width);
/* A <line-width> in whole pixels, -1 for any other value. */
int style_parse_line_width(const Stylesheet *sheet, const char *text,
                           size_t length);
/* The word (tilefinch/style.h) of the four corners, or of `corner` alone when
   it is less than 4; false for an invalid value. */
bool style_radius_tokens(const Stylesheet *sheet, const char *text,
                         size_t length, unsigned corner, int *code);
/* A CSS-wide keyword that gives a property that is not inherited its initial
   value. */
bool style_reset_keyword(const char *value, size_t length);
/* Reads a border-image value, or a longhand of it from `section` on: 0 for
   the slice, 1 the width, 2 the outset. */
void style_border_picture_read(Stylesheet *sheet, const char *value,
                               unsigned section, void *picture);
bool style_border_image_gradient(Stylesheet *sheet, const char *value,
                                 size_t length, StyleGradient *gradient);
/* A border <line-style> keyword as STYLE_BORDER_*, or UINT_MAX. */
extern const char *const style_border_line_names[STYLE_BORDER_HIDDEN + 1];
unsigned style_border_line_style(const char *text, size_t length);
/* The color of all four sides. */
void style_set_border_colors(Stylesheet *sheet, ComputedStyle *style,
                             uint32_t color, uint8_t alpha);
/* The line of the sides whose bits (1 << StyleBorderSide) are set. */
void style_set_border_lines(Stylesheet *sheet, ComputedStyle *style,
                            unsigned sides, unsigned line);
void style_set_border_line(Stylesheet *sheet, ComputedStyle *style,
                           StyleBorderSide side, unsigned line);
bool style_set_border_color(
    Stylesheet *sheet, ComputedStyle *style, StyleBorderSide side,
    uint32_t color, uint8_t alpha);
bool style_copy_border_color(
    Stylesheet *sheet, ComputedStyle *target, const ComputedStyle *source,
    StyleBorderSide side);
bool style_parse_pair_with_auto(const Stylesheet *sheet, const char *text, size_t length, int values[2], bool automatic[2], bool percentages[2]);
bool style_parse_grid_line(const Stylesheet *sheet, const char *text, size_t length, int *line, int *span);
bool style_parse_grid_track(const Stylesheet *sheet, const char *text,
                            size_t length, uint8_t *type, unsigned *value,
                            unsigned *minimum);
bool style_parse_color_with_alpha(const Stylesheet *sheet, const char *text, size_t length, uint32_t *color, uint8_t *alpha);
/* The degrees in one `unit` (deg, grad, rad or turn, ASCII
   case-insensitive); false for any other unit. */
/* Which units of a value wait for the element: its font, the width of its
   zero, its query container. */
enum {
    STYLE_UNITS_FONT = 1,
    STYLE_UNITS_CH = 2,
    STYLE_UNITS_CONTAINER = 4
};
unsigned style_value_relative_units(const char *value, size_t length);
bool style_angle_unit_degrees(const char *unit, size_t length, double *scale);
/* A CSS <angle> in degrees (finite, not normalized): a number and one of
   those units, surrounding whitespace allowed. A unitless zero is an angle
   only where `unitless_zero` (transform functions, gradients, rotate). */
bool style_parse_angle_degrees(const char *text, size_t length,
                               bool unitless_zero, double *degrees);
/* The rotate and scale properties as the retained display list applies
   them (NUL-terminated values): quarter turns about z, and a factor for
   each axis. @supports asks the same functions. */
bool style_rotate_value_quadrants(const char *value, uint8_t *quadrants);
/* Any angle of a `rotate` value about z, in degrees. */
bool style_rotate_value_degrees(const char *value, double *angle);
bool style_scale_value(const char *value, double scale[2]);
/* Puts one more step, columns first, after a transform's turn. */
void style_paint_turn_by(StylePaintStack *paint, const double by[4]);
/* Mirrors a style's transform left to right (x), upside down (y) or both. */
void style_transform_mirror(ComputedStyle *style, bool x, bool y);
int style_font_size_from_fixed(int fixed, uint8_t *fraction);
const char *style_store_generated_text(Stylesheet *sheet, const char *text, size_t length);
/* Frees the texts past the first `count`, and the index over them all. */
void style_generated_texts_truncate(Stylesheet *sheet, size_t count);
/* Gives a style those of another's marks that `which` has a bit for. */
void style_take_marks(const Stylesheet *sheet, ComputedStyle *style,
                      const ComputedStyle *from, unsigned which);
/* Sets one mark to a text the sheet keeps, or to none (NULL). False when
   memory refuses. */
bool style_set_mark(Stylesheet *sheet, ComputedStyle *style, unsigned mark,
                    const char *text);
bool style_parse_padding_pair(Stylesheet *sheet, const char *text, size_t length, int *first, int *second);
bool style_parse_image_url(Stylesheet *sheet, const char *text, size_t length, const char **output);
/* A value this long has its addresses replaced by tokens. */
#define STYLE_IMAGE_SHORTEN_LENGTH 200u
/* Rewrites a value holding url() addresses into `buffer` with each address
   kept by the sheet and a token (a control byte and four hex digits) in its
   place, quoted as it was; style_parse_image_url reads one back. False, with
   *text unchanged, when there is none to replace, an address is malformed or
   cannot be kept, or the rest does not fit. */
bool style_shorten_image_urls(Stylesheet *sheet, const char **text,
                              size_t *length, char *buffer, size_t size);
/* `text` as it was written, its tokens replaced by their addresses, in
   storage of the sheet's budget; NULL when it has none or memory is short. */
char *style_expand_image_urls(const Stylesheet *sheet, const char *text);
/* Shared paren/quote-aware top-level list iterator; *cursor starts at zero. */
bool style_next_top_level(const char *text, size_t length, char separator, size_t *cursor, size_t *start, size_t *end);
/* The same scan for whitespace-separated shorthand components: the next
   non-empty token outside parentheses and quotes, so `rgb(0 0 0 / 50%)` or
   `calc(1px + 1px)` stays one token. *cursor starts at zero; false once no
   token remains. */
bool style_next_top_level_token(const char *text, size_t length, size_t *cursor, size_t *start, size_t *end);
/* The sheet's one copy of `size` bytes (a multiple of four, all of them
   set) of layers, shadows or stops; NULL when memory refuses it. */
const void *style_paint_run(Stylesheet *sheet, const void *data, size_t size);
/* A gradient function; false for anything outside its grammar, which makes
   the declaration invalid and triggers the fallback path. */
bool style_parse_gradient(Stylesheet *sheet, const char *text, size_t length, StyleGradient *gradient);
/* A box-shadow or text-shadow list; `none` and layers that show nothing give
   no entry. */
bool style_parse_box_shadow(Stylesheet *sheet, const char *text, size_t length, bool text_shadow, const StyleBoxShadow **shadows, uint8_t *count);
/* The first name of a font-family list that a platform face stands for. */
bool style_platform_font_family(const char *text, size_t length, FontFamily *family);
bool style_parse_font_weight_component(const char *text, size_t length, uint16_t *weight);
bool stylesheet_select_image_source_slot(Stylesheet *sheet, uint8_t slot);
bool stylesheet_current_image_source_slot(Stylesheet *sheet, uint8_t *slot);
/* False for a transform list with a function, count or kind of argument that
   does not exist; the value is not `none`. */
bool style_transform_valid(const Stylesheet *sheet, const char *value);
/* The words of `text` as bits, in the order `words` ("a|b") lists them; 0
   when one is unknown or repeated. */
unsigned style_word_set(const char *text, size_t length, const char *words);
/* An identifier in plain ASCII, wider text or escapes. */
bool style_is_identifier(const char *text, size_t length);
/* Whether `text` starts with the name of a function that makes an image. */
bool style_names_image_function(const char *text, size_t length);
void style_parse_transform_translation(Stylesheet *sheet, const char *text, size_t length, ComputedStyle *style);
bool style_parse_text_underline_offset(const Stylesheet *sheet, const char *text, size_t length, unsigned *offset_code, bool *em);
bool style_parse_text_decoration_lines(const Stylesheet *sheet, const char *text, size_t length, bool *underline, bool *struck, bool *inherit);
uint64_t style_parse_padding_box(Stylesheet *sheet, const char *text, size_t length, StyleEdges *edges);
uint64_t style_parse_margin_box(const Stylesheet *sheet, const char *text, size_t length, ComputedStyle *style);
int style_parse_line_height(const Stylesheet *sheet, const char *text, size_t length);
/* Returns false when the value could not be resolved; the caller must
   then drop the declaration and leave the cascaded track list in force. */
bool style_parse_grid_tracks(Stylesheet *sheet, const char *text,
                             size_t length, bool rows, ComputedStyle *style);
/* The list of grid-auto-rows/columns; an `id` of zero is `auto`. */
bool style_parse_grid_auto_tracks(Stylesheet *sheet, const char *text,
                                  size_t length, uint16_t *id);
bool style_parse_grid_line_or_name(
    Stylesheet *sheet, const char *text, size_t length,
    int *line, int *span, uint8_t *name_id);
bool style_parse_grid_template_areas(
    Stylesheet *sheet, const char *text, size_t length, ComputedStyle *style);
bool style_parse_grid_area_name(
    Stylesheet *sheet, const char *text, size_t length, ComputedStyle *style);
int style_parse_font_size(const Stylesheet *sheet, const char *text, size_t length, uint8_t *unit, uint8_t *fraction);
bool style_parse_color(const Stylesheet *sheet, const char *text, size_t length, uint32_t *color);
/* The `background` shorthand. False leaves `style` as it was: for an
   invalid value, and with `fallback` for one this engine does not know. */
bool style_parse_background_shorthand(Stylesheet *sheet, const char *text,
                                      size_t length, ComputedStyle *style,
                                      bool fallback);
/* Puts the properties named by STYLE_LAYER_BIT()s of `from` into `into`,
   whose lists repeat to the longest one. */
void style_layers_take(Stylesheet *sheet, StylePaintLayers *into,
                       const StylePaintLayers *from, unsigned properties,
                       bool background);
/* A longhand of the background (or else mask) layers. */
bool style_parse_layer_list(Stylesheet *sheet, const char *text,
                            size_t length, ComputedStyle *style,
                            bool background, unsigned properties);
/* The layers of a resolved `background` or `mask` shorthand, without the
   color. */
bool style_parse_layers_shorthand(Stylesheet *sheet, const char *value,
                                  size_t length, ComputedStyle *style,
                                  bool background);
bool style_parse_mask_shorthand(Stylesheet *sheet, const char *text,
                                size_t length, ComputedStyle *style);
typedef enum {
    STYLE_PAINT_INTERN_INVALID,
    STYLE_PAINT_INTERN_RETAINED,
    STYLE_PAINT_INTERN_LIMIT,
    STYLE_PAINT_INTERN_OOM
} StylePaintInternResult;
StylePaintInternResult style_intern_paint_stack(
    Stylesheet *sheet, const StylePaintStack *stack, uint16_t *id);
/* Whether a paint stack holds text paint that descendants inherit, and that
   part of it as a retained stack of its own. */
bool style_paint_inherits(const StylePaintStack *paint);
StylePaintInternResult style_intern_inherited_paint(
    Stylesheet *sheet, const StylePaintStack *source, uint16_t *id);
/* A number, or a percentage as its fraction. */
bool style_parse_number_or_percent(const char *text, size_t length,
                                   double *number);
StylePaintStack style_paint_stack_copy(
    const Stylesheet *sheet, const ComputedStyle *style);
bool style_apply_paint_stack(
    Stylesheet *sheet, ComputedStyle *style, const StylePaintStack *stack,
    bool *retained);
bool style_noninherited_length_is_auto(const Stylesheet *sheet, const char *text, size_t length);
/* Whether a family list is the generic `monospace` alone. */
bool style_font_family_is_monospace(const char *text, size_t length);
bool style_parse_resolved_font(const Stylesheet *sheet, const char *resolved,
                               ComputedStyle *font, const char **family);
bool style_font_family_component(const Stylesheet *sheet, const char *text, size_t length, FontFamily *generic);
bool style_font_family_append_codepoint(char *output, size_t capacity, size_t *written, unsigned codepoint);
size_t style_decode_generated_text(const char *value, char *output, size_t capacity);
bool style_css_hex_digit(unsigned char character, unsigned *value);
bool style_canonical_font_family_name(const char *text, size_t length, char output[ STYLE_WEB_FONT_NAME_CAPACITY]);
size_t style_append_css_codepoint(char *output, size_t length, size_t capacity, unsigned codepoint);
/* Room for `needed` entries of `size` bytes in a table of the sheet's,
   doubling up to `limit`. */
bool style_table_reserve(Stylesheet *sheet, void **table, uint8_t *capacity,
                         unsigned needed, unsigned limit, size_t size);

#endif /* TILEFINCH_STYLE_VALUES_INTERNAL_H */
