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
    def option(name):
        return mode[mode.index(name) + 1] if name in mode else ""
    def say(text):
        print(text, flush=True)
    tag = option("--net-output-tag")
    if tag:
        envelope["resultPath"] = envelope["resultPath"].replace(".json", f".{tag}.json")
    port = int(option("--net-server") or option("--net-join").rpartition(":")[2] or 0)
    hall = here / f"{port}.players"
    if "--net-server" in mode:
        say("Server is open for up to 8 players")
    elif "--net-join" in mode:
        if envelope.get("refusePlayer") == option("--player-name"):
            sys.exit(1)
        with hall.open("a") as file:
            file.write(option("--player-name") + "\\n")
        say("Joined the server as player 1.")
        say("This player now controls entity 4.")
    seen = set()
    frames = 0
    if "--smoke-interactions" in mode:
        frames = 240
        status, shutdown = "Succeeded", "Completed"
    elif "--crash" in mode:
        sys.exit(3)
    else:
        while not (here / envelope["stopPath"]).exists():
            frames += 1
            for name in hall.read_text().split() if "--net-server" in mode and hall.exists() else []:
                if name not in seen:
                    seen.add(name)
                    say(f"{name} joined as player {len(seen)}.")
            time.sleep(0.001)
        status, shutdown = "Succeeded", "GracefulStop"
    (here / envelope["resultPath"]).write_text(json.dumps({
        "status": status, "framesExecuted": frames, "shutdownClassification": shutdown,
        "interactionActionCount": 2}))
""")


class GameTest(unittest.TestCase):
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


class PlayTests(GameTest):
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


class MatchTests(GameTest):
    def match(self) -> dict:
        envelope_path = self.envelope_dir / "envelope.json"
        envelope_path.write_text(json.dumps(self.envelope), encoding="utf-8")
        return smoke.play_match(self.command, self.envelope, self.envelope_dir, self.root, self.root,
                                seconds=0.2, timeout=60)

    def test_a_match_runs_a_server_and_two_players_and_stops_them(self) -> None:
        match = self.match()
        self.assertIsNone(match["problem"])
        self.assertEqual(sorted(match["runs"]), ["player-1", "player-2", "server"])
        report = smoke.Report("Game")
        smoke.check_match(report, match)
        self.assertTrue(report.passed)
        self.assertEqual(len(report.checks), 2)

    def test_a_player_that_is_turned_away_fails_the_match(self) -> None:
        self.envelope["refusePlayer"] = "Grace"
        match = self.match()
        self.assertIn("player-2 ended", match["problem"])
        report = smoke.Report("Game")
        smoke.check_match(report, match)
        self.assertFalse(report.passed)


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

    def test_going_over_a_budget_warns_but_passes(self) -> None:
        report = smoke.Report("StarterArena")
        report.check("plays", True, "fine")
        report.budget("startup time", False, "31 s (budget 30 s)")
        self.assertTrue(report.passed)
        self.assertEqual([c["warning"] for c in report.to_json()["checks"]], [False, True])

    def test_a_long_log_keeps_the_error_before_the_usage_text(self) -> None:
        text = "Unknown argument: --lock\n" + "usage\n" * 100
        self.assertTrue(smoke.tail(text).startswith("Unknown argument: --lock"))
        self.assertLess(len(smoke.tail(text).splitlines()), 40)


if __name__ == "__main__":
    unittest.main()
