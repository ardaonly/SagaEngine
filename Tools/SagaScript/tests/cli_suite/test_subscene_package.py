# SPDX-License-Identifier: MPL-2.0
"""The Subscene package through the worker and the Blocks palette."""
import json
import shutil
import tempfile
from pathlib import Path

from .support.environment import STARTER_ROOT, run_cli
from .support.worker import prepare_worker_request, read_current_artifacts
from .test_language_service import _package_snapshot, _request, _run, _sha256_text

SOURCE = """using SagaEngine.Scripting;
public sealed class Arcade : SagaBehavior
{
    public override void OnStart()
    {
        Subscene.Open("arcade", "Level2");
        Subscene.SetValue("arcade", "difficulty", 3f);
        Subscene.Pause("arcade");
    }
    public override void OnUpdate(float deltaTime)
    {
        if (Subscene.Heard("arcade", "over"))
        {
            Subscene.CopyValue("arcade", "score", "arcade score");
            Subscene.Close("arcade");
        }
    }
}
"""


def test_subscene_worker():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        # The scene inside only sends out, and still needs the package.
        (project / "Scripts" / "Arcade.cs").write_text(SOURCE + """
public sealed class Round : SagaBehavior
{
    public override void OnDestroy() { Subscene.SendOut("over"); }
}
""", encoding="utf-8")
        manifest = project / "StarterArena.sagaproj"
        intent = json.loads(manifest.read_text(encoding="utf-8"))
        for enabled in (False, True):
            if enabled:
                intent["dependencies"].append({"packageId": "com.saga.subscene", "modules": ["subscene.highlevel"],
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
                    and "subscene.highlevel" in item["message"] for item in diagnostics), diagnostics
        _, artifacts = read_current_artifacts(root / "output")
        used = {item["declaringType"]: set(item["capabilities"])
                for item in json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        for name in ("Arcade", "Round"):
            assert "World.Subscene.Control" in used[name], used


def test_subscene_blocks():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        payload, _ = _package_snapshot(root, extra_modules={"com.saga.subscene": ["subscene.highlevel"]})
        identity = {"documentId": "arcade", "documentVersion": 1}
        exact = {"sourceText": SOURCE, "sourceHash": _sha256_text(SOURCE)}
        prefix = "api:M:SagaEngine.Scripting.ScriptSubscene."
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Arcade.cs"), "text": SOURCE}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "shutdown", root)])
        assert code == 0, stderr
        projection, = (item["payload"] for item in responses if item.get("requestId") == 4)
        assert not projection["libraryDiagnostics"], projection["libraryDiagnostics"]
        palette = {item["templateId"][len(prefix):].split("(")[0]: item
                   for item in projection["palette"] if item["templateId"].startswith(prefix)}
        assert set(palette) == {"Open", "Close", "IsOpen", "SetSpeed", "Pause", "Resume", "Send", "Heard",
                                "SetValue", "CopyValue", "IsInside", "SendOut"}, sorted(palette)
        assert {item["category"] for item in palette.values()} == {"Game"}, palette
        assert {name for name, item in palette.items() if item["container"]} == {"IsOpen", "Heard", "IsInside"}
        # The words name the scene before the name it is given; the C# keeps its own order.
        assert palette["Open"]["label"] == "open the scene {scene} inside as {name}"
        assert palette["Open"]["code"] == "Subscene.Open({1}, {0});"
        # Pause and resume are one block with the word to pick.
        assert palette["Pause"]["family"] == palette["Resume"]["family"]
        assert (palette["Pause"]["choice"], palette["Resume"]["choice"]) == ("pause", "resume")
        start, update = projection["behaviors"][0]["events"]
        assert [item["templateId"] for item in start["blocks"]] == [
            palette[name]["templateId"] for name in ("Open", "SetValue", "Pause")]
        heard, = update["blocks"]
        assert heard["templateId"] == palette["Heard"]["templateId"]
        assert [item["templateId"] for item in heard["bodies"][0]["blocks"]] == [
            palette[name]["templateId"] for name in ("CopyValue", "Close")]


TESTS = (test_subscene_worker, test_subscene_blocks)
