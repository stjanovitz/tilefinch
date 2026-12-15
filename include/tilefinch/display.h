/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_DISPLAY_H
#define TILEFINCH_DISPLAY_H
#include "tilefinch/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Display transfer: changed regions, partial reads and held frames.
   Present when tilefinch_features() reports TILEFINCH_FEATURE_DISPLAY.
   Every call is for the view's owner thread. The complete-frame calls
   tilefinch_frame_copy and tilefinch_frame_copy_rows stay valid and can be
   mixed with these calls on one view. */

/* The most rectangles one take ever writes. */
enum { TILEFINCH_DAMAGE_RECT_LIMIT = 16 };

/* Set struct_size to sizeof(TilefinchDamage) before the call. */
typedef struct {
    size_t struct_size;
    unsigned count;       /* Rectangles written. Zero: nothing changed. */
    bool full;            /* The whole frame changed. count is 1. */
    bool merged;          /* Rectangles were joined to fit the capacity. */
    TilefinchRect bounds; /* Bounding box of all rectangles. */
    int width, height;    /* Frame size the rectangles refer to. */
} TilefinchDamage;

/* Take the regions of the view's frame that changed since the previous
   take, and clear them. Rectangles are in frame pixels, do not overlap,
   and are ordered top to bottom, then left to right.

   Guarantee: every frame pixel whose value differs from its value at the
   previous take lies inside a rectangle. A rectangle can contain pixels
   that did not change.

   At most capacity rectangles are written, and never more than
   TILEFINCH_DAMAGE_RECT_LIMIT. When the changes need more, neighbouring
   rectangles are replaced by one rectangle that contains them, and merged
   is true. With capacity 1 the result is the bounding box.

   The whole frame is reported for the first frame of a view, after a page
   scroll, a resize, a committed navigation, a tab change, a preview, and
   after tilefinch_view_damage_all. Changes accumulate until taken: a frame
   that the host does not present loses nothing.

   Call it after a step returns TILEFINCH_PAINT_READY. It does not end the
   borrow of that frame. False: a null or inactive view, a null argument, a
   zero capacity or an unsupported struct_size; nothing is written and
   nothing is cleared. */
bool tilefinch_view_take_damage(TilefinchView *view, TilefinchDamage *damage,
    TilefinchRect *rects, unsigned capacity);

/* Report the whole frame at the next take, and paint it again. The engine
   rebuilds the whole frame once, and a later step returns
   TILEFINCH_PAINT_READY even when nothing on the page changed. Calls before
   that paint ask for it only once. While the frame is held the paint waits
   for the release, and tilefinch_view_frame_status reports it as waiting.
   Before the first frame, or while no page is loaded, the next frame is
   whole anyway and no extra paint is asked for. Use it when the display
   lost its contents or a transfer failed. It does not end the borrow of a
   frame. False: a null or inactive view. */
bool tilefinch_view_damage_all(TilefinchView *view);

/* Hold the frame while a transfer is in flight. From a successful hold to
   the release, the frame's pixels, address, size and stride do not change,
   and the frame of the last TILEFINCH_PAINT_READY stays borrowed across
   other calls on the view. Scripts, timers, network work and input keep
   running. No paint runs: a step that wants to paint returns
   TILEFINCH_PAINT_PENDING and does not ask for an early wake-up because of
   it. Calls that paint at once schedule the paint or return false.
   tilefinch_view_resize returns false.

   False: no frame has been painted, a paint is partly prepared (step until
   READY first), or the frame is already held.

   The hold does not outlive the view. Finish or abandon the transfer
   before tilefinch_view_destroy. With the managed runner, a fault or a
   restart destroys the view: read pixels through tilefinch_display_read
   and do not pass frame.pixels to a driver that reads it later. */
bool tilefinch_view_hold_frame(TilefinchView *view);

/* End the hold. Call it on the owner thread when the transfer completes
   or is abandoned, then step: a waiting paint runs in that step. False if
   the frame is not held. */
bool tilefinch_view_release_frame(TilefinchView *view);

/* Set struct_size to sizeof(TilefinchFrameStatus) before the call. */
typedef struct {
    size_t struct_size;
    bool held;           /* Between hold and release. */
    bool paint_waiting;  /* A paint waits for the release. */
    bool damage_pending; /* A take would report at least one rectangle. */
} TilefinchFrameStatus;
/* False: a null or inactive view, a null status or an unsupported
   struct_size. */
bool tilefinch_view_frame_status(const TilefinchView *view, TilefinchFrameStatus *status);

/* Panel pixel formats, defined by byte order in memory.
   RGB565:    the frame's own format, native-endian 16 bit.
   RGB565_BE: 16 bit, high byte first (most SPI panels).
   RGB888:    R, G, B.
   BGR888:    B, G, R.
   RGBA8888:  R, G, B, 255. The same bytes as TILEFINCH_RGBA8888.
   BGRX8888:  B, G, R, 255 (XRGB8888 on a little-endian framebuffer).
   Five and six bit channels are widened by repeating their high bits, as
   tilefinch_frame_copy does. */
typedef enum {
    TILEFINCH_DISPLAY_RGB565, TILEFINCH_DISPLAY_RGB565_BE,
    TILEFINCH_DISPLAY_RGB888, TILEFINCH_DISPLAY_BGR888,
    TILEFINCH_DISPLAY_RGBA8888, TILEFINCH_DISPLAY_BGRX8888
} TilefinchDisplayFormat;

/* The clockwise turn that makes the panel image from the frame. With
   ROTATE_90 the frame's top-left pixel is the panel's top-right pixel and
   the panel is height by width. */
typedef enum {
    TILEFINCH_ROTATE_0, TILEFINCH_ROTATE_90,
    TILEFINCH_ROTATE_180, TILEFINCH_ROTATE_270
} TilefinchRotation;

/* Set struct_size to sizeof(TilefinchDisplayLayout). */
typedef struct {
    size_t struct_size;
    TilefinchDisplayFormat format;
    TilefinchRotation rotation;
} TilefinchDisplayLayout;

/* Bytes per pixel of a format. Zero for an unknown format. */
size_t tilefinch_display_pixel_bytes(TilefinchDisplayFormat format);

/* Convert a rectangle in frame pixels to panel pixels for the layout's
   rotation. The rectangle is clipped to the frame first. Pass the whole
   frame to learn the panel size. False: bad arguments or an empty result;
   panel_rect is then zero. Does not read pixels. */
bool tilefinch_display_map(const TilefinchFrame *frame, const TilefinchDisplayLayout *layout,
    TilefinchRect frame_rect, TilefinchRect *panel_rect);

/* Read one rectangle of the panel image into a small buffer, converted
   and rotated in one pass. panel_rect is in panel pixels and must lie
   inside the panel. Row r of the rectangle starts at pixels +
   r * pitch_bytes and holds panel_rect.width pixels. pitch_bytes must be
   at least one row. capacity must cover the last row; nothing is written
   past it and no byte outside the rows is written. The buffer must not
   overlap the frame. The frame is the borrowed READY frame, or the held
   frame. False: bad arguments; nothing is written. Keeps no state. */
bool tilefinch_display_read(const TilefinchFrame *frame, const TilefinchDisplayLayout *layout,
    TilefinchRect panel_rect, void *pixels, size_t pitch_bytes, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
