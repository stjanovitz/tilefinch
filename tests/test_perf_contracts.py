#!/usr/bin/env python3
"""Static hot-path performance contracts and work-vector tooling checks.

Catches recurring MIPS/PSP-hostile performance regressions before runtime:
  1. No uncached `style_for_node(` inside scroll, hit-test, or render hot paths.
  2. No full-DOM `document_refresh(` inside incremental JS DOM mutation paths.
  3. No transcendental/modulo float helpers (`fmodf`, `powf`, `sinf`, `cosf`,
     `tanf`) and strictly ratcheted `floorf`/`ceilf` counts in pixel rasterizers.
  4. Required zero-feature fast-path guards stay wired (`document_frames_impossible`,
     `viewport_overflow_hidden`, `document_note_text_mutation`, `TILEFINCH_WORK_COUNTS`).
  5. `scripts/compare-work-vector.py` regression detector self-tests pass.
"""

from __future__ import annotations

import importlib.util
from pathlib import Path
import re
import sys

# Files where calling uncached style_for_node() directly is forbidden.
NO_UNCACHED_STYLE_FILES = (
    "src/controller.c",
    "src/layout_hit.c",
)

# Incremental DOM binding files where full-DOM document_refresh() is forbidden.
NO_DOM_REFRESH_FILES = (
    "src/js_dom_bindings.c",
    "src/js_dom/js_dom_mutations.c",
)

# Pixel rasterizer files: forbid fmodf/powf/tanf completely and ratchet
# outer-setup floorf/ceilf and sinf/cosf counts so none creep into per-pixel
# inner loops.
RASTER_FLOAT_FORBIDDEN = ("fmodf", "powf", "tanf")
RASTER_FLOAT_RATCHET = {
    "src/render/render_raster.c": (2, 4),      # (floorf|ceilf, sinf|cosf)
    "src/image_svg_raster.inc": (1, 0),
    "src/image_svg_shadows.inc": (4, 0),
}


def strip_c_comments(source: str) -> str:
    def _blank(match: re.Match) -> str:
        return re.sub(r"[^\n]", " ", match.group(0))

    source = re.sub(r"/\*.*?\*/", _blank, source, flags=re.S)
    source = re.sub(r"//[^\n]*", _blank, source)
    return source


def check_no_uncached_style_in_hot_paths(root: Path) -> list[str]:
    failures: list[str] = []
    targets = list(NO_UNCACHED_STYLE_FILES)
    render_dir = root / "src" / "render"
    if render_dir.is_dir():
        for path in sorted(render_dir.glob("*.c")):
            targets.append(str(path.relative_to(root)))
    pattern = re.compile(r"\bstyle_for_node\s*\(")
    for rel in targets:
        path = root / rel
        if not path.is_file():
            failures.append(f"missing hot-path file: {rel}")
            continue
        code = strip_c_comments(path.read_text(encoding="utf-8"))
        for match in pattern.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: uncached style_for_node() forbidden in scroll/"
                "hit-test/render hot path; cache the property on LayoutDocument "
                "or reuse the layout style cache"
            )
    return failures


def check_no_document_refresh_in_incremental_dom(root: Path) -> list[str]:
    failures: list[str] = []
    pattern = re.compile(r"\bdocument_refresh\s*\(")
    for rel in NO_DOM_REFRESH_FILES:
        path = root / rel
        if not path.is_file():
            failures.append(f"missing incremental DOM file: {rel}")
            continue
        code = strip_c_comments(path.read_text(encoding="utf-8"))
        for match in pattern.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: full-DOM document_refresh() forbidden in "
                "incremental JS DOM path; use document_note_text_mutation() or "
                "scoped invalidation"
            )
    return failures


def check_rasterizer_float_math(root: Path) -> list[str]:
    failures: list[str] = []
    forbidden_re = re.compile(
        r"\b(?:" + "|".join(RASTER_FLOAT_FORBIDDEN) + r")\s*\("
    )
    floor_ceil_re = re.compile(r"\b(?:floorf|ceilf)\s*\(")
    trig_re = re.compile(r"\b(?:sinf|cosf)\s*\(")
    for rel, (max_fc, max_trig) in RASTER_FLOAT_RATCHET.items():
        path = root / rel
        if not path.is_file():
            failures.append(f"missing rasterizer file: {rel}")
            continue
        code = strip_c_comments(path.read_text(encoding="utf-8"))
        for match in forbidden_re.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: expensive float math '{match.group(0).strip()}' "
                "forbidden in pixel rasterizer (use fixed-point / LUT / integer math)"
            )
        fc_count = len(floor_ceil_re.findall(code))
        if fc_count > max_fc:
            failures.append(
                f"{rel}: floorf/ceilf count grew to {fc_count} (ratchet is {max_fc}); "
                "avoid float rounding inside raster inner loops"
            )
        trig_count = len(trig_re.findall(code))
        if trig_count > max_trig:
            failures.append(
                f"{rel}: sinf/cosf count grew to {trig_count} (ratchet is {max_trig}); "
                "keep trig strictly in outer setup, never per-pixel loops"
            )
    return failures


def check_presence_bit_fast_paths(root: Path) -> list[str]:
    failures: list[str] = []
    checks = (
        ("src/navigation/navigation_frames.c", "document_frames_impossible("),
        ("src/controller.c", "viewport_overflow_hidden"),
        ("internal/include/tilefinch/layout.h", "viewport_overflow_hidden"),
        ("src/js_dom/js_dom_mutations.c", "document_note_text_mutation("),
        ("internal/include/tilefinch/work_vector.h", "TILEFINCH_WORK_COUNTS"),
    )
    for rel, needle in checks:
        path = root / rel
        if not path.is_file():
            failures.append(f"missing fast-path file: {rel}")
            continue
        text = path.read_text(encoding="utf-8")
        if needle not in text:
            failures.append(
                f"{rel}: expected zero-feature/fast-path guard '{needle}' missing"
            )
    return failures


def check_compare_work_vector_tool(root: Path) -> list[str]:
    failures: list[str] = []
    script = root / "scripts" / "compare-work-vector.py"
    if not script.is_file():
        return ["missing scripts/compare-work-vector.py"]
    spec = importlib.util.spec_from_file_location("compare_work_vector", script)
    if spec is None or spec.loader is None:
        return ["could not load scripts/compare-work-vector.py"]
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)

    base_log = (
        "tilefinch-work: label=final style.resolutions=100 style.cache_hits=80 "
        "layout.passes=2 js.allocs=500 js.native.foo=10\n"
    )
    good_log = (
        "tilefinch-work: label=final style.resolutions=104 style.cache_hits=70 "
        "layout.passes=2 js.allocs=510 js.native.foo=99\n"
    )
    bad_log = (
        "tilefinch-work: label=final style.resolutions=120 style.cache_hits=80 "
        "layout.passes=2 js.allocs=500 js.native.foo=10\n"
    )
    base = mod.parse_work_records(base_log)["final"]
    good = mod.parse_work_records(good_log)["final"]
    bad = mod.parse_work_records(bad_log)["final"]

    _, reg_good = mod.compare_records(base, good, max_pct=5.0)
    if reg_good:
        failures.append(f"compare-work-vector false positive: {reg_good}")
    _, reg_bad = mod.compare_records(base, bad, max_pct=5.0)
    if len(reg_bad) != 1 or not reg_bad[0].startswith("style.resolutions:"):
        failures.append(f"compare-work-vector missed regression: {reg_bad}")
    for previous, current, keys in [
        (base, {"js.allocs": 500}, None),
        (base, mod.parse_work_records("tilefinch-work: label=final layout.passes=n/a")["final"], {"layout.passes"}),
        (base, good, {"not.a.counter"}),
        ({}, {}, None),
    ]:
        if not mod.compare_records(previous, current, only_keys=keys)[1]:
            failures.append(f"compare-work-vector accepted incomplete evidence: {keys}")
    return failures


def main(argv: list[str]) -> int:
    root = Path(argv[1]).resolve() if len(argv) > 1 else Path(__file__).resolve().parent.parent
    failures: list[str] = []
    failures.extend(check_no_uncached_style_in_hot_paths(root))
    failures.extend(check_no_document_refresh_in_incremental_dom(root))
    failures.extend(check_rasterizer_float_math(root))
    failures.extend(check_presence_bit_fast_paths(root))
    failures.extend(check_compare_work_vector_tool(root))
    if failures:
        sys.stderr.write(
            f"tilefinch-perf-contracts FAILED ({len(failures)} issue(s)):\n"
        )
        for item in failures:
            sys.stderr.write(f"  - {item}\n")
        return 1
    print("tilefinch-perf-contracts: ALL CHECKS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
