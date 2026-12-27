# Core embedding example

**Building a frontend?** Start with [libtilefinch](../../docs/LIBTILEFINCH.md)
for the public API. This example is for testing engine internals.

This optional headless C program links `tilefinch_core` without PSP chrome
or a PSP SDK. It is an example of the existing in-tree interfaces, not a
stable SDK, a browser application, or a new device port.

From the repository root, using the normal [host build prerequisites](../../docs/DEVELOPMENT.md):

```sh
cmake --preset release -DTILEFINCH_BUILD_CORE_EMBEDDER=ON
cmake --build build-preset-release --target tilefinch-core-embedder
ctest --test-dir build-preset-release -R '^tilefinch-core-embedder' --output-on-failure
build-preset-release/examples/core-embedder/tilefinch-core-embedder \
    examples/core-embedder/demo.html --snapshot /tmp/tilefinch-core-embedder.ppm
```

The fixture is entirely local. The program commits HTML with author CSS and
JavaScript, scrolls one screen, and dispatches a pointer press/release in the
lower-right corner. The page turns a status square green only if the click
reaches it and the CSS/device viewport has the correct dimensions. It also
checks painted pixels in every visible tile (including beyond both PSP
screen axes), returns through Back at the saved scroll position, and
deliberately refuses one candidate allocation to
check that the existing page survives. With the default host fetch trace enabled,
the second test additionally cancels a pending navigation using a recorded
response; it needs neither a network socket nor a server. Both tests assert
that the budget is empty after engine shutdown.

The example uses an 800×480 RGB565 surface and a 16 MiB page budget. It gives
the bounded tile cache 40 slots: an unaligned viewport can need 7×5 visible
tiles, before prefetch. These are the example's choices, not PSP defaults.
The engine and all input/render calls stay on one owner thread. Install the
platform services before creating the engine and clear them only after
destroying it. Presentation receives borrowed RGB565 pixels with stride
in pixels; use them synchronously or copy them into storage owned by the
frontend before returning. Render and navigation work are pumped in bounded
steps rather than by an unbounded frontend wait.

Native builds still verify the generated bootstrap against the host
generator. Cross builds verify the committed source/artifact manifest
instead of attempting to run a target executable during the build. A new
target still needs a suitable C toolchain, target dependencies and runtime
validation.

## Canvas 2D limits

By default authored Canvas 2D drawing buffers are scaled to fit 480×272
and 512 KiB of RGBA pixels; scripts still see the size they asked for.
Published canvas snapshots above 1 MiB are kept in a document's image table
only while the page has memory to spare. To use larger Canvas 2D buffers,
configure `BrowserConfig.canvas_2d` before creating the engine. This setting
does not change framebuffer or CSS viewport dimensions:

```c
config.canvas_2d = (Canvas2DLimits) {
    .maximum_width = 800,
    .maximum_height = 480,
    .maximum_surface_bytes = 800u * 480u * 4u,
    .maximum_publication_bytes = 800u * 480u * 4u
};
```

This allows one full-size published snapshot. Each dimension may be at most
4,096; the RGBA ceilings may be at most 4 MiB per surface and 16 MiB of
published surfaces. These settings grant no memory up front: the existing
script heap and page Budget can still refuse an allocation. WebGL retains
its per-surface drawing limits and shares the configured publication allowance.
Past the default allowance, further snapshots are admitted only while the
page Budget keeps a reserve for the rest of the page.
Desktop profiles with at least 128 MiB allow a 1024×1024 canvas and
8 MiB of published surfaces, so rotated layers can extend beyond the
800×480 viewport. Raising the per-surface allowance above 512 KiB also
allows 512 commands in the current drawing path instead of 256. On desktop
it enables inverse sampling for rotated filled text and scanline-based
work accounting for complex paths. The raster work ceiling is unchanged.
Decoded image import and ImageBitmap storage remain separately bounded.

## 32-bit ARM Linux smoke test

On an Ubuntu 24.04 Linux build host, install the GNU armhf cross-compiler,
QEMU user-mode emulator, CMake, Ninja, Python, and the armhf development
libraries for curl, OpenSSL and zlib. The paths below use Ubuntu's multiarch
layout; replace them with the equivalent paths for a different sysroot.

```sh
cmake -S . -B /tmp/tilefinch-armhf -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/examples/core-embedder/armhf-linux.cmake" \
  -DTILEFINCH_BUILD_CORE_EMBEDDER=ON \
  -DPSP_BROWSER_ENABLE_HOST_WEBASSEMBLY=OFF \
  -DPSP_BROWSER_EMBED_BOOTSTRAP_SOURCE_FALLBACK=OFF \
  -DCURL_LIBRARY=/usr/lib/arm-linux-gnueabihf/libcurl.so \
  -DCURL_INCLUDE_DIR=/usr/include/arm-linux-gnueabihf \
  -DZLIB_LIBRARY=/usr/lib/arm-linux-gnueabihf/libz.so \
  -DOPENSSL_CRYPTO_LIBRARY=/usr/lib/arm-linux-gnueabihf/libcrypto.so
cmake --build /tmp/tilefinch-armhf --target tilefinch-core-embedder
ctest --test-dir /tmp/tilefinch-armhf -R '^tilefinch-core-embedder' --output-on-failure
```

This runs the same demo and cancellation test as the native build, using a
little-endian ARM hard-float Linux executable under a QEMU Cortex-A8 model.
Turning off source fallback makes it verify that the committed QuickJS
bootstrap bytecode works on this target. Optional WAMR is disabled for this
first target. The smoke test does not establish compatibility or performance
on a particular physical device or Linux distribution.
