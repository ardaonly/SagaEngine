# SPDX-License-Identifier: MPL-2.0
"""Compare tonight's SagaPerfSuite numbers with the last saved ones.

Shared CI machines are noisy, so a metric only counts as slower when it got
worse by more than --threshold (15% by default). Slowdowns become warnings on
the run page; with --fail-on-regression they also fail the step.

    python3 perf_history.py perf.json --baseline perf-baseline/perf.json --github

The same comparison serves any "bigger is worse" numbers, such as the
package size: --title, --unit and --worse name them on the summary.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path


def load(path: Path | None) -> dict[str, float]:
    if path is None or not path.is_file():
        return {}
    return {name: float(value) for name, value in
            json.loads(path.read_text(encoding="utf-8")).get("metrics", {}).items()}


def compare(current: dict[str, float], baseline: dict[str, float],
            threshold: float) -> list[dict]:
    rows = []
    for name in sorted(current):
        now = current[name]
        before = baseline.get(name)
        change = None if not before else (now - before) / before
        status = "new" if change is None else (
            "slower" if change > threshold else "faster" if change < -threshold else "same")
        rows.append({"metric": name, "before": before, "now": now,
                     "change": change, "status": status})
    return rows


def markdown(rows: list[dict], threshold: float, had_baseline: bool,
             title: str = "Performance", unit: str = "ns", worse: str = "slower") -> str:
    lines = [f"## {title}", ""]
    if not had_baseline:
        lines += ["No earlier numbers yet; these become the baseline for the next run.", ""]
    else:
        lines += [f"Compared with the last saved run. Changes under {threshold:.0%} are noise.", ""]
    lines += [f"| Metric | Before ({unit}) | Now ({unit}) | Change |", "|---|---:|---:|---|"]
    better = "faster" if worse == "slower" else "better"
    marks = {"slower": f" **{worse}**", "faster": f" {better}", "same": "", "new": " new"}
    for row in rows:
        before = "-" if row["before"] is None else f"{row['before']:.2f}"
        change = "-" if row["change"] is None else f"{row['change']:+.1%}"
        lines.append(f"| {row['metric']} | {before} | {row['now']:.2f} | {change}{marks[row['status']]} |")
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("current", type=Path)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--threshold", type=float, default=0.15)
    parser.add_argument("--github", action="store_true")
    parser.add_argument("--fail-on-regression", action="store_true")
    parser.add_argument("--title", default="Performance")
    parser.add_argument("--unit", default="ns")
    parser.add_argument("--worse", default="slower", help="word for a change past the threshold")
    args = parser.parse_args(argv)

    baseline = load(args.baseline)
    rows = compare(load(args.current), baseline, args.threshold)
    text = markdown(rows, args.threshold, bool(baseline), args.title, args.unit, args.worse)
    print(text)
    slower = [row for row in rows if row["status"] == "slower"]
    if args.github:
        for row in slower:
            print(f"::warning::{row['metric']} is {row['change']:.0%} {args.worse} "
                  f"({row['before']:.2f} -> {row['now']:.2f} {args.unit})")
        if os.environ.get("GITHUB_STEP_SUMMARY"):
            with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as out:
                out.write(text)
    return 1 if slower and args.fail_on_regression else 0


if __name__ == "__main__":
    sys.exit(main())
