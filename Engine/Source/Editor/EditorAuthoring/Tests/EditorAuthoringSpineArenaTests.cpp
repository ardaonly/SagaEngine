// SPDX-License-Identifier: MPL-2.0
/// @file EditorAuthoringSpineArenaTests.cpp
/// @brief Authoring spine tests for the Starter Arena, customization reports,
///        the behavior inspector, diagnostics and reviews.

#include "EditorAuthoringSpineTestsSupport.h"
#include "SagaEditor/Authoring/EditorShellCustomizationReport.h"
#include "SagaEditor/Authoring/ProjectBrowserWorkflowView.h"
#include "SagaEditor/Authoring/ProjectReadinessView.h"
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
