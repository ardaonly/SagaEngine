// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Kit/DrawingAppearance.h"
#include "SagaEditor/Kit/KitItems.h"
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

        ResolveProject();
    }

    void ResolveProject()
    {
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

void CheckDoorForBothPlayers(const fs::path& root)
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

TEST_F(MultiplayerPlayTests, ServerOpensTheDoorForBothPlayers)
{
    CheckDoorForBothPlayers(root);
}

TEST_F(MultiplayerPlayTests, CanvasDoorKeepsItsInteractBindingAndOpensForBothPlayers)
{
    using namespace SagaEditor;
    const auto project = root / "StarterArena.sagaproj";
    const auto scenePath = root / "Scenes/StarterArena.sagascene";
    const auto script = ReadBytes(root / "Scripts/DoorController.cs");
    const auto input = ReadBytes(root / "Input/Input.saga.json");
    const std::string id = "drawing.gate";
    const std::string model = R"({
        "schemaVersion":2,"kind":"static-model","assetId":"drawing.gate",
        "geometry":{"profile":{"layerId":"panel","closed":true,"pivot":[0,0],"thickness":0.15,
            "points":[{"id":"a","position":[-1,-1]},{"id":"b","position":[1,-1]},
                      {"id":"c","position":[1,0.75]},{"id":"d","position":[0,1]},
                      {"id":"e","position":[-1,0.75]}]}},
        "material":{"baseColor":[1,0.25,0.1,1],"shaderDependency":"renderer.solid"},
        "provenance":{"license":"CC0-1.0","author":"Fixture","origin":"Saga Studio drawing"}
    })";
    std::string sign;
    Json expected;
    {
        EditorDocumentWorkspace workspace;
        ASSERT_TRUE(workspace.OpenProject(project));
        const auto error = workspace.SaveDrawing(id, {}, model);
        ASSERT_TRUE(error.empty()) << error;
        auto* scene = workspace.ActiveScene();
        ASSERT_TRUE(scene && scene->FindEntity("door-mesh"));
        ASSERT_TRUE(scene->SetAppearance("door-mesh", id + ".mesh", id + ".material"));
        UndoRedoStack initial;
        const auto placed = PlaceKitDrawing(workspace, initial, id, KitPlacementAt{{4, 1, 0}});
        ASSERT_TRUE(placed.entityId) << placed.failure;
        sign = *placed.entityId;
        ASSERT_TRUE(workspace.SaveAll());
        expected = Json::parse(ReadBytes(scenePath));

        // The artist brings a blue version of the same named drawing. The
        // freestanding sign should keep the orange artwork already installed.
        const auto kit = root / "Build/G6Kit";
        ASSERT_TRUE(SaveToBackpack(workspace, sign, "Gate", kit).empty());
        auto saved = LoadBackpack(kit);
        ASSERT_EQ(saved.size(), 1u);
        ASSERT_EQ(saved.front().models.size(), 1u);
        auto& incoming = saved.front().models.front().assetJson;
        auto blue = Json::parse(incoming);
        blue["material"]["baseColor"] = {0.15, 0.5, 1, 1};
        incoming = blue.dump();

        UndoRedoStack edits;
        const auto changed = GiveKitItemTo(workspace, edits, saved.front(), "door-root");
        ASSERT_EQ(changed.entityId, "door-mesh") << changed.failure;
        edits.Undo();
        ASSERT_FALSE(edits.CanUndo());
        const auto undone = DrawingTargets(workspace, "door-root");
        ASSERT_EQ(undone.size(), 1u);
        EXPECT_EQ(undone.front().modelId, id);
        edits.Redo();
        ASSERT_TRUE(workspace.SaveAll());
    }

    // Compare the complete scene, including the action's attachment id,
    // root behavior, parent links, transforms and the second sign.
    int changedRenderers = 0;
    for (auto& entity : expected.at("entities"))
        if (entity.at("entityId") == "door-mesh")
            for (auto& component : entity.at("components"))
                if (component.at("type") == "MeshRenderer")
                {
                    component["meshAssetId"] = "drawing.gate-copy.mesh";
                    component["materialAssetId"] = "drawing.gate-copy.material";
                    ++changedRenderers;
                }
    ASSERT_EQ(changedRenderers, 1);
    ASSERT_EQ(Json::parse(ReadBytes(scenePath)), expected);
    EXPECT_EQ(ReadBytes(root / "Scripts/DoorController.cs"), script);
    EXPECT_EQ(ReadBytes(root / "Input/Input.saga.json"), input);
    EXPECT_EQ(ReadBytes(root / "Content/Models/drawing.gate/model.asset.json"), model);

    ASSERT_NO_FATAL_FAILURE(ResolveProject());
    {
        EditorDocumentWorkspace reopened;
        ASSERT_TRUE(reopened.OpenProject(project));
        const auto targets = DrawingTargets(reopened, "door-root");
        ASSERT_EQ(targets.size(), 1u);
        EXPECT_EQ(targets.front().entityId, "door-mesh");
        EXPECT_EQ(targets.front().modelId, "drawing.gate-copy");
        const auto other = DrawingTargets(reopened, sign);
        ASSERT_EQ(other.size(), 1u);
        EXPECT_EQ(other.front().modelId, id);
        const auto copied = reopened.OpenDrawing("drawing.gate-copy");
        ASSERT_TRUE(copied);
        const auto blue = Json::parse(copied->source);
        EXPECT_EQ(blue.at("material").at("baseColor"), Json::array({0.15, 0.5, 1, 1}));
    }
    CheckDoorForBothPlayers(root);
}
} // namespace
