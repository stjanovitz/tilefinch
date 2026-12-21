# Local application bridge

This page is for developers writing a host for
[libtilefinch](../LIBTILEFINCH.md) that exposes native services to its
own trusted HTML. It covers the bridge configuration, the page interface,
the host loop and ordered streams.

Use the optional bridge when you own both the HTML and the native services.
For example, a thermostat can send its current temperature to an HTML panel
and let a button on that panel request a reset. Neither side has to build
JavaScript source from data. Calls don't occupy the browser's native prompt.

This is an experimental SDK module, not a browser extension or a sandbox.
Only use trusted pages. Use a dedicated context with no
shared profile or untrusted input. The inline mode below declines HTTP;
[embedded application mode](APPLICATION.md) serves bundled files instead.
Neither mode provides OS-level network or process isolation. Don't mix
browsing and application UI in the same context.

Only the [managed runner](APPLICATION.md#managed-lifecycle) also provides
`tilefinch.ready()` and `tilefinch.fail()`. These signals work without
granting any native methods.

## Run the example

After [building and installing the SDK](GETTING_STARTED.md#1-build-and-install)
with the ordinary `library` preset, run from the source checkout:

```sh
cmake -S examples/embed-sdk -B "$work/dashboard" -DCMAKE_PREFIX_PATH="$work/sdk"
cmake --build "$work/dashboard" --target tilefinch-dashboard
"$work/dashboard/tilefinch-dashboard" fonts/DejaVuSans-Latin.ttf "$work/frame.ppm"
```

[dashboard.c](../../examples/embed-sdk/dashboard.c) simulates a sensor,
renders into a 480×272 framebuffer, presses Reset peak with pointer input
and writes the last frame. No server, window system or hardware is needed.
A real host would use elapsed time and device events rather than a fixed loop.

## Load an app

Include [`<tilefinch/bridge.h>`](../../include/tilefinch/bridge.h).
Check `TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_BRIDGE)` first. The header,
exports and `share/tilefinch/bridge.d.ts` are omitted with
`-DTILEFINCH_LIBRARY_BRIDGE=OFF`, the default with `TILEFINCH_COMPACT`
unless a preset turns it on; see [Choose a preset](MODULES.md#choose-a-preset).

1. Initialize a view config. Set its context to the result of
   `tilefinch_bridge_context_create(bytes, host)`. Check for null **before**
   creating a view. Don't supply a custom HTTP driver. Leave JavaScript on.
2. Initialize `TilefinchBridgeConfig` with `tilefinch_bridge_config_init`
   and check its result. The config follows the
   [size rule](../LIBTILEFINCH.md#structure-sizes).
   Set `methods` and `events` to string arrays and set their counts. Each list
   allows up to 32 unique, case-sensitive names of 1–64 ASCII letters,
   digits, dots, underscores or hyphens. Registration is exact, not a prefix.
3. Call `tilefinch_view_load_app_html(view, url, html, length, &api)`.
   The configuration and names need only survive this call. Resolve pending
   draft decisions first. Check success before starting native producers.
4. Save `tilefinch_bridge_document(view)`. This opaque ID belongs to one
   script realm. On a change (including zero), cancel all work and stop
   all subscriptions for the old document. Do the same on destruction.
   There are no per-request callbacks during teardown. An ordinary load,
   even with the same URL, does not install the bridge. History is not a
   way to restore a grant; load the app explicitly again.
5. The page can end its bridge document itself: it reloads, navigates,
   or its script stops at its memory limit. The step in which the bridge
   document ends or changes raises `TILEFINCH_CHANGE_BRIDGE`. A host launch
   raises nothing, because the host already knows. `tilefinch_view_reload`
   returns false while the launched document is current and leaves it
   running; to start over, launch again.

## Page interface

```js
const api = window.tilefinch;
if (api?.version === 1 && api.supports("peak.reset")) {
    const stop = api.watch("cabin.temperature", value => {
        document.querySelector("#t").textContent = value.toFixed(1);
    });
    document.querySelector("#reset").onclick = async () => {
        try {
            const peak = await api.invoke("peak.reset", null, {timeoutMs: 1000});
            document.querySelector("#p").textContent = peak.toFixed(1);
        } catch (error) {
            document.querySelector("#p").textContent = error.name;
        }
    };
    // Call stop() when the panel is removed.
}
```

- `invoke(method, argument?, {signal?, timeoutMs?}?)` returns a Promise.
  Omitted arguments become JSON null. Accepts finite JSON values, arrays
  and plain objects (depth up to 32), or a top-level ArrayBuffer or view.
  Binary input copies only the visible bytes. Binary replies arrive as
  ArrayBuffers. No transfer of ownership, implicit Base64 or shared memory.
- `on(name, callback)` receives ordered events emitted after registration.
  `watch(name, callback)` receives the latest published state, including
  an existing snapshot, then changes. Both return an idempotent unsubscribe
  function. These are distinct streams even when the name is the same.
  A listener that throws is an ordinary uncaught error, as in a timer:
  the window `error` event fires and later deliveries continue.
- Unsupported names, admission failures, cancellation and expiry use
  `NotSupportedError`, `QuotaExceededError`, `AbortError` and `TimeoutError`.
  Invalid JSON replies reject with `DataError`. Hosts can reject with
  `DeviceError`, `InvalidArgumentError`, `NotSupportedError` or `AbortError`.
  These names are on Error objects, not a promise of DOMException identity.
  Listener registration errors throw synchronously.

## Host loop

Drain `tilefinch_bridge_poll` after loading, input and stepping.
`TILEFINCH_CHANGE_BRIDGE` means: poll, and re-check
`tilefinch_bridge_document`. Don't retain
borrowed names or arguments across another mutating call. Validate each
method's payload in the host. Reply with UTF-8 JSON (length excludes the
terminator) or bytes. Queue acceptance checks the envelope and byte limits;
JSON parsing happens on delivery.

| Request | Host action |
| --- | --- |
| CALL | Resolve or reject its ID exactly once, now or later. If a reply doesn't fit, retry with less data or reject without allocating a payload. |
| CANCEL | Stop the operation. JavaScript has already cancelled it or timed out. No reply is needed. Calls cancelled before polling produce neither notice. |
| WATCH | Start a producer on the first watcher, then publish its state. |
| UNWATCH | Stop it on the last unsubscribe. The last snapshot remains available. |

`tilefinch_bridge_emit` queues one ordered event for current listeners only.
`tilefinch_bridge_publish` replaces one state snapshot per topic; identical
bytes are suppressed and slower consumers skip intermediate samples.
Both require the original document ID. If either returns false, don't spin:
skip or retry later as appropriate. Accepted data is copied. Pump another
step after enqueuing work. Up to four bridge callbacks share the ordinary
script budget per turn, with Promise jobs between callbacks. Timeouts count
active step milliseconds, not elapsed wall time while the host is suspended.

To reply off-thread, copy the request data first. Reserve space on the
owner thread using `tilefinch_bridge_ticket(view, id, capacity)`. If the
ticket ID is zero, no handoff happened. Otherwise pass just that ticket and
your own data to a worker. Call `tilefinch_bridge_complete(ticket, value,
TILEFINCH_BRIDGE_OK)` or supply an error. The worker copies into reserved
space and signals the context waker if installed. It never runs page code.
An oversized response can be retried within the reservation. An expired,
duplicate or retired ticket returns false. Acceptance isn't proof of delivery:
navigation or cancellation can still discard the reply. Join workers before
unloading the library. See [thread rules](HOST_SERVICES.md).

## Native canvas frames

For a small waveform, instrument or camera preview, declare a dedicated
event topic in the bridge config. Give the canvas the **intrinsic** width
and height of the frames. CSS may scale it for display.

```js
const stop = tilefinch.surface("scope", document.querySelector("canvas"));
// Call stop() when the instrument is no longer needed.
```

Start producing on WATCH, stop on UNWATCH. On the owner thread, use the
current document ID and supply the pitch and capacity in bytes:

```c
bool queued = tilefinch_bridge_surface(view, document_id, "scope",
    TILEFINCH_RGB565, width, height, pixels, pitch, capacity);
```

The host may reuse its buffer on return. Only the latest snapshot is
retained; refusal leaves the old one intact. Delivery uses ImageData and
putImageData, not shared GPU memory. The page ignores mismatched dimensions.
The call returns false unless the page is watching the topic.

| Input | Requirement |
| --- | --- |
| Width and height | 1–65,535 pixels each |
| Format | `TILEFINCH_RGB565` in native byte order (2 bytes per pixel) or straight-alpha `TILEFINCH_RGBA8888` (4 bytes per pixel) |
| Pitch | Bytes between row starts, at least one row; padded rows are accepted |
| Capacity | At least `(height - 1) * pitch` plus one row |
| Queued payload | `4 + 4 * width * height` bytes for either format |

Allow the queued payload in both [limits](#bounds-and-diagnostics)
plus room for other messages in the queue. For example, 320×180 requires
raising both defaults, not the application memory limit. For larger
surfaces compose at the host display instead.

## Ordered streams

Choose a stream when **every byte matters** and the page controls how
fast it consumes data. Use `watch` instead when a fresh sample replaces
the previous one. Use `on` for discrete notifications.

This optional SDK module requires the bridge.
[Choose a preset](MODULES.md#choose-a-preset) lists the presets that build
it; `-DTILEFINCH_LIBRARY_STREAMS=OFF` omits it. Check `TILEFINCH_FEATURE_STREAMS` and include
[`<tilefinch/streams.h>`](../../include/tilefinch/streams.h). A
streams-enabled install includes `share/tilefinch/streams.d.ts`, which
references `bridge.d.ts`.

For example, to read a recording from a fast local file, define these
callbacks in a host that includes `<stdio.h>`:

```c
static void *open_recording(void *user)
{
    (void)user;
    return fopen("recording.gps", "rb");
}

static TilefinchStreamResult read_recording(void *handle, void *buffer, size_t capacity)
{
    FILE *f = handle;
    size_t n = fread(buffer, 1, capacity, f);
    if (n) return tilefinch_stream_data(n);
    return ferror(f) ? tilefinch_stream_error() : tilefinch_stream_end();
}

static void close_recording(void *handle) { fclose(handle); }
```

Register the source before loading the trusted app. Set `struct_size`
as the [size rule](../LIBTILEFINCH.md#structure-sizes) says. The SDK
copies the descriptor and name during loading; keep any `user` data alive
until document teardown. Apps can register up to eight distinct sources, with
or without methods and events.

```c
if (!TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_BRIDGE | TILEFINCH_FEATURE_STREAMS))
    return false;
TilefinchBridgeConfig api;
if (!tilefinch_bridge_config_init(&api)) return false;
TilefinchStreamSource recording = {
    .struct_size = sizeof(recording), .name = "recording.read",
    .open = open_recording, .read = read_recording, .close = close_recording,
    .chunk_bytes = 16384, .max_chunks = 4
};
if (!tilefinch_bridge_register_stream(&api, &recording)) return false;
return tilefinch_view_load_app_html(view, url, html, length, &api);
```

Keep stepping the view. No separate poll or acknowledgment is required
for stream data. The page sees `stream` only with registered sources:

```js
async function drawRoute(signal) {
    for await (const buffer of tilefinch.stream("recording.read", {signal})) {
        await processChunk(new Uint8Array(buffer));
    }
}
```

The first `next()` reserves the window before the source opens. Every
subsequent `next()` releases the previous chunk's credit. In the example
above, while `processChunk` is pending, at most three further chunks can
be read. Use `max_chunks = 1` for no read-ahead. Each chunk is an independent
ArrayBuffer of exactly the bytes returned. A short read isn't EOF. Data
already queued is delivered in order before an end or source error.

- Choose 1–16 chunks. Each must fit `max_message_bytes`; the full window
  counts toward `max_queue_bytes` and the content budget. The example
  reserves the entire default 64 KiB queue. Leave room for other streams,
  calls or notifications if needed. JavaScript copies use the JS heap, so
  retaining every buffer defeats the purpose of streaming.
- One active iterator per source per document, one outstanding pull per
  iterator. Concurrent pulls reject with `InvalidStateError`. Unknown
  sources reject with `NotSupportedError`, unavailable queue space with
  `QuotaExceededError`, and open/read failures with `DeviceError`.
- An optional `timeoutMs` applies separately to each outstanding pull,
  capped by the bridge timeout. It does not run while the consumer is
  processing a chunk. AbortSignal cancellation and timeout reject with
  `AbortError` and `TimeoutError` respectively.
- Breaking out of the loop cancels the stream. If manually iterating,
  call `await iterator.return()` when finished; dropping a reference alone
  doesn't release a window. Cancellation discards pending bytes. The host
  closes each successfully opened handle once, on the owner pump or at
  document teardown, before opening that source again.

### Waiting for a device or worker

The owner runs at most one read per source and four total per step.
Callbacks must be short and must not reenter the SDK. Never wait for
slow disk, network or device I/O in a callback. For asynchronous work:

1. Return `tilefinch_stream_wait()` from `read`. Do not keep the buffer.
   The SDK calls your `on_wait(handle, ticket)` and stops reading this
   source. Arrange for a worker to signal the ticket.
2. Call **either** `tilefinch_stream_ready(ticket)` to retry the read or
   `tilefinch_stream_complete(ticket, tilefinch_stream_data(n), bytes)`
   to supply a chunk. Completion also accepts end/error with NULL data.
   The SDK copies the bytes and signals the host waker. Invalid lengths
   are refused without consuming the ticket. Each wait gets a new ticket.
3. Stop producers on close. Workers should own any data they still need;
   they must not retain the handle after close. Duplicate or retired
   tickets return false. Join workers before unloading the library.

See [the installed SDK tests](../../examples/embed-sdk/test-streams.c)
for examples including a paused consumer and worker-thread delivery.

## Bounds and diagnostics

| Config field | Default | Maximum |
| --- | ---: | ---: |
| max_pending_requests | 8 | 16 |
| max_listeners | 16 | 32 |
| max_deliveries (ordered event queue) | 16 | 32 |
| timeout_ms | 5,000 | 60,000 |
| max_message_bytes | 16 KiB | 256 KiB |
| max_queue_bytes | 64 KiB | 1 MiB |

Limits must be positive; a message must fit the queue. A caller can shorten
the timeout, not extend it. Zero in the JavaScript options uses the host
timeout. The queue counts payload bytes, including request arguments, latest
states, reserved stream windows and worker capacities. Metadata, temporary copies and JS
objects also consume the ordinary content budget. `tilefinch_bridge_stats`
returns current and peak payload bytes, pending calls, listener count,
coalescing, refusals, late owner replies and timeouts for the active app.
It contains no message contents. Counters aren't an audit log; a worker
that gets a stale ticket must check the return value itself.
