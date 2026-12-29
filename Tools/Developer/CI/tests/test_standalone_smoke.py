# SPDX-License-Identifier: MPL-2.0
"""Tests for standalone_smoke.py, using a stand-in game instead of SagaRuntime."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import standalone_smoke as smoke  # noqa: E402

# Behaves like SagaRuntime --play-envelope: reports ready, runs, writes its result.
FAKE_GAME = textwrap.dedent("""
    import json, pathlib, sys, time
    envelope_path = pathlib.Path(sys.argv[1])
    envelope = json.loads(envelope_path.read_text())
    here = envelope_path.parent
    mode = sys.argv[2:]
    def option(name):
        return mode[mode.index(name) + 1] if name in mode else ""
    def say(text):
        print(text, flush=True)
    identity = {}
    if option("--export-run"):
        import tempfile
        folder = pathlib.Path(tempfile.gettempdir()) / ("Saga-export-" + option("--export-run"))
        envelope.update(startupReadyPath=str(folder / "ready.json"), resultPath=str(folder / "result.json"),
                        stopPath=str(folder / "stop.json"))
        identity = {"schemaVersion": 1, "playSessionId": envelope["playSessionId"],
                    "canonicalLaunchManifestHash": envelope["canonicalManifestHash"]}
    (here / envelope["startupReadyPath"]).write_text(json.dumps({**identity, "status": "Ready"}))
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
        **identity, "status": status, "framesExecuted": frames, "shutdownClassification": shutdown,
        "interactionActionCount": 2}))
""")


class CheckoutTests(unittest.TestCase):
    def test_windows_checkout_keeps_locked_input_bytes(self) -> None:
        root = Path(__file__).resolve().parents[4]
        if not (root / ".git").exists() or shutil.which("git") is None:
            self.skipTest("requires a Git checkout")

        def git(*args: str) -> bytes:
            return subprocess.check_output(["git", "-c", "core.autocrlf=true", *args], cwd=root)

        # Ask Git for checkout bytes without writing files or changing the user's config.
        for pattern in ("Samples/**/*.sagaproj", "Engine/Distribution/Packages/**/*.json"):
            paths = git("ls-files", "-z", "--", ":(glob)" + pattern).split(b"\0")
            self.assertTrue(any(paths), pattern)
            for raw in filter(None, paths):
                path = raw.decode("utf-8")
                with self.subTest(path=path):
                    expected = git("cat-file", "blob", ":" + path)
                    actual = git("cat-file", "--filters", "--path=" + path, ":" + path)
                    self.assertNotIn(b"\r\n", expected)
                    self.assertEqual(actual, expected)


class PackageTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = Path(folder.name)
        self.project = root / "StarterArena.sagaproj"
        self.project.write_bytes(b"{}\n")
        self.lock = root / "SagaPackage.lock"
        self.lock.write_bytes(b'{"schemaVersion":2,"packages":[{"artifacts":[{"kind":"managedReference"}]}]}\n')
        self.report = smoke.Report("StarterArena")
        self.args = argparse.Namespace(
            dotnet="dotnet", packager="sagapack.dll", engine_root=root, runtime_bridge=root / "bridge.dll")

        bridge = b"shipped assembly"
        self.args.runtime_bridge.write_bytes(bridge)
        output = root / "Build/Packages"
        (output / "manifests").mkdir(parents=True)
        (output / "manifests/current.json").write_text(
            '{"generationManifestPath":"generations/one/generation.json"}', encoding="utf-8")
        generation = output / "generations/one"
        generation.mkdir(parents=True)
        self.copy = generation / "bridge.dll"
        self.copy.write_bytes(bridge)
        (generation / "csharp_references_v1.json").write_text(json.dumps({"references": [{
            "resolvedAssemblyHash": "sha256:" + hashlib.sha256(bridge).hexdigest(),
            "resolvedAssemblyLogicalPath": self.copy.name,
        }]}), encoding="utf-8")

    def test_refresh_rejects_a_different_bridge_in_the_selected_generation(self) -> None:
        self.copy.write_bytes(b"other assembly")
        with patch.object(smoke, "run_tool", return_value=subprocess.CompletedProcess([], 0)):
            self.assertFalse(smoke.select_packages(self.report, self.args, self.project))
        self.assertIn("differs from the shipped assembly", self.report.checks[-1].detail)

    def test_refresh_accepts_an_unchanged_lock(self) -> None:
        with patch.object(smoke, "run_tool", return_value=subprocess.CompletedProcess([], 0)):
            self.assertTrue(smoke.select_packages(self.report, self.args, self.project))
        self.assertTrue(self.report.passed)

    def test_refresh_rejects_line_ending_only_changes(self) -> None:
        def rewrite(*args, **kwargs):
            self.lock.write_bytes(self.lock.read_bytes().replace(b"\n", b"\r\n"))
            return subprocess.CompletedProcess([], 0)

        with patch.object(smoke, "run_tool", side_effect=rewrite):
            self.assertFalse(smoke.select_packages(self.report, self.args, self.project))
        self.assertIn("changed the tracked SagaPackage.lock", self.report.checks[-1].detail)

    def test_missing_lock_is_reported_before_invoking_the_packager(self) -> None:
        self.lock.unlink()
        with patch.object(smoke, "run_tool") as tool:
            self.assertFalse(smoke.select_packages(self.report, self.args, self.project))
        tool.assert_not_called()
        self.assertIn("before refresh", self.report.checks[-1].detail)

    def test_disappearing_lock_is_reported_after_refresh(self) -> None:
        def remove(*args, **kwargs):
            self.lock.unlink()
            return subprocess.CompletedProcess([], 0)

        with patch.object(smoke, "run_tool", side_effect=remove):
            self.assertFalse(smoke.select_packages(self.report, self.args, self.project))
        self.assertIn("after refresh", self.report.to_json()["checks"][-1]["detail"])

    def test_failed_refresh_keeps_the_packager_diagnostic(self) -> None:
        failure = subprocess.CompletedProcess([], 1, stdout="", stderr="Package.Lock.GraphMismatch")
        with patch.object(smoke, "run_tool", return_value=failure):
            self.assertFalse(smoke.select_packages(self.report, self.args, self.project))
        self.assertIn("Package.Lock.GraphMismatch", self.report.checks[-1].detail)


class GameTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        game = self.root / "game.py"
        game.write_text(FAKE_GAME, encoding="utf-8")
        self.envelope_dir = self.root / "Project" / "Transport"
        self.envelope_dir.mkdir(parents=True)
        self.envelope = {"resultPath": "result.json", "startupReadyPath": "ready.json",
                         "stopPath": "stop.json", "playSessionId": "test", "canonicalManifestHash": "sample",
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

    def test_editor_run_leaves_player_reports_and_existing_stop_untouched(self) -> None:
        for name in ("ready.json", "stop.json", "result.json"):
            (self.envelope_dir / name).write_bytes(b"previous play")
        self.assertTrue(smoke.check_export_run(smoke.Report("test"), self.command, self.envelope,
                                              self.envelope_dir, self.root))
        for name in ("ready.json", "stop.json", "result.json"):
            self.assertEqual((self.envelope_dir / name).read_bytes(), b"previous play")

    def test_editor_run_rejects_a_different_build_identity(self) -> None:
        wrong = dict(self.envelope, canonicalManifestHash="other")
        self.assertFalse(smoke.check_export_run(smoke.Report("test"), self.command, wrong,
                                               self.envelope_dir, self.root))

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


class ContentTests(unittest.TestCase):
    def test_checks_every_object_and_the_index_independently(self):
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / "Content.pak"
            blobs = sorted((hashlib.sha256(b).hexdigest(), b) for b in [b"scene", b"mesh"])
            index = b"GCPACK01" + len(blobs).to_bytes(8, "little")
            index += b"".join(h.encode() + len(b).to_bytes(8, "little") for h, b in blobs)
            expected = "sha256:" + hashlib.sha256(index).hexdigest()
            names = {h + ".json" for h, _ in blobs}
            pack = index + b"".join(b for _, b in blobs)
            file.write_bytes(pack)
            self.assertTrue(smoke.verify_content_pack(file, expected, names))
            self.assertFalse(smoke.verify_content_pack(file, expected, {"wrong.json"}))
            self.assertFalse(smoke.verify_content_pack(file, "wrong", names))
            for damaged in [pack[:15], pack[:-1], pack + b"x", pack[:-1] + b"x",
                            b"GCPACK01" + b"\xff" * 8, pack[:16] + b"x" + pack[17:]]:
                file.write_bytes(damaged)
                self.assertFalse(smoke.verify_content_pack(file, expected, names))

    def test_packed_game_requires_virtual_objects_only(self):
        with tempfile.TemporaryDirectory() as folder:
            data = Path(folder)
            session = data / "Project/Build/Editor/Play/demo"
            transport = session / "Transport"
            transport.mkdir(parents=True)
            (data / "StandaloneRun.saga.json").write_text('{"packContent":true,"exportMode":"Release"}')
            digest = hashlib.sha256(b"scene").hexdigest()
            index = b"GCPACK01" + (1).to_bytes(8, "little") + digest.encode() + (5).to_bytes(8, "little")
            (data / "Project/Content.pak").write_bytes(index + b"scene")
            envelope = {"workingDirectory": "..", "contentIndexHash": "sha256:" + hashlib.sha256(index).hexdigest(),
                        "artifacts": {"scene": f"../Content/objects/{digest}.json"}}
            report = smoke.Report("Game")
            self.assertTrue(smoke.check_content(report, data, envelope, transport))
            self.assertEqual(report.metrics["packBytes"], len(index) + 5)
            (session / "Content/objects").mkdir(parents=True)
            self.assertFalse(smoke.check_content(report, data, envelope, transport))

    def test_loose_profile_requires_all_objects_and_no_pack(self):
        with tempfile.TemporaryDirectory() as folder:
            data = Path(folder)
            session = data / "Project/Build/Editor/Play/demo"
            transport = session / "Transport"
            transport.mkdir(parents=True)
            (data / "StandaloneRun.saga.json").write_text('{"packContent":false,"exportMode":"Development"}')
            envelope = {"workingDirectory": "..", "artifacts": {
                "content.current": "../Content/manifests/current.json",
                "scene": "../Content/objects/demo.json"}}
            for value in envelope["artifacts"].values():
                path = transport / value
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("{}")
            report = smoke.Report("Game")
            self.assertTrue(smoke.check_content(report, data, envelope, transport))
            (data / "Project/Content.pak").touch()
            self.assertFalse(smoke.check_content(report, data, envelope, transport))
            (data / "Project/Content.pak").unlink()
            (session / "Content/objects/demo.json").unlink()
            self.assertFalse(smoke.check_content(report, data, envelope, transport))


class LaunchAndReportTests(unittest.TestCase):
    @unittest.skipUnless(sys.platform == "win32", "Windows version resources")
    def test_version_info_uses_the_binaries_translation_table(self) -> None:
        fields = smoke.windows_version_fields(Path(sys.executable))
        self.assertIn("ProductName", fields)
        self.assertTrue(fields.get("FileVersion"))

    def test_moved_game_resolves_run_paths_against_data(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "Export"
            data = root / "Data"
            relative = "Project/Transport/local-launch-envelope-v1.json"
            (data / relative).parent.mkdir(parents=True)
            (data / relative).write_text("{}", encoding="utf-8")
            (data / "StandaloneRun.saga.json").write_text(json.dumps({
                "executable": "bin/SagaRuntime.exe",
                "arguments": ["--play-envelope", relative]}), encoding="utf-8")
            moved = root.rename(Path(tmp) / "My game 12")
            command, _, directory = smoke.load_launch(moved)
            self.assertEqual(command, [str(moved / "Data/bin/SagaRuntime.exe"),
                                       "--play-envelope", str(moved / "Data" / relative)])
            self.assertEqual(directory, moved / "Data/Project/Transport")

    def test_development_requires_verified_adjacent_symbols_after_a_move(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            data = Path(tmp) / "Game (Dev)/Data"
            (data / "runtime/dotnet").mkdir(parents=True)
            diagnostics = data / "Project/Diagnostics"
            diagnostics.mkdir(parents=True)
            dll = data / "Project/Build/game.dll"
            dll.parent.mkdir()
            dll.write_bytes(b"assembly")
            pdb = dll.with_suffix(".pdb")
            pdb.write_bytes(b"BSJB-test")
            (data / "StandaloneRun.saga.json").write_text(json.dumps({
                "exportMode": "Development", "scriptBackend": "Managed"}), encoding="utf-8")
            (diagnostics / "build.json").write_text(json.dumps({
                "exportMode": "Development", "symbols": "../Build/game.pdb",
                "symbolsHash": "sha256:" + hashlib.sha256(pdb.read_bytes()).hexdigest(),
                "scriptAssemblyHash": "sha256:" + hashlib.sha256(dll.read_bytes()).hexdigest()}), encoding="utf-8")
            moved = data.parent.rename(Path(tmp) / "Moved") / "Data"
            envelope = {"artifacts": {"scripts.assembly": "game.dll"},
                        "resultPath": "../Diagnostics/runtime-result-v1.json"}

            def check(mode):
                return smoke.check_export_profile(smoke.Report("Game"), moved, envelope,
                                                  moved / "Project/Build", mode)

            self.assertTrue(check("Development"))
            self.assertFalse(check("Release"))
            symbols = moved / "Project/Build/game.pdb"
            symbols.write_bytes(b"BSJB-modified")
            self.assertFalse(check("Development"))
            symbols.unlink()
            self.assertFalse(check("Development"))

    def test_game_only_rejects_leftover_host_and_join_tools(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            data = Path(tmp)
            (data / "StandaloneRun.saga.json").write_text('{"distribution":"GameOnly"}', encoding="utf-8")
            self.assertTrue(smoke.check_distribution(smoke.Report("Game"), data, data, False))
            for name in ("join", "Join.exe", "Join.cmd", "server-launch-v1.json", "Server"):
                other = data / name
                other.touch()
                self.assertFalse(smoke.check_distribution(smoke.Report("Game"), data, data, False))
                other.unlink()

    def test_multiplayer_uses_shipped_launchers_and_separate_stop_path(self) -> None:
        for platform in ("win32", "linux"):
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as tmp, patch.object(
                    smoke.sys, "platform", platform):
                data = Path(tmp) / "Moved Game"
                (data / "Server").mkdir(parents=True)
                (data / "StandaloneRun.saga.json").write_text('{"distribution":"GameAndServer"}', encoding="utf-8")
                for path in smoke.multiplayer_tools(data):
                    path.touch()
                server = data / "server-launch-v1.json"
                server.write_text('{"stopPath":"../stop-server-v1.json"}', encoding="utf-8")
                settings = data / "Server/server-settings.txt"
                settings.write_text("port=27015\nopen-port=no\nmax-players=8\n", encoding="utf-8")
                self.assertTrue(smoke.check_distribution(smoke.Report("Game"), data, data, True))
                commands = smoke.multiplayer_commands(data, 29100)
                self.assertIn("port=29100", settings.read_text(encoding="utf-8").splitlines())
                host, join, _ = smoke.multiplayer_tools(data)
                self.assertEqual(commands["server"][0], str(host))
                self.assertEqual(commands["player-1"][0], str(join))
                self.assertIn("127.0.0.1:29100", commands["player-2"])
                server.write_text('{"stopPath":"../stop-request-v1.json"}', encoding="utf-8")
                self.assertFalse(smoke.check_distribution(smoke.Report("Game"), data, data, True))

    def test_release_rejects_debug_symbols_in_project(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            data = Path(tmp)
            project = data / "Project"
            project.mkdir()
            (data / "StandaloneRun.saga.json").write_text(json.dumps({
                "exportMode": "Release", "scriptBackend": "NativeAOT"}), encoding="utf-8")
            self.assertTrue(smoke.check_export_profile(smoke.Report("Game"), data, {}, project, None))
            (project / "game.pdb").touch()
            self.assertFalse(smoke.check_export_profile(smoke.Report("Game"), data, {}, project, "Release"))

    def test_windows_layout_requires_gui_subsystem_and_clean_root(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "Data").mkdir()
            exe = root / "My game 12.exe"
            image = bytearray(256)
            image[:2] = b"MZ"
            image[60] = 96
            image[96:100] = b"PE\0\0"
            image[188] = 3
            exe.write_bytes(image)
            self.assertIsNone(smoke.windows_launcher(root))
            image[188] = 2
            exe.write_bytes(image)
            self.assertEqual(smoke.windows_launcher(root), exe)
            (root / "Play.cmd").touch()
            self.assertIsNone(smoke.windows_launcher(root))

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
