#!/usr/bin/env python3
"""Release-check Basic view against private keyed, offline census captures."""

import argparse
import json
from pathlib import Path
import re
import subprocess


def checkpoint(label, *commands):
    return [*commands, "status", f"frame-hash {label}", f"render {label}.ppm"]


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def parse_checkpoints(log):
    latest = None
    points = {}
    for line in log.splitlines():
        match = re.match(
            r'^loop frame=\d+ .* scroll=(\d+)/\d+ focus=(\w+:\d+) '
            r'rect=([-\d,]+) links=(\d+) controls=(\d+) .* loads=(\d+)', line
        )
        if match:
            scroll, focus, rect, links, controls, loads = match.groups()
            latest = (int(scroll), focus, rect, int(links) + int(controls), int(loads))
        match = re.fullmatch(r"loop-frame-hash label=([\w-]+) hash=([0-9a-f]+)", line)
        if latest is not None and match:
            points[match[1]] = (*latest, match[2])
    return points


def check(args, case, capture, commands):
    case_root = args.corpus / capture
    trace = case_root / "capture"
    require("capture-complete=yes" in (trace / "trace.meta").read_text(),
            f"{case}: incomplete trace")
    url = json.loads((case_root / "meta.json").read_text())["url"]
    out = args.out / case
    out.mkdir()
    steps = ["pump 150 33", "idle 300", "top", "basic-on", *commands, "quit"]
    (out / "commands").write_text("\n".join(steps) + "\n")
    with (out / "lab.log").open("wb") as log, (out / "lab.err").open("wb") as err:
        result = subprocess.run([
            str(args.lab), "--url", url, "--fetch-scripts", "--psp-profile", "realistic",
            "--content-blocker", "basic", "--hide-cookie-banners", "--hide-page-ads",
            "--user-css-before-load", "--deterministic-replay-seed", "1",
            "--replay-http-response-keyed", str(trace), "--no-loop-capture",
            "--output", "final.ppm", "--commands", "commands",
        ], cwd=out, stdout=log, stderr=err, timeout=120, check=False)
    log = (out / "lab.log").read_text(errors="replace")
    require(result.returncode == 0 and "loop-basic prepared=yes activated=yes" in log,
            f"{case}: Basic view did not complete; see {out / 'lab.log'}")
    teardown = re.search(r"^interactive teardown=0 active=0 .* peak=(\d+) .* status=PASS$",
                         log, re.M)
    require(teardown and int(teardown[1]) <= 32 * 1024 * 1024,
            f"{case}: page memory or teardown failed")
    return parse_checkpoints(log), log, url


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--lab", type=Path, required=True)
    p.add_argument("--corpus", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    for name in ("article", "catalog", "reference", "form"):
        p.add_argument(f"--{name}", required=True, help="Capture directory name")
    p.add_argument("--article-menu-stops", type=int, choices=(1, 2, 3), default=2)
    p.add_argument("--submit-label", required=True)
    args = p.parse_args()
    args.lab = args.lab.resolve(strict=True)
    args.corpus = args.corpus.resolve(strict=True)
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=False)

    article = checkpoint("menu", *["dpad-right"] * args.article_menu_stops)
    article += checkpoint("expanded", "cross") + checkpoint("collapsed", "cross")
    a, _, _ = check(args, "article", args.article, article)
    menu, expanded, collapsed = (a[k] for k in ("menu", "expanded", "collapsed"))
    require(menu[0] < 272 and menu[1].startswith("control:"),
            "article: the D-pad did not reach the nearby disclosure")
    require(expanded[0:3] == menu[0:3] and expanded[3] > menu[3]
            and menu == collapsed, "article: disclosure did not reopen/close in place")

    for case in ("catalog", "reference"):
        steps = ["link-urls"] + checkpoint("focused", "dpad-right")
        steps += checkpoint("main", "cross") + checkpoint("returned", "ltrigger")
        points, log, url = check(args, case, getattr(args, case), steps)
        require(points["focused"][1].startswith("link:")
                and points["main"][0] > points["focused"][0]
                and points["main"][4] == points["focused"][4],
                f"{case}: first action did not jump to main locally")
        # The jump can finish a provisional page and expose more stops.
        # Back still has to restore the same position, control and pixels.
        focused, returned = points["focused"], points["returned"]
        require(focused[:3] == returned[:3] and focused[4:] == returned[4:],
                f"{case}: Back did not restore the focused frame")
        if case == "catalog":
            require(not re.search(r'^loop-link .* url="' + re.escape(url + "#") + r'"$',
                                  log, re.M), "catalog: bare-hash placeholder still focusable")

    steps = []
    for i in range(1, 9):
        steps += checkpoint(f"stop-{i}", "dpad-right")
    steps += ["find " + args.submit_label]
    points, log, _ = check(args, "form", args.form, steps)
    require(any(point[1].startswith("control:") and point[0] <= 272
                for point in points.values()), "form: no nearby controls in eight presses")
    require(re.search(r"^loop-find ok=1 .* matches=[1-9]\d*", log, re.M),
            "form: submit caption was not found in the rendered text")
    print("Basic view site journeys: PASS (disclosure, landmark, Back, form)")


if __name__ == "__main__":
    main()
