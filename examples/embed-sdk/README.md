# Embed Tilefinch in another application

This experimental C API is a small desktop/host interface, not a stable
binary SDK. The standalone example builds using just the installed package
and `<tilefinch/embed.h>`; it needs no SDL or PSP SDK. It checks blank startup,
local HTML, scrolling, JavaScript click handling, a link, and local Back.
The installed-package tests also verify optional local font selection.

Build the package on macOS or Linux from the Tilefinch checkout:

```sh
cmake --preset release -DTILEFINCH_BUILD_EMBED_API=ON
cmake --build build-preset-release --target tilefinch_embed tilefinch-embed-view-test --parallel 8
cmake --install build-preset-release --component tilefinch-embed --prefix /tmp/tilefinch-sdk
ctest --test-dir build-preset-release -L embedder --output-on-failure
```

An independent CMake project can then use:

```cmake
find_package(TilefinchEmbed CONFIG REQUIRED)
target_link_libraries(my_frontend PRIVATE Tilefinch::Embed)
```

Set `-DCMAKE_PREFIX_PATH=/tmp/tilefinch-sdk` when configuring that project.
The install contains the public header and both the adapter and its private
engine runtime library. Normal prefix installs can be moved as a unit;
the system libraries used by the host build (such as libcurl, OpenSSL and
zlib) still have to be available. The package is for source integration,
not a standalone redistribution bundle.

## Event loop and ownership

1. Initialize `TilefinchViewConfig`, set a viewport and page memory limit,
   then create a view. Use one view on one owner thread, without reentry.
   To supply a local TrueType/OpenType sans fallback, set `sans_font_path`
   before creating the view. Leaving it unset uses the built-in fallback.
   The supplied file counts against the view's memory budget; creation fails
   if it cannot load the specified font.
2. Submit navigation or send content-relative pointer, keyboard, or scroll
   events. Use `tilefinch_view_step` on your event loop to advance navigation,
   scripts, optional idle work and bounded tile painting. The elapsed
   milliseconds drive page timers; a step is not a hard real-time deadline.
3. Upload or copy an RGB565 frame only when the step returns
   `TILEFINCH_PAINT_READY`, before your next mutating call. The previous
   displayed copy is yours to keep when work is pending or fails. There is
   no additional complete-frame copy in the adapter.
4. A second navigation while one is loading is refused. Cancel releases
   the pending job; the next step delivers the terminal result once.
   Ordinary Back/Forward can fetch; for your own local documents supply
   fresh HTML for the exact peeked history URL. The view does not keep
   a separate copy of that HTML.

Native chrome, device media, custom platform services, persistent profiles,
and dynamic viewport resizing are not part of this first interface. The
SDL app uses the same input and event-loop API; it keeps its existing
in-tree font and fixture facilities. PSP builds do not include the adapter.
