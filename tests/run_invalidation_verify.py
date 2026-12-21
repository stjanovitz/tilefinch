#!/usr/bin/env python3
"""Gate: every style a reused build takes from retained state equals a
resolution straight from the sheet, on the committed invalidation fixtures.

Runs tilefinch-layout-tests --invalidation-verify with
TILEFINCH_TRACE_INVALIDATION_VERIFY=1 (src/layout_reuse_verify.inc). Each
case prints the verifier's summary lines

  invalidation-verify checked=N cache=H lists=L pseudo=P mismatches=M streaming=S

and then its marker

  invalidation-verify-case NAME expect=clean|miss|streaming verdict=RC

A clean case fails on any difference or when it checked nothing; the
planted case (a change nothing invalidates) fails unless the verifier
counted it against the bar, so a verifier that stops looking cannot pass;
the streaming case plants the same change in a cache marked as a
streaming preview's and fails unless it counted apart, as `streaming`.

The same switch turns on the checkers of the other caches that serve
style-derived values (src/cache_verify.h). Their cases run as
tilefinch-browser-engine-tests --cache-verify; each prints its caches'
summary lines

  cache-verify cache=NAME checked=N skipped=S mismatches=M

and then its marker

  cache-verify-case NAME expect=clean|miss caches=A,B verdict=RC

A clean case fails on any difference in any cache, or when a cache it
names checked nothing; a planted case fails unless every cache it names
counted a difference. Every cache a case names must have both kinds, so no
checker passes without a proof that it can fail. The layout fixtures above
must leave these checkers without a difference too.

    run_invalidation_verify.py <tilefinch-layout-tests>
        <tilefinch-browser-engine-tests>
"""
import os
import re
import subprocess
import sys

CASE = re.compile(r"^invalidation-verify-case (\S+) expect=(clean|miss|streaming) "
                  r"verdict=(-?\d+)$")
SUMMARY = re.compile(r"^invalidation-verify checked=(\d+) cache=(\d+) "
                     r"lists=(\d+) pseudo=(\d+) mismatches=(\d+) "
                     r"streaming=(\d+)$")
CACHE = re.compile(r"^cache-verify cache=(\S+) checked=(\d+) skipped=(\d+) "
                   r"mismatches=(\d+)$")
CACHE_CASE = re.compile(r"^cache-verify-case (\S+) expect=(clean|miss) "
                        r"caches=(\S+) verdict=(-?\d+)$")


def cache_cases(binary, problems):
    """The other caches' checkers, a case at a time."""
    env = dict(os.environ, TILEFINCH_TRACE_INVALIDATION_VERIFY="1")
    run = subprocess.run([binary, "--cache-verify"], env=env,
                         stdin=subprocess.DEVNULL, capture_output=True,
                         text=True, errors="replace", timeout=240)
    before = len(problems)
    if run.returncode != 0:
        problems.append("%s exited %d" % (binary, run.returncode))
    counts = {}
    proved = {"clean": set(), "miss": set()}
    cases = 0
    for line in run.stderr.splitlines():
        cache = CACHE.match(line)
        if cache:
            checked, mismatches = counts.get(cache.group(1), (0, 0))
            counts[cache.group(1)] = (checked + int(cache.group(2)),
                                      mismatches + int(cache.group(4)))
            continue
        if line.startswith("cache-verify ") and not cache:
            problems.append("unrecognised checker line: " + line)
            continue
        case = CACHE_CASE.match(line)
        if not case:
            continue
        cases += 1
        name, expect, caches, verdict = case.groups()
        caches = caches.split(",")
        print("%-48s expect=%s %s verdict=%s" % (
            name, expect, " ".join(
                "%s=%d/%d" % (cache, counts.get(cache, (0, 0))[0],
                              counts.get(cache, (0, 0))[1])
                for cache in sorted(set(caches) | set(counts))), verdict))
        if verdict != "0":
            problems.append("%s: case failed (verdict %s)" % (name, verdict))
        for cache in caches:
            checked, mismatches = counts.get(cache, (0, 0))
            if expect == "miss" and mismatches == 0:
                problems.append("%s: the planted miss went unreported by %s"
                                % (name, cache))
            if expect == "clean" and checked == 0:
                problems.append("%s: %s checked nothing" % (name, cache))
        if expect == "clean":
            for cache, (checked, mismatches) in sorted(counts.items()):
                if mismatches != 0:
                    problems.append("%s: %d mismatches in %s" % (
                        name, mismatches, cache))
        proved[expect].update(caches)
        counts = {}
    if cases == 0:
        problems.append("no checker case ran")
    for cache in sorted(proved["clean"] ^ proved["miss"]):
        problems.append("%s has no %s case" % (
            cache, "planted" if cache in proved["clean"] else "clean"))
    if len(problems) != before:
        sys.stdout.write(run.stderr[-4000:])


def main(binary, engine_binary):
    env = dict(os.environ, TILEFINCH_TRACE_INVALIDATION_VERIFY="1")
    run = subprocess.run([binary, "--invalidation-verify"], env=env,
                         stdin=subprocess.DEVNULL, capture_output=True,
                         text=True, errors="replace", timeout=240)
    problems = []
    if run.returncode != 0:
        problems.append("%s exited %d" % (binary, run.returncode))
    checked = mismatches = streaming = 0
    cases = 0
    for line in run.stderr.splitlines():
        summary = SUMMARY.match(line)
        if summary:
            checked += int(summary.group(1))
            mismatches += int(summary.group(5))
            streaming += int(summary.group(6))
            continue
        if line.startswith("invalidation-verify ") and not summary:
            problems.append("unrecognised verifier line: " + line)
            continue
        cache = CACHE.match(line)
        if cache and cache.group(4) != "0":
            problems.append("layout fixtures: %s mismatches in %s" % (
                cache.group(4), cache.group(1)))
            continue
        case = CASE.match(line)
        if not case:
            continue
        cases += 1
        name, expect, verdict = case.groups()
        print("%-48s expect=%s checked=%d mismatches=%d streaming=%d "
              "verdict=%s" % (name, expect, checked, mismatches, streaming,
                              verdict))
        if verdict != "0":
            problems.append("%s: case failed (verdict %s)" % (name, verdict))
        if expect == "miss" and (mismatches == 0 or streaming != 0):
            problems.append("%s: the planted miss went unreported" % name)
        if expect == "streaming" and (streaming == 0 or mismatches != 0):
            problems.append("%s: the streaming miss was not counted apart"
                            % name)
        if expect == "clean" and mismatches + streaming != 0:
            problems.append("%s: %d mismatches, %d streaming" % (
                name, mismatches, streaming))
        if expect == "clean" and checked == 0:
            problems.append("%s: nothing was checked" % name)
        checked = mismatches = streaming = 0
    if cases == 0:
        problems.append("no fixture case ran")
    if problems:
        sys.stdout.write(run.stderr[-4000:])
    cache_cases(engine_binary, problems)
    for problem in problems:
        print("FAIL " + problem)
    return 1 if problems else 0


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1], sys.argv[2]))
