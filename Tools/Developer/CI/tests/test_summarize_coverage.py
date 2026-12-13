# SPDX-License-Identifier: MPL-2.0
"""Tests for summarize_coverage.py."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import summarize_coverage as sc  # noqa: E402

DATA = {
    "line_covered": 70, "line_total": 200,
    "files": [
        {"filename": "Engine/Source/Runtime/Math/Private/Vec3.cpp", "line_covered": 45, "line_total": 50},
        {"filename": "Engine/Source/Runtime/Math/Public/Vec3.h", "line_covered": 5, "line_total": 10},
        {"filename": "Engine/Source/Runtime/ServerAuthority/Private/Zone.cpp", "line_covered": 20, "line_total": 140},
        {"filename": "Engine/Source/Runtime/Core/Empty.h", "line_covered": 0, "line_total": 0},
    ],
}


class SummaryTests(unittest.TestCase):
    def test_groups_by_module_lowest_first(self) -> None:
        summary = sc.summarize(DATA)
        self.assertEqual(summary["modules"], [
            ("Runtime/ServerAuthority", 20, 140), ("Runtime/Math", 50, 60)])
        self.assertEqual(summary["uncovered_files"][0][0],
                         "Engine/Source/Runtime/ServerAuthority/Private/Zone.cpp")

    def test_markdown_states_the_total(self) -> None:
        text = sc.markdown(sc.summarize(DATA))
        self.assertIn("**35.0%**", text)
        self.assertIn("| Runtime/ServerAuthority | 20 / 140 | 14.3% |", text)
        self.assertIn("120 of 140", text)


if __name__ == "__main__":
    unittest.main()
