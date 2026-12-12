#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Runs the advisory code checks and lists what they find.

Three checks, one subcommand each:

    spelling   codespell over code, comments and the wiki
    format     clang-format on the lines a push changed (old code is left alone)
    cppcheck   cppcheck bug finding over the engine's C++, without building it

These are advice, not gates: each prints a table (and adds it to the run's
summary page with --github), writes the full list with --output, and exits 0
even when the tool itself fails. A tool failure shows up as a warning.

    report_static_checks.py spelling [--output DIR] [--github]
    report_static_checks.py format --base SHA [--head SHA] [--clang-format-git BIN]
    report_static_checks.py cppcheck [--jobs N] [--cppcheck BIN]
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from dataclasses import asdict, dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
# First-party code only: Vendor/ holds third-party sources.
CODE_DIRS = ("Engine", "Tests", "Tools", "Samples")
SUMMARY_LIMIT = 50

TITLES = {
    "spelling": "Spelling (codespell)",
    "format": "Formatting of changed lines (clang-format)",
    "cppcheck": "Static analysis (cppcheck)",
}

# ── spelling ────────────────────────────────────────────────────────────────

SPELLING_DIRS = (*CODE_DIRS, "SagaWiki", "scripts", "cmake", "README.md", "CHANGELOG.md")
SPELLING_SKIP = ("*.json,*.svg,*.png,*.jpg,*.ttf,*.otf,*.wav,*.ogg,*.lock,*.min.js,"
                 "*.pdf,*.ico,*.bin,*.glb,*.gltf,*.dds,*.ktx,*.spv,"
                 # Its sample input is misspelled on purpose.
                 "test_report_static_checks.py")
# Engine words and names that codespell mistakes for typos: LOD is level of
# detail, ThirdParty a folder, the rest are identifiers (onText, pixelX, ...).
SPELLING_IGNORE = ("lod,thirdparty,ontext,totalin,acount,ot,ser,pixelx,upacks,"
                   "kinf,allready,te,statics,caf,seh")
SPELLING_LINE_RE = re.compile(r"^(?P<path>.+?):(?P<line>\d+): (?P<word>.+?) ==> (?P<fix>.+)$")

# ── cppcheck ────────────────────────────────────────────────────────────────

# Messages about cppcheck's own setup (it runs without include paths or a
# build), not about the code.
CPPCHECK_NOISE = {
    "missingInclude", "missingIncludeSystem", "unmatchedSuppression",
    "checkersReport", "toomanyconfigs", "normalCheckLevelMaxBranches",
    "unknownMacro", "noValidConfiguration", "syntaxError", "internalAstError",
    "preprocessorErrorDirective", "cppcheckError", "internalError",
}
SEVERITY_ORDER = {"error": 0, "warning": 1, "portability": 2, "performance": 3, "style": 4}


@dataclass
class Finding:
    path: str
    line: int
    kind: str
    message: str


def relative(path: str, root: Path = ROOT) -> str:
    candidate = Path(path)
    if not candidate.is_absolute():
        return candidate.as_posix().removeprefix("./")
    try:
        return candidate.resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return candidate.as_posix()


def parse_codespell(text: str) -> list[Finding]:
    findings = []
    for raw in text.splitlines():
        match = SPELLING_LINE_RE.match(raw.strip())
        if match:
            findings.append(Finding(
                relative(match["path"].replace("\\", "/")), int(match["line"]),
                match["word"], f"{match['word']} -> {match['fix']}"))
    return findings


def parse_cppcheck(text: str, root: Path = ROOT) -> list[Finding]:
    findings = []
    for error in ET.fromstring(text).iter("error"):
        kind = error.get("id", "")
        if kind in CPPCHECK_NOISE:
            continue
        location = error.find("location")
        if location is None:
            continue
        severity = error.get("severity", "style")
        findings.append(Finding(
            relative(location.get("file", ""), root), int(location.get("line", "0")),
            f"{severity}/{kind}", error.get("msg", "")))
    findings.sort(key=lambda f: (SEVERITY_ORDER.get(f.kind.split("/")[0], 9), f.path, f.line))
    return findings


def parse_format_diff(text: str) -> list[Finding]:
    """One finding per hunk of the diff clang-format would apply."""
    findings = []
    path = ""
    for raw in text.splitlines():
        if raw.startswith("+++ "):
            path = raw[4:].strip().removeprefix("b/")
        elif raw.startswith("@@") and path:
            match = re.match(r"@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))?", raw)
            if match:
                count = int(match.group(2) or "1")
                findings.append(Finding(path, int(match.group(1)), "format",
                                        f"{count} line(s) would be reformatted"))
    return findings


# ── running the tools ───────────────────────────────────────────────────────


def run(command: list[str], **kwargs) -> subprocess.CompletedProcess[str] | str:
    """The finished process, or a problem description if it could not start."""
    try:
        return subprocess.run(command, cwd=ROOT, capture_output=True, text=True,
                              encoding="utf-8", errors="replace", **kwargs)
    except (OSError, subprocess.SubprocessError) as exception:
        return f"{command[0]} could not run: {exception}"


def last_line(result: subprocess.CompletedProcess[str]) -> str:
    lines = (result.stderr or result.stdout).strip().splitlines()
    return lines[-1] if lines else "no output"


def check_spelling(args: argparse.Namespace) -> tuple[list[Finding], list[str], str]:
    targets = [name for name in SPELLING_DIRS if (ROOT / name).exists()]
    result = run([sys.executable, "-m", "codespell_lib", *targets,
                  "--skip", SPELLING_SKIP, "--ignore-words-list", SPELLING_IGNORE])
    if isinstance(result, str):
        return [], [result], ""
    if result.returncode not in (0, 65):
        return [], [f"codespell exited {result.returncode}: {last_line(result)}"], ""
    return parse_codespell(result.stdout), [], ""


def check_format(args: argparse.Namespace) -> tuple[list[Finding], list[str], str]:
    command = [args.clang_format_git, "--binary", args.clang_format, "--diff",
               "--extensions", "c,cc,cpp,h,hpp,inl", args.base, args.head,
               "--", *[name for name in CODE_DIRS if (ROOT / name).is_dir()]]
    result = run(command)
    if isinstance(result, str):
        return [], [result], ""
    output = result.stdout
    if "diff --git" not in output and "+++ " not in output:
        quiet = ("no modified files" in output or "did not modify" in output
                 or not output.strip())
        if result.returncode not in (0, 1) or not quiet:
            return [], [f"git clang-format exited {result.returncode}: {last_line(result)}"], ""
        return [], [], ""
    return parse_format_diff(output), [], output


def check_cppcheck(args: argparse.Namespace) -> tuple[list[Finding], list[str], str]:
    with tempfile.TemporaryDirectory() as folder:
        report = Path(folder) / "cppcheck.xml"
        command = [args.cppcheck, "--enable=warning,performance,portability",
                   "--std=c++20", "--language=c++", "--inline-suppr", "--quiet",
                   "--max-configs=1", f"-j{args.jobs}", "--xml",
                   f"--output-file={report}", "-iVendor",
                   *[name for name in CODE_DIRS if (ROOT / name).is_dir()]]
        result = run(command)
        if isinstance(result, str):
            return [], [result], ""
        if not report.is_file():
            return [], [f"cppcheck exited {result.returncode}: {last_line(result)}"], ""
        text = report.read_text(encoding="utf-8", errors="replace")
    try:
        return parse_cppcheck(text), [], ""
    except ET.ParseError as exception:
        return [], [f"cppcheck wrote an unreadable report: {exception}"], ""


CHECKS = {"spelling": check_spelling, "format": check_format, "cppcheck": check_cppcheck}

# ── output ──────────────────────────────────────────────────────────────────


def to_markdown(check: str, findings: list[Finding], problems: list[str],
                limit: int = SUMMARY_LIMIT) -> str:
    out = [f"## {TITLES[check]}", ""]
    out += [f"> **Warning:** {problem}" for problem in problems]
    if problems:
        out.append("")
    if not findings:
        out.append("Nothing found." if not problems else "No results: the check did not finish.")
        return "\n".join(out) + "\n"
    files = len({finding.path for finding in findings})
    out += [f"{len(findings)} finding(s) in {files} file(s). This is advice: it never "
            "fails the build.", "", "| Where | Kind | Detail |", "| --- | --- | --- |"]
    for finding in findings[:limit]:
        detail = finding.message.replace("|", "\\|")
        out.append(f"| `{finding.path}:{finding.line}` | {finding.kind} | {detail} |")
    if len(findings) > limit:
        out += ["", f"The first {limit} are shown; the run's artifact has all of them."]
    return "\n".join(out) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("check", choices=sorted(CHECKS))
    parser.add_argument("--output", type=Path, help="folder for <check>.json/.md")
    parser.add_argument("--github", action="store_true",
                        help="append the report to the run's summary page")
    parser.add_argument("--base", help="format: commit the push started from")
    parser.add_argument("--head", default="HEAD", help="format: commit to check")
    parser.add_argument("--clang-format", default="clang-format-18")
    parser.add_argument("--clang-format-git", default="git-clang-format-18")
    parser.add_argument("--cppcheck", default="cppcheck")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    args = parser.parse_args(argv)
    if args.check == "format" and not args.base:
        parser.error("format needs --base")

    findings, problems, patch = CHECKS[args.check](args)
    markdown = to_markdown(args.check, findings, problems)
    print(markdown)
    for problem in problems:
        print(f"::warning::{problem}")
    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
        (args.output / f"{args.check}.md").write_text(
            to_markdown(args.check, findings, problems, limit=len(findings)), encoding="utf-8")
        (args.output / f"{args.check}.json").write_text(json.dumps({
            "check": args.check,
            "findings": [asdict(finding) for finding in findings],
            "problems": problems,
        }, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        if patch:
            (args.output / "format.patch").write_text(patch, encoding="utf-8")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if args.github and summary:
        with open(summary, "a", encoding="utf-8") as handle:
            handle.write(markdown)
    return 0


if __name__ == "__main__":
    sys.exit(main())
