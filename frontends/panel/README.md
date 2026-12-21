# Linux touchscreen panel

This page is for developers running a
[packaged application](../../docs/libtilefinch/APPLICATION.md) on a
dedicated Linux touchscreen.

A small example of a device booting straight into a local HTML application.
This is a standalone consumer of the **installed** libtilefinch C SDK. There
is no browser chrome, desktop session, SDL, Qt, GPU renderer or web server.
The example assumes little-endian Linux with one dedicated display and
up to four input devices. Use the [desktop frontends](../README.md) for a window.

## Build on Linux

Start in the repository root. In addition to the [SDK prerequisites](../../docs/libtilefinch/GETTING_STARTED.md#1-build-and-install),
install pkg-config and the development files for libdrm and libevdev
(`libdrm-dev libevdev-dev` on Debian/Ubuntu). The preset omits the built-in
HTTP client; curl headers are still needed at build time. Python 3.8+ packs
only the files named in [ui/app.files](ui/app.files).

```sh
cmake --preset library-panel
cmake --build --preset library-panel --parallel 4
cmake --install build-preset-library-panel --component tilefinch-embed --prefix "$PWD/build-panel-sdk"
cmake -S frontends/panel -B build-panel -DCMAKE_PREFIX_PATH="$PWD/build-panel-sdk"
cmake --build build-panel
ctest --test-dir build-panel --output-on-failure
```

The tests open no devices. They run the bundled app in two padded memory
buffers and pass simulated input reports through the real translator.
They check rotation, pixel conversion, pause by touch, resume by key,
encoder focus, group changes, cancelling or saving an edited name,
disconnecting mid-touch, display recovery, checkpoint restoration and
the restart limit. The persistence test uses an empty temporary store.
For an extended, separate SDK test with a simulated intermittent display,
use a native build with the SDK test prerequisites (including C++):

```sh
cmake --build build-preset-library-panel --target check-libtilefinch --parallel 4
build-preset-library-panel/embed/sdk-check/external-build/tilefinch-panel-test --soak
```

The soak advances an hour of **virtual** time in 100 ms ticks. It exercises
ordered stream reads, canvas replacement, taps, caught allocation failures,
full refresh after simulated reconnects, pixel comparison and clean teardown.
It does not measure real-time throughput or exercise a physical cable.

## Run on a dedicated device

Use an active console or dedicated appliance session with display ownership
(DRM master), no compositor using the card, and read access to just the chosen
input nodes. Substitute the card and touchscreen paths for your board. A
local TrueType font is optional but recommended.

```sh
build-panel/tilefinch-panel --card /dev/dri/card0 --input /dev/input/event2 \
  --font /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf --rotate 0 --memory 32
```

- `--rotate` is clockwise: 0, 90, 180 or 270. Touch is mapped back through
  the inverse rotation. Use a calibrated touchscreen reporting ABS_X/Y and
  BTN_TOUCH, or Linux multitouch protocol B (primary slot zero only).
- Repeat `--input` to combine one touchscreen with a keyboard, rotary
  encoder or button pad. Tab or arrows change focus. A dial or wheel
  wraps within a group; Page Up/Down switch groups. Enter, OK or BTN_0
  activate; BTN_1 advances groups. Select the panel name to edit it with
  the on-screen keypad. Back or Escape discards the draft. The name and
  pause setting survive an app restart in memory.
- Optional `--updates DIR` enables [managed app updates](../../docs/libtilefinch/APPLICATION.md#replace-an-application-without-rebuilding-the-host)
  in an existing private directory. Stage changes with
  `python3 build-panel-sdk/share/tilefinch/tilefinch-pack.py frontends/panel/ui/app.files --stage DIR`
  and relaunch the same binary. This also persists the name and pause
  setting across process restarts. Without this option the panel uses
  only the compiled UI and writes no settings.
- `--memory` sets the context budget in MiB (default 32). Host allocations,
  including two scanout buffers of pitch × physical height each, are separate.
- The example chooses the preferred compatible mode, otherwise the first
  compatible mode. The UI needs at least 480×272 after rotation; start with
  800×480. The driver must support CPU-mappable XRGB8888 dumb buffers,
  legacy KMS and page flips. Each ready frame is copied into the back buffer
  before flipping. The loop waits for completion before reusing the old
  front buffer.
- After losing an input device, the panel cancels a pending touch and
  retries its path once a second. Prefer stable paths such as
  `/dev/input/by-id/…`. Display loss or a failed flip suspends the app
  and retries the card for up to 30 attempts. Reconnection requires the
  same dimensions and triggers a full repaint. Repeated presentation
  failures without a successful frame stop the panel.
- A JavaScript watchdog checks for runaway execution at VM polls. The
  host attempts at most three app restarts in a one-minute window before
  exiting. It restores settings before the app signals readiness.
- Stop with SIGINT or SIGTERM. Check that the previous console returns.
  This example does not manage seats, VT switching or multiple outputs.
  Verify scanout, touch corners, button focus, orientation, physical
  unplug/reconnect and restoration on the target board before deploying.

The sensor in [main.c](main.c) is simulated. Substitute a nonblocking source
for `sample`; it sends a number over the `sample` bridge event. The
other allowed event is `back` for the editor. The
[UI](ui/panel.js) keeps a bounded history. Use the [stream API](../../docs/libtilefinch/BRIDGE.md)
for ordered delivery with backpressure. The managed runner owns the view;
the display never retains borrowed SDK pixels across a step.
