# SPDX-License-Identifier: MPL-2.0
"""JSON independently, then JSON files through Save and the editor's block library."""
from __future__ import annotations

import json
import os
import shutil
import tempfile
from pathlib import Path

from .support.environment import STARTER_ROOT, run_cli
from .support.worker import prepare_worker_request
from .test_language_service import _package_snapshot, _request, _run, _sha256_text
from .test_save_package import FIXTURE, build_player


def test_json_and_named_files() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        script = project / "Scripts/Documents.cs"
        manifest = project / "StarterArena.sagaproj"
        base = manifest.read_text(encoding="utf-8")

        def compile_game(name: str, modules: list[str], body: str = "", missing: str = "") -> None:
            intent = json.loads(base)
            if body:
                script.write_text("using SagaEngine.Scripting; namespace StarterArena; "
                                  "public sealed class Probe : SagaBehavior { public override void OnStart() { "
                                  + body + " } }", encoding="utf-8")
            for package in ("json", "save"):
                selected = [m for m in modules if m.startswith(package + ".")]
                if selected:
                    intent["dependencies"].append({"packageId": "com.saga." + package, "modules": selected,
                                                   "version": intent["dependencies"][0]["version"]})
            manifest.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            request, result, progress, _ = prepare_worker_request(root / "work", project, root / "output", name)
            process = run_cli("worker", "--request", str(request), "--result", str(result),
                              "--progress", str(progress))
            diagnostics = json.loads(result.read_text(encoding="utf-8"))["diagnostics"]
            if missing:
                assert process.returncode == 1 and any(item["code"] == "Script.PackageVisibility.DisabledModule"
                    and missing in item["message"] for item in diagnostics), diagnostics
            else:
                assert process.returncode == 0, diagnostics

        compile_game("off", [], "Json.Create();", "json.highlevel")
        compile_game("json", ["json.highlevel"], 'var data = Json.Create(); data.Set("hp", 5); Say(data.ToText());')
        compile_game("low-off", ["json.highlevel"], 'JsonCodec.IsValid("{}");', "json.lowlevel")
        compile_game("files", ["save.highlevel"], 'Save.WriteText("hi.txt", "hi");')
        compile_game("json-off", ["save.highlevel"], 'Save.ReadJson("data.json");', "json.highlevel")
        compile_game("save-off", ["json.highlevel"], 'Save.WriteJson("data.json", Json);', "save.highlevel")
        shutil.copy2(FIXTURE / "Documents.cs", script)
        compile_game("combined", ["json.highlevel", "json.lowlevel", "save.highlevel"])
        play = build_player(root)
        play("WriteDocuments")
        folder, = (root / "SagaEngine/Saves").glob("*/solo/files")
        data = json.loads((folder / "player.json").read_text(encoding="utf-8"))
        assert data == {"name": "Ada 🐚", "level": 7, "active": True, "last": None,
                        "items": ["Sword", "Shield", "Key"]}
        assert not list(folder.glob("*.tmp"))
        play("ReadDocuments")
        if os.name != "nt":
            outside = root / "outside.txt"
            outside.write_bytes(b"original")
            (folder / "link").symlink_to(outside)
            play("LinkedFile")
            assert outside.read_bytes() == b"original"


def test_json_blocks() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        payload, _ = _package_snapshot(root, extra_modules={
            "com.saga.json": ["json.highlevel", "json.lowlevel"], "com.saga.save": ["save.highlevel"]})
        source = """using SagaEngine.Scripting;
public sealed class Progress : SagaBehavior
{
    public override void OnStart()
    {
        Json.NewObject();
        Json.Set("coins", 7);
        Json.Set("name", "Ada");
        Json.Set("ready", true);
        if (Save.Exists("player.json"))
        {
            Save.LoadJson("player.json", Json);
        }
        Save.WriteJson("player.json", Json);
    }
}
"""
        identity = {"documentId": "progress", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        prefix = "api:M:SagaEngine.Scripting.Script"
        write = prefix + "Save.WriteJson(System.String,SagaEngine.Scripting.ScriptJson)"
        replies, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Progress.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Progress/OnStart", "templateId": write}}),
            _request(6, "shutdown", root),
        ])
        assert code == 0, stderr
        results = {r["requestId"]: r["payload"] for r in replies if r["messageType"] != "notification"}
        projection = results[4]
        assert not projection["libraryDiagnostics"], projection["libraryDiagnostics"]
        palette = {p["templateId"]: p for p in projection["palette"]}
        assert palette[prefix + "JsonCodec.IsValid(System.String)"]["level"] == "Low"
        assert palette[write]["code"] == "Save.WriteJson({1}, {0});"
        blocks = projection["behaviors"][0]["events"][0]["blocks"]
        actual = [b["templateId"] for b in blocks]
        assert actual == [prefix + "Json.NewObject", *[prefix + f"Json.Set(System.String,System.{kind})"
                          for kind in ("Double", "String", "Boolean")], prefix + "Save.Exists(System.String)", write], actual
        assert results[5]["accepted"] and results[5]["candidateText"].count(", Json);") == 3, results[5]


TESTS = (test_json_and_named_files, test_json_blocks)
