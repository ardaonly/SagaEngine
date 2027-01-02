# SPDX-License-Identifier: MPL-2.0
"""Microphone permissions, the managed sound port and the Creator palette."""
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

public sealed class Echo : SagaBehavior
{
    public override void OnStart()
    {
        Microphone.Enable();
        Microphone.SetPitch(0.75f);
    }
    public override void OnUpdate(float dt)
    {
        if (Microphone.WentAbove(70))
        {
            Microphone.KeepLast(5);
            Microphone.Play();
        }
    }
}

public sealed class Meter : SagaBehavior
{
    public override void OnUpdate(float dt) => _ = Microphone.Level;
}

public sealed class Speaker : SagaBehavior
{
    public override void OnStart()
    {
        Microphone.PlayFrom("door-root", 12);
    }
}
"""


def test_microphone_worker_and_bridge() -> None:
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "Echo.cs").write_text(SOURCE, encoding="utf-8")
        manifest = project / "StarterArena.sagaproj"
        intent = json.loads(manifest.read_bytes())
        for enabled in (False, True):
            if enabled:
                intent["dependencies"].append({"packageId": "com.saga.microphone",
                    "modules": ["microphone.highlevel"], "version": intent["dependencies"][0]["version"]})
                manifest.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            request, result, progress, _ = prepare_worker_request(
                root / "work", project, root / "output", "enabled" if enabled else "disabled")
            process = run_cli("worker", "--request", str(request), "--result", str(result),
                              "--progress", str(progress))
            diagnostics = json.loads(result.read_bytes())["diagnostics"]
            if enabled:
                assert process.returncode == 0, diagnostics
            else:
                assert process.returncode == 1 and any(d["code"] == "Script.PackageVisibility.DisabledModule"
                    and "microphone.highlevel" in d["message"] for d in diagnostics), diagnostics
        _, artifacts = read_current_artifacts(root / "output")
        caps = {item["declaringType"]: set(item["capabilities"])
                for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        for name in ("Echo", "Meter", "Speaker"):
            used = caps["StarterArena." + name]
            assert "World.Audio.Microphone" in used and "World.Audio.Mix" not in used, caps
        assert "Gameplay.World.FindEntity" in caps["StarterArena.Speaker"]
        play = build_player(root, PROJECT.parent / "tests/fixtures/microphone/MicrophoneHost.cs")
        play()


def test_microphone_blocks() -> None:
    for enabled in (False, True):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            modules = {"com.saga.microphone": ["microphone.highlevel"]} if enabled else {}
            payload, _ = _package_snapshot(root, extra_modules=modules)
            identity = {"documentId": "echo", "documentVersion": 1}
            source = SOURCE if enabled else "using SagaEngine.Scripting; public class Echo : SagaBehavior {}"
            responses, stderr, code = _run([
                _request(1, "initialize", root),
                _request(2, "project/open", root, payload=payload),
                _request(3, "document/open", root, **identity,
                         payload={"path": str(root / "Echo.cs"), "text": source}),
                _request(4, "blocks/projection", root, **identity,
                         payload={"sourceText": source, "sourceHash": _sha256_text(source)}),
                _request(5, "shutdown", root)])
            assert code == 0, stderr
            projection, = (r["payload"] for r in responses if r.get("requestId") == 4)
            assert not [d for d in projection["libraryDiagnostics"] if "ScriptMicrophone" in d.get("api", "")]
            prefix = "api:M:SagaEngine.Scripting.ScriptMicrophone."
            blocks = {b["templateId"][len(prefix):].split("(")[0]: b for b in projection["palette"]
                      if b["templateId"].startswith(prefix)}
            assert any(v["code"] == "Microphone.Level" for v in projection["values"]) == enabled
            if not enabled:
                assert not blocks
                continue
            assert {name for name, b in blocks.items() if b["container"]} == {
                "IsListening", "IsUnavailable", "Above", "WentAbove", "HasRecording"}
            assert blocks["Enable"]["category"] == "Detect"
            assert blocks["PlayFrom"]["category"] == "Looks"
            assert blocks["PlayFrom"]["code"] == "Microphone.PlayFrom({0}, {1});"
            assert {"Play", "PlayHere", "SetPitch", "KeepLast", "Stop", "Disable", "Clear"} <= blocks.keys()
            start = projection["behaviors"][0]["events"][0]["blocks"]
            assert [b["templateId"] for b in start] == [blocks[n]["templateId"] for n in ("Enable", "SetPitch")]


TESTS = (test_microphone_worker_and_bridge, test_microphone_blocks)
