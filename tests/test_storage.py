"""Run retirement checks only against private, disposable Git fixtures."""
import contextlib
import gzip
import io
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

SCRIPTS = Path(__file__).resolve().parents[1] / "scripts"
sys.path.insert(0, str(SCRIPTS))
import storage


@unittest.skipUnless(os.name == "posix", "POSIX host tooling")
class StorageTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.runs = self.root / ".private-investigations" / "experiments"
        patch = mock.patch.multiple(storage, ROOT=self.root, RUNS=self.runs)
        patch.start()
        self.addCleanup(patch.stop)
        subprocess.run(["git", "init", "-q", str(self.root)], check=True)
        (self.root / ".gitignore").write_text("/.private-investigations/\n")
        self.run_dir = self.launch()
        self.name = self.run_dir.name
        self.output = self.run_dir / "output"
        self.log = self.output / "data"

    def launch(self, status=0):
        with contextlib.redirect_stdout(io.StringIO()) as lines:
            code = storage.run_command("agent", [sys.executable, "-c",
                "import os, pathlib; p = pathlib.Path(os.environ['TILEFINCH_EXPERIMENT_DIR']); "
                "(p/'data').write_bytes(b'result'); (p/'empty').mkdir(); exit(%d)" % status])
        self.assertEqual(code, status)
        return self.runs / lines.getvalue().split()[-1]

    def archive(self):
        storage.manage("archive", self.name)

    def retire(self):
        storage.manage("clean", self.name, True)

    def test_verified_single_run_only_and_dry_run(self):
        other = self.launch(1)
        self.assertNotEqual(other, self.run_dir)
        with self.assertRaises(FileNotFoundError):
            self.retire()
        self.archive()
        with self.assertRaises(ValueError):
            self.archive()
        storage.manage("clean", self.name)
        self.assertTrue(self.log.exists())
        with mock.patch.object(storage, "require_idle") as check:
            self.retire()
            self.assertEqual(check.call_count, 2)
        self.assertFalse(self.output.exists())
        self.assertEqual((other / "output/data").read_bytes(), b"result")
        with tarfile.open(self.run_dir / "output.tar.gz") as archive:
            self.assertEqual(archive.extractfile("output/data").read(), b"result")
            self.assertTrue(archive.getmember("output/empty").isdir())

    def test_active_or_unmanaged(self):
        (self.run_dir / "finished").unlink()
        with self.assertRaises(FileNotFoundError):
            self.archive()
        with self.assertRaises(ValueError):
            storage.manage("clean", "../" + self.name, True)
        self.assertTrue(self.log.exists())

    def test_busy_and_incomplete_scans(self):
        self.archive()
        marker = b"p9\0\nf3\0n" + os.fsencode(self.run_dir / "finished") + b"\0\n"
        for output in [b"", marker + b"f6\0n" + os.fsencode(self.log) + b"\0\n"]:
            with mock.patch.object(storage.subprocess, "run",
                                   return_value=subprocess.CompletedProcess([], 0, output, b"")):
                with self.assertRaises(ValueError):
                    storage.require_idle(self.run_dir)
        with mock.patch.object(storage, "require_idle", side_effect=ValueError("busy")):
            with self.assertRaises(ValueError):
                self.retire()
        self.assertTrue(self.log.exists())

    def test_changed_or_new_data_survives(self):
        self.archive()
        before = self.log.stat()
        self.log.write_bytes(b"unique")
        os.utime(self.log, ns=(before.st_atime_ns, before.st_mtime_ns))
        with self.assertRaisesRegex(ValueError, "content changed"):
            self.retire()
        self.assertEqual(self.log.read_bytes(), b"unique")
        self.log.write_bytes(b"result")
        os.utime(self.log, ns=(before.st_atime_ns, before.st_mtime_ns))
        (self.output / "later").touch()
        with self.assertRaises(ValueError):
            self.retire()
        self.assertTrue(self.log.exists())

    def test_late_user_restores_original_path(self):
        self.archive()
        with mock.patch.object(storage, "require_idle", side_effect=[None, ValueError("busy")]):
            with self.assertRaisesRegex(ValueError, "busy"):
                self.retire()
        self.assertEqual(self.log.read_bytes(), b"result")
        self.assertFalse((self.run_dir / "retiring").exists())

    def test_corrupt_archive(self):
        self.archive()
        with (self.run_dir / "output.tar.gz").open("ab") as out:
            out.write(b"extra")
        with self.assertRaisesRegex(ValueError, "digest mismatch"):
            self.retire()
        self.assertTrue(self.log.exists())

    def test_links_and_git(self):
        path = self.output / "entry"
        path.symlink_to(self.root)
        with self.assertRaises(ValueError):
            self.archive()
        path.unlink()
        os.link(self.log, path)
        with self.assertRaises(ValueError):
            self.archive()
        path.unlink()
        (self.output / ".git").touch()
        with self.assertRaises(ValueError):
            self.archive()
        (self.output / ".git").unlink()
        subprocess.run(["git", "add", "-f", str(self.log)], cwd=self.root, check=True)
        with self.assertRaises(ValueError):
            self.archive()

    def test_numeric_release_review_is_read_only(self):
        dist = self.root / "dist"
        for version in ["9", "11", "8", "10", "8-backup"]:
            folder = dist / ("tilefinch-v0.1." + version)
            folder.mkdir(parents=True)
            (folder / "bundle.zip").touch()
        with contextlib.redirect_stdout(io.StringIO()) as lines:
            storage.report(None)
        self.assertIn("Keep: tilefinch-v0.1.11, tilefinch-v0.1.10, tilefinch-v0.1.9", lines.getvalue())
        self.assertNotIn("8-backup", lines.getvalue())
        self.assertEqual(len(list(dist.iterdir())), 5)

    def test_completed_emulator_log(self):
        source = self.root / "ppsspp.log"
        data = b"error and full evidence\n" * 1024
        source.write_bytes(data)
        for raw in ("1", "0"):
            dest = self.root / raw
            dest.mkdir()
            subprocess.run(["sh", SCRIPTS / "retain-emulator-logs.sh", dest, source],
                           check=True, env=dict(os.environ, TILEFINCH_RAW_EMULATOR_LOGS=raw))
            if raw == "1":
                self.assertEqual((dest / source.name).read_bytes(), data)
            else:
                self.assertFalse((dest / source.name).exists())
                self.assertEqual(gzip.decompress((dest / "ppsspp.log.gz").read_bytes()), data)
            self.assertEqual(source.read_bytes(), data)
            refused = subprocess.run(["sh", SCRIPTS / "retain-emulator-logs.sh", dest, source],
                                     capture_output=True)
            self.assertNotEqual(refused.returncode, 0)


if __name__ == "__main__":
    unittest.main()
