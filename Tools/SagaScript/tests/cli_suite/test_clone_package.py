# SPDX-License-Identifier: MPL-2.0
"""Check Clone module isolation, event analysis, Visual Blocks and the bridge lifecycle."""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

from .support.environment import PROJECT, STARTER_ROOT, run_cli
from .support.worker import prepare_worker_request, read_current_artifacts
from .test_language_service import _package_snapshot, _request, _run, _sha256_text
from .test_save_package import build_player

FIXTURE = PROJECT.parent / "tests/fixtures/clone"


def test_clone_runtime():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "StarterArena.sagaproj"
        intent = json.loads(manifest.read_text(encoding="utf-8"))
        behavior = project / "Scripts/Family.cs"
        for mode in ("disabled", "high_only", "runtime"):
            if mode == "disabled":
                behavior.write_text("using SagaEngine.Scripting;\npublic sealed class DisabledClone : SagaBehavior"
                                    " { public override void OnCloneStart() { } }\n", encoding="utf-8")
            elif mode == "high_only":
                intent["dependencies"].append({"packageId": "com.saga.clone", "modules": ["clone.highlevel"],
                                               "version": intent["dependencies"][0]["version"]})
                manifest.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
                behavior.write_text("using SagaEngine.Scripting;\npublic sealed class Copies : SagaBehavior"
                                    ' { public override void OnStart() { CloneData.Select("a", 1); } }\n',
                                    encoding="utf-8")
            else:
                shutil.copy2(FIXTURE / "Family.cs", behavior)
            request, result, progress, _ = prepare_worker_request(root / "work", project, root / "output", mode)
            process = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))
            diagnostics = json.loads(result.read_bytes())["diagnostics"]
            if mode != "runtime":
                module = "clone.highlevel" if mode == "disabled" else "clone.lowlevel"
                assert process.returncode == 1 and any(item["code"] == "Script.PackageVisibility.DisabledModule"
                    and module in item["message"] for item in diagnostics), diagnostics
            else:
                assert process.returncode == 0, diagnostics
        _, artifacts = read_current_artifacts(root / "output")
        used = {item["declaringType"]: set(item["capabilities"])
                for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        assert {"World.Transform.ReadWrite", "Gameplay.World.CreateEntity", "Gameplay.Entity.Active",
                "World.Appearance.ReadWrite", "Gameplay.World.DestroyEntity"} <= used["StarterArena.Family"], used
        assert "Gameplay.World.DestroyEntity" in used["StarterArena.OnlyCloneEvent"], used
        play = build_player(root, FIXTURE / "CloneHost.cs")
        library = root / ("position.dll" if os.name == "nt" else "position.so")
        source = str(FIXTURE / "Position.c")
        if os.name == "nt" and shutil.which("cl"):
            subprocess.run(["cl", "/nologo", "/LD", source, "/Fe:" + str(library)], cwd=root, check=True)
        elif compiler := shutil.which("cc") or shutil.which("clang") or shutil.which("gcc"):
            subprocess.run([compiler, "-shared", "-fPIC", source, "-o", str(library)], cwd=root, check=True)
        play(*([str(library)] if library.is_file() else []))


def test_clone_blocks():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        payload, _ = _package_snapshot(root, extra_modules={"com.saga.clone": ["clone.highlevel"]})
        source = """using SagaEngine.Scripting;
public sealed class Fireflies : SagaBehavior
{
    public override void OnStart()
    {
        Clone.CreateRing(6, 2, "lights");
    }

    public override void OnCloneStart()
    {
        Clone.DeleteAfter(3);
    }
}
"""
        identity = {"documentId": "swarm", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        prefix = "api:M:SagaEngine.Scripting.ScriptClone."
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Fireflies.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Fireflies/OnCloneStart", "templateId": prefix + "DeleteSelf"}}),
            _request(6, "shutdown", root)])
        assert code == 0, stderr
        results = {r["requestId"]: r["payload"] for r in responses if r["messageType"] != "notification"}
        view = results[4]
        assert not view["libraryDiagnostics"], view["libraryDiagnostics"]
        palette = {item["templateId"][len(prefix):].split("(")[0]: item for item in view["palette"]
                   if item["templateId"].startswith(prefix)}
        assert palette["AmClone"]["container"] and palette["EchoNear"]["container"]
        assert {"CreateRing", "DeleteAfter", "Orbit", "Loop", "Split", "Branch", "StepInto"} <= set(palette)
        assert not any(".ScriptCloneData." in item["templateId"] for item in view["palette"])
        assert [event["blocks"][0]["templateId"] for event in view["behaviors"][0]["events"]] == [
            palette["CreateRing"]["templateId"], palette["DeleteAfter"]["templateId"]]
        assert results[5]["accepted"] and "Clone.DeleteSelf();" in results[5]["candidateText"], results[5]


TESTS = (test_clone_runtime, test_clone_blocks)
