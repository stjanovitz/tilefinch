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

- `width` and `height` default to 800×480 and may be up to 1920×1080
  (`TILEFINCH_MAX_WIDTH` and `TILEFINCH_MAX_HEIGHT`).
- `memory_bytes` defaults to 32 MiB and must be between 16 and 512 MiB.
  This is a ceiling, not a reservation.
- `resource_budget_bytes` optionally sizes resource limits below that
  ceiling. Zero (default) uses available memory. For example, set it to
  `32u * 1024u * 1024u` to use compact quotas in a larger context.
  A nonzero hint must be at least 16 MiB and fit the view or context budget.
- `javascript` defaults to on.
- To supply a local TrueType/OpenType sans fallback, set `sans_font_path`
  before creating the view. Leaving it unset uses the built-in fallback,
  which has no lowercase Latin letters. The supplied file counts against
  the view's memory budget; creation fails if it cannot load the specified
  font. The other font paths in the config work the same way.
- Set `config.desktop = true` to select desktop resource defaults. This
  doesn't choose the dimensions or memory ceiling. Both profiles accept
  custom viewports and scale resource limits on larger budgets. Qt and
  SDL opt into `TILEFINCH_DESKTOP_DEFAULT_MIB`; the SDK still defaults to
  `TILEFINCH_DEFAULT_MIB`.
- Set `timeout_ms` (at most 120000; zero uses the default) for requests.
  `disable_web_fonts`, `disable_subresources` and `defer_images` control
  page resources. Call `tilefinch_view_load_images` to request deferred
  images. These switches don't disable top-level navigation or script
  networking.

Creation writes a diagnostic into the caller's error buffer when it fails.
One view needs no context. For shared budgets, host callbacks or a second
view, see [host services](HOST_SERVICES.md).

### Inspecting an active view

Use `tilefinch_features()` for compiled modules and `tilefinch_view_info` for
the current dimensions, effective quotas and host actions of a particular
view. The latter copies a snapshot without stepping the page or consuming
requests. For example:

```c
TilefinchViewInfo info;
if (tilefinch_view_info(view, &info)) {
    printf("%dx%d, %zu image slots, %u touch contacts\n",
           info.width, info.height, info.maximum_images, info.max_contacts);
}
```

Quotas are ceilings, even when the corresponding feature is disabled. Check
the capability fields separately. For instance, `maximum_script_bytes` is the
aggregate script source allowance, not the JavaScript heap size. The limits
compete for the same pool; use `tilefinch_context_memory` for actual usage.

`memory_bytes` is the whole pool's ceiling, not the sizing hint.
`max_contacts` counts simultaneous contacts through `tilefinch_view_contact`;
zero doesn't disable mouse or primary-touch input.

### Resource sizing

At creation, the library sizes each view from the smaller of its hint
and the available budget. In a context this includes pressure from
existing views. Below 16 MiB free it uses the smallest quotas; creation
can still fail. Limits stay fixed until the view is destroyed. A shared
session keeps the cache limits chosen for its first view.

| Sizing budget | Document | Scripts total | External CSS total | Web font downloads total | Decoded images |
| --- | ---: | ---: | ---: | ---: | ---: |
| 16–32 MiB | 2 MiB | 4 MiB | 2 MiB | 256 KiB | 4 MiB |
| Over 32 to below 64 MiB | 2 MiB | 16 MiB | 2 MiB | 256 KiB | ⅛ budget |
| 64 to below 128 MiB | 4 MiB | 16 MiB | 4 MiB | 512 KiB | ⅛ budget |
| 128 to below 256 MiB | 8 MiB | 32 MiB | 8 MiB | 1 MiB | ⅛ budget |
| 256–512 MiB | 8 MiB | 64 MiB | 8 MiB | 2 MiB | ⅛ budget, up to 48 MiB |

These are admission limits, not separate memory pools or guarantees.
All allocations still compete for the same budget. Image count grows
to 192; a single image download stays capped at 1 MiB. The hint does
not change network concurrency, timeouts or the PSP device profiles.

## Step the view

Submit navigation or send content-relative pointer, keyboard, or scroll
events. Use `tilefinch_view_step` on your event loop to advance navigation,
scripts, optional idle work and bounded tile painting.

- The elapsed milliseconds drive page timers and the navigation watchdog.
  Repeated zero-time steps do not advance either clock. Each step admits
  at most `TILEFINCH_MAX_STEP_MS` (100 ms) of virtual time.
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
no additional saved copy. For deferred painting, accumulate the rectangles
until the next repaint. If the image is scaled or letterboxed, transform
the rectangle to widget coordinates or repaint the full widget, as in
the [Qt frontend](../../frontends/qt/browser.cpp).

A display that is slow to fill or that updates in parts uses
[Display transfer](DISPLAY.md).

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

For a shared soft deadline use the SDK's [budgeted step](RESPONSIVENESS.md)
instead of the ordinary step. This is a per-call choice, not a change to
the device profile, work limits or the split API below.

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
