// SPDX-License-Identifier: MPL-2.0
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

} // namespace

TEST(EditorAuthoringSpineTests, LoadsProjectReadinessProjectSubsetReadOnly)
{
    const fs::path root = MakeTempRoot("project_subset");
    const fs::path manifest = WriteProject(root);

    const auto before = fs::last_write_time(manifest);
    ProjectReadinessView view = LoadProjectReadinessView(manifest);

    ASSERT_TRUE(view.ok);
    EXPECT_EQ(view.projectId, "multiplayer-sandbox");
    EXPECT_EQ(view.displayName, "MultiplayerSandbox");
    ASSERT_EQ(view.scriptFolders.size(), 1u);
    EXPECT_EQ(view.scriptFolders[0].path, root / "Scripts");
    ASSERT_EQ(view.launchProfiles.size(), 1u);
    ASSERT_EQ(view.packageProfiles.size(), 1u);
    EXPECT_EQ(fs::last_write_time(manifest), before);

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, InvalidProjectSubsetReportsEditorParseFailure)
{
    const fs::path root = MakeTempRoot("invalid_project");
    const fs::path manifest = root / "Broken.sagaproj";
    WriteFile(manifest, "{ invalid json");

    ProjectReadinessView view = LoadProjectReadinessView(manifest);

    EXPECT_FALSE(view.ok);
    ASSERT_FALSE(view.diagnostics.empty());
    EXPECT_EQ(view.diagnostics[0].code,
              "Editor.Project.EditorSubsetParseFailed");
    EXPECT_NE(view.diagnostics[0].message.find("editor subset parse failed"),
              std::string::npos);

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, ArtifactIndexUsesHashFreshnessNotMtime)
{
    const fs::path root = MakeTempRoot("artifact_index");
    const fs::path manifest = WriteProject(root);
    WriteCoreArtifacts(root);

    ProjectReadinessView view = LoadProjectReadinessView(manifest);
    ScriptArtifactIndex index = BuildScriptArtifactIndex(view);

    EXPECT_EQ(index.overallStatus, ScriptArtifactStatus::Ready);
    const auto sourceMapIt = std::find_if(
        index.artifacts.begin(),
        index.artifacts.end(),
        [](const ScriptArtifactEntry& entry)
        {
            return entry.artifactName == "sourceMap";
        });
    ASSERT_NE(sourceMapIt, index.artifacts.end());
    EXPECT_EQ(sourceMapIt->status, ScriptArtifactStatus::Ready);
    ASSERT_EQ(sourceMapIt->sources.size(), 1u);
    EXPECT_EQ(sourceMapIt->sources[0].status, ScriptArtifactStatus::Ready);

    WriteFile(root / "Scripts" / "DoorLogic.High.cs", "changed");
    ScriptArtifactIndex staleIndex = BuildScriptArtifactIndex(view);
    const auto staleSourceMapIt = std::find_if(
        staleIndex.artifacts.begin(),
        staleIndex.artifacts.end(),
        [](const ScriptArtifactEntry& entry)
        {
            return entry.artifactName == "sourceMap";
        });
    ASSERT_NE(staleSourceMapIt, staleIndex.artifacts.end());
    EXPECT_EQ(staleSourceMapIt->status, ScriptArtifactStatus::Stale);

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, ArtifactIndexReportsMissingSourceAndUnknownFreshness)
{
    const fs::path root = MakeTempRoot("artifact_statuses");
    const fs::path manifest = WriteProject(root);
    WriteCoreArtifacts(root);
    fs::remove(root / "Scripts" / "DoorLogic.High.cs");

    ProjectReadinessView view = LoadProjectReadinessView(manifest);
    ScriptArtifactIndex missingSourceIndex = BuildScriptArtifactIndex(view);
    const auto sourceMapIt = std::find_if(
        missingSourceIndex.artifacts.begin(),
        missingSourceIndex.artifacts.end(),
        [](const ScriptArtifactEntry& entry)
        {
            return entry.artifactName == "sourceMap";
        });
    ASSERT_NE(sourceMapIt, missingSourceIndex.artifacts.end());
    EXPECT_EQ(sourceMapIt->status, ScriptArtifactStatus::MissingSource);

    WriteFile(root / "Build" / "SagaScript" / "source_map.json", R"({
  "schemaVersion": 1,
  "tool": "sagascript",
  "command": "source-map",
  "status": "Passed",
  "files": [
    { "sourceFile": "Scripts/DoorLogic.High.cs" }
  ],
  "behaviors": []
})");
    ScriptArtifactIndex unknownIndex = BuildScriptArtifactIndex(view);
    const auto unknownSourceMapIt = std::find_if(
        unknownIndex.artifacts.begin(),
        unknownIndex.artifacts.end(),
        [](const ScriptArtifactEntry& entry)
        {
            return entry.artifactName == "sourceMap";
        });
    ASSERT_NE(unknownSourceMapIt, unknownIndex.artifacts.end());
    EXPECT_EQ(unknownSourceMapIt->status,
              ScriptArtifactStatus::UnknownFreshness);

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, ProjectionViewIsReadOnlyAndPreservesAxes)
{
    const fs::path root = MakeTempRoot("projection");
    const fs::path manifest = WriteProject(root);
    WriteCoreArtifacts(root);

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    ScriptBehaviorProjectionLoadResult result =
        LoadScriptBehaviorProjectionViews(project);

    ASSERT_TRUE(result.ok);
    ASSERT_EQ(result.behaviors.size(), 2u);
    EXPECT_EQ(result.behaviors[0].apiDomain, "Gameplay");
    EXPECT_EQ(result.behaviors[0].apiLevel, "High");
    EXPECT_EQ(result.behaviors[1].apiLevel, "Low");
    ASSERT_EQ(result.behaviors[1].nodes.size(), 1u);
    EXPECT_EQ(result.behaviors[1].nodes[0].kind, "Opaque");
    EXPECT_TRUE(result.behaviors[1].nodes[0].readOnly);
    EXPECT_EQ(result.behaviors[1].nodes[0].opaqueReason,
              "LINQ expression is opaque");
    EXPECT_EQ(result.behaviors[0].sourceLink.freshness,
              ScriptArtifactStatus::Ready);

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, PatchEvaluationReviewNeverExposesApply)
{
    const fs::path root = MakeTempRoot("patch_evaluation");
    const fs::path manifest = WriteProject(root);
    WriteFile(root / "Build" / "SagaScript" / "patch_evaluation.json", R"({
  "schemaVersion": 1,
  "tool": "sagascript",
  "command": "patch-evaluation",
  "status": "Passed",
  "operation": "ReplaceStringLiteral",
  "nodeId": "node.high.literal",
  "sourceFile": "Scripts/DoorLogic.High.cs",
  "baseSourceHash": ")" + std::string(kEmptySha256) + R"(",
  "mutatesSource": false,
  "evaluation": {
    "startByte": 12,
    "endByte": 17,
    "oldText": "\"key\"",
    "newText": "\"gold_key\""
  },
  "summary": { "hasBlockingDiagnostics": false },
  "diagnostics": []
})");

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    ScriptPatchEvaluationView evaluation = LoadScriptPatchEvaluationView(project);

    ASSERT_TRUE(evaluation.ok);
    EXPECT_FALSE(evaluation.mutatesSource);
    EXPECT_FALSE(evaluation.applyAvailable);
    EXPECT_EQ(evaluation.operation, "ReplaceStringLiteral");
    EXPECT_EQ(evaluation.oldText, "\"key\"");
    EXPECT_EQ(evaluation.newText, "\"gold_key\"");

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, InspectorShowsBindingsAndUnsupportedReasons)
{
    const fs::path root = MakeTempRoot("inspector");
    const fs::path manifest = WriteProject(root);
    WriteCoreArtifacts(root);

    ProjectReadinessView project = LoadProjectReadinessView(manifest);
    ScriptBehaviorInspectorLoadResult result =
        LoadScriptBehaviorInspectorViews(project);

    ASSERT_TRUE(result.ok);
    ASSERT_EQ(result.behaviors.size(), 2u);
    EXPECT_TRUE(result.behaviors[0].hasRuntimeBinding);
    EXPECT_EQ(result.behaviors[0].bindingStatus, "Ready");
    EXPECT_FALSE(result.behaviors[1].hasRuntimeBinding);
    EXPECT_EQ(result.behaviors[1].bindingStatus, "Missing");
    ASSERT_EQ(result.behaviors[1].unsupportedReasons.size(), 1u);
    EXPECT_EQ(result.behaviors[1].unsupportedReasons[0],
              "LINQ expression is opaque");

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, ProjectBrowserReportsMissingManifestDeterministically)
{
    const fs::path root = MakeTempRoot("missing_manifest");

    ProjectBrowserWorkflowView browser =
        LoadProjectBrowserWorkflowView(root / "Missing.sagaproj");

    EXPECT_FALSE(browser.ok);
    ASSERT_FALSE(browser.diagnostics.empty());
    EXPECT_EQ(browser.diagnostics[0].code,
              "Editor.Project.EditorSubsetParseFailed");

    fs::remove_all(root);
}

TEST(EditorAuthoringSpineTests, ProjectBrowserListsWorkflowSectionsReadOnly)
{
    const fs::path root = MakeTempRoot("project_browser");
    const fs::path manifest = WriteProject(root);
    WriteFile(root / "Scripts" / "DoorLogic.High.cs", "");
    WriteFile(root / "Assets" / "README.md", "asset root");
    WriteFile(root / "Scenes" / "README.md", "scene root");
    WriteFile(root / "Build" / "Reports" / "README.md", "reports root");
    WriteFile(root / "Diagnostics" / "README.md", "diagnostics root");
    WriteFile(root / "launch_profiles.json", "{}");
    WriteFile(root / "package_profiles.json", "{}");

    const auto before = fs::last_write_time(manifest);
    ProjectBrowserWorkflowView browser = LoadProjectBrowserWorkflowView(manifest);

    EXPECT_EQ(browser.projectId, "multiplayer-sandbox");
    EXPECT_EQ(browser.displayName, "MultiplayerSandbox");
    EXPECT_EQ(browser.sections.size(), 5u);
    EXPECT_NE(std::find_if(browser.sections.begin(),
                           browser.sections.end(),
                           [](const ProjectBrowserSectionView& section)
                           {
                               return section.name == "Scripts" &&
                                   section.exists;
                           }),
              browser.sections.end());
    EXPECT_NE(std::find_if(browser.sections.begin(),
                           browser.sections.end(),
                           [](const ProjectBrowserSectionView& section)
                           {
                               return section.name == "Assets" &&
                                   section.exists;
                           }),
              browser.sections.end());
    ASSERT_EQ(browser.launchProfiles.size(), 1u);
    ASSERT_EQ(browser.packageProfiles.size(), 1u);
    EXPECT_EQ(fs::last_write_time(manifest), before);

    fs::remove_all(root);
}
