"""Behavior checks for requests, addresses, site data and page events, against
a loopback server. The cases are in fixtures/web-network-regressions.js."""

import http.server
import json
import pathlib
import re
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

CASES = pathlib.Path(__file__).parent / "fixtures" / "web-network-regressions.js"
PAGE = """<!doctype html><meta charset="utf-8"><title>cases</title>
<body><script>
const order = [], note = (name) => order.push(name + ':' + document.readyState);
document.addEventListener('readystatechange', () => note('change'));
document.addEventListener('DOMContentLoaded', () => note('parsed'));
</script><div id="mount"></div>
<script defer src="/script?body=note('defer')"></script>
<script type="module">note('module')</script><script src="/cases.js"></script>"""


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def finish(self):
        try:
            super().finish()
        except OSError:
            pass

    def reply(self, status, body, kind="text/plain", reason=None, **headers):
        self.send_response(status, reason)
        self.send_header("Content-Type", kind)
        for name, value in headers.items():
            self.send_header(name.replace("_", "-"), value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def answer(self):
        parts = urllib.parse.urlsplit(self.path)
        query = dict(urllib.parse.parse_qsl(parts.query))
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        if parts.path == "/":
            self.reply(200, PAGE.encode(), "text/html")
        elif parts.path == "/cases.js":
            self.reply(200, CASES.read_bytes(), "text/javascript")
        elif parts.path == "/echo":
            self.reply(200, json.dumps({
                "method": self.command, "url": self.path,
                "headers": {k.lower(): v for k, v in self.headers.items()},
                "body": body.decode("latin1")}).encode(), "application/json")
        elif parts.path == "/status":
            self.reply(int(query["code"]), b"body", reason=query.get("reason"))
        elif parts.path == "/page":
            self.reply(200, query["body"].encode(), "text/html")
        elif parts.path == "/script":
            self.reply(200, query["body"].encode(), "text/javascript")
        elif parts.path == "/bytes":
            self.reply(200, bytes(int(query["count"])))
        elif parts.path == "/redirect":
            self.reply(302, b"", Location=query["to"])
        elif parts.path == "/readers":
            self.reply(200, self.server.readers_page, "text/html")
        elif parts.path == "/paused":
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(900 * 1024))
            self.end_headers()
            self.wfile.write(b'a' * 64)
            self.wfile.flush()
            time.sleep(0.15)
            self.wfile.write(b'b' * (900 * 1024 - 64))
        elif parts.path == "/stream":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Connection", "close")
            self.end_headers()
            self.close_connection = True
            try:
                for index in range(int(query["count"])):
                    self.wfile.write(b"part %d\n" % index)
                    self.wfile.flush()
                    time.sleep(0.06)
            except OSError:
                pass
        else:
            self.reply(404, b"none")

    do_GET = do_POST = do_PUT = do_OPTIONS = answer


def check_idle_readers(lab, server, work):
    # Each response fits its own cap but exceeds the streaming window.
    # Releasing the locks must leave capacity for an unrelated request,
    # without discarding the unread tails when the page resumes.
    server.readers_page = b"""<!doctype html><body><script>
    (async () => {
      const paused = await Promise.all([1,2].map(async i => {
        const stream = (await fetch('/paused?' + i)).body, reader = stream.getReader();
        const first = await reader.read();
        reader.releaseLock();
        return [stream,first.value.length];
      }));
      await (await fetch('/bytes?count=1')).text();
      for (const [stream, prefix] of paused) {
        const reader = stream.getReader();
        let size = prefix;
        for (let part; !(part = await reader.read()).done;) size += part.value.length;
        if (prefix !== 64 || size !== 900 * 1024) throw Error('lost bytes');
      }
      const controller = new AbortController();
      const response = await fetch('/paused?abort', {signal:controller.signal});
      const reader = response.body.getReader();
      await reader.read();
      for (let n=0; n<1200 && !performance.getEntriesByName(response.url).length; ++n)
        await new Promise(resolve => setTimeout(resolve, 16));
      if (!performance.getEntriesByName(response.url).length) throw Error('no timing');
      const reason = new Error('stopped');
      controller.abort(reason);
      // No further read should be needed to reject closed.
      globalThis.resumed = await reader.closed.then(() => false, e => e === reason);
    })().catch(e => globalThis.resumed = String(e));
    </script>"""
    commands = work / "readers"
    commands.write_text("until 1800 16 globalThis.resumed !== undefined\n"
                        "js globalThis.resumed\nquit\n", encoding="utf-8")
    result = subprocess.run(
        [lab, "--url", f"http://127.0.0.1:{server.server_address[1]}/readers",
         "--fetch-scripts", "--script-file-kb", "512", "--commands", str(commands),
         "--no-loop-capture", "--output", str(work / "readers.ppm")],
        capture_output=True, text=True, errors="replace", timeout=30)
    return result


def check_handler_only_shadow(lab, server, work):
    # The first script execution is an event handler, not a parser checkpoint.
    server.readers_page = b"""<!doctype html>
    <body onload="window.ready=!!host.shadowRoot &amp;&amp; !host.querySelector('em')">
    <div id=host><b></b><template shadowrootmode=open><em>inner</em></template></div>
    <button id=go onclick="window.seen=host.shadowRoot.querySelector('em').textContent">Go</button>"""
    commands = work / "handler"
    commands.write_text("tick 5 16\nclick #go\ntick 5 16\n"
                        "js window.ready && window.seen==='inner' && host.children.length===1\n"
                        "quit\n", encoding="utf-8")
    result = subprocess.run(
        [lab, "--url", f"http://127.0.0.1:{server.server_address[1]}/readers",
         "--fetch-scripts", "--commands", str(commands), "--no-loop-capture",
         "--output", str(work / "handler.ppm")],
        capture_output=True, text=True, errors="replace", timeout=30)
    return not result.returncode and 'loop-js ok=yes value="true" error=""' in result.stdout


def check_restored_history(lab, server, work):
    origin = f"http://127.0.0.1:{server.server_address[1]}"
    # A freshly restored realm initially knows only its current position.
    for name, script, steps, expected in [
        ("sparse", "", 'js history.go(-2)\ntick 8 16\n'
         'js history.pushState("branch","","#branch")\n'
         'js [history.length,navigation.entries().length,navigation.canGoForward].join(":")',
         "2:2:false"),
        ("replace", """history.replaceState(history.state,"","#changed");
          globalThis.seen=[navigation.canGoBack,navigation.entries().length,
            navigation.currentEntry.index].join(":")""", "js globalThis.seen", "true:3:2"),
        ("push", """if(history.state==="two"){
          history.pushState("init","","#3");
          history.replaceState("edited","","#edit");
          globalThis.seen=[navigation.entries().map(e=>new URL(e.url).hash).join(","),
            navigation.currentEntry.index,navigation.canGoForward,history.length].join(":");
        }""", "js globalThis.seen", ",#1,#2,#edit:3:false:4"),
    ]:
        server.readers_page = f"<!doctype html><body><script>{script}</script>".encode()
        commands = work / name
        commands.write_text('js history.pushState("one","","#1")\n'
                            'js history.pushState("two","","#2")\n'
                            f'go {origin}/page?body=away\nback\n{steps}\nquit\n',
                            encoding="utf-8")
        result = subprocess.run(
            [lab, "--url", origin + "/readers", "--fetch-scripts",
             "--commands", str(commands), "--no-loop-capture",
             "--output", str(work / (name + ".ppm"))],
            capture_output=True, text=True, errors="replace", timeout=30)
        if result.returncode or f'loop-js ok=yes value="{expected}" error=""' not in result.stdout:
            print(name, [line for line in result.stdout.splitlines()
                         if line.startswith("loop-js")], file=sys.stderr)
            yield name


def main(lab):
    names = re.findall(r"^  (?:async )?(\w+)\(\) \{$",
                       CASES.read_text(encoding="utf-8"), re.MULTILINE)
    if not names:
        raise AssertionError("no regression cases found")
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        with tempfile.TemporaryDirectory(prefix="tilefinch-web-network-") as tmp:
            work = pathlib.Path(tmp)
            commands = work / "commands"
            commands.write_text(
                "until 3000 16 globalThis.finished === true\n"
                + "js Object.keys(cases).length\n"
                + "".join(f"js receipts[{i}].join(':')\n"
                          for i in range(len(names)))
                + "quit\n", encoding="utf-8")
            result = subprocess.run(
                [lab, "--url", f"http://127.0.0.1:{server.server_address[1]}/",
                 "--fetch-scripts", "--commands", str(commands),
                 "--no-loop-capture", "--output", str(work / "final.ppm")],
                capture_output=True, text=True, errors="replace", timeout=100)
            readers = check_idle_readers(lab, server, work)
            handler_shadow = check_handler_only_shadow(lab, server, work)
            history_failures = list(check_restored_history(lab, server, work))
    finally:
        server.shutdown()
        server.server_close()
    if result.returncode:
        print(result.stderr[-8000:], file=sys.stderr)
        result.check_returncode()
    listed = f'loop-js ok=yes value="{len(names)}" error=""' in result.stdout
    missing = [name for name in names
               if f'loop-js ok=yes value="{name}:ok" error=""'
               not in result.stdout]
    if readers.returncode or 'loop-js ok=yes value="true" error=""' not in readers.stdout:
        print([line for line in readers.stdout.splitlines() if line.startswith("loop-")],
              file=sys.stderr)
        print(readers.stdout[-1500:], readers.stderr[-500:], file=sys.stderr)
        missing.append("idle readers")
    missing.extend(history_failures)
    if not handler_shadow:
        missing.append("handler-only shadow root")
    if missing or not listed:
        print("\n".join(line for line in result.stdout.splitlines()
                        if line.startswith(("loop-until", "loop-js "))),
              file=sys.stderr)
        raise AssertionError("Failed: " + (", ".join(missing) or "count"))


if __name__ == "__main__":
    main(sys.argv[1])
