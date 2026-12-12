#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Lists code that is copied with only the names changed, using PMD CPD.

check_repository_hygiene.py fails the build on exact copies. This report goes
one step further: CPD reads C++ with every variable, function and type name
treated as the same word, so a copy where `player` became `enemy` still
matches. C# is compared as written (CPD cannot fold C# names). The result is
advice, not a gate: this script always exits 0 once it has run CPD, and only
lists what it found.

    report_similar_code.py --pmd PMD_BIN [--output DIR] [--github]
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
# First-party code only: Vendor/ holds third-party sources.
SOURCE_DIRS = ("Engine", "Tests", "Tools", "Samples")
# About 12 to 15 lines of ordinary code.
DEFAULT_MIN_TOKENS = 100
SUMMARY_LIMIT = 25

# One CPD run per language. --ignore-identifiers and --ignore-literals are
# what make renamed copies match; CPD offers them for C++ but not for C#.
LANGUAGE_RUNS = {
    "cpp": ["--ignore-identifiers", "--ignore-literals"],
    "cs": ["--ignore-usings"],
}


@dataclass
class Place:
    path: str
    line: int
    end_line: int


@dataclass
class Clone:
    language: str
    lines: int
    tokens: int
    places: list[Place] = field(default_factory=list)


def local_name(tag: str) -> str:
    """Tag name without the XML namespace CPD puts on every element."""
    return tag.rsplit("}", 1)[-1]


def relative(path: str, root: Path) -> str:
    try:
        return Path(path).resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return Path(path).as_posix()


def parse_report(text: str, language: str, root: Path) -> tuple[list[Clone], list[str]]:
    """Clones and file errors from one CPD XML report."""
    clones: list[Clone] = []
    errors: list[str] = []
    tree = ET.fromstring(text)
    for element in tree:
        kind = local_name(element.tag)
        if kind == "duplication":
            clone = Clone(language, int(element.get("lines", "0")),
                          int(element.get("tokens", "0")))
            for place in element:
                if local_name(place.tag) != "file":
                    continue
                line = int(place.get("line", "0"))
                clone.places.append(Place(
                    relative(place.get("path", ""), root), line,
                    int(place.get("endline", str(line)))))
            if len(clone.places) >= 2:
                clones.append(clone)
        elif kind == "error":
            errors.append(relative(element.get("filename", ""), root))
    return clones, errors


def run_cpd(pmd: Path, language: str, options: list[str], min_tokens: int,
            root: Path) -> tuple[list[Clone], list[str], str | None]:
    """Runs CPD for one language. The third value is a problem, if CPD failed."""
    command = [str(pmd), "cpd", "--language", language,
               "--minimum-tokens", str(min_tokens), "--format", "xml",
               "--no-fail-on-violation", "--no-fail-on-error", *options]
    for folder in SOURCE_DIRS:
        if (root / folder).is_dir():
            command += ["--dir", str(root / folder)]
    result = subprocess.run(command, cwd=root, capture_output=True, text=True,
                            encoding="utf-8", errors="replace")
    start = result.stdout.find("<?xml")
    if start < 0:
        start = result.stdout.find("<pmd-cpd")
    if start < 0:
        detail = (result.stderr or result.stdout).strip().splitlines()
        return [], [], f"CPD {language} exited {result.returncode}: " + (
            detail[-1] if detail else "no output")
    try:
        clones, errors = parse_report(result.stdout[start:], language, root)
    except ET.ParseError as exception:
        return [], [], f"CPD {language} wrote an unreadable report: {exception}"
    return clones, errors, None


def to_markdown(clones: list[Clone], errors: list[str], problems: list[str],
                limit: int = SUMMARY_LIMIT) -> str:
    out = ["## Similar code (CPD)", ""]
    if problems:
        out += [f"> **Warning:** {problem}" for problem in problems] + [""]
    if not clones:
        out.append("No similar code found.")
    else:
        total_lines = sum(clone.lines * (len(clone.places) - 1) for clone in clones)
        out += [
            f"{len(clones)} places where code repeats with only names or values "
            f"changed, about {total_lines} lines that could be shared. This is "
            "advice: it never fails the build.",
            "",
            "| Lines | Language | Where |",
            "| ---: | --- | --- |",
        ]
        for clone in clones[:limit]:
            where = "<br>".join(
                f"`{place.path}:{place.line}`" for place in clone.places[:4])
            if len(clone.places) > 4:
                where += f"<br>and {len(clone.places) - 4} more"
            out.append(f"| {clone.lines} | {clone.language} | {where} |")
        if len(clones) > limit:
            out += ["", f"The largest {limit} are shown; the `similar-code` "
                        "artifact has all of them."]
    if errors:
        out += ["", f"CPD could not read {len(errors)} file(s); they were skipped."]
    return "\n".join(out) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--pmd", type=Path, required=True, help="PMD launcher (bin/pmd)")
    parser.add_argument("--output", type=Path, help="folder for similar-code.json/.md")
    parser.add_argument("--min-tokens", type=int, default=DEFAULT_MIN_TOKENS)
    parser.add_argument("--github", action="store_true",
                        help="append the report to the run's summary page")
    args = parser.parse_args(argv)

    clones: list[Clone] = []
    errors: list[str] = []
    problems: list[str] = []
    for language, options in LANGUAGE_RUNS.items():
        found, unreadable, problem = run_cpd(
            args.pmd, language, options, args.min_tokens, ROOT)
        clones += found
        errors += unreadable
        if problem:
            problems.append(problem)
    clones.sort(key=lambda clone: (-clone.lines, clone.places[0].path))

    markdown = to_markdown(clones, errors, problems)
    print(markdown)
    for problem in problems:
        print(f"::warning::{problem}")
    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
        (args.output / "similar-code.md").write_text(
            to_markdown(clones, errors, problems, limit=len(clones)), encoding="utf-8")
        (args.output / "similar-code.json").write_text(json.dumps({
            "minTokens": args.min_tokens,
            "clones": [{"language": c.language, "lines": c.lines, "tokens": c.tokens,
                        "places": [vars(p) for p in c.places]} for c in clones],
            "unreadableFiles": errors,
            "problems": problems,
        }, indent=2) + "\n", encoding="utf-8")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if args.github and summary:
        with open(summary, "a", encoding="utf-8") as handle:
            handle.write(markdown)
    return 0


if __name__ == "__main__":
    sys.exit(main())
