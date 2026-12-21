# SPDX-License-Identifier: MPL-2.0

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import unittest


MODULE_PATH = Path(__file__).resolve().parents[1] / "check_github_workflows.py"
SPEC = importlib.util.spec_from_file_location("check_github_workflows", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
checker = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = checker
SPEC.loader.exec_module(checker)


PIN = "0123456789abcdef0123456789abcdef01234567"


def workflow(extra: str = "") -> str:
    return f"""name: Fixture

on: workflow_dispatch

permissions:
  contents: read

concurrency:
  group: fixture
  cancel-in-progress: true

jobs:
  fixture:
    runs-on: ubuntu-24.04
    timeout-minutes: 10
    steps:
      - uses: actions/checkout@{PIN}
{extra}
"""


class WorkflowContractTests(unittest.TestCase):
    def test_accepts_minimal_secure_workflow(self) -> None:
        self.assertEqual(checker.check_workflow("fixture.yml", workflow()), [])

    def test_rejects_mutable_action_reference(self) -> None:
        findings = checker.check_workflow(
            "fixture.yml", workflow().replace(f"@{PIN}", "@v5")
        )
        self.assertIn("action-pin", {finding.rule for finding in findings})

    def test_rejects_missing_timeout_and_concurrency(self) -> None:
        text = workflow().replace("\nconcurrency:\n  group: fixture\n  cancel-in-progress: true\n", "")
        text = text.replace("    timeout-minutes: 10\n", "")
        rules = {finding.rule for finding in checker.check_workflow("fixture.yml", text)}
        self.assertEqual(rules, {"concurrency", "timeout"})

    def test_a_job_that_calls_a_local_workflow_needs_no_timeout(self) -> None:
        call = workflow() + "  call:\n    uses: ./.github/workflows/other.yml\n"
        self.assertEqual(checker.check_workflow("fixture.yml", call), [])
        remote = workflow() + f"  call:\n    uses: a/b/.github/workflows/other.yml@{PIN}\n"
        rules = {finding.rule for finding in checker.check_workflow("fixture.yml", remote)}
        self.assertEqual(rules, {"timeout"})

    def test_rejects_hidden_failures(self) -> None:
        findings = checker.check_workflow(
            "fixture.yml", workflow("      - run: false\n        continue-on-error: ON # hidden\n")
        )
        self.assertIn("failure-visibility", {finding.rule for finding in findings})

    def test_rejects_job_level_repository_write_permission(self) -> None:
        text = workflow().replace(
            "    runs-on: ubuntu-24.04\n",
            "    permissions:\n      pull-requests: write\n    runs-on: ubuntu-24.04\n",
        )
        findings = checker.check_workflow("fixture.yml", text)
        self.assertIn("permissions", {finding.rule for finding in findings})

    def test_finds_job_bodies_independently(self) -> None:
        text = workflow() + """  second:
    runs-on: windows-2022
    steps:
      - run: echo missing-timeout
"""
        findings = checker.check_workflow("fixture.yml", text)
        self.assertEqual(
            [finding.message for finding in findings if finding.rule == "timeout"],
            ["job second has no timeout"],
        )

    def test_rejects_duplicate_job_display_names_across_workflows(self) -> None:
        shared = workflow().replace(
            "  fixture:\n",
            "  fixture:\n    name: Shared check\n",
        )
        texts = {
            "one.yml": shared,
            "two.yml": shared.replace("name: Fixture", "name: Other Workflow", 1),
        }
        findings = checker.check_repository_job_contracts(texts)
        self.assertEqual(
            [finding.rule for finding in findings],
            ["check-name-unique"],
        )

    def release_workflow(self, job: str, scope: str) -> str:
        return workflow().replace(
            "  fixture:\n",
            f"  {job}:\n    permissions:\n      {scope}: write\n",
        )

    def test_release_publish_job_may_write_contents(self) -> None:
        text = self.release_workflow("publish", "contents")
        self.assertEqual(checker.check_workflow(".github/workflows/release.yml", text), [])

    def test_write_allowlist_is_limited_to_release_publish_contents(self) -> None:
        cases = [
            ("release.yml", "build", "contents"),
            ("release.yml", "publish", "packages"),
            ("other.yml", "publish", "contents"),
        ]
        for name, job, scope in cases:
            with self.subTest(name=name, job=job, scope=scope):
                text = self.release_workflow(job, scope)
                rules = {f.rule for f in checker.check_workflow(f".github/workflows/{name}", text)}
                self.assertIn("permissions", rules)

    def test_cleanup_write_access_is_scoped_to_one_job(self) -> None:
        path = ".github/workflows/cleanup-dependabot.yml"
        job = self.release_workflow("cleanup", "contents").replace(
            "      contents: write", "      contents: write\n      pull-requests: read")
        self.assertEqual(checker.check_workflow(path, job), [])
        for name, fixture in (
            ("other.yml", job),
            (path, job.replace("  cleanup:", "  build:")),
            (path, job.replace("pull-requests: read", "pull-requests: write")),
            (path, job.replace("contents: read", "contents: write")),
        ):
            with self.subTest(name=name, fixture=fixture):
                self.assertIn("permissions", {f.rule for f in checker.check_workflow(name, fixture)})

    def test_release_workflow_top_level_write_is_rejected(self) -> None:
        text = self.release_workflow("publish", "contents").replace(
            "permissions:\n  contents: read\n", "permissions:\n  contents: write\n", 1)
        rules = {f.rule for f in checker.check_workflow(".github/workflows/release.yml", text)}
        self.assertIn("permissions", rules)


if __name__ == "__main__":
    unittest.main()
