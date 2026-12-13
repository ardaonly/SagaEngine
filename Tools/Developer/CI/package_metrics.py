# SPDX-License-Identifier: MPL-2.0
"""Measure what a creator downloads and waits for: the package's size and
how long the programs in it take to start.

    python3 package_metrics.py dist/Saga-x.y.z-linux-x64.tar.gz \
        --tree dist/Saga-x.y.z-linux-x64 --out package.json

Writes the same JSON shape as SagaPerfSuite, so perf_history.py compares it
with the last saved run. Start times are the median of --runs launches of
"Saga --version" and "SagaRuntime --help": short commands that still load
every library the program links, which is most of a cold start.
"""

from __future__ import annotations

import argparse
import json
import statistics
import subprocess
import sys
import time
from pathlib import Path

MEBIBYTE = 1024 * 1024


def tree_size(root: Path) -> int:
    return sum(path.stat().st_size for path in root.rglob("*")
               if path.is_file() and not path.is_symlink())


def start_time_ms(command: list[str], runs: int) -> float:
    samples = []
    for _ in range(runs):
        began = time.perf_counter()
        subprocess.run(command, check=True, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=120)
        samples.append((time.perf_counter() - began) * 1000.0)
    return statistics.median(samples)


def find_program(tree: Path, name: str) -> Path | None:
    for candidate in (tree / "bin" / name, tree / "bin" / f"{name}.exe"):
        if candidate.is_file():
            return candidate
    return None


def measure(archive: Path, tree: Path, runs: int) -> dict[str, float]:
    metrics = {
        "package.download_mib": archive.stat().st_size / MEBIBYTE,
        "package.installed_mib": tree_size(tree) / MEBIBYTE,
    }
    for name, flag in (("Saga", "--version"), ("SagaRuntime", "--help")):
        program = find_program(tree, name)
        if program is not None:
            # One unmeasured launch first, so the numbers are warm starts.
            start_time_ms([str(program), flag], 1)
            metrics[f"start.{name}_ms"] = start_time_ms([str(program), flag], runs)
    return metrics


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--tree", type=Path, required=True, help="the unpacked package")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--runs", type=int, default=11)
    args = parser.parse_args(argv)

    metrics = measure(args.archive, args.tree, args.runs)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps({"schemaVersion": 1, "unit": "MiB or ms",
                                    "metrics": metrics}, indent=2) + "\n", encoding="utf-8")
    for name, value in metrics.items():
        print(f"{name}: {value:.2f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
