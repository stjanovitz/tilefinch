#!/usr/bin/env python3
"""Page scripts see what CSS, Fetch and Web Animations specify for `<style>`
media and disabling, `data:` addresses, and `Element.animate`.

tests/fixtures/page-script-behaviour.js holds the checks and their expected
values, which Chromium gives. They run over HTTP: modules, script elements and
content security policy need a page load. A second page's policy forbids
`data:`, which every kind of `data:` load must then respect. A third checks
that the first layout shows what a stylesheet's load handler changed. A fourth
reveals icons while its script keeps replacing other markup: all of them load.
"""
from __future__ import annotations

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import struct
import subprocess
import sys
import threading
import time
import zlib

ROOT = Path(__file__).resolve().parents[1]
CHECKS = ROOT / "tests" / "fixtures" / "page-script-behaviour.js"

PAGE = b"""<!doctype html><meta charset=utf-8><style>body{margin:0}</style>
<body><div id=stage></div><script src=/checks.js></script><script>
(async () => {
  const failures = [];
  for (const [name, run, expected] of CHECKS) {
    let got;
    try {
      got = await Promise.race([run(),
        new Promise((done) => setTimeout(() => done("timed out"), 4000))]);
    } catch (error) { got = "threw " + error; }
    if (String(got) !== expected)
      failures.push(name + ": " + got + ", not " + expected);
  }
  await fetch("/result", {method: "POST",
    body: JSON.stringify([CHECKS.length, failures])});
})();
</script>"""

ICONS = b"""<!doctype html><meta charset=utf-8><style>
.menu{display:none}.open .menu{display:block}i{display:block;width:24px;
height:24px}.a{background:url(/icon-a.png)}.b{background:url(/icon-b.png)}
.c{background:url(/icon-c.png)}</style>
<body>Icons<div class=menu><i class=a></i><i class=b></i>
<i class=c></i></div><script>
let frames = 0;
const aside = document.createElement("div");
setInterval(() => { aside.innerHTML = "<b>m</b>" + ++frames; }, 16);
setTimeout(() => { document.body.className = "open"; }, 300);
(async () => {
  let asked = "";
  for (let i = 0; i < 40 && asked !== "a,b,c"; i++) {
    await new Promise((done) => setTimeout(done, 200));
    asked = await (await fetch("/icons-asked")).text();
  }
  await fetch("/result", {method: "POST", body: JSON.stringify([1,
    asked === "a,b,c" ? [] : ["icons loaded: " + asked]])});
})();
</script>"""

# An SVG that paints a background is found by every look until its picture is
# there: a sprite that fails is asked for once, and again when the page names
# another.
SPRITES = b"""<!doctype html><meta charset=utf-8><style>
svg{width:24px;height:24px;background:url(/icon-a.png)}
p{display:none}p.on{display:block}</style>
<body>Icons<img src=/icon-a.png><div id=box></div><p>more</p><script>
setTimeout(() => {
  document.getElementById("box").innerHTML = ["/sprite.svg#gone",
    "/missing.svg#a"].map((name) =>
      `<svg viewBox="0 0 24 24"><use href="${name}"></use></svg>`).join("");
}, 300);
setInterval(() => document.querySelector("p").classList.toggle("on"), 100);
const sleep = (time) => new Promise((done) => setTimeout(done, time)),
  asked = async () => (await fetch("/sprites-asked")).text();
(async () => {
  let first = "", then = "";
  for (let i = 0; i < 30 && first !== "/missing.svg,/sprite.svg"; i++) {
    await sleep(100);
    first = await asked();
  }
  await sleep(2500);
  first = await asked();
  document.querySelector("use").setAttribute("href", "/other.svg#a");
  for (let i = 0; i < 40 && !then.includes("/other.svg"); i++) {
    await sleep(100);
    then = await asked();
  }
  const failures = [];
  if (first !== "/missing.svg,/sprite.svg")
    failures.push("failed sprites asked for: " + first);
  if (!then.includes("/other.svg"))
    failures.push("a new sprite was not asked for: " + then);
  await fetch("/result", {method: "POST",
    body: JSON.stringify([2, failures])});
})();
</script>"""
SPRITE = b"""<svg xmlns="http://www.w3.org/2000/svg"><symbol id="a"
viewBox="0 0 24 24"><path d="M2 2h20v20H2z"/></symbol></svg>"""

REFUSED = b"""<!doctype html><meta charset=utf-8><body><script>
globalThis.ran = 0;
(async () => {
  const failures = [], name = (error) => error.name;
  const expect = (what, got, wanted) => {
    if (got !== wanted) failures.push(what + " under a policy: " + got);
  };
  expect("fetch", await fetch("data:,x").then(() => "ok", name), "TypeError");
  expect("XMLHttpRequest", await new Promise((done) => {
    const request = new XMLHttpRequest();
    request.open("GET", "data:,x");
    request.onload = () => done("load");
    request.onerror = () => done("error");
    request.send();
  }), "error");
  expect("script", await new Promise((done) => {
    const script = document.createElement("script");
    script.src = "data:text/javascript,ran=1";
    script.onload = () => done("load");
    script.onerror = () => done("error");
    document.body.append(script);
  }), "error");
  expect("import", await import("data:text/javascript,ran=1")
    .then(() => "ok", name), "TypeError");
  expect("scripts run", ran, 0);
  await fetch("/result", {method: "POST",
    body: JSON.stringify([5, failures])});
})();
</script>"""
# A stylesheet's load handler restyles the page after its scripts have run,
# while the parser's kept styles serve the first layout: a class and a shadow
# root added there must reach that layout, since nothing asks for another.
HANDLER = b"""<!doctype html><meta charset=utf-8><style>body{margin:0}
.box{height:60px}.box.ready{height:10px}x-card{display:block}
x-card b{display:block;height:30px}</style>
<body><div class=box></div><x-card><b></b></x-card>""" + (
    b"<p>text</p>" * 300) + b"""<script>
const link = document.createElement("link");
link.rel = "stylesheet";
link.href = "/late.css";
link.onload = () => {
  document.querySelector(".box").classList.add("ready");
  document.querySelector("x-card").attachShadow({mode: "open"}).innerHTML =
    "<div style=height:20px></div>";
  setTimeout(() => {
    const seen = [".box", "x-card"].map(
      (name) => document.querySelector(name).offsetHeight).join();
    fetch("/result", {method: "POST", body: JSON.stringify([1,
      seen === "10,20" ? [] : ["heights after a load handler: " + seen]])});
  }, 500);
};
document.head.append(link);
</script><script src=/slow.js></script>"""
POLICY = "default-src 'self'; script-src 'self' 'unsafe-inline'"


def run_page(lab: Path, output: Path, page: bytes, policy: str | None,
             steps: str = "pump 250\n" * 200) -> int:
    results: list[bytes] = []
    arrived = threading.Event()
    icons: set[str] = set()
    sprites: list[str] = []

    class Server(BaseHTTPRequestHandler):
        def log_message(self, *_arguments) -> None:
            pass

        def reply(self, body: bytes, kind: str, status: int = 200) -> None:
            self.send_response(status)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(body)))
            if policy:
                self.send_header("Content-Security-Policy", policy)
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self) -> None:
            if self.path == "/":
                self.reply(page, "text/html")
            elif self.path == "/checks.js":
                self.reply(CHECKS.read_bytes(), "text/javascript")
            elif self.path == "/slow.js":
                time.sleep(0.4)
                self.reply(b"", "text/javascript")
            elif self.path == "/late.css":
                self.reply(b"p{color:#222}", "text/css")
            elif self.path.startswith("/icon-"):
                icons.add(self.path[len("/icon-")])
                self.reply(png(24, 24), "image/png")
            elif self.path.endswith(".svg"):
                sprites.append(self.path)
                found = self.path != "/missing.svg"
                self.reply(SPRITE if found else b"", "image/svg+xml",
                           200 if found else 404)
            elif self.path == "/sprites-asked":
                self.reply(",".join(sorted(sprites)).encode(), "text/plain")
            elif self.path == "/icons-asked":
                self.reply(",".join(sorted(icons)).encode(), "text/plain")
            else:
                self.reply(b"", "text/plain")

        def do_POST(self) -> None:
            length = int(self.headers.get("Content-Length") or 0)
            results.append(self.rfile.read(length))
            self.reply(b"ok", "text/plain")
            arrived.set()

    server = ThreadingHTTPServer(("127.0.0.1", 0), Server)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    output.mkdir(parents=True, exist_ok=True)
    commands = output / "commands.txt"
    commands.write_text(steps + "quit\n")
    log = output / "lab.log"
    with log.open("w") as stream:
        process = subprocess.Popen(
            [str(lab), "--url", f"http://127.0.0.1:{server.server_port}/",
             "--fetch-scripts", "--commands", str(commands),
             "--no-loop-capture", "--output", str(output / "frame.ppm"),
             "--script-timeout-ms", "20000"],
            stdout=stream, stderr=stream, cwd=output)
        try:
            arrived.wait(50)
        finally:
            process.kill()
            process.wait()
            server.shutdown()
            server.server_close()
    if not results:
        raise AssertionError("the page reported nothing:\n"
                             + log.read_text(errors="replace")[-2000:])
    count, failures = json.loads(results[0])
    if failures:
        raise AssertionError("\n".join(failures))
    return count


def png(width: int, height: int) -> bytes:
    def chunk(kind: bytes, data: bytes) -> bytes:
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data)))
    row = b"\0" + b"\x80\x40\x20" * width
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height,
                                         8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(row * height))
            + chunk(b"IEND", b""))


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(f"usage: {sys.argv[0]} LAB OUTPUT_DIRECTORY")
    lab, output = (Path(argument).resolve() for argument in sys.argv[1:])
    count = run_page(lab, output / "checks", PAGE, None)
    count += run_page(lab, output / "policy", REFUSED, POLICY)
    count += run_page(lab, output / "handler", HANDLER, None)
    count += run_page(lab, output / "icons", ICONS, None,
                      "tick 1 16\nidle 1\n" * 1500)
    count += run_page(lab, output / "sprites", SPRITES, None,
                      "tick 1 16\nidle 1\n" * 1500)
    print(f"{count} page script checks passed")


if __name__ == "__main__":
    main()
