# SPDX-License-Identifier: MPL-2.0
"""Mutation testing: do the tests notice when the code is wrong?

Makes one small change ("mutant") at a time in the given source files, such
as `<` to `<=` or `&&` to `||`, rebuilds, and runs the tests:

- killed:   a test failed, so the tests guard that line;
- survived: every test still passed, so nothing checks that behavior;
- invalid:  the change did not compile (not counted).

Surviving mutants point at tests that run code without checking its result,
the usual weakness of generated tests. Report only: always exits 0 once the
unchanged code builds and passes, and restores every file it touched.

    python3 mutation_test.py --name Math \\
        --build "cmake --build build --target SagaMathModuleTests" \\
        --test "build/bin/SagaMathModuleTests" \\
        --budget-minutes 40 --max-mutants 60 \\
        Engine/Source/Runtime/Math/Private/SagaEngine/Math/*.cpp
"""

from __future__ import annotations

import argparse
import glob
import json
import os
import random
import re
import subprocess
import sys
import time
from dataclasses import asdict, dataclass
from pathlib import Path

# Binary operators only match with spaces around them, so template brackets,
# pointers (->), streams (<<) and unary minus are left alone.
OPERATORS: list[tuple[str, re.Pattern[str], str]] = [
    ("<= to <", re.compile(r"(?<=\s)<=(?=\s)"), "<"),
    (">= to >", re.compile(r"(?<=\s)>=(?=\s)"), ">"),
    ("< to <=", re.compile(r"(?<=\s)<(?=\s)"), "<="),
    ("> to >=", re.compile(r"(?<=\s)>(?=\s)"), ">="),
    ("== to !=", re.compile(r"(?<=\s)==(?=\s)"), "!="),
    ("!= to ==", re.compile(r"(?<=\s)!=(?=\s)"), "=="),
    ("&& to ||", re.compile(r"(?<=\s)&&(?=\s)"), "||"),
    ("|| to &&", re.compile(r"(?<=\s)\|\|(?=\s)"), "&&"),
    ("+ to -", re.compile(r"(?<=\s)\+(?=\s)"), "-"),
    ("- to +", re.compile(r"(?<=\s)-(?=\s)"), "+"),
    ("* to /", re.compile(r"(?<=\s)\*(?=\s)"), "/"),
    ("true to false", re.compile(r"\breturn true;"), "return false;"),
    ("false to true", re.compile(r"\breturn false;"), "return true;"),
]

STRING_RE = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'')


@dataclass
class Mutant:
    file: str
    line: int
    column: int
    operator: str
    original: str
    mutated: str
    status: str = "pending"


def code_part(line: str) -> str:
    """The line with strings blanked and any // comment removed."""
    blanked = STRING_RE.sub(lambda m: " " * len(m.group(0)), line)
    cut = blanked.find("//")
    return blanked if cut < 0 else blanked[:cut]


def find_mutants(path: Path, display: str) -> list[Mutant]:
    mutants: list[Mutant] = []
    in_block_comment = False
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        stripped = line.strip()
        if in_block_comment:
            if "*/" in stripped:
                in_block_comment = False
            continue
        if stripped.startswith("/*"):
            in_block_comment = "*/" not in stripped
            continue
        if not stripped or stripped.startswith(("#", "//", "*")):
            continue
        if stripped.startswith(("static_assert", "assert(", "SAGA_ASSERT")):
            continue
        code = code_part(line)
        for name, pattern, replacement in OPERATORS:
            for match in pattern.finditer(code):
                mutated = line[: match.start()] + replacement + line[match.end():]
                mutants.append(Mutant(display, number, match.start() + 1, name,
                                      stripped, mutated.strip()))
    return mutants


def apply(path: Path, mutant: Mutant, original_text: str) -> None:
    lines = original_text.splitlines(keepends=True)
    line = lines[mutant.line - 1]
    ending = line[len(line.rstrip("\r\n")):]
    indent = line[: len(line) - len(line.lstrip())]
    lines[mutant.line - 1] = indent + mutant.mutated + ending
    path.write_text("".join(lines), encoding="utf-8", newline="")


def run(command: str, timeout: float) -> tuple[bool, float]:
    """True when the command exits 0 within the timeout."""
    started = time.monotonic()
    try:
        result = subprocess.run(command, shell=True, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, timeout=timeout)
        return result.returncode == 0, time.monotonic() - started
    except subprocess.TimeoutExpired:
        return False, time.monotonic() - started


def select(mutants: list[Mutant], limit: int, seed: int) -> list[Mutant]:
    """A fixed-seed sample spread over every file, in file and line order."""
    if len(mutants) <= limit:
        return mutants
    by_file: dict[str, list[Mutant]] = {}
    for mutant in mutants:
        by_file.setdefault(mutant.file, []).append(mutant)
    rng = random.Random(seed)
    for group in by_file.values():
        rng.shuffle(group)
    picked: list[Mutant] = []
    while len(picked) < limit:
        for group in by_file.values():
            if group and len(picked) < limit:
                picked.append(group.pop())
    return sorted(picked, key=lambda m: (m.file, m.line, m.column))


def summarize(name: str, mutants: list[Mutant], note: str) -> dict:
    counts = {status: sum(1 for m in mutants if m.status == status)
              for status in ("killed", "survived", "invalid", "pending")}
    tested = counts["killed"] + counts["survived"]
    return {
        "name": name,
        "note": note,
        "counts": counts,
        "score": round(counts["killed"] / tested, 3) if tested else None,
        "mutants": [asdict(m) for m in mutants],
    }


def markdown(report: dict) -> str:
    counts = report["counts"]
    score = report["score"]
    lines = [f"## Mutation testing: {report['name']}", ""]
    if report["note"]:
        lines += [report["note"], ""]
    lines.append(
        f"**{counts['killed']} killed, {counts['survived']} survived**, "
        f"{counts['invalid']} did not compile, {counts['pending']} not reached. "
        + (f"Score: **{score:.0%}** of compiling changes were caught by a test." if score is not None else ""))
    survivors = [m for m in report["mutants"] if m["status"] == "survived"]
    if survivors:
        lines += ["", "Changes no test noticed (each is a missing check):", "",
                  "| Where | Change | Line after the change |", "|---|---|---|"]
        for m in survivors:
            code = m["mutated"].replace("|", "\\|")
            lines.append(f"| `{m['file']}:{m['line']}` | {m['operator']} | `{code}` |")
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="+", help="source files or glob patterns to mutate")
    parser.add_argument("--name", required=True, help="label for the report, e.g. Math")
    parser.add_argument("--build", required=True, help="shell command that rebuilds the tests")
    parser.add_argument("--test", required=True, help="shell command that runs the tests")
    parser.add_argument("--max-mutants", type=int, default=60)
    parser.add_argument("--budget-minutes", type=float, default=40.0)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--root", type=Path, default=Path.cwd())
    parser.add_argument("--json", type=Path, help="write the full report here")
    parser.add_argument("--github", action="store_true",
                        help="append the report to the GitHub step summary")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    paths: list[Path] = []
    for pattern in args.files:
        matches = sorted(glob.glob(str(root / pattern), recursive=True)) or [str(root / pattern)]
        paths += [Path(p) for p in matches if Path(p).is_file()]
    if not paths:
        print("mutation: no source files matched", file=sys.stderr)
        return 2

    every: list[Mutant] = []
    for path in paths:
        every += find_mutants(path, path.relative_to(root).as_posix())
    mutants = select(every, args.max_mutants, args.seed)
    print(f"mutation: {len(every)} possible changes in {len(paths)} files; testing {len(mutants)}")

    deadline = time.monotonic() + args.budget_minutes * 60
    built, build_time = run(args.build, timeout=args.budget_minutes * 60)
    passed, test_time = run(args.test, timeout=args.budget_minutes * 60) if built else (False, 0.0)
    note = ""
    if not (built and passed):
        note = ("The unchanged code did not " + ("pass its tests" if built else "build")
                + "; mutants were not run.")
        print(f"mutation: {note}", file=sys.stderr)
    else:
        test_timeout = max(30.0, test_time * 3)
        build_timeout = max(120.0, build_time * 3)
        for index, mutant in enumerate(mutants, start=1):
            if time.monotonic() > deadline:
                note = f"Stopped after {args.budget_minutes:g} minutes."
                break
            path = root / mutant.file
            original = path.read_text(encoding="utf-8")
            try:
                apply(path, mutant, original)
                ok, _ = run(args.build, build_timeout)
                if not ok:
                    mutant.status = "invalid"
                else:
                    survived, _ = run(args.test, test_timeout)
                    mutant.status = "survived" if survived else "killed"
            finally:
                path.write_text(original, encoding="utf-8", newline="")
            print(f"mutation: [{index}/{len(mutants)}] {mutant.status:8} "
                  f"{mutant.file}:{mutant.line} {mutant.operator}")
        # Leave the build matching the unchanged sources.
        run(args.build, build_timeout)

    report = summarize(args.name, mutants, note)
    text = markdown(report)
    print(text)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.github and os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write(text)
    return 0 if built and passed else 1


if __name__ == "__main__":
    sys.exit(main())
