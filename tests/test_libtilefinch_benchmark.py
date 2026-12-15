"""Exercise the resource report without building four external SDKs in CTest."""
import importlib.util
from pathlib import Path
import unittest
from unittest.mock import patch

path = Path(__file__).resolve().parents[1] / "benchmarks/libtilefinch/run.py"
spec = importlib.util.spec_from_file_location("resource_benchmark", path)
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)


class ResourceBenchmark(unittest.TestCase):
    def setUp(self):
        self.libraries = {name: {"file": i} for i, name in enumerate(bench.PRESETS)}

    def sample(self, lib):
        return dict(api=1, features=lib["file"], frames=[101, 202, 101],
                    steps=[7, 3, 3], input_ns=[12, 6], sleep_ns=[50, 4, 3],
                    launch_ns=200 if "samples" in lib else 9999, startup_ns=150,
                    peak_rss_bytes=20, peak_charged_bytes=10, charged_bytes=8)

    def test_order_warmup_and_units(self):
        with patch.object(bench, "sample", self.sample):
            bench.measure(self.libraries, 24)
        orders = list(zip(*[[r["position"] for r in lib["samples"]]
                           for lib in self.libraries.values()]))
        self.assertEqual(len(set(orders)), 24)
        for lib in self.libraries.values():
            positions = [r["position"] for r in lib["samples"]]
            for start in range(0, 24, 4):
                self.assertEqual(sorted(positions[start:start + 4]), [1, 2, 3, 4])
            stats = lib["summary"]
            self.assertEqual(stats["launch_ns"]["max"], 200)
            self.assertEqual(stats["first_input_ns"]["median"], 12)
            self.assertEqual(stats["input_ns"]["median"], 9)
            self.assertEqual(stats["input_sleep_ns"]["max"], 4)
        self.assertEqual(bench.spread(range(1, 21))["p95"], 19)

    def test_reject_mismatch(self):
        for field, value in [("frames", [101, 202, 303]), ("api", 2),
                             ("input_ns", [12]), ("features", 7)]:
            def changed(lib):
                row = self.sample(lib)
                if "samples" in lib:
                    row[field] = value
                return row

            with self.subTest(field=field), patch.object(bench, "sample", changed):
                with self.assertRaisesRegex(RuntimeError, "changed at round"):
                    bench.measure({name: {"file": i} for i, name in enumerate(bench.PRESETS)}, 4)


if __name__ == "__main__":
    unittest.main()
