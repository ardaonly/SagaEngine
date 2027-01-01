# SPDX-License-Identifier: MPL-2.0
"""The Camera package through the worker and the Blocks palette."""
from __future__ import annotations

from .support.environment import *
from .support.worker import *
from .test_language_service import _package_snapshot, _request, _run, _sha256_text

HERO = """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class CameraHero : SagaBehavior
{
    public override void OnStart()
    {
        CameraRig.SetFieldOfView(75);
        Camera.ThirdPerson(5, 2);
        Camera.LookAt("Boss", 2);
        Camera.KeepInView("Boss");
        Camera.KeepInView(Self);
    }
    public override void OnUpdate(float dt)
    {
        Camera.TurnWithInput();
        Camera.WalkWithInput(5, 0);
    }
}
"""


def test_camera_package_asks_for_what_it_uses() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        script = project / "Scripts" / "CameraHero.cs"
        script.write_text(HERO, encoding="utf-8")
        manifest_path = project / "StarterArena.sagaproj"
        base = json.loads(manifest_path.read_text(encoding="utf-8"))

        def work(name: str, modules: list[str]) -> tuple[int, dict]:
            intent = json.loads(json.dumps(base))
            if modules:
                intent["dependencies"].append({"modules": modules, "packageId": "com.saga.camera",
                                               "version": "0.0.11"})
            manifest_path.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            request = prepare_worker_request(root / "work", project, root / "output", name)
            result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                             "--progress", str(request[2]))
            return result.returncode, json.loads(request[1].read_text(encoding="utf-8"))

        # Without the low level its settings stay out of reach.
        code, report = work("camera-high", ["camera.highlevel"])
        disabled = [item["message"] for item in report["diagnostics"]
                    if item["code"] == "Script.PackageVisibility.DisabledModule"]
        assert code == 1 and disabled and all("camera.lowlevel" in message for message in disabled), report

        code, report = work("camera-both", ["camera.highlevel", "camera.lowlevel"])
        assert code == 0, report
        _, artifacts = read_current_artifacts(root / "output")
        hero, = (item for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]
                 if item["declaringType"] == "StarterArena.CameraHero")
        assert {"World.Camera.Control", "World.Transform.ReadWrite", "World.Physics.ReadWrite",
                "Gameplay.Input.Read", "Gameplay.World.FindEntity"} <= set(hero["capabilities"]), hero
        assert hero["entityIds"] == ["Boss"]
        # A walk that never jumps reads no jump key.
        assert '"Look"' in json.dumps(hero) and '"Move"' in json.dumps(hero)
        assert '"Jump"' not in json.dumps(hero)

        script.write_text(HERO.replace('KeepInView("Boss")', "KeepInView(GetType().Name)"), encoding="utf-8")
        code, report = work("camera-name", ["camera.highlevel", "camera.lowlevel"])
        assert code == 1 and any(item["code"] == "Script.Worker.EntityIdNotConstant"
                                 for item in report["diagnostics"]), report


def test_camera_package_blocks_read_in_both_levels() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-camera-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root, extra_modules={
            "com.saga.camera": ["camera.highlevel", "camera.lowlevel"]})
        source = ("using SagaEngine.Scripting;\n"
                  "public sealed class Hero : SagaBehavior\n{\n"
                  "    public override void OnStart()\n    {\n"
                  "        Camera.Follow();\n        Camera.KeepInView(\"boss\");\n        Camera.Shake(1, 2);\n"
                  "        Camera.TurnWithInput(0.2f);\n        CameraRig.SetCollision(false);\n    }\n}\n")
        identity = {"documentId": "hero", "documentVersion": 1}
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Hero.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity,
                     payload={"sourceText": source, "sourceHash": _sha256_text(source)}),
            _request(5, "shutdown", root)])
        assert code == 0, stderr
        projection, = (item["payload"] for item in responses if item.get("requestId") == 4)
        assert projection["libraryDiagnostics"] == []
        blocks = {item["templateId"].split("(")[0].rsplit(".", 2)[-2] + "." +
                  item["templateId"].split("(")[0].rsplit(".", 1)[-1]: item
                  for item in projection["palette"] if "ScriptCamera" in item["templateId"]}
        assert {name.split(".")[1] for name in blocks} == {
            "Follow", "ThirdPerson", "FirstPerson", "StopFollowing", "TurnWithInput", "WalkWithInput", "Shake",
            "Zoom", "LookAt", "Turn", "SetSmoothing", "SetDeadZone", "SetFieldOfView", "SetPitchLimits",
            "SetCollision", "SetCollisionLayers", "KeepInView", "StopKeepingInView", "SetBounds", "ClearBounds",
            "SetFraming"}, sorted(blocks)
        assert blocks["ScriptCamera.Follow"]["code"] == "Camera.Follow();"
        assert blocks["ScriptCamera.WalkWithInput"]["category"] == "Motion"
        assert blocks["ScriptCamera.Shake"]["category"] == "Looks"
        assert all((item["level"] == "Low") == name.startswith("ScriptCameraRig.")
                   for name, item in blocks.items())
        # The settings report whether they worked and are still commands, not questions.
        assert not any(item["container"] for item in blocks.values())


TESTS = (test_camera_package_asks_for_what_it_uses, test_camera_package_blocks_read_in_both_levels)
