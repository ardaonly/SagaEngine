// SPDX-License-Identifier: MPL-2.0
//
// Projects saved by earlier Saga versions must still open and play after an
// update. Tests/Fixtures/Compatibility keeps them as that version wrote them;
// CMake unpacks them into <build>/CompatibilityProjects/<version>/<Project>.

#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/Play/PlayPreparationPipeline.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
namespace fs = std::filesystem;

std::vector<fs::path> FrozenProjects()
{
    std::vector<fs::path> projects;
    const auto root = fs::path(SAGA_BUILD_ROOT) / "CompatibilityProjects";
    std::error_code error;
    if (!fs::is_directory(root, error)) return projects;
    for (const auto& version : fs::directory_iterator(root))
        if (version.is_directory())
            for (const auto& project : fs::directory_iterator(version.path()))
                if (project.is_directory()) projects.push_back(project.path());
    std::sort(projects.begin(), projects.end());
    return projects;
}

fs::path ManifestIn(const fs::path& folder)
{
    for (const auto& entry : fs::directory_iterator(folder))
        if (entry.path().extension() == ".sagaproj") return entry.path();
    return {};
}

std::string ReadText(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::string FirstDiagnostic(const std::vector<SagaEditor::DocumentDiagnostic>& diagnostics)
{
    return diagnostics.empty() ? std::string{}
        : diagnostics.front().code + ": " + diagnostics.front().message;
}
} // namespace

TEST(ProjectCompatibilityTests, ProjectsFromEarlierVersionsOpenAndPrepareToPlay)
{
    const auto projects = FrozenProjects();
    ASSERT_FALSE(projects.empty()) << "no frozen projects; re-run CMake configure";
    const auto toolchain = SagaEditor::DiscoverScriptAnalysisToolchain();
    const auto scratch = fs::temp_directory_path() / ("saga-compat-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    for (const auto& frozen : projects)
    {
        const auto label = frozen.parent_path().filename().string() + "/" +
                           frozen.filename().string();
        SCOPED_TRACE(label);
        // Work on a copy: opening and playing write Build/ next to the project.
        const auto root = scratch / frozen.parent_path().filename() / frozen.filename();
        CopyProjectTree(frozen, root);
        const auto manifest = ManifestIn(root);
        ASSERT_FALSE(manifest.empty()) << "no .sagaproj in " << label;

        const auto projectFile = ReadText(manifest);

        SagaEditor::EditorDocumentWorkspace workspace;
        ASSERT_TRUE(workspace.OpenProject(manifest))
            << "the project no longer opens: " << FirstDiagnostic(workspace.LastOpenDiagnostics());
        ASSERT_NE(workspace.ActiveScene(), nullptr) << "the project opens without a scene";
        EXPECT_FALSE(workspace.ActiveScene()->Entities().empty()) << "the scene opens empty";
        EXPECT_TRUE(workspace.DirtyDocumentIds().empty())
            << "opening an old project must not change it until the creator saves";

        // The editor refreshes the packages when a project opens: a lock that
        // pins an earlier engine's files, or no lock at all, is written for
        // this engine from the same dependencies.
        {
            SagaEditor::ProjectReadinessSession readiness;
            SagaEditor::PackageStateCatalog catalog;
            SagaEditor::PackageModuleWorkflow workflow(readiness, catalog);
            SagaEditor::ScriptAnalysisCoordinator analysis(toolchain);
            SagaEditor::ScriptProjectionSession projection;
            SagaEditor::EditorDiagnosticsService diagnostics;
            SagaEditor::PackageWorkflowController packages(workspace, readiness, catalog,
                workflow, analysis, projection, diagnostics);
            const auto refreshed = packages.OpenOrRefresh();
            ASSERT_EQ(refreshed.status, SagaEditor::PackageWorkflowStatus::Applied)
                << "the packages no longer refresh: " << refreshed.code << ": " << refreshed.message;
        }
        EXPECT_EQ(ReadText(manifest), projectFile) << "the project file must stay as the creator saved it";

        const auto prepared = SagaEditor::PlayPreparationPipeline{}.Prepare(
            workspace, {"compatibility", fs::path(SAGA_BUILD_ROOT) / "bin/SagaRuntime", {}, {}, {}});
        EXPECT_TRUE(prepared.passed) << "Play no longer prepares: " << FirstDiagnostic(prepared.diagnostics);
        workspace.Close();
    }

    std::error_code ignored;
    fs::remove_all(scratch, ignored);
}
