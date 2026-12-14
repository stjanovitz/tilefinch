# Qt Widgets frontend for Linux

A small C++ example that consumes the installed
[libtilefinch SDK](../../docs/LIBTILEFINCH.md). Qt 6 supplies the native
controls, event loop and display. Tilefinch loads pages, executes JavaScript,
lays out the document and paints it. There is no Qt WebEngine or SDL dependency.

## Build and run

On Ubuntu 24.04, install the host and example dependencies:

```sh
sudo apt install build-essential cmake python3 pkg-config libcurl4-openssl-dev \
    libssl-dev zlib1g-dev qt6-base-dev qt6-qpa-plugins fonts-dejavu-core
```

From the repository root, build and install the SDK to a local prefix.
Skip the first three commands if you already have the matching SDK.
For short in-page audio clips also install `qt6-multimedia-dev` and a
playback backend (e.g. `gstreamer1.0-plugins-good` for GStreamer).
Use `-DTILEFINCH_QT_AUDIO=OFF` to omit it. Set `TILEFINCH_TEST_QT_AUDIO=1`
when running the Qt test with a real or virtual audio output to test playback.

```sh
cmake --preset library
cmake --build build-preset-library --parallel 8
cmake --install build-preset-library --component tilefinch-embed --prefix "$PWD/build-qt-sdk"

cmake -S frontends/qt -B build-qt -DCMAKE_PREFIX_PATH="$PWD/build-qt-sdk"
cmake --build build-qt --parallel
ctest --test-dir build-qt --output-on-failure
./build-qt/tilefinch-qt
```

You can also copy just this folder out of the checkout and configure it
against your SDK. Use CMake 3.21+, C++17 and Qt 6.2+. If CMake can't find
DejaVu Sans or Liberation Sans, pass
`-DTILEFINCH_QT_FONT=/absolute/path/to/font.ttf` (a Latin sans font).
The application reads that font at startup. Tests use Qt Test, Qt Network
and the offscreen platform plugin, with a local HTTP server and no internet
access required. Use `-DBUILD_TESTING=OFF` for a Widgets-only build.

## Try it

- Open Home by default, pass a URL as the first argument, or use
  `--fixture /path/to/trusted.html` to open a local test document.
- Use Ctrl+L to edit the address. Bare domain names use HTTPS and plain
  text submits a search. Escape leaves the field. Use the toolbar to
  navigate, reload or stop a load.
- Click or use Tab, Shift+Tab and Enter. Scroll with the wheel, Page Up,
  Page Down, Home or End. In editable fields use Ctrl+A, Ctrl+C and Ctrl+V.
- Resize the window to reflow the page. Above the SDK's 1920×1080 limit,
  or if the resize is refused, the widget fits the available frame.
- Drag items within a page using the mouse when the SDK includes drag and
  drop. This does not transfer files or access the desktop clipboard.
- With SDK window actions, a user-initiated `window.open()` for a web
  address can open a separate window. The current SDK allows two independent
  contexts. The new window has its own memory budget and transient context,
  without the original profile or download folder.
  There is no script connection between windows or reuse by target name.
- When leaving or closing a page, use **Cancel** to stay or **Discard** to
  continue if the browser warns that changes may be lost.

## What to reuse

[Browser::step](browser.cpp) advances one engine turn on the GUI thread
and schedules a single-shot timer using the SDK's wakeup hint. A transport
worker can wake it earlier via a coalesced queued call. Only a completed
RGB565 frame is copied into a Qt-owned image. For subsequent frames of the
same size, the SDK updates that image in place. Qt repaints the changed
rectangle, or the full widget if scaling is needed. The widget maps mouse
coordinates through the same rectangle it paints into. Leaving an edited
form uses a nonblocking Qt prompt tied to the pending SDK request ID.

The example sets a 384 MiB page budget, not a reservation. Use
`--memory-mib 32` for the SDK's default budget. The range is 16–512 MiB.

The example is session-only by default. Use `--profile DIR URL` to persist
site storage for the initial origin only. Use a dedicated existing directory;
do not share it between processes. Use `--downloads DIR` for confirmed HTTPS
downloads. Page-generated files use a Save As dialog instead. File selection
shares only the selected file (up to 256 KiB), not the path.

This is an embedding example, not a full browser. It uses one view per window and
omits tabs, video playback and IME composition. Use the
[SDL3 shell](../README.md) for a larger example. Read the
[engine's limits](../../docs/LIBTILEFINCH.md#security-limits) before
opening untrusted content. Local HTML can run scripts and request network
resources.
