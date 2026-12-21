# libtilefinch example

This directory is for developers trying
[libtilefinch](../../docs/LIBTILEFINCH.md). It holds a small program that
uses only the installed SDK, and the test programs the SDK check runs.

- [main.c](main.c) and [CMakeLists.txt](CMakeLists.txt) are the example.
  It includes `<tilefinch/view.h>` and needs no SDL or PSP SDK. It checks
  blank startup, local HTML, scrolling, JavaScript click handling, a link,
  and local Back, then prints `PASS: installed Tilefinch API`.
  [Getting started](../../docs/libtilefinch/GETTING_STARTED.md) builds and
  runs it.
- [dashboard.c](dashboard.c) uses the optional [application bridge](../../docs/libtilefinch/BRIDGE.md).
  It sends simulated temperatures to JavaScript, clicks a button to call
  the host, and can write the resulting frame to a PPM file.
- [test-device.c](test-device.c) uses a [device contract](device/services.json)
  to generate typed bindings, simulate a device and verify input and
  [canvas frames](../../docs/libtilefinch/BRIDGE.md#native-canvas-frames).
- [test-lifecycle.c](test-lifecycle.c) exercises the
  [managed runner](../../docs/libtilefinch/APPLICATION.md#managed-lifecycle)
  from creation to destruction.
- [test-watch.py](test-watch.py) and [test-store.c](test-store.c) show
  [developer hot reload](../../docs/libtilefinch/APPLICATION.md#developer-hot-reload),
  trial updates and rollback with a directory or host-provided storage.
- [display.c](display.c) feeds a simulated SPI panel through an 8-row
  buffer with [display transfer](../../docs/libtilefinch/DISPLAY.md): it
  sends only the changed rectangles, rotated and in the panel's byte order,
  and holds the frame while the bands go out.
- [test-streams.c](test-streams.c) exercises [ordered streams](../../docs/libtilefinch/BRIDGE.md#ordered-streams)
  with a generated recording, a paused consumer and worker completions.
- The `test-*` files check local fonts, host callbacks, link requests,
  views sharing a budget, multiple independent contexts (including concurrent
  WebAssembly), host storage and C++ use. The [SDK check](../../docs/libtilefinch/MODULES.md#testing-the-sdk)
  builds and runs them against a relocated install.
  [test-services.c](test-services.c), [test-storage.c](test-storage.c) and
  [test-context.c](test-context.c) are the worked examples the reference
  pages point to.

The API reference starts at the
[library's home page](../../docs/LIBTILEFINCH.md#where-next).

The files in this directory are MIT-licensed. The library, API and engine
use the [Tilefinch Community License](../../LICENSE), including when
embedded in a different frontend. See
[licensing](../../docs/LICENSING.md) for commercial use.
