# SPDX-License-Identifier: MPL-2.0
"""Extra game windows use a local capability and the existing graphics callback."""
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

public sealed class Views : SagaBehavior
{
    public override void OnStart()
    {
        Windows.Open(1, 480, 320);
        Windows.SetCamera(1, "main-camera");
        Windows.Move(1, -100, 40);
        Windows.SetOpacity(1, .5f);
        Windows.SetBorderless(1, true);
    }

    public override void OnUpdate(float dt)
    {
        if (Windows.IsReady(1) && Windows.Width(1) == 480)
        {
            Windows.UseMainCamera(1);
            Windows.Close(1);
        }
    }
}
"""


def test_windows_worker_and_bridge() -> None:
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "Views.cs").write_text(SOURCE, encoding="utf-8")
        manifest = project / "StarterArena.sagaproj"
        base = json.loads(manifest.read_bytes())
        for package in ("camera", "windows"):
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
                    and "windows.highlevel" in d["message"] for d in diagnostics), diagnostics
            else:
                assert process.returncode == 0, diagnostics
        _, artifacts = read_current_artifacts(root / "output")
        caps = {item["declaringType"]: set(item["capabilities"])
                for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        used = caps["StarterArena.Views"]
        assert {"Runtime.Windows", "Gameplay.World.FindEntity"} <= used, caps
        assert not used.intersection({"World.Camera.Control", "World.Graphics.Control", "Device.Webcam"})
        play = build_player(root, PROJECT.parent / "tests/fixtures/windows/WindowsHost.cs")
        play()


def test_windows_blocks() -> None:
    for enabled in (False, True):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            modules = {"com.saga.camera": ["camera.highlevel"]}
            if enabled:
                modules["com.saga.windows"] = ["windows.highlevel"]
            payload, _ = _package_snapshot(root, extra_modules=modules)
            identity = {"documentId": "views", "documentVersion": 1}
            source = SOURCE if enabled else "using SagaEngine.Scripting; public class Views : SagaBehavior {}"
            responses, stderr, code = _run([
                _request(1, "initialize", root),
                _request(2, "project/open", root, payload=payload),
                _request(3, "document/open", root, **identity,
                         payload={"path": str(root / "Views.cs"), "text": source}),
                _request(4, "blocks/projection", root, **identity,
                         payload={"sourceText": source, "sourceHash": _sha256_text(source)}),
                _request(5, "shutdown", root)])
            assert code == 0, stderr
            projection, = (r["payload"] for r in responses if r.get("requestId") == 4)
            assert not projection["libraryDiagnostics"], projection["libraryDiagnostics"]
            assert any("ScriptCamera." in b["templateId"] for b in projection["palette"])
            prefix = "api:M:SagaEngine.Scripting.ScriptWindows."
            blocks = {b["templateId"][len(prefix):].split("(")[0]: b for b in projection["palette"]
                      if b["templateId"].startswith(prefix)}
            for value in ("X", "Y", "Width", "Height", "Opacity"):
                assert any(v["code"] == f"Windows.{value}(1)" for v in projection["values"]) == enabled
            if not enabled:
                assert not blocks
                continue
            assert {name for name, b in blocks.items() if b["container"]} == {
                "IsAvailable", "IsOpen", "IsReady", "HasPosition", "IsFocused", "IsBorderless"}
            assert blocks["Open"]["code"] == "Windows.Open({0}, {1}, {2});"
            assert {"Close", "Resize", "SetCamera", "UseMainCamera", "Move", "SetOpacity", "SetBorderless"} <= blocks.keys()
            start = projection["behaviors"][0]["events"][0]["blocks"]
            assert [b["templateId"] for b in start] == [
                blocks[n]["templateId"] for n in ("Open", "SetCamera", "Move", "SetOpacity", "SetBorderless")]


TESTS = (test_windows_worker_and_bridge, test_windows_blocks)
