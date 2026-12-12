# SPDX-License-Identifier: MPL-2.0
"""Tests for standalone_smoke.py, using a stand-in game instead of SagaRuntime."""

from __future__ import annotations

import json
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import standalone_smoke as smoke  # noqa: E402

# Behaves like SagaRuntime --play-envelope: reports ready, runs, writes its result.
FAKE_GAME = textwrap.dedent("""
    import json, pathlib, sys, time
    envelope_path = pathlib.Path(sys.argv[1])
    envelope = json.loads(envelope_path.read_text())
    here = envelope_path.parent
    (here / envelope["startupReadyPath"]).write_text("{}")
    mode = sys.argv[2:]
    frames = 0
    if "--smoke-interactions" in mode:
        frames = 240
        status, shutdown = "Succeeded", "Completed"
    elif "--crash" in mode:
        sys.exit(3)
    else:
        while not (here / envelope["stopPath"]).exists():
            frames += 1
            time.sleep(0.001)
        status, shutdown = "Succeeded", "GracefulStop"
    (here / envelope["resultPath"]).write_text(json.dumps({
        "status": status, "framesExecuted": frames, "shutdownClassification": shutdown,
        "interactionActionCount": 2}))
""")


class PlayTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        game = self.root / "game.py"
        game.write_text(FAKE_GAME, encoding="utf-8")
        self.envelope_dir = self.root / "Project" / "Transport"
        self.envelope_dir.mkdir(parents=True)
        self.envelope = {"resultPath": "result.json", "startupReadyPath": "ready.json",
                         "stopPath": "stop.json", "playSessionId": "test",
                         "environment": {"SAGA_RUNTIME_PROFILE": "Client"}}
        envelope_path = self.envelope_dir / "envelope.json"
        envelope_path.write_text(json.dumps(self.envelope), encoding="utf-8")
        self.command = [sys.executable, str(game), str(envelope_path)]

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def play(self, extra: list[str], stop_after: float | None = None) -> dict:
        return smoke.play(self.command, extra, self.envelope, self.envelope_dir, self.root,
                          stop_after=stop_after, timeout=60)

    def test_smoke_run_reports_result_startup_and_memory(self) -> None:
        outcome = self.play(["--smoke-interactions"])
        self.assertEqual(outcome["exitCode"], 0)
        self.assertEqual(outcome["result"]["framesExecuted"], 240)
        self.assertIsNotNone(outcome["startupSeconds"])
        if sys.platform == "win32":
            self.assertGreater(outcome["peakMemoryMb"], 1)

    def test_free_play_stops_when_asked(self) -> None:
        outcome = self.play([], stop_after=0.3)
        self.assertEqual(outcome["result"]["shutdownClassification"], "GracefulStop")
        self.assertGreater(outcome["result"]["framesExecuted"], 0)
        self.assertTrue((self.envelope_dir / "stop.json").exists())

    def test_crash_leaves_no_result(self) -> None:
        outcome = self.play(["--crash"])
        self.assertEqual(outcome["exitCode"], 3)
        self.assertIsNone(outcome["result"])

    def test_stale_files_from_an_earlier_run_are_removed(self) -> None:
        (self.envelope_dir / "result.json").write_text('{"status": "Succeeded"}')
        outcome = self.play(["--crash"])
        self.assertIsNone(outcome["result"])


class LaunchAndReportTests(unittest.TestCase):
    def test_load_launch_reads_the_exports_own_command(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp)
            envelope = output / "Project" / "Transport" / "local-launch-envelope-v1.json"
            envelope.parent.mkdir(parents=True)
            envelope.write_text(json.dumps({"resultPath": "r.json"}), encoding="utf-8")
            (output / "StandaloneRun.saga.json").write_text(json.dumps({
                "executable": str(output / "bin" / "SagaRuntime"),
                "arguments": ["--play-envelope", str(envelope)]}), encoding="utf-8")
            command, loaded, directory = smoke.load_launch(output)
            self.assertEqual(command[1:], ["--play-envelope", str(envelope)])
            self.assertEqual(loaded["resultPath"], "r.json")
            self.assertEqual(directory, envelope.parent)

    def test_child_environment_drops_the_machines_dotnet(self) -> None:
        import os
        os.environ["DOTNET_ROOT"] = "/somewhere"
        try:
            env = smoke.child_environment({"environment": {"SAGA_PLAY_SESSION_ID": "x"}})
        finally:
            del os.environ["DOTNET_ROOT"]
        self.assertNotIn("DOTNET_ROOT", env)
        self.assertEqual(env["SAGA_PLAY_SESSION_ID"], "x")

    def test_report_fails_when_any_check_fails(self) -> None:
        report = smoke.Report("StarterArena")
        report.check("a", True, "fine")
        self.assertTrue(report.passed)
        report.check("b", False, "broken")
        self.assertFalse(report.passed)
        self.assertEqual([c["passed"] for c in report.to_json()["checks"]], [True, False])
        self.assertFalse(smoke.Report("empty").passed)


if __name__ == "__main__":
    unittest.main()
