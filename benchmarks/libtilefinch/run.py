#!/usr/bin/env python3
"""Compare installed SDK presets with one native dashboard executable."""
import argparse
import hashlib
import itertools
import json
import math
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PRESETS = ("library", "library-minimal", "library-panel", "library-appliance")
MAC = sys.platform == "darwin"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def build(work, jobs):
    for preset in PRESETS:
        base = work / preset
        base.mkdir()
        tree = base / "build"
        for command in (["cmake", "--preset", preset, "-B", tree],
                        ["cmake", "--build", tree, "--target", "libtilefinch", "-j", str(jobs)],
                        ["cmake", "--install", tree, "--component", "tilefinch-embed",
                         "--strip", "--prefix", base / "sdk"]):
            subprocess.run(command, cwd=ROOT, check=True, stdout=sys.stderr)


def cache(base):
    entries = {}
    for line in (base / "build/CMakeCache.txt").read_text().splitlines():
        if line.startswith(("TILEFINCH_LIBRARY_", "TILEFINCH_COMPACT:", "CMAKE_BUILD_TYPE:",
                            "PSP_BROWSER_DISABLE_TRACE:", "CMAKE_C_COMPILER:", "CMAKE_INSTALL_LIBDIR:", "CMAKE_C_FLAGS")):
            key, value = line.split("=", 1)
            entries[key.split(":")[0]] = value
    return entries


def compile_client(work):
    common = work / PRESETS[0]
    settings = cache(common)
    cc = settings["CMAKE_C_COMPILER"]
    executable = work / "dashboard"
    # Copy one identical binary beside each install. dladdr checks which one loaded.
    subprocess.run([cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-I", common / "sdk/include", HERE / "dashboard.c",
                    "-L", common / "sdk" / settings["CMAKE_INSTALL_LIBDIR"],
                    "-ltilefinch", "-ldl", "-Wl,-x" if MAC else "-s",
                    "-Wl,-rpath,@loader_path" if MAC else "-Wl,-rpath,$ORIGIN",
                    "-o", executable], check=True)
    libraries = {}
    for name in PRESETS:
        config = cache(work / name)
        libdir = work / name / "sdk" / config["CMAKE_INSTALL_LIBDIR"]
        lib = libdir / ("libtilefinch.dylib" if MAC else "libtilefinch.so")
        shutil.copy2(executable, libdir / "dashboard")
        libraries[name] = dict(file=lib.resolve(strict=True), config=config,
                               library_bytes=lib.stat().st_size, sha256=digest(lib))
    return libraries, dict(bytes=executable.stat().st_size, sha256=digest(executable),
                           compiler=subprocess.check_output([cc, "--version"], text=True).splitlines()[0])


def sample(library):
    path = library["file"]
    env = {k: v for k, v in os.environ.items() if not k.startswith(("DYLD_", "LD_"))}
    start = time.clock_gettime_ns(time.CLOCK_MONOTONIC)
    result = subprocess.run([path.parent / "dashboard"], env=env, capture_output=True,
                            text=True, timeout=30)
    if result.returncode:
        raise RuntimeError(f"{path}: exit {result.returncode}: {result.stderr}")
    loaded, payload = result.stdout.split("\n", 1)
    if not path.samefile(loaded):
        raise RuntimeError(f"Loaded {loaded}, expected {path}")
    row = json.loads(payload)
    row["launch_ns"] = row.pop("ready_ns") - start
    if not 0 < row["startup_ns"] <= row["launch_ns"]:
        raise RuntimeError("Inconsistent parent and child monotonic timestamps")
    return row


def spread(values):
    v = sorted(values)
    return {"median": statistics.median(v), "p95": v[math.ceil(.95 * len(v)) - 1],
            "max": v[-1]}


def summarize(rows):
    summary = {key: spread(r[key] for r in rows) for key in
               ("launch_ns", "startup_ns", "peak_rss_bytes", "peak_charged_bytes", "charged_bytes")}
    summary["input_ns"] = spread(v for r in rows for v in r["input_ns"])
    summary["first_input_ns"] = spread(r["input_ns"][0] for r in rows)
    summary["input_sleep_ns"] = spread(v for r in rows for v in r["sleep_ns"][1:])
    summary["startup_steps"] = spread(r["steps"][0] for r in rows)
    summary["input_steps"] = spread(v for r in rows for v in r["steps"][1:])
    return summary


def measure(libraries, rounds):
    reference = None
    for name, lib in libraries.items():
        row = sample(lib)  # Prime each filesystem cache, not the measured processes.
        if reference is None:
            reference = row["frames"]
        if row["frames"] != reference or len(set(reference)) < 2:
            raise RuntimeError(f"{name}: different or static dashboard output")
        lib.update(features=row["features"], api=row["api"], samples=[])
    if len({lib["features"] for lib in libraries.values()}) != len(PRESETS):
        raise RuntimeError("Duplicate SDK feature masks")
    # Each block of four runs every preset in every position once.
    # Across six blocks we exercise all 24 orderings.
    orders = itertools.cycle(order[i:] + order[:i]
                             for tail in itertools.permutations(PRESETS[1:])
                             for order in [(PRESETS[0], *tail)]
                             for i in range(len(PRESETS)))
    for i in range(rounds):
        for position, name in enumerate(next(orders)):
            lib = libraries[name]
            row = sample(lib)
            if (row.pop("features") != lib["features"] or row.pop("api") != libraries[PRESETS[0]]["api"]
                    or row.pop("frames") != reference or len(row["input_ns"]) != len(reference) - 1):
                raise RuntimeError(f"{name}: SDK or rendered output changed at round {i + 1}")
            lib["samples"].append(dict(row, position=position + 1))
    for lib in libraries.values():
        del lib["file"]
        lib["summary"] = summarize(lib["samples"])
    return reference


def report(data):
    lines = ["# libtilefinch dashboard", "",
             f'{data["platform"]} · {data["client"]["compiler"]} · {data["revision"]}', "",
             f'{data["rounds"]} fresh processes per preset, {len(data["frames"]) - 1} taps each. '
             f'Same {data["client"]["bytes"]:,}-byte client. Warm filesystem; no network or scanout.', "",
             "| Preset | Library MiB | Client + library MiB | Peak RSS MiB | Peak budget use MiB | "
             "Launch ms | From main ms | First tap ms | Tap ms |",
             "|---|---:|---:|---:|---:|---:|---:|---:|---:|"]
    for name, lib in data["libraries"].items():
        fields = [name, f'{lib["library_bytes"] / 2**20:.3f}',
                  f'{(lib["library_bytes"] + data["client"]["bytes"]) / 2**20:.3f}']
        for key in ("peak_rss_bytes", "peak_charged_bytes", "launch_ns", "startup_ns",
                    "first_input_ns", "input_ns"):
            scale = 1e6 if key.endswith("_ns") else 2**20
            fields.append(" / ".join(f'{lib["summary"][key][q] / scale:.2f}' for q in ("median", "p95")))
        lines.append("| " + " | ".join(fields) + " |")
    lines.extend(["", "RAM and time show median / nearest-rank p95. All taps pooled for Tap. "
                  "Launch includes process creation; both startup times end at the first verified frame. "
                  "Tap includes SDK wake-up waits until the DOM and canvas show the requested state. "
                  "Sizes exclude OS dependencies. Budget charges overlap RSS; do not add them.", ""])
    return "\n".join(lines)


def revision():
    if not (ROOT / ".git").exists():
        return "source archive"
    sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    changed = subprocess.check_output(["git", "status", "--porcelain", "-uno"], cwd=ROOT)
    return sha + (" (tracked edits)" if changed else "")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="new results directory")
    parser.add_argument("--rounds", type=int, default=24, help="multiple of four for balanced order")
    parser.add_argument("-j", type=int, default=8, help="parallel build jobs")
    args = parser.parse_args()
    if not (MAC or sys.platform.startswith("linux")):
        parser.error("requires macOS or Linux with /proc")
    if not 4 <= args.rounds <= 600 or args.rounds % len(PRESETS) or args.j < 1:
        parser.error("use 4–600 rounds in multiples of four, with positive build jobs")
    args.output.mkdir(parents=True)
    data = dict(platform=platform.platform(), revision=revision(), rounds=args.rounds,
                cmake=subprocess.check_output(["cmake", "--version"], text=True).splitlines()[0],
                sources={name: digest(HERE / name) for name in ("run.py", "dashboard.c")})
    with tempfile.TemporaryDirectory(prefix="libtilefinch-") as tmp:
        work = Path(tmp).resolve()
        build(work, args.j)
        data["libraries"], data["client"] = compile_client(work)
        data["frames"] = measure(data["libraries"], args.rounds)
    (args.output / "samples.json").write_text(json.dumps(data, indent=2) + "\n")
    table = report(data)
    (args.output / "report.md").write_text(table)
    print(table)


if __name__ == "__main__":
    main()
