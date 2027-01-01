// SPDX-License-Identifier: MPL-2.0
/// @file StandaloneBuildRecoveryTests.cpp
/// @brief Standalone build tests for capturing, cancelling, recovering, checks
///        and earlier games.

#include "SagaEditor/Standalone/GameExport.h"
#include "StandaloneBuildCoordinatorTestsSupport.h"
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
    // The destination is no longer recorded. Force a timestamp difference
    // instead of relying on the builds falling in different seconds.
    const auto publication = StandaloneDataDirectory(second.outputDirectory) / "StandalonePublication.saga.json";
    auto metadata = nlohmann::json::parse(Read(publication));
    metadata["generatedAtUnixSeconds"] = 0;
    Write(publication, metadata.dump(2) + "\n");
    const auto semantic = StandaloneBuildCoordinator::CompareReproducibility(first, second);
    EXPECT_EQ(semantic.classification,
        ReproducibilityClassification::SemanticContentAddressed);
    ASSERT_FALSE(semantic.differences.empty());
    EXPECT_TRUE(std::all_of(semantic.differences.begin(), semantic.differences.end(),
        [](const auto& difference) { return difference.publicationMetadata; }));

    Write(StandaloneDataDirectory(second.outputDirectory) / "Project/Game.sagaproj", "changed\n");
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
    EXPECT_FALSE(fs::exists(StandaloneDataDirectory(request.outputDirectory) / "Project/Scripts/Game.cs"));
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
        EXPECT_EQ(StandalonePublicationTransaction::InspectDestination(
            request.outputDirectory, request.exportMode, request.distribution),
            StandaloneDestination::RecoveryPending);
        const auto recovered = StandalonePublicationTransaction::RecoverOwned(
            request.outputDirectory);
        ASSERT_TRUE(recovered.Succeeded()) <<
            (recovered.diagnostics.empty() ? "" : recovered.diagnostics.front().message);
        EXPECT_TRUE(recovered.recovered);
        EXPECT_TRUE(fs::is_regular_file(
            StandaloneDataDirectory(request.outputDirectory) / "StandaloneManifest.saga.json"));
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
    EXPECT_EQ(StandalonePublicationTransaction::InspectDestination(
        request.outputDirectory, request.exportMode, request.distribution),
        StandaloneDestination::Unverified);
    EXPECT_TRUE(fs::is_regular_file(transaction / "publish-journal.json"));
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

TEST_F(StandaloneBuildCoordinatorTests, ChecksCollectProblemsWithoutCreatingProfilesOrOutput)
{
    fs::remove(request.buildProfilesPath);
    GameExportSettings settings;
    ASSERT_TRUE(ReadGameExportSettings(project, "Preview", settings).empty());
    settings.exportsRoot = root / "new";
    const GameExportContext context{project, request.source.projectPath, root / "missing", request.toolchain};
    const auto report = InspectGameExport(context, settings);
    EXPECT_FALSE(report.CanExport());
    const auto has = [](const GameExportReport& result, std::string_view label, GameExportSeverity severity)
    {
        for (const auto& check : result.checks)
            if (check.label == label && check.severity == severity) return true;
        return false;
    };
    EXPECT_TRUE(has(report, "Settings", GameExportSeverity::Passed));
    EXPECT_TRUE(has(report, "Packages", GameExportSeverity::Error));
    EXPECT_TRUE(has(report, "Game runtime", GameExportSeverity::Error));
    EXPECT_TRUE(has(report, "Output folder", GameExportSeverity::Passed));
    EXPECT_FALSE(fs::exists(request.buildProfilesPath));
    EXPECT_FALSE(fs::exists(settings.exportsRoot));
    Write(request.buildProfilesPath, R"({"schemaVersion":1,"profiles":[{"id":"demo","kind":"Standalone"}]})");
    const auto original = Hash(request.buildProfilesPath);
    fs::create_directories(settings.exportsRoot / "Preview.zip");
    const auto changed = InspectGameExport(context, settings);
    EXPECT_TRUE(has(changed, "Build profiles", GameExportSeverity::Error));
    EXPECT_TRUE(has(changed, "ZIP", GameExportSeverity::Error));
    EXPECT_EQ(Hash(request.buildProfilesPath), original);
    EXPECT_TRUE(fs::is_empty(settings.exportsRoot / "Preview.zip"));
    EXPECT_FALSE(fs::exists(settings.exportsRoot / "Preview"));
    settings.options.createZip = false;
    settings.exportsRoot = root;
    settings.options.gameName = "project";
    // "project" is reserved as a Windows launcher name. Keep the
    // launcher valid so preflight reaches the source overlap check.
    settings.options.launcherName = "Preview";
    ASSERT_TRUE(CheckGameExportSettings(settings).empty());
    const auto overlaps = InspectGameExport(context, settings);
    EXPECT_TRUE(has(overlaps, "Output folder", GameExportSeverity::Error));
    EXPECT_FALSE(has(overlaps, "ZIP", GameExportSeverity::Error));
}

TEST_F(StandaloneBuildCoordinatorTests, ChecksUseTheSelectedPackagesAndTheEngineBridge)
{
    using Json = nlohmann::json;
    const auto packages = project / "Build/Packages";
    const auto folder = "generations/" + GenerationDirectoryName(generation);
    const auto selected = packages / folder;
    const auto bridge = selected / "bridge.dll";
    Write(bridge, "engine bridge");
    request.toolchain.runtimeBridge = root / "engine-bridge.dll";
    Write(request.toolchain.runtimeBridge, Read(bridge));
    Write(selected / "api_surfaces_v1.json", "{}");
    Write(selected / "SagaPackage.lock", Read(project / "SagaPackage.lock"));
    Write(selected / "csharp_references_v1.json", Json{{"references", Json::array({
        Json{{"resolvedAssemblyLogicalPath", "bridge.dll"}, {"resolvedAssemblyHash", Hash(bridge)}}})}}.dump());
    Json current{{"schemaVersion", 1}, {"generationId", generation},
        {"generationHash", "sha256:" + generation}, {"projectId", "test"},
        {"projectHash", Hash(request.source.projectPath)}, {"graphHash", HashDocumentBytes("graph")}};
    Write(selected / "generation.json", current.dump());
    current["generationManifestPath"] = folder + "/generation.json";
    current["generationManifestHash"] = Hash(selected / "generation.json");
    Write(packages / "manifests/current.json", current.dump());
    fs::remove(request.buildProfilesPath);
    GameExportSettings settings;
    ASSERT_TRUE(ReadGameExportSettings(project, "Test", settings).empty());
    settings.exportsRoot = root / "exports";
    const GameExportContext context{project, request.source.projectPath, request.runtimeExecutable, request.toolchain};
    const auto matches = [&]
    {
        const auto report = InspectGameExport(context, settings);
        for (const auto& check : report.checks)
            if (check.label == "Packages") return check.severity == GameExportSeverity::Passed;
        return false;
    };
    EXPECT_TRUE(matches());
    Write(request.toolchain.runtimeBridge, "a different engine");
    EXPECT_FALSE(matches());
    Write(request.toolchain.runtimeBridge, Read(bridge));
    Write(selected / "SagaPackage.lock", "different lock");
    EXPECT_FALSE(matches());
    Write(selected / "SagaPackage.lock", Read(project / "SagaPackage.lock"));
    EXPECT_TRUE(matches());
    Write(selected / "generation.json", "{}");
    EXPECT_FALSE(matches());
    EXPECT_FALSE(fs::exists(settings.exportsRoot));
}

TEST_F(StandaloneBuildCoordinatorTests, InspectsPreviousGamesWithoutReplacingThem)
{
    const auto inspect = [&]
    {
        return StandalonePublicationTransaction::InspectDestination(
            request.outputDirectory, request.exportMode, request.distribution);
    };
    EXPECT_EQ(inspect(), StandaloneDestination::Available);
    ASSERT_FALSE(fs::exists(request.outputDirectory));
    const auto built = StandaloneBuildCoordinator{}.Build(request,
        [&](const auto& source, const auto& candidate, const auto& build)
        { return Execute(source, candidate, build); });
    ASSERT_TRUE(built.Succeeded());
    EXPECT_EQ(inspect(), StandaloneDestination::Replaceable);
    request.exportMode = GameExportMode::Development;
    EXPECT_EQ(inspect(), StandaloneDestination::ProfileConflict);
    request.exportMode = GameExportMode::Release;
    request.distribution = GameDistribution::Client;
    EXPECT_EQ(inspect(), StandaloneDestination::ProfileConflict);
    Write(request.outputDirectory / "personal.txt", "keep me");
    EXPECT_EQ(inspect(), StandaloneDestination::Unverified);
    EXPECT_EQ(Read(request.outputDirectory / "personal.txt"), "keep me");
    EXPECT_TRUE(fs::exists(built.manifestPath));
}

TEST_F(StandaloneBuildCoordinatorTests, RejectsRootSourceAndSymlinkOutputs)
{
    request.outputDirectory = project;
    auto source = StandaloneBuildCoordinator{}.Build(request);
    ASSERT_FALSE(source.diagnostics.empty());
    EXPECT_EQ(source.diagnostics.front().code, "Build.Output.OverlapsSource");

    std::error_code error;
    request.outputDirectory = project / "Game.sagaproj" / "Demo";
    std::vector<DocumentDiagnostic> issues;
    EXPECT_FALSE(StandaloneBuildCoordinator::CheckOutputPath(request, issues));
    ASSERT_FALSE(issues.empty());
    EXPECT_EQ(issues.front().code, "Build.Output.NotDirectory");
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
    EXPECT_NE(bytes.find("Coin Rush/Data/How to play.txt"), std::string::npos);
    EXPECT_EQ(bytes.find("Coin Rush/How to play.txt"), std::string::npos);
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
