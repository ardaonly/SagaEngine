// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Play/NetworkCost.h"
#include "SagaEditor/Play/RuntimeProcessController.h"
#include "SagaEditor/Processes/ManagedToolRuntime.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <utility>

namespace
{
namespace fs = std::filesystem;
namespace Play = SagaRuntime::Play;
using Json = nlohmann::json;
using namespace std::chrono_literals;

std::string ReadBytes(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

class MultiplayerPlayTests : public testing::Test
{
protected:
    void SetUp() override
    {
        // Use a private copy so the sample, its lock and other Play sessions stay intact.
        const auto temp = fs::temp_directory_path() / ("smp-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        ASSERT_TRUE(fs::create_directory(temp));
        root = temp;
        CopyProjectTree(TestSourceRoot() / "Samples/StarterArena", root, {"Build", ".saga"});

        auto project = Json::parse(ReadBytes(root / "StarterArena.sagaproj"));
        project["dependencies"].push_back({{"packageId", "com.saga.net"},
            {"version", "0.0.11"}, {"modules", Json::array({"net.highlevel"})}});
        std::ofstream(root / "StarterArena.sagaproj", std::ios::binary) << project.dump(2) << '\n';

        // Only the server can trigger the sample's existing door action.
        const auto path = root / "Scripts/DoorController.cs";
        auto script = ReadBytes(path);
        const auto start = script.find("    public override void OnStart()");
        ASSERT_NE(start, std::string::npos);
        script.insert(start, R"(    public override void OnPlayerJoined(Player player)
    {
        if (Game.IsServer && Game.Players.Count == 2) OnInteract();
    }

)");
        std::ofstream(path, std::ios::binary) << script;

        const auto tools = SagaEditor::DiscoverScriptAnalysisToolchain();
        SagaEditor::ToolProcessRequest request;
        request.timeout = 120s;
        const auto resolved = SagaEditor::ManagedToolRuntime(tools.managedRuntime).Run(
            SagaEditor::ManagedToolId::Packager,
            {"resolve", "--project", (root / "StarterArena.sagaproj").string(),
             "--engine-root", tools.engineRoot.string(), "--lock", (root / "SagaPackage.lock").string(),
             "--generated-out", (root / "Build/Packages").string(),
             "--runtime-bridge", tools.runtimeBridge.string(),
             "--out", (root / "Build/resolve.json").string()},
            std::move(request));
        ASSERT_TRUE(resolved.Succeeded())
            << resolved.process.standardError << ReadBytes(root / "Build/resolve.json");
    }

    void TearDown() override
    {
        std::error_code error;
        if (!root.empty()) fs::remove_all(root, error);
    }

    fs::path root;
};

// Each peer writes its own report once a second. Wait for another full window
// after all three see both players so the door has time to travel and settle.
bool WaitForTwoPlayers(SagaEditor::RuntimeProcessController& controller)
{
    std::array<fs::file_time_type, 3> first{};
    bool allJoined = false;
    const auto deadline = std::chrono::steady_clock::now() + 90s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        const auto snapshot = controller.Snapshot();
        if (snapshot.state == SagaEditor::RuntimePlayState::Failed ||
            snapshot.state == SagaEditor::RuntimePlayState::Completed) return false;
        if (snapshot.playersJoined == 2 && snapshot.networkCostPaths.size() == first.size())
        {
            std::array<fs::file_time_type, 3> times{};
            bool complete = true;
            for (std::size_t i = 0; i < times.size(); ++i)
            {
                const auto& path = snapshot.networkCostPaths[i];
                std::error_code error;
                times[i] = fs::last_write_time(path, error);
                const auto report = SagaEditor::ReadNetworkCostReport(path);
                if (error || !report || report->players != 2 ||
                    report->role != (i == 0 ? "server" : "player") ||
                    (i != 0 && report->playerName != "Player " + std::to_string(i)) ||
                    (allJoined && times[i] == first[i]))
                    complete = false;
            }
            if (complete && allJoined) return true;
            if (complete)
            {
                first = times;
                allJoined = true;
            }
        }
        std::this_thread::sleep_for(50ms);
    }
    return false;
}

TEST_F(MultiplayerPlayTests, ServerOpensTheDoorForBothPlayers)
{
    const auto lock = ReadBytes(root / "SagaPackage.lock");
    const auto graph = Json::parse(lock).at("graphHash").get<std::string>();
    const auto generation = Json::parse(ReadBytes(root / "Build/Packages/manifests/current.json"));

    SagaEditor::EditorDocumentWorkspace workspace;
    ASSERT_TRUE(workspace.OpenProject(root / "StarterArena.sagaproj"));
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.runtimeExecutable = fs::path(SAGA_BUILD_ROOT) / "bin/SagaRuntime";
    request.playSessionId = root.filename().string();
    request.networkPlayers = 2;
    request.headless = true;
    SagaEditor::RuntimeProcessController controller;
    ASSERT_TRUE(controller.Start(workspace, request));
    const bool together = WaitForTwoPlayers(controller);
    controller.Shutdown();
    const auto snapshot = controller.Snapshot();
    if (!together)
    {
        // A failed window says why only in its own log.
        std::string logs;
        std::error_code error;
        for (const auto& entry : fs::recursive_directory_iterator(root / "Build/Editor/Play", error))
            if (entry.is_regular_file() && entry.path().extension() == ".log")
                logs += "\n--- " + entry.path().filename().string() + "\n" + ReadBytes(entry.path());
        FAIL() << snapshot.playersJoined << " players ready. "
               << snapshot.diagnosticCode << " " << snapshot.message << logs;
    }
    ASSERT_EQ(snapshot.state, SagaEditor::RuntimePlayState::Completed)
        << snapshot.diagnosticCode << " " << snapshot.message;
    ASSERT_TRUE(snapshot.runtimeResult.has_value());
    const auto& manifest = snapshot.runtimeResult->canonicalLaunchManifestHash;
    EXPECT_EQ(ReadBytes(root / "SagaPackage.lock"), lock);

    for (const std::string tag : {"", "player-1", "player-2"})
    {
        SCOPED_TRACE(tag.empty() ? "server" : tag);
        const auto output = [&](const fs::path& path)
        {
            if (tag.empty()) return path;
            return path.parent_path() / (path.stem().string() + "." + tag + path.extension().string());
        };
        ASSERT_TRUE(Play::ParseRuntimeStartupReadyV1(ReadBytes(output(snapshot.startupReadyPath)),
            request.playSessionId, manifest).Valid());
        const auto parsed = Play::ParseRuntimeResultV1(ReadBytes(output(snapshot.resultPath)),
            request.playSessionId, manifest);
        ASSERT_TRUE(parsed.Valid()) << output(snapshot.resultPath);
        const auto& result = *parsed.result;
        ASSERT_TRUE(result.Successful()) << result.exitClassification;
        EXPECT_EQ(result.shutdownClassification, "GracefulStop");
        const auto gameplay = Play::ParseCanonicalGameplayState(
            result.canonicalGameplayStateJson, result.canonicalGameplayStateHash);
        ASSERT_TRUE(gameplay.Valid());
        EXPECT_EQ(gameplay.state->packageGraphHash, graph);
        EXPECT_EQ(gameplay.state->packageGenerationId, generation.at("generationId").get<std::string>());
        EXPECT_EQ(gameplay.state->packageGenerationHash, generation.at("generationHash").get<std::string>());

        const auto observed = Json::parse(result.observedStateCanonicalJson);
        ASSERT_EQ(observed.at("entityId").get<std::string>(), "door-root");
        const auto& heights = observed.at("positionY");
        ASSERT_EQ(heights.size(), 2U);
        if (tag.empty())
        {
            EXPECT_NEAR(heights.front().get<double>(), 1.0, 0.01);
        }
        EXPECT_NEAR(heights.back().get<double>(), 3.0, 0.01);
    }
}
} // namespace
