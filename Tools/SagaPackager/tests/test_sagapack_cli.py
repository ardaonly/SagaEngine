#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Focused CLI tests for SagaPackager."""

from __future__ import annotations

import base64
import copy
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from visible_slice_suite import TESTS as VISIBLE_SLICE_TESTS
from package_transaction_suite import run_tests as run_package_transaction_tests
from code_package_suite import run_tests as run_code_package_tests
from dependency_suite import run_tests as run_dependency_tests
from profile_suite import check_profiles
from quad_mesh_suite import check_quad_mesh
from paint_suite import check_paint
from character_suite import check_character


REPO_ROOT = Path(__file__).resolve().parents[3]
PROJECT = REPO_ROOT / "Tools" / "SagaPackager" / "SagaPackager.csproj"
CLI_ASSEMBLY = PROJECT.parent / "bin" / "Release" / "net10.0" / "sagapack.dll"
# The packaging reports read the older project layout, kept as a test fixture;
# Samples/MultiplayerSandbox is a playable project now.
SAMPLE_ROOT = REPO_ROOT / "Samples" / "Fixtures" / "SourceTruthSandbox"
STARTER_ROOT = REPO_ROOT / "Samples" / "StarterArena"
ARENA_ROOT = REPO_ROOT / "Samples" / "ArenaRush"
BUILD_DIR = Path(os.environ.get("SAGA_BUILD_DIR") or (
    REPO_ROOT / "Build" / "windows-msvc-14.38" if os.name == "nt" else
    REPO_ROOT / "build" / f"RelWithDebInfo-{(REPO_ROOT / 'VERSION').read_text(encoding='utf-8').strip()}"))
RUNTIME_BRIDGE_ASSEMBLY = (
    BUILD_DIR / "Managed" / "SagaScript.RuntimeBridge" / "SagaScript.RuntimeBridge.dll")
NATIVE_BIN_DIR = Path(
    os.environ.get(
        "SAGA_NATIVE_BIN_DIR",
        BUILD_DIR / "bin",
    )
)
PROFILE = "project-readiness-server-headless"
_cli_built = False


def ensure_cli_built(env: dict[str, str]) -> None:
    global _cli_built
    if _cli_built:
        return
    result = subprocess.run(
        ["dotnet", "build", str(PROJECT), "--configuration", "Release", "--nologo", "--verbosity", "quiet"],
        cwd=REPO_ROOT,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    assert result.returncode == 0, result.stderr + result.stdout
    assert CLI_ASSEMBLY.is_file(), f"missing SagaPackager assembly: {CLI_ASSEMBLY}"
    _cli_built = True


def run_cli(*args: str) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    env.setdefault("DOTNET_CLI_HOME", os.path.join(tempfile.gettempdir(), "sagapack-dotnet-home"))
    env.setdefault("NUGET_PACKAGES", os.path.join(tempfile.gettempdir(), "sagapack-nuget"))
    env.setdefault("DOTNET_CLI_TELEMETRY_OPTOUT", "1")
    ensure_cli_built(env)
    return subprocess.run(
        ["dotnet", str(CLI_ASSEMBLY), *args],
        cwd=REPO_ROOT,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )


def run_cli_env(overrides: dict[str, str], *args: str) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    env.update(overrides)
    env.setdefault("DOTNET_CLI_HOME", os.path.join(tempfile.gettempdir(), "sagapack-dotnet-home"))
    env.setdefault("NUGET_PACKAGES", os.path.join(tempfile.gettempdir(), "sagapack-nuget"))
    env.setdefault("DOTNET_CLI_TELEMETRY_OPTOUT", "1")
    ensure_cli_built(env)
    return subprocess.run(["dotnet", str(CLI_ASSEMBLY), *args], cwd=REPO_ROOT, env=env,
                          text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)


def load(path: Path) -> dict[str, object]:
    return json.loads(path.read_text(encoding="utf-8"))


def write_json(path: Path, payload: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def copy_sample(root: Path) -> Path:
    project_root = root / "MultiplayerSandbox"
    shutil.copytree(SAMPLE_ROOT, project_root)
    return project_root


def manifest_path(project_root: Path) -> Path:
    return project_root / "MultiplayerSandbox.sagaproj"


def package_profiles_path(project_root: Path) -> Path:
    return project_root / "package_profiles.json"


def run_validate(project_root: Path, out: Path) -> subprocess.CompletedProcess[str]:
    return run_cli(
        "validate",
        "--project",
        str(manifest_path(project_root)),
        "--profile",
        PROFILE,
        "--out",
        str(out),
    )


def run_stage(project_root: Path, out: Path) -> subprocess.CompletedProcess[str]:
    return run_cli(
        "stage",
        "--project",
        str(manifest_path(project_root)),
        "--profile",
        PROFILE,
        "--out",
        str(out),
    )


def run_asset_validate(project_root: Path, out: Path, package_report: Path | None = None) -> subprocess.CompletedProcess[str]:
    args = [
        "asset-validate",
        "--project",
        str(manifest_path(project_root)),
        "--out",
        str(out),
    ]
    if package_report is not None:
        args.extend(["--package-report", str(package_report)])
    return run_cli(*args)


def write_clean_summary(path: Path) -> None:
    write_json(
        path,
        {
            "schemaVersion": 1,
            "tool": "diagnostic-check",
            "command": "summarize",
            "status": "Passed",
            "summary": {
                "criticalDiagnosticCount": 0,
                "warningDiagnosticCount": 0,
            },
        },
    )


def write_script_validation(path: Path, status: str = "Passed") -> None:
    write_json(
        path,
        {
            "schemaVersion": 1,
            "tool": "sagascript",
            "command": "validate-artifacts",
            "status": status,
            "artifactRoot": str(path.parent),
            "checkedArtifacts": [],
            "runtimeProofSummary": {
                "runtimeBackedWithEvidence": 0,
                "runtimeBackedMissingEvidence": 0,
                "projectionOnly": 2,
                "deferred": 1,
            },
            "summary": {},
            "diagnostics": [],
        },
    )


def write_policy_report(path: Path, decision: str = "Allow") -> None:
    status = {"Allow": "Passed", "Deny": "Denied", "RequiresReview": "ReviewRequired"}.get(decision, "Failed")
    write_json(
        path,
        {
            "schemaVersion": 1,
            "tool": "policy-validation",
            "command": "evaluate",
            "status": status,
            "decision": decision,
            "subject": "local-user",
            "resource": "package://project-readiness-server-headless",
            "action": "PublishCheck",
            "role": "ReleaseOperator",
            "mutatesSource": False,
            "enforcement": "ReportOnly",
            "diagnostics": [],
        },
    )


def write_source_truth_gate(path: Path, status: str = "PartiallyProven") -> None:
    write_json(
        path,
        {
            "schemaVersion": 1,
            "tool": "sagaproject",
            "command": "source-truth-gate",
            "status": status,
            "localOnly": True,
            "networkExposure": "None",
            "mutatesSource": False,
            "enforcement": "ReportOnly",
        },
    )


def test_validate_multiplayer_sandbox_passes() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        before = manifest_path(project_root).read_text(encoding="utf-8")
        out = root / "package_report.json"

        result = run_validate(project_root, out)

        assert result.returncode == 0, result.stderr + result.stdout
        report = load(out)
        assert report["status"] == "Passed"
        assert report["packageProfile"]["id"] == PROFILE
        assert manifest_path(project_root).read_text(encoding="utf-8") == before


def test_asset_validate_reports_missing_source_truth_for_placeholder_assets() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        (project_root / "Assets" / "assets.source.json").unlink()
        out = root / "asset_workflow_report.json"

        result = run_asset_validate(project_root, out)

        assert result.returncode == 1
        report = load(out)
        assert report["status"] == "MissingSourceOfTruth"
        assert report["assetReferences"][0]["placeholderStatus"] == "PlaceholderOnly"
        assert any(d["code"] == "Asset.Workflow.MissingSourceOfTruth" for d in report["diagnostics"])


def test_asset_validate_accepts_explicit_asset_source_manifest_and_package_evidence() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        write_json(project_root / "Assets" / "asset_manifest.json", {"schemaVersion": 1, "assets": []})
        stage_report = root / "package_report.json"
        assert run_stage(project_root, stage_report).returncode == 0
        out = root / "asset_workflow_report.json"

        result = run_asset_validate(project_root, out, stage_report)

        assert result.returncode == 0, result.stderr + result.stdout
        report = load(out)
        assert report["status"] == "Passed"
        assert report["packageEvidence"]["stageStatus"] == "Passed"
        assert report["packageEvidence"]["assetManifestExists"] is True
        assert report["packageEvidence"]["assetIdentityManifestExists"] is True


def test_asset_validate_fails_when_supplied_package_asset_manifest_is_missing() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        write_json(project_root / "Assets" / "asset_manifest.json", {"schemaVersion": 1, "assets": []})
        stage_report = root / "package_report.json"
        assert run_stage(project_root, stage_report).returncode == 0
        staged = load(stage_report)
        package_manifest = load(Path(staged["packageManifestPath"]))
        missing_asset_manifest = Path(staged["stagedPackagePath"]) / package_manifest["assetManifests"][0]["path"]
        missing_asset_manifest.unlink()
        out = root / "asset_workflow_report.json"

        result = run_asset_validate(project_root, out, stage_report)

        assert result.returncode == 1
        report = load(out)
        assert report["status"] == "Failed"
        assert report["packageEvidence"]["assetManifestExists"] is False
        assert any(d["code"] == "Asset.PackageAssetManifest.Missing" for d in report["diagnostics"])


def test_asset_validate_duplicate_id_and_missing_root_fail_deterministically() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        manifest = load(manifest_path(project_root))
        manifest["assets"].append({"id": "multiplayer-sandbox.assets", "path": "MissingAssets", "kind": "directory"})
        write_json(manifest_path(project_root), manifest)
        out = root / "asset_workflow_report.json"

        result = run_asset_validate(project_root, out)

        assert result.returncode == 1
        codes = [d["code"] for d in load(out)["diagnostics"]]
        assert "Asset.Workflow.DuplicateAssetId" in codes
        assert "Asset.Workflow.AssetRootMissing" in codes


def test_profile_validation_failures_are_deterministic() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        profile_path = package_profiles_path(project_root)

        payload = load(profile_path)
        payload["schemaVersion"] = 99
        payload["profiles"][0]["role"] = "editor"
        payload["profiles"][0]["outputDirectory"] = "../escape"
        write_json(profile_path, payload)
        out = root / "package_report.json"

        result = run_validate(project_root, out)

        assert result.returncode == 1
        report = load(out)
        codes = [d["code"] for d in report["diagnostics"]]
        assert "Package.Profile.UnsupportedSchemaVersion" in codes
        assert "Package.Profile.InvalidRole" in codes
        assert "Package.Path.ParentTraversalNotAllowed" in codes


def test_non_sagaproj_manifest_is_rejected() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        legacy = project_root / ("saga.project" + ".json")
        manifest_path(project_root).rename(legacy)
        out = root / "package_report.json"

        result = run_cli(
            "validate",
            "--project",
            str(legacy),
            "--profile",
            PROFILE,
            "--out",
            str(out),
        )

        assert result.returncode == 1
        assert load(out)["diagnostics"][0]["code"] == "Package.Project.UnsupportedFileType"


def test_missing_profile_and_missing_launch_profile_fail() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        missing_profile = run_cli(
            "validate",
            "--project",
            str(manifest_path(project_root)),
            "--profile",
            "missing",
            "--out",
            str(root / "missing_profile.json"),
        )
        assert missing_profile.returncode == 1
        assert any(
            d["code"] == "Package.Profile.NotFound"
            for d in load(root / "missing_profile.json")["diagnostics"]
        )

        payload = load(package_profiles_path(project_root))
        payload["profiles"][0]["launchProfileId"] = "missing-launch"
        write_json(package_profiles_path(project_root), payload)
        missing_launch = run_validate(project_root, root / "missing_launch.json")
        assert missing_launch.returncode == 1
        assert any(
            d["code"] == "Package.Profile.LaunchProfileMissing"
            for d in load(root / "missing_launch.json")["diagnostics"]
        )


def test_stage_creates_deterministic_package_and_preserves_sources() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        manifest_before = manifest_path(project_root).read_text(encoding="utf-8")
        profile_before = package_profiles_path(project_root).read_text(encoding="utf-8")
        first = root / "package_report_first.json"
        second = root / "package_report_second.json"

        first_result = run_stage(project_root, first)
        second_result = run_stage(project_root, second)

        assert first_result.returncode == 0, first_result.stderr + first_result.stdout
        assert second_result.returncode == 0, second_result.stderr + second_result.stdout
        first_report = load(first)
        second_report = load(second)
        assert first_report["status"] == "Passed"
        assert second_report["stagedFiles"] == first_report["stagedFiles"]
        assert Path(first_report["stagedPackagePath"]).exists()
        assert Path(first_report["packageManifestPath"]).exists()
        assert Path(first_report["stageManifestPath"]).exists()
        package_manifest = load(Path(first_report["packageManifestPath"]))
        assert package_manifest["packageKind"] == "server"
        assert package_manifest["schemaVersion"] == 1
        assert manifest_path(project_root).read_text(encoding="utf-8") == manifest_before
        assert package_profiles_path(project_root).read_text(encoding="utf-8") == profile_before


def test_stage_rejects_output_outside_build_packages() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        payload = load(package_profiles_path(project_root))
        payload["profiles"][0]["outputDirectory"] = "Outside"
        write_json(package_profiles_path(project_root), payload)
        out = root / "package_report.json"

        result = run_stage(project_root, out)

        assert result.returncode == 1
        assert any(
            d["code"] == "Package.Stage.OutputOutsideBuildPackages"
            for d in load(out)["diagnostics"]
        )


def test_profile_matrix_reports_supported_headless_profile_without_publish_evidence() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        out = root / "package_profile_matrix_report.json"

        result = run_cli(
            "profile-matrix",
            "--project",
            str(manifest_path(project_root)),
            "--out",
            str(out),
        )

        assert result.returncode == 0, result.stderr + result.stdout
        report = load(out)
        assert report["status"] == "PassedWithMissingPublishEvidence"
        row = report["profiles"][0]
        assert row["profileId"] == PROFILE
        assert row["validationStatus"] == "Passed"
        assert row["stageSupport"] == "Supported"
        assert row["publishCheckEvidenceStatus"] == "EvidenceNotSupplied"


def test_source_truth_alignment_reads_profiles_and_supplied_gates_without_staging() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        source_truth_gate = root / "source_truth_gate_report.json"
        asset_reference_gate = root / "asset_reference_gate_report.json"
        out = root / "package_source_truth_alignment_report.json"
        write_source_truth_gate(source_truth_gate, "PartiallyProven")
        write_source_truth_gate(asset_reference_gate, "Passed")
        before_manifest = manifest_path(project_root).read_text(encoding="utf-8")
        before_profiles = package_profiles_path(project_root).read_text(encoding="utf-8")
        stage_dir = project_root / "Build" / "Packages"
        before_stage_files = sorted(path.relative_to(project_root).as_posix() for path in stage_dir.rglob("*")) if stage_dir.exists() else []

        result = run_cli(
            "source-truth-alignment",
            "--project",
            str(manifest_path(project_root)),
            "--source-truth-gate",
            str(source_truth_gate),
            "--asset-reference-gate",
            str(asset_reference_gate),
            "--out",
            str(out),
        )

        assert result.returncode == 0, result.stderr + result.stdout
        report = load(out)
        assert report["status"] == "Passed"
        assert report["localOnly"] is True
        assert report["networkExposure"] == "None"
        assert report["mutatesSource"] is False
        assert report["enforcement"] == "ReportOnly"
        assert report["packageProfiles"][0]["id"] == PROFILE
        assert report["referencedLaunchProfileIds"] == ["local-server-headless"]
        assert report["sourceTruthGate"]["status"] == "PartiallyProven"
        assert report["assetReferenceGate"]["status"] == "Passed"
        assert report["packageGeneratedManifestCanonicalRejections"][0]["reason"].startswith("Package and generated manifests")
        assert manifest_path(project_root).read_text(encoding="utf-8") == before_manifest
        assert package_profiles_path(project_root).read_text(encoding="utf-8") == before_profiles
        after_stage_files = sorted(path.relative_to(project_root).as_posix() for path in stage_dir.rglob("*")) if stage_dir.exists() else []
        assert after_stage_files == before_stage_files


def test_publish_check_passes_and_blocks_on_evidence() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        stage_report = root / "package_report.json"
        assert run_stage(project_root, stage_report).returncode == 0
        summary = root / "diagnostics_summary.json"
        write_clean_summary(summary)
        publish = root / "publish_report.json"

        result = run_cli(
            "publish-check",
            "--project",
            str(manifest_path(project_root)),
            "--profile",
            PROFILE,
            "--package-report",
            str(stage_report),
            "--diagnostics-summary",
            str(summary),
            "--out",
            str(publish),
        )

        assert result.returncode == 0, result.stderr + result.stdout
        report = load(publish)
        assert report["status"] == "Passed"
        assert any(g["name"] == "ScriptMetadataAccepted" and g["status"] == "Passed" for g in report["gates"])
        assert not any(g["name"] == "ScriptArtifactValidationAccepted" for g in report["gates"])

        script_validation = root / "script_artifact_validation_report.json"
        write_script_validation(script_validation)
        with_script_validation = root / "publish_with_script_validation.json"
        script_result = run_cli(
            "publish-check",
            "--project",
            str(manifest_path(project_root)),
            "--profile",
            PROFILE,
            "--package-report",
            str(stage_report),
            "--diagnostics-summary",
            str(summary),
            "--script-validation",
            str(script_validation),
            "--out",
            str(with_script_validation),
        )

        assert script_result.returncode == 0, script_result.stderr + script_result.stdout
        script_report = load(with_script_validation)
        assert script_report["status"] == "Passed"
        assert any(e["kind"] == "scriptValidation" and e["status"] == "Present" for e in script_report["requiredEvidence"])
        assert any(g["name"] == "ScriptArtifactValidationAccepted" and g["status"] == "Passed" for g in script_report["gates"])

        failed_script_validation = root / "failed_script_artifact_validation_report.json"
        write_script_validation(failed_script_validation, "Failed")
        blocked_script = root / "blocked_script_publish_report.json"
        blocked_script_result = run_cli(
            "publish-check",
            "--project",
            str(manifest_path(project_root)),
            "--profile",
            PROFILE,
            "--package-report",
            str(stage_report),
            "--diagnostics-summary",
            str(summary),
            "--script-validation",
            str(failed_script_validation),
            "--out",
            str(blocked_script),
        )

        assert blocked_script_result.returncode == 1
        blocked_script_report = load(blocked_script)
        assert blocked_script_report["status"] == "Blocked"
        assert any(g["name"] == "ScriptArtifactValidationAccepted" and g["status"] == "Blocked" for g in blocked_script_report["gates"])

        blocking_summary = root / "blocking_summary.json"
        write_json(
            blocking_summary,
            {
                "schemaVersion": 1,
                "tool": "diagnostic-check",
                "status": "Failed",
                "summary": {"criticalDiagnosticCount": 1},
            },
        )
        blocked = root / "blocked_publish_report.json"
        blocked_result = run_cli(
            "publish-check",
            "--project",
            str(manifest_path(project_root)),
            "--profile",
            PROFILE,
            "--package-report",
            str(stage_report),
            "--diagnostics-summary",
            str(blocking_summary),
            "--out",
            str(blocked),
        )
        assert blocked_result.returncode == 1
        assert load(blocked)["status"] == "Blocked"


def test_publish_check_accepts_and_blocks_policy_evidence() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        stage_report = root / "package_report.json"
        assert run_stage(project_root, stage_report).returncode == 0
        summary = root / "diagnostics_summary.json"
        write_clean_summary(summary)
        policy = root / "policy_evaluation_report.json"
        write_policy_report(policy)
        publish = root / "publish_report.json"

        result = run_cli(
            "publish-check",
            "--project",
            str(manifest_path(project_root)),
            "--profile",
            PROFILE,
            "--package-report",
            str(stage_report),
            "--diagnostics-summary",
            str(summary),
            "--policy-report",
            str(policy),
            "--out",
            str(publish),
        )

        assert result.returncode == 0, result.stderr + result.stdout
        report = load(publish)
        assert report["status"] == "Passed"
        assert any(e["kind"] == "policyReport" and e["status"] == "Present" for e in report["requiredEvidence"])
        assert any(g["name"] == "PolicyReportAccepted" and g["status"] == "Passed" for g in report["gates"])

        for name, decision in [("policy-deny", "Deny"), ("policy-review", "RequiresReview")]:
            write_policy_report(policy)
            write_policy_report(policy, decision)
            blocked = root / f"{name}_publish_report.json"
            blocked_result = run_cli(
                "publish-check",
                "--project",
                str(manifest_path(project_root)),
                "--profile",
                PROFILE,
                "--package-report",
                str(stage_report),
                "--diagnostics-summary",
                str(summary),
                "--policy-report",
                str(policy),
                "--out",
                str(blocked),
            )
            blocked_report = load(blocked)
            assert blocked_result.returncode == 1
            assert blocked_report["status"] == "Blocked"
            assert any(g["name"] == "PolicyReportAccepted" and g["status"] == "Blocked" for g in blocked_report["gates"])


def test_packaged_smoke_runs_headless_and_records_client_deferral() -> None:
    native_executable = NATIVE_BIN_DIR / "MultiplayerSandboxHeadless"
    if not native_executable.exists():
        raise AssertionError(f"missing native executable: {native_executable}")

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        stage_report = root / "package_report.json"
        assert run_stage(project_root, stage_report).returncode == 0
        smoke = root / "package_smoke_report.json"

        result = run_cli(
            "smoke",
            "--project",
            str(manifest_path(project_root)),
            "--profile",
            PROFILE,
            "--package-report",
            str(stage_report),
            "--out",
            str(smoke),
            "--timeout-sec",
            "5",
            "--bin-dir",
            str(NATIVE_BIN_DIR),
        )

        assert result.returncode == 0, result.stderr + result.stdout
        report = load(smoke)
        assert report["status"] == "Passed"
        assert report["deferredStages"][0]["status"] == "Deferred"
        assert Path(report["diagnosticsReportPaths"][0]).exists()


def test_smoke_missing_package_or_executable_fails_clearly() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project_root = copy_sample(root)
        missing_report = root / "missing_stage.json"
        smoke = root / "package_smoke_report.json"

        result = run_cli(
            "smoke",
            "--project",
            str(manifest_path(project_root)),
            "--profile",
            PROFILE,
            "--package-report",
            str(missing_report),
            "--out",
            str(smoke),
            "--timeout-sec",
            "5",
            "--bin-dir",
            str(root / "missing-bin"),
        )

        assert result.returncode == 1
        codes = [d["code"] for d in load(smoke)["diagnostics"]]
        assert "Smoke.PackageReport.Missing" in codes
        assert "Smoke.Executable.Missing" in codes


def test_missing_project_returns_missing_input() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        result = run_cli(
            "validate",
            "--project",
            str(root / "missing.sagaproj"),
            "--profile",
            PROFILE,
            "--out",
            str(root / "package_report.json"),
        )
        assert result.returncode == 3


def compile_starter(project_root: Path, output_root: Path, command: str = "compile-assets") -> subprocess.CompletedProcess[str]:
    return run_cli(
        command,
        "--project",
        str(project_root / "StarterArena.sagaproj"),
        "--out",
        str(output_root),
    )


def artifact_hashes(output_root: Path) -> dict[str, str]:
    manifest = load(output_root / "manifests" / "current.json")
    return {item["artifactId"]: item["contentHash"] for item in manifest["artifacts"]}


def copy_starter(root: Path, name: str = "StarterArena") -> Path:
    project_root = root / name
    shutil.copytree(STARTER_ROOT, project_root)
    return project_root


def run_resolve(project_root: Path, engine_root: Path, output_root: Path,
                runtime_bridge: Path = RUNTIME_BRIDGE_ASSEMBLY) -> subprocess.CompletedProcess[str]:
    return run_cli(
        "resolve",
        "--project",
        str(project_root / "StarterArena.sagaproj"),
        "--engine-root",
        str(engine_root),
        "--lock",
        str(output_root / "SagaPackage.lock"),
        "--generated-out",
        str(output_root / "generated"),
        "--runtime-bridge",
        str(runtime_bridge),
        "--out",
        str(output_root / "resolve-report.json"),
    )


def run_lock_verify(
    project_root: Path, engine_root: Path, lock_path: Path, report_path: Path,
    generated_out: Path | None = None, runtime_bridge: Path = RUNTIME_BRIDGE_ASSEMBLY,
) -> subprocess.CompletedProcess[str]:
    arguments = [
        "lock-verify",
        "--project",
        str(project_root / "StarterArena.sagaproj"),
        "--engine-root",
        str(engine_root),
        "--lock",
        str(lock_path),
        "--runtime-bridge",
        str(runtime_bridge),
        "--out",
        str(report_path),
    ]
    if generated_out is not None:
        arguments.extend(["--generated-out", str(generated_out)])
    return run_cli(*arguments)


def copy_distribution(engine_root: Path) -> Path:
    distribution = engine_root / "Engine" / "Distribution"
    shutil.copytree(REPO_ROOT / "Engine" / "Distribution", distribution)
    return distribution


def package_manifest(distribution: Path) -> Path:
    return (
        distribution
        / "Packages"
        / "com.saga.gameplay.foundation"
        / "0.0.11"
        / "package.json"
    )


def test_package_resolution_is_offline_and_deterministic_across_roots() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        first_project = copy_starter(root / "first")
        second_project = copy_starter(root / "second")
        first_output = root / "first-output"
        second_output = root / "second-output"

        first = run_resolve(first_project, REPO_ROOT, first_output)
        second = run_resolve(second_project, REPO_ROOT, second_output)

        assert first.returncode == 0, first.stderr + first.stdout
        assert second.returncode == 0, second.stderr + second.stdout
        assert (first_output / "SagaPackage.lock").read_bytes() == (
            second_output / "SagaPackage.lock"
        ).read_bytes()
        first_generated = first_output / "generated"
        second_generated = second_output / "generated"
        first_current = load(first_generated / "manifests" / "current.json")
        second_current = load(second_generated / "manifests" / "current.json")
        assert first_current == second_current
        first_generation = first_generated / "generations" / first_current["generationId"][:16]
        second_generation = second_generated / "generations" / second_current["generationId"][:16]
        for name in ["SagaPackage.lock", "csharp_references_v1.json", "api_surfaces_v1.json", "visual_blocks_surfaces_v1.json", "generation.json"]:
            assert (first_generation / name).read_bytes() == (second_generation / name).read_bytes()
        verified = run_lock_verify(
            first_project,
            REPO_ROOT,
            first_output / "SagaPackage.lock",
            root / "verify-report.json",
            first_generated,
        )
        assert verified.returncode == 0, verified.stderr + verified.stdout
        assert load(root / "verify-report.json")["status"] == "Passed"

def test_lock_verify_rejects_stale_intent_and_corrupt_artifact_hash() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root)
        output = root / "resolved"
        assert run_resolve(project, REPO_ROOT, output).returncode == 0
        lock_path = output / "SagaPackage.lock"
        lock = load(lock_path)
        lock["packages"][0]["artifacts"][0]["artifactHash"] = "sha256:" + "0" * 64
        write_json(lock_path, lock)
        corrupt = run_lock_verify(project, REPO_ROOT, lock_path, root / "corrupt.json")
        assert corrupt.returncode == 1
        codes = [item["code"] for item in load(root / "corrupt.json")["diagnostics"]]
        assert "Package.Lock.ArtifactHashMismatch" in codes
        assert "Package.Lock.InvalidGraphHash" in codes

        manifest = load(project / "StarterArena.sagaproj")
        manifest["dependencies"][0]["version"] = "0.0.10"
        write_json(project / "StarterArena.sagaproj", manifest)
        stale = run_lock_verify(project, REPO_ROOT, lock_path, root / "stale.json")
        assert stale.returncode == 1
        stale_codes = [item["code"] for item in load(root / "stale.json")["diagnostics"]]
        assert "Package.Lock.StaleIntent" in stale_codes
        assert "Package.Resolve.VersionMismatch" in stale_codes


def test_refresh_reports_a_missing_package_id_without_replacing_current() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root)
        output = root / "resolved"
        assert run_resolve(project, REPO_ROOT, output).returncode == 0
        current = output / "generated/manifests/current.json"
        selected = current.read_bytes()
        path = project / "StarterArena.sagaproj"
        manifest = load(path)
        manifest["dependencies"][0]["packageId"] = None
        write_json(path, manifest)
        assert refresh_packages(project, output, RUNTIME_BRIDGE_ASSEMBLY).returncode == 1
        assert any(d["code"] == "Project.Manifest.MissingField" and d["path"] == "dependencies.packageId"
                   for d in load(output / "refresh.json")["diagnostics"])
        assert current.read_bytes() == selected


def test_lock_verify_names_a_project_change_that_keeps_its_dependencies() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root)
        output = root / "resolved"
        assert run_resolve(project, REPO_ROOT, output).returncode == 0
        lock_path = output / "SagaPackage.lock"

        # Adding a scene changes the project file but not what it depends on.
        manifest = load(project / "StarterArena.sagaproj")
        manifest["scenes"].append(
            {"id": "starter-arena.second", "kind": "scene", "path": "Scenes/Second.sagascene"})
        write_json(project / "StarterArena.sagaproj", manifest)
        changed = run_lock_verify(project, REPO_ROOT, lock_path, root / "changed.json")
        assert changed.returncode == 1
        codes = [item["code"] for item in load(root / "changed.json")["diagnostics"]]
        assert "Package.Lock.ProjectChanged" in codes
        assert "Package.Lock.StaleIntent" not in codes


def test_a_project_without_built_in_packages_resolves() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root)
        manifest = load(project / "StarterArena.sagaproj")
        manifest["dependencies"] = []
        write_json(project / "StarterArena.sagaproj", manifest)
        output = root / "resolved"
        resolved = run_resolve(project, REPO_ROOT, output)
        assert resolved.returncode == 0, resolved.stderr + resolved.stdout
        verified = run_lock_verify(project, REPO_ROOT, output / "SagaPackage.lock",
                                   root / "verify.json", output / "generated")
        assert verified.returncode == 0, verified.stderr + verified.stdout
        references = load(next((output / "generated" / "generations").iterdir())
                          / "csharp_references_v1.json")
        assert references["references"] == []


def refresh_packages(project: Path, output: Path, bridge: Path) -> subprocess.CompletedProcess[str]:
    return run_cli("generation-refresh", "--project", str(project / "StarterArena.sagaproj"),
                   "--engine-root", str(REPO_ROOT), "--lock", str(output / "SagaPackage.lock"),
                   "--generated-out", str(output / "generated"), "--runtime-bridge", str(bridge),
                   "--out", str(output / "refresh.json"))


def test_lock_upgrade_requires_a_verified_v1_graph() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root)
        output = root / "resolved"
        assert run_resolve(project, REPO_ROOT, output).returncode == 0
        lock = output / "SagaPackage.lock"
        current = output / "generated/manifests/current.json"
        selected = current.read_bytes()
        expected = lock.read_bytes()
        legacy = load(lock)
        legacy["schemaVersion"] = 1
        for package in legacy["packages"]:
            for artifact in package["artifacts"]:
                artifact["resolvedAssemblyHash"] = (
                    "sha256:" + "1" * 64 if artifact["kind"] == "managedReference" else "")
        graph = {key: legacy[key] for key in ("engineVersion", "intentHash", "packages")}
        canonical = json.dumps(graph, sort_keys=True, indent=2, ensure_ascii=False) + "\n"
        legacy["graphHash"] = "sha256:" + hashlib.sha256(canonical.encode()).hexdigest()
        write_json(lock, legacy)
        original = lock.read_bytes()
        report = output / "verify.json"
        assert run_lock_verify(project, REPO_ROOT, lock, report).returncode == 1
        assert [d["code"] for d in load(report)["diagnostics"]] == ["Package.Lock.UpgradeRequired"]
        assert refresh_packages(project, output, RUNTIME_BRIDGE_ASSEMBLY).returncode == 1
        assert lock.read_bytes() == original and current.read_bytes() == selected

        legacy["graphHash"] = "sha256:" + "0" * 64
        write_json(lock, legacy)
        assert run_lock_verify(project, REPO_ROOT, lock, report).returncode == 1
        assert "Package.Lock.InvalidGraphHash" in {d["code"] for d in load(report)["diagnostics"]}
        legacy["schemaVersion"] = 3
        write_json(lock, legacy)
        assert run_lock_verify(project, REPO_ROOT, lock, report).returncode == 1
        assert "Package.Lock.SchemaOrEngineMismatch" in {d["code"] for d in load(report)["diagnostics"]}

        lock.write_bytes(original)
        assert run_resolve(project, REPO_ROOT, output).returncode == 0
        assert lock.read_bytes() == expected and current.read_bytes() == selected


def test_lock_verify_rejects_mismatched_selected_generation() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        first_bridge = root / "bridge-first.dll"
        second_bridge = root / "bridge-second.dll"
        first_bridge.write_bytes(RUNTIME_BRIDGE_ASSEMBLY.read_bytes())
        second_bridge.write_bytes(RUNTIME_BRIDGE_ASSEMBLY.read_bytes() + b"alternate-generation")
        first = root / "first"
        second = root / "second"
        assert run_resolve(project, REPO_ROOT, first, first_bridge).returncode == 0
        assert run_resolve(project, REPO_ROOT, second, second_bridge).returncode == 0
        lock = first / "SagaPackage.lock"
        original = lock.read_bytes()
        assert original == (second / "SagaPackage.lock").read_bytes()
        assert load(lock)["schemaVersion"] == 2 and b"resolvedAssemblyHash" not in original
        current_path = first / "generated/manifests/current.json"
        previous = current_path.read_bytes()
        alternate = load(second / "generated/manifests/current.json")
        assert alternate["generationId"] != load(current_path)["generationId"]
        assert alternate["graphHash"] == load(current_path)["graphHash"]

        mismatch_report = root / "mismatch.json"
        mismatch = run_lock_verify(project, REPO_ROOT, first / "SagaPackage.lock", mismatch_report,
                                   second / "generated", first_bridge)
        assert mismatch.returncode == 1
        codes = [item["code"] for item in load(mismatch_report)["diagnostics"]]
        assert "Package.Generation.TrackedLockMismatch" not in codes
        assert "Package.Generation.RuntimeBridgeMismatch" in codes

        broken = root / "broken.dll"
        broken.write_bytes(b"invalid image")
        for bridge, code in [(broken, "Package.Resolve.RuntimeBridgeInvalid"),
                             (CLI_ASSEMBLY, "Package.Resolve.RuntimeBridgeIncompatible")]:
            assert refresh_packages(project, first, bridge).returncode == 1
            assert code in {d["code"] for d in load(first / "refresh.json")["diagnostics"]}
            assert current_path.read_bytes() == previous and lock.read_bytes() == original

        assert refresh_packages(project, first, second_bridge).returncode == 0
        assert lock.read_bytes() == original and load(current_path) == alternate
        assert run_lock_verify(project, REPO_ROOT, lock, root / "refreshed.json",
                               first / "generated", second_bridge).returncode == 0
        generation = (first / "generated" / alternate["generationManifestPath"]).parent
        reference, = load(generation / "csharp_references_v1.json")["references"]
        assert reference["resolvedAssemblyHash"] == "sha256:" + hashlib.sha256(second_bridge.read_bytes()).hexdigest()
        assert (generation / reference["resolvedAssemblyLogicalPath"]).read_bytes() == second_bridge.read_bytes()

        current = load(current_path)
        current["generationManifestHash"] = "sha256:" + "0" * 64
        write_json(current_path, current)
        tampered_report = root / "tampered.json"
        tampered = run_lock_verify(project, REPO_ROOT, first / "SagaPackage.lock", tampered_report,
                                   first / "generated", second_bridge)
        assert tampered.returncode == 1
        tampered_codes = [item["code"] for item in load(tampered_report)["diagnostics"]]
        assert "Package.Generation.ManifestHashMismatch" in tampered_codes


def test_runtime_bridge_mutation_before_generation_publish_preserves_current() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        bridge = root / "runtime-bridge.dll"
        bridge.write_bytes(RUNTIME_BRIDGE_ASSEMBLY.read_bytes())
        output = root / "resolved"
        assert run_resolve(project, REPO_ROOT, output, bridge).returncode == 0
        lock_path = output / "SagaPackage.lock"
        current_path = output / "generated/manifests/current.json"
        original_lock = lock_path.read_bytes()
        original_current = current_path.read_bytes()
        barrier = root / "bridge-publication"
        report = root / "barrier-report.json"
        arguments = ["resolve", "--project", str(project / "StarterArena.sagaproj"),
                     "--engine-root", str(REPO_ROOT), "--lock", str(lock_path),
                     "--generated-out", str(output / "generated"), "--runtime-bridge", str(bridge),
                     "--out", str(report)]
        env = os.environ.copy()
        env["SAGAPACK_RUNTIME_BRIDGE_BARRIER"] = str(barrier)
        env.setdefault("DOTNET_CLI_HOME", os.path.join(tempfile.gettempdir(), "sagapack-dotnet-home"))
        env.setdefault("NUGET_PACKAGES", os.path.join(tempfile.gettempdir(), "sagapack-nuget"))
        ensure_cli_built(env)
        process = subprocess.Popen(["dotnet", str(CLI_ASSEMBLY), *arguments], cwd=REPO_ROOT, env=env,
                                   text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        deadline = time.monotonic() + 20
        while not barrier.with_suffix(".reached").exists():
            if process.poll() is not None or time.monotonic() >= deadline:
                raise AssertionError("sagapack did not reach RuntimeBridge publication barrier")
            time.sleep(0.01)
        bridge.write_bytes(bridge.read_bytes() + b"mutated-after-graph")
        barrier.with_suffix(".release").write_text("release\n", encoding="utf-8")
        stdout, stderr = process.communicate(timeout=20)
        assert process.returncode == 1, stderr + stdout
        codes = [item["code"] for item in load(report)["diagnostics"]]
        assert "Package.Resolve.RuntimeBridgeStale" in codes
        assert lock_path.read_bytes() == original_lock
        assert current_path.read_bytes() == original_current


def test_resolution_rejects_missing_artifacts_modules_and_provenance_gaps() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        engine_root = root / "engine"
        distribution = copy_distribution(engine_root)
        manifest_path = package_manifest(distribution)
        package = load(manifest_path)
        package["license"] = ""
        package["modules"] = []
        missing_artifact = distribution / package["artifacts"][0]["path"]
        missing_artifact.unlink()
        write_json(manifest_path, package)

        result = run_resolve(project, engine_root, root / "output")

        assert result.returncode == 1
        diagnostics = load(root / "output" / "resolve-report.json")["diagnostics"]
        codes = [item["code"] for item in diagnostics]
        assert codes == sorted(codes)
        assert "Package.Resolve.ArtifactMissing" in codes
        assert "Package.Resolve.ModuleUnsupported" in codes
        assert "Package.Resolve.ProvenanceGap" in codes
        assert not (root / "output" / "SagaPackage.lock").exists()


def add_data_library(project: Path) -> Path:
    manifest = project / "StarterArena.sagaproj"
    intent = load(manifest)
    package_id = "org.example.movement"
    intent["dependencies"].append({
        "packageId": package_id, "version": "1.2.0",
        "source": f"local:Packages/{package_id}", "modules": ["player"],
    })
    write_json(manifest, intent)
    path = project / "Packages" / package_id / "package.json"
    write_json(path, {
        "schemaVersion": 1, "kind": "data", "packageId": package_id,
        "license": "MIT", "origin": "Example", "version": "1.2.0",
        "modules": {"player": {"walkSpeed": 4, "jumpHeight": 1.5},
                    "vehicle": {"speed": 25}},
    })
    return path


def test_local_data_resolves_only_selected_modules() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        other = copy_starter(root / "elsewhere")
        source = add_data_library(project)
        add_data_library(other)
        output = root / "output"
        lock = output / "SagaPackage.lock"
        generated = output / "generated"
        selected = generated / "manifests/current.json"
        resolved = run_resolve(project, REPO_ROOT, output)
        assert resolved.returncode == 0, resolved.stderr
        copy = run_resolve(other, REPO_ROOT, root / "copy")
        assert copy.returncode == 0, copy.stderr
        assert lock.read_bytes() == (root / "copy/SagaPackage.lock").read_bytes()
        assert selected.read_bytes() == (root / "copy/generated/manifests/current.json").read_bytes()
        entry = next(p for p in load(lock)["packages"] if p["packageId"] == "org.example.movement")
        assert entry["sourceIdentity"] == "local:Packages/org.example.movement"
        assert entry["trust"] == "ProjectLocalData" and entry["artifacts"] == []
        generation = (generated / load(selected)["generationManifestPath"]).parent
        payload = generation / "local_data_v1.json"
        data = load(payload)
        assert data["graphHash"] == load(lock)["graphHash"]
        assert data["packages"] == [{
            "packageId": entry["packageId"], "version": "1.2.0",
            "sourceHash": entry["sourceHash"],
            "modules": {"player": {"walkSpeed": 4, "jumpHeight": 1.5}},
        }]
        for name in ("api_ownership_v1.json", "csharp_references_v1.json",
                     "api_surfaces_v1.json", "visual_blocks_surfaces_v1.json"):
            assert b"org.example.movement" not in (generation / name).read_bytes()

        args = ("--project", str(project / "StarterArena.sagaproj"), "--engine-root",
                str(REPO_ROOT), "--lock", str(lock), "--generated-out", str(generated),
                "--runtime-bridge", str(RUNTIME_BRIDGE_ASSEMBLY), "--out", str(root / "report.json"))
        inspected = run_cli("inspect", *args)
        assert inspected.returncode == 0, inspected.stderr
        rows = [m for m in load(root / "report.json")["modules"]
                if m["packageId"] == "org.example.movement"]
        assert [(m["module"], m["enabled"]) for m in rows] == [("player", True), ("vehicle", False)]
        for row in rows:
            assert row["blocksSurfaces"] == [] and row["runtimeReadiness"] == "DataOnly"
            assert row["localSourceHash"] == entry["sourceHash"]
            assert row["origin"] == "local:Packages/org.example.movement"

        # Transactions keep the candidate manifest outside the source root.
        staged = root / "transaction/candidate.sagaproj"
        staged.parent.mkdir()
        shutil.copy2(project / "StarterArena.sagaproj", staged)
        candidate = run_cli("resolve-candidate", "--project", str(staged),
                            "--project-root", str(project), "--engine-root", str(REPO_ROOT),
                            "--lock", str(staged.parent / "candidate.lock"),
                            "--generated-out", str(staged.parent / "generated"),
                            "--runtime-bridge", str(RUNTIME_BRIDGE_ASSEMBLY),
                            "--out", str(staged.parent / "resolve.json"))
        assert candidate.returncode == 0, candidate.stderr
        assert (staged.parent / "candidate.lock").read_bytes() == lock.read_bytes()

        original_payload = payload.read_bytes()
        payload.write_bytes(original_payload + b" ")
        assert run_cli("lock-verify", *args).returncode == 1
        errors = load(root / "report.json")["diagnostics"]
        assert "Package.Generation.FileHashMismatch" in {d["code"] for d in errors}
        payload.write_bytes(original_payload)
        assert run_cli("lock-verify", *args).returncode == 0

        before = (lock.read_bytes(), selected.read_bytes(), payload.read_bytes())
        changed = load(source)
        changed["modules"]["player"]["walkSpeed"] = 7
        write_json(source, changed)
        assert run_cli("lock-verify", *args).returncode == 1
        errors = load(root / "report.json")["diagnostics"]
        assert "Package.Lock.LocalSourceChanged" in {d["code"] for d in errors}
        assert run_cli("generation-refresh", *args).returncode == 1
        assert before == (lock.read_bytes(), selected.read_bytes(), payload.read_bytes())
        assert run_resolve(project, REPO_ROOT, output).returncode == 0
        assert lock.read_bytes() != before[0]
        assert selected.read_bytes() != before[1]
        assert payload.read_bytes() == before[2]
        assert run_cli("lock-verify", *args).returncode == 0


def test_local_data_discovery_does_not_change_selection() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root)
        manifest = project / "StarterArena.sagaproj"
        original = manifest.read_bytes()
        output = root / "out"
        resolved = run_resolve(project, REPO_ROOT, output)
        assert resolved.returncode == 0, resolved.stderr
        lock = output / "SagaPackage.lock"
        generated = output / "generated"
        current = generated / "manifests/current.json"
        before = (original, lock.read_bytes(), current.read_bytes())
        source = add_data_library(project)
        manifest.write_bytes(original)
        bad = project / "Packages/org.example.invalid/package.json"
        write_json(bad, {**load(source), "packageId": "org.example.invalid",
                         "artifacts": [{"kind": "managedReference"}]})
        report = root / "inspect.json"

        def inspect(path: Path) -> list[dict]:
            proc = run_cli("inspect", "--project", str(path), "--project-root", str(project),
                           "--engine-root", str(REPO_ROOT), "--lock", str(lock),
                           "--generated-out", str(generated), "--out", str(report),
                           "--runtime-bridge", str(RUNTIME_BRIDGE_ASSEMBLY))
            assert proc.returncode == 0, proc.stderr
            result = load(report)
            assert result["graphHash"] == load(lock)["graphHash"]
            assert any(d["code"] == "Package.Inspect.LocalSkipped" and d["severity"] == "Warning"
                       and d["path"] == "Packages/org.example.invalid/package.json"
                       for d in result["diagnostics"])
            assert all(row["packageId"] != "org.example.invalid" for row in result["modules"])
            return [row for row in result["modules"] if row["trust"] == "ProjectLocalData"]

        rows = inspect(manifest)
        assert [row["module"] for row in rows] == ["player", "vehicle"]
        assert all(not row["enabled"] and row["artifactKinds"] == ["localData"] for row in rows)
        assert all(not row["apiSurfaces"] and not row["previewBlockApiIds"] for row in rows)
        assert all(row["packageId"] == "org.example.movement" for row in rows)
        assert "walkSpeed" not in report.read_text(encoding="utf-8")
        staged = root / "candidate.sagaproj"
        staged.write_bytes(original)
        assert inspect(staged) == rows
        edited = load(source)
        edited["modules"]["vehicle"]["speed"] = 42
        write_json(source, edited)
        assert inspect(manifest)[0]["localSourceHash"] != rows[0]["localSourceHash"]
        # Adding other libraries must not evict the last removable module
        # from the candidate catalog (also used for a subsequent undo).
        for index in range(65):
            other_id = f"org.demo.library{index}"
            write_json(project / "Packages" / other_id / "package.json",
                       {**edited, "packageId": other_id, "modules": {"defaults": {}}})
        crowded = inspect(staged)
        assert len(crowded) == 67
        assert [m["module"] for m in crowded if m["packageId"] == "org.example.movement"] == [
            "player", "vehicle"]
        source.unlink()
        assert all(row["packageId"] != "org.example.movement" for row in inspect(manifest))
        assert (manifest.read_bytes(), lock.read_bytes(), current.read_bytes()) == before
        generation = (generated / load(current)["generationManifestPath"]).parent
        assert not (generation / "local_data_v1.json").exists()


def test_local_data_rejects_invalid_sources_and_executable_metadata() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root)
        source = add_data_library(project)
        manifest = project / "StarterArena.sagaproj"
        document = load(manifest)
        package = load(source)
        output = root / "out"

        def rejected() -> None:
            attempt = run_resolve(project, REPO_ROOT, output)
            assert attempt.returncode == 1, attempt.stderr
            errors = load(output / "resolve-report.json")["diagnostics"]
            assert "Package.Local.Invalid" in {d["code"] for d in errors}
            assert not (output / "SagaPackage.lock").exists()
            assert not (output / "generated/manifests/current.json").exists()

        for update in ({"kind": "managedReference"}, {"artifacts": [{"kind": "analyzer"}]},
                       {"version": "1.2.1"}, {"packageId": "org.example.another"},
                       {"trust": "TrustedEngineDistribution"}, {"modules": {"other": {}}},
                       {"modules": {"player": 1}}, {"license": " "}):
            write_json(source, {**package, **update})
            rejected()
        write_json(source, package)
        source.write_text(source.read_text(encoding="utf-8").replace(
            '"walkSpeed": 4', '"walkSpeed": 3, "walkSpeed": 4'), encoding="utf-8")
        rejected()
        write_json(source, package)
        for update in ({"source": "local:../outside"}, {"source": "local:C:/outside"},
                       {"source": "local:Packages/org.other.data"}, {"source": "registry:test"},
                       {"modules": ["player", "player"]},
                       {"packageId": "com.saga.other", "source": "local:Packages/com.saga.other"}):
            edited = load(manifest)
            edited["dependencies"][-1].update(update)
            write_json(manifest, edited)
            rejected()
            write_json(manifest, document)
        source.write_bytes(b" " * (1024 * 1024) + b"{}")
        rejected()
        write_json(source, package)
        moved = source.rename(root / "elsewhere.json")
        rejected()
        try:
            source.symlink_to(moved)
        except (OSError, NotImplementedError):
            return  # Windows may disallow symlinks for this account.
        rejected()


def test_project_local_package_cannot_supply_executable_artifacts() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        copied_package = project / "Packages" / "com.saga.gameplay.foundation" / "0.0.11"
        shutil.copytree(
            REPO_ROOT
            / "Engine"
            / "Distribution"
            / "Packages"
            / "com.saga.gameplay.foundation"
            / "0.0.11",
            copied_package,
        )
        engine_root = root / "empty-engine"
        (engine_root / "Engine" / "Distribution" / "Packages").mkdir(parents=True)

        result = run_resolve(project, engine_root, root / "output")

        assert result.returncode == 1
        codes = [
            item["code"]
            for item in load(root / "output" / "resolve-report.json")["diagnostics"]
        ]
        assert "Package.Resolve.BuiltinNotFound" in codes
        assert not (root / "output" / "SagaPackage.lock").exists()


def test_resolution_failure_injection_preserves_complete_generation() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        output = root / "resolved"
        assert run_resolve(project, REPO_ROOT, output).returncode == 0
        lock_path = output / "SagaPackage.lock"
        current_path = output / "generated/manifests/current.json"
        original_lock = lock_path.read_bytes()
        original_current = current_path.read_bytes()
        arguments = ["resolve", "--project", str(project / "StarterArena.sagaproj"),
                     "--engine-root", str(REPO_ROOT), "--lock", str(lock_path),
                     "--generated-out", str(output / "generated"), "--runtime-bridge",
                     str(RUNTIME_BRIDGE_ASSEMBLY), "--out", str(output / "injected.json")]
        for stage in [*(f"after-write-{index}" for index in range(1, 7)),
                      "before-generation-publish", "before-current-publish"]:
            failed = run_cli_env({"SAGAPACK_FAIL_STAGE": stage}, *arguments)
            assert failed.returncode == 1, stage
            assert lock_path.read_bytes() == original_lock
            assert current_path.read_bytes() == original_current


def test_duplicate_package_artifact_identity_is_rejected() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root / "project")
        engine_root = root / "engine"
        distribution = copy_distribution(engine_root)
        manifest_path = package_manifest(distribution)
        package = load(manifest_path)
        package["artifacts"][1]["artifactId"] = package["artifacts"][0]["artifactId"]
        write_json(manifest_path, package)
        result = run_resolve(project, engine_root, root / "output")
        assert result.returncode == 1
        codes = [item["code"] for item in load(root / "output/resolve-report.json")["diagnostics"]]
        assert "Package.Resolve.ArtifactIdentityInvalid" in codes


def test_starter_content_is_deterministic_across_clean_roots() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        first_project = root / "first" / "StarterArena"
        second_project = root / "second" / "StarterArena"
        shutil.copytree(STARTER_ROOT, first_project)
        shutil.copytree(STARTER_ROOT, second_project)
        first_output = root / "first-output"
        second_output = root / "second-output"
        first = compile_starter(first_project, first_output)
        second = compile_starter(second_project, second_output)
        assert first.returncode == 0, first.stderr
        assert second.returncode == 0, second.stderr
        assert (first_output / "manifests" / "current.json").read_bytes() == (
            second_output / "manifests" / "current.json"
        ).read_bytes()
        assert artifact_hashes(first_output) == artifact_hashes(second_output)


def test_invalid_scene_does_not_replace_current_manifest() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        output = root / "output"
        shutil.copytree(STARTER_ROOT, project)
        assert compile_starter(project, output).returncode == 0
        current = output / "manifests" / "current.json"
        original = current.read_bytes()
        scene_path = project / "Scenes" / "StarterArena.sagascene"
        scene = load(scene_path)
        scene["unknownField"] = True
        write_json(scene_path, scene)
        failed = compile_starter(project, output, "compile-scenes")
        assert failed.returncode == 1
        assert current.read_bytes() == original
        result = load(output / "compile-result.json")
        assert "Content.Schema.UnknownField" in [item["code"] for item in result["diagnostics"]]


def test_editable_profiles_compile_to_static_models() -> None:
    check_profiles(run_cli, load, write_json, REPO_ROOT)


def test_editable_quad_mesh_compiles_to_static_model() -> None:
    check_quad_mesh(run_cli, load, write_json, REPO_ROOT)


def test_a_character_keeps_its_joints_and_animations() -> None:
    check_character(run_cli, load, write_json, REPO_ROOT)


def test_paint_keeps_marks_and_compiles_a_transparent_sprite() -> None:
    check_paint(run_cli, load, write_json, REPO_ROOT)


def test_static_model_preserves_surface_and_rejects_bad_buffers() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "EmptyProject"
        shutil.copytree(REPO_ROOT / "Samples" / "EmptyProject", project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "EmptyProject.sagaproj"
        info = load(manifest)
        relative = "Content/Models/saga.test/model.asset.json"
        info["assets"].append({"id": "saga.test", "kind": "static-model", "path": relative})
        write_json(manifest, info)

        def encode(data: bytes) -> str:
            return base64.b64encode(data).decode("ascii")

        vertices = struct.pack("<24f", 0, 0, 0, 0, 1, 0, 0, 0,
                               1, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1)
        geometry = {"verticesF32": encode(vertices), "indicesU32": encode(struct.pack("<3I", 0, 1, 2))}
        image = {"width": 1, "height": 1, "rgba8": "/wAA/w=="}
        source = {"schemaVersion": 1, "assetId": "saga.test", "kind": "static-model", "geometry": geometry,
                  "material": {"baseColor": [1, 1, 1, 1], "roughness": 0.47, "metallic": 0,
                               "shaderDependency": "renderer.solid", "albedo": image},
                  "provenance": {"license": "CC0-1.0", "author": "Fixture", "origin": "triangle"}}
        write_json(project / relative, source)
        out = root / "compiled"
        result = run_cli("compile-assets", "--project", str(manifest), "--out", str(out))
        assert result.returncode == 0, result.stderr + result.stdout
        published = load(out / "manifests" / "current.json")
        payloads = {entry["artifactId"]: load(out / entry["path"])["payload"] for entry in published["artifacts"]}
        assert payloads["saga.test.mesh"] == {"primitive": "triangles", **geometry}
        surface = payloads["saga.test.material"]
        assert surface["albedo"] == image and surface["roughness"] == 0.47 and surface["metallic"] == 0

        scene_path = project / "Scenes" / "Main.sagascene"
        scene = load(scene_path)
        scene["entities"].append({"entityId": "model", "name": "Model", "components": [
            {"type": "Transform", "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
            {"type": "MeshRenderer", "meshAssetId": "saga.test.mesh", "materialAssetId": "saga.test.material"}]})
        write_json(scene_path, scene)
        run_cli("compile-scenes", "--project", str(manifest), "--out", str(root / "scenes"))
        assert "Scene.Asset.Unresolved" not in [
            item["code"] for item in load(root / "scenes" / "compile-result.json")["diagnostics"]]

        for field, invalid, code in [
            ("indicesU32", encode(struct.pack("<3I", 0, 1, 3)), "ModelGeometryInvalid"),
            ("verticesF32", encode(struct.pack("<f", float("nan")) + vertices[4:]), "ModelGeometryInvalid"),
            ("rgba8", "AAAA", "ModelAlbedoInvalid"),
            ("rgba8", "!!!!!!!!", "ModelAlbedoInvalid"),
        ]:
            bad = json.loads(json.dumps(source))
            target = bad["geometry"] if field != "rgba8" else bad["material"]["albedo"]
            target[field] = invalid
            write_json(project / relative, bad)
            rejected = root / ("bad-" + field + "-" + str(len(invalid)))
            result = run_cli("compile-assets", "--project", str(manifest), "--out", str(rejected))
            assert result.returncode != 0
            assert "Asset.Source." + code in [
                item["code"] for item in load(rejected / "compile-result.json")["diagnostics"]]


def test_builtin_primitives_need_no_project_asset() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "EmptyProject"
        shutil.copytree(REPO_ROOT / "Samples" / "EmptyProject", project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "EmptyProject.sagaproj"
        builtins = {"saga.primitive.cube.mesh", "saga.primitive.cube.material",
                    "saga.primitive.plane.mesh", "saga.primitive.plane.material"}

        # The editor builds assets alone and gets every built-in shape.
        assets = root / "assets"
        result = run_cli("compile-assets", "--project", str(manifest), "--out", str(assets))
        assert result.returncode == 0, result.stderr + result.stdout
        assert builtins <= set(artifact_hashes(assets))

        # A scene resolves a built-in shape by id. (Without a script manifest the
        # scene build still fails, but only for that reason.)
        scene_path = project / "Scenes" / "Main.sagascene"
        original_scene = load(scene_path)

        def scene_codes(mesh_id: str) -> list[str]:
            scene = json.loads(json.dumps(original_scene))
            scene["entities"].append({"entityId": "cube", "name": "Cube", "components": [
                {"type": "Transform", "position": [0, 0.5, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                {"type": "MeshRenderer", "meshAssetId": mesh_id,
                 "materialAssetId": "saga.primitive.cube.material"}]})
            write_json(scene_path, scene)
            output = root / ("scenes-" + mesh_id)
            run_cli("compile-scenes", "--project", str(manifest), "--out", str(output))
            return [item["code"] for item in load(output / "compile-result.json")["diagnostics"]]

        assert "Scene.Asset.Unresolved" not in scene_codes("saga.primitive.cube.mesh")
        assert "Scene.Asset.Unresolved" in scene_codes("saga.primitive.sphere.mesh")
        write_json(scene_path, original_scene)

        # Project assets cannot take a built-in shape's name.
        asset_path = project / "Assets" / "Ground.asset.json"
        asset = load(asset_path)
        asset["assetId"] = "saga.primitive.ground"
        write_json(asset_path, asset)
        project_manifest = load(manifest)
        project_manifest["assets"][0]["id"] = "saga.primitive.ground"
        write_json(manifest, project_manifest)
        refused = root / "refused"
        result = run_cli("compile-assets", "--project", str(manifest), "--out", str(refused))
        assert result.returncode != 0
        assert "Asset.Source.IdReserved" in [
            item["code"] for item in load(refused / "compile-result.json")["diagnostics"]]


def test_two_dimensional_scene_uses_an_orthographic_camera() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "EmptyProject"
        shutil.copytree(REPO_ROOT / "Samples" / "EmptyProject", project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "EmptyProject.sagaproj"
        scene_path = project / "Scenes" / "Main.sagascene"
        original_scene = load(scene_path)

        def scene_codes(dimension: object, camera: dict) -> list[str]:
            scene = json.loads(json.dumps(original_scene))
            if dimension is not None:
                scene["dimension"] = dimension
            for entity in scene["entities"]:
                entity["components"] = [
                    {"type": "Camera", "primary": True, "nearClip": 0.1, "farClip": 100, **camera}
                    if component["type"] == "Camera" else component
                    for component in entity["components"]]
            write_json(scene_path, scene)
            output = root / ("scenes-" + str(len(list(root.iterdir()))))
            run_cli("compile-scenes", "--project", str(manifest), "--out", str(output))
            return [item["code"] for item in load(output / "compile-result.json")["diagnostics"]]

        orthographic = {"projection": "Orthographic", "orthographicSize": 5}
        perspective = {"projection": "Perspective", "verticalFovDegrees": 60}
        rejected = {"Scene.Component.CameraInvalid", "Scene.Source.DimensionInvalid",
                    "Content.Schema.UnknownField", "Content.Schema.FiniteNumberRequired"}
        assert not rejected & set(scene_codes("2D", orthographic))
        assert not rejected & set(scene_codes("3D", perspective))
        assert not rejected & set(scene_codes(None, perspective))
        assert "Scene.Source.DimensionInvalid" in scene_codes("2.5D", orthographic)
        assert "Scene.Component.CameraInvalid" in scene_codes("2D", {**orthographic, "orthographicSize": 0})
        # Each projection takes only its own setting.
        assert "Content.Schema.UnknownField" in scene_codes("2D", {**orthographic, "verticalFovDegrees": 60})
        assert "Content.Schema.UnknownField" in scene_codes("3D", {**perspective, "orthographicSize": 5})


def test_tilemap_cells_are_checked_as_the_editor_checks_them() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "EmptyProject"
        shutil.copytree(REPO_ROOT / "Samples" / "EmptyProject", project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "EmptyProject.sagaproj"

        # A new tilemap paints with the built-in tile shapes.
        assets = root / "assets"
        result = run_cli("compile-assets", "--project", str(manifest), "--out", str(assets))
        assert result.returncode == 0, result.stderr + result.stdout
        tiles = {f"saga.primitive.tile-{name}.{kind}" for name in ("floor", "wall", "barrier", "metal", "grid")
                 for kind in ("mesh", "material")}
        assert tiles <= set(artifact_hashes(assets))
        terrains = {f"saga.primitive.terrain-{name}-{edges}.{kind}" for name in ("grass", "ground", "water")
                    for edges in range(16) for kind in ("mesh", "material")}
        assert terrains <= set(artifact_hashes(assets))
        # And a picture for each inside corner: 47 for each terrain in all.
        def possible(edges: int) -> int:
            return ((1 if edges & 1 and edges & 2 else 0) | (2 if edges & 2 and edges & 4 else 0) |
                    (4 if edges & 4 and edges & 8 else 0) | (8 if edges & 8 and edges & 1 else 0))
        cornered = {f"saga.primitive.terrain-{name}-{edges}-{corners}.mesh" for name in ("grass", "ground", "water")
                    for edges in range(16) for corners in range(1, 16) if corners & ~possible(edges) == 0}
        assert len(cornered) == 3 * 31
        assert cornered <= set(artifact_hashes(assets))
        assert "saga.primitive.terrain-grass-1-1.mesh" not in set(artifact_hashes(assets))

        scene_path = project / "Scenes" / "Main.sagascene"
        original_scene = load(scene_path)
        wall = {"tileId": "wall", "name": "Wall", "meshAssetId": "saga.primitive.tile-wall.mesh",
                "materialAssetId": "saga.primitive.tile-wall.material", "solid": True}

        def scene_codes(tilemap: dict, schema: int = 2, dimension: str = "3D") -> list[str]:
            scene = json.loads(json.dumps(original_scene))
            scene["schemaVersion"] = schema
            scene["dimension"] = dimension
            # Kinds and places are schema 3; the older schemas know neither.
            for entity in scene["entities"]:
                entity.pop("kind", None)
                entity.pop("place", None)
            scene["entities"].append({"entityId": "tiles", "name": "Tiles", "components": [
                {"type": "Transform", "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
                {"type": "Tilemap", "cellSize": 1, "tiles": [wall], "cells": [], **tilemap}]})
            write_json(scene_path, scene)
            output = root / ("scenes-" + str(len(list(root.iterdir()))))
            run_cli("compile-scenes", "--project", str(manifest), "--out", str(output))
            return [item["code"] for item in load(output / "compile-result.json")["diagnostics"]]

        rejected = {"Scene.Component.Unknown", "Scene.Component.TilemapInvalid", "Scene.Asset.Unresolved",
                    "Content.Schema.UnknownField", "Scene.Tilemap.IdTaken"}
        # Without a script manifest the scene build still fails, but only for that reason.
        assert not rejected & set(scene_codes({"cells": [{"x": 0, "y": 0, "tileId": "wall"},
                                                        {"x": -3, "y": 2, "tileId": "wall"}]}))
        assert "Scene.Component.Unknown" in scene_codes({}, schema=1)
        assert "Scene.Component.TilemapInvalid" in scene_codes({"cellSize": 0})
        assert "Scene.Component.TilemapInvalid" in scene_codes({"cells": [{"x": 0.5, "y": 0, "tileId": "wall"}]})
        assert "Scene.Component.TilemapInvalid" in scene_codes({"cells": [{"x": 0, "y": 0, "tileId": "lava"}]})
        assert "Scene.Component.TilemapInvalid" in scene_codes(
            {"cells": [{"x": 1, "y": 1, "tileId": "wall"}, {"x": 1, "y": 1, "tileId": "wall"}]})
        assert "Scene.Asset.Unresolved" in scene_codes({"tiles": [{**wall, "meshAssetId": "saga.primitive.tile-lava.mesh"}]})
        assert "Scene.Component.TilemapInvalid" in scene_codes({"layer": 2})
        assert "Scene.Component.TilemapInvalid" in scene_codes({"layer": "Sky"})
        assert not rejected & set(scene_codes({"layer": "Foreground", "order": 3}))
        # A ledge is a solid tile that holds from above, in a 2D scene only.
        ledge = {**wall, "tileId": "ledge", "name": "Ledge", "oneWay": True}
        ledges = {"tiles": [wall, ledge], "cells": [{"x": 0, "y": 0, "tileId": "ledge"},
                                                    {"x": 1, "y": 0, "tileId": "ledge"},
                                                    {"x": 0, "y": -1, "tileId": "wall"}]}
        assert not rejected & set(scene_codes(ledges, dimension="2D"))
        assert "Scene.Component.TilemapInvalid" in scene_codes(ledges)
        assert "Scene.Component.TilemapInvalid" in scene_codes(
            {"tiles": [wall, {**ledge, "solid": False}], "cells": []}, dimension="2D")
        # Saga's terrains: a picture for each way a tile's sides join more of it.
        grass = [{"tileId": f"grass-{edges}", "name": "Grass", "meshAssetId": f"saga.primitive.terrain-grass-{edges}.mesh",
                  "materialAssetId": f"saga.primitive.terrain-grass-{edges}.material", "solid": False,
                  "terrain": "grass", "edges": edges} for edges in range(16)]
        painted = {"tiles": [wall, *grass], "cells": [{"x": 0, "y": 0, "tileId": "grass-2"},
                                                       {"x": 1, "y": 0, "tileId": "grass-8"}]}
        assert not rejected & set(scene_codes(painted, dimension="2D"))
        assert "Scene.Asset.Unresolved" in scene_codes(
            {"tiles": [{**grass[0], "meshAssetId": "saga.primitive.terrain-grass-16.mesh"}]}, dimension="2D")
        assert "Scene.Asset.Unresolved" in scene_codes(
            {"tiles": [{**grass[0], "materialAssetId": "saga.primitive.terrain-lava-0.material"}]}, dimension="2D")
        assert "Scene.Component.TilemapInvalid" in scene_codes(
            {"tiles": [{**grass[0], "edges": 16}]}, dimension="2D")
        assert "Scene.Component.TilemapInvalid" in scene_codes(
            {"tiles": [{key: value for key, value in grass[0].items() if key != "terrain"}]}, dimension="2D")
        inside = {**grass[15], "tileId": "grass-15-5", "meshAssetId": "saga.primitive.terrain-grass-15-5.mesh",
                  "materialAssetId": "saga.primitive.terrain-grass-15-5.material", "corners": 5}
        assert not rejected & set(scene_codes({"tiles": [wall, inside]}, dimension="2D"))
        assert "Scene.Component.TilemapInvalid" in scene_codes({"tiles": [{**grass[1], "corners": 1}]}, dimension="2D")
        assert "Scene.Asset.Unresolved" in scene_codes(
            {"tiles": [{**grass[1], "meshAssetId": "saga.primitive.terrain-grass-1-1.mesh"}]}, dimension="2D")


def test_sprites_draw_a_picture_and_2d_colliders_take_points() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "EmptyProject"
        shutil.copytree(REPO_ROOT / "Samples" / "EmptyProject", project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "EmptyProject.sagaproj"

        # The built-in sprites come with every asset build, as see-through pictures.
        assets = root / "assets"
        result = run_cli("compile-assets", "--project", str(manifest), "--out", str(assets))
        assert result.returncode == 0, result.stderr + result.stdout
        sprites = {f"saga.primitive.sprite-{name}.{kind}" for name in ("square", "circle")
                   for kind in ("mesh", "material")}
        assert sprites <= set(artifact_hashes(assets))

        scene_path = project / "Scenes" / "Main.sagascene"
        original_scene = load(scene_path)
        transform = {"type": "Transform", "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}
        sprite = {"type": "Sprite", "spriteAssetId": "saga.primitive.sprite-circle", "color": [1, 0.5, 0.5, 1],
                  "flipX": True, "flipY": False, "layer": "Foreground", "order": 3}

        def compile_with(entity: dict, dimension: str = "2D") -> tuple[list[str], Path]:
            scene = json.loads(json.dumps(original_scene))
            scene["dimension"] = dimension
            scene["entities"].append({"entityId": "thing", "name": "Thing", "kind": entity.pop("kind", "Group"),
                                      "place": "World", **entity})
            write_json(scene_path, scene)
            output = root / ("scenes-" + str(len(list(root.iterdir()))))
            run_cli("compile-scenes", "--project", str(manifest), "--out", str(output))
            return [item["code"] for item in load(output / "compile-result.json")["diagnostics"]], output

        def codes(entity: dict, dimension: str = "2D") -> list[str]:
            return compile_with(entity, dimension)[0]

        rejected = {"Scene.Component.SpriteInvalid", "Scene.Component.SpriteAndShape",
                    "Scene.Component.SpriteAssetNotSprite", "Scene.Asset.Unresolved", "Scene.Component.Unknown",
                    "Content.Schema.UnknownField", "Scene.Entity.KindIncomplete", "Scene.Entity.KindUnknown",
                    "Scene.Component.ColliderInvalid", "Scene.Component.ColliderNeeds2D",
                    "Scene.Component.ColliderPointsInvalid"}
        assert not rejected & set(codes({"kind": "Sprite", "components": [transform, sprite]}))
        # A sprite may stand in a 3D scene too.
        assert not rejected & set(codes({"kind": "Sprite", "components": [transform, sprite]}, "3D"))
        assert "Scene.Entity.KindIncomplete" in codes({"kind": "Sprite", "components": [transform]})
        assert "Scene.Component.SpriteInvalid" in codes({"components": [transform, {**sprite, "layer": "Sky"}]})
        assert "Scene.Component.SpriteInvalid" in codes({"components": [transform, {**sprite, "order": 1.5}]})
        assert "Scene.Component.SpriteInvalid" in codes({"components": [transform, {**sprite, "color": [2, 0, 0, 1]}]})
        assert "Content.Schema.UnknownField" in codes({"components": [transform, {**sprite, "tiled": True}]})
        assert "Scene.Asset.Unresolved" in codes(
            {"components": [transform, {**sprite, "spriteAssetId": "saga.primitive.sprite-star"}]})
        # A model is not a picture.
        assert "Scene.Component.SpriteAssetNotSprite" in codes(
            {"components": [transform, {**sprite, "spriteAssetId": "saga.primitive.cube"}]})
        assert "Scene.Component.SpriteAndShape" in codes({"components": [transform, sprite, {
            "type": "MeshRenderer", "meshAssetId": "saga.primitive.cube.mesh",
            "materialAssetId": "saga.primitive.cube.material"}]})

        # A flipbook plays the sprite's pictures; each frame must compile.
        animation = {"type": "SpriteAnimation", "playing": "idle", "followMotion": True, "faceMovement": True,
                     "clips": [{"name": "idle", "framesPerSecond": 8, "loop": True,
                                "frames": ["saga.primitive.sprite-square", "saga.primitive.sprite-circle"]}]}
        codes_with_clips, built = compile_with({"kind": "Sprite", "components": [transform, sprite, animation]})
        assert not rejected & set(codes_with_clips)
        assert "Scene.Component.SpriteAnimationInvalid" not in codes_with_clips
        assert "Scene.Component.SpriteAnimationNeedsSprite" in codes({"components": [transform, animation]})
        assert "Scene.Component.SpriteAnimationInvalid" in codes(
            {"components": [transform, sprite, {**animation, "playing": "swim"}]})
        assert "Scene.Component.SpriteAnimationInvalid" in codes(
            {"components": [transform, sprite, {**animation, "clips": [{**animation["clips"][0], "framesPerSecond": 0}]}]})
        assert "Scene.Asset.Unresolved" in codes({"components": [transform, sprite, {
            **animation, "clips": [{**animation["clips"][0], "frames": ["saga.primitive.sprite-star"]}]}]})

        # A 2D camera follows, eases, keeps to bounds; far things move less with it.
        follow = {"type": "Camera2D", "followEntityId": "thing", "smoothing": 0.2, "offset": [0, 1],
                  "deadZone": [2, 1], "pixelsPerUnit": 16, "bounds": {"min": [0, 0], "max": [50, 20]}}
        assert "Scene.Component.Camera2DInvalid" not in codes({"components": [transform, follow]})
        assert "Scene.Component.Camera2DInvalid" in codes({"components": [transform, {**follow, "smoothing": -1}]})
        assert "Scene.Component.Camera2DInvalid" in codes(
            {"components": [transform, {**follow, "bounds": {"min": [5, 0], "max": [1, 20]}}]})
        assert "Scene.Component.ParallaxInvalid" not in codes(
            {"components": [transform, {"type": "Parallax", "factor": [0.2, 0.5]}]})
        assert "Scene.Component.ParallaxInvalid" in codes(
            {"components": [transform, {"type": "Parallax", "factor": [3, 0.5]}]})
        # The screen fades out of the scene and into the next.
        fade = {"type": "SceneFade", "fadeOut": 0.4, "fadeIn": 0.4, "color": [0, 0, 0]}
        assert "Scene.Component.SceneFadeInvalid" not in codes({"components": [transform, fade]})
        assert "Scene.Component.SceneFadeInvalid" in codes({"components": [transform, {**fade, "fadeIn": 8}]})
        assert "Scene.Component.SceneFadeInvalid" in codes({"components": [transform, {**fade, "color": [2, 0, 0]}]})
        # Seen from above: lower sprites in front, clips by the way it walks,
        # named moments on frames, and nothing falling.
        above = {**animation, "view": "TopDown",
                 "clips": [{**animation["clips"][0], "events": [{"frame": 2, "name": "step"}]}]}
        codes_above = codes({"kind": "Sprite", "components": [
            transform, {**sprite, "sortByY": True}, above, {"type": "Gravity2D", "gravity": [0, 0]}]})
        assert not rejected & set(codes_above)
        assert "Scene.Component.SpriteAnimationInvalid" not in codes_above
        assert "Scene.Component.Gravity2DInvalid" not in codes_above
        assert "Scene.Component.SpriteAnimationInvalid" in codes({"components": [transform, sprite, {
            **above, "clips": [{**above["clips"][0], "events": [{"frame": 3, "name": "step"}]}]}]})
        assert "Scene.Component.SpriteAnimationInvalid" in codes(
            {"components": [transform, sprite, {**above, "view": "Isometric"}]})
        assert "Scene.Component.SpriteInvalid" in codes({"components": [transform, {**sprite, "sortByY": 1}]})
        assert "Scene.Component.Gravity2DInvalid" in codes(
            {"components": [transform, {"type": "Gravity2D", "gravity": [0, -5000]}]})
        # Joints: a door on a hinge, a rope to the world, a lift on a slider.
        hinge = {"type": "Joint2D", "joint": "Hinge", "connectedEntityId": "", "anchor": [-0.5, 0],
                 "limit": [-1.5, 1.5], "motor": [1, 50], "breakForce": 500}
        rope = {"type": "Joint2D", "joint": "Distance", "connectedEntityId": "", "anchor": [0, 0.5],
                "connectedAnchor": [0, 4], "limit": [0, 3.5]}
        lift = {"type": "Joint2D", "joint": "Slider", "connectedEntityId": "", "anchor": [0, 0], "axis": [0, 1],
                "limit": [0, 6], "spring": [2, 0.5], "collideConnected": True}
        codes_joints = codes({"components": [transform, hinge, rope, lift]})
        assert not rejected & set(codes_joints)
        assert "Scene.Component.Joint2DInvalid" not in codes_joints
        assert "Scene.Component.DuplicateType" not in codes_joints
        assert "Scene.Component.Joint2DInvalid" in codes({"components": [transform, hinge]}, "3D")
        assert "Scene.Component.Joint2DInvalid" in codes({"components": [transform, {**hinge, "joint": "Rope"}]})
        assert "Scene.Component.Joint2DInvalid" in codes({"components": [transform, {**hinge, "limit": [1, -1]}]})
        assert "Scene.Component.Joint2DInvalid" in codes({"components": [transform, {**hinge, "axis": [0, 1]}]})
        assert "Scene.Component.Joint2DInvalid" in codes(
            {"components": [transform, {**hinge, "joint": "Weld", "motor": [1, 50]}]})
        assert "Scene.Component.Joint2DInvalid" in codes({"components": [transform, {**hinge, "connectedEntityId": "thing"}]})
        assert "Scene.Component.Joint2DTargetMissing" in codes(
            {"components": [transform, {**hinge, "connectedEntityId": "nowhere"}]})
        assert "Scene.Component.Joint2DInvalid" in codes({"components": [transform, *[hinge] * 9]})

        collider = {"type": "Collider", "shape": "Polygon", "size": [1, 1, 1], "center": [0, 0, 0],
                    "friction": 0.5, "restitution": 0, "isTrigger": False, "layer": 0,
                    "points": [[-0.5, -0.5], [0.5, -0.5], [0, 0.5]]}
        edge = {**collider, "shape": "Edge", "points": [[-4, 0], [4, 0]], "oneWay": True}
        assert not rejected & set(codes({"components": [transform, collider]}))
        assert not rejected & set(codes({"components": [transform, edge]}))
        assert "Scene.Component.ColliderNeeds2D" in codes({"components": [transform, collider]}, "3D")
        assert "Scene.Component.ColliderPointsInvalid" in codes(
            {"components": [transform, {**collider, "points": [[0, 0], [1, 0]]}]})
        assert "Scene.Component.ColliderPointsInvalid" in codes(
            {"components": [transform, {**collider, "shape": "Box"}]})


def test_scene_objects_have_a_kind_and_live_in_a_place() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "EmptyProject"
        shutil.copytree(REPO_ROOT / "Samples" / "EmptyProject", project, ignore=shutil.ignore_patterns("Build"))
        manifest = project / "EmptyProject.sagaproj"
        scene_path = project / "Scenes" / "Main.sagascene"
        original_scene = load(scene_path)
        assert original_scene["schemaVersion"] == 3
        assert all("kind" in entity and entity["place"] == "World" for entity in original_scene["entities"])

        def scene_codes(change) -> list[str]:
            scene = json.loads(json.dumps(original_scene))
            change(scene)
            write_json(scene_path, scene)
            output = root / ("scenes-" + str(len(list(root.iterdir()))))
            run_cli("compile-scenes", "--project", str(manifest), "--out", str(output))
            return [item["code"] for item in load(output / "compile-result.json")["diagnostics"]]

        def entity(scene: dict, entity_id: str) -> dict:
            return next(item for item in scene["entities"] if item["entityId"] == entity_id)

        rejected = {"Scene.Entity.KindUnknown", "Scene.Entity.PlaceUnknown", "Scene.Entity.KindIncomplete",
                    "Scene.Entity.PlaceMismatch", "Scene.Source.DimensionMissing", "Content.Schema.UnknownField",
                    "Content.Schema.VersionUnsupported"}
        # Without a script manifest the scene build still fails, but only for that reason.
        assert not rejected & set(scene_codes(lambda scene: None))

        def stored_ground(scene: dict) -> None:
            entity(scene, "ground")["place"] = "ServerStorage"
            scene["entities"].append({"entityId": "stone", "name": "Stone", "kind": "Group",
                "place": "ServerStorage", "parentEntityId": "ground", "components": [
                {"type": "Transform", "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}]})
        assert not rejected & set(scene_codes(stored_ground))

        assert "Scene.Entity.KindUnknown" in scene_codes(lambda scene: entity(scene, "ground").update(kind="Spaceship"))
        assert "Scene.Entity.PlaceUnknown" in scene_codes(lambda scene: entity(scene, "ground").update(place="Attic"))
        assert "Scene.Entity.KindIncomplete" in scene_codes(lambda scene: entity(scene, "sun").update(kind="Camera"))
        assert "Scene.Source.DimensionMissing" in scene_codes(lambda scene: scene.pop("dimension"))

        def wandering_child(scene: dict) -> None:
            stored_ground(scene)
            entity(scene, "stone")["place"] = "World"
        assert "Scene.Entity.PlaceMismatch" in scene_codes(wandering_child)
        assert "Content.Schema.UnknownField" in scene_codes(lambda scene: scene.update(schemaVersion=2))


def test_material_surface_values_are_optional_and_range_checked() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = copy_starter(root)
        plain = root / "plain"
        assert compile_starter(project, plain).returncode == 0
        plain_hashes = artifact_hashes(plain)

        # Setting them changes only that material; the rest keep their hashes.
        asset_path = project / "Assets" / "Ground.asset.json"
        asset = load(asset_path)
        asset["material"]["metallic"] = 0
        asset["material"]["roughness"] = 0.9
        asset["material"]["clearCoat"] = 1
        asset["material"]["clearCoatRoughness"] = 0.05
        write_json(asset_path, asset)
        surfaced = root / "surfaced"
        result = compile_starter(project, surfaced)
        assert result.returncode == 0, result.stderr + result.stdout
        surfaced_hashes = artifact_hashes(surfaced)
        changed = {key for key in plain_hashes if plain_hashes[key] != surfaced_hashes.get(key)}
        assert changed == {"starter-arena.ground.material"}, changed
        manifest = load(surfaced / "manifests" / "current.json")
        entry = next(item for item in manifest["artifacts"]
                     if item["artifactId"] == "starter-arena.ground.material")
        payload = load(surfaced / entry["path"])["payload"]
        assert payload["metallic"] == 0 and payload["roughness"] == 0.9
        assert payload["clearCoat"] == 1 and payload["clearCoatRoughness"] == 0.05

        for key in ("roughness", "clearCoat", "clearCoatRoughness"):
            refused_asset = copy.deepcopy(asset)
            refused_asset["material"][key] = 1.5
            write_json(asset_path, refused_asset)
            refused = root / ("refused-" + key)
            assert compile_starter(project, refused).returncode != 0, key
            assert "Asset.Source.MaterialSurfaceInvalid" in [
                item["code"] for item in load(refused / "compile-result.json")["diagnostics"]], key


LOCK_TESTS = (
    test_package_resolution_is_offline_and_deterministic_across_roots,
    test_lock_verify_rejects_stale_intent_and_corrupt_artifact_hash,
    test_refresh_reports_a_missing_package_id_without_replacing_current,
    test_lock_verify_names_a_project_change_that_keeps_its_dependencies,
    test_a_project_without_built_in_packages_resolves,
    test_lock_upgrade_requires_a_verified_v1_graph,
    test_lock_verify_rejects_mismatched_selected_generation,
    test_runtime_bridge_mutation_before_generation_publish_preserves_current,
)


def run_all() -> None:
    tests = [
        lambda: run_package_transaction_tests(
            run_cli, load, REPO_ROOT, ARENA_ROOT, RUNTIME_BRIDGE_ASSEMBLY),
        *LOCK_TESTS,
        test_resolution_rejects_missing_artifacts_modules_and_provenance_gaps,
        test_project_local_package_cannot_supply_executable_artifacts,
        test_local_data_resolves_only_selected_modules,
        test_local_data_discovery_does_not_change_selection,
        test_local_data_rejects_invalid_sources_and_executable_metadata,
        lambda: run_code_package_tests(
            run_cli, load, copy_starter, run_resolve, REPO_ROOT, RUNTIME_BRIDGE_ASSEMBLY),
        lambda: run_dependency_tests(
            run_cli, load, copy_starter, run_resolve, REPO_ROOT, RUNTIME_BRIDGE_ASSEMBLY),
        test_resolution_failure_injection_preserves_complete_generation,
        test_duplicate_package_artifact_identity_is_rejected,
        test_starter_content_is_deterministic_across_clean_roots,
        test_static_model_preserves_surface_and_rejects_bad_buffers,
        test_editable_profiles_compile_to_static_models,
        test_editable_quad_mesh_compiles_to_static_model,
        test_a_character_keeps_its_joints_and_animations,
        test_paint_keeps_marks_and_compiles_a_transparent_sprite,
        test_builtin_primitives_need_no_project_asset,
        test_two_dimensional_scene_uses_an_orthographic_camera,
        test_tilemap_cells_are_checked_as_the_editor_checks_them,
        test_scene_objects_have_a_kind_and_live_in_a_place,
        test_material_surface_values_are_optional_and_range_checked,
        *VISIBLE_SLICE_TESTS,
        test_invalid_scene_does_not_replace_current_manifest,
        test_validate_multiplayer_sandbox_passes,
        test_asset_validate_reports_missing_source_truth_for_placeholder_assets,
        test_asset_validate_accepts_explicit_asset_source_manifest_and_package_evidence,
        test_asset_validate_fails_when_supplied_package_asset_manifest_is_missing,
        test_asset_validate_duplicate_id_and_missing_root_fail_deterministically,
        test_profile_validation_failures_are_deterministic,
        test_non_sagaproj_manifest_is_rejected,
        test_missing_profile_and_missing_launch_profile_fail,
        test_stage_creates_deterministic_package_and_preserves_sources,
        test_stage_rejects_output_outside_build_packages,
        test_profile_matrix_reports_supported_headless_profile_without_publish_evidence,
        test_source_truth_alignment_reads_profiles_and_supplied_gates_without_staging,
        test_publish_check_passes_and_blocks_on_evidence,
        test_publish_check_accepts_and_blocks_policy_evidence,
        test_smoke_missing_package_or_executable_fails_clearly,
        test_missing_project_returns_missing_input,
    ]
    if os.environ.get("SAGA_RUN_PACKAGED_NATIVE_SMOKE") == "1":
        tests.append(test_packaged_smoke_runs_headless_and_records_client_deferral)
    else:
        print("SagaPackager native smoke skipped; set SAGA_RUN_PACKAGED_NATIVE_SMOKE=1 after building MultiplayerSandboxHeadless")
    for test in tests:
        test()
    print(f"{len(tests)} SagaPackager CLI tests passed")


if __name__ == "__main__":
    if sys.argv[1:] == ["--locks"]:
        for test in LOCK_TESTS:
            test()
        print(f"{len(LOCK_TESTS)} package lock tests passed")
    else:
        run_all()
