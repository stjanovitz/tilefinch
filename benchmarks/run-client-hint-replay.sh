#!/bin/sh
set -eu

build_dir=${1:-build-preset-release}
output_dir=${2:-client-hint-replay-results}
interactive="$build_dir/psp-browser-interactive-lab"
trace="$output_dir/trace"
frame_trace="$output_dir/frame-trace"

if [ ! -x "$interactive" ]; then
  printf 'Build the interactive lab first: %s\n' "$interactive" >&2
  exit 2
fi
if [ -e "$trace" ] || [ -e "$frame_trace" ]; then
  printf 'Trace output already exists: %s\n' "$trace" >&2
  exit 2
fi

mkdir -p "$output_dir"
. benchmarks/fixture-server.sh
start_fixture "$output_dir" critical-hints.html

"$interactive" --fetch-scripts --url http://127.0.0.1:8765/critical-hints.html \
  --capture-http "$trace" --deterministic-replay-seed 42 \
  --ticks 4 --tick-ms 16 --limit-mb 24 \
  --output "$output_dir/capture.ppm" > "$output_dir/capture.log" 2>&1

"$interactive" --url http://localhost:8765/critical-frame-parent.html \
  --fetch-scripts \
  --capture-http "$frame_trace" --deterministic-replay-seed 42 \
  --ticks 8 --tick-ms 16 --limit-mb 24 \
  --output "$output_dir/frame-capture.ppm" \
  > "$output_dir/frame-capture.log" 2>&1

stop_fixture

"$interactive" --fetch-scripts --url http://127.0.0.1:8765/critical-hints.html \
  --replay-http "$trace" --deterministic-replay-seed 42 \
  --ticks 4 --tick-ms 16 --limit-mb 24 --trace-page \
  --output "$output_dir/replay.ppm" > "$output_dir/replay.log" 2>&1

"$interactive" --url http://localhost:8765/critical-frame-parent.html \
  --fetch-scripts \
  --replay-http "$frame_trace" --deterministic-replay-seed 42 \
  --ticks 8 --tick-ms 16 --limit-mb 24 \
  --output "$output_dir/frame-replay.ppm" \
  > "$output_dir/frame-replay.log" 2>&1

for log in "$output_dir/capture.log" "$output_dir/replay.log"; do
  grep -q 'javascript summary="critical-hints:post:cookie:navigation"' "$log"
  grep -q 'client-hint-retries=1' "$log"
  if grep -q 'critical-hints:pre' "$log"; then
    printf 'pre-hint document was executed: %s\n' "$log" >&2
    exit 1
  fi
done

for log in "$output_dir/frame-capture.log" \
           "$output_dir/frame-replay.log"; do
  grep -q 'javascript summary="critical-frame:post:cookie:language:same-origin-referrer:frame-navigation:clean-script-metadata"' "$log"
  grep -q 'client-hint-retries=1' "$log"
  grep -q 'frames discovered=1 loaded=1 failed=0' "$log"
  if grep -q 'critical-frame:pre' "$log"; then
    printf 'pre-hint frame was executed: %s\n' "$log" >&2
    exit 1
  fi
done

grep -q 'navigation loads=1 destroys=0 history=1 pruned=0 reloads=0' \
  "$output_dir/replay.log"
grep -q 'page-capability-trace=' "$output_dir/replay.log"

for meta in "$trace"/[0-9]*.meta "$frame_trace"/[0-9]*.meta; do
  grep -q '^psp-http-trace=13$' "$meta"
  grep -q '^cookie-values=redacted$' "$meta"
done

grep -q '^request-send-client-hints=0$' "$trace/0000.meta"
grep -q '^request-client-hint-tokens=$' "$trace/0000.meta"
grep -q '^request-client-hint-origin=$' "$trace/0000.meta"
grep -q '^request-send-low-client-hints=1$' "$trace/0000.meta"
grep -q '^request-sec-fetch-user=1$' "$trace/0000.meta"
grep -q '^request-upgrade-insecure=1$' "$trace/0000.meta"
grep -q '^critical-ch=Sec-CH-UA-Arch$' "$trace/0000.meta"
grep -q '^request-send-client-hints=1$' "$trace/0001.meta"
grep -q '^request-client-hint-tokens=Sec-CH-UA-Arch$' "$trace/0001.meta"
grep -q '^request-client-hint-origin=http://127.0.0.1:8765$' "$trace/0001.meta"
grep -q '^request-send-low-client-hints=1$' "$trace/0001.meta"
grep -q '^request-sec-fetch-user=1$' "$trace/0001.meta"
grep -q '^request-upgrade-insecure=1$' "$trace/0001.meta"
grep -Eq '^request-cookie-bytes=[1-9][0-9]*$' "$trace/0001.meta"
grep -q '^critical-ch=$' "$trace/0001.meta"

# The script may be fetched speculatively as well as on execution. Select
# the frame by its own URL and require exactly the initial request and retry.
set --
for meta in "$frame_trace"/[0-9]*.meta; do
  if grep -Fxq 'url=http://localhost:8765/critical-frame.html' "$meta"; then
    set -- "$@" "$meta"
  fi
done
if [ "$#" -ne 2 ]; then
  printf 'Expected two frame requests, found %s\n' "$#" >&2
  exit 1
fi
grep -q '^request-send-client-hints=0$' "$1"
grep -q '^request-client-hint-tokens=$' "$1"
grep -q '^request-client-hint-origin=$' "$1"
grep -q '^request-send-low-client-hints=1$' "$1"
grep -q '^request-sec-fetch-user=0$' "$1"
grep -q '^request-upgrade-insecure=1$' "$1"
grep -q '^critical-ch=Sec-CH-UA-Arch$' "$1"
grep -Fxq 'set-cookie-0=frame_hint_retry=xxxx; Path=/' "$1"
grep -Fxq 'set-cookie-url-0=http://localhost:8765/critical-frame.html' "$1"
grep -q '^request-send-client-hints=1$' "$2"
grep -q '^request-client-hint-tokens=Sec-CH-UA-Arch$' "$2"
grep -q '^request-client-hint-origin=http://localhost:8765$' "$2"
grep -q '^request-send-low-client-hints=1$' "$2"
grep -q '^request-sec-fetch-user=0$' "$2"
grep -q '^request-upgrade-insecure=1$' "$2"
grep -Eq '^request-cookie-bytes=[1-9][0-9]*$' "$2"
grep -q '^critical-ch=$' "$2"
for meta in "$1" "$2"; do
  grep -q '^request-credential-origin=http://localhost:8765/critical-frame-parent.html$' \
    "$meta"
  grep -q '^request-initiator-url=http://localhost:8765/critical-frame-parent.html$' \
    "$meta"
  grep -q '^request-referrer-source=http://localhost:8765/critical-frame-parent.html$' \
    "$meta"
  grep -q '^request-referrer-policy=same-origin$' "$meta"
done

printf 'Critical-CH capture/replay passed: %s\n' "$output_dir"
