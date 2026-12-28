# SPDX-License-Identifier: MPL-2.0
"""Measure what a creator downloads and waits for: the package's size and
how long the programs in it take to start.

    python3 package_metrics.py dist/Saga-x.y.z-linux-x64.tar.gz \
        --tree dist/Saga-x.y.z-linux-x64 --out package.json

Writes the same JSON shape as SagaPerfSuite, so perf_history.py compares it
with the last saved run. Start times are the median of --runs launches of
"Saga --version" and "SagaRuntime --help": short commands that still load
every library the program links. Use --play for one separate headless
StarterArena launch on a fresh project, including preparation and compilation.
"""

from __future__ import annotations

import argparse
import json
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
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


def first_ready_ms(project: Path, report: dict, started_ns: int, ended_ns: int) -> float:
    """Measure the runtime's ready marker, excluding the stop wait in --play-smoke."""
    runtime = report.get("runtime") or {}
    if (report.get("schema") != "saga.play-smoke.v1" or not report.get("ok")
            or not report.get("reachedRunning") or report.get("state") != "Completed"
            or runtime.get("status") != "Succeeded" or runtime.get("exitCode") != 0):
        raise ValueError("Play did not finish cleanly")
    # The project is a fresh copy with no Build directory. Never guess which
    # session was measured when there are missing or extra ready markers.
    markers = list((project / "Build/Editor/Play").glob("*/startup-ready-v1.json"))
    if len(markers) != 1:
        raise ValueError(f"expected one Play ready marker, found {len(markers)}")
    marker = markers[0]
    ready = json.loads(marker.read_bytes())
    if ready.get("status") != "Ready" or ready.get("playSessionId") != marker.parent.name:
        raise ValueError("ready marker did not match the Play session")
    stamp = marker.stat().st_mtime_ns
    if not started_ns < stamp <= ended_ns:
        raise ValueError("ready timestamp outside measurement interval")
    return (stamp - started_ns) / 1_000_000


def measure_play(tree: Path) -> dict[str, float]:
    from standalone_smoke import linux_peak_mb, windows_peak_mb

    editor = find_program(tree.resolve(), "Saga")
    if editor is None:
        raise ValueError("Saga executable missing")
    with tempfile.TemporaryDirectory(prefix="saga-play-") as tmp:
        work = Path(tmp)
        project = work / "Starter Arena"
        shutil.copytree(tree / "samples/StarterArena", project, ignore=shutil.ignore_patterns("Build"))
        report = work / "play.json"
        command = [str(editor), "--play-smoke", "--project", str(project / "StarterArena.sagaproj"),
                   "--play-report-out", str(report)]
        peak = None
        deadline = time.monotonic() + 900
        started_ns = time.time_ns()
        with subprocess.Popen(command, cwd=work, stdout=subprocess.DEVNULL) as child:
            try:
                while child.poll() is None:
                    if sys.platform.startswith("linux"):
                        sample = linux_peak_mb(child.pid)
                        if sample is not None:
                            peak = max(peak or 0, sample)
                    if time.monotonic() >= deadline:
                        raise TimeoutError("Play timed out")
                    time.sleep(0.05)
            finally:
                if child.poll() is None:
                    child.kill()
                    child.wait()
            if child.returncode:
                raise ValueError(f"Play exited with code {child.returncode}")
            if sys.platform == "win32":
                peak = windows_peak_mb(child)
        ended_ns = time.time_ns()
        metrics = {"play.first_ready_ms": first_ready_ms(
            project, json.loads(report.read_bytes()), started_ns, ended_ns)}
        # The editor and the game run in separate processes.
        if peak is not None:
            metrics["play.editor_peak_mib"] = peak
        return metrics


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--tree", type=Path, required=True, help="the unpacked package")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--runs", type=int, default=11)
    parser.add_argument("--play", action="store_true", help="measure one fresh StarterArena Play")
    args = parser.parse_args(argv)

    metrics = measure(args.archive, args.tree, args.runs)
    result = {"schemaVersion": 1, "unit": "MiB or ms", "metrics": metrics}
    if args.play:
        context = {"host": platform.system(), "machine": platform.machine(), "sample": "StarterArena",
                   "mode": "headless", "runs": 1, "status": "unavailable"}
        result["play"] = context
        try:
            version = json.loads((args.tree / "version.json").read_bytes())
            context["commit"] = version["gitCommit"]
            metrics.update(measure_play(args.tree))
            context["status"] = "measured"
        except (OSError, ValueError, KeyError, TypeError, AttributeError, subprocess.SubprocessError) as error:
            # The separate clean-machine Play tests still gate the package.
            print(f"Play measurement unavailable: {error}", file=sys.stderr)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    for name, value in metrics.items():
        print(f"{name}: {value:.2f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
