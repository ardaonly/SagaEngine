# SPDX-License-Identifier: MPL-2.0
"""The Save package through the worker, the Blocks palette and separate game processes."""
from __future__ import annotations

from .support.environment import *
from .support.worker import prepare_worker_request, read_current_artifacts
from .test_language_service import _package_snapshot, _request, _run, _sha256_text

FIXTURE = PROJECT.parent / "tests/fixtures/save"


def build_player(root: Path, host_source: Path = FIXTURE / "SaveHost.cs"):
    _, artifacts = read_current_artifacts(root / "output")
    game = root / "game.dll"
    game.write_bytes(artifacts["scripts.assembly"])
    host = root / "host"
    host.mkdir()
    shutil.copy2(host_source, host)
    shutil.copy2(RUNTIME_BRIDGE_ASSEMBLY, host)
    (host / "Host.csproj").write_text("""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net10.0</TargetFramework>
    <AllowUnsafeBlocks>true</AllowUnsafeBlocks>
    <JsonSerializerIsReflectionEnabledByDefault>false</JsonSerializerIsReflectionEnabledByDefault>
  </PropertyGroup>
  <ItemGroup>
    <Reference Include="SagaScript.RuntimeBridge" HintPath="SagaScript.RuntimeBridge.dll" />
  </ItemGroup>
</Project>
""", encoding="utf-8")
    subprocess.run(["dotnet", "build", "-c", "Release", "-v:q"], cwd=host, check=True)
    env = dict(os.environ, XDG_CONFIG_HOME=str(root), LOCALAPPDATA=str(root))

    def play(*behaviors: str) -> None:
        subprocess.run(["dotnet", str(host / "bin/Release/net10.0/Host.dll"), str(game), *behaviors],
                       cwd=root, env=env, check=True)

    return play


def test_save_package_runtime() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        shutil.copy2(FIXTURE / "Progress.cs", project / "Scripts")
        manifest = project / "StarterArena.sagaproj"
        intent = json.loads(manifest.read_text(encoding="utf-8"))
        for mode, modules in (("disabled", []), ("high", ["save.highlevel"]),
                              ("both", ["save.highlevel", "save.lowlevel"])):
            if modules:
                intent["dependencies"] = [intent["dependencies"][0], {
                    "packageId": "com.saga.save", "modules": modules,
                    "version": intent["dependencies"][0]["version"],
                }]
                manifest.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
            request, result, progress, _ = prepare_worker_request(
                root / "work", project, root / "output", mode)
            process = run_cli("worker", "--request", str(request), "--result", str(result),
                              "--progress", str(progress))
            report = json.loads(result.read_text(encoding="utf-8"))
            if mode == "both":
                assert process.returncode == 0, report
            else:
                errors = [item["message"] for item in report["diagnostics"]
                          if item["code"] == "Script.PackageVisibility.DisabledModule"]
                assert process.returncode == 1 and errors, report
                assert any("save.lowlevel" in error for error in errors)
                assert any("save.highlevel" in error for error in errors) == (mode == "disabled")

        play = build_player(root)
        play("WriteProgress", "SameSession", "--tick", "AfterTick")
        play("ReadProgress")
        folder, = (root / "SagaEngine/Saves").glob("*/solo")
        (folder / "slot-1.json").write_text("{", encoding="utf-8")
        play("RecoverProgress")
        assert not list(folder.glob("slot-1.*"))
        (folder / "slot-2.json").write_text("{", encoding="utf-8")
        future = folder / "slot-4.json"
        future.write_text('{"Format":2,"Version":0,"Values":{}}', encoding="utf-8")
        play("KeepProgress")
        assert json.loads(future.read_text(encoding="utf-8"))["Format"] == 2
        assert not list(folder.glob("*.tmp"))


def test_save_blocks() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        payload, _ = _package_snapshot(root, extra_modules={
            "com.saga.save": ["save.highlevel", "save.lowlevel"]})
        source = """using SagaEngine.Scripting;
public sealed class Progress : SagaBehavior
{
    public override void OnStart()
    {
        if (Save.Exists(1))
        {
            Save.Load(1);
        }
        Save.Set("stars", 7);
        Save.Set("ready", true);
        Save.Set("name", "Deniz");
        Save.Commit();
    }
}
"""
        identity = {"documentId": "progress", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        prefix = "api:M:SagaEngine.Scripting.ScriptSave"
        restore = prefix + ".RestoreNumber(System.String)"
        replies, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Progress.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
            _request(5, "blocks/plan", root, **identity, payload={**exact, "operation": {
                "kind": "insert", "parentId": "Progress/OnStart", "templateId": restore}}),
            _request(6, "shutdown", root),
        ])
        assert code == 0, stderr
        results = {r["requestId"]: r["payload"] for r in replies if r["messageType"] != "notification"}
        projection = results[4]
        assert not projection["libraryDiagnostics"], projection["libraryDiagnostics"]
        palette = {p["templateId"]: p for p in projection["palette"]}
        assert palette[prefix + ".Exists(System.Int32)"]["container"]
        assert prefix + ".WriteText(System.String,System.String)" in palette
        assert not any(".WriteJson(" in key or ".LoadJson(" in key or ".ScriptJson" in key for key in palette)
        assert palette[prefix + "Data.SetVersion(System.Int32)"]["level"] == "Low"
        assert palette[restore]["category"] == "Game"
        blocks = projection["behaviors"][0]["events"][0]["blocks"]
        assert [b["templateId"] for b in blocks[1:4]] == [
            prefix + f".Set(System.String,System.{kind})" for kind in ("Double", "Boolean", "String")]
        assert blocks[4]["templateId"] == prefix + ".Commit"
        assert 'Save.RestoreNumber("coins");' in results[5]["candidateText"], results[5]


TESTS = (test_save_package_runtime, test_save_blocks)
