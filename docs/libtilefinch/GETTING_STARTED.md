# Getting started with libtilefinch

This page is for C developers who want to try
[libtilefinch](../LIBTILEFINCH.md) for the first time. It builds the
library on macOS or Linux, installs it in a temporary directory, runs the
example, and then builds a small program of your own. No PSP SDK, SDL,
display or live website is needed. To try a windowed browser instead, use
the [SDL3 frontend](../../frontends/README.md) or the
[Qt Widgets example for Linux](../../frontends/qt/README.md).

The C API is experimental. Build the headers, library and example from the
same revision. See the [license summary](../LIBTILEFINCH.md#license)
before you ship anything.

## 1. Build and install

Start in the root of a Tilefinch source checkout. Install CMake 3.21+,
Make, a C11 compiler, Python 3.8+, and the development files for libcurl
7.85+, OpenSSL and zlib. The first configure downloads pinned dependencies.
Run these blocks in the same terminal.

```sh
work=$(mktemp -d)
cmake --preset library -B "$work/lib"
cmake --build "$work/lib" --parallel 8
cmake --install "$work/lib" --component tilefinch-embed --prefix "$work/sdk"
```

This is a local prefix, not a system install. The PSP application ZIP is
not an SDK. For a smaller browser or an embedded application, replace
`library` in the configure command with the appropriate
[SDK preset](MODULES.md#choose-a-preset) and use a fresh build directory.
The build still needs curl headers even without the built-in HTTP client.
To keep the SDK, pass
a permanent `--prefix` such as `"$HOME/tilefinch-sdk"`, and add `--strip`
for a smaller library file.

## 2. Run the example

Copy just [main.c](../../examples/embed-sdk/main.c) and its
[CMake project](../../examples/embed-sdk/CMakeLists.txt). The compiler gets
the Tilefinch headers from the install, not from the checkout.

```sh
mkdir "$work/app"
cp examples/embed-sdk/main.c examples/embed-sdk/CMakeLists.txt "$work/app/"
cmake -S "$work/app" -B "$work/build" -DCMAKE_PREFIX_PATH="$work/sdk"
cmake --build "$work/build"
"$work/build/bin/tilefinch-embed-demo"
```

Expected output: **`PASS: installed Tilefinch API`**. No window opens.
The program renders an 800×480 page with a 16 MiB view budget. It checks
a red pixel, scrolls to a blue marker, clicks a button whose JavaScript
turns the marker green, opens another document and goes Back. It checks
that the scroll position returns, then follows a link to the top.

To print the new pixel value, add this line just after the check that
ends in `publish its green result");` in `$work/app/main.c`, then rerun
the last two commands above:

```c
printf("After click: RGB565 %04x\n", (unsigned)color);
```

The result is `07e0` (green). The page and the click handler are both in
`main.c`; the URL gives the local HTML an identity, not a network fetch.

## 3. Write your own host

Create a directory for the program:

```sh
mkdir -p "$work/hello"
```

Save this program as `$work/hello/main.c`. It draws a page into a picture file.

```c
#include <tilefinch/view.h>

#include <stdio.h>

static const char page[] =
    "<!doctype html><meta name=viewport content='width=device-width'>"
    "<title>Hello</title><style>"
    "body{margin:32px;font:20px sans-serif;background:#f4f1ea;color:#1c2733}"
    "h1{margin:0 0 12px;font-size:44px;color:#b3401f}"
    ".card{margin-top:24px;padding:20px;border-radius:12px;background:#1c2733;color:#fff}"
    "button{margin-top:20px;padding:10px 24px;border:0;border-radius:8px;"
    "background:#b3401f;color:#fff;font-size:20px}"
    "</style><h1>Hello from libtilefinch</h1>"
    "<p>This page is HTML and CSS in a C string. No window is open.</p>"
    "<div class=card id=out>The script has not run.</div>"
    "<button>A button</button><script>"
    "document.getElementById('out').textContent ="
    "'JavaScript ran: 6 \\u00d7 7 = ' + 6 * 7 + ', in a ' + innerWidth + '\\u00d7' + innerHeight + ' viewport.';"
    "</script>";

int main(int argc, char **argv)
{
    if (!TILEFINCH_COMPATIBLE(0)) return 1; /* headers and library differ */

    TilefinchViewConfig config;
    tilefinch_view_config_init(&config); /* 800x480, 32 MiB, JavaScript on */
    config.sans_font_path = argc > 1 ? argv[1] : NULL; /* a .ttf or .otf file */
    char error[256] = {0};
    TilefinchView *view = tilefinch_view_create(&config, error, sizeof(error));
    if (view == NULL) {
        fprintf(stderr, "No view: %s\n", error);
        return 1;
    }

    /* This example has no external resources or network calls. */
    int result = 1;
    if (tilefinch_view_load_html(view, "https://app.example/", page, sizeof(page) - 1)) {
        for (int tick = 0; tick < 128; tick++) {
            TilefinchStep step = tilefinch_view_step(view, 16); /* 16 ms passed */
            if (step.paint == TILEFINCH_PAINT_FAILED) break;
            if (step.paint != TILEFINCH_PAINT_READY) continue;
            /* The frame is borrowed until the next call. Copy it now. */
            static unsigned char rgba[800 * 480 * 4];
            TilefinchRect changed;
            if (!tilefinch_frame_copy(&step.frame, TILEFINCH_RGBA8888,
                    rgba, 800 * 4, sizeof(rgba), false, &changed)) break;
            FILE *file = fopen("frame.ppm", "wb");
            if (file == NULL) break;
            int ok = fprintf(file, "P6\n800 480\n255\n") > 0;
            for (size_t at = 0; ok && at < sizeof(rgba); at += 4)
                ok = fwrite(rgba + at, 1, 3, file) == 3;
            if (fclose(file) == 0 && ok) result = 0;
            break;
        }
    }
    if (result != 0) fprintf(stderr, "Could not render or save frame.ppm\n");
    if (!tilefinch_view_destroy(view)) return 1;
    return result;
}
```

Save this beside it as `$work/hello/CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.21)
project(hello LANGUAGES C)
find_package(Tilefinch CONFIG REQUIRED)
add_executable(hello main.c)
target_link_libraries(hello PRIVATE Tilefinch::Tilefinch)
```

Build it and run it from the checkout root, passing a font:

```sh
cmake -S "$work/hello" -B "$work/hello-build" -DCMAKE_PREFIX_PATH="$work/sdk"
cmake --build "$work/hello-build"
"$work/hello-build/hello" fonts/DejaVuSans-Latin.ttf
```

On success the program prints nothing and writes `frame.ppm` in the current
directory. Open it in an image viewer. It is the picture on the
[library's home page](../LIBTILEFINCH.md).

Two things in this program matter in every host:

- **Give the view a font.** The SDK installs no font files. Without
  `sans_font_path` the view draws text with a small built-in fallback
  that has no lowercase Latin letters. The checkout's `fonts/` directory
  holds fonts you can use, with their licenses beside them.
- **Give the page a viewport tag.** A page without one is laid out for a
  980-pixel-wide viewport, as on a phone browser.

## 4. Turn it into a frontend

Set `TilefinchViewConfig.media_preferences` before creating a view. A mouse
host can use `TILEFINCH_MEDIA_POINTER_FINE | TILEFINCH_MEDIA_HOVER`; add
`TILEFINCH_MEDIA_ADDITIONAL_COARSE` for a secondary touchscreen. The
`TILEFINCH_MEDIA_ALLOW_MOTION` flag reports no reduced-motion preference.
Zero keeps coarse input, no hover and reduced motion. These flags affect
CSS and `matchMedia()`, not which input events the host can send.

| In these programs | In a windowed frontend |
|---|---|
| Check `TILEFINCH_COMPATIBLE(0)`, initialize the config, create a view | Specify the features you require. Keep view calls on one owner thread. |
| Load a local string with `tilefinch_view_load_html` | Start with the same document. Add network navigation separately. |
| Step with a simulated 16 ms clock | Pass elapsed monotonic milliseconds to `tilefinch_view_step`. Return to your event loop between ticks. |
| Read a pixel, or copy the frame to a file | On `TILEFINCH_PAINT_READY`, copy or upload RGB565 rows using `stride_pixels` **before the next mutating call**. Keep the last complete image otherwise. |
| Send pointer down and up in `click` | Map window coordinates to the content viewport and forward input, then step again. |
| Check `tilefinch_view_destroy` | If shutdown fails, the view still owns resources. Only inspect the error and retry destruction. |

Start with `<tilefinch/view.h>` and the single `tilefinch_view_step`
loop. The [event loop page](EVENT_LOOP.md) is the next thing to read. The
[SDL event loop](../../frontends/desktop/main.c) is a complete consumer.

## If setup fails

- **CMake cannot find Tilefinch:** pass the install prefix (`$work/sdk`),
  not its include directory. Use a new app build directory if CMake cached
  a different installation.
- **Incompatible library:** rebuild the app with the matching headers
  and shared library. There is no frozen binary ABI.
- **Text shows as question marks:** pass a font file, as in step 3.
- **Check the package separately:** run
  `cmake --build "$work/lib" --target check-libtilefinch` to test a relocated
  install with the [SDK tests](../DEVELOPMENT.md#build-just-libtilefinch).
