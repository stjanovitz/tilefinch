"""Exercise the real release scheduler and gates in disposable directories."""
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import release_host as host


class ReleaseTests(unittest.TestCase):
    def test_first_cmake_list_input_is_fingerprinted(self):
        (self.root / "CMakeCache.txt").touch()
        files = [self.root / name for name in ("a.ttf", "b.ttf")]
        for path in files:
            path.touch()
        command = [sys.executable, "-DFONTS:STRING=" + ";".join(map(str, files))]
        with mock.patch.object(host.platform, "platform", return_value="host"), mock.patch.object(
                host, "BUILD", self.root), mock.patch.object(
                host.subprocess, "check_output", side_effect=["commit", b"", b""]), mock.patch.object(
                host, "digest_files") as digest:
            host.fingerprint([{"name": "fonts", "command": command}], "commit", 1)
        self.assertTrue(set(files) <= digest.call_args.args[0])

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.env = dict(os.environ, TILEFINCH_RELEASE_POOL=str(self.root / "pool"),
                        TILEFINCH_RELEASE_CPUS="2", TILEFINCH_RELEASE_MIB="512",
                        PSP_BROWSER_JOBS="1")
        self.env.pop("TILEFINCH_COMPUTE_ACTIVE", None)

    def stage(self, label, code):
        return [sys.executable, "-B", ROOT / "scripts/release_stage.py", label,
                sys.executable, "-c", code]

    def test_exclusion_status_and_private_metrics(self):
        owner = self.stage("host-tests", "print('ready', flush=True);input()")
        with subprocess.Popen(owner, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, env=self.env) as gate:
            self.assertEqual(gate.stdout.readline(), b"ready\n")
            cmd = self.stage("update-build", "import sys;sys.exit(19)") + ["private-argument"]
            with subprocess.Popen(cmd, stderr=subprocess.PIPE, env=self.env) as waiting:
                try:
                    with self.assertRaises(subprocess.TimeoutExpired):
                        waiting.wait(timeout=0.3)
                finally:
                    gate.communicate(b"\n", timeout=5)
                log = waiting.communicate(timeout=6)[1].decode()
                self.assertEqual(waiting.returncode, 19)
                self.assertNotIn("private-argument", log)
                record = json.loads(log.removeprefix("release-stage "))
                self.assertEqual(record["status"], 19)
                self.assertEqual(record["stage"], "update-build")
                for field in ("wait_s", "wall_s", "cpu_s", "max_child_rss_kib"):
                    self.assertGreaterEqual(record[field], 0)

    def test_separate_archive_extractions(self):
        # No network: the only input is a pinned local download. Reconfigure
        # from a second tree after changing the first tree's extracted file.
        cache = self.root / "archive cache"
        data = io.BytesIO()
        with tarfile.open(fileobj=data, mode="w:gz") as tar:
            entry = tarfile.TarInfo("sample/source")
            entry.size = 4
            tar.addfile(entry, io.BytesIO(b"good"))
        digest = hashlib.sha256(data.getvalue()).hexdigest()
        (cache / digest).mkdir(parents=True)
        archive = cache / digest / "sample.tar.gz"
        archive.write_bytes(data.getvalue())
        (self.root / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.21)
project(sample NONE)
include("{ROOT}/cmake/TilefinchArchive.cmake")
tilefinch_fetch_archive(example URL http://127.0.0.1:1/sample.tar.gz
    URL_HASH SHA256={digest} DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
""")
        for tree in ["a", "b"]:
            subprocess.run(["cmake", "-S", self.root, "-B", self.root / tree,
                            f"-DTILEFINCH_ARCHIVE_CACHE={cache}"], check=True,
                           env=self.env, stdout=subprocess.DEVNULL)
            extracted = self.root / tree / "_deps/example-src/source"
            self.assertEqual(extracted.read_bytes(), b"good")
            extracted.write_bytes(b"edit")
        self.assertEqual(archive.read_bytes(), data.getvalue())

    def test_cut_stops_at_invalid_pin_failed_suite_or_skipped_floor(self):
        # A disposable checkout with a bogus SDK must fail before any build.
        # Then simulate the expensive commands, not the shell's gate logic.
        def fixture(path, content=""):
            path = self.root / path
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
            return path

        for name in ("scripts/cut-release.sh", "scripts/release_stage.py",
                     "scripts/compute.py", "tools/psp_relink.py",
                     "internal/include/tilefinch/swdec_component.h"):
            shutil.copy(ROOT / name, fixture(name))
        sdk = self.root / "sdk"
        self.env["PSPDEV"] = str(sdk)
        fixture("sdk/psp/share/pspdev.cmake")
        fixture("sdk/build.txt")
        fixture("CMakeLists.txt", "project(psp_browser_tilefinch VERSION 1.2.3 LANGUAGES C)")
        fixture("CHANGELOG.md", "## 1.2.3\n")
        fixture("tests/test_public_tree_hygiene.py")
        for name in ("captures", "references"):
            (self.root / "fidelity" / name).mkdir(parents=True)
        for name in ("psp-build-exports", "psp-objcopy", "psp-objdump", "git"):
            fixture("sdk/bin/" + name, "#!/bin/sh\nexit 0\n").chmod(0o700)
        fixture("sdk/bin/cmake", """#!/bin/sh
echo "$*" >> "$PSPDEV/calls"
mkdir -p build-preset-release
""").chmod(0o700)
        fixture("sdk/bin/ctest", """#!/bin/sh
echo "$*" >> "$PSPDEV/calls"
case "$*" in
    *-R*) echo "1/1 Test #1: tilefinch-fidelity-floor-tests ... ***Skipped" ;;
    *) exit "$SUITE_STATUS" ;;
esac
""").chmod(0o700)

        def cut(status=0):
            return subprocess.run(["sh", "scripts/cut-release.sh", "--no-update-root",
                                   "--no-quickjs-pgo", "1.2.3", "1"], cwd=self.root,
                                  env=dict(self.env, SUITE_STATUS=str(status)),
                                  text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

        result = cut()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unreviewed PSPDEV", result.stdout)
        calls = sdk / "calls"
        self.assertFalse(calls.exists())
        fixture("tools/psp_relink.py")
        self.assertEqual(cut(13).returncode, 13)
        self.assertNotIn("-R", calls.read_text())
        self.assertIn("--build --preset release -j 1", calls.read_text())
        result = cut()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("***Skipped", result.stdout)
        self.assertNotIn("--preset psp", calls.read_text())
        self.assertFalse((self.root / "dist").exists())

    def test_resume_group_boundary_and_complete_reports(self):
        browser = "tilefinch-reference-query-browser-tests"
        tests = [dict(name="native", properties=[]),
                 dict(name=browser, properties=[dict(name="RUN_SERIAL", value=True)]),
                 dict(name="optional", properties=[dict(name="DISABLED", value=True)])]
        plan = list(host.groups(tests))
        self.assertEqual([group for group, _, _ in plan], ["host", browser])
        self.assertEqual(plan[0][1], {"native": False, "optional": True})
        tests[0]["properties"].append(dict(name="DEPENDS", value=[browser]))
        with self.assertRaises(ValueError):
            list(host.groups(tests))
        report = self.root / "test.xml"
        cases = '<testcase name="native" status="run"/><testcase name="optional" status="disabled"/>'
        for invalid in ("", cases + cases, cases.replace("native", "optional"),
                        cases.replace("disabled", "run"), cases.replace("run", "notrun"),
                        cases.replace('run"/>', 'run"><failure/></testcase>'),
                        cases.replace('run"/>', 'run"><skipped/></testcase>')):
            report.write_text(f"<testsuite>{invalid}</testsuite>")
            with self.assertRaises(ValueError):
                host.verify_report(report, plan[0][1])
        report.write_text(f"<testsuite>{cases}</testsuite>")
        host.verify_report(report, plan[0][1])

    def test_resume_only_successful_unchanged_recent_groups(self):
        source = self.root / "fixture"
        source.write_bytes(b"old")
        plan = [(k, {k: False}, ["-R", k]) for k in ("a", "b")]
        calls = []
        fail = True

        def execute(cmd):
            name = cmd[-1]
            calls.append(name)
            Path(cmd[cmd.index("--output-junit") + 1]).write_text(
                f'<testsuite><testcase name="{name}" status="run"/></testsuite>')
            return subprocess.CompletedProcess(cmd, 5 if fail and name == "b" else 0)

        def attempt(settings="default"):
            calls.clear()
            key = lambda: host.digest_files({source}, settings)
            return host.run(self.root, 2, key, plan)

        with mock.patch.object(host.subprocess, "run", side_effect=execute):
            self.assertEqual(attempt(), 5)
            self.assertEqual(calls, ["a", "b"])
            fail = False
            self.assertEqual(attempt(), 0)
            self.assertEqual(calls, ["b"])
            self.assertEqual(attempt(), 0)
            self.assertFalse(calls)
            (self.root / "Testing/release-checkpoints/a").write_bytes(b"bad")
            self.assertEqual(attempt(), 0)
            self.assertEqual(calls, ["a"])
            source.write_bytes(b"new")
            self.assertEqual(attempt(), 0)
            self.assertEqual(calls, ["a", "b"])
            self.assertEqual(attempt("changed"), 0)
            self.assertEqual(calls, ["a", "b"])
            with mock.patch.object(host, "LIFETIME", 0):
                self.assertEqual(attempt("changed"), 0)
                self.assertEqual(calls, ["a", "b"])
            with self.assertRaisesRegex(ValueError, "inputs changed"):
                host.run(self.root, 2, iter(["one", "two"]).__next__, plan)


if __name__ == "__main__":
    unittest.main()
