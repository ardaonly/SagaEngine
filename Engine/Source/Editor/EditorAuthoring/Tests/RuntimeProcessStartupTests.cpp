// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeProcessStartupTests.cpp
/// @brief Play process tests for starting, stopping and server Play: timeouts,
///        startup records, crashes and player windows.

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

namespace
{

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

} // namespace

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
