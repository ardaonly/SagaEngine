# SPDX-License-Identifier: MPL-2.0
"""Project code packages: C# a package brings with it, pinned and copied."""

from __future__ import annotations

import json
import tempfile
from pathlib import Path
from typing import Callable

PACKAGE_ID = "org.example.dialog"


def write_code_package(project: Path, *, permissions: list[str] | None = None,
                       modules: list[str] | None = None,
                       granted: list[str] | None = None,
                       high_namespace: str = "Dialog") -> Path:
    manifest = project / "StarterArena.sagaproj"
    intent = json.loads(manifest.read_text(encoding="utf-8"))
    dependency: dict[str, object] = {
        "packageId": PACKAGE_ID, "version": "1.0.0",
        "source": f"local:Packages/{PACKAGE_ID}",
        "modules": modules if modules is not None else ["dialog.highlevel"],
    }
    if granted is not None:
        dependency["permissions"] = granted
    intent["dependencies"].append(dependency)
    manifest.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
    root = project / "Packages" / PACKAGE_ID
    (root / "HighLevel").mkdir(parents=True)
    (root / "LowLevel").mkdir(parents=True)
    (root / "HighLevel" / "Talk.cs").write_text(
        f"namespace {high_namespace};\n\npublic static class Talk\n{{\n"
        "    public static string Greet(string name) => \"Hi \" + name;\n}\n",
        encoding="utf-8")
    (root / "LowLevel" / "Lines.cs").write_text(
        "namespace Dialog.Lines;\n\npublic sealed class LineBuffer\n{\n"
        "    public int Count { get; private set; }\n"
        "    public void Add() => Count++;\n}\n", encoding="utf-8")
    package: dict[str, object] = {
        "schemaVersion": 2, "kind": "code", "packageId": PACKAGE_ID,
        "version": "1.0.0", "displayName": "Dialog",
        "description": "Show conversations.", "license": "MIT", "origin": "Example",
        "modules": {
            "dialog.highlevel": {"level": "high", "namespace": high_namespace,
                                 "sources": "HighLevel",
                                 "example": "Talk.Greet(\"Sam\")"},
            "dialog.lowlevel": {"level": "low", "namespace": "Dialog.Lines",
                                "sources": "LowLevel"},
        },
    }
    if permissions is not None:
        package["permissions"] = permissions
    path = root / "package.json"
    path.write_text(json.dumps(package, indent=2) + "\n", encoding="utf-8")
    return path


def run_tests(run_cli: Callable[..., object], load: Callable[[Path], dict],
              copy_starter: Callable[[Path], Path],
              run_resolve: Callable[..., object], repo_root: Path,
              runtime_bridge: Path) -> None:
    codes = lambda report: {item["code"] for item in load(report)["diagnostics"]}

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        write_code_package(project)
        output = root / "output"
        resolved = run_resolve(project, repo_root, output)
        assert resolved.returncode == 0, resolved.stderr + resolved.stdout
        lock = output / "SagaPackage.lock"
        entry = next(p for p in load(lock)["packages"] if p["packageId"] == PACKAGE_ID)
        assert entry["trust"] == "ProjectLocalCode" and entry["artifacts"] == []
        assert entry["modules"] == ["dialog.highlevel"]
        generated = output / "generated"
        current = load(generated / "manifests/current.json")
        generation = (generated / current["generationManifestPath"]).parent
        index = load(generation / "package_code_v1.json")
        [package] = index["packages"]
        assert package["sourceHash"] == entry["sourceHash"] and package["permissions"] == []
        assert [(m["module"], m["enabled"]) for m in package["modules"]] == [
            ("dialog.highlevel", True), ("dialog.lowlevel", False)]
        files = {item["path"]: item for item in package["files"]}
        copy = f"package_code/{PACKAGE_ID}/HighLevel/Talk.cs"
        assert copy in files and (generation / copy).read_bytes() == (
            project / "Packages" / PACKAGE_ID / "HighLevel/Talk.cs").read_bytes()
        listed = {item["path"] for item in load(generation / "generation.json")["files"]}
        assert copy in listed and "package_code_v1.json" in listed

        report = root / "inspect.json"
        args = ("--project", str(project / "StarterArena.sagaproj"), "--engine-root",
                str(repo_root), "--lock", str(lock), "--generated-out", str(generated),
                "--runtime-bridge", str(runtime_bridge), "--out", str(report))
        inspected = run_cli("inspect", *args)
        assert inspected.returncode == 0, inspected.stderr
        rows = {m["module"]: m for m in load(report)["modules"] if m["packageId"] == PACKAGE_ID}
        assert rows["dialog.highlevel"]["level"] == "high"
        assert rows["dialog.lowlevel"]["level"] == "low"
        assert rows["dialog.highlevel"]["example"] == "Talk.Greet(\"Sam\")"
        assert rows["dialog.highlevel"]["displayName"] == "Dialog"
        assert all(row["trust"] == "ProjectLocalCode" and
                   row["artifactKinds"] == ["managedSource"] for row in rows.values())
        physics = [m for m in load(report)["modules"] if m["module"] == "physics.highlevel"]
        assert physics and physics[0]["commands"] > 0

        # An edited source is a reviewed change, never a silent relock.
        talk = project / "Packages" / PACKAGE_ID / "HighLevel/Talk.cs"
        talk.write_text(talk.read_text(encoding="utf-8") + "// edited\n", encoding="utf-8")
        assert run_cli("lock-verify", *args).returncode == 1
        assert "Package.Lock.LocalSourceChanged" in codes(report)

    for case, expected in (
        (dict(permissions=["files"]), "Package.Code.PermissionNotGranted"),
        (dict(permissions=["files"], granted=["files", "network"]), "Package.Code.PermissionNotGranted"),
        (dict(granted=["network"]), "Package.Code.PermissionNotGranted"),
        (dict(modules=["dialog.lowlevel"]), "Package.Code.HighLevelRequired"),
        (dict(high_namespace="SagaEngine.Dialog"), "Package.Local.Invalid"),
    ):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            project = copy_starter(root / "project")
            write_code_package(project, **case)
            output = root / "output"
            failed = run_resolve(project, repo_root, output)
            assert failed.returncode == 1, case
            assert expected in codes(output / "resolve-report.json"), (case, failed.stdout)

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        write_code_package(project, permissions=["files"], granted=["files"])
        resolved = run_resolve(project, repo_root, root / "output")
        assert resolved.returncode == 0, resolved.stderr + resolved.stdout
        index = load(next((root / "output/generated/generations").glob("*/package_code_v1.json")))
        assert index["packages"][0]["permissions"] == ["files"]
