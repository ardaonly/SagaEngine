// SPDX-License-Identifier: MPL-2.0
/// @file StandaloneBuildCoordinatorTestsSupport.h
/// @brief The fixtures and helpers the tests split out of StandaloneBuildCoordinatorTests.cpp share.

#pragma once

#include "SagaEditor/Standalone/GameExport.h"
#include "SagaEditor/Standalone/ExportedGame.h"
#include "SagaRuntime/Play/ExportRunPaths.hpp"
#include "SagaEditor/Standalone/GameExportPreflight.h"
#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEditor/Project/GenerationPaths.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace SagaEditor::Tests
{
namespace fs = std::filesystem;

class StandaloneBuildCoordinatorTests : public testing::Test
{
protected:
    void SetUp() override
    {
        root = fs::temp_directory_path() / ("saga-standalone-build-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        project = root / "project";
        fs::create_directories(project / "Scripts");
        fs::create_directories(project / "Build/Packages/manifests");
        generation = std::string(64, 'a');
        fs::create_directories(project / "Build/Packages/generations" / SagaEditor::GenerationDirectoryName(generation));
        Write(project / "Game.sagaproj", "{}\n");
        Write(project / "SagaPackage.lock", "{\"schemaVersion\":1}\n");
        Write(project / "BuildProfiles.saga.json", "{\"schemaVersion\":1}\n");
        Write(project / "Scripts/Game.cs", "public class Game {}\n");
        Write(project / "Build/Packages/manifests/current.json",
            nlohmann::json({{"schemaVersion", 1}, {"generationId", generation},
                {"generationHash", std::string(64, 'b')},
                {"graphHash", std::string(64, 'c')}}).dump() + "\n");
        Write(project / "Build/Packages/generations" / SagaEditor::GenerationDirectoryName(generation) / "generation.json", "{}\n");
        Write(root / "SagaRuntime", "private-runtime\n");
        const auto stage = root / "managed-stage";
        Write(stage / "managed-tool-runtime.json", R"({"schemaVersion":1})");
        Write(stage / "runtime/dotnet/dotnet", "private-host\n");
        fs::permissions(stage / "runtime/dotnet/dotnet", fs::perms::owner_exec,
            fs::perm_options::add);
        Write(stage / "runtime/dotnet/host/fxr/10.0.10/libhostfxr.so", "fxr\n");
        Write(stage / "runtime/dotnet/shared/Microsoft.NETCore.App/10.0.10/libhostpolicy.so",
            "policy\n");
        for (const auto& [directory, assembly] :
             std::vector<std::pair<std::string, std::string>>{
                 {"SagaProjectKit", "sagaproject"}, {"SagaScript", "sagascript"},
                 {"SagaPackager", "sagapack"}})
        {
            Write(stage / "tools" / directory / (assembly + ".dll"), "assembly\n");
            Write(stage / "tools" / directory / (assembly + ".runtimeconfig.json"), "{}\n");
            Write(stage / "tools" / directory / (assembly + ".deps.json"), "{}\n");
        }

        fence = std::make_shared<const std::atomic_uint64_t>(1);
        request.source.playSessionId = "standalone-test";
        request.source.projectId = "project-id";
        request.source.projectRoot = project;
        request.source.projectPath = project / "Game.sagaproj";
        request.source.projectHash = Hash(project / "Game.sagaproj");
        request.source.trackedLockPath = project / "SagaPackage.lock";
        request.source.trackedLockHash = Hash(project / "SagaPackage.lock");
        request.source.sources.push_back({"script", "game", project / "Scripts/Game.cs",
            "Scripts/Game.cs", Hash(project / "Scripts/Game.cs")});
        request.source.workspaceGeneration = 1;
        request.source.workspaceFence = fence;
        request.buildProfilesPath = project / "BuildProfiles.saga.json";
        request.profileId = "diagnostics";
        request.profileHash = std::string(64, 'd');
        request.runtimeIdentifier = "linux-x64";
        request.runtimeExecutable = root / "SagaRuntime";
        request.outputDirectory = root / "published";
        request.toolchain.engineRoot = root / "repository";
        request.toolchain.managedRuntime.testStage = stage;
    }

    void TearDown() override { std::error_code error; fs::remove_all(root, error); }

    static void Write(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << bytes;
    }

    static std::string Hash(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(input), {}};
        return HashDocumentBytes(bytes);
    }

    static std::string Read(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(input), {}};
    }

    StandaloneBuildExecution Execute(const PlaySourceSnapshot& source,
                                     const fs::path&, const StandaloneBuildRequest& build)
    {
        const auto session = source.projectRoot / "Build/Editor/Play/standalone-test";
        const auto scripts = source.projectRoot / "Build/Editor/Scripting/Artifacts/objects";
        Write(session / "launch/runtime-launch-v2.json", "{\"schemaVersion\":2}\n");
        Write(scripts / "a/source_map_v1.json", "{}\n");
        Write(scripts / "b/game.dll", "assembly\n");
        Write(session / "Transport/local-launch-envelope-v1.json", nlohmann::json({
            {"artifacts", {
                {"scripts.assembly", (scripts / "b/game.dll").string()},
                {"packages.tracked-lock", (source.projectRoot / "SagaPackage.lock").string()}}},
            {"canonicalManifestPath", (session / "launch/runtime-launch-v2.json").string()}})
            .dump() + "\n");
        StandaloneBuildExecution execution{true, false, session, session / "launch/runtime-launch-v2.json",
            session / "Transport/local-launch-envelope-v1.json",
            {{"launchManifest", std::string(64, 'e')}}, {}};
        if (build.packContent)
        {
            using Json = nlohmann::json;
            const std::string bytes = R"({"asset":"demo"})";
            const auto hash = HashDocumentBytes(bytes);
            const auto name = "objects/" + hash.substr(7) + ".json";
            const auto current = session / "Content/manifests/current.json";
            const auto object = session / "Content" / name;
            Write(object, bytes);
            Write(current, Json{{"schemaVersion", 1}, {"artifacts", Json::array({
                Json{{"artifactId", "scene.demo"}, {"path", name}, {"fileHash", hash}}})}}.dump());
            auto envelope = Json::parse(Read(execution.localEnvelopePath));
            envelope["artifacts"]["scene.demo"] = object.string();
            envelope["artifacts"]["content.current"] = current.string();
            Write(execution.localEnvelopePath, envelope.dump());
            Write(session / "Transport/content-result.json", "editor-only");
        }
        if (build.exportMode == GameExportMode::Development)
        {
            execution.scriptSymbols = scripts / "c/game.pdb";
            Write(execution.scriptSymbols, "BSJB-test-symbols");
            execution.hashes["scriptAssembly"] = Hash(scripts / "b/game.dll");
            execution.hashes["scriptSymbols"] = Hash(execution.scriptSymbols);
        }
        return execution;
    }

    fs::path root;
    fs::path project;
    std::string generation;
    std::shared_ptr<const std::atomic_uint64_t> fence;
    StandaloneBuildRequest request;
};

} // namespace SagaEditor::Tests
