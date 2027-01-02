# SPDX-License-Identifier: MPL-2.0
"""Tween visibility, world permissions, real frame updates and the block palette."""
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

FIXTURE = PROJECT.parent / "tests/fixtures/tween"


def test_tween_runtime() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        shutil.copy2(FIXTURE / "Motion.cs", project / "Scripts")
        manifest = project / "StarterArena.sagaproj"
        intent = json.loads(manifest.read_text(encoding="utf-8"))
        for enabled in (False, True):
            if enabled:
                intent["dependencies"].append({"packageId": "com.saga.tween", "modules": ["tween.highlevel"],
                                               "version": intent["dependencies"][0]["version"]})
                manifest.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            request, result, progress, _ = prepare_worker_request(
                root / "work", project, root / "output", "enabled" if enabled else "disabled")
            process = run_cli("worker", "--request", str(request), "--result", str(result),
                              "--progress", str(progress))
            diagnostics = json.loads(result.read_bytes())["diagnostics"]
            if enabled:
                assert process.returncode == 0, diagnostics
            else:
                assert process.returncode == 1 and any(item["code"] == "Script.PackageVisibility.DisabledModule"
                    and "tween.highlevel" in item["message"] for item in diagnostics), diagnostics

        _, artifacts = read_current_artifacts(root / "output")
        used = {item["declaringType"]: set(item["capabilities"])
                for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        transform, appearance = "World.Transform.ReadWrite", "World.Appearance.ReadWrite"
        assert {transform, appearance} <= used["StarterArena.Moving"]
        assert appearance in used["StarterArena.Fading"] and transform not in used["StarterArena.Fading"]
        assert not {transform, appearance} & used["StarterArena.Numbers"]
        play = build_player(root, FIXTURE / "TweenHost.cs")
        # A managed-only SDK can still run the clock and handle tests. With a
        # native compiler, also exercise the same transform callbacks as Play.
        library = root / ("pose.dll" if os.name == "nt" else "pose.so")
        if os.name == "nt" and shutil.which("cl"):
            subprocess.run(["cl", "/nologo", "/LD", str(FIXTURE / "Pose.c"), "/Fe:" + str(library)],
                           cwd=root, check=True)
        elif compiler := shutil.which("cc") or shutil.which("clang") or shutil.which("gcc"):
            subprocess.run([compiler, "-shared", "-fPIC", str(FIXTURE / "Pose.c"), "-o", str(library)], check=True)
        play(*([str(library)] if library.is_file() else []))


def test_tween_blocks() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        payload, _ = _package_snapshot(root, extra_modules={"com.saga.tween": ["tween.highlevel"]})
        source = """using SagaEngine.Scripting;
public sealed class Lift : SagaBehavior
{
    public override void OnStart()
    {
        Tween.MoveBy(0, 5, 0, 2);
        Tween.SmoothLast();
        Tween.PingPongLast();
        Tween.LoopLast();
        Tween.FadeOut(1);
    }
}
"""
        identity = {"documentId": "lift", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        prefix = "api:M:SagaEngine.Scripting.ScriptTween."
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Lift.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Lift/OnStart", "templateId": prefix + "StopAll"}}),
            _request(6, "shutdown", root)])
        assert code == 0, stderr
        results = {r["requestId"]: r["payload"] for r in responses if r["messageType"] != "notification"}
        projection = results[4]
        assert not projection["libraryDiagnostics"], projection["libraryDiagnostics"]
        palette = {item["templateId"][len(prefix):].split("(")[0]: item
                   for item in projection["palette"] if item["templateId"].startswith(prefix)}
        assert palette["MoveTo"]["category"] == "Motion"
        assert palette["FadeIn"]["category"] == "Looks"
        assert palette["IsPlaying"]["container"]
        assert palette["RotateTo"]["code"] == "Tween.RotateTo({0}, {1}, {2}, {3});"
        blocks = projection["behaviors"][0]["events"][0]["blocks"]
        assert [item["templateId"] for item in blocks] == [
            palette[name]["templateId"] for name in ("MoveBy", "SmoothLast", "PingPongLast", "LoopLast", "FadeOut")]
        assert results[5]["accepted"] and "Tween.StopAll();" in results[5]["candidateText"], results[5]


TESTS = (test_tween_runtime, test_tween_blocks)
