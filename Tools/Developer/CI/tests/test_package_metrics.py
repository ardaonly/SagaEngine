# SPDX-License-Identifier: MPL-2.0
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import package_metrics  # noqa: E402
import perf_history  # noqa: E402


class PackageMetricsTests(unittest.TestCase):
    def test_sizes_without_programs(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            tree = root / "Saga"
            (tree / "bin").mkdir(parents=True)
            (tree / "bin" / "data.bin").write_bytes(b"x" * 2 * package_metrics.MEBIBYTE)
            archive = root / "Saga.tar.gz"
            archive.write_bytes(b"y" * package_metrics.MEBIBYTE)
            out = root / "package.json"

            self.assertEqual(package_metrics.main(
                [str(archive), "--tree", str(tree), "--out", str(out), "--runs", "1"]), 0)

            metrics = json.loads(out.read_text(encoding="utf-8"))["metrics"]
            self.assertAlmostEqual(metrics["package.download_mib"], 1.0)
            self.assertAlmostEqual(metrics["package.installed_mib"], 2.0)
            self.assertNotIn("start.Saga_ms", metrics)

    def test_start_time_of_a_real_program(self):
        self.assertGreater(package_metrics.start_time_ms([sys.executable, "--version"], 3), 0.0)

    def test_growth_uses_the_given_words(self):
        rows = perf_history.compare({"package.download_mib": 120.0},
                                    {"package.download_mib": 100.0}, 0.05)
        text = perf_history.markdown(rows, 0.05, True, "Package", "MiB or ms", "bigger")
        self.assertIn("## Package", text)
        self.assertIn("**bigger**", text)
        self.assertIn("Before (MiB or ms)", text)


if __name__ == "__main__":
    unittest.main()
