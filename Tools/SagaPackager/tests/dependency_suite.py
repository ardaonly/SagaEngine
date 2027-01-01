# SPDX-License-Identifier: MPL-2.0
"""A built-in package that builds on another one brings it into the project."""

from __future__ import annotations

import json
import shutil
import tempfile
from pathlib import Path
from typing import Callable

VERSION = "0.0.11"


def _manifest(distribution: Path, package_id: str) -> Path:
    return distribution / "Packages" / package_id / VERSION / "package.json"


def _write(path: Path, payload: object) -> None:
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def _depend(distribution: Path, package_id: str, dependencies: list[dict]) -> None:
    path = _manifest(distribution, package_id)
    package = json.loads(path.read_text(encoding="utf-8"))
    package["dependencies"] = dependencies
    _write(path, package)


def _add(project: Path, package_id: str, modules: list[str]) -> None:
    path = project / "StarterArena.sagaproj"
    intent = json.loads(path.read_text(encoding="utf-8"))
    intent["dependencies"].append(
        {"packageId": package_id, "version": VERSION, "modules": modules})
    _write(path, intent)


def run_tests(run_cli: Callable[..., object], load: Callable[[Path], dict],
              copy_starter: Callable[[Path], Path],
              run_resolve: Callable[[Path, Path, Path], object],
              repo_root: Path, runtime_bridge: Path) -> None:
    def codes(output: Path) -> list[str]:
        return [item["code"] for item in load(output / "resolve-report.json")["diagnostics"]]

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        engine = root / "engine"
        distribution = engine / "Engine" / "Distribution"
        shutil.copytree(repo_root / "Engine" / "Distribution", distribution)
        project = copy_starter(root / "project")
        _add(project, "com.saga.save", ["save.highlevel"])

        plain = root / "plain"
        result = run_resolve(project, engine, plain)
        assert result.returncode == 0, result.stderr + result.stdout
        assert "com.saga.json" not in [
            item["packageId"] for item in load(plain / "SagaPackage.lock")["packages"]]

        # Save & Load builds on JSON: adding Save brings JSON's low level.
        _depend(distribution, "com.saga.save",
                [{"packageId": "com.saga.json", "modules": ["json.lowlevel"]}])
        output = root / "output"
        result = run_resolve(project, engine, output)
        assert result.returncode == 0, result.stderr + result.stdout
        lock = load(output / "SagaPackage.lock")
        packages = {item["packageId"]: item for item in lock["packages"]}
        assert packages["com.saga.json"]["modules"] == ["json.lowlevel"]
        assert packages["com.saga.json"]["requiredBy"] == ["com.saga.save"]
        assert packages["com.saga.json"]["sourceIdentity"] == f"builtin://com.saga.json@{VERSION}"
        # Packages the project asked for alone keep their old lock records.
        assert "requiredBy" not in packages["com.saga.save"]
        assert "requiredBy" not in packages["com.saga.gameplay.foundation"]
        # The project's own intent is unchanged; the graph is not.
        plain_lock = load(plain / "SagaPackage.lock")
        assert lock["intentHash"] == plain_lock["intentHash"]
        assert lock["graphHash"] != plain_lock["graphHash"]

        ownership = next((output / "generated" / "generations").glob("*/api_ownership_v1.json"))
        symbols = load(ownership)["symbols"]
        json_low = [item for item in symbols if item["module"] == "json.lowlevel"]
        json_high = [item for item in symbols if item["module"] == "json.highlevel"]
        assert json_low and all(item["enabled"] for item in json_low)
        assert json_high and not any(item["enabled"] for item in json_high)

        verify = run_cli(
            "lock-verify", "--project", str(project / "StarterArena.sagaproj"),
            "--engine-root", str(engine), "--lock", str(output / "SagaPackage.lock"),
            "--runtime-bridge", str(runtime_bridge), "--out", str(root / "verify.json"))
        assert verify.returncode == 0, verify.stderr + verify.stdout
        assert load(root / "verify.json")["status"] == "Passed"

        inspected = run_cli(
            "inspect", "--project", str(project / "StarterArena.sagaproj"),
            "--engine-root", str(engine), "--lock", str(output / "SagaPackage.lock"),
            "--generated-out", str(output / "generated"),
            "--runtime-bridge", str(runtime_bridge), "--out", str(root / "inspect.json"))
        assert inspected.returncode == 0, inspected.stderr + inspected.stdout
        rows = {row["module"]: row for row in load(root / "inspect.json")["modules"]}
        assert rows["json.lowlevel"]["enabled"] is True
        assert rows["json.lowlevel"]["requiredBy"] == ["com.saga.save"]
        assert rows["json.highlevel"]["enabled"] is False
        assert "requiredBy" not in rows["json.highlevel"]
        assert rows["save.highlevel"]["dependsOn"] == ["com.saga.json"]
        assert rows["save.lowlevel"]["dependsOn"] == ["com.saga.json"]
        assert "dependsOn" not in rows["json.lowlevel"]

        # A package the project also asks for keeps both sets of modules.
        _add(project, "com.saga.json", ["json.highlevel"])
        both = root / "both"
        result = run_resolve(project, engine, both)
        assert result.returncode == 0, result.stderr + result.stdout
        packages = {item["packageId"]: item for item in load(both / "SagaPackage.lock")["packages"]}
        assert packages["com.saga.json"]["modules"] == ["json.highlevel", "json.lowlevel"]
        assert packages["com.saga.json"]["requiredBy"] == ["com.saga.save"]

        # Two packages that build on each other are refused.
        _depend(distribution, "com.saga.json",
                [{"packageId": "com.saga.save", "modules": ["save.lowlevel"]}])
        circle = root / "circle"
        result = run_resolve(project, engine, circle)
        assert result.returncode == 1, result.stderr + result.stdout
        assert "Package.Resolve.DependencyCycle" in codes(circle)
        assert not (circle / "SagaPackage.lock").exists()
        _depend(distribution, "com.saga.json", [])

        # A missing package and a dependency without modules name the problem.
        _depend(distribution, "com.saga.save", [
            {"packageId": "com.saga.nowhere", "modules": ["nowhere.lowlevel"]},
            {"packageId": "com.saga.json", "modules": []},
        ])
        broken = root / "broken"
        result = run_resolve(project, engine, broken)
        assert result.returncode == 1, result.stderr + result.stdout
        found = codes(broken)
        assert "Package.Resolve.BuiltinNotFound" in found
        assert "Package.Resolve.DependencyInvalid" in found
        assert not (broken / "SagaPackage.lock").exists()
