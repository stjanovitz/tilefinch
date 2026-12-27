# Sourced by the fixed-origin HTTP benchmarks. Replay calls stop_fixture
# explicitly; the EXIT trap covers normal completion and early failures.
stop_fixture() {
  if [ -n "${fixture_pid:-}" ]; then
    kill "$fixture_pid" 2>/dev/null || true
    wait "$fixture_pid" 2>/dev/null || true
    fixture_pid=
  fi
  if [ -n "${fixture_ready:-}" ]; then
    rm -f "$fixture_ready"
    fixture_ready=
  fi
}

start_fixture() {
  # An older server may still answer HTTP requests. Require this particular
  # child's post-bind signal on a fresh file before checking the page.
  fixture_ready=$(mktemp "$1/.fixture-ready.XXXXXX")
  trap stop_fixture EXIT
  trap 'exit 1' HUP INT TERM
  python3 fixtures/server.py > "$fixture_ready" 2> "$1/server.log" &
  fixture_pid=$!
  fixture_attempt=0
  while [ "$fixture_attempt" -lt 50 ] && kill -0 "$fixture_pid" 2>/dev/null; do
    if grep -qx "$fixture_pid" "$fixture_ready"; then
      if curl --noproxy '*' --silent --fail --max-time 5 \
          "http://127.0.0.1:8765/$2" > /dev/null &&
          kill -0 "$fixture_pid" 2>/dev/null; then
        return 0
      fi
      break
    fi
    sleep 0.1
    fixture_attempt=$((fixture_attempt + 1))
  done
  printf 'Fixture server did not become ready; see %s/server.log\n' "$1" >&2
  return 1
}

# Four logical operations share two native slots. An XHR timeout cancels
# its slot too; neither cancellation is a completed HTTP failure.
check_async_network() {
  grep -Fq 'javascript summary="async:yes:visible,yes,yes,yes:visible:true:1.2.3.4:loadstart.progress.load.loadend,0-255-128-65:application/octet-stream,fetch-0-255-128-65:blob-0-255-128-65,body-TypeError:json-SyntaxError,stream-xy-TypeError,http://127.0.0.1:8765:origin-check,postbytes-0-255-128-65:AbortError,TimeoutError"' "$1"
  grep -q '^javascript-network requests=10 failures=0 status=200 ' "$1"
  grep -q '^javascript-network-async queued=10 completed=8 rejected=0 cancelled=2 timed-out=1 peak-inflight=2$' "$1"
  grep -Eq '^javascript-network-logical admitted=10 completed=8 rejected=0 cancelled=2 timed-out=1 peak=4 .* active-native=0 pending-logical=0$' "$1"
  grep -q '^javascript-xhr sends=3 last-error=""' "$1"
  grep -Fq 'javascript-xhr-response responses=2 status=200 type="arraybuffer" text-units=0 bytes=4 states="1.2.3.4"' "$1"
  grep -q '^javascript-promises unhandled=0 created=3 handled=3 undefined=0 last=""$' "$1"
  grep -q '^interactive teardown=0 active=0 largest=0 .* status=PASS' "$1"
}
