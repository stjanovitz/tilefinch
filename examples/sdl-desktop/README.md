# SDL3 desktop prototype

This optional windowed test shell uses the same `BrowserEngine` as the headless
example and has no effect on the PSP build. It is an interactive engine tester,
not a supported browser port. macOS is the initial GUI target; the same source
uses SDL3 on other desktops, but their builds are not qualified by this example.

Install SDL3 3.2 or later, then use the normal
[host build prerequisites](../../docs/DEVELOPMENT.md):

```sh
cmake --preset release -DTILEFINCH_BUILD_SDL_FRONTEND=ON
cmake --build build-preset-release --target tilefinch-desktop
ctest --test-dir build-preset-release -R '^tilefinch-sdl-desktop-tests$' --output-on-failure
```

On macOS, open the app through LaunchServices:

```sh
open build-preset-release/examples/sdl-desktop/tilefinch-desktop.app
```

Tilefinch opens its local Home with YouTube and Wikipedia shortcuts by default.
Append `--args --no-home` to start blank, `--args --fixture /path/to/page.html`
to load a local HTML file, or `--args --url https://example.org/` to open a URL.
Elsewhere, run the `tilefinch-desktop` executable directly with the same options.
Use `--memory-mib 512` to give the desktop engine a larger page budget
(`--args --memory-mib 512` with `open`). The accepted range is 16–512 MiB,
and the default is 32 MiB. This sets a ceiling, not a reservation. Budgets
above the default also admit larger, still-bounded script bundles and
detached images such as raster map tiles.

- Use the mouse or trackpad to scroll and click, or use Tab and Return for focus and activation.
- Click the address field to place the caret, or press Ctrl/Cmd+L to select the
  full current address. Paste or type a new address and click **Go** or press
  Return. Bare addresses use HTTPS; an explicit HTTP address stays HTTP.
- Long addresses scroll in the field as you move the caret. Home and End
  jump to either end; Ctrl/Cmd+A then Ctrl/Cmd+C copies the whole address.
- Use the Back and Forward buttons or Alt+Left/Right. Escape cancels a
  navigation or discards an address edit.

The content viewport stays at 800×480 logical pixels as the window scales. The
shell advances navigation, JavaScript and painting in bounded steps and uploads
only completed frames; SDL owns the displayed copy. The app bundles the same
regular browser fonts as the host build, including their licenses. Native PSP chrome, media
playback, persistent profiles, and platform-specific dialogs are outside this
prototype. The automated smoke uses SDL's software driver and checks the
default Home, blank startup, and the displayed result of an actual scroll and
click and a long editable address.
With trace replay enabled it also checks mouse navigation, HTTPS defaulting,
Back and Forward. On macOS, the same smoke can be run with the native display
using `open -n ... --args --smoke /tmp/desktop-smoke.txt`.
