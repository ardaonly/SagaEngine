# SPDX-License-Identifier: MPL-2.0
"""Tests for mutation_test.py, with a tiny Python "project" as the code under test."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import mutation_test as mt  # noqa: E402

SOURCE = """// clamp.cpp
#include <vector>
/* block comment with a < b
   and c == d */
int Clamp(int v, int lo, int hi)
{
    if (v < lo) return lo;          // v < lo in a comment stays
    if (v > hi) return hi;
    const char* text = "a == b";
    std::vector<int> values;
    return v;
}
bool IsZero(int v) { return v == 0 && true; }
"""


class FindTests(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.source = self.folder / "clamp.cpp"
        self.source.write_text(SOURCE, encoding="utf-8")

    def test_finds_operators_in_code_only(self) -> None:
        found = mt.find_mutants(self.source, "clamp.cpp")
        where = {(m.line, m.operator) for m in found}
        self.assertEqual(where, {
            (7, "< to <="), (8, "> to >="), (13, "== to !="), (13, "&& to ||"),
        })

    def test_apply_changes_one_place_and_keeps_line_endings(self) -> None:
        text = self.source.read_text(encoding="utf-8").replace("\n", "\r\n")
        self.source.write_text(text, encoding="utf-8", newline="")
        mutant = next(m for m in mt.find_mutants(self.source, "clamp.cpp") if m.line == 7)
        mt.apply(self.source, mutant, text)
        changed = self.source.read_bytes().decode("utf-8")
        self.assertIn("    if (v <= lo) return lo;", changed)
        self.assertEqual(changed.count("\r\n"), text.count("\r\n"))

    def test_sample_is_fixed_and_spread_over_files(self) -> None:
        mutants = [mt.Mutant(f"f{f}.cpp", line, 1, "x", "", "") for f in range(3) for line in range(10)]
        first = mt.select(list(mutants), 6, seed=4)
        self.assertEqual(first, mt.select(list(mutants), 6, seed=4))
        self.assertEqual({m.file for m in first}, {"f0.cpp", "f1.cpp", "f2.cpp"})


class RunTests(unittest.TestCase):
    """The 'build' is a no-op and the 'test' fails unless Clamp's lines are unchanged."""

    def setUp(self) -> None:
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        (self.folder / "clamp.cpp").write_text(SOURCE, encoding="utf-8")
        # Notices only the change on line 7; every other change survives.
        check = self.folder / "check.py"
        check.write_text(
            "import sys\n"
            f"text = open(r'{self.folder / 'clamp.cpp'}').read()\n"
            "sys.exit(0 if 'if (v < lo)' in text else 1)\n", encoding="utf-8")
        self.test = f'"{sys.executable}" "{check}"'
        self.build = f'"{sys.executable}" -c "pass"'

    def main(self, *extra: str) -> int:
        with mock.patch("builtins.print"):
            return mt.main(["--root", str(self.folder), "--name", "Clamp",
                            "--build", self.build, "--test", self.test,
                            "--json", str(self.folder / "r.json"), *extra, "clamp.cpp"])

    def test_reports_killed_and_survived_and_restores_the_file(self) -> None:
        self.assertEqual(self.main(), 0)
        report = json.loads((self.folder / "r.json").read_text(encoding="utf-8"))
        self.assertEqual(report["counts"]["killed"], 1)
        self.assertEqual(report["counts"]["survived"], 3)
        self.assertEqual(report["score"], 0.25)
        self.assertEqual((self.folder / "clamp.cpp").read_text(encoding="utf-8"), SOURCE)
        self.assertIn("Changes no test noticed", mt.markdown(report))

    def test_does_not_run_mutants_when_the_tests_already_fail(self) -> None:
        self.test = f'"{sys.executable}" -c "import sys; sys.exit(1)"'
        self.assertEqual(self.main(), 1)
        report = json.loads((self.folder / "r.json").read_text(encoding="utf-8"))
        self.assertEqual(report["counts"]["pending"], 4)
        self.assertIn("did not pass its tests", report["note"])


if __name__ == "__main__":
    unittest.main()
