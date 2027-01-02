# SPDX-License-Identifier: MPL-2.0

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock


MODULE_PATH = Path(__file__).resolve().parents[1] / "summarize_test_results.py"
SPEC = importlib.util.spec_from_file_location("summarize_test_results", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
summary = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = summary
SPEC.loader.exec_module(summary)


JUNIT = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="Win32-ninja" tests="3" failures="1" disabled="0" skipped="0">
  <testcase name="NetworkingModuleTests" classname="NetworkingModuleTests" time="0.5" status="run">
    <properties><property name="cmake_labels" value="module-unit;networking;runtime;unit"/></properties>
    <system-out>[==========] Running 33 tests from 4 test suites.
[ RUN      ] FragmentAssemblerTests.InOrder</system-out>
  </testcase>
  <testcase name="ReplicationModuleTests" classname="ReplicationModuleTests" time="1.5" status="fail">
    <properties><property name="cmake_labels" value="replication;unit;suite-native-fast"/></properties>
    <failure message="Failed"/>
    <system-out>[==========] Running 10 tests from 2 test suites.
[ RUN      ] DeltaWireFuzzTests.ValidSnapshotRoundTrips
C:\\src\\DeltaWireFuzzTests.cpp(120): error: Expected equality of these values:
  result.decoded.entities.size()
    Which is: 3
[  FAILED  ] DeltaWireFuzzTests.ValidSnapshotRoundTrips (0 ms)
[  PASSED  ] 9 tests.
[  FAILED  ] 1 test, listed below:
[  FAILED  ] DeltaWireFuzzTests.ValidSnapshotRoundTrips
</system-out>
  </testcase>
  <testcase name="GpuSmoke" classname="GpuSmoke" time="0" status="notrun">
    <properties><property name="cmake_labels" value="gpu"/></properties>
    <skipped message="Disabled"/>
  </testcase>
</testsuite>
"""


class SummarizeTestResultsTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.path = Path(self._tmp.name) / "results.xml"
        self.path.write_text(JUNIT, encoding="utf-8")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def test_parses_programs_cases_and_areas(self) -> None:
        targets = {t.name: t for t in summary.parse(self.path)}
        self.assertEqual(targets["NetworkingModuleTests"].status, "passed")
        self.assertEqual(targets["NetworkingModuleTests"].area, "networking")
        self.assertEqual(targets["NetworkingModuleTests"].cases_passed, 33)
        failed = targets["ReplicationModuleTests"]
        self.assertEqual(failed.status, "failed")
        self.assertEqual(failed.area, "replication")
        self.assertEqual(failed.failed_cases, ["DeltaWireFuzzTests.ValidSnapshotRoundTrips"])
        self.assertEqual(failed.cases_passed, 9)
        self.assertTrue(any("Which is: 3" in line for line in failed.excerpt))
        self.assertEqual(targets["GpuSmoke"].status, "skipped")

    def test_render_lists_failures_and_annotates_them(self) -> None:
        text, annotations = summary.render(summary.parse(self.path), "Windows")
        self.assertIn("**1** of 3 test programs passed, **1** failed, 1 skipped", text)
        self.assertIn("**42** test cases passed, **1** failed", text)
        self.assertIn("DeltaWireFuzzTests.ValidSnapshotRoundTrips", text)
        self.assertEqual(len(annotations), 1)
        self.assertTrue(annotations[0].startswith("::error"))
        self.assertIn("%0A    Which is: 3", annotations[0])
        self.assertNotIn("\n", annotations[0])

    def test_a_program_that_was_not_built_is_a_failure(self) -> None:
        self.path.write_text(JUNIT.replace('message="Disabled"', 'message="Unable to find executable"'),
                             encoding="utf-8")
        targets = {t.name: t for t in summary.parse(self.path)}
        self.assertEqual(targets["GpuSmoke"].status, "failed")
        _, annotations = summary.render(list(targets.values()), "Linux")
        self.assertTrue(any("GpuSmoke" in line and "Unable to find executable" in line
                            for line in annotations))

    def test_a_sanitizer_report_names_its_place(self) -> None:
        output = ("[ RUN      ] A.B\nWARNING: ThreadSanitizer: data race (pid=1)\n"
                  "    #0 memcpy <null> (libtsan.so)\n"
                  "    #1 Saga::Mix() /home/runner/work/S/S/Engine/Source/Audio/Mix.cpp:12 (T)\n"
                  "SUMMARY: ThreadSanitizer: data race Mix.cpp:12 in Saga::Mix()\n"
                  "[  FAILED  ] A.B (3 ms)\n")
        lines = summary.failure_excerpt(output)
        self.assertTrue(lines[0].startswith("SUMMARY: ThreadSanitizer"))
        self.assertTrue(any("Mix.cpp:12 (T)" in line for line in lines))
        self.assertFalse(any("memcpy" in line for line in lines))

    def test_a_sanitizer_report_is_shown_with_both_threads(self) -> None:
        output = ("Lab.cpp:9: Failure\nValue of: ready\n  Actual: false\n"
                  "WARNING: ThreadSanitizer: data race (pid=1)\n"
                  "  Write of size 8 at 0x7b by thread T1:\n"
                  "    #0 memmove <null> (libtsan.so) (BuildId: ab12)\n"
                  "    #1 QList::append() qlist.h:4 (T) (BuildId: ab12)\n"
                  "  Previous read of size 8 at 0x7b by main thread:\n"
                  f"    #0 Take{'x' * 400}() qlist.h:9 (T)\n"
                  "SUMMARY: ThreadSanitizer: data race qlist.h:4\n    #5 after the end\n")
        report = summary.sanitizer_report(output)
        self.assertEqual(report[1], "#0 memmove <null> (libtsan.so)")
        self.assertIn("Previous read of size 8 at 0x7b by main thread:", report)
        self.assertTrue(all(len(line) <= 220 for line in report))
        self.assertFalse(any("after the end" in line for line in report))
        self.assertEqual(summary.sanitizer_report("[  FAILED  ] A.B (3 ms)\n"), [])

    def test_a_test_that_chose_to_skip_is_not_a_failure(self) -> None:
        self.path.write_text(JUNIT.replace('message="Disabled"', 'message="SKIP_RETURN_CODE=77"'),
                             encoding="utf-8")
        targets = {t.name: t for t in summary.parse(self.path)}
        self.assertEqual(targets["GpuSmoke"].status, "skipped")

    def summarise_with_log(self, first_try: str) -> tuple[int, str]:
        log = self.path.with_suffix(".log")
        log.write_text(f"1/3 Test #1: NetworkingModuleTests ......***{first_try}  0.06 sec\n"
                       "    Test #1: NetworkingModuleTests ......   Passed    0.08 sec\n"
                       "2/3 Test #2: ReplicationModuleTests .....***Failed  0.06 sec\n", encoding="utf-8")
        page = self.path.with_suffix(".md")
        page.unlink(missing_ok=True)
        with mock.patch.dict("os.environ", {"GITHUB_STEP_SUMMARY": str(page)}), \
                mock.patch("builtins.print") as printed:
            code = summary.main([str(self.path), "--title", "Linux", "--log", str(log)])
        self.assertIn("### Unstable", page.read_text(encoding="utf-8"))
        return code, "\n".join(str(call.args[0]) for call in printed.call_args_list)

    def test_passing_on_the_second_try_is_a_warning(self) -> None:
        code, lines = self.summarise_with_log("Failed")
        self.assertEqual(code, 0)
        self.assertIn("::warning title=Linux test is unstable::NetworkingModuleTests: failed", lines)
        self.assertNotIn("unstable::ReplicationModuleTests", lines)

    def test_a_crash_stays_an_error_even_when_the_second_try_passes(self) -> None:
        code, lines = self.summarise_with_log("Exception: SegFault")
        self.assertEqual(code, 1)
        self.assertIn("::error title=Linux test is unstable::NetworkingModuleTests: crashed", lines)

    def test_json_totals(self) -> None:
        data = summary.to_json(summary.parse(self.path), "Linux")
        self.assertEqual((data["programs"], data["programsFailed"], data["casesPassed"]), (3, 1, 42))
        self.assertEqual(data["areas"]["replication"]["failed"], 1)
        self.assertEqual(data["failed"][0]["cases"], ["DeltaWireFuzzTests.ValidSnapshotRoundTrips"])

    def test_missing_file_is_a_warning_not_a_failure(self) -> None:
        self.assertEqual(summary.main([str(self.path.with_name("absent.xml"))]), 0)


if __name__ == "__main__":
    unittest.main()
