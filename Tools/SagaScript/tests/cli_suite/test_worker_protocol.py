# SPDX-License-Identifier: MPL-2.0
from __future__ import annotations

from .support.environment import *
from .support.blocks import *
from .support.worker import *

ARENA_UPDATE_GUARD = "if (!initialized || !float.IsFinite(deltaTime) || deltaTime < 0) return;"

def test_project_forms_analyze_compile_and_project_blocks() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        analyze = root / "analyze"
        compile_manifests = root / "compile-manifests"
        compile_artifacts = root / "compile-artifacts"
        blocks = root / "blocks"

        assert run_cli("analyze", "--project", str(project / "StarterArena.sagaproj"), "--out", str(analyze)).returncode == 0
        compile_result = run_cli(
            "compile",
            "--project",
            str(project / "StarterArena.sagaproj"),
            "--out",
            str(compile_manifests),
            "--artifacts-out",
            str(compile_artifacts),
        )
        assert compile_result.returncode == 0, compile_result.stderr + compile_result.stdout
        assert list(compile_artifacts.glob("*.scripts.dll"))
        assert run_cli("project-blocks", "--project", str(project / "StarterArena.sagaproj"), "--out", str(blocks)).returncode == 0
        assert (analyze / "analysis_report.json").exists()
        assert (blocks / "visual_blocks_projection_v1.json").exists()
        analysis = json.loads((analyze / "analysis_report.json").read_text(encoding="utf-8"))
        assert analysis["behaviors"][0]["behaviorId"] == "StarterArena.DoorController"
        projection = json.loads((blocks / "visual_blocks_projection_v1.json").read_text(encoding="utf-8"))
        assert any(item["blockKind"] == "ScriptClassBlock" for item in projection["blocks"])

def test_project_worker_is_deterministic_across_clean_roots() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        first_project = root / "first" / "StarterArena"
        second_project = root / "second" / "StarterArena"
        shutil.copytree(STARTER_ROOT, first_project)
        shutil.copytree(STARTER_ROOT, second_project)
        first_output = root / "first-output"
        second_output = root / "second-output"
        first = prepare_worker_request(root / "first-work", first_project, first_output, "deterministic-worker")
        second = prepare_worker_request(root / "second-work", second_project, second_output, "deterministic-worker")

        first_result = run_cli("worker", "--request", str(first[0]), "--result", str(first[1]), "--progress", str(first[2]))
        second_result = run_cli("worker", "--request", str(second[0]), "--result", str(second[1]), "--progress", str(second[2]))

        assert first_result.returncode == 0, first_result.stderr + first_result.stdout
        assert second_result.returncode == 0, second_result.stderr + second_result.stdout
        first_manifest, first_artifacts = read_current_artifacts(first_output)
        second_manifest, second_artifacts = read_current_artifacts(second_output)
        assert (first_output / "manifests" / "current.json").read_bytes() == (
            second_output / "manifests" / "current.json"
        ).read_bytes()
        assert first_artifacts == second_artifacts
        dev_output = root / "dev-output"
        dev = prepare_worker_request(root / "dev-work", first_project, dev_output, "deterministic-worker")
        request = json.loads(dev[0].read_text(encoding="utf-8"))
        request["development"] = True
        dev[0].write_text(json.dumps(request), encoding="utf-8")
        result = run_cli("worker", "--request", str(dev[0]), "--result", str(dev[1]), "--progress", str(dev[2]))
        assert result.returncode == 0, result.stderr + result.stdout
        _, debug = read_current_artifacts(dev_output)
        assert set(debug) == set(first_artifacts) | {"scripts.symbols"}
        assert debug["scripts.symbols"].startswith(b"BSJB")
        assert str(root).encode("utf-8") not in debug["scripts.symbols"]
        assert debug["scripts.assembly"] != first_artifacts["scripts.assembly"]
        assert set(first_artifacts) == {
            "behavior.artifacts",
            "api.operations",
            "behavior.modules",
            "scripts.assembly",
            "scripts.assembly-manifest",
            "scripts.behaviors",
            "scripts.block-projection",
            "scripts.capabilities",
            "scripts.named-actions",
            "scripts.runtime-config",
            "scripts.source-map",
        }
        assert first_manifest["sourceRevision"] == "revision-1"
        behavior = json.loads(first_artifacts["scripts.behaviors"])
        assert behavior["schemaVersion"] == 4
        assert behavior["behaviors"][0]["behaviorId"] == "behavior://project/starter-arena.door-controller"
        assert behavior["behaviors"][0]["behaviorModuleId"] == "behavior://project/starter-arena.door-controller"
        assert behavior["behaviors"][0]["sourceSymbolId"] == "StarterArena.DoorController"
        modules = json.loads(first_artifacts["behavior.modules"])
        assert modules["modules"][0]["behaviorModuleId"] == "behavior://project/starter-arena.door-controller"
        assert modules["modules"][0]["sourceIdentity"]["sourceSymbolId"] == "StarterArena.DoorController"
        assert modules["modules"][0]["ownership"] == {
            "kind": "project", "ownerId": modules["projectId"]}
        generic_artifacts = json.loads(first_artifacts["behavior.artifacts"])
        assert generic_artifacts["artifacts"][0]["language"] == "csharp"
        assert generic_artifacts["artifacts"][0]["artifactId"].startswith("artifact://sha256/")
        operation_catalog = json.loads(first_artifacts["api.operations"])
        assert [item["operationId"] for item in operation_catalog["operations"]] == [
            "com.saga.gameplay.foundation/gameplay.highlevel/GameObject.TryGetPosition",
            "com.saga.gameplay.foundation/gameplay.highlevel/GameObject.TrySetPosition",
        ]
        get_position, set_position = operation_catalog["operations"]
        assert get_position["apiId"] == "com.saga.gameplay.foundation/gameplay.highlevel"
        assert get_position["effect"] == "ReadAuthoritativeState"
        assert set_position["effect"] == "WriteAuthoritativeState"
        assert get_position["requiredCapabilities"] == ["World.Transform.ReadWrite"]
        assert get_position["runtimeBinding"] == "Entity.GetPosition"
        assert set_position["runtimeBinding"] == "Entity.SetPosition"
        assert get_position["csharp"] is True and get_position["blocks"] is True
        assert [item["name"] for item in behavior["behaviors"][0]["lifecycleMethods"]] == ["OnStart", "OnUpdate"]
        assert behavior["behaviors"][0]["stateAccesses"] == [{
            "operation": "SetBool", "valueType": "Bool", "key": "door.target-open"}]
        actions = json.loads(first_artifacts["scripts.named-actions"])
        assert actions["actions"][0]["actionId"] == "Interact"
        projection = json.loads(first_artifacts["scripts.block-projection"])
        assert projection["filteredApiPolicy"] == "ExcludeRawAndInternal"
        assert "NativeBridge" not in json.dumps(projection)
        assert projection["opaqueRegions"][0]["classification"] == "OpaqueCSharp"
        assert projection["roots"][0]["displayName"] == "WHEN Interact"
        assert projection["roots"][0]["children"][0]["displayName"] == "set boolean state"
        assert projection["roots"][0]["children"][0]["stateKey"] == "door.target-open"
        starter_fields = {item["name"]: item for item in projection["editableFields"]}
        assert set(starter_fields) == {"ClosedHeight", "OpenHeight", "Speed", "TargetOpenState"}
        assert starter_fields["Speed"]["fieldId"] == \
            "field://StarterArena.DoorController/Speed/initializer"
        assert starter_fields["TargetOpenState"]["valueType"] == "String"
        assert starter_fields["TargetOpenState"]["editValue"] == "door.target-open"
        assert projection["packageGenerationId"] == first_manifest["packageGenerationId"]
        assert projection["diagnostics"] == []

def test_replay_worker_declares_ghost_and_rejects_dynamic_targets() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        script = project / "Scripts/ArenaRushGameMode.cs"
        source = script.read_text(encoding="utf-8")
        anchor = ARENA_UPDATE_GUARD
        assert anchor in source
        for name, target in (("static", '"Ghost"'), ("dynamic", "deltaTime.ToString()")):
            call = ("if (!Replay.HasRecording) Replay.StartRecording(); "
                    "if (Replay.IsRecording && Replay.Duration >= 2) "
                    "{ Replay.StopRecording(); Replay.Play(" + target + "); }")
            script.write_text(source.replace(anchor, anchor + "\n        " + call), encoding="utf-8")
            output = root / name
            request, result, progress, _ = prepare_worker_request(root / "work", project, output, name)
            worker = run_cli("worker", "--request", str(request), "--result", str(result),
                             "--progress", str(progress))
            report = json.loads(result.read_text(encoding="utf-8"))
            if name == "dynamic":
                assert worker.returncode != 0
                assert "Script.Worker.EntityIdNotConstant" in [d["code"] for d in report["diagnostics"]]
                continue
            assert worker.returncode == 0, report["diagnostics"]
            _, artifacts = read_current_artifacts(output)
            behaviors = json.loads(artifacts["scripts.behaviors"])["behaviors"]
            replay = next(item for item in behaviors if "Ghost" in item["entityIds"])
            assert {"Gameplay.World.FindEntity", "World.Transform.ReadWrite",
                    "World.Appearance.ReadWrite"} <= set(replay["capabilities"])


def test_world_find_accepts_an_instance_setting_but_not_computed_ids() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        script = project / "Scripts" / "Teleporter.cs"
        for name, call in (("setting", "Find(Destination)"), ("ordinary", "Find(other)"),
                           ("computed", 'Find(Destination + "2")'), ("clone", "Clone(Destination)")):
            script.write_text("""using SagaEngine.Scripting;
public sealed class Teleporter : SagaBehavior
{
    [SagaSetting] public string Destination = "teleport-exit";
    public string other = "other";
    public override void OnStart() => World.""" + call + ";\n}\n", encoding="utf-8")
            output = root / name
            request, result, progress, _ = prepare_worker_request(root / "work", project, output, name)
            worker = run_cli("worker", "--request", str(request), "--result", str(result),
                             "--progress", str(progress))
            report = json.loads(result.read_text(encoding="utf-8"))
            if name != "setting":
                assert worker.returncode != 0, name
                found = [d for d in report["diagnostics"] if d["code"] == "Script.Worker.EntityIdNotConstant"]
                assert found, name
                # The problem points at the call's line and says how to fix it.
                assert found[0]["path"] == "Scripts/Teleporter.cs", found
                assert found[0]["line"] == 6 and found[0]["column"] > 0, found
                assert "in quotes" in found[0]["message"], found
                continue
            assert worker.returncode == 0, report["diagnostics"]
            _, artifacts = read_current_artifacts(output)
            types = json.loads(artifacts["scripts.behaviors"])["behaviors"]
            portal = next(item for item in types if item["declaringType"] == "Teleporter")
            assert portal["entityIds"] == []
            assert portal["configurationAccesses"] == [
                {"key": "Destination", "operation": "GetString", "valueType": "String"}]
            assert portal["capabilities"] == [
                "Gameplay.Configuration.Read", "Gameplay.State.ReadWrite", "Gameplay.World.FindEntity"]


def test_play_sound_block_needs_the_sound_capability() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "Teleporter.cs").write_text("""using SagaEngine.Scripting;
public sealed class Teleporter : SagaBehavior
{
    public override void OnStart() => PlaySound("saga.coin");
}
""", encoding="utf-8")
        output = root / "out"
        request, result, progress, _ = prepare_worker_request(root / "work", project, output, "sound")
        worker = run_cli("worker", "--request", str(request), "--result", str(result),
                         "--progress", str(progress))
        report = json.loads(result.read_text(encoding="utf-8"))
        assert worker.returncode == 0, report["diagnostics"]
        _, artifacts = read_current_artifacts(output)
        behaviors = json.loads(artifacts["scripts.behaviors"])["behaviors"]
        sound = next(item for item in behaviors if item["declaringType"] == "Teleporter")
        assert "World.Audio.Play" in sound["capabilities"], sound["capabilities"]


def test_screen_keys_use_typed_state_and_reject_dynamic_targets() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        script = project / "Scripts/ArenaRushGameMode.cs"
        source = script.read_text(encoding="utf-8")
        anchor = ARENA_UPDATE_GUARD
        assert anchor in source
        for name, call in (
            ("typed", 'Context.Screen.Flag(value: true, key: "ui.ready");'),
            ("dynamic", 'Screen.Text(value: "Ready", key: deltaTime.ToString());'),
        ):
            script.write_text(source.replace(anchor, anchor + "\n        " + call), encoding="utf-8")
            output = root / name
            request, result, progress, _ = prepare_worker_request(
                root / "work", project, output, name)
            worker = run_cli("worker", "--request", str(request), "--result", str(result),
                             "--progress", str(progress))
            if name == "dynamic":
                assert worker.returncode != 0
                report = json.loads(result.read_text(encoding="utf-8"))
                assert "Script.Worker.StateKeyNotConstant" in [d["code"] for d in report["diagnostics"]]
                assert not (output / "manifests/current.json").exists()
                continue
            assert worker.returncode == 0, worker.stderr + worker.stdout
            _, artifacts = read_current_artifacts(output)
            behaviors = json.loads(artifacts["scripts.behaviors"])["behaviors"]
            game = next(b for b in behaviors if "Gameplay.Input.Context" in b["capabilities"])
            writes = {(a["key"], a["operation"], a["valueType"]) for a in game["stateAccesses"]}
            assert {
                ("ui.ready", "SetBool", "Bool"),
                ("challenge.phase", "SetString", "String"),
                ("challenge.score", "SetInt32", "Int32"),
                ("challenge.remaining-seconds", "SetDouble", "Double"),
                ("challenge.energy", "SetDouble", "Double"),
            } <= writes


def test_the_ui_package_screen_declares_the_keys_it_writes() -> None:
    """Ui.ShowHere writes every key of the UI package's screen, and Screens writes the keys it names."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "UiScreen.cs").write_text(
            """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace ArenaRush;
public sealed class UiScreen : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        Ui.ShowHere("Jump");
        Screens.Show("hud.shown");
        Screens.Fill("hud.energy", 40);
    }
}
""", encoding="utf-8")
        manifest_path = project / "ArenaRush.sagaproj"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        manifest["dependencies"].append({
            "modules": ["ui.highlevel", "ui.lowlevel"], "packageId": "com.saga.ui", "version": "0.0.11"})
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        output = root / "output"
        request, result, progress, _ = prepare_worker_request(root / "work", project, output, "ui-screen")
        worker = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))
        assert worker.returncode == 0, worker.stderr + worker.stdout
        _, artifacts = read_current_artifacts(output)
        behaviors = json.loads(artifacts["scripts.behaviors"])["behaviors"]
        screen = next(b for b in behaviors if b["sourceSymbolId"] == "ArenaRush.UiScreen")
        writes = {(a["key"], a["operation"], a["valueType"]) for a in screen["stateAccesses"]}
        assert {
            ("saga.ui", "SetString", "String"),
            ("saga.ui.title.white.normal", "SetString", "String"),
            ("saga.ui.bottom-right.black.large", "SetString", "String"),
            ("saga.ui.countdown", "SetString", "String"),
            ("saga.ui.talk.text", "SetString", "String"),
            ("saga.ui.bar-3.name", "SetString", "String"),
            ("saga.ui.bar-1.green", "SetDouble", "Double"),
            ("saga.ui.button-4", "SetString", "String"),
            ("hud.shown", "SetString", "String"),
            ("hud.energy", "SetDouble", "Double"),
        } <= writes
        assert len([key for key, _, _ in writes if key.startswith("saga.ui.")]) == 108 + 6 + 3 * 9 + 4


def test_worker_grants_profile_management_to_the_settings_caller() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        script = project / "Scripts/ArenaRushGameMode.cs"
        source = script.read_text(encoding="utf-8")
        anchor = ARENA_UPDATE_GUARD
        assert anchor in source
        script.write_text(source.replace(anchor, anchor + """
        var name = Context.Input.ActiveProfile();
        Context.Input.SelectProfile(name);
        Context.Input.Rebind("Move", "Keyboard", "W", "Z");
        Context.Input.GetBinding("Move", "Keyboard", "W");
        Context.Input.BeginRebind("Move", "Keyboard", "W");
        Context.Input.RebindStatus();
        Context.Input.CancelRebind();
        Context.Input.ResetBinding("Move", "Keyboard", "W");
        Context.Input.ResetProfile();"""), encoding="utf-8")
        output = root / "output"
        request, result, progress, _ = prepare_worker_request(
            root / "work", project, output, "arena-rush-worker"
        )
        worker = run_cli(
            "worker", "--request", str(request), "--result", str(result),
            "--progress", str(progress),
        )
        assert worker.returncode == 0, worker.stderr + worker.stdout
        _, artifacts = read_current_artifacts(output)
        behaviors = json.loads(artifacts["scripts.behaviors"])["behaviors"]
        managers = [b for b in behaviors if "Gameplay.Input.Rebind" in b["capabilities"]]
        assert len(managers) == 1
        assert "Gameplay.Input.Context" in managers[0]["capabilities"]
        assert not any(a["operation"] == "Rebind" for a in managers[0]["inputAccesses"])


def test_arena_rush_worker_aggregates_contract_only_surfaces() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        output = root / "output"
        request, result, progress, _ = prepare_worker_request(
            root / "work", project, output, "arena-rush-worker"
        )
        worker = run_cli(
            "worker", "--request", str(request), "--result", str(result),
            "--progress", str(progress),
        )
        assert worker.returncode == 0, worker.stderr + worker.stdout
        _, artifacts = read_current_artifacts(output)
        behaviors = json.loads(artifacts["scripts.behaviors"])["behaviors"]
        game = next(item for item in behaviors if "Gameplay.Input.Context" in item["capabilities"])
        assert "Gameplay.Input.Read" in game["capabilities"]
        assert {"operation": "GetVector", "valueType": "Vector2", "key": "Move"} in game["inputAccesses"]
        assert {"operation": "Pressed", "valueType": "Bool", "key": "Dash"} in game["inputAccesses"]
        assert {"operation": "Held", "valueType": "Bool", "key": "Sprint"} in game["inputAccesses"]
        assert {(access["operation"], access["key"]) for access in game["inputAccesses"]
                if access["operation"].endswith("Context")} == {
            (operation, key) for operation in ("PushContext", "PopContext")
            for key in ("Menu", "Pause", "Results")}
        assert not any(access["key"] == "Resume" for access in game["inputAccesses"])
        projection = json.loads(artifacts["scripts.block-projection"])
        assert projection["schemaVersion"] == 2
        assert projection["controlledEdits"] is True
        fields = {item["fieldId"]: item for item in projection["editableFields"]}
        assert set(fields) == {
            "field://ArenaRush.ArenaRushGameMode/PlayerSpeed/initializer",
            "field://ArenaRush.ArenaRushGameMode/EnergyCoreScore/initializer",
            "field://ArenaRush.ArenaRushGameMode/EnergyCoreRespawnSeconds/initializer",
        }
        speed = fields["field://ArenaRush.ArenaRushGameMode/PlayerSpeed/initializer"]
        assert speed["valueType"] == "Single" and speed["value"] == "6.0F"
        assert speed["editValue"] == "6.0" and speed["name"] == "PlayerSpeed"
        assert speed["sourceFile"] == "Scripts/ArenaRushGameMode.cs"
        assert fields["field://ArenaRush.ArenaRushGameMode/EnergyCoreScore/initializer"]["value"] == "10"
        assert fields["field://ArenaRush.ArenaRushGameMode/EnergyCoreRespawnSeconds/initializer"]["value"] == "2.0"
        assert all(item["checksum"].startswith("sha256:") for item in fields.values())
        allowed = projection["allowedApis"]
        identities = [(item["surfaceId"], item["apiId"]) for item in allowed]
        assert identities == sorted(identities)
        assert any(
            item["apiId"] == "GameObject.TrySetPosition"
            and item["packageId"] == "com.saga.gameplay.foundation"
            and item["module"] == "gameplay.highlevel"
            for item in allowed
        )
        assert all(item["packageId"] == "com.saga.gameplay.foundation"
                   for item in allowed)
        serialized = json.dumps(projection, sort_keys=True)
        assert "com.saga.physics" not in serialized
        assert "com.saga.net" not in serialized
        assert "NativeBridge" not in serialized
        assert all(region["editable"] is False for region in projection["opaqueRegions"])

def test_worker_enforces_disabled_package_symbol_visibility() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "PhysicsLayersUsage.cs").write_text(
            """// SPDX-License-Identifier: MIT
namespace ArenaRush;
public sealed class PhysicsLayersUsage
{
    public void Run()
    {
        SagaEngine.Scripting.RayResult hit = default;
        _ = hit;
    }
}
""", encoding="utf-8")
        disabled = prepare_worker_request(
            root / "disabled-work", project, root / "disabled-output",
            "disabled-package-visibility")
        disabled_run = run_cli(
            "worker", "--request", str(disabled[0]), "--result", str(disabled[1]),
            "--progress", str(disabled[2]))
        assert disabled_run.returncode == 1, disabled_run.stderr + disabled_run.stdout
        disabled_report = json.loads(disabled[1].read_text(encoding="utf-8"))
        visibility = [item for item in disabled_report["diagnostics"]
                      if item["code"] == "Script.PackageVisibility.DisabledModule"]
        assert len(visibility) == 1
        assert visibility[0]["path"] == "Scripts/PhysicsLayersUsage.cs"
        assert "physics.lowlevel" in visibility[0]["message"]

        manifest_path = project / "ArenaRush.sagaproj"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        manifest["dependencies"].append({
            "modules": ["physics.lowlevel"],
            "packageId": "com.saga.physics",
            "version": "0.0.11",
        })
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        enabled = prepare_worker_request(
            root / "enabled-work", project, root / "enabled-output",
            "enabled-package-visibility")
        enabled_run = run_cli(
            "worker", "--request", str(enabled[0]), "--result", str(enabled[1]),
            "--progress", str(enabled[2]))
        assert enabled_run.returncode == 0, enabled_run.stderr + enabled_run.stdout
        enabled_report = json.loads(enabled[1].read_text(encoding="utf-8"))
        assert not any(item["code"] == "Script.PackageVisibility.DisabledModule"
                       for item in enabled_report["diagnostics"])

def test_worker_state_contract_follows_only_reachable_behavior_helpers() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        source = project / "Scripts" / "DoorController.cs"
        source.write_text(
            """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class DoorController : SagaBehavior
{
    public override void OnStart() { Publish(); CycleA(); }
    [SagaAction("Interact")]
    public void OnInteract() { OpenDoor(); }
    public override void OnUpdate(float deltaTime) { _ = Self.Position; }
    private void OpenDoor() { Publish(); }
    private void Publish() { Context.State.TrySetBool("door.target-open", true); }
    private void CycleA() { CycleB(); }
    private void CycleB()
    {
        Context.State.TrySetBool("cycle.flag", true);
        CycleA();
    }
    private void NeverReached()
    {
        Context.State.TrySetBool("unreachable.permission", true);
    }
}
""",
            encoding="utf-8",
        )
        output = root / "output"
        request = prepare_worker_request(root / "work", project, output, "state-call-graph")
        result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                         "--progress", str(request[2]))
        assert result.returncode == 0, result.stderr + result.stdout
        _, artifacts = read_current_artifacts(output)
        behavior = json.loads(artifacts["scripts.behaviors"])
        assert behavior["schemaVersion"] == 4
        assert behavior["behaviors"][0]["stateAccesses"] == [
            {"operation": "SetBool", "valueType": "Bool", "key": "cycle.flag"},
            {"operation": "SetBool", "valueType": "Bool", "key": "door.target-open"},
        ]
        assert "unreachable.permission" not in artifacts["scripts.behaviors"].decode()

def test_worker_infers_capabilities_of_high_and_low_level_behaviors() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        (project / "Scripts" / "Coin.cs").write_text(
            """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class Coin : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        Self.Rotate(0, 90 * dt, 0);
        if (Self.Position.Y < 0) Self.Color = Color.Gold;
    }
}
public sealed class CoinSpin : SagaSystem
{
    public override void OnUpdate(float dt)
    {
        var coins = World.Query<Coin>();
        var positions = coins.Positions();
        for (var index = 0; index < positions.Length; ++index)
            positions[index] += Vector3.Up * dt;
        coins.SetPositions(positions);
    }
}
public sealed class Pickup : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        if (TryAwardNearestPlayer("coins", 1, 1)) Self.Destroy();
    }
}
public sealed class Pad : SagaBehavior, IPlayerZone
{
    public bool ContainsPlayer(Vector3 offset) => offset.Y < 1;
    public override void OnUpdate(float dt) { if (IsZoneOccupied()) Log.Info("here"); }
}
public sealed class Gate : SagaBehavior
{
    public string First = "";
    public string Second = "";
    public override void OnUpdate(float dt) { if (AreZonesOccupied(First, Second, true)) Log.Info("open"); }
}
public sealed class Lock : SagaBehavior
{
    public override void OnUpdate(float dt) { if (TryUsePlayerKey(2, out var nearby)) Log.Info("spent"); }
}
public sealed class Post : SagaBehavior
{
    public override void OnUpdate(float dt) { if (UpdatePlayerCheckpoint(1)) Log.Info("saved"); }
}
public sealed class Trap : SagaBehavior, IPlayerHazard
{
    public bool HitsPlayer(Vector3 offset) => offset.Length < 1;
    public override void OnUpdate(float dt) { RespawnPlayersInZone(); }
}
public sealed class Guard : SagaBehavior
{
    public override void OnUpdate(float dt) { if (TryShieldNearestPlayer(1)) Log.Info("safe"); }
}
public sealed class Hunter : SagaBehavior
{
    public override void OnUpdate(float dt) { if (NearestCharacter(1) != null) Log.Info("near"); }
}
public sealed class Ghost : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        Chase("Player", 2);
        if (Every(1) && IsNear("Goal", 1.5f)) Broadcast("caught");
        if (Received("caught")) Shared.Change("score", 1);
    }
}
public sealed class Clock : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        if (After(3)) Shared.Set("round", 2);
    }
}
public sealed class Collector : SagaBehavior
{
    public override void OnTouch(GameObject other)
    {
        if (other.Is("Coin")) other.Destroy();
    }
}
public sealed class Button : SagaBehavior
{
    public override void OnClick() => Shared.Change("presses", 1);
}
public sealed class Picker : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        if (Input.Clicked().IsValid) Shared.Change("picks", 1);
    }
}
public sealed class Swimmer : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        if (IsTouching("Water")) Shared.Change("air", -dt);
    }
}
public sealed class Spawner : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        if (Every(2)) CopyAt("Coin", 0, 1, 0);
    }
}
public sealed class Splitter : SagaBehavior
{
    public override void OnStart()
    {
        World.Clone("Rock");
        Self.Clone();
    }
}
public sealed class Finish : SagaBehavior
{
    public override void OnStart() => World.LoadScene("Level2");
}
public sealed class Retry : SagaBehavior
{
    public override void OnClick() => World.RestartScene();
}
public sealed class Doorway : SagaBehavior
{
    public override void OnStart() => World.LoadScene("Cave", "Cave Door");
}
public sealed class Arrival : SagaBehavior
{
    public override void OnStart() => World.ArriveAtEntry(Self);
}
public sealed class Swordsman : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        if (Self.AnimationEvent("hit") && Self.AnimationFrame > 1) Self.StopAnimation();
        else if (!Self.IsPlayingAnimation("attack")) Self.PlayAnimation("attack", 2);
    }
}
public sealed class Runner : SagaBehavior
{
    public override void OnUpdate(float dt) => WalkWithInput(6, jumpAction: "Hop");
}
public sealed class Stroller : SagaBehavior
{
    public override void OnUpdate(float dt) => WalkWithInput(6f, 0f);
}
public sealed class Walker : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        Walk(1, 0);
        if (IsOnGround) Self.Walk(0, 0, 1);
    }
}
""",
            encoding="utf-8",
        )
        output = root / "output"
        request = prepare_worker_request(root / "work", project, output, "high-low-capabilities")
        result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                         "--progress", str(request[2]))
        assert result.returncode == 0, result.stderr + result.stdout
        _, artifacts = read_current_artifacts(output)
        behaviors = {item["declaringType"]: item for item in
                     json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        assert behaviors["StarterArena.Coin"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "World.Appearance.ReadWrite", "World.Transform.ReadWrite"]
        assert behaviors["StarterArena.CoinSpin"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.FindEntity", "World.Transform.ReadWrite"]
        # Helpers that name an object by its scene id find it and move it;
        # clocks, messages and shared values need nothing from the engine.
        assert behaviors["StarterArena.Ghost"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.FindEntity", "World.Transform.ReadWrite"]
        assert behaviors["StarterArena.Ghost"]["entityIds"] == ["Goal", "Player"]
        # A template has no fixed "player" id. The solo fallback still needs lookup.
        assert behaviors["StarterArena.Pickup"]["entityIds"] == []
        assert behaviors["StarterArena.Pickup"]["capabilities"] == [
            "Gameplay.Entity.Active", "Gameplay.State.ReadWrite", "Gameplay.World.DestroyEntity",
            "Gameplay.World.FindEntity", "World.Transform.ReadWrite"]
        for name in ("StarterArena.Pad", "StarterArena.Gate", "StarterArena.Lock", "StarterArena.Post",
                     "StarterArena.Trap", "StarterArena.Guard", "StarterArena.Hunter"):
            assert behaviors[name]["entityIds"] == []
            assert behaviors[name]["capabilities"] == [
                "Gameplay.Entity.Active", "Gameplay.State.ReadWrite",
                "Gameplay.World.FindEntity", "World.Transform.ReadWrite"]
        assert behaviors["StarterArena.Clock"]["capabilities"] == ["Gameplay.State.ReadWrite"]
        # Touches come from physics; a touch event alone asks for it.
        assert behaviors["StarterArena.Collector"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.DestroyEntity", "Gameplay.World.FindEntity",
            "World.Physics.ReadWrite"]
        assert behaviors["StarterArena.Collector"]["entityIds"] == ["Coin"]
        assert [item["name"] for item in behaviors["StarterArena.Collector"]["lifecycleMethods"]] == []
        # A click is read from the player's input, by event or by asking.
        assert behaviors["StarterArena.Button"]["capabilities"] == [
            "Gameplay.Input.Read", "Gameplay.State.ReadWrite"]
        assert behaviors["StarterArena.Picker"]["capabilities"] == [
            "Gameplay.Input.Read", "Gameplay.State.ReadWrite"]
        assert behaviors["StarterArena.Swimmer"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.FindEntity", "World.Physics.ReadWrite"]
        assert behaviors["StarterArena.Swimmer"]["entityIds"] == ["Water"]
        # A copy is made, then shown, switched on and moved.
        assert behaviors["StarterArena.Spawner"]["capabilities"] == [
            "Gameplay.Entity.Active", "Gameplay.State.ReadWrite", "Gameplay.World.CreateEntity",
            "Gameplay.World.FindEntity", "World.Appearance.ReadWrite", "World.Transform.ReadWrite"]
        assert behaviors["StarterArena.Spawner"]["entityIds"] == ["Coin"]
        assert behaviors["StarterArena.Splitter"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.CreateEntity", "Gameplay.World.FindEntity"]
        assert behaviors["StarterArena.Splitter"]["entityIds"] == ["Rock"]
        # Changing the scene names a scene, not an object.
        assert behaviors["StarterArena.Finish"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.LoadScene"]
        assert behaviors["StarterArena.Finish"]["entityIds"] == []
        assert behaviors["StarterArena.Retry"]["capabilities"] == [
            "Gameplay.Input.Read", "Gameplay.State.ReadWrite", "Gameplay.World.LoadScene"]
        # A door names the next scene and where in it the player arrives.
        assert behaviors["StarterArena.Doorway"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.LoadScene"]
        assert behaviors["StarterArena.Doorway"]["entityIds"] == []
        assert behaviors["StarterArena.Arrival"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.FindEntity", "World.Transform.ReadWrite"]
        # A sprite's clips are part of how it looks.
        assert behaviors["StarterArena.Swordsman"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "World.Appearance.ReadWrite"]
        # Walking goes through physics; with input it also reads a move vector
        # and a jump press, by default or by the names given.
        runner = behaviors["StarterArena.Runner"]
        assert runner["capabilities"] == [
            "Gameplay.Input.Read", "Gameplay.State.ReadWrite", "World.Physics.ReadWrite"]
        assert runner["inputAccesses"] == [
            {"key": "Move", "operation": "GetVector", "valueType": "Vector2"},
            {"key": "Hop", "operation": "Pressed", "valueType": "Bool"}]
        # A walk that never jumps reads no jump action, so a game without one starts.
        assert behaviors["StarterArena.Stroller"]["inputAccesses"] == [
            {"key": "Move", "operation": "GetVector", "valueType": "Vector2"}]
        walker = behaviors["StarterArena.Walker"]
        assert walker["capabilities"] == ["Gameplay.State.ReadWrite", "World.Physics.ReadWrite"]
        assert walker["inputAccesses"] == []

def test_worker_infers_capabilities_of_live_ecs_queries() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        (project / "Scripts" / "DoorController.cs").write_text(
            """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class DoorController : SagaBehavior
{
    [SagaAction("Interact")]
    public void OnInteract() { _ = Self.Parent.WorldPosition; }
}
public sealed class DoorUser : SagaBehavior
{
    public override void OnStart() => World.Find("Door").RequestUse();
}
public sealed class ParentDoor : SagaBehavior
{
    public override void OnStart() { _ = Self.FindInParents<DoorController>(); }
}
public sealed class ParentLights : SagaBehavior
{
    public override void OnStart() { _ = Self.QueryInParents<TransformComponent, LocalLightComponent>(); }
}
public sealed class ChildDoors : SagaBehavior
{
    public override void OnStart() { _ = Self.QueryInChildren<DoorController, TransformComponent>(); }
}
public sealed class ActivityReader : SagaBehavior
{
    public override void OnStart() { _ = Self.ActiveInHierarchy; }
}
public sealed class VisibilityReader : SagaBehavior
{
    public override void OnStart() { _ = Self.VisibleInHierarchy; }
}
public sealed class LightCheck : SagaBehavior
{
    public override void OnStart() { _ = Self.Has<LocalLightComponent>(); }
}
public sealed class TintedObjects : SagaSystem
{
    public override void OnUpdate(float dt)
    {
        var objects = World.Query<TransformComponent, TintComponent>();
        if (objects.Count > 0) _ = objects[0].IsValid;
    }
}
""",
            encoding="utf-8",
        )
        output = root / "output"
        request = prepare_worker_request(root / "work", project, output, "live-ecs-capabilities")
        result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                         "--progress", str(request[2]))
        assert result.returncode == 0, result.stderr or request[1].read_text(encoding="utf-8")
        _, artifacts = read_current_artifacts(output)
        behaviors = {item["declaringType"]: item for item in
                     json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        user = behaviors["StarterArena.DoorUser"]
        assert user["entityIds"] == ["Door"]
        assert user["capabilities"] == [
            "Gameplay.Interaction.Request", "Gameplay.State.ReadWrite", "Gameplay.World.FindEntity"]
        assert behaviors["StarterArena.ActivityReader"]["capabilities"] == [
            "Gameplay.Entity.Active", "Gameplay.State.ReadWrite"]
        assert behaviors["StarterArena.VisibilityReader"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "World.Appearance.ReadWrite"]
        for name in ("TintedObjects", "LightCheck", "ChildDoors", "ParentDoor", "ParentLights"):
            assert behaviors["StarterArena." + name]["capabilities"] == [
                "Gameplay.State.ReadWrite", "Gameplay.World.FindEntity"]
        assert behaviors["StarterArena.DoorController"]["capabilities"] == [
            "Gameplay.State.ReadWrite", "Gameplay.World.FindEntity", "World.Transform.ReadWrite"]

def test_worker_accepts_the_editor_new_behavior_template() -> None:
    """What the inspector's "New Behavior..." makes: a class with no
    namespace and no attribute, attached with no listed capabilities."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        (project / "Scripts" / "DoorOpener.cs").write_text(
            """using SagaEngine.Scripting;

public sealed class DoorOpener : SagaBehavior
{
    public override void OnStart()
    {
        Log.Info("DoorOpener started");
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 90 * deltaTime, 0);
    }
}
""",
            encoding="utf-8",
        )
        scene_path = project / "Scenes" / "StarterArena.sagascene"
        scene = json.loads(scene_path.read_text(encoding="utf-8"))
        scene["entities"].append({
            "entityId": "door-opener",
            "name": "DoorOpener",
            "parentEntityId": "starter-arena",
            "components": [
                {"type": "Transform", "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                {"type": "BehaviorAttachment", "attachmentId": "attachment://door-opener/door-opener",
                 "behaviorModuleId": "behavior://project/door-opener", "enabled": True,
                 "instanceConfiguration": {}, "requiredCapabilities": []},
            ],
        })
        scene_path.write_text(json.dumps(scene, indent=2) + "\n", encoding="utf-8")
        output = root / "output"
        request = prepare_worker_request(root / "work", project, output, "new-behavior-template")
        result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                         "--progress", str(request[2]))
        assert result.returncode == 0, result.stderr + result.stdout
        _, artifacts = read_current_artifacts(output)
        behaviors = {item["declaringType"]: item for item in
                     json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        assert behaviors["DoorOpener"]["behaviorModuleId"] == "behavior://project/door-opener"
        assert "World.Transform.ReadWrite" in behaviors["DoorOpener"]["capabilities"]

def test_worker_rejects_dynamic_state_key_inside_reachable_helper() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        source = project / "Scripts" / "DoorController.cs"
        source.write_text(
            """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class DoorController : SagaBehavior
{
    public override void OnStart() { Write("door.target-open"); }
    [SagaAction("Interact")]
    public void OnInteract() { Write("door.target-open"); }
    public override void OnUpdate(float deltaTime) { _ = Self.Position; }
    private void Write(string key) { Context.State.TrySetBool(key, true); }
}
""",
            encoding="utf-8",
        )
        output = root / "output"
        request = prepare_worker_request(root / "work", project, output, "dynamic-state-key")
        result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                         "--progress", str(request[2]))
        assert result.returncode != 0
        report = json.loads(request[1].read_text(encoding="utf-8"))
        assert any(item["code"] == "Script.Worker.StateKeyNotConstant"
                   for item in report["diagnostics"])
        assert not (output / "manifests" / "current.json").exists()

def test_worker_mid_operation_cancellation_preserves_current_manifest() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        output = root / "output"
        initial = prepare_worker_request(root / "initial", project, output, "initial-worker")
        assert run_cli("worker", "--request", str(initial[0]), "--result", str(initial[1]), "--progress", str(initial[2])).returncode == 0
        current = output / "manifests" / "current.json"
        before = current.read_bytes()
        request, result, progress, cancellation = prepare_worker_request(root / "cancel", project, output, "cancel-worker", "revision-2")
        process = worker_process(request, result, progress, stage_delay_ms=150)
        wait_for_stage(progress, "Analyzing")
        cancellation.write_text(json.dumps({"schemaVersion": 1, "operationId": "cancel-worker"}) + "\n", encoding="utf-8")
        stdout, stderr = process.communicate(timeout=15)

        assert process.returncode == 1, stderr + stdout
        report = json.loads(result.read_text(encoding="utf-8"))
        assert report["status"] == "Cancelled"
        assert report["failureClass"] == "Cancellation"
        assert report["cancelled"] is True
        assert report["artifacts"] == []
        assert current.read_bytes() == before

def test_worker_stale_result_preserves_current_manifest() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        output = root / "output"
        initial = prepare_worker_request(root / "initial", project, output, "initial-worker")
        assert run_cli("worker", "--request", str(initial[0]), "--result", str(initial[1]), "--progress", str(initial[2])).returncode == 0
        current = output / "manifests" / "current.json"
        before = current.read_bytes()
        request, result, progress, _ = prepare_worker_request(root / "stale", project, output, "stale-worker", "revision-2")
        process = worker_process(request, result, progress, stage_delay_ms=150)
        wait_for_stage(progress, "Compiling")
        source = project / "Scripts" / "DoorController.cs"
        source.write_text(source.read_text(encoding="utf-8") + "\n", encoding="utf-8")
        stdout, stderr = process.communicate(timeout=15)

        assert process.returncode == 1, stderr + stdout
        report = json.loads(result.read_text(encoding="utf-8"))
        assert report["status"] == "StaleResult"
        assert report["failureClass"] == "StaleResult"
        assert report["stale"] is True
        assert current.read_bytes() == before

def test_worker_final_publication_barrier_preserves_current_manifest() -> None:
    for mutation in ["cancel", "source", "lock", "reference", "api", "ownership", "bridge"]:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            project = root / "StarterArena"
            shutil.copytree(STARTER_ROOT, project)
            output = root / "output"
            initial = prepare_worker_request(root / "initial", project, output, "initial-worker")
            assert run_cli("worker", "--request", str(initial[0]), "--result", str(initial[1]),
                           "--progress", str(initial[2])).returncode == 0
            current = output / "manifests/current.json"
            before = current.read_bytes()
            request, result, progress, cancellation = prepare_worker_request(
                root / "barrier-work", project, output, "barrier-worker", "revision-2")
            barrier = root / "publication-barrier"
            process = worker_process(request, result, progress, publication_barrier=barrier)
            deadline = time.monotonic() + 20
            while not (barrier.with_suffix(".reached")).exists():
                if process.poll() is not None or time.monotonic() >= deadline:
                    raise AssertionError(f"worker did not reach publication barrier for {mutation}")
                time.sleep(0.01)
            payload = json.loads(request.read_text(encoding="utf-8"))
            if mutation == "cancel":
                cancellation.write_text(json.dumps({"schemaVersion": 1, "operationId": "barrier-worker"}) + "\n", encoding="utf-8")
            elif mutation == "source":
                source = project / "Scripts/DoorController.cs"
                source.write_text(source.read_text(encoding="utf-8") + "\n", encoding="utf-8")
            else:
                key = {"lock": "packageLock", "reference": "referenceManifest",
                       "api": "apiSurfaceManifest",
                       "ownership": "ownershipCatalog"}.get(mutation)
                target = Path(payload[key]["path"]) if key else Path(payload["runtimeBridge"]["assemblyPath"])
                target.write_bytes(target.read_bytes() + b" ")
            barrier.with_suffix(".release").write_text("release\n", encoding="utf-8")
            stdout, stderr = process.communicate(timeout=20)
            assert process.returncode == 1, stderr + stdout
            report = json.loads(result.read_text(encoding="utf-8"))
            assert report["status"] == ("Cancelled" if mutation == "cancel" else "StaleResult")
            assert current.read_bytes() == before

def test_worker_rejects_non_public_and_duplicate_named_actions() -> None:
    for name, transform, code in [
        ("private", lambda text: text.replace("public void OnInteract()", "private void OnInteract()"),
         "Script.Worker.ActionNotInvocable"),
        ("duplicate", lambda text: text.replace("public override void OnUpdate", "[SagaAction(\"Interact\")]\n    public void OnInteractAgain() {}\n\n    public override void OnUpdate"),
         "Script.Worker.ActionDuplicate"),
        ("duplicate-behavior", lambda text: text + "\npublic sealed class DoorController : SagaBehavior {}\n",
         "Script.Worker.BehaviorDuplicate"),
    ]:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            project = root / "StarterArena"
            shutil.copytree(STARTER_ROOT, project)
            source = project / "Scripts/DoorController.cs"
            source.write_text(transform(source.read_text(encoding="utf-8")), encoding="utf-8")
            request, result, progress, _ = prepare_worker_request(root / "work", project, root / "output", name)
            worker = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))
            assert worker.returncode == 1
            codes = [item["code"] for item in json.loads(result.read_text(encoding="utf-8"))["diagnostics"]]
            assert code in codes

def test_worker_rejects_missing_scene_action_and_corrupt_reference_metadata() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        source = project / "Scripts" / "DoorController.cs"
        source.write_text(
            source.read_text(encoding="utf-8").replace('[SagaAction("Interact")]', '[SagaAction("Use")]'),
            encoding="utf-8",
        )
        request, result, progress, _ = prepare_worker_request(root / "action", project, root / "action-output", "missing-action")
        action_result = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))
        assert action_result.returncode == 1
        action_report = json.loads(result.read_text(encoding="utf-8"))
        assert action_report["failureClass"] == "Analysis"
        assert "Script.Worker.SceneActionMissing" in [item["code"] for item in action_report["diagnostics"]]

        clean_project = root / "CleanStarterArena"
        shutil.copytree(STARTER_ROOT, clean_project)
        request, result, progress, _ = prepare_worker_request(root / "reference", clean_project, root / "reference-output", "corrupt-reference")
        payload = json.loads(request.read_text(encoding="utf-8"))
        references = Path(payload["referenceManifest"]["path"])
        references.write_text(references.read_text(encoding="utf-8") + " ", encoding="utf-8")
        reference_result = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))
        assert reference_result.returncode == 1
        reference_report = json.loads(result.read_text(encoding="utf-8"))
        assert reference_report["failureClass"] == "DependencyValidation"
        assert "Script.Worker.VerifiedInputHashMismatch" in [item["code"] for item in reference_report["diagnostics"]]

def test_worker_publish_failure_is_structured_and_does_not_create_current() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        output = root / "not-a-directory"
        request, result, progress, _ = prepare_worker_request(root / "publish", project, output, "publish-failure")
        request_payload = json.loads(request.read_text(encoding="utf-8"))
        request_payload["unknownField"] = True
        request.write_text(json.dumps(request_payload, indent=2) + "\n", encoding="utf-8")
        invalid = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))
        assert invalid.returncode == 1
        invalid_report = json.loads(result.read_text(encoding="utf-8"))
        assert invalid_report["failureClass"] == "InvalidRequest"
        assert "Script.Worker.UnknownField" in [item["code"] for item in invalid_report["diagnostics"]]

        request_payload.pop("unknownField")
        request.write_text(json.dumps(request_payload, indent=2) + "\n", encoding="utf-8")
        output.write_text("occupied\n", encoding="utf-8")

        worker = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))

        assert worker.returncode == 1
        report = json.loads(result.read_text(encoding="utf-8"))
        assert report["failureClass"] == "Publication"
        assert "Script.Worker.PublishFailed" in [item["code"] for item in report["diagnostics"]]
        assert output.is_file()

def test_shared_boundary_scan_remains_clean() -> None:
    matches: list[str] = []
    for path in sorted(SHARED_SCRIPTING_ROOT.rglob("*")):
        if not path.is_file():
            continue
        try:
            text = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            text = path.read_text(encoding="utf-8", errors="replace")
        for line_number, line in enumerate(text.splitlines(), start=1):
            if any(token in line for token in SHARED_BOUNDARY_FORBIDDEN):
                relative = path.relative_to(REPO_ROOT)
                matches.append(f"{relative}:{line_number}: {line.strip()}")

    assert not matches, "Forbidden shared-boundary references found:\n" + "\n".join(matches)

def test_runtime_bridge_binary_identity_excludes_source_revision() -> None:
    project = RUNTIME_BRIDGE_PROJECT.read_text(encoding="utf-8")
    assert "<Deterministic>true</Deterministic>" in project
    assert "<ContinuousIntegrationBuild>true</ContinuousIntegrationBuild>" in project
    assert "<DebugType>none</DebugType>" in project
    assert "<DebugSymbols>false</DebugSymbols>" in project
    assert (
        "<IncludeSourceRevisionInInformationalVersion>false"
        "</IncludeSourceRevisionInInformationalVersion>"
    ) in project

def test_behavior_module_identity_survives_csharp_symbol_rename() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        source = project / "Scripts/DoorController.cs"
        # [SagaBehaviorModule] pins the id the class name gave it, so a rename
        # outside Saga keeps the scene working.
        source.write_text(source.read_text(encoding="utf-8").replace(
            "public sealed class DoorController",
            '[SagaBehaviorModule("behavior://project/starter-arena.door-controller")]\n'
            "public sealed class RenamedDoorController"), encoding="utf-8")
        output = root / "output"
        request = prepare_worker_request(root / "work", project, output, "stable-module-rename")
        run = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                      "--progress", str(request[2]))
        assert run.returncode == 0, run.stderr + run.stdout
        _, artifacts = read_current_artifacts(output)
        modules = json.loads(artifacts["behavior.modules"])
        assert modules["modules"][0]["behaviorModuleId"] == \
            "behavior://project/starter-arena.door-controller"
        assert modules["modules"][0]["sourceIdentity"]["sourceSymbolId"] == \
            "StarterArena.RenamedDoorController"

def test_worker_rejects_invalid_and_duplicate_behavior_module_ids() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        invalid_project = root / "invalid" / "StarterArena"
        shutil.copytree(STARTER_ROOT, invalid_project)
        invalid_source = invalid_project / "Scripts/DoorController.cs"
        invalid_source.write_text(invalid_source.read_text(encoding="utf-8").replace(
            "public sealed class DoorController",
            '[SagaBehaviorModule("behavior://Starter-Arena/Door-Controller")]\n'
            "public sealed class DoorController"), encoding="utf-8")
        invalid_request = prepare_worker_request(
            root / "invalid-work", invalid_project, root / "invalid-output", "invalid-module-id")
        invalid_run = run_cli("worker", "--request", str(invalid_request[0]),
                              "--result", str(invalid_request[1]),
                              "--progress", str(invalid_request[2]))
        assert invalid_run.returncode != 0
        invalid_report = json.loads(invalid_request[1].read_text(encoding="utf-8"))
        assert any(item["code"] == "Script.Worker.BehaviorModuleIdInvalid"
                   for item in invalid_report["diagnostics"])

        duplicate_project = root / "duplicate" / "ArenaRush"
        shutil.copytree(ARENA_RUSH_ROOT, duplicate_project, ignore=shutil.ignore_patterns("Build"))
        duplicate_source = duplicate_project / "Scripts/EnergyCoreController.cs"
        duplicate_source.write_text(duplicate_source.read_text(encoding="utf-8").replace(
            "public sealed class EnergyCoreController",
            '[SagaBehaviorModule("behavior://arena-rush/game-mode")]\n'
            "public sealed class EnergyCoreController"), encoding="utf-8")
        duplicate_request = prepare_worker_request(
            root / "duplicate-work", duplicate_project, root / "duplicate-output",
            "duplicate-module-id")
        duplicate_run = run_cli("worker", "--request", str(duplicate_request[0]),
                                "--result", str(duplicate_request[1]),
                                "--progress", str(duplicate_request[2]))
        assert duplicate_run.returncode != 0
        duplicate_report = json.loads(duplicate_request[1].read_text(encoding="utf-8"))
        assert any(item["code"] == "Script.Worker.BehaviorModuleIdDuplicate"
                   for item in duplicate_report["diagnostics"])

def test_behavior_identity_migration_is_cancel_safe_and_idempotent() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        source = project / "Scripts/DoorController.cs"
        scene_path = project / "Scenes/StarterArena.sagascene"
        scene = json.loads(scene_path.read_text(encoding="utf-8"))
        components = next(item for item in scene["entities"]
                          if item["entityId"] == "door-root")["components"]
        attachment = next(item for item in components
                          if item["type"] == "BehaviorAttachment")
        attachment.clear()
        attachment.update({
            "authoringSource": "Scripts/DoorController.cs",
            "behaviorTypeId": "StarterArena.DoorController",
            "instanceConfiguration": {},
            "requiredCapabilities": ["Gameplay.State.ReadWrite", "World.Transform.ReadWrite"],
            "type": "ScriptBehavior",
        })
        binding = next(item for item in components if item["type"] == "ScriptActionBinding")
        binding.pop("behaviorModuleId")
        binding.pop("targetAttachmentId")
        binding["behaviorTypeId"] = "StarterArena.DoorController"
        scene_path.write_text(json.dumps(scene, indent=2) + "\n", encoding="utf-8")
        legacy_request = prepare_worker_request(
            root / "legacy-work", project, root / "legacy-output", "legacy-identity")
        legacy_run = run_cli("worker", "--request", str(legacy_request[0]),
                             "--result", str(legacy_request[1]),
                             "--progress", str(legacy_request[2]))
        assert legacy_run.returncode == 0, legacy_run.stderr + legacy_run.stdout
        _, legacy_artifacts = read_current_artifacts(root / "legacy-output")
        # Without [SagaBehaviorModule] the class name gives the behavior its id.
        class_name_id = "behavior://project/starter-arena.door-controller"
        legacy_behaviors = json.loads(legacy_artifacts["scripts.behaviors"])
        assert legacy_behaviors["behaviors"][0]["identityKind"] == "CanonicalModuleMetadata"
        assert legacy_behaviors["behaviors"][0]["behaviorModuleId"] == class_name_id
        legacy_modules = json.loads(legacy_artifacts["behavior.modules"])
        assert legacy_modules["modules"][0]["behaviorModuleId"] == class_name_id
        assert legacy_modules["legacySources"] == []
        before_source = source.read_bytes()
        before_scene = scene_path.read_bytes()
        plan = root / "migration-plan.json"
        preview = run_cli("behavior-migration-preview", "--project",
                          str(project / "StarterArena.sagaproj"), "--out", str(plan))
        assert preview.returncode == 0, preview.stderr + preview.stdout
        planned = json.loads(plan.read_text(encoding="utf-8"))
        assert planned["status"] == "Planned"
        assert planned["changes"][0]["sourceSymbolId"] == "StarterArena.DoorController"
        assert planned["changes"][0]["behaviorModuleId"] == class_name_id
        cancellation = root / "cancel"
        cancellation.write_text("cancel\n", encoding="utf-8")
        cancelled_report = root / "cancelled.json"
        cancelled = run_cli("behavior-migration-apply", "--request", str(plan),
                            "--cancellation", str(cancellation), "--out",
                            str(cancelled_report))
        assert cancelled.returncode == 0
        assert json.loads(cancelled_report.read_text())["status"] == "Cancelled"
        assert source.read_bytes() == before_source
        assert scene_path.read_bytes() == before_scene
        cancellation.unlink()
        applied_report = root / "applied.json"
        assert run_cli("behavior-migration-apply", "--request", str(plan), "--out",
                       str(applied_report)).returncode == 0
        assert json.loads(applied_report.read_text())["status"] == "Applied"
        repeated_report = root / "repeated.json"
        assert run_cli("behavior-migration-apply", "--request", str(plan), "--out",
                       str(repeated_report)).returncode == 0
        assert json.loads(repeated_report.read_text())["status"] == "AlreadyApplied"
        migrated = json.loads(scene_path.read_text())
        migrated_components = next(item for item in migrated["entities"]
                                   if item["entityId"] == "door-root")["components"]
        assert any(item["type"] == "BehaviorAttachment" for item in migrated_components)
        assert not any("behaviorTypeId" in item for item in migrated_components)
        assert next(item for item in migrated_components
                    if item["type"] == "BehaviorAttachment")["behaviorModuleId"] == class_name_id
        assert source.read_bytes() == before_source, "migration leaves the C# source alone"
        migrated_request = prepare_worker_request(
            root / "migrated-work", project, root / "migrated-output", "migrated")
        migrated_run = run_cli("worker", "--request", str(migrated_request[0]),
                               "--result", str(migrated_request[1]),
                               "--progress", str(migrated_request[2]))
        assert migrated_run.returncode == 0, migrated_run.stderr + migrated_run.stdout

TESTS = (
    test_replay_worker_declares_ghost_and_rejects_dynamic_targets,
    test_world_find_accepts_an_instance_setting_but_not_computed_ids,
    test_play_sound_block_needs_the_sound_capability,
    test_project_forms_analyze_compile_and_project_blocks,
    test_project_worker_is_deterministic_across_clean_roots,
    test_worker_grants_profile_management_to_the_settings_caller,
    test_arena_rush_worker_aggregates_contract_only_surfaces,
    test_worker_enforces_disabled_package_symbol_visibility,
    test_worker_mid_operation_cancellation_preserves_current_manifest,
    test_worker_stale_result_preserves_current_manifest,
    test_worker_final_publication_barrier_preserves_current_manifest,
    test_worker_rejects_non_public_and_duplicate_named_actions,
    test_worker_rejects_missing_scene_action_and_corrupt_reference_metadata,
    test_worker_publish_failure_is_structured_and_does_not_create_current,
    test_shared_boundary_scan_remains_clean,
    test_runtime_bridge_binary_identity_excludes_source_revision,
    test_behavior_module_identity_survives_csharp_symbol_rename,
    test_worker_rejects_invalid_and_duplicate_behavior_module_ids,
    test_behavior_identity_migration_is_cancel_safe_and_idempotent,
    test_worker_infers_capabilities_of_high_and_low_level_behaviors,
    test_worker_infers_capabilities_of_live_ecs_queries,
    test_worker_accepts_the_editor_new_behavior_template,
    test_the_ui_package_screen_declares_the_keys_it_writes,
)
