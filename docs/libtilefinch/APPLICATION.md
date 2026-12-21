# Embedded application mode

This page is for developers who build a device panel or kiosk UI with
[libtilefinch](../LIBTILEFINCH.md). It covers packaging HTML, CSS and
JavaScript into the executable, launching it, diagnostics and the
optional managed runner, including [application updates](#replace-an-application-without-rebuilding-the-host).

Use this when the screen belongs to your application: a device panel, kiosk,
instrument or control surface. Write ordinary HTML, CSS and JavaScript,
compile an explicit list of assets into the executable, and render to the
same framebuffer as a browser view. No web server or runtime asset directory
is required. The host still supplies the event loop, fonts, input and display.

## Try it without writing C

Use the normal [SDK install](GETTING_STARTED.md#1-build-and-install) and
run from the checkout. The packer needs Python 3.8+ on the build machine,
not the device.

```sh
tools="$work/sdk/share/tilefinch"
cp -R "$tools/preview/panel" "$work/panel"
python3 "$tools/tilefinch-pack.py" "$work/panel/app.files"
cmake -S "$tools/preview" -B "$work/preview" \
  -DCMAKE_PREFIX_PATH="$work/sdk" -DAPP="$work/panel/app.files"
cmake --build "$work/preview"
"$work/preview/tilefinch-preview" fonts/DejaVuSans-Latin.ttf "$work/panel.ppm"
```

Edit `data.json` or `panel.css` in the copied panel and repeat the last
two commands. The build tracks the list and each file. The example loads
the readings with `fetch`, a separate script and stylesheet, and an SVG.
The [preview](../../embed/preview/main.c) steps a 480×272 view 120 times
at a simulated 16 ms per turn. It prints the title, frames, diagnostic
error count and shared engine budget peak, and optionally saves the last
completed frame. A failed load, failed paint, no frame, missing or blocked
request, reported error or failed output makes the command fail. This is
a smoke test, not proof of readiness or a measure of device latency. The
preview deliberately grants no native methods. For real services or mock
data sources see the [dashboard](BRIDGE.md#run-the-example).

To test the panel's own readiness signal, use the managed preview:

```sh
"$work/preview/tilefinch-preview" --managed fonts/DejaVuSans-Latin.ttf "$work/managed.ppm"
```

The sample calls `tilefinch.ready()` after applying the local readings.
Managed preview stops on idle, failure or its turn limit and fails if the
panel never becomes usable. Its readiness timeout is five simulated seconds.

## Use your own frontend

In a CMake project with C enabled:

```cmake
find_package(Tilefinch CONFIG REQUIRED)
add_executable(panel main.c)
target_link_libraries(panel PRIVATE Tilefinch::Tilefinch)
tilefinch_embed_app(panel ui/app.files)
```

Without CMake, run the packer with `--output bundle.c` and compile that
file as C. The default symbol is `tilefinch_bundle`; use `--symbol` for
multiple bundles. Use C linkage for the declaration in C++.

```c
#include <tilefinch/application.h>
extern const TilefinchAppConfig tilefinch_bundle;

int start_panel(void)
{
    if (!TILEFINCH_COMPATIBLE(TILEFINCH_FEATURE_APPLICATION)) return 1;
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_context_create(16u << 20, NULL, &tilefinch_bundle);
    if (!cfg.context) return 1; /* don't fall back to an ordinary view */
    TilefinchView *view = tilefinch_view_create(&cfg, NULL, 0);
    bool ok = view && tilefinch_view_launch_app(view, NULL);
    if (ok) {
        /* Run your normal event loop here, then close the panel. */
    }
    if (view && !tilefinch_view_destroy(view)) return 1;
    return tilefinch_context_destroy(cfg.context) && ok ? 0 : 1;
}
```

Supply a local font for coverage beyond built-in glyphs. Follow the
[event loop contract](EVENT_LOOP.md#step-the-view). For native controls
pass an explicit [bridge configuration](BRIDGE.md#load-an-app) instead
of NULL to launch. Check the result and the new document ID before
starting producers. To restart, settle outstanding user decisions and call
launch again. Cross-document navigation, Back and plain HTML loads never
re-grant the bridge. Use same-document state for screen changes.

If the page reloads or navigates, or its script stops at its memory limit,
the bridge document ends. That step raises `TILEFINCH_CHANGE_BRIDGE`,
`tilefinch_bridge_document` returns zero and the report callback gets one
error. `tilefinch_view_reload` refuses to reload the launched document,
because the copy would have no bridge. Relaunch instead.

## Managed lifecycle

For a panel that needs a startup screen, sleep or retry, use the optional
[managed runner](../../include/tilefinch/application.h) **instead of**
creating the view yourself. Check `TILEFINCH_FEATURE_APP_LIFECYCLE`, set up
`cfg.context` as above and call `tilefinch_app_create(&cfg, NULL, 5000)`.
The second argument can instead point to a bridge configuration. The last
argument is a positive readiness timeout in active milliseconds. Use one
runner per packaged context, with JavaScript enabled. Keep the data referenced
by both configurations alive and immutable through destruction, including
retries.

Creation starts loading; no app script runs until the first
`tilefinch_app_step(app, elapsed_ms, options, report)`. The last two
arguments are optional [scheduling controls](RESPONSIVENESS.md).
Check `tilefinch_app_status(app)` at creation and after each step:

| Phase | What the host should do |
| --- | --- |
| `LOADING` | Keep showing the startup screen or the previous successful frame. |
| `WAITING` | Service native requests. The app can wait for initial data before calling `tilefinch.ready()`. |
| `RUNNING` | Readiness and a complete paint have both occurred. Accept foreground input. |
| `FAILED` | Show a native retry or exit action. Inspect `fault`; there is no automatic retry loop. |

Phases can advance within one turn. Reacquire `tilefinch_app_view(app)`
each turn for bridge calls, inspection and input. Never navigate, step or
destroy this borrowed view. It is unavailable before commit, while suspended
and after failure. Copy or present only `TILEFINCH_PAINT_READY` frames before
the next mutation. Retain the last good **host** copy, not a borrowed pixel
pointer. The SDK doesn't reserve a second framebuffer for recovery.

Sleep for at most `next_wakeup_ms`. Zero means more work now; `UINT_MAX`
means no timed wakeup. Interrupt sleep for input, worker notifications and
host updates. Use `tilefinch_app_set_activity` when visibility changes:
background panels run less often; suspended panels do no work. Resume by
setting foreground and stepping promptly. The first resumed turn discards
the elapsed sleep interval so timers do not catch up all at once.

Use `tilefinch.fail()` for an unrecoverable application error. Uncaught
script errors, memory failures, readiness timeouts, leaving the entry
document and load or render failures have separate fault codes. For
recoverable errors, handle them in the panel instead.

Any uncaught exception ends a managed app with
`TILEFINCH_APP_SCRIPT_FAILED`, including one thrown by a bridge listener.
So does any promise rejection with no handler. That includes a
`tilefinch.invoke()` that times out or that the host rejects, when the page
attaches no `.catch`. Cancelling the `error` or `unhandledrejection` event
doesn't prevent this. Catch every error the panel can recover from.

`tilefinch_app_create` returns a handle even when the first start fails.
Check `tilefinch_app_status` and destroy the handle in every case. It
returns NULL only for invalid arguments or when the context already has a
runner. To discard unsaved
state and start over, call `tilefinch_app_restart(app)`. Scope frame IDs to
`status.generation`; discard old bridge requests and use the new bridge
document ID. After a restart the next
[damage report](DISPLAY.md#changed-regions) covers the whole frame. Destroy the runner before its context. If shutdown is refused,
retain the handle and retry. See the
[installed SDK lifecycle test](../../examples/embed-sdk/test-lifecycle.c)
for the complete sequence.

### Recover from a stuck script

Call `tilefinch_app_set_watchdog(app, milliseconds)` before the first step
to set an additional wall-time limit for one JavaScript entry in the managed
document. It applies to synchronous input too. Zero (the default) disables
this extra limit. The setting survives a restart. Unmanaged views in the
same context do not inherit it.

The VM checks at interrupt polls. Expiry aborts execution; it does not pause
and resume the script. Check for `TILEFINCH_APP_WATCHDOG` after advancing
the app, or as the rejection reason if a trial bundle fell back. Retain
the last displayed frame and bound your restart attempts. This is **not**
a deadline for a frame, a series of short jobs, or blocking native code.
See also [budgeted turns](RESPONSIVENESS.md).

### Restore application state

With `tilefinch_app_store_create` or [custom storage](#custom-storage-and-memory),
the host can keep one opaque checkpoint in the application store.
Use this for values such as a panel label and mode, not a snapshot of
the DOM or JavaScript heap.

1. Call `tilefinch_app_state_load(app, version, buffer, capacity, &bytes)`.
   A successful load returns exactly the saved bytes (no added terminator).
   On failure both outputs are untouched. Use defaults for
   `TILEFINCH_STATE_MISSING`; handle a different schema (`TILEFINCH_STATE_VERSION`),
   corruption and I/O errors separately. Avoid overwriting unreadable state.
2. Answer an application bridge request while the app is still waiting
   for readiness. Validate the data in your app before using it.
3. Save only when the app is `TILEFINCH_APP_RUNNING` and the `source` output
   of `tilefinch_app_update_result` is **not** `TILEFINCH_BUNDLE_TRIAL`.
   A trial can already be interactive during [probation](#host-compatibility-and-probation).
   Once the [watchdog](#recover-from-a-stuck-script) has expired, saving is
   refused until a restart.
   Save a complete replacement with
   `tilefinch_app_state_save(app, version, data, bytes)`. Use 1 through
   `TILEFINCH_APP_STATE_MAX` bytes. The host defines the version and format.

Both calls are synchronous and charge scratch space to the context budget.
Save on explicit changes, not every frame. The SDK checksums the version
and data. The POSIX store syncs a temporary file, renames it over the
old record and syncs the directory. Failures before rename preserve the old record.
`TILEFINCH_STATE_UNSYNCED` means the new record is already visible but
durability after power loss is uncertain. Rolling back the bundle does not
roll back the record. Keep older readers in mind when changing its format.
See the [panel example](../../frontends/panel/main.c).

## Replace an application without rebuilding the host

On a POSIX host, keep a working bundle compiled in. Create a private,
writable directory for this app, separate from page storage. Pass its
path to the managed runner's context constructor:

```c
cfg.context = tilefinch_app_store_create(32u << 20, NULL, &tilefinch_bundle, directory);
if (!cfg.context) return 1; /* unavailable, or another runner owns the directory */
```

Use the [managed lifecycle](#managed-lifecycle) above. The directory stays
locked until context destruction. To stage a new version from source:

```sh
python3 "$tools/tilefinch-pack.py" panel/app.files --stage "$directory"
```

For a device without Python, use `--bundle panel.tfb` on the build machine.
Your deployment process must authenticate updates. The trailing SHA-256
checks for damage, not who made the app. Write a trusted file under a
temporary name in the store, flush it, atomically rename it to `pending.tfb`
and sync the directory. Leave the lock, trial and active files to the SDK.

The next **runner creation** claims the pending file as a trial. To apply
it to an existing runner, see [developer hot reload](#developer-hot-reload).
`tilefinch_app_restart` retries the selected package instead. The SDK
validates the format, digest, [host contract](#host-compatibility-and-probation),
asset table and entry point before launch.
The selected package and its index count against the context budget.

- By default the trial becomes `active.tfb` after both `tilefinch.ready()`
  and a completed paint. An optional [probation period](#host-compatibility-and-probation)
  delays promotion. Signal readiness after checking critical resources.
- A failed startup or timeout discards the trial and starts the last
  confirmed app. If that fails too, the built-in app starts. An interrupted
  trial is discarded on the next launch. There is no parallel standby view.
- A fault after promotion uses normal managed failure handling. Rollback
  covers the startup package only, not writes the app made to external
  services or persistent data. Keep startup migrations backward compatible.

Call `tilefinch_app_update_result(app, &source, &rejected_fault)` to
distinguish a successful update from a successful fallback. Check
`source` as well as the result: a failed directory sync after promotion
reports an I/O error even though the new package is already active.

### Developer hot reload

For a trusted local workspace only, run the installed packer in a separate
process. Point it at the same private store as the running host. With the
default update policy, leave out `--contract`:

```sh
python3 "$tools/tilefinch-pack.py" ui/app.files --watch "$directory"
```

The watcher stages once, then after two matching file metadata samples.
It follows changes to the manifest too. Bad input is reported without
replacing the staged file. Stop it with Ctrl-C. In a **development** host,
check periodically on the owner thread, even when the app would sleep:

```c
/* No display transfer or borrowed view in use here. */
if (tilefinch_app_reload_pending(app)) {
    /* Pump the new generation; keep the previous host frame until READY. */
}
```

This reloads a complete document without relinking the host; it is not
component-level hot module replacement. JS state is lost. Restore explicit
checkpoints and reacquire the view, subscriptions and document ID.
The call accepts a runner that is `RUNNING` or `FAILED`; it returns false
while the runner is suspended or still running a trial bundle.
No pending file leaves the running view alone. Watch the status and
update result even on failure. While a trial runs, only the newest staged
edit waits for the next reload. The [watch test](../../examples/embed-sdk/test-watch.py)
and [running host](../../examples/embed-sdk/test-store.c) exercise this workflow.

### Host compatibility and probation

To opt in, call `tilefinch_app_update_policy(cfg.context, 3, 5000)` after
opening the store but **before** creating the runner. Check that it returns
true. Now add `--contract 3` to `--watch`, `--stage` or `--bundle` to match
that host. The last policy argument is the probation period in milliseconds
(0–3,600,000). Here it requires five seconds of healthy foreground steps
**after** readiness and the first complete paint. The ID is an
application-defined 32-bit number, not the SDK version. Omit the flag for
legacy TFB1 bundles, which remain accepted. By default no versioned
bundles are accepted and confirmation is immediate. During probation,
the trial can display and handle input, but saving a checkpoint is refused.
A fault or interrupted boot rolls back. After confirmation, recovery from a
later fault is the host's responsibility. Cap restart attempts in the host.

### Custom storage and memory

Instead of a directory, pass an exclusive `TilefinchAppStore` to
`tilefinch_app_store_open`. Set its `struct_size` to exactly
`sizeof(TilefinchAppStore)` and supply every callback; otherwise the call
returns NULL. The host supplies four logical records (pending,
trial, active, state). Implement durable atomic moves and state replacement,
for example with two flash banks and an atomic selector. Calls are
synchronous and must not reenter the SDK. Return MISSING only for an absent record;
UNSYNCED means a mutation committed but durability is unknown. The host
must stage updates atomically too. No page storage callbacks are used.

| Callback | Contract |
| --- | --- |
| `acquire`, `release` | Take exclusive access when the store is opened (NULL if refused) and give it up when the context is destroyed. |
| `read` | With a null buffer and zero capacity, report the record's size. A data read that follows must fill exactly that many bytes. |
| `move`, `discard` | Atomically replace the destination record with the source, or remove a record. |
| `replace_state` | Atomically replace the whole checkpoint record. |

For an arena-backed ledger, call `tilefinch_context_set_allocator` before
the first allocation and before creating any view; after either it returns
false. The callback must support allocation, resizing with
preservation on failure, and free on zero, and return blocks aligned for
`max_align_t`. Its storage outlives the context.
The configured budget still applies. Independent worker pools, externally
reserved bytes and host control structures do not use this callback.
This adapter does not make the entire SDK a bare-metal port.
See the [slot and reload test](../../examples/embed-sdk/test-store.c).

## Bundle and host contract

- List one relative path per line, including `index.html`. The optional
  [`@keyboard` entry](INPUT.md#panel-controls) adds an SDK script. Blank lines
  and lines starting with `#` are ignored. Use ASCII letters, numbers,
  dots, hyphens, underscores and tildes, with forward slashes between
  components. No symlinks, empty components, dot or parent components.
  [Supported extensions](../../embed/tilefinch-pack.py) select MIME types;
  inclusion doesn't guarantee a particular codec or optional module.
- Up to 256 files, 254 bytes per relative path, 16 MiB total source
  bytes. These are packaging ceilings. Normal document, script, image
  and other quotas still apply at runtime. Generated data is immutable
  host storage, not an additional heap allocation. The engine charges
  transfers, parsing, decoded resources and JavaScript to its budget.
  If providing a table directly, keep the array, absolute paths (starting
  with /), MIME strings and bytes alive and unchanged through context
  destruction. The config itself is copied. `TilefinchAppConfig` follows
  the [size rule](../LIBTILEFINCH.md#structure-sizes); `TilefinchAppAsset`
  is a fixed record that never grows.
- The entry is served at `https://app.invalid/`. GET and HEAD use exact,
  case-sensitive asset paths after normal URL resolution. Query and fragment
  don't select different files. No fallback to external HTTP, custom HTTP
  drivers or replay. User links are deferred: poll for `TILEFINCH_EVENT_LINK`,
  copy the URL if needed, answer the request with false to stay in the app
  and handle any approved destination separately. This is not a general
  navigation veto or an OS sandbox. Use only trusted content. Never derive
  host file names or native privileges from URLs. Isolate persistent
  profiles by app; every bundle uses the same synthetic origin.
- Set `report` and `user` on a copy of the config for opt-in diagnostics.
  The callback runs synchronously on the owner thread for the context;
  copy needed text, don't reenter or block. Missing paths omit the query,
  blocked requests use a fixed reason. Console output, uncaught errors and
  unhandled promise rejections can contain private text. A console report
  holds up to 16 arguments and 511 bytes, with placeholders for objects
  and long strings. A rejection that the page cancels with
  `preventDefault()` in an `unhandledrejection` listener is not reported.
  Treat diagnostics as incomplete, untrusted and local.
- Reports are rate limited per context, in two classes. Logs and warnings
  get `TILEFINCH_APP_LOG_BURST` reports at once, then one more for each
  `TILEFINCH_APP_LOG_REFILL_MS` of stepped time. Errors, uncaught
  exceptions, unhandled rejections and asset failures have their own
  allowance, `TILEFINCH_APP_ERROR_BURST` and `TILEFINCH_APP_ERROR_REFILL_MS`,
  so logging can't use it up. Errors are never silenced for good: the
  allowance refills while the host steps. After skipped reports, the next
  report that gets through follows one report of the same class (a warning
  or an error) that gives the number skipped. A page that throws in a fast
  timer can't flood the host.
- The standard SDK includes this module with the bridge. Compact builds
  can enable `TILEFINCH_LIBRARY_BRIDGE` explicitly. Neither the PSP frontend
  nor ordinary browser views opt in to application mode.
