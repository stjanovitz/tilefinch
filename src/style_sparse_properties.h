#ifndef TILEFINCH_STYLE_SPARSE_PROPERTIES_H
#define TILEFINCH_STYLE_SPARSE_PROPERTIES_H

/* The sparse ("retained layout") properties: the cascade does not decode
   them into ComputedStyle but retains their authored text for a later
   consumer (layout, getComputedStyle, the modern resolver). This one table
   decides what is retained, which summary bits a declaration sets, and how
   @supports validates a value; a new property is one row.

   X(name, alias, modern, typography, presence, validator)
     name        standard spelling; retained rules are stored under it
     alias       a vendor spelling stored under `name`, or NULL
     modern      STYLE_MODERN_* bit the modern resolver keys on, or 0
     typography  STYLE_MODERN_TYPOGRAPHY_* sub-bit, or 0
     presence    layout gate: NONE, MULTICOLUMN, INTRINSIC, ANCHOR, ACCENT,
                 CURSOR or SCROLL. The first three (and column-gap, in a
                 multicolumn box) move boxes and are read off the sheet, not
                 ComputedStyle: style_layout_reads_property
     validator   suffix of the @supports value check, sparse_supports_<v>

   Lookup is a linear, case-insensitive scan in row order. */
/* X rows have computed values only. BOTH rows add retained CSS text
   metadata to that same property: the parser, resolver and CSSOM cannot
   disagree about its spelling. Keep strcmp order for CSSOM binary search.
   OUT is the consuming macro passed through to the appropriate projection.
   Vendor aliases and logical reads may expose additional CSSOM names. */
#define STYLE_PROPERTY_ROWS(X, BOTH, OUT) \
    X(WEBKIT_APPEARANCE, "-webkit-appearance", false, CSP_STYLE_ONLY) \
    X(WEBKIT_BACKDROP_FILTER, "-webkit-backdrop-filter", false, CSP_SPARSE_MODERN | CSP_STYLE_ONLY) \
    X(WEBKIT_LINE_CLAMP, "-webkit-line-clamp", true, CSP_STYLE_ONLY) \
    X(WEBKIT_MASK_POSITION_X, "-webkit-mask-position-x", true, CSP_STYLE_ONLY) \
    X(WEBKIT_MASK_POSITION_Y, "-webkit-mask-position-y", true, CSP_STYLE_ONLY) \
    X(WEBKIT_TEXT_FILL_COLOR, "-webkit-text-fill-color", true, CSP_STYLE_ONLY) \
    X(WEBKIT_TEXT_SIZE_ADJUST, "-webkit-text-size-adjust", false, CSP_SPARSE_MODERN | CSP_STYLE_ONLY) \
    X(WEBKIT_TEXT_STROKE_COLOR, "-webkit-text-stroke-color", true, CSP_STYLE_ONLY) \
    X(WEBKIT_TEXT_STROKE_WIDTH, "-webkit-text-stroke-width", true, CSP_STYLE_ONLY) \
    X(WEBKIT_USER_SELECT, "-webkit-user-select", false, CSP_SPARSE_MODERN | CSP_STYLE_ONLY) \
    BOTH(OUT, ACCENT_COLOR, "accent-color", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, ACCENT, accent_color) \
    X(ALIGN_CONTENT, "align-content", true, CSP_STYLE_ONLY) \
    X(ALIGN_ITEMS, "align-items", true, CSP_STYLE_ONLY) \
    X(ALIGN_SELF, "align-self", true, CSP_STYLE_ONLY) \
    BOTH(OUT, ANCHOR_NAME, "anchor-name", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_ANCHOR, 0, ANCHOR, anchor_name) \
    BOTH(OUT, ANCHOR_SCOPE, "anchor-scope", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, 0, 0, ANCHOR, anchor_scope) \
    X(ANIMATION, "animation", false, CSP_STYLE_ONLY) \
    X(ANIMATION_DELAY, "animation-delay", true, CSP_STYLE_ONLY) \
    X(ANIMATION_DIRECTION, "animation-direction", true, CSP_STYLE_ONLY) \
    X(ANIMATION_DURATION, "animation-duration", true, CSP_STYLE_ONLY) \
    X(ANIMATION_FILL_MODE, "animation-fill-mode", true, CSP_STYLE_ONLY) \
    X(ANIMATION_ITERATION_COUNT, "animation-iteration-count", true, CSP_STYLE_ONLY) \
    X(ANIMATION_NAME, "animation-name", true, CSP_STYLE_ONLY) \
    X(ANIMATION_PLAY_STATE, "animation-play-state", true, CSP_STYLE_ONLY) \
    X(ANIMATION_TIMELINE, "animation-timeline", true, CSP_STYLE_ONLY) \
    X(ANIMATION_TIMING_FUNCTION, "animation-timing-function", true, CSP_STYLE_ONLY) \
    X(APPEARANCE, "appearance", true, CSP_STYLE_ONLY) \
    X(ASPECT_RATIO, "aspect-ratio", true, CSP_STYLE_ONLY) \
    BOTH(OUT, BACKDROP_FILTER, "backdrop-filter", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          "-webkit-backdrop-filter", STYLE_MODERN_BACKDROP_FILTER, 0, NONE, backdrop_filter) \
    BOTH(OUT, BACKFACE_VISIBILITY, "backface-visibility", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_BACKFACE_VISIBILITY, 0, NONE, backface_visibility) \
    X(BACKGROUND_ATTACHMENT, "background-attachment", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_CLIP, "background-clip", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_COLOR, "background-color", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_IMAGE, "background-image", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_ORIGIN, "background-origin", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_POSITION, "background-position", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_POSITION_X, "background-position-x", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_POSITION_Y, "background-position-y", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_REPEAT, "background-repeat", true, CSP_STYLE_ONLY) \
    X(BACKGROUND_SIZE, "background-size", true, CSP_STYLE_ONLY) \
    X(BORDER_BOTTOM_COLOR, "border-bottom-color", true, CSP_STYLE_ONLY) \
    X(BORDER_BOTTOM_LEFT_RADIUS, "border-bottom-left-radius", true, CSP_STYLE_ONLY) \
    X(BORDER_BOTTOM_RIGHT_RADIUS, "border-bottom-right-radius", true, CSP_STYLE_ONLY) \
    X(BORDER_BOTTOM_STYLE, "border-bottom-style", true, CSP_STYLE_ONLY) \
    X(BORDER_BOTTOM_WIDTH, "border-bottom-width", true, CSP_STYLE_ONLY) \
    X(BORDER_COLLAPSE, "border-collapse", true, CSP_STYLE_ONLY) \
    BOTH(OUT, BORDER_END_END_RADIUS, "border-end-end-radius", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_LOGICAL_RADIUS, 0, NONE, logical_radius) \
    BOTH(OUT, BORDER_END_START_RADIUS, "border-end-start-radius", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_LOGICAL_RADIUS, 0, NONE, logical_radius) \
    BOTH(OUT, BORDER_IMAGE, "border-image", false, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_BORDER_IMAGE, 0, NONE, border_image) \
    BOTH(OUT, BORDER_IMAGE_OUTSET, "border-image-outset", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_BORDER_IMAGE, 0, NONE, border_image) \
    BOTH(OUT, BORDER_IMAGE_REPEAT, "border-image-repeat", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_BORDER_IMAGE, 0, NONE, border_image) \
    BOTH(OUT, BORDER_IMAGE_SLICE, "border-image-slice", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_BORDER_IMAGE, 0, NONE, border_image) \
    BOTH(OUT, BORDER_IMAGE_SOURCE, "border-image-source", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_BORDER_IMAGE, 0, NONE, border_image) \
    BOTH(OUT, BORDER_IMAGE_WIDTH, "border-image-width", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_BORDER_IMAGE, 0, NONE, border_image) \
    X(BORDER_LEFT_COLOR, "border-left-color", true, CSP_STYLE_ONLY) \
    X(BORDER_LEFT_STYLE, "border-left-style", true, CSP_STYLE_ONLY) \
    X(BORDER_LEFT_WIDTH, "border-left-width", true, CSP_STYLE_ONLY) \
    X(BORDER_RADIUS, "border-radius", false, CSP_STYLE_ONLY) \
    X(BORDER_RIGHT_COLOR, "border-right-color", true, CSP_STYLE_ONLY) \
    X(BORDER_RIGHT_STYLE, "border-right-style", true, CSP_STYLE_ONLY) \
    X(BORDER_RIGHT_WIDTH, "border-right-width", true, CSP_STYLE_ONLY) \
    X(BORDER_SPACING, "border-spacing", true, CSP_STYLE_ONLY) \
    BOTH(OUT, BORDER_START_END_RADIUS, "border-start-end-radius", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_LOGICAL_RADIUS, 0, NONE, logical_radius) \
    BOTH(OUT, BORDER_START_START_RADIUS, "border-start-start-radius", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_LOGICAL_RADIUS, 0, NONE, logical_radius) \
    X(BORDER_TOP_COLOR, "border-top-color", true, CSP_STYLE_ONLY) \
    X(BORDER_TOP_LEFT_RADIUS, "border-top-left-radius", true, CSP_STYLE_ONLY) \
    X(BORDER_TOP_RIGHT_RADIUS, "border-top-right-radius", true, CSP_STYLE_ONLY) \
    X(BORDER_TOP_STYLE, "border-top-style", true, CSP_STYLE_ONLY) \
    X(BORDER_TOP_WIDTH, "border-top-width", true, CSP_STYLE_ONLY) \
    X(BORDER_WIDTH, "border-width", false, CSP_STYLE_ONLY) \
    X(BOTTOM, "bottom", true, CSP_STYLE_ONLY) \
    BOTH(OUT, BOX_DECORATION_BREAK, "box-decoration-break", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          "-webkit-box-decoration-break", STYLE_MODERN_BOX_BREAK, 0, NONE, box_break) \
    X(BOX_SHADOW, "box-shadow", true, CSP_STYLE_ONLY) \
    X(BOX_SIZING, "box-sizing", true, CSP_STYLE_ONLY) \
    X(CAPTION_SIDE, "caption-side", true, CSP_STYLE_ONLY) \
    X(CLEAR, "clear", true, CSP_STYLE_ONLY) \
    BOTH(OUT, CLIP_PATH, "clip-path", true, CSP_STYLE_ONLY, \
          NULL, 0, 0, NONE, clip_path) \
    X(COLOR, "color", true, CSP_STYLE_ONLY) \
    BOTH(OUT, COLOR_SCHEME, "color-scheme", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_COLOR_SCHEME, 0, NONE, color_scheme) \
    BOTH(OUT, COLUMN_GAP, "column-gap", true, CSP_STYLE_ONLY, \
          NULL, 0, 0, NONE, column_gap) \
    X(CONTAIN, "contain", true, CSP_STYLE_ONLY) \
    X(CONTENT, "content", true, CSP_STYLE_ONLY) \
    X(CONTENT_VISIBILITY, "content-visibility", true, CSP_STYLE_ONLY) \
    X(COUNTER_INCREMENT, "counter-increment", true, CSP_STYLE_ONLY) \
    X(COUNTER_RESET, "counter-reset", true, CSP_STYLE_ONLY) \
    X(COUNTER_SET, "counter-set", true, CSP_STYLE_ONLY) \
    BOTH(OUT, CURSOR, "cursor", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, CURSOR, cursor) \
    X(DIRECTION, "direction", true, CSP_STYLE_ONLY) \
    X(DISPLAY, "display", true, CSP_STYLE_ONLY) \
    BOTH(OUT, FIELD_SIZING, "field-sizing", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_FIELD_SIZING, 0, NONE, field_sizing) \
    X(FILTER, "filter", true, CSP_STYLE_ONLY) \
    X(FLEX, "flex", false, CSP_STYLE_ONLY) \
    X(FLEX_BASIS, "flex-basis", true, CSP_STYLE_ONLY) \
    X(FLEX_DIRECTION, "flex-direction", true, CSP_STYLE_ONLY) \
    X(FLEX_GROW, "flex-grow", true, CSP_STYLE_ONLY) \
    X(FLEX_SHRINK, "flex-shrink", true, CSP_STYLE_ONLY) \
    X(FLEX_WRAP, "flex-wrap", true, CSP_STYLE_ONLY) \
    X(FLOAT, "float", true, CSP_STYLE_ONLY) \
    X(FONT_FAMILY, "font-family", true, CSP_STYLE_ONLY) \
    BOTH(OUT, FONT_KERNING, "font-kerning", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TYPOGRAPHY, STYLE_MODERN_TYPOGRAPHY_KERNING, NONE, font_kerning) \
    X(FONT_SIZE, "font-size", true, CSP_STYLE_ONLY) \
    X(FONT_STYLE, "font-style", true, CSP_STYLE_ONLY) \
    BOTH(OUT, FONT_VARIANT_NUMERIC, "font-variant-numeric", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TYPOGRAPHY, STYLE_MODERN_TYPOGRAPHY_NUMERIC, NONE, font_variant_numeric) \
    X(FONT_WEIGHT, "font-weight", true, CSP_STYLE_ONLY) \
    X(GAP, "gap", false, CSP_STYLE_ONLY) \
    X(GRID_AREA, "grid-area", false, CSP_STYLE_ONLY) \
    X(GRID_AUTO_FLOW, "grid-auto-flow", true, CSP_STYLE_ONLY) \
    X(GRID_COLUMN, "grid-column", false, CSP_STYLE_ONLY) \
    X(GRID_COLUMN_END, "grid-column-end", true, CSP_STYLE_ONLY) \
    X(GRID_COLUMN_START, "grid-column-start", true, CSP_STYLE_ONLY) \
    X(GRID_ROW, "grid-row", false, CSP_STYLE_ONLY) \
    X(GRID_ROW_END, "grid-row-end", true, CSP_STYLE_ONLY) \
    X(GRID_ROW_START, "grid-row-start", true, CSP_STYLE_ONLY) \
    X(GRID_TEMPLATE_AREAS, "grid-template-areas", true, CSP_STYLE_ONLY) \
    X(GRID_TEMPLATE_COLUMNS, "grid-template-columns", true, CSP_USED_GEOMETRY) \
    X(GRID_TEMPLATE_ROWS, "grid-template-rows", true, CSP_STYLE_ONLY) \
    X(HEIGHT, "height", true, CSP_USED_GEOMETRY) \
    BOTH(OUT, HYPHENS, "hyphens", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TYPOGRAPHY, STYLE_MODERN_TYPOGRAPHY_HYPHENS, NONE, hyphens) \
    X(INSET_AREA, "inset-area", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY) \
    BOTH(OUT, ISOLATION, "isolation", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_ISOLATION, 0, NONE, isolation) \
    X(JUSTIFY_CONTENT, "justify-content", true, CSP_STYLE_ONLY) \
    X(JUSTIFY_ITEMS, "justify-items", true, CSP_STYLE_ONLY) \
    X(JUSTIFY_SELF, "justify-self", true, CSP_STYLE_ONLY) \
    X(LEFT, "left", true, CSP_STYLE_ONLY) \
    X(LETTER_SPACING, "letter-spacing", true, CSP_STYLE_ONLY) \
    X(LINE_HEIGHT, "line-height", true, CSP_STYLE_ONLY) \
    X(LIST_STYLE_IMAGE, "list-style-image", true, CSP_STYLE_ONLY) \
    X(LIST_STYLE_POSITION, "list-style-position", true, CSP_STYLE_ONLY) \
    X(LIST_STYLE_TYPE, "list-style-type", true, CSP_STYLE_ONLY) \
    X(MARGIN, "margin", false, CSP_STYLE_ONLY) \
    X(MARGIN_BOTTOM, "margin-bottom", true, CSP_STYLE_ONLY) \
    X(MARGIN_LEFT, "margin-left", true, CSP_STYLE_ONLY) \
    X(MARGIN_RIGHT, "margin-right", true, CSP_STYLE_ONLY) \
    X(MARGIN_TOP, "margin-top", true, CSP_STYLE_ONLY) \
    X(MASK_IMAGE, "mask-image", true, CSP_STYLE_ONLY) \
    X(MASK_POSITION, "mask-position", false, CSP_STYLE_ONLY) \
    X(MASK_REPEAT, "mask-repeat", true, CSP_STYLE_ONLY) \
    X(MASK_SIZE, "mask-size", true, CSP_STYLE_ONLY) \
    X(MAX_HEIGHT, "max-height", true, CSP_STYLE_ONLY) \
    X(MAX_WIDTH, "max-width", true, CSP_STYLE_ONLY) \
    X(MIN_HEIGHT, "min-height", true, CSP_STYLE_ONLY) \
    X(MIN_WIDTH, "min-width", true, CSP_STYLE_ONLY) \
    BOTH(OUT, MIX_BLEND_MODE, "mix-blend-mode", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_MIX_BLEND, 0, NONE, mix_blend_mode) \
    X(OBJECT_FIT, "object-fit", true, CSP_STYLE_ONLY) \
    X(OBJECT_POSITION, "object-position", true, CSP_STYLE_ONLY) \
    X(OPACITY, "opacity", true, CSP_STYLE_ONLY) \
    X(ORDER, "order", true, CSP_STYLE_ONLY) \
    X(OUTLINE_COLOR, "outline-color", true, CSP_STYLE_ONLY) \
    X(OUTLINE_OFFSET, "outline-offset", true, CSP_STYLE_ONLY) \
    X(OUTLINE_STYLE, "outline-style", true, CSP_STYLE_ONLY) \
    X(OUTLINE_WIDTH, "outline-width", true, CSP_STYLE_ONLY) \
    X(OVERFLOW, "overflow", false, CSP_STYLE_ONLY) \
    X(OVERFLOW_WRAP, "overflow-wrap", true, CSP_STYLE_ONLY) \
    X(OVERFLOW_X, "overflow-x", true, CSP_STYLE_ONLY) \
    X(OVERFLOW_Y, "overflow-y", true, CSP_STYLE_ONLY) \
    BOTH(OUT, OVERSCROLL_BEHAVIOR, "overscroll-behavior", false, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, overscroll_behavior) \
    BOTH(OUT, OVERSCROLL_BEHAVIOR_BLOCK, "overscroll-behavior-block", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, overscroll_behavior_axis) \
    BOTH(OUT, OVERSCROLL_BEHAVIOR_INLINE, "overscroll-behavior-inline", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, overscroll_behavior_axis) \
    BOTH(OUT, OVERSCROLL_BEHAVIOR_X, "overscroll-behavior-x", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, overscroll_behavior_axis) \
    BOTH(OUT, OVERSCROLL_BEHAVIOR_Y, "overscroll-behavior-y", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, overscroll_behavior_axis) \
    X(PADDING, "padding", false, 0) \
    X(PADDING_BOTTOM, "padding-bottom", true, 0) \
    X(PADDING_LEFT, "padding-left", true, 0) \
    X(PADDING_RIGHT, "padding-right", true, 0) \
    X(PADDING_TOP, "padding-top", true, 0) \
    BOTH(OUT, PERSPECTIVE, "perspective", true, CSP_STYLE_ONLY, \
          NULL, 0, 0, NONE, perspective) \
    X(PLACE_CONTENT, "place-content", false, CSP_STYLE_ONLY) \
    X(PLACE_ITEMS, "place-items", false, CSP_STYLE_ONLY) \
    X(PLACE_SELF, "place-self", false, CSP_STYLE_ONLY) \
    X(POINTER_EVENTS, "pointer-events", true, CSP_STYLE_ONLY) \
    X(POSITION, "position", true, CSP_STYLE_ONLY) \
    BOTH(OUT, POSITION_ANCHOR, "position-anchor", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_ANCHOR, 0, ANCHOR, position_anchor) \
    BOTH(OUT, POSITION_AREA, "position-area", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          "inset-area", STYLE_MODERN_ANCHOR, 0, ANCHOR, position_area) \
    BOTH(OUT, POSITION_TRY, "position-try", false, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, 0, 0, ANCHOR, position_try) \
    BOTH(OUT, POSITION_TRY_FALLBACKS, "position-try-fallbacks", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, 0, 0, ANCHOR, position_try_fallbacks) \
    BOTH(OUT, POSITION_TRY_ORDER, "position-try-order", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, 0, 0, ANCHOR, position_try_order) \
    BOTH(OUT, POSITION_VISIBILITY, "position-visibility", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_ANCHOR, 0, ANCHOR, position_visibility) \
    BOTH(OUT, RESIZE, "resize", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_RESIZE, 0, NONE, resize) \
    X(RIGHT, "right", true, CSP_STYLE_ONLY) \
    BOTH(OUT, ROTATE, "rotate", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_ROTATE, 0, NONE, rotate) \
    X(ROW_GAP, "row-gap", true, CSP_STYLE_ONLY) \
    BOTH(OUT, SCALE, "scale", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_SCALE, 0, NONE, scale) \
    BOTH(OUT, SCROLL_BEHAVIOR, "scroll-behavior", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_behavior) \
    BOTH(OUT, SCROLL_MARGIN, "scroll-margin", false, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_margin) \
    X(SCROLL_MARGIN_BLOCK_END, "scroll-margin-block-end", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY) \
    X(SCROLL_MARGIN_BLOCK_START, "scroll-margin-block-start", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY) \
    BOTH(OUT, SCROLL_MARGIN_BOTTOM, "scroll-margin-bottom", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_margin_side) \
    X(SCROLL_MARGIN_INLINE_END, "scroll-margin-inline-end", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY) \
    X(SCROLL_MARGIN_INLINE_START, "scroll-margin-inline-start", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY) \
    BOTH(OUT, SCROLL_MARGIN_LEFT, "scroll-margin-left", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_margin_side) \
    BOTH(OUT, SCROLL_MARGIN_RIGHT, "scroll-margin-right", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_margin_side) \
    BOTH(OUT, SCROLL_MARGIN_TOP, "scroll-margin-top", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_margin_side) \
    BOTH(OUT, SCROLL_PADDING, "scroll-padding", false, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_padding) \
    X(SCROLL_PADDING_BLOCK_END, "scroll-padding-block-end", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY) \
    X(SCROLL_PADDING_BLOCK_START, "scroll-padding-block-start", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY) \
    BOTH(OUT, SCROLL_PADDING_BOTTOM, "scroll-padding-bottom", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_padding_side) \
    X(SCROLL_PADDING_INLINE_END, "scroll-padding-inline-end", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY) \
    X(SCROLL_PADDING_INLINE_START, "scroll-padding-inline-start", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY) \
    BOTH(OUT, SCROLL_PADDING_LEFT, "scroll-padding-left", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_padding_side) \
    BOTH(OUT, SCROLL_PADDING_RIGHT, "scroll-padding-right", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_padding_side) \
    BOTH(OUT, SCROLL_PADDING_TOP, "scroll-padding-top", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_padding_side) \
    BOTH(OUT, SCROLL_SNAP_ALIGN, "scroll-snap-align", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_snap_align) \
    BOTH(OUT, SCROLL_SNAP_STOP, "scroll-snap-stop", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_snap_stop) \
    BOTH(OUT, SCROLL_SNAP_TYPE, "scroll-snap-type", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scroll_snap_type) \
    BOTH(OUT, SCROLLBAR_COLOR, "scrollbar-color", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scrollbar_color) \
    X(SCROLLBAR_GUTTER, "scrollbar-gutter", true, CSP_STYLE_ONLY) \
    BOTH(OUT, SCROLLBAR_WIDTH, "scrollbar-width", true, CSP_SPARSE_SCROLL | CSP_STYLE_ONLY, \
          NULL, 0, 0, SCROLL, scrollbar_width) \
    BOTH(OUT, TAB_SIZE, "tab-size", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TYPOGRAPHY, STYLE_MODERN_TYPOGRAPHY_TAB_SIZE, NONE, tab_size) \
    X(TABLE_LAYOUT, "table-layout", true, CSP_STYLE_ONLY) \
    X(TEXT_ALIGN, "text-align", true, CSP_STYLE_ONLY) \
    X(TEXT_ALIGN_LAST, "text-align-last", true, CSP_STYLE_ONLY) \
    X(TEXT_DECORATION, "text-decoration", false, CSP_STYLE_ONLY) \
    X(TEXT_DECORATION_COLOR, "text-decoration-color", true, CSP_STYLE_ONLY) \
    X(TEXT_DECORATION_LINE, "text-decoration-line", true, CSP_STYLE_ONLY) \
    X(TEXT_DECORATION_STYLE, "text-decoration-style", true, CSP_STYLE_ONLY) \
    X(TEXT_DECORATION_THICKNESS, "text-decoration-thickness", true, CSP_STYLE_ONLY) \
    X(TEXT_INDENT, "text-indent", true, CSP_USED_GEOMETRY) \
    X(TEXT_OVERFLOW, "text-overflow", true, CSP_STYLE_ONLY) \
    BOTH(OUT, TEXT_RENDERING, "text-rendering", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TYPOGRAPHY, STYLE_MODERN_TYPOGRAPHY_TEXT_RENDERING, NONE, text_rendering) \
    X(TEXT_SHADOW, "text-shadow", true, CSP_STYLE_ONLY) \
    BOTH(OUT, TEXT_SIZE_ADJUST, "text-size-adjust", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          "-webkit-text-size-adjust", STYLE_MODERN_TEXT_SIZE_ADJUST, 0, NONE, text_size_adjust) \
    X(TEXT_TRANSFORM, "text-transform", true, CSP_STYLE_ONLY) \
    X(TEXT_UNDERLINE_OFFSET, "text-underline-offset", true, CSP_STYLE_ONLY) \
    BOTH(OUT, TEXT_WRAP, "text-wrap", false, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TEXT_WRAP, 0, NONE, text_wrap) \
    BOTH(OUT, TEXT_WRAP_STYLE, "text-wrap-style", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TEXT_WRAP, 0, NONE, text_wrap) \
    X(TOP, "top", true, CSP_STYLE_ONLY) \
    BOTH(OUT, TOUCH_ACTION, "touch-action", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TOUCH_ACTION, 0, NONE, touch_action) \
    X(TRANSFORM, "transform", true, CSP_STYLE_ONLY) \
    X(TRANSFORM_ORIGIN, "transform-origin", true, CSP_USED_GEOMETRY) \
    BOTH(OUT, TRANSFORM_STYLE, "transform-style", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TRANSFORM_STYLE, 0, NONE, transform_style) \
    X(TRANSITION, "transition", false, CSP_STYLE_ONLY) \
    X(TRANSITION_DELAY, "transition-delay", true, CSP_STYLE_ONLY) \
    X(TRANSITION_DURATION, "transition-duration", true, CSP_STYLE_ONLY) \
    X(TRANSITION_PROPERTY, "transition-property", true, CSP_STYLE_ONLY) \
    X(TRANSITION_TIMING_FUNCTION, "transition-timing-function", true, CSP_STYLE_ONLY) \
    BOTH(OUT, TRANSLATE, "translate", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          NULL, STYLE_MODERN_TRANSLATE, 0, NONE, translate) \
    X(UNICODE_BIDI, "unicode-bidi", true, CSP_STYLE_ONLY) \
    BOTH(OUT, USER_SELECT, "user-select", true, CSP_SPARSE_MODERN | CSP_STYLE_ONLY, \
          "-webkit-user-select", STYLE_MODERN_USER_SELECT, 0, NONE, user_select) \
    X(VERTICAL_ALIGN, "vertical-align", true, CSP_STYLE_ONLY) \
    X(VISIBILITY, "visibility", true, CSP_STYLE_ONLY) \
    X(WHITE_SPACE, "white-space", true, CSP_STYLE_ONLY) \
    X(WIDTH, "width", true, CSP_USED_GEOMETRY) \
    X(WILL_CHANGE, "will-change", true, CSP_STYLE_ONLY) \
    X(WORD_BREAK, "word-break", true, CSP_STYLE_ONLY) \
    X(WORD_SPACING, "word-spacing", true, CSP_STYLE_ONLY) \
    X(WORD_WRAP, "word-wrap", false, CSP_STYLE_ONLY) \
    X(WRITING_MODE, "writing-mode", true, CSP_STYLE_ONLY) \
    X(Z_INDEX, "z-index", true, CSP_STYLE_ONLY)

#define STYLE_AS_COMPUTED(OUT, id, name, longhand, flags, ...) \
    OUT(id, name, longhand, flags)
#define COMPUTED_STYLE_PROPERTIES(X) STYLE_PROPERTY_ROWS(X, STYLE_AS_COMPUTED, X)

#define STYLE_SKIP_COMPUTED(...)
#define STYLE_AS_RETAINED(OUT, id, name, longhand, flags, ...) OUT(name, __VA_ARGS__)

/* Retained properties without a CSSOM entry, followed by the shared rows. */
#define STYLE_SPARSE_PROPERTIES(X) \
    X("clip", NULL, 0, 0, NONE, clip) \
    X("container", NULL, 0, 0, NONE, container) \
    X("container-name", NULL, 0, 0, NONE, container_name) \
    X("container-type", NULL, 0, 0, NONE, container_type) \
    X("columns", NULL, 0, 0, MULTICOLUMN, columns) \
    X("column-count", NULL, 0, 0, MULTICOLUMN, column_count) \
    X("column-width", NULL, 0, 0, MULTICOLUMN, column_width) \
    X("column-span", NULL, 0, 0, MULTICOLUMN, column_span) \
    X("column-fill", NULL, 0, 0, MULTICOLUMN, column_fill) \
    X("column-rule", NULL, 0, 0, MULTICOLUMN, column_rule) \
    X("column-rule-width", NULL, 0, 0, MULTICOLUMN, column_rule) \
    X("column-rule-style", NULL, 0, 0, MULTICOLUMN, column_rule) \
    X("column-rule-color", NULL, 0, 0, MULTICOLUMN, column_rule) \
    X("break-inside", NULL, 0, 0, NONE, break_inside) \
    X("overflow-anchor", NULL, 0, 0, NONE, overflow_anchor) \
    X("contain-intrinsic-size", NULL, 0, 0, INTRINSIC, contain_intrinsic_size) \
    X("contain-intrinsic-width", "contain-intrinsic-inline-size", 0, 0, INTRINSIC, contain_intrinsic_side) \
    X("contain-intrinsic-height", "contain-intrinsic-block-size", 0, 0, INTRINSIC, contain_intrinsic_side) \
    STYLE_PROPERTY_ROWS(STYLE_SKIP_COMPUTED, STYLE_AS_RETAINED, X)

#endif
