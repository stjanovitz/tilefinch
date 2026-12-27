"""Exercise the benchmark launchers without touching the shared port 8765."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
RUNNERS = {
    "async-network": "async-network.html",
    "http-replay": "async-network.html",
    "client-hint-replay": "critical-hints.html",
    "platform-session": "interactive.html",
    "session-stress": "interactive.html",
}


class FixtureLifecycle(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        # Run the real server entry point, substituting only the listener.
        (self.work / "sitecustomize.py").write_text("""
import http.server, os, signal
from pathlib import Path

class Listener:
    def __init__(self, address, handler):
        if os.environ["BIND"] == "busy":
            raise OSError("address already in use")
        Path(os.environ["CHILD"]).write_text(str(os.getpid()))

    def serve_forever(self):
        signal.pause()

http.server.ThreadingHTTPServer = Listener
""")
        # Even with bind refused, a different server would return HTTP 200.
        self.executable("curl", 'echo "$*" >> "$RESULT/probes"')
        for binary in ("psp-browser-lab", "psp-browser-interactive-lab"):
            self.executable(binary, """
state=offline
if [ -s "$CHILD" ] && kill -0 "$(cat "$CHILD")" 2>/dev/null; then
    state=live
fi
echo "$state" >> "$RESULT/labs"
if [ "$BIND" = cancel ]; then
    [ "$PPID" = "$LAUNCHER" ] || exit 90
    kill -TERM "$LAUNCHER"
    exit 0
fi
case " $* " in
    *" --capture-http "*) exit 0 ;;
    *) exit 42 ;;
esac
""")

    def executable(self, name, body):
        path = self.work / name
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(0o700)

    def launch(self, runner, bind, *args):
        out = self.work / runner
        result = subprocess.run(
            ["sh", "-c", 'export LAUNCHER=$$; exec sh "$@"', "launcher",
             f"benchmarks/run-{runner}.sh", self.work, out, *args],
            cwd=ROOT, capture_output=True, text=True, timeout=10,
            env={**os.environ, "PYTHONPATH": str(self.work),
                 "PATH": f"{self.work}:{os.environ['PATH']}",
                 "RESULT": str(out), "CHILD": str(out / "child"), "BIND": bind})
        self.assertFalse(list(out.glob(".fixture-ready.*")))
        if (out / "child").exists():
            with self.assertRaises(ProcessLookupError):
                os.kill(int((out / "child").read_text()), 0)
        return out, result

    def test_plateau_compares_repeated_visits_to_each_page(self):
        for final, ok in [(6000000, True), (9000000, False), (None, False)]:
            with self.subTest(final=final):
                frames = [("interactive.html", 6000000), ("next", 3000000)]
                if final is not None:
                    frames.append(("interactive.html", final))
                lines = [f'loop frame={i} url="http://127.0.0.1:8765/{page}" current={size}'
                         for i, (page, size) in enumerate(frames)]
                lines += ["loop steady=yes samples=3 min=3000000 max=6000000 growth=3000000",
                          "loop status=PASS", "interactive teardown=0 active=0 status=PASS"]
                self.executable("psp-browser-interactive-lab",
                                "\n".join(f"echo '{line}'" for line in lines))
                _, result = self.launch("session-stress", "ok", "1")
                self.assertEqual(result.returncode == 0, ok, result.stderr)

    def test_foreign_listener_is_not_ready(self):
        for runner in RUNNERS:
            with self.subTest(runner=runner):
                out, result = self.launch(runner, "busy")
                self.assertFalse((out / "labs").exists(), result.stderr)
                self.assertFalse((out / "probes").exists())
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("address already in use", (out / "server.log").read_text())

    def test_cancel_during_capture_stops_child_without_replay(self):
        out, result = self.launch("client-hint-replay", "cancel")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual((out / "labs").read_text().splitlines(), ["live"])

    def test_child_is_reaped_before_replay_or_on_failure(self):
        for runner, page in RUNNERS.items():
            with self.subTest(runner=runner):
                out, result = self.launch(runner, "ok")
                self.assertEqual(result.returncode, 42, result.stderr)
                self.assertIn(f"http://127.0.0.1:8765/{page}", (out / "probes").read_text())
                expected = ["live"]
                if runner == "client-hint-replay":
                    expected.append("live")
                if runner.endswith("-replay"):
                    expected.append("offline")
                self.assertEqual((out / "labs").read_text().splitlines(), expected)


if __name__ == "__main__":
    unittest.main()
