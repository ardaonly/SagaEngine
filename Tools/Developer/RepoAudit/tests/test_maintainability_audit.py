# SPDX-License-Identifier: MPL-2.0

from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock


MODULE_PATH = Path(__file__).resolve().parents[1] / "maintainability_audit.py"
SPEC = importlib.util.spec_from_file_location("maintainability_audit", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
AUDIT = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = AUDIT
SPEC.loader.exec_module(AUDIT)


def record(path: str, lines: int, language: str = "Python"):
    return AUDIT.FileRecord(
        path=path, language=language, physicalLines=lines, nonEmptyLines=lines,
        largestFunction=None, largestFunctionLines=None, majorResponsibilities=1,
        generated=False, role="production", embeddedSpdx="MPL-2.0",
        resolvedLicense="MPL-2.0", sizeClass="high-maintenance",
        recommendedAction="review ownership split",
    )


class MaintainabilityBaselineTests(unittest.TestCase):
    def test_new_oversized_file_fails(self) -> None:
        diagnostics = AUDIT.evaluate_baseline([record("Tools/New.py", 1001)], {"entries": []})
        self.assertEqual([item.code for item in diagnostics], ["Maintainability.NewOversizedFile"])

    def test_existing_file_cannot_grow(self) -> None:
        baseline = {"entries": [{
            "path": "Tools/Old.py", "maximumPhysicalLines": 1100,
            "reason": "cohesive", "owner": "Tools", "disposition": "reviewed-exception",
        }]}
        diagnostics = AUDIT.evaluate_baseline([record("Tools/Old.py", 1101)], baseline)
        self.assertEqual([item.code for item in diagnostics], ["Maintainability.BaselineGrowth"])

    def test_removed_debt_requires_baseline_cleanup(self) -> None:
        baseline = {"entries": [{
            "path": "Tools/Removed.py", "maximumPhysicalLines": 1100,
            "reason": "debt", "owner": "Tools", "disposition": "follow-up",
        }]}
        diagnostics = AUDIT.evaluate_baseline([], baseline)
        self.assertEqual([item.code for item in diagnostics], ["Maintainability.BaselineStale"])

    def test_complete_unchanged_baseline_passes(self) -> None:
        baseline = {"entries": [{
            "path": "Tools/Cohesive.py", "maximumPhysicalLines": 1200,
            "reason": "single parser", "owner": "Tools", "disposition": "reviewed-exception",
        }]}
        self.assertEqual(AUDIT.evaluate_baseline([record("Tools/Cohesive.py", 1150)], baseline), [])

    def test_critical_code_cannot_claim_declarative_exception(self) -> None:
        baseline = {"entries": [{
            "path": "Tools/Policy.py", "maximumPhysicalLines": 1700,
            "reason": "single reference", "owner": "Tools",
            "disposition": "declarative-data-exception",
        }]}
        diagnostics = AUDIT.evaluate_baseline([record("Tools/Policy.py", 1600)], baseline)
        self.assertEqual(
            [item.code for item in diagnostics],
            ["Maintainability.InvalidCriticalException"],
        )

    def test_critical_markdown_may_retain_reviewed_declarative_exception(self) -> None:
        baseline = {"entries": [{
            "path": "Tools/Roadmap.md", "maximumPhysicalLines": 1700,
            "reason": "chronological reference", "owner": "Tools",
            "disposition": "declarative-data-exception",
        }]}
        self.assertEqual(
            AUDIT.evaluate_baseline([record("Tools/Roadmap.md", 1600, "Markdown")], baseline),
            [],
        )

    def test_long_data_is_not_a_finding(self) -> None:
        self.assertEqual(AUDIT.evaluate_baseline([record("Samples/Big.sagascene", 3000, "Text")], {"entries": []}), [])

    def test_a_file_that_outgrows_its_limit_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            baseline = Path(directory) / "baseline.json"
            baseline.write_text(json.dumps({"schemaVersion": 1, "entries": [{
                "path": "Tools/Old.py", "maximumPhysicalLines": 1100,
                "reason": "debt", "owner": "Tools", "disposition": "follow-up-debt"}]}), encoding="utf-8")
            arguments = ["--repo-root", directory, "--baseline", str(baseline), "--check"]
            for lines, code in ((1100, 0), (1101, 1)):
                with mock.patch.object(AUDIT, "inventory", return_value=[record("Tools/Old.py", lines)]), \
                        mock.patch("builtins.print"):
                    self.assertEqual(AUDIT.main(arguments), code)

    def test_a_long_file_fails_only_when_strict(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            baseline = Path(directory) / "baseline.json"
            baseline.write_text('{"schemaVersion": 1, "entries": []}', encoding="utf-8")
            arguments = ["--repo-root", directory, "--baseline", str(baseline), "--check"]
            with mock.patch.object(AUDIT, "inventory", return_value=[record("Tools/New.py", 1001)]), \
                    mock.patch("builtins.print"):
                self.assertEqual(AUDIT.main(arguments), 0)
                self.assertEqual(AUDIT.main([*arguments, "--strict"]), 1)
                baseline.write_text("{", encoding="utf-8")
                self.assertEqual(AUDIT.main(arguments), 1)


if __name__ == "__main__":
    unittest.main()
