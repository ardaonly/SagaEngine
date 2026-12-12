#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Compares the determinism traces that Windows and Linux test runs wrote.

DeterministicSimulationTests writes one file per scenario (`<name>.trace`,
lines of `<tick> <hash>`) into SAGA_DETERMINISM_TRACE_DIR. If two platforms
disagree on any tick, players on those platforms would desync. This script
reports the first tick that differs for every scenario, writes the result as
markdown (for the run's summary page) and JSON (for the test status page),
and exits 1 when the platforms disagree. A missing trace (say, one platform's
build failed) is a warning, not a failure: that failure is reported already.

    compare_determinism_traces.py WIN_DIR LINUX_DIR [--json OUT] [--github]
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path


def read_trace(path: Path) -> list[tuple[int, str]]:
    rows = []
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        tick, value = line.split()
        rows.append((int(tick), value))
    return rows


def compare(left: Path, right: Path, left_name: str = "Windows", right_name: str = "Linux") -> dict:
    scenarios = []
    names = sorted({p.stem for p in left.glob("*.trace")} | {p.stem for p in right.glob("*.trace")})
    for name in names:
        entry: dict = {"name": name}
        a, b = left / f"{name}.trace", right / f"{name}.trace"
        missing = [label for label, path in ((left_name, a), (right_name, b)) if not path.is_file()]
        if missing:
            entry.update(status="missing", detail=f"no trace from {', '.join(missing)}")
            scenarios.append(entry)
            continue
        ta, tb = read_trace(a), read_trace(b)
        entry["ticks"] = max(len(ta), len(tb))
        first = next((ra[0] for ra, rb in zip(ta, tb) if ra != rb), None)
        if first is None and len(ta) != len(tb):
            first = min(len(ta), len(tb)) + 1
        if first is None:
            entry["status"] = "identical"
        else:
            entry.update(status="different", firstTick=first,
                         detail=f"{left_name} and {right_name} disagree from tick {first}")
        scenarios.append(entry)
    ok = bool(scenarios) and all(s["status"] == "identical" for s in scenarios)
    return {"platforms": [left_name, right_name], "identical": ok, "scenarios": scenarios}


def to_markdown(result: dict) -> str:
    left, right = result["platforms"]
    if not result["scenarios"]:
        return f"### Determinism ({left} vs {right})\n\nNo traces were written, so nothing was compared.\n"
    verdict = "the same" if result["identical"] else "**different**"
    lines = [f"### Determinism ({left} vs {right})", "",
             f"{left} and {right} computed {verdict} simulation results.", "",
             "| Scenario | Ticks | Result |", "|---|---:|---|"]
    for s in result["scenarios"]:
        text = "identical" if s["status"] == "identical" else s.get("detail", s["status"])
        lines.append(f"| {s['name']} | {s.get('ticks', '')} | {text} |")
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("left", type=Path, help="Windows trace folder")
    parser.add_argument("right", type=Path, help="Linux trace folder")
    parser.add_argument("--json", type=Path, help="also write the result here")
    parser.add_argument("--github", action="store_true", help="emit ::error annotations")
    args = parser.parse_args(argv)

    result = compare(args.left, args.right)
    markdown = to_markdown(result)
    sys.stdout.buffer.write(markdown.encode("utf-8"))
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as out:
            out.write(markdown)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(result, indent=2), encoding="utf-8")
    if args.github:
        for s in result["scenarios"]:
            if s["status"] != "identical":
                level = "error" if s["status"] == "different" else "warning"
                print(f"::{level} title=Determinism::{s['name']}: {s.get('detail', s['status'])}")
        if not result["scenarios"]:
            print("::warning title=Determinism::no traces were written, so nothing was compared")
    return 1 if any(s["status"] == "different" for s in result["scenarios"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
