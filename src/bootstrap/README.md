# JavaScript bootstrap sources

For contributors: these JavaScript files are the authored sources for the
browser runtime bootstrap. Edit them directly; do not hand-edit `../generated/js_bootstrap.c` or
`../generated/js_bootstrap_bytecode.c`.

`sources.def` is the shared manifest for source filenames, exported C symbols,
QuickJS diagnostic names, and bytecode symbols. Runtime evaluation order and
conditional deterministic-mode behavior remain explicit in
`../js_runtime/js_runtime_bootstrap.c`.

The generated C files are checked in because a PSP cross-build cannot execute
the host QuickJS generator. They keep the runtime filesystem-free. Host lab
and test builds preserve source fallback when embedded bytecode cannot be
restored. PSP builds default to `PSP_BROWSER_EMBED_BOOTSTRAP_SOURCE_FALLBACK=OFF`,
libtilefinch is always bytecode-only (`TILEFINCH_BOOTSTRAP_BYTECODE_ONLY`),
and both fail a realm cleanly if embedded bytecode cannot be restored. The
generated-manifest gate verifies that bytecode against the authored sources at
build time; there is no redundant runtime integrity check on device.
This avoids retaining a second representation of every bootstrap program in
the device's executable and memory image.

Generated QuickJS bytecode for pinned-atom modules (`BOOTSTRAP_PINNED_ATOMS`
in `sources.def`) is stored uncompressed in read-only C arrays and deserialized
directly with QuickJS's ROM-data mode (`JS_READ_OBJ_ROM_DATA`). Those arrays
outlive each runtime, so eager startup avoids a per-realm inflate buffer and
permits QuickJS to reference the serialized data in place. An inner function gets its
heap record when its first closure is made, so code that a page never reaches
costs it nothing. The generator
Brotli-compresses each non-pinned lazy module (which already copies function
code on restore) at quality 9 and keeps the compressed form only when it is
smaller (`stored_length < bytecode_length`). Each time a realm first loads a
compressed module, `js_rt_read_bootstrap_bytecode` decompresses it into a
temporary buffer charged to the Budget's JavaScript category, reads the
bytecode from it and frees it. QuickJS can only
execute bytecode in place when it has no atoms to relocate, so the generator
collects every atom the modules name into one table (`browser_bootstrap_atom_table` in
`../generated/js_bootstrap_bytecode.c`), pins it at the start of its own
runtime and of every page runtime (`JS_PinAtomTable`, before anything else
interns an atom), and writes the modules naming those atoms by index
(`JS_WRITE_OBJ_PINNED_ATOMS`). Without it QuickJS would copy each function's
code into the realm heap to patch its atoms. A runtime without the
same table refuses this bytecode rather than misreading it. The bytecode omits its source text,
line tables, and local-variable names, because QuickJS would copy them out of
ROM into every realm's heap on restore. A function whose arguments and locals
no closure captures carries no variable table at all
(`JS_WRITE_OBJ_STRIP_UNUSED_LOCALS`, which only the generator passes; the
engine's reasons are in `third_party/quickjs/README.md`): most bootstrap
functions, 12 bytes per argument and local each. Bootstrap exceptions still name the
module and function; for line numbers, run a host build that keeps the
source fallback with `TILEFINCH_DISABLE_BOOTSTRAP_BYTECODE=1`, which compiles
the embedded source with full debug information. Setting `TILEFINCH_BOOTSTRAP_KEEP_LINES=1` while
regenerating keeps the line tables for a profiling build; never commit that
output. In host builds, the filesystem-free fallback is embedded separately in
`../generated/js_bootstrap.c`. libtilefinch does not compile that file, and
PSP section garbage collection drops its unreferenced arrays.

## Regenerating

This README is the home of the regeneration rule. After editing any
`src/bootstrap/*.js` file or `sources.def`, regenerate **both** generated C
files and the manifest from a host build tree:

```sh
cmake --build build-preset-release --target regenerate_tilefinch_bootstrap
```

That target rewrites `../generated/js_bootstrap.c` and
`../generated/js_bootstrap_bytecode.c` and derives `generated.sha256` from the
exact authored and generated tree. Never edit `generated.sha256` by hand, and
commit the three files with the source change.

The generator embeds a compacted copy of each source (indentation, trailing
whitespace, and comments removed; newlines kept) and refuses to emit unless
the compacted text compiles to the same bytecode as the authored file. It
records that compacted text's length and FNV-1a hash beside every bytecode
program, so runtime bytecode admission is tied to the embedded source bytes.

### Test probes

Host and validation realms publish test-only probes: counters, census
getters and hooks that host tests and the lab read, enabled by the host's
`__tilefinchTestProbes` flag. The shipping PSP build carries none of that
code. Documented page API is not a probe: every realm keeps
`__tilefinchWebGLDiagnostics` with its read-only shader refusal and warning
counts ([WEBGL.md](../../docs/WEBGL.md)), and only a test-probe realm swaps
in the full counter object and the draw-phase profiler switch. Every probe
site sits in a region of its own lines:

```js
  //#if TEST_PROBES
  if (globalThis.__tilefinchTestProbes) ...
  //#endif
```

The directives are line comments, so the authored file is the host and
validation program. For the shipping build the generator blanks every line
of each region, the directive lines included, and keeps the newlines, so
both copies have the same lines. A directive is exactly `//#if TEST_PROBES`
or `//#endif` on a line of its own (indentation allowed). The generator
refuses, rather than guesses at, anything that looks like one but is not:

- any other `//#` line, a nested `//#if`, an `//#endif` without its `//#if`,
  and an `//#if` never closed;
- `// #if TEST_PROBES` or `// #endif`, with a blank after `//`: it is not
  read as a directive, so the region would ship;
- a directive after code on the same line;
- a directive line inside a template literal, a string or a block comment,
  where blanking the line would change the program.

It refuses to emit, too, when the shipping copy of any module still names
the probes (`testProbes` in any case, after compaction) or any other
test-only state listed in `shipping_forbidden_names.def` (as a whole
identifier, in strings too): a site outside a region would ship, or would
read an alias whose definition a region removed. A name that leaves the
test-only list must leave that file in the same change.

Last, it refuses a region that declares a binding (`var`, `let`, `const`,
a function, class, parameter or catch binding) which code outside the
regions still reads: the shipping copy would throw a `ReferenceError`
there. It compiles each copy of the module with the region's names
declared around it and compares the result with fresh names in their
place, so it finds exactly the names each copy reads as free variables; a
name free in the shipping copy but not in the full one lost its declaration
with a region. This does not see shadowing of another binding, a name that
is already free elsewhere in the same module, or a region assignment to
a global property (`globalThis.x = ...`) that code outside reads as `x`.
`tilefinch-bootstrap-shipping-realm-tests` is the
backstop for those: it boots realms from the shipping copy and runs a page
that uses every module with a region. `tilefinch-bootstrap-generator-refusal-tests`
checks that each refusal above fires.

Both copies are in the generated files, selected by
`TILEFINCH_BOOTSTRAP_TEST_PROBES` (`../js_runtime_internal.h`), which is
defined wherever `JS_RT_TEST_INSTRUMENTS` is. A module the regions touch
has two bytecode arrays and, in `../generated/js_bootstrap.c`, two spellings
of each line that differs. The shipping atom table holds a placeholder (an
atom no source names) for each atom only the regions named, so every other
atom keeps its index; the modules without regions then serialize to the
same bytes in both copies except the table hash in their header, and share
one array. `tilefinch-bootstrap-shipping-copy-tests` and
`tilefinch-bootstrap-full-copy-tests` compile the generated files outside
`tilefinch_core` as each build does, and check that only the full copy names
the probes and the test-only names and that every module restores under
its copy's table.

Host builds of `tilefinch_core` with `PSP_BROWSER_BUILD_TESTS=ON` also carry
the shipping copy under other names. `../js_bootstrap_shipping_twin.c`
compiles the generated files again with `TILEFINCH_BOOTSTRAP_SHIPPING_COPY`
and a `TILEFINCH_BOOTSTRAP_SYMBOL` that renames every symbol they define. A host
test that sets `ScriptRuntimeOptions.shipping_bootstrap_copy` gets a realm
that pins the shipping atom table and evaluates the shipping copy of every
module, as the PSP does; `script_runtime_shipping_bootstrap_modules()`
counts them. A PSP build must not define `TILEFINCH_BOOTSTRAP_SHIPPING_COPY`
(`../js_runtime_internal.h` stops it): a validation EBOOT would then run the
shipping copy under natives that still publish the probes.

Host and PSP builds both make `tilefinch_core` depend on
`check_tilefinch_bootstrap_generated`, so a stale artifact fails the next core
build either way. They check different things:

| Build | Check |
|---|---|
| host | the generator's `--check` mode compares the bytecode, and the manifest is verified |
| PSP | the manifest only: the cross toolchain cannot run the host QuickJS generator |

A hand-edited manifest would pass the PSP check; the host check exists to
catch it. The host build hashes the complete source and artifact set on every
invocation, and reuses a successful bytecode comparison only while the
manifest contents, the generator executable, and the verification
implementation are unchanged, so C-only edits do not recompile JavaScript.
Never replace this content identity with timestamp-only stamps. The
`tilefinch-bootstrap-generated-check` CTest always regenerates temporary
copies and compares them, without the memo.

## Module boundaries

The current files intentionally retain the bootstrap's established logical
boundaries. Moving APIs between modules or changing runtime order should be a
separate, behavior-reviewed change.

Canvas, IndexedDB, CSS motion, bounded Streams, bounded capability probes,
DOM traversal (NodeFilter, TreeWalker, NodeIterator, their Document
factories, and the point hit-test APIs) and the CSSOM rule objects
(`cssom-rules.js`: CSSRule
and its subclasses, built the first time a page reads a sheet's `cssRules`
or names a rule interface) are ROM-backed on-demand modules. The capability module exposes the Web Speech
shape with an empty engine and a Media Source shape that advertises no
supported byte-stream types; it does not pretend the PSP implements either
pipeline. Their standards-visible globals and Canvas prototype entries begin
as configurable accessors; the first read, write, Canvas dimension operation,
or (for `motion.js`) a layout that found animations, `Element.animate()` or a
transition listener synchronously evaluates the corresponding bytecode,
replaces the accessors with the normal implementation, and continues the
original operation. This keeps feature detection honest without charging every
page realm for uncommon stateful APIs or the animation clock.
Window messaging's bounded structured-clone wire (`frame-clone.js`, the
encoder and decoder every `postMessage()` between windows and frames uses)
is built the first time a realm posts or receives such a message; it has
no global names of its own, so `platform.js` asks for it through a private
native, as the form collections and typed form-value conversions, secondary documents and CSSOM rule
modules do. The layout-less `getBoundingClientRect()` fallback
(`geometry.js`, for an element native layout holds no authoritative box
for) is built the same way, through a private native from `dom.js`, on
the first such measurement, and so are constraint validation's checks and
messages (`validation.js`, from `platform.js`), on the first validity read
or check, and script-side detached documents (`detached-documents.js`, from
`platform.js`: XML documents, `new Document()`, the template contents
owner), on the first one a realm makes. `frame-content.js`, from
`frames.js`, holds what the page sees of its frames and writes into them
(Location, viewport, written documents), built with the first frame window.
Those private natives are deleted before page script, and each consumer takes its factory off the global right
after loading it (the rule is in Interface snapshot in
`docs/engineering/JS_RUNTIME.md`). These modules were moved out of an eager
module for source or heap headroom, so the generator pins their atoms with the
eager modules' (`sources.def`): the atoms were resident already, and the
modules run from ROM when they load.

The separate `dom-attributes.js` module handles namespace-aware writes,
Attr node insertion, and copying namespace mirrors. Ordinary HTML
attribute reads, writes, and clones do not load it. The private lazy hook
publisher delivers its factory, and module-only atoms stay out of the
eager table.

`subtle-crypto.js` holds the SubtleCrypto operations other than `digest`
and `CryptoKey`'s attributes. `compat.js` keeps `digest` and a `CryptoKey`
whose constructor throws, and the first read of `crypto.subtle` loads the
module through a private native, takes its factory off the global, as the
frame-clone pattern above does, and lets it add the members before the read
returns. Its atoms are its own, so they are not pinned.

`cssom-values.js` holds the text rules of the CSSOM: how a value serializes,
which longhands a shorthand sets and when they read as one again, and the
computed values that are derived from others (shorthands, flow-relative
names, properties nothing draws). `cssom.js` answers plain numbers, keywords
and stored text itself, and `platform.js` answers what the native reader
serializes, so few pages load it. `cssom.js` hands it to `platform.js` and
`custom-elements.js` through a private accessor that is gone before page
script. Its atoms are its own, so they are not pinned.

`event-source.js` (`EventSource`), `file-reader.js` (`FileReader`),
`gpu.js` (`GPU`, `WGSLLanguageFeatures` and navigator.gpu's object) and
`multiplayer.js` (the channel behind `navigator.tilefinchMultiplayer`) hold
APIs few pages use, moved out of `compat.js` and `platform.js`. The three
globals' first read loads their module, as for Streams. `platform.js` keeps
navigator.gpu's getter, which loads `gpu.js` through a private native in a
secure context, and the module hands it the object through its hook
publisher. `compat.js` keeps the frozen `navigator.tilefinchMultiplayer`
object; its first `host()`, `join()` or `discover()` loads the module
through a private native and takes the channel factory off the global, as
the frame-clone pattern above does. The EventSource and multiplayer
delivery hooks and the FileReader worker-abort hook are reserved before
page script and set by their module (`hardening.js`). The host lends
`event-source.js` dom.js's private share, and `file-reader.js` the share
and the trusted-event marker, for their evaluation only. Their atoms are
their own, so they are not pinned. A dedicated Worker's realm builds its
`FileReader` and `navigator.gpu` from its owner's, so creating a Worker
loads `file-reader.js` and, in a secure context, `gpu.js` in the owner.
Each module hands its constructors to `hardening.js`'s captured table as it
loads, and a Worker reads these shared names there, not from the owner's
globals. A load a Worker or navigator.gpu starts leaves deleted a global
the page deleted first. If a module fails to load, navigator.gpu reads
undefined and a Worker starts without that interface.

A lazy module runs after the interface snapshot, so it declares nothing at
its top level: it is one function expression or call that publishes through
`globalThis`, and the engine refuses a top-level declaration (see Interface
snapshot in `docs/engineering/JS_RUNTIME.md`).
`TILEFINCH_TRACE_JS_STARTUP=1` reports heap bytes after each eager or lazy
module. Regression tests require an ordinary realm to start with zero lazy
module loads, then verify that each first-use boundary activates only its
requested module and preserves the relevant API behavior.

The Streams boundary is intentionally below `Request`, `Response`, `Blob`, and
the fetch pipeline: those eager API definitions mention stream constructors
only inside callable methods. The first actual stream body or direct Streams
constructor access activates `streams.js`; pages which use neither retain only
the small configurable accessors. The bounded stream behavior is tested through
both the unloaded and first-use paths. Stream queues follow the page's queuing
strategy (one chunk by default) for `desiredSize` and pull backpressure, and
are bounded by the realm's free heap, not a chunk count: once 256 KiB is
queued (1 MiB for compression streams), each further step of that size checks
that the realm keeps that much heap free, and a queue that would not errors
its stream with a `RangeError`.

The engine applies CSS animations in the cascade
(`src/style_sheet/animations.c`). `motion.js` turns their clock, sends their
events and watches for stylesheet transitions; it learns an element, an
animation name and times, never a rule. Inline transitions and
`Element.animate()` live in `cssom.js` and share one effect clock, which
draws often for an effect's first seconds, then rarely, and stops drawing
what nobody can see.

The authored JavaScript was mechanically formatted once with the default
Prettier 3.6.2 rules. Prettier is not a project dependency or a build step;
future edits should preserve the surrounding readable style without requiring
a formatter run for every change.
