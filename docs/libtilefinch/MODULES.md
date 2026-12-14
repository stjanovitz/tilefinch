# Package, optional modules and compatibility

This page is for developers who build or package
[libtilefinch](../LIBTILEFINCH.md). It covers what the SDK installs, how
a project links it, the optional modules, the startup compatibility check
and offline replay. Build steps are in
[Getting started](GETTING_STARTED.md#1-build-and-install).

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
- `<tilefinch/gamepad.h>` holds gamepad helpers, with C linkage in C++.
- `<tilefinch/cancellation.h>` is an optional C11-only cancellation latch
  for split painting.

The installed SDK exposes no PSP application settings, raw PSP actions or
late directory setters. The library does not supply browser chrome, a
native video-site provider or a PSP player.

## Checking compatibility

Before initializing a config or passing any structures, check
`TILEFINCH_COMPATIBLE(required_features)` with a mask of required
`TILEFINCH_FEATURE_*` bits (zero if none). A false result means the header
revision, required input prefixes, output sizes or required modules do not match.
Use `tilefinch_api_version()` and `tilefinch_features()` for diagnostics and
optional features. This is an early mismatch check, not an ABI promise:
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
| `TILEFINCH_LIBRARY_REPLAY` | No network trace replay |
| `TILEFINCH_LIBRARY_CURL` | No built-in HTTP client. Use a [host transport](HOST_SERVICES.md#supplying-http-and-storage) or work offline |

These switches affect the library and its clients, not the PSP or lab targets.
The build tree can still configure dependencies needed by other targets.
The `library-minimal` preset turns off every module in the table except
the HTTP client.

## Choosing engine capabilities

The following switches configure the engine itself. They default on for
desktop builds. The PSP and `library-minimal` presets use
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
cmake --preset release -DTILEFINCH_BUILD_LIBRARY=ON
cmake --build build-preset-release --parallel 8
ctest --test-dir build-preset-release -L embedder --output-on-failure
```

The installed-package tests check the [example](../../examples/embed-sdk/README.md),
local fonts, host callbacks, link requests, views sharing a budget and two
independent contexts.
