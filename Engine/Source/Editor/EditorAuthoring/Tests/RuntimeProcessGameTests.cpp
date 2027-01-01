// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeProcessGameTests.cpp
/// @brief Play process tests that run real games: templates, blocks, every
///        sample, Kit players, scene changes and exported games.

#include "SagaEditor/Play/RuntimeProcessController.h"
#include "RuntimeProcessControllerTestsSupport.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"
#include "SagaEditor/Play/PlayPreparationPipeline.h"
#include "SagaEditor/Processes/ToolProcessRunner.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/Standalone/GameExport.h"
#include "SagaEditor/Standalone/ExportedGame.h"
#include "SagaEditor/Standalone/GameExportPreflight.h"
#include "SagaEditor/Standalone/NativeAotCompiler.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>
using namespace RuntimeProcessControllerTestsSupport;


TEST(RuntimeProcessControllerTests, EmptyTemplateProjectPlaysAndStops)
{
    // A new Empty project has a scene and nothing else: no scripts, input map or UI.
    const auto parent = std::filesystem::temp_directory_path() / ("saga-empty-play-stop-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(parent);
    const auto product = std::filesystem::path(SAGA_BUILD_ROOT) / "bin/Saga";
    SagaEditor::EditorDocumentWorkspace workspace(
        std::make_shared<SagaEditor::SagaProjectKitClient>(
            SagaEditor::ResolveEditorToolchain(product).managedRuntime,
            std::chrono::minutes(2)));
    const auto created = workspace.CreateProject(SagaEditor::MakeProjectTemplateRequest(
        SagaEditor::ProjectTemplateId::Empty, parent / "EmptyProject", "Empty Project", product));
    ASSERT_TRUE(created.passed) << (created.diagnostics.empty() ? "" :
        created.diagnostics.front().code + ": " + created.diagnostics.front().message);

    SagaEditor::RuntimeProcessController controller;
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = "empty-play-stop";
    request.runtimeExecutable = RuntimeExecutable();
    request.headless = true;
    request.startupTimeout = std::chrono::seconds(30);
    request.runtimeTimeout = std::chrono::seconds(60);
    ASSERT_TRUE(controller.Start(workspace, request));
    const auto runningDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while ((controller.Snapshot().state == SagaEditor::RuntimePlayState::Preparing ||
            controller.Snapshot().state == SagaEditor::RuntimePlayState::Starting) &&
           std::chrono::steady_clock::now() < runningDeadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ASSERT_EQ(controller.Snapshot().state, SagaEditor::RuntimePlayState::Running)
        << controller.Snapshot().diagnosticCode << ": " << controller.Snapshot().message;

    controller.Stop();
    controller.Shutdown();
    const auto snapshot = controller.Snapshot();
    ASSERT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
        << snapshot.diagnosticCode << ": " << snapshot.message;
    ASSERT_TRUE(snapshot.runtimeResult.has_value());
    EXPECT_TRUE(snapshot.runtimeResult->Successful());
    EXPECT_EQ(snapshot.runtimeResult->shutdownClassification, "GracefulStop");
    workspace.Close();
    std::error_code ignored;
    std::filesystem::remove_all(parent, ignored);
}

/// Creates an Empty project whose cube spins and says "cube turned", built
/// with blocks only: the first creator's path up to pressing Play.
void CreateSpinningCubeGame(SagaEditor::EditorDocumentWorkspace& workspace,
                            const std::filesystem::path& parent)
{
    const auto product = std::filesystem::path(SAGA_BUILD_ROOT) / "bin/Saga";
    const auto created = workspace.CreateProject(SagaEditor::MakeProjectTemplateRequest(
        SagaEditor::ProjectTemplateId::Empty, parent / "BlocksGame", "Blocks Game", product));
    ASSERT_TRUE(created.passed) << (created.diagnostics.empty() ? "" :
        created.diagnostics.front().code + ": " + created.diagnostics.front().message);
    ASSERT_NE(workspace.ActiveScene(), nullptr);

    SagaEditor::UndoRedoStack journal;
    const auto* cubePreset = SagaEditor::FindSceneObjectPreset("cube");
    ASSERT_NE(cubePreset, nullptr);
    SagaEditor::SceneDocumentTransaction edit(*workspace.ActiveScene(), journal);
    const auto cube = edit.CreateEntity("Cube", std::nullopt, cubePreset->componentsJson);
    ASSERT_TRUE(cube.has_value());
    const auto plan = SagaEditor::PlanNewBehavior("Spinner", *cube);
    auto* script = workspace.CreateOrOpenScript(plan.fileName, SagaEditor::NewBehaviorSource(plan.className));
    ASSERT_NE(script, nullptr);
    ASSERT_TRUE(edit.AddComponent(*cube, SagaEditor::NewBehaviorAttachmentJson(plan)));

    SagaEditor::EditorDiagnosticsService diagnostics;
    SagaEditor::SagaScriptLanguageServiceSession language(workspace, diagnostics);
    language.Refresh();
    ASSERT_EQ(language.State(), SagaEditor::LanguageServiceState::Ready) << language.LastDiagnostic();
    SagaEditor::BehaviorBlocksController blocks(language, journal);
    ASSERT_EQ(blocks.Apply(*script, {.kind = "insert", .parentId = "Spinner/OnUpdate",
        .templateId = "motion.spin"}), "");
    ASSERT_EQ(blocks.Apply(*script, {.kind = "insert", .parentId = "Spinner/OnUpdate",
        .templateId = "game.say", .values = {"cube turned"}}), "");
    EXPECT_NE(script->Text().find("Self.Rotate(0, 90 * Time.Delta, 0);"), std::string::npos) << script->Text();
    ASSERT_TRUE(workspace.SaveAll());
}

SagaEditor::EditorDocumentWorkspace MakeProductWorkspace()
{
    const auto product = std::filesystem::path(SAGA_BUILD_ROOT) / "bin/Saga";
    return SagaEditor::EditorDocumentWorkspace(
        std::make_shared<SagaEditor::SagaProjectKitClient>(
            SagaEditor::ResolveEditorToolchain(product).managedRuntime,
            std::chrono::minutes(2)));
}

std::filesystem::path TemporaryParent(const std::string& prefix)
{
    const auto parent = std::filesystem::temp_directory_path() / (prefix +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(parent);
    return parent;
}

TEST(RuntimeProcessControllerTests, CubeBehaviorBuiltWithBlocksRunsInPlay)
{
    // The first-creator path end to end: add a cube, give it a behavior, build
    // the behavior with blocks only, press Play, and see it run.
    const auto parent = TemporaryParent("saga-blocks-play-");
    auto workspace = MakeProductWorkspace();
    CreateSpinningCubeGame(workspace, parent);
    if (HasFatalFailure()) return;

    SagaEditor::RuntimeProcessController controller;
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = "blocks-play";
    request.runtimeExecutable = RuntimeExecutable();
    request.headless = true;
    request.startupTimeout = std::chrono::seconds(60);
    request.runtimeTimeout = std::chrono::seconds(60);
    ASSERT_TRUE(controller.Start(workspace, request));
    const auto runningDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
    while ((controller.Snapshot().state == SagaEditor::RuntimePlayState::Preparing ||
            controller.Snapshot().state == SagaEditor::RuntimePlayState::Starting) &&
           std::chrono::steady_clock::now() < runningDeadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ASSERT_EQ(controller.Snapshot().state, SagaEditor::RuntimePlayState::Running)
        << controller.Snapshot().diagnosticCode << ": " << controller.Snapshot().message;
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    controller.Stop();
    controller.Shutdown();
    const auto snapshot = controller.Snapshot();
    ASSERT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
        << snapshot.diagnosticCode << ": " << snapshot.message;
    ASSERT_TRUE(snapshot.runtimeResult.has_value());
    EXPECT_TRUE(snapshot.runtimeResult->Successful());
    EXPECT_TRUE(snapshot.runtimeResult->runtimeDiagnostics.empty());
    EXPECT_GT(snapshot.runtimeResult->framesExecuted, 1u);

    // What the behavior says lands in the Play log.
    std::string log;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(parent / "BlocksGame"))
        if (entry.is_regular_file() && entry.path().filename() == "SagaRuntime.log")
        {
            std::ifstream input(entry.path(), std::ios::binary);
            log.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        }
    EXPECT_NE(log.find("Spinner started"), std::string::npos) << log;
    EXPECT_NE(log.find("cube turned"), std::string::npos) << log;
    workspace.Close();
    std::error_code ignored;
    std::filesystem::remove_all(parent, ignored);
}

/// Presses Play on the open project the way the editor does, lets the game
/// run for a moment and stops it. The game should have played the whole time.
SagaEditor::RuntimeProcessSnapshot PlayForAMoment(SagaEditor::EditorDocumentWorkspace& workspace,
                                                  const std::string& session)
{
    SagaEditor::RuntimeProcessController controller;
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = session;
    request.runtimeExecutable = RuntimeExecutable();
    request.headless = true;
    request.startupTimeout = std::chrono::seconds(60);
    request.runtimeTimeout = std::chrono::seconds(60);
    EXPECT_TRUE(controller.Start(workspace, request));
    const auto runningDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while ((controller.Snapshot().state == SagaEditor::RuntimePlayState::Preparing ||
            controller.Snapshot().state == SagaEditor::RuntimePlayState::Starting) &&
           std::chrono::steady_clock::now() < runningDeadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(controller.Snapshot().state, SagaEditor::RuntimePlayState::Running)
        << session << ": " << controller.Snapshot().diagnosticCode << ": " << controller.Snapshot().message;
    std::this_thread::sleep_for(std::chrono::seconds(1));
    controller.Stop();
    controller.Shutdown();
    return controller.Snapshot();
}

std::string ListWarnings(const SagaEditor::RuntimeProcessSnapshot& snapshot)
{
    std::string list;
    for (const auto& warning : snapshot.warnings) list += "\n  " + warning.code + ": " + warning.message;
    return list;
}

TEST(RuntimeProcessControllerTests, EverySampleGamePlaysAndStopsWithNothingLeftOut)
{
    // Each sample is pressed Play on as a creator would. A commit that makes
    // one stop, or quietly leaves out a control, a screen or a behavior, fails
    // here and names the sample.
    for (const char* sample : {"StarterArena", "ArenaRush", "CoinRushArena", "RetroRaid"})
    {
        SCOPED_TRACE(sample);
        const auto project = TestSourceRoot() / "Samples" / sample / (std::string(sample) + ".sagaproj");
        auto workspace = MakeProductWorkspace();
        ASSERT_TRUE(workspace.OpenProject(project));
        auto session = std::string("sample-play-") + sample;
        std::transform(session.begin(), session.end(), session.begin(),
            [](const unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
        const auto snapshot = PlayForAMoment(workspace, session);
        EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
            << snapshot.diagnosticCode << ": " << snapshot.message;
        ASSERT_TRUE(snapshot.runtimeResult.has_value());
        EXPECT_TRUE(snapshot.runtimeResult->Successful());
        EXPECT_GT(snapshot.runtimeResult->framesExecuted, 1u);
        EXPECT_TRUE(snapshot.warnings.empty()) << "the sample plays with warnings:" << ListWarnings(snapshot);
        workspace.Close();
    }
}

// Match EditorShell after changes to the project manifest. Play stays verify-only.
void RefreshProjectPackages(SagaEditor::EditorDocumentWorkspace& workspace)
{
    SagaEditor::ProjectReadinessSession readiness;
    SagaEditor::PackageStateCatalog catalog;
    SagaEditor::PackageModuleWorkflow workflow(readiness, catalog);
    SagaEditor::ScriptAnalysisCoordinator analysis;
    SagaEditor::ScriptProjectionSession projection;
    SagaEditor::EditorDiagnosticsService diagnostics;
    SagaEditor::PackageWorkflowController packages(workspace, readiness, catalog,
        workflow, analysis, projection, diagnostics);
    const auto refreshed = packages.OpenOrRefresh();
    ASSERT_EQ(refreshed.status, SagaEditor::PackageWorkflowStatus::Applied)
        << refreshed.code << ": " << refreshed.message;
}

TEST(RuntimeProcessControllerTests, AKitPlayerInANewEmptyProjectPlaysWithItsControls)
{
    // A new Empty project has no controls file. The Kit's player brings the
    // controls it reads, so Play finds every one of them.
    const auto parent = TemporaryParent("saga-kit-player-");
    auto workspace = MakeProductWorkspace();
    const auto product = std::filesystem::path(SAGA_BUILD_ROOT) / "bin/Saga";
    const auto created = workspace.CreateProject(SagaEditor::MakeProjectTemplateRequest(
        SagaEditor::ProjectTemplateId::Empty, parent / "KitPlayer", "Kit Player", product));
    ASSERT_TRUE(created.passed) << (created.diagnostics.empty() ? "" :
        created.diagnostics.front().code + ": " + created.diagnostics.front().message);
    const auto items = SagaEditor::SagaKitItems();
    const auto player = std::find_if(items.begin(), items.end(),
        [](const SagaEditor::KitItem& item) { return item.key == "saga/player"; });
    ASSERT_NE(player, items.end());
    SagaEditor::UndoRedoStack journal;
    const auto placed = SagaEditor::PlaceKitItem(workspace, journal, *player, std::nullopt);
    ASSERT_TRUE(placed.entityId.has_value()) << placed.failure;
    ASSERT_TRUE(workspace.SaveAll());

    ASSERT_NO_FATAL_FAILURE(RefreshProjectPackages(workspace));
    const auto snapshot = PlayForAMoment(workspace, "kit-player-play");
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
        << snapshot.diagnosticCode << ": " << snapshot.message;
    for (const auto& warning : snapshot.warnings)
        EXPECT_NE(warning.code.rfind("Runtime.Input.", 0), 0u) << warning.message;
    workspace.Close();
    std::error_code ignored;
    std::filesystem::remove_all(parent, ignored);
}

std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

/// Adds a cube with a behavior of this source to the open scene.
void AddBehaviorCube(SagaEditor::EditorDocumentWorkspace& workspace, SagaEditor::UndoRedoStack& journal,
                     const std::string& name, const std::string& source)
{
    ASSERT_NE(workspace.ActiveScene(), nullptr);
    SagaEditor::SceneDocumentTransaction edit(*workspace.ActiveScene(), journal);
    const auto cube = edit.CreateEntity(name + " Cube", std::nullopt,
        SagaEditor::FindSceneObjectPreset("cube")->componentsJson);
    ASSERT_TRUE(cube.has_value());
    const auto plan = SagaEditor::PlanNewBehavior(name, *cube);
    ASSERT_NE(workspace.CreateOrOpenScript(plan.fileName, source), nullptr);
    ASSERT_TRUE(edit.AddComponent(*cube, SagaEditor::NewBehaviorAttachmentJson(plan)));
}

TEST(RuntimeProcessControllerTests, BehaviorSwitchesTheGameToAnotherSceneAloneAndInMultiplayer)
{
    // Two scenes: the first asks for one that does not exist, then goes to
    // Level2. The shared score comes along and the old behavior says goodbye.
    const auto parent = TemporaryParent("saga-scenes-");
    auto workspace = MakeProductWorkspace();
    const auto product = std::filesystem::path(SAGA_BUILD_ROOT) / "bin/Saga";
    const auto created = workspace.CreateProject(SagaEditor::MakeProjectTemplateRequest(
        SagaEditor::ProjectTemplateId::Empty, parent / "TwoScenes", "Two Scenes", product));
    ASSERT_TRUE(created.passed);
    ASSERT_NE(workspace.ActiveScene(), nullptr);
    const std::string first(workspace.ActiveScene()->SceneId());
    SagaEditor::UndoRedoStack journal;
    AddBehaviorCube(workspace, journal, "Opener", R"(using SagaEngine.Scripting;

public sealed class Opener : SagaBehavior
{
    public override void OnStart()
    {
        Shared.Set("score", 7);
        if (!World.LoadScene("Level9")) Log.Info("no Level9");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (After(0.5f)) World.LoadScene("Level2");
    }

    public override void OnDestroy() => Log.Info("opener left");
}
)");
    if (HasFatalFailure()) return;
    const auto second = workspace.CreateScene("Level2", SagaEditor::SceneDimension::ThreeD);
    ASSERT_NE(second.scene, nullptr) << second.problem;
    const std::string secondId(second.scene->SceneId());
    AddBehaviorCube(workspace, journal, "Arrival", R"(using SagaEngine.Scripting;

public sealed class Arrival : SagaBehavior
{
    public override void OnStart() => Log.Info("arrived with " + Shared.Get("score"));

    public override void OnUpdate(float deltaTime)
    {
        if (After(0.2f)) Log.Info("level 2 runs");
    }
}
)");
    if (HasFatalFailure()) return;
    ASSERT_TRUE(workspace.SaveAll());
    ASSERT_TRUE(workspace.SetActiveScene(first));

    // EditorShell refreshes the packages when a new scene changes the project
    // manifest. Play itself only verifies the selected generation.
    const auto lockPath = parent / "TwoScenes" / "SagaPackage.lock";
    ASSERT_NO_FATAL_FAILURE(RefreshProjectPackages(workspace));
    const auto selectedLock = ReadText(lockPath);
    ASSERT_FALSE(selectedLock.empty());

    SagaEditor::RuntimeProcessController controller;
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = "two-scenes";
    request.runtimeExecutable = RuntimeExecutable();
    request.headless = true;
    request.startupTimeout = std::chrono::seconds(60);
    request.runtimeTimeout = std::chrono::seconds(60);
    ASSERT_TRUE(controller.Start(workspace, request));
    ASSERT_TRUE(WaitForState(controller, SagaEditor::RuntimePlayState::Running, std::chrono::seconds(90)))
        << controller.Snapshot().diagnosticCode << ": " << controller.Snapshot().message;
    const auto findFile = [&](std::string_view name)
    {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(parent / "TwoScenes"))
            if (entry.is_regular_file() && entry.path().filename() == name) return entry.path();
        return std::filesystem::path{};
    };
    const auto waitForText = [](const std::filesystem::path& path, std::string_view text)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (ReadText(path).find(text) == std::string::npos &&
               std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return ReadText(path);
    };
    // Play keeps what the game printed in SagaRuntime.log once the game has
    // stopped. Level 2 starts after half a second of play and speaks 0.2 s
    // later; give it several times that before stopping.
    std::this_thread::sleep_for(std::chrono::seconds(3));
    controller.Stop();
    controller.Shutdown();
    const auto snapshot = controller.Snapshot();
    const auto runtimeLog = findFile("SagaRuntime.log");
    ASSERT_FALSE(runtimeLog.empty());
    const auto log = ReadText(runtimeLog);
    ASSERT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
        << snapshot.diagnosticCode << ": " << snapshot.message << "\n" << log;
    ASSERT_TRUE(snapshot.runtimeResult.has_value());
    EXPECT_TRUE(snapshot.runtimeResult->Successful());
    EXPECT_EQ(snapshot.runtimeResult->shutdownClassification, "GracefulStop");
    EXPECT_NE(log.find("World.LoadScene(\"Level9\")"), std::string::npos) << log;
    EXPECT_NE(log.find("no Level9"), std::string::npos) << log;
    const auto left = log.find("opener left");
    const auto arrived = log.find("arrived with 7");
    ASSERT_NE(left, std::string::npos) << log;
    ASSERT_NE(arrived, std::string::npos) << log;
    EXPECT_LT(left, arrived) << log;
    EXPECT_NE(log.find("level 2 runs"), std::string::npos) << log;
    const auto result = ReadText(snapshot.resultPath);
    EXPECT_NE(result.find("\"" + secondId + "\""), std::string::npos) << result;

    // The same launch as a match: the server goes to Level2 and the player follows.
    const auto envelope = findFile("local-launch-envelope-v1.json");
    ASSERT_FALSE(envelope.empty());
    const auto stop = envelope.parent_path().parent_path() / "stop-request-v1.json";
    ASSERT_TRUE(std::filesystem::remove(stop)) << stop;
    const auto run = [&](const std::string& arguments, const std::filesystem::path& output)
    {
#ifdef _WIN32
        const std::string outer = "\"";
#else
        const std::string outer;
#endif
        const auto command = outer + "\"" + RuntimeExecutable().string() +
            "\" --headless --play-envelope \"" + envelope.string() + "\" " + arguments +
            " > \"" + output.string() + "\" 2>&1" + outer;
        return std::system(command.c_str());
    };
    const auto serverLog = parent / "server.log", playerLog = parent / "player.log";
    int serverCode = -1, playerCode = -1;
    std::thread server([&]
    { serverCode = run("--net-server 27991 --net-output-tag server", serverLog); });
    std::thread player([&]
    { playerCode = run("--net-join 127.0.0.1:27991 --player-name Ada --net-output-tag player-1", playerLog); });
    const auto playerText = waitForText(playerLog, "Now playing " + secondId);
    const auto serverText = waitForText(serverLog, "level 2 runs");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    std::ofstream(stop) << "{}\n";
    server.join();
    player.join();
    EXPECT_NE(playerText.find("Now playing " + secondId), std::string::npos) << playerText;
    EXPECT_NE(serverText.find("level 2 runs"), std::string::npos) << serverText;
    EXPECT_EQ(serverCode, 0) << ReadText(serverLog);
    EXPECT_EQ(playerCode, 0) << ReadText(playerLog);
    EXPECT_EQ(ReadText(lockPath), selectedLock) << "Play must leave the selected package lock intact";

    workspace.Close();
    std::error_code ignored;
    std::filesystem::remove_all(parent, ignored);
}

TEST(RuntimeProcessControllerTests, ExportedGameRunsAfterItsFolderIsMoved)
{
    // Export Game: one request from the open project, a folder that runs on
    // its own, still runs after it is moved, and says what the behavior says.
    const auto parent = TemporaryParent("saga-export-");
    auto workspace = MakeProductWorkspace();
    CreateSpinningCubeGame(workspace, parent);
    if (HasFatalFailure()) return;

    // A short exports root, like the real one in the user's home folder:
    // the build stages whole projects under it.
    const auto exports = std::filesystem::temp_directory_path() / ("sx" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000));
    auto plan = SagaEditor::PlanGameExport(workspace,
        std::filesystem::path(SAGA_BUILD_ROOT) / "bin" / SagaEditor::StandaloneRuntimeFileName(),
        SagaEditor::DiscoverScriptAnalysisToolchain(), exports);
    ASSERT_TRUE(plan.request.has_value()) << (plan.diagnostics.empty() ? "" :
        plan.diagnostics.front().code + ": " + plan.diagnostics.front().message);
    EXPECT_TRUE(plan.request->packContent);
    EXPECT_EQ(plan.request->outputDirectory, exports / "Blocks Game");
    EXPECT_EQ(plan.request->identity.title, "Blocks Game");
#ifdef _WIN32
    EXPECT_EQ(plan.request->launcherName, "Blocks Game");
#endif
    EXPECT_TRUE(plan.createZip);
    const auto projectRoot = plan.request->source.projectRoot;
    SagaEditor::GameExportSettings settings;
    ASSERT_TRUE(SagaEditor::ReadGameExportSettings(projectRoot, "Blocks Game", settings).empty());
    settings.options = {"Shared Game", "Start Here", false, "Disabled"};
    settings.options.identity.title = "Spinning Cube";
    settings.exportsRoot = exports;
    settings.options.mode = SagaEditor::GameExportMode::Development;
    settings.options.developmentZip = true;
    settings.options.distribution = SagaEditor::GameDistribution::DedicatedServer;
    settings.options.server = {27022, 11, 200, true};
    ASSERT_TRUE(SagaEditor::SaveGameExportSettings(projectRoot, settings).empty());
    plan = SagaEditor::PlanGameExport(workspace,
        std::filesystem::path(SAGA_BUILD_ROOT) / "bin" / SagaEditor::StandaloneRuntimeFileName(),
        SagaEditor::DiscoverScriptAnalysisToolchain(), exports);
    ASSERT_TRUE(plan.request.has_value());
    EXPECT_FALSE(plan.request->packContent);
    EXPECT_EQ(plan.request->exportMode, SagaEditor::GameExportMode::Development);
    EXPECT_EQ(plan.request->outputDirectory, exports / "Shared Game (Server) (Dev)");
    EXPECT_EQ(plan.request->distribution, SagaEditor::GameDistribution::DedicatedServer);
    EXPECT_EQ(plan.request->server.port, 27022);
    EXPECT_EQ(plan.request->server.maxPlayers, 11);
    EXPECT_EQ(plan.request->launcherName, "Start Here");
    EXPECT_EQ(plan.request->consoleMode, "Always");
    EXPECT_TRUE(plan.createZip);
    settings.options.mode = SagaEditor::GameExportMode::Release;
    settings.options.distribution = SagaEditor::GameDistribution::GameOnly;
    ASSERT_TRUE(SagaEditor::SaveGameExportSettings(projectRoot, settings).empty());
    plan = SagaEditor::PlanGameExport(workspace,
        std::filesystem::path(SAGA_BUILD_ROOT) / "bin" / SagaEditor::StandaloneRuntimeFileName(),
        SagaEditor::DiscoverScriptAnalysisToolchain(), exports);
    ASSERT_TRUE(plan.request.has_value());
    EXPECT_FALSE(plan.createZip);
    EXPECT_EQ(plan.request->outputDirectory, exports / "Shared Game");
    EXPECT_EQ(plan.request->profileHash, settings.profileRevision);
    EXPECT_EQ(plan.request->launcherName, "Start Here");
    EXPECT_EQ(plan.request->consoleMode, "Disabled");
    EXPECT_EQ(plan.request->identity.title, "Spinning Cube");
    const auto inspection = SagaEditor::InspectGameExport(
        {projectRoot, plan.request->source.projectPath, plan.request->runtimeExecutable, plan.request->toolchain},
        settings);
    for (const auto& check : inspection.checks)
        EXPECT_NE(check.severity, SagaEditor::GameExportSeverity::Error) << check.label << " " << check.message;
    ASSERT_TRUE(inspection.CanExport());
    EXPECT_FALSE(std::filesystem::exists(plan.request->outputDirectory));
    const auto result = SagaEditor::StandaloneBuildCoordinator{}.Build(*plan.request);
    ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" :
        result.diagnostics.front().code + ": " + result.diagnostics.front().message +
        " " + result.diagnostics.front().path.string());
    workspace.Close();

    // First use the editor's real launch path. A later direct launch
    // from a moved folder must still work without inheriting this Stop.
    const auto receipt = SagaEditor::ExportedGame::From(result, {});
    SagaEditor::ExportRunControl control;
    SagaEditor::ExportRunOptions preview;
    preview.headless = true;
    const auto trial = SagaEditor::RunExportedGame(receipt, preview, control,
        [&](SagaEditor::ToolProcessRequest process)
        {
            const auto started = std::chrono::steady_clock::now();
            process.onPoll = [&, poll = process.onPoll]
            {
                poll();
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started).count();
                const auto ready = control.readyMs.load();
                if (ready >= 0 && elapsed >= ready + 500) control.stop = true;
            };
            return SagaEditor::ToolProcessRunner{}.Run(process);
        });
    EXPECT_TRUE(trial.succeeded) << trial.issue;
    EXPECT_TRUE(trial.stopped);
    EXPECT_GT(trial.frames, 0U);
    EXPECT_GE(control.readyMs.load(), 0);
    if (!trial.reports.empty())
    {
        EXPECT_TRUE(std::filesystem::is_regular_file(trial.reports / "ready.json"));
        EXPECT_TRUE(std::filesystem::is_regular_file(trial.reports / "result.json"));
        std::error_code cleanup;
        std::filesystem::remove_all(trial.reports, cleanup);
    }

    const auto moved = exports / "Shared Copy";
    std::filesystem::create_directories(moved.parent_path());
    std::filesystem::rename(result.outputDirectory, moved);
    const auto launcher = moved / SagaEditor::GameLauncherFile("Start Here");
    ASSERT_TRUE(std::filesystem::is_regular_file(launcher));
    const auto data = SagaEditor::StandaloneDataDirectory(moved);
    ASSERT_TRUE(std::filesystem::is_regular_file(data / "Project/Content.pak"));
    const auto runtime = data / "bin" / SagaEditor::StandaloneRuntimeFileName();
    ASSERT_TRUE(std::filesystem::is_regular_file(runtime));
#ifdef _WIN32
    // On Windows the game's C# ships as machine code, with no IL and no .NET.
    EXPECT_TRUE(result.nativeGameCode) << result.nativeGameCodeNotice;
#endif
    if (result.nativeGameCode)
    {
        EXPECT_FALSE(std::filesystem::exists(data / "runtime"));
        bool nativeLibrary = false;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(data / "Project"))
        {
            const auto name = entry.path().filename().string();
            nativeLibrary = nativeLibrary || name == SagaEditor::NativeGameCodeFileName();
            EXPECT_FALSE(name.ends_with(".scripts.dll")) << entry.path();
            EXPECT_NE(name, "SagaScript.RuntimeBridge.dll") << entry.path();
        }
        EXPECT_TRUE(nativeLibrary);
    }
    else
        ASSERT_TRUE(std::filesystem::is_directory(data / "runtime/dotnet"));
    // The C# the creator wrote stays home, and so do the editor files that
    // describe it line by line: the game runs from the compiled DLL.
    for (const auto& entry : std::filesystem::recursive_directory_iterator(moved))
    {
        const auto extension = entry.path().extension();
        const auto name = entry.path().filename().string();
        EXPECT_NE(extension, ".cs") << entry.path();
        EXPECT_NE(extension, ".sagaproj") << entry.path();
        EXPECT_NE(extension, ".sagascene") << entry.path();
        EXPECT_NE(extension, ".pdb") << entry.path();
        EXPECT_FALSE(name.starts_with("source_map")) << entry.path();
        EXPECT_FALSE(name.starts_with("block_projection")) << entry.path();
    }

    std::filesystem::path envelope;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(data / "Project"))
        if (entry.path().filename() == "local-launch-envelope-v1.json") envelope = entry.path();
    ASSERT_FALSE(envelope.empty());
    std::ifstream envelopeInput(envelope, std::ios::binary);
    const std::string envelopeText{std::istreambuf_iterator<char>(envelopeInput), {}};
    EXPECT_EQ(envelopeText.find(exports.filename().string()), std::string::npos)
        << "The exported envelope must not name the folder it was built in.\n" << envelopeText;
    std::ifstream launcherInput(launcher, std::ios::binary);
    const std::string launcherText{std::istreambuf_iterator<char>(launcherInput), {}};
#ifdef _WIN32
    EXPECT_TRUE(launcherText.starts_with("MZ"));
#else
    EXPECT_NE(launcherText.find(
        std::filesystem::relative(envelope, moved).filename().string()), std::string::npos);
#endif

    const auto playRoot = envelope.parent_path().parent_path();
    EXPECT_FALSE(std::filesystem::exists(playRoot / "startup-ready-v1.json"));
    EXPECT_FALSE(std::filesystem::exists(playRoot / "stop-request-v1.json"));
    // A GUI launcher started by cmd.exe may lose redirected handles.
    // Pass real stdout/stderr pipes and supervise the entire process tree.
    SagaEditor::ToolProcessRequest launch;
    launch.executable = launcher;
    launch.workingDirectory = parent;
    launch.arguments = {"--headless"};
#ifdef _WIN32
    launch.arguments.push_back("--console");
#endif
    launch.superviseLauncher = true;
    launch.timeout = std::chrono::seconds(65);
    std::optional<std::chrono::steady_clock::time_point> ready;
    bool stopSent = false;
    launch.onPoll = [&]
    {
        if (stopSent) return;
        const auto now = std::chrono::steady_clock::now();
        if (!ready && std::filesystem::is_regular_file(playRoot / "startup-ready-v1.json"))
            ready = now;
        if (ready && now - *ready >= std::chrono::milliseconds(500))
        {
            std::ofstream stop(playRoot / "stop-request-v1.json");
            stop << "{}\n";
            stop.close();
            stopSent = stop.good();
        }
    };
    const auto played = SagaEditor::ToolProcessRunner{}.Run(launch);
    ASSERT_TRUE(played.Succeeded()) << played.diagnosticMessage << "\n" << played.standardError;
    ASSERT_TRUE(ready.has_value());
    EXPECT_TRUE(stopSent);
    ASSERT_TRUE(std::filesystem::exists(playRoot / "startup-ready-v1.json"));
    EXPECT_NE(played.standardOutput.find("Spinner started"), std::string::npos) << played.standardOutput;
    EXPECT_NE(played.standardOutput.find("cube turned"), std::string::npos) << played.standardOutput;
    std::error_code ignored;
    std::filesystem::remove_all(parent, ignored);
    std::filesystem::remove_all(exports, ignored);
}
