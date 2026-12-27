#!/bin/sh
set -eu

build_dir=${1:-build-preset-release}
output_dir=${2:-http-replay-results}
interactive="$build_dir/psp-browser-interactive-lab"
trace="$output_dir/trace"
capture_log="$output_dir/capture.log"
replay_log="$output_dir/replay.log"

if [ ! -x "$interactive" ]; then
  printf 'Build the interactive lab first: %s\n' "$interactive" >&2
  exit 2
fi
if [ -e "$trace" ]; then
  printf 'Trace output already exists: %s\n' "$trace" >&2
  exit 2
fi

mkdir -p "$output_dir"
. benchmarks/fixture-server.sh
start_fixture "$output_dir" async-network.html

"$interactive" --fetch-scripts --url http://127.0.0.1:8765/async-network.html \
  --capture-http "$trace" --deterministic-replay-seed 42 \
  --ticks 64 --tick-ms 16 --limit-mb 24 \
  --output "$output_dir/capture.ppm" > "$capture_log" 2>&1

stop_fixture

"$interactive" --fetch-scripts --url http://127.0.0.1:8765/async-network.html \
  --replay-http "$trace" --deterministic-replay-seed 42 \
  --ticks 64 --tick-ms 16 --limit-mb 24 \
  --output "$output_dir/replay.ppm" > "$replay_log" 2>&1

check_async_network "$capture_log"
check_async_network "$replay_log"
for meta in "$trace/0009.meta" "$trace/0010.meta"; do
  grep -q '^success=0$' "$meta"
  grep -q '^external-cancel=1$' "$meta"
done
grep -q '^psp-http-trace-clock=1$' "$trace/trace.meta"
grep -q '^origin-ms=[0-9][0-9]*$' "$trace/trace.meta"
for meta in "$trace"/[0-9][0-9][0-9][0-9].meta; do
  grep -q '^psp-http-trace=13$' "$meta"
  grep -q '^cookie-values=redacted$' "$meta"
  grep -Eq '^request-body-hash=[0-9a-f]{16}$' "$meta"
  grep -Eq '^response-body-hash=[0-9a-f]{16}$' "$meta"
  grep -q '^request-extra-header-shape=' "$meta"
  grep -Eq '^request-send-client-hints=[01]$' "$meta"
  grep -Eq '^request-send-low-client-hints=[01]$' "$meta"
done
printf 'Deterministic HTTP capture/replay passed: %s\n' "$output_dir"
