# SPDX-License-Identifier: MPL-2.0
"""Real subprocess coverage for the long-lived language-service protocol."""

from __future__ import annotations

import json
import hashlib
import os
import queue
import shutil
import subprocess
import tempfile
import threading
import time
from pathlib import Path

from .support.environment import (
    ARENA_RUSH_ROOT,
    CLI_ASSEMBLY,
    PACKAGER_ASSEMBLY,
    REPO_ROOT,
    RUNTIME_BRIDGE_ASSEMBLY,
    ensure_cli_built,
)
from .support.worker import ensure_packager_built


def _sha256_text(value: str) -> str:
    return "sha256:" + hashlib.sha256(value.encode("utf-8")).hexdigest()


def _request(request_id: int, method: str, root: Path, **extra: object) -> dict[str, object]:
    value: dict[str, object] = {
        "schemaVersion": 1,
        "protocolVersion": 1,
        "messageType": "request",
        "requestId": request_id,
        "projectSessionId": "language-service-test",
        "method": method,
        "projectSnapshotIdentity": "snapshot-1",
        "payload": {},
    }
    value.update(extra)
    if method == "project/open" and "payload" not in extra:
        value["payload"] = {"canonicalRoot": str(root)}
    return value


def _run(messages: list[dict[str, object]]) -> tuple[list[dict[str, object]], str, int]:
    env = os.environ.copy()
    env.setdefault("DOTNET_CLI_HOME", os.path.join(tempfile.gettempdir(), "sagascript-language-service-home"))
    env.setdefault("DOTNET_CLI_TELEMETRY_OPTOUT", "1")
    ensure_cli_built(env)
    process = subprocess.Popen(
        ["dotnet", str(CLI_ASSEMBLY), "language-service", "--stdio"],
        cwd=REPO_ROOT,
        env=env,
        text=True,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    stdout, stderr = process.communicate(
        "".join(json.dumps(message, ensure_ascii=True) + "\n" for message in messages),
        timeout=20,
    )
    return [json.loads(line) for line in stdout.splitlines()], stderr, process.returncode


def _run_in_order(messages: list[dict[str, object]]) -> dict[int, dict[str, object]]:
    """Wait for each reply. Reconfiguration cancels outstanding projection requests."""
    env = os.environ.copy()
    env.setdefault("DOTNET_CLI_HOME",
                   os.path.join(tempfile.gettempdir(), "sagascript-language-service-home"))
    env.setdefault("DOTNET_CLI_TELEMETRY_OPTOUT", "1")
    ensure_cli_built(env)
    process = subprocess.Popen(
        ["dotnet", str(CLI_ASSEMBLY), "language-service", "--stdio"],
        cwd=REPO_ROOT, env=env, text=True, stdin=subprocess.PIPE,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    assert process.stdin is not None and process.stdout is not None
    by_id: dict[int, dict[str, object]] = {}
    for message in messages:
        process.stdin.write(json.dumps(message, ensure_ascii=True) + "\n")
        process.stdin.flush()
        while True:
            line = process.stdout.readline()
            assert line, "Language service closed before responding."
            response = json.loads(line)
            if (response["messageType"] != "notification" and
                    response["requestId"] == message["requestId"]):
                by_id[int(response["requestId"])] = response
                break
    process.stdin.close()
    code = process.wait(timeout=20)
    stderr = process.stderr.read() if process.stderr is not None else ""
    assert code == 0, stderr
    return by_id


def _package_snapshot(
    root: Path, *, extra_modules: dict[str, list[str]] | None = None,
) -> tuple[dict[str, object], Path]:
    env = os.environ.copy()
    env.setdefault("DOTNET_CLI_HOME", os.path.join(tempfile.gettempdir(), "sagascript-language-service-home"))
    env.setdefault("DOTNET_CLI_TELEMETRY_OPTOUT", "1")
    ensure_cli_built(env)
    ensure_packager_built(env)
    project_root = root / "arena-rush-fixture"
    shutil.copytree(
        ARENA_RUSH_ROOT,
        project_root,
        ignore=shutil.ignore_patterns("Build", ".saga"),
    )
    project = project_root / "ArenaRush.sagaproj"
    if extra_modules:
        intent = json.loads(project.read_text(encoding="utf-8"))
        version = intent["dependencies"][0]["version"]
        for package, modules in extra_modules.items():
            intent["dependencies"].append({
                "packageId": package, "modules": modules, "version": version,
            })
        project.write_text(json.dumps(intent, indent=2) + "\n", encoding="utf-8")
    packages = project_root / "Build/Packages"
    report = project_root / "Build/TestSetup/package-generation.json"
    report.parent.mkdir(parents=True)
    generated = subprocess.run(
        [
            "dotnet",
            str(PACKAGER_ASSEMBLY),
            "resolve" if extra_modules else "generation-refresh",
            "--project",
            str(project),
            "--engine-root",
            str(REPO_ROOT),
            "--lock",
            str(project_root / "SagaPackage.lock"),
            "--generated-out",
            str(packages),
            "--runtime-bridge",
            str(RUNTIME_BRIDGE_ASSEMBLY),
            "--out",
            str(report),
        ],
        cwd=REPO_ROOT,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    assert generated.returncode == 0, generated.stderr + generated.stdout
    current = json.loads((packages / "manifests/current.json").read_text())
    generation = packages / "generations" / current["generationId"][:16]
    ownership_source = generation / "api_ownership_v1.json"
    ownership = json.loads(ownership_source.read_text())
    references = json.loads((generation / "csharp_references_v1.json").read_text())
    reference_entry = next(item for item in references["references"]
                           if item["artifactId"] ==
                           "com.saga.gameplay.foundation.managed-reference")
    reference_source = generation / reference_entry["resolvedAssemblyLogicalPath"]
    reference = root / "packages" / reference_entry[
        "resolvedAssemblyLogicalPath"]
    manifest = root / "packages/api_ownership_v1.json"
    reference_manifest = root / "packages/csharp_references_v1.json"
    generation_manifest = root / "packages/generation.json"
    reference.parent.mkdir(parents=True)
    shutil.copy2(reference_source, reference)
    shutil.copy2(ownership_source, manifest)
    source_references = generation / "csharp_references_v1.json"
    source_generation = generation / "generation.json"
    shutil.copy2(source_references, reference_manifest)
    shutil.copy2(source_generation, generation_manifest)
    reference_hash = "sha256:" + hashlib.sha256(reference.read_bytes()).hexdigest()
    manifest_hash = "sha256:" + hashlib.sha256(manifest.read_bytes()).hexdigest()
    reference_manifest_hash = "sha256:" + hashlib.sha256(
        reference_manifest.read_bytes()).hexdigest()
    generation_manifest_hash = "sha256:" + hashlib.sha256(
        generation_manifest.read_bytes()).hexdigest()
    return {
        "canonicalRoot": str(root),
        "projectId": ownership["projectId"],
        "packageGenerationId": current["generationId"],
        "packageGeneration": current["generationHash"],
        "packageGraphHash": current["graphHash"],
        "generationManifest": {
            "path": str(generation_manifest), "hash": generation_manifest_hash},
        "referenceManifestHash": reference_manifest_hash,
        "referenceManifest": {
            "path": str(reference_manifest), "hash": reference_manifest_hash},
        "ownershipManifestHash": manifest_hash,
        "ownershipManifest": {"path": str(manifest), "hash": manifest_hash},
        "metadataReferences": [{"path": str(reference), "hash": reference_hash}],
    }, manifest


def test_reuses_workspace_and_rejects_stale_versions() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        document = root / "PlayerRules.cs"
        identity = {"documentId": "player-rules", "documentVersion": 1}
        source = "class PlayerRules { void Update() { System.Console.WriteLine(1); } }"
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "symbols", root, **identity, payload={}),
            _request(5, "document/change", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(6, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        assert stderr == ""
        symbols = next(item for item in responses if item["requestId"] == 4)
        assert any(symbol["name"] == "PlayerRules" for symbol in symbols["payload"])
        stale = next(item for item in responses if item["requestId"] == 5)
        assert stale["messageType"] == "error"
        assert stale["payload"]["code"] == "LanguageService.StaleDocument"


def test_utf16_positions_and_path_escape_fail_closed() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        document = root / "Utf16Rules.cs"
        non_ascii_identifier = "T" + chr(0x00FC) + "rkce"
        supplementary = chr(0x1F600)
        source = f'class {non_ascii_identifier} {{ string value = "{supplementary}"; }}'
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, documentId="utf16", documentVersion=1,
                     payload={"path": str(document), "text": source}),
            _request(4, "hover", root, documentId="utf16", documentVersion=1,
                     payload={"position": {"line": 0, "character": 7}}),
            _request(5, "document/open", root, documentId="escape", documentVersion=1,
                     payload={"path": str(root.parent / "Escape.cs"), "text": "class Escape {}"}),
            _request(6, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        hover = next(item for item in responses if item["requestId"] == 4)
        assert hover["messageType"] == "response", hover
        escape = next(item for item in responses if item["requestId"] == 5)
        assert escape["messageType"] == "error"
        assert escape["payload"]["code"] == "LanguageService.PathEscape"


def test_all_interactive_features_and_preflight() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        document = root / "FeatureRules.cs"
        source = ("namespace Sample;\r\npublic sealed class FeatureRules {\n"
                  "\tpublic int Value;\r\n"
                  "\tpublic int Read() { System.Console.WriteLine(Value); return Value; }\n}\n")
        identity = {"documentId": "feature-rules", "documentVersion": 1}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "diagnostics", root, **identity, payload={}),
            _request(5, "classifications", root, **identity, payload={}),
            _request(6, "completion", root, **identity,
                     payload={"position": {"line": 3, "character": 37}}),
            _request(7, "hover", root, **identity,
                     payload={"position": {"line": 3, "character": 47}}),
            _request(8, "definition", root, **identity,
                     payload={"position": {"line": 3, "character": 47}}),
            _request(9, "references", root, **identity,
                     payload={"position": {"line": 3, "character": 47}}),
            _request(10, "symbols", root, **identity, payload={}),
            _request(11, "preflight", root, **identity,
                     payload={"candidateText": "public sealed class Broken {"}),
            _request(12, "heartbeat", root),
            _request(13, "document/close", root, **identity, payload={}),
            _request(14, "project/close", root),
            _request(15, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses
                 if item["messageType"] != "notification"}
        for request_id in range(4, 13):
            assert by_id[request_id]["messageType"] == "response", by_id[request_id]
        assert isinstance(by_id[4]["payload"], list)
        assert by_id[5]["payload"]
        assert isinstance(by_id[6]["payload"], list)
        assert isinstance(by_id[7]["payload"], dict)
        assert by_id[8]["payload"]
        assert len(by_id[9]["payload"]) >= 2
        assert any(item["name"] == "FeatureRules" for item in by_id[10]["payload"])
        assert by_id[11]["payload"]["accepted"] is False
        assert by_id[12]["payload"]["alive"] is True


def test_malformed_envelope_is_fatal() -> None:
    responses, stderr, code = _run([{
        "schemaVersion": 2,
        "protocolVersion": 1,
        "messageType": "request",
        "requestId": 1,
        "projectSessionId": "invalid-version",
        "method": "initialize",
        "projectSnapshotIdentity": "snapshot",
        "payload": {},
    }])
    assert code == 2, stderr
    assert responses[0]["messageType"] == "fatal"
    assert responses[0]["payload"]["code"] == "LanguageService.MalformedEnvelope"


def test_controlled_edit_plans_exact_constant_initializer() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        document = root / "ArenaRushGameMode.cs"
        source = ("namespace ArenaRush; public sealed class ArenaRushGameMode { "
                  "private const int EnergyCoreScore = 10; "
                  "private const double EnergyCoreRespawnSeconds = 2.0; }")
        identity = {"documentId": "arena-rules", "documentVersion": 1}
        score_field = "field://ArenaRush.ArenaRushGameMode/EnergyCoreScore/initializer"
        respawn_field = "field://ArenaRush.ArenaRushGameMode/EnergyCoreRespawnSeconds/initializer"
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "controlled-edit/plan", root, **identity,
                     payload={"fieldId": score_field, "value": 20}),
            _request(5, "controlled-edit/plan", root, **identity,
                     payload={"fieldId": respawn_field, "value": 0.5}),
            _request(6, "controlled-projection", root, **identity,
                     payload={"sourceText": source,
                              "sourceHash": _sha256_text(source)}),
            _request(7, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        score = next(item for item in responses if item["requestId"] == 4)["payload"]
        respawn = next(item for item in responses if item["requestId"] == 5)["payload"]
        projection = next(item for item in responses if item["requestId"] == 6)["payload"]
        assert score["accepted"] is True
        assert score["oldValue"] == "10" and score["replacement"] == "20"
        assert respawn["oldValue"] == "2.0" and respawn["replacement"] == "0.5"
        assert projection["opaque"] is False
        assert len(projection["editableFields"]) == 2
        assert {item["value"] for item in projection["editableFields"]} == {"10", "2.0"}
        start = score["startByte"]
        end = score["endByte"]
        candidate = score["candidateText"].encode("utf-8")
        original = source.encode("utf-8")
        assert candidate[:start] == original[:start]
        assert candidate[start:start + 2] == b"20"
        assert candidate[start + 2:] == original[end:]


GENERAL_CONTROLLED_SOURCE = (
    "namespace Game.Rules;\n"
    "public sealed class Mover {\n"
    "  private const float Speed = 2.5f;\n"
    "  private const int Lives = 3;\n"
    "  private const bool Enabled = true;\n"
    "  private const string Label = \"Go\";\n"
    "  private const double Rate = -1.5;\n"
    "  private const int Ratio = 12 / Lives;\n"
    "  private const int Hex = 0x10;\n"
    "  private const string Verbatim = @\"x\";\n"
    "  private static readonly int Computed = 4;\n"
    "  private int _state = 5;\n"
    "  public sealed class Nested { public const int Depth = 2; }\n"
    "}\n"
    "public sealed class Generic<T> { private const int Hidden = 1; }\n"
)


def _field(owner: str, name: str) -> str:
    return f"field://{owner}/{name}/initializer"


def test_controlled_projection_covers_every_supported_constant() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        source = GENERAL_CONTROLLED_SOURCE
        identity = {"documentId": "mover", "documentVersion": 1}
        opaque_source = "namespace Game; public sealed class Empty { void Run() { } }"
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Mover.cs"), "text": source}),
            _request(4, "controlled-projection", root, **identity,
                     payload={"sourceText": source, "sourceHash": _sha256_text(source)}),
            _request(5, "controlled-projection", root, **identity,
                     payload={"sourceText": opaque_source,
                              "sourceHash": _sha256_text(opaque_source)}),
            _request(6, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        projection = next(item for item in responses if item["requestId"] == 4)["payload"]
        assert projection["opaque"] is False
        fields = {item["fieldId"]: item for item in projection["editableFields"]}
        owner = "Game.Rules.Mover"
        assert set(fields) == {
            _field(owner, "Speed"), _field(owner, "Lives"), _field(owner, "Enabled"),
            _field(owner, "Label"), _field(owner, "Rate"),
            _field(owner + ".Nested", "Depth"),
        }, sorted(fields)
        expected = {
            "Speed": ("Single", "2.5f", "2.5"), "Lives": ("Int32", "3", "3"),
            "Enabled": ("Boolean", "true", "true"), "Label": ("String", '"Go"', "Go"),
            "Rate": ("Double", "-1.5", "-1.5"),
        }
        encoded = source.encode("utf-8")
        for name, (value_type, literal, edit_value) in expected.items():
            item = fields[_field(owner, name)]
            assert item["name"] == name and item["containingSymbol"] == owner
            assert item["valueType"] == value_type
            assert item["value"] == literal and item["editValue"] == edit_value
            assert item["initializerRole"] == "ConstantInitializerLiteral"
            assert encoded[item["startByte"]:item["endByte"]].decode("utf-8") == literal
            assert item["checksum"] == _sha256_text(literal)
        empty = next(item for item in responses if item["requestId"] == 5)["payload"]
        assert empty["opaque"] is True and empty["editableFields"] == []
        assert "supported literal initializer" in empty["opaqueReason"]


def test_controlled_edit_plans_each_supported_type_exactly() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        source = GENERAL_CONTROLLED_SOURCE
        identity = {"documentId": "mover", "documentVersion": 1}
        owner = "Game.Rules.Mover"
        requested = [
            ("Speed", 4, "4.0f"), ("Lives", -2, "-2"), ("Enabled", False, "false"),
            ("Label", 'Say "hi"\n', '"Say \\"hi\\"\\n"'), ("Rate", 0.25, "0.25"),
        ]
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Mover.cs"), "text": source}),
        ]
        for index, (name, value, _) in enumerate(requested):
            messages.append(_request(10 + index, "controlled-edit/plan", root, **identity,
                                     payload={"fieldId": _field(owner, name), "value": value}))
        messages += [
            # A syntactically valid literal that breaks compilation is planned but refused.
            _request(30, "controlled-edit/plan", root, **identity,
                     payload={"fieldId": _field(owner, "Lives"), "value": 0}),
            _request(31, "controlled-edit/plan", root, **identity,
                     payload={"fieldId": _field(owner, "Lives"), "value": "many"}),
            _request(32, "controlled-edit/plan", root, **identity,
                     payload={"fieldId": _field(owner, "Hex"), "value": 1}),
            _request(33, "controlled-edit/plan", root, **identity,
                     payload={"fieldId": _field(owner, "_state"), "value": 1}),
            _request(34, "controlled-edit/plan", root, **identity,
                     payload={"fieldId": _field("Game.Rules.Generic", "Hidden"), "value": 1}),
            _request(40, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses
                 if item["messageType"] != "notification"}
        original = source.encode("utf-8")
        for index, (name, _, replacement) in enumerate(requested):
            plan = by_id[10 + index]["payload"]
            assert by_id[10 + index]["messageType"] == "response", by_id[10 + index]
            assert plan["accepted"] is True, plan
            assert plan["replacement"] == replacement, (name, plan["replacement"])
            candidate = plan["candidateText"].encode("utf-8")
            start, end = plan["startByte"], plan["endByte"]
            # Only the initializer bytes change; everything else is byte-identical.
            assert candidate[:start] == original[:start]
            assert candidate[start:start + len(replacement.encode())] == replacement.encode()
            assert candidate[start + len(replacement.encode()):] == original[end:]
            assert plan["oldChecksum"] == _sha256_text(original[start:end].decode("utf-8"))
            assert plan["candidateHash"] == _sha256_text(plan["candidateText"])
        assert by_id[30]["payload"]["accepted"] is False
        assert by_id[30]["payload"]["replacement"] == "0"
        assert by_id[31]["messageType"] == "error"
        assert by_id[31]["payload"]["code"] == "LanguageService.InvalidControlledValue"
        for request_id in (32, 33, 34):
            assert by_id[request_id]["messageType"] == "error", by_id[request_id]
            assert by_id[request_id]["payload"]["code"] == "LanguageService.OpaqueField"


def test_controlled_edit_plans_full_arena_rush_source() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        document = root / "Scripts/ArenaRushGameMode.cs"
        document.parent.mkdir(parents=True)
        source = (REPO_ROOT / "Samples/ArenaRush/Scripts/ArenaRushGameMode.cs").read_text()
        project_payload, _ = _package_snapshot(root)
        identity = {"documentId": "arena-rules", "documentVersion": 1}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=project_payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "controlled-edit/plan", root, **identity,
                     payload={
                         "fieldId": "field://ArenaRush.ArenaRushGameMode/EnergyCoreScore/initializer",
                         "value": 20,
                     }),
            _request(5, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        plan = next(item for item in responses if item["requestId"] == 4)["payload"]
        assert plan["accepted"] is True
        assert plan["oldValue"] == "10"
        assert plan["replacement"] == "20"


def test_metadata_references_require_containment_and_matching_hash() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        reference = root / "references" / "reference.dll"
        reference.parent.mkdir()
        shutil.copy2(CLI_ASSEMBLY, reference)
        digest = "sha256:" + hashlib.sha256(reference.read_bytes()).hexdigest()
        valid_payload = {
            "canonicalRoot": str(root),
            "metadataReferences": [{"path": str(reference), "hash": digest}],
        }
        valid, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=valid_payload),
            _request(3, "shutdown", root),
        ])
        assert code == 0, stderr
        assert next(item for item in valid if item["requestId"] == 2)[
            "messageType"] == "response"

        invalid_hash, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload={
                "canonicalRoot": str(root),
                "metadataReferences": [{"path": str(reference),
                                         "hash": "sha256:" + "0" * 64}],
            }),
            _request(3, "shutdown", root),
        ])
        assert code == 0, stderr
        invalid_response = next(item for item in invalid_hash
                                if item["requestId"] == 2)
        assert invalid_response["messageType"] == "error"
        assert invalid_response["payload"]["code"] == \
            "LanguageService.InvalidReference"

        escaped, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload={
                "canonicalRoot": str(root),
                "metadataReferences": [{"path": str(CLI_ASSEMBLY),
                                         "hash": digest}],
            }),
            _request(3, "shutdown", root),
        ])
        assert code == 0, stderr
        escaped_response = next(item for item in escaped
                                if item["requestId"] == 2)
        assert escaped_response["messageType"] == "error"
        assert escaped_response["payload"]["code"] == \
            "LanguageService.PathEscape"

        symlink = root / "references" / "escaped-link.dll"
        try:
            symlink.symlink_to(CLI_ASSEMBLY)
        except OSError:
            # Windows allows symlinks only with Developer Mode or admin
            # rights; the path-escape check above still ran.
            print("skipped symlink escape check: symlinks not permitted here")
            return
        escaped_link, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload={
                "canonicalRoot": str(root),
                "metadataReferences": [{"path": str(symlink),
                                         "hash": digest}],
            }),
            _request(3, "shutdown", root),
        ])
        assert code == 0, stderr
        escaped_link_response = next(item for item in escaped_link
                                     if item["requestId"] == 2)
        assert escaped_link_response["messageType"] == "error"
        assert escaped_link_response["payload"]["code"] == \
            "LanguageService.PathEscape"


def test_package_visibility_filters_features_and_controlled_preflight() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-visibility-") as temporary:
        root = Path(temporary).resolve()
        payload, _ = _package_snapshot(root)
        document = root / "ArenaRushGameMode.cs"
        source = (
            "namespace ArenaRush;\n"
            "public sealed class ArenaRushGameMode {\n"
            "  private const int EnergyCoreScore = 10;\n"
            "  private const double EnergyCoreRespawnSeconds = 2.0;\n"
            "  void Inspect() {\n"
            "    SagaEngine.Scripting.Gameplay.DevelopmentDiagnostics."
            "CollectibleInstrumentation.Create(1);\n"
            "    SagaEngine.Scripting.Gameplay.DevelopmentDiagnostics."
            "CollectibleInstrumentation.\n"
            "  }\n}"
        )
        identity = {"documentId": "visibility", "documentVersion": 1}
        score_field = "field://ArenaRush.ArenaRushGameMode/EnergyCoreScore/initializer"
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=payload),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "diagnostics", root, **identity, payload={}),
            _request(5, "completion", root, **identity,
                     payload={"position": {"line": 6, "character": 77}}),
            _request(6, "hover", root, **identity,
                     payload={"position": {"line": 5, "character": 86}}),
            _request(7, "controlled-edit/plan", root, **identity,
                     payload={"fieldId": score_field, "value": 20}),
            _request(8, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses
                 if item["messageType"] != "notification"}
        diagnostics = by_id[4]["payload"]
        assert any(item["id"] == "Script.PackageVisibility.DisabledModule"
                   for item in diagnostics)
        labels = {item["label"] for item in by_id[5]["payload"]}
        assert "Create" not in labels
        assert by_id[6]["payload"].get("text", "") == ""
        assert any(item["id"] == "Script.PackageVisibility.DisabledModule"
                   for item in by_id[6]["payload"]["diagnostics"])
        assert by_id[7]["payload"]["accepted"] is False
        assert by_id[7]["payload"]["packageVisibilityPassed"] is False
        retired_analyzer_field = "analyzers" + "Passed"
        assert retired_analyzer_field not in by_id[7]["payload"]


def test_ownership_input_rejects_hash_and_project_mismatch() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-visibility-") as temporary:
        root = Path(temporary).resolve()
        payload, manifest = _package_snapshot(root)
        invalid_hash = dict(payload)
        invalid_hash["ownershipManifest"] = {
            "path": str(manifest), "hash": "sha256:" + "0" * 64}
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=invalid_hash),
            _request(3, "shutdown", root),
        ])
        assert code == 0, stderr
        rejected = next(item for item in responses if item["requestId"] == 2)
        assert rejected["payload"]["code"] == "LanguageService.InvalidOwnership"

        wrong_project = dict(payload)
        wrong_project["projectId"] = "wrong-project"
        responses, stderr, code = _run([
            _request(1, "initialize", root),
            _request(2, "project/open", root, payload=wrong_project),
            _request(3, "shutdown", root),
        ])
        assert code == 0, stderr
        rejected = next(item for item in responses if item["requestId"] == 2)
        assert rejected["payload"]["code"] == \
            "LanguageService.InvalidPackageSnapshot"


def test_scheduler_cancels_and_coalesces_background_analysis() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-scheduler-") as temporary:
        root = Path(temporary).resolve()
        document = root / "SchedulerRules.cs"
        references = " ".join("Value++;" for _ in range(20000))
        source_v1 = "class SchedulerRules { int Value; void Run() { " + references + " } }"
        source_v2 = source_v1.replace("class SchedulerRules", "class SchedulerRulesV2")
        source_v3 = source_v1.replace("class SchedulerRules", "class SchedulerRulesV3")
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, documentId="scheduler",
                     documentVersion=1,
                     payload={"path": str(document), "text": source_v1}),
            _request(4, "references", root, documentId="scheduler",
                     documentVersion=1,
                     payload={"position": {"line": 0, "character": 27}}),
            _request(5, "cancel", root, payload={"requestId": 4}),
            _request(6, "document/change", root, documentId="scheduler",
                     documentVersion=2,
                     payload={"path": str(document), "text": source_v2}),
            _request(7, "document/change", root, documentId="scheduler",
                     documentVersion=3,
                     payload={"path": str(document), "text": source_v3}),
            _request(8, "completion", root, documentId="scheduler",
                     documentVersion=3,
                     payload={"position": {"line": 0, "character": 5}}),
            _request(9, "shutdown", root),
        ]
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        cancelled = next(item for item in responses if item["requestId"] == 4)
        assert cancelled["messageType"] == "error"
        assert cancelled["payload"]["code"] == "LanguageService.Cancelled"
        publications = [item for item in responses
                        if item["messageType"] == "notification" and
                        item["method"] == "analysis/publish"]
        assert len(publications) == 1
        assert publications[0]["documentVersion"] == 3
        completion_index = next(index for index, item in enumerate(responses)
                                if item["requestId"] == 8)
        publication_index = responses.index(publications[0])
        assert completion_index < publication_index


def test_scheduler_wakes_after_completed_background_analysis() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-scheduler-wake-") as temporary:
        root = Path(temporary).resolve()
        document = root / "SchedulerWake.cs"
        env = os.environ.copy()
        env.setdefault("DOTNET_CLI_HOME", os.path.join(tempfile.gettempdir(), "sagascript-language-service-home"))
        env.setdefault("DOTNET_CLI_TELEMETRY_OPTOUT", "1")
        ensure_cli_built(env)
        process = subprocess.Popen(
            ["dotnet", str(CLI_ASSEMBLY), "language-service", "--stdio"],
            cwd=REPO_ROOT, env=env, text=True, stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        assert process.stdin is not None and process.stdout is not None
        received: queue.Queue[dict[str, object]] = queue.Queue()
        reader = threading.Thread(target=lambda: [received.put(json.loads(line))
                                                   for line in process.stdout],
                                  daemon=True)
        reader.start()

        def send(message: dict[str, object]) -> None:
            process.stdin.write(json.dumps(message, ensure_ascii=True) + "\n")
            process.stdin.flush()

        def wait_for(predicate: object) -> dict[str, object]:
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                try:
                    item = received.get(timeout=0.2)
                except queue.Empty:
                    continue
                if predicate(item):  # type: ignore[operator]
                    return item
            raise AssertionError("Timed out waiting for language-service output.")

        send(_request(1, "initialize", root))
        send(_request(2, "project/open", root))
        send(_request(3, "document/open", root, documentId="wake",
                      documentVersion=1,
                      payload={"path": str(document),
                               "text": "class SchedulerWake {}"}))
        wait_for(lambda item: item["messageType"] == "notification" and
                 item.get("documentVersion") == 1)
        send(_request(4, "document/change", root, documentId="wake",
                      documentVersion=2,
                      payload={"path": str(document),
                               "text": "invalid diagnostic token"}))
        invalid = wait_for(lambda item: item["messageType"] == "notification" and
                           item.get("documentVersion") == 2)
        assert invalid["payload"]["diagnostics"]
        send(_request(5, "document/change", root, documentId="wake",
                      documentVersion=3,
                      payload={"path": str(document),
                               "text": "class SchedulerWake {}"}))
        recovered = wait_for(lambda item: item["messageType"] == "notification" and
                             item.get("documentVersion") == 3)
        assert recovered["payload"]["diagnostics"] == []
        send(_request(6, "shutdown", root))
        process.stdin.close()
        assert process.wait(timeout=20) == 0


def test_reconfiguration_commits_b_and_rolls_back_invalid_candidate() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-reconfigure-") as temporary:
        root = Path(temporary).resolve()
        document = root / "ReconfiguredRules.cs"
        source = "class ReconfiguredRules { int UnsavedValue = 7; }"
        identity = {"documentId": "reconfigured", "documentVersion": 7}
        candidate_b = {
            "canonicalRoot": str(root),
            "projectId": "",
            "candidateProjectSnapshotIdentity": "snapshot-2",
            "compilerVersion": "4.11.0",
            "languageVersion": "latest-major",
        }
        invalid_candidate_c = {
            **candidate_b,
            "candidateProjectSnapshotIdentity": "snapshot-3",
            "metadataReferences": [{
                "path": str(root.parent / "escaped-reference.dll"),
                "hash": "sha256:" + "0" * 64,
            }],
        }
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(document), "text": source}),
            _request(4, "project/reconfigure", root, payload=candidate_b),
            _request(5, "symbols", root, **identity,
                     projectSnapshotIdentity="snapshot-2", payload={}),
            _request(6, "project/reconfigure", root,
                     projectSnapshotIdentity="snapshot-2",
                     payload=invalid_candidate_c),
            _request(7, "symbols", root, **identity,
                     projectSnapshotIdentity="snapshot-2", payload={}),
            _request(8, "shutdown", root,
                     projectSnapshotIdentity="snapshot-2"),
        ]
        by_id = _run_in_order(messages)
        assert by_id[4]["messageType"] == "response", by_id[4]
        assert by_id[4]["projectSnapshotIdentity"] == "snapshot-1"
        assert by_id[4]["payload"]["acceptedProjectSnapshotIdentity"] == \
            "snapshot-2"
        assert by_id[5]["messageType"] == "response", by_id[5]
        assert any(item["name"] == "ReconfiguredRules"
                   for item in by_id[5]["payload"])
        assert by_id[6]["messageType"] == "error", by_id[6]
        assert by_id[6]["payload"]["code"] == "LanguageService.PathEscape"
        assert by_id[7]["messageType"] == "response", by_id[7]
        assert any(item["name"] == "ReconfiguredRules"
                   for item in by_id[7]["payload"])


BLOCK_STUBS = (
    "public struct Vector3 { public Vector3(float x, float y, float z) { } }\n"
    "public struct Color { public static Color Gold => default; public static Color Red => default; }\n"
    "public sealed class Entity { public void Move(float x, float y, float z) { } "
    "public void Rotate(float x, float y, float z) { } public void Destroy() { } "
    "public Vector3 Position { get; set; } public bool Visible { get; set; } "
    "public Color Color { get; set; } public bool Active { get; set; } }\n"
    "public sealed class Logger { public void Info(string message) { } }\n"
    "public sealed class InputPort { public bool IsPressed(string action) => false; "
    "public bool IsHeld(string action) => false; }\n"
    "public sealed class WorldPort { public Entity Spawn(string name) => new(); }\n"
    "public sealed class SagaTime { public float Delta => 0; }\n"
    "public abstract class SagaBehavior { protected Entity Self => new(); protected Logger Log => new(); "
    "protected SagaTime Time => new(); "
    "protected InputPort Input => new(); protected WorldPort World => new(); "
    "public virtual void OnStart() { } public virtual void OnUpdate(float deltaTime) { } "
    "public virtual void OnDestroy() { } }\n"
)

BLOCK_SOURCE = (
    "public sealed class Door : SagaBehavior\n"
    "{\n"
    "    public override void OnStart() { }\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        Self.Rotate(0, 90 * deltaTime, 0);\n"
    "        var speed = 2;\n"
    "        if (Input.IsPressed(\"Jump\"))\n"
    "        {\n"
    "            Log.Info(\"jump\");\n"
    "        }\n"
    "    }\n"
    "}\n"
)


def test_blocks_project_and_edit_behavior_csharp() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        source = BLOCK_SOURCE + BLOCK_STUBS
        identity = {"documentId": "door", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        operations = {
            10: {"kind": "setSlot", "blockId": "Door/OnUpdate/0", "slot": 0, "value": "2.5"},
            11: {"kind": "insert", "parentId": "Door/OnUpdate", "templateId": "motion.move"},
            12: {"kind": "insert", "parentId": "Door/OnStart", "index": 0, "templateId": "looks.color"},
            13: {"kind": "delete", "blockId": "Door/OnUpdate/1"},
            14: {"kind": "move", "blockId": "Door/OnUpdate/0", "parentId": "Door/OnUpdate/2", "index": 0},
            15: {"kind": "addEvent", "typeName": "Door", "event": "OnDestroy"},
            16: {"kind": "setSlot", "blockId": "Door/OnUpdate/0", "slot": 1, "value": "1"},
            17: {"kind": "insert", "parentId": "Door/OnUpdate/2", "index": 0, "templateId": "control.if-held"},
            18: {"kind": "insert", "parentId": "Door/OnStart", "templateId": "motion.spin"},
        }
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Door.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for request_id, operation in operations.items():
            messages.append(_request(request_id, "blocks/plan", root, **identity,
                                     payload={**exact, "operation": operation}))
        messages.append(_request(30, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses}

        projection = by_id[4]["payload"]
        door = projection["behaviors"][0]
        assert door["type"] == "Door"
        assert door["missingEvents"] == ["OnCreate", "OnDestroy", "OnTouch", "OnTouchEnd", "OnPlayerJoined", "OnPlayerLeft"]
        update = next(item for item in door["events"] if item["event"] == "OnUpdate")
        assert update["id"] == "Door/OnUpdate" and update["label"] == "Every frame"
        rotate, code_block, jump = update["blocks"]
        # "N * deltaTime" is an amount each second: the box shows N.
        assert rotate["templateId"] == "motion.spin" and rotate["startLine"] == 7
        assert [(slot["value"], slot["kind"], slot["editable"]) for slot in rotate["slots"]] == [
            ("0", "Rate", True), ("90", "Rate", True), ("0", "Rate", True)]
        assert code_block["templateId"] == "variable.let" and code_block["code"] == "var speed = 2;"
        assert [token["t"] for token in code_block["words"]] == ["kw", "var", "w", "slot"]
        assert jump["templateId"] == "control.if-pressed" and jump["container"] is True
        assert jump["slots"][0]["value"] == "Jump"
        assert jump["children"][0]["id"] == "Door/OnUpdate/2/0"
        assert jump["children"][0]["templateId"] == "game.say"
        assert {item["templateId"] for item in projection["palette"]} >= {"motion.move", "control.if-pressed"}

        def candidate(request_id: int) -> str:
            payload = by_id[request_id]["payload"]
            assert payload["accepted"] is True, (request_id, payload["diagnostics"])
            assert payload["candidateHash"] == _sha256_text(payload["candidateText"])
            return payload["candidateText"]

        assert "Self.Rotate(2.5f * Time.Delta, 90 * deltaTime, 0);" in candidate(10)
        assert ("            Log.Info(\"jump\");\n        }\n        Self.Move(0, 1, 0);\n    }\n"
                in candidate(11))
        assert ("    public override void OnStart() {\n        Self.Color = Color.Gold;\n    }\n"
                in candidate(12))
        assert "var speed" not in candidate(13)
        moved = candidate(14)
        assert moved.count("Self.Rotate") == 1
        assert ("        if (Input.IsPressed(\"Jump\"))\n        {\n"
                "            Self.Rotate(0, 90 * deltaTime, 0);\n            Log.Info") in moved
        assert "    public override void OnDestroy()\n    {\n    }\n}\n" in candidate(15)
        assert candidate(16) == source.replace("90 * deltaTime", "1 * deltaTime")
        assert ("            if (Input.IsHeld(\"Jump\"))\n            {\n            }\n"
                "            Log.Info") in candidate(17)
        assert "Self.Rotate(0, 90 * Time.Delta, 0);" in candidate(18)


def test_rate_edits_preserve_delta_order_comments_and_line_endings() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-block-rate-") as temporary:
        root = Path(temporary).resolve()
        factors = "90 /* degrees */ * deltaTime, Time.Delta * /* axis */ 4, -/* reverse */5 * deltaTime"
        source = (BLOCK_SOURCE.replace("0, 90 * deltaTime, 0", factors) + BLOCK_STUBS).replace("\n", "\r\n")
        identity = {"documentId": "door", "documentVersion": 3}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Door.cs"), "text": source}),
        ]
        edits = [
            (0, "0", "90 /* degrees */", "0 /* degrees */"),
            (1, "2 + 3", "/* axis */ 4", "/* axis */ (2 + 3)"),
            (2, "-2.5", "-/* reverse */5", "-/* reverse */2.5f"),
            (2, "7", "-/* reverse */5", "/* reverse */7"),
        ]
        for request_id, (slot, value, _, _) in enumerate(edits, 4):
            operation = {"kind": "setSlot", "blockId": "Door/OnUpdate/0", "slot": slot, "value": value}
            messages.append(_request(request_id, "blocks/plan", root, **identity,
                                     payload={**exact, "operation": operation}))
        messages.append(_request(8, "shutdown", root))
        replies = _run_in_order(messages)
        for request_id, (_, _, before, after) in enumerate(edits, 4):
            plan = replies[request_id]["payload"]
            assert plan["accepted"], plan["diagnostics"]
            assert plan["candidateText"] == source.replace(before, after)


RICH_BLOCK_SOURCE = (
    "public sealed class Coin : SagaBehavior\n"
    "{\n"
    "    private float score = 0;\n"
    "    private bool open;\n"
    "\n"
    "    public override void OnUpdate(float deltaTime)\n"
    "    {\n"
    "        if (score > 10)\n"
    "        {\n"
    "            open = true;\n"
    "        }\n"
    "        else\n"
    "        {\n"
    "            score += 1;\n"
    "        }\n"
    "        for (var i = 0; i < 3; i++)\n"
    "        {\n"
    "            Self.Move(0, 1, 0);\n"
    "        }\n"
    "        if (open) Log.Info(\"open\");\n"
    "        Count();\n"
    "    }\n"
    "\n"
    "    private void Count()\n"
    "    {\n"
    "        score++;\n"
    "    }\n"
    "}\n"
)


def test_blocks_cover_variables_conditions_and_loops() -> None:
    with tempfile.TemporaryDirectory(prefix="sagascript-language-") as temporary:
        root = Path(temporary).resolve()
        source = RICH_BLOCK_SOURCE + BLOCK_STUBS
        identity = {"documentId": "coin", "documentVersion": 1}
        exact = {"sourceText": source, "sourceHash": _sha256_text(source)}
        operations = {
            20: {"kind": "setSlot", "blockId": "Coin/OnUpdate/0", "slot": 0, "value": "score >= 20"},
            21: {"kind": "setSlot", "blockId": "Coin/OnUpdate/0", "slot": 0, "value": "score >= 1); Self.Destroy("},
            22: {"kind": "insert", "parentId": "Coin/OnUpdate/0/e", "index": 0, "templateId": "game.say"},
            23: {"kind": "insert", "parentId": "Coin/OnUpdate/2", "templateId": "motion.move"},
            24: {"kind": "insert", "parentId": "Coin/OnUpdate", "templateId": "variable.change"},
            25: {"kind": "insert", "parentId": "Coin/OnUpdate", "index": 0, "templateId": "variable.let"},
            26: {"kind": "setSlot", "blockId": "Coin/@fields/score", "slot": 0, "value": "5"},
            27: {"kind": "addVariable", "typeName": "Coin", "name": "lives", "valueKind": "Number"},
            28: {"kind": "delete", "blockId": "Coin/@fields/open"},
            29: {"kind": "setSlot", "blockId": "Coin/OnUpdate/1", "slot": 0, "value": "Speed"},
            30: {"kind": "move", "blockId": "Coin/OnUpdate/0/0", "parentId": "Coin/OnUpdate/0/e", "index": 0},
            31: {"kind": "delete", "blockId": "Coin/OnUpdate/2/0"},
        }
        messages = [
            _request(1, "initialize", root),
            _request(2, "project/open", root),
            _request(3, "document/open", root, **identity,
                     payload={"path": str(root / "Coin.cs"), "text": source}),
            _request(4, "blocks/projection", root, **identity, payload=exact),
        ]
        for request_id, operation in operations.items():
            messages.append(_request(request_id, "blocks/plan", root, **identity,
                                     payload={**exact, "operation": operation}))
        messages.append(_request(40, "shutdown", root))
        responses, stderr, code = _run(messages)
        assert code == 0, stderr
        by_id = {item["requestId"]: item for item in responses}

        coin = by_id[4]["payload"]["behaviors"][0]
        assert [(item["name"], [slot["value"] for slot in item["slots"]]) for item in coin["variables"]] == [
            ("score", ["0"]), ("open", [])]
        assert coin["variables"][0]["id"] == "Coin/@fields/score"
        update = next(item for item in coin["events"] if item["event"] == "OnUpdate")
        branch, repeat, short_if, call = update["blocks"]
        assert branch["templateId"] == "control.if-else" and branch["category"] == "Control"
        assert branch["slots"][0] == {"name": "condition", "kind": "Expression", "value": "score > 10", "editable": True}
        assert [body["id"] for body in branch["bodies"]] == ["Coin/OnUpdate/0", "Coin/OnUpdate/0/e"]
        assert branch["bodies"][1]["label"] == "otherwise"
        assert branch["bodies"][0]["blocks"][0]["templateId"] == "variable.set"
        assert branch["bodies"][1]["blocks"][0]["id"] == "Coin/OnUpdate/0/e/0"
        assert branch["bodies"][1]["blocks"][0]["templateId"] == "variable.change"
        assert {"t": "kw", "x": "if"} in branch["tokens"]
        assert all(token["t"] != "code" for token in branch["words"])
        assert repeat["templateId"] == "control.repeat" and repeat["slots"][0]["value"] == "3"
        assert repeat["children"][0]["templateId"] == "motion.move"
        assert short_if["templateId"] == "control.if" and short_if["children"][0]["templateId"] == "game.say"
        # A behavior's own function is a block of its own, named in plain words.
        assert call["templateId"] == "function:Coin.Count" and call["words"] == [{"t": "w", "x": "count"}]
        function = next(item for item in coin["events"] if item["event"] == "Count")
        assert function["kind"] == "function" and function["blocks"][0]["templateId"] == "variable.increase"
        palette = {item["templateId"]: item for item in by_id[4]["payload"]["palette"]}
        assert {"control.if", "control.if-else", "control.repeat", "variable.let", "variable.set"} <= set(palette)
        assert palette["control.if-else"]["bodies"] == 2 and palette["control.if-else"]["container"] is True

        def candidate(request_id: int) -> str:
            payload = by_id[request_id]["payload"]
            assert payload["accepted"] is True, (request_id, payload["diagnostics"])
            return payload["candidateText"]

        def refused(request_id: int) -> bool:
            item = by_id[request_id]
            return item["messageType"] == "error" or item["payload"]["accepted"] is False

        assert "        if (score >= 20)\n" in candidate(20)
        assert by_id[21]["messageType"] == "error" and "Blocks.InvalidValue" in json.dumps(by_id[21])
        assert ("        else\n        {\n            Log.Info(\"Hello\");\n            score += 1;\n"
                in candidate(22))
        assert ("        if (open)\n        {\n            Log.Info(\"open\");\n            Self.Move(0, 1, 0);\n"
                "        }\n        Count();\n") in candidate(23)
        assert "        Count();\n        score += 1;\n    }\n" in candidate(24)
        assert "    {\n        var value = 0;\n        if (score > 10)\n" in candidate(25)
        assert "    private float score = 5;\n" in candidate(26)
        assert "    private bool open;\n    private float lives = 0;\n" in candidate(27)
        assert refused(28)
        assert refused(29)
        moved = candidate(30)
        assert ("        if (score > 10)\n        {\n        }\n        else\n        {\n"
                "            open = true;\n            score += 1;\n") in moved
        assert "        if (open) { }\n" in candidate(31)


TESTS = (test_reuses_workspace_and_rejects_stale_versions,
         test_blocks_project_and_edit_behavior_csharp,
         test_rate_edits_preserve_delta_order_comments_and_line_endings,
         test_blocks_cover_variables_conditions_and_loops,
         test_utf16_positions_and_path_escape_fail_closed,
         test_all_interactive_features_and_preflight,
         test_malformed_envelope_is_fatal,
         test_controlled_edit_plans_exact_constant_initializer,
         test_controlled_projection_covers_every_supported_constant,
         test_controlled_edit_plans_each_supported_type_exactly,
         test_controlled_edit_plans_full_arena_rush_source,
         test_metadata_references_require_containment_and_matching_hash,
         test_package_visibility_filters_features_and_controlled_preflight,
         test_ownership_input_rejects_hash_and_project_mismatch,
         test_scheduler_cancels_and_coalesces_background_analysis,
         test_scheduler_wakes_after_completed_background_analysis,
         test_reconfiguration_commits_b_and_rolls_back_invalid_candidate)
