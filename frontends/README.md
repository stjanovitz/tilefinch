# Desktop and embedded frontends

This page is for developers who want to try
[libtilefinch](../docs/LIBTILEFINCH.md) in a complete host before writing
their own.

For a dedicated touchscreen without a desktop, see the
[Linux DRM/KMS panel example](panel/README.md). It runs a packaged
application using the installed SDK, libdrm and libevdev.

For a smaller, standalone C++ example on Linux, see the
[Qt 6 Widgets frontend](qt/README.md). It consumes the installed SDK
without SDL or Qt WebEngine.

## SDL3 desktop shell

The optional macOS and Linux frontends use the same SDL3 desktop shell and
public [libtilefinch API](../docs/LIBTILEFINCH.md). They share Home, the address bar, navigation, rendering,
fonts, and input handling. Only the packaging differs. This is an engine test
application, not a full desktop browser or a replacement for the PSP edition.

Install SDL3 3.2 or later, then use the normal
[host build prerequisites](../docs/DEVELOPMENT.md):

```sh
cmake --preset desktop
cmake --build --preset desktop --parallel
ctest --preset desktop
```

On macOS, open the app through LaunchServices:

```sh
open build-preset-desktop/frontends/tilefinch-desktop.app
```

On Linux, run from the build tree or install into a user prefix:

```sh
./build-preset-desktop/frontends/tilefinch-desktop
cmake --install build-preset-desktop --component tilefinch-desktop --prefix "$HOME/.local"
"$HOME/.local/bin/tilefinch-desktop"
```

The Linux install expects SDL3 and the other system libraries used at build
time to be available. It includes the Tilefinch engine library, fonts, and
an application-menu entry (the menu needs `$HOME/.local/bin` on its PATH).
See [Linux packaging](linux/README.md) and [macOS packaging](macos/README.md).

The local Home's YouTube and Wikipedia shortcuts open ordinary websites. The
PSP's native video-site interface is not part of the desktop SDK. Use
`--no-home` to start blank, `--fixture /path/to/page.html` to load a local
HTML file, or `--url https://example.org/` to open a URL. Pass these directly
to the executable on Linux. With macOS `open`, put `--args` before them. Both
desktop examples default to a 384 MiB page budget. Use `--memory-mib 32` to
try a smaller budget (`--args --memory-mib 32` with `open`). The accepted
range is 16–512 MiB. This sets a ceiling, not a reservation. Above 32 MiB the
engine allows larger script bundles and scales image counts and decoded
storage with the view budget. At the desktop default, the page has room for up
to 192 images and script-created images (such as raster map tiles) for up to
512, each with up to 48 MiB of decoded pixels. Both draw from the same view
budget. The per-download limit is unchanged.

- Use the mouse or trackpad to scroll and click, or use Tab and Return for focus and activation.
- Click the address field to place the caret, or press Ctrl/Cmd+L to select the
  full current address. Paste or type a new address and click **Go** or press
  Return. Bare addresses use HTTPS; an explicit HTTP address stays HTTP.
  Plain text searches DuckDuckGo Lite. Use an explicit scheme for a single-word
  intranet name. The `--url` option takes addresses only and never searches.
- Long addresses scroll in the field as you move the caret. Home and End
  jump to either end; Ctrl/Cmd+A then Ctrl/Cmd+C copies the whole address.
- Use the Back and Forward buttons or Alt+Left/Right. Escape cancels a
  navigation or discards an address edit. F5 retries a failed address load
  or reloads the page.
- If leaving a page would discard an unsaved text draft, choose **Stay on
  page** or **Leave and discard draft**. Escape keeps the draft. This does
  not save form text across application restarts.
- Open **Tabs** to switch tabs or close one with ×. Ctrl/Cmd+T opens Home
  in a new tab; Ctrl/Cmd+W closes the current tab. Use Ctrl/Cmd+Tab or
  Ctrl/Cmd+Shift+Tab to cycle. Inactive tabs reload when selected.
- Right-click or press Shift+F10 for actions on the target, such as opening
  a link in a background tab or copying its address. Use the arrow keys
  and Return to choose an action or Escape to dismiss.
- Ctrl/Cmd+F uses the address field for Find. Press Return to search,
  F3 or Shift+F3 to move between matches, or submit an empty query to clear.
- F6 toggles Basic view; F7 toggles Reader. Return to normal before trying a
  different mode. Extracted views stop page scripts; reload to restart them.
- F8 or Shift+F8 jumps between headings. Back first returns from the jump.
  F9 requests page images.

Use `--session FILE` to restore the active page and tab history on startup
and save on clean exit. Use a private path. This replaces the default
startup choice and cannot be combined with `--no-home`, `--fixture` or
`--url`. By default the shell doesn't save tabs.

Use `--downloads DIR` with a dedicated directory to enable confirmed file
downloads. Open **Tabs → Downloads** or press Ctrl/Cmd+J. Select a transfer
to pause, resume, retry or copy a finished file's path. Delete prompts
before discarding a partial transfer or deleting a finished file. File
inputs use the system picker for one file up to 256 KiB.

### Optional local playback

Configure with `cmake --preset desktop -DTILEFINCH_DESKTOP_MEDIA=ON` and
rebuild to enable the SDL player. This requires pkg-config and system FFmpeg
6 or newer (libavformat, libavcodec, libavutil, libswresample). The libraries
are not bundled. With the ffmpeg executable installed, the desktop tests
generate a short clip, check video pixels, audio submission and controls
using SDL's dummy drivers, and remove the clip.

Before distributing a build with playback, [check the linked FFmpeg
libraries](../docs/LICENSING.md#optional-desktop-playback). A successful
local build does not establish that you can redistribute it.

- Use `--media /path/to/clip.mp4` instead of a startup URL to play a local
  file with the SDK's media backend. Its path is never given to the page.
- With `--downloads DIR`, a page's direct HTTPS media request can be saved
  after confirmation. In **Tabs → Downloads**, highlight a completed file
  and press **P** to play it. Return still copies its path.
- Space pauses or resumes, Left and Right skip five seconds, and Escape
  closes the player. Playback doesn't require a second browser view.

This is a file player, not a streaming or site-specific backend. FFmpeg
receives a seekable local byte stream and no URLs or browser credentials.
Use ordinary interleaved files with a known duration, up to 256 MiB and
24 hours. It accepts MP4, Matroska/WebM, WAV, MP3 and Ogg containers;
codec support depends on the installed libraries. Video must decode to
8-bit planar YUV 4:2:0 up to 1920×1088. Audio requires a working SDL device.
The desktop-only player holds up to six queued pictures and throttles
audio submission at 250 ms. Decoder, texture and audio memory is separate
from the browser page budget. It does not handle playlists, DRM or captions.

### Desktop integration

The shell waits until the library's next requested tick or an earlier user
or transport event. It uses the SDK's field selection, clipboard transfer,
composition and primary-touch handling. Window scaling is a shell choice:
the SDK also supports resizing the content viewport.

The content viewport stays at 800×480 logical pixels as the window scales. The
shell advances navigation, JavaScript and painting in bounded steps and uploads
only completed frames; SDL owns the displayed copy. The app bundles the same
regular browser fonts as the host build, including their licenses. Native
PSP chrome and PSP media services are outside this prototype. Use
`--profile DIR --url URL` to persist site storage for the initial origin only;
use a dedicated existing directory. Generated files use Save As (choose a new
file), even without `--downloads`. Closing the window asks before discarding
unsaved edits. The optional FFmpeg backend also handles short Blob audio without
taking over the page. The automated smoke uses SDL's software renderer and checks the
default Home, blank startup, and the displayed result of an actual scroll and
click and a long editable address.
With trace replay enabled it also checks mouse navigation, HTTPS defaulting,
Back and Forward. Linux also tests a staged install moved to a new prefix and
launched from another directory.

By default, the shared [desktop source](desktop/main.c) includes only the public Tilefinch
header, SDL3 and standard C headers. It links to `Tilefinch::Tilefinch` and SDL3;
it provides the SDL clock and polls host events through `libtilefinch`.
The desktop preset also
installs the SDK into a temporary directory during testing, moves it, then
builds and runs the shell outside the source tree against that copy. Neither
the adapter nor SDL is part of the PSP build.
