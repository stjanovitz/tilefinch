#!/bin/sh
# Offline PPSSPP smoke for the shipping EBOOT, optionally via its launcher:
# opens one installed offline app, with no network and no validation log.
#
# A shipping build writes no log and never exits on its own, so the run lasts
# a fixed time and the evidence is the emulator's: a lossless frame dump (the
# last frame is the verdict), PPSSPP's -d syscall log, and
# tools/check_ppsspp_network.py over that log (outbound must be 0). The launch
# is the same LaunchServices route scripts/run-ppsspp-network.sh uses, with the
# same disposable repair of an invalid Homebrew bundle; PPSSPPSDL is never
# executed directly. See docs/DEVELOPMENT.md#shipping-eboot-smoke.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build_dir="$root/build-preset-psp"
out_dir=
offline_dir=
app_id=1
seconds=60
launcher=0
software_renderer=False
ppsspp=${PPSSPP:-}

usage() {
    printf '%s\n' \
        "usage: scripts/run-ppsspp-shipping-smoke.sh --offline-library DIR [--app-id N] [--build-dir DIR] [--launcher] [--seconds N] [--software-renderer] [--out DIR]" \
        "" \
        "Boots the shipping EBOOT in an isolated PPSSPP home straight into" \
        "https://tilefinch.local/offline/app?id=N from DIR (an offline/ library" \
        "made by tilefinch-offline-library-fixture --web-app) and stops it after" \
        "--seconds (default 60). Results go in a fresh run directory under" \
        "--out (default BUILD_DIR/ppsspp-shipping-smoke); read last-frame.png there." \
        "--launcher uses BUILD_DIR/tilefinch-install/Tilefinch, the staged install tree." \
        "--software-renderer makes canvas/WebGL readback observable to PSP code." \
        "The emulated PSP has Wi-Fi off: the offline app needs no network." \
        "Exit status: 0 when the harness ran cleanly and stayed on loopback," \
        "1 when the run reached past loopback, 2 when the run is unusable" \
        "(including a log the network check cannot read)."
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --offline-library)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            offline_dir=$2; shift 2 ;;
        --app-id)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            app_id=$2; shift 2 ;;
        --build-dir)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            build_dir=$2; shift 2 ;;
        --seconds)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            seconds=$2; shift 2 ;;
        --launcher)
            launcher=1; shift ;;
        --software-renderer)
            software_renderer=True; shift ;;
        --out)
            [ "$#" -ge 2 ] || { usage >&2; exit 2; }
            out_dir=$2; shift 2 ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            usage >&2; exit 2 ;;
    esac
done

case "$app_id" in *[!0-9]*|''|0) usage >&2; exit 2 ;; esac
case "$seconds" in *[!0-9]*|'') usage >&2; exit 2 ;; esac
[ "$seconds" -ge 5 ] || { printf 'use --seconds 5 or more\n' >&2; exit 2; }
[ -n "$offline_dir" ] && [ -f "$offline_dir/library.bin" ] || {
    printf 'no library.bin in the offline library: %s\n' "$offline_dir" >&2
    exit 2
}
offline_dir=$(CDPATH= cd -- "$offline_dir" && pwd)
build_dir=$(CDPATH= cd -- "$build_dir" && pwd)
[ -n "$out_dir" ] || out_dir="$build_dir/ppsspp-shipping-smoke"
case "$out_dir" in /*) ;; *) out_dir="./$out_dir" ;; esac

# The point is the binary people install: refuse a validation-logging build,
# whose entropy policy and boot keys differ (scripts/run-ppsspp-network.sh
# runs those). Ask CMake, so this check and the target use the same truth test.
cmake "-DBUILD_DIR=$build_dir" -P "$root/cmake/CheckPspShippingBuild.cmake" \
    || exit 2
if [ "$launcher" -eq 1 ]; then
    install_tree="$build_dir/tilefinch-install/Tilefinch"
    set -- "$install_tree/EBOOT.PBP" "$install_tree/slot-a/EBOOT.PBP" \
        "$install_tree/slot-a/roots.pem" "$install_tree/slot-a/tilefinch-wasm.prx"
else
    set -- "$build_dir/EBOOT.PBP" "$build_dir/roots.pem" "$build_dir/tilefinch-wasm.prx"
fi
for file; do
    [ -f "$file" ] || { printf 'missing %s\n' "$file" >&2; exit 2; }
done
command -v ffmpeg >/dev/null 2>&1 || {
    printf 'ffmpeg is needed to read the frame dump\n' >&2; exit 2; }

if [ -z "$ppsspp" ]; then
    ppsspp=$(command -v PPSSPPSDL || true)
fi
[ -n "$ppsspp" ] && [ -x "$ppsspp" ] || {
    printf '%s\n' \
        "PPSSPPSDL was not found. Set PPSSPP=/absolute/path/to/PPSSPPSDL." >&2
    exit 2
}
[ "$(uname -s)" = Darwin ] || {
    printf 'this smoke launches PPSSPP through macOS LaunchServices\n' >&2
    exit 2
}
ppsspp_real=$(realpath "$ppsspp" 2>/dev/null || printf '%s' "$ppsspp")
case "$ppsspp_real" in
    *.app/Contents/MacOS/*)
        ppsspp_bundle_source=${ppsspp_real%%.app/Contents/MacOS/*}.app ;;
    *)
        ppsspp_bundle_source=$(
            CDPATH= cd -- "$(dirname -- "$ppsspp_real")/.." 2>/dev/null \
                && pwd
        )/PPSSPPSDL.app ;;
esac
[ -d "$ppsspp_bundle_source" ] || {
    printf '%s\n' \
        "Could not resolve PPSSPPSDL's macOS app bundle; direct execution is unsafe." >&2
    exit 2
}

# A user-selected parent can hold other files, including runs still open
# for inspection. Each invocation owns only its newly created directory.
mkdir -p "$out_dir"
out_dir=$(CDPATH= cd -- "$out_dir" && pwd)
out_dir=$(mktemp -d "$out_dir/run.XXXXXX")
# The isolated PPSSPP home goes under TMPDIR. macOS asks the person before
# an app reads a folder it guards (Documents, Desktop, Downloads, iCloud
# Drive, removable volumes), and a LaunchServices launch from one fails or
# waits on that prompt; use the per-user temporary folder there instead.
physical_dir() ( CDPATH= cd -P -- "$1" 2>/dev/null && pwd -P )
home_base=$(physical_dir "$HOME") || home_base=$HOME
macos_guards() {
    case "$1" in
        "$home_base"/Documents|"$home_base"/Documents/*|\
        "$home_base"/Desktop|"$home_base"/Desktop/*|\
        "$home_base"/Downloads|"$home_base"/Downloads/*|\
        "$home_base/Library/Mobile Documents"|"$home_base/Library/Mobile Documents"/*|\
        /Volumes|/Volumes/*) return 0 ;;
        *) return 1 ;;
    esac
}
run_base=$(physical_dir "${TMPDIR:-/tmp}") || run_base=/tmp
if macos_guards "$run_base"; then
    guarded=$run_base
    # getconf itself honors TMPDIR; unset it for the fallback lookup.
    fallback=$(unset TMPDIR; getconf DARWIN_USER_TEMP_DIR 2>/dev/null) || fallback=
    run_base=$(physical_dir "${fallback:-/tmp}") || run_base=/tmp
    if macos_guards "$run_base" || [ ! -w "$run_base" ]; then run_base=/tmp; fi
    printf 'TMPDIR %s is in a folder macOS guards; using %s\n' \
        "$guarded" "$run_base" >&2
fi
run_dir=$(mktemp -d "$run_base/tilefinch-shipping-smoke.XXXXXX")

# Same disposable repair as scripts/run-ppsspp-network.sh: never mutate the
# installed emulator, and give the copy its own LaunchServices identity.
ppsspp_bundle=$ppsspp_bundle_source
if ! codesign --verify --deep --strict "$ppsspp_bundle" >/dev/null 2>&1; then
    fixed_bundle="$run_dir/PPSSPPSDL.app"
    ditto "$ppsspp_bundle_source" "$fixed_bundle"
    fixed_molten="$fixed_bundle/Contents/Frameworks/libMoltenVK.dylib"
    molten_prefix=$(brew --prefix molten-vk 2>/dev/null || true)
    molten_dylib="$molten_prefix/lib/libMoltenVK.dylib"
    if [ -L "$fixed_molten" ] && [ ! -e "$fixed_molten" ] \
        && [ -f "$molten_dylib" ]; then
        unlink "$fixed_molten"
        cp "$molten_dylib" "$fixed_molten"
        chmod u+w "$fixed_molten"
    fi
    for key in CFBundleVersion CFBundleShortVersionString \
               CFBundleLongVersionString; do
        plutil -replace "$key" -string 1.20.4 \
            "$fixed_bundle/Contents/Info.plist"
    done
    plutil -replace CFBundleIdentifier \
        -string "org.tilefinch.ppsspp.shipping-smoke.$$" \
        "$fixed_bundle/Contents/Info.plist"
    xattr -cr "$fixed_bundle"
    if [ -x "$fixed_bundle/Contents/MacOS/PPSSPPSDL" ] \
        && codesign --force --deep --sign - "$fixed_bundle" \
            >/dev/null 2>&1 \
        && codesign --verify --deep --strict "$fixed_bundle" \
            >/dev/null 2>&1; then
        ppsspp_bundle=$fixed_bundle
    else
        printf '%s\n' \
            "PPSSPP's macOS app bundle is invalid and its isolated copy could not be repaired." >&2
        rm -rf "$run_dir"
        exit 2
    fi
fi

home_dir="$run_dir/home"
app_dir="$home_dir/.config/ppsspp/PSP/GAME/TILEFINCH"
emulator_log="$run_dir/ppsspp.log"
mkdir -p "$app_dir" "$home_dir/.config/ppsspp/PSP/SYSTEM"
: >"$home_dir/.config/ppsspp/PSP/SYSTEM/controls.ini"
if [ "$launcher" -eq 1 ]; then
    cp -R "$install_tree/." "$app_dir/"
    storage_dir="$app_dir/data"
    config_path="$storage_dir/boot-overrides.cfg"
else
    cp "$build_dir/EBOOT.PBP" "$build_dir/roots.pem" \
        "$build_dir/tilefinch-wasm.prx" "$app_dir/"
    [ ! -f "$build_dir/tilefinch-voice.prx" ] \
        || cp "$build_dir/tilefinch-voice.prx" "$app_dir/"
    for asset_dir in fonts voice-model; do
        [ ! -d "$build_dir/$asset_dir" ] \
            || cp -R "$build_dir/$asset_dir" "$app_dir/$asset_dir"
    done
    storage_dir="$app_dir"
    config_path="$storage_dir/boot.cfg"
fi
mkdir -p "$storage_dir/offline"
cp -R "$offline_dir/." "$storage_dir/offline/"

# Only keys a person could write. Any automation key off its reset value
# would send a shipping build's start URL back to native HOME
# (psp_boot_config_disable_automation).
url="https://tilefinch.local/offline/app?id=$app_id"
{
    printf '%s\n' \
        "url=$url" \
        "profile=realistic" \
        "network_profile=1" \
        "file_kb=4096"
} >"$config_path"
find "$app_dir" -type f | sed "s|^$app_dir/||" | sort >"$run_dir/files-before.txt"

{
    printf '%s\n' \
        "[General]" \
        "FirstRun = False" \
        "Enable Logging = True" \
        "AutoRun = True" \
        "DumpFrames = True" \
        "UseFFV1 = True" \
        "DumpVideoOutput = True" \
        "[Network]" \
        "EnableWlan = False" \
        "[Graphics]" \
        "GraphicsBackend = 3 (VULKAN)" \
        "SoftwareRenderer = $software_renderer" \
        "InternalResolution = 1" \
        "[SystemParam]" \
        "PSPModel = 1" \
        "PSPFirmwareVersion = 660"
} >"$run_dir/smoke.ini"
cp "$run_dir/smoke.ini" "$home_dir/.config/ppsspp/PSP/SYSTEM/ppsspp.ini"

emulator_pid=
stop_emulator() {
    # LaunchServices detaches the emulator from `open`; this run's unique
    # --log path identifies its process.
    pids=$(pgrep -f -- "--log=$emulator_log" 2>/dev/null || true)
    if [ -n "$pids" ]; then
        kill $pids 2>/dev/null || true
        grace=0
        while [ "$grace" -lt 8 ] \
            && pgrep -f -- "--log=$emulator_log" >/dev/null 2>&1; do
            sleep 1
            grace=$((grace + 1))
        done
        pids=$(pgrep -f -- "--log=$emulator_log" 2>/dev/null || true)
        [ -z "$pids" ] || kill -9 $pids 2>/dev/null || true
    fi
    [ -z "$emulator_pid" ] || wait "$emulator_pid" 2>/dev/null || true
    emulator_pid=
}
trap 'stop_emulator; rm -rf "$run_dir"' EXIT HUP INT TERM

printf 'shipping smoke: build=%s url=%s seconds=%s results=%s\n' \
    "$build_dir" "$url" "$seconds" "$out_dir"
open -g -n -W \
    --env "HOME=$home_dir" --env SDL_AUDIODRIVER=dummy \
    --stdout "$run_dir/stdout.log" --stderr "$run_dir/stderr.log" \
    -a "$ppsspp_bundle" \
    --args --windowed --escape-exit -d \
    "--log=$emulator_log" \
    "--appendconfig=$run_dir/smoke.ini" \
    "$app_dir" &
emulator_pid=$!
elapsed=0
early_exit=0
while [ "$elapsed" -lt "$seconds" ]; do
    if ! kill -0 "$emulator_pid" 2>/dev/null; then early_exit=1; break; fi
    sleep 1
    elapsed=$((elapsed + 1))
done
stop_emulator

cat "$run_dir/stdout.log" "$run_dir/stderr.log" \
    >"$run_dir/console.log" 2>/dev/null || true
sh "$root/scripts/retain-emulator-logs.sh" "$out_dir" "$emulator_log" "$run_dir/console.log"
# First boot may rewrite the config; keep both copies if it does.
cp "$config_path" "$out_dir/"
[ ! -f "$config_path.bak" ] || cp "$config_path.bak" "$out_dir/"
find "$app_dir" -type f | sed "s|^$app_dir/||" | sort >"$run_dir/files-after.txt"
comm -13 "$run_dir/files-before.txt" "$run_dir/files-after.txt" \
    >"$out_dir/new-files.txt"
video=$(find "$home_dir/.config/ppsspp/PSP/VIDEO" -name '*.avi' 2>/dev/null \
    | head -n 1 || true)
frames=0
if [ -n "$video" ]; then
    cp "$video" "$out_dir/frames.avi"
    # The dump is FFV1 (lossless); the last decoded frame overwrites the rest.
    if ffmpeg -loglevel error -y -sseof -2 -i "$out_dir/frames.avi" \
            -update 1 "$out_dir/last-frame.png" \
        && [ -s "$out_dir/last-frame.png" ]; then
        frames=1
    fi
fi
network=0
python3 "$root/tools/check_ppsspp_network.py" "$emulator_log" \
    >"$out_dir/network-check.txt" 2>&1 || network=$?
# Whether anything asked the entropy pool for output: its first fill reads
# the seed file. Informational; local content should not need it.
entropy=no
! grep -q 'entropy-seed.bin' "$emulator_log" 2>/dev/null || entropy=yes
{
    printf 'url=%s\nseconds=%s elapsed=%s early_exit=%s\n' \
        "$url" "$seconds" "$elapsed" "$early_exit"
    printf 'frames=%s entropy_seed_opened=%s launcher=%s\n' "$frames" "$entropy" "$launcher"
    cat "$out_dir/network-check.txt"
} >"$out_dir/summary.txt"
cat "$out_dir/summary.txt"

status=0
if [ "$network" -eq 1 ]; then
    printf 'FAIL: the run reached past loopback\n' >&2
    status=1
elif [ "$network" -ne 0 ]; then
    printf 'FAIL: the network check cannot read the run: no -d log\n' >&2
    status=2
elif [ "$early_exit" -ne 0 ] || [ "$frames" -ne 1 ]; then
    printf 'FAIL: the emulator exited early or left no frame dump\n' >&2
    status=2
else
    printf 'harness ok; the verdict is the last frame: %s\n' \
        "$out_dir/last-frame.png"
fi
exit "$status"
