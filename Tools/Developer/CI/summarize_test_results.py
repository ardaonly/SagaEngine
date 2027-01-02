# SPDX-License-Identifier: MPL-2.0

"""Turn a CTest JUnit file into a readable summary for the GitHub run page.

CTest runs one executable per module, and each executable holds many
GoogleTest cases. The summary counts both: the module executables from the
JUnit file, and the individual cases from each executable's output. Failed
cases are listed with the first lines of their failure output, and each
failure also becomes an ``::error::`` annotation on the run, with the start of
that output. A test program that could not start, because it was not built,
counts as failed.

The Tests workflow runs a failed test once more, so a hiccup does not turn the
run red. The JUnit file only has the last try, so the first one is read from
the ctest log given with --log: a test that passed the second time is listed
as unstable and becomes a ``::warning::``. A crash is never a hiccup: it stays
an ``::error::`` and this script then exits with 1.

Usage:
    python summarize_test_results.py test-results/windows.xml --title Windows \\
        --log test-results/windows-ctest.log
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
# One line per try: " 3/90 Test  #7: Name ....***Failed    1.20 sec", or
# "***Exception: SegFault" for a crash.
CTEST_FAILED_TRY_RE = re.compile(r"Test +#\d+: (\S+) \.*\s*\*\*\*(\w+)")
# What a sanitizer found, and the stack frames in Saga's own files that say where.
SANITIZER_RE = re.compile(r"SUMMARY: \w*Sanitizer|ERROR: \w*Sanitizer|WARNING: ThreadSanitizer|: runtime error: ")
SAGA_FRAME_RE = re.compile(r"^\s*#\d+ .*/(?:Engine|Tools|Tests)/\S+:\d+")
# The rest of a report: what each thread did, and every frame. The place that
# really clashed is often in a library, which has no frame of Saga's own.
REPORT_LINE_RE = re.compile(
    r"^\s*(#\d+ |(?:Previous |Atomic |Previous atomic )?(?:read|write) of size|Read of|Write of|Location is|"
    r"Thread T\d+ |Mutex M\d+ |Cycle in|As if synchronized|freed by|previously allocated|allocated by)",
    re.IGNORECASE)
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
    report: list[str] = field(default_factory=list)  # a sanitizer's first report
    first_try: str = ""  # how it failed before it passed, e.g. Failed, Timeout, Exception

    @property
    def crashed_once(self) -> bool:
        return self.first_try == "Exception"


def area_of(labels: list[str]) -> str:
    specific = [label for label in labels
                if label not in GENERIC_LABELS and not label.startswith("suite-")]
    return specific[0] if specific else (labels[0] if labels else "other")


def sanitizer_report(output: str, limit: int = 70) -> list[str]:
    """The first report whole, without build ids and long template names."""
    lines = output.splitlines()
    start = next((i for i, line in enumerate(lines)
                  if re.search(r"(?:WARNING|ERROR): \w*Sanitizer", line)), None)
    if start is None:
        return []
    report = []
    for line in lines[start:]:
        if "SUMMARY: " in line or len(report) == limit:
            break
        if REPORT_LINE_RE.search(line):
            line = re.sub(r"\s*\(BuildId: \w+\)", "", line.strip())
            report.append(line if len(line) <= 220 else line[:110] + " ... " + line[-105:])
    return report


def failure_excerpt(output: str, limit: int = 12) -> list[str]:
    lines = [line.rstrip() for line in output.splitlines()]
    found = list(dict.fromkeys(line for line in lines if SANITIZER_RE.search(line)))
    if found:
        # The summary line names the place, so it comes first.
        found.sort(key=lambda line: "SUMMARY: " not in line)
        frames = list(dict.fromkeys(line.strip() for line in lines if SAGA_FRAME_RE.search(line)))
        return (found[:limit // 2] + frames)[:limit]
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
        # CTest writes a program it could not start as skipped, and gives the reason.
        skipped = case.find("skipped")
        reason = (skipped.get("message") or "") if skipped is not None else ""
        not_started = (status_attr == "notrun" and reason != ""
                       and reason != "Disabled" and not reason.startswith("SKIP_"))
        if case.find("failure") is not None or status_attr == "fail" or not_started:
            status = "failed"
        elif skipped is not None or status_attr in {"disabled", "notrun"}:
            status = "skipped"
        else:
            status = "passed"
        output = "".join(element.text or "" for element in case.iter("system-out"))
        failure = case.find("failure")
        if failure is not None:
            output += "\n" + (failure.get("message") or "") + "\n" + (failure.text or "")
        if not_started:
            output += f"\n{reason}: the program did not start. Was it built?"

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
            target.report = sanitizer_report(output)
            if target.report:
                # A failed check before the report would otherwise be lost.
                target.report += [line.strip() for line in output.splitlines()
                                  if re.search(r": Failure$|^\s+(?:Actual|Which is): |^Value of: ", line)][:12]
        targets.append(target)
    return targets


def mark_retried(targets: list[TestTarget], log: str) -> None:
    """Notes which passed tests had failed on their first try."""
    failed_tries: dict[str, str] = {}
    for name, how in CTEST_FAILED_TRY_RE.findall(log):
        if how not in {"Skipped", "Not"} and failed_tries.get(name) != "Exception":
            failed_tries[name] = how
    for target in targets:
        if target.status == "passed":
            target.first_try = failed_tries.get(target.name, "")


def annotation_text(text: str) -> str:
    """GitHub reads one line per annotation; %0A starts a new one in it."""
    return text.replace("%", "%25").replace("\r", "").replace("\n", "%0A")


def render(targets: list[TestTarget], title: str) -> tuple[str, list[str]]:
    failed = [t for t in targets if t.status == "failed"]
    passed = sum(t.status == "passed" for t in targets)
    skipped = sum(t.status == "skipped" for t in targets)
    cases_passed = sum(t.cases_passed for t in targets)
    cases_failed = sum(len(t.failed_cases) for t in targets)
    retried = [t for t in targets if t.first_try]
    crashed = [t for t in retried if t.crashed_once]
    mark = "❌" if failed or crashed else "⚠️" if retried else "✅"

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
            out += ["", "```", *target.excerpt, *target.report, "```", "</details>", ""]
            what = ", ".join(target.failed_cases[:5]) or "the program itself"
            detail = "\n".join([line[:300] for line in target.excerpt[:8]] + target.report)
            annotations.append(f"::error title={title} test failed::"
                               + annotation_text(f"{target.name}: {what}\n{detail}"))
    if retried:
        out += ["### Unstable", "",
                "These failed, then passed when run again. The log has the first failure.", ""]
        for target in retried:
            how = "crashed" if target.crashed_once else target.first_try.lower()
            out.append(f"- {'❌' if target.crashed_once else '⚠️'} `{target.name}` ({target.area}): "
                       f"{how} the first time")
            level = "error" if target.crashed_once else "warning"
            annotations.append(f"::{level} title={title} test is unstable::{target.name}: "
                               f"{how} the first time, passed the second")
        out.append("")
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
        "programsRetried": sum(bool(t.first_try) for t in targets),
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
    parser.add_argument("--log", type=Path, help="ctest's output, to find tests that needed a second try")
    args = parser.parse_args(argv)

    if not args.junit.is_file():
        print(f"::warning::{args.junit} was not written; the tests did not run.")
        return 0
    targets = parse(args.junit)
    if args.log and args.log.is_file():
        # PowerShell's Tee-Object writes UTF-16 on older versions.
        raw = args.log.read_bytes()
        encoding = "utf-16" if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8"
        mark_retried(targets, raw.decode(encoding, errors="replace"))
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
    return 1 if any(t.crashed_once for t in targets) else 0


if __name__ == "__main__":
    sys.exit(main())
