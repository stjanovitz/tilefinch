#!/usr/bin/env python3
"""Static QuickJS C-API boundary contracts for src/js_* bridge modules."""

from pathlib import Path
import re
import sys


def strip_c_comments_keep_lines(source: str) -> str:
    def _blank(match: re.Match) -> str:
        return re.sub(r"[^\n]", " ", match.group(0))

    source = re.sub(r"/\*.*?\*/", _blank, source, flags=re.S)
    source = re.sub(r"//[^\n]*", _blank, source)
    return source


def iter_js_bridge_files(root: Path):
    src = root / "src"
    for ext in ("js_*.c", "js_*.inc"):
        for path in sorted(src.glob(ext)):
            yield path
    for sub in ("js_dom", "js_runtime"):
        sub_dir = src / sub
        if not sub_dir.is_dir():
            continue
        for ext in ("*.c", "*.inc", "*.h"):
            for path in sorted(sub_dir.glob(ext)):
                yield path
    embed = root / "embed"
    if embed.is_dir():
        for ext in ("*.c", "*.inc"):
            for path in sorted(embed.glob(ext)):
                yield path


def check_nodiscard_helpers(root: Path) -> list[str]:
    failures: list[str] = []
    header = (root / "src" / "js_runtime_internal.h").read_text()
    required_helpers = (
        "js_rt_define_prop_flags",
        "js_rt_define_field",
        "js_rt_define_index",
        "js_rt_set_field",
        "js_rt_set_index",
        "js_rt_is_array",
        "js_rt_array_length",
    )
    for helper in required_helpers:
        if not re.search(
            rf"JS_RT_NODISCARD\s+\w+\s+{re.escape(helper)}\s*\(", header
        ):
            failures.append(
                f"js_runtime_internal.h: {helper} must be annotated JS_RT_NODISCARD"
            )
    for helper in ("js_rt_throw_type_error_if_clear", "js_rt_fail_exception"):
        if f"{helper}(" not in header:
            failures.append(
                f"js_runtime_internal.h: missing helper {helper}"
            )
    return failures


def check_bridge_files(root: Path) -> list[str]:
    failures: list[str] = []
    # 1. Ban raw JS_IsArray() outside js_runtime_internal.h so -1 from revoked
    # Proxies can never be treated as truthy.
    raw_is_array = re.compile(r"\bJS_IsArray\s*\(")
    # 2. Ban discarding property-definition/assignment exceptions with (void) casts.
    discarded_define = re.compile(
        r"\(\s*void\s*\)\s*(?:JS_DefinePropertyValue(?:Str|Uint32)?|"
        r"JS_SetProperty(?:Str|Uint32)?|"
        r"js_rt_define_(?:field|index|prop_flags)|js_rt_set_(?:field|index))\s*\("
    )
    # 3. Ban bare `return JS_EXCEPTION;` in argc / bridge / runtime null guards
    # where QuickJS has NOT thrown an exception onto the context.
    bare_guard_exception = re.compile(
        r"if\s*\([^;{]*?(?:\bargc\s*<|\b(?:bridge|runtime|host)\s*==\s*NULL)[^;{]*?\)\s*"
        r"(?:\{\s*)?return\s+JS_EXCEPTION\s*;"
    )
    for path in iter_js_bridge_files(root):
        rel = path.relative_to(root)
        code = strip_c_comments_keep_lines(path.read_text())
        for match in raw_is_array.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: raw JS_IsArray() call; use js_rt_is_array() or js_rt_array_length()"
            )
        for match in discarded_define.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: discards property-definition return value with (void) cast"
            )
        for match in bare_guard_exception.finditer(code):
            snippet = match.group(0)
            if "JS_HasException" in snippet or "JS_IsException" in snippet:
                continue
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: bare `return JS_EXCEPTION;` in non-throwing guard: {snippet.strip()}"
            )
    return failures


def check_security_gate_routing(root: Path) -> list[str]:
    failures: list[str] = []
    required_routes = {
        "src/js_wasm_bridge.c": "tilefinch_security_gate_eval_allowed",
        "src/js_runtime/js_runtime_bootstrap.c": "tilefinch_security_gate_eval_allowed",
        "src/js_fetch_cors.c": "tilefinch_security_gate_corp_allows",
        "src/navigation/navigation_frames.c": "tilefinch_security_gate_frame_ancestors_allowed",
        "src/js_runtime_internal.h": "tilefinch_security_gate_is_secure_context",
        "src/psp_boot_config.c": "tilefinch_security_gate_safe_path",
        "src/session_script_disk.c": "tilefinch_security_gate_safe_path",
    }
    for rel, symbol in required_routes.items():
        text = strip_c_comments_keep_lines((root / rel).read_text())
        if f"{symbol}(" not in text:
            failures.append(
                f"{rel}: security decision must route through {symbol}()"
            )
    return failures


def main() -> int:
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path.cwd()
    failures = []
    failures.extend(check_nodiscard_helpers(root))
    failures.extend(check_bridge_files(root))
    failures.extend(check_security_gate_routing(root))
    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print("js-bridge-contracts: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
