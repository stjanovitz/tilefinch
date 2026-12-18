# From a device contract to a headless test

This page is for developers of [embedded applications](APPLICATION.md) who
connect a page to their device's hardware. It covers device contracts,
generated bindings, mocks and headless tests.

With a bridge-enabled SDK, write a [JSON contract](../../examples/embed-sdk/device/services.json)
and generate bindings into a **build** directory. Do not generate over your own files.

```cmake
find_package(Tilefinch CONFIG REQUIRED)
add_executable(controller host.c)
target_link_libraries(controller PRIVATE Tilefinch::Tilefinch)
set(ui "${CMAKE_CURRENT_BINARY_DIR}/ui")
foreach(file IN ITEMS app.files index.html)
    configure_file(ui/${file} "${ui}/${file}" COPYONLY)
endforeach()
tilefinch_bind_device(controller services.json "${ui}")
tilefinch_embed_app(controller "${ui}/app.files")
```

The installed tool also runs directly: `python3 tilefinch-bind.py services.json out`.
List `device.js` in app.files and load it as a classic script before your code.
Use the generated `device.d.ts` for editor and compiler checks. There is one contract
per app. Each of up to 32 services is either `request` plus `reply`, ordered
`event` or latest-value `state`. Each payload is a flat record of up to 16
boolean (`bool`), signed/unsigned 32-bit integer (`i32`, `u32`) or finite
double (`f64`) fields. Use lower camelCase names (1–32 ASCII letters or
digits, starting with a lowercase letter). Service names `then` and
`constructor` are reserved. Pass `{}` for an empty record.
Keep using the ordinary bridge for strings, dynamic JSON and streams.

```js
const stop = Device.reading(({value}) => console.log(value));
const result = await Device.setPoint({channel:3, value:19.5, enabled:true});
stop();
```

Include `device.h`, initialize the allowlist with `tf_device_config(&api)`, then
use the normal [bridge loop](BRIDGE.md#host-loop). Match the request name,
decode with `tf_setPoint_request_decode`, check device-specific ranges, and
reply with `tf_setPoint_respond`. Reject invalid requests. Send state with
`tf_reading_send`. Check all return values. Generated helpers put the service
first: `tf_<service>_respond` for requests, `tf_<service>_send` for events
and state. Regenerate the bindings and update callers of the earlier
verb-first helpers. JavaScript names and wire data are unchanged.

The wire format is little-endian;
it requires IEEE binary64 and two's-complement integers. Rebuild both sides
when changing field order or types. The four-byte schema tag detects accidental
mismatches; it is not authentication.

For development in a regular browser without the native bridge, supply
`globalThis.DeviceMock` with the same methods and subscribe functions as
`TilefinchDevice`. Mock results pass through the same record conversion.
For end-to-end testing, run the real engine and mock the hardware in C.
[The controller test](../../examples/embed-sdk/test-device.c) exercises a
subscription, touch, request/reply, title and RGB565 pixel assertions, a
memory ceiling and teardown. The installed `<tilefinch/testing.h>` helpers
are header-only. A wait advances a bounded number of simulated ticks;
it checks a **new** complete frame, not the last retained frame.

## Observing a running app

Initialize `TilefinchAppDiagnostics d = {.struct_size=sizeof d};` and call
`tilefinch_app_diagnostics(app,&d)` on the owner thread. Current memory
categories sum to the context charge (including sibling views); peak,
allocation failures, pressure decisions and application diagnostic counts
cover the context lifetime. Bridge stats distinguish coalescing from refusals.
The last engine turn, worst budget overshoot and turn counts reset on restart.
The last turn's frame sequence and ready time are zero if the managed
runner withheld the frame, including while waiting for `tilefinch.ready()`.
Layout and longest script **slice** times are engine counters, not JS function
profiles. Unavailable timing counters are zero. Sample while the document is
live; fault teardown drops the document and its bridge. No payloads or
application text are included.
