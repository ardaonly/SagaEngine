// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/GameExport.h"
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
                                     const fs::path&, const StandaloneBuildRequest&)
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
        return {true, false, session, session / "launch/runtime-launch-v2.json",
            session / "Transport/local-launch-envelope-v1.json",
            {{"launchManifest", std::string(64, 'e')}}, {}};
    }

    fs::path root;
    fs::path project;
    std::string generation;
    std::shared_ptr<const std::atomic_uint64_t> fence;
    StandaloneBuildRequest request;
};

TEST_F(StandaloneBuildCoordinatorTests, ExportSettingsAreOptionalAndPreserveOtherProfiles)
{
    const auto path = request.buildProfilesPath;
    fs::remove(path);
    GameExportSettings settings;
    ASSERT_TRUE(ReadGameExportSettings(project, "First Game", settings).empty());
    EXPECT_FALSE(fs::exists(path));
    EXPECT_TRUE(settings.options.createZip);
    EXPECT_EQ(settings.options.gameName, "First Game");
    EXPECT_EQ(GameLauncherFile(settings.options.launcherName), StandaloneLauncherFileName());
    ASSERT_TRUE(SaveGameExportSettings(project, settings).empty());
    const auto initial = nlohmann::json::parse(Read(path));
    EXPECT_EQ(initial.at("profiles").at(0).at("kind"), "Standalone");

    const auto other = R"({"schemaVersion":1,"future":7,"profiles":[{"id":"perf","kind":"Diagnostics","requestedCounters":["memory"]},{"id":"game","kind":"Standalone"}],"gameExport":{"custom":3}})";
    Write(path, other);
    EXPECT_FALSE(SaveGameExportSettings(project, settings).empty());
    EXPECT_EQ(Read(path), other);
    ASSERT_TRUE(ReadGameExportSettings(project, "First Game", settings).empty());
    settings.options = {"Yıldız Tozu", "Start Here", false};
    settings.exportsRoot = root / "Private Folder";
    ASSERT_TRUE(SaveGameExportSettings(project, settings).empty());
    const auto saved = Read(path);
    EXPECT_EQ(saved.find("Private Folder"), std::string::npos);
    const auto doc = nlohmann::json::parse(saved);
    EXPECT_EQ(doc["profiles"], nlohmann::json::parse(other)["profiles"]);
    EXPECT_EQ(doc["future"], 7);
    EXPECT_EQ(doc["gameExport"]["custom"], 3);
    GameExportSettings reopened;
    ASSERT_TRUE(ReadGameExportSettings(project, "First Game", reopened).empty());
    EXPECT_EQ(reopened.options.gameName, settings.options.gameName);
    EXPECT_EQ(reopened.options.launcherName, "Start Here");
    EXPECT_FALSE(reopened.options.createZip);
    EXPECT_EQ(reopened.profileRevision, settings.profileRevision);
    Write(path, "{broken");
    EXPECT_FALSE(SaveGameExportSettings(project, settings).empty());
    EXPECT_EQ(Read(path), "{broken");
}

TEST_F(StandaloneBuildCoordinatorTests, InvalidNamesCannotEscapeOrReplaceOtherLaunchers)
{
    GameExportSettings settings{{"Game", "Start", true}, root, {}};
    for (const auto* name : {"..", "../outside", "a/b", "C:\\game", "CON", "NUL.txt", "x."})
    {
        settings.options.gameName = name;
        EXPECT_FALSE(CheckGameExportSettings(settings).empty()) << name;
    }
    settings.options.gameName = "Game";
    for (const auto* name : {"../Game", "Join", "SeRvEr", "bin", "Project", "game.exe", "play.cmd"})
    {
        settings.options.launcherName = name;
        EXPECT_FALSE(CheckGameExportSettings(settings).empty()) << name;
    }
    request.launcherName = "../outside";
    const auto result = StandaloneBuildCoordinator{}.Build(request);
    ASSERT_FALSE(result.Succeeded());
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.front().code, "Build.Launcher.NameInvalid");
    EXPECT_FALSE(fs::exists(request.outputDirectory));
}

TEST_F(StandaloneBuildCoordinatorTests, PublishesCustomLauncherWithPlatformPermissions)
{
    request.launcherName = "Start Here";
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" : result.diagnostics.front().message);
    const auto file = result.outputDirectory / GameLauncherFile(request.launcherName);
    EXPECT_TRUE(fs::is_regular_file(file));
    EXPECT_FALSE(fs::exists(result.outputDirectory / StandaloneLauncherFileName()));
    EXPECT_TRUE(fs::is_regular_file(result.outputDirectory / StandaloneJoinFileName()));
#ifdef _WIN32
    EXPECT_EQ(file.filename(), "Start Here.cmd");
#else
    EXPECT_EQ(file.filename(), "Start Here");
    EXPECT_NE(fs::status(file).permissions() & fs::perms::owner_exec, fs::perms::none);
#endif
}

TEST_F(StandaloneBuildCoordinatorTests, CapturesMaterializesAndPublishesOneImmutableSnapshot)
{
    std::vector<StandaloneBuildProgress> progress;
    request.progress = [&](const auto& value) { progress.push_back(value); };
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });

    ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" :
        result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    EXPECT_EQ(result.snapshot.snapshotId.size(), 64U);
    EXPECT_EQ(result.snapshot.schemaVersion, 2);
    EXPECT_FALSE(result.snapshot.managedRuntimeClosure.entries.empty());
    EXPECT_EQ(result.snapshot.managedRuntimeClosure.hash.size(), 64U);
    EXPECT_TRUE(fs::is_regular_file(result.manifestPath));
    // The game ships what the runtime reads, never the creator's sources.
    EXPECT_FALSE(fs::exists(request.outputDirectory / "Project/BuildInputSnapshot.json"));
    EXPECT_FALSE(fs::exists(request.outputDirectory / "Project/Scripts/Game.cs"));
    EXPECT_FALSE(fs::exists(request.outputDirectory / "Project/Game.sagaproj"));
    EXPECT_FALSE(fs::exists(request.outputDirectory / "Project/BuildProfiles.saga.json"));
    EXPECT_TRUE(fs::is_regular_file(request.outputDirectory / "Project/SagaPackage.lock"));
    // Editor-only artifacts that describe the code stay behind.
    EXPECT_TRUE(fs::is_regular_file(request.outputDirectory /
        "Project/Build/Editor/Scripting/Artifacts/objects/b/game.dll"));
    EXPECT_FALSE(fs::exists(request.outputDirectory /
        "Project/Build/Editor/Scripting/Artifacts/objects/a/source_map_v1.json"));
    EXPECT_FALSE(fs::exists(request.outputDirectory / "Project/Build/Packages"));
    const auto envelope = nlohmann::json::parse(Read(request.outputDirectory /
        "Project/Build/Editor/Play/standalone-test/Transport/local-launch-envelope-v1.json"));
    EXPECT_EQ(envelope["artifacts"]["packages.tracked-lock"], "../../../../../SagaPackage.lock");
    EXPECT_TRUE(fs::is_regular_file(
        request.outputDirectory / "bin" / StandaloneRuntimeFileName()));
    // The publication carries the captured private runtime and one launcher.
    EXPECT_TRUE(fs::is_regular_file(request.outputDirectory /
        "runtime/dotnet/host/fxr/10.0.10/libhostfxr.so"));
    EXPECT_FALSE(fs::exists(request.outputDirectory / "tools"));
    const auto launcher = request.outputDirectory / StandaloneLauncherFileName();
    ASSERT_TRUE(fs::is_regular_file(launcher));
    std::ifstream launcherInput(launcher);
    const std::string launcherText{std::istreambuf_iterator<char>(launcherInput), {}};
#ifdef _WIN32
    EXPECT_NE(launcherText.find("%~dp0bin\\SagaRuntime.exe"), std::string::npos);
#else
    EXPECT_NE(fs::status(launcher).permissions() & fs::perms::owner_exec, fs::perms::none);
    EXPECT_NE(launcherText.find("$root/bin/SagaRuntime"), std::string::npos);
#endif
    EXPECT_EQ(launcherText.find(request.outputDirectory.string()), std::string::npos);
    // Every game can be hosted by its players: a server launcher, its settings
    // and a Join launcher, all with folder-relative paths.
    const auto server = request.outputDirectory / StandaloneServerLauncherPath();
    const auto join = request.outputDirectory / StandaloneJoinFileName();
    ASSERT_TRUE(fs::is_regular_file(server));
    ASSERT_TRUE(fs::is_regular_file(join));
    EXPECT_TRUE(fs::is_regular_file(request.outputDirectory / "Server/server-settings.txt"));
    EXPECT_TRUE(fs::is_regular_file(request.outputDirectory / "Server/README.txt"));
    const auto serverText = Read(server);
    const auto joinText = Read(join);
    EXPECT_NE(serverText.find("--headless --net-server"), std::string::npos);
    // The range each player is sent is a server setting, everything by default.
    EXPECT_NE(serverText.find("--net-interest"), std::string::npos);
    EXPECT_NE(Read(request.outputDirectory / "Server/server-settings.txt").find("player-range=0"),
              std::string::npos);
    // The exported server asks the router to forward its port and shows a join code.
    EXPECT_NE(Read(request.outputDirectory / "Server/server-settings.txt").find("open-port=yes"),
              std::string::npos);
    EXPECT_NE(serverText.find("--net-open-port"), std::string::npos);
#ifdef _WIN32
    EXPECT_NE(serverText.find("standalone-test\\stop-request-v1.json"), std::string::npos);
#else
    EXPECT_NE(serverText.find("standalone-test/stop-request-v1.json"), std::string::npos);
#endif
    EXPECT_NE(joinText.find("--net-join"), std::string::npos);
    EXPECT_EQ(serverText.find(request.outputDirectory.string()), std::string::npos);
    EXPECT_EQ(joinText.find(request.outputDirectory.string()), std::string::npos);
#ifndef _WIN32
    EXPECT_NE(fs::status(server).permissions() & fs::perms::owner_exec, fs::perms::none);
    EXPECT_NE(fs::status(join).permissions() & fs::perms::owner_exec, fs::perms::none);
#endif
    EXPECT_EQ(progress.back().state, StandaloneBuildState::Succeeded);
    EXPECT_EQ(StandaloneBuildCoordinator::CompareReproducibility(result, result).Name(),
              "byte-reproducible");
}

TEST_F(StandaloneBuildCoordinatorTests, ClassifiesOnlyPublicationMetadataAsSemantic)
{
    request.outputDirectory = root / "published-a";
    const auto first = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_TRUE(first.Succeeded());
    request.outputDirectory = root / "published-b";
    const auto second = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_TRUE(second.Succeeded());
    const auto semantic = StandaloneBuildCoordinator::CompareReproducibility(first, second);
    EXPECT_EQ(semantic.classification,
        ReproducibilityClassification::SemanticContentAddressed);
    ASSERT_FALSE(semantic.differences.empty());
    EXPECT_TRUE(std::all_of(semantic.differences.begin(), semantic.differences.end(),
        [](const auto& difference) { return difference.publicationMetadata; }));

    Write(second.outputDirectory / "Project/Game.sagaproj", "changed\n");
    const auto changed = StandaloneBuildCoordinator::CompareReproducibility(first, second);
    EXPECT_EQ(changed.classification, ReproducibilityClassification::NonReproducible);
}

TEST_F(StandaloneBuildCoordinatorTests, InstalledProductRootShipsOnlyTheManagedTools)
{
    // An installed Saga's managed runtime root is the product root, which
    // also holds the editor, samples and content: none of it ships in a game.
    Write(root / "managed-stage/bin/Qt6Core.dll", "editor");
    Write(root / "managed-stage/samples/StarterArena/Build/objects/a.json", "sample");
    Write(root / "managed-stage/licenses/LICENSE.txt", "license");
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_TRUE(result.Succeeded()) << (result.diagnostics.empty() ? "" :
        result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    std::set<std::string> captured;
    for (const auto& entry : result.snapshot.managedRuntimeClosure.entries)
        captured.insert(entry.relativePath.generic_string());
    EXPECT_TRUE(captured.contains("licenses/LICENSE.txt"));
    EXPECT_TRUE(captured.contains("managed-tool-runtime.json"));
    EXPECT_FALSE(captured.contains("bin/Qt6Core.dll"));
    EXPECT_FALSE(captured.contains("samples/StarterArena/Build/objects/a.json"));
}

TEST_F(StandaloneBuildCoordinatorTests, RejectsMixedGenerationBeforeExecutorRuns)
{
    bool executed = false;
    request.captureAttempts = 1;
    request.beforeIdentitySecondRead = [&]
    {
        auto current = nlohmann::json::parse(std::ifstream(
            project / "Build/Packages/manifests/current.json"));
        current["generationHash"] = std::string(64, 'f');
        Write(project / "Build/Packages/manifests/current.json", current.dump() + "\n");
    };
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto&, const auto&, const auto&)
        { executed = true; return StandaloneBuildExecution{}; });
    EXPECT_FALSE(result.Succeeded());
    EXPECT_FALSE(executed);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().code, "Build.Snapshot.GenerationChanged");
}

TEST_F(StandaloneBuildCoordinatorTests, RejectsManagedClosureInventoryMutationDuringCapture)
{
    request.beforeIdentitySecondRead = [&]
    { Write(root / "managed-stage/tools/SagaScript/unexpected.asset", "new\n"); };
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto&, const auto&, const auto&)
        { ADD_FAILURE() << "Executor must not run for a mixed closure.";
          return StandaloneBuildExecution{}; });
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().code, "Build.Snapshot.ClosureChanged");
}

TEST_F(StandaloneBuildCoordinatorTests, PostCaptureMutationCannotChangeMaterializedBuild)
{
    request.afterCapture = [&] { Write(project / "Scripts/Game.cs", "mutated\n"); };
    bool observedCapturedBytes = false;
    const auto result = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto&, const auto&)
        {
            observedCapturedBytes = Read(source.projectRoot / "Scripts/Game.cs") ==
                "public class Game {}\n";
            return Execute(source, {}, request);
        });
    EXPECT_TRUE(result.Succeeded());
    EXPECT_TRUE(observedCapturedBytes);
    EXPECT_FALSE(fs::exists(request.outputDirectory / "Project/Scripts/Game.cs"));
}

TEST_F(StandaloneBuildCoordinatorTests, CancellationAndFailurePreservePreviousOutput)
{
    fs::create_directories(request.outputDirectory);
    Write(request.outputDirectory / "valid.txt", "previous\n");
    request.cancellationRequested = [] { return true; };
    auto cancelled = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto&, const auto&, const auto&) { return StandaloneBuildExecution{}; });
    EXPECT_EQ(cancelled.state, StandaloneBuildState::Cancelled);
    EXPECT_EQ(Hash(request.outputDirectory / "valid.txt"),
              HashDocumentBytes("previous\n"));

    request.cancellationRequested = {};
    auto failed = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto&, const auto&, const auto&)
        {
            StandaloneBuildExecution value;
            value.diagnostics.push_back({"Injected.BuildFailure", "failure", {}, 0, 0});
            return value;
        });
    EXPECT_FALSE(failed.Succeeded());
    EXPECT_TRUE(fs::is_regular_file(request.outputDirectory / "valid.txt"));
}

// Export runs on std::async and the editor reads its result on the UI thread,
// where a thrown error used to pass through Qt and close the editor.
TEST_F(StandaloneBuildCoordinatorTests, ErrorDuringExportBecomesAProblemInsteadOfAnException)
{
    fs::create_directories(request.outputDirectory);
    Write(request.outputDirectory / "valid.txt", "previous\n");
    StandaloneBuildResult result;
    EXPECT_NO_THROW(result = StandaloneBuildCoordinator{}.Build(request,
        [](const auto&, const auto&, const auto&) -> StandaloneBuildExecution
        { throw std::runtime_error("the disk went away"); }));
    EXPECT_FALSE(result.Succeeded());
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.back().code, "Export.Internal.Error");
    EXPECT_NE(result.diagnostics.back().message.find("the disk went away"), std::string::npos);
    EXPECT_EQ(Read(request.outputDirectory / "valid.txt"), "previous\n");
}

TEST_F(StandaloneBuildCoordinatorTests, PublicationCancellationRestoresVerifiedPreviousOutput)
{
    const auto first = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_TRUE(first.Succeeded());
    const auto previousManifestHash = Hash(first.manifestPath);
    request.publicationAllowed = [] { return false; };
    const auto cancelled = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    EXPECT_EQ(cancelled.state, StandaloneBuildState::Cancelled);
    EXPECT_TRUE(cancelled.preservedPreviousOutput);
    EXPECT_EQ(cancelled.publicationRecovery.cancellationOutcome,
        StandalonePublicationCancellationOutcome::PreviousOutputRestored);
    EXPECT_EQ(Hash(first.manifestPath), previousManifestHash);
    EXPECT_FALSE(fs::exists(StandalonePublicationTransaction::OwnedTransactionDirectory(
        request.outputDirectory, cancelled.snapshot.snapshotId)));
}

TEST_F(StandaloneBuildCoordinatorTests, RecoversIdempotentlyFromEveryJournalBoundary)
{
    const std::vector<StandalonePublicationBoundary> boundaries{
        StandalonePublicationBoundary::Prepared,
        StandalonePublicationBoundary::PreviousMoveCompleted,
        StandalonePublicationBoundary::PreviousMoved,
        StandalonePublicationBoundary::CandidateMoveCompleted,
        StandalonePublicationBoundary::CandidatePublished,
        StandalonePublicationBoundary::Completed};
    for (std::size_t index = 0; index < boundaries.size(); ++index)
    {
        request.outputDirectory = root / ("interrupted-" + std::to_string(index));
        request.publicationTransitionAllowed = {};
        const auto previous = StandaloneBuildCoordinator{}.Build(request,
            [&](const auto& source, const auto& candidate, const auto& build)
            { return Execute(source, candidate, build); });
        ASSERT_TRUE(previous.Succeeded());
        const auto boundary = boundaries[index];
        request.publicationTransitionAllowed = [boundary](const auto observed)
        { return observed != boundary; };
        const auto interrupted = StandaloneBuildCoordinator{}.Build(request,
            [&](const auto& source, const auto& candidate, const auto& build)
            { return Execute(source, candidate, build); });
        ASSERT_FALSE(interrupted.Succeeded());
        ASSERT_FALSE(interrupted.diagnostics.empty());
        EXPECT_EQ(interrupted.diagnostics.back().code, "Build.Publish.Interrupted");
        const auto recovered = StandalonePublicationTransaction::RecoverOwned(
            request.outputDirectory);
        ASSERT_TRUE(recovered.Succeeded()) <<
            (recovered.diagnostics.empty() ? "" : recovered.diagnostics.front().message);
        EXPECT_TRUE(recovered.recovered);
        EXPECT_TRUE(fs::is_regular_file(
            request.outputDirectory / "StandaloneManifest.saga.json"));
        const auto repeated = StandalonePublicationTransaction::RecoverOwned(
            request.outputDirectory);
        EXPECT_TRUE(repeated.Succeeded());
        EXPECT_FALSE(repeated.recovered);
    }
}

TEST_F(StandaloneBuildCoordinatorTests, MalformedOwnedJournalFailsClosedWithoutMutation)
{
    const auto transaction = StandalonePublicationTransaction::OwnedTransactionDirectory(
        request.outputDirectory, std::string(64, 'f'));
    Write(transaction / "publish-journal.json",
        "{\"schemaVersion\":2,\"candidate\":\"../escaped\"}\n");
    const auto recovery = StandalonePublicationTransaction::RecoverOwned(
        request.outputDirectory);
    EXPECT_FALSE(recovery.Succeeded());
    EXPECT_TRUE(recovery.retainedEvidence);
    EXPECT_TRUE(recovery.terminalFailure);
    EXPECT_TRUE(fs::is_regular_file(transaction / "publish-journal.json"));
}

TEST_F(StandaloneBuildCoordinatorTests, ChangedCandidateIsRetainedAndPreviousOutputStaysIntact)
{
    const auto previous = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_TRUE(previous.Succeeded());
    const auto previousManifest = Hash(previous.manifestPath);
    request.publicationTransitionAllowed = [](const auto boundary)
    { return boundary != StandalonePublicationBoundary::Prepared; };
    const auto interrupted = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_FALSE(interrupted.Succeeded());
    const auto transaction = StandalonePublicationTransaction::OwnedTransactionDirectory(
        request.outputDirectory, interrupted.snapshot.snapshotId);
    Write(transaction / "candidate/tampered.txt", "tampered\n");
    const auto recovery = StandalonePublicationTransaction::RecoverOwned(
        request.outputDirectory);
    EXPECT_FALSE(recovery.Succeeded());
    EXPECT_TRUE(recovery.retainedEvidence);
    EXPECT_EQ(Hash(previous.manifestPath), previousManifest);
}

TEST_F(StandaloneBuildCoordinatorTests, RejectsRootSourceAndSymlinkOutputs)
{
    request.outputDirectory = project;
    auto source = StandaloneBuildCoordinator{}.Build(request);
    ASSERT_FALSE(source.diagnostics.empty());
    EXPECT_EQ(source.diagnostics.front().code, "Build.Output.OverlapsSource");

    std::error_code error;
    fs::create_directory_symlink(root / "elsewhere", root / "link", error);
    if (!error)
    {
        request.outputDirectory = root / "link/output";
        auto symlink = StandaloneBuildCoordinator{}.Build(request);
        ASSERT_FALSE(symlink.diagnostics.empty());
        EXPECT_EQ(symlink.diagnostics.front().code, "Build.Output.SymlinkEscape");
    }
}

TEST_F(StandaloneBuildCoordinatorTests, MissingRuntimeStagingCollisionAndPublishFailureFailClosed)
{
    request.runtimeExecutable = root / "missing-runtime";
    auto missing = StandaloneBuildCoordinator{}.Build(request);
    ASSERT_FALSE(missing.diagnostics.empty());
    EXPECT_EQ(missing.diagnostics.front().code, "Build.Snapshot.RuntimeMissing");

    request.runtimeExecutable = root / "SagaRuntime";
    std::vector<DocumentDiagnostic> diagnostics;
    const auto snapshot = StandaloneBuildCoordinator::Capture(request, diagnostics);
    ASSERT_TRUE(snapshot.has_value());
    const auto collision = StandalonePublicationTransaction::OwnedTransactionDirectory(
        request.outputDirectory, snapshot->snapshotId);
    fs::create_directories(collision);
    auto collided = StandaloneBuildCoordinator{}.Build(request);
    ASSERT_FALSE(collided.diagnostics.empty());
    EXPECT_EQ(collided.diagnostics.front().code,
              "Build.Publish.RecoveryResidueUntrusted");
    EXPECT_TRUE(fs::exists(collision));
    fs::remove_all(collision);

    fs::create_directories(request.outputDirectory);
    Write(request.outputDirectory / "valid.txt", "previous\n");
    request.publicationAllowed = [] { return false; };
    auto failed = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    EXPECT_FALSE(failed.Succeeded());
    EXPECT_FALSE(failed.preservedPreviousOutput);
    ASSERT_FALSE(failed.diagnostics.empty());
    EXPECT_EQ(failed.diagnostics.back().code,
              "Build.Publish.PreviousOutputUnverified");
    EXPECT_EQ(Hash(request.outputDirectory / "valid.txt"),
              HashDocumentBytes("previous\n"));
    EXPECT_FALSE(fs::exists(collision));
}
TEST(GameZipTests, PacksTheExportedFolderIntoOneZipBesideIt)
{
    const auto root = fs::temp_directory_path() / ("saga-game-zip-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto game = root / "Coin Rush";
    fs::create_directories(game / "Data");
    { std::ofstream(game / "Data/level.json", std::ios::binary) << "{\"coins\":3}"; }
    { std::ofstream(game / "Play", std::ios::binary) << "start"; }
    const auto read = [](const fs::path& file)
    {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };

    const auto first = ZipExportedGame(game, "Double-click Play.\n");
    ASSERT_TRUE(first.Succeeded()) << first.problem;
    EXPECT_EQ(first.zip, root / "Coin Rush.zip");
    auto bytes = read(first.zip);
    ASSERT_GE(bytes.size(), 22U);
    EXPECT_EQ(bytes.substr(0, 4), std::string("PK\x03\x04", 4));
    // The end record counts three files: the two and the note on how to play.
    const auto end = bytes.size() - 22;
    EXPECT_EQ(bytes.substr(end, 4), std::string("PK\x05\x06", 4));
    EXPECT_EQ(static_cast<unsigned char>(bytes[end + 10]), 3U);
    // Unpacked, it is the game's own folder.
    EXPECT_NE(bytes.find("Coin Rush/Data/level.json"), std::string::npos);
    EXPECT_NE(bytes.find("Coin Rush/How to play.txt"), std::string::npos);
    EXPECT_NE(bytes.find("Double-click Play."), std::string::npos);
    EXPECT_FALSE(fs::exists(root / "Coin Rush.zip.partial"));

    // Exporting again replaces the zip with the game as it is now.
    { std::ofstream(game / "Data/level.json", std::ios::binary) << "{\"coins\":9}"; }
    const auto second = ZipExportedGame(game, "Double-click Play.\n");
    ASSERT_TRUE(second.Succeeded()) << second.problem;
    bytes = read(second.zip);
    EXPECT_NE(bytes.find("{\"coins\":9}"), std::string::npos);
    EXPECT_EQ(bytes.find("{\"coins\":3}"), std::string::npos);
    int checks = 0;
    const auto cancelled = ZipExportedGame(game, "changed", [&] { return ++checks >= 5; });
    EXPECT_FALSE(cancelled.Succeeded());
    EXPECT_EQ(read(first.zip), bytes);
    for (const auto& entry : fs::directory_iterator(root))
        EXPECT_TRUE(entry.path() == game || entry.path() == first.zip);

    EXPECT_FALSE(ZipExportedGame(root / "missing", "").Succeeded());
    std::error_code ignored;
    fs::remove_all(root, ignored);
}
} // namespace SagaEditor::Tests
