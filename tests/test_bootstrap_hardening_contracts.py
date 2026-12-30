#!/usr/bin/env python3
"""Static hardening contracts for browser bootstrap modules, lazy loaders,
trusted JS_Eval sites, and primordial isolation."""

from pathlib import Path
import re
import sys

CLOSURE_INJECTED_LAZY_MODULES = (
    "canvas.js",
    "indexeddb.js",
    "motion.js",
    "worker.js",
    "capabilities.js",
    "intl.js",
    "event-source.js",
    "file-reader.js",
    "range.js",
    "cssom-rules.js",
    "media-capture.js",
    "opfs.js",
    "game-audio.js",
)

ELIMINATED_LAZY_GLOBALS = (
    "__tilefinchInstallWorker",
    "__tilefinchDomShared",
    "__tilefinchHostChannel",
    "__tilefinchTrustedEvent",
    "__tilefinchOpfsCommand",
    "__tilefinchOpfsStorageManager",
    "__tilefinchOpfsWritableStream",
    "__tilefinchMediaCaptureCommand",
    "__tilefinchMediaCaptureHostEvent",
    "__tilefinchMediaCaptureStreamTrack",
    "__tilefinchSuspendGameAudioFromHost",
    "__tilefinchCompleteGameAudioVoice",
    "__tilefinchCssRuleOpen",
    "__tilefinchCanvasAuthorFont",
    "__tilefinchDefaultTimeZone",
    "__tilefinchCollationSettings",
    "__tilefinchCollationCompare",
    "__tilefinchMotionAdvance",
    "__tilefinchQueueCheckpointContinuation",
    "__tilefinchCanvasConfiguredLimit",
    "__tilefinchCanvasNativeSurface",
    "__tilefinchCanvasBitmapSurface",
    "__tilefinchCanvasBitmapImage",
    "__tilefinchCanvasRasterBitmap",
    "__tilefinchCanvasOriginClean",
    "__tilefinchCanvasFont",
    "__tilefinchCanvasPngChecksum",
)

# Lazy modules that must never call `.prototype.<method>.bind(...)` or
# `Function.call.bind(...)` after author code has had a chance to mutate prototypes.
CAPTURED_INTRINSIC_LAZY_MODULES = tuple(sorted(set(CLOSURE_INJECTED_LAZY_MODULES) | {
    "indexeddb.js",
    "traversal.js",
    "range.js",
    "worker.js",
    "streams.js",
    "validation.js",
    "navigation.js",
    "websocket.js",
    "forms.js",
    "geometry.js",
    "shadow.js",
    "documents.js",
    "serialize.js",
    "frame-clone.js",
    "subtle-crypto.js",
    "webgl.js",
    "wasm.js",
    "game-audio.js",
    "gpu.js",
    "multiplayer.js",
    "detached-documents.js",
    "dom-attributes.js",
    "frame-content.js",
    "style-values.js",
    "webgl-interfaces.js",
}))

# Strictly hardened modules where bare `new Set/Map/WeakMap/WeakSet/WeakRef`,
# array spreads `[...x]`, or `for (... of ...)` on internal arrays are forbidden
# unless explicitly annotated `/* primordial-ok */` for spec-mandated author
# iterables.
STRICT_PRIMORDIAL_MODULES = (
    "streams.js",
    "navigation.js",
)

# Explicit allowlist of C files that legitimately invoke JS_Eval() for
# untrusted author code, inline event handlers, test/bench harnesses, or
# user-provided diagnostic classifiers (so JS_EVAL_FLAG_TRUSTED must NOT be set).
# Every other JS_Eval() in src/ and embed/ evaluates browser/embedder code and
# MUST pass JS_EVAL_FLAG_TRUSTED so QuickJS's JS_SnapshotInterfaces() isolates it.
AUTHOR_SCRIPT_EVAL_ALLOWLIST = {
    "src/js_module_loader.c",
    "src/js_runtime/js_runtime_evaluation.c",
    "src/js_runtime/js_runtime_host.c",
    "src/js_runtime/js_runtime_loop.c",
    "src/js_bench.c",
}


def strip_comments(source: str) -> str:
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    source = re.sub(r"//[^\n]*", "", source)
    return source


def strip_js_comments_and_strings(source: str) -> str:
    """Lexical stripper that replaces JS comments, strings, and template text
    with spaces while preserving newlines and `/* primordial-ok */` markers."""
    out: list[str] = []
    i = 0
    n = len(source)
    while i < n:
        ch = source[i]
        nxt = source[i + 1] if i + 1 < n else ""
        if ch == "/" and nxt == "*":
            end = source.find("*/", i + 2)
            if end < 0:
                end = n - 2
            block = source[i : end + 2]
            if "primordial-ok" in block:
                out.append("/* primordial-ok */")
            else:
                out.append("\n" * block.count("\n"))
            i = end + 2
        elif ch == "/" and nxt == "/":
            end = source.find("\n", i + 2)
            if end < 0:
                end = n
            if "primordial-ok" in source[i:end]:
                out.append("/* primordial-ok */")
            i = end
        elif ch in ("'", '"', "`"):
            quote = ch
            out.append(quote)
            i += 1
            while i < n:
                c = source[i]
                if c == "\\" and i + 1 < n:
                    if source[i + 1] == "\n":
                        out.append("\n")
                    i += 2
                    continue
                if c == quote:
                    out.append(quote)
                    i += 1
                    break
                if c == "\n":
                    out.append("\n")
                i += 1
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def check_closure_injected_modules(bootstrap: Path) -> list[str]:
    failures: list[str] = []
    forbidden_re = re.compile(
        r"globalThis\.(?:" + "|".join(re.escape(n) for n in ELIMINATED_LAZY_GLOBALS) + r")\b"
    )
    for name in CLOSURE_INJECTED_LAZY_MODULES:
        path = bootstrap / name
        text = path.read_text()
        code = strip_comments(text).strip()
        if not re.match(r"^\(\s*\(", code):
            failures.append(
                f"{name}: closure-injected lazy module must begin with an installer arrow function ((...) => {{ ... }})"
            )
        if code.endswith(")();"):
            failures.append(
                f"{name}: closure-injected lazy module must return its installer closure, not self-invoke ()"
            )
        for match in forbidden_re.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{name}: references eliminated lazy global {match.group(0)} (approx code line {line})"
            )
    return failures


def strip_c_comments_and_strings(source: str) -> str:
    """Replace C comments and string/char literals with spaces, preserving newlines."""
    out: list[str] = []
    i = 0
    n = len(source)
    while i < n:
        ch = source[i]
        nxt = source[i + 1] if i + 1 < n else ""
        if ch == "/" and nxt == "*":
            end = source.find("*/", i + 2)
            if end < 0:
                end = n - 2
            out.append("\n" * source[i : end + 2].count("\n"))
            i = end + 2
        elif ch == "/" and nxt == "/":
            end = source.find("\n", i + 2)
            if end < 0:
                end = n
            i = end
        elif ch in ('"', "'"):
            quote = ch
            out.append(" ")
            i += 1
            while i < n:
                c = source[i]
                if c == "\\" and i + 1 < n:
                    if source[i + 1] == "\n":
                        out.append("\n")
                    i += 2
                    continue
                if c == quote:
                    out.append(" ")
                    i += 1
                    break
                if c == "\n":
                    out.append("\n")
                i += 1
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def check_captured_intrinsics(bootstrap: Path) -> list[str]:
    failures: list[str] = []
    proto_bind_re = re.compile(
        r"(?:\.prototype\.[A-Za-z0-9_$]+\.bind|Function\.call\.bind)\s*\("
    )
    for name in CAPTURED_INTRINSIC_LAZY_MODULES:
        path = bootstrap / name
        if not path.exists():
            continue
        code = strip_js_comments_and_strings(path.read_text())
        for match in proto_bind_re.finditer(code):
            failures.append(
                f"{name}: calls {match.group(0)} lazily instead of using pre-bound intrinsics from __tilefinchEventInterfaces"
            )
    return failures


def check_strict_primordial_modules(bootstrap: Path) -> list[str]:
    failures: list[str] = []
    patterns = (
        (re.compile(r"\bnew\s+(?:Set|Map|WeakMap|WeakSet|WeakRef)\s*\("),
         "bare mutable collection constructor (use primordials.Safe* instead)"),
        (re.compile(r"\[\s*\.\.\."),
         "array spread invokes mutable Array.prototype[Symbol.iterator]"),
        (re.compile(r"\bfor\s*\([^;\n]*\bof\b"),
         "for..of invokes mutable Symbol.iterator (use indexed loop or annotate /* primordial-ok */)"),
        (re.compile(r"\.(?:then|catch)\s*\("),
         "unhardened .then()/.catch() invokes mutable Promise.prototype methods (use promiseThen(...))"),
        (re.compile(r"\.(?:push|shift|unshift|splice)\s*\("),
         "unhardened array mutation method (use captured push/shift/unshift/splice or indexed assignment)"),
    )
    for name in STRICT_PRIMORDIAL_MODULES:
        code = strip_js_comments_and_strings((bootstrap / name).read_text())
        for lineno, line in enumerate(code.splitlines(), 1):
            if "primordial-ok" in line:
                continue
            for regex, message in patterns:
                if regex.search(line):
                    failures.append(f"{name}:{lineno}: {message}")
    return failures


def check_internal_collection_safety(bootstrap: Path) -> list[str]:
    """Ensure canvas.js, cssom.js, and hardening.js keep Safe* collections,
    frozen Safe* constructors, and private host capabilities isolated even when
    TILEFINCH_JS_INTERFACE_SNAPSHOT=0."""
    failures: list[str] = []
    canvas_code = strip_js_comments_and_strings((bootstrap / "canvas.js").read_text())
    if "SafeWeakMap" not in canvas_code or "SafeMap" not in canvas_code:
        failures.append("canvas.js: must bind internal WeakMap/Map registries from primordials.SafeWeakMap/SafeMap")
    for forbidden in (
        r"\bpixelReaders\.(?:includes|push|some)\s*\(",
        r"\bpendingCommits\.(?:includes|push|findIndex)\s*\(",
        r"\[\s*\.\.\.\s*pixelReaders\b",
        r"\bfor\s*\([^;\n]*\bof\s+imageSnapshots\b",
    ):
        if re.search(forbidden, canvas_code):
            failures.append(f"canvas.js: unhardened array/iterator operation on internal registry ({forbidden})")

    cssom_code = strip_js_comments_and_strings((bootstrap / "cssom.js").read_text())
    for required in (
        "freezeObject(Safe)",
        "activeEffects = new SafeMap()",
        "livePlayers = new SafeSet()",
        "restingOf = new SafeWeakMap()",
    ):
        if required not in cssom_code:
            failures.append(f"cssom.js: missing hardened internal collection invariant `{required}`")
    if re.search(r"\bnew\s+(?:Map|Set|WeakMap|WeakSet|WeakRef)\s*\(", cssom_code):
        failures.append("cssom.js: uses unhardened mutable collection constructor instead of Safe*")
    if re.search(r"\bactiveEffects\.keys\s*\(", cssom_code):
        failures.append("cssom.js: activeEffects.keys() invokes mutable %MapIteratorPrototype%.next (use activeEffects.forEach)")

    hardening_code = strip_js_comments_and_strings((bootstrap / "hardening.js").read_text())
    if "captured.setFontRules" in hardening_code:
        failures.append("hardening.js: must not expose setFontRules on public __tilefinchEventInterfaces")
    if "captured.ownKeys = nativeOwnKeys" in hardening_code:
        failures.append("hardening.js: must expose filtered reflectedOwnKeys on captured.ownKeys, not unfiltered nativeOwnKeys")
    return failures


def check_trusted_js_eval(root: Path) -> list[str]:
    """Every browser/embedder JS_Eval()/JS_EvalThis() outside the explicit
    author-script allowlist must pass JS_EVAL_FLAG_TRUSTED so QuickJS's
    interface snapshot isolates it from author prototype/global mutations."""
    failures: list[str] = []
    eval_re = re.compile(r"\bJS_Eval(?:This)?\s*\(")
    for base in (root / "src", root / "embed", root / "frontends"):
        if not base.exists():
            continue
        paths = sorted(
            p for ext in ("*.c", "*.inc", "*.h", "*.cpp") for p in base.rglob(ext)
        )
        for path in paths:
            rel = path.relative_to(root).as_posix()
            if rel in AUTHOR_SCRIPT_EVAL_ALLOWLIST:
                continue
            text = strip_c_comments_and_strings(path.read_text())
            for match in eval_re.finditer(text):
                # Capture the JS_Eval*(...) call up to its matching closing paren.
                start = match.end()
                depth = 1
                i = start
                while i < len(text) and depth > 0:
                    if text[i] == "(":
                        depth += 1
                    elif text[i] == ")":
                        depth -= 1
                    i += 1
                call_args = text[start : i - 1]
                # Worker author-script evaluation in js_runtime_bootstrap.c:
                # only module-worker (`operation == 1`) and untrusted classic/timer
                # worker scripts (final `else` branch) run untrusted code.
                if rel == "src/js_runtime/js_runtime_bootstrap.c":
                    prefix = text[max(0, match.start() - 120) : match.start()]
                    is_worker_author_module = (
                        "JS_EVAL_TYPE_MODULE" in call_args
                        and "JS_EVAL_FLAG_COMPILE_ONLY" in call_args
                    )
                    is_worker_author_classic = (
                        "realm, source, source_length, url" in call_args
                        and "} else {" in prefix
                        and "operation == 3" not in prefix
                    )
                    if is_worker_author_module or is_worker_author_classic:
                        continue
                if "JS_EVAL_FLAG_TRUSTED" not in call_args:
                    line = text.count("\n", 0, match.start()) + 1
                    failures.append(
                        f"{rel}:{line}: {match.group(0)}...) omits JS_EVAL_FLAG_TRUSTED (add flag or explicitly allowlist author-script entry point)"
                    )
    return failures


def check_eager_transient_cleanup(bootstrap: Path) -> list[str]:
    failures: list[str] = []
    allowed_owners = {
        "__tilefinchFrameScope": ("frames.js", ("frames.js",)),
        "__tilefinchBindFrameRealm": ("frames.js", ("frames.js",)),
        "__tilefinchLazyLoading": ("hardening.js", ("hardening.js",)),
        "__tilefinchSetFontRules": ("hardening.js", ("hardening.js", "custom-elements.js")),
        "__tilefinchSetNodeIteratorHooks": ("hardening.js", ("hardening.js", "dom.js")),
        "__tilefinchSetDOMAttributesFactory": ("hardening.js", ("hardening.js", "dom.js")),
        "__tilefinchSetNavigationFactory": ("hardening.js", ("hardening.js", "compat.js")),
        "__tilefinchSetIndexedDBKeySizeReader": ("hardening.js", ("hardening.js", "platform.js")),
        "__tilefinchSetGPUHooks": ("hardening.js", ("hardening.js", "platform.js")),
        "__tilefinchSetLocaleFormat": ("hardening.js", ("hardening.js", "compat.js")),
        "__tilefinchSafeCollections": ("hardening.js", ("hardening.js", "cssom.js")),
    }
    for bridge, (deleter, allowed_files) in allowed_owners.items():
        deleter_code = strip_comments((bootstrap / deleter).read_text())
        if f'"{bridge}"' not in deleter_code and f"'{bridge}'" not in deleter_code:
            failures.append(
                f"{deleter}: expected explicit deletion of transient bridge {bridge}"
            )
        for path in bootstrap.glob("*.js"):
            if path.name in allowed_files:
                continue
            if re.search(rf"globalThis\.{re.escape(bridge)}\b", strip_comments(path.read_text())):
                failures.append(
                    f"{path.name}: accesses transient bridge {bridge} outside {allowed_files}"
                )
    for path in bootstrap.glob("*.js"):
        if "__tilefinchSetCryptoBufferNormalizer" in strip_comments(path.read_text()):
            failures.append(
                f"{path.name}: references eliminated global __tilefinchSetCryptoBufferNormalizer"
            )
    return failures


def check_loader_c_invariants(root: Path) -> list[str]:
    failures: list[str] = []
    loader = (root / "src" / "js_runtime" / "js_runtime_bootstrap.c").read_text()
    if "runtime_lazy_privileges" in loader:
        failures.append(
            "js_runtime_bootstrap.c: runtime_lazy_privileges must stay removed in favor of closure injection"
        )
    if '"__tilefinchInstallWorker"' in loader:
        failures.append(
            "js_runtime_bootstrap.c: __tilefinchInstallWorker global slot must stay removed"
        )
    if '"__tilefinchMediaCaptureHostEvent"' in loader or '"__tilefinchMediaCaptureStreamTrack"' in loader:
        failures.append(
            "js_runtime_bootstrap.c: media-capture exports must return directly from installer, not via globalThis"
        )
    if '"__tilefinchOpfsStorageManager"' in loader or '"__tilefinchOpfsWritableStream"' in loader:
        failures.append(
            "js_runtime_bootstrap.c: OPFS capabilities must pass via private caps object, not globalThis"
        )
    if '"__tilefinchSuspendGameAudioFromHost"' in loader or '"__tilefinchCompleteGameAudioVoice"' in loader:
        failures.append(
            "js_runtime_bootstrap.c: game-audio exports must return directly from installer, not via globalThis"
        )
    return failures


def main() -> int:
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path.cwd()
    bootstrap = root / "src" / "bootstrap"
    failures = []
    failures.extend(check_closure_injected_modules(bootstrap))
    failures.extend(check_captured_intrinsics(bootstrap))
    failures.extend(check_strict_primordial_modules(bootstrap))
    failures.extend(check_internal_collection_safety(bootstrap))
    failures.extend(check_trusted_js_eval(root))
    failures.extend(check_eager_transient_cleanup(bootstrap))
    failures.extend(check_loader_c_invariants(root))
    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print("bootstrap-hardening-contracts: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
