# SPDX-License-Identifier: MPL-2.0

from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest


MODULE_PATH = Path(__file__).resolve().parents[1] / "render_test_status.py"
SPEC = importlib.util.spec_from_file_location("render_test_status", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
status = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = status
SPEC.loader.exec_module(status)


def summary(platform: str, passed: int, failed: int) -> dict:
    return {
        "platform": platform, "programs": 2, "programsPassed": 2 - bool(failed),
        "programsFailed": int(bool(failed)), "programsSkipped": 0,
        "casesPassed": passed, "casesFailed": failed,
        "areas": {"networking": {"programs": 1, "failed": 0, "cases": passed - 10},
                  "replication": {"programs": 1, "failed": int(bool(failed)), "cases": 10}},
        "failed": [{"program": "ReplicationModuleTests", "area": "replication",
                    "cases": ["DeltaWireFuzzTests.<Round>Trip"]}] if failed else [],
    }


class RenderTestStatusTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def add_run(self, run_id: int, date: str, windows: dict, godot: dict | None = None) -> None:
        folder = self.root / str(run_id)
        (folder / "windows").mkdir(parents=True)
        (folder / "run.json").write_text(json.dumps({
            "id": run_id, "createdAt": f"{date}T00:10:00Z", "event": "schedule",
            "conclusion": "success", "sha": "abcdef123456", "url": "https://example.invalid/run"}))
        (folder / "windows" / "windows-summary.json").write_text(json.dumps(windows))
        if godot:
            (folder / "windows" / "godot-comparison").mkdir()
            (folder / "windows" / "godot-comparison" / "results.json").write_text(json.dumps(godot))

    def test_no_runs_renders_a_waiting_page(self) -> None:
        page = status.render(status.load_runs(self.root / "missing"))
        self.assertIn("No results yet", page)

    def test_latest_run_trend_failures_and_godot(self) -> None:
        self.add_run(1, "2026-12-06", summary("Windows", 100, 2))
        godot = {"meta": {"godot": "4.8-stable", "repeats": 5},
                 "results": [{"engine": "Godot", "variant": "C#", "objects": 1000,
                              "msPerFrame": 0.66, "nsPerObject": 656.1}]}
        self.add_run(2, "2026-12-13", summary("Windows", 120, 1), godot)
        runs = status.load_runs(self.root)
        self.assertEqual([run.id for run in runs], ["1", "2"])
        page = status.render(runs)
        self.assertIn("120", page)
        self.assertIn("Recent runs", page)
        self.assertIn("<svg", page)
        self.assertIn("4.8-stable", page)
        # Test names are escaped, never injected as markup.
        self.assertIn("DeltaWireFuzzTests.&lt;Round&gt;Trip", page)
        self.assertNotIn("<Round>", page)

    def test_determinism_card_shows_the_latest_comparison(self) -> None:
        self.add_run(3, "2026-12-20", summary("Windows", 120, 0))
        (self.root / "3" / "determinism").mkdir()
        (self.root / "3" / "determinism" / "result.json").write_text(json.dumps({
            "platforms": ["Windows", "Linux"], "identical": False,
            "scenarios": [{"name": "authoritative-movement", "ticks": 2400, "status": "different",
                           "firstTick": 17, "detail": "Windows and Linux disagree from tick 17"}]}))
        page = status.render(status.load_runs(self.root))
        self.assertIn("Determinism", page)
        self.assertIn("Windows and Linux disagree", page)
        self.assertIn("from tick 17", page)

    def test_export_card_shows_numbers_and_failures(self) -> None:
        self.add_run(4, "2026-12-27", summary("Windows", 120, 0))
        reports = self.root / "4" / "windows" / "export-smoke"
        reports.mkdir()
        (reports / "StarterArena.json").write_text(json.dumps({
            "sample": "StarterArena", "passed": False,
            "metrics": {"exportSizeMb": 512.3,
                        "play": {"startupSeconds": 2.5, "frames": 410, "peakMemoryMb": 380.0}},
            "checks": [{"name": "peak memory", "passed": False, "detail": "3000 MiB (budget 2048 MiB)"}]}))
        page = status.render(status.load_runs(self.root))
        self.assertIn("Exported game", page)
        self.assertIn("StarterArena has problems", page)
        self.assertIn("410", page)
        self.assertIn("3000 MiB (budget 2048 MiB)", page)


if __name__ == "__main__":
    unittest.main()
