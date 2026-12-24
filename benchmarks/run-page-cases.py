#!/usr/bin/env python3
"""Lay out and paint the small pages of tests/page-cases and compare them
with Chromium.

Each NAME.html holds one behaviour that a real site once got wrong here.
chromium/NAME.json holds where Chromium puts every element. A page passes while

- each element is within a pixel of Chromium, or exactly where the JSON
  file's "known" says Tilefinch puts it instead, and
- no more pixels differ from Chromium's screen than the file's "pixels".

The screens are not in the repository. --chromium leaves them in the ignored
fidelity/page-cases; without them only the places are compared.

This is an optional check for before a release, not a CTest target; see
docs/FIDELITY.md, "Page cases".

Usage:
    run-page-cases.py [NAME...]            compare
    run-page-cases.py --accept [NAME...]   take today's differences as known
    run-page-cases.py --chromium BIN NAME...
                                           record Chromium's side again
"""

from __future__ import annotations

import argparse
import concurrent.futures
import functools
import http.server
import json
import re
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "benchmarks"))

from reference_frame import read_png, read_ppm, write_png_rgb

WIDTH, HEIGHT = 480, 272
CASES = ROOT / "tests" / "page-cases"
REFERENCES = CASES / "chromium"
SCREENS = ROOT / "fidelity" / "page-cases"
# How far an element may be from Chromium, and from its known place.
NEAR, SAME = 1.0, 0.25
# A channel further apart than this is another colour, not another rounding.
CHANNEL = 48
# Differing pixels a page may gain before it fails.
PIXELS = 24
# The lab prints at most this much of a script's value.
SLICE, SLICES = 1000, 24

# Every rendered element's name and place, in tenths of a pixel. SVG content,
# line breaks and the options of a closed menu are left to the picture.
BOXES = r"""(d => [...d.body.querySelectorAll('*')].filter(e =>
 !e.ownerSVGElement && !/^(script|style|template|link|meta|title|noscript|w?br|option)$/i
 .test(e.tagName)).map(e => { const r = e.getBoundingClientRect();
 return [e.tagName.toLowerCase() + (e.id ? '#' + e.id : ''),
 r.left, r.top, r.width, r.height].map(v => typeof v === 'string' ? v
 : Math.round(v * 10)).join(' '); }).join(';'))""".replace("\n", "")

# Chromium shows many pages at once, each in a frame of the screen's size, so
# that one start of it measures and photographs them all.
SHEET = """<!doctype html><style>body{margin:0}pre{display:none}
iframe{display:block;border:0}</style>%s<pre id=o></pre><script>onload = () =>
setTimeout(() => { o.textContent = [...document.querySelectorAll('iframe')]
.map(f => 'BOXES[' + %s(f.contentDocument) + ']').join('\\n'); }, 700)
</script>"""
SHEET_PAGES = 40


class Pages(http.server.SimpleHTTPRequestHandler):
    """Serves the pages. A script comes first in each, as the lab starts a
    page's script engine only for a page that has one."""

    def log_message(self, *_args):
        pass

    def do_GET(self):
        name = self.path.lstrip("/").split("?")[0]
        if name.startswith("sheet/"):
            body = SHEET % ("".join(
                f'<iframe width={WIDTH} height={HEIGHT} src="/{page}.html">'
                "</iframe>" for page in name[6:].split(",")), BOXES)
        elif name.endswith(".html") and (CASES / name).is_file():
            page = (CASES / name).read_text(encoding="utf-8")
            head = re.match(r"(?i)\s*<!doctype[^>]*>", page)
            at = head.end() if head else 0
            body = page[:at] + "<script>0</script>" + page[at:]
        else:
            super().do_GET()
            return
        data = body.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class Server(http.server.ThreadingHTTPServer):
    def handle_error(self, _request, _address):
        """A page that closes before an answer is no error here."""


def parse_boxes(text: str) -> list[list]:
    rows = []
    for entry in filter(None, text.split(";")):
        name, *numbers = entry.split(" ")
        rows.append([name] + [int(number) / 10 for number in numbers])
    return rows


def tilefinch(lab: Path, origin: str, name: str, work: Path):
    frame = work / f"{name}.ppm"
    commands = work / f"{name}.commands"
    commands.write_text(
        # Pictures arrive over the loopback in their own time; a style sheet
        # or script may ask for more of them.
        "pump 30 33\ndrain-fetches 10000\nidle 100\n" * 3 +
        f"render {frame}\n"
        f"js (globalThis.caseBoxes = {BOXES}(document)).length\n"
        + "".join(f"js globalThis.caseBoxes.slice({at * SLICE}, "
                  f"{(at + 1) * SLICE})\n" for at in range(SLICES))
        + "quit\n", encoding="utf-8")
    run = subprocess.run(
        [str(lab), "--url", f"{origin}/{name}.html", "--fetch-scripts",
         "--psp-profile", "realistic", "--commands", str(commands),
         "--no-loop-capture", "--output", str(work / f"{name}.last.ppm")],
        capture_output=True, text=True, errors="replace", timeout=60)
    values = re.findall(r'^loop-js ok=yes value="(.*)" error=""$',
                        run.stdout, re.MULTILINE)
    if not frame.exists() or len(values) != SLICES + 1:
        raise RuntimeError("the page did not run: "
                           + (run.stdout + run.stderr).strip()[-300:])
    text = "".join(values[1:])
    if len(text) != int(values[0]):
        raise RuntimeError(f"{values[0]} characters of boxes, more than "
                           f"{SLICE * SLICES}")
    return parse_boxes(text), read_ppm(frame)[2]


def chromium(binary: str, origin: str, names: list[str], work: Path) -> None:
    sheet = f"{origin}/sheet/{','.join(names)}"
    shot = work / "chromium.png"
    height = HEIGHT * len(names)

    def start(argument: str) -> str:
        with tempfile.TemporaryDirectory(dir=work) as profile:
            return subprocess.run(
                [binary, "--no-sandbox", "--hide-scrollbars", "--disable-gpu",
                 "--force-device-scale-factor=1",
                 "--user-data-dir=" + profile, "--virtual-time-budget=6000",
                 f"--window-size={WIDTH},{height}", argument, sheet],
                capture_output=True, text=True, timeout=240).stdout
    found = re.findall(r"BOXES\[(.*?)\]$", start("--dump-dom").replace(
        "]</pre>", "]\n"), re.MULTILINE)
    if len(found) != len(names):
        raise RuntimeError(f"Chromium measured {len(found)} of "
                           f"{len(names)} pages")
    start(f"--screenshot={shot}")
    width, tall, pixels = read_png(shot)[:3]
    if (width, tall) != (WIDTH, height):
        raise RuntimeError(f"Chromium drew {width}x{tall}")
    size = WIDTH * HEIGHT * 3
    for index, name in enumerate(names):
        write_png_rgb(SCREENS / f"{name}.png", WIDTH, HEIGHT,
                      pixels[index * size:(index + 1) * size], filtered=True)
        boxes, path = parse_boxes(found[index]), REFERENCES / f"{name}.json"
        if not path.exists() or json.loads(path.read_text())["boxes"] != boxes:
            store(name, {"boxes": boxes, "known": {}, "pixels": 0})


def store(name: str, record: dict) -> None:
    rows = ",\n  ".join(json.dumps(row) for row in record["boxes"])
    known = ",\n  ".join(f"{json.dumps(key)}: {json.dumps(value)}"
                         for key, value in record["known"].items())
    (REFERENCES / f"{name}.json").write_text(
        '{"boxes": [\n  ' + rows + '\n],\n"known": {'
        + ("\n  " + known + "\n" if known else "")
        + '},\n"pixels": ' + str(record["pixels"]) + "}\n", encoding="utf-8")


def apart(first: list, second: list) -> float:
    return max(abs(a - b) for a, b in zip(first, second))


def differing_pixels(first: bytes, second: bytes) -> int:
    if first == second:
        return 0
    count = 0
    for at in range(0, len(first), WIDTH * 3):
        a, b = first[at:at + WIDTH * 3], second[at:at + WIDTH * 3]
        if a == b:
            continue
        far = [abs(x - y) > CHANNEL for x, y in zip(a, b)]
        count += sum(map(any, zip(far[0::3], far[1::3], far[2::3])))
    return count


def judge(record: dict, boxes: list[list],
          pixels: int | None) -> tuple[list, list, dict]:
    """What got worse, what got better, and the differences there are now."""
    worse, better, known = [], [], {}
    expected = record["boxes"]
    names = [row[0] for row in boxes]
    if names != [row[0] for row in expected]:
        return [f"{len(boxes)} elements, Chromium has {len(expected)}, or "
                "their names differ"], [], record["known"]
    for index, (row, want) in enumerate(zip(boxes, expected)):
        accepted = record["known"].get(str(index))
        if apart(row[1:], want[1:]) <= NEAR:
            if accepted is not None:
                better.append(f"element {index} {row[0]} is where Chromium "
                              "has it")
            continue
        known[str(index)] = row[1:]
        if accepted is None or apart(row[1:], accepted) > SAME:
            worse.append(f"element {index} {row[0]} at {row[1:]}, Chromium "
                         f"{want[1:]}"
                         + (f", known {accepted}" if accepted else ""))
    if pixels is None:
        pass
    elif pixels > record["pixels"] + PIXELS:
        worse.append(f"{pixels} pixels differ, {record['pixels']} known")
    elif pixels < record["pixels"] - PIXELS:
        better.append(f"{pixels} pixels differ, {record['pixels']} known")
    return worse, better, known


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("names", nargs="*")
    parser.add_argument("--lab", type=Path, default=ROOT
                        / "build-preset-release/psp-browser-interactive-lab")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--work-dir", type=Path)
    parser.add_argument("--accept", action="store_true")
    parser.add_argument("--chromium", metavar="BIN")
    options = parser.parse_args()
    names = options.names or sorted(path.stem for path in
                                    CASES.glob("*.html"))
    if options.chromium and not options.names:
        parser.error("name the pages to record")
    server = Server(
        ("127.0.0.1", 0), functools.partial(Pages, directory=str(CASES)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    origin = f"http://127.0.0.1:{server.server_address[1]}"

    with tempfile.TemporaryDirectory() as scratch:
        work = options.work_dir or Path(scratch)
        work.mkdir(parents=True, exist_ok=True)
        work = work.resolve()

        def run(name: str) -> tuple[list, list, int]:
            try:
                record = json.loads(
                    (REFERENCES / f"{name}.json").read_text())
                boxes, frame = tilefinch(options.lab.resolve(), origin, name,
                                         work)
                screen = SCREENS / f"{name}.png"
                pixels = differing_pixels(
                    frame, read_png(screen)[2]) if screen.exists() else None
                worse, better, known = judge(record, boxes, pixels)
                if options.accept:
                    if [row[0] for row in boxes] != [
                            row[0] for row in record["boxes"]]:
                        return worse, [], 0
                    store(name, {"boxes": record["boxes"], "known": known,
                                 "pixels": record["pixels"]
                                 if pixels is None else pixels})
                    worse, better = [], []
                return worse, better, len(known)
            except (RuntimeError, OSError, ValueError,
                    subprocess.TimeoutExpired) as error:
                return [str(error)], [], 0

        if options.chromium:
            REFERENCES.mkdir(exist_ok=True)
            SCREENS.mkdir(parents=True, exist_ok=True)
            for at in range(0, len(names), SHEET_PAGES):
                chromium(options.chromium, origin,
                         names[at:at + SHEET_PAGES], work)
        with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
            results = list(pool.map(run, names))
    server.shutdown()

    failed = 0
    for name, (worse, better, _known) in zip(names, results):
        failed += bool(worse)
        for line in worse:
            print(f"FAIL {name}: {line}")
        for line in better:
            print(f"better {name}: {line}")
    print(f"page cases: {len(names) - failed} of {len(names)} pass; "
          f"{sum(1 for *_, known in results if known)} have elements known "
          "to differ from Chromium")
    without = sum(not (SCREENS / f"{name}.png").exists() for name in names)
    if without:
        print(f"places only, no Chromium screen here, for {without}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
