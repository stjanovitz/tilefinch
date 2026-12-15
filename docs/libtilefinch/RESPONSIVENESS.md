# Predictable responsiveness

This page is for developers writing a host for
[libtilefinch](../LIBTILEFINCH.md) who run their own frame loop. It
covers the budgeted step, which shares a soft deadline between the page
and the host, and how to measure the time from input to a displayed
frame. Hosts that use the ordinary step can skip it.

The interface is experimental and opt-in. All installed profiles include
[`<tilefinch/scheduling.h>`](../../include/tilefinch/scheduling.h). The
PSP frontend doesn't compile it. Ordinary steps and split loads don't use
it. There is no VM suspension, host-controlled idle
deadline or hard latency bound.

For a managed application that must recover from a runaway script, see the
[optional JavaScript watchdog](APPLICATION.md#recover-from-a-stuck-script).
It aborts a stuck entry; the budgeted step only defers work at safe boundaries.

## Budget a step

Use the budgeted call **instead of** a normal step. Check
`TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_SCHEDULING)` at startup.
After dispatching a bounded batch of input, subtract its cost and reserve
time for copying and presentation. Supply the remaining allowance in
microseconds, separately from the elapsed milliseconds passed to the page.

```c
TilefinchTurnOptions opt = {
    .struct_size = sizeof(opt), .budget_us = remaining_us,
    .input_pending = input_latched, .user = loop, .input_id = press_id
};
TilefinchTurnReport r = { .struct_size = sizeof(r) };
TilefinchStep step = tilefinch_view_step_budgeted(view, elapsed_ms, &opt, &r);
```

- The optional probe must only inspect a latch; never dispatch or reenter.
  If `!r.advanced`, keep elapsed time for the next step. A zero allowance
  or already-latched input leaves notices pending. Clear the latch after
  handling input and allow positive turns even during continuous motion.
  Don't poll a zero budget in a tight loop. A split load requires its own pump.
- `COMPLETE` means the step returned without a budget stop, not that the
  document is idle. Honor the normal step result and wake instructions.
  On input or time exhaustion, process returned changes and READY frames
  **once**, then service input or renew the allowance. Don't replay effects.
  A backwards clock stops admission; discard the timing sample. Set both
  size fields as the [size rule](../LIBTILEFINCH.md#structure-sizes) says. With invalid options the step does no work, sets
  `stop` to `INVALID` and asks to be called again after the normal idle
  interval. An invalid report buffer cannot receive a result.
- The deadline is soft. The driver checks before load, runtime, paint,
  idle and independent service work, between ordinary tasks and between
  raster tiles. During runtime processing it can also return between
  promise jobs and checkpoint continuations. The next turn resumes the
  outstanding checkpoint before later page tasks; this does not split
  startup or nested input handlers. Required bookkeeping and an admitted operation (including
  a script, checkpoint slice, layout, GC or final composition) may overrun.
  A deferred transfer can go first next time. Callback, tile and byte
  ceilings still apply even if the clock is stationary.
- With the app bridge, ordinary bridge and page task opportunities alternate
  under contention, across calls even with a single callback slot. Empty
  queues don't consume slots. This is not round-robin among every network,
  image and timer source. The page ordering, lifecycle gates,
  cleanup promotion and bounded microtask checkpoints still apply.
- Keep the last displayed surface while paint is pending. To split a READY
  frame copy, call `tilefinch_frame_copy_rows` with the same full destination,
  pitch and capacity, advancing a row cursor on success. Combine the returned
  rectangles (already in frame coordinates). Only present after the last
  row. Don't step or mutate the view while borrowing its frame. To switch to
  input immediately, discard the partial copy and refill before presenting.
  No extra engine framebuffer is allocated. A host without a full-size
  buffer reads bands with `tilefinch_display_read` ([Display transfer](DISPLAY.md)).

### Measuring a response

Use one monotonic clock (`tilefinch_view_clock_us` on the owner). Record
arrival, dispatch start and handler return in `TilefinchPresentation`.
Pass a unique nonzero input ID until a frame actually shows the expected
change. Save that frame's report, document and frame sequence with the
submission and record when the display presents it. Use
`tilefinch_input_latency(&r, &presentation, &latency)` to separate queue,
handler, handler-to-ready, copy/submit and display waits. Match within one
view. Drop superseded responses; a tag alone cannot prove causation.
Without a display callback, report only readiness or submission. Keep
immediate acknowledgement and eventual completion separate.

Phase totals and the longest interval between samples include synchronous
native work. They aren't individual JS function timings. The installed
[test consumer](../../examples/embed-sdk/test-turn.c) checks a visible pixel
change with a simulated display clock. It also exercises a deadline inside
a message flood and interruption between tiles.

If the host needs a hard bound on a physical action, keep that action and
its acknowledgement outside the page and independent of the engine thread.
An engine-safe point is not a deadline guarantee.

## Guidance for application authors

Use [watch/publish](BRIDGE.md) for the
latest reading, [ordered streams](BRIDGE.md#ordered-streams) for data
where gaps matter, and separate request/reply calls for commands. Bound
the producer outside the engine as well. Keep room in shared queues
for commands and handle refusal explicitly.

```js
// Do not build a queue of obsolete readings while the screen is busy.
let latest, scheduled = false;
const unsubscribe = tilefinch.watch("reading", value => {
  latest = value;
  if (scheduled) return;
  scheduled = true;
  requestAnimationFrame(() => {
    scheduled = false;
    drawReading(latest); // small, bounded, no forced layout loop
  });
});

// Process a bounded input with bounded cost per item.
async function indexBatch(records, signal) {
  for (let i = 0; i < records.length;) {
    if (signal.aborted) return;
    const end = Math.min(i + 16, records.length);
    while (i < end) indexOne(records[i++]);
    if (i < records.length) await scheduler.yield();
  }
}
```

A fulfilled promise or `await Promise.resolve()` stays in the microtask
checkpoint. `scheduler.yield()` creates a later task, not necessarily a
later host step. `requestAnimationFrame` runs before paint. None proves
that pixels were displayed. Don't block a command on a frame callback:
hidden pages may not receive one. Cancel superseded batches and handle
rejections. For unpredictable computation, use a native worker with the
bridge ticket and wake protocol; transfer immutable results,
never a view or JS handle.
