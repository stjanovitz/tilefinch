# Vendored QuickJS

For contributors changing the JavaScript engine. Upstream is Bellard QuickJS,
commit `04be246001599f5995fa2f2d8c91a0f198d3f34c` (the 2026-06-04 release
line). Only the files the engine build needs are kept; upstream's tests,
tools, and documentation are not.

The tree already carries every change listed below, so an ordinary build
fetches and patches nothing and an engine change is an ordinary diff.
`cmake/TilefinchDependencies.cmake` pins the SHA-256 of `quickjs.c` and
`quickjs.h` and one combined fingerprint of the other sources whose change can
alter compiled bytecode (`quickjs-atom.h`, `quickjs-opcode.h`,
`libregexp.c`/`.h`, `libregexp-opcode.h`, `libunicode.c`/`.h`,
`libunicode-table.h`, `dtoa.c`/`.h`). A mismatch fails configure; an
intentional change updates the pins in the same commit (the error prints the
new values). `TILEFINCH_QUICKJS_ENGINE_ID`, which keys the persistent
compiled-script tier and lazy bundle records, hashes the compiled `quickjs.c`
with that fingerprint, so any engine change rebuilds the tier. Retrain the PSP
QuickJS PGO profile before releasing an engine change.

Indexed storage for `Map`, `Set`, `WeakMap` and `WeakSet` is used
unconditionally (the legacy linked-record fallback was removed). Weak
collections keep Tilefinch's ephemeron semantics: storage remains stable
during marking and is compacted after dead-key removal. Strong compaction
rebases iterators without allocation; a refused growth leaves earlier entries
reachable, and empty large collections give up their high-water storage
without throwing. `tilefinch-quickjs-compact-map-tests` exercises strong and
weak storage, OOM refusals, ephemeron chains, and reclamation.

Upstream fixes carried individually: `c8ef88981b` (`Atomics.store`
out-of-bounds value release), `817509a87c` (Unicode script-range allocation
refusal), `79f58c104c` (truncated BigInt limb release), `5febaaa49f`
(inherited-property write releases its value when lazy initialization is
refused), `ef5c6e356c` (signed BigInt decrement on 64-bit limbs),
`e8b69194b3` (bound captured-variable indices and propagate compiler failures),
`c530305c0f` (balance symbol coercion when a property key is a built-in atom),
and `813636e7af` (retire external ArrayBuffer cleanup ownership after detach
or transfer). Transfers also preserve borrowed buffers with a NULL callback;
`tilefinch-quickjs-array-buffer-owner-tests` covers release order and refusal.
The engine-bounds layers backport `2519774403` (checked array allocation
and growth) and `a6da4a30d3` (bounded lexical scopes and parser unwind),
retaining the device-specific growth policy. Module restore publishes GC-visible
counts only after their storage exists. `tilefinch-quickjs-oom-tests` covers
word-size boundaries, bounded parser refusal and subsequent ordinary parsing.

The allocation-safety layer carries the applicable ownership part of
`094306131a` (`Promise.withResolvers` cleanup), transactional array appends
from `b25da59246` adapted to compact storage, and the proxy-key length guard
from `e25861ca4c` with an additional 32-bit byte-overflow bound.
`tilefinch-quickjs-read-refusal-tests` covers the two read-path fixes.

The descriptor fallback also carries the exception handling from `3fe7cd54d9`
without changing the ordinary fast path. `4133ff406a` checks extensibility
before enumerating keys for `Object.isSealed` and `Object.isFrozen`.

## Changes carried

All engine customizations live directly in `third_party/quickjs/quickjs.c`
and `third_party/quickjs/quickjs.h` (no separate patch-replay stack is
maintained). Lab-only diagnostics such as `CONFIG_PROPERTY_FAULT_TRACE`
(`-DPSP_BROWSER_JS_PROPERTY_FAULT_TRACE=ON`), `CONFIG_TILEFINCH_HEAP_DETAIL`,
and `CONFIG_TILEFINCH_EXECUTION_CENSUS` are controlled via C preprocessor
defines so shipping PSP builds compile them out. "Test" names the CTest
target; "—" means the change is covered only through the browser's own
suites. `quickjs-oom` stands for `tilefinch-quickjs-oom-tests`, whose
`--…-only` modes are named where they exist.

### Engine customizations

| Id | Behaviour | Test |
|---|---|---|
| `oom-backtrace` | Roots the current exception while its backtrace is built, so an out-of-memory during stack capture cannot free it. | `quickjs-oom` |
| `compile-interrupt` | The watchdog interrupt handler can abort an oversized compile during tokenization and the subsequent scope lookup pass. | `tilefinch-quickjs-lazy-function-tests` |
| `bounded-array-growth` | Caps dense-array spare capacity at 128 KiB once the value buffer reaches 512 KiB. | `tilefinch-fast-array-growth-tests` |
| `module-bytecode-restore` | A module whose bytecode read or import resolution fails is left unregistered, as a failed source compile is, so the module cache can fall back to source. | `quickjs-oom` |
| `lazy-functions` | `JS_SetLazyFunctionThreshold`: long inner functions are parsed for early errors and closure variables but compiled at first call; a first call refused for memory fails uncatchably and stays lazy, so a retry loop cannot recompile forever. | `tilefinch-quickjs-lazy-function-tests` |
| `preparse` | `JS_SetLazyFunctionPreparse` (default on): a lazy body is validated by a preparser that builds nothing, and anything it does not model falls back to the parser, so every early error is still reported at compile time. | `tilefinch-quickjs-lazy-function-tests` |
| `set-prototype-refusal` | A refused copy-on-write shape releases the proposed prototype and leaves the old one. | `quickjs-oom --set-prototype-only` |
| `autoinit-retry` | A lazily initialized property keeps its autoinit record when initialization is refused, so a later access retries instead of reading `undefined`. | `quickjs-oom --global-autoinit-only`, `--inherited-autoinit-only` |
| `global-autoinit-release` | A refused global-variable reference releases the newly created built-in. | `quickjs-oom --global-autoinit-only` |
| `single-capture-closure` | A closure with exactly one capture and no home object stores it in the home-object slot. | `quickjs-oom --capture-refusal-only` |
| `function-metadata-cache` | Common `length`/`name` pairs share immutable per-realm property tables; author changes detach first. | `quickjs-oom --metadata-refusal-only` |
| `small-source-copy` | Function source spans of at most 256 bytes keep a private copy rather than pinning a shared backing. | `quickjs-oom --small-source-only` |
| `shared-source-spans` | Nested functions share one refcounted immutable source backing; bytecode stores offsets into the enclosing function's source. | `quickjs-oom` |
| `bound-function-refusal` | Marking and finalizing a bound function tolerate its not-yet-allocated arguments. | `quickjs-oom --bind-refusal-only` |
| `context-refusal` | A context reaches the runtime lists only after its tables exist; a refused global variable table returns cleanly. | `quickjs-oom --context-refusal-only` |
| `regexp-refusal` | The regexp compiler reports allocation failures before patching jumps or returning bytecode with missing capture names. | `quickjs-oom`, `quickjs-oom --regexp-names-only` |
| `parse-oom-reporting` | A parse whose bytecode buffer lost an allocation, or that has thrown out-of-memory, reports "out of memory" rather than a SyntaxError. | `quickjs-oom` |
| `compile-refusal` | Function creation, label resolution, scopes, constant pools and the atom table stop cleanly at the first refused allocation. | `quickjs-oom` |
| `near-limit-gc-rearm` | Automatic GC re-arms at half the remaining headroom near a finite limit; large `toString()` snapshots check it before copying. | `quickjs-oom` |
| `source-snapshot-ropes` | Whole-owner `toString()` snapshots share their backing, and large non-ASCII ones are built as codepoint-aligned ropes. | `quickjs-oom` |
| `dense-join-presize` | `join` of a complete dense array of flat strings is pre-sized; up to 64 string or rope entries use rope concatenation. | `quickjs-oom` |
| `ascii-identifier-intern` | Plain ASCII identifiers are interned straight from their source span. | `tilefinch-quickjs-lazy-function-tests` |
| `platform-receiver` | `JS_MarkPlatformInterfaces`, `JS_MarkPlatformInterface`, `JS_SetPlatformMember`: two object flags mark Web IDL interface prototype objects and their member functions; calling a marked member with a receiver that does not have the member's interface prototype on its chain throws "Illegal invocation" (a 10-bit interface id per prototype and member, taken from the weak reference count's word, leaving a 14-bit count with a checked limit; `JS_SetPlatformMemberOf` marks one for a given interface; `JS_MarkPlatformLayer` marks an embedder object as a platform layer). The marking pass also defines each interface prototype's `@@toStringTag`. `JS_SnapshotPlatformInterfaces` records what the interfaces hold, so a later pass marks only what embedder script added since. | `tilefinch-foundation-tests`, `tilefinch-module-bytecode-tests` |
| `property-creation` | Closures get their final shape directly; array spread, ordinary class fields and ordinary descriptor objects take direct paths; function creation fails on a refused `length`, `name` or `prototype`. | `tilefinch-quickjs-property-creation-tests` |
| `native-calls` | Calls from bytecode enter a C function without a bytecode frame; integer `charCodeAt`, one-unit `fromCharCode` and `Math.imul` skip general conversions. | `tilefinch-quickjs-native-call-tests` |
| `number-bitwise` | Shifts and binary bitwise operators with two Number operands skip generic coercion and BigInt dispatch, keeping the usual modulo conversion. | `tilefinch-quickjs-native-call-tests` |
| `rotate-right` | An ordinary call to the exact rotate-right bytecode leaf can return directly for a Number word and integer distance 0–31, after interrupt and stack checks. Opcode-count builds still interpret the leaf. | `tilefinch-quickjs-native-call-tests` |
| `add-in-place` | `OP_add` appends in place to a flat string whose only other reference is the local the next opcode overwrites. | `quickjs-oom` |
| `locale-date-shape` | `toLocale*String` on dates produce browser en-US shapes, matching the default `Intl.DateTimeFormat`. | `tilefinch-web-conformance-tests` |
| `required-arguments` | `JS_SetRequiredArguments` & `JS_SetPromiseOperation`: enforces Web IDL minimum argument counts and promise-returning rejection semantics. | `tilefinch-web-platform-conformance-tests` |
| `platform-methods` | `JS_READ_OBJ_PLATFORM_METHODS`: lowercase plain functions in embedder bytecode get no `prototype` and are not constructors, like WebIDL operations. | `tilefinch-web-conformance-tests` |
| `reference-proxy-has` | A global variable lookup that reaches a Proxy on the global object's prototype chain asks its `has` trap first and throws ReferenceError when absent. | `tilefinch-web-platform-conformance-tests` |
| `pinned-atoms` | `JS_PinAtomTable` & `JS_WRITE_OBJ_PINNED_ATOMS`: allows `JS_READ_OBJ_ROM_DATA` bootstrap bytecode to run in place without copying/relocating atoms. An inner function reached only through `OP_fclosure` is written after its size and gets its record at its first closure. | `tilefinch-quickjs-pinned-atoms-tests` |
| `cleanup-jobs` | FinalizationRegistry callbacks use a runtime-owned job list drained by `JS_ExecutePendingCleanupJob`; retired realms never run them. | `tilefinch-browser-engine-tests` |
| `proxy-brand` | Trap-free `JS_IsProxy`, used by structured clone to reject a Proxy before reflecting over it. | — |
| `stack-active` / `stack-frame-info` / `stack-frame-origin` | Embedder microtask checkpoint and allocation-free sampling profiler helpers. | — |
| `gc-hook` / `gc-pacing-hook` / `lazy-compile-hook` | Profiler and GC pacing hooks (`JS_SetGCHook`, `JS_SetGCPacingHook`, `JS_SetLazyCompileHook`). | — |
| `weak-targets` / `weak-target-state` | Allocation-free embedder weak references for DOM handles. For detached trees, `JS_TraceWeakEdges` alternates with WeakMap marking. The host marks only pending stateful wrappers reachable via their peers, conservatively retaining unresolved edges on the last round. Holds end with the collection. | `tilefinch-js-responsiveness-tests` |
| `work-counters` / `opcode-histogram` / `execution-census` / `arena-census` / `test-refuse-allocation` | Deterministic host/validation counters, sampling tags, memory census, and allocation refusal hooks. | `tilefinch-quickjs-native-call-tests`, `tilefinch-js-responsiveness-tests` |
| `property-fault-trace` | Lab-only (`#ifdef CONFIG_PROPERTY_FAULT_TRACE` via `-DPSP_BROWSER_JS_PROPERTY_FAULT_TRACE=ON`): records bounded property/call faults with function and line. | — |
| `capture-getter-fastpath` | A trivial closure getter returns its captured value without an interpreter frame. | — |
| `dynamic-code-policy` | `JS_SetDynamicCodeEnabled`, the engine gate for CSP `unsafe-eval`. | `tilefinch-content-security-policy-tests` |
| `realm-retirement` / `retired-async-state` | `JS_RetireContext` and `JS_SetGlobalThis` for retired worker/frame realms; resuming a retired async function/generator throws cleanly. | `quickjs-oom` |
| `scope-oom` | A scope resolution refused for memory is not treated as a bytecode cursor; `resolve_variables` checks `dbuf_error(&fd->byte_code)`. | `quickjs-oom` |
| `latin1-string` / `repeat-rope-eval` / `repeat-rope-eval-scan` / `single-char-string-buffer` | Bounded Latin-1 constructors, repeat ropes with memoized eval prefix scanning, and 1-char `StringBuffer` sharing. | `quickjs-oom` |
| `compact-char-array` / `compact-byte-array` / `compact-array-repack` | Dense arrays of 1-char Latin-1 strings (with COW) and 8/16-bit integers are packed and repacked on stores; `shift`, `unshift`, `pop` and `splice` work on them in place. | `quickjs-oom` |
| `host-get-code-for-eval` | `JS_SetHostGetCodeForEval`, the HTML HostGetCodeForEval hook. | `tilefinch-tests` |
| `near-limit-array-growth` / `array-length-shrink` / `native-string-gc` | Paced realloc-only array growth, sparse array `length` shrink fix, and paced pre-allocation GC for native strings. | `quickjs-oom` |
| `float-array-indexed-store` | Numeric writes to in-bounds Float32Array/Float64Array run in the interpreter. | `quickjs-oom` |
| `heap-detail` | Host/validation `JS_ComputeMemoryDetail` (`CONFIG_TILEFINCH_HEAP_DETAIL`) heap composition walk. | — |
| `json-direct` | `JSON.parse` tokenizes strings in place without a UTF-8 copy. | `tilefinch-quickjs-json-parse-tests` |
| `external-source` | `JS_SetExternalSourceHooks`: stripped scripts record offsets into embedder-held text for `toString()` and lazy compiles. | `tilefinch-quickjs-external-source-tests` |
| `allocation-safety` | Transactional array append (`length` published after commit), `Promise.withResolvers` and `Proxy` setup refusal cleanup, and 32-bit proxy-key length bounds. | `tilefinch-quickjs-read-refusal-tests` |
| `compact-line-tables` | Denser lossless pc2line encoding (~73% of upstream bytes on minified code). | `tilefinch-quickjs-line-table-tests` |
| `interface-snapshot` | Copy-on-write twin objects and pinned globals isolating embedder browser code from author monkey-patching. | `tilefinch-quickjs-interface-snapshot-tests` |
| `class-field-position` | Class field-initializer function starts at `s->token.ptr` instead of offset 0, avoiding quadratic line/column rescans. | `tilefinch-quickjs-class-field-position-tests` |
| `backtrace-pending-exception` | `build_backtrace` preserves pending/uncatchable exceptions across OOM and sets `stack` to `null` on refused string allocation. | `quickjs-oom --backtrace-refusal-only` |
| `weak-reference-cap` | Refuses new weak references at the 14-bit limit cleanly without partial state. | `tilefinch-quickjs-interface-snapshot-tests` |
| `map-computed-insert` | `getOrInsertComputed` updates an entry inserted by its callback in place. | `tilefinch-quickjs-interface-snapshot-tests` |
| `author-code-running` | `JS_IsAuthorCodeRunning` reports whether author frames are anywhere on the stack. | `tilefinch-quickjs-interface-snapshot-tests` |
| `size-regions` | Compiles cold built-in regions (`Iterator`, URI, `Date`, `BigInt`, `Atomics`, `WeakRef`, `FinalizationRegistry`) at `-Os` in optimizing PSP builds. | — |
| `atomics-no-block` | Removes unreachable blocking `Atomics.wait` waiter list and mutexes. | `tilefinch-quickjs-atomics-tests` |
| `bootstrap-unused-locals` | `JS_WRITE_OBJ_STRIP_UNUSED_LOCALS` omits uncaptured variable tables from stripped bootstrap bytecode. | `tilefinch-quickjs-unused-locals-tests` |
| `weak-map-ephemerons` / `compact-map-set` | Unconditional compact indexed `Map`/`Set`/`WeakMap`/`WeakSet` storage with ephemeron GC, allocation-free digital search tree indexing, and high-water reclamation. | `tilefinch-quickjs-compact-map-tests`, `tilefinch-quickjs-interface-snapshot-tests` |
| `closure-creation` | Direct inferred `name`/`length` initialization on canonical closure shapes and single dead `JSVarRef` cell reuse. | `tilefinch-quickjs-property-creation-tests`, `quickjs-oom` |
| `eager-iife` / `deferred-module-write` | Eager one-pass compilation for outer IIFEs and post-link module bytecode serialization. | `tilefinch-quickjs-lazy-function-tests`, `tilefinch-module-bytecode-tests` |
| `preparse-fast-skip` / `preparse-coverage` / `skip-parens-fast` / `preparse-lex-fast` | Fast short-body skipping, private-field/sloppy-block preparse coverage, linear `skip_parens` lookahead with range memoization, and 1-char atom cache / fast ASCII lexing. | `tilefinch-quickjs-lazy-function-tests` |
| `compact-function-def` / `compact-function-bytecode` | Tighter `JSFunctionDef` and `JSFunctionBytecode` field packing to reduce compile-time and retained JS RAM. | `tilefinch-quickjs-lazy-function-tests` |
| `esm-array-destructuring-export` | Registers module export entries for leaf bindings in `export const [a, b] = ...`. | `tilefinch-module-bytecode-tests` |
| `closure-var-hash` | Incremental transient compile-time hash table on `JSFunctionDef::closure_var` (`closure_var_count >= 32`) for O(1) `resolve_scope_var` (direct-eval scope) and `find_closure_var` (module exports) lookups; freed on function creation/teardown. Dynamic `with`/`eval` scopes use the linear scan, and so does a function whose table allocation was refused: the table is allocated without throwing, so a refusal leaves no pending exception and no out-of-memory count, and is not retried for that function. | `tilefinch-dom-bridge-call-tests`, `quickjs-oom` |
| `regexp-legacy-statics` | `RegExp.$1`-`$9`, `lastMatch`, `lastParen`, `leftContext`, `rightContext`, `input` and their short names. A match keeps two references; reading a property runs it again. | `tilefinch-dom-intrinsics-tests` |
| `swar-line-col` | 8-byte SWAR pure-ASCII fast path in `get_line_col` and `get_line_col_cached` backward scans for minified single-line bundles. | `tilefinch-dom-bridge-call-tests` |

## Code compiled for size

In the PSP build, which compiles the engine at `-O2`, the code pages seldom
run compiles at `-Os`. The pragmas below act only in an optimizing PSP
compile that is not already `-Os` (a `-O0` build stays unoptimized), and
`PSP_BROWSER_QUICKJS_OPT_FLAGS` does not override them or `libunicode.c`'s
option. Other compilers, Clang host builds among them, are unaffected.

- In `quickjs.c`, the regions the `size-regions` layer marks (above).
- In `libregexp.c`, the compiler (parsing, character classes and code
  emission, from `dbuf_insert` through `lre_compile`), behind GCC's
  `optimize("Os")` pragma. The matcher, `lre_exec`, keeps the engine's flags. The
  pragma is part of the bytecode-source fingerprint, so it moved the
  engine ID.
- `libunicode.c` as a whole, by a per-source compile option in
  `cmake/TilefinchDependencies.cmake`. Case conversion and the `/i`
  matcher call into it for every character (`lre_case_conv`,
  `lre_canonicalize`); the ASCII branch at the top of each compiles to the
  same few instructions at either level, and the tables behind the
  non-ASCII paths are where `-Os` saves.

## Updating upstream

Fetch the new upstream tree, port the customizations above into
`third_party/quickjs/`, update the three SHA-256 pins in
`cmake/TilefinchDependencies.cmake`, and keep the table above in step with
the tree. Retrain the PSP QuickJS PGO profile before releasing an engine
change.
