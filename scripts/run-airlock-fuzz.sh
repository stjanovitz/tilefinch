#!/usr/bin/env sh
# Build and run all 12 Tilefinch Airlock LibFuzzer targets under ASan + UBSan.
# Usage:
#   sh scripts/run-airlock-fuzz.sh [RUNS_PER_TARGET] [BUILD_DIR] [CORPUS_DIR]
# Requires a LibFuzzer-capable Clang (Homebrew LLVM on macOS or Clang on Linux).
# When CORPUS_DIR is provided, corpora persist across runs and are pre-seeded
# from tests/fuzz/make_seeds.py on first use.
set -eu

RUNS="${1:-4000}"
BUILD_DIR="${2:-build-fuzz-asan}"
CORPUS_ARG="${3:-}"
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"

if [ -n "${CC:-}" ]; then
    FUZZ_CC="$CC"
elif [ -x /opt/homebrew/opt/llvm/bin/clang ]; then
    FUZZ_CC=/opt/homebrew/opt/llvm/bin/clang
elif command -v clang >/dev/null 2>&1; then
    FUZZ_CC="$(command -v clang)"
else
    echo "error: no LibFuzzer-capable clang found; set CC=..." >&2
    exit 1
fi

SAN_FLAGS="-fsanitize=address,undefined -fsanitize=signed-integer-overflow,integer-divide-by-zero -fno-sanitize=function -fno-sanitize-recover=all -fno-omit-frame-pointer"

cmake -S "$ROOT" -B "$ROOT/$BUILD_DIR" \
    -DCMAKE_C_COMPILER="$FUZZ_CC" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DTILEFINCH_ALLOW_BUILD_DIR=ON \
    -DTILEFINCH_BUILD_FUZZERS=ON \
    -DPSP_BROWSER_BUILD_TESTS=ON \
    -DPSP_BROWSER_USE_COMPILER_CACHE=OFF \
    -DFETCHCONTENT_FULLY_DISCONNECTED="${FETCHCONTENT_FULLY_DISCONNECTED:-OFF}" \
    -DCMAKE_C_FLAGS="$SAN_FLAGS" \
    -DCMAKE_EXE_LINKER_FLAGS="$SAN_FLAGS"

TARGETS="tilefinch-airlock-fuzz-smoke-tests fuzz-css-parser fuzz-clip-shape fuzz-image-decode fuzz-csp-security-gate fuzz-media-demux fuzz-html-layout-render fuzz-js-dom-runtime fuzz-http-cookies-paths fuzz-wasm-module fuzz-stateful-dom-gc fuzz-storage-zip-update fuzz-webgl-reader-svg"
cmake --build "$ROOT/$BUILD_DIR" --target $TARGETS -j8

export ASAN_OPTIONS="detect_leaks=0:abort_on_error=1:halt_on_error=1"
export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"

"$ROOT/$BUILD_DIR/tilefinch-airlock-fuzz-smoke-tests"

DICT="$ROOT/fuzz/dictionaries/web_airlocks.dict"
if [ -n "$CORPUS_ARG" ]; then
    CORPUS_BASE="$CORPUS_ARG"
    mkdir -p "$CORPUS_BASE"
else
    CORPUS_BASE="$(mktemp -d "${TMPDIR:-/tmp}/tilefinch-fuzz-XXXXXX")"
    trap 'rm -rf "$CORPUS_BASE"' EXIT
fi

# Generate fixture-backed seed corpora via tests/fuzz/make_seeds.py when available.
SEED_STAGE="$CORPUS_BASE/_seeds"
if [ -f "$ROOT/tests/fuzz/make_seeds.py" ] && command -v python3 >/dev/null 2>&1; then
    python3 "$ROOT/tests/fuzz/make_seeds.py" "$SEED_STAGE" >/dev/null 2>&1 || true
fi

seed_copy() {
    dst="$1"
    shift
    mkdir -p "$dst"
    for src_name in "$@"; do
        if [ -d "$SEED_STAGE/$src_name" ]; then
            cp -n "$SEED_STAGE/$src_name"/* "$dst"/ 2>/dev/null || true
        fi
    done
}

seed_copy "$CORPUS_BASE/fuzz-css-parser" css
seed_copy "$CORPUS_BASE/fuzz-clip-shape" css
seed_copy "$CORPUS_BASE/fuzz-image-decode" image
seed_copy "$CORPUS_BASE/fuzz-csp-security-gate" http url
seed_copy "$CORPUS_BASE/fuzz-media-demux" mp4 hls ts
seed_copy "$CORPUS_BASE/fuzz-html-layout-render" html
seed_copy "$CORPUS_BASE/fuzz-js-dom-runtime" html
seed_copy "$CORPUS_BASE/fuzz-http-cookies-paths" http url
seed_copy "$CORPUS_BASE/fuzz-wasm-module" misc
seed_copy "$CORPUS_BASE/fuzz-stateful-dom-gc" misc
seed_copy "$CORPUS_BASE/fuzz-storage-zip-update" misc
seed_copy "$CORPUS_BASE/fuzz-webgl-reader-svg" html image

for target in \
    fuzz-css-parser \
    fuzz-clip-shape \
    fuzz-image-decode \
    fuzz-csp-security-gate \
    fuzz-media-demux \
    fuzz-html-layout-render \
    fuzz-js-dom-runtime \
    fuzz-http-cookies-paths \
    fuzz-wasm-module \
    fuzz-stateful-dom-gc \
    fuzz-storage-zip-update \
    fuzz-webgl-reader-svg; do
    mkdir -p "$CORPUS_BASE/$target"
    echo "=== Running $target ($RUNS runs) ==="
    "$ROOT/$BUILD_DIR/$target" "$CORPUS_BASE/$target" \
        -dict="$DICT" \
        -runs="$RUNS" \
        -max_len=8192 \
        -timeout=10 \
        -rss_limit_mb=1024 \
        -print_final_stats=1
done
