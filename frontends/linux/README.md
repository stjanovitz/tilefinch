# Linux frontend

Build and run the [shared desktop app](../README.md). Use a system SDL3
development package (version 3.2 or newer) or pass
`-DCMAKE_PREFIX_PATH=/path/to/sdl3-prefix` when configuring. The window uses
whichever display drivers the selected SDL build provides.

The optional install component places the executable in `bin`, the shared
engine library in the configured library directory, and the fonts, licenses
and demo in `share/tilefinch-desktop`. The launcher entry is in
`share/applications`. Data and library paths are relative to the executable
in ordinary prefix installs; launch does not depend on your current directory.
Explicitly absolute data and library directories stay fixed if you override
the install prefix. Keep the binary directory relative when overriding it.

To run the shared input-and-paint smoke on an X11 display without a physical
monitor, use an SDL3 build with X11 support:

```sh
SDL_VIDEO_DRIVER=x11 SDL_RENDER_DRIVER=software xvfb-run -a \
    ./build-preset-desktop/frontends/tilefinch-desktop \
    --fixture examples/core-embedder/demo.html --smoke /tmp/tilefinch-desktop.txt
```

This does not install or run the PSP browser.
