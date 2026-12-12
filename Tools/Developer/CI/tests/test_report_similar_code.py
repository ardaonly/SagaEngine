# SPDX-License-Identifier: MPL-2.0
"""Tests for report_similar_code.py."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import report_similar_code as rsc  # noqa: E402

ROOT = Path("/repo")
REPORT = """<?xml version="1.0" encoding="UTF-8"?>
<pmd-cpd xmlns="https://pmd-code.org/schema/cpd-report" pmdVersion="7.30.0" version="1.0.0">
  <file path="/repo/Engine/A.cpp" totalNumberOfTokens="900"/>
  <duplication lines="18" tokens="140">
    <file column="1" endcolumn="2" endline="57" line="40" path="/repo/Engine/A.cpp"/>
    <file column="1" endcolumn="2" endline="117" line="100" path="/repo/Engine/B.cpp"/>
    <codefragment><![CDATA[int x = 0;]]></codefragment>
  </duplication>
  <duplication lines="30" tokens="260">
    <file line="5" endline="34" path="/repo/Tests/T.cpp"/>
    <file line="50" endline="79" path="/repo/Tests/T.cpp"/>
    <file line="90" endline="119" path="/repo/Tests/U.cpp"/>
  </duplication>
  <error filename="/repo/Engine/Broken.cpp" msg="Lexical error"/>
</pmd-cpd>
"""


class ParseReportTests(unittest.TestCase):
    def test_reads_clones_places_and_errors(self) -> None:
        clones, errors = rsc.parse_report(REPORT, "cpp", ROOT)
        self.assertEqual([c.lines for c in clones], [18, 30])
        self.assertEqual(clones[0].tokens, 140)
        self.assertEqual(
            [(p.path, p.line, p.end_line) for p in clones[0].places],
            [("Engine/A.cpp", 40, 57), ("Engine/B.cpp", 100, 117)])
        self.assertEqual(len(clones[1].places), 3)
        self.assertEqual(errors, ["Engine/Broken.cpp"])

    def test_report_without_namespace_is_read_too(self) -> None:
        plain = REPORT.replace(' xmlns="https://pmd-code.org/schema/cpd-report"', "")
        clones, _ = rsc.parse_report(plain, "cpp", ROOT)
        self.assertEqual(len(clones), 2)


class MarkdownTests(unittest.TestCase):
    def test_lists_largest_first_and_says_it_is_advice(self) -> None:
        clones, errors = rsc.parse_report(REPORT, "cpp", ROOT)
        clones.sort(key=lambda c: -c.lines)
        text = rsc.to_markdown(clones, errors, [])
        self.assertIn("never fails the build", text)
        self.assertLess(text.index("Tests/T.cpp:5"), text.index("Engine/A.cpp:40"))
        self.assertIn("could not read 1 file", text)
        # 30 lines repeated twice more, 18 lines once more.
        self.assertIn("about 78 lines", text)

    def test_limit_points_to_the_artifact(self) -> None:
        clones, _ = rsc.parse_report(REPORT, "cpp", ROOT)
        text = rsc.to_markdown(clones, [], [], limit=1)
        self.assertIn("artifact has all of them", text)
        self.assertIn("Engine/A.cpp:40", text)
        self.assertNotIn("Tests/T.cpp", text)

    def test_empty_and_problem_reports(self) -> None:
        self.assertIn("No similar code found", rsc.to_markdown([], [], []))
        text = rsc.to_markdown([], [], ["CPD cs exited 1: boom"])
        self.assertIn("**Warning:** CPD cs exited 1: boom", text)


class RunTests(unittest.TestCase):
    def fake_run(self, stdout: str, returncode: int = 0, stderr: str = ""):
        return mock.patch.object(rsc.subprocess, "run", return_value=subprocess.CompletedProcess(
            [], returncode, stdout=stdout, stderr=stderr))

    def test_log_lines_before_the_xml_are_ignored(self) -> None:
        with self.fake_run("[WARN] something\n" + REPORT, returncode=4) as run:
            clones, errors, problem = rsc.run_cpd(Path("pmd"), "cpp", ["--ignore-identifiers"], 100, ROOT)
        self.assertIsNone(problem)
        self.assertEqual(len(clones), 2)
        command = run.call_args.args[0]
        self.assertIn("--no-fail-on-violation", command)
        self.assertIn("--ignore-identifiers", command)

    def test_cpd_failure_is_a_problem_not_a_crash(self) -> None:
        with self.fake_run("", returncode=2, stderr="Error: unknown option\n"):
            clones, _, problem = rsc.run_cpd(Path("pmd"), "cs", [], 100, ROOT)
        self.assertEqual(clones, [])
        self.assertIn("exited 2: Error: unknown option", problem)

    def test_main_always_exits_zero_and_writes_outputs(self) -> None:
        clones, _ = rsc.parse_report(REPORT, "cpp", ROOT)
        results = {"cpp": (clones, [], None), "cs": ([], [], "CPD cs exited 1: x")}
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(
                rsc, "run_cpd", side_effect=lambda pmd, lang, *a: results[lang]):
            code = rsc.main(["--pmd", "pmd", "--output", folder])
            data = json.loads((Path(folder) / "similar-code.json").read_text(encoding="utf-8"))
            markdown = (Path(folder) / "similar-code.md").read_text(encoding="utf-8")
        self.assertEqual(code, 0)
        self.assertEqual([c["lines"] for c in data["clones"]], [30, 18])
        self.assertEqual(data["problems"], ["CPD cs exited 1: x"])
        self.assertIn("Tests/U.cpp:90", markdown)


if __name__ == "__main__":
    unittest.main()
