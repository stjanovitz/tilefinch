#!/bin/sh
set -eu

build_dir=${1:-build-preset-release}
output_dir=${2:-async-network-results}
limit_mb=${3:-24}
interactive="$build_dir/psp-browser-interactive-lab"
lab="$build_dir/psp-browser-lab"
log="$output_dir/session.log"

if [ ! -x "$interactive" ] || [ ! -x "$lab" ]; then
  printf 'Build both labs first: %s and %s\n' "$interactive" "$lab" >&2
  exit 2
fi
case "$limit_mb" in
  16|24) ;;
  *) printf 'limit must be 16 or 24 MiB\n' >&2; exit 2 ;;
esac

mkdir -p "$output_dir"
. benchmarks/fixture-server.sh
start_fixture "$output_dir" async-network.html

"$interactive" --fetch-scripts --url http://127.0.0.1:8765/async-network.html \
  --ticks 64 --tick-ms 16 --limit-mb "$limit_mb" \
  --output "$output_dir/final.ppm" > "$log" 2>&1

check_async_network "$log"

resource_log="$output_dir/resources.log"
"$interactive" --fetch-scripts --url http://127.0.0.1:8765/unified-resources.html \
  --ticks 8 --tick-ms 16 --limit-mb "$limit_mb" \
  --output "$output_dir/resources.ppm" > "$resource_log" 2>&1
grep -q 'javascript summary="imports:rgb(36, 104, 19):rgb(220, 233, 247):yes"' \
  "$resource_log"
grep -Eq '^resources stylesheets=3/5 css-rules=[0-9]+ css-imports=2/4 css-import-skips=2/0 ' \
  "$resource_log"
grep -q 'interactive teardown=0 active=0 largest=0 .* status=PASS' \
  "$resource_log"

phase_log="$output_dir/resource-phase.log"
"$lab" --url http://127.0.0.1:8765/slow-resources.html \
  --fetch-css --max-stylesheets 4 --resource-stage-ms 100 \
  --reader-profile none --skip-js --no-render --limit-mb "$limit_mb" \
  > "$phase_log" 2>&1
grep -Eq '^external-css discovered=4 attempted=2 loaded=0 .*batches=1 first-batch=0 deadline-cancelled=[2-4] deadline-exceeded=yes ' \
  "$phase_log"
grep -q 'benchmark status=ok' "$phase_log"
grep -q 'memory teardown       current=  0.00 MiB' "$phase_log"
printf 'Async network scheduler passed: limit-mb=%s log=%s\n' \
  "$limit_mb" "$log"
