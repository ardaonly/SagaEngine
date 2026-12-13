# SPDX-License-Identifier: MPL-2.0
"""Tests for perf_history.py."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import perf_history as ph  # noqa: E402


class CompareTests(unittest.TestCase):
    def test_only_changes_past_the_threshold_count(self) -> None:
        rows = {row["metric"]: row["status"] for row in ph.compare(
            {"a": 120.0, "b": 110.0, "c": 50.0, "d": 1.0},
            {"a": 100.0, "b": 100.0, "c": 100.0}, 0.15)}
        self.assertEqual(rows, {"a": "slower", "b": "same", "c": "faster", "d": "new"})

    def test_regression_fails_only_when_asked(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            current, baseline = Path(folder, "now.json"), Path(folder, "before.json")
            current.write_text(json.dumps({"metrics": {"a": 200}}), encoding="utf-8")
            baseline.write_text(json.dumps({"metrics": {"a": 100}}), encoding="utf-8")
            self.assertEqual(ph.main([str(current), "--baseline", str(baseline)]), 0)
            self.assertEqual(ph.main([str(current), "--baseline", str(baseline),
                                      "--fail-on-regression"]), 1)
            self.assertEqual(ph.main([str(current), "--baseline", str(Path(folder, "none.json")),
                                      "--fail-on-regression"]), 0)

    def test_first_run_says_it_is_the_baseline(self) -> None:
        text = ph.markdown(ph.compare({"a": 1.0}, {}, 0.15), 0.15, False)
        self.assertIn("become the baseline", text)


if __name__ == "__main__":
    unittest.main()
