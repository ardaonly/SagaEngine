// SPDX-License-Identifier: MPL-2.0
/// @file EditorAuthoringSpineTestsSupport.h
/// @brief The fixtures and helpers the tests split out of EditorAuthoringSpineTests.cpp share.

#pragma once

#include "SagaEditor/Authoring/DiagnosticsPanelView.h"
#include "SagaEditor/Authoring/EditorShellCustomizationReport.h"
#include "SagaEditor/Authoring/ProjectBrowserWorkflowView.h"
#include "SagaEditor/Authoring/SceneAssetBrowserInventoryView.h"
#include "SagaEditor/Authoring/ScriptArtifactIndex.h"
#include "SagaEditor/Authoring/ScriptBehaviorInspectorView.h"
#include "SagaEditor/Authoring/ScriptBehaviorProjectionView.h"
#include "SagaEditor/Authoring/ScriptPatchEvaluationView.h"
#include "SagaEditor/Authoring/ScriptPatchReviewWorkflowView.h"
#include "SagaEditor/Authoring/ProjectReadinessView.h"
#include "SagaEditor/Authoring/ViewNavigationWorkflowState.h"
#include "TestSourceRoot.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace EditorAuthoringSpineTestsSupport
{
using namespace SagaEditor::Authoring;

namespace fs = std::filesystem;

constexpr const char* kEmptySha256 =
    "e3b0c44298fc1c149afbf4c8996fb924"
    "27ae41e4649b934ca495991b7852b855";

[[nodiscard]] inline fs::path MakeTempRoot(const std::string& name)
{
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path root = fs::temp_directory_path() /
        ("saga_editor_authoring_" + name + "_" + std::to_string(stamp));
    fs::remove_all(root);
    fs::create_directories(root);
    return root;
}

inline void WriteFile(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::trunc | std::ios::binary);
    output << text;
}

[[nodiscard]] inline fs::path WriteProject(const fs::path& root)
{
    const fs::path manifest = root / "MultiplayerSandbox.sagaproj";
    WriteFile(manifest, R"({
  "schemaVersion": 0,
  "projectId": "multiplayer-sandbox",
  "displayName": "MultiplayerSandbox",
  "paths": {
    "diagnostics": "Diagnostics",
    "generatedReports": "Build/Reports"
  },
  "scriptFolders": [
    { "id": "scripts", "path": "Scripts" }
  ],
  "launchProfiles": [
    { "id": "local-server-headless", "path": "launch_profiles.json" }
  ],
  "packageProfiles": [
    { "id": "server", "path": "package_profiles.json" }
  ],
  "unknownFullValidationField": { "ownedBy": "SagaProjectKit" }
})");
    return manifest;
}

inline void WriteCoreArtifacts(const fs::path& root)
{
    WriteFile(root / "Scripts" / "DoorLogic.High.cs", "");
    WriteFile(root / "Build" / "SagaScript" / "source_map.json", R"({
  "schemaVersion": 1,
  "tool": "sagascript",
  "command": "source-map",
  "status": "Passed",
  "sourceHash": ")" + std::string(kEmptySha256) + R"(",
  "files": [
    {
      "sourceFile": "Scripts/DoorLogic.High.cs",
      "sourceHash": ")" + std::string(kEmptySha256) + R"(",
      "byteLength": 0
    }
  ],
  "behaviors": [
    {
      "behaviorId": "behavior://sandbox/door-interact",
      "apiLevel": "High",
      "apiDomain": "Gameplay",
      "sourceFile": "Scripts/DoorLogic.High.cs",
      "sourceHash": ")" + std::string(kEmptySha256) + R"(",
      "sourceSpan": {
        "startLine": 1,
        "startColumn": 1,
        "endLine": 1,
        "endColumn": 1,
        "startByte": 0,
        "endByte": 0
      },
      "nodes": [
        {
          "nodeId": "node.high.call",
          "kind": "Call",
          "displayName": "Door.Open",
          "apiLevel": "High",
          "apiDomain": "Gameplay",
          "capability": "ProjectionOnly",
          "projectionCompatibility": "ReadOnly",
          "readOnly": true,
          "sourceSpan": {
            "startLine": 1,
            "startColumn": 1,
            "endLine": 1,
            "endColumn": 1,
            "startByte": 0,
            "endByte": 0
          }
        }
      ]
    },
    {
      "behaviorId": "behavior://sandbox/door-state",
      "apiLevel": "Low",
      "apiDomain": "Gameplay",
      "sourceFile": "Scripts/DoorLogic.High.cs",
      "sourceHash": ")" + std::string(kEmptySha256) + R"(",
      "sourceSpan": {
        "startLine": 1,
        "startColumn": 1,
        "endLine": 1,
        "endColumn": 1,
        "startByte": 0,
        "endByte": 0
      },
      "nodes": [
        {
          "nodeId": "node.low.opaque",
          "kind": "Opaque",
          "displayName": "Unsupported region",
          "apiLevel": "Low",
          "apiDomain": "Gameplay",
          "capability": "Deferred",
          "projectionCompatibility": "Deferred",
          "readOnly": true,
          "opaqueReason": "LINQ expression is opaque",
          "sourceSpan": {
            "startLine": 1,
            "startColumn": 1,
            "endLine": 1,
            "endColumn": 1,
            "startByte": 0,
            "endByte": 0
          }
        }
      ]
    }
  ],
  "summary": { "hasBlockingDiagnostics": false },
  "diagnostics": []
})");

    WriteFile(root / "Build" / "SagaScript" / "projection_report.json", R"({
  "schemaVersion": 1,
  "tool": "sagascript",
  "command": "project-blocks",
  "status": "Passed",
  "apiLevel": "Mixed",
  "apiDomain": "Gameplay",
  "sourceHash": ")" + std::string(kEmptySha256) + R"(",
  "behaviors": [
    {
      "behaviorId": "behavior://sandbox/door-interact",
      "apiLevel": "High",
      "apiDomain": "Gameplay",
      "compatibility": "Supported",
      "sourceFile": "Scripts/DoorLogic.High.cs",
      "sourceHash": ")" + std::string(kEmptySha256) + R"(",
      "nodes": [
        {
          "nodeId": "node.high.call",
          "kind": "Call",
          "displayName": "Door.Open",
          "apiLevel": "High",
          "apiDomain": "Gameplay",
          "capability": "ProjectionOnly",
          "projectionCompatibility": "ReadOnly",
          "readOnly": true
        }
      ]
    },
    {
      "behaviorId": "behavior://sandbox/door-state",
      "apiLevel": "Low",
      "apiDomain": "Gameplay",
      "compatibility": "Unsupported",
      "sourceFile": "Scripts/DoorLogic.High.cs",
      "sourceHash": ")" + std::string(kEmptySha256) + R"(",
      "nodes": [
        {
          "nodeId": "node.low.opaque",
          "kind": "Opaque",
          "displayName": "Unsupported region",
          "apiLevel": "Low",
          "apiDomain": "Gameplay",
          "capability": "Deferred",
          "projectionCompatibility": "Deferred",
          "readOnly": true,
          "opaqueReason": "LINQ expression is opaque"
        }
      ]
    }
  ],
  "summary": { "hasBlockingDiagnostics": false },
  "diagnostics": []
})");

    WriteFile(root / "Build" / "SagaScript" / "analysis_report.json", R"({
  "schemaVersion": 1,
  "tool": "sagascript",
  "command": "analyze",
  "status": "Passed",
  "sourceHash": ")" + std::string(kEmptySha256) + R"(",
  "behaviors": [],
  "summary": { "hasBlockingDiagnostics": false },
  "diagnostics": []
})");

    WriteFile(root / "Build" / "SagaScript" / "runtime_bindings.json", R"({
  "schemaVersion": 1,
  "tool": "sagascript",
  "command": "emit-bindings",
  "status": "Passed",
  "sourceHash": ")" + std::string(kEmptySha256) + R"(",
  "bindings": [
    {
      "behaviorId": "behavior://sandbox/door-interact",
      "apiLevel": "High",
      "apiDomain": "Gameplay",
      "compatibility": "Supported",
      "nodes": [
        {
          "nodeId": "node.high.call",
          "kind": "Call",
          "apiDomain": "Gameplay",
          "apiLevel": "High",
          "capability": "ProjectionOnly",
          "projectionCompatibility": "ReadOnly",
          "compatibilityClassification": "ProjectionOnly",
          "runtimeProof": "ProjectionOnly"
        }
      ]
    }
  ],
  "summary": { "hasBlockingDiagnostics": false },
  "diagnostics": []
})");

    WriteFile(root / "Build" / "SagaScript" / "node_metadata.json", R"({
  "schemaVersion": 1,
  "tool": "sagascript",
  "command": "project-blocks",
  "status": "Passed",
  "sourceHash": ")" + std::string(kEmptySha256) + R"(",
  "nodes": [
    {
      "nodeId": "node.high.call",
      "displayName": "Door.Open",
      "apiDomain": "Gameplay",
      "apiLevel": "High",
      "capability": "ProjectionOnly",
      "projectionCompatibility": "ReadOnly",
      "readOnly": true
    },
    {
      "nodeId": "node.low.opaque",
      "displayName": "Unsupported region",
      "apiDomain": "Gameplay",
      "apiLevel": "Low",
      "capability": "Deferred",
      "projectionCompatibility": "Deferred",
      "readOnly": true
    }
  ],
  "summary": { "hasBlockingDiagnostics": false },
  "diagnostics": []
})");

    WriteFile(root / "Build" / "SagaScript" /
        "csharp_compatibility_profile_v2.json", R"({
  "schemaVersion": 2,
  "tool": "sagascript",
  "command": "compatibility-profile",
  "status": "Passed",
  "constructs": [
    {
      "constructId": "node.high.call",
      "kind": "Call",
      "classification": "ProjectionOnly",
      "apiDomain": "Gameplay",
      "apiLevel": "High",
      "capability": "ProjectionOnly"
    },
    {
      "constructId": "node.low.opaque",
      "kind": "Opaque",
      "classification": "Deferred",
      "apiDomain": "Gameplay",
      "apiLevel": "Low",
      "capability": "Deferred"
    }
  ],
  "summary": { "ProjectionOnly": 1, "Deferred": 1 },
  "diagnostics": []
})");
}

} // namespace EditorAuthoringSpineTestsSupport
