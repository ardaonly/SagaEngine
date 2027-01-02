// SPDX-License-Identifier: MPL-2.0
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
