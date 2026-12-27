# Host services and storage

This page is for developers writing a host for
[libtilefinch](../LIBTILEFINCH.md). It covers contexts, requests the page
makes of the host, the optional HTTP and storage drivers, storage
directories and profile files. A host with one view and the built-in
defaults can skip to [native requests](#native-requests).

## Contexts and multiple views

For one view with default services, leave `config.context` unset. Otherwise:

1. Call `tilefinch_context_create` per independent owner with a content memory ceiling and
   optional `TilefinchHostServices`. This table is copied; keep callback data
   alive until context destruction. Clock and log callbacks must be safe on
   workers. Script dialogs must return synchronously. To place the
   context's allocations in your own arena, call
   `tilefinch_context_set_allocator` now, before any view exists; see
   [custom storage and memory](APPLICATION.md#custom-storage-and-memory).
2. Set `config.context` before creating each view. Up to two views can be
   live per context. Alternate steps on the same thread. Each has its own page, JavaScript
   state and history. Sessions are isolated by default. They share one budget **instead of** receiving
   `memory_bytes` each. Use `tilefinch_context_memory` to read current and
   peak content bytes; these exclude fixed control blocks and the host UI.
3. Check creation even for the second view: if it fails, keep using the first.
   Destroy the views in either order, then destroy the context.

Use explicit contexts (allocated dynamically) or one
standalone view, never both. Each context has its own services, budget,
profiles and connection cache. All calls across contexts must be
serialized on one owner thread, without calling back into the library from
a host callback. On a wake, service the views of the signaled context.
Network users share one bounded curl allocation pool;
each participating budget must reserve the full pool. This can cause a
request to be refused even when the peer has spare budget. Replay still
requires exclusive use across all views.

Workers can call `tilefinch_wake` and, in SDKs with the optional
[application bridge](BRIDGE.md), `tilefinch_bridge_complete`.
[Stream workers](BRIDGE.md#ordered-streams) can also call
`tilefinch_stream_ready` or `tilefinch_stream_complete`. For example, an
asynchronous HTTP driver can capture `tilefinch_context_waker(context)`
on the owner thread after creating the context, and pass that value to
its workers. Call `tilefinch_wake(waker)` after publishing data. The wake
callback must only post a coalesced event; don't wait for the owner thread.
An absent callback or a retired handle returns false, even if another
context has reused the same slot. Destruction waits for an in-flight signal.
Join workers before unloading the library. Poll-only hosts still work.

The optional WebAssembly interpreter charges each module, instance, execution
environment, and linear memory to its owning context's budget, so multiple
contexts can hold and run live WebAssembly instances simultaneously and destroy
in any order.

See [test-context.c](../../examples/embed-sdk/test-context.c) for an
executable example using just the installed interface.

## Native requests

On `TILEFINCH_CHANGE_DOCUMENT`, drop document-bound UI even if the location
did not change. On `TILEFINCH_CHANGE_REQUEST`, compare any open prompt's ID
with `tilefinch_view_pending_request` and dismiss it if it no longer matches.
The latter reports **offered** requests only and does not consume events.
If another activation reports `TILEFINCH_FAILURE_REQUEST_PENDING`, finish
the outstanding prompt first. Poll for it if you have not already done so.
If you have no UI for that request, answer it with `false` to decline.

Drain `tilefinch_view_poll_event` after stepping or dispatching input. ID zero
means a notice only. A view has at most one unanswered request. Keep its
originating view and opaque ID together; continue stepping while the user
decides. Answer once with `tilefinch_view_answer_request`. A late reply can
return false after cancellation or replacement; never retarget it to the
new document. Keep these configuration options off unless you implement them:

| Option | Host responsibility |
| --- | --- |
| `defer_links` | Answer true to follow the original user link, false to decline or handle elsewhere. Does not intercept script navigations or form bodies. |
| `defer_draft_loss` | Ask before losing edits. With `TILEFINCH_FEATURE_WINDOW_ACTIONS`, also ask when an interacted-with page cancels `beforeunload`. Accept to resume the held departure, decline to stay. The event contains no form text or page-supplied prompt. |
| `handle_new_windows` | Requires `TILEFINCH_FEATURE_WINDOW_ACTIONS`. Handle `TILEFINCH_EVENT_NEW_WINDOW` as a notice (ID zero). Open its HTTP(S) URL independently or ignore it. |
| `download_actions` | Select `TILEFINCH_DOWNLOAD_NETWORK`, `TILEFINCH_DOWNLOAD_GENERATED` or both. Zero keeps the original `handle_downloads` behavior (true selects both). Ask where to save. A suggested filename is not a path. |
| `handle_media` | Handle video/audio commands, including seek in seconds. After accepting, use the latest request ID with `tilefinch_view_player_state` for a page player. No built-in player or cookie export. |
| `handle_file_inputs` | For a live script-backed file control, return one user-selected basename, MIME type and up to 256 KiB with `tilefinch_view_answer_file`. Decline with the ordinary false answer. No automatic filesystem access. |
| `ask_large_scripts` | Present separate decisions for the main page and child frames. The answer lasts for that page load only. |

A page's scripts are weighed by an estimate of how long they take to start
on the PSP. A view whose script policy sets no per-turn time limit, as a
`desktop` view above `TILEFINCH_DEFAULT_MIB` does, uses a tenth of that
estimate. Other views keep the PSP estimate.

With `defer_draft_loss`, a successful navigation, local load, history or tab
call can mean “accepted for confirmation.” A link approval can produce a
second, distinct `TILEFINCH_EVENT_DRAFT_LOSS` ID. Don't issue the command a
second time: the SDK copies the resolved action or local content under the
view budget. It pauses page turns and edits while the question is open;
downloads still advance. Cancellation (including before polling) reports
`TILEFINCH_NAV_CANCELLED`. Even if resuming fails, the answer is consumed.
This policy does not suspend or replay JavaScript to handle synchronous
script dialogs.

For a native close attempt, call `tilefinch_view_should_confirm_close`
once with `defer_draft_loss` enabled. If true, pause stepping while you ask
the user. Resume on cancellation or destroy the view on approval. This
check can run page code. Destruction itself never prompts. The check covers
the active top-level document; it is not a veto over script redirects.

New-window notices require transient user activation in the top-level
document. One URL can wait at a time. No opener or scriptable window
handle is exposed for a new window: `window.open()` returns `null` for one.
The name of a frame of the page, or `_self`, loads there and makes no notice.
Blank windows, named-window reuse and cross-window messaging are not
implemented.

The host is responsible for permission UI and for validating destinations
before launching an external handler. File selection delivers a FileList
and input/change events to page code; it does not add a native multipart
uploader.

[Downloads and media](DOWNLOADS_AND_MEDIA.md) covers the download queue and
the media backend.

## Supplying HTTP and storage

Start with `TilefinchHostServices host = {.struct_size = sizeof(host)};`
in C, or zero-initialize the table and assign `host.struct_size = sizeof(host);`
in C++. Set `struct_size` the same way on any `TilefinchStorage` table.
Supply either or both services to `tilefinch_context_create`. All views of that context share the
drivers. The SDK copies the tables. Keep the object in `.context` alive
until context destruction. These callbacks run on the owner thread; do
not reenter Tilefinch. Omit both for the existing native defaults.
Trace replay needs its own context without either driver.

- **HTTP**: set `.http.open`, `.read` and `.close` together. Open one
  request hop, copying any request data you need after return. The host
  handles TLS, address restrictions, timeouts and content decoding. Don't
  follow redirects or add credentials. Tilefinch handles redirects, cookies,
  policy, streaming and cancellation. Return WAIT while pending, one HEADERS
  block (up to 32 KiB of field lines without a status line or final blank
  line), DATA in chunks up to the supplied capacity, then DONE only for a
  complete response. Report truncation as ERROR. Respect the supplied wait
  bound, including zero, and release the handle in close even after a
  cancellation. Keep pumping or signal the event loop when data arrives.
  Refusal never retries on the built-in client. To omit that client use
  `cmake --preset library-minimal -DTILEFINCH_LIBRARY_CURL=OFF`; the build
  still uses curl headers, but the SDK does not link libcurl. Check
  `TILEFINCH_FEATURE_BUILTIN_HTTP` at runtime.
- **Storage**: point `.storage` at a complete `TilefinchStorage` table
  backed by a private namespace per context. Implement offset reads,
  all-or-fail writes, atomic file replacement and directory enumeration.
  Directory IDs must be stable, nonzero and identical for aliases. Return
  MISSING only for confirmed absence, not I/O failure. Provide `free_space`
  to enable downloads. These operations are synchronous; keep them short.
  Tab and profile paths, site persistence, script cache and managed downloads
  use this namespace. A download path is then a host key, not necessarily
  an OS filename. A separate `read_asset` takes priority for bundled assets.

See [test-services.c](../../examples/embed-sdk/test-services.c) for a
single-hop driver and
[test-storage.c](../../examples/embed-sdk/test-storage.c) for in-memory
persistence and streamed downloads. Limit host-owned storage and transfer
buffers separately from the library's memory budget.

The HTTP driver is also how a host sets its own TLS rules; see
[TLS and the user agent](../LIBTILEFINCH.md#tls-and-the-user-agent).

## Bundled assets

For bundled HTML or fonts, set `TilefinchHostServices.read_asset` on the
context. The first call queries size; the second fills a budgeted buffer
of exactly that size. Refusals don't fall back to the host filesystem.
This callback does not replace storage or download I/O.

## Storage directories

For shared cookies, caches and origin storage, call
`tilefinch_context_set_profile` with `.shared = true` before creating any
views. Both must agree on desktop quotas and image deferral. Each view keeps
separate sessionStorage. Closing the last view ends sharing. No storage
directories are configured by default. Supply host-owned directories for
site data and/or the compiled-script cache; explicitly opt into persistence
per origin with `tilefinch_view_persist_site`. Script-cache writing also
requires `write_script_cache`. With an unshared context, a view can instead
set `TilefinchViewConfig.profile` to its own unshared storage settings
(copied on creation), or an empty profile to stay in memory. A null pointer
inherits the context settings. Keep storage directories private and stable:
create them up front, don't rename them or change the working directory,
and give each independent writer a different directory. Conflicting
directories, including aliases, are refused.

PSP application settings and boot-time storage setup are not part of the
installed SDK. Supply a `TilefinchProfile` before creating a view.

## Profile and session files

Open an empty profile with `tilefinch_view_open_profile(view, NULL)` or
load a previously saved file. This is per-view browser data, not a cookie
jar. Record visits and reading marks explicitly; setting preferences alone
doesn't record visits, change the current layout or write the profile.
Apply the preferred zoom separately. Save with `tilefinch_view_save_profile`.
Use a single writer per file and keep these private files outside page
content directories. Use `tilefinch_view_preferences` for portable
preferences.

[Snapshot tabs](NAVIGATION.md#snapshot-tabs) use a single session file.
Before creating tabs:

1. Call `tilefinch_view_session_target` with a `TILEFINCH_URL_CAPACITY`
   buffer. It validates the file or its backup without modifying either.
   Success with an empty URL means neither exists. On error, leave the
   files intact and skip autosave.
2. For a nonempty URL, load that page and wait for a successful navigation.
   Then call `tilefinch_view_restore_tabs` with the same path. Neither
   lookup nor restoration itself starts a network request.
3. Call `tilefinch_view_save_tabs` on a clean exit. Skip this after a
   cancelled or failed restore. A pending restore or mismatched active URL
   blocks saving over the session. Inactive tabs reload on selection; the
   new-tab badge is transient.

See [test-services.c](../../examples/embed-sdk/test-services.c) for the
installed-API round trips.
