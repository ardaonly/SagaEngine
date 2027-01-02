# SPDX-License-Identifier: MPL-2.0
"""The physical Webcam is independent from the scene Camera and Graphics."""
from __future__ import annotations

import json
import shutil
import tempfile
from pathlib import Path

from .support.environment import PROJECT, STARTER_ROOT, run_cli
from .support.worker import prepare_worker_request, read_current_artifacts
from .test_language_service import _package_snapshot, _request, _run, _sha256_text
from .test_save_package import build_player

SOURCE = """using SagaEngine.Scripting;
namespace StarterArena;

public sealed class Wave : SagaBehavior
{
    public override void OnStart()
    {
        Webcam.Enable();
        Webcam.Show(75, 5, 20);
        Webcam.SetMirrored(true);
    }

    public override void OnUpdate(float dt)
    {
        if (Webcam.MotionOnLeft(5))
        {
            Webcam.Hide();
        }
    }
}

public sealed class Meter : SagaBehavior
{
    public override void OnUpdate(float dt) => _ = Webcam.Brightness + Webcam.Motion;
}
"""


def test_webcam_worker_and_bridge() -> None:
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "Wave.cs").write_text(SOURCE, encoding="utf-8")
        manifest = project / "StarterArena.sagaproj"
        base = json.loads(manifest.read_bytes())
        for package in ("camera", "webcam"):
            intent = json.loads(json.dumps(base))
            intent["dependencies"].append({"packageId": "com.saga." + package,
                "modules": [package + ".highlevel"], "version": base["dependencies"][0]["version"]})
            manifest.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            request, result, progress, _ = prepare_worker_request(root / "work", project, root / "output", package)
            process = run_cli("worker", "--request", str(request), "--result", str(result),
                              "--progress", str(progress))
            diagnostics = json.loads(result.read_bytes())["diagnostics"]
            if package == "camera":
                assert process.returncode == 1 and any(d["code"] == "Script.PackageVisibility.DisabledModule"
                    and "webcam.highlevel" in d["message"] for d in diagnostics), diagnostics
            else:
                assert process.returncode == 0, diagnostics
        _, artifacts = read_current_artifacts(root / "output")
        caps = {item["declaringType"]: set(item["capabilities"])
                for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        for name in ("Wave", "Meter"):
            used = caps["StarterArena." + name]
            assert "Device.Webcam" in used, caps
            assert not used.intersection({"World.Camera.Control", "World.Graphics.Control", "World.Audio.Microphone"})
        play = build_player(root, PROJECT.parent / "tests/fixtures/webcam/WebcamHost.cs")
        play()


def test_webcam_blocks() -> None:
    for enabled in (False, True):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            modules = {"com.saga.camera": ["camera.highlevel"]}
            if enabled:
                modules["com.saga.webcam"] = ["webcam.highlevel"]
            payload, _ = _package_snapshot(root, extra_modules=modules)
            identity = {"documentId": "wave", "documentVersion": 1}
            source = SOURCE if enabled else "using SagaEngine.Scripting; public class Wave : SagaBehavior {}"
            responses, stderr, code = _run([
                _request(1, "initialize", root),
                _request(2, "project/open", root, payload=payload),
                _request(3, "document/open", root, **identity,
                         payload={"path": str(root / "Wave.cs"), "text": source}),
                _request(4, "blocks/projection", root, **identity,
                         payload={"sourceText": source, "sourceHash": _sha256_text(source)}),
                _request(5, "shutdown", root)])
            assert code == 0, stderr
            projection, = (r["payload"] for r in responses if r.get("requestId") == 4)
            assert not [d for d in projection["libraryDiagnostics"] if "ScriptWebcam" in d.get("api", "")]
            assert any("ScriptCamera." in b["templateId"] for b in projection["palette"])
            prefix = "api:M:SagaEngine.Scripting.ScriptWebcam."
            blocks = {b["templateId"][len(prefix):].split("(")[0]: b for b in projection["palette"]
                      if b["templateId"].startswith(prefix)}
            for value in ("Webcam.Motion", "Webcam.Brightness"):
                assert any(v["code"] == value for v in projection["values"]) == enabled
            if not enabled:
                assert not blocks
                continue
            assert {name for name, b in blocks.items() if b["container"]} == {
                "IsReady", "IsUnavailable", "IsDark", "MotionAbove", "MotionOnLeft", "MotionOnRight"}
            assert blocks["Enable"]["category"] == "Detect"
            assert blocks["Show"]["category"] == "Looks"
            assert blocks["Show"]["code"] == "Webcam.Show({0}, {1}, {2});"
            assert {"Hide", "Disable", "SetMirrored"} <= blocks.keys()
            start = projection["behaviors"][0]["events"][0]["blocks"]
            assert [b["templateId"] for b in start] == [blocks[n]["templateId"] for n in ("Enable", "Show", "SetMirrored")]


TESTS = (test_webcam_worker_and_bridge, test_webcam_blocks)
