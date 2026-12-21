#!/usr/bin/env python3
"""Exercise shipping smoke result collection without starting an emulator."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "scripts/run-ppsspp-shipping-smoke.sh"

# A stand-in for `open`: records its arguments and the ini it was handed,
# writes a -d log line unless NO_LOG is set, and exits at once (the
# emulator "exited early").
FAKE_OPEN = """
printf '%s\\n' "$@" > "$FAKE_ROOT/open-args.txt"
for arg; do
    case "$arg" in
        --log=*)
            [ -n "${NO_LOG:-}" ] \\
                || printf '00:00:000 D[LOADER]: Started\\n' > "${arg#--log=}" ;;
        --appendconfig=*) cp "${arg#--appendconfig=}" "$FAKE_ROOT/smoke.ini" ;;
        */PSP/GAME/TILEFINCH)
            (cd "$arg" && find . -type f | sort) > "$FAKE_ROOT/staged-files.txt"
            if [ -f "$arg/slot-a/EBOOT.PBP" ]; then
                cp "$arg/EBOOT.PBP" "$FAKE_ROOT/launcher.pbp"
                cp "$arg/slot-a/EBOOT.PBP" "$FAKE_ROOT/browser.pbp"
            fi ;;
    esac
done
exit 1
"""


class ShippingSmokeTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        tools = self.root / "bin"
        tools.mkdir()
        for name, body in {
            "uname": "printf 'Darwin\\n'",
            "codesign": "exit 0",
            "ffmpeg": "exit 1",
            "pgrep": "exit 1",  # Never signal a real emulator.
            "open": FAKE_OPEN,
            # Keep the early-exit poll loop responsive against instant-exit FAKE_OPEN.
            "sleep": "exec /bin/sleep 0.05",
            # macOS getconf can return the existing TMPDIR verbatim.
            "getconf": "printf '%s\\n' \"${TMPDIR:-$FAKE_ROOT/safe-temp}\"",
        }.items():
            tool = tools / name
            tool.write_text(f"#!/bin/sh\n{body}\n")
            tool.chmod(0o755)
        self.emulator = self.root / "Test.app/Contents/MacOS/PPSSPPSDL"
        self.emulator.parent.mkdir(parents=True)
        self.emulator.touch(mode=0o755)
        (tools / "python3").symlink_to(sys.executable)
        self.library = self.root / "offline"
        self.library.mkdir()
        (self.root / "safe-temp").mkdir()
        (self.library / "library.bin").touch()
        self.build = self.root / "build"
        self.build.mkdir()
        for name in ("CMakeCache.txt", "EBOOT.PBP", "roots.pem", "tilefinch-wasm.prx"):
            (self.build / name).touch()
        self.env = dict(os.environ, PATH=f"{tools}:{os.environ['PATH']}",
                        PPSSPP=str(self.emulator), TMPDIR=str(self.root),
                        FAKE_ROOT=str(self.root))
        self.env.pop("NO_LOG", None)
        self.env.pop("TILEFINCH_RAW_EMULATOR_LOGS", None)

    def tearDown(self):
        self.temp.cleanup()

    def run_smoke(self, out="output", args=(), **env):
        return subprocess.run(
            ["sh", str(SCRIPT), "--offline-library", str(self.library),
             "--build-dir", str(self.build), "--out", out, "--seconds", "5", *args],
            cwd=self.root, env=dict(self.env, **env), capture_output=True,
            text=True, timeout=20,
        )

    def test_early_exit_keeps_existing_output(self):
        output = self.root / "existing output"
        output.mkdir()
        previous = output / "summary.txt"
        previous.write_text("previous result\n")
        for _ in range(2):
            result = self.run_smoke(out=output.name)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertEqual(previous.read_text(), "previous result\n")
        runs = sorted(output.glob("run.*/summary.txt"))
        self.assertEqual(len(runs), 2)
        for summary in runs:
            self.assertIn("early_exit=1", summary.read_text())
            log = summary.with_name("ppsspp.log.gz")
            self.assertFalse(summary.with_name("ppsspp.log").exists())
            check = [sys.executable, SCRIPT.parents[1] / "tools/check_ppsspp_network.py", log]
            reread = subprocess.run(check, capture_output=True)
            self.assertEqual(reread.returncode, 0, reread.stderr)
            self.assertEqual(reread.stdout, summary.with_name("network-check.txt").read_bytes())
            log.write_bytes(log.read_bytes()[:-5])
            self.assertEqual(subprocess.run(check, capture_output=True).returncode, 2)

    def test_missing_log_is_an_unusable_run(self):
        # The network check cannot answer without a -d log (its exit 2):
        # the run is unusable, not a network failure.
        result = self.run_smoke(NO_LOG="1")
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn("cannot read the run", result.stderr)
        self.assertNotIn("reached past loopback", result.stderr)

    def test_emulated_wifi_is_off(self):
        result = self.run_smoke()
        self.assertEqual(result.returncode, 2, result.stderr)
        ini = (self.root / "smoke.ini").read_text().splitlines()
        self.assertIn("EnableWlan = False", ini)
        self.assertFalse([line for line in ini
                          if line.startswith(("EnableWlan = True",
                                              "InfrastructureAutoDNS"))], ini)

    def test_launcher_does_not_fall_back_to_static_eboot(self):
        result = self.run_smoke(args=("--launcher",))
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn("tilefinch-install/Tilefinch/EBOOT.PBP", result.stderr)
        self.assertFalse((self.root / "open-args.txt").exists())

    def test_launcher_stages_slot_and_places_offline_files_in_data(self):
        install = self.build / "tilefinch-install/Tilefinch"
        slot = install / "slot-a"
        slot.mkdir(parents=True)
        (install / "EBOOT.PBP").write_bytes(b"stable launcher")
        (slot / "EBOOT.PBP").write_bytes(b"relocatable browser")
        for name in ("roots.pem", "tilefinch-wasm.prx", "startup-digest.prx"):
            (slot / name).touch()
        result = self.run_smoke(args=("--launcher",))
        self.assertEqual(result.returncode, 2, result.stderr)  # fake early exit
        files = (self.root / "staged-files.txt").read_text().splitlines()
        for path in ("./data/boot-overrides.cfg", "./data/offline/library.bin",
                     "./slot-a/startup-digest.prx"):
            self.assertIn(path, files)
        self.assertNotIn("./boot.cfg", files)
        self.assertNotIn("./offline/library.bin", files)
        self.assertEqual((self.root / "launcher.pbp").read_bytes(), b"stable launcher")
        self.assertEqual((self.root / "browser.pbp").read_bytes(), b"relocatable browser")
        [config] = (self.root / "output").glob("run.*/boot-overrides.cfg")
        self.assertIn("url=https://tilefinch.local/offline/app?id=1", config.read_text())

    def test_validation_tree_refused_for_any_true_value(self):
        for line in ("TILEFINCH_PSP_VALIDATION_LOG:BOOL=ON",
                     "TILEFINCH_PSP_VALIDATION_LOG:BOOL=1",
                     "TILEFINCH_PSP_VALIDATION_LOG:BOOL=TRUE",
                     "TILEFINCH_PSP_VALIDATION_LOG:STRING=yes",
                     "TILEFINCH_PSP_VALIDATION_LOG:BOOL=Y",
                     "TILEFINCH_PSP_VALIDATION_LOG:BOOL=on",
                     "TILEFINCH_PSP_VALIDATION_LOG:UNINITIALIZED=2",
                     "TILEFINCH_PSP_VALIDATION_LOG:STRING=0.0",
                     "TILEFINCH_PSP_VALIDATION_LOG:STRING=00",
                     "TILEFINCH_PSP_VALIDATION_LOG:STRING=-0"):
            with self.subTest(line=line):
                (self.build / "CMakeCache.txt").write_text(
                    "OTHER:BOOL=OFF\n%s\n" % line)
                result = self.run_smoke()
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn("is a validation build", result.stderr)
                self.assertFalse((self.root / "open-args.txt").exists())
        for line in ("TILEFINCH_PSP_VALIDATION_LOG:BOOL=OFF",
                     "TILEFINCH_PSP_VALIDATION_LOG:BOOL=0",
                     "TILEFINCH_PSP_VALIDATION_LOG:BOOL=false",
                     "TILEFINCH_PSP_VALIDATION_LOG:STRING=No",
                     "TILEFINCH_PSP_VALIDATION_LOG:BOOL=N",
                     "TILEFINCH_PSP_VALIDATION_LOG:STRING=X-NOTFOUND",
                     "TILEFINCH_PSP_VALIDATION_LOG:STRING=",
                     "OTHER:BOOL=ON"):
            with self.subTest(line=line):
                (self.build / "CMakeCache.txt").write_text(line + "\n")
                result = self.run_smoke()
                self.assertNotIn("is a validation build", result.stderr)
                self.assertTrue((self.root / "open-args.txt").exists())
                (self.root / "open-args.txt").unlink()

    def test_guarded_tmpdir_is_replaced(self):
        home = self.root / "home"
        guarded = home / "Documents" / "tmp"
        guarded.mkdir(parents=True)
        alias = self.root / "temp-alias"
        alias.symlink_to(guarded, target_is_directory=True)
        for temp in (guarded, alias):
            with self.subTest(temp=temp):
                result = self.run_smoke(HOME=str(home), TMPDIR=str(temp))
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn("is in a folder macOS guards", result.stderr)
                args = (self.root / "open-args.txt").read_text().splitlines()
                emulator_home = [arg[5:] for arg in args if arg.startswith("HOME=")]
                self.assertEqual(len(emulator_home), 1, args)
                self.assertEqual(Path(emulator_home[0]).parent.parent.resolve(),
                                 (self.root / "safe-temp").resolve())
                self.assertEqual(list(guarded.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
