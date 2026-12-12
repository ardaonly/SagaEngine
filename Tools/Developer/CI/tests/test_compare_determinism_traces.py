# SPDX-License-Identifier: MPL-2.0
"""Tests for compare_determinism_traces.py."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import compare_determinism_traces as cdt  # noqa: E402


def write(folder: Path, name: str, hashes: list[str]) -> None:
    folder.mkdir(parents=True, exist_ok=True)
    body = "# trace\n" + "".join(f"{i + 1} {h}\n" for i, h in enumerate(hashes))
    (folder / f"{name}.trace").write_text(body, encoding="utf-8")


class CompareTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.win, self.linux = self.root / "win", self.root / "linux"

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def test_identical_traces_pass(self) -> None:
        write(self.win, "movement", ["aa", "bb", "cc"])
        write(self.linux, "movement", ["aa", "bb", "cc"])
        result = cdt.compare(self.win, self.linux)
        self.assertTrue(result["identical"])
        self.assertEqual(result["scenarios"][0]["ticks"], 3)
        self.assertEqual(cdt.main([str(self.win), str(self.linux)]), 0)

    def test_reports_first_differing_tick(self) -> None:
        write(self.win, "movement", ["aa", "bb", "cc", "dd"])
        write(self.linux, "movement", ["aa", "bb", "XX", "YY"])
        result = cdt.compare(self.win, self.linux)
        self.assertFalse(result["identical"])
        self.assertEqual(result["scenarios"][0]["firstTick"], 3)
        self.assertIn("tick 3", cdt.to_markdown(result))
        self.assertEqual(cdt.main([str(self.win), str(self.linux)]), 1)

    def test_shorter_trace_differs_after_its_end(self) -> None:
        write(self.win, "movement", ["aa", "bb"])
        write(self.linux, "movement", ["aa", "bb", "cc"])
        self.assertEqual(cdt.compare(self.win, self.linux)["scenarios"][0]["firstTick"], 3)

    def test_missing_trace_warns_without_failing(self) -> None:
        write(self.win, "movement", ["aa"])
        self.linux.mkdir()
        result = cdt.compare(self.win, self.linux)
        self.assertEqual(result["scenarios"][0]["status"], "missing")
        self.assertFalse(result["identical"])
        empty = cdt.compare(self.root / "a", self.root / "b")
        self.assertFalse(empty["identical"])
        self.assertIn("No traces", cdt.to_markdown(empty))
        self.assertEqual(cdt.main([str(self.win), str(self.linux)]), 0)


if __name__ == "__main__":
    unittest.main()
