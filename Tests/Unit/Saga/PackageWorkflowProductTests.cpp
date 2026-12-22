// SPDX-License-Identifier: MPL-2.0

#include "SagaProductTestSupport.hpp"

#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Diagnostics/IEditorDiagnosticsService.h"
#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/Project/ProjectMutation.h"
#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <algorithm>
#include <cstdlib>

#ifdef _WIN32
// POSIX setenv/unsetenv do not exist in the MSVC CRT.
namespace
{
int setenv(const char* name, const char* value, int /*overwrite*/)
{
    return _putenv_s(name, value);
}
int unsetenv(const char* name)
{
    return _putenv_s(name, "");
}
}
#endif

using namespace SagaProductTestSupport;

namespace
{
using namespace SagaEditor;

class ProductPackageWorkflowFixture : public testing::Test
{
protected:
    void SetUp() override
    {
        // Keep generated package reference paths within the Windows path limit.
        root = MakeTempDir("pkg") / "ArenaRush";
        fs::create_directories(root);
        for (const auto& entry : fs::directory_iterator(SourceRoot() / "Samples/ArenaRush"))
        {
            // Prior Play outputs can exceed Windows path limits in the temporary project.
            const auto name = entry.path().filename();
            if (name == "Build")
                continue;
            fs::copy(entry.path(), root / name, fs::copy_options::recursive);
        }
        ASSERT_TRUE(host.Init(std::make_unique<MemoryEditorSettingsStore>()));
        ASSERT_TRUE(host.GetDocumentWorkspace().OpenProject(
            root / "ArenaRush.sagaproj"));
    }

    void TearDown() override
    {
        host.Shutdown();
        // Something still holding a file here would keep the project from
        // being moved or deleted by its creator too; name what is left.
        std::error_code error;
        fs::remove_all(root.parent_path(), error);
        if (error)
        {
            std::string left;
            std::error_code walk;
            for (const auto& entry : fs::recursive_directory_iterator(root.parent_path(), walk))
                left += "\n  " + entry.path().string();
            ADD_FAILURE() << "the project folder could not be removed: " << error.message() << left;
        }
    }

    void ExpectReady(bool enabled)
    {
        const auto snapshot = host.GetPackageWorkflowController().Snapshot();
        EXPECT_EQ(snapshot.state, PackageWorkflowControllerState::Ready);
        EXPECT_TRUE(host.GetProjectReadinessSession().CanPlayOrBuild());
        const auto* module = host.GetPackageStateCatalog().Find(
            "com.saga.gameplay.challenge", "collectibles.instrumentation");
        ASSERT_NE(module, nullptr);
        EXPECT_EQ(module->enabled, enabled);
        const auto& projection = host.GetScriptProjectionSession().Snapshot();
        EXPECT_EQ(projection.state, ScriptProjectionState::Current);
        ASSERT_NE(projection.projection, nullptr);
        EXPECT_EQ(projection.identity.packageGenerationId,
            host.GetPackageStateCatalog().GenerationId());
        EXPECT_EQ(projection.identity.projectHash,
            projection.projection->ProjectHash());
        {
            auto [lease, acquired] = ProjectMutationLease::Acquire(root,
                "product-test-probe");
            EXPECT_TRUE(acquired.succeeded)
                << acquired.code << ": " << acquired.message;
            EXPECT_TRUE(lease.Held());
        }
        EXPECT_TRUE(ProjectMutationRecovery::Scan(root).empty());
    }

    void Apply(PackageModuleOperation operation)
    {
        auto& controller = host.GetPackageWorkflowController();
        controller.Select({"com.saga.gameplay.challenge",
            "collectibles.instrumentation"});
        const auto prepared = controller.PrepareSelected(operation);
        ASSERT_EQ(prepared.status, PackageWorkflowStatus::Prepared)
            << prepared.code << ": " << prepared.message;
        ASSERT_TRUE(prepared.review.has_value());
        const auto applied = controller.Apply();
        ASSERT_EQ(applied.status, PackageWorkflowStatus::Applied)
            << applied.code << ": " << applied.message;
    }

    fs::path root;
    EditorHost host;
};

class ProcessEnvironmentGuard final
{
public:
    ProcessEnvironmentGuard()
        : workingDirectory_(fs::current_path())
    {
        if (const auto* value = std::getenv("PATH")) path_ = value;
    }
    ~ProcessEnvironmentGuard()
    {
        fs::current_path(workingDirectory_);
        if (path_) setenv("PATH", path_->c_str(), 1);
        else unsetenv("PATH");
    }
private:
    fs::path workingDirectory_;
    std::optional<std::string> path_;
};
}

TEST_F(ProductPackageWorkflowFixture, RetryRestoresPlayAfterOpeningRefreshFails)
{
    auto& controller = host.GetPackageWorkflowController();
    const auto blocked = root / "Build/Editor/PackageWorkflow";
    fs::create_directories(blocked.parent_path());
    if (fs::exists(blocked))
        fs::rename(blocked, root.parent_path() / "prior-workflow");
    // A regular file blocks directory creation even when running with elevated privileges.
    std::ofstream(blocked) << "busy";
    ASSERT_TRUE(fs::is_regular_file(blocked));
    const auto opened = controller.OpenOrRefresh();
    ASSERT_EQ(opened.code, "editor.packages.refresh-output-failed") << opened.message;
    ASSERT_TRUE(controller.Snapshot().canRetry);
    EXPECT_FALSE(host.GetProjectReadinessSession().CanPlayOrBuild());

    ASSERT_TRUE(fs::remove(blocked));
    const auto retried = controller.RetryRefresh();
    ASSERT_EQ(retried.status, PackageWorkflowStatus::Applied)
        << retried.code << ": " << retried.message;
    ASSERT_NO_FATAL_FAILURE(ExpectReady(false));
    EXPECT_FALSE(controller.Snapshot().canRetry);
    EXPECT_TRUE(controller.Snapshot().message.empty());
    const auto diagnostics = host.GetEditorDiagnosticsService().GetAll();
    EXPECT_TRUE(std::ranges::none_of(diagnostics, [](const auto& diagnostic)
    { return diagnostic.source == "editor.packages"; }));
}

TEST_F(ProductPackageWorkflowFixture, AddFirstPhysicsModuleCancelApplyUndoAndRedo)
{
    auto& controller = host.GetPackageWorkflowController();
    ASSERT_EQ(controller.OpenOrRefresh().status, PackageWorkflowStatus::Applied);
    const auto project = root / "ArenaRush.sagaproj";
    const auto lock = root / "SagaPackage.lock";
    const auto before = ReadFile(project);
    const auto lockBefore = ReadFile(lock);
    const auto& catalog = host.GetPackageStateCatalog();
    const auto* physics = catalog.Find("com.saga.physics", "physics.highlevel");
    ASSERT_NE(physics, nullptr);
    ASSERT_FALSE(physics->enabled);
    EXPECT_TRUE(physics->blocksSurfaces.empty());
    EXPECT_NE(std::find(physics->previewBlockApiIds.begin(), physics->previewBlockApiIds.end(),
        "ScriptPhysics.Jump"), physics->previewBlockApiIds.end());
    const auto version = physics->version;
    controller.Select({"com.saga.physics", "physics.highlevel"});
    const auto pending = controller.PrepareSelected(PackageModuleOperation::Enable);
    ASSERT_EQ(pending.status, PackageWorkflowStatus::Prepared) << pending.message;
    ASSERT_TRUE(pending.review.has_value());
    EXPECT_EQ(pending.review->version, version);
    ASSERT_EQ(controller.Cancel().status, PackageWorkflowStatus::Cancelled);
    EXPECT_EQ(ReadFile(project), before);
    EXPECT_EQ(ReadFile(lock), lockBefore);

    const auto enable = controller.PrepareSelected(PackageModuleOperation::Enable);
    ASSERT_EQ(enable.status, PackageWorkflowStatus::Prepared) << enable.message;
    const auto applied = controller.Apply();
    ASSERT_EQ(applied.status, PackageWorkflowStatus::Applied) << applied.message;
    const auto installed = nlohmann::json::parse(ReadFile(project));
    const auto expected = nlohmann::json::parse(before);
    ASSERT_EQ(installed.at("dependencies").size(), expected.at("dependencies").size() + 1);
    const auto& added = installed.at("dependencies").back();
    EXPECT_EQ(added.at("packageId"), "com.saga.physics");
    EXPECT_EQ(added.at("version"), version);
    EXPECT_EQ(added.at("modules"), nlohmann::json::array({"physics.highlevel"}));
    EXPECT_NE(ReadFile(lock), lockBefore);
    const auto* low = catalog.Find("com.saga.physics", "physics.lowlevel");
    ASSERT_NE(low, nullptr);
    EXPECT_FALSE(low->enabled);

    const auto undo = controller.PrepareUndo();
    ASSERT_EQ(undo.status, PackageWorkflowStatus::Prepared) << undo.message;
    ASSERT_EQ(controller.Apply().status, PackageWorkflowStatus::Applied);
    EXPECT_EQ(nlohmann::json::parse(ReadFile(project)), expected);
    const auto redo = controller.PrepareRedo();
    ASSERT_EQ(redo.status, PackageWorkflowStatus::Prepared) << redo.message;
    ASSERT_EQ(controller.Apply().status, PackageWorkflowStatus::Applied);
    EXPECT_EQ(nlohmann::json::parse(ReadFile(project)), installed);
    EXPECT_TRUE(ProjectMutationRecovery::Scan(root).empty());
}

TEST_F(ProductPackageWorkflowFixture,
       CanonicalOpenPrepareCancelAndTwentyEnableDisableCycles)
{
    auto& controller = host.GetPackageWorkflowController();
    const auto opened = controller.OpenOrRefresh();
    ASSERT_EQ(opened.status, PackageWorkflowStatus::Applied)
        << opened.code << ": " << opened.message;
    ASSERT_NO_FATAL_FAILURE(ExpectReady(false));

    controller.Select({"com.saga.gameplay.challenge",
        "collectibles.instrumentation"});
    const auto prepared = controller.PrepareSelected(
        PackageModuleOperation::Enable);
    ASSERT_EQ(prepared.status, PackageWorkflowStatus::Prepared)
        << prepared.code << ": " << prepared.message;
    EXPECT_EQ(controller.Cancel().status, PackageWorkflowStatus::Cancelled);
    ASSERT_NO_FATAL_FAILURE(ExpectReady(false));

    for (int cycle = 0; cycle < 20; ++cycle)
    {
        ASSERT_NO_FATAL_FAILURE(Apply(PackageModuleOperation::Enable));
        ASSERT_NO_FATAL_FAILURE(ExpectReady(true));
        ASSERT_NO_FATAL_FAILURE(Apply(PackageModuleOperation::Disable));
        ASSERT_NO_FATAL_FAILURE(ExpectReady(false));
    }

    host.GetDocumentWorkspace().Close();
    ASSERT_TRUE(host.GetDocumentWorkspace().OpenProject(
        root / "ArenaRush.sagaproj"));
    const auto reopened = controller.OpenOrRefresh();
    ASSERT_EQ(reopened.status, PackageWorkflowStatus::Applied)
        << reopened.code << ": " << reopened.message;
    ASSERT_NO_FATAL_FAILURE(ExpectReady(false));
}

TEST_F(ProductPackageWorkflowFixture,
       FreshUndoRedoModuleUsageAndStaleSourceUseConcreteProductPath)
{
    auto& controller = host.GetPackageWorkflowController();
    ASSERT_EQ(controller.OpenOrRefresh().status, PackageWorkflowStatus::Applied);
    ASSERT_NO_FATAL_FAILURE(Apply(PackageModuleOperation::Enable));
    ASSERT_NO_FATAL_FAILURE(ExpectReady(true));

    const auto undo = controller.PrepareUndo();
    ASSERT_EQ(undo.status, PackageWorkflowStatus::Prepared)
        << undo.code << ": " << undo.message;
    ASSERT_EQ(controller.Apply().status, PackageWorkflowStatus::Applied);
    ASSERT_NO_FATAL_FAILURE(ExpectReady(false));
    const auto redo = controller.PrepareRedo();
    ASSERT_EQ(redo.status, PackageWorkflowStatus::Prepared)
        << redo.code << ": " << redo.message;
    ASSERT_EQ(controller.Apply().status, PackageWorkflowStatus::Applied);
    ASSERT_NO_FATAL_FAILURE(ExpectReady(true));

    {
        std::ofstream source(root / "Scripts/InstrumentationUse.cs");
        source << "public static class InstrumentationUse { public static void Run() { "
            "_ = SagaEngine.Scripting.Gameplay.DevelopmentDiagnostics."
            "CollectibleInstrumentation.Create(1); } }\n";
    }
    host.GetDocumentWorkspace().Close();
    ASSERT_TRUE(host.GetDocumentWorkspace().OpenProject(
        root / "ArenaRush.sagaproj"));
    ASSERT_EQ(controller.OpenOrRefresh().status, PackageWorkflowStatus::Applied);
    controller.Select({"com.saga.gameplay.challenge",
        "collectibles.instrumentation"});
    const auto inUse = controller.PrepareSelected(PackageModuleOperation::Disable);
    EXPECT_EQ(inUse.code, "Project.PackageTransaction.ModuleInUse");
    const auto currentDiagnostics =
        host.GetEditorDiagnosticsService().GetAll();
    EXPECT_TRUE(std::ranges::any_of(currentDiagnostics, [](const auto& diagnostic)
    { return diagnostic.source == "editor.packages"; }));

    fs::remove(root / "Scripts/InstrumentationUse.cs");
    host.GetDocumentWorkspace().Close();
    ASSERT_TRUE(host.GetDocumentWorkspace().OpenProject(
        root / "ArenaRush.sagaproj"));
    ASSERT_EQ(controller.OpenOrRefresh().status, PackageWorkflowStatus::Applied);
    controller.Select({"com.saga.gameplay.challenge",
        "collectibles.instrumentation"});
    const auto prepared = controller.PrepareSelected(PackageModuleOperation::Disable);
    ASSERT_EQ(prepared.status, PackageWorkflowStatus::Prepared)
        << prepared.code << ": " << prepared.message;
    std::ofstream(root / "Scripts/ArenaRushGameMode.cs", std::ios::app) << "\n";
    const auto stale = controller.Apply();
    EXPECT_EQ(stale.code, "Project.PackageTransaction.StaleUsageAnalysis");
    EXPECT_TRUE(ProjectMutationRecovery::Scan(root).empty());
}

TEST_F(ProductPackageWorkflowFixture,
       ManagedToolsIgnoreHostilePathAndUnrelatedWorkingDirectory)
{
    ProcessEnvironmentGuard environment;
    const auto unrelated = root.parent_path() / "unrelated-working-directory";
    fs::create_directories(unrelated);
    fs::current_path(unrelated);
    setenv("PATH", "/hostile/path/that/contains/no/tools", 1);

    auto& controller = host.GetPackageWorkflowController();
    const auto opened = controller.OpenOrRefresh();
    ASSERT_EQ(opened.status, PackageWorkflowStatus::Applied)
        << opened.code << ": " << opened.message;
    controller.Select({"com.saga.gameplay.challenge",
        "collectibles.instrumentation"});
    const auto prepared = controller.PrepareSelected(PackageModuleOperation::Enable);
    ASSERT_EQ(prepared.status, PackageWorkflowStatus::Prepared)
        << prepared.code << ": " << prepared.message;
    EXPECT_EQ(controller.Cancel().status, PackageWorkflowStatus::Cancelled);
}
