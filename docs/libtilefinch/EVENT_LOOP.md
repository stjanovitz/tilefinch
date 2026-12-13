# Event loop and frames

This page is for developers writing a host for
[libtilefinch](../LIBTILEFINCH.md). It covers creating a view, stepping
it, presenting frames, resizing and handling failures. Every host needs
the first four sections. Split scheduling, at the end, is for hosts with
their own scheduler. New here? Start with
[Getting started](GETTING_STARTED.md).

## Create a view

Check [compatibility](MODULES.md#checking-compatibility) first. Then
initialize `TilefinchViewConfig` with `tilefinch_view_config_init`, set a
viewport and page memory limit, and create a view. Use the creating thread
for all calls, without reentry.

- `width` and `height` default to 800×480 and may be up to 1920×1080.
- `memory_bytes` defaults to 32 MiB and must be between 16 and 512 MiB.
  This is a ceiling, not a reservation.
- `javascript` defaults to on.
- To supply a local TrueType/OpenType sans fallback, set `sans_font_path`
  before creating the view. Leaving it unset uses the built-in fallback,
  which has no lowercase Latin letters. The supplied file counts against
  the view's memory budget; creation fails if it cannot load the specified
  font. The other font paths in the config work the same way.
- Set `config.desktop = true` to select the initial 800×480 viewport and
  desktop resource quotas. Leave it false for a custom viewport. Both
  profiles accept local font paths.
- Set `timeout_ms` (at most 120000; zero uses the default) for requests.
  `disable_web_fonts`, `disable_subresources` and `defer_images` control
  page resources. Call `tilefinch_view_load_images` to request deferred
  images. These switches don't disable top-level navigation or script
  networking.

Creation writes a diagnostic into the caller's error buffer when it fails.
One view needs no context. For shared budgets, host callbacks or a second
view, see [host services](HOST_SERVICES.md).

## Step the view

Submit navigation or send content-relative pointer, keyboard, or scroll
events. Use `tilefinch_view_step` on your event loop to advance navigation,
scripts, optional idle work and bounded tile painting.

- The elapsed milliseconds drive page timers and the navigation watchdog.
  Repeated zero-time steps do not advance either clock. Each step admits
  at most 100 ms of virtual time.
- A custom HTTP driver must enforce the request's own `timeout_ms`.
- Sleep at most `step.next_wakeup_ms`, interrupting on input and the
  optional host `wake` signal. Post a coalesced event from that callback;
  it can run on a worker, so never call back into Tilefinch there.
- With two views step both and use the shorter wait.
- `step.changes` identifies when to refresh location, title, history,
  cursor, focus, scroll, progress and error UI. Navigation state is
  separate; progress is in thousandths.

A second navigation while one is loading is refused. Cancel releases the
pending job; the next step delivers the terminal result once.

## Present frames

Upload or copy an RGB565 frame only when the step returns
`TILEFINCH_PAINT_READY`, before your next mutating call. The previous
displayed copy is yours to keep when work is pending or fails. There is
no additional complete-frame copy in the adapter. An outstanding paint
can stay pending during navigation without preparing more tiles. Cancelling
that navigation allows the old page to finish painting on later steps.

For a surface you own, call `tilefinch_frame_copy` with RGB565 or RGBA8888
(R, G, B, opaque alpha in byte order), byte pitch and capacity. Use a separate
destination; pass false for a new buffer, a write-only texture lock, or after
a size change. Pass true only if the destination retains the previous image.
The `changed` output is required. The returned rectangle bounds changed
pixels; zero width means no update. Comparison scans the image but requires
no additional saved copy.

## Resize and zoom

Use `tilefinch_view_resize` for a new content size, including swapping width
and height after rotation. Hosts own orientation and coordinate transforms.
Continue showing the last uploaded image until another READY. If admission
fails or navigation is pending, keep using the old size. For page zoom, call
`tilefinch_view_zoom` with 50, 67, 75, 80, 90, 100, 110, 125 or 150 percent.

## Handle failures

`tilefinch_view_snapshot` is a copied, non-consuming query for chrome.
It distinguishes the committed location from a pending destination and
includes navigation, recovery, focus, scroll, presentation and progress.
Use the lighter `tilefinch_view_state` for input routing. The same stall
policy as PSP counts both network and parser progress; the SDK uses
active time supplied to step, not wall time spent in a host prompt.

Use `tilefinch_view_failure` after a failed load or a
`TILEFINCH_CHANGE_ERROR` notification. The copied result distinguishes
memory refusal, quotas, timeout, transport and rendering failures without
parsing diagnostic strings. `page_loaded` describes the current page;
`retained_document` on a navigation failure says the former page survived.
Only offer `tilefinch_view_retry` when `can_retry` is true. Cancellation
is a navigation outcome, not a failure. A malformed address passed to
`tilefinch_view_navigate` returns false and reports `TILEFINCH_FAILURE_INVALID`;
it does not start a failed load, invalidate a pending prompt or erase the
previous retry destination. Predicates such as “is a selection
available?” can return false without producing an error.

If `tilefinch_view_destroy` fails, the view still owns resources. Only
inspect the error and retry destruction.

## Draw native labels

For native labels, measure UTF-8 with `tilefinch_view_text_width` and draw
with `tilefinch_view_draw_text` into a caller-owned RGB565 rectangle. Pass
a subrectangle with the original stride to clip a scrolling field. The
adapter never retains this surface. The host owns native chrome.

## Slow devices: work limits

Include `<tilefinch/advanced.h>`. Start with `tilefinch_work_limits_init`
and reduce individual quotas with `tilefinch_view_set_work_limits` for a
slower device. This limits network, parser, callback and tile work per
turn, not the length of a single script or layout. Leave a pending render
alone and keep stepping. The PSP uses the same turn phases, with its own
controller and presentation checkpoints.

## Splitting a browser turn

Prefer `tilefinch_view_step` unless the frontend has its own scheduler.
Include `<tilefinch/advanced.h>` for the following operations.
A split scheduler runs on the same owner thread. Don't also call the full
step to advance the same work. Query `tilefinch_view_work` with just the
flags you need.

- Advance a load with `tilefinch_view_pump_navigation` or give
  `tilefinch_view_navigation_slice` a monotonic microsecond clock and an
  optional yield predicate. The callbacks must not re-enter the view.
  Yield returns to input; it does not cancel. To cancel, use
  `tilefinch_view_stop_navigation` and honor its result even if the load
  already committed. Supervise with the sum of transport and parser work;
  accumulate time spent in native dialogs in the navigation clock.
- During loading, `tilefinch_view_preview` may return a temporary RGB565
  surface for the destination. Present it before the next mutation; it may
  have gaps. Use preview scroll, focus and raster operations on that
  surface, not on the incumbent document. Reacquire after each operation.
- Schedule and paint the committed page separately. Keep the previous
  scanout until `tilefinch_view_paint` reports `TILEFINCH_PAINT_READY`.
  A pending, cancelled or failed slice does not supply a finished frame.
- Use `tilefinch_view_active_download` and `tilefinch_view_pump_download`
  for transfers. An end result identifies the retired item, never a
  successor. The desktop queue requires an explicit start for each file.

These primitives don't replace the full step's event collection, script
timer dispatch or wakeup hints. `<tilefinch/advanced.h>` also holds
previews, split tabs and native field tickets for a native keyboard.
