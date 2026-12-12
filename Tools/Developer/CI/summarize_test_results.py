# SPDX-License-Identifier: MPL-2.0

"""Turn a CTest JUnit file into a readable summary for the GitHub run page.

CTest runs one executable per module, and each executable holds many
GoogleTest cases. The summary counts both: the module executables from the
JUnit file, and the individual cases from each executable's output. Failed
cases are listed with the first lines of their failure output, and each
failure also becomes an ``::error::`` annotation on the run.

Usage:
    python summarize_test_results.py test-results/windows.xml --title Windows
The summary is appended to $GITHUB_STEP_SUMMARY when set, otherwise printed.
"""

from __future__ import annotations

import argparse
from collections import defaultdict
from dataclasses import dataclass, field
import json
import os
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET


# Labels that say how a test runs rather than which part of the engine it covers.
GENERIC_LABELS = {
    "unit", "integration", "runtime", "editor", "module-unit", "slow", "fast",
    "contract", "architecture", "evidence", "gpu", "ui", "smoke", "stress",
}
# CTest keeps only the start of a passing test's output, so the case count
# comes from GoogleTest's opening "Running N tests" line.
GTEST_RUNNING_RE = re.compile(r"^\[==========\] Running (\d+) tests?", re.MULTILINE)
GTEST_FAILED_RE = re.compile(r"^\[  FAILED  \] ([\w/.]+)(?: \(\d+ ms\))?$", re.MULTILINE)
GTEST_SKIPPED_RE = re.compile(r"^\[  SKIPPED \] (\d+) tests?", re.MULTILINE)
FAILURE_LINE_RE = re.compile(r"(error|Failure|Expected|Which is|Value of|Actual)", re.IGNORECASE)


@dataclass
class TestTarget:
    name: str
    status: str  # passed, failed, skipped
    seconds: float
    area: str
    cases_passed: int = 0
    cases_skipped: int = 0
    failed_cases: list[str] = field(default_factory=list)
    excerpt: list[str] = field(default_factory=list)


def area_of(labels: list[str]) -> str:
    specific = [label for label in labels
                if label not in GENERIC_LABELS and not label.startswith("suite-")]
    return specific[0] if specific else (labels[0] if labels else "other")


def failure_excerpt(output: str, limit: int = 12) -> list[str]:
    lines = [line.rstrip() for line in output.splitlines()]
    picked = [line for line in lines if FAILURE_LINE_RE.search(line) and "[       OK ]" not in line]
    if not picked:
        picked = [line for line in lines if line.strip()][-limit:]
    return picked[:limit]


def parse(path: Path) -> list[TestTarget]:
    root = ET.parse(path).getroot()
    targets = []
    for case in root.iter("testcase"):
        labels = []
        for prop in case.iter("property"):
            if prop.get("name") == "cmake_labels":
                labels = [label for label in (prop.get("value") or "").split(";") if label]
        status_attr = case.get("status", "run")
        if case.find("failure") is not None or status_attr == "fail":
            status = "failed"
        elif case.find("skipped") is not None or status_attr in {"disabled", "notrun"}:
            status = "skipped"
        else:
            status = "passed"
        output = "".join(element.text or "" for element in case.iter("system-out"))
        failure = case.find("failure")
        if failure is not None:
            output += "\n" + (failure.get("message") or "") + "\n" + (failure.text or "")

        target = TestTarget(case.get("name", "?"), status, float(case.get("time") or 0),
                            area_of(labels))
        target.failed_cases = sorted(set(GTEST_FAILED_RE.findall(output)))
        if match := GTEST_SKIPPED_RE.search(output):
            target.cases_skipped = int(match.group(1))
        if match := GTEST_RUNNING_RE.search(output):
            target.cases_passed = max(0, int(match.group(1)) - len(target.failed_cases)
                                      - target.cases_skipped)
        if status == "failed":
            target.excerpt = failure_excerpt(output)
        targets.append(target)
    return targets


def render(targets: list[TestTarget], title: str) -> tuple[str, list[str]]:
    failed = [t for t in targets if t.status == "failed"]
    passed = sum(t.status == "passed" for t in targets)
    skipped = sum(t.status == "skipped" for t in targets)
    cases_passed = sum(t.cases_passed for t in targets)
    cases_failed = sum(len(t.failed_cases) for t in targets)
    mark = "❌" if failed else "✅"

    out = [f"## {mark} {title} tests", ""]
    out.append(f"**{passed}** of {len(targets)} test programs passed"
               + (f", **{len(failed)}** failed" if failed else "")
               + (f", {skipped} skipped" if skipped else "")
               + f". Inside them: **{cases_passed}** test cases passed"
               + (f", **{cases_failed}** failed" if cases_failed else "") + ".")
    out.append("")

    by_area: dict[str, list[TestTarget]] = defaultdict(list)
    for target in targets:
        by_area[target.area].append(target)
    out += ["| Area | Programs | Cases passed | Failed | Time |", "|---|---:|---:|---:|---:|"]
    for area in sorted(by_area, key=lambda a: (-sum(t.status == "failed" for t in by_area[a]), a)):
        group = by_area[area]
        bad = sum(t.status == "failed" for t in group)
        out.append(f"| {'❌ ' if bad else ''}{area} | {len(group)} | "
                   f"{sum(t.cases_passed for t in group)} | {bad or ''} | "
                   f"{sum(t.seconds for t in group):.0f} s |")
    out.append("")

    annotations = []
    if failed:
        out += ["### Failed", ""]
        for target in failed:
            cases = ", ".join(f"`{case}`" for case in target.failed_cases[:10]) or "the program itself"
            more = f" and {len(target.failed_cases) - 10} more" if len(target.failed_cases) > 10 else ""
            out.append(f"<details><summary><b>{target.name}</b> ({target.area}): {cases}{more}</summary>")
            out += ["", "```", *target.excerpt, "```", "</details>", ""]
            annotations.append(f"::error title={title} test failed::{target.name}: "
                               + (", ".join(target.failed_cases[:5]) or "see the run summary"))
    return "\n".join(out) + "\n", annotations


def to_json(targets: list[TestTarget], title: str) -> dict:
    """Machine-readable totals, read by the SagaWiki test status page."""
    areas: dict[str, dict] = defaultdict(lambda: {"programs": 0, "failed": 0, "cases": 0})
    for target in targets:
        area = areas[target.area]
        area["programs"] += 1
        area["failed"] += target.status == "failed"
        area["cases"] += target.cases_passed
    return {
        "platform": title,
        "programs": len(targets),
        "programsPassed": sum(t.status == "passed" for t in targets),
        "programsFailed": sum(t.status == "failed" for t in targets),
        "programsSkipped": sum(t.status == "skipped" for t in targets),
        "casesPassed": sum(t.cases_passed for t in targets),
        "casesFailed": sum(len(t.failed_cases) for t in targets),
        "areas": dict(sorted(areas.items())),
        "failed": [{"program": t.name, "area": t.area, "cases": t.failed_cases}
                   for t in targets if t.status == "failed"],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("junit", type=Path)
    parser.add_argument("--title", default="Test")
    parser.add_argument("--json", type=Path, help="also write totals as JSON here")
    args = parser.parse_args(argv)

    if not args.junit.is_file():
        print(f"::warning::{args.junit} was not written; the tests did not run.")
        return 0
    targets = parse(args.junit)
    summary, annotations = render(targets, args.title)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(to_json(targets, args.title), indent=2) + "\n",
                             encoding="utf-8")
    for line in annotations:
        print(line)
    target = os.environ.get("GITHUB_STEP_SUMMARY")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            handle.write(summary)
    else:
        sys.stdout.buffer.write(summary.encode("utf-8"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
