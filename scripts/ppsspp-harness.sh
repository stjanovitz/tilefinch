# Sourced by the PPSSPP harnesses. The caller owns the run directory, trap,
# emulator_pid and unique emulator_log; this file never starts an emulator.
ppsspp_detect_bundle() {
    ppsspp_launchservices=0
    ppsspp_bundle=
    ppsspp_bundle_source=
    is_darwin=0
    [ "$(uname -s)" = Darwin ] && is_darwin=1
    if [ "$is_darwin" -eq 1 ] && [ "${PPSSPP_LAUNCHSERVICES:-1}" = 0 ]; then
        printf '%s\n' \
            "Direct PPSSPP launch is unsafe on macOS." \
            "Remove PPSSPP_LAUNCHSERVICES=0 and allow LaunchServices instead." >&2
        exit 2
    fi
    if [ "$is_darwin" -eq 1 ]; then
        ppsspp_real=$(realpath "$ppsspp" 2>/dev/null || printf '%s' "$ppsspp")
        case "$ppsspp_real" in
            *.app/Contents/MacOS/*)
                ppsspp_bundle=${ppsspp_real%%.app/Contents/MacOS/*}.app ;;
            *)
                ppsspp_candidate=$(
                    CDPATH= cd -- "$(dirname -- "$ppsspp_real")/.." 2>/dev/null \
                        && pwd
                )/PPSSPPSDL.app
                [ -d "$ppsspp_candidate" ] && ppsspp_bundle=$ppsspp_candidate ;;
        esac
        if [ -n "$ppsspp_bundle" ] && [ -d "$ppsspp_bundle" ]; then
            ppsspp_bundle_source=$ppsspp_bundle
            if codesign --verify --deep --strict "$ppsspp_bundle" >/dev/null 2>&1
            then
                ppsspp_launchservices=1
            else
                ppsspp_bundle=
            fi
        fi
    fi
}

# $1: disposable run directory, $2: harness-specific bundle ID component.
ppsspp_prepare_bundle() {
    # Homebrew's bundle seal can be invalid (a relocated MoltenVK symlink, or a
    # resource-less signature). Repair a disposable copy for this session; never
    # mutate the installed emulator.
    if [ "$is_darwin" -eq 1 ] \
        && [ "$ppsspp_launchservices" -eq 0 ] \
        && [ -n "$ppsspp_bundle_source" ]; then
        fixed_bundle="$1/PPSSPPSDL.app"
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
                "$fixed_bundle/Contents/Info.plist" >/dev/null 2>&1 || true
        done
        plutil -replace CFBundleIdentifier \
            -string "org.tilefinch.ppsspp.$2.$$" \
            "$fixed_bundle/Contents/Info.plist" >/dev/null 2>&1 || true
        xattr -cr "$fixed_bundle"
        if codesign --force --deep --sign - "$fixed_bundle" >/dev/null 2>&1 \
            && codesign --verify --deep --strict "$fixed_bundle" \
                >/dev/null 2>&1; then
            # `open -a /absolute/bundle` registers this unique disposable copy as
            # part of launching it. Never turn a registration/preflight refusal
            # into direct execution: Cocoa can abort in _RegisterApplication
            # before PPSSPP reaches any PSP code.
            ppsspp_bundle=$fixed_bundle
            ppsspp_launchservices=1
        else
            printf '%s\n' \
                "PPSSPP's macOS app bundle is invalid and could not be repaired." >&2
            exit 2
        fi
    fi
    if [ "$is_darwin" -eq 1 ] \
        && [ "$ppsspp_launchservices" -ne 1 ]; then
        printf '%s\n' \
            "No safe LaunchServices PPSSPP bundle is available." \
            "Reinstall PPSSPP rather than invoking PPSSPPSDL directly." >&2
        exit 2
    fi
}

stop_emulator() {
    if [ -n "${emulator_pid:-}" ] && kill -0 "$emulator_pid" 2>/dev/null; then
        if [ "$ppsspp_launchservices" -eq 1 ]; then
            # LaunchServices detaches the app, so `open`'s pid is not its
            # parent; this run's unique --log path is the ownership token.
            ppsspp_pids=$(pgrep -f -- "--log=$emulator_log" 2>/dev/null || true)
            [ -n "$ppsspp_pids" ] && kill $ppsspp_pids 2>/dev/null || true
            # An emulator sitting in its "graphics backend failed" dialog
            # ignores SIGTERM, and the wait below would then never return.
            grace=0
            while [ "$grace" -lt 5 ] \
                && pgrep -f -- "--log=$emulator_log" >/dev/null 2>&1; do
                sleep 1
                grace=$((grace + 1))
            done
            ppsspp_pids=$(pgrep -f -- "--log=$emulator_log" 2>/dev/null || true)
            [ -n "$ppsspp_pids" ] && kill -9 $ppsspp_pids 2>/dev/null || true
        else
            kill "$emulator_pid" 2>/dev/null || true
        fi
        wait "$emulator_pid" 2>/dev/null || true
    fi
}
