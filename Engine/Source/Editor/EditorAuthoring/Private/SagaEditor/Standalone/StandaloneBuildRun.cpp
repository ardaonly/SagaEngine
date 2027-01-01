// SPDX-License-Identifier: MPL-2.0
/// @file StandaloneBuildRun.cpp
/// @brief Building the standalone game.

#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEditor/Standalone/StandaloneBuildDetail.h"
#include "SagaEditor/Standalone/StandaloneBuildStaging.h"
#include "SagaEditor/Standalone/GameExportSettings.h"
#include "GameExecutableResources.h"
#include "SagaEditor/Standalone/NativeAotCompiler.h"
#include "SagaEditor/Project/GenerationPaths.h"

#include "SagaEditor/Play/PlayPreparationPipeline.h"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"

#include "SagaEngine/Core/Platform/ErrorText.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <exception>
#include <fstream>
#include <initializer_list>
#include <set>
namespace SagaEditor
{
using namespace StandaloneBuildDetail;

StandaloneBuildResult StandaloneBuildCoordinator::Build(
    const StandaloneBuildRequest& request, StandaloneBuildExecutor executor) const
{
    // Export runs off the UI thread and the editor reads the result there.
    // An error must come back as a problem, not as an exception that would
    // pass through Qt and close the editor.
    std::string reason;
    try { return BuildUnguarded(request, std::move(executor)); }
    catch (const std::exception& error) { reason = error.what(); }
    catch (...) { reason = "unknown error"; }
    StandaloneBuildResult result;
    result.snapshot.exportMode = request.exportMode;
    result.snapshot.distribution = request.distribution;
    result.snapshot.packContent = request.packContent;
    result.outputDirectory = request.outputDirectory;
    result.diagnostics.push_back({"Export.Internal.Error",
        "Export stopped because Saga hit an internal error: " + reason,
        request.outputDirectory});
    return result;
}

StandaloneBuildResult StandaloneBuildCoordinator::BuildUnguarded(
    const StandaloneBuildRequest& request, StandaloneBuildExecutor executor) const
{
    StandaloneBuildResult result;
    result.snapshot.exportMode = request.exportMode;
    result.snapshot.distribution = request.distribution;
    result.snapshot.packContent = request.packContent;
    result.outputDirectory = request.outputDirectory;
    const auto launchFile = GameLauncherFile(request.launcherName);
    if (launchFile.empty())
    {
        result.diagnostics.push_back(Diagnostic("Build.Launcher.NameInvalid",
            "Choose a valid, unreserved launch file name.", request.buildProfilesPath));
        return result;
    }
    if (!GameExportOptions::ValidConsoleMode(request.consoleMode))
    {
        result.diagnostics.push_back(Diagnostic("Build.Launcher.ConsoleInvalid",
            "Choose a supported console mode.", request.buildProfilesPath));
        return result;
    }
    auto game = request.identity;
    if (game.title.empty())
        game.title = request.launcherName.empty() ? "Game" : request.launcherName;
    if (const auto issue = CheckGameIdentity(game); !issue.empty())
    {
        result.diagnostics.push_back(Diagnostic("Build.Launcher.IdentityInvalid",
            issue, request.buildProfilesPath));
        return result;
    }
    if (!CheckOutputPath(request, result.diagnostics)) return result;
    result.publicationRecovery =
        StandalonePublicationTransaction::RecoverOwned(request.outputDirectory);
    result.diagnostics.insert(result.diagnostics.end(),
        result.publicationRecovery.diagnostics.begin(),
        result.publicationRecovery.diagnostics.end());
    if (!result.publicationRecovery.Succeeded()) return result;
    Report(request, StandaloneBuildState::Capturing, 0, 0, "Capture snapshot");
    for (unsigned attempt = 0; attempt < std::max(1u, request.captureAttempts); ++attempt)
    {
        result.diagnostics.clear();
        auto captured = Capture(request, result.diagnostics);
        if (captured) { result.snapshot = std::move(*captured); break; }
        if (result.diagnostics.empty() ||
            result.diagnostics.back().code != "Build.Snapshot.GenerationChanged") return result;
    }
    if (result.snapshot.snapshotId.empty()) return result;
    if (request.afterCapture) request.afterCapture();
    if (request.cancellationRequested && request.cancellationRequested())
    { result.state = StandaloneBuildState::Cancelled; return result; }

    const auto staging = StandalonePublicationTransaction::OwnedTransactionDirectory(
        request.outputDirectory, result.snapshot.snapshotId);
    const auto materialized = staging / "src";
    const auto package = staging / "candidate";
    const auto candidate = StandaloneDataDirectory(package);
    std::error_code error;
    if (std::filesystem::exists(staging, error))
    {
        result.diagnostics.push_back(Diagnostic("Build.Staging.Collision",
            "Owned staging directory already exists; no path was removed.", staging));
        return result;
    }
    std::filesystem::create_directories(materialized, error);
    if (error)
    {
        result.diagnostics.push_back(Diagnostic("Build.Staging.CreateFailed",
            SagaEngine::Core::ErrorText(error), staging));
        return result;
    }
    auto cleanup = [&]() { std::error_code ignored; std::filesystem::remove_all(staging, ignored); };
    unsigned copied = 0;
    for (const auto& file : result.snapshot.files)
    {
        if (request.cancellationRequested && request.cancellationRequested())
        { result.state = StandaloneBuildState::Cancelled; cleanup(); return result; }
        const auto destination = materialized / file.snapshotPath;
        std::filesystem::create_directories(destination.parent_path(), error);
        if (error || !file.ownedBytes || !AtomicWriteDocument(destination, *file.ownedBytes,
                result.snapshot.snapshotId, error))
        {
            if (error == std::errc::filename_too_long || TooLongForWindows(destination))
            {
                result.diagnostics.push_back(Diagnostic("Build.Path.TooLong",
                    "This path is longer than Windows allows (260 characters). "
                    "Move the project or the build output to a shorter folder, "
                    "or enable long paths in Windows.", destination));
                cleanup(); return result;
            }
            error = std::make_error_code(std::errc::io_error);
        }
        if (error || HashDocumentFile(destination, error) != file.hash)
        {
            result.diagnostics.push_back(Diagnostic("Build.Materialize.VerificationFailed",
                "A materialized input failed byte verification.", destination));
            cleanup(); return result;
        }
        Report(request, StandaloneBuildState::Materializing, ++copied,
            static_cast<unsigned>(result.snapshot.files.size()),
            file.snapshotPath.generic_string());
    }
    if (!AtomicWriteDocument(materialized / "BuildInputSnapshot.json",
        result.snapshot.canonicalJson, result.snapshot.snapshotId, error))
    { cleanup(); return result; }

    const auto managedStage = staging / "managed-runtime";
    for (const auto& entry : result.snapshot.managedRuntimeClosure.entries)
    {
        const auto destination = managedStage / entry.relativePath;
        std::filesystem::create_directories(destination.parent_path(), error);
        if (error || !entry.ownedBytes || !AtomicWriteDocument(destination, *entry.ownedBytes,
                result.snapshot.snapshotId, error) ||
            HashDocumentFile(destination, error) != entry.hash)
        {
            result.diagnostics.push_back(Diagnostic(
                "Build.Materialize.ClosureVerificationFailed",
                "A captured managed runtime member failed materialization verification.",
                destination));
            cleanup(); return result;
        }
        if (entry.role == ManagedRuntimeClosureRole::Host)
        {
            std::filesystem::permissions(destination,
                std::filesystem::perms::owner_exec |
                std::filesystem::perms::group_exec |
                std::filesystem::perms::others_exec,
                std::filesystem::perm_options::add, error);
            if (error)
            {
                result.diagnostics.push_back(Diagnostic(
                    "Build.Materialize.HostPermissionsFailed", SagaEngine::Core::ErrorText(error), destination));
                cleanup(); return result;
            }
        }
    }
    const auto runtimeName = StandaloneRuntimeFileName();
    const auto capturedRuntime = staging / "native-runtime" / runtimeName;
    std::filesystem::create_directories(capturedRuntime.parent_path(), error);
    if (error || !result.snapshot.runtimeBytes || !AtomicWriteDocument(capturedRuntime,
            *result.snapshot.runtimeBytes, result.snapshot.snapshotId, error))
    {
        result.diagnostics.push_back(Diagnostic("Build.Materialize.RuntimeFailed",
            "The captured native runtime could not be materialized.", capturedRuntime));
        cleanup(); return result;
    }
    const auto writeLibraries = [&](const std::filesystem::path& directory)
    {
        for (const auto& library : result.snapshot.runtimeLibraries)
            if (!library.ownedBytes || !AtomicWriteDocument(directory / library.snapshotPath,
                    *library.ownedBytes, result.snapshot.snapshotId, error))
            {
                result.diagnostics.push_back(Diagnostic("Build.Stage.RuntimeLibraryFailed",
                    "A library the runtime needs could not be staged.",
                    directory / library.snapshotPath));
                return false;
            }
        return true;
    };
    if (!writeLibraries(capturedRuntime.parent_path())) { cleanup(); return result; }
    std::filesystem::permissions(capturedRuntime,
        std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec |
        std::filesystem::perms::others_exec, std::filesystem::perm_options::add, error);
    if (error) { cleanup(); return result; }

    PlaySourceSnapshot source = request.source;
    source.projectRoot = materialized;
    source.projectPath = materialized / std::filesystem::relative(
        request.source.projectPath, request.source.projectRoot);
    source.trackedLockPath = materialized / "SagaPackage.lock";
    source.sources.clear();
    for (const auto& original : request.source.sources)
        source.sources.push_back({original.kind, original.documentId,
            materialized / original.projectRelativePath,
            original.projectRelativePath, original.hash});
    source.workspaceGeneration = 1;
    source.workspaceFence = std::make_shared<const std::atomic_uint64_t>(1);

    Report(request, StandaloneBuildState::Building, 0, 0, "Build materialized snapshot");
    StandaloneBuildRequest capturedRequest = request;
    capturedRequest.runtimeExecutable = capturedRuntime;
    capturedRequest.toolchain.managedRuntime.testStage = managedStage;
    capturedRequest.toolchain.managedRuntime.developerDotnetHost.clear();
    capturedRequest.toolchain.managedRuntime.expectedInventory.clear();
    for (const auto& entry : result.snapshot.managedRuntimeClosure.entries)
        capturedRequest.toolchain.managedRuntime.expectedInventory.emplace(
            entry.relativePath, entry.hash);
    auto execution = (executor ? executor : DefaultExecute)(
        source, candidate, capturedRequest);
    if (!execution.passed)
    {
        result.state = execution.cancelled ? StandaloneBuildState::Cancelled
                                           : StandaloneBuildState::Failed;
        result.diagnostics = std::move(execution.diagnostics);
        // Point problems at the creator's own files, not the staging copy.
        for (auto& diagnostic : result.diagnostics)
        {
            if (diagnostic.path.empty()) continue;
            const auto inside = diagnostic.path.lexically_normal().lexically_relative(
                materialized.lexically_normal());
            if (!inside.empty() && *inside.begin() != "..")
                diagnostic.path = request.source.projectRoot / inside;
        }
        cleanup(); return result;
    }
    const bool development = request.exportMode == GameExportMode::Development;
    if (request.packContent && execution.localEnvelopePath.empty())
    {
        result.diagnostics.push_back(Diagnostic("Build.Content.Missing",
            "The game content could not be packaged without a launch envelope."));
        cleanup(); return result;
    }
    if (development && execution.localEnvelopePath.empty())
    {
        result.diagnostics.push_back(Diagnostic("Build.Development.EnvelopeMissing",
            "The development game needs a verified launch envelope."));
        cleanup(); return result;
    }
    if (!development && !CompileGameCodeAhead(ManagedToolRuntime(request.toolchain.managedRuntime)
            .Resolve(ManagedToolId::Script).trustedRoot, staging / "aot", execution, request,
            result.nativeGameCode, result.nativeGameCodeNotice,
            result.nativeGameCodeNeedsCppTools, result.diagnostics))
    {
        result.state = request.cancellationRequested && request.cancellationRequested()
            ? StandaloneBuildState::Cancelled : StandaloneBuildState::Failed;
        cleanup(); return result;
    }
    // The published game carries only what the runtime reads: the prepared
    // play session and the files its launch envelope names. Sources, source
    // maps, block projections, scenes, the project manifest and build
    // settings stay behind.
    if (!PublishRuntimeClosure(materialized, execution, candidate / "Project", request.packContent, error))
    {
        result.diagnostics.push_back(Diagnostic("Build.Stage.CopyFailed",
            error ? SagaEngine::Core::ErrorText(error) : "The prepared play session could not be published.",
            candidate));
        cleanup(); return result;
    }
    const auto publishedRuntime = candidate / "bin" / runtimeName;
    std::filesystem::create_directories(candidate / "bin", error);
    if (!result.snapshot.runtimeBytes || !AtomicWriteDocument(
            publishedRuntime, *result.snapshot.runtimeBytes,
            result.snapshot.snapshotId, error))
    {
        result.diagnostics.push_back(Diagnostic("Build.Stage.RuntimeCopyFailed", SagaEngine::Core::ErrorText(error)));
        cleanup(); return result;
    }
    if (!writeLibraries(candidate / "bin")) { cleanup(); return result; }
    std::filesystem::permissions(publishedRuntime,
        std::filesystem::perms::owner_exec |
        std::filesystem::perms::group_exec |
        std::filesystem::perms::others_exec,
        std::filesystem::perm_options::add, error);
    if (error)
    {
        result.diagnostics.push_back(Diagnostic(
            "Build.Stage.RuntimePermissionsFailed", SagaEngine::Core::ErrorText(error)));
        cleanup(); return result;
    }

    // The published build must run without the engine checkout or a
    // machine-global .NET: carry the captured private runtime beside it.
    // Game code compiled to machine code needs no .NET at all.
    const auto capturedDotnet = managedStage / "runtime/dotnet";
    if (!result.nativeGameCode && (!std::filesystem::is_directory(capturedDotnet, error) ||
        !CopyTree(capturedDotnet, candidate / "runtime/dotnet", error)))
    {
        result.diagnostics.push_back(Diagnostic("Build.Stage.ManagedRuntimeCopyFailed",
            "The captured private .NET runtime could not be staged: " + SagaEngine::Core::ErrorText(error),
            candidate / "runtime/dotnet"));
        cleanup(); return result;
    }
    error.clear();

    if (!execution.localEnvelopePath.empty())
    {
        const auto envelopeRelative = std::filesystem::relative(
            execution.localEnvelopePath, materialized, error);
        const auto stagedEnvelope = candidate / "Project" / envelopeRelative;
        nlohmann::json envelope;
        if (error || !ReadJson(stagedEnvelope, envelope))
        {
            result.diagnostics.push_back(Diagnostic("Build.Stage.EnvelopeInvalid",
                "The prepared local launch envelope is missing or invalid.", stagedEnvelope));
            cleanup(); return result;
        }
        if (development)
        {
            Report(request, StandaloneBuildState::Building, 0, 0, "Verify C# debug symbols");
            if (!StageDevelopment(materialized, candidate / "Project", envelopeRelative,
                                  result.snapshot, execution, envelope, error))
            {
                result.diagnostics.push_back(Diagnostic("Build.Development.SymbolsInvalid",
                    error ? SagaEngine::Core::ErrorText(error) :
                        "The game assembly or its portable debug symbols are missing or changed.",
                    execution.scriptSymbols));
                cleanup(); return result;
            }
        }
        Report(request, StandaloneBuildState::Building, 0, 0,
            request.packContent ? "Pack and verify game content" : "Check loose game content");
        if (!StageContent(candidate / "Project", execution, envelope, result, error,
                          request.cancellationRequested))
        {
            if (request.cancellationRequested && request.cancellationRequested())
            {
                result.state = StandaloneBuildState::Cancelled;
                cleanup(); return result;
            }
            result.diagnostics.push_back(Diagnostic("Build.Content.Invalid",
                error ? SagaEngine::Core::ErrorText(error) :
                    "Cooked content is missing, changed, or exceeds the pack limits. Check the project or export loose files.",
                request.buildProfilesPath));
            cleanup(); return result;
        }
        const auto envelopeDirectory = execution.localEnvelopePath.parent_path();
        const auto runtimeRelative = (std::filesystem::path("bin") / runtimeName)
            .lexically_relative(std::filesystem::path("Project") /
                envelopeRelative.parent_path()).generic_string();
        RelativizeEnvelopePaths(envelope, materialized, envelopeDirectory,
            capturedRuntime, runtimeRelative);
        if (IncludesServer(request.distribution))
        {
            // A host and a local player can use the same export simultaneously.
            auto serverEnvelope = envelope;
            serverEnvelope["stopPath"] = "../stop-server-v1.json";
            const auto bytes = serverEnvelope.dump(2) + "\n";
            const auto path = stagedEnvelope.parent_path() / "server-launch-v1.json";
            if (!AtomicWriteDocument(path, bytes, result.snapshot.snapshotId, error))
            {
                result.diagnostics.push_back(Diagnostic("Build.Stage.ServerEnvelopeFailed",
                    SagaEngine::Core::ErrorText(error), path));
                cleanup(); return result;
            }
            execution.hashes["serverEnvelope"] = HashDocumentBytes(bytes);
        }
        const auto localBytes = envelope.dump(2) + "\n";
        execution.hashes["localEnvelope"] = HashDocumentBytes(localBytes);
        if (!AtomicWriteDocument(stagedEnvelope, localBytes,
            result.snapshot.snapshotId, error))
        {
            result.diagnostics.push_back(Diagnostic("Build.Stage.EnvelopeWriteFailed",
                SagaEngine::Core::ErrorText(error), stagedEnvelope)); cleanup(); return result;
        }
    }

    result.launcherFile = launchFile;
    result.playSessionId = source.playSessionId;
    result.title = game.title;
    result.consoleMode = request.consoleMode;
    result.artifactHashes = execution.hashes;
    result.artifactHashes["executable"] = HashDocumentFile(publishedRuntime, error);
    result.artifactHashes["snapshot"] = result.snapshot.snapshotId;
    if (error || result.artifactHashes["executable"] != result.snapshot.runtimeHash)
    {
        result.diagnostics.push_back(Diagnostic("Build.Verify.RuntimeHashMismatch",
            "Published runtime hash changed.")); cleanup(); return result;
    }
    // All run paths are relative to the directory containing StandaloneRun.
    const auto envelopeFromRoot = "Project/Build/Editor/Play/" + source.playSessionId +
        "/Transport/local-launch-envelope-v1.json";
    Json run = {{"arguments", Json::array({"--play-envelope", envelopeFromRoot})},
        {"exportMode", GameExportModeName(request.exportMode)},
        {"distribution", DistributionName(request.distribution)},
        {"packContent", request.packContent},
        {"scriptBackend", result.nativeGameCode ? "NativeAOT" : "Managed"},
        {"title", game.title}, {"version", game.version}, {"company", game.company},
        {"executable", "bin/" + runtimeName.string()}, {"schemaVersion", 1}};
#ifdef _WIN32
    run["consoleMode"] = request.consoleMode;
    if (!game.iconPng.empty()) run["iconExecutable"] = SagaEngine::Core::PathToUtf8(launchFile);
    const std::string launcher(WindowsGameLauncher());
    if (!launcher.starts_with("MZ") || !AtomicWriteDocument(package / launchFile, launcher,
            result.snapshot.snapshotId, error))
    {
        result.diagnostics.push_back(Diagnostic("Build.Stage.LauncherFailed",
            "Could not write the Windows game launcher.", package / launchFile));
        cleanup(); return result;
    }
    if (const auto issue = WriteGameResources(package / launchFile, game); !issue.empty())
    {
        result.diagnostics.push_back(Diagnostic("Build.Stage.LauncherResourcesFailed", issue,
            package / launchFile));
        cleanup(); return result;
    }
#else
    const auto launcher = UnixLauncher(request.distribution, envelopeFromRoot);
    if (!AtomicWriteDocument(package / launchFile, launcher,
            result.snapshot.snapshotId, error))
    {
        result.diagnostics.push_back(Diagnostic("Build.Stage.LauncherFailed",
            "Could not write the Linux game launcher.", package / launchFile));
        cleanup(); return result;
    }
    std::filesystem::permissions(package / launchFile,
        std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec |
        std::filesystem::perms::others_exec, std::filesystem::perm_options::add, error);
    if (error)
    {
        result.diagnostics.push_back(Diagnostic(
            "Build.Stage.LauncherPermissionsFailed", SagaEngine::Core::ErrorText(error), package / launchFile));
        cleanup(); return result;
    }
#endif
    result.artifactHashes["launcher"] = HashDocumentFile(package / launchFile, error);
    if (error || result.artifactHashes["launcher"].empty())
    {
        result.diagnostics.push_back(Diagnostic("Build.Verify.LauncherUnreadable",
            "Could not verify the completed game launcher.", package / launchFile));
        cleanup(); return result;
    }
    const auto runBytes = run.dump(2) + "\n";
    if (!AtomicWriteDocument(candidate / "StandaloneRun.saga.json",
            runBytes, result.snapshot.snapshotId, error))
    {
        result.diagnostics.push_back(Diagnostic("Build.Stage.RunFailed",
            "Could not write the game launch settings.", candidate));
        cleanup(); return result;
    }
    result.artifactHashes["run"] = HashDocumentBytes(runBytes);
    const auto distributionFiles = DistributionFiles(request,
        "Project/Build/Editor/Play/" + source.playSessionId + "/Transport/server-launch-v1.json",
        "Project/Build/Editor/Play/" + source.playSessionId + "/stop-server-v1.json",
        runtimeName);
    for (const auto& file : distributionFiles)
        if (file.path == "Server/start-server.sh")
            result.artifactHashes["serverScript"] = HashDocumentBytes(file.text);
    Json identity = {{"artifacts", result.artifactHashes},
        {"exportMode", GameExportModeName(request.exportMode)},
        {"distribution", DistributionName(request.distribution)},
        {"packContent", request.packContent},
        {"configuration", result.snapshot.configuration},
        // The snapshot id stands for the inputs: their names stay home too.
        {"profileHash", result.snapshot.profileHash}, {"profileId", result.snapshot.profileId},
        {"runtimeIdentifier", result.snapshot.runtimeIdentifier}, {"schemaVersion", 1},
        {"snapshotId", result.snapshot.snapshotId}, {"target", result.snapshot.target}};
    identity["launcher"] = SagaEngine::Core::PathToUtf8(launchFile);
    const auto identityBytes = identity.dump() + "\n";
    result.manifestHash = ContentId(identityBytes);
    const auto generatedAt = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    Json manifest = {{"contentIdentity", identity},
        {"contentIdentityHash", result.manifestHash}, {"schemaVersion", 1}};
    if (!AtomicWriteDocument(candidate / "StandaloneManifest.saga.json",
        manifest.dump(2) + "\n", result.snapshot.snapshotId, error))
    { cleanup(); return result; }
    Json publicationMetadata = {{"destination", "."},
        {"generatedAtUnixSeconds", generatedAt}, {"schemaVersion", 1},
        {"snapshotId", result.snapshot.snapshotId}};
    if (!AtomicWriteDocument(candidate / "StandalonePublication.saga.json",
        publicationMetadata.dump(2) + "\n", result.snapshot.snapshotId, error))
    { cleanup(); return result; }
    // Keep multiplayer utilities beside the relative paths they use.
    for (const auto& file : distributionFiles)
    {
        const auto path = candidate / file.path;
        std::filesystem::create_directories(path.parent_path(), error);
        if (error || !AtomicWriteDocument(path, file.text, result.snapshot.snapshotId, error))
        {
            result.diagnostics.push_back(Diagnostic("Build.Stage.ServerFolderFailed",
                error ? SagaEngine::Core::ErrorText(error) :
                        std::string("The server launcher could not be written."), path));
            cleanup(); return result;
        }
        if (!file.executable) continue;
        std::filesystem::permissions(path,
            std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec |
            std::filesystem::perms::others_exec, std::filesystem::perm_options::add, error);
        if (error)
        {
            result.diagnostics.push_back(Diagnostic(
                "Build.Stage.LauncherPermissionsFailed", SagaEngine::Core::ErrorText(error), path));
            cleanup(); return result;
        }
    }

#ifdef _WIN32
    // Reuse the branded GUI bootstrapper. Its location selects its role.
    std::vector<std::filesystem::path> helpers;
    if (request.distribution == GameDistribution::GameAndServer)
    {
        helpers.push_back(candidate / StandaloneJoinFileName());
        helpers.push_back(package / StandaloneServerLauncherPath());
    }
    if (IncludesServer(request.distribution))
        helpers.push_back(candidate / "Server/Stop Server.exe");
    for (const auto& helper : helpers)
    {
        if (!std::filesystem::copy_file(package / launchFile, helper, error) ||
            HashDocumentFile(helper, error) != result.artifactHashes.at("launcher") || error)
        {
            result.diagnostics.push_back(Diagnostic("Build.Stage.UtilityFailed",
                "Could not copy or verify a multiplayer launcher.", helper));
            cleanup(); return result;
        }
    }
#endif

    if (!MeasureDistribution(package, result))
    {
        result.diagnostics.push_back(Diagnostic("Build.Stage.MeasureFailed",
            "The staged game files could not be measured.", package));
        cleanup(); return result;
    }
    if (request.beforePublish) request.beforePublish();
    if (request.cancellationRequested && request.cancellationRequested())
    { result.state = StandaloneBuildState::Cancelled; cleanup(); return result; }
    Report(request, StandaloneBuildState::Publishing, 0, 0, "Publish verified output");
    auto publication = StandalonePublicationTransaction::Publish({staging, package,
        request.outputDirectory, result.snapshot.snapshotId, result.manifestHash,
        request.publicationAllowed, request.publicationTransitionAllowed});
    result.preservedPreviousOutput = publication.preservedPreviousOutput;
    result.publicationRecovery = std::move(publication.recovery);
    result.diagnostics.insert(result.diagnostics.end(), publication.diagnostics.begin(),
        publication.diagnostics.end());
    if (!publication.published)
    {
        if (publication.cancelled) result.state = StandaloneBuildState::Cancelled;
        return result;
    }
    result.published = true;
    result.state = StandaloneBuildState::Succeeded;
    result.manifestPath = StandaloneDataDirectory(request.outputDirectory) / "StandaloneManifest.saga.json";
    cleanup();
    Report(request, StandaloneBuildState::Succeeded, 1, 1,
        "Standalone build published");
    return result;
}

} // namespace SagaEditor
