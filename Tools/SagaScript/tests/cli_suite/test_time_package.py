# SPDX-License-Identifier: MPL-2.0
"""The Time package controls simulation without hiding pause controls."""
import json
import shutil
import tempfile
from pathlib import Path

from .support.environment import STARTER_ROOT, run_cli
from .support.worker import prepare_worker_request, read_current_artifacts
from .test_language_service import _package_snapshot, _request, _run, _sha256_text

SOURCE = """using SagaEngine.Scripting;
public sealed class Slow : SagaBehavior
{
    public override void OnStart()
    {
        Clock.SetSpeed(0.5f);
        Clock.Freeze(1);
    }
    public override void OnPausedUpdate()
    {
        if (Clock.IsPaused()) Clock.Resume();
    }
}
"""


def test_time_worker():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        (project / "Scripts" / "Slow.cs").write_text(SOURCE + """
public sealed class Watch : SagaBehavior
{
    public override void OnUpdate(float dt) { if (Clock.Speed > 1) Log.Info("Fast"); }
}
public sealed class Menu : SagaBehavior
{
    public override void OnPausedUpdate() { if (Input.IsPressed("Interact")) Clock.Resume(); }
}
""", encoding="utf-8")
        manifest = project / "StarterArena.sagaproj"
        intent = json.loads(manifest.read_text(encoding="utf-8"))
        for enabled in (False, True):
            if enabled:
                intent["dependencies"].append({"packageId": "com.saga.time", "modules": ["time.highlevel"],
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
                    and "time.highlevel" in item["message"] for item in diagnostics), diagnostics
        _, artifacts = read_current_artifacts(root / "output")
        used = {item["declaringType"]: set(item["capabilities"])
                for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        for name in ("Slow", "Watch", "Menu"):
            assert "Runtime.Time" in used[name], used
        assert "Gameplay.Input.Read" in used["Menu"], used


def test_time_blocks():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        payload, _ = _package_snapshot(root, extra_modules={"com.saga.time": ["time.highlevel"]})
        identity = {"documentId": "slow", "documentVersion": 1}
        exact = {"sourceText": SOURCE, "sourceHash": _sha256_text(SOURCE)}
        prefix = "api:M:SagaEngine.Scripting.ScriptClock."
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Slow.cs"), "text": SOURCE}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Slow/OnStart", "templateId": prefix + "Pause"}}),
            _request(6, "shutdown", root)])
        assert code == 0, stderr
        results = {r["requestId"]: r["payload"] for r in responses if r["messageType"] != "notification"}
        projection = results[4]
        assert not projection["libraryDiagnostics"], projection["libraryDiagnostics"]
        palette = {item["templateId"][len(prefix):].split("(")[0]: item
                   for item in projection["palette"] if item["templateId"].startswith(prefix)}
        assert palette["IsPaused"]["container"]
        assert palette["SetSpeed"]["category"] == "Control"
        events = projection["behaviors"][0]["events"]
        assert len(events) == 2
        assert [item["templateId"] for item in events[0]["blocks"]] == [
            palette[name]["templateId"] for name in ("SetSpeed", "Freeze")]
        assert results[5]["accepted"] and "Clock.Pause();" in results[5]["candidateText"], results[5]


TESTS = (test_time_worker, test_time_blocks)
