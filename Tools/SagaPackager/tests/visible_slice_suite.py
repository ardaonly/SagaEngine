# SPDX-License-Identifier: MPL-2.0
"""Runtime UI/input artifact tests kept out of the legacy CLI suite."""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[3]
PROJECT = REPO_ROOT / "Tools/SagaPackager/SagaPackager.csproj"
CLI = PROJECT.parent / "bin/Release/net10.0/sagapack.dll"
STARTER = REPO_ROOT / "Samples/StarterArena"
ARENA_RUSH = REPO_ROOT / "Samples/ArenaRush"
BUILD_DIR = Path(os.environ.get("SAGA_BUILD_DIR") or (
    REPO_ROOT / "Build" / "windows-msvc-14.38" if os.name == "nt" else
    REPO_ROOT / "build" / f"RelWithDebInfo-{(REPO_ROOT / 'VERSION').read_text(encoding='utf-8').strip()}"))
RUNTIME_BRIDGE = (
    BUILD_DIR / "Managed" / "SagaScript.RuntimeBridge" / "SagaScript.RuntimeBridge.dll")
_built = False


def load(path: Path) -> dict[str, object]:
    return json.loads(path.read_text(encoding="utf-8"))


def write_json(path: Path, value: object) -> None:
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def run_cli(*arguments: str) -> subprocess.CompletedProcess[str]:
    global _built
    environment = os.environ.copy()
    environment.setdefault("DOTNET_CLI_HOME", os.path.join(tempfile.gettempdir(), "sagapack-dotnet-home"))
    environment.setdefault("NUGET_PACKAGES", os.path.join(tempfile.gettempdir(), "sagapack-nuget"))
    environment.setdefault("DOTNET_CLI_TELEMETRY_OPTOUT", "1")
    if not _built:
        built = subprocess.run(["dotnet", "build", str(PROJECT), "--configuration", "Release",
            "--nologo", "--verbosity", "quiet"], cwd=REPO_ROOT, env=environment,
            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
        assert built.returncode == 0, built.stderr + built.stdout
        _built = True
    return subprocess.run(["dotnet", str(CLI), *arguments], cwd=REPO_ROOT,
        env=environment, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)


def copy_starter(root: Path) -> Path:
    project = root / "StarterArena"
    shutil.copytree(STARTER, project)
    return project


def compile_starter(project: Path, output: Path, command: str) -> subprocess.CompletedProcess[str]:
    return run_cli(command, "--project", str(project / "StarterArena.sagaproj"),
                   "--out", str(output))


def artifact(output: Path, identity: str) -> dict[str, object]:
    entry = next(item for item in load(output / "manifests/current.json")["artifacts"]
                 if item["artifactId"] == identity)
    return load(output / entry["path"])


def hashes(output: Path) -> dict[str, str]:
    return {item["artifactId"]: item["contentHash"]
            for item in load(output / "manifests/current.json")["artifacts"]}


def test_input_rebind_changes_only_input_artifact() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = copy_starter(root)
        before, after = root / "before", root / "after"
        assert compile_starter(project, before, "compile-inputs").returncode == 0
        source_path = project / "Input/Input.saga.json"
        source = load(source_path)
        binding = source["actions"][0]["bindings"][0]
        binding["control"], binding["displayName"] = "F", "Keyboard F"
        write_json(source_path, source)
        assert compile_starter(project, after, "compile-inputs").returncode == 0
        assert artifact(before, "starter-arena.input")["payload"]["actions"][0]["bindings"][0]["displayLabel"] == "E"
        assert artifact(after, "starter-arena.input")["payload"]["actions"][0]["bindings"][0]["displayLabel"] == "F"
        assert sorted(key for key in hashes(before) if hashes(before)[key] != hashes(after)[key]) == ["starter-arena.input"]


def test_input_contexts_scope_conflicts_and_preserve_priority() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = copy_starter(root)
        path = project / "Input/Input.saga.json"
        source = load(path)
        menu = {"contextId": "Menu", "priority": 100, "enabled": False, "exclusive": True}
        source["contexts"] = [menu]
        confirm = {"actionId": "MenuConfirm", "displayName": "Confirm", "runtimeRole": "Gameplay",
                   "bindings": [{"device": "Keyboard", "control": "E", "displayName": "Keyboard E"}],
                   "context": "Menu", "consumeInput": False}
        source["actions"].append(confirm)
        write_json(path, source)
        output = root / "game"
        result = compile_starter(project, output, "compile-inputs")
        assert result.returncode == 0, result.stdout + result.stderr
        payload = artifact(output, "starter-arena.input")["payload"]
        assert payload["contexts"] == [menu]
        action = next(item for item in payload["actions"] if item["actionId"] == "MenuConfirm")
        assert action["context"] == "Menu" and action["consumeInput"] is False
        for target, key, invalid in ((source, "contexts", [menu, menu]), (confirm, "context", "Missing"),
                                     (confirm, "consumeInput", 1), (menu, "priority", 2**31),
                                     (menu, "exclusive", "true"), (menu, "contextId", "bad id")):
            original, target[key] = target[key], invalid
            write_json(path, source)
            assert compile_starter(project, output, "compile-inputs").returncode != 0
            target[key] = original
        del confirm["context"]
        write_json(path, source)
        assert compile_starter(project, output, "compile-inputs").returncode != 0


def test_touch_controls_require_matching_value_types() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = copy_starter(root)
        path = project / "Input/Input.saga.json"
        source = load(path)
        output = root / "game"
        for control in ("Contact", "Tap", "DoubleTap", "LongPress", "SwipeLeft", "SwipeRight",
                        "SwipeUp", "SwipeDown", "Drag", "Pan", "Pinch", "Rotate"):
            kind = ("Axis2D" if control in ("Drag", "Pan") else
                    "Axis1D" if control in ("Pinch", "Rotate") else "Button")
            binding = {"device": "Touch", "control": control, "displayName": f"Touch {control}"}
            source["actions"].append({
                "actionId": f"Touch{control}", "displayName": control, "runtimeRole": "Gameplay",
                "valueType": kind, "bindings": [binding]})
        write_json(path, source)
        result = compile_starter(project, output, "compile-inputs")
        assert result.returncode == 0, result.stderr + result.stdout
        for index, kind in ((-1, "Button"), (-2, "Axis2D"), (-3, "Axis1D"), (-4, "Button"), (-5, "Axis2D")):
            action = source["actions"][index]
            original, action["valueType"] = action["valueType"], kind
            write_json(path, source)
            assert compile_starter(project, output, "compile-inputs").returncode != 0
            action["valueType"] = original


def test_typed_input_rejects_inconsistent_bindings_and_processor_ranges() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = copy_starter(root)
        path = project / "Input/Input.saga.json"
        source = load(path)
        trigger = {"device": "Gamepad", "control": "RightTrigger", "displayName": "Gamepad RightTrigger",
                   "processor": {"deadZone": 0.1, "saturation": 0.9, "exponent": 2}}
        axis = {"actionId": "Throttle", "displayName": "Throttle", "runtimeRole": "Gameplay",
                "valueType": "Axis1D", "bindings": [trigger]}
        source["actions"].append(axis)
        output = root / "game"

        def compile_inputs():
            write_json(path, source)
            return compile_starter(project, output, "compile-inputs").returncode

        assert compile_inputs() == 0
        for invalid in ({"deadZone": -0.1}, {"deadZone": 0.5, "saturation": 0.5},
                        {"exponent": 0}, {"exponent": 9}, {"invertX": 1}, {"invertY": True},
                        {"saturation": 1.1}, {"typo": True}):
            trigger["processor"] = invalid
            assert compile_inputs() != 0
        del trigger["processor"]
        for kind in ("Button", "Axis2D", "Vector"):
            axis["valueType"] = kind
            assert compile_inputs() != 0
        axis["valueType"] = "Axis1D"
        trigger.update(control="LeftX", displayName="Gamepad LeftX")
        source["actions"].append({"actionId": "Move", "displayName": "Move", "runtimeRole": "Gameplay",
            "valueType": "Axis2D", "bindings": [
                {"device": "Gamepad", "control": "LeftStick", "displayName": "Gamepad LeftStick"}]})
        assert compile_inputs() != 0
        source["actions"].pop()
        trigger.update(device="Keyboard", control="T", displayName="Keyboard T")
        assert compile_inputs() != 0
        trigger["direction"] = "NegativeY"
        assert compile_inputs() != 0
        trigger["direction"] = "NegativeX"
        assert compile_inputs() == 0


def test_interactions_validate_button_references_and_timing() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = copy_starter(root)
        path = project / "Input/Input.saga.json"
        source = load(path)
        source["actions"].extend([
            {"actionId": "Alt", "displayName": "Alt", "runtimeRole": "Gameplay",
             "bindings": [{"device": "Keyboard", "control": "F", "displayName": "Keyboard F"}]},
            {"actionId": "Steer", "displayName": "Steer", "runtimeRole": "Gameplay", "valueType": "Axis1D",
             "bindings": [{"device": "Gamepad", "control": "LeftX", "displayName": "Gamepad LeftX"}]},
        ])
        rules = [
            {"actionId": "Tap", "type": "Tap", "inputs": ["Interact"], "durationMs": 180},
            {"actionId": "Hold", "type": "Hold", "inputs": ["Interact"], "durationMs": 180},
            {"actionId": "Pair", "type": "DoubleTap", "inputs": ["Interact"], "durationMs": 180, "windowMs": 250},
            {"actionId": "Both", "type": "Chord", "inputs": ["Interact", "Alt"]},
            {"actionId": "Chain", "type": "Combo", "inputs": ["Alt", "Interact", "Alt"], "windowMs": 350},
        ]
        output = root / "game"
        source["interactions"] = rules
        write_json(path, source)
        result = compile_starter(project, output, "compile-inputs")
        assert result.returncode == 0, result.stderr + result.stdout
        assert artifact(output, "starter-arena.input")["payload"]["interactions"] == rules
        previous = hashes(output)
        for invalid in (rules[0], dict(rules[0], actionId="Interact"), dict(rules[0], inputs=["Tap"]),
                        dict(rules[0], inputs=["Steer"]), dict(rules[0], inputs=["Missing"]),
                        dict(rules[0], durationMs=-1), dict(rules[0], durationMs=0.2),
                        dict(rules[0], durationMs=True), dict(rules[0], durationMs=60001),
                        dict(rules[0], type="DoubleTap"), dict(rules[0], type="Unknown"),
                        dict(rules[3], inputs=["Alt", "Alt"]), dict(rules[3], durationMs=1),
                        dict(rules[4], inputs=["Alt"] * 17), dict(rules[4], windowMs=0)):
            source["interactions"] = [rules[0], invalid] if invalid is rules[0] else [invalid]
            write_json(path, source)
            assert compile_starter(project, output, "compile-inputs").returncode != 0, invalid
            assert hashes(output) == previous


def test_input_multiple_devices_and_strict_controls() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = copy_starter(root)
        source_path = project / "Input/Input.saga.json"
        source = load(source_path)
        bindings = source["actions"][0]["bindings"]
        bindings.reverse()
        write_json(source_path, source)
        output = root / "game"
        result = compile_starter(project, output, "compile-inputs")
        assert result.returncode == 0, result.stderr + result.stdout
        action = artifact(output, "starter-arena.input")["payload"]["actions"][0]
        assert [(b["device"], b["displayLabel"]) for b in action["bindings"]] == [
            ("Keyboard", "E"), ("Gamepad", "South"), ("Mouse", "Left")]
        for device, control in (("Mouse", "South"), ("Gamepad", "E"), ("Keyboard", "X1"),
                                ("Tablet", "Left"), ("Keyboard", "E")):
            bindings.append({"device": device, "control": control, "displayName": f"{device} {control}"})
            write_json(source_path, source)
            assert compile_starter(project, output, "compile-inputs").returncode != 0
            bindings.pop()


def test_runtime_ui_set_is_deterministic_and_strict() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        first_project, second_project = copy_starter(root / "first"), copy_starter(root / "second")
        first, second = root / "first-output", root / "second-output"
        assert compile_starter(first_project, first, "compile-ui").returncode == 0
        assert compile_starter(second_project, second, "compile-ui").returncode == 0
        assert (first / "manifests/current.json").read_bytes() == (second / "manifests/current.json").read_bytes()
        assert (first / "ui/current.json").read_bytes() == (second / "ui/current.json").read_bytes()
        ui = artifact(first, "starter-arena.hud")
        payload = ui["payload"]
        assert ui["artifactType"] == "runtime.ui-set" and ui["schemaVersion"] == 1
        assert payload["prompts"] == [{"actionId": "Interact", "behaviorId": "behavior://project/starter-arena.door-controller",
            "elementId": "interaction-prompt", "entityId": "door-root", "falseLabel": "Open Door",
            "stateKey": "door.target-open", "trueLabel": "Close Door", "visibility": "Always"}]
        for collection in ("documents", "stylesheets", "fonts"):
            for resource in payload[collection]:
                assert resource["path"].startswith("ui/generations/")
                assert "/resources/Content/UI/" in resource["path"]
                assert (first / resource["path"]).read_bytes() == (second / resource["path"]).read_bytes()
                assert resource["hash"] == "sha256:" + hashlib.sha256(
                    (first / resource["path"]).read_bytes()).hexdigest()
        font = payload["fonts"][0]
        assert font["hash"] == "sha256:7da195a74c55bef988d0d48f9508bd5d849425c1770dba5d7bfc6ce9ed848954"

def test_runtime_ui_stylesheet_is_external_authority() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = copy_starter(root)
        before, after = root / "before", root / "after"
        assert compile_starter(project, before, "compile-ui").returncode == 0
        style = project / "Content/UI/HUD/interaction-prompt.rcss"
        style.write_text(style.read_text(encoding="utf-8").replace(
            "rgba(12, 18, 28, 210)", "rgba(220, 20, 20, 255)"), encoding="utf-8")
        assert compile_starter(project, after, "compile-ui").returncode == 0
        before_ui = artifact(before, "starter-arena.hud")
        after_ui = artifact(after, "starter-arena.hud")
        assert before_ui["payload"]["documents"][0]["hash"] == \
            after_ui["payload"]["documents"][0]["hash"]
        assert before_ui["payload"]["stylesheets"][0]["hash"] != \
            after_ui["payload"]["stylesheets"][0]["hash"]
        assert before_ui["contentHash"] != after_ui["contentHash"]

        inline = project / "Content/UI/HUD/interaction-prompt.rml"
        inline.write_text(inline.read_text(encoding="utf-8").replace(
            "</head>", "<style>body { color: red; }</style></head>"), encoding="utf-8")
        rejected = compile_starter(project, root / "inline", "compile-ui")
        assert rejected.returncode == 1
        assert "UI.Source.InlineStyleForbidden" in [
            item["code"] for item in load(root / "inline/compile-result.json")["diagnostics"]]

        inline.write_text("""<rml><head><title>HUD</title></head><body/></rml>\n""",
                          encoding="utf-8")
        unreferenced = compile_starter(project, root / "unreferenced", "compile-ui")
        assert unreferenced.returncode == 1
        assert "UI.Source.StylesheetUnreferenced" in [
            item["code"] for item in
            load(root / "unreferenced/compile-result.json")["diagnostics"]]


def test_runtime_ui_failure_preserves_valid_selectors() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project, output = copy_starter(root), root / "output"
        assert compile_starter(project, output, "compile-ui").returncode == 0
        manifest, ui = output / "manifests/current.json", output / "ui/current.json"
        before_manifest, before_ui = manifest.read_bytes(), ui.read_bytes()
        (project / "Content/UI/HUD/interaction-prompt.rml").unlink()
        assert compile_starter(project, output, "compile-ui").returncode == 1
        assert manifest.read_bytes() == before_manifest and ui.read_bytes() == before_ui
        assert "Project.Reference.Missing" in [item["code"] for item in
            load(output / "compile-result.json")["diagnostics"]]

def test_arena_rush_assets_inputs_and_composite_ui_compile() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH, project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "ArenaRush.sagaproj"
        for command in ("compile-assets", "compile-inputs", "compile-ui"):
            first = root / f"{command}-first"
            second = root / f"{command}-second"
            assert run_cli(command, "--project", str(manifest), "--out", str(first)).returncode == 0
            assert run_cli(command, "--project", str(manifest), "--out", str(second)).returncode == 0
            assert (first / "manifests/current.json").read_bytes() == (
                second / "manifests/current.json"
            ).read_bytes()
        ui = artifact(root / "compile-ui-first", "arena-rush.ui")
        documents = {doc["documentId"]: doc["visibility"]["equalsAny"] for doc in ui["payload"]["documents"]}
        assert documents == {
            "arena-rush.main-menu.document": ["PreStart"],
            "arena-rush.hud.document": ["Armed", "Running"],
            "arena-rush.pause.document": ["Suspended"],
            "arena-rush.results.document": ["Won", "Timeout"],
        }
        assert len(ui["payload"]["stylesheets"]) == 5
        assert len(ui["payload"]["templates"]) == 1
        assert len(ui["payload"]["fonts"]) == 1
        assert ui["schemaVersion"] == 2
        image, = ui["payload"]["images"]
        assert image["sourceId"] == "arena-rush.hud.energy"
        assert image["path"].endswith("/Content/UI/HUD/energy.dds")
        cooked = (root / "compile-ui-first" / image["path"]).read_bytes()
        assert image["hash"] == "sha256:" + hashlib.sha256(cooked).hexdigest()
        assert cooked[:4] == b"DDS " and len(cooked) == 128 + 64 * 64 * 4
        assert struct.unpack_from("<II", cooked, 12) == (64, 64)
        assert cooked[131] == 0 and cooked[128 + (32 * 64 + 32) * 4:][:4] == b"\xff" * 4
        assert len(ui["payload"]["textBindings"]) == 9
        assert ui["payload"]["progressBindings"] == [{
            "behaviorId": "behavior://arena-rush/game-mode", "documentId": "arena-rush.hud.document",
            "elementId": "hud-energy", "entityId": "game-mode", "stateKey": "challenge.energy",
        }]
        labels = ui["payload"]["inputLabelBindings"]
        assert len(labels) == 6 and all(label["activateOnClick"] for label in labels)
        input_artifact = artifact(root / "compile-inputs-first", "arena-rush.input")
        assert [item["actionId"] for item in input_artifact["payload"]["actions"]] == [
            "Exit", "Mobility", "Move", "Restart", "Resume", "StartChallenge",
        ]
        assert input_artifact["payload"]["interactions"] == [
            {"actionId": "Dash", "type": "Tap", "inputs": ["Mobility"], "durationMs": 220},
            {"actionId": "Sprint", "type": "Hold", "inputs": ["Mobility"], "durationMs": 220},
        ]
        actions = {item["actionId"]: item for item in input_artifact["payload"]["actions"]}
        for action_id, control in {"StartChallenge": "Start", "Resume": "South",
                                   "Restart": "West", "Exit": "Select"}.items():
            bindings = actions[action_id]["bindings"]
            assert [item["device"] for item in bindings] == ["Keyboard", "Gamepad"]
            assert bindings[1]["displayLabel"] == control
        move = actions["Move"]
        assert move["valueType"] == "Axis2D"
        assert [b.get("direction") for b in move["bindings"][:4]] == [
            "NegativeX", "PositiveX", "PositiveY", "NegativeY"]
        assert move["bindings"][4]["processor"] == {"deadZone": 0.16, "saturation": 0.96, "exponent": 1.25}

def test_ui_image_cook_filters_and_invalid_input_preserve_last_generation() -> None:
    def chunk(name: bytes, payload: bytes) -> bytes:
        return (struct.pack(">I", len(payload)) + name + payload +
                struct.pack(">I", zlib.crc32(name + payload)))

    def png(rows: bytes, width: int = 2, color: int = 2) -> bytes:
        header = struct.pack(">IIBBBBB", width, 5, 8, color, 0, 0, 0)
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))

    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH, project, ignore=shutil.ignore_patterns("Build"))
        image = project / "Content/UI/HUD/energy.png"
        output = root / "output"
        args = ("compile-ui", "--project", str(project / "ArenaRush.sagaproj"), "--out", str(output))
        # All five RGB row filters reconstruct two pixels of intensity 10 and 20.
        rows = bytes([0, 10, 10, 10, 20, 20, 20,
                      1, 10, 10, 10, 10, 10, 10,
                      2, 0, 0, 0, 0, 0, 0,
                      3, 5, 5, 5, 5, 5, 5,
                      4, 0, 0, 0, 0, 0, 0])
        image.write_bytes(png(rows))
        assert run_cli(*args).returncode == 0
        record, = artifact(output, "arena-rush.ui")["payload"]["images"]
        assert (output / record["path"]).read_bytes()[128:] == bytes([10, 10, 10, 255, 20, 20, 20, 255]) * 5
        manifest = output / "manifests/current.json"
        selector = output / "ui/current.json"
        previous = manifest.read_bytes(), selector.read_bytes()
        for invalid in (b"bad", png(rows)[:-1], png(rows, width=4097), png(rows, color=3),
                        png(rows[:-1]), png(rows + b"\0"), png(b"\5" + rows[1:]),
                        png(rows)[:-4] + bytes(4)):
            image.write_bytes(invalid)
            assert run_cli(*args).returncode == 1
            assert "UI.Source.ImageInvalid" in [d["code"] for d in load(output / "compile-result.json")["diagnostics"]]
            assert (manifest.read_bytes(), selector.read_bytes()) == previous
        image.write_bytes(png(rows))
        hud = project / "Content/UI/HUD/hud.rml"
        hud.write_text(hud.read_text(encoding="utf-8").replace("energy.dds", "unknown.dds"), encoding="utf-8")
        assert run_cli(*args).returncode == 1
        assert "UI.Source.ImageUndeclared" in [d["code"] for d in load(output / "compile-result.json")["diagnostics"]]
        assert (manifest.read_bytes(), selector.read_bytes()) == previous


def test_progress_is_optional_and_cannot_steal_a_label_or_another_entity() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH, project, ignore=shutil.ignore_patterns("Build"))
        source = project / "Content/UI/runtime.ui.json"
        config = load(source)
        progress = config.pop("progressBindings")[0]
        write_json(source, config)
        output = root / "compiled"
        args = ("compile-ui", "--project", str(project / "ArenaRush.sagaproj"), "--out", str(output))
        assert run_cli(*args).returncode == 0
        assert "progressBindings" not in artifact(output, "arena-rush.ui")["payload"]
        previous = (output / "manifests/current.json").read_bytes()
        for invalid in (False, [progress, progress], [dict(progress, elementId="hud-phase")],
                        [dict(progress, documentId="missing")], [dict(progress, entityId="other")]):
            write_json(source, dict(config, progressBindings=invalid))
            assert run_cli(*args).returncode == 1
            assert (output / "manifests/current.json").read_bytes() == previous


def test_arena_rush_multi_surface_package_generation_is_exact() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH, project, ignore=shutil.ignore_patterns("Build"))
        manifest = load(project / "ArenaRush.sagaproj")
        manifest["dependencies"].append({
            "modules": ["physics.highlevel", "physics.lowlevel"],
            "packageId": "com.saga.physics",
            "version": "0.0.11",
        })
        write_json(project / "ArenaRush.sagaproj", manifest)
        output = root / "output"
        result = run_cli(
            "resolve",
            "--project", str(project / "ArenaRush.sagaproj"),
            "--engine-root", str(REPO_ROOT),
            "--lock", str(output / "SagaPackage.lock"),
            "--generated-out", str(output / "generated"),
            "--runtime-bridge", str(RUNTIME_BRIDGE),
            "--out", str(output / "resolve-report.json"),
        )
        assert result.returncode == 0, result.stderr + result.stdout
        lock = load(output / "SagaPackage.lock")
        assert [item["packageId"] for item in lock["packages"]] == [
            "com.saga.gameplay.foundation",
            "com.saga.physics",
        ]
        current = load(output / "generated/manifests/current.json")
        generation = output / "generated/generations" / current["generationId"][:16]
        surfaces = load(generation / "api_surfaces_v1.json")["surfaces"]
        assert [item["artifactId"] for item in surfaces] == [
            "com.saga.gameplay.foundation.api-surface",
            "com.saga.physics.highlevel-api-surface",
            "com.saga.physics.lowlevel-api-surface",
        ]
        payload = json.dumps(lock, sort_keys=True)
        for forbidden in ("com.saga.net", "ArenaRush", "EnergyCore"):
            assert forbidden not in payload
        descriptors = [
            load(REPO_ROOT / "Engine/Distribution/Packages/"
                 "com.saga.physics/0.0.11/api/physics.highlevel.surface.json"),
            load(REPO_ROOT / "Engine/Distribution/Packages/"
                 "com.saga.physics/0.0.11/api/physics.lowlevel.surface.json"),
        ]
        assert [descriptor["module"] for descriptor in descriptors] == [
            "physics.highlevel", "physics.lowlevel",
        ]
        for descriptor in descriptors:
            identities = [api["apiId"] for api in descriptor["apis"]]
            assert identities and len(identities) == len(set(identities))
            assert descriptor["runtimeReadiness"] == "RuntimeBacked"
            assert any(api["blockProjection"] == "Supported" for api in descriptor["apis"])

        engine_root = root / "engine"
        distribution = engine_root / "Engine/Distribution"
        shutil.copytree(REPO_ROOT / "Engine/Distribution", distribution)
        surface_path = (
            distribution / "Packages/com.saga.physics/0.0.11/"
            "api/physics.highlevel.surface.json"
        )
        surface = load(surface_path)
        surface["runtimeReadiness"] = "Imaginary"
        write_json(surface_path, surface)
        rejected = run_cli(
            "resolve",
            "--project", str(project / "ArenaRush.sagaproj"),
            "--engine-root", str(engine_root),
            "--lock", str(root / "bad/SagaPackage.lock"),
            "--generated-out", str(root / "bad/generated"),
            "--runtime-bridge", str(RUNTIME_BRIDGE),
            "--out", str(root / "bad/report.json"),
        )
        assert rejected.returncode == 1
        assert "Package.Resolve.ApiSurfaceInvalid" in [
            item["code"] for item in load(root / "bad/report.json")["diagnostics"]
        ]


def test_ui_localization_preserves_fallback_and_rejects_invalid_targets_and_formats() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH, project, ignore=shutil.ignore_patterns("Build"))
        source = project / "Content/UI/runtime.ui.json"
        config = load(source)
        messages = config["localization"]["messages"]
        title = "arena-rush.main-menu.document/challenge-title"
        del messages[title]["tr"]
        output = root / "compiled"
        args = ("compile-ui", "--project", str(project / "ArenaRush.sagaproj"), "--out", str(output))
        write_json(source, config)
        assert run_cli(*args).returncode == 0
        payload = artifact(output, "arena-rush.ui")["payload"]
        assert payload["localization"] == config["localization"]
        before = (output / "manifests/current.json").read_bytes()
        for key, invalid in [(title, {"tr": "Eksik"}), ("missing/label", {"en": "missing"}),
                             ("arena-rush.hud.document/hud-time", {"en": "{value:minutes}"}),
                             ("arena-rush.hud.document/hud-active", {"en": "{value:core|}"}),
                             ("arena-rush.main-menu.document/start-key", {"en": "{value}"})]:
            write_json(source, dict(config, localization={
                "defaultLanguage": "en", "messages": {key: invalid}}))
            result = run_cli(*args)
            assert result.returncode == 1, result.stdout + result.stderr
            assert (output / "manifests/current.json").read_bytes() == before


def test_click_requires_an_explicit_unique_button() -> None:
    with tempfile.TemporaryDirectory() as folder:
        project = Path(folder) / "ArenaRush"
        shutil.copytree(ARENA_RUSH, project, ignore=shutil.ignore_patterns("Build"))
        config = project / "Content/UI/runtime.ui.json"
        source = load(config)
        args = ("compile-ui", "--project", str(project / "ArenaRush.sagaproj"),
                "--out", str(Path(folder) / "cooked"))
        label = source["inputLabelBindings"][0]
        for field, value in (("activateOnClick", "true"), ("elementId", "challenge-title"),
                             ("elementId", "menu-exit-key"), ("elementId", "missing")):
            original = label[field]
            label[field] = value
            write_json(config, source)
            assert run_cli(*args).returncode != 0
            label[field] = original
        del label["activateOnClick"]
        write_json(config, source)
        assert run_cli(*args).returncode == 0


def test_projects_share_rows_but_own_their_palette() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        hashes = []
        for name, screen in (("ArenaRush", "arena-rush.ui"), ("CoinRushArena", "coin-rush-arena.ui")):
            project = root / name
            shutil.copytree(REPO_ROOT / "Samples" / name, project, ignore=shutil.ignore_patterns("Build"))
            out = root / (name + "-cooked")
            args = ("compile-ui", "--project", str(project / (name + ".sagaproj")), "--out", str(out))
            result = run_cli(*args)
            assert result.returncode == 0, result.stdout + result.stderr
            payload = artifact(out, screen)["payload"]
            resources = {Path(item["path"]).name: item for group in ("templates", "stylesheets", "documents")
                         for item in payload[group]}
            for key in ("mark.rml", "rows.rcss", "theme.rcss"):
                item = resources[key]
                assert item["hash"] == "sha256:" + hashlib.sha256((out / item["path"]).read_bytes()).hexdigest()
            hashes.append(tuple(resources[key]["hash"] for key in ("mark.rml", "rows.rcss", "theme.rcss")))
            theme = project / "Content/UI/theme.rcss"
            theme.write_text(theme.read_text(encoding="utf-8") + "\nbody { --row-gap: 7dp; }\n", encoding="utf-8")
            assert run_cli(*args).returncode == 0
            updated = artifact(out, screen)["payload"]
            assert updated["aggregateManifestHash"] != payload["aggregateManifestHash"]
            assert [d["hash"] for d in updated["documents"]] == [d["hash"] for d in payload["documents"]]
        assert hashes[0][:2] == hashes[1][:2] and hashes[0][2] != hashes[1][2]


def test_template_dependencies_are_verified_per_document() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "ArenaRush"
        shutil.copytree(ARENA_RUSH, project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "ArenaRush.sagaproj"
        ui = project / "Content/UI"
        config = ui / "runtime.ui.json"
        template = ui / "panel.rml"
        meta, data = load(manifest), load(config)
        meta["uiDocuments"].append({"id": "arena-rush.panel", "kind": "rml", "path": "Content/UI/panel.rml"})
        data["templates"].append({"path": "panel.rml"})
        write_json(manifest, meta)
        write_json(config, data)
        hud = ui / "HUD/hud.rml"
        hud.write_text(hud.read_text(encoding="utf-8").replace(
            "../@saga/mark.rml", "../panel.rml").replace('src="saga-mark"', 'src="panel"'), encoding="utf-8")
        source = ('<template name="panel"><head><link type="text/template" href="@saga/mark.rml"/>'
                  '</head><body><template src="saga-mark"/></body></template>')
        template.write_text(source, encoding="utf-8")
        out = root / "cooked"
        args = ("compile-ui", "--project", str(manifest), "--out", str(out))
        assert run_cli(*args).returncode == 0
        before = (out / "manifests/current.json").read_bytes()
        theme = ui / "theme.rcss"
        for change, code in (
            (source.replace("@saga/mark.rml", "missing.rml"), "TemplateUndeclared"),
            (source.replace("@saga/mark.rml", "panel.rml"), "TemplateCycle"),
            (source.replace("@saga/mark.rml", "../../../outside.rml"), "PathInvalid"),
            (source.replace('src="saga-mark"', 'src="missing"'), "TemplateMissing"),
            (source.replace("<body>", '<body><div id="duplicate"/>'), "DuplicateTarget"),
            (source.replace("<body>", '<body><img src="unknown.dds"/>'), "ImageUndeclared"),
            (source, "ThemeValueMissing"),
        ):
            template.write_text(change, encoding="utf-8")
            if code == "ThemeValueMissing":
                theme.write_text(theme.read_text(encoding="utf-8").replace("--row-accent", "--other"),
                                 encoding="utf-8")
            assert run_cli(*args).returncode == 1
            errors = load(out / "compile-result.json")["diagnostics"]
            assert any(item["code"] == "UI.Source." + code and ":" in item["path"] for item in errors), errors
            assert (out / "manifests/current.json").read_bytes() == before


TESTS = (test_input_rebind_changes_only_input_artifact,
         test_input_contexts_scope_conflicts_and_preserve_priority,
         test_touch_controls_require_matching_value_types,
         test_typed_input_rejects_inconsistent_bindings_and_processor_ranges,
         test_interactions_validate_button_references_and_timing,
         test_input_multiple_devices_and_strict_controls,
         test_runtime_ui_set_is_deterministic_and_strict,
         test_runtime_ui_stylesheet_is_external_authority,
         test_runtime_ui_failure_preserves_valid_selectors,
         test_arena_rush_assets_inputs_and_composite_ui_compile,
         test_arena_rush_multi_surface_package_generation_is_exact,
         test_ui_localization_preserves_fallback_and_rejects_invalid_targets_and_formats,
         test_click_requires_an_explicit_unique_button,
         test_projects_share_rows_but_own_their_palette,
         test_template_dependencies_are_verified_per_document)


def test_the_engine_values_panel_needs_no_project_ui_files() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "CoinRushArena"
        shutil.copytree(REPO_ROOT / "Samples/CoinRushArena", project, ignore=shutil.ignore_patterns("Build"))
        game = "behavior://project/coin-rush-arena.coin-rush-game"
        config = project / "Content/UI/runtime.ui.json"
        write_json(config, {
            "documents": [{
                "documentId": "saga.values", "path": "@saga/values.rml",
                "visibility": {"behaviorId": game, "entityId": "game", "stateKey": "coin-rush.round",
                               "valueType": "String", "equalsAny": ["Waiting", "Countdown", "Running", "Finished"]},
            }],
            "fonts": [{"family": "DejaVu Sans", "path": "@saga/DejaVuSans.ttf"}],
            "inputLabelBindings": [],
            "schemaVersion": 2,
            "screenId": "coin-rush-arena.ui",
            "stylesheets": [{"path": "@saga/values.rcss"}],
            "textBindings": [{"behaviorId": game, "documentId": "saga.values", "elementId": "saga-value-1",
                              "entityId": "game", "format": "time: {value}", "stateKey": "coin-rush.time",
                              "valueType": "String"}],
        })
        manifest = project / "CoinRushArena.sagaproj"
        data = load(manifest)
        data["uiDocuments"] = [item for item in data["uiDocuments"] if item["kind"] == "ui-config"]
        write_json(manifest, data)
        out = root / "cooked"
        result = run_cli("compile-ui", "--project", str(manifest), "--out", str(out))
        assert result.returncode == 0, result.stdout + result.stderr
        payload = artifact(out, "coin-rush-arena.ui")["payload"]
        [document] = payload["documents"]
        assert document["documentId"] == "saga.values"
        [font] = payload["fonts"]
        assert font["family"] == "DejaVu Sans"
        assert font["hash"] == "sha256:" + hashlib.sha256((out / font["path"]).read_bytes()).hexdigest()
        assert payload["inputLabelBindings"] == []

        # The panel's lines are its own: a binding to a line it lacks is refused.
        source = load(config)
        source["textBindings"][0]["elementId"] = "saga-value-9"
        source["documents"][0]["documentId"] = "my.values"
        write_json(config, source)
        refused = run_cli("compile-ui", "--project", str(manifest), "--out", str(root / "refused"))
        assert refused.returncode != 0
        assert "UI.Source.ComponentInvalid" in refused.stdout + refused.stderr


def test_the_ui_package_screen_needs_no_project_ui_files() -> None:
    """The UI package's screen, menu and buttons are engine files, like the values panel."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "CoinRushArena"
        shutil.copytree(REPO_ROOT / "Samples/CoinRushArena", project, ignore=shutil.ignore_patterns("Build"))
        screen = "behavior://project/game-screen"

        def shown_by(key: str) -> dict[str, object]:
            return {"behaviorId": screen, "entityId": "screen", "stateKey": key,
                    "valueType": "String", "equalsAny": ["shown"]}

        def text(document: str, element: str, key: str) -> dict[str, str]:
            return {"behaviorId": screen, "documentId": document, "elementId": element, "entityId": "screen",
                    "format": "{value}", "stateKey": key, "valueType": "String"}

        config = project / "Content/UI/runtime.ui.json"
        write_json(config, {
            "documents": [
                {"documentId": "saga.ui", "path": "@saga/ui.rml", "visibility": shown_by("saga.ui")},
                {"documentId": "saga.ui.menu", "path": "@saga/ui-menu.rml", "visibility": shown_by("saga.ui.menu")},
                {"documentId": "saga.ui.talk", "path": "@saga/ui-talk.rml", "visibility": shown_by("saga.ui.talk")},
                {"documentId": "saga.ui.bar-1", "path": "@saga/ui-bar-1.rml",
                 "visibility": shown_by("saga.ui.bar-1.shown")},
                {"documentId": "saga.ui.button-1", "path": "@saga/ui-button-1.rml",
                 "visibility": shown_by("saga.ui.button-1")},
            ],
            "fonts": [{"family": "DejaVu Sans", "path": "@saga/DejaVuSans.ttf"}],
            "inputLabelBindings": [{"actionId": "Jump", "activateOnClick": True, "documentId": "saga.ui.button-1",
                                    "elementId": "saga-ui-button", "format": "{label}: Jump"}],
            "progressBindings": [{"behaviorId": screen, "documentId": "saga.ui.bar-1",
                                  "elementId": "saga-ui-bar-fill-" + color, "entityId": "screen",
                                  "stateKey": "saga.ui.bar-1." + color}
                                 for color in ("white", "yellow", "red", "green", "blue", "black")],
            "schemaVersion": 2,
            "screenId": "coin-rush-arena.ui",
            "stylesheets": [{"path": "@saga/ui.rcss"}],
            "textBindings": [text("saga.ui", "saga-ui-title-white-normal", "saga.ui.title.white.normal"),
                             text("saga.ui", "saga-ui-countdown", "saga.ui.countdown"),
                             text("saga.ui.menu", "saga-ui-menu-title", "saga.ui.menu.title"),
                             text("saga.ui.talk", "saga-ui-talk-text", "saga.ui.talk.text"),
                             text("saga.ui.bar-1", "saga-ui-bar-name", "saga.ui.bar-1.name")],
        })
        manifest = project / "CoinRushArena.sagaproj"
        data = load(manifest)
        data["uiDocuments"] = [item for item in data["uiDocuments"] if item["kind"] == "ui-config"]
        write_json(manifest, data)
        out = root / "cooked"
        result = run_cli("compile-ui", "--project", str(manifest), "--out", str(out))
        assert result.returncode == 0, result.stdout + result.stderr
        payload = artifact(out, "coin-rush-arena.ui")["payload"]
        assert [item["documentId"] for item in payload["documents"]] == [
            "saga.ui", "saga.ui.menu", "saga.ui.talk", "saga.ui.bar-1", "saga.ui.button-1"]
        assert len(payload["progressBindings"]) == 6
        [label] = payload["inputLabelBindings"]
        assert label["documentId"] == "saga.ui.button-1" and label["activateOnClick"] is True

        # A shared document keeps its own documentId, so its screen state has one name.
        source = load(config)
        source["documents"][4]["documentId"] = "my.button"
        source["inputLabelBindings"][0]["documentId"] = "my.button"
        write_json(config, source)
        refused = run_cli("compile-ui", "--project", str(manifest), "--out", str(root / "refused"))
        assert refused.returncode != 0
        assert "UI.Source.ComponentInvalid" in refused.stdout + refused.stderr


TESTS = TESTS + (test_the_ui_package_screen_needs_no_project_ui_files,)
