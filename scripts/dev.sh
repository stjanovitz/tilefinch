#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
action=${1:-build}
if [ "$#" -gt 0 ]; then shift; fi

jobs=${PSP_BROWSER_JOBS:-}
if [ -z "$jobs" ]; then
    jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || true)
fi
if [ -z "$jobs" ]; then jobs=4; fi

# Only the ordinary edit loop supplies a default. Keep explicit CTest
# settings (including reservations from compute.py) and release gates intact.
case "$action" in
    test|focus)
        if [ "${CTEST_PARALLEL_LEVEL+x}" != x ]; then
            CTEST_PARALLEL_LEVEL=4
            for limit in "$jobs" "${CMAKE_BUILD_PARALLEL_LEVEL:-}"; do
                case "$limit" in
                    1|2|3)
                        if [ "$limit" -lt "$CTEST_PARALLEL_LEVEL" ]; then
                            CTEST_PARALLEL_LEVEL=$limit
                        fi
                        ;;
                esac
            done
            export CTEST_PARALLEL_LEVEL
        fi
        ;;
esac

fast_build_dir=${PSP_BROWSER_BUILD_DIR:-"$root/build-dev"}
release_build_dir=${PSP_BROWSER_RELEASE_BUILD_DIR:-"$root/build-release"}
dependency_source_build=${PSP_BROWSER_DEP_SOURCE_BUILD:-"$fast_build_dir"}
build_dir=$fast_build_dir

find_dependency_source() {
    dependency=$1
    for candidate in \
        "$dependency_source_build" \
        "$root/build-dev" \
        "$root/build-preset-release" \
        "$root/build"
    do
        source_path=$candidate/_deps/$dependency-src
        if [ -f "$candidate/CMakeCache.txt" ]; then
            cached_source=$(awk -v dependency="$dependency" '
                BEGIN {
                    key = "FETCHCONTENT_SOURCE_DIR_" toupper(dependency) ":PATH="
                }
                index($0, key) == 1 {
                    print substr($0, length(key) + 1)
                    exit
                }
            ' "$candidate/CMakeCache.txt")
            if [ -d "$cached_source" ]; then source_path=$cached_source; fi
        fi
        if [ -d "$source_path" ]; then
            printf '%s\n' "$source_path"
            return 0
        fi
    done
    return 0
}

configure_common() {
    set -- "$@" \
        -DPSP_BROWSER_BUILD_TESTS=ON

    lexbor_source=$(find_dependency_source lexbor)
    stb_source=$(find_dependency_source stb)
    nanosvg_source=$(find_dependency_source nanosvg)
    dejavu_source=$(find_dependency_source dejavu_fonts)
    if [ -n "$lexbor_source" ]; then
        set -- "$@" "-DFETCHCONTENT_SOURCE_DIR_LEXBOR=$lexbor_source"
    fi
    if [ -n "$stb_source" ]; then
        set -- "$@" "-DFETCHCONTENT_SOURCE_DIR_STB=$stb_source"
    fi
    if [ -n "$nanosvg_source" ]; then
        set -- "$@" "-DFETCHCONTENT_SOURCE_DIR_NANOSVG=$nanosvg_source"
    fi
    if [ -n "$dejavu_source" ]; then
        set -- "$@" "-DFETCHCONTENT_SOURCE_DIR_DEJAVU_FONTS=$dejavu_source"
    fi
    cmake -S "$root" -B "$build_dir" "$@"
    cmake -E touch "$build_dir/.tilefinch-dev-configured"
}

configure_fast() {
    configure_common \
        -DCMAKE_BUILD_TYPE=Debug \
        "-DCMAKE_C_FLAGS_DEBUG=-O0 -g0"
}

configure_release() {
    configure_common -DCMAKE_BUILD_TYPE=Release
}

cmake_inputs_changed() {
    stamp=$1/.tilefinch-dev-configured
    if [ ! -f "$stamp" ] \
        || [ "$root/CMakeLists.txt" -nt "$stamp" ] \
        || [ "$root/scripts/dev.sh" -nt "$stamp" ]; then
        return 0
    fi
    newer=$(find "$root/cmake" "$root/patches" -type f \
        -newer "$stamp" -print -quit)
    [ -n "$newer" ]
}

ensure_fast() {
    if cmake_inputs_changed "$build_dir"; then
        configure_fast
    fi
}

ensure_release() {
    build_dir=$release_build_dir
    if cmake_inputs_changed "$build_dir"; then
        configure_release
    fi
}

build_targets() {
    cmake --build "$build_dir" --target "$@" -j "$jobs"
}

run_tests() {
    build_targets tilefinch-test-binaries
    ctest --test-dir "$build_dir" --output-on-failure
}

run_unit_suite() {
    suite=${1:-core}
    if [ "$suite" = "layout" ]; then
        build_targets tilefinch-layout-tests
        "$build_dir/tilefinch-layout-tests"
        return
    fi
    build_targets tilefinch-tests
    "$build_dir/tilefinch-tests" --filter "$suite"
    if [ "$suite" = "core" ]; then
        build_targets tilefinch-layout-tests
        "$build_dir/tilefinch-layout-tests"
    fi
}

case "$action" in
    build|interactive)
        ensure_fast
        build_targets psp-browser-interactive-lab
        ;;
    static)
        ensure_fast
        build_targets psp-browser-lab
        ;;
    run)
        ensure_fast
        build_targets psp-browser-interactive-lab
        exec "$build_dir/psp-browser-interactive-lab" "$@"
        ;;
    run-static)
        ensure_fast
        build_targets psp-browser-lab
        exec "$build_dir/psp-browser-lab" "$@"
        ;;
    test)
        ensure_fast
        run_tests
        ;;
    focus)
        query=$build_dir/.cmake/api/v1/query
        if [ ! -f "$query/codemodel-v2" ]; then
            mkdir -p "$query"
            cmake -E touch "$query/codemodel-v2"
            configure_fast
        else
            ensure_fast
        fi
        exec python3 "$root/scripts/focus.py" "$build_dir" "$@" --build-jobs "$jobs"
        ;;
    unit)
        if [ "$#" -gt 1 ]; then
            printf '%s\n' "usage: scripts/dev.sh unit [core|foundation|web-runtime|layout]" >&2
            exit 2
        fi
        ensure_fast
        run_unit_suite "${1:-core}"
        ;;
    psp)
        # Cross-compile ratchet: keeps host-only assumptions out of the
        # engine (docs/engineering/DEVICE_QUALIFICATION.md). Requires PSPDEV to point at a
        # pspdev SDK.
        if [ -z "${PSPDEV:-}" ]; then
            printf '%s
' "psp: export PSPDEV=/path/to/pspdev first" >&2
            exit 2
        fi
        cmake --preset psp
        cmake --build "$root/build-preset-psp" --target \
            tilefinch_core psp-browser-script -j "${PSP_BROWSER_JOBS:-8}"
        printf '%s\n' \
            "psp: interactive EBOOT built for Allegrex"
        ;;
    release)
        ensure_release
        build_targets psp-browser-interactive-lab
        ;;
    release-static)
        ensure_release
        build_targets psp-browser-lab
        ;;
    run-release)
        ensure_release
        build_targets psp-browser-interactive-lab
        exec "$build_dir/psp-browser-interactive-lab" "$@"
        ;;
    test-release)
        ensure_release
        run_tests
        ;;
    verify)
        ensure_release
        run_tests
        verify_base=${TMPDIR:-/tmp}
        verify_root=${verify_base%/}/psp-browser-verify-$$
        "$root/benchmarks/run-async-network.sh" "$build_dir" \
            "$verify_root/async"
        "$root/benchmarks/run-http-replay.sh" "$build_dir" \
            "$verify_root/http-replay"
        "$root/benchmarks/run-client-hint-replay.sh" "$build_dir" \
            "$verify_root/client-hints"
        ;;
    sanitize)
        build_dir=${PSP_BROWSER_SANITIZE_BUILD_DIR:-"$root/build-dev-sanitize"}
        if cmake_inputs_changed "$build_dir"; then
            configure_common \
                -DCMAKE_BUILD_TYPE=Debug \
                "-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer" \
                "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined"
        fi
        build_targets tilefinch-test-binaries
        "$root/scripts/run-sanitizer-tests.sh" "$build_dir"
        ;;
    configure)
        configure_fast
        ;;
    configure-release)
        build_dir=$release_build_dir
        configure_release
        ;;
    *)
        printf '%s\n' \
            "usage: scripts/dev.sh [build|static|run|run-static|unit|focus|test|psp|release|release-static|run-release|test-release|verify|sanitize|configure|configure-release] [arguments...]" >&2
        exit 2
        ;;
esac
