# Bounded streaming navigation

Top-level navigation consumes a transport-independent response stream. It
feeds Lexbor incrementally, pauses for parser-blocking scripts, discovers
resources, and may publish a provisional viewport before EOF. Buffered entry
points are compatibility wrappers around the same candidate-load machinery.

## Public lifecycle

`NavigationLoad` is the cooperative boundary:

- `navigation_load_begin_url()` and `navigation_load_begin_request()` create
  an opaque candidate;
- `navigation_load_pump()` advances bounded transport, parser, resource,
  script, style, and layout work;
- `navigation_load_finish()` adopts a completely prepared candidate;
- cancel and destroy retire every unfinished continuation.

Blocking convenience functions pump this same object to a terminal result;
they do not implement a second navigation path.

Promotion replaces the resolved viewport, page, resource cache and load
accounting. History, preferences, callbacks and the refresh guard stay with
the live session. A callback can change the next load's policy during
preparation without the staged page overwriting that decision.

## Delayed work

Choose the owner of delayed work by what invalidates it:

| Work | Check before delivery |
| --- | --- |
| Navigation request | The request generation is still current and not cancelled. |
| Native prompt | Check the view turn as well as the document. Switching between Basic, Reader and normal view changes the actionable tree. A refused switch rolls back without invalidating the prompt. |
| [Child document](JS_RUNTIME.md#loaded-child-documents) | Distinguish a new source assignment from a redirect or a rescan. A reused frame slot does not identify the previous document. |
| Committed controls, queued activation, or a frame message carrying a key | The same page instance still owns the DOM. Also check the specific control, focus serial, or child frame lifecycle. |
| Find, remembered Basic positions, and deferred Reader or media recovery | Use the committed document ID. Recheck the layout for Find, the history entry for Basic, and the content or node for recovery. |
| Deferred images | Resolve the page's weak node handles before inspecting sources. A live node can still have a new source. |
| Personalized feed or account action | Check the login and channel selection, including when a completed feed waits for Refresh. |

Starting a request does not replace the incumbent. Conversely, publishing
a replacement DOM can reuse a request generation, and a history traversal
can restore a history identifier. Neither is a page instance identifier.
Frontends use `browser_engine_page_generation()` for the request and
`browser_engine_document_id()` for the committed DOM. If a media action
also needs the entry URL, `browser_engine_document_entry()` returns the
matching ID and copies that URL together. IDs are local to one engine.

The core owns Basic view defaults, heavy-page notice order, last-page
checkpoint policy, and provider focus and track selection
(`browser_policy.h`, `browser_heavy_notice.h`). Frontends supply per-browser
state, settings, a clock and storage paths. They present offers, handle input
and schedule device work. Fragment and script history changes can update the
recovery record without invalidating media or focus.

## Same-page updates

Presentation changes and reversible native edits keep the old layout until
the replacement render state fits. Publish viewport changes and reset pending
work only after acceptance.

An author mutation, by contrast, may already have freed text borrowed by
the old display list. Never restore that list on failure. A destructive
rebuild carries a bounded checkpoint of scrolled containers through its
memory retry, including a retry without scripts. Only surviving boxes
receive offsets, clamped to their new extents.

## Streaming bounds

- The decoded inbound parser buffer is capped at 64 KiB; ordinary delivery
  uses smaller chunks.
- Fetches that buffer the whole response use a separate allocation.
  It grows from 2 to 3 MiB before reaching 4 MiB, so a response just
  over 2 MiB leaves more room for page work. The response byte limit
  and parser buffer are unchanged.
- Transactional navigation does not retain a second complete top-level HTML
  body. Capture mode tees chunks directly to the private trace writer.
- Pump quotas bound callbacks, bytes, and elapsed time delivered to the
  browser thread.
- Replay can split identical bytes at arbitrary UTF-8, token, raw-text, table,
  and script boundaries and inject stalls, cancellation, or truncation.
- Progressive checkpoints are byte/time coalesced; the parser does not trigger
  layout per token.
- `DOMContentLoaded`, `load`, and final history adoption occur only after EOF
  and successful finalization.
- `load` follows `DOMContentLoaded` once the near images, frames, style sheets
  and scripts the page asked for have settled, at the latest after
  `SCRIPT_LOAD_EVENT_WAIT_MS`. Lazy and distant resources never hold it.

## Transactional replacement

The default mode keeps the incumbent DOM, runtime, controller, layout, tiles,
URL, and history active while the candidate is fallible. Candidate resource,
script, stylesheet, layout, and frame state is separately owned. Final commit
only moves already-prepared state and cannot allocate.

Cancellation, transport failure, parser rejection, script failure, resource
failure, or allocation refusal therefore leaves the incumbent page usable and
returns candidate ownership to the budget.

## Explicit low-memory replacement

`NAVIGATION_REPLACEMENT_LOW_MEMORY` is an opt-in peak-memory tradeoff, never a
profile default. It applies only to a streamed URL replacing a live page.

A bounded incumbent with a small author-script state may complete transport
first, freeze an already-provisioned RGB565 frame, retire its DOM/runtime, and
then build the candidate. Larger or more complex incumbents fall back to the
transactional path. The candidate body remains subject to the ordinary
document byte ceiling.

Before retirement the normal rollback guarantee applies. After retirement,
the old DOM cannot be reconstructed: URL, title, scroll, history, presentation
metadata, and the frozen frame remain, and a preallocated failure/retry state
is shown. Retry starts a fresh load from that retained navigation record.

Telemetry distinguishes this deliberate `rollback=unavailable` condition and
records bytes released by incumbent retirement.

## Parser, scripts, and resources

Inline and same-origin classic parser-blocking scripts execute when their
closing element is parsed, after blocking stylesheets available at that point.
They see the prefix DOM but not later elements. Deferred, asynchronous, and
module work enters the bounded final lifecycle.

`document.write()` follows HTML and Chromium.

**From a script the parser is running** (including that script's microtasks
and the handlers it dispatches), `write()` feeds the parser at the insertion
point. The parser stops right after each `</script>` and runs the script
between Lexbor calls, so written markup continues the input just after that
end tag:

- a written inline script runs inside the `write()` call;
- a written parser-blocking external script runs after the writing script
  returns and before any markup written after it, which waits (at most
  256 KiB of it; beyond that `write()` throws `RangeError`);
- a `write()` nested more than 21 deep is ignored (Chromium's limit), and a
  written script shares its writer's watchdog deadline;
- written scripts pass the same CSP, content-blocker, admission and
  circuit-breaker checks as the response's own. When one trips the breaker
  or a parser refusal, the writing script finishes first (later written
  scripts in it are skipped) and the page's JavaScript stops once it returns.

**Without an insertion point**, `write()` handles the two cases that matter on
real pages:

- a write from an external classic script (asynchronous, deferred or
  script-inserted `src`, as ad loaders are) or a module script, or from a
  microtask they queue, is ignored: HTML's ignore-destructive-writes
  counter, kept in the DOM bridge while such a script runs;
- any other write (a timer, an event handler, a callback) after the
  document is parsed opens it, which replaces the page: the body's children
  are removed and the written markup takes their place. The head, its styles
  and the listeners are kept. The opened document takes every later write,
  from any script, until `document.close()`; the next write after that opens
  it again;
- written markup is parsed in a microtask (or at `close()`), and its scripts
  run once all of it is in the page. They count as the parser's, so a
  policy's `'strict-dynamic'` does not trust them. A written `<body>` tag
  gives its attributes to the page's body;
- a frame's document is written as a whole and handed to the frame (see
  [Loaded child documents](JS_RUNTIME.md#loaded-child-documents));
- a timer's or handler's write while the document is still parsing is
  appended to the body, where Chromium would stop the parse and blank the
  page.

The parser progressively resolves:

- the first valid base URL and viewport declaration;
- response and document referrer policy;
- linked stylesheets and scripts;
- responsive image sources and immediately visible images;
- preload candidates which fit the bounded scheduler policy.

Stylesheets and eligible scripts are fetched as soon as their URLs become
known. Immediate CSS, parser-blocking scripts, and visible images outrank
speculation. Unsupported or lower-value preloads remain ordinary later
resource work.

Style work for a parser-blocking script does not run inside the pump that
feeds its end tag. The parser stops just before the end tag of an open
parser-blocking script whose realm or sheet is not ready, then prepares both
over the following pumps, each bounded by the parser's time quota
(`src/navigation/style_prepare.inc`):

1. It creates the script realm.
2. It polls the render-blocking style preloads; it never waits on them.
3. It builds the sheet. An external sheet of 16 KB or more is parsed in
   slices that stop at rule boundaries.

The end tag is then fed, and the checkpoint reuses the sheet by fingerprint.
A streaming preview with a stale sheet starts the same preparation. Anything
unexpected abandons the preparation, and the checkpoint builds the sheet
itself. `blocking-stylesheets ... prepared=` (lab) and `style-prepare=` (PSP
validation log) count preparations, abandoned ones, pumps, and the longest
step.

Stylesheet suffixes preserve compiler/index state when the input order remains
valid. The blocking sheet records up to 512 sources (`<style>` and
`<link rel=stylesheet>`); while they are an unchanged prefix of the document's
sources, a checkpoint appends only the sources that follow, so a page with a
`<style>` block before each of its many scripts compiles each block once. A
checkpoint suffix of more than 64 sources rebuilds the sheet, and a prepared
one appends in runs of 64. Past 512 sources, every checkpoint whose sources
changed rebuilds the sheet. `@font-face` discovery occurs during the CSS
parse. Preview layout is skipped when the parsed prefix cannot affect visible
pixels, and otherwise limits work to the viewport-relevant region before
authoritative layout.

A laid-out preview paints only when its first screen would not be blank
until images arrive:

- it paints when the first screen shows text or a decoded image;
- it also paints when the first screen holds an unfilled image slot of at
  least 16 CSS px a side together with other visible non-background paint,
  and visible text is laid out below the screen (an image header above the
  first text);
- otherwise the preview is dropped and the next attempt waits for more of
  the document. The PSP compositor also declines a first preview that
  rasters to one colour, and a declined slots-only preview backs off the
  same way.

A live preview rasterizes the inline SVGs on its first screen that need no
network (up to 128 KiB of pixels) into the stream's own image table and
paints again. The committed page's images share those rasters: an inline
`<svg>` whose serialized markup matches one takes a reference to its pixels,
so each such SVG is rasterized once per load. Each image table holds its own
reference, so the stream dropping its previews after commit, or a cancelled
load, frees nothing the other still shows. The PSP validation log reports
`tilefinch-preview-svg:` per preview pass and
`tilefinch-commit-svg: ... preview-shared=` for the commit.

When a painted preview's current screen shows no text or decoded image but
the preview holds some further down, the provisional viewport carries a
reading hint, and the PSP app shows **PREVIEW READY  R TO READ** in the
loading toast. The browser thread sets that toast in its own UI and, under
the presentation fence, in the supervisor's copy; the supervisor never reads
the engine. The hint ends for that load at the first screen that shows
content (a rasterized logo included), at the first page press, at
cancellation, and when the load ends. The job records when it was shown and
cleared (validation `reading-hint=`).

## Provisional layouts

A page can be published with a provisional layout: the screens at the
reader's position are laid out, and the rest is a placeholder that idle work
fills. A reader of one place below the cut (a same-page `#fragment` or a Find
match) lays the page out only through that target: the build has no limit
until the target's box (or its nearest ancestor's) is recorded, then stops
three screens below it.

The target counts as laid out only when its box was recorded before the cut
and its screen ends above the cut and above any container the cut may have
moved: a flex row, table, inline-level or transformed box, a box with a
descendant pinned to its bottom, or an inexact multicolumn, column flex,
grid or first-rows table cut. Anything else completes the layout. Find takes
a match from a provisional index only when every match before it is proven
too, guides the build by the next DOM text that holds the term, and completes
the layout to wrap or to show that there is no match. A page with a script
realm is always completed.

## Resumable finalization

Final parse/style/layout remains transactional but is not one unbroken browser
thread call. `LayoutBuildJob` owns all partial output and advances explicit
phases under a time/unit quota. Its inputs are immutable for the job lifetime,
and its completed display list is byte-equivalent to the synchronous layout
entry point.

Quota overruns are diagnostics; they never authorize publication of a partial
page. Failure or cancellation destroys the job and keeps the incumbent.

## Telemetry

Navigation metrics include:

- received bytes/chunks and peak inbound buffering;
- transport, parser, stylesheet, script, resource, and layout stages;
- parser pauses and preload activity;
- first DOM, first eligible preview, first paint, and completion time;
- first content and first text: when a presented, fully rasterized screen at
  the reader's position first holds non-space text or a decoded image, and
  when it first holds text (first paint counts a blank frame too);
- partial layout/paint counts and skipped no-pixel previews;
- pump/yield counts, work units, maximum slice, and finalization time;
- cancellation, timeout, truncation, replacement mode, and rollback outcome.

Validation uses aggregate records. The navigation hot path does not perform
per-chunk Memory Stick logging.

## Correctness gates

The focused suite covers:

- buffered/streamed equivalence across token and UTF-8 splits;
- parser-blocking script visibility and stylesheet ordering;
- defer/module/async completion ordering;
- timeout, TLS, redirect, truncation, and cancellation followed by same-process
  recovery;
- cancellation before and after useful provisional DOM;
- allocation failure across parser callbacks, scripts, styles, resources,
  layout, paint, finalization, and commit;
- candidate teardown with zero owned bytes;
- low-memory replacement before and after incumbent retirement;
- response-keyed and strict replay under varied chunking and retained delays;
- full-scroll nonblank output and exact top-frame reconstruction.

The pinned Lexbor build includes a guarded partial-document destructor patch
because parser rollback must be correct even when the dependency has only
constructed part of its document.

## Deliberate limits

- Enormous documents whose final DOM/layout exceed the content budget are
  rejected even though their response body can be streamed.
- `document.write()` without an insertion point replaces the body's children
  rather than opening a new document and parser (see
  [Parser, scripts, and resources](#parser-scripts-and-resources)).
- Live-site challenge clearance is not part of navigation.
- Desktop replay timing is not PSP network or CPU timing.

Run the retained private streaming corpus with:

```sh
./benchmarks/run-streaming-corpus.sh \
  build-preset-release \
  /path/to/private/streaming-corpus \
  /tmp/tilefinch-streaming-corpus
```
