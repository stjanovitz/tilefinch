# libtilefinch

**libtilefinch is a small web browser engine you can put inside your own
C application.** It loads a page, runs its JavaScript and hands you
finished frames to draw, all within a memory limit you choose, from 16 to
512 MiB.

It's the engine behind the Tilefinch browser for the Sony PSP. It's meant
for devices and apps where a full browser engine is too big: handhelds,
small Linux boards, kiosks and game menus. You supply the window, input
and clock.

It doesn't replace Chromium or WebKit. Many modern sites won't render
perfectly, and pages aren't isolated in separate processes, so it suits
content you choose better than open browsing of sensitive accounts.

Commercial use may need a license. See [License](#license) before you
build a product on it.

![A page with a heading, a paragraph, a dark card that reads "JavaScript ran: 6 × 7 = 42, in a 800×480 viewport" and a button](libtilefinch/hello-frame.png)

*An 800×480 frame from libtilefinch, drawn with no window open. The
[getting-started program](libtilefinch/GETTING_STARTED.md#3-write-your-own-host)
wrote it to a file.*

This page is for developers deciding whether to use the library. To try
it, go to [Getting started](libtilefinch/GETTING_STARTED.md).

## Building an embedded application

If you own the HTML and want to ship it with a device, start with the
[panel or appliance preset](libtilefinch/MODULES.md#choose-a-preset).
[Preview a bundled UI](libtilefinch/APPLICATION.md#try-it-without-writing-c)
without a server, then use the [managed runner](libtilefinch/APPLICATION.md#managed-lifecycle)
to decide when the screen is ready for input.

- [Device contracts](libtilefinch/DEVICE.md): generate C and TypeScript
  bindings, simulate hardware and test the rendered result.
- [Native bridge](libtilefinch/BRIDGE.md): send readings, commands,
  [canvas frames](libtilefinch/BRIDGE.md#native-canvas-frames) or
  [ordered streams](libtilefinch/BRIDGE.md#ordered-streams).
- [Responsiveness](libtilefinch/RESPONSIVENESS.md) and
  [display transfer](libtilefinch/DISPLAY.md): budget the work in each
  step and send changed pixels to the screen.
- [Hot reload](libtilefinch/APPLICATION.md#developer-hot-reload) for development;
  [trial updates and rollback](libtilefinch/APPLICATION.md#replace-an-application-without-rebuilding-the-host)
  for deployment.

See the [Linux panel frontend](../frontends/panel/README.md) for a complete
host without a desktop window system.

## Why it exists

The Tilefinch browser runs on a PSP with 64 MB of memory and a 333 MHz
processor, so it has its own engine, built to work inside a fixed memory
budget. libtilefinch is that engine with a C interface, so that other
small devices and applications can use it too.

## Who it is for

Use it when:

- the device or application cannot afford a full browser engine;
- you want a hard ceiling on the memory a page can take;
- you draw the screen yourself and want pixels, not a window;
- you choose the content: your own pages, a game menu, a help system, a
  known set of sites.

Use something else when:

- you need pages to look as they do in a current desktop browser:
  use Chromium (CEF), WebKit or the system web view;
- you need open browsing of banking, mail or other sensitive accounts:
  use an engine that isolates sites in separate processes;
- you need Windows: it is not supported;
- your application is under the GPL: see [License](#license).

## What it does

- Parses HTML and CSS, lays the page out and paints it.
- Runs JavaScript, with timers, events, `fetch`, `XMLHttpRequest`,
  WebSockets, workers, cookies, `localStorage` and IndexedDB.
- Fetches over HTTP and HTTPS with a built-in client, or through a
  client the host supplies.
- Runs a [packaged application](libtilefinch/APPLICATION.md) without
  a server. The SDK includes a build-time packer and a headless preview.
  Its optional [managed lifecycle](libtilefinch/APPLICATION.md#managed-lifecycle)
  supports readiness, idle sleep, suspension and restart.
- Lets a [trusted local application](libtilefinch/BRIDGE.md) call named
  native services and receive updates without polling from JavaScript.
  Ordinary web pages don't get this interface.
- Draws Canvas 2D. Optional modules add WebAssembly, WebGL, GIF, WebP and
  media capture; see [optional modules](libtilefinch/MODULES.md#optional-modules).
- Offers Reader mode and Basic view, find in page, a heading outline,
  history, up to five tabs in a view and a download queue.
- Charges everything a page owns to one budget: DOM, JavaScript heap,
  styles, images, layout and tiles. At the limit the engine refuses the
  allocation, and the page loses a feature or fails to load. The budget
  covers page content, not the library's fixed control blocks or the
  host's own memory.

## What it does not do

- It draws no browser chrome. The address bar, menus, dialogs and
  cursor are the host's.
- It plays no audio or video. It tells the host what the page wants to
  play, and the host plays it.
- It has no PSP player and no native video-site interface. Those belong
  to the PSP browser.
- It does not implement every web standard. Heavy web applications may
  run slowly, lose features or fail to load. WebGL is a subset of WebGL 1;
  see [WebGL](WEBGL.md). WebAssembly limits are in
  [WebAssembly](WEBASSEMBLY.md).
- It runs on one thread that the host owns. Contexts are allocated dynamically
  per independent owner, each holding at most two views.
- It promises no stable binary interface yet.

## How it fits together

The host owns the window, the input devices and the clock. The library
owns the page.

1. The host creates a **view** with a size and a memory limit.
2. The host loads a page: a URL, or HTML it already has.
3. On each turn of its event loop the host forwards input and calls
   `tilefinch_view_step` with the milliseconds that have passed.
4. The step returns what changed. When a frame is finished it returns
   the pixels, in RGB565. `tilefinch_frame_copy` converts them to
   RGBA8888 for hosts that want that.
5. The step also says how long the host may sleep.

This program has the same shape as a windowed host. Its loop, its click
and its clock are stand-ins.

```c
#include <tilefinch/view.h>

#include <stdio.h>

static const char page[] =
    "<!doctype html><meta name=viewport content='width=device-width'>"
    "<body style='margin:0'><button style='width:200px;height:100px'"
    " onclick=\"document.title='pressed'\">Press</button>";

int main(void)
{
    if (!TILEFINCH_COMPATIBLE(0)) return 1; /* headers and library differ */

    TilefinchViewConfig config;
    tilefinch_view_config_init(&config);       /* 800x480, JavaScript on */
    config.memory_bytes = 64u * 1024u * 1024u; /* the page's whole budget */
    char error[256] = {0};
    TilefinchView *view = tilefinch_view_create(&config, error, sizeof(error));
    if (view == NULL) {
        fprintf(stderr, "No view: %s\n", error);
        return 1;
    }

    if (!tilefinch_view_load_html(view, "https://app.example/", page, sizeof(page) - 1))
        fprintf(stderr, "No page: %s\n", tilefinch_view_error(view));

    unsigned frames = 0;
    for (int tick = 0; tick < 100; tick++) { /* your event loop */
        if (tick == 50) { /* your input: a click at content pixel 100, 50 */
            tilefinch_view_pointer(view, TILEFINCH_POINTER_DOWN, 100, 50);
            tilefinch_view_pointer(view, TILEFINCH_POINTER_UP, 100, 50);
        }
        TilefinchStep step = tilefinch_view_step(view, 16); /* your clock */
        if (step.paint == TILEFINCH_PAINT_READY)
            frames++; /* draw step.frame now; it is borrowed until the next call */
        /* A real host now waits for input, or at most step.next_wakeup_ms. */
    }

    char title[64] = "";
    tilefinch_view_title(view, title, sizeof(title));
    printf("%u frames, title \"%s\"\n", frames, title);
    return tilefinch_view_destroy(view) ? 0 : 1;
}
```

It prints the number of frames and the title `pressed`, which the
button's script set. [Getting started](libtilefinch/GETTING_STARTED.md)
shows how to build the library and a program like this one.

## Platforms

- **macOS and Linux** build the library as a shared library with CMake.
  The `check-libtilefinch` target tests the installed SDK from a separate
  project. The same check can run for 32-bit ARM Linux under an emulator.
- **PSP**: the Tilefinch browser links the same engine as a static
  library. That is a separate package, not this SDK; see the
  [PSP device SDK](DEVELOPMENT.md#build-the-psp-frontend-against-a-local-sdk).
- **Windows** is not supported.

The library needs zlib, OpenSSL's libcrypto and, for the built-in HTTP
client, libcurl 7.85 or later. To see it in a window, build the
[SDL3 desktop frontend](../frontends/README.md) or the
[Qt 6 Widgets example for Linux](../frontends/qt/README.md).

Use the [resource benchmark](../benchmarks/libtilefinch/README.md) to compare
the [four SDK presets](libtilefinch/MODULES.md#choose-a-preset) on your host. It measures installed binary size,
process and engine memory, startup and input-to-frame latency.

## Security limits

Read these before you show a page you did not write.

- **No process sandbox.** The page, the JavaScript engine and your
  application share one process. A memory-safety bug in the engine is a
  bug in your process. Origins are not isolated from each other in
  separate processes.
- **A subset of CSP.** The engine enforces part of Content Security
  Policy, Subresource Integrity for scripts and stylesheets, mixed-content
  rules and iframe sandboxing. It does not claim conformance with the
  standards. The [security model](SECURITY_MODEL.md) lists what is
  enforced and what is [explicitly incomplete](SECURITY_MODEL.md#explicitly-incomplete-areas).
- **No certificate override.** A failed certificate check fails the
  load.

### TLS and the user agent

The built-in HTTP client is libcurl. It verifies the server's certificate
chain and host name on every connection, against the trust store of the
libcurl it is linked with. The library sets no CA bundle of its own, and
the API has no setting that turns verification off or changes the trust
store. A host that needs its own trust rules supplies an
[HTTP driver](libtilefinch/HOST_SERVICES.md#supplying-http-and-storage)
and does the TLS itself.

Requests and `navigator.userAgent` carry the library's user agent, which
names the host operating system and Tilefinch:

```text
Mozilla/5.0 (<OS>; Tilefinch/0.1) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.4 Safari/605.1.15
```

`<OS>` is `Macintosh; Intel Mac OS X 10_15_7` on macOS,
`Windows NT 10.0; Win64; x64` on Windows, `X11; Linux` on Linux and
`X11; Tilefinch` elsewhere. `navigator.platform` and the Client Hints report
the same host platform and a desktop form factor. The engine changes the
user agent only for the sites named in
[Per-site User-Agent](SECURITY_MODEL.md#per-site-user-agent). The API has
no setting for it. An HTTP driver receives it as a request header.

## Status

The C API is experimental. It has a revision number,
`TILEFINCH_EMBED_API_VERSION`, and no frozen binary interface: build the
headers, the library and your application from the same revision, and
check `TILEFINCH_COMPATIBLE` at startup.

### Structure sizes

Structures that the host fills in follow one size rule. A structure that
may grow starts with `struct_size`. Set it to `sizeof` the structure from
your headers, or fill it with the matching `*_init` function. The library
accepts the current size or a size from an earlier release, and refuses
any other size. `TilefinchViewConfig`, `TilefinchHostServices` and
`TilefinchStorage` predate this rule and also accept a larger size. A
record without `struct_size`, such as `TilefinchAppAsset`, has a fixed
layout and never grows.

## License

The engine and libtilefinch are source-available under the
[Tilefinch Community License](../LICENSE), not MIT. Noncommercial use is
free, and so is commercial use under a revenue limit; above it you need a
commercial license. See <https://twincedarsoftware.com> for contact
information. The examples and frontends are MIT.

The engine cannot be combined into an application distributed under the
GPL or AGPL. Those licenses require the whole program to be offered under
their terms with no further restrictions, and the Community License
restricts commercial use.

[Licensing](LICENSING.md) explains the terms, the revenue limit and what
to ship with a build.

## Where next

- [Getting started](libtilefinch/GETTING_STARTED.md): build the SDK, run
  the example and write a first host.
- [Event loop and frames](libtilefinch/EVENT_LOOP.md): create, step,
  present, resize and handle failures.
- [Display transfer](libtilefinch/DISPLAY.md): changed regions, partial
  reads and held frames for slow or partial-update displays.
- [Navigation, history and page tools](libtilefinch/NAVIGATION.md).
- [Input](libtilefinch/INPUT.md): pointer, touch, keys and text fields.
- [Host services and storage](libtilefinch/HOST_SERVICES.md): contexts,
  page requests, your own HTTP client and storage.
- [Downloads and media](libtilefinch/DOWNLOADS_AND_MEDIA.md).
- [Package, optional modules and compatibility](libtilefinch/MODULES.md).
- [The example](../examples/embed-sdk/README.md) and the
  [desktop frontend](../frontends/README.md), a complete host.
- Start with [view.h](../include/tilefinch/view.h) for a small host.
  [embed.h](../include/tilefinch/embed.h) also includes page tools and
  transfers. See the [header guide](libtilefinch/MODULES.md#headers).
