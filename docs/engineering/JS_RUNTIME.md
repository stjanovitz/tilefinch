# JavaScript runtime

This page is for engineers changing the JavaScript runtime: the realms a page
can own, the task scheduler and page clock, the input events pages receive,
how platform objects and DOM nodes keep their identity, computed-style
retention, and the representations the vendored engine adds. The rules are
summarized in [Architecture](../ARCHITECTURE.md#javascript); this page holds
the mechanism. Script admission and source memory are in
[Script memory](SCRIPT_MEMORY.md), and the engine's carried changes are listed
in [Vendored QuickJS](../../third_party/quickjs/README.md).

## Bootstrap

The committed bootstrap bytecode is stripped of source text, line tables, and
local-variable names, which QuickJS would otherwise copy into every realm's
heap, and of the variable tables of functions whose locals no closure
captures; the generated manifest and the regeneration rule are in
[src/bootstrap/README.md](../../src/bootstrap/README.md#regenerating).
`TILEFINCH_TRACE_JS_STARTUP=1` prints the heap each module's evaluation
retained, by QuickJS category, so growth is attributed before the footprint
guard test trips.

## Realms

### Shared workers

`SharedWorker` exists so feature detection sees a current browser, and every
construction throws a `NotSupportedError` `DOMException` before allocating
anything. Some sites read a missing `window.SharedWorker` as an old browser
and load much larger legacy bundles; sites that really use shared workers
catch the throw and take their fallback, as in browsers without it. The shell
is defined eagerly in `compat.js`, not behind the lazy Worker group, so a page
that only probes the constructor does not pay for that group. Like the
platform, the interface is exposed to windows only.

### Dedicated workers

A Web Worker is concurrency in the page's programming model, not in the
engine: `postMessage` crosses a structured-clone boundary into another
context, and the worker's turn runs when the single event loop reaches its
task. Its global inherits from `DedicatedWorkerGlobalScope.prototype`; names
it does not define resolve, read-only, through a fallback to the owner's
platform implementations, so each realm stays small instead of instantiating
the platform again. Values a worker API returns are created in the worker's
realm, so `instanceof` and brand checks hold there. IndexedDB is the
owner's implementation behind an `IDBFactory` of the worker's own, which
builds every value and key its connections read (cursor keys, `getKey`,
`getAllKeys`, the key `add` and `put` return) with the worker's
constructors. In the worker, the owner's IndexedDB objects are instances
of the worker's `IDBRequest`, `IDBDatabase` and the other IndexedDB
interfaces. Only the Worker module makes such a factory, from the
constructors it captured when it made the realm, through the bootstrap's
private share (platform.js passes on the maker the IndexedDB module hands
it); `new IDBFactory()` takes no constructors, and the Worker module never
reads the page's `indexedDB.constructor`. A page that replaced `indexedDB`
before the module loaded gives workers its own. The worker's termination
drops the factory's record of its constructors, so its realm can be freed.
Key checks and ordering use brand checks that hold across
realms (the `Date` and `ArrayBuffer` getters and `ArrayBuffer.isView`, with
an `instanceof` fast path for the owner's own objects), so a worker's
`Date`, binary and array keys are valid and sort as the page's do. An
`IDBKeyRange` made through the worker's `IDBKeyRange` returns its bounds in
the worker's realm once the worker has read `indexedDB`; before that, they
are the owner's objects.

### Loaded child documents

A fetched frame has its own document and layout. When scripts are allowed,
they run in a child runtime (`SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME`). The parent
paints an opaque snapshot at the iframe's box rather than laying out the
child's DOM. A mutation marks the snapshot dirty. The owner refreshes it
on a tick and retries if allocation fails. Trusted input in a child
activates that realm and every ancestor before dispatch. A frame
whose element has no box in its parent's complete layout (`display:none`, on
it or an ancestor) is laid out at its default size, so its script sees the
same viewport, but no pixels are drawn; the owner tick draws it once the
element has a box. A child realm returns its allocator's cached free blocks to
the page after its bootstrap and again once its document has loaded, and, like
every realm, allocates its mutation journal only at its first connected
mutation.

The parent tracks source attempts separately from the child's effective
URL. Redirects change the URL used by the child, not the source the parent
already requested. A failed request also counts as an attempt: changing
an error label must not trigger the same request on the next DOM scan.
Assigning `src` again, even to the same value, permits a new load. Removing
the element clears the old attempt. Any HTTP answer with a document, error
pages included, loads the frame and sends `load`.

Page memory decides how many frames run. The first four start unasked. A
further one must find `NAVIGATION_FRAME_ADMISSION_BYTES` free for itself and
for each frame still on its way, and `NAVIGATION_FRAME_LIMIT` stops a runaway
page. Frames near the visible part of the page go first. One that finds no
room waits without an event, and discovery reconsiders one per turn, even if
the parent has not changed.

A document the page makes itself loads through the same owner, without a
request: `srcdoc` and `data:` text from the attributes, and what script
gives: a `blob:`, a document written with `document.open()`, `write()` and
`close()`, or changes to the parent's copy of the frame's document. Script
queues these (`__tilefinchNavigateFrame`, a `ScriptFrameNavigation` per
frame, the last one winning), and frame discovery takes them. One commits per
turn. The same queue carries links and forms, POST included, whose target
names a frame, and a child's own navigation: its realm keeps that under
`SCRIPT_FRAME_SELF`, and the owner hands it to the element that holds the
frame. Frame navigations add no history entry. The parent's view of a frame's
`location` (assign, replace, reload, its parts) uses the queue too; of a frame
of another origin it can only set the address, not read it. A document from memory gets a
realm only if something in it can run. The blank
document stays the parent's copy alone until something is put into it. The
parent keeps its own copy of a document it made, for `contentDocument`; the
two are not joined afterwards, so what the frame's scripts change is not seen
through `contentDocument`, and the copy of a document with scripts is not
sent again when the parent changes it. A realm without an owning page
(`frames_owned` false) keeps the copy only.

Frame retirement distinguishes the document from its script runtime:

- Detach and failed document completion retire the subtree, discard
  outstanding responses and queued messages, and close the parent's
  WindowProxy. Replacement retires the old subtree without closing the
  replacement's proxy. The old snapshot lives in the parent image table:
  remove it there and remap the remaining image commands, including any
  borrowed by the render cache. A nested parent then needs a new snapshot.
  Replacing pixels in place also requires marking the outer frame for
  repaint: neither its image pointer nor its bounds need to change.
- When only a child runs out of script memory, its descendants retire but
  the child's document and presentation survive. When the page stops
  scripts, all loaded frames stay readable and unfinished loads retire;
  even completed responses must be discarded if nobody will take them.
- At a large-script prompt, a child can release its document and replay the
  response only if no script has completed. Otherwise it resumes in place
  so earlier scripts do not repeat their effects.

See [iframe lifecycle tests](HOST_TEST_MODES.md#iframe-lifecycle) for
focused checks of these transitions.

`postMessage` between documents sends the bounded structured-clone wire
that `frame-clone.js` encodes. The native senders are captured by
`platform.js` and deleted before author code (the `JS_RT_NATIVE_TRANSIENT`
rule under Interface snapshot), so a page can queue only what the encoder
produced. A child's `parent.postMessage` and `top.postMessage` go through
two more senders that `platform.js` defines; runtime creation captures and
deletes them with the host callbacks, and the child messaging set-up
(`script_runtime_configure_messaging`) lends them to its own snippet alone.
The receiver still treats the wire as untrusted: a message it
cannot decode fires `messageerror` (data `null`) at its window and is
dropped, and never fails the receiving document's turn.

### Same-origin frames and WindowProxy

An `<iframe>` that is not connected has no content navigable:
`contentWindow` and `contentDocument` are null until it is inserted. Every
connected `<iframe>` and `<frame>` is a child navigable, loaded or not:
`window.length`, `window[i]`, and `window[name]` answer the same WindowProxy
`contentWindow` returns, but a WindowProxy and its realm are created only
when read. This laziness applies to the parent's local frame API. A remote
document can still have a separate script runtime even if the parent
never reads its window or the element has no visible box.

A same-origin frame evaluates in a persistent QuickJS context whose global
`this` is the child WindowProxy, and QuickJS itself owns global and lexical
bindings, so no source-scanning or declaration-copying pass runs per
evaluation. The realm's own `eval` is the frame's `window.eval` for every
caller: in frame code `eval(source)` is a direct eval that sees the calling
function's bindings, and a parent's `contentWindow.eval(source)` is an
indirect eval in the frame realm under the frame's dynamic-code policy
(reading it prepares the realm's intrinsics).

The frame's global inherits the embedding page's global names from a native
object (`frame_realm_inherit_page_global` in
`src/js_runtime/js_runtime_host.c`), not a Proxy, so a name neither global
defines is unresolvable: reading it throws a `ReferenceError` and it is absent
from `in`. The WindowProxy reports the page window's names, as taken when
author code starts, as the frame's own (`Object.getOwnPropertyNames`,
descriptors); they are the page's objects, not per-frame copies. The installer
lives in `frames.js`, which `platform.js` calls with its private helpers and
deletes.

### Retirement

Frames and workers share one retirement boundary. A failed setup or
construction releases its quota slot; eviction or termination retires the
realm before releasing its native reference, so retained functions keep their
storage alive but cannot run, pending jobs are discarded during normal bounded
draining, settled fetches remove their abort listeners, and microtasks and
delayed import retries check that the worker is still active.

### Resource tiers

At realm creation, the browser chooses a capacity tier from the page Budget
and the initial script heap, excluding temporary bootstrap headroom. Both
thresholds must be met. A larger page with a small script heap keeps the
smaller tier. The tier sets ceilings, not reservations.

| Page / heap minimum | Targets per ResizeObserver | Pending reads per stream | Automatic read buffer | Stores per database |
|---|---:|---:|---:|---:|
| Default, including PSP | 128 | 64 | 256 KiB | 64 |
| 64 MiB / 32 MiB | 256 | 128 | 512 KiB | 128 |
| 128 MiB / 64 MiB | 512 | 256 | 1 MiB | 256 |

The total resize registration limit stays at 1,024 per realm. Growing a
store or observation list beyond its default count checks available heap.
Larger tiers also check headroom before allocating an automatic read buffer.
The IndexedDB byte limits and the amount of work per observer update do
not scale with the tier.

## Scheduler and page clock

*Timers* (`setTimeout` and `setInterval`, in pages and workers alike) run the
HTML timer algorithm, with a nesting level inherited from the scheduling
timer and the 4 ms clamp beyond the fifth level, for intervals and mixed
chains too. *Platform tasks* (promise-returning platform operations,
performance-observer delivery, worker and `MessagePort` messages) share the
bounded queue and quota but never enter the timer algorithm, so a page's
timer chain can neither delay browser bookkeeping nor be reset by it.
IndexedDB admits independent transactions without waiting for a blocked
scope. A reader cannot pass an older writer on the same store. Admitted
steps run in a FIFO of their own, each still its own task,
using one reserved timer, which a full table never refuses, so neither
the number of requests in flight nor a page that fills the table refuses a
request. When neither that timer nor a checkpoint continuation can be
armed, the queued steps run at once, in order, and a new request is
refused with `QuotaExceededError`, so no accepted request waits for a turn
that never comes.

The dynamic script queue is separate from timers. It allocates records in
blocks of eight as needed, up to 1,024 per realm. A script can enqueue another
script while it runs, so growing the queue must not move a live record.

Each runtime advance moves the timer and animation-frame clock by the real
time since the previous advance, at most one 16 ms tick, so a faster loop
cannot run timers early and a long frame lets them fall behind instead of
bunching. Frames still begin with the vblank wait even when page work is
runnable, because replacing it with a short yield starves the lower-priority
I/O threads on the device; that yield is only an opt-in validation setting
(boot key `page_task_yield=1`, read by `psp_loop_page_work_waiting` in
`src/psp_script_main.c`).

### Page scheduling and scrolling

The page's `scheduler.postTask` and `scheduler.yield` share the ordinary
timer quota. When a posted task is next, the scheduler chooses the most
urgent ready posted task, preferring continuations within a priority.
Delayed and aborted tasks cannot jump the queue. Ordinary timers, frames
and the browser's reserved slots keep their existing rules. This is not a
worker scheduler and does not expose dynamic priority controllers.

Viewport and element scrolling coalesce `scrollend` after a quiet interval.
Pages without listeners need no extra viewport timer. The document's event
bubbles; the corresponding visual viewport has its own event. If ordinary
timers fill the wheel, navigation keeps up to 64 refused traversal requests
in order and scrolling retains the latest deadline per target (up to 256
targets). Freeing capacity schedules work; it never runs page callbacks
inside a timer cancellation. Neither uses the reserved browser timers.

### Animation frames and visibility

Animation-frame callbacks run at most once per presented tick and skip
elapsed frames rather than replaying a backlog. Live views sample a shared
frame timestamp from the performance clock even when the frontend caps
elapsed timer advances. The unpaced interactive lab uses its scripted steps
for frame timestamps; deterministic replay uses the replay clock instead.

Native surfaces, the media
player, and suspend drive Page Visibility at a task checkpoint, preserving a
suspend/resume pair even when both edges arrive before JavaScript resumes.
Suspend releases native fullscreen immediately. Its notification, like
one caused by discovering a detached fullscreen target, takes a normal
task slot before the next visibility change. It cannot dismiss a newer
fullscreen activation. A user's explicit exit instead completes its event
and settles the page before returning to input.

### Message ports

A `MessagePort` delivers one message per task through the listener microtask
checkpoint and schedules the next only after that one finishes, which keeps an
endpoint's messages in order even when a listener posts back synchronously.
Author-dispatched events remain synchronous.

## Same-document and drawing APIs

The page's History API retains up to 64 same-document state snapshots per
realm. Native navigation owns the reachable positions and scroll offsets.
When those positions exceed the full history window, the live document
retains compact records on either side. A step across the boundary reuses
the incoming record for the outgoing position without allocating. These
records don't duplicate form drafts and retire with the page; tab snapshots
and cross-document history still use the ordinary window. Traversal is asynchronous,
and pushing from an older entry discards its forward entries. This is not a
second cross-document back/forward cache and does not persist page state.

Single-select controls with native nodes resolve both the live choice and
the reset default through the document module. JavaScript caches the result
with the option list for the current DOM and selection versions. An explicit
empty selection suppresses the default until reset.

Range geometry reads the current layout's retained text runs. The bridge
matches borrowed UTF-8 slices to the requested text node, converts UTF-16
boundaries and measures partial runs with the layout face. It returns at
most 256 rectangles from a walk of at most 512 nodes. This does not invent
rectangles for transformed or generated text without a source mapping.

Markup, rule text and selectors a script hands over are bounded by page
memory. One `innerHTML` write or `DOMParser` call, and one constructed or
edited style sheet, always takes 256 KiB, and up to 1 MiB while the page has
room for what it makes. A selector list for `querySelector()`, `matches()`
or `closest()` takes 64 KiB. Past a bound the old content stays, the rules
that do not fit are left out, and a query finds nothing.

`OffscreenCanvas` provides main-realm 2D drawing using a detached canvas,
the existing canvas and bitmap quotas, origin checks, and PNG encoder.
It supports drawing to another canvas, bitmap snapshots, and PNG export,
not worker transfer, WebGL or transferring control of an HTML canvas.

## Finishing a host event

For a synchronous dispatch, release the callback arguments before
`js_runtime_complete_event` runs the bounded microtask checkpoint and refreshes
the mutated document. A nested dispatch leaves jobs to the outer JavaScript
stack. A listener's return value alone cannot authorize a native default:
the checkpoint and refresh must also succeed. Input, frame messages and
media reports share this sequence, but a media report does not need a
diagnostic snapshot. Timer and network batches retain their own checkpoints.

For top-level input and media, `navigation_complete_dispatch` retires an
unrefreshable document, or assesses memory once and settles any required
layout before applying script scroll against the new bounds. A recovered
static page is not permission to replay the event. A child activation
instead publishes the child's presentation before delivering its messages.

## Input events

Page input events describe the press the user made, in browser order, and are
all trusted. `src/bootstrap/scheduler.js` builds these sequences;
`src/controller.c` orders them around the native defaults.

- **X on a highlighted element** is the Enter key of a TV or console browser:
  `keydown` and `keypress` (key `Enter`, keyCode 13) at the focused element,
  then the keyboard-style `click` (a `PointerEvent` with `pointerId` -1, an
  empty `pointerType` and `detail` 0, no coordinates), then `keyup` after the
  press's defaults such as a form's `submit`. A cancelled `keydown` or
  `keypress` cancels the activation. A highlighted element that cannot take
  focus receives the click, and the keys go to the body rather than to a field
  focused earlier.
- **Enter in a text field** (Start, or the keyboard's Done on a form's only
  field) is the same press around implicit submission; outside a form it is
  the keys alone.
- **X with the analog cursor showing** is a mouse button instead:
  `pointerdown`/`mousedown` on the press and `pointerup`/`mouseup` on the
  release at the cursor (`pointerType` `mouse`), then the pointer's `click`
  with `detail` 1, and no key events.
- **On-screen keyboard text** arrives as a phone keyboard's does. The keyboard
  session's Done commits one composition: `keydown` (key `Unidentified`,
  keyCode 229), `compositionstart`, `beforeinput` (`insertCompositionText`,
  `isComposing`, not cancelable), `compositionupdate`, the change,
  `compositionend`, `input`, `keyup`. Done with the text unchanged fires
  nothing.
- **Desktop lab text** is a plain commit (keydown 229, `textInput`, cancelable
  `beforeinput` `insertText`, `input`, keyup). Backspace is its own key
  (keyCode 8, `deleteContentBackward`), and an SDK host also sends Delete
  (`deleteContentForward`); the keydown of either can cancel the deletion.

Typed text and deletions act on the field's selection, the one scripts read
and set, or at its caret; the keyboard session's Done replaces the whole value.
Each edit leaves the caret after the new text and fires a trusted
`selectionchange`, bubbling from an `input` or `textarea` and at the document
for contenteditable.

## Gamepad polling

Identical physical samples do not cross into QuickJS, and the Gamepad API's
button and axis objects are reused across polls; only the sequence
`getGamepads()` returns is fresh, as Web IDL requires
(`src/bootstrap/platform.js`).

## User activation

Trusted input opens a five-second transient window
(`SCRIPT_TRANSIENT_USER_ACTIVATION_MS`) and sets a sticky "has been active"
bit, both exposed through `navigator.userActivation`. Activation-gated native
operations (fullscreen, resuming game audio, page controls, starting
multiplayer) ask the realm whether the window is open, and fullscreen consumes
it. A script-initiated navigation snapshots the state when it is requested,
because the host may act on it a turn later; that snapshot, not the presence
of a referrer, is what request context and Fetch Metadata report as
user-activated.

## Blobs and blob: URLs

A `Blob` or `File` keeps its bytes in an `ArrayBuffer` of its realm, so the
realm's heap limit bounds them and the QuickJS pool charges them to the page
Budget; neither Blobs nor `URL.createObjectURL()` have a count or size cap of
their own. A Blob (or `slice()`) larger than the heap the realm can obtain
(`script_runtime_heap_obtainable`, after one collection) is refused with a
`RangeError` before anything is allocated, so the page gets an error it can
catch rather than an allocation refusal for the
[memory stop rule](SCRIPT_MEMORY.md#exhaustion) to judge. A blob: URL holds
its Blob, not a copy, until it is revoked or its realm is retired, so URLs a
page never revokes go with its document. A picture at a
blob: address (`img`, a CSS image) reads the live Blob when its load starts and
follows `img-src blob:`; the realm then holds the bytes for as long as an image
still shows that address, because a page revokes it once the picture has
loaded and the image table may have to decode it again. Reading one (`fetch`, XHR,
`FileReader`) copies into the same heap, and storage keeps its own quotas.
`text()` decodes in streamed 512 KiB pieces, so it reads any Blob the heap
holds. A blob: iframe document or Worker source is decoded in one
`TextDecoder` call, so each is limited to 1 MiB, and a Worker's source also
to the realm's per-script file limit (`maximum_script_file_bytes`).

## Web Crypto

`crypto.subtle` implements the secret-key algorithms: AES-GCM, AES-CBC and
AES-CTR (`encrypt`, `decrypt`, `wrapKey`, `unwrapKey`), HMAC with SHA-1,
SHA-256, SHA-384 or SHA-512 (`sign`, `verify`), PBKDF2 and HKDF
(`deriveBits`, `deriveKey`), and `importKey`, `exportKey` and `generateKey`
in the `raw` and `jwk` formats; `digest` covers the same four hashes. Other
algorithms (RSA, ECDSA, ECDH, Ed25519, X25519, AES-KW) and the `spki` and
`pkcs8` formats are refused with `NotSupportedError`. The primitives are
`src/web_crypto.c`, over the Mbed TLS that the PSP already links for TLS
(OpenSSL on the host); a host test runs the published vectors through both.

`digest` and `CryptoKey` (its constructor, which always throws) are
defined eagerly in `compat.js`. The other operations and `CryptoKey`'s
attributes are the lazy `subtle-crypto.js` module: the first read of
`crypto.subtle` loads it and adds them to `SubtleCrypto.prototype` and
`CryptoKey.prototype` before returning, so feature tests through
`crypto.subtle` see every operation, and a realm that never reads it holds
none of them. compat.js keeps the module's factory, and then the step the
factory returns that adds the members, until each completes, so a read that
runs out of memory part way leaves digest and the members already added,
and the next read adds the rest; a module that failed to load is not loaded
again. A key's secret is a native
object with no prototype or properties that only the key's private state
holds, so script can read the bytes only through `exportKey` on an
extractable key; the object's finalizer zeroes and frees them when the key
is collected. Workers and frames use their owner's implementation through
`Crypto` and `SubtleCrypto` objects of their own; a worker's results that
are `ArrayBuffer`s are copied into the worker's realm.

`structuredClone`, window and worker messages, and IndexedDB copy supported
`CryptoKey` objects without exporting the secret. The copy retains the
algorithm, permitted operations, and extractability of the original.
Between documents, key material travels separately from the message JSON
and is delivered only after origin and document-generation checks. Both
parts share the existing 64 KiB message limit. IndexedDB charges each
distinct key, Blob, File, or shared backing buffer once per record. It
checks backing-buffer bytes during cloning, before allocating a copy.

The operations run on the script thread, in slices of about 8 ms, each in
a task, so a long operation leaves input and the page's other tasks their
turns, and stops when the page's realm goes. Eight milliseconds is half of
the 16 ms a turn's tasks may take before input and presentation get theirs.
An operation belongs to the scope whose `SubtleCrypto` started it: the
page, a frame or a worker. One task runs one slice, from a reserved timer that
a full table never refuses (`scheduler.js`, through the private share
below Interface snapshot, so a page cannot take one), so a page that fills the
task table neither stalls an operation nor makes it finish in one task.
The scopes with pending work take those tasks in turn, and each scope's
running operations take its turns in turn, so a scope with many cannot
hold up another. A terminated or closed worker drops its operations
unsettled, as does a frame whose realm is replaced or evicted; a frame
whose document goes while its realm stays (the frame is removed or closed,
or a cross-origin document commits in it) rejects them with
`OperationError`. Either way they give up their turns and charges at once.
The stopped scope stays stopped: what code still holding its
`SubtleCrypto` asks for later rejects with `OperationError` at once. A
removed frame put back in the document, whose realm is then live again,
resumes its scope. A scope stopped before any script read
`crypto.subtle` (so none of its operations could be pending) is not
recorded; a removed frame's is, at the page's next frame change.

PBKDF2 runs in slices of its iterations (`tilefinch_web_pbkdf2_slice`),
the first in the call when no other derivation is pending. A scope runs at
most 16 derivations at once; further requests wait in order and start as
its derivations end.

The other operations (`digest`, AES, HMAC, HKDF) estimate their work before
starting (`tilefinch_web_job_plan`), in units of one SHA-256 byte: SHA-384,
SHA-512, AES-CBC and AES-CTR bytes count twice and AES-GCM bytes 11 times. The
weights come from emulated instruction counts, not device time. Work up to one
slice, 57,344 units (`TILEFINCH_WEB_CRYPTO_SLICE_WORK`), runs in the call.
More runs as a job (`tilefinch_web_job_run`): a native object holding copies
of its inputs and its output, which runs chunks of 4 KiB (1 KiB for AES-GCM,
and one output block for HKDF) until the slice's time is up, and hands its
output to an `ArrayBuffer` without a copy. A slice always runs one chunk, so a
job always advances. A job's output is byte for byte what the call gives.
These operations of a scope settle in the order they were asked for, failures
included: while one is pending, a later one, short or long, waits behind it,
and one job of the scope runs at a time; results already known when the job
ahead ends settle in that task. PBKDF2 derivations keep their own order. A job
sets up its cipher, hash or MAC contexts, which Mbed TLS takes from the C heap
outside the script budget, in its first slice and frees them as it ends, so
only running jobs, one per scope, hold any; a waiting job holds only its
record and input copies in the script heap, so the page's heap limit bounds
how many can wait. A GCM IV other than 12 bytes is hashed in the job's first
slice, in one call, as Mbed TLS takes the IV whole, so a very long IV overruns
the slice.

Messages, salts,
IVs and derived output are bounded at 1 MiB
(`TILEFINCH_WEB_CRYPTO_INPUT_LIMIT`), and PBKDF2's iterations times output
blocks at ten million (`TILEFINCH_WEB_CRYPTO_PBKDF2_WORK_LIMIT`). PBKDF2
checks both before allocating its output. The derivations of a page and all
its frames and workers, running and waiting, share one ceiling, as they
share one heap: each is charged its key, copied salt, output and progress
and 2 KiB for its promise, closures and records, against 3 MiB plus one 136-byte
state record and those 2 KiB, so the largest single request fits when
nothing else is pending, and at most about 1,400 derivations can be
pending. A request that would pass the ceiling
rejects with `OperationError` without displacing an admitted job; a
waiting derivation allocates nothing beyond its charge until it starts.
Each block of HKDF's output hashes `info` again (RFC 5869 section 2.3), so
255 blocks of a 1 MiB `info` would hash about 255 MiB. Its work is bounded
at 32 Mi units (`TILEFINCH_WEB_CRYPTO_HKDF_WORK_LIMIT`), checked before any
hashing: the bytes its hashes compress, counted
in whole blocks with padding and HMAC's key pads, SHA-384 and SHA-512 bytes
counting twice. That admits a full 255-block output for every hash with an
`info` of up to 65,454 bytes (SHA-512) and one block with an `info` of up
to about 16 MiB, past the 1 MiB input bound.
An operation over any of these limits is an
`OperationError`, and key data over 1 MiB a `DataError`.

## String ordering

`String.prototype.localeCompare` and `Intl.Collator` share one comparison,
`src/js_collation.c`: letters first, then accents, then case, with
punctuation and digits before letters. Every realm gets it in place of the
engine's code-point comparison, before author code runs. It approximates the
CLDR root order for Latin, Greek, Cyrillic, kana and common punctuation; other
scripts sort by code point, and no language has its own tailoring.
`numeric`, `sensitivity`, `caseFirst` and `ignorePunctuation` are honoured, as
are the `kn` and `kf` keys of a locale's `-u-` extension.

Relative-time formatting uses the number formatter for the numeric parts
and selects the unit and tense from compact locale patterns. Word
segmentation walks grapheme clusters and preserves UTF-16 offsets. It
recognizes mixed scripts, punctuation and numeric joins, but does not
use a dictionary to identify words in continuous text.

## Platform object identity

### Web IDL receiver checks

Web IDL makes every operation and attribute throw a `TypeError` for a
receiver that does not implement the interface, and pages (sign-in security
checks among them) call prototype members on `{}` to tell a browser's own
functions from patched ones. One check is not written per member. The engine
holds two object flags for this: after the eager bootstrap, and before any
page script, the host marks the prototype of every constructor on the global
as an interface prototype and each function among its members as an interface
member (`js_runtime_mark_platform_interfaces` in
`src/js_runtime/js_runtime_bootstrap.c`, QuickJS `JS_MarkPlatformInterfaces`).
Each interface prototype gets an interface id, and each member the id of the
interface it belongs to. Calling a marked member with a receiver that does not
have that interface's prototype on its prototype chain, or that is an
interface prototype itself, throws "Illegal invocation" before the member
runs, so `Node.prototype.appendChild.call(window)` fails as
`Node.prototype.appendChild.call({})` does, and a subclass's instances (a
custom element, a page's `EventTarget` class) pass. A frame's objects share
the page's interface objects, so they pass too. A member that several
interfaces share (the reflected attributes of the element interfaces, or a
member a lazy module's interface shares with an earlier one) belongs to the
nearest interface they all inherit from, or, when there is none, accepts any
receiver with an interface prototype on its chain. Calls from the
browser's own scripts keep that looser check, since their helpers call
members on other interfaces' objects. A node also inherits members its own
interface lacks from its native layer (a text node's layer holds
`Element.prototype.remove` and `tagName`, a `<meta>` element's the
`content` accessor of `HTMLTemplateElement`), and a nested `Worker` in a
worker inherits the page's `Worker` members from a prototype of its own.
The browser marks those objects as platform layers (QuickJS
`JS_MarkPlatformLayer`, from `nativeLayer` in `src/bootstrap/dom.js` and
`runtime_mark_nested_worker` in `src/js_runtime/js_runtime_bootstrap.c`). A
receiver that lacks the member's interface passes for that one call when a
platform layer on its prototype chain holds the member and the member was
on a layer when that layer was marked; the member's interface stays as it
is, so `Element.prototype.remove.call(Object.create(Node.prototype))`
fails before and after a text node's `remove()`. Page code cannot mark a
layer (the marker is deleted before any page script runs), so a page's
copy of a member onto its own prototype object fails as the plain object
does. The ids are 10 bits of the engine's per-object word and the layer
mark one more, leaving room for 16,383 simultaneous weak references to
one object. Acquiring another throws a `RangeError`; releasing a reference
makes its slot available again. Reaching the limit does not keep the
object's storage alive once its owners are gone. The same
pass gives each interface prototype its class string (`@@toStringTag`).

A promise-returning operation named in `runtime_promise_operations`
(`ReadableStream.prototype.cancel`, `Blob.prototype.text`, `fetch`,
`HTMLMediaElement.prototype.play` and about 80 more) returns a promise
rejected with that TypeError instead of throwing it (QuickJS
`JS_SetPromiseOperation`), and for it an undefined or null receiver fails the
check too, since the global object implements none of their interfaces; an
async function there is checked as well. What stays as the bootstrap wrote
it: the `on*` handler attributes of Window, Document and the element
interfaces, which share their accessors and answer as `[LegacyLenientThis]`
does; and a value iterator's `keys`, `values` and `entries`. The check accepts an object that merely inherits from the member's interface prototype (`Object.create(Node.prototype)`) or from a platform layer, and a Proxy; the members' own
private checks still apply there.

### Web IDL required arguments

Web IDL also makes an operation or constructor called with fewer arguments
than it requires throw a `TypeError`, and bot checks call
`document.createElement()` or `postMessage()` with none to see whether it
does. One table names the operations and constructors that check
(`runtime_required_arguments` in `src/js_runtime/js_runtime_bootstrap.c`, about
150 of the most used, from `atob` to the 2D canvas drawing calls). The same
pass that marks the interfaces hands each named function to QuickJS
`JS_SetRequiredArguments`, which keeps its `length` as the count; a call with
fewer arguments throws Chrome's message ("Failed to execute 'createElement'
on 'Document': 1 argument required, but only 0 present.") after the receiver
check and before the function runs. Web IDL defines `length` as that count,
so a listed function's parameter list must match the standard
(`tilefinch-web-platform-conformance-tests` checks both). A row names
receivers rather than interfaces where the element wrappers' shared
native-node members sit above an interface prototype (`HTMLDivElement`
reaches them), and a lazy module's rows are resolved when it loads.
A promise-returning operation in `runtime_promise_operations` rejects with
that TypeError instead (`fetch()`, `crypto.subtle.digest()`,
`customElements.whenDefined()`, `document.fonts.load()`).
Unlisted operations accept missing arguments as `undefined`; workers and
the inline style declaration are not covered yet.

A lazy module's interfaces and members are marked when it loads, and only
what the module itself defined: before it runs, the host snapshots the
global's constructors and the functions on the marked prototypes
(`JS_SnapshotPlatformInterfaces`), and afterwards marks only what is new
(`js_runtime_platform_window_open` and `_close`). A page's class on the global,
or a method or native a page put on an interface
(`NodeList.prototype.each = Array.prototype.map`), was there before and stays
as it is, however it was compiled: a large ES module and restored bytecode
keep no source text, so a function's form says nothing about its owner. A
module whose interfaces a factory builds after it loads (the CSSOM rules) has
its ensure native run that step in the same window.

### Interface snapshot

When a realm's start-up script ends, `js_runtime_snapshot_interfaces`
(`src/js_runtime/js_runtime_bootstrap.c`) has the engine mark the interfaces
as they are: every class prototype, every function the global object
holds with its prototype and their methods, and the namespace objects
`Math`, `JSON`, `Reflect`, `Atomics`, `Intl`, `WebAssembly`, `CSS` and
`console` with the constructors they hold and those constructors'
prototypes. A namespace a lazy module publishes (`Intl`) is marked when that
module loads, read as the browser's own binding of the name
(`JS_GetBrowserGlobalProperty`); a page's object under one of those names
(`console = logger`, or an `Intl` the page bound before the module loaded)
is the page's and stays unmarked. Marking sets one bit per object
and allocates nothing. From then on:

- The first change page code makes to a marked object first copies that
  object's own properties and prototype to a private twin. The page keeps
  using the object it changed, so its patches and polyfills keep working.
- Browser code continues its lookups in the twin: property reads and method
  calls, the iteration protocol behind `for…of`, spread and destructuring,
  inherited setters and read-only checks, `in`, `for…in` and own-property
  reflection.
- A change browser code makes later (a lazy module adding members) reaches
  the object and its twin, and a function it publishes is marked too. What
  the page has changed since is the exception: the page keeps what it
  made, and the browser's change is made in the twin alone
  (`js_snap_page_changed`). That covers a member the page changed, added or
  deleted (where the twin holds an accessor, the browser's assignment calls
  it on the object), the prototype the page replaced, and new members and
  a new prototype of an object the page made non-extensible (sealed or
  frozen): the twin keeps the browser's own extensibility. So a module that
  replaces its own forwarding member does not take a page's wrapper of it
  away, and a member or an object the page made read-only does not refuse
  the module. A change is applied to the object only after the object's
  own checks pass, so a refused one leaves both views as they were: a
  refused change is never followed into the twin. A prototype change is
  refused when it would close a cycle in the page's chain or in the chain
  browser code walks, which continues from twins.
- A lazy placeholder passes a read on to the module's member in the
  browser's view, for the same reason. An assignment through it is made as
  that member answers it, in the view of the code that assigned: the
  browser's accessor there is called with the original receiver, and
  otherwise the value is defined on the receiver, as an assignment over a
  writable data member defines it. The member is read in the browser's
  view: a prototype's twin, or for a global the browser's own binding. A
  page's assignment through a placeholder, as its first touch or with a
  receiver it chose (`setter.call(Object.prototype, f)`), is therefore the
  page's change alone, and a page's wrapper of the placeholder that calls
  it back ends there, with the snapshot off too: while an assignment
  through a placeholder calls a setter, one that comes back to it takes the
  member as a writable data property.

The global bindings follow the same rule. A global variable that holds an
object when the snapshot is taken (`Map`, `String`, `Math`, `document`,
`fetch`), or that the bootstrap defines later, is pinned. When page code
first names a pinned global, assigns it, declares it (`var`, `function`,
`let`, `class`), redefines it or deletes it, the page gets a variable
reference of its own with the same value, and the reference every bootstrap
function already holds stays the browser's. So `new Map()` or
`globalThis.Map` inside the bootstrap is the browser's `Map` whatever the
page put under that name, and the page's own functions see the page's. A
bootstrap function that names a global which is not a variable yet (a
class a lazy module defines on first use) waits on a reference no page
function shares, and that reference becomes the variable when the
bootstrap defines it. An accessor global the browser defined (a lazy
placeholder, a named frame or element id) is kept the same way when page
code redefines or deletes it: browser code that names it, or reads it from
the global object, still reaches the browser's accessor, so a lazy module
still loads for the browser's closures and they build the browser's
objects. A page's assignment through such an accessor runs its setter and
rebinds nothing.

A browser change to a global the page has changed since is made in the
browser's view alone, as for a member (`js_snap_global_page_changed`): the
page keeps a binding it replaced, redefined or wrapped, a name it deleted
stays deleted, and the browser's closures get the new binding. That covers
a module load removing its placeholders and binding its names. A global
the page only named, or set back to the same value, is unchanged, and a
browser change to it reaches both views. A page's setter is never handed
the browser's value, and the page's binding is never copied into the
browser's view. Between a removal and the next binding the name is unbound
in the browser's view (it reads `undefined`), whatever the page's binding
holds. Only a removal unbinds a name: a shared global the browser sets to
`undefined` stays shared, and the browser's next binding of it reaches
both views. A lazy module still cannot load on a global object the page made
non-extensible, as without the snapshot: the names of its that the page
left alone are removed and cannot be added back.

Three kinds of global stay shared window state, read live by both:
accessor globals the page defined, variables the page created, and
variables that held a primitive or nothing at the snapshot (`name`, a
handler slot set to `null`). Own-property reflection on the global object,
and `in` on it, are always live: they report the page's bindings, also for
a name the browser's view has unbound.

So a browser definition over a global the page created first stays shared,
not pinned, and a page's later change to that name reaches browser code
that reads it. A lazy module that hands its eager consumer a factory on
the global (`geometry.js` defines `__tilefinchCreateLayoutlessGeometry`,
which `dom.js` reads and deletes) is safe only while no page code can run
between the module's definition and the consumer's read. Such a feature
therefore has no placeholder row in `lazy_bootstrap_properties` (a page
read would load the module when the page chose) and no page-visible ensure
native: its row in `runtime_entry_natives` is `JS_RT_NATIVE_TRANSIENT`, the
consumer captures the native while the bootstrap runs, `hardening.js`
deletes it before page script, and the consumer reads and deletes the
factory in the statement after the native returns. A lazy module that
publishes functions for eager code to call later does it through the hook
publisher `hardening.js` hands each load (`claimHooks`), either as a
reserved global getter or, for the traversal module's NodeIterator hooks,
straight to the eager module's setter that `hardening.js` captured, never
through a setter or name a page can reach first. A native the bootstrap
captures and deletes is `JS_RT_NATIVE_TRANSIENT`: deleting a frozen one
fails silently and leaves it page-callable.

Helpers that only browser code may call (the reserved timer slots, the
cancel that reaches every timer, the crypto-scope stop) are never globals.
They live in `dom.js`'s private share (`domShared`): `cssom.js` receives it
from a one-shot call, `frames.js` from `platform.js`, and `scheduler.js` and
`compat.js` read it and fill those helpers. Runtime creation then takes the
share off the global with the trusted-event marker
(`runtime_capture_trusted_hooks`) and holds it: `motion.js`'s load sees it
on the global for its evaluation only, and the Worker installer receives it
as an argument. Tests in host and validation realms reach it as
`__tilefinchTestDomShared`.

A browser script that runs after the snapshot declares nothing at its top
level (`var`, `function`, `let`, `const`, `class`): the engine refuses it.
Lazy modules and host snippets are a single function expression or call
and publish through `globalThis`.

Browser code is bytecode read with `JS_READ_OBJ_PLATFORM_METHODS`, the
host-only source fallback for it, a worker realm's platform initializer,
and the script snippets the host compiles for its own use (frame
messaging, media updates, viewport resize). Code compiled at run time for
the page (`eval`, `new Function`, an event handler attribute) is page code.
Whose code is running is decided by the nearest frame: a bytecode frame by
its function, a host native installed through `js_rt_install_native` as
browser code (behind the JS profiler's trampoline too), and an engine
native by its caller, so `array.map(f)` called
by the bootstrap reads `constructor` and `Symbol.species` from the twin and
the same native called by the page reads the page's. Loading a module on
first use is bracketed as browser work (`JS_EnterBrowserCode`) even when a
page's read started it; the bracket holds with no frame below it too (a
host native behind the profiler's trampoline called as a promise
handler). Host code that runs outside any script is browser
code; a host instrument that must read or replace what the page sees asks
for the page's view with `JS_SetEmbedderPageView`, and a native a host test
may replace is left to the page with `JS_LeaveGlobalToPage`.

A promise job runs with no frame below it, so what it does outside the
functions it calls (resolving the promise a reaction settles with the
handler's result, the rest of an await's resumption) acts for the code the
job runs for, not for the host that drains the queue
(`js_snap_enter_job`). An await resumes as its async function (as the
code that asked, should the function have no code of its own left). Any
other
job is the page's when its handler, or a thenable's `then`, is page code or
when page code asked for it (called `then`, or resolved the promise with a
thenable), and the browser's only when both are the browser's. In the same
way, what an async function or async generator does outside its frame
after a segment runs (setting up an await, settling its promise, resolving
a request) acts for that function, whoever called it. So a page's patch of
`Promise.prototype.then` (zone.js) is called as often as it is without the
snapshot, also for a page async function an event listener or a timer
calls, and the browser's own promise chains and async functions (the page
calling `ReadableStream.prototype.pipeTo`), and the host's promise work
outside any script, read the browser's view. With the snapshot off none of
this is recorded: a queued job carries no view, and only the one byte in
each pending reaction record remains.

Twins and the page's own variable references are page heap, charged like
any other object, and a refused one fails the page's write or declaration
with an ordinary out-of-memory exception. A page that changes no interface
pays one bit test per object in a property read or write, and about 40
bytes for each pinned global it names.

A function the page supplies does not stand in for a platform member
either. When browser code reads `element.remove`, `this.getAttribute` or an
internal method and finds a function the page put on that element, or
defined in its own subclass (a custom element overriding `focus`), the
lookup continues to the member the browser defined further up the
prototype chain. The page's own call of the same name gets the page's
function. This applies only where the browser defines the name: a method an
interface lacks (`connectedCallback`, `handleEvent`) is the page's, and so
are `toString`, `valueOf`, `then` and the other names only ECMAScript's
prototypes define.

What the snapshot does not cover:

- data properties of plain objects the global object holds (`document`,
  `navigator`) and of elements: a page's changes to those are the page's
  state;
- a non-function value a page defines over a platform accessor on one
  object (`Object.defineProperty(element, 'id', {value: 'x'})`);
- values a page hands to the browser (objects with getters, proxies);
- a non-function value a page steers a bootstrap function into writing
  on a platform interface (see below).

A change browser code makes to a marked object is normally the browser's
own. One kind is not: a bootstrap function that writes a property the page
named on an object the page led it to. Bootstrap code therefore follows
these rules:

- module set-up writes on objects and names the bootstrap chose;
- a function that takes the page's names writes only on an object the
  browser just made or owns per instance (a structured clone, an event, a
  `ValidityState`, the storage, dataset and form proxies), or on a frame's
  scope or a worker's global through their proxies, never on an interface;
- IndexedDB injects a generated key along the store's key path through own
  properties only, as the specification does, so a path such as
  `__proto__.name` cannot reach `Object.prototype`.

To hold that class as a whole, a change browser code makes to an ECMAScript
prototype (`Object.prototype`, `Array.prototype`, an iterator prototype)
counts as the browser's own only while a module loads, made by the module's
own code, or when the host makes it outside any script. Browser code that page
code called during the load (a page accessor or patched method the module
reached) does not count: author frames between it and the load's bracket make
its change a steered one (`js_snap_author_in_view`). Any other is copied on
like a page's and stays out of the browser's view: the bootstrap has no late
changes of its own to make there. Platform interfaces are not held to this,
because the bootstrap completes some of them late (an event interface's
prototype on its first event, the shared layer prototypes, a shadow root's),
so a bootstrap function steered into writing a page's name on one of those
would still change the browser's view, so none may do that.

Two rules follow from the console and EventTarget being interfaces:

- The browser's own warnings go to the browser's `console.warn`, not to a
  page's replacement of it; host tests read them through
  `__tilefinchTestConsoleSink(level, ...values)`, which host and validation
  realms hand everything the console receives.
- A Worker, a script-made document (XML included) and its nodes, and a
  detached container define no `addEventListener` or
  `removeEventListener` of their own: they inherit
  `EventTarget.prototype`'s, as in other browsers, so a page's patch of
  those methods sees each of the page's calls because the page calls the
  patched method itself.

The snapshot is engine code, so a change to it changes the engine ID and
ships only with a PGO profile retrained on that engine (see Build below).

Host and validation realms have one seam for tests that must inject a
fault into the browser's script or count its work, which a page's patch can
no longer do: `__tilefinchTestBrowserPatch(target, key, value)` makes the
change as the browser's own and makes the function it is given browser
code. Shipping builds compile it out.

`boot.cfg`'s `interface_snapshot=0` (through
`TILEFINCH_JS_INTERFACE_SNAPSHOT`) and
`ScriptRuntimeOptions.interface_snapshot_disabled` build realms without it,
for comparing the two on one binary and for host tests that inject a fault
by replacing a built-in. `tilefinch-quickjs-interface-snapshot-tests` covers
the engine mechanism and `tilefinch-interface-snapshot-tests` the real
bootstrap.

### WeakMap cycles and namespace mirrors

A WeakMap entry is an ephemeron: the collector keeps its value only while
both the map and the key are reachable without it (the
`weak-map-ephemerons` engine layer). A value that refers back to its key,
directly or through another WeakMap, therefore no longer keeps the key alive.
Collection scans a live map's values whose keys it has not yet reached last,
after everything else, and repeats until no further key becomes live; a value
whose key stays unreached is let go, and its entry is deleted at the next
collection. A chain whose keys are reached only through earlier values (a
linked list kept in WeakMap values and built by prepending) would make one
key live per repeat, each revisiting every deferred value. After eight
repeats, the collector indexes deferred records across all maps by key
address. It walks a fixed-width address path for each newly live key,
plus any entries sharing that key; it does not probe each map per key.
The index borrows deferred records' hash and backward links, uses no
allocation, and restores those links before finalization. The short
rounds avoid building it for ordinary collections. Host tests count key
walks and restoration work, including many maps and duplicate keys.

Bootstrap state that refers back to its owner still lives in a private field
on the owner where the owner is a bootstrap class: Event and its subclasses
(the target and path, an ErrorEvent's error, a MessageEvent's data, a
PopStateEvent's state), Attr and NamedNodeMap caches, generic EventTarget
listener tables, IDBRequest, an Animation and its effect and an `Intl` polyfill
formatter's bound `format`. A field costs one property slot and is freed by
ordinary cycle collection as soon as the group is unreachable, where an
entry costs a map record and a weak reference and its key's structure is
released only at the collection after. Namespace mirrors use a WeakMap:
`setAttributeNS`, and `setAttribute` on a non-HTML element, record the
attribute's namespace, prefix and qualified name as written in a WeakMap
keyed by the element, because the native attribute is written through by
qualified name alone and keeps no namespace or prefix. Each record names its
element; the record and the element are freed together once nothing else
reaches the element.

## XML in scripts

`DOMParser` accepts bounded XML 1.0 in `text/xml`, `application/xml`, and
`application/xhtml+xml`. The detached document keeps element and attribute case,
namespace bindings, and text, comment, CDATA, and processing-instruction nodes.
An external doctype ID is recorded as metadata only. No DTD is fetched, and
internal subsets and custom entities are unsupported.

Malformed or structurally oversized XML returns a `parsererror` document. The
source is limited to 256 Ki UTF-16 code units, with at most 256 nested elements,
4,096 nodes, 128 top-level nodes, 128 attributes on one element, and 8,192
attributes in total. An oversized source throws before parsing. The separate
native SVG path still uses the rendering DOM.

## DOM handle table

A connected node keeps its slot while its wrapper lives or while something
else names its handle: a listener or other event state, a native pin or
record, or a handle-keyed bootstrap table. Once nothing does, an owner turn
releases the slot, and the node's next access takes a new one. A dead wrapper
can be remade, unless it carries an expando or is a WeakMap key: each
collection holds those of connected nodes, so script reaches that state
through the element. Nothing is held between collections.

The sizes are defined, with their per-slot cost, beside
`SCRIPT_DOM_HANDLE_SLOT_INITIAL_TOP_LEVEL` in `internal/include/tilefinch/js_runtime.h`.
A top-level document's table starts at 1,024 slots and a child frame's at 64,
and the table doubles when every slot is live. The strict profile stops at
8,192 slots. The realistic profile grows whenever the Budget allows up to
16,352 slots, then in 4,096-slot steps that are each admitted only while the
page keeps the script presentation reserve free, up to the index's hard bound
of 65,504. Below 8,192 a full table grows at once, so no page collects garbage
for handles earlier than it would with a table of that size; from 8,192 dead
wrappers are reclaimed first and only a table that is genuinely live grows.
Growth is Budget-admitted like any page allocation, and a refusal is the same
clean `RangeError` a full table reports.

## Computed-style retention

The native reader serializes values from `ComputedStyle` fields, never from
authored text,
so `inherit`, `var()`, relative units, and `!important` are settled first;
geometry properties are used values against the real containing block, and
where the cascade keeps less than CSS allows, the serialization is exact for
what is kept, which is also what is painted. A checked-in dump of every
registered property across a fixture page
(`tests/fixtures/computed-style-dump.*`) turns any change into a reviewable
diff.

Resolved styles are retained between reads and between entries into
JavaScript, keyed on `ComputedStyleInputs` (`src/js_runtime_internal.h`).
Script's own DOM writes drop only the subtrees they can restyle; every other
change that can alter a cascade (native DOM writes, parser input, stylesheet
and viewport changes, the colour scheme, container geometry, the fullscreen
element) moves the host style generation (`document_style_generation()`) or a
keyed input, which empties the cache. Removed nodes are evicted, so a
destroyed node's address cannot answer for a new one. Used sizes are never
retained. A used-geometry read (width, height, padding) keeps only what it
needs of each ancestor, whether it is a containing block and its horizontal
padding, in geometry records beside the cache; a connected mutation, a
forced layout build or the end of the task releases them.

A read flushes the layout only when its answer can depend on it. A property
the cascade alone answers (the style-only rows of the registry, but
`transform`) and a custom property skip the flush when the page has no
container queries. On a page that has them, such a read first resolves on
trial: the cascade runs through the retained styles while the stylesheet's
count of container consultations (`style_container_consults()`) is watched,
and every cache on the way re-counts the consultations behind what it holds
(a retained style carries whether it, or an ancestor it inherits from,
consulted a container; `var()` lookups and the font chain of registered
lengths carry the same flag). An answer that consulted no container query or
unit is the same before and after the flush and is returned without it;
otherwise the read flushes and resolves again, and nothing resolved after
the consultation is retained. While the transition watcher waits for the
before-change styles a flush gives it, the read flushes and notifies it, so
write, read, write starts a transition on such a page.
`TILEFINCH_TRACE_CONTAINER_TRIAL` counts the outcomes, and set to `verify`
checks every accepted read against the flushed one
([diagnostic switches](../DIAGNOSTIC_SWITCHES.md)).

A `var()` expansion is bounded in nesting and in substitutions. A value cut
at either bound depends on where in an enclosing expansion its lookup stood,
so it answers that lookup alone: it is kept in neither the `var()` table,
the lease, nor the font chain.

Each of these caches has a checker in host builds
(`src/cache_verify.h`, `TILEFINCH_TRACE_INVALIDATION_VERIFY`): a retained
style, a memo hit, a read answered from the geometry records, a `var()`
value from the lease and a font-chain style are each computed again from
the sheet with no cache and compared, together with whether the fresh
computation consulted a container or read a custom property the cached
value does not record. A new cache on this path gets a checker and a
planted miss in `tests/suites/browser_engine_cache_verify.inc` with it.

## Engine representations

### Arenas and the QuickJS pool

QuickJS carves every object of up to 504 bytes (objects, shapes, property
arrays, strings, closures, var refs) from its own 4 KiB arenas
(`JS_MALLOC_ARENA_SIZE` and `JS_MALLOC_MAX_SMALL_SIZE` in
`third_party/quickjs/quickjs.c`), whose 8-byte block header is also the
reference count and GC tag. The QuickJS pool (`budget_quickjs_pool_*`,
`internal/include/tilefinch/budget_quickjs.h`) charges only those arenas and the
engine's larger blocks to the Budget as `BUDGET_CATEGORY_JAVASCRIPT`, so a
per-object allocator change belongs in the engine's arena code, not in the
pool.

### Lazy functions

An inner function of a page script or module whose source is at least 128
bytes gets no bytecode when its script compiles; its body is compiled on first
call. The validating preparser follows the real parser's token decisions and
early-error rules, so a script with a syntax error anywhere is still rejected
before any of it runs, and it records which enclosing variables the body may
capture. Anything it does not model falls back to the full parser, and a
first-call compile whose captures disagree with that record fails loudly
rather than reading the wrong binding.

### Compact arrays

A dense `Array` built only from one-character Latin-1 strings, bytes, or
signed 16-bit integers is stored packed in a string-shaped backing store, one
or two bytes per element instead of a boxed value, which keeps a decoder's or
bytecode interpreter's working arrays inside a PSP script heap. The
representation is invisible to the language, and its invariants are the ones
every packed representation here must keep:

- the backing store belongs to the array alone: anything that would hand it
  to JavaScript (`join('')`) returns a copy, and mutation is copy-on-write
  whenever the store is shared or interned;
- a value the representation cannot hold widens it in place or converts the
  array to boxed elements, checked first against the device-profile array
  ceiling, since packed storage admits up to eight times more elements under
  the same byte cap;
- re-packing is only an optimization, and a refused allocation leaves the
  boxed array and the append untouched.

### Build

The PSP image is optimized for size, except QuickJS, which is built at `-O2`
because the larger engine is faster on the device despite the instruction
cache (`cmake/TilefinchDependencies.cmake`). The engine code pages seldom run
(rarely used built-ins, the regexp compiler, `libunicode.c`) stays at `-Os`;
[the engine README](../../third_party/quickjs/README.md#code-compiled-for-size)
lists it. Release builds add
profile-guided optimization with loop unrolling turned off
(`-fno-unroll-loops`): `-fprofile-use` unrolls every loop, including those in
functions the training never ran, which costs far more `.text` than its
small gain is worth. Peeling and the other profile-driven passes stay on.
Training, the fingerprint that refuses a stale profile, the check that
refuses a profile trained from another checkout path, and the release choice
are in
[Release process](../RELEASE_PROCESS.md) and
[Validation records](VALIDATION_RECORDS.md#engine-profile-collection-pgo-under-ppsspp).
