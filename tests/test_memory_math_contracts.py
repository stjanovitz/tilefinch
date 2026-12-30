#!/usr/bin/env python3
"""Static memory-allocation, checked-math, string-safety, and generation-guard contracts."""

from pathlib import Path
import re
import sys

# Airlock decoder/parser/media/raster/layout/render/session/JS-bridge modules
# where unchecked multiplication inside budget_malloc*/budget_realloc* is forbidden.
AIRLOCK_MEMORY_FILES = (
    "embed/streams.inc",
    "src/clip_shape.c",
    "src/content_blocker.c",
    "src/controller.c",
    "src/diagnostic_qr.c",
    "src/font.c",
    "src/game_audio.c",
    "src/host_media.c",
    "src/image.c",
    "src/image_decode.c",
    "src/image_inline_svg.inc",
    "src/image_retarget.c",
    "src/image_svg_shadows.inc",
    "src/js_canvas_bridge.c",
    "src/js_webgl_bridge.c",
    "src/layout_block_grid.c",
    "src/layout_flex.c",
    "src/layout_inline.c",
    "src/layout_table.c",
    "src/media_h264_psp_compat.c",
    "src/media_hls.c",
    "src/media_http.c",
    "src/media_mp3.c",
    "src/media_mp4.c",
    "src/psp_multiplayer.c",
    "src/reader_mode.c",
    "src/render.c",
    "src/render/glyph_raster.inc",
    "src/render/render_overlays.c",
    "src/render/render_raster.c",
    "src/session_cookies.c",
    "src/session_persistence.c",
    "src/session_site_storage.c",
    "src/style_sheet/animations.c",
    "src/style_sheet/style_sheet_parser.c",
    "src/ui_language.c",
    "src/update_manifest.c",
    "src/update_package.c",
    "src/zip_install.c",
)

# Repo-wide ratchets across all non-generated production C/INC/H files in src/
# and embed/ (excluding embed/test-view.c). These ceilings may only decrease.
MAX_REPO_WIDE_RAW_ALLOC_MULS = 205
MAX_REPO_WIDE_STRCPY_CALLS = 49


def strip_c_comments(source: str) -> str:
    def _blank(match: re.Match) -> str:
        return re.sub(r"[^\n]", " ", match.group(0))

    source = re.sub(r"/\*.*?\*/", _blank, source, flags=re.S)
    source = re.sub(r"//[^\n]*", _blank, source)
    source = re.sub(r"(?m)^\s*#\s*define\b(?:[^\n\\]|\\\n)*", _blank, source)
    return source


def iter_production_c_files(root: Path):
    for top in ("src", "embed"):
        base = root / top
        if not base.is_dir():
            continue
        for path in sorted(base.rglob("*")):
            if path.suffix not in (".c", ".inc", ".h"):
                continue
            if "generated" in path.parts:
                continue
            rel = str(path.relative_to(root))
            if rel == "embed/test-view.c":
                continue
            yield rel, path


def check_helpers_present(root: Path) -> list[str]:
    failures: list[str] = []
    budget_h = (root / "internal" / "include" / "tilefinch" / "budget.h").read_text()
    for sym in (
        "budget_alloc_array",
        "budget_alloc_array_category",
        "budget_realloc_array",
        "budget_realloc_array_category",
        "budget_alloc_mul_add",
        "budget_alloc_bytes_mul3_category",
    ):
        if f"{sym}(" not in budget_h:
            failures.append(f"budget.h: missing checked helper {sym}()")

    math_h = (root / "internal" / "include" / "tilefinch" / "integer_math.h").read_text()
    for sym in (
        "tilefinch_checked_add_size",
        "tilefinch_checked_mul_size",
        "tilefinch_checked_mul_size3",
        "tilefinch_checked_mul_add_size",
        "tilefinch_saturating_add_i32",
        "tilefinch_saturating_sub_i32",
        "tilefinch_checked_mul_i32",
    ):
        if f"{sym}(" not in math_h:
            failures.append(f"integer_math.h: missing checked helper {sym}()")

    cursor_h = (root / "internal" / "include" / "tilefinch" / "binary_cursor.h").read_text()
    for sym in (
        "tf_cursor_init",
        "tf_cursor_remaining",
        "tf_cursor_read_slice",
        "tf_cursor_read_bytes",
        "tf_cursor_subcursor",
        "tf_cursor_read_u16_le",
        "tf_cursor_read_u32_be",
        "tf_cursor_read_u64_be",
    ):
        if f"{sym}(" not in cursor_h:
            failures.append(f"binary_cursor.h: missing checked helper {sym}()")
    return failures


def _has_real_mul_in_alloc_call(snippet: str) -> bool:
    cleaned = re.sub(r"sizeof\s*\(\s*\*\s*[A-Za-z0-9_.\->]+\s*\)", "SIZEOF", snippet)
    cleaned = re.sub(r"\(\s*(?:const\s+)?[A-Za-z0-9_]+\s*\*\s*\)", "", cleaned)
    # Strip unary pointer dereferences like `(*length + room)` or `, *length + 1`.
    cleaned = re.sub(r"(?<=[,(+\-?:])\s*\*(?=[A-Za-z_])", " ", cleaned)
    return "*" in cleaned


def check_airlock_allocations(root: Path) -> list[str]:
    failures: list[str] = []
    raw_alloc_mul = re.compile(
        r"\b(?:budget_malloc|budget_realloc|budget_malloc_category|budget_realloc_category|malloc|realloc)\s*\([^;]*\*[^;]*\)"
    )
    airlock_set = set(AIRLOCK_MEMORY_FILES)
    for rel in AIRLOCK_MEMORY_FILES:
        path = root / rel
        if not path.is_file():
            failures.append(f"missing airlock file listed in contract: {rel}")
            continue
        code = strip_c_comments(path.read_text())
        for match in raw_alloc_mul.finditer(code):
            snippet = match.group(0)
            if _has_real_mul_in_alloc_call(snippet):
                if rel == "src/style_sheet/style_sheet_parser.c" and "* sizeof" in snippet:
                    continue
                line = code.count("\n", 0, match.start()) + 1
                flat = " ".join(snippet.split())
                failures.append(
                    f"{rel}:{line}: raw multiplication inside allocation call; "
                    f"use budget_alloc_array*/budget_realloc_array*/budget_alloc_mul_add: {flat}"
                )

    # Repo-wide ratchet so unchecked allocation multiplications outside airlocks
    # can never silently creep upward.
    non_airlock_muls = 0
    for rel, path in iter_production_c_files(root):
        if rel in airlock_set or rel == "src/budget.c":
            continue
        code = strip_c_comments(path.read_text(errors="ignore"))
        for match in raw_alloc_mul.finditer(code):
            if _has_real_mul_in_alloc_call(match.group(0)):
                non_airlock_muls += 1
    if non_airlock_muls > MAX_REPO_WIDE_RAW_ALLOC_MULS:
        failures.append(
            f"repo-wide raw allocation multiplications grew to {non_airlock_muls} "
            f"(ratchet ceiling {MAX_REPO_WIDE_RAW_ALLOC_MULS}); use checked helpers"
        )
    return failures


def check_string_and_snprintf_safety(root: Path) -> list[str]:
    failures: list[str] = []
    banned_str = re.compile(r"\b(strcat|sprintf|vsprintf|gets)\s*\(")
    strcpy_pat = re.compile(r"\bstrcpy\s*\(")
    snprintf_add = re.compile(r"\+=\s*v?snprintf\s*\(")
    unbounded_sscanf = re.compile(r"\bsscanf\s*\([^;]*\"[^\"]*%s[^\"]*\"")

    strcpy_count = 0
    for rel, path in iter_production_c_files(root):
        code = strip_c_comments(path.read_text(errors="ignore"))
        for match in banned_str.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: banned unbounded C string function {match.group(1)}(); use snprintf"
            )
        for match in snprintf_add.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: unchecked `+= snprintf()` can underflow remaining buffer size on truncation"
            )
        for match in unbounded_sscanf.finditer(code):
            line = code.count("\n", 0, match.start()) + 1
            failures.append(
                f"{rel}:{line}: unbounded `%s` in sscanf(); specify a maximum field width"
            )
        strcpy_count += len(strcpy_pat.findall(code))

    if strcpy_count > MAX_REPO_WIDE_STRCPY_CALLS:
        failures.append(
            f"repo-wide strcpy() count grew to {strcpy_count} "
            f"(ratchet ceiling {MAX_REPO_WIDE_STRCPY_CALLS}); use snprintf or bounded copy"
        )
    return failures


def check_generation_guards(root: Path) -> list[str]:
    failures: list[str] = []
    nav_c = strip_c_comments((root / "src" / "navigation.c").read_text())
    if "deferred_image_sheet_generation" not in nav_c:
        failures.append(
            "src/navigation.c: navigation_deferred_target_live must check deferred_image_sheet_generation"
        )
    nav_bg = strip_c_comments(
        (root / "src" / "navigation" / "navigation_background.c").read_text()
    )
    if "visual_batch_sheet_generation" not in nav_bg:
        failures.append(
            "src/navigation/navigation_background.c: visual_batch_targets must be stamped and checked with visual_batch_sheet_generation"
        )
    render_overlays = strip_c_comments(
        (root / "src" / "render" / "render_overlays.c").read_text()
    )
    if "overflow->layout_generation = layout->build_generation" not in render_overlays:
        failures.append(
            "src/render/render_overlays.c: RenderOverflowCache must stamp layout->build_generation"
        )
    if "index->layout_generation == layout->build_generation" not in render_overlays:
        failures.append(
            "src/render/render_overlays.c: RenderOverlayIndex must check layout->build_generation"
        )
    return failures


def main() -> int:
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path.cwd()
    failures = []
    failures.extend(check_helpers_present(root))
    failures.extend(check_airlock_allocations(root))
    failures.extend(check_string_and_snprintf_safety(root))
    failures.extend(check_generation_guards(root))
    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print("memory-math-contracts: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
