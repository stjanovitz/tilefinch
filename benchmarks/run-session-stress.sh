#!/bin/sh
set -eu

build_dir=${1:-build-preset-release}
output_dir=${2:-session-stress-results}
cycles=${3:-100}
limit_mb=${4:-24}
maximum_growth=${SESSION_STRESS_MAX_GROWTH:-2097152}
interactive="$build_dir/psp-browser-interactive-lab"
commands="$output_dir/commands.txt"
log="$output_dir/session.log"

case "$cycles" in
  ''|*[!0-9]*) printf 'cycles must be a positive integer\n' >&2; exit 2 ;;
esac
case "$limit_mb" in
  16|24) ;;
  *) printf 'limit must be 16 or 24 MiB\n' >&2; exit 2 ;;
esac
if [ "$cycles" -lt 1 ] || [ "$cycles" -gt 1000 ]; then
  printf 'cycles must be between 1 and 1000\n' >&2
  exit 2
fi
if [ ! -x "$interactive" ]; then
  printf 'Build the interactive lab first: %s\n' "$interactive" >&2
  exit 2
fi

mkdir -p "$output_dir"
: > "$commands"
printf 'tick 2 16\nmark-steady\n' >> "$commands"
i=0
while [ "$i" -lt "$cycles" ]; do
  printf 'focus-id next\ncross\ncircle\ntop\nbottom\ntick 2 16\n' \
    >> "$commands"
  i=$((i + 1))
done
printf 'status\nquit\n' >> "$commands"

. benchmarks/fixture-server.sh
start_fixture "$output_dir" interactive.html

"$interactive" --url http://127.0.0.1:8765/interactive.html \
  --fetch-scripts --commands "$commands" --no-loop-capture \
  --loop-output-dir "$output_dir/frames" \
  --output "$output_dir/final.ppm" --limit-mb "$limit_mb" > "$log" 2>&1

grep -q '^loop status=PASS' "$log"
grep -q 'interactive teardown=0 .* status=PASS' "$log"
grep -q '^loop steady=yes ' "$log"
# Only the interactive page owns a script heap. Compare each page with
# itself and require a complete round trip for every requested cycle.
growth=$(awk -v cycles="$cycles" '
  /^loop frame=/ {
    page = $3
    if (page == "url=\"http://127.0.0.1:8765/next\"") away = 1
    else if (page == "url=\"http://127.0.0.1:8765/interactive.html\"") away = 0
    else exit 1
    if (away && !last) visits++
    if (!away && last) returns++
    last = away
    for (i = 4; i <= NF && $i !~ /^current=[0-9]+$/; i++) {}
    if (i > NF) exit 1
    bytes = substr($i, 9) + 0
    if (!(page in low) || bytes < low[page]) low[page] = bytes
    if (bytes > high[page]) high[page] = bytes
  }
  END {
    if (visits != cycles || returns != cycles) exit 1
    for (page in low)
      if (high[page] - low[page] > peak) peak = high[page] - low[page]
    print peak + 0
  }' "$log")
if [ -z "$growth" ] || [ "$growth" -gt "$maximum_growth" ]; then
  printf 'session plateau failed: growth=%s limit=%s; see %s\n' \
    "${growth:-missing}" "$maximum_growth" "$log" >&2
  exit 1
fi

printf 'Session stress passed: cycles=%s growth=%s ceiling=%s profile-limit-mb=%s log=%s\n' \
  "$cycles" "$growth" "$maximum_growth" "$limit_mb" "$log"
