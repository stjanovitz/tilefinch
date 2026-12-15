# Display transfer

This page is for developers who connect libtilefinch to a display that is
slow to fill or that updates in parts: an SPI or parallel panel, a
framebuffer device, or a display driver that reports completion later. A
host with a fast window surface needs only
[Present frames](EVENT_LOOP.md#present-frames).

## When to use it

Use these calls when the bus to the display is the bottleneck, or when
the host has no memory for a second full-size copy of the frame. They read
any rectangle of the frame into a small scratch buffer, converted to the
panel's pixel format and rotated in the same pass.

The calls are in `tilefinch/display.h`. They are present when
`tilefinch_features()` reports `TILEFINCH_FEATURE_DISPLAY`. Check with
`TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_DISPLAY)` and fall back to
`tilefinch_frame_copy` when it is false. The library build option is
`TILEFINCH_LIBRARY_DISPLAY`, on by default in both the standard and the
compact profile.

## A loop for a blocking bus

After each step that returns `TILEFINCH_PAINT_READY`, take the changed
rectangles, turn each into panel pixels and send it in bands that fit the
scratch buffer:

```c
TilefinchDisplayLayout layout = {sizeof layout, TILEFINCH_DISPLAY_RGB565_BE,
                                 TILEFINCH_ROTATE_90};
static uint8_t scratch[8 * 240 * 2];         /* 8 rows of the panel */
TilefinchStep s = tilefinch_view_step(view, elapsed_ms);
if (s.paint == TILEFINCH_PAINT_READY) {
    TilefinchRect rects[TILEFINCH_DAMAGE_RECT_LIMIT];
    TilefinchDamage damage = {sizeof damage};
    if (!tilefinch_view_take_damage(view, &damage, rects, TILEFINCH_DAMAGE_RECT_LIMIT))
        damage.count = 0;                    /* handle the error */
    bool ok = true;
    for (unsigned i = 0; ok && i < damage.count; ++i) {
        TilefinchRect p;
        if (!tilefinch_display_map(&s.frame, &layout, rects[i], &p)) continue;
        size_t row_bytes = (size_t)p.width * 2;
        int rows = (int)(sizeof scratch / row_bytes);
        for (int y = 0; ok && y < p.height; y += rows) {
            TilefinchRect band = {p.x, p.y + y, p.width,
                                  p.height - y < rows ? p.height - y : rows};
            ok = tilefinch_display_read(&s.frame, &layout, band, scratch, row_bytes,
                                        sizeof scratch) &&
                 panel_write(band, scratch); /* set the window, send the bytes */
        }
    }
    if (!ok) tilefinch_view_damage_all(view); /* see the failure rule below */
}
```

When a read or a send fails, the panel keeps a mix of old and new pixels,
and the rectangles of that take are already cleared. Stop the transfer,
release the frame if you hold it, and call `tilefinch_view_damage_all`.
A later step returns a frame whose take reports the whole frame, even on
a page that does not change (see
[A display that lost its contents](#a-display-that-lost-its-contents)), and
that transfer replaces every panel pixel. Each call asks for a paint, so
when sends keep failing, wait before calling `tilefinch_view_damage_all`
again and call it once the bus is back. Nothing is lost by waiting as long
as you take nothing in between: the whole frame is still owed.

The [display example](../../examples/embed-sdk/display.c) runs this loop
against a simulated panel, one band per step, with a frame hold, and
recovers from a failed send.

## Changed regions

`tilefinch_view_take_damage` writes the rectangles of the frame that
changed since the previous take, and clears them. Every pixel whose value
differs from its value at the previous take lies inside a rectangle. A
rectangle can also contain pixels that did not change.

Changes accumulate until taken. A ready frame that you skip loses nothing:
the next take reports both frames' changes.

The whole frame is reported for the first frame of a view, after a page
scroll, a resize, a committed navigation, a tab change and a preview, and
after `tilefinch_view_damage_all`. A full report has `full` set and one
rectangle.

One take writes at most `TILEFINCH_DAMAGE_RECT_LIMIT` rectangles, and never
more than the capacity you pass. When the changes need more, neighbouring
rectangles are joined into one rectangle that contains them, and `merged`
is set. With a capacity of 1 you get the bounding box. Rectangles do not
overlap and come top to bottom, then left to right.

Page content is reported tight to the changed pixels. Some content is
reported as its whole box each time it is painted:

- a canvas,
- sticky content and scrolled inner boxes,
- the focus ring and find highlights,
- the scroll indicator,
- fixed content, unless its cached layer is unchanged and the page under it
  did not change.

## Reading a rectangle

`tilefinch_display_read` reads one rectangle of the panel image into a
buffer of your choice. Describe the panel with `TilefinchDisplayLayout`:
set `struct_size` to `sizeof(TilefinchDisplayLayout)`, the pixel format,
and the rotation.

Formats are defined by byte order in memory:

| Format | Bytes per pixel | Bytes |
| --- | --- | --- |
| `TILEFINCH_DISPLAY_RGB565` | 2 | The frame's own native-endian 16-bit value. |
| `TILEFINCH_DISPLAY_RGB565_BE` | 2 | High byte first, as most SPI panels expect. |
| `TILEFINCH_DISPLAY_RGB888` | 3 | R, G, B. Also serves 18-bit panels that ignore the low bits. |
| `TILEFINCH_DISPLAY_BGR888` | 3 | B, G, R. |
| `TILEFINCH_DISPLAY_RGBA8888` | 4 | R, G, B, 255. |
| `TILEFINCH_DISPLAY_BGRX8888` | 4 | B, G, R, 255: XRGB8888 on a little-endian framebuffer. |

Five and six bit channels are widened by repeating their high bits, the
same way as `tilefinch_frame_copy`. `tilefinch_display_pixel_bytes`
returns the bytes per pixel of a format.

The rotation is the clockwise turn that makes the panel image from the
frame. For a frame of width `W` and height `H` and a frame rectangle
`(x, y, w, h)`:

| Rotation | Panel size | Panel rectangle |
| --- | --- | --- |
| `TILEFINCH_ROTATE_0` | `W` by `H` | `(x, y, w, h)` |
| `TILEFINCH_ROTATE_90` | `H` by `W` | `(H - y - h, x, h, w)` |
| `TILEFINCH_ROTATE_180` | `W` by `H` | `(W - x - w, H - y - h, w, h)` |
| `TILEFINCH_ROTATE_270` | `H` by `W` | `(y, W - x - w, h, w)` |

`tilefinch_display_map` does this conversion for you and clips the
rectangle to the frame first. Map the whole frame to learn the panel size.

The rectangle passed to `tilefinch_display_read` is in panel pixels and
must lie inside the panel. Row `r` is written at `pixels + r * pitch_bytes`.
The call writes only the rows, never the padding between them, and fails
without writing anything when the buffer is too small. The buffer must not
overlap the frame.

Size the scratch buffer as a few panel rows: a band of `n` rows of a
rectangle `w` pixels wide needs `n` times `w` times the bytes per pixel.
Read a tall rectangle in bands of that many rows. If one row does not fit,
split the row into narrower rectangles.

Read only from the frame of the last step that returned
`TILEFINCH_PAINT_READY`, before your next call that can change the view,
as for every other use of the frame.

## Asynchronous transfers

When the bus works in the background (DMA, a driver that reports
completion later), hold the frame until the last band is out:

1. On `TILEFINCH_PAINT_READY`, take the damage, then call
   `tilefinch_view_hold_frame`.
2. Read the first band into the scratch buffer and start its transfer.
3. Keep stepping the view. Scripts, timers, network work and input run.
   No paint runs.
4. When a band completes, read and start the next one from the held frame.
   The frame is unchanged, so every band shows the same frame.
5. After the last band, call `tilefinch_view_release_frame` on the owner
   thread and step. A paint that waited runs in that step, and the next
   take reports everything that changed during the hold.

A band that fails ends the transfer as in
[the loop for a blocking bus](#a-loop-for-a-blocking-bus).

During a hold:

- the frame's pixels, address, size and stride stay the same, and the frame
  of the last ready step stays borrowed across other calls on the view;
- a step that wants to paint returns `TILEFINCH_PAINT_PENDING` and does not
  ask for an early wake-up because of it: your transfer wakes the loop;
- calls that paint at once schedule the paint or return false:
  `tilefinch_view_compose_resident` returns false, and so does
  `tilefinch_view_resize`;
- `tilefinch_view_frame_status` reports `held`, `paint_waiting` and
  `damage_pending`.

`tilefinch_view_hold_frame` returns false before the first frame, while a
paint is partly prepared (step until the frame is ready first), and when
the frame is already held. `tilefinch_view_release_frame` returns false
when the frame is not held.

The hold does not outlive the view. Finish or abandon the transfer before
`tilefinch_view_destroy`. With the managed runner, a fault or a restart
destroys the view: read pixels with `tilefinch_display_read` and do not
give `frame.pixels` to a driver that reads it later. The new view's first
take reports the whole frame.

A display with two buffers and a flip, such as DRM with page flips: copy
the rectangles of this frame and of the previous frame into the back
buffer, then flip. Keep the previous list, at most
`TILEFINCH_DAMAGE_RECT_LIMIT` rectangles. Hold the frame from the flip
request to the flip event if frames must not come faster than the display
shows them.

## Measuring latency with a hold

The display calls add no second frame number. Step with
`tilefinch_view_step_budgeted` and keep the `TilefinchTurnReport` of the
ready frame: its `frame_sequence` names the frame. Take the damage and hold
the frame, so that every band belongs to that frame. When the last band
completes, read `tilefinch_view_clock_us()` for `presented_us`, release
the frame and call `tilefinch_input_latency` with the saved report. Time
that an input waited behind a transfer is part of its latency. An input
that arrives during the hold appears in the next frame. See
[Measuring a response](RESPONSIVENESS.md#measuring-a-response).

## Mixing with the complete-frame calls

`tilefinch_frame_copy` and `tilefinch_frame_copy_rows` keep working and
can be used on the same frame. They do not consume damage, and taking
damage does not change their comparison with your retained buffer. You
can decide per frame: when `full` is set, one complete copy into a mapped
framebuffer can be faster than bands.

Damage accumulates whichever call paints, including the split scheduling
calls in `tilefinch/advanced.h`. `tilefinch_view_compose_resident` and the
preview calls report the whole frame.

## A display that lost its contents

After a panel reset or a power cycle, call `tilefinch_view_damage_all`.
The engine rebuilds the whole frame once and paints it, even when nothing
on the page changed; the take after that paint reports the whole frame.
Calls before the paint ask for one paint. During a hold the paint waits for
the release, and `paint_waiting` in `tilefinch_view_frame_status` is set.
Before the first frame, or while no page is loaded, the call asks for no
paint: the next frame is whole anyway.
