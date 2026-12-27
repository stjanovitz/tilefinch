"""Exercise runner failures without launching an emulator or using the network."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class RunnerGuards(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.build = Path(tmp.name)
        for executable in ("psp-browser-lab", "psp-browser-interactive-lab"):
            (self.build / executable).symlink_to(shutil.which("false"))
        self.manifest = self.build / "manifest.tsv"
        self.manifest.write_text("name\turl\tlimit\n")

    def invoke(self, script, *args, **env):
        return subprocess.run(["sh", ROOT / script, *args],
                              env={"PATH": os.environ["PATH"], **env},
                              text=True, capture_output=True, timeout=10)

    def test_empty_corpus(self):
        result = self.invoke("benchmarks/run-streaming-corpus.sh", self.build,
                             self.build, self.build / "out")
        self.assertEqual(result.returncode, 2, result.stdout)
        self.assertIn("no cases", result.stderr)

    def test_unmatched_filter(self):
        self.manifest.write_text("one\thttps://example.invalid/\t32\tnone\t1\n")
        result = self.invoke("benchmarks/run-acceptance.sh", self.build,
                             self.build / "out", self.manifest,
                             ACCEPTANCE_SITE_FILTER="two")
        self.assertEqual(result.returncode, 2, result.stdout)
        self.assertIn("no cases", result.stderr)

    def test_result_label_checked_before_emulator(self):
        for label in ("..", ".", "../other", "one/two"):
            with self.subTest(label=label):
                result = self.invoke("scripts/run-ppsspp-crypto-selftest.sh",
                                     "--build-dir", self.build, "--label", label)
                self.assertEqual(result.returncode, 2)
                self.assertIn("invalid result label", result.stderr)
        result = self.invoke("scripts/run-ppsspp-crypto-selftest.sh",
                             "--build-dir", self.build, "--label=core-1.2_test")
        self.assertIn("missing crypto selftest EBOOT", result.stderr)

    def test_result_root_must_not_alias_another_directory(self):
        (self.build / "ppsspp-crypto-selftest-latest").symlink_to(self.build)
        result = self.invoke("scripts/run-ppsspp-crypto-selftest.sh",
                             "--build-dir", self.build)
        self.assertEqual(result.returncode, 2)
        self.assertIn("result directory", result.stderr)

    def test_repeated_label_preserves_first_run(self):
        root = self.build / "ppsspp-crypto-selftest-latest"
        original = root / "trial"
        original.mkdir(parents=True)
        sentinel = original / "selftest.txt"
        sentinel.write_text("old evidence")
        (self.build / "crypto-selftest").mkdir()
        (self.build / "crypto-selftest/EBOOT.PBP").touch()
        # Exercise result retention without ever starting a real emulator.
        emulator = self.build / "fake-emulator"
        emulator.write_text("""#!/bin/sh
for arg do
    case "$arg" in --log=*) log=${arg#--log=} ;; esac
done
echo 'tilefinch-crypto: core=test failures=0' > "$log"
echo 'tilefinch-crypto: outcome=pass' >> "$log"
exec sleep 8
""")
        uname = self.build / "uname"
        uname.write_text("#!/bin/sh\necho Linux\n")
        for tool in (uname, emulator):
            tool.chmod(0o700)
        result = self.invoke("scripts/run-ppsspp-crypto-selftest.sh",
                             "--build-dir", self.build, "--label=trial", "--timeout=4",
                             PPSSPP=str(emulator), TMPDIR=str(self.build),
                             PATH=f"{self.build}:{os.environ['PATH']}")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(sentinel.read_text(), "old evidence")
        new_log, = root.glob("trial.*/selftest.txt")
        self.assertIn("outcome=pass", new_log.read_text())


if __name__ == "__main__":
    unittest.main()
