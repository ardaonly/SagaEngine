# SPDX-License-Identifier: MPL-2.0
"""Turn gcovr's --json-summary into a per-module coverage table.

Shows, for every module under Engine/Source, how many of its lines any test
runs, and the files with the most lines no test runs: either a test is
missing there, or the code is not used and can go.

    python3 summarize_coverage.py coverage/summary.json --github
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path


def module_of(filename: str) -> str:
    parts = filename.replace("\\", "/").split("/")
    if "Source" in parts:
        index = parts.index("Source")
        return "/".join(parts[index + 1:index + 3])
    return "other"


def summarize(data: dict) -> dict:
    modules: dict[str, list[int]] = {}
    files = []
    for entry in data.get("files", []):
        total = int(entry.get("line_total", 0))
        covered = int(entry.get("line_covered", 0))
        if total == 0:
            continue
        counts = modules.setdefault(module_of(entry["filename"]), [0, 0])
        counts[0] += covered
        counts[1] += total
        files.append((entry["filename"], covered, total))
    return {
        "covered": int(data.get("line_covered", sum(c for c, _ in modules.values()))),
        "total": int(data.get("line_total", sum(t for _, t in modules.values()))),
        "modules": sorted(((name, c, t) for name, (c, t) in modules.items()),
                          key=lambda row: row[1] / row[2]),
        "uncovered_files": sorted(files, key=lambda row: row[1] - row[2])[:15],
    }


def percent(covered: int, total: int) -> str:
    return f"{100 * covered / total:.1f}%" if total else "-"


def markdown(summary: dict) -> str:
    lines = ["## Coverage", "",
             f"Tests run **{percent(summary['covered'], summary['total'])}** of Saga's lines "
             f"({summary['covered']:,} of {summary['total']:,}). Lowest first:", "",
             "| Module | Lines run | Coverage |", "|---|---:|---:|"]
    for name, covered, total in summary["modules"]:
        lines.append(f"| {name} | {covered:,} / {total:,} | {percent(covered, total)} |")
    lines += ["", "Files with the most lines no test runs:", "",
              "| File | Lines never run |", "|---|---:|"]
    for filename, covered, total in summary["uncovered_files"]:
        lines.append(f"| `{filename}` | {total - covered:,} of {total:,} |")
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("summary", type=Path, help="gcovr --json-summary output")
    parser.add_argument("--github", action="store_true", help="append to the GitHub step summary")
    args = parser.parse_args(argv)

    text = markdown(summarize(json.loads(args.summary.read_text(encoding="utf-8"))))
    print(text)
    if args.github and os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as out:
            out.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
