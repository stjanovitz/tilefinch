#!/usr/bin/env python3
"""Page scripts see what CSS, Fetch and Web Animations specify for `<style>`
media and disabling, `data:` addresses, and `Element.animate`.

tests/fixtures/page-script-behaviour.js holds the checks and their expected
values, which Chromium gives. They run over HTTP: modules, script elements and
content security policy need a page load. A second page's policy forbids
`data:`, which every kind of `data:` load must then respect. A third checks
that the first layout shows what a stylesheet's load handler changed.
"""
from __future__ import annotations

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import json
import subprocess
import sys
import threading
import time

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


def run_page(lab: Path, output: Path, page: bytes, policy: str | None) -> int:
    results: list[bytes] = []
    arrived = threading.Event()

    class Server(BaseHTTPRequestHandler):
        def log_message(self, *_arguments) -> None:
            pass

        def reply(self, body: bytes, kind: str) -> None:
            self.send_response(200)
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
    commands.write_text("pump 250\n" * 200 + "quit\n")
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


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(f"usage: {sys.argv[0]} LAB OUTPUT_DIRECTORY")
    lab, output = (Path(argument).resolve() for argument in sys.argv[1:])
    count = run_page(lab, output / "checks", PAGE, None)
    count += run_page(lab, output / "policy", REFUSED, POLICY)
    count += run_page(lab, output / "handler", HANDLER, None)
    print(f"{count} page script checks passed")


if __name__ == "__main__":
    main()
