# Desktop frontends

The optional macOS and Linux frontends use the same SDL3 desktop shell and
`BrowserEngine` facade. They share Home, the address bar, navigation, rendering,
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
prototype. The automated smoke uses SDL's software renderer and checks the
default Home, blank startup, and the displayed result of an actual scroll and
click and a long editable address.
With trace replay enabled it also checks mouse navigation, HTTPS defaulting,
Back and Forward. Linux also tests a staged install moved to a new prefix and
launched from another directory.

The shared application is under [desktop/](desktop). The two packaging
directories do not call browser internals. A non-SDL frontend can start with the same
[installable embedding API](../examples/embed-sdk/README.md). The desktop build
and its SDL dependency are opt-in and do not change the PSP build.
