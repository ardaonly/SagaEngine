# SPDX-License-Identifier: MPL-2.0
"""Project code packages compile with the project inside the restricted profile."""
from __future__ import annotations

from .support.environment import *
from .support.worker import *

PACKAGE_ID = "org.example.dialog"

TALK = """namespace Dialog;

public static class Talk
{
    public static string Greet(string name) => "Hi " + name;
}
"""

LINES = """namespace Dialog.Lines;

public sealed class LineBuffer
{
    public int Count { get; private set; }
    public void Add() => Count++;
}
"""


def add_code_package(project: Path, *, talk: str = TALK, permissions: list[str] | None = None,
                     modules: list[str] | None = None) -> None:
    manifest_path = next(project.glob("*.sagaproj"))
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    dependency: dict[str, object] = {
        "packageId": PACKAGE_ID, "version": "1.0.0",
        "source": f"local:Packages/{PACKAGE_ID}",
        "modules": modules or ["dialog.highlevel"],
    }
    if permissions:
        dependency["permissions"] = permissions
    manifest["dependencies"].append(dependency)
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    root = project / "Packages" / PACKAGE_ID
    (root / "HighLevel").mkdir(parents=True)
    (root / "LowLevel").mkdir(parents=True)
    (root / "HighLevel" / "Talk.cs").write_text(talk, encoding="utf-8")
    (root / "LowLevel" / "Lines.cs").write_text(LINES, encoding="utf-8")
    package: dict[str, object] = {
        "schemaVersion": 2, "kind": "code", "packageId": PACKAGE_ID,
        "version": "1.0.0", "displayName": "Dialog", "license": "MIT", "origin": "Example",
        "modules": {
            "dialog.highlevel": {"level": "high", "namespace": "Dialog", "sources": "HighLevel"},
            "dialog.lowlevel": {"level": "low", "namespace": "Dialog.Lines", "sources": "LowLevel"},
        },
    }
    if permissions:
        package["permissions"] = permissions
    (root / "package.json").write_text(json.dumps(package, indent=2) + "\n", encoding="utf-8")


def run_worker(root: Path, project: Path, name: str) -> tuple[int, dict]:
    request, result, progress, _ = prepare_worker_request(
        root / f"{name}-work", project, root / f"{name}-output", name)
    process = run_cli("worker", "--request", str(request), "--result", str(result),
                      "--progress", str(progress))
    return process.returncode, json.loads(result.read_text(encoding="utf-8"))


def fresh_project(root: Path) -> Path:
    project = root / "StarterArena"
    shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
    return project


def use_script(project: Path, body: str) -> None:
    (project / "Scripts" / "DialogUse.cs").write_text(
        "// SPDX-License-Identifier: MIT\nnamespace StarterArena;\n\n"
        "public static class DialogUse\n{\n" + body + "}\n", encoding="utf-8")


def codes(report: dict) -> list[tuple[str, str]]:
    return [(item["code"], item["path"]) for item in report["diagnostics"]]


def test_project_scripts_call_an_added_code_package() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = fresh_project(root)
        add_code_package(project)
        use_script(project, '    public static string Run() => Dialog.Talk.Greet("Sam");\n')
        status, report = run_worker(root, project, "package-code-call")
        assert status == 0, report["diagnostics"]


def test_a_module_left_out_of_the_project_stays_hidden_from_scripts() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = fresh_project(root)
        add_code_package(project)
        use_script(project, "    public static int Run() { var lines = new Dialog.Lines.LineBuffer();"
                            " lines.Add(); return lines.Count; }\n")
        status, report = run_worker(root, project, "package-code-hidden")
        assert status == 1
        hidden = [item for item in report["diagnostics"]
                  if item["code"] == "Script.PackageVisibility.DisabledModule"]
        assert hidden and hidden[0]["path"] == "Scripts/DialogUse.cs"
        assert "org.example.dialog/dialog.lowlevel" in hidden[0]["message"]


def test_package_code_needs_permission_for_files() -> None:
    reads = TALK.replace('=> "Hi " + name;', '=> System.IO.File.ReadAllText(name);')
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = fresh_project(root)
        add_code_package(project, talk=reads)
        status, report = run_worker(root, project, "package-code-files-denied")
        assert status == 1
        assert ("Script.PackageCode.PermissionRequired",
                f"Packages/{PACKAGE_ID}/HighLevel/Talk.cs") in codes(report)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = fresh_project(root)
        add_code_package(project, talk=reads, permissions=["files"])
        status, report = run_worker(root, project, "package-code-files-allowed")
        assert status == 0, report["diagnostics"]


def test_package_code_never_runs_native_code_or_processes() -> None:
    cases = {
        "Script.PackageCode.Native": TALK.replace(
            "public static class Talk\n{\n",
            "public static class Talk\n{\n    [System.Runtime.InteropServices.DllImport(\"x\")]"
            " private static extern int Call();\n"),
        "Script.PackageCode.Denied": TALK.replace(
            '=> "Hi " + name;', '=> System.Diagnostics.Process.GetCurrentProcess().ProcessName;'),
        "Script.PackageCode.NamespaceOutside": TALK.replace("namespace Dialog;", "namespace Other;"),
    }
    for expected, source in cases.items():
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            project = fresh_project(root)
            add_code_package(project, talk=source)
            status, report = run_worker(root, project, "package-code-" + expected.split(".")[-1].lower())
            assert status == 1, expected
            assert expected in {item["code"] for item in report["diagnostics"]}, report["diagnostics"]


TESTS = (
    test_project_scripts_call_an_added_code_package,
    test_a_module_left_out_of_the_project_stays_hidden_from_scripts,
    test_package_code_needs_permission_for_files,
    test_package_code_never_runs_native_code_or_processes,
)
