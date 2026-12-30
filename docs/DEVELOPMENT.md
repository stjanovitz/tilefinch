# Development and test workflow

For contributors: how to build, test, and qualify a change. Measured results
are kept in maintainers' private ledgers, not here; see
[AGENTS.md](../AGENTS.md#verification-discipline) before repeating an
experiment.

## Quick start

The desktop lab builds and tests the same engine on your computer, at PSP
screen sizes and memory profiles. The first configure downloads hash-pinned
dependencies. Host builds also need libcurl development headers (with a
TLS-capable libcurl) and zlib.

```sh
cmake --preset release
cmake --build build-preset-release -j8
ctest --test-dir build-preset-release -j8 --output-on-failure
```

Running the built frontends is documented in
[LAB_USAGE.md](engineering/LAB_USAGE.md).

### Build just libtilefinch

[Getting started](libtilefinch/GETTING_STARTED.md#1-build-and-install)
has the build steps and prerequisites. All four
[SDK presets](libtilefinch/MODULES.md#choose-a-preset) omit the PSP
application's native site provider and build without SDL or PSPDEV.

Contributors check the SDK with one more target, in the same build
directory:

```sh
cmake --preset library-minimal
cmake --build build-preset-library-minimal --target check-libtilefinch
```

For another preset, replace `library-minimal` in both commands. The check
stages a stripped copy, moves it to a new prefix and builds and runs an
independent consumer using the installed headers and library. It does not
install anything into the system prefix.
[Package, optional modules and compatibility](libtilefinch/MODULES.md)
covers linking, module switches and runtime dependencies.

#### Check an installed Linux SDK

On a native Linux host use the same commands as on macOS. To test a
32-bit ARM Linux consumer without an ARM device, use a separate Linux
build directory with the armhf GCC and G++ cross compilers, QEMU user
mode, and the **target** development libraries for curl, OpenSSL, libc
and zlib. For example, in a Debian-style multiarch environment with the
armhf dynamic loader installed:

```sh
export PKG_CONFIG_LIBDIR=/usr/lib/arm-linux-gnueabihf/pkgconfig:/usr/share/pkgconfig
cmake --preset library -B ../build-library-armhf \
  -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=armv7l \
  -DCMAKE_C_COMPILER=arm-linux-gnueabihf-gcc \
  -DCMAKE_CXX_COMPILER=arm-linux-gnueabihf-g++ \
  -DCMAKE_CROSSCOMPILING_EMULATOR=/usr/bin/qemu-arm
cmake --build ../build-library-armhf --target check-libtilefinch --parallel 4
```

Use `library-minimal` and a fresh directory to check the smaller build.
For a separate sysroot use a CMake toolchain file and set
`CMAKE_CROSSCOMPILING_EMULATOR` to a list such as
`/usr/bin/qemu-arm;-L;/path/to/sysroot`. The check requires an emulator
when cross-compiling. It builds the consumer against the relocated SDK,
checks pointer width, and exercises a padded framebuffer and teardown with
both 16 and 32 MiB budgets. When WebAssembly is enabled the consumer also
calls an imported floating-point function from WebAssembly. These are
functional checks, not device timings.

## Edit loop

`scripts/dev.sh` is the edit loop. It builds only the binary a command needs
and reconfigures its tree whenever `CMakeLists.txt`, `cmake/`, `patches/`, or
the script itself changes:

```sh
./scripts/dev.sh                 # interactive lab only
./scripts/dev.sh run --fixture fixtures/interactive.html --ticks 2
./scripts/dev.sh static          # static renderer only
./scripts/dev.sh unit foundation # one aggregate unit-suite filter
./scripts/dev.sh unit            # core: foundation + runtime + layout
./scripts/dev.sh test            # build registered test binaries + CTest
./scripts/dev.sh release         # optimized interactive lab
./scripts/dev.sh test-release    # optimized local test gate
./scripts/dev.sh verify          # optimized tests plus three network/replay gates
./scripts/dev.sh sanitize        # separate ASan/UBSan tree and tests
./scripts/dev.sh psp             # the named-target PSP cross-build
```

- After `dev.sh test` has built the tree, `ctest --test-dir build-dev -L LABEL
  --output-on-failure` runs one subsystem's tests (`-L layout`, for example;
  `--print-labels` lists the labels), and `--rerun-failed` repeats only the
  failures of the last run. CTest does not rebuild a changed binary. Run the
  full gate before integration and release.
- `test` defaults to at most four CTest workers, bounded by the build job
  count and `CMAKE_BUILD_PARALLEL_LEVEL`. An explicit
  `CTEST_PARALLEL_LEVEL` or compute pool reservation takes precedence.
  Set `CTEST_PARALLEL_LEVEL=1` for serial execution. These defaults do not
  apply to `test-release` or `verify`.
- Its default tree, `build-dev`, is `Debug` with `-O0 -g0` for short compile
  latency. Optimized commands use `build-release`; live-site, performance,
  and final validation belong there. The release and sanitizer trees reuse
  dependency sources from `build-dev` instead of downloading them again.
- `build-dev` is not the `dev` CMake preset's `build-preset-dev`. "The dev
  tree" in these docs always means `build-dev`.
- `unit` builds only `tilefinch_core` and the aggregate `tilefinch-tests`
  before running the filter; it is the shortest loop for subsystem edits.
  `test` builds every executable-backed registered test plus the frontends
  that script-backed tests use, so a clean tree never reports `Not Run`.
- Override the trees or job count with `PSP_BROWSER_BUILD_DIR`,
  `PSP_BROWSER_RELEASE_BUILD_DIR`, `PSP_BROWSER_SANITIZE_BUILD_DIR`, and
  `PSP_BROWSER_JOBS`; set `PSP_BROWSER_DEP_SOURCE_BUILD` when dependency
  sources live in another tree. CMake uses `ccache` or `sccache` when one is
  installed.

Release, sanitizer, network/replay, and long-session qualification stay
explicit gates rather than part of every edit.

### Sharing a host between worktrees

On macOS and Linux, wrap each foreground job in the same private, local
pool. For example, allow eight workers and 8192 MiB across the pool,
reserving four workers and 3072 MiB for one build:

```sh
python3 scripts/compute.py --pool "$HOME/.tilefinch-compute" \
  --capacity 8 8192 --reserve 4 3072 -- ./scripts/dev.sh unit layout
```

The wrapper waits for both reservations before starting the command. A
capacity mismatch, impossible reservation, or admission timeout (default
1800 seconds; `--timeout 0` for no waiting) fails explicitly. Each job
still needs its own build tree. Exit and signals release the file lock.

This coordinates participating jobs, not machine-wide usage. Budget for
peak memory and nested tools; there is no hard RSS limit. The reservation
sets `PSP_BROWSER_JOBS`, `CMAKE_BUILD_PARALLEL_LEVEL`, and
`CTEST_PARALLEL_LEVEL`; explicit parallel flags and presets can override
them. Reserve the full pool for exclusive runs. Don't nest wrappers,
detach jobs, close inherited descriptors, or remove pool files in use.

## Presets and build trees

| Configure preset | Directory | Type | Purpose |
|---|---|---|---|
| `release` | `build-preset-release` | Release | the canonical host gate |
| `library` | `build-preset-library` | Release | [standalone SDK](#build-just-libtilefinch) only |
| `library-minimal` | `build-preset-library-minimal` | MinSizeRel | compact browser SDK without the app bridge |
| `library-panel` | `build-preset-library-panel` | MinSizeRel | compact application SDK with ordered streams |
| `library-appliance` | `build-preset-library-appliance` | MinSizeRel | panel SDK without ordered streams, WebP or engine trace logging |
| `desktop` | `build-preset-desktop` | Release | the opt-in [macOS and Linux SDL frontend](../frontends/README.md) and its smoke tests |
| `release-lto` | `build-preset-release-lto` | Release + LTO | optimized host build with link-time optimization |
| `sanitize` | `build-preset-sanitize` | Debug, ASan + UBSan | sanitizer gate |
| `hostile` | `build-preset-hostile` | as `sanitize` | the hostile-input parser harness only |
| `dev` | `build-preset-dev` | RelWithDebInfo | not the edit loop: needs a fresh `cmake --preset dev` before use, because an existing tree goes stale and its CTest can run stale binaries |
| `psp` | `build-preset-psp` | MinSizeRel | the shipping PSP cross-build |
| `psp-http1` | `build-preset-psp-http1` | as `psp` | current stack with HTTP/1.1 only, for comparison |
| `psp-hardened` | `build-preset-psp-hardening` | as `psp` | compiler-hardening candidate |

| Other tree | Made by | Purpose |
|---|---|---|
| `build-dev`, `build-release`, `build-dev-sanitize` | `scripts/dev.sh` | the edit loop |
| `build-preset-psp-validation` | `cmake --preset psp -B ... -DTILEFINCH_PSP_VALIDATION_LOG=ON` | the PSP validation build every PPSSPP, PSPLink and device script runs ([below](#psp-validation-tree)) |

All presets disable the macOS-only JavaScriptCore diagnostic runner and use
a compiler cache when available; the standalone library presets omit the browser test suite.
`release`, `sanitize`, and `hostile` have matching build and test presets;
the PSP build presets build `psp-browser-script`.

**Validation** has one meaning in these docs: a *validation build* is a PSP
build configured with `TILEFINCH_PSP_VALIDATION_LOG=ON`, normally the
`build-preset-psp-validation` tree. It logs bounded reports, honours the
`validation_*` keys in `boot.cfg`, and raises the `.text` ratchet to its
validation limit; never ship it. The legacy `psp-validation/` directory is an
unrelated standalone diagnostic EBOOT that nothing builds.

`scripts/check-presets.py` is the compile-only gate for all of them: it
configures and builds every configure preset and the validation tree, runs
no tests, and reports each one that fails (`psp-hardened` compiles but stops
at the shipping size check). The host suite builds only `release` and the PSP
gate only `psp`, so run it after a change to CMake files, to a build switch,
or to code under one. PSP presets need `PSPDEV`; `--host-only` leaves them
out, and `--preset NAME` checks one.

Configuring into a directory inside the source tree that `CMakePresets.json`
does not name fails on a fresh configure. `CMakeLists.txt` allowlists the few
non-preset trees that scripts default to; `-DTILEFINCH_ALLOW_BUILD_DIR=ON`
admits a deliberate experiment, and such a tree should be deleted afterwards.
Check dependency-source and download-cache references before pruning any
tree: another tree's cache may point at its sources.

A Release configure does not select the PSP runtime policy: pass
`--psp-profile` to a frontend when that behavior is under test. For
shipping-shaped memory runs also pass `--psp-fonts` to the interactive lab,
which loads the packaged Latin faces instead of the larger desktop fallbacks;
the `runtime-fonts` receipt records the mode and bytes. Keep full-font
visual-oracle runs separate.

### Measuring build time

Measure the complete targeted build command, not individual compiler
invocations, in a disposable worktree nothing else is editing or building:

```sh
python3 benchmarks/measure-incremental-build.py \
  --build build-preset-release --output /path/to/build-timings --reconfigure
```

The benchmark touches source mtimes and restores them, requires compile
evidence for edit samples, and keeps full logs. A no-change configure must
leave the vendored QuickJS sources' contents and mtimes unchanged
(`--reconfigure` asserts this); otherwise every consumer of `quickjs.h`
rebuilds. A compiler cache speeds repeated identical compiles and branch
switches, not a genuinely new edit.

For concurrent host worktrees with the same build layout, opt in at
configure time with a single private, writable directory outside the trees:

```sh
cmake --preset release -DTILEFINCH_WORKTREE_CCACHE="$HOME/.cache/tilefinch"
```

Use a recent ccache 4 with command-line configuration support. Paths under
each checkout become relative (including diagnostics and `__FILE__`); use
this for development builds, not release qualification. Each lookup runs
the preprocessor in the current tree so different generated headers are
accounted for. No hash checks are relaxed. Keep separate build directories;
share the cache only between trusted checkouts. An explicit compiler
launcher or `PSP_BROWSER_USE_COMPILER_CACHE=OFF` takes precedence, and
cross-builds retain their ordinary settings. To opt out, reconfigure with
`-DTILEFINCH_WORKTREE_CCACHE=`.

The same opt-in covers the pinned FreeType and Brotli builds. Reuse is
per compiled object, not by library name or version. Each checkout keeps
its own headers, dependency files and static archives. A cold build pays
for populating the cache; use it for repeated work in compatible trees.

## Local experiments

Run `python3 scripts/storage.py` for a read-only checkout report. Use
`python3 scripts/storage.py report --work-dir PATH` to include a separate
work folder. The report counts allocated blocks once per hard-linked file,
does not follow symlinks inside either tree, and can include private names.
Keep it local. The resting target is below 10 GiB; 15 GiB is a warning and
20 GiB calls for review, not automatic deletion.

Give each agent a fresh output directory, even for the same experiment label:

```sh
python3 scripts/storage.py run scroll -- python3 benchmarks/run-perf-journeys.py --journey article-page-down-fast
python3 scripts/storage.py run probe -- sh -c 'cmake --preset release -B "$TILEFINCH_EXPERIMENT_DIR/build" -DTILEFINCH_ALLOW_BUILD_DIR=ON'
```

The wrapper prints a unique ID, exports `TILEFINCH_EXPERIMENT_DIR`, runs the
command from the caller's directory and returns its exit status. Only tools
that use the variable write there. Pass it explicitly for other tools. Run
the whole experiment in the foreground; do not start detached jobs or lend
these paths to other builds. Standalone emulator scripts can replace a build's
latest results, so use a separate build per concurrent runner.

After integration, record the outcome and keep any required fixtures, ledgers
and durable evidence separately. For ordinary local files on macOS or Linux:

```sh
python3 scripts/storage.py archive RUN_ID
python3 scripts/storage.py clean RUN_ID
python3 scripts/storage.py clean RUN_ID --apply
```

1. Archive only a finished experiment, including a failed run if useful.
   The archive is local, not a remote backup. It needs temporary free space.
   Under `.private-investigations/experiments/RUN_ID/`, `output.tar.gz` holds
   the full output and `archive.sha256` records its digest. To recover it,
   extract the archive into a fresh empty directory.
2. Review the dry run. Verify with the owner that nothing depends on this
   output, including silent jobs that may reopen it later. Never select a
   shared cache, sole copy of critical data or a tree requiring special
   filesystem metadata. The tool refuses unfinished, tracked, linked or
   changed output and nested Git checkouts.
3. Only then use `--apply`. It requires an open-file check with `lsof`,
   rechecks the archive against the files, and retires only verified entries
   in that ID's `output`. It leaves the archive, receipt and completion record.
   Interrupted runs without a completion record require manual review. If
   cleanup itself is interrupted, inspect `retiring/output` alongside the
   verified archive; the tool does not discard interrupted staging trees.
   There is no age-based removal of archives, worktrees or releases.

## Test suite

### Suites and filters

The aggregate `tilefinch-tests` executable has two registered filters; the
layout suite is its own executable beside the layout translation units:

```sh
./build-preset-release/tilefinch-tests --list
./build-preset-release/tilefinch-tests --filter foundation
./build-preset-release/tilefinch-tests --filter web-runtime
./build-preset-release/tilefinch-layout-tests
```

`core` is an alias for foundation and web-runtime (`scripts/dev.sh unit core`
also runs the layout executable). CTest exposes the same suites as
`tilefinch-foundation-tests`, `tilefinch-web-runtime-tests`, and
`tilefinch-layout-tests`, plus focused executables for URL and session
security, fetch streaming, the engine facade, JavaScript responsiveness,
pumpable navigation, and loopback redirects:

```sh
ctest --test-dir build-preset-release -R 'tilefinch-(url|session-security)-tests' \
  --output-on-failure
ctest --test-dir build-preset-release -L security --output-on-failure
```

Use the narrowest filter while editing, then run the Release and sanitizer
gates and the aggregate executable before treating a change as ready. The
single-behavior modes of the test executables are listed in
[Host test modes](engineering/HOST_TEST_MODES.md).

Host tools and tests load one shared `tilefinch_core` image, so an engine
edit rebuilds that image without relinking every test; the build dependency
still completes the image before any test starts. PSP configurations link a
static core. The Release fidelity gate reserves four CTest processor slots and
renders its scenarios concurrently, keeping scoreboard rows in manifest order.

### Adding a test binary

Create test executables with `tilefinch_add_test_binary` in
`cmake/TilefinchTests.cmake`, which also registers their build dependency. A
bare `add_executable` there could leave `dev.sh test` running a stale
executable. Release tests that use C `assert` must undefine `NDEBUG` before
including `<assert.h>`.

### Optional private tests

The default configure, build, and CTest suite need only the public tree.
Reproducing inputs and investigation tests belong in the ignored
`.private-investigations/tests/` directory, not in public fixtures or inline
public test cases. To include a local suite:

```sh
cmake --preset release -DTILEFINCH_ENABLE_PRIVATE_TESTS=ON
cmake --build build-preset-release --target tilefinch-test-binaries -j8
ctest --test-dir build-preset-release -L private --output-on-failure
```

`TILEFINCH_PRIVATE_TESTS_DIR` can point at another directory containing
`CMakeLists.txt`. Register its executables with `tilefinch_add_test_binary`
and its tests with `tilefinch_add_private_test(name COMMAND ... LABELS ...
TIMEOUT ...)`; they get the `private` label and join the build-before-test
gate, and full CTest runs include them. An enabled suite whose directory is
missing fails configuration. Select only public tests with
`ctest --test-dir build-preset-release -LE private`. Public tests and shipping
targets never depend on private files.

### Sanitizers, ThreadSanitizer, and the hostile harness

```sh
cmake --preset sanitize
cmake --build --preset sanitize
./scripts/run-sanitizer-tests.sh

cmake --preset hostile
cmake --build --preset hostile
ctest --preset hostile
```

`sanitize` enables AddressSanitizer and UndefinedBehaviorSanitizer
(including `signed-integer-overflow` and `integer-divide-by-zero`) with frame
pointers. It builds QuickJS at `-O1`, because unoptimized instrumented
interpreter frames can exhaust the unchanged stack guard on small, finite
component trees; no stack or heap limit changes. It keeps the FFmpeg media
backend but disables SDL audio output, avoiding SDL's Cocoa/LaunchServices
bootstrap in many parallel tests.

The sanitizer and release suites include two further checks:

- `tilefinch-oom-fault-injection-tests` fails one Budget allocation per run,
  each in turn up to a fixed number per area, across HTML, CSS, layout,
  rendering, page script, WebGL, WebAssembly, images, session data, HLS, CSP
  and Reader mode. Nothing may crash or leak Budget.
- `tilefinch-airlock-fuzz-smoke-tests` runs fixed seeds and mutations through
  every fuzz target in `fuzz/`.

Coverage-guided runs of those targets belong on a cloud runner
([fuzzing](../tests/fuzz/README.md)).

`tests/test_memory_math_contracts.py` checks `src/` and `embed/`. The files in
its `AIRLOCK_MEMORY_FILES` list may not multiply inside an allocation call;
they use the checked helpers (`budget_alloc_array*`, `integer_math.h`). Add a
new parser of untrusted input to that list. `strcat`, `sprintf`, `vsprintf`,
`gets`, an unbounded `sscanf("%s")` and an unchecked `+= snprintf()` are
refused in every file it scans, and the remaining `strcpy()` calls and
raw-multiplication allocations may only decrease.

On macOS, `scripts/run-sanitizer-tests.sh` runs the suite in parallel with
symbolization off, then reruns only failed tests serially with symbols while
keeping the failed status. Override its workers (two on macOS, eight
elsewhere) with `TILEFINCH_SANITIZER_JOBS`.

ThreadSanitizer cannot share a binary with AddressSanitizer, so it has no
preset. The ordinary host trees build one TSan test,
`tilefinch-psp-media-ownership-tsan-tests` (label `tsan`), whenever the
compiler links `-fsanitize=thread` and no other sanitizer is in
`CMAKE_C_FLAGS`. It is the PSP media slot hand-off stress and fails on the
first race report, so it runs in the normal gate.

The hostile-input parser harness runs under the sanitizer configuration; its
build preset builds only the harness and its test preset runs only that test.
It does not replace a coverage-guided fuzzer ([fuzzing](../tests/fuzz/README.md)).

### Media timing gates

The one-hour media cadence check advances a virtual clock in a tight loop. It
is an occasional policy check, neither registered with CTest nor built by
default:

```sh
cmake --build build-preset-release --target tilefinch-occasional-media-timing
```

The real-time media resilience gate generates a temporary video-only
fragmented MP4 and serves it through deterministic local fault profiles:
healthy bursts, per-request setup delay, truncated responses, slow trickles,
asymmetric audio/video supply, a 30-second outage with recovery, buffering
hysteresis, and the PSP's publication quantum. No third-party media or network
service is involved:

```sh
./scripts/run-media-resilience-gate.sh build-preset-release
```

It stays outside CTest because it preserves wall-clock cadence. It does not
replace a hardware playback soak: host curl cannot reproduce PSP WLAN,
firmware decoder, DMA, or thread-priority timing.

## Evidence gates

Each gate proves a different thing, and a pass on one is never taken for
another ([device qualification](engineering/DEVICE_QUALIFICATION.md) assigns
each claim to an environment):

| Gate | What it proves |
|---|---|
| focused unit and fault-injection tests | bounds, rollback, parser policy, reducers, allocators |
| frame-pump policy proof (`tests/test_frame_pumps.c`) | every workload and completion against every distinct refusal set; the pinned set of pumps able to contend for one resource in a frame |
| ledger owner checks | no thread but its owner mutates a `Budget` (aborting on the host; counted in an opted-in PSP run, where the workers exist) |
| Canvas/WebGL game lane | animation lifecycle, Gamepad sampling, pixel output, indexed geometry and graphics bounds |
| selected upstream WPT | web-platform behavior against unchanged tests |
| response-keyed replay | deterministic network inputs and closed request ledgers |
| Chrome fidelity scoreboard | structural pixel similarity at the PSP viewport |
| PSP cross-build ratchets | 32-bit ABI, actual `.text`, `.rodata`, stack and hot-symbol size |
| work record (`tilefinch-work`) | deterministic operation counts, identical on host, PPSSPP and device, for comparing changes without timing noise (`scripts/compare-work-vector.py`) |
| perf work budgets & contracts (`tilefinch-perf-work-budgets`, `tilefinch-perf-contracts`) | deterministic steady-state work ceilings, linear scaling ratchets from N to 10N, and static hot-path guards (no uncached cascades in scroll/hit-test/render, no `document_refresh()` in incremental DOM, bounded float math in rasterizers) |
| PPSSPP | packaged EBOOT, Allegrex execution, deterministic scripted flows |
| offline device replay | a recorded journey replayed on the PSP from `host0:`, with responses released on a fixed clock so a faster build cannot fake a faster network |
| physical PSP | firmware, caches, WLAN, Memory Stick, latency, media and lifecycle truth |

Performance claims come from the device. Any relink moves code placement in
the PSP's small instruction cache and with it single paths and whole
journeys, so a small engine change is judged with **one binary and a runtime
switch over alternating runs**, never two builds. Ideas that do not pay off on
the hardware are recorded as rejected in the private ledgers; this page keeps
no measured figures.

Release builds compile out logging and HTTP capture and replay. Validation
builds aggregate counters in RAM and normally publish one bounded report
through PSPLink, avoiding Memory Stick traffic during a run; per-event
flushing is reserved for localizing crashes.

## PSP cross-build

The PSP build is a separate gate, never run by CTest
([AGENTS.md](../AGENTS.md#the-psp-cross-build-is-a-separate-gate) lists what
only it enforces). Build named targets only:

```sh
PSPDEV=/path/to/pspdev cmake --preset psp
cmake --build build-preset-psp \
  --target tilefinch_core psp-browser-script
```

PSP builds use selective link-time optimization by default. QuickJS keeps
its independent build and profile, and the main frame loop, the recursive
block/grid layouts, and the image decoder retain their ordinary compiler
settings. Set `-DPSP_BROWSER_COMPACT_LINK=OFF` for an ordinary PSP control;
host compiler settings do not depend on this option. Check the relocatable
browser and staged installer as well as the standalone EBOOT.

The owned curl and nghttp2 archives take part in that link-time
optimization by default (`TILEFINCH_PSP_TRANSPORT_LTO=ON`): they compile to
fat LTO objects, which the final link optimizes together with the browser;
Mbed TLS and zlib keep ordinary objects. Shipping, release and baseline
builds use this setting, because the image fits the `.text` limit only
with it. It costs build time in the final link, which every relink of
`psp-browser-script` pays; the two libraries' own configure and build
times do not change measurably.

`-DTILEFINCH_PSP_TRANSPORT_LTO=OFF` builds both libraries as ordinary
objects for a faster local edit-and-relink loop. Such a tree has a larger
`.text` and does not fit the limit: configure warns, and the
size check fails and names the option. To link one anyway, also set the
experiment override `PSP_BROWSER_PSP_TEXT_LIMIT_OVERRIDE`; never ship or
baseline that tree. Switching the option in either direction on an existing
tree reconfigures and rebuilds both libraries without deleting any cache.

For a separate size experiment, keep transport LTO enabled and configure
a fresh PSP tree with `-DTILEFINCH_PSP_MBEDTLS_LTO=ON`. This compiles Mbed TLS
to fat LTO objects too. Compare both browser images and also build
`tilefinch-launcher` and `psp-crypto-selftest`, which consume the same archives.
Leave this option off for release and baseline builds pending device
qualification of the self-test, connections and update verification.

### Build the PSP frontend against a local SDK

This checks the boundary between the browser and its static device
library. It is not the desktop SDK or a portable binary release. Use CMake
3.27+ and the PSP Unix Makefiles preset. Build the named targets above
first. Keep the same toolchain, with `PSPDEV` exported as an absolute path
and its `bin` directory on `PATH`.

```sh
work=$(mktemp -d)
cmake --install build-preset-psp --component tilefinch-device --prefix "$work/stage"
mv "$work/stage" "$work/sdk"
cmake -S "$work/sdk/share/tilefinch/psp" -B "$work/client" \
    -DCMAKE_TOOLCHAIN_FILE="$PSPDEV/psp/share/pspdev.cmake" \
    -DTilefinch_DIR="$work/sdk/lib/cmake/Tilefinch" -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build "$work/client" -j8
```

Use a fresh prefix. The [installer](../scripts/install-psp-sdk.py) reads
the configured link graph and the frontend's compiler dependencies. The
[client](../frontends/psp/CMakeLists.txt) recompiles the browser sources
against the relocated package, without the engine checkout or build tree.
It checks the same code-size limit and creates a test EBOOT, not the boot
launcher, user assets, signed updater, or a device qualification result.

Both CTest and the PSP build run
[`check-psp-view-migration.py`](../scripts/check-psp-view-migration.py).
The shipping frontend must have zero private engine references. The
[session guard](../cmake/CheckPspFrontendEngineAccess.cmake) and
[transitive header checks](../cmake/TilefinchTargets.cmake) also apply.
Do not use fixture or validation accessors in shipping code.

For behavioral coverage, enable the library in the full host build and
run the [embedder suite](libtilefinch/MODULES.md#testing-the-sdk).
The [same journey](../tests/test_frontend_parity.c) runs separately against
the shared library and static device view. It checks form edits, scroll,
tab rollback, timeout/retry and local Back. This does not replace
[hardware qualification](engineering/DEVICE_QUALIFICATION.md#psplink-runs).

### PSP transport dependencies

PSP builds consume project-owned, hash-pinned curl, Mbed TLS, zlib, and
optional nghttp2 archives. Populate the ignored offline cache once
before configuring a fresh PSP tree:

```sh
./scripts/fetch-psp-transport-deps.sh
```

[PSP transport](engineering/PSP_TRANSPORT.md) covers provenance and the
`psp-http1` comparison build.

### PSP validation tree

`build-preset-psp-validation` is the `psp` preset configured into its own
allowlisted directory with validation logging. The PPSSPP input-script,
device-cost, and latency scripts run it:

```sh
export PSPDEV=/path/to/pspdev
cmake --preset psp -B build-preset-psp-validation \
  -DTILEFINCH_PSP_VALIDATION_LOG=ON
cmake --build build-preset-psp-validation --target psp-browser-script
```

Like every `psp` configure it needs the transport cache and, because
`PSP_BROWSER_ENABLE_PSP_VOICE` defaults on, PocketSphinx. In a sandboxed or
offline tree add `-DPSP_BROWSER_ENABLE_PSP_VOICE=OFF` (the EBOOT then has no
voice component) or pass
`-DPSP_BROWSER_POCKETSPHINX_SOURCE_DIR=/path/to/pocketsphinx-5.1.1`; see
[Dependencies](#dependencies).

The validation interpreter compiles in execution-census checks; their
device timing control is in
[Independent execution census](engineering/VALIDATION_RECORDS.md#independent-execution-census).

Keep the runner and binary unchanged until PSPLink reports `Load/Start`: the
runner prints the PRX's SHA-256 before loading and rejects a changed artifact
afterward, so save that output with the log. Never edit the shell runner while
it waits, because shells can read its remaining commands lazily. Build the
next variant only after the previous one is resident. The device loop is in
[PSPLink device development](engineering/PSPLINK_DEV_LOOP.md).

### Running under PPSSPP

On macOS every automated PPSSPP run goes through LaunchServices
([AGENTS.md](../AGENTS.md#the-psp-cross-build-is-a-separate-gate)). The
input-script runner and its options, including the emulated CPU clock and
graphics backend, are in the
[input script reference](engineering/INPUT_SCRIPT_REFERENCE.md#ppsspp). Scenarios
that need local pages serve `tests/fixtures` on loopback:

```sh
python3 -m http.server 8779 --bind 127.0.0.1 --directory tests/fixtures
# In another terminal:
scripts/run-ppsspp-input-script.sh --script runtime-input-live --runs 2 \
  --url http://127.0.0.1:8779/cooperative-runtime-input.html
```

Pass criteria for every committed scenario, including the live-page ones,
are in [Input scenarios](engineering/INPUT_SCENARIOS.md). A receiver golden
proves input delivery and script completion, not visual correctness, so read
the captures.

### Shipping EBOOT smoke

The harnesses above run the validation build. The shipping EBOOT writes no
log, refuses validation boot keys, and releases TLS entropy only after it is
credited, which PPSSPP's clock may never earn; installed offline apps are the
pages it can open there. `scripts/run-ppsspp-shipping-smoke.sh` boots it
straight into one app from an offline library, offline:

```sh
cmake --build build-preset-release --target tilefinch-offline-library-fixture
build-preset-release/tilefinch-offline-library-fixture --web-app \
  /absolute/scratch/offline 'https://game.test/index.html' \
  examples/treadline-arena \
  $(awk '!/^#/ && NF == 1 { print $1 }' examples/treadline-arena/package-files.txt)
scripts/run-ppsspp-shipping-smoke.sh --offline-library /absolute/scratch/offline \
  --seconds 90
```

To exercise the exact install instead of the standalone executable, build
`tilefinch-psp-install-tree` and add `--launcher` to the smoke command. This
boots the staged launcher and slot A and puts the offline library and
`boot-overrides.cfg` under `data/` in the disposable install.

The fixture tool is described in
[USB-only installed-game tests](engineering/PSPLINK_DEV_LOOP.md#usb-only-installed-game-tests);
`--web-app` makes a new library and refuses a directory that already exists
(`--web-app-append` adds to one).
The script refuses a validation build directory, whatever true value
`TILEFINCH_PSP_VALIDATION_LOG` holds in its `CMakeCache.txt`. It launches
through LaunchServices like the other harnesses, with the emulated PSP's
Wi-Fi off, writes a
`boot.cfg` holding only `url=`, `profile`, `network_profile` and `file_kb`
(an automation key would send a shipping start URL to HOME), runs for a fixed
time, and records a lossless frame dump and PPSSPP's `-d` log. The emulator's
home goes under `TMPDIR`; a `TMPDIR` in a folder macOS guards (Documents,
Desktop, Downloads, iCloud Drive or a volume under `/Volumes`) is replaced by
the per-user temporary folder, with a note.
`tools/check_ppsspp_network.py` must find no outbound traffic: the script
exits 1 if it does, and 2 if the run is unusable, including a log the check
cannot read. The verdict is
`last-frame.png` in the reported run directory: the app, not the "Page
unavailable" panel. Each run writes to a new subdirectory of `--out`
(default `build-preset-psp/ppsspp-shipping-smoke/`) and leaves earlier files
alone. First boot may rewrite `boot.cfg` and leave
`boot.cfg.bak`; both are kept with the results. Use `--software-renderer` for
an app whose canvas or WebGL output it reads back.

### Canvas and WebGL game qualification

The [WebGL authoring guide](WEBGL.md) defines the PSP profile this lane
qualifies. The lane exercises a Canvas paddle/ball loop, indexed WebGL,
point/line/triangle depth parity, uniform snapshots, packed-wire boundary
refusal, page-visibility suspension, Gamepad sampling, drawing-buffer limits,
pixel readback, object deletion, and invalid buffer/index ranges. It runs the
installable `examples/prism-break-3d/` game through physics, collision, level
transition, multiball, power-up, particle, and dynamic-mesh scenarios, and
`examples/treadline-arena/` through the fixtures described in
[Treadline Arena qualification](../examples/treadline-arena/QUALIFICATION.md),
which also covers its harness API, long soak, visual QA, and staging a game on
a PSP.

```sh
cmake --build build-preset-release \
  --target tilefinch-canvas-webgl-conformance-tests
ctest --test-dir build-preset-release \
  -R '^tilefinch-canvas-webgl-conformance-tests$' --output-on-failure
```

A bounded 600-frame allocation soak is opt-in:

```sh
TILEFINCH_WEBGL_SOAK_FRAMES=600 \
  build-preset-release/tilefinch-canvas-webgl-conformance-tests
```

It reports the QuickJS heap before, after, and at its high-water mark with
the number of charged allocations; the retained heap must stay within 256 KiB
of its pre-soak value after collection.

The synthetic pages in `tests/fixtures/canvas-webgl-games/` contain no
third-party game code and run in the host lab and the isolated PPSSPP
localhost harness. PPSSPP proves lifecycle, rendering, and cleanup, but its
software timing does not replace device qualification. Device cadence runs
use the `webgl-game-cadence` script
([criteria](engineering/INPUT_SCENARIOS.md#webgl-game-cadence)).

### Optional PSP components

**ARK-4 XMB redirect.** A small kernel PRX with no engine dependency:

```sh
cmake --build build-preset-psp --target tilefinch-xmb-redirect
```

It writes `build-preset-psp/xmb-redirect/tilefinch_xmb.prx`; the install tree
stages it under `TILEFINCH/OPTIONAL/`, never in an A/B slot or update
package. Its hook is name-based (`htmlviewer_plugin_module`), chains the
previous ARK handler, requires an XMB confirmation press, honours the
L-trigger bypass, and leaves Sony's browser available on any failure.

**Voice engine.** The ordinary `psp` build stages `tilefinch-voice.prx` beside
the browser EBOOT; PocketSphinx is not linked into the browser. The PRX loads
from the installed slot directory on the first voice request, under its own
768 KiB code/data reservation with allocations forwarded to the browser heap,
and is unloaded with its reservation released when the engine is evicted. A
decoder observed killed is quarantined for the process lifetime: never run
its `module_stop` or stdio cleanup. Updates carry the engine PRX with the
slot, so never deploy only `EBOOT.PBP` when testing it. For real module and
model initialization under PPSSPP or on a PSP:

```sh
cmake --build build-preset-psp --target psp-voice-component-probe -j8
```

Stage `voice-probe/EBOOT.PBP`, `tilefinch-voice.prx`, and `voice-model/`
together in an isolated game directory and launch through
`scripts/launch-ppsspp-safe.sh` with an isolated `HOME`. `voice-probe.txt`
records three load/create/cancel/destroy/unload cycles with Budget ownership
and newlib heap use. Microphone recognition still needs a physical PSP.

### Optional PSP software decoder

H.264 High-profile playback, and Baseline/Main streams the firmware refuses
(more than three reference frames, B-frame pyramids; CABAC or CAVLC,
progressive 8-bit 4:2:0 only), use a replaceable, user-built PRX, so the
official EBOOT and release archives stay independent of FFmpeg decoder
binaries. Other Baseline/Main MP4 and MPEG-TS HLS with AAC-LC use the
firmware backend. Prepare the narrow LGPL FFmpeg build once, then point an
opt-in PSP configure at that ignored workspace:

```sh
PSPDEV=/path/to/pspdev \
  ./scripts/prepare-swdec-ffmpeg.sh build-swdec
PSPDEV=/path/to/pspdev cmake --preset psp \
  -DTILEFINCH_PSP_ENABLE_SWDEC_COMPONENT=ON \
  -DTILEFINCH_SWDEC_SOURCE_DIR="$PWD/build-swdec"
cmake --build build-preset-psp --target tilefinch-swdec-bundle
```

The script checks out the pinned upstream tag, applies the committed patch,
and enables only H.264, `aac_fixed`, and the H.264 parser. A directory of
device-trained profiles as its second argument makes the component faster
near the PSP's real-time limit.

The target writes `build-preset-psp/tilefinch-swdec-addon/`:
`tilefinch-swdec.prx`, the resident `swdec-meload.prx` helper, and
`component-info.txt`. Copy all three into
`PSP/GAME/TILEFINCH/components/swdec/`, not into `slot-a` or `slot-b`. The
ordinary EBOOT already contains the loader, and signed app updates leave the
component directory alone. `component-info.txt` records the loader ABI; when
an update expects a different one, the update UI warns **Decoder rebuild
needed**, and all three files are replaced together. A version change alone
needs no rebuild.

The browser detects the add-on at startup and makes its heap 2 MiB smaller
to leave room for it, so install or remove it with the browser closed. The
validation boot line reports `heap-threshold=4096KB swdec-reserve=1`; how
the decoder's memory is charged is in
[Media pipeline](engineering/MEDIA_PIPELINE.md#software-path).

Checking, profiling, and comparing the decoder are in
[Software-decoder diagnostics](engineering/SWDEC_DIAGNOSTICS.md).

### PSP compiler hardening

The PSP toolchain supports `-fstack-protector-strong`,
`-ftrivial-auto-var-init=zero`, and `_FORTIFY_SOURCE=2`.

- **Shipping hardening (`TILEFINCH_PSP_AIRLOCK_HARDENING=ON`, the PSP
  default):** enables all three flags on `tilefinch-launcher` and on a chosen
  list of source files that parse untrusted input, within the shipping `.text`
  and hot-function ratchets. `TILEFINCH_PSP_AIRLOCK_SOURCES` in
  `cmake/TilefinchDependencies.cmake` lists the files.
- **Full-image hardening candidate (`TILEFINCH_PSP_COMPILER_HARDENING=ON`,
  `psp-hardened` preset):** applies those flags to every PSP C translation
  unit, which exceeds the shipping `.text` ceiling and stays opt-in:

```sh
cmake --preset psp-hardened
cmake --build build-preset-psp-hardening \
  --target tilefinch_core psp-browser-script
```

Its build enforces the same `.text` and hot-function ratchets as `psp`.
Newlib initializes one process-wide fixed stack guard, so the stack protector
is corruption detection and exploit friction, not a randomized canary.
Promoting full-image hardening into `psp` requires a real PSP boot,
navigation, and media smoke, a before/after input and frame-cadence
comparison, and the normal named-target cross-build.

## Dependencies and QuickJS

### Dependencies

The first configure downloads pinned archives and verifies their hashes:

| Dependency | Fetched for |
|---|---|
| Lexbor, stb, NanoSVG, DejaVu fonts, libwebp | every build |
| FreeType, brotli | `PSP_BROWSER_ENABLE_WEB_FONTS` (default on) |
| WAMR | PSP builds, and host builds with `PSP_BROWSER_ENABLE_HOST_WEBASSEMBLY` (default on); `PSP_BROWSER_WAMR_SOURCE_DIR` supplies a local tree |
| PocketSphinx 5.1.1 | the `psp` presets, for the voice component |

The JavaScript engine, Bellard QuickJS, is vendored in `third_party/quickjs`
and is not fetched.
The PSP transport archives are not fetched by CMake; see
[PSP transport dependencies](#psp-transport-dependencies).
`PSP_BROWSER_VENDOR_DIR` can supply prepared dependencies in its documented
layout, and individual FetchContent sources can be supplied with
`FETCHCONTENT_SOURCE_DIR_<NAME>`. A checksum mismatch is a dependency or
configuration failure; never bypass it.

```sh
cmake --preset release -DPSP_BROWSER_VENDOR_DIR=/path/to/vendor
```

For an offline configure, populate each tree's `_deps/*-src` from an earlier
configure and pass `-DFETCHCONTENT_FULLY_DISCONNECTED=ON`. A fresh `psp` tree
without `_deps/pocketsphinx-src` can point
`-DPSP_BROWSER_POCKETSPHINX_SOURCE_DIR=/path/to/pocketsphinx-5.1.1` at an
unpacked source tree (the configure patches it in place), or leave voice out
with `-DPSP_BROWSER_ENABLE_PSP_VOICE=OFF`.

### Dependency patches

Tilefinch's changes to fetched dependencies are the files in `patches/`.
`cmake/apply_patch.cmake` applies them at configure time, and every patch
file is a configure input, so editing one reconfigures each tree that uses
it. Every hunk must match its context exactly (`patch -F0`; an offset is
accepted), so a patch never lands on drifted lines. A dependency's source
tree records the patches it took in `.tilefinch-applied/`: an exact copy of
each, and the order they went in.

On a later configure, a patch that matches its copy is left alone, and a
configure where every patch matches runs no `patch` at all. A patch that has
changed replaces the version the tree holds: the recorded patches from the
newest down to that one come off, newest first, so patches on the same
lines unstack cleanly, and then it and the ones after it go back on. Nothing
is downloaded, so trees configured with `FETCHCONTENT_FULLY_DISCONNECTED`
update the same way. A patch renamed without other change takes over its
old record. Patches that rewrite each other's lines, as the NanoSVG and
PocketSphinx ones do, go to the script as one ordered list, so that a patch
held off by a later one, or inserted under one, is tried again with the
later ones off.

A patch the tree has no record of, as in a tree patched before trees kept
one, is adopted when it reverses cleanly, and the configure log says so.
Adoption cannot see a hunk dropped from the patch after that tree was
patched: the old hunk stays in the tree. When a patch loses a hunk, replace
such trees with fresh copies of the dependency.

Before changing a tree, the script saves the files its patches name, and
the record, in `.tilefinch-transaction/`. A configure that fails puts them
back, so it leaves the tree as it found it, and a configure that was killed
partway is put back by the next one. Three cases fail, and the message names
the tree and the repair:

- In a tree patched before trees kept a record, a patch edited since then
  neither applies nor reverses. The message gives the
  `git show <older-commit>:patches/<name> | patch -R -p1 -d <tree>` command
  that takes the old version off.
- A tree whose patched files were edited by hand no longer reverses its
  recorded copy exactly. The message names the copy that would not reverse.
- A recorded copy has gone missing. The message names it.

A patch removed from the CMake lists is not taken out of existing trees: no
call names it any more, so it stays applied and recorded. Take it out with
`patch -R -p1 -d <tree> -i <tree>/.tilefinch-applied/<name>` (after any
later patch on the same lines), then delete that copy and its line in the
`stack` file, or replace the tree with a fresh copy of the dependency.

The PSP transport archives are patched by ExternalProject and re-extracted
when one of their patches changes
([PSP transport](engineering/PSP_TRANSPORT.md)).
`tilefinch-apply-patch-tests` covers these cases on synthetic trees.

### QuickJS configuration

QuickJS is vendored in `third_party/quickjs` with the repository's changes
applied, and its two engine files are fingerprint-pinned at configure time.
Engine edits go into that tree and update the pins in
`cmake/TilefinchDependencies.cmake`; `third_party/quickjs/README.md` lists the
carried changes and the update procedure. It is the only engine the build
supports. Use a separate raw CMake tree for an unpatched upstream
comparison.

The JavaScript bootstrap is generated from `src/bootstrap/*.js`; after
editing it, regenerate as described in
[the bootstrap README](../src/bootstrap/README.md#regenerating).

### Property-fault diagnostic

An opt-in, lab-only property-read diagnostic is compiled into `quickjs.c`
only when `-DPSP_BROWSER_JS_PROPERTY_FAULT_TRACE=ON` defines
`CONFIG_PROPERTY_FAULT_TRACE=1`; ordinary builds compile it out completely.
The tree below is not a preset, so it needs the explicit allowance:

```sh
cmake -S . -B build-property-trace -DCMAKE_BUILD_TYPE=Debug \
  -DPSP_BROWSER_JS_PROPERTY_FAULT_TRACE=ON -DTILEFINCH_ALLOW_BUILD_DIR=ON
cmake --build build-property-trace -j8
TILEFINCH_TRACE_JS_PROPERTY_FAULTS=32 \
  ./build-property-trace/psp-browser-interactive-lab ...
```

The value is 1–128 records. Each gives the source position, function,
bytecode position and opcode, base and key types, property preview,
arguments, locals, and nearby bytecode. `absent` records only failed
JavaScript `in` checks; `fault` records only accesses whose base is `null` or
`undefined`, isolating the operation that throws. Use it to reduce a failure
to the first invalid value, never to rewrite third-party source or invent
browser capabilities.

### JavaScript heap composition

Host builds and PSP validation builds compile a read-only heap walk,
`JS_ComputeMemoryDetail` (`CONFIG_TILEFINCH_HEAP_DETAIL`, set in
`cmake/TilefinchDependencies.cmake`; a shipping PSP image never compiles it).
On the PSP it runs only from the memory report, with boot key
`validation_js_heap_detail=1`, and prints the compact form (see
[Memory make-up](engineering/VALIDATION_RECORDS.md#memory-make-up)). On the
host, `TILEFINCH_TRACE_JS_HEAP_DETAIL=1` prints a census of a realm after an
allocator refusal, at each high-water step, and with each memory report; `=gc`
adds a census after a forced collection and `=compact` prints the PSP log's
bounded form. The [switch's row](DIAGNOSTIC_SWITCHES.md#trace) lists every row
the census prints. Summarise a run directory (one subdirectory per page with
`lab.log` and `lab.err`):

```sh
TILEFINCH_TRACE_JS_HEAP_DETAIL=1 ./build-preset-release/psp-browser-interactive-lab \
  --url URL --psp-profile realistic --replay-http-response-keyed TRACE ... 2> run/page/lab.err
python3 tools/jsmem_report.py run          # composition table, MB
FILES=1 python3 tools/jsmem_report.py run  # plus top scripts and prototypes
```

Sizes are 64-bit host allocations: pointer-heavy rows (objects, shapes,
closures, bytecode headers) are larger than on the PSP; text rows (source,
strings, atoms) are the same.

## Source and target boundaries

New host frontends use `TilefinchView` through the installed
`<tilefinch/embed.h>` and link `Tilefinch::Tilefinch`. The source tree's
`include/tilefinch/` holds only the public SDK headers; internal headers,
including `browser_engine.h`, are in `internal/include/tilefinch/`. Do not
add the source tree to a consumer's include path. See [PSP frontend ownership](ARCHITECTURE.md#psp-frontend-ownership)
for the device-specific contract.

`tilefinch_core` contains engine and subsystem implementations only. The
entry points `main.c`, `interactive_main.c` (with its units under
`src/interactive/`), and `failure_recovery_main.c` are separate frontend or
diagnostic targets.
`TILEFINCH_CORE_SOURCES` in `cmake/TilefinchCore.cmake` is the canonical core
inventory. The root
`CMakeLists.txt` sets project-wide policy and includes focused modules for
dependencies, core sources, product targets, and tests. Only the cross-build
compiles PSP SDK-only entry points.

A large owner is several translation units: its `.c` file plus `<owner>_*.c`
units beside it or under `src/<owner>/`, all in the owner's CMake source list.
The browser engine, the fetch layer, the JavaScript runtime, the DOM bridge,
navigation, the renderer, the stylesheet, the PSP chrome, the interactive
lab and the YouTube provider are built this way. What the units share is
declared in one header private to the owner
(`src/browser_engine/browser_engine_internal.h`,
`src/fetch/fetch_internal.h`, `src/js_runtime/js_runtime_private.h`,
`src/js_dom/js_dom_private.h`, `src/navigation/navigation_internal.h`,
`src/render/render_internal.h`, `src/style_sheet/style_sheet_private.h`,
`src/psp_ui_internal.h`, `src/interactive/interactive_internal.h`,
`src/youtube_lite_private.h`); nothing
outside the owner includes it, and the comment at its top is the owner's map.
Three rules keep such a split safe:

- A function or object that crosses units carries the owner's prefix.
  libtilefinch links into other programs, so a generic name can collide.
- A helper called in a tight loop stays in its caller's unit or is
  `static inline` in the private header. Host builds do not inline across
  units; the PSP build links these libraries as one whole program.
- A new unit goes in the same CMake target as its owner and takes every
  per-file build property the owner has. Tests that read a source file as
  text follow the code to the unit that holds it.

An owner may also keep private `.inc` seams under `src/<owner>/`. Each is
included exactly once, by one unit, in dependency order; it is not a
translation unit and must not be added to a source list.
`src/style_properties.c` is a single unit made of such seams, and its include
list is its map. Aggregate
test executables use the same pattern under `tests/suites/`.

## Validation probes

A validation build reports what the engine did. The report's formatting and
its before-and-after arithmetic stay out of the function being reported on:
the function carries one probe line,
`TF_PROBE(layout_slice_finished(context, elapsed_us));`, and the body,
`tf_probe_layout_slice_finished`, is in a file only validation builds compile.
Every other build drops the line before compilation, arguments included, so
a probe costs a shipping build nothing. `src/tf_probe.h` defines the macros
and states the rules:

- A probe observes: it writes only validation state and the log. A switch
  that changes what the engine does is a knob, not a probe.
- Arguments are values already in scope, with no side effects. A value
  needed from before a step is a `TF_PROBE_SNAPSHOT`, one read of a clock
  or a counter that exists only in validation builds; several values go in
  a `TF_PROBE_LOCAL`, which a probe fills. The arithmetic is in the body.
- A count needs no body: `TF_PROBE_ADD` and `TF_PROBE_SET` write a counter
  or mark that only validation builds declare.
- Bodies live in a probes unit, a `.c` file named for its owner with
  `_probes` appended, listed in CMake for validation builds only and
  declared in a header of the same name. When they need a type or a static
  private to one unit, they live in a probes seam, an `.inc` file named the
  same way for that unit, which it includes once through `TF_PROBE_SEAM`.

`cmake/CheckValidationConditionals.cmake` counts the
`TILEFINCH_PSP_VALIDATION_LOG` conditionals in engine sources and the files
that hold one. Both counts only go down: lower the limits in the commit
that moves a report behind a probe, and write a new report as a probe.
`tilefinch-validation-conditional-tests` runs the check.

Some tests read a function's source text or compile it on its own
(`tests/test_psp_sdk_contracts.py` does both). A validation block inside
such a function stays as it is: the probe macros are not part of that
test's fixture. Run the test before moving a block in a file it names.

A change that only moves reports behind probes leaves the shipping EBOOT
byte for byte the same; compare the unstripped ELF of the `psp` preset
before and after. Shifting line numbers alone does not change it.

## Test fault injection and diagnostic switches

Host tests inject failures through one struct, `TilefinchTestFaults` in
`src/tilefinch_test_faults.h` (`tilefinch_test_faults()` returns it).
Production code reads a field where the real failure would surface, and the
struct does not exist in device builds. Add a field there rather than a new
static in an engine file.

Every `TILEFINCH_*` environment variable the engine reads is listed in
[Diagnostic switches](DIAGNOSTIC_SWITCHES.md), with whether each read survives
a device build. `tests/test_diagnostic_switches.py` fails when a `getenv`
appears without a row or a row outlives its `getenv`; refresh site paths and
counts with `python3 tests/test_diagnostic_switches.py . --refresh-sites`.
