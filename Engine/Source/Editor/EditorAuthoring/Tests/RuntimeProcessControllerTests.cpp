// SPDX-License-Identifier: MPL-2.0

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


TEST(StarterArenaPlayStopIntegrationTests,
     SeparateRuntimeLoadsArtifactsAndReturnsClosedOpenClosedResult)
{
    std::error_code cleanupError;
    std::filesystem::remove_all(StarterArenaProject().parent_path() /
        "Build/Editor/Play/controller-headless-smoke", cleanupError);
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = "controller-headless-smoke";
    request.runtimeExecutable = RuntimeExecutable();
    request.headless = true;
    request.smokeInteractions = true;
    request.startupTimeout = std::chrono::seconds(30);
    request.runtimeTimeout = std::chrono::seconds(60);
    ASSERT_TRUE(controller.Start(workspace, request));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!Terminal(controller.Snapshot().state) &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    const auto snapshot = controller.Snapshot();
    controller.Shutdown();
    ASSERT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
        << snapshot.diagnosticCode << ": " << snapshot.message;
    ASSERT_TRUE(std::filesystem::is_regular_file(snapshot.resultPath));
    ASSERT_TRUE(snapshot.runtimeResult.has_value());
    EXPECT_TRUE(snapshot.runtimeResult->Successful());
    ASSERT_TRUE(std::filesystem::is_regular_file(snapshot.startupReadyPath));
    std::ifstream readyInput(snapshot.startupReadyPath, std::ios::binary);
    const std::string readyBytes{std::istreambuf_iterator<char>(readyInput),
                                 std::istreambuf_iterator<char>()};
    EXPECT_TRUE(SagaRuntime::Play::ParseRuntimeStartupReadyV1(
        readyBytes, request.playSessionId,
        snapshot.runtimeResult->canonicalLaunchManifestHash).Valid());
    std::ifstream input(snapshot.resultPath, std::ios::binary);
    const auto result = nlohmann::json::parse(input);
    EXPECT_EQ(result.value("status", std::string{}), "Succeeded");
    EXPECT_EQ(result.value("interactionActionCount", 0), 2);
    EXPECT_EQ(result["observedState"].value("transition", std::string{}),
              "ClosedOpenClosed");
    EXPECT_FALSE(std::filesystem::exists(snapshot.resultPath.parent_path() /
        "RuntimeScriptPackage/Manifests/script_artifacts.json"));
    EXPECT_FALSE(std::filesystem::exists(snapshot.resultPath.parent_path() /
        "RuntimeScriptPackage/Manifests/script_capabilities.json"));
}

TEST(StarterArenaPlayStopIntegrationTests,
     SeparateRuntimeDoesNotRequireProjectionArtifacts)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("saga-projection-independent-play-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    CopyProjectTree(StarterArenaProject().parent_path(), root, {"Build/Editor", ".saga"});
    std::error_code cleanupError;
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(root / "StarterArena.sagaproj"));
    const auto prepared = SagaEditor::PlayPreparationPipeline{}.Prepare(workspace,
        {"projection-independent-play", RuntimeExecutable(), {}, {}, {}});
    ASSERT_TRUE(prepared.passed) << (prepared.diagnostics.empty() ? "" :
        prepared.diagnostics.front().code + ": " + prepared.diagnostics.front().message);

    std::size_t removed = 0;
    const auto artifacts = root / "Build/Editor/Scripting/Artifacts";
    for (const auto& entry : std::filesystem::recursive_directory_iterator(artifacts))
        if (entry.is_regular_file() &&
            entry.path().filename().string().starts_with("block_projection_v"))
        {
            std::filesystem::remove(entry.path());
            ++removed;
        }
    ASSERT_GT(removed, 0U);

    SagaEditor::ToolProcessRequest request;
    request.executable = RuntimeExecutable();
    request.arguments = {"--play-envelope", prepared.localEnvelopePath.string(),
        "--headless", "--smoke-interactions"};
    request.workingDirectory = root;
    request.timeout = std::chrono::seconds(60);
    const auto process = SagaEditor::ToolProcessRunner{}.Run(request);
    EXPECT_TRUE(process.Succeeded()) << process.diagnosticCode << ": "
        << process.diagnosticMessage << "\n" << process.standardError;
    ASSERT_TRUE(std::filesystem::is_regular_file(prepared.resultPath));
    std::ifstream resultInput(prepared.resultPath, std::ios::binary);
    const auto result = nlohmann::json::parse(resultInput);
    EXPECT_EQ(result.value("status", std::string{}), "Succeeded");
    EXPECT_EQ(result.value("interactionActionCount", 0), 2);
    std::filesystem::remove_all(root, cleanupError);
}

TEST(RuntimeProcessControllerTests,
     ArenaRushAuthoredConfigurationDrivesRealHeadlessGameplay)
{
    const auto parent = std::filesystem::temp_directory_path() /
        ("saga-arena-rush-config-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(parent);
    const auto run = [&](std::string_view label,
                         const std::map<std::string, nlohmann::json>& values,
                         std::optional<int> coreScore = std::nullopt,
                         std::optional<double> respawnSeconds = std::nullopt)
    {
        const auto root = parent / label;
        CopyProjectTree(ArenaRushProject().parent_path(), root, {"Build/Editor"});
        const auto scenePath = root / "Scenes/ArenaRush.sagascene";
        std::ifstream sceneInput(scenePath, std::ios::binary);
        auto scene = nlohmann::json::parse(sceneInput);
        bool configured = false;
        for (auto& entity : scene["entities"])
            for (auto& component : entity["components"])
                if (component.value("type", std::string{}) ==
                        "BehaviorAttachment" &&
                    component.value("behaviorModuleId", std::string{}) ==
                        "behavior://arena-rush/game-mode")
                {
                    for (const auto& [key, value] : values)
                        component["instanceConfiguration"][key] = value;
                    configured = true;
                }
        EXPECT_TRUE(configured);
        std::ofstream(scenePath, std::ios::binary | std::ios::trunc)
            << scene.dump(2) << '\n';

        const auto scriptPath = root / "Scripts/ArenaRushGameMode.cs";
        std::ifstream scriptInput(scriptPath, std::ios::binary);
        std::string script((std::istreambuf_iterator<char>(scriptInput)), {});
        const auto replaceInitializer = [&](std::string_view oldText,
                                            std::string newText)
        {
            const auto offset = script.find(oldText);
            EXPECT_NE(offset, std::string::npos);
            if (offset != std::string::npos)
                script.replace(offset, oldText.size(), std::move(newText));
        };
        if (coreScore)
            replaceInitializer("EnergyCoreScore = 10",
                "EnergyCoreScore = " + std::to_string(*coreScore));
        if (respawnSeconds)
            replaceInitializer("EnergyCoreRespawnSeconds = 2.0",
                "EnergyCoreRespawnSeconds = " +
                    std::to_string(*respawnSeconds));
        std::ofstream(scriptPath, std::ios::binary | std::ios::trunc)
            << script;

        SagaEditor::EditorDocumentWorkspace workspace;
        EXPECT_TRUE(workspace.OpenProject(root / "ArenaRush.sagaproj"));
        const auto session = "authored-config-" + std::string(label);
        const auto prepared = SagaEditor::PlayPreparationPipeline{}.Prepare(
            workspace, {session, RuntimeExecutable(), {}, {}, {}});
        EXPECT_TRUE(prepared.passed) <<
            (prepared.diagnostics.empty() ? std::string{} :
                prepared.diagnostics.front().code + ": " +
                prepared.diagnostics.front().message);
        if (!prepared.passed) return nlohmann::json{};

        SagaEditor::ToolProcessRequest request;
        request.executable = RuntimeExecutable();
        request.arguments = {"--play-envelope",
            prepared.localEnvelopePath.string(), "--headless",
            "--smoke-interactions"};
        request.workingDirectory = root;
        request.timeout = std::chrono::seconds(60);
        const auto process = SagaEditor::ToolProcessRunner{}.Run(request);
        EXPECT_TRUE(process.Succeeded()) << process.diagnosticCode << ": "
            << process.diagnosticMessage << '\n' << process.standardError;
        if (!std::filesystem::is_regular_file(prepared.resultPath))
            return nlohmann::json{};
        std::ifstream resultInput(prepared.resultPath, std::ios::binary);
        return nlohmann::json::parse(resultInput);
    };

    const auto singleCollect = run("single-collect",
        {{"targetProgress", 20}}, 20);
    ASSERT_FALSE(singleCollect.empty());
    ASSERT_EQ(singleCollect.value("status", std::string{}), "Succeeded")
        << singleCollect.dump(2);
    EXPECT_EQ(singleCollect["observedState"].value(
        "transition", std::string{}), "ChallengeAccepted");
    EXPECT_EQ(singleCollect["observedState"]["collectibleLifecycle"].value(
        "mode", std::string{}), "SingleCollectWin");
    EXPECT_EQ(singleCollect["observedState"]["collectibleLifecycle"].value(
        "score", -1), 20);

    const auto timeout = run("timeout", {{"challengeDurationSeconds", 1}});
    ASSERT_FALSE(timeout.empty());
    ASSERT_EQ(timeout.value("status", std::string{}), "Succeeded")
        << timeout.dump(2);
    EXPECT_EQ(timeout["observedState"].value(
        "transition", std::string{}),
        "ChallengeTimeoutConfigurationAccepted");
    EXPECT_EQ(timeout["observedState"]["challengePhases"][2], "Timeout");

    const auto respawn = run("respawn", {}, std::nullopt, 0.5);
    ASSERT_FALSE(respawn.empty());
    ASSERT_EQ(respawn.value("status", std::string{}), "Succeeded")
        << respawn.dump(2);
    const auto& lifecycle =
        respawn["observedState"]["collectibleLifecycle"];
    EXPECT_GE(lifecycle.value("respawnTicks", -1), 29);
    EXPECT_LE(lifecycle.value("respawnTicks", -1), 31);
    EXPECT_EQ(lifecycle.value("pendingAfterCollect", -1), 5);
    EXPECT_EQ(lifecycle.value("pendingAfterRespawn", -1), 0);
    EXPECT_EQ(lifecycle.value("activeAfterRespawn", -1), 5);

    std::error_code ignored;
    std::filesystem::remove_all(parent, ignored);
}

TEST(StarterArenaGraphicalRuntimeIntegrationTests,
     NamedFramesBindHudSemanticsAcrossCanonicalInputVariants)
{
    if (!std::getenv("SAGA_REQUIRE_REAL_RUNTIME_RENDER"))
        GTEST_SKIP() << "Set SAGA_REQUIRE_REAL_RUNTIME_RENDER=1 on a graphics-capable desktop.";
    const auto* retainedRoot = std::getenv("SAGA_GRAPHICAL_EVIDENCE_ROOT");
    const bool retainEvidence = retainedRoot && *retainedRoot;
    const auto root = retainEvidence
        ? std::filesystem::path(retainedRoot)
        : std::filesystem::temp_directory_path() /
            ("saga-named-graphical-proof-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code cleanupError;
    std::filesystem::remove_all(root, cleanupError);
    std::filesystem::create_directories(root);
    const auto run = [&](const std::string& label) -> nlohmann::json
    {
        const auto projectRoot = root / ("variant-" + label);
        CopyProjectTree(StarterArenaProject().parent_path(), projectRoot,
            {"Build/Editor", ".saga"});
        if (label == "F")
        {
            const auto inputPath = projectRoot / "Input/Input.saga.json";
            std::ifstream input(inputPath, std::ios::binary);
            auto source = nlohmann::json::parse(input);
            source["actions"][0]["bindings"][0]["control"] = "F";
            source["actions"][0]["bindings"][0]["displayName"] = "Keyboard F";
            std::ofstream output(inputPath, std::ios::binary | std::ios::trunc);
            output << source.dump(2) << '\n';
        }
        if (label == "Style")
        {
            const auto stylePath =
                projectRoot / "Content/UI/HUD/interaction-prompt.rcss";
            std::ifstream input(stylePath, std::ios::binary);
            std::string source{std::istreambuf_iterator<char>(input),
                               std::istreambuf_iterator<char>()};
            const auto original = std::string{"rgba(12, 18, 28, 210)"};
            const auto replacement = std::string{"rgba(220, 20, 20, 255)"};
            const auto position = source.find(original);
            if (position == std::string::npos)
            {
                ADD_FAILURE() << "StarterArena stylesheet authority token is missing.";
                return {};
            }
            source.replace(position, original.size(), replacement);
            std::ofstream output(stylePath, std::ios::binary | std::ios::trunc);
            output << source;
        }
        SagaEditor::EditorDocumentWorkspace workspace;
        if (!workspace.OpenProject(projectRoot / "StarterArena.sagaproj"))
        {
            ADD_FAILURE() << "Could not open graphical variant " << label;
            return {};
        }
        auto sessionLabel = label;
        std::transform(sessionLabel.begin(), sessionLabel.end(), sessionLabel.begin(),
            [](const unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
        const auto session = "named-graphical-" + sessionLabel;
        const auto prepared = SagaEditor::PlayPreparationPipeline{}.Prepare(workspace,
            {session, RuntimeExecutable(), {}, {}, {}});
        if (!prepared.passed)
        {
            ADD_FAILURE() << "Could not prepare graphical variant " << label << " at " <<
                projectRoot << ": " <<
                (prepared.diagnostics.empty() ? std::string{} :
                    prepared.diagnostics.front().code + ": " +
                    prepared.diagnostics.front().message) << "\n" <<
                prepared.scriptAnalysis.packageProcess.diagnosticCode << ": " <<
                prepared.scriptAnalysis.packageProcess.diagnosticMessage << "\n" <<
                prepared.scriptAnalysis.packageProcess.standardOutput << "\n" <<
                prepared.scriptAnalysis.packageProcess.standardError;
            return {};
        }
        SagaEditor::ToolProcessRequest processRequest;
        processRequest.executable = RuntimeExecutable();
        processRequest.arguments = {"--play-envelope", prepared.localEnvelopePath.string(),
                                    "--smoke-interactions"};
        processRequest.workingDirectory = projectRoot;
        processRequest.timeout = std::chrono::seconds(60);
        const auto process = SagaEditor::ToolProcessRunner{}.Run(processRequest);
        if (!process.Succeeded())
        {
            std::string resultBytes;
            std::ifstream resultInput(prepared.resultPath, std::ios::binary);
            if (resultInput)
                resultBytes.assign(std::istreambuf_iterator<char>(resultInput),
                                   std::istreambuf_iterator<char>());
            ADD_FAILURE() << projectRoot << " exit=" << process.exitCode << " " <<
                process.diagnosticCode << ": " << process.diagnosticMessage << "\n" <<
                process.standardOutput << "\n" << process.standardError << "\n" << resultBytes;
            return {};
        }
        std::ifstream resultInput(prepared.resultPath, std::ios::binary);
        return nlohmann::json::parse(resultInput);
    };

    const auto eResult = run("E");
    const auto fResult = run("F");
    const auto styleResult = run("Style");
    ASSERT_FALSE(eResult.empty());
    ASSERT_FALSE(fResult.empty());
    ASSERT_FALSE(styleResult.empty());
    EXPECT_EQ(eResult.value("status", std::string{}), "Succeeded");
    EXPECT_EQ(fResult.value("status", std::string{}), "Succeeded");
    EXPECT_EQ(styleResult.value("status", std::string{}), "Succeeded");
    EXPECT_EQ(eResult["observedState"].value("transition", std::string{}),
              "ClosedOpenClosed");
    EXPECT_EQ(fResult["observedState"].value("transition", std::string{}),
              "ClosedOpenClosed");

    const auto captures = [&](const nlohmann::json& result)
    {
        std::map<std::string, nlohmann::json> byName;
        std::set<std::uint64_t> frames;
        for (const auto& capture : result["observedState"]["evidenceCaptures"])
        {
            const auto name = capture.value("name", std::string{});
            EXPECT_FALSE(name.empty());
            EXPECT_TRUE(byName.emplace(name, capture).second) << name;
            if (name != "world-baseline")
            {
                EXPECT_TRUE(frames.insert(capture.value("frameIndex", 0ULL)).second) << name;
            }
            EXPECT_EQ(capture.value("sessionId", std::string{}),
                      result.value("playSessionId", std::string{}));
            EXPECT_EQ(capture.value("canonicalLaunchHash", std::string{}),
                      result.value("canonicalLaunchManifestHash", std::string{}));
            EXPECT_FALSE(capture.value("sha256", std::string{}).empty());
            EXPECT_TRUE(std::filesystem::is_regular_file(
                capture.value("filePath", std::string{})));
            EXPECT_EQ(capture.value("preOverlayFrameIndex", ~0ULL),
                      capture.value("frameIndex", 0ULL));
            EXPECT_TRUE(std::filesystem::is_regular_file(
                capture.value("preOverlayPath", std::string{})));
            EXPECT_FALSE(capture.value("preOverlaySha256", std::string{}).empty());
            EXPECT_GT(capture.value("pixelRatio", 0.0), 0.0);
            const auto& region = capture["hudRegion"];
            EXPECT_LE(region.value("x", 0U) + region.value("width", 0U),
                      capture.value("width", 0U));
            EXPECT_LE(region.value("y", 0U) + region.value("height", 0U),
                      capture.value("height", 0U));
        }
        return byName;
    };
    const auto eCaptures = captures(eResult);
    const auto fCaptures = captures(fResult);
    const auto styleCaptures = captures(styleResult);
    for (const auto* name : {"world-baseline", "e-open", "e-close",
                             "e-reopened", "e-resized"})
        EXPECT_TRUE(eCaptures.contains(name)) << name;
    for (const auto* name : {"world-baseline", "f-open", "f-close"})
        EXPECT_TRUE(fCaptures.contains(name)) << name;

    const auto assertSemantic = [](const nlohmann::json& capture,
        const char* binding, const char* prompt, const bool state)
    {
        EXPECT_EQ(capture.value("promptBindingLabel", std::string{}), binding);
        EXPECT_EQ(capture.value("promptSemanticLabel", std::string{}), prompt);
        EXPECT_EQ(capture.value("doorState", !state), state);
        EXPECT_GE(capture.value("baselineDifferencePixelCount", 0ULL), 32U);
        EXPECT_GE(capture.value("baselineRgbAbsoluteDifference", 0ULL), 2048U);
    };
    ASSERT_TRUE(eCaptures.contains("e-open") && eCaptures.contains("e-close") &&
                eCaptures.contains("e-resized") && fCaptures.contains("f-open"));
    assertSemantic(eCaptures.at("e-open"), "E", "[E] Open Door", false);
    assertSemantic(eCaptures.at("e-close"), "E", "[E] Close Door", true);
    assertSemantic(eCaptures.at("e-resized"), "E", "[E] Open Door", false);
    assertSemantic(fCaptures.at("f-open"), "F", "[F] Open Door", false);
    EXPECT_GE(eCaptures.at("e-close").value(
        "priorSemanticDifferencePixelCount", 0ULL), 16U);
    EXPECT_GE(eCaptures.at("e-close").value(
        "priorSemanticRgbAbsoluteDifference", 0ULL), 1024U);
    EXPECT_EQ(eCaptures.at("world-baseline").value("filePath", std::string{}),
              eCaptures.at("e-open").value("preOverlayPath", std::string{}));
    EXPECT_EQ(eCaptures.at("world-baseline").value("frameIndex", ~0ULL),
              eCaptures.at("e-open").value("frameIndex", 0ULL));
    EXPECT_NE(eCaptures.at("e-resized").value("width", 0U),
              eCaptures.at("world-baseline").value("width", 0U));

    const auto& eOpen = eCaptures.at("e-open");
    const auto& fOpen = fCaptures.at("f-open");
    ASSERT_TRUE(styleCaptures.contains("e-open"));
    const auto& styleOpen = styleCaptures.at("e-open");
    EXPECT_NE(eOpen.value("canonicalLaunchHash", std::string{}),
              fOpen.value("canonicalLaunchHash", std::string{}));
    EXPECT_NE(eOpen.value("inputArtifactHash", std::string{}),
              fOpen.value("inputArtifactHash", std::string{}));
    for (const auto* field : {"uiArtifactHash", "sceneHash", "scriptAssemblyHash",
                              "packageGenerationHash"})
        EXPECT_EQ(eOpen.value(field, std::string{}), fOpen.value(field, std::string{}))
            << field;
    EXPECT_EQ(fOpen.value("promptSemanticLabel", std::string{}).find("[E]"),
              std::string::npos);
    for (const auto* field : {"inputArtifactHash", "sceneHash",
                              "scriptAssemblyHash", "packageGenerationHash",
                              "uiDocumentHash", "preOverlaySha256"})
        EXPECT_EQ(eOpen.value(field, std::string{}),
                  styleOpen.value(field, std::string{})) << field;
    for (const auto* field : {"canonicalLaunchHash", "uiArtifactHash", "sha256"})
        EXPECT_NE(eOpen.value(field, std::string{}),
                  styleOpen.value(field, std::string{})) << field;
    EXPECT_NE(eOpen["uiStylesheetHashes"], styleOpen["uiStylesheetHashes"]);
    EXPECT_TRUE(eResult["observedState"].value("meaningfulRendererPixels", false));
    EXPECT_TRUE(fResult["observedState"].value("meaningfulRendererPixels", false));
    EXPECT_TRUE(styleResult["observedState"].value("meaningfulRendererPixels", false));
    EXPECT_GT(eResult["observedState"].value("drawCount", 0U), 0U);
    EXPECT_GT(fResult["observedState"].value("drawCount", 0U), 0U);

    if (!retainEvidence)
        std::filesystem::remove_all(root, cleanupError);
}

TEST(RuntimeProcessControllerTests, RejectsSecondConcurrentPlaySession)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = "one-active-session";
    request.runtimeExecutable = RuntimeExecutable();
    request.headless = true;
    request.smokeInteractions = true;
    ASSERT_TRUE(controller.Start(workspace, request));
    request.playSessionId = "forbidden-second-session";
    EXPECT_FALSE(controller.Start(workspace, request));
    controller.Stop();
    controller.Shutdown();
    EXPECT_TRUE(Terminal(controller.Snapshot().state));
}

// An error thrown on the Play thread used to reach std::terminate and close
// the whole editor. It must end only that Play session, with the reason.
TEST(RuntimeProcessControllerTests, ErrorWhilePreparingFailsPlayAndKeepsTheEditorOpen)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = "error-while-preparing";
    request.runtimeExecutable = RuntimeExecutable();
    request.headless = true;
    request.progress = [](std::string_view stage)
    {
        if (stage == "ValidateProject") throw std::runtime_error("the disk went away");
    };
    ASSERT_TRUE(controller.Start(workspace, request));

    const auto snapshot = WaitForTerminal(controller);
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Failed);
    EXPECT_EQ(snapshot.diagnosticCode, "Play.Internal.Error");
    EXPECT_NE(snapshot.message.find("the disk went away"), std::string::npos);

    // The controller is still usable: the next Play starts normally.
    request.playSessionId = "error-while-preparing-again";
    ASSERT_TRUE(controller.Start(workspace, request));
    EXPECT_EQ(WaitForTerminal(controller).diagnosticCode, "Play.Internal.Error");
    controller.Shutdown();
}

TEST(RuntimeProcessControllerTests, WorkspaceDestructionAndRepeatedStopAreBoundedWhilePreparing)
{
    const auto startedAt = std::chrono::steady_clock::now();
    SagaEditor::RuntimeProcessController controller;
    {
        SagaEditor::EditorDocumentWorkspace workspace;
        ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
        SagaEditor::RuntimeProcessLaunchRequest request;
        request.playSessionId = "destroy-while-preparing";
        request.runtimeExecutable = RuntimeExecutable();
        request.headless = true;
        request.startupTimeout = std::chrono::seconds(10);
        request.runtimeTimeout = std::chrono::seconds(20);
        ASSERT_TRUE(controller.Start(workspace, request));
    }
    controller.Stop();
    controller.Stop();
    controller.Shutdown();

    EXPECT_TRUE(Terminal(controller.Snapshot().state));
    EXPECT_LT(std::chrono::steady_clock::now() - startedAt, std::chrono::seconds(15));
}

TEST(RuntimeProcessControllerTests, RunningSessionReturnsValidatedGracefulStopResult)
{
    std::error_code cleanupError;
    std::filesystem::remove_all(StarterArenaProject().parent_path() /
        "Build/Editor/Play/validated-graceful-stop", cleanupError);
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = "validated-graceful-stop";
    request.runtimeExecutable = RuntimeExecutable();
    request.headless = true;
    request.startupTimeout = std::chrono::seconds(15);
    request.runtimeTimeout = std::chrono::seconds(30);
    const auto staleResult = StarterArenaProject().parent_path() /
        "Build/Editor/Play/validated-graceful-stop/runtime-result-v1.json";
    std::filesystem::create_directories(staleResult.parent_path());
    std::ofstream(staleResult, std::ios::binary | std::ios::trunc) <<
        "{\"schemaVersion\":1,\"playSessionId\":\"prior-session\"}\n";
    ASSERT_TRUE(controller.Start(workspace, request));
    const auto runningDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while ((controller.Snapshot().state == SagaEditor::RuntimePlayState::Preparing ||
            controller.Snapshot().state == SagaEditor::RuntimePlayState::Starting) &&
           std::chrono::steady_clock::now() < runningDeadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ASSERT_EQ(controller.Snapshot().state, SagaEditor::RuntimePlayState::Running);

    controller.Stop();
    controller.Stop();
    controller.Shutdown();
    const auto snapshot = controller.Snapshot();
    ASSERT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
        << snapshot.diagnosticCode << ": " << snapshot.message;
    ASSERT_TRUE(snapshot.runtimeResult.has_value());
    EXPECT_TRUE(snapshot.runtimeResult->Successful());
    EXPECT_EQ(snapshot.runtimeResult->shutdownClassification, "GracefulStop");
    EXPECT_EQ(snapshot.diagnosticCode, "Play.Runtime.GracefulStop");
}
