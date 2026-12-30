#!/usr/bin/env python3
"""Measure real PSP input feedback against a private offline replay corpus."""

import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
from urllib.parse import urlsplit

from psplink_journey import ROOT, JourneyError, require, run_cases, write_boot


SCENARIO = "responsiveness.txt"
STEPS = """no-focus-hashes
hold-page 1 down
tap-after-live 35 right
tap-after-live 100 rtrigger
wait-page 6
mark-page pair
hold-page 26 down
wait-page 6
mark-page held
tap-page up
wait-page 5
mark-page reverse
tap-page rtrigger
wait-page 8
mark-page scroll
tap-live rtrigger
wait-live 2
tap-live rtrigger
wait-page 12
mark-page burst
tap-page ltrigger
wait-page 12
mark-page back
"""


def prepare_case(stage, corpus, name, *, javascript=True):
    require(valid_name(name), "Invalid replay name")
    case = corpus / name
    capture = case / "capture"
    require(not case.is_symlink() and not capture.is_symlink(), "Invalid replay folder")
    url = json.loads((case / "meta.json").read_text())["url"]
    require(isinstance(url, str) and len(url.encode()) < 512
            and url.startswith("https://") and urlsplit(url).hostname
            and urlsplit(url).username is None and not re.search(r"[\x00-\x20\x7f]", url),
            "Invalid replay address")
    trace = stage / name
    trace.mkdir()
    manifest = capture / "trace.meta"
    require(not manifest.is_symlink(), "Invalid replay manifest")
    fields = dict(line.split("=", 1) for line in manifest.read_text().splitlines() if "=" in line)
    count = int(fields["record-count"])
    require(fields.get("capture-complete") == "yes" and 0 < count <= 4096,
            "Incomplete replay")
    shutil.copyfile(manifest, trace / manifest.name)
    for i in range(count):
        for kind in ("meta", "body", "request"):
            path = capture / f"{i:04}.{kind}"
            if kind == "request" and not path.exists():
                continue
            require(path.is_file() and not path.is_symlink(), f"Missing record: {path.name}")
            shutil.copyfile(path, trace / path.name)
    write_boot(stage, name, url, SCENARIO, javascript=javascript)
    (stage / SCENARIO).write_text(STEPS)
    return SCENARIO


def valid_name(name):
    # "none" is the firmware configuration sentinel for live networking.
    return re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,47}", name) and name not in ("host0", "fonts", "none")


def on_screen(row):
    # The firmware's visible bit records focus ownership, not clipping.
    if row.get("visible") != "1":
        return False
    x, y, w, h = map(int, row["rect"].split(","))
    return w > 0 and h > 0 and x < 480 and y < 272 and x + w > 0 and y + h > 0


def feedback(log):
    """Pairs are first visible and complete, in microseconds from the same press."""
    data = dict(focus=[], scroll=[], noop=0, superseded=0, unconfirmed_focus=[],
                previews=[], superseded_focus_previews=[], focus_actions=[], scroll_actions=[])
    early = None
    pending_superseded_scroll = 0
    for line in log.splitlines():
        tag, _, fields = line.partition(": ")
        if tag not in ("tilefinch-focus-first-visible", "tilefinch-focus-feedback",
                       "tilefinch-focus-feedback-incomplete", "tilefinch-scroll-feedback"):
            continue
        row = dict(field.split("=", 1) for field in fields.split() if "=" in field)
        action = row["action"]
        if tag == "tilefinch-focus-feedback-incomplete":
            require(row.get("reason") == "superseded", "Focus cancelled by navigation")
            if early is not None:
                require(early[0] == action, "Mismatched superseded focus")
                data["superseded_focus_previews"].append(list(early))
            early = None
            data["superseded"] += 1
            if action in ("16", "17"):
                pending_superseded_scroll += 1
            continue
        if tag == "tilefinch-scroll-feedback":
            if row.get("noop") == "1":
                data["noop"] += 1
                continue
            if row.get("superseded") == "1":
                if pending_superseded_scroll > 0:
                    pending_superseded_scroll -= 1
                else:
                    data["superseded"] += 1
                continue
            first = int(row["first-visible"].removesuffix("us"))
            if action == "preview":
                data["previews"].append(first)
                continue
            kind = "scroll"
        else:
            pending_superseded_scroll = 0
            if tag == "tilefinch-focus-first-visible":
                require(early is None and row.get("native") == "1", "Invalid native receipt")
                early = (action, int(row["elapsed"].removesuffix("us")))
                continue
            require(early is None or early[0] == action, "Mismatched focus receipts")
            first = early[1] if early else None
            early = None
            # Authored styling can replace the browser ring at completion.
            # Count that only with proof the early native ring was presented.
            require(row.get("shown") == "1", "Unpublished focus")
            if first is None and not on_screen(row):
                data["unconfirmed_focus"].append([action, int(row["elapsed"].removesuffix("us"))])
                continue
            kind = "focus"
        full = int(row["elapsed"].removesuffix("us"))
        require(0 < (first if first is not None else full) <= full, "Invalid feedback time")
        data[kind].append([first or full, full])
        data[kind + "_actions"].append(action)
    require(early is None, "Unfinished focus preview")
    return data


def verify(log, url):
    require("tilefinch-log: finish outcome=clean-exit healthy=1\n" in log, "Unhealthy exit")
    stall = re.search(r"^tilefinch-input-script: outcome=stalled steps=(\d+/\d+)", log, re.M)
    if stall:
        raise JourneyError(f"Script stalled at {stall[1]}")
    require(re.search(r"^tilefinch-input-script: outcome=complete ", log, re.M),
            "Incomplete script")
    require("tilefinch-input-timing: focus-hashes=0\n" in log
            and "tilefinch-focus-frame:" not in log, "Focus hashes contaminate timing")
    pages = re.findall(r"^tilefinch-input-page: mark=(\w+) generation=(\d+) loaded=1 "
                       r"resources-pending=([01]) scroll=(\d+) url=(.+)$", log, re.M)
    require([p[0] for p in pages] == ["pair", "held", "reverse", "scroll", "burst", "back"]
            and all(p[1] == pages[0][1] and p[4] == url for p in pages),
            "Missing checkpoint or unexpected page change")
    edges = re.findall(r"^tilefinch-input-script-edge: step=\d+ buttons=(0x\w+) "
                       r"receiver=(main|supervisor) ready=([01]) at-us=(\d+)", log, re.M)
    require([int(e[0], 16) for e in edges] == [2, 8, 512, 2, 1, 512, 512, 512, 256],
            "Missing or extra controller edge")
    requests = re.findall(r"^tilefinch-input-request: step=\d+ buttons=(0x\w+) "
                          r"requested-us=(\d+) sampled-us=(\d+) wait-us=(\d+)", log, re.M)
    require([int(r[0], 16) for r in requests] == [8, 512]
            and all(int(r[2]) - int(r[1]) == int(r[3]) for r in requests),
            "Missing or inconsistent scheduled input")
    data = feedback(log)
    data["wait_us"] = [int(r[3]) for r in requests]
    data["busy_edges"] = sum(e[2] == "0" for e in edges)
    data["supervisor_edges"] = sum(e[1] == "supervisor" for e in edges)
    data["scroll_y"] = [int(p[3]) for p in pages]
    data["pending_marks"] = [p[0] for p in pages if p[2] == "1"]
    load = re.search(r"^tilefinch-load-experience: scope=initial status=\d+ "
                     r"first-present=(\d+)ms .*? loaded=(\d+)ms", log, re.M)
    if load:
        data["preview_ms"], data["loaded_ms"] = map(int, load.groups())
    parse = re.search(r"^tilefinch-navigation-parse-phases: .*? script=(\d+)us ", log, re.M)
    if parse:
        data["parser_script_us"] = int(parse[1])
    data["script_breakers"] = re.findall(r"^engine: tilefinch-script-breaker: reason=([\w-]+)", log, re.M)
    scripts = re.search(r"^tilefinch-input-script-js: mark=back discovered=\d+ attempted=(\d+)", log, re.M)
    if scripts:
        data["scripts_attempted"] = int(scripts[1])
    # Keep the time before scripts can first drive a painted page separate
    # from button latency. This is not a physical button-to-panel clock.
    sample = re.search(r"^tilefinch-boot-input: first-sample=(\d+)us", log, re.M)
    if sample:
        data["first_sample_to_edge_us"] = int(edges[0][3]) - int(sample[1])
    gaps = {}
    for duration, phase in re.findall(
            r"^tilefinch-cooperate-slow-gap: elapsed=(\d+)us from=([\w-]+)", log, re.M):
        gaps[phase] = max(int(duration), gaps.get(phase, 0))
    data["max_gap_us"] = gaps
    data["checks"] = []
    if (len(data["scroll"]) != 5 or data["scroll_actions"][-1] != "16"
            or any(a not in ("17", "completion") for a in data["scroll_actions"][:-1])):
        data["checks"].append("incomplete scroll sequence")
    if data["focus_actions"].count("4") < 3 or "3" not in data["focus_actions"]:
        data["checks"].append("held direction or reverse missing")
    if "6" not in data["focus_actions"]:
        data["checks"].append("timed focus not completed")
    elif data["focus"][data["focus_actions"].index("6")][0] < data["wait_us"][0]:
        data["checks"].append("focus time excludes sampling wait")
    if data["scroll"] and data["scroll"][0][0] < data["wait_us"][1]:
        data["checks"].append("scroll time excludes sampling wait")
    _, held, reverse, scroll, burst, back = data["scroll_y"]
    targets = {name: (kind, index) for name, kind, index in re.findall(
        r"^tilefinch-input-focus-target: mark=(\w+) kind=(\d+) index=(\d+) ", log, re.M)}
    if not data["focus"] or "held" not in targets or "reverse" not in targets:
        data["checks"].append("missing focus")
    elif targets["held"] == targets["reverse"] and held == reverse:
        data["checks"].append("no focus reversal")
    if "reverse" in targets and any(targets.get(mark) != targets["reverse"]
                                    for mark in ("scroll", "burst", "back")):
        data["checks"].append("focus lost or changed during scrolling")
    if not (reverse < scroll < burst and back < burst):
        data["checks"].append("scroll burst or return")
    if not re.search(r"^tilefinch-trace-replay-io: mark=back .* bytes=[1-9]", log, re.M):
        data["checks"].append("no replay I/O")
    return data


def preview_feedback(log):
    """First successful presentation at the requested loading-page position."""
    before, ready, _ = log.partition("tilefinch-boot-timing: stage=interactive-ready ")
    requests = re.findall(r"^tilefinch-preview-validation: scroll=page-down y=([1-9]\d*)/\d+ "
                          r"content-end=\d+ requested-us=(\d+)$", before, re.M)
    require(ready and len(requests) == 1, "Missing initial scrollable preview or request")
    y, start = requests[0]
    for stamp, position in re.findall(
            r"^tilefinch-preview-published: at-us=(\d+) y=(\d+) complete=[01]$", before, re.M):
        if position == y and int(stamp) >= int(start):
            return int(stamp) - int(start)
    raise JourneyError("No moved preview presented during initial loading")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build-preset-psp-validation")
    parser.add_argument("--corpus", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--recheck", action="store_true", help="Inspect existing logs only")
    parser.add_argument("--no-js", action="store_true", help="Run a separate script-off control")
    parser.add_argument("--preview-scroll", action="store_true",
                        help="Also scroll the first scrollable preview before the interactive loop")
    parser.add_argument("cases", nargs="+")
    args = parser.parse_args()
    args.out = args.out.resolve()
    require(len(set(args.cases)) == len(args.cases) and
            all(valid_name(n) for n in args.cases),
            "Expected unique replay names")
    failures = []
    results = []

    def report(name, log):
        result = args.out / name
        try:
            if not args.recheck:
                for mark in re.findall(r"^tilefinch-input-script: capture=(\w+) written=1 ", log, re.M):
                    path = args.out / "host0" / f"frame-mark-{mark}.ppm"
                    shutil.copyfile(path, result / path.name)
            require((result / SCENARIO).read_text() == STEPS, "Different input sequence")
            url = json.loads((args.corpus / name / "meta.json").read_text())["url"]
            data = verify(log, url)
            if args.preview_scroll:
                data["preview_scroll_us"] = preview_feedback(log)
                print(name, "preview scroll %.1f ms" % (data["preview_scroll_us"] / 1000))
            results.append(data)
            if not args.recheck:
                (result / "timing.json").write_text(json.dumps(data, indent=2) + "\n")
            print(name, "peak first/complete (ms):", peaks(data),
                  "busy edges:", data["busy_edges"],
                  "script guards:", ",".join(data["script_breakers"]) or "-",
                  *data["checks"], flush=True)
            if data["checks"]:
                failures.append(name)
        except (JourneyError, KeyError, ValueError) as error:
            print(name, "incomplete evidence:", error, flush=True)
            failures.append(name)

    if args.recheck:
        for name in args.cases:
            report(name, (args.out / name / "tilefinch-validation.txt").read_text(errors="replace"))
    else:
        def prepare(stage, name):
            scenario = prepare_case(stage, args.corpus, name, javascript=not args.no_js)
            if args.preview_scroll:
                with (stage / "boot.cfg").open("a") as boot:
                    boot.write("validation_preview_scroll=1\n")
            shutil.copyfile(stage / "profile.cfg", args.out / name / "initial-profile.cfg")
            return scenario

        run_cases(args, args.cases, prepare, report, timeout=180, collect_stalls=True)
    require(not failures, "Needs review: " + ", ".join(failures))
    if len(args.cases) >= 8:
        require(any(result["supervisor_edges"] for result in results),
                "No supervisor input: repeat under load")
        require(any(result["pending_marks"] for result in results),
                "No background resources at checkpoints")


def peaks(data):
    def pair(kind):
        return "/".join(f"{max(column) / 1000:.1f}" for column in zip(*data[kind])) or "-"

    return f"focus {pair('focus')} scroll {pair('scroll')}"


if __name__ == "__main__":
    try:
        main()
    except (JourneyError, OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
        raise SystemExit(str(error))
