# SPDX-License-Identifier: MPL-2.0
"""Tests for report_static_checks.py."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import report_static_checks as rsc  # noqa: E402

CODESPELL = """Engine\\Source\\A.cpp:12: tese ==> these, tease, terse
SagaWiki/pages/intro.md:3: doesnt ==> doesn't, does not
not a finding line
"""

CPPCHECK = """<?xml version="1.0" encoding="UTF-8"?>
<results version="2">
  <cppcheck version="2.13.0"/>
  <errors>
    <error id="missingIncludeSystem" severity="information" msg="Include file not found"/>
    <error id="uninitMemberVar" severity="warning" msg="Member variable 'A::x' is not initialized.">
      <location file="Engine/Source/B.cpp" line="40" column="5"/>
    </error>
    <error id="nullPointer" severity="error" msg="Null pointer dereference: p">
      <location file="Engine/Source/C.cpp" line="7" column="3"/>
      <location file="Engine/Source/C.cpp" line="5" column="3"/>
    </error>
    <error id="unknownMacro" severity="error" msg="There is an unknown macro here">
      <location file="Engine/Source/D.cpp" line="1" column="1"/>
    </error>
  </errors>
</results>
"""

FORMAT_DIFF = """diff --git a/Engine/Source/A.cpp b/Engine/Source/A.cpp
index 1111111..2222222 100644
--- a/Engine/Source/A.cpp
+++ b/Engine/Source/A.cpp
@@ -10,3 +10,4 @@ void F()
-    int x=1;
+    int x = 1;
@@ -30 +31 @@ void G()
-  return;
+    return;
"""


def completed(stdout: str = "", returncode: int = 0, stderr: str = ""):
    return subprocess.CompletedProcess([], returncode, stdout=stdout, stderr=stderr)


class ParserTests(unittest.TestCase):
    def test_codespell_lines_become_findings(self) -> None:
        findings = rsc.parse_codespell(CODESPELL)
        self.assertEqual([(f.path, f.line, f.kind) for f in findings],
                         [("Engine/Source/A.cpp", 12, "tese"),
                          ("SagaWiki/pages/intro.md", 3, "doesnt")])
        self.assertIn("these", findings[0].message)

    def test_cppcheck_drops_setup_noise_and_sorts_errors_first(self) -> None:
        findings = rsc.parse_cppcheck(CPPCHECK)
        self.assertEqual([(f.path, f.line, f.kind) for f in findings],
                         [("Engine/Source/C.cpp", 7, "error/nullPointer"),
                          ("Engine/Source/B.cpp", 40, "warning/uninitMemberVar")])

    def test_format_diff_gives_one_finding_per_hunk(self) -> None:
        findings = rsc.parse_format_diff(FORMAT_DIFF)
        self.assertEqual([(f.path, f.line) for f in findings],
                         [("Engine/Source/A.cpp", 10), ("Engine/Source/A.cpp", 31)])
        self.assertEqual(findings[0].message, "4 line(s) would be reformatted")


class CheckTests(unittest.TestCase):
    def args(self, **extra):
        values = dict(base="abc", head="HEAD", clang_format="clang-format-18",
                      clang_format_git="git-clang-format-18", cppcheck="cppcheck", jobs=2)
        values.update(extra)
        return mock.Mock(**values)

    def test_spelling_accepts_exit_65_as_findings(self) -> None:
        with mock.patch.object(rsc, "run", return_value=completed(CODESPELL, 65)):
            findings, problems, _ = rsc.check_spelling(self.args())
        self.assertEqual(len(findings), 2)
        self.assertEqual(problems, [])

    def test_spelling_tool_failure_is_a_problem(self) -> None:
        with mock.patch.object(rsc, "run", return_value=completed("", 2, "No module named codespell_lib")):
            findings, problems, _ = rsc.check_spelling(self.args())
        self.assertEqual(findings, [])
        self.assertIn("No module named codespell_lib", problems[0])

    def test_format_clean_push_has_no_findings(self) -> None:
        with mock.patch.object(rsc, "run", return_value=completed("no modified files to format\n", 0)):
            findings, problems, patch = rsc.check_format(self.args())
        self.assertEqual((findings, problems, patch), ([], [], ""))

    def test_format_diff_is_returned_as_patch(self) -> None:
        with mock.patch.object(rsc, "run", return_value=completed(FORMAT_DIFF, 1)) as run:
            findings, problems, patch = rsc.check_format(self.args())
        self.assertEqual(len(findings), 2)
        self.assertEqual(problems, [])
        self.assertEqual(patch, FORMAT_DIFF)
        command = run.call_args.args[0]
        self.assertEqual(command[:4], ["git-clang-format-18", "--binary", "clang-format-18", "--diff"])
        self.assertIn("abc", command)

    def test_format_bad_base_is_a_problem(self) -> None:
        with mock.patch.object(rsc, "run", return_value=completed("", 128, "error: bad revision 'abc'")):
            _, problems, _ = rsc.check_format(self.args())
        self.assertIn("bad revision", problems[0])

    def test_missing_tool_is_a_problem_not_a_crash(self) -> None:
        with mock.patch.object(rsc.subprocess, "run", side_effect=FileNotFoundError("cppcheck")):
            findings, problems, _ = rsc.check_cppcheck(self.args())
        self.assertEqual(findings, [])
        self.assertIn("could not run", problems[0])


class OutputTests(unittest.TestCase):
    def test_markdown_lists_findings_and_says_it_is_advice(self) -> None:
        text = rsc.to_markdown("cppcheck", rsc.parse_cppcheck(CPPCHECK), [])
        self.assertIn("2 finding(s) in 2 file(s)", text)
        self.assertIn("never fails the build", text)
        self.assertIn("`Engine/Source/C.cpp:7`", text)

    def test_markdown_for_nothing_and_for_failure(self) -> None:
        self.assertIn("Nothing found.", rsc.to_markdown("spelling", [], []))
        text = rsc.to_markdown("spelling", [], ["codespell exited 2: boom"])
        self.assertIn("**Warning:** codespell exited 2: boom", text)
        self.assertIn("did not finish", text)

    def test_main_writes_outputs_and_exits_zero(self) -> None:
        results = (rsc.parse_format_diff(FORMAT_DIFF), [], FORMAT_DIFF)
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.dict(rsc.CHECKS, {"format": lambda args: results}), \
                mock.patch("builtins.print"):
            code = rsc.main(["format", "--base", "abc", "--output", folder])
            out = Path(folder)
            data = json.loads((out / "format.json").read_text(encoding="utf-8"))
            patch = (out / "format.patch").read_text(encoding="utf-8")
        self.assertEqual(code, 0)
        self.assertEqual(len(data["findings"]), 2)
        self.assertEqual(patch, FORMAT_DIFF)

    def test_format_without_base_is_a_usage_error(self) -> None:
        with self.assertRaises(SystemExit), mock.patch("sys.stderr"):
            rsc.main(["format"])


if __name__ == "__main__":
    unittest.main()
