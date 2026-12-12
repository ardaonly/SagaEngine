# SPDX-License-Identifier: MPL-2.0

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest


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

    def test_json_totals(self) -> None:
        data = summary.to_json(summary.parse(self.path), "Linux")
        self.assertEqual((data["programs"], data["programsFailed"], data["casesPassed"]), (3, 1, 42))
        self.assertEqual(data["areas"]["replication"]["failed"], 1)
        self.assertEqual(data["failed"][0]["cases"], ["DeltaWireFuzzTests.ValidSnapshotRoundTrips"])

    def test_missing_file_is_a_warning_not_a_failure(self) -> None:
        self.assertEqual(summary.main([str(self.path.with_name("absent.xml"))]), 0)


if __name__ == "__main__":
    unittest.main()
