// SPDX-License-Identifier: MPL-2.0
/// @file EditorAuthoringSpineArenaTests.cpp
/// @brief Authoring spine tests for the Starter Arena, customization reports,
///        the behavior inspector, diagnostics and reviews.

#include "SagaEditor/Authoring/DiagnosticsPanelView.h"
#include "EditorAuthoringSpineTestsSupport.h"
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
using namespace EditorAuthoringSpineTestsSupport;

namespace
{
using namespace SagaEditor::Authoring;

using namespace SagaEditor::Authoring;

[[nodiscard]] std::string ReadFile(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input),
                       std::istreambuf_iterator<char>());
}

[[nodiscard]] bool HasVisiblePanel(
    const EditorShellCustomizationReport& report,
    const std::string& panelId)
{
    return std::any_of(report.visiblePanels.begin(),
                       report.visiblePanels.end(),
                       [&](const EditorShellPanelVisibility& panel)
                       {
                           return panel.id == panelId && panel.visible;
                       });
}

[[nodiscard]] bool HasWorkflowVisibility(
    const EditorShellCustomizationReport& report,
    const std::string& workflowId,
    bool visible)
{
    return std::any_of(report.workflowVisibility.begin(),
                       report.workflowVisibility.end(),
                       [&](const EditorShellWorkflowVisibility& workflow)
                       {
                           return workflow.id == workflowId &&
                               workflow.visible == visible &&
                               workflow.available;
                       });
}

} // namespace

TEST(EditorAuthoringSpineTests, StarterArenaLoadsMinimumEditorShellWorkflowReadOnly)
{
    const fs::path manifest = TestSourceRoot() /
        "Samples" / "StarterArena" / "StarterArena.sagaproj";

    ProjectReadinessView project =
        LoadProjectReadinessView(manifest);
    ProjectBrowserWorkflowView browser =
        LoadProjectBrowserWorkflowView(manifest);

    ASSERT_TRUE(project.ok);
    EXPECT_EQ(project.projectId, "7c291959-9f45-4ec1-bf94-dc75e30bb1a8");
    EXPECT_EQ(project.displayName, "StarterArena");
    EXPECT_EQ(project.manifestPath.filename(), "StarterArena.sagaproj");
    EXPECT_EQ(project.diagnosticsPath.filename(), "Diagnostics");
    EXPECT_EQ(project.generatedReportsPath.filename(), "Reports");
    ASSERT_EQ(project.scriptFolders.size(), 1u);
    EXPECT_EQ(project.scriptFolders[0].id, "starter-arena.scripts");
    EXPECT_TRUE(fs::exists(project.scriptFolders[0].path));
    EXPECT_TRUE(project.launchProfiles.empty());
    EXPECT_TRUE(project.packageProfiles.empty());

    ASSERT_EQ(browser.sections.size(), 5u);
    EXPECT_NE(std::find_if(browser.sections.begin(),
                           browser.sections.end(),
                           [](const ProjectBrowserSectionView& section)
                           {
                               return section.name == "Scenes" &&
                                   section.exists &&
                                   section.status == "Ready";
                           }),
              browser.sections.end());
    EXPECT_NE(std::find_if(browser.sections.begin(),
                           browser.sections.end(),
                           [](const ProjectBrowserSectionView& section)
                           {
                               return section.name == "Scripts" &&
                                   section.exists &&
                                   section.status == "Ready";
                           }),
              browser.sections.end());
    EXPECT_FALSE(browser.ok);
    EXPECT_NE(std::find_if(browser.diagnostics.begin(),
                           browser.diagnostics.end(),
                           [](const AuthoringDiagnostic& diagnostic)
                           {
                               return diagnostic.code ==
                                   "Editor.ProjectBrowser.PackageProfilesMissing";
                           }),
              browser.diagnostics.end());
    EXPECT_NE(std::find_if(browser.sections.begin(),
                           browser.sections.end(),
                           [](const ProjectBrowserSectionView& section)
                           {
                               return section.name == "Assets" &&
                                   section.exists &&
                                   section.status == "Ready";
                           }),
              browser.sections.end());
}

TEST(EditorAuthoringSpineTests, StarterArenaCustomizationReportUsesProjectReadinessDefault)
{
    const fs::path manifest = TestSourceRoot() /
        "Samples" / "StarterArena" / "StarterArena.sagaproj";
    const auto beforeWriteTime = fs::last_write_time(manifest);

    EditorShellCustomizationReport report =
        BuildEditorShellCustomizationReport("");

    EXPECT_EQ(fs::last_write_time(manifest), beforeWriteTime);
    EXPECT_EQ(report.status, "Ready");
    EXPECT_EQ(report.requestedProfileId, "project_readiness");
    EXPECT_EQ(report.resolvedProfileId, "saga.profile.basic");
    EXPECT_EQ(report.viewPresetId, "project_readiness");
    EXPECT_EQ(report.layoutPresetId, "basic");
    EXPECT_EQ(report.shortcutMapId, "saga.shortcuts.basic");
    EXPECT_TRUE(report.personalPreferenceOnly);
    EXPECT_FALSE(report.sharedProjectTruthMutable);
    EXPECT_EQ(report.profileSource, "builtin-report-metadata");
    EXPECT_TRUE(HasVisiblePanel(report, "saga.panel.production_dashboard"));
    EXPECT_TRUE(HasWorkflowVisibility(report, "validate-project", true));
    EXPECT_TRUE(HasWorkflowVisibility(report, "runtime-smoke", true));
    EXPECT_TRUE(HasWorkflowVisibility(report, "server-smoke", true));
    EXPECT_TRUE(HasWorkflowVisibility(report, "package-preflight", true));
    EXPECT_TRUE(HasWorkflowVisibility(report, "visual-blocks-cli-chain", true));
    EXPECT_TRUE(report.capabilities.canViewProject);
    EXPECT_TRUE(report.capabilities.canViewDiagnostics);
    EXPECT_TRUE(report.capabilities.canViewScriptProjection);
    EXPECT_TRUE(report.capabilities.canRunWorkflowCommandReference);
    EXPECT_FALSE(report.capabilities.canMutateProjectManifest);
    EXPECT_FALSE(report.capabilities.canEditCSharpInPlace);
    EXPECT_FALSE(report.capabilities.canUseVisualBlocksEditorUi);
    EXPECT_FALSE(report.capabilities.canConfigureCollaborationServer);
    EXPECT_FALSE(report.capabilities.canBuildDistribution);
}

TEST(EditorAuthoringSpineTests, StarterArenaCustomizationReportUsesScriptAuthoringAlias)
{
    const fs::path manifest = TestSourceRoot() /
        "Samples" / "StarterArena" / "StarterArena.sagaproj";
    const auto beforeWriteTime = fs::last_write_time(manifest);

    EditorShellCustomizationReport report =
        BuildEditorShellCustomizationReport("script_authoring");

    EXPECT_EQ(fs::last_write_time(manifest), beforeWriteTime);
    EXPECT_EQ(report.status, "Ready");
    EXPECT_EQ(report.requestedProfileId, "script_authoring");
    EXPECT_EQ(report.resolvedProfileId, "saga.profile.node_editor");
    EXPECT_EQ(report.viewPresetId, "script_authoring");
    EXPECT_EQ(report.layoutPresetId, "node_editor");
    EXPECT_EQ(report.shortcutMapId, "saga.shortcuts.node_editor");
    EXPECT_TRUE(HasVisiblePanel(report, "saga.panel.graph"));
    EXPECT_TRUE(HasWorkflowVisibility(report, "validate-project", true));
    EXPECT_TRUE(HasWorkflowVisibility(report, "sagascript-analyze", true));
    EXPECT_TRUE(HasWorkflowVisibility(report, "sagascript-compile", true));
    EXPECT_TRUE(HasWorkflowVisibility(report, "visual-blocks-cli-chain", true));
    EXPECT_TRUE(HasWorkflowVisibility(report, "runtime-smoke", false));
    EXPECT_TRUE(HasWorkflowVisibility(report, "server-smoke", false));
    EXPECT_TRUE(report.capabilities.canViewProject);
    EXPECT_TRUE(report.capabilities.canViewDiagnostics);
    EXPECT_TRUE(report.capabilities.canViewScriptProjection);
    EXPECT_FALSE(report.capabilities.canMutateProjectManifest);
    EXPECT_FALSE(report.capabilities.canEditCSharpInPlace);
    EXPECT_FALSE(report.capabilities.canUseVisualBlocksEditorUi);
    EXPECT_FALSE(report.capabilities.canConfigureCollaborationServer);
    EXPECT_FALSE(report.capabilities.canBuildDistribution);
}

TEST(EditorAuthoringSpineTests, CustomizationReportUnknownProfileFallsBackReadOnly)
{
    EditorShellCustomizationReport report =
        BuildEditorShellCustomizationReport("missing_profile");

    EXPECT_EQ(report.status, "UnknownProfile");
    EXPECT_EQ(report.requestedProfileId, "missing_profile");
    EXPECT_EQ(report.resolvedProfileId, "saga.profile.basic");
    EXPECT_EQ(report.viewPresetId, "project_readiness");
    ASSERT_EQ(report.diagnostics.size(), 1u);
    EXPECT_NE(report.diagnostics[0].find("missing_profile"), std::string::npos);
    EXPECT_FALSE(report.capabilities.canMutateProjectManifest);
    EXPECT_FALSE(report.capabilities.canEditCSharpInPlace);
    EXPECT_FALSE(report.capabilities.canUseVisualBlocksEditorUi);
    EXPECT_FALSE(report.capabilities.canConfigureCollaborationServer);
    EXPECT_FALSE(report.capabilities.canBuildDistribution);
}

TEST(EditorAuthoringSpineTests, BehaviorInspectorConsumesAllScriptEvidence)
{
    const fs::path root = MakeTempRoot("inspector_evidence");
    const fs::path manifest = WriteProject(root);
    WriteCoreArtifacts(root);
    WriteFile(root / "Build" / "SagaScript" /
        "script_artifact_validation_report.json", R"({
  "schemaVersion": 1,
  "tool": "sagascript",
  "command": "validate-artifacts",
  "status": "Failed",
  "runtimeProofSummary": {
    "runtimeBackedWithEvidence": 0,
    "runtimeBackedMissingEvidence": 1,
    "projectionOnly": 1,
    "deferred": 1
  },
  "diagnostics": [
    {
      "severity": "Warning",
      "code": "Script.Artifacts.RuntimeEvidenceMissing",
      "message": "runtime-backed node is missing evidence",
      "sourceFile": "Build/SagaScript/runtime_bindings.json"
    }
  ]
})");

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    ScriptBehaviorInspectorLoadResult result =
        LoadScriptBehaviorInspectorViews(project);

    ASSERT_EQ(result.behaviors.size(), 2u);
    ASSERT_EQ(result.behaviors[0].nodes.size(), 1u);
    EXPECT_EQ(result.behaviors[0].nodes[0].capability, "ProjectionOnly");
    EXPECT_EQ(result.behaviors[0].nodes[0].runtimeProofState,
              "ProjectionOnly");
    EXPECT_EQ(result.behaviors[0].nodes[0].nodeMetadataStatus, "Ready");
    ASSERT_EQ(result.behaviors[1].nodes.size(), 1u);
    EXPECT_EQ(result.behaviors[1].nodes[0].capability, "Deferred");
    EXPECT_EQ(result.behaviors[1].nodes[0].runtimeProofState,
              "NotRuntimeProof");
    EXPECT_FALSE(result.diagnostics.empty());

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, BehaviorInspectorBlocksRuntimeBackedMissingEvidence)
{
    const fs::path root = MakeTempRoot("runtime_evidence_missing");
    const fs::path manifest = WriteProject(root);
    WriteCoreArtifacts(root);
    WriteFile(root / "Build" / "SagaScript" / "node_metadata.json", R"({
  "schemaVersion": 1,
  "status": "Passed",
  "nodes": [
    {
      "nodeId": "node.high.call",
      "displayName": "Door.Open",
      "apiDomain": "Gameplay",
      "apiLevel": "High",
      "capability": "RuntimeBacked",
      "projectionCompatibility": "ReadOnly",
      "readOnly": true
    }
  ],
  "diagnostics": []
})");
    WriteFile(root / "Build" / "SagaScript" / "runtime_bindings.json", R"({
  "schemaVersion": 1,
  "status": "Passed",
  "bindings": [
    {
      "behaviorId": "behavior://sandbox/door-interact",
      "nodes": [
        {
          "nodeId": "node.high.call",
          "capability": "RuntimeBacked",
          "runtimeProof": "RuntimeBackedWithEvidenceMissing",
          "compatibilityClassification": "RuntimeBacked"
        }
      ]
    }
  ],
  "diagnostics": []
})");

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    ScriptBehaviorInspectorLoadResult result =
        LoadScriptBehaviorInspectorViews(project);

    ASSERT_FALSE(result.behaviors.empty());
    ASSERT_FALSE(result.behaviors[0].nodes.empty());
    EXPECT_EQ(result.behaviors[0].nodes[0].runtimeProofState,
              "RuntimeBackedWithEvidenceMissing");

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, DiagnosticsPanelGroupsSummaryAndMissingReport)
{
    const fs::path root = MakeTempRoot("diagnostics_panel");
    const fs::path manifest = WriteProject(root);
    WriteCoreArtifacts(root);
    WriteFile(root / "Scripts" / "DoorLogic.High.cs", "");
    WriteFile(root / "Assets" / "README.md", "asset root");
    WriteFile(root / "Scenes" / "README.md", "scene root");
    WriteFile(root / "Diagnostics" / "README.md", "diagnostics root");
    WriteFile(root / "launch_profiles.json", "{}");
    WriteFile(root / "package_profiles.json", "{}");
    WriteFile(root / "Build" / "Reports" / "diagnostics_summary.json", R"({
  "schemaVersion": 1,
  "tool": "diagnostic-check",
  "command": "summarize",
  "status": "Attention",
  "diagnostics": [
    {
      "severity": "Error",
      "code": "Runtime.Critical",
      "message": "critical diagnostic",
      "sourceFile": "Build/Reports/runtime_report.json"
    },
    {
      "severity": "Warning",
      "code": "Runtime.Warning",
      "message": "warning diagnostic",
      "sourceFile": "Build/Reports/runtime_report.json"
    },
    {
      "severity": "Info",
      "code": "Runtime.Info",
      "message": "info diagnostic",
      "sourceFile": "Build/Reports/runtime_report.json"
    }
  ]
})");

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    DiagnosticsPanelView panel = LoadDiagnosticsPanelView(project);

    EXPECT_FALSE(panel.refresh.writesFiles);
    EXPECT_FALSE(panel.critical.entries.empty());
    EXPECT_FALSE(panel.warning.entries.empty());
    EXPECT_FALSE(panel.info.entries.empty());

    fs::remove(root / "Build" / "Reports" / "diagnostics_summary.json");
    DiagnosticsPanelView missing = LoadDiagnosticsPanelView(project);
    EXPECT_NE(std::find_if(missing.warning.entries.begin(),
                           missing.warning.entries.end(),
                           [](const DiagnosticsPanelEntryView& entry)
                           {
                               return entry.code ==
                                   "Editor.DiagnosticsPanel.SummaryMissing";
                           }),
              missing.warning.entries.end());

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, PatchReviewWorkflowDisplaysSagaScriptEvidenceOnly)
{
    const fs::path root = MakeTempRoot("patch_review_workflow");
    const fs::path manifest = WriteProject(root);
    WriteFile(root / "Scripts" / "DoorLogic.High.cs", "\"key\"");
    const std::string before = ReadFile(root / "Scripts" /
        "DoorLogic.High.cs");
    WriteFile(root / "Build" / "SagaScript" / "patch_evaluation.json", R"({
  "schemaVersion": 1,
  "status": "Passed",
  "operation": "ReplaceStringLiteral",
  "operationId": "op-1",
  "nodeId": "node.high.literal",
  "sourceFile": "Scripts/DoorLogic.High.cs",
  "baseSourceHash": ")" + std::string(kEmptySha256) + R"(",
  "mutatesSource": false,
  "evaluation": {
    "startByte": 0,
    "endByte": 5,
    "oldText": "\"key\"",
    "newText": "\"gold_key\""
  },
  "diagnostics": []
})");
    WriteFile(root / "Build" / "SagaScript" / "patch_diff_report.json", R"({
  "schemaVersion": 1,
  "command": "patch-diff",
  "status": "Passed",
  "operation": "ReplaceStringLiteral",
  "operationId": "op-1",
  "nodeId": "node.high.literal",
  "sourceFile": "Scripts/DoorLogic.High.cs",
  "baseSourceHash": ")" + std::string(kEmptySha256) + R"(",
  "proposedSourceHash": "proposed",
  "oldText": "\"key\"",
  "newText": "\"gold_key\"",
  "mutatesSource": false,
  "byteDiff": { "startByte": 0, "endByte": 5 },
  "diagnostics": []
})");
    WriteFile(root / "Build" / "SagaScript" / "patch_review_report.json", R"({
  "schemaVersion": 1,
  "command": "patch-review",
  "status": "Passed",
  "decision": "Approved",
  "operation": "ReplaceStringLiteral",
  "operationId": "op-1",
  "mutatesSource": false,
  "appliesPatch": false,
  "diagnostics": []
})");
    WriteFile(root / "Build" / "SagaScript" / "patch_apply_report.json", R"({
  "schemaVersion": 1,
  "command": "patch-apply",
  "status": "Passed",
  "operation": "ReplaceStringLiteral",
  "operationId": "op-1",
  "newSourceHash": "new",
  "rollbackStatus": "NotNeeded",
  "mutatesSource": true,
  "staleArtifacts": ["source_map.json"],
  "diagnostics": []
})");
    WriteFile(root / "Build" / "SagaScript" / "patch_rollback_report.json", R"({
  "schemaVersion": 1,
  "command": "patch-rollback",
  "status": "Passed",
  "operationId": "op-1",
  "rollbackStatus": "Restored",
  "mutatesSource": true,
  "diagnostics": []
})");

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    ScriptPatchReviewWorkflowView review =
        LoadScriptPatchReviewWorkflowView(project);

    EXPECT_FALSE(review.applyAvailable);
    EXPECT_EQ(review.reviewDecision, "Approved");
    EXPECT_FALSE(review.reviewApprovedMeansApplied);
    EXPECT_EQ(review.operation, "ReplaceStringLiteral");
    EXPECT_EQ(review.rollbackStatus, "NotNeeded");
    EXPECT_FALSE(review.staleArtifacts.empty());
    ASSERT_FALSE(review.actions.empty());
    EXPECT_EQ(review.actions[0].disabledReason,
              "SagaScript-owned source mutation only.");
    const std::string after = ReadFile(root / "Scripts" /
        "DoorLogic.High.cs");
    EXPECT_EQ(after, before);

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, SceneAssetBrowserReportsMissingSourceTruth)
{
    const fs::path root = MakeTempRoot("scene_asset_inventory");
    const fs::path manifest = WriteProject(root);
    WriteFile(root / "Assets" / "README.md", "asset root");

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    SceneAssetBrowserInventoryView inventory =
        LoadSceneAssetBrowserInventoryView(project);

    EXPECT_EQ(inventory.sceneEntitySourceStatus, "MissingSourceOfTruth");
    EXPECT_NE(std::find_if(inventory.diagnostics.begin(),
                           inventory.diagnostics.end(),
                           [](const AuthoringDiagnostic& diagnostic)
                           {
                               return diagnostic.code ==
                                   "Editor.SceneAssetBrowser.AssetManifestMissing";
                           }),
              inventory.diagnostics.end());

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, ViewSwitchingPreservesSelectionAndReadOnlyPolicy)
{
    const fs::path root = MakeTempRoot("view_navigation");
    const fs::path manifest = WriteProject(root);
    WriteCoreArtifacts(root);

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    ScriptBehaviorInspectorLoadResult inspector =
        LoadScriptBehaviorInspectorViews(project);
    ASSERT_EQ(inspector.behaviors.size(), 2u);
    ASSERT_EQ(inspector.behaviors[1].nodes.size(), 1u);

    ViewNavigationSelectionState selection;
    selection.behaviorId = inspector.behaviors[1].behaviorId;
    selection.nodeId = inspector.behaviors[1].nodes[0].nodeId;
    selection.artifactPath = project.projectRoot / "Build" / "SagaScript" /
        "projection_report.json";
    selection.sourceLink = inspector.behaviors[1].nodes[0].sourceLink;

    ViewNavigationWorkflowState state =
        BuildViewNavigationWorkflowState(project, inspector, selection);

    EXPECT_EQ(state.simple.selection.behaviorId, selection.behaviorId);
    EXPECT_EQ(state.pro.selection.nodeId, selection.nodeId);
    EXPECT_EQ(state.csharpSource.selection.sourceLink.sourceFile,
              selection.sourceLink.sourceFile);
    EXPECT_FALSE(state.simple.canMutateSource);
    EXPECT_FALSE(state.simple.canApplyPatch);
    EXPECT_FALSE(state.csharpSource.canMutateSource);
    EXPECT_TRUE(state.simple.disclosesOpaqueDeferredUnsupported);
    EXPECT_FALSE(state.diagnostics.empty());

    fs::remove_all(root);
}
