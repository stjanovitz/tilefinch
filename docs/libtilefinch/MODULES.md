# Package, optional modules and compatibility

This page is for developers who build or package
[libtilefinch](../LIBTILEFINCH.md). It covers what the SDK installs, how
a project links it, the optional modules, the startup compatibility check
and offline replay. Build steps are in
[Getting started](GETTING_STARTED.md#1-build-and-install).

## Choose a preset

| Preset | Best for | Built-in HTTP | App bridge and tools | Ordered streams | WebP |
| --- | --- | --- | --- | --- | --- |
| `library` | General browser or full SDK development | Yes | Yes | Yes | Yes |
| `library-minimal` | Smaller browser with network access | Yes | No | No | Yes |
| `library-panel` | Local UI with sensor readings and streamed data | No | Yes | Yes | Yes |
| `library-appliance` | Local UI with commands, readings and small native graphics | No | Yes | No | No |

All four include Canvas 2D, scheduling and display transfer. Only `library`
enables WebAssembly, WebGL, media capture, GIF and network replay by default.
The appliance preset also disables engine trace logging.
[Native canvas frames](BRIDGE.md#native-canvas-frames) use the bridge's
latest-value queue, not ordered streams.

Use the [build instructions](GETTING_STARTED.md#1-build-and-install) with
your chosen preset in a fresh directory. A host can still supply a transport
without built-in HTTP; use an [application context](APPLICATION.md) to load
only bundled assets.

## The installed package

An independent CMake project uses:

```cmake
find_package(Tilefinch CONFIG REQUIRED)
target_link_libraries(my_frontend PRIVATE Tilefinch::Tilefinch)
```

Set `-DCMAKE_PREFIX_PATH` to the SDK install prefix when configuring that project.
The SDK installs one shared library, public headers under `include/tilefinch`,
license notices and CMake package files. The
`TilefinchEmbed` package and `Tilefinch::Embed` target are compatibility
names that still work for source builds. Recompile consumers against the
matching headers after an upgrade.
Normal prefix installs can be moved as a unit;
the system libraries used by the host build (such as libcurl, OpenSSL and
zlib) still have to be available. The package is for source integration,
not a standalone redistribution bundle.

Keep the installed notice directory (`share/licenses/tilefinch/` by
default) with redistributed copies. See [licensing](../LICENSING.md).

## Headers

- `<tilefinch/view.h>` is enough to create a view, navigate, handle input
  and requests, step and present frames. It includes the host callback
  tables and the constants in `<tilefinch/view_limits.h>`.
- `<tilefinch/page_tools.h>` adds inspection, selection, tabs, history
  lists, saved pages and native text drawing.
- `<tilefinch/transfers.h>` adds downloads, file selection, playback and captions.
- `<tilefinch/embed.h>` includes all three groups. Existing clients can
  keep using it. Header choice does not switch compiled features on or off.
- `<tilefinch/advanced.h>` adds split scheduling, work limits, previews,
  split tabs and native field tickets.
- `<tilefinch/scheduling.h>` adds [budgeted steps](RESPONSIVENESS.md),
  frame bands and presentation timing. All SDK profiles include it;
  using the normal step does not opt in.
- `<tilefinch/gamepad.h>` holds gamepad helpers, with C linkage in C++.
- `<tilefinch/bridge.h>` and `share/tilefinch/bridge.d.ts` are installed
  only with the optional [application bridge](BRIDGE.md).
- `<tilefinch/application.h>` adds [packaged applications](APPLICATION.md)
  with a CMake helper, packer and preview when the bridge is built.
- `<tilefinch/testing.h>` provides application test helpers with the bridge.
- `<tilefinch/streams.h>` and `share/tilefinch/streams.d.ts` add optional
  [ordered binary streams](BRIDGE.md#ordered-streams) to that bridge.
- `<tilefinch/cancellation.h>` is an optional C11-only cancellation latch
  for split painting.
- `<tilefinch/display.h>` adds [display transfer](DISPLAY.md): changed
  regions, partial reads and held frames. It is installed only with
  `TILEFINCH_LIBRARY_DISPLAY`.

The installed SDK exposes no PSP application settings, raw PSP actions or
late directory setters. The library does not supply browser chrome, a
native video-site provider or a PSP player.

## Checking compatibility

Before initializing a config or passing any structures, check
`TILEFINCH_COMPATIBLE(required_features)` with a mask of required
`TILEFINCH_FEATURE_*` bits (zero if none). A false result means the header
revision, required input prefixes, output sizes or required modules do not match.
Use `tilefinch_api_version()` and `tilefinch_features()` for diagnostics and
optional features, for example `TILEFINCH_FEATURE_DISPLAY` for
[display transfer](DISPLAY.md). This is an early mismatch check, not an ABI promise:
rebuild with the matching SDK when the API revision changes. The shared
library carries its API revision in its file name.

Initialize the view config with `tilefinch_view_config_init`. Give each
host and storage table its own byte size in `struct_size`. The SDK reads
only complete supported prefixes, ignores unknown trailing fields and
treats omitted optional callbacks as absent. The three embedded HTTP
callbacks are a single fixed group. Changes to by-value results still
require matching headers and a new API revision.

## Optional modules

The following library-only CMake options default to ON. Turn them off at
configure time for a smaller SDK. They cannot enable a feature excluded by
the underlying toolchain or project configuration. Query the result with
`tilefinch_features()`; these are build capabilities, not permissions.

| Option | What OFF means |
| --- | --- |
| `TILEFINCH_LIBRARY_WASM` | No WebAssembly global or linked WAMR interpreter |
| `TILEFINCH_LIBRARY_WEBGL` | No WebGL constructors; `getContext("webgl")` returns null. Canvas 2D still works |
| `TILEFINCH_LIBRARY_MEDIA_CAPTURE` | No MediaStream or mediaDevices capture module |
| `TILEFINCH_LIBRARY_GIF` | No GIF decoder |
| `TILEFINCH_LIBRARY_WEBP` | No WebP decoder or WebP picture selection. Check `TILEFINCH_FEATURE_WEBP` |
| `TILEFINCH_LIBRARY_REPLAY` | No network trace replay |
| `TILEFINCH_LIBRARY_BRIDGE` | No application bridge, bundle loader or preview tools. Defaults off with `TILEFINCH_COMPACT`. |
| `TILEFINCH_LIBRARY_STREAMS` | No stream sources or async iterators. Requires the bridge and defaults off with `TILEFINCH_COMPACT`. |
| `TILEFINCH_LIBRARY_CURL` | No built-in HTTP client. Use a [host transport](HOST_SERVICES.md#supplying-http-and-storage) or work offline |
| `TILEFINCH_LIBRARY_DISPLAY` | No changed-region report, partial read or frame hold. The complete-frame calls remain. |

These switches affect the library and its clients, not the PSP or lab targets.
The build tree can still configure dependencies needed by other targets.
See [Choose a preset](#choose-a-preset) for the default combinations.

## Choosing engine capabilities

The following switches configure the engine itself. They default on for
desktop builds. The PSP, `library-minimal`, `library-panel` and
`library-appliance` presets use
`TILEFINCH_COMPACT=ON` to default them off. This does not change page
memory limits. For example, build a small SDK for a touchscreen in a fresh
tree (CMake retains previously selected options):

```sh
cmake --preset library -DTILEFINCH_COMPACT=ON -DTILEFINCH_MULTITOUCH=ON
cmake --build --preset library
```

| Switch | What it adds |
| --- | --- |
| `TILEFINCH_MULTITOUCH` | Multi-contact input and Touch Events. Enable separately for each [touch-capable view](INPUT.md#pointer-focus-and-scroll). |
| `TILEFINCH_DRAG_AND_DROP` | In-document mouse drag events and a string data store, not OS file transfers. Ordinary pointer events and map panning work without it. |
| `TILEFINCH_WINDOW_ACTIONS` | New-window notices and script-requested exit confirmation. |
| `TILEFINCH_LOCAL_PAYLOADS` | Script-triggered file selection, generated downloads and blob audio. Ordinary file inputs and HTTP downloads do not depend on it. |
| `TILEFINCH_EXTENDED_CANVAS` | Additional sampling, text and path drawing optimizations. Canvas 2D remains available without it. |
| `TILEFINCH_LARGE_IMAGE_PRELOADS` | A larger working set for detached images when the page and image budgets allow it. |

The first four require the host view adapter and are excluded from the
PSP app. Check the matching bit in `tilefinch_features()` before requesting
a capability, for example `TILEFINCH_FEATURE_WINDOW_ACTIONS`. A compiled
feature does not override per-view settings or resource quotas.

## Offline replay

To run offline checks, set `replay_directory` before creation; an
unavailable replay fails creation rather than switching to live requests.
Destroy the view before starting another replay. Replay is exclusive
across all views in the process, and it needs its own context without a
host HTTP or storage driver.

## Testing the SDK

The `check-libtilefinch` target tests a relocated install; see
[Build just libtilefinch](../DEVELOPMENT.md#build-just-libtilefinch).
To test the relocated SDK alongside the device view and frontend parity
journeys, build the full host suite instead:

```sh
cmake --preset release -DTILEFINCH_BUILD_EMBED_API=ON
cmake --build build-preset-release --parallel 8
ctest --test-dir build-preset-release -L embedder --output-on-failure
```

The installed-package tests check the [example](../../examples/embed-sdk/README.md),
local fonts, host callbacks, link requests, views sharing a budget and
multiple independent contexts (including concurrent WebAssembly).
