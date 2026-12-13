# libtilefinch example

This directory is for developers trying
[libtilefinch](../../docs/LIBTILEFINCH.md). It holds a small program that
uses only the installed SDK, and the test programs the SDK check runs.

- [main.c](main.c) and [CMakeLists.txt](CMakeLists.txt) are the example.
  It includes `<tilefinch/embed.h>` and needs no SDL or PSP SDK. It checks
  blank startup, local HTML, scrolling, JavaScript click handling, a link,
  and local Back, then prints `PASS: installed Tilefinch API`.
  [Getting started](../../docs/libtilefinch/GETTING_STARTED.md) builds and
  runs it.
- The `test-*` files check local fonts, host callbacks, link requests,
  views sharing a budget, two independent contexts, host storage and C++
  use. The [SDK check](../../docs/libtilefinch/MODULES.md#testing-the-sdk)
  builds and runs them against a relocated install.
  [test-services.c](test-services.c), [test-storage.c](test-storage.c) and
  [test-context.c](test-context.c) are the worked examples the reference
  pages point to.

The API reference starts at the
[library's home page](../../docs/LIBTILEFINCH.md#where-next).

The files in this directory are MIT-licensed. The library, API and engine
use the [Tilefinch Community License](../../LICENSE), including when
embedded in a different frontend. See
[licensing](../../docs/LICENSING.md) for commercial use.
