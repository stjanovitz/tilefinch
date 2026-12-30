#!/usr/bin/env python3
"""Compare deterministic `tilefinch-work:` records between two host/device logs.

Usage:
  python3 scripts/compare-work-vector.py BASELINE.log CANDIDATE.log \
      [--label final] [--max-pct 5.0] [--max-abs 0] [--keys k1,k2]

Every standard counter in a `tilefinch-work:` line is lower-is-better except
cache-hit counters (`*.cache_hits`, `style.selector_hits`, `js.module_restores`),
which are informational unless explicitly listed in `--keys`.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys

WORK_LINE_RE = re.compile(r"^tilefinch-work:\s+label=(\S+)(.*)$")
FIELD_RE = re.compile(r"([A-Za-z0-9_.-]+)=([0-9]+|n/a)")

HIGHER_IS_BETTER_OR_INFO = frozenset({
    "style.cache_hits",
    "style.var_cache_hits",
    "style.selector_hits",
    "js.module_restores",
})


def parse_work_records(text: str) -> dict[str, dict[str, int]]:
    records: dict[str, dict[str, int]] = {}
    for raw in text.splitlines():
        match = WORK_LINE_RE.match(raw.strip())
        if not match:
            continue
        label = match.group(1)
        fields: dict[str, int] = {}
        for key, value in FIELD_RE.findall(match.group(2)):
            if value == "n/a":
                continue
            fields[key] = int(value)
        records[label] = fields
    return records


def compare_records(
    baseline: dict[str, int],
    candidate: dict[str, int],
    *,
    max_pct: float = 5.0,
    max_abs: int = 0,
    only_keys: set[str] | None = None,
) -> tuple[list[tuple[str, int, int, int, float]], list[str]]:
    rows: list[tuple[str, int, int, int, float]] = []
    regressions: list[str] = []
    keys = only_keys if only_keys is not None else {
        k for k in baseline if not k.startswith("js.native.")
    }
    if not keys or (only_keys is None and keys <= HIGHER_IS_BETTER_OR_INFO):
        regressions.append("no comparable work counters")
    for key in sorted(keys):
        if key not in baseline or key not in candidate:
            if only_keys is not None or key not in HIGHER_IS_BETTER_OR_INFO:
                regressions.append(f"{key}: missing or unavailable counter")
            continue
        old = baseline[key]
        new = candidate[key]
        delta = new - old
        pct = 0.0 if old == 0 else (delta * 100.0) / old
        rows.append((key, old, new, delta, pct))
        if only_keys is None and key in HIGHER_IS_BETTER_OR_INFO:
            continue
        if delta <= 0:
            continue
        allowed = max(float(max_abs), old * (max_pct / 100.0))
        if float(delta) > allowed:
            regressions.append(
                f"{key}: {old} -> {new} (+{delta}, {pct:+.1f}% > allowed +{allowed:.1f})"
            )
    return rows, regressions


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Compare deterministic tilefinch-work records across two logs."
    )
    parser.add_argument("baseline", type=Path, help="Baseline log file")
    parser.add_argument("candidate", type=Path, help="Candidate log file")
    parser.add_argument(
        "--label",
        default="final",
        help="Work record label to compare (default: final)",
    )
    parser.add_argument(
        "--max-pct",
        type=float,
        default=5.0,
        help="Maximum allowed percentage increase per counter (default: 5.0)",
    )
    parser.add_argument(
        "--max-abs",
        type=int,
        default=0,
        help="Minimum absolute slack per counter (default: 0)",
    )
    parser.add_argument(
        "--keys",
        default="",
        help="Comma-separated subset of keys to compare (default: all non-hit counters)",
    )
    args = parser.parse_args(argv)

    base_records = parse_work_records(args.baseline.read_text(encoding="utf-8", errors="replace"))
    cand_records = parse_work_records(args.candidate.read_text(encoding="utf-8", errors="replace"))
    if args.label not in base_records:
        sys.stderr.write(f"error: label '{args.label}' not found in {args.baseline}\n")
        return 2
    if args.label not in cand_records:
        sys.stderr.write(f"error: label '{args.label}' not found in {args.candidate}\n")
        return 2

    only_keys = (
        {k.strip() for k in args.keys.split(",") if k.strip()}
        if args.keys.strip()
        else None
    )
    rows, regressions = compare_records(
        base_records[args.label],
        cand_records[args.label],
        max_pct=args.max_pct,
        max_abs=args.max_abs,
        only_keys=only_keys,
    )
    print(f"tilefinch-work comparison (label={args.label}):")
    for key, old, new, delta, pct in rows:
        if delta != 0:
            print(f"  {key:28s} {old:12d} -> {new:12d} ({delta:+d}, {pct:+.1f}%)")
    if regressions:
        sys.stderr.write(f"\nFAIL: {len(regressions)} work-vector regression(s):\n")
        for item in regressions:
            sys.stderr.write(f"  - {item}\n")
        return 1
    print("PASS: no work-vector regressions.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
