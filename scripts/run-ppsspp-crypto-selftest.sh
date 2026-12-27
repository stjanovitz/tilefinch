#!/bin/sh
# Run the crypto selftest EBOOT under PPSSPP and gate on its result.
#
# The device-side gate for the Allegrex bignum core
# (docs/engineering/PSP_TRANSPORT.md). PPSSPP executes
# madd/maddu and the HI/LO pair faithfully, so mbed TLS's own mpi/rsa/ecp
# selftests plus the baked known-answer vectors are a real check of the
# assembly, not just of the build.
#
# Usage:
#   scripts/run-ppsspp-crypto-selftest.sh [options]
#     --build-dir DIR   PSP build directory (default build-psp-update-proof)
#     --timeout N       seconds to wait for the EBOOT (default 180)
#     --label NAME      tag for the result directory (default: the core
#                       name the EBOOT reports)
#
# Exits 0 only when the EBOOT prints `tilefinch-crypto: outcome=pass` with
# `failures=0`. The full log is copied to
# <build-dir>/ppsspp-crypto-selftest-latest/.
#
# The launch mechanics (isolated HOME, disposable re-signed app bundle,
# LaunchServices on macOS, kill-by-unique---log) are the ones
# scripts/run-ppsspp-network.sh established; this script is deliberately
# the same shape so both age together.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build_dir="$root/build-psp-update-proof"
timeout_seconds=180
label=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --build-dir) build_dir=$2; shift 2 ;;
        --build-dir=*) build_dir=${1#--build-dir=}; shift ;;
        --timeout) timeout_seconds=$2; shift 2 ;;
        --timeout=*) timeout_seconds=${1#--timeout=}; shift ;;
        --label) label=$2; shift 2 ;;
        --label=*) label=${1#--label=}; shift ;;
        -h|--help) sed -n '2,26p' "$0"; exit 0 ;;
        *) printf 'unknown option: %s\n' "$1" >&2; exit 2 ;;
    esac
done

case "$build_dir" in
    /*) ;;
    *) build_dir="$root/$build_dir" ;;
esac

case "$label" in
    .|..|*[!a-zA-Z0-9_.-]*) printf 'invalid result label: %s\n' "$label" >&2; exit 2 ;;
esac
result_root="$build_dir/ppsspp-crypto-selftest-latest"
check_result_root() {
    if [ -L "$result_root" ]; then
        printf 'Refusing a symbolic link as result directory: %s\n' "$result_root" >&2
        exit 2
    fi
}
check_result_root

eboot="$build_dir/crypto-selftest/EBOOT.PBP"
[ -f "$eboot" ] || {
    printf '%s\n' \
        "missing crypto selftest EBOOT: $eboot" \
        "Build it first:  cmake --build $build_dir --target psp-crypto-selftest" >&2
    exit 2
}

ppsspp=${PPSSPP:-}
if [ -z "$ppsspp" ]; then
    ppsspp=$(command -v PPSSPPSDL || true)
fi
[ -n "$ppsspp" ] && [ -x "$ppsspp" ] || {
    printf '%s\n' \
        "PPSSPPSDL was not found. Set PPSSPP=/absolute/path/to/PPSSPPSDL." >&2
    exit 2
}
. "$root/scripts/ppsspp-harness.sh"
ppsspp_detect_bundle
# PPSSPP's OpenGL backend no longer initializes on current macOS; the EBOOT
# then never starts and the run looks like a hang. Nothing measured here
# depends on the host renderer.
graphics_backend="0 (OPENGL)"
[ "$is_darwin" -eq 0 ] || graphics_backend="3 (VULKAN)"

run_base=${TMPDIR:-/tmp}
run_dir=$(mktemp -d "${run_base%/}/tilefinch-ppsspp-crypto.XXXXXX")

ppsspp_prepare_bundle "$run_dir" crypto

home_dir="$run_dir/home"
app_dir="$home_dir/.config/ppsspp/PSP/GAME/TILEFINCH"
emulator_log="$run_dir/ppsspp.log"
emulator_console="$run_dir/ppsspp-console.log"
emulator_stdout="$run_dir/ppsspp-stdout.log"
emulator_stderr="$run_dir/ppsspp-stderr.log"
mkdir -p "$app_dir" "$home_dir/.config/ppsspp/PSP/SYSTEM"
: >"$home_dir/.config/ppsspp/PSP/SYSTEM/controls.ini"
cp "$eboot" "$app_dir/EBOOT.PBP"

{
    printf '%s\n' \
        "[General]" \
        "FirstRun = False" \
        "Enable Logging = True" \
        "AutoRun = True" \
        "[Graphics]" \
        "GraphicsBackend = $graphics_backend" \
        "[SystemParam]" \
        "PSPModel = 1" \
        "PSPFirmwareVersion = 660"
} >"$run_dir/selftest.ini"
cp "$run_dir/selftest.ini" \
    "$home_dir/.config/ppsspp/PSP/SYSTEM/ppsspp.ini"

cleanup() { stop_emulator; }
trap cleanup EXIT HUP INT TERM

printf 'PPSSPP crypto selftest: %s\n' "$eboot"
if [ "$is_darwin" -eq 1 ]; then
    : >"$emulator_stdout"
    : >"$emulator_stderr"
    open -g -n -W \
        --env "HOME=$home_dir" \
        --stdout "$emulator_stdout" \
        --stderr "$emulator_stderr" \
        -a "$ppsspp_bundle" \
        --args \
        --windowed --escape-exit -d \
        "--log=$emulator_log" \
        "--appendconfig=$run_dir/selftest.ini" \
        "$app_dir/EBOOT.PBP" &
else
    HOME="$home_dir" "$ppsspp" \
        --windowed --escape-exit -d \
        "--log=$emulator_log" \
        "--appendconfig=$run_dir/selftest.ini" \
        "$app_dir/EBOOT.PBP" >"$emulator_console" 2>&1 &
fi
emulator_pid=$!

# The EBOOT calls sceKernelExitGame itself, which drops PPSSPP back to its
# game browser rather than quitting, so poll for the sentinel and stop the
# emulator ourselves.
elapsed=0
saw_outcome=0
while kill -0 "$emulator_pid" 2>/dev/null; do
    if grep -q 'tilefinch-crypto: outcome=' "$emulator_log" 2>/dev/null; then
        saw_outcome=1
        stop_emulator
        emulator_pid=
        break
    fi
    if [ "$elapsed" -ge "$timeout_seconds" ]; then
        printf 'timed out after %ss waiting for the selftest\n' \
            "$timeout_seconds" >&2
        stop_emulator
        emulator_pid=
        break
    fi
    sleep 1
    elapsed=$((elapsed + 1))
done
[ -z "${emulator_pid:-}" ] || wait "$emulator_pid" 2>/dev/null || true

core=$(sed -n 's/.*tilefinch-crypto: boot core=\([a-z0-9-]*\).*/\1/p' \
    "$emulator_log" 2>/dev/null | tail -1)
[ -n "$core" ] || core=unknown
[ -n "$label" ] || label=$core

check_result_root
mkdir -p "$result_root"
# A repeated label is not permission to erase an earlier run.
result_dir="$result_root/$label"
if ! mkdir "$result_dir" 2>/dev/null; then
    result_dir=$(mktemp -d "$result_dir.XXXXXX")
fi
sh "$root/scripts/retain-emulator-logs.sh" "$result_dir" \
    "$emulator_log" "$emulator_console" "$emulator_stdout" "$emulator_stderr"
# The EBOOT's own lines, in order, with PPSSPP's log prefix stripped.
sed -n 's/.*\(tilefinch-crypto: .*\)/\1/p' "$emulator_log" 2>/dev/null \
    >"$result_dir/selftest.txt" || true

printf '\n--- %s ---\n' "$label"
cat "$result_dir/selftest.txt" 2>/dev/null || true
printf 'artifacts: %s\n' "$result_dir"

rm -rf "$run_dir"

[ "$saw_outcome" -eq 1 ] || {
    printf '\nFAIL: the selftest never reported an outcome.\n' >&2
    exit 1
}
grep -q 'tilefinch-crypto: outcome=pass' "$result_dir/selftest.txt" || {
    printf '\nFAIL: selftest reported failures.\n' >&2
    exit 1
}
grep -q 'tilefinch-crypto: core=.* failures=0' "$result_dir/selftest.txt" || {
    printf '\nFAIL: selftest failure count is not zero.\n' >&2
    exit 1
}
printf '\ncrypto selftest: PASS (core=%s)\n' "$core"
