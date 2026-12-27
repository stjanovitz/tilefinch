"""Exercise process admission and lock lifetime with a real command."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import compute


class ComputeTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.pool = Path(folder.name) / "pool"

    def command(self, cpu, memory, code="pass", capacity=4, timeout=0):
        tool = Path(__file__).resolve().parents[1] / "scripts/compute.py"
        return [sys.executable, "-B", tool, "--pool", self.pool,
                "--capacity", str(capacity), "100", "--reserve", str(cpu), str(memory),
                "--timeout", str(timeout), "--", sys.executable, "-c", code]

    def run_job(self, *args, **kwargs):
        return subprocess.run(self.command(*args, **kwargs), capture_output=True,
                              text=True, timeout=10)

    def test_cpu_memory_and_abrupt_exit(self):
        with subprocess.Popen(self.command(2, 60, "print('ready',flush=True);input()"),
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as worker:
            try:
                self.assertEqual(worker.stdout.readline(), b"ready\n")
                for cpu, memory in [(3, 1), (1, 41)]:
                    blocked = self.run_job(cpu, memory, "print(123)")
                    self.assertNotEqual(blocked.returncode, 0)
                    self.assertIn("pool busy", blocked.stderr)
                    self.assertEqual(blocked.stdout, "")
                self.assertEqual(self.run_job(2, 40).returncode, 0)
                self.assertNotEqual(self.run_job(1, 1, capacity=5).returncode, 0)
            finally:
                worker.kill()
        self.assertEqual(self.run_job(4, 100).returncode, 0)

    def test_two_reservations_by_one_owner(self):
        with compute.acquire(self.pool, (2, 100), (1, 50), 0) as first:
            with compute.acquire(self.pool, (2, 100), (1, 50), 0) as second:
                self.assertNotEqual(first.name, second.name)
                with self.assertRaises(TimeoutError):
                    compute.acquire(self.pool, (2, 100), (1, 1), 0)

    def test_exit_code_and_limits(self):
        for key in ("PSP_BROWSER_JOBS", "CTEST_PARALLEL_LEVEL", "CMAKE_BUILD_PARALLEL_LEVEL"):
            result = self.run_job(3, 20, f"import os,sys;print(os.environ['{key}']);sys.exit(17)")
            self.assertEqual(result.returncode, 17)
            self.assertEqual(result.stdout.strip(), "3")
        for cpu, memory in [(0, 1), (1, -1), (5, 2), (1, 101)]:
            self.assertEqual(self.run_job(cpu, memory).returncode, 2)

    def test_waiter_runs_after_release(self):
        with subprocess.Popen(self.command(4, 100, "print('ready',flush=True);input()"),
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as owner:
            self.assertEqual(owner.stdout.readline(), b"ready\n")
            with subprocess.Popen(self.command(1, 1, "print('ran')", timeout=6),
                                  stdout=subprocess.PIPE) as waiting:
                try:
                    with self.assertRaises(subprocess.TimeoutExpired):
                        waiting.wait(timeout=0.25)
                finally:
                    owner.communicate(b"\n", timeout=4)
                self.assertEqual(waiting.communicate(timeout=8)[0], b"ran\n")
                self.assertEqual(waiting.returncode, 0)


if __name__ == "__main__":
    unittest.main()
