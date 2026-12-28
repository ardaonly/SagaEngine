# SPDX-License-Identifier: MPL-2.0
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import package_metrics  # noqa: E402
import perf_history  # noqa: E402


class PackageMetricsTests(unittest.TestCase):
    def test_layout_uses_relative_names_and_stable_top_ten(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            (tree / "tools").mkdir()
            (tree / "version.json").write_bytes(b"{}")
            for i in reversed(range(11)):
                (tree / "tools" / f"tool {i:02}.dll").write_bytes(b"data")
            layout = package_metrics.installed_layout(tree)
            self.assertEqual(layout["directoryBytes"], {".": 2, "tools": 44})
            self.assertEqual(layout["largestFiles"], [
                {"path": f"tools/tool {i:02}.dll", "bytes": 4} for i in range(10)])

    def test_elf_layout_distinguishes_stripped_from_unavailable(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "Saga"
            binary.write_bytes(b"\x7fELF")
            text = b"  [ 3] .text PROGBITS 00004000 004000 000030 00 AX 0 0 16\n"
            debug = (b"  [19] .debug_info PROGBITS 00000000 004030 000a10 00 0 0 1\n"
                     b"  [20] .zdebug_line PROGBITS 00000000 004a40 00001F 00 0 0 1\n")
            with patch.object(package_metrics.subprocess, "check_output",
                              side_effect=[text + debug, text, b"?", FileNotFoundError()]):
                entry = package_metrics.installed_layout(binary.parent)["largestFiles"][0]
                self.assertEqual(entry["elfDebugBytes"], 0xa10 + 0x1f)
                self.assertEqual(package_metrics.elf_debug_bytes(binary), 0)
                self.assertIsNone(package_metrics.elf_debug_bytes(binary))
                self.assertIsNone(package_metrics.elf_debug_bytes(binary))

    def test_play_uses_ready_time_and_requires_clean_completion(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            marker = root / "Build/Editor/Play/session-a/startup-ready-v1.json"
            marker.parent.mkdir(parents=True)
            marker.write_text('{"status":"Ready","playSessionId":"session-a"}', encoding="utf-8")
            stamp = marker.stat().st_mtime_ns
            report = {"schema": "saga.play-smoke.v1", "ok": True, "reachedRunning": True,
                      "state": "Completed", "runtime": {"status": "Succeeded", "exitCode": 0}}
            start, end = stamp - 12_500_000, stamp + 1_000_000_000
            self.assertEqual(package_metrics.first_ready_ms(root, report, start, end), 12.5)
            with self.assertRaisesRegex(ValueError, "cleanly"):
                package_metrics.first_ready_ms(root, dict(report, reachedRunning=False), start, end)
            with self.assertRaisesRegex(ValueError, "interval"):
                package_metrics.first_ready_ms(root, report, stamp + 1, end)
            marker.write_text('{"status":"Ready","playSessionId":"other"}', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "session"):
                package_metrics.first_ready_ms(root, report, start, end)
            second = marker.parent.parent / "session-b" / marker.name
            second.parent.mkdir()
            second.write_text("{}", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "found 2"):
                package_metrics.first_ready_ms(root, report, start, end)

    def test_play_records_build_and_keeps_unavailable_values_out_of_comparison(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            tree = root / "tree"
            tree.mkdir()
            (tree / "version.json").write_text('{"gitCommit":"12345678"}', encoding="utf-8")
            archive = root / "pkg.zip"
            archive.write_bytes(b"x")
            out = root / "data.json"
            args = [str(archive), "--tree", str(tree), "--out", str(out), "--play"]
            with patch.object(package_metrics, "measure_play", return_value={"play.first_ready_ms": 12.5}):
                self.assertEqual(package_metrics.main(args), 0)
            result = json.loads(out.read_text(encoding="utf-8"))
            self.assertEqual(result["play"]["commit"], "12345678")
            self.assertEqual(result["play"]["status"], "measured")
            self.assertEqual(perf_history.load(out)["play.first_ready_ms"], 12.5)
            with patch.object(package_metrics, "measure_play", side_effect=TimeoutError("timeout")):
                self.assertEqual(package_metrics.main(args), 0)
            self.assertEqual(json.loads(out.read_text(encoding="utf-8"))["play"]["status"], "unavailable")
            self.assertNotIn("play.first_ready_ms", perf_history.load(out))
            self.assertIn("package.download_mib", perf_history.load(out))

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

            result = json.loads(out.read_text(encoding="utf-8"))
            metrics = result["metrics"]
            self.assertEqual(result["layout"]["directoryBytes"], {"bin": 2 * package_metrics.MEBIBYTE})
            self.assertEqual(perf_history.load(out), metrics)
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
