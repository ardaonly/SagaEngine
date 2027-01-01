// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/RuntimeProcessController.h"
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

namespace
{
std::filesystem::path StarterArenaProject()
{
    return TestSourceRoot() /
        "Samples/StarterArena/StarterArena.sagaproj";
}

std::filesystem::path ArenaRushProject()
{
    return TestSourceRoot() / "Samples/ArenaRush/ArenaRush.sagaproj";
}

std::filesystem::path RuntimeExecutable()
{
    return std::filesystem::path(SAGA_BUILD_ROOT) / "bin/SagaRuntime";
}

bool Terminal(SagaEditor::RuntimePlayState state)
{
    return state == SagaEditor::RuntimePlayState::Completed ||
           state == SagaEditor::RuntimePlayState::Failed;
}

bool WaitForState(SagaEditor::RuntimeProcessController& controller,
                  SagaEditor::RuntimePlayState expected,
                  std::chrono::seconds timeout = std::chrono::seconds(15))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        const auto state = controller.CurrentPlayState();
        if (state == expected) return true;
        if (Terminal(state)) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

SagaEditor::RuntimeProcessSnapshot WaitForTerminal(
    SagaEditor::RuntimeProcessController& controller,
    std::chrono::seconds timeout = std::chrono::seconds(15))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!Terminal(controller.Snapshot().state) &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return controller.Snapshot();
}

#ifndef _WIN32
std::filesystem::path RuntimeTestHelper(std::string_view mode)
{
    const auto root = std::filesystem::path(SAGA_BUILD_ROOT) /
        "runtime-controller-test-helpers";
    std::filesystem::create_directories(root);
    const auto path = root / (std::string(mode) + ".sh");
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << R"(#!/bin/sh
PATH=/run/current-system/sw/bin:/usr/bin:/bin
envelope="$2"
json_value() {
    key="$1"
    while IFS= read -r line; do
        case "$line" in
            *\"$key\"*)
                value=${line#*: \"}
                value=${value%\",}
                value=${value%\"}
                printf '%s' "$value"
                return
                ;;
        esac
    done < "$envelope"
}
ready=$(json_value startupReadyPath)
session=$(json_value playSessionId)
manifest_hash=$(json_value canonicalManifestHash)
publish_ready() {
    temporary="${ready}.helper.tmp"
    printf '{"canonicalLaunchManifestHash":"%s","playSessionId":"%s","schemaVersion":1,"status":"Ready"}\n' "$manifest_hash" "$session" > "$temporary"
    mv "$temporary" "$ready"
}
)";
    output << "mode='" << mode << "'\n";
    output << R"(case "$mode" in
    ready-hang)
        publish_ready
        trap '' TERM
        while :; do sleep 1; done
        ;;
    ready-warn)
        # A game that plays on and says what does not work, one line at a
        # time, beside its result.
        publish_ready
        result=$(json_value resultPath)
        warnings="$(dirname "$result")/play-warnings-v1.jsonl"
        printf '{"code":"Runtime.Input.ReadUnavailable","message":"Player reads the input action \\"Jump\\", which the project'\''s controls file does not have. It reads as not pressed.","subject":"Player"}\n' >> "$warnings"
        sleep 0.4
        printf '{"code":"Runtime.Render.PrimaryCameraMissing","message":"The scene has no camera.",' >> "$warnings"
        sleep 0.4
        printf '"subject":""}\n' >> "$warnings"
        trap '' TERM
        while :; do sleep 1; done
        ;;
    hang-no-ready)
        trap '' TERM
        while :; do sleep 1; done
        ;;
    malformed-ready)
        printf 'not-json\n' > "$ready"
        while :; do sleep 1; done
        ;;
    wrong-session)
        printf '{"canonicalLaunchManifestHash":"%s","playSessionId":"old-session","schemaVersion":1,"status":"Ready"}\n' "$manifest_hash" > "$ready"
        while :; do sleep 1; done
        ;;
    wrong-manifest)
        printf '{"canonicalLaunchManifestHash":"sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","playSessionId":"%s","schemaVersion":1,"status":"Ready"}\n' "$session" > "$ready"
        while :; do sleep 1; done
        ;;
    ready-crash)
        publish_ready
        sleep 1
        kill -SEGV $$
        ;;
    exit-before-ready)
        echo "Runtime: loading the scene"
        echo "Runtime: Startup asset bootstrap failed: Mesh 'door.glb' is missing" >&2
        exit 1
        ;;
    net-*)
        # A server Play: record how each process was started, then behave
        # like a server (wait for Stop) or a player (wait, or leave early).
        here=$(dirname "$0")
        stop=$(json_value stopPath)
        role=server
        previous=
        for argument in "$@"; do
            if [ "$previous" = "--net-output-tag" ]; then role="$argument"; fi
            previous="$argument"
        done
        printf '%s\n' "$@" > "$here/$mode.$role.args"
        if [ "$role" = server ]; then
            publish_ready
            while [ ! -f "$stop" ]; do sleep 0.05; done
            : > "$here/$mode.server.stopped"
            exit 0
        fi
        ready="${ready%.json}.$role.json"
        if [ "$mode" = net-partial ]; then
            case "$role" in
                player-1) exit 1 ;;
                player-2) session=old-session ;;
            esac
        fi
        publish_ready
        if [ "$mode" = net-leave ] || [ "$mode" = net-partial ]; then sleep 0.3; exit 0; fi
        while [ ! -f "$stop" ]; do sleep 0.05; done
        exit 0
        ;;
esac
)";
    output.close();
    std::filesystem::permissions(path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
        std::filesystem::perms::owner_exec | std::filesystem::perms::group_read |
        std::filesystem::perms::group_exec,
        std::filesystem::perm_options::replace);
    return path;
}

SagaEditor::RuntimeProcessLaunchRequest HelperRequest(
    std::string session, std::string_view mode)
{
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = std::move(session);
    request.runtimeExecutable = RuntimeTestHelper(mode);
    request.headless = true;
    request.startupTimeout = std::chrono::seconds(5);
    request.runtimeTimeout = std::chrono::seconds(5);
    request.gracefulStopTimeout = std::chrono::milliseconds(100);
    request.sigtermGrace = std::chrono::milliseconds(100);
    request.sigkillGrace = std::chrono::milliseconds(100);
    return request;
}
#endif
}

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

TEST(RuntimeProcessControllerTests,
     ArenaRushCheckedInAndMaterializedProjectsSupportPlayStopPlayStop)
{
    const auto materializedRoot = std::filesystem::temp_directory_path() /
        ("saga-arena-rush-play-stop-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    CopyProjectTree(ArenaRushProject().parent_path(), materializedRoot, {"Build/Editor"});
    std::error_code cleanupError;

    const auto verify = [&](const std::filesystem::path& project,
                            std::string_view label)
    {
        SagaEditor::EditorDocumentWorkspace workspace;
        ASSERT_TRUE(workspace.OpenProject(project));
        for (int ordinal = 1; ordinal <= 2; ++ordinal)
        {
            SagaEditor::RuntimeProcessController controller;
            SagaEditor::RuntimeProcessLaunchRequest request;
            request.playSessionId = std::string(label) + "-play-stop-" +
                std::to_string(ordinal);
            request.runtimeExecutable = RuntimeExecutable();
            request.headless = true;
            request.startupTimeout = std::chrono::seconds(30);
            request.runtimeTimeout = std::chrono::seconds(60);
            ASSERT_TRUE(controller.Start(workspace, request));
            const auto runningDeadline =
                std::chrono::steady_clock::now() + std::chrono::seconds(30);
            while ((controller.Snapshot().state ==
                        SagaEditor::RuntimePlayState::Preparing ||
                    controller.Snapshot().state ==
                        SagaEditor::RuntimePlayState::Starting) &&
                   std::chrono::steady_clock::now() < runningDeadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            ASSERT_EQ(controller.Snapshot().state,
                      SagaEditor::RuntimePlayState::Running);
            controller.Stop();
            controller.Shutdown();
            const auto snapshot = controller.Snapshot();
            ASSERT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
                << snapshot.diagnosticCode << ": " << snapshot.message;
            ASSERT_TRUE(snapshot.runtimeResult.has_value());
            EXPECT_TRUE(snapshot.runtimeResult->Successful());
            EXPECT_EQ(snapshot.runtimeResult->shutdownClassification,
                      "GracefulStop");
        }
    };

    verify(ArenaRushProject(), "checked-in");
    verify(materializedRoot / "ArenaRush.sagaproj", "materialized");
    std::filesystem::remove_all(materializedRoot, cleanupError);
}

#ifndef _WIN32
TEST(RuntimeProcessControllerTests, RuntimeTimeoutIgnoringSigtermFailsWithinSigkillBound)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    auto request = HelperRequest("runtime-timeout-forced", "ready-hang");
    request.runtimeTimeout = std::chrono::milliseconds(150);
    const auto startedAt = std::chrono::steady_clock::now();
    ASSERT_TRUE(controller.Start(workspace, request));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();

    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Failed);
    EXPECT_EQ(snapshot.diagnosticCode, "Play.Runtime.RuntimeTimeout");
    EXPECT_NE(snapshot.diagnosticCode, "Play.Runtime.ForcedStop");
    EXPECT_EQ(snapshot.shutdownClassification,
              SagaEditor::ToolProcessShutdownClassification::Forced);
    EXPECT_LT(std::chrono::steady_clock::now() - startedAt, std::chrono::seconds(6));
}

TEST(RuntimeProcessControllerTests, ExplicitStopAfterReadinessCompletesAsForcedStop)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    auto request = HelperRequest("explicit-forced-stop", "ready-hang");
    ASSERT_TRUE(controller.Start(workspace, request));
    ASSERT_TRUE(WaitForState(controller, SagaEditor::RuntimePlayState::Running));
    controller.Stop();
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();

    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed);
    EXPECT_EQ(snapshot.diagnosticCode, "Play.Runtime.ForcedStop");
    EXPECT_EQ(snapshot.shutdownClassification,
              SagaEditor::ToolProcessShutdownClassification::Forced);
}

TEST(RuntimeProcessControllerTests, WarningsOfAGameThatPlaysOnReachTheEditorWhileItRuns)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    auto request = HelperRequest("play-warnings", "ready-warn");
    ASSERT_TRUE(controller.Start(workspace, request));
    ASSERT_TRUE(WaitForState(controller, SagaEditor::RuntimePlayState::Running));
    // The first line arrives while the game runs; the second only once it
    // is whole.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (controller.Snapshot().warnings.size() < 2 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const auto running = controller.Snapshot();
    EXPECT_EQ(running.state, SagaEditor::RuntimePlayState::Running);
    ASSERT_EQ(running.warnings.size(), 2u);
    EXPECT_EQ(running.warnings[0].code, "Runtime.Input.ReadUnavailable");
    EXPECT_NE(running.warnings[0].message.find("\"Jump\""), std::string::npos);
    EXPECT_EQ(running.warnings[1].code, "Runtime.Render.PrimaryCameraMissing");
    controller.Stop();
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_EQ(snapshot.warnings.size(), 2u) << "each warning is listed once";
}

TEST(RuntimeProcessControllerTests, MissingStartupRecordFailsStartupTimeout)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    auto request = HelperRequest("missing-startup-ready", "hang-no-ready");
    request.startupTimeout = std::chrono::milliseconds(150);
    ASSERT_TRUE(controller.Start(workspace, request));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Failed);
    EXPECT_EQ(snapshot.diagnosticCode, "Play.Runtime.StartupTimeout");
}

TEST(RuntimeProcessControllerTests, MalformedStartupRecordFailsClosed)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    ASSERT_TRUE(controller.Start(workspace,
        HelperRequest("malformed-startup-ready", "malformed-ready")));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Failed);
    EXPECT_EQ(snapshot.diagnosticCode, "Runtime.StartupReady.JsonInvalid");
}

TEST(RuntimeProcessControllerTests, WrongSessionStartupRecordFailsClosed)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    ASSERT_TRUE(controller.Start(workspace,
        HelperRequest("wrong-session-startup-ready", "wrong-session")));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Failed);
    EXPECT_EQ(snapshot.diagnosticCode, "Runtime.StartupReady.PlaySessionMismatch");
}

TEST(RuntimeProcessControllerTests, WrongManifestStartupRecordFailsClosed)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    ASSERT_TRUE(controller.Start(workspace,
        HelperRequest("wrong-manifest-startup-ready", "wrong-manifest")));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Failed);
    EXPECT_EQ(snapshot.diagnosticCode, "Runtime.StartupReady.ManifestHashMismatch");
}

TEST(RuntimeProcessControllerTests, ProcessExitBeforeReadinessIsStartupFailure)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    ASSERT_TRUE(controller.Start(workspace,
        HelperRequest("exit-before-startup-ready", "exit-before-ready")));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Failed);
    EXPECT_EQ(snapshot.diagnosticCode, "Play.Runtime.StartupFailure");
    // The person sees why the game stopped and where its log is.
    EXPECT_NE(snapshot.message.find("Mesh 'door.glb' is missing"), std::string::npos)
        << snapshot.message;
    EXPECT_NE(snapshot.message.find("SagaRuntime.log"), std::string::npos)
        << snapshot.message;
}

TEST(RuntimeProcessControllerTests, ProcessCrashAfterReadinessIsCrashFailure)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    ASSERT_TRUE(controller.Start(workspace,
        HelperRequest("crash-after-startup-ready", "ready-crash")));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Failed);
    EXPECT_EQ(snapshot.diagnosticCode, "Play.Runtime.Crash");
}

TEST(RuntimeProcessControllerTests, StopWhileStartingIsBoundedForcedStop)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    auto request = HelperRequest("stop-while-starting", "hang-no-ready");
    ASSERT_TRUE(controller.Start(workspace, request));
    ASSERT_TRUE(WaitForState(controller, SagaEditor::RuntimePlayState::Starting));
    controller.Stop();
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed);
    EXPECT_EQ(snapshot.diagnosticCode, "Play.Runtime.ForcedStop");
}
#endif

#ifndef _WIN32
namespace
{
std::vector<std::string> RecordedArguments(const std::filesystem::path& path)
{
    std::vector<std::string> lines;
    std::ifstream input(path);
    for (std::string line; std::getline(input, line);) lines.push_back(line);
    return lines;
}

bool HasPair(const std::vector<std::string>& arguments, std::string_view name,
             std::string_view value)
{
    for (std::size_t index = 0; index + 1 < arguments.size(); ++index)
        if (arguments[index] == name && arguments[index + 1] == value) return true;
    return false;
}

bool WaitForFile(const std::filesystem::path& path)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!std::filesystem::exists(path) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    return std::filesystem::exists(path);
}
} // namespace

TEST(RuntimeProcessControllerTests, ServerPlayOpensTwoPlayerWindowsThatJoinIt)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    const auto root = RuntimeTestHelper("net-record").parent_path();
    for (const char* role : {"server", "player-1", "player-2"})
        std::filesystem::remove(root / (std::string("net-record.") + role + ".args"));
    SagaEditor::RuntimeProcessController controller;
    auto request = HelperRequest("server-two-players", "net-record");
    request.headless = false; // The editor opens visible player windows by default.
    request.networkPlayers = 2;
    request.networkPort = 27123;
    request.gracefulStopTimeout = std::chrono::seconds(2);
    ASSERT_TRUE(controller.Start(workspace, request));
    ASSERT_TRUE(WaitForState(controller, SagaEditor::RuntimePlayState::Running));
    ASSERT_TRUE(WaitForFile(root / "net-record.player-2.args"));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (controller.Snapshot().playersJoined < 2 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto running = controller.Snapshot();
    controller.Stop();
    (void)WaitForTerminal(controller);
    controller.Shutdown();

    EXPECT_EQ(running.networkPort, 27123);
    EXPECT_EQ(running.playersJoined, 2U);
    const auto server = RecordedArguments(root / "net-record.server.args");
    EXPECT_NE(std::find(server.begin(), server.end(), "--headless"), server.end());
    const auto envelope = std::find(server.begin(), server.end(), "--play-envelope");
    ASSERT_NE(envelope, server.end());
    ASSERT_NE(std::next(envelope), server.end());
    const auto& launchPath = *std::next(envelope);
    ASSERT_FALSE(launchPath.empty());
    EXPECT_TRUE(HasPair(server, "--net-server", "27123"));
    EXPECT_TRUE(HasPair(server, "--net-max-players", "2"));
    // Without a range, every player is sent every object.
    EXPECT_EQ(std::find(server.begin(), server.end(), "--net-interest"), server.end());
    // Every process measures what it sends, for the editor to show.
    EXPECT_NE(std::find(server.begin(), server.end(), "--net-cost"), server.end());
    ASSERT_EQ(running.networkCostPaths.size(), 3U);
    EXPECT_EQ(running.networkCostPaths[0].filename(), "net-cost.json");
    EXPECT_EQ(running.networkCostPaths[2].filename(), "net-cost.player-2.json");
    EXPECT_EQ(running.networkCostPaths[0].parent_path(), running.resultPath.parent_path());
    for (const std::string index : {"1", "2"})
    {
        const auto player = RecordedArguments(root / ("net-record.player-" + index + ".args"));
        EXPECT_TRUE(HasPair(player, "--play-envelope", launchPath)) << index;
        EXPECT_TRUE(HasPair(player, "--net-join", "127.0.0.1:27123")) << index;
        EXPECT_TRUE(HasPair(player, "--player-name", "Player " + index)) << index;
        EXPECT_TRUE(HasPair(player, "--net-output-tag", "player-" + index)) << index;
        EXPECT_NE(std::find(player.begin(), player.end(), "--net-cost"), player.end()) << index;
        EXPECT_EQ(std::find(player.begin(), player.end(), "--headless"), player.end()) << index;
        EXPECT_EQ(std::find(player.begin(), player.end(), "--record-net"), player.end()) << index;
    }
    // Recording waits until the creator asks for it.
    EXPECT_EQ(std::find(server.begin(), server.end(), "--record-net"), server.end());
    EXPECT_TRUE(running.networkRecordingPaths.empty());
}

TEST(RuntimeProcessControllerTests, ARecordedServerPlayHasEachProcessRecordItself)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    const auto root = RuntimeTestHelper("net-tape").parent_path();
    for (const char* role : {"server", "player-1", "player-2"})
        std::filesystem::remove(root / (std::string("net-tape.") + role + ".args"));
    SagaEditor::RuntimeProcessController controller;
    auto request = HelperRequest("server-recorded", "net-tape");
    request.networkPlayers = 2;
    request.networkPort = 27124;
    request.recordNetwork = true;
    request.gracefulStopTimeout = std::chrono::seconds(2);
    ASSERT_TRUE(controller.Start(workspace, request));
    ASSERT_TRUE(WaitForState(controller, SagaEditor::RuntimePlayState::Running));
    ASSERT_TRUE(WaitForFile(root / "net-tape.player-2.args"));
    const auto running = controller.Snapshot();
    controller.Stop();
    (void)WaitForTerminal(controller);
    controller.Shutdown();

    // Each process saves its own recording beside its result, server first.
    ASSERT_EQ(running.networkRecordingPaths.size(), 3U);
    EXPECT_EQ(running.networkRecordingPaths[0].filename(), "net-record.saganet");
    EXPECT_EQ(running.networkRecordingPaths[2].filename(), "net-record.player-2.saganet");
    EXPECT_EQ(running.networkRecordingPaths[0].parent_path(), running.resultPath.parent_path());
    const auto server = RecordedArguments(root / "net-tape.server.args");
    EXPECT_TRUE(HasPair(server, "--record-net", running.networkRecordingPaths[0].string()));
    for (const std::string index : {"1", "2"})
    {
        const auto player = RecordedArguments(root / ("net-tape.player-" + index + ".args"));
        EXPECT_TRUE(HasPair(player, "--record-net", running.networkRecordingPaths[std::stoul(index)].string()))
            << index;
    }
}

TEST(RuntimeProcessControllerTests, OnlyPlayersReadyForThisSessionCountAsJoined)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    SagaEditor::RuntimeProcessController controller;
    const auto root = RuntimeTestHelper("net-partial").parent_path();
    const auto arguments = root / "net-partial.player-3.args";
    std::filesystem::remove(arguments);
    std::filesystem::remove(root / "net-partial.server.args");
    auto request = HelperRequest("players-partial", "net-partial");
    request.networkPlayers = 3;
    request.playerRange = 50;
    request.gracefulStopTimeout = std::chrono::seconds(2);
    ASSERT_TRUE(controller.Start(workspace, request));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();

    // Player 1 exited before joining. Player 2 reported another session.
    // Player 3 was ready before closing, so it counts exactly once.
    EXPECT_TRUE(Terminal(snapshot.state));
    EXPECT_EQ(snapshot.playersJoined, 1U);
    const auto player = RecordedArguments(arguments);
    EXPECT_NE(std::find(player.begin(), player.end(), "--headless"), player.end());
    // The server sends each player only what is within the chosen range.
    EXPECT_TRUE(
        HasPair(RecordedArguments(root / "net-partial.server.args"), "--net-interest", "50"));
}

TEST(RuntimeProcessControllerTests, ServerStopsWhenEveryPlayerWindowCloses)
{
    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(StarterArenaProject()));
    const auto root = RuntimeTestHelper("net-leave").parent_path();
    std::filesystem::remove(root / "net-leave.server.stopped");
    SagaEditor::RuntimeProcessController controller;
    auto request = HelperRequest("players-leave", "net-leave");
    request.networkPlayers = 2;
    request.gracefulStopTimeout = std::chrono::seconds(2);
    ASSERT_TRUE(controller.Start(workspace, request));
    const auto snapshot = WaitForTerminal(controller);
    controller.Shutdown();

    // The server saw the normal Stop marker; nobody pressed Stop.
    EXPECT_TRUE(std::filesystem::exists(root / "net-leave.server.stopped"));
    EXPECT_EQ(snapshot.playersJoined, 2U);
    EXPECT_GE(snapshot.networkPort, 27100);
    EXPECT_LE(snapshot.networkPort, 27999);

    // Reuse the same controller, session directory and port. The first player
    // exits before publishing a record and the second reports the wrong session.
    const auto previous = snapshot.startupReadyPath.parent_path() / "startup-ready-v1.player-1.json";
    ASSERT_TRUE(std::filesystem::is_regular_file(previous));
    request.runtimeExecutable = RuntimeTestHelper("net-partial");
    const auto stopped = root / "net-partial.server.stopped";
    std::filesystem::remove(stopped);
    ASSERT_TRUE(controller.Start(workspace, request));
    const auto restarted = WaitForTerminal(controller);
    controller.Shutdown();
    EXPECT_TRUE(Terminal(restarted.state));
    EXPECT_TRUE(std::filesystem::exists(stopped));
    EXPECT_EQ(restarted.networkPort, snapshot.networkPort);
    EXPECT_EQ(restarted.playersJoined, 0U);
    EXPECT_FALSE(std::filesystem::exists(previous));
}
#endif
