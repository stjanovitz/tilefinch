#!/bin/sh
# Copy only completed emulator logs. Validation reports and checks use the
# original files before the harness removes its isolated session.
set -euC
dest=$1
shift
for source do
    [ -f "$source" ] || continue
    target="$dest/${source##*/}"
    for candidate in "$target" "$target.gz"; do
        if [ -e "$candidate" ] || [ -L "$candidate" ]; then
            echo "Refusing to replace an existing emulator log: $candidate" >&2
            exit 1
        fi
    done
    if [ "${TILEFINCH_RAW_EMULATOR_LOGS:-0}" != 1 ]; then
        if gzip -1c "$source" >"$target.gz" && gzip -t "$target.gz"; then
            continue
        fi
        echo "Could not compress $source; retaining raw log" >&2
    fi
    cat "$source" >"$target"
done
