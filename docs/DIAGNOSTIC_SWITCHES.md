# Diagnostic switches

Every `TILEFINCH_*` environment variable the engine reads, generated from
the `getenv` sites in `src/` and the vendored QuickJS (`third_party/quickjs`)
and checked by `tests/test_diagnostic_switches.py`,
which fails when a switch is read that this file does not list or listed
here but no longer read. Add a row when adding a switch.

"Device" says whether the read survives into a shipping PSP build
(`TILEFINCH_NO_TRACE` without `TILEFINCH_PSP_VALIDATION_LOG`). The test
rejects any value other than these:

- *lab binary*: every read is in a host lab executable the PSP browser EBOOT
  does not compile (`src/interactive_main.c`, `src/interactive/`,
  `src/trace_acquire_main.c` and the like; the test derives the EBOOT's files
  from its CMake source lists and checks this class both ways).
- *host*: compiled out of every PSP build.
- *host / PSP validation*: compiled out of shipping builds but kept in host
  and PSP validation builds (for example a read through
  `tilefinch_lab_getenv`, which the test checks is never marked *always*).
- *PSP validation only*: read only by a PSP validation build; host and
  shipping builds compile it out.
- *always*: a shipping build reads it too.
- *always, set by the PSP app*: a shipping read whose value the app exports.
  The PSP starts with an empty environment, and in a shipping build the app's
  `psp_apply_engine_env_knobs` exports only five switches:
  `TILEFINCH_JS_BOOT_WINDOW_KB`, `TILEFINCH_JS_GC_GROWTH_PCT`,
  `TILEFINCH_JS_LAZY_FUNCTIONS`, `TILEFINCH_JS_INTERFACE_SNAPSHOT` and
  `TILEFINCH_JS_ARRAY_CAP_KB`.

Every other *always* read finds its switch unset on the device, so its
default applies, but the code and its strings ship.

## Trace

| Switch | Sites | First site | Device | Purpose |
|---|---|---|---|---|
| `TILEFINCH_TRACE_CALLBACK_SOURCE` | 1 | `src/diagnostic_trace.h` | host | Capture the source context of the last uncaught frame callback error. |
| `TILEFINCH_TRACE_CENSUS` | 1 | `src/diagnostic_trace.h` | host | Site-census ledger on stdout: one `census-js` line per page script compile and top-level execution, plus `census-exception`, `census-rejection` and `census-csp-refusal` lines, `census-bytecode-lookup`/`-store`/`-drop` lines classifying every classic-script bytecode cache lookup, store attempt and dropped entry, and a `census-visit` line where a `--reload`, `reload` or `go` starts the next visit (tools/site-census). |
| `TILEFINCH_LAB_INIT_SCRIPT` | 1 | `src/diagnostic_trace.h` | host | Path of a lab script evaluated in each top-level page realm after the bootstrap and before author code (the site-census API probe, `tools/site-census/api-probe.js`). |
| `TILEFINCH_TRACE_CLIP` | 1 | `src/layout.c` | host | Layout clip tracing. |
| `TILEFINCH_TRACE_CONSOLE` | 1 | `src/diagnostic_trace.h` | host | Print page console output (first 64 messages). |
| `TILEFINCH_TRACE_COOKIE` | 1 | `src/diagnostic_trace.h` | host | Cookie store decisions; value `summary` omits URLs, byte counts, and cookie contents. |
| `TILEFINCH_TRACE_CURL_POOL` | 1 | `src/diagnostic_trace.h` | host | libcurl concurrent pool metrics. |
| `TILEFINCH_TRACE_DOM` | 1 | `src/interactive_main.c` | lab binary | Dump the DOM after the interactive lab tick loop. |
| `TILEFINCH_TRACE_DPU` | 1 | `src/diagnostic_trace.h` | host | Evaluate the DPU bootstrap diagnostic module. |
| `TILEFINCH_TRACE_EVAL_SOURCE` | 1 | `src/diagnostic_trace.h` | host | Install the eval-source tracing hook in the page. |
| `TILEFINCH_TRACE_EVAL_SOURCE_DIR` | 1 | `src/js_runtime/runtime_creation.inc` | host | Directory where the eval-source hook writes evaluated sources (16 max). |
| `TILEFINCH_TRACE_FACTORY_CACHE` | 1 | `src/diagnostic_trace.h` | host | Factory-cache measurement on stdout: `census-lazy-plan` (webpack planning time, or the bundle-record lookup that replaced it: `record=hit`, `miss`, `miss-changed` when a record for other bytes of the same length was hashed, or `none` when no record applies), `census-lazy-bundle` (per lazy bundle: SHA-256 prefix and its cost, syntax preflight, source store, registration compile), `census-lazy-factory` (per factory compile: bytes, time, serialized bytecode) and `census-lazy-factory-run` (bytecode after its first call and the function bodies that call compiled). Serializes every compiled factory, so it is a separate pass from timing runs (`tools/site-census/factory_cache.py`). |
| `TILEFINCH_TRACE_FINAL_DOM` | 1 | `src/interactive_main.c` | lab binary | Dump the DOM at the end of the interactive lab run. |
| `TILEFINCH_TRACE_FRAME_DOM` | 1 | `src/interactive_main.c` | lab binary | Dump each loaded child frame's DOM (with style, SVG sizing and control attributes) after the interactive lab tick loop. |
| `TILEFINCH_TRACE_FLEX_CLASS` | 1 | `src/layout.c` | host | Class name whose flex layout is traced. |
| `TILEFINCH_TRACE_FLEX_TRANSLATE` | 1 | `src/layout.c` | host | Flex translation tracing. |
| `TILEFINCH_TRACE_FRAME_CONTROLS` | 1 | `src/diagnostic_trace.h` | host | Frame control activation phases. |
| `TILEFINCH_TRACE_FRAME_MESSAGES` | 4 | `src/diagnostic_trace.h` | host | Cross-frame message queue events, plus one `frame-message-json` record per posted frame `postMessage`; a numeric value from 256 to 65,536 sets the record's character bound (default 2,048). Payloads can contain transient tokens: keep these logs out of Git and redact them before sharing. |
| `TILEFINCH_TRACE_FRAME_MESSAGE_DROPS` | 2 | `src/navigation/frames.inc` | host | Only dropped/rejected cross-frame messages. |
| `TILEFINCH_TRACE_GEOMETRY` | 1 | `src/js_runtime/host_primitives.inc` | host | Layout box geometry lookups from script. |
| `TILEFINCH_TRACE_GEOMETRY_PROOF` | 2 | `src/navigation/geometry_proof.inc` | host | Print each geometry read proof's outcome (`geometry-proof holds` or the refusal, with the journal's record count) and the first record a proof refused (`geometry-proof-record`). See [Style invalidation](engineering/STYLE_INVALIDATION.md#geometry-read-proofs). |
| `TILEFINCH_TRACE_IMAGES` | 1 | `src/diagnostic_trace.h` | host | Image resource events. |
| `TILEFINCH_TRACE_IMAGE_PROFILE` | 1 | `src/diagnostic_trace.h` | host | Image decode timing profile. |
| `TILEFINCH_TRACE_INTERACTION` | 1 | `src/interactive/diagnostics.inc` | lab binary | Interaction state probe in the interactive lab. |
| `TILEFINCH_TRACE_INVALIDATION_VERIFY` | 1 | `src/layout_reuse_verify.inc` | host | Resolve every computed style a build takes from retained state straight from the sheet again (reuse cache and retained matched-rule lists bypassed) and compare: reuse-cache hits (`from=cache`), misses resolved through retained matched-rule lists (`from=lists`), and pseudo-elements the cache remembers as generating nothing (`from=pseudo`). The bar is the page's cache (builds from the load commit on, and mutation-driven builds); differences in a streaming preview's cache count apart as `streaming=`. Each difference prints `invalidation-verify-diff from= phase=page|streaming node=<path> fields=<members>` (eight per period), and each build period prints `invalidation-verify checked= cache= lists= pseudo= mismatches= streaming=`. Resolves each served style twice: for proving equality, never for timing. Gated by `tilefinch-invalidation-verify-tests`; census replays pass it through from the environment. |
| `TILEFINCH_TRACE_JS_INTERRUPTS` | 1 | `src/diagnostic_trace.h` | host | QuickJS interrupt and cooperate decisions. |
| `TILEFINCH_TRACE_JS_PROPERTY_FAULTS` | 1 | `src/diagnostic_trace.h` | host | Bounded property tracing; numeric values trace all events, `absent` traces failed `in`, and `fault` traces null/undefined bases (property-fault-trace builds only). |
| `TILEFINCH_TRACE_JS_REJECT_STACK` | 1 | `src/budget.c` | host | Backtrace at each refused QuickJS pool request. |
| `TILEFINCH_TRACE_JS_ROOTS` | 2 | `src/diagnostic_trace.h` | lab binary | Script runtime root reports at frame failure and teardown. |
| `TILEFINCH_TRACE_JS_HEAP_DETAIL` | 2 | `src/interactive/commands.inc` | host | Heap composition census of a realm (`jsmem-census`, `jsmem-row ... kind=K v0=.. name="N"`, `jsmem-end`, stderr): allocator arenas vs large blocks, GC object types, every class (objects, property arrays, payload such as array elements, Map records, ArrayBuffer data), per script file (functions, bytecode, lazy stubs, line tables, own and shared source text, closures), instances per prototype (top 80, by constructor name), strings by size band, atoms, hashed shapes, pending jobs, `Function.prototype.toString` calls; the header has the Budget categories, pool totals, the last refused request and the script being compiled. Taken at the first safe point after the realm's allocator refuses a request (at most 6 per realm), at each high-water step and with each memory report. `gc` also collects after an OOM census and takes a second (`reason=...-aftergc`): what a forced GC would have freed. `compact` prints the bounded form of the PSP log (top 12 prototypes, a `kind=file-total` row plus the 8 largest scripts, no `tostring` row). Read with `tools/jsmem_report.py`. The environment switch is host-only; PSP validation builds compile the census (`CONFIG_TILEFINCH_HEAP_DETAIL`) for boot key `validation_js_heap_detail=1`, and shipping PSP builds never do. |
| `TILEFINCH_TRACE_JS_HEAP_DETAIL_RESOURCE` | 1 | `src/js_runtime/document_state.inc` | host | With `TILEFINCH_TRACE_JS_HEAP_DETAIL`, list the page's live Resource-category allocations of 4 KiB or more (`active-allocation`) at the first OOM census. |
| `TILEFINCH_TRACE_JS_HEAP_DETAIL_STEP_KB` | 1 | `src/js_runtime/document_state.inc` | host | High-water step of `TILEFINCH_TRACE_JS_HEAP_DETAIL`, in KiB (default 4096). |
| `TILEFINCH_TRACE_JS_STARTUP` | 1 | `src/diagnostic_trace.h` | host | Per-bootstrap-module timing and the per-module heap census. |
| `TILEFINCH_TRACE_LAYOUT` | 2 | `src/layout.c` | host | Layout tracing. |
| `TILEFINCH_TRACE_LAYOUT_CLASS` | 1 | `src/layout.c` | host | Class name whose layout is traced. |
| `TILEFINCH_TRACE_LAYOUT_PROFILE` | 1 | `src/layout.c` | host | Layout phase profile, including exclusive style/pseudo/intrinsic/margin/text/cooperation flow costs. |
| `TILEFINCH_TRACE_LAYOUT_SLICES` | 1 | `src/layout.c` | host | Resumable layout slice boundaries. |
| `TILEFINCH_TRACE_LAZY_SCRIPTS` | 1 | `src/diagnostic_trace.h` | host | Lazy webpack plan memory and factory events. |
| `TILEFINCH_TRACE_MODULE_ORDER` | 1 | `src/diagnostic_trace.h` | host | ES module load order. |
| `TILEFINCH_TRACE_MUTATION_JOURNAL` | 10 | `src/navigation/layout_reuse.inc` | host | Print each script mutation journal record (kind, element, attribute, exact changed-token count) as layout reuse invalidation consumes it, the resets and scoped `:has()` invalidation it caused, whether a build resumed the records an earlier build in the turn applied (`mutation-journal-resume`), each build's reuse-cache style hits and misses, and why a journal could not skip its relayout as hidden-only. |
| `TILEFINCH_TRACE_RELAYOUT_CENSUS` | 2 | `src/layout_reuse.c` | host | Print one line per relayout (the path it took: full, build, or which skip; its time; the element styles its build reused and resolved; reuse-cache resets; commands and height), and each growth of the layout reuse cache's style table. |
| `TILEFINCH_TRACE_MUTATION_POLICY` | 1 | `src/diagnostic_trace.h` | host | Mutation classification (resource rebuild, image scan) per DOM change. |
| `TILEFINCH_TRACE_NAVIGATION_REQUESTS` | 2 | `src/js_runtime/host_primitives.inc` | host | Script-initiated navigations. |
| `TILEFINCH_TRACE_NETWORK_RESPONSES` | 2 | `src/js_fetch_cors.c` | host | Page network responses (first 64 bytes). |
| `TILEFINCH_TRACE_PAINT` | 2 | `src/layout.c` | host | Paint tracing. |
| `TILEFINCH_TRACE_PREVIEW_LAYOUT` | 1 | `src/navigation/progressive_preview.inc` | host | Progressive preview layout attribution. |
| `TILEFINCH_TRACE_PROMISE_REJECTIONS` | 1 | `src/diagnostic_trace.h` | host | Unhandled promise rejections with counts. |
| `TILEFINCH_TRACE_PROVIDER` | 1 | `src/youtube_lite.c` | host | Video provider route timing. |
| `TILEFINCH_TRACE_PSEUDO_CLASS` | 1 | `src/layout.c` | host | Class name whose pseudo-element layout is traced. |
| `TILEFINCH_TRACE_RANGE_CLASS` | 1 | `src/layout.c` | host | Class name whose range layout is traced. |
| `TILEFINCH_TRACE_RAW_COOKIES` | 2 | `src/diagnostic_trace.h` | lab binary | Refused by trace acquisition; guards against capturing raw cookies. |
| `TILEFINCH_TRACE_REACT_ERROR` | 1 | `src/diagnostic_trace.h` | host | Inject a React error diagnostic into matching bundles. |
| `TILEFINCH_TRACE_JS_PROFILE` | 1 | `src/js_runtime/evaluation.inc` | host | Interrupt-time sampling profile of page script (self time by line, inclusive by function, both with the function's definition line `fn=` so anonymous functions stay apart; promise-job time by call site with its outermost frames and inclusive/self tables; per-function call counts in `PSP_BROWSER_JS_CALL_COUNTS=ON` builds); the lab's `profile [LABEL]` command prints and clears it. `tools/js_profile_report.py LABEL RUN...` joins runs per bootstrap function (use `TILEFINCH_DISABLE_BOOTSTRAP_BYTECODE=1` for bootstrap lines). On by default in PSP validation builds, reported at each input-script mark. While it runs, the `tilefinch-work` record also counts `js.native_calls` and the top `js.native.<name>` natives. |
| `TILEFINCH_JS_OPCODE_HISTOGRAM` | 1 | `src/work_vector.c` | host / PSP validation | After every `tilefinch-work` record, the page realm's cumulative per-opcode dispatch counts as `tilefinch-opcodes: label=L op=NAME count=N` lines, most frequent first (op-count engines, `PSP_BROWSER_JS_OP_COUNTS=ON`; other builds print nothing). Subtract consecutive labels for a window's opcode mix. |
| `TILEFINCH_JS_POOL_HISTOGRAM` | 1 | `src/work_vector.c` | host / PSP validation | After every `tilefinch-work` record, the page realm's QuickJS pool traffic per class as `tilefinch-js-pool: label=L class=C allocs=N fresh=N live=N live-requested=N live-capacity=N cached=N` (cumulative blocks handed out and fresh Budget allocations; `class=0` is the direct class), then one line with reserved and `js-malloc` totals and peaks. Classes 16-512 carry no traffic: QuickJS carves small objects from its own 4 KiB arenas, which reach the pool as the 4096 class. |
| `TILEFINCH_VALIDATION_JS_PROFILE` | 2 | `src/js_runtime/evaluation.inc` | PSP validation only | Set internally from `boot.cfg`'s `validation_js_profile` (default `1`); `0` disables the JS sampler and call wrappers for a same-binary device comparison. Confirm the `tilefinch-js-profiler` line reports `enabled=0 set-status=0` before trusting a profiler-off timing. |
| `TILEFINCH_SCRIPT_SPLIT` | 1 | `src/js_runtime/runtime_creation.inc` | host / PSP validation | The script split (`include/tilefinch/script_split.h`) is on by default in host and PSP validation builds. `0` turns it off; `1` keeps the timed bridge kinds but skips the per-poll frame sample (no page/bootstrap/native attribution). For measuring the split's own cost in one binary. On PSP validation builds, `boot.cfg`'s `validation_script_split=0\|1\|2` (default `2`) sets it, and a `tilefinch-script-split: mode=` line confirms a non-default mode. |
| `TILEFINCH_JS_PROFILE_RANKS` | 1 | `src/js_runtime/evaluation.inc` | host | Rows per profile table (up to 1024 on the host, 256 on the PSP) for a deeper look at a flat profile; PSP builds print 12. |
| `TILEFINCH_JS_PROFILE_OUTLIER_US` | 1 | `src/js_runtime/evaluation.inc` | host / PSP validation | With the profiler on, prints `tilefinch-js-outlier` (stack with definition locations, phase, site, promise-job identity and last timed native) for sample intervals at least this long. Matching `tilefinch-promise-job` records separate sampled, native, GC, cooperation and profiler time, with lazy-compilation counts/bytes; unframed time is part of sampled time. Intervals over 250 ms are reported as unassigned `long-gap-us`, not charged to a sampled frame. Root samples explicitly mark depth truncation. `tools/promise_job_report.py` joins records without double-counting nested work. Opt-in only; low thresholds can produce large private logs and increase profiling overhead. On PSP validation, `boot.cfg`'s `validation_js_outlier_us` sets it. |
| `TILEFINCH_DISABLE_FAST_DOM` | 1 | `src/js_dom_bindings.c` | host | Keep the script versions of the native node getters and methods (parentNode, parentElement, tagName, nodeType, getAttribute), for A/B timing and debugging. |
| `TILEFINCH_DISABLE_FAST_BASIC_HISTORY` | 1 | `src/browser_engine.c` | host | Complete Basic layout before publishing a cross-document history restoration. |
| `TILEFINCH_TRACE_REPLAY_DIAGNOSTICS` | 1 | `src/diagnostic_trace.h` | host | HTTP trace replay decisions (always on in validation builds). |
| `TILEFINCH_REPLAY_IGNORE_REQUEST_BODY` | 1 | `src/fetch/trace_replay.inc` | host / PSP validation | Lab replay matches recorded requests without their body length/hash, for POSTs that carry freshly minted tokens. On PSP validation builds, `boot.cfg`'s `trace_ignore_request_body=1` sets it. |
| `TILEFINCH_REPLAY_PUMP_US` | 1 | `src/fetch/trace_replay.inc` | host / PSP validation | Replay holds each response for its recorded `async-delay-pumps` times this many microseconds of wall time (plus at least one pump) instead of for that many scheduler pumps, so a loop change that pumps more often does not also make the recorded network answer sooner (A/B of frame pacing). Read when replay begins; `stage=replay-admit` records print the `release-us`. On PSP validation builds, `boot.cfg`'s `trace_replay_pump_us=N` sets it. |
| `TILEFINCH_REPLAY_VOLATILE_UUIDS` | 1 | `src/fetch/trace_replay.inc` | host / PSP validation | Lab replay treats client-minted UUIDs as volatile: a UUID-shaped query value matches any UUID (all other URL bytes still match exactly), and the served headers and body echo the live request's UUIDs in place of the recorded request's (paired by field from the URL and the retained `NNNN.request` body). For pages that key a streamed response to identifiers minted per send, such as chatgpt.com's `operationId`. Read when replay begins; decisions print as `HTTP replay volatile-uuid`. On PSP validation builds, `boot.cfg`'s `trace_volatile_uuids=1` sets it. |
| `TILEFINCH_TRACE_GC` | 1 | `src/diagnostic_trace.h` | host | One stderr line per JS collection (`tilefinch-gc n= cause= before= after= limit= threshold= us=`; cause 1 is the allocation threshold, 2 paced realloc-only array growth, 0 an explicit `JS_RunGC`), and a `tilefinch-gc-summary` per realm at destruction. Includes collections, per-advance/checkpoint maxima, starved collections, backoffs, GC time, heap limits and growth. Counts are deterministic in replay. |
| `TILEFINCH_TRACE_REQUEST_BODY` | 1 | `src/diagnostic_trace.h` | host | Small page request bodies. |
| `TILEFINCH_TRACE_RUNTIME_STEPS` | 1 | `src/diagnostic_trace.h` | host | Per-step timing inside a runtime advance, including timer setup, reported callback count, and the longest timer pump. |
| `TILEFINCH_TRACE_SCRIPT_ATTEMPTS` | 1 | `src/diagnostic_trace.h` | host | Every script load attempt by URL. |
| `TILEFINCH_TRACE_SCRIPT_FAILURES` | 1 | `src/diagnostic_trace.h` | host | Script admission, compile, and execution failures, and parser-script breaker trips (30 sites). |
| `TILEFINCH_TRACE_SCRIPT_RESIDENCY` | 1 | `src/diagnostic_trace.h` | host | Script residency phases; the value selects the mode. |
| `TILEFINCH_TRACE_SCROLL` | 1 | `src/diagnostic_trace.h` | host | Script-requested scrolls. |
| `TILEFINCH_TRACE_SCROLL_WIDTH` | 1 | `src/layout.c` | host | Scroll width computation. |
| `TILEFINCH_TRACE_SENTINEL` | 1 | `src/diagnostic_trace.h` | host | Inject sentinel/submit diagnostics into matching bundles. |
| `TILEFINCH_TRACE_STARTUP_FAILURE` | 1 | `src/diagnostic_trace.h` | host | Expose a startup-recovery failure to the page for diagnosis. |
| `TILEFINCH_TRACE_STYLESHEETS` | 9 | `src/resources.c` | host | Stylesheet compile, fragment, cache and truncation decisions (15 print sites; the stylesheet loader reads it once per load). |
| `TILEFINCH_TRACE_STYLE_APPEND_VERIFY` | 1 | `src/navigation/style_append_verify.inc` | host | After each relayout that changed the page sheet in place (inserted, retired or reordered style sources), force a whole-sheet rebuild of the same DOM and print one `style-append-verify` line comparing every element's computed style (interned IDs folded by what they name) and the draw commands, with `-diff`/`-cmd` lines for differences; `dom=changed` marks a check whose forced rebuild ran stylesheet event handlers, so it proves nothing. Each check costs a rebuild: for proving equality, never for timing. Gated by `tilefinch-style-append-verify-tests` and `census.py replay --verify-style-appends`. |
| `TILEFINCH_TRACE_STYLE_INDEX_VERIFY` | 1 | `src/style_resolve.c` | host | Check every indexed rule query against a full scan of the same rule range: the plan's ranges, merged as the candidate loop merges them, must select the same matching rules in the same order, and an empty plan must match nothing. Prints `style-index-verify queries= mismatches= skipped=` at exit (`skipped` counts queries a cooperative cancel cut short or that matched more than 1024 rules), with up to eight `style-index-verify-diff` lines naming the first differing rule. Matches each query twice: for proving equality, never for timing. |
| `TILEFINCH_TRACE_TASKS` | 1 | `src/diagnostic_trace.h` | host | Timer and task counters at teardown. |
| `TILEFINCH_TRACE_WASM` | 1 | `src/diagnostic_trace.h` | host | WebAssembly export calls and memory growth. |
| `TILEFINCH_TRACE_WORKER_MESSAGES` | 1 | `src/js_runtime/runtime_creation.inc` | host | Worker messages; the value filters by direction. |
| `TILEFINCH_TRACE_WORKER_SOURCE` | 1 | `src/diagnostic_trace.h` | host | Worker script sources (first 16 KiB). |

## Dump

| Switch | Sites | First site | Device | Purpose |
|---|---|---|---|---|
| `TILEFINCH_DEBUG_BOX_CLASS` | 1 | `src/interactive_main.c` | lab binary | Print the final layout boxes (geometry, content size, command range) of up to 16 elements whose class contains this text. |
| `TILEFINCH_DUMP_BUDGET` | 1 | `src/interactive_main.c` | lab binary | Print Budget categories and large resource allocations after the interactive lab tick loop. |
| `TILEFINCH_DUMP_FRAME_MEMORY` | 2 | `src/interactive_main.c` | lab binary | Print per-frame script runtime memory reports in the interactive lab. |
| `TILEFINCH_DUMP_JS_MEMORY` | 1 | `src/diagnostic_trace.h` | host | Print QuickJS memory usage at boot-window checks (with the check's GC and census times) and runtime teardown. |
| `TILEFINCH_DUMP_JS_POOL` | 2 | `src/diagnostic_trace.h` | lab binary | Print the QuickJS pool class report at runtime teardown. |
| `TILEFINCH_DUMP_JS_POOL_AT_PEAK` | 1 | `src/diagnostic_trace.h` | host | Print the QuickJS pool report when its peak is reached. |
| `TILEFINCH_DUMP_JS_PROFILE` | 1 | `src/diagnostic_trace.h` | host | Dump the QuickJS execution profile at teardown (profile builds only). |

## A/B

| Switch | Sites | First site | Device | Purpose |
|---|---|---|---|---|
| `TILEFINCH_DISABLE_ANCESTOR_CACHE` | 1 | `src/style_sheet/declarations.inc` | host | Disable the layout-scoped selector and ancestor-bloom caches for timing comparison. |
| `TILEFINCH_DISABLE_ATTRIBUTE_REACH_BY_KIND` | 1 | `src/layout_reuse.c` | host | Let a script write of an attribute the resolver or a pseudo-class reads on other elements (`name`, `value`, `type`, `href`, `checked`, `colspan`...) restyle the element's whole subtree on every element kind, instead of only on the kinds that read it (form controls, lists, table parts, links, embedded content) (A/B baseline). |
| `TILEFINCH_DISABLE_BIDI_PREFLIGHT_REUSE` | 1 | `src/layout_bidi.c` | host | Repeat the text-direction scan on eligible article extensions for timing and pixel comparisons. |
| `TILEFINCH_DISABLE_BOOTSTRAP_BYTECODE` | 1 | `src/js_runtime/runtime_creation.inc` | host | Compile the embedded bootstrap from source instead of restoring bytecode; gives bootstrap stack traces line numbers. Compiled only with `PSP_BROWSER_EMBED_BOOTSTRAP_SOURCE_FALLBACK`, which is on for host builds and off for PSP builds. |
| `TILEFINCH_DISABLE_CONTAINER_QUERY_LOG` | 1 | `src/layout.c` | host | Disable live container-query logging; the A/B baseline for the evaluation log. This does not turn off the frozen-geometry proof. |
| `TILEFINCH_DISABLE_CONTAINER_EQUIVALENCE` | 1 | `src/layout.c` | host | Disable the frozen-geometry proof for warm container-query layouts, keeping the normal rebuild when dimensions change. |
| `TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW` | 1 | `src/navigation/commit_transaction.inc` | host | Skip the bounded progressive layout preview policy. |
| `TILEFINCH_DISABLE_COMPILED_COMPLEX_SELECTORS` | 1 | `src/style_selector_program.c` | host | Match complex compound selectors through the interpreter instead of the compiled program. |
| `TILEFINCH_DISABLE_COMPILED_DEFERRED` | 1 | `src/style_properties/dispatch.inc` | host | Disable compiled deferred-property dispatch in the style property table. |
| `TILEFINCH_DISABLE_COMPILED_SELECTORS` | 1 | `src/style_selector_program.c` | host | Never build the compiled selector program for a stylesheet. |
| `TILEFINCH_DISABLE_COMPILED_STYLESHEET_CACHE` | 2 | `src/navigation/page_lifecycle.inc` | host | Do not reuse a compiled stylesheet across navigations. |
| `TILEFINCH_DISABLE_COMPRESSION_STREAMS` | 1 | `src/js_runtime/host_primitives.inc` | host / PSP validation | Do not install the native CompressionStream/DecompressionStream primitive. |
| `TILEFINCH_DISABLE_DISCOVERY_GATE` | 1 | `src/js_dom_mutations.inc` | host | Refresh image discovery for every class/id change instead of only those a display/visibility/image rule (or, with inline SVG rasters, a colour/size/presentation/custom-property rule) depends on. |
| `TILEFINCH_DISABLE_FIXED_CACHE` | 1 | `src/render.c` | host | Disable the fixed-position paint cache in the tile renderer. |
| `TILEFINCH_DISABLE_HIDDEN_RELAYOUT_SKIP` | 1 | `src/navigation/relayout.inc` | host | Relayout for every mutation journal, including one whose changes all stay inside content that renders nothing (display:none), for A/B comparison. |
| `TILEFINCH_FOCUS_PROOF_BASELINE` | 1 | `src/style_focus.c` | host | Use the previous focus proof for A/B comparison: reject nested relational anchors and resolve both focus styles even after a dependency refusal. |
| `TILEFINCH_DISABLE_PAIRED_FOCUS` | 1 | `src/navigation/mutation_classify.inc` | host | Use only the independent, single-element focus proof. |
| `TILEFINCH_STYLE_SCAN_BASELINE` | 1 | `src/style_sheet/parser.inc` | host | Use the full nested-statement scan for every CSS declaration block. |
| `TILEFINCH_DISABLE_GEOMETRY_PROOF` | 1 | `src/navigation/geometry_proof.inc` | host | Build a geometry snapshot for every read after a DOM change, instead of keeping the current one when a geometry read proof shows the changes moved nothing, for A/B comparison. |
| `TILEFINCH_DISABLE_CONTAINER_READ_PROOF` | 1 | `src/js_computed_style.c` | host | Use the normal layout flush for computed-style reads on container-dependent pages without a per-read independence proof. |
| `TILEFINCH_VERIFY_CONTAINER_READ_PROOF` | 1 | `src/js_computed_style.c` | host | After proving a style read independent of container geometry, perform the normal layout flush anyway and compare the serialized values. Reports only a property name and comparison result. |
| `TILEFINCH_DISABLE_TRANSIENT_RELAYOUT_SKIP` | 1 | `src/navigation/relayout.inc` | host | Relayout for a mutation journal that left the tree as it was (content inserted and removed again within the turn), for A/B comparison. |
| `TILEFINCH_DISABLE_IMAGE_PREFILTER` | 1 | `src/image.c` | host | Resolve every element's ::before/::after styles during image discovery instead of skipping elements whose pseudo candidates cannot supply an image. |
| `TILEFINCH_DISABLE_TEXT_APPEND_REUSE` | 1 | `src/navigation/style_sources.inc` | host | Rebuild retained styles after selector-only stylesheet appends that grow the generated-text pool, for A/B comparison. |
| `TILEFINCH_DISABLE_APPENDED_SCOPED_REUSE` | 2 | `src/navigation/layout_reuse.inc` | host | Restyle an appended element's parent subtree (or its siblings) as for any child-list change, instead of only the parent and the new subtree when no sibling test can see the append; likewise for the removal of a last element child. |
| `TILEFINCH_DISABLE_INNER_HTML_HAS_PROBE` | 1 | `src/style_has_invalidation.c` | host | Journal every innerHTML write as reaching every `:has()` rule anchored above it, instead of probing its old and new children against the rules' arguments (A/B baseline). |
| `TILEFINCH_DISABLE_JOURNAL_RESUME` | 1 | `src/navigation/layout_reuse.inc` | host | Apply every mutation journal record to the layout reuse cache at each geometry build and relayout of a turn, instead of only the records not yet applied (A/B baseline). |
| `TILEFINCH_DISABLE_INSERT_SCOPED_REUSE` | 1 | `src/navigation/layout_reuse.inc` | host | Reset the layout reuse cache for every child-list insertion instead of scoping detached-subtree insertions to their parent. |
| `TILEFINCH_DISABLE_DETACHED_RECORD_SCOPE` | 1 | `src/navigation/layout_reuse.inc` | host | Apply a record whose node left the document inside transient content (inserted and removed within the turn) like any other, with its `:has()` note and child-list invalidation, instead of dropping only that subtree's cached styles (for A/B comparison). |
| `TILEFINCH_DISABLE_NODE_RETIREMENT` | 1 | `src/navigation/mutation_classify.inc` | host | Do not bind the runtime's freed-subtree callback to the page reuse cache, so removals, moves and innerHTML replacements reset the cache again. |
| `TILEFINCH_DISABLE_LAZY_BUNDLE_RECORDS` | 1 | `src/js_lazy_webpack.c` | host | Neither look up nor store lazy webpack bundle records: every load plans its lazy bundles as a first visit does (A/B baseline for the record cache). |
| `TILEFINCH_LAZY_WEBPACK_FACTORY_TEXT` | 1 | `src/js_lazy_webpack.c` | host / PSP validation | `heap` keeps a lazy webpack factory's `Function.prototype.toString()` text in the QuickJS heap instead of compiling factories without it (A/B baseline; see [Factory text](engineering/SCRIPT_MEMORY.md#factory-text)). |
| `TILEFINCH_LAZY_WEBPACK_PREFLIGHT` | 1 | `src/js_lazy_webpack.c` | host | Compile every factory of a lazy webpack bundle once as a syntax check before registration, falling back to the eager path if one fails, instead of skipping the first-visit preflight (A/B baseline; see [Syntax errors: a deliberate deviation](engineering/SCRIPT_MEMORY.md#syntax-errors-a-deliberate-deviation)). |
| `TILEFINCH_JS_GC_PACING` | 1 | `src/js_runtime/document_state.inc` | host / PSP validation | `0` replaces amortized near-limit pacing with QuickJS's half-headroom threshold re-arm and a compile-pressure collection before every lazy webpack factory and external compile, for a same-binary A/B. On PSP validation builds, `boot.cfg`'s `validation_gc_pacing=0` sets it and a `tilefinch-gc-pacing: mode=0` line confirms it. |
| `TILEFINCH_JS_COMPACT_MAP_SET` | 1 | `src/js_runtime/runtime_creation.inc` | host / PSP validation | `0` restores linked Map and Set storage for same-binary comparisons. Bit 0 of validation `boot.cfg`'s `validation_linked_collections=0\|1\|2\|3` sets it. |
| `TILEFINCH_JS_COMPACT_WEAK_MAP_SET` | 1 | `src/js_runtime/runtime_creation.inc` | host / PSP validation | `0` independently restores linked WeakMap and WeakSet storage. Bit 1 of `validation_linked_collections` sets it. Both formats retain ephemeron collection behavior. |
| `TILEFINCH_DISABLE_LAZY_WEBPACK` | 1 | `src/js_lazy_webpack.c` | host / PSP validation | Load large webpack bundles eagerly instead of through the lazy factory plan. |
| `TILEFINCH_DISABLE_HAS_SCOPED_INVALIDATION` | 2 | `src/js_computed_style.c` | host | Reset the layout reuse cache and getComputedStyle's retained styles for every change a `:has()` rule may observe instead of invalidating only the elements whose `:has()`-dependent matches can move (for A/B comparison). |
| `TILEFINCH_DISABLE_PARTIAL_IDENTITY_TOKENS` | 1 | `src/style_sheet.c` | host | Let every class or id change reach every rule with a partial `[class…]`/`[id…]` test off its subject (`[class*=x] span`, `[id^=x] a`) instead of only the rules whose test answers differently for the old and the new value (A/B baseline). |
| `TILEFINCH_DISABLE_RETAINED_MATCHES` | 1 | `src/layout_reuse.c` | host | Disable the page layout reuse cache's retained per-element matched-rule lists for timing and equivalence comparison. |
| `TILEFINCH_DISABLE_SELECTOR_APPEND_REUSE` | 1 | `src/style_sheet.c` | host | Rebuild the selector program on every stylesheet append instead of preserving it. |
| `TILEFINCH_DISABLE_STYLE_TABLE_GROWTH` | 1 | `src/layout_reuse.c` | host | Keep the layout reuse cache's style table at its initial 1024 entries even when a build walks more styled elements than it holds. |
| `TILEFINCH_DISABLE_STYLE_APPEND` | 2 | `src/navigation/relayout.inc` | host | Rebuild the page stylesheet for every script-inserted `<style>` element or adopted sheet change instead of appending it in place, at relayout and before a synchronous geometry or style read. |
| `TILEFINCH_DISABLE_INLINE_MOTION_HINT` | 1 | `src/js_dom_bindings.c` | host | Use the bootstrap's exact inline animation scan without its native negative proof, for replay comparisons. |
| `TILEFINCH_DISABLE_POSITIONED_OWNER_INTERVAL` | 1 | `src/layout_paint.c` | host | Reuse a positioned owner only within one command instead of between range boundaries, for replay comparisons. |
| `TILEFINCH_DISABLE_STYLESHEET_CONTINUATION` | 2 | `src/navigation/style_prepare.inc` | host | Disable resumable stylesheet parsing across checkpoints. |
| `TILEFINCH_DISABLE_STYLESHEET_PREPARE` | 1 | `src/navigation/style_prepare.inc` | host | Build a parser-blocking script's stylesheet inside its checkpoint instead of across parser pumps. |
| `TILEFINCH_DISABLE_STYLESHEET_FRAGMENT_CACHE` | 1 | `src/resources.c` | host | Do not cache compiled stylesheet fragments in the shared body store. |
| `TILEFINCH_DISABLE_STYLESHEET_PARSED_IR` | 1 | `src/resources.c` | host | Do not cache the parsed stylesheet IR in the shared body store. |
| `TILEFINCH_DISABLE_STYLESHEET_RULE_BATCH` | 1 | `src/resources.c` | host | Insert stylesheet rules one at a time instead of batching. |
| `TILEFINCH_DISABLE_STYLESHEET_SUFFIX_PRELOAD_SETTLE` | 1 | `src/navigation/stylesheet_checkpoint.inc` | host | Skip settling suffix preloads before the stylesheet checkpoint. |
| `TILEFINCH_DISABLE_STYLE_INDEX` | 1 | `src/style_sheet.c` | host | Never build the rule index for a stylesheet. |
| `TILEFINCH_RULE_INDEX_TREE_GROUPS` | 1 | `src/style_sheet.c` | host / PSP validation | `0` files every rule of a shadow tree's `<style>` with the document's rules in the rule index, as before the index grouped them by tree (every element then tests every instance's copies), for a same-binary A/B. On PSP validation builds, `boot.cfg`'s `validation_rule_tree_groups=0` (absent from shipping builds) sets it and a `tilefinch-rule-tree-groups: mode=0` line confirms it. |
| `TILEFINCH_DISABLE_STYLE_RULE_FILTER` | 1 | `src/style_sheet.c` | host | Never build per-rule quick-reject filters. |
| `TILEFINCH_DISABLE_SVG_REFRESH_REUSE` | 2 | `src/image.c` | host | Rasterize every inline SVG a mutation-driven image refresh or image-only rebuild revisits instead of reusing the outgoing table's identical raster. |
| `TILEFINCH_DISABLE_VARIABLE_CACHE` | 1 | `src/style_sheet/declarations.inc` | host | Disable the custom-property resolution cache. |

## Tuning

| Switch | Sites | First site | Device | Purpose |
|---|---|---|---|---|
| `TILEFINCH_JS_ARRAY_CAP_KB` | 1 | `third_party/quickjs/quickjs.c` | always, set by the PSP app | Refuse (with a catchable `RangeError`) any single fast JS array whose value buffer would exceed this many KiB; read at every `JS_NewRuntime`, and unset means no cap. The PSP app always sets it to `BROWSER_PSP_APP_JS_ARRAY_CAP_KB` (4096), and the lab's `--psp-profile realistic` exports the same value unless the environment already has one. |
| `TILEFINCH_JS_ARRAY_GROWTH_KB` | 1 | `third_party/quickjs/quickjs.c` | host | Largest growth step, in KiB, when a fast JS array of 512 KiB or more grows (0 to 16384, default 128; `0` restores QuickJS's 1.5x growth). Read at every `JS_NewRuntime` in host builds; PSP builds always use the default. |
| `TILEFINCH_JS_BOOT_WINDOW_KB` | 3 | `src/js_runtime/runtime_creation.inc` | always, set by the PSP app | Extra heap admitted during the page boot window, in KiB. The PSP app always exports it, from `boot.cfg`'s `window_kb` or its default. |
| `TILEFINCH_JS_GC_GROWTH_PCT` | 3 | `src/js_runtime/document_state.inc` | always, set by the PSP app | Automatic GC threshold growth percentage after a collection. The PSP app always exports it, from `boot.cfg`'s `gc_growth_pct` or `BROWSER_PSP_APP_GC_GROWTH_PERCENT`. |
| `TILEFINCH_JS_GC_MIN_SLACK_KB` | 1 | `src/js_runtime/runtime_loop.inc` | host / PSP validation | Minimum growth window re-armed after a full collection, in KiB. |
| `TILEFINCH_JS_GC_RESERVE_KB` | 1 | `src/js_runtime/runtime_loop.inc` | host / PSP validation | Pre-limit reserve kept below the hard heap limit, in KiB. |
| `TILEFINCH_JS_GC_SLACK_KB` | 1 | `src/js_runtime/document_state.inc` | host / PSP validation | Fixed slack added to the GC threshold, in KiB. |
| `TILEFINCH_JS_INTERFACE_SNAPSHOT` | 1 | `src/js_runtime/runtime_creation.inc` | always, set by the PSP app | `0` builds every realm without the interface snapshot, so the browser's own script reads the built-ins as the page left them (docs/ARCHITECTURE.md, "Interface snapshot"). The PSP app exports it only when `boot.cfg` sets `interface_snapshot=0`. |
| `TILEFINCH_JS_LAZY_FUNCTIONS` | 1 | `src/js_runtime/evaluation.inc` | always, set by the PSP app | Minimum source bytes of a page function compiled lazily on first call; 0 compiles every function eagerly. The PSP app exports it only when `boot.cfg` sets `lazy_functions`. |
| `TILEFINCH_JS_PREPARSE` | 1 | `src/js_runtime/evaluation.inc` | host / PSP validation | `0` parses the body of every lazily compiled function in full when its script compiles, instead of validating it with the preparser (preparsing). |
| `TILEFINCH_JS_POOL_TRIM_RETRY` | 1 | `src/budget.c` | host / PSP validation | Set to 0 to disable the trim-and-retry on a refused QuickJS pool request. |
| `TILEFINCH_JS_SOURCE_STORE` | 1 | `src/js_runtime/evaluation.inc` | host / PSP validation | Where a classic page script of at least 8 KiB keeps its `Function.prototype.toString()` text ([Measuring](engineering/SCRIPT_MEMORY.md#measuring)): unset (or `pressure`) is the shipping policy, `plain` never compresses, `lz` compresses every block as the script compiles, `keep` keeps the text in the QuickJS heap instead of the store, `strip` keeps none (toString() answers `[native code]`; for A/B measurement only). |
| `TILEFINCH_JS_MODULE_SOURCE_STORE` | 1 | `src/js_runtime/evaluation.inc` | host / PSP validation | `0` strips the text of a module of at least 8 KiB with no function-source store copy, so its functions' `toString()` answers `[native code]`, for A/B measurement ([Function source outside the heap](engineering/SCRIPT_MEMORY.md#function-source-outside-the-heap)). |
| `TILEFINCH_JS_SOURCE_STORE_MIN_KB` | 1 | `src/js_runtime/evaluation.inc` | host / PSP validation | Smallest classic page script, in KiB, whose text goes to the function-source store (default 8). |
| `TILEFINCH_JS_STACK_KB` | 1 | `src/js_runtime/runtime_creation.inc` | host / PSP validation | QuickJS native stack limit, in KiB. |
| `TILEFINCH_SELECTOR_COOPERATE_VISITS` | 1 | `src/style_sheet/declarations.inc` | host | Selector matching visits between cooperative checkpoints. |
| `TILEFINCH_VARIABLE_CACHE_ENTRIES` | 1 | `src/style_sheet/declarations.inc` | host | Custom-property cache capacity. |

## Fault

| Switch | Sites | First site | Device | Purpose |
|---|---|---|---|---|
| `TILEFINCH_BUDGET_TRAP_SEQ` | 1 | `src/budget.c` | host | Abort at the Budget allocation with this sequence number, to catch a leak or overrun at its source. |
| `TILEFINCH_JS_POOL_FAIL_OVER_KB` | 1 | `src/budget.c` | host | Fail QuickJS pool requests at or above this size, in KiB. |
| `TILEFINCH_JS_TRAP_ALLOC_SIZE` | 2 | `src/budget.c` | host / PSP validation | Dump the stack once on a QuickJS allocation at or above this size, to find the caller; compiled out of trace-free releases. |
| `TILEFINCH_TEST_BOOTSTRAP_BYTECODE_UNAVAILABLE` | 1 | `src/js_runtime/runtime_creation.inc` | host | Pretend bytecode restore failed so the source fallback path runs. |

## Lab

| Switch | Sites | First site | Device | Purpose |
|---|---|---|---|---|
| `TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI` | 2 | `src/fetch.c` | host / PSP validation | Present a mobile Safari identity (viewport, UA hints) to a page for behaviour comparison. The transport and the realm read it under the same gate, so requests and `navigator` agree. |
| `TILEFINCH_ENABLE_IDLE_GLYPH_WARM` | 1 | `src/render.c` | host / PSP validation | Enable idle-time glyph cache warming (off by default). |
| `TILEFINCH_EXPERIMENTAL_BACKGROUND_IMAGES` | 1 | `src/navigation/commit_transaction.inc` | host | Enable the experimental background-image loading path after paint. Not exercised by the mutable image queue. |
| `TILEFINCH_FORCE_REBUILDS` | 1 | `src/interactive_main.c` | lab binary | Force this many extra style rebuilds in the interactive lab. |
| `TILEFINCH_HIBERNATE_RESUME_DIR` | 1 | `src/interactive_main.c` | lab binary | Directory for the forked hibernate/resume spike in the interactive lab. |
| `TILEFINCH_HIBERNATE_SPIKE_TICK` | 1 | `src/interactive_main.c` | lab binary | Tick at which the interactive lab forks the hibernate/resume spike. |
| `TILEFINCH_LAB_PARSER_CHUNK_BYTES` | 1 | `src/navigation/load_state.inc` | host | Parser delivery size (256 B .. 1 MiB) for a load without a frontend quota, such as the synchronous lab load; `2048` reproduces the PSP's per-pump deliveries so per-feed work is counted as the device pays it. |
| `TILEFINCH_VERIFY_CONTAINER_QUERY_LOG` | 1 | `src/layout.c` | host | After either proof verifies a one-pass container-query layout, rebuild it anyway and report whether the two agree on commands, height, and node boxes. |
| `TILEFINCH_VERIFY_GEOMETRY_PROOF` | 1 | `src/js_runtime/dispatch_state.inc` | host / PSP validation | When a geometry read proof keeps the current snapshot, build the layout anyway and print `tilefinch-geometry-proof-verify: kind=proof\|focus result=match\|match-stale-paint\|mismatch\|mismatch-commands\|refused` comparing every box and the command list. |
| `TILEFINCH_PROBE_EVAL_FILE` | 1 | `src/interactive_main.c` | lab binary | Script file evaluated in the page context after the interactive lab tick loop. |
| `TILEFINCH_EXECUTION_CENSUS` | 1 | `src/script_census.c` | host / PSP validation | 1: independent owner-CPU opcode/native census; 2: bounded function/job/path attribution. Off by default; shipping PSP omits instrumentation. Compare sampler-off runs; reference-count builds are count-only. |
| `TILEFINCH_DISABLE_GEOMETRY_LAYOUT_ADOPTION` | 1 | `src/js_runtime/dispatch_state.inc` | host / PSP validation | Keep the duplicate presentation build for same-binary layout reuse comparisons. |
| `TILEFINCH_DISABLE_LAYOUT_RASTER_RETENTION` | 1 | `src/render.c` | host / PSP validation | Clear image and font raster caches on layout replacement for same-binary comparisons. |
| `TILEFINCH_LAYOUT_DIFF` | 5 | `src/interactive/commands.inc` | host | Layout subtree reuse study (compiled into host and PSP validation builds, never shipping): compare each incremental relayout against a full reference layout and print `tilefinch-layout-diff` lines, and echo each lab command; value `2` also prints the differing nodes. PSP validation builds run the comparison without the switch. |
