// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEditor/Standalone/StandaloneBuildDetail.h"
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

bool StandaloneBuildCoordinator::CheckOutputPath(
    const StandaloneBuildRequest& request,
    std::vector<DocumentDiagnostic>& diagnostics)
{
    if (request.outputDirectory.empty() || request.outputDirectory.filename().empty() ||
        request.outputDirectory.filename() == "." || request.outputDirectory.filename() == ".." ||
        request.outputDirectory == request.outputDirectory.root_path())
    {
        diagnostics.push_back(Diagnostic("Build.Output.UnsafeRoot",
            "Standalone output must be a specific non-root directory."));
        return false;
    }
    std::error_code error;
    const auto invalid = [&](const std::filesystem::path& path)
    {
        diagnostics.push_back(Diagnostic("Build.Output.Inaccessible",
            "Cannot inspect the output or project folder. Check its location and permissions.", path));
        return false;
    };
    const auto absolute = std::filesystem::absolute(request.outputDirectory, error);
    if (error) return invalid(request.outputDirectory);
    // Walk the original spelling before canonicalization can erase an alias.
    auto cursor = absolute.root_path();
    for (const auto& part : absolute.relative_path())
    {
        cursor /= part;
        const auto status = std::filesystem::symlink_status(cursor, error);
        if (error && status.type() != std::filesystem::file_type::not_found) return invalid(cursor);
        if (std::filesystem::is_symlink(status))
        {
            diagnostics.push_back(Diagnostic("Build.Output.SymlinkEscape",
                "Choose an output path without symbolic links.", cursor));
            return false;
        }
        if (std::filesystem::exists(status) && !std::filesystem::is_directory(status))
        {
            diagnostics.push_back(Diagnostic("Build.Output.NotDirectory",
                "A file occupies part of the output path. Choose another folder or game name.", cursor));
            return false;
        }
    }
    const auto output = std::filesystem::weakly_canonical(absolute, error);
    if (error) return invalid(absolute);
    const auto project = std::filesystem::weakly_canonical(request.source.projectRoot, error);
    if (error) return invalid(request.source.projectRoot);
    const auto repository = std::filesystem::weakly_canonical(
        request.toolchain.engineRoot.empty() ? request.source.projectRoot.parent_path()
                                             : request.toolchain.engineRoot, error);
    if (error || output == project || output == repository || Contained(output, project) ||
        Contained(output, request.source.projectPath))
    {
        diagnostics.push_back(Diagnostic("Build.Output.OverlapsSource",
            "Standalone output may not be the repository, project, or a source path.", output));
        return false;
    }
    return true;
}

std::filesystem::path StandaloneDataDirectory(const std::filesystem::path& root)
{
    return root / "Data";
}

std::filesystem::path StandaloneRuntimeFileName()
{
#ifdef _WIN32
    return "SagaRuntime.exe";
#else
    return "SagaRuntime";
#endif
}

std::filesystem::path StandaloneLauncherFileName()
{
    return GameLauncherFile({});
}

std::filesystem::path StandaloneJoinFileName()
{
#ifdef _WIN32
    return "Join.exe";
#else
    return "join";
#endif
}

std::filesystem::path StandaloneServerLauncherPath()
{
#ifdef _WIN32
    return StandaloneDataDirectory({}) / "Server/Start Server.exe";
#else
    return StandaloneDataDirectory({}) / "Server/start-server.sh";
#endif
}

std::string ReproducibilityComparison::Name() const
{
    switch (classification)
    {
    case ReproducibilityClassification::NotComparable: return "not-comparable";
    case ReproducibilityClassification::ByteReproducible: return "byte-reproducible";
    case ReproducibilityClassification::SemanticContentAddressed:
        return "semantic-content-addressed";
    case ReproducibilityClassification::NonReproducible: return "non-reproducible";
    }
    return "not-comparable";
}

std::string StandaloneBuildCoordinator::SerializeReport(
    const StandaloneBuildResult& result)
{
    const auto buildState = [](StandaloneBuildState state)
    {
        switch (state)
        {
        case StandaloneBuildState::Idle: return "Idle";
        case StandaloneBuildState::Capturing: return "Capturing";
        case StandaloneBuildState::Materializing: return "Materializing";
        case StandaloneBuildState::Building: return "Building";
        case StandaloneBuildState::Verifying: return "Verifying";
        case StandaloneBuildState::Publishing: return "Publishing";
        case StandaloneBuildState::Succeeded: return "Succeeded";
        case StandaloneBuildState::Failed: return "Failed";
        case StandaloneBuildState::Cancelled: return "Cancelled";
        }
        return "Failed";
    };
    const auto recoveryState = [](StandalonePublicationRecoveryState state)
    {
        switch (state)
        {
        case StandalonePublicationRecoveryState::None: return "None";
        case StandalonePublicationRecoveryState::CandidatePublished: return "CandidatePublished";
        case StandalonePublicationRecoveryState::PreviousRestored: return "PreviousRestored";
        case StandalonePublicationRecoveryState::Completed: return "Completed";
        case StandalonePublicationRecoveryState::FailedClosed: return "FailedClosed";
        }
        return "FailedClosed";
    };
    const auto cancellation = [](StandalonePublicationCancellationOutcome state)
    {
        switch (state)
        {
        case StandalonePublicationCancellationOutcome::None: return "None";
        case StandalonePublicationCancellationOutcome::BeforeCandidatePublication:
            return "BeforeCandidatePublication";
        case StandalonePublicationCancellationOutcome::PreviousOutputRestored:
            return "PreviousOutputRestored";
        case StandalonePublicationCancellationOutcome::EvidenceRetained:
            return "EvidenceRetained";
        }
        return "EvidenceRetained";
    };
    Json diagnostics = Json::array();
    for (const auto& diagnostic : result.diagnostics)
        diagnostics.push_back({{"code", diagnostic.code}, {"message", diagnostic.message},
            {"path", SagaEngine::Core::PathToUtf8(diagnostic.path)}});
    return Json{{"buildState", buildState(result.state)},
        {"exportMode", GameExportModeName(result.snapshot.exportMode)},
        {"distribution", DistributionName(result.snapshot.distribution)},
        {"packContent", result.snapshot.packContent},
        {"size", {{"contentObjects", result.contentObjects}, {"contentBytes", result.contentBytes},
            {"packBytes", result.packBytes}, {"totalBytes", result.totalBytes}, {"files", result.totalFiles}}},
        {"scriptBackend", !result.published ? "None" : result.nativeGameCode ? "NativeAOT" : "Managed"},
        {"diagnostics", std::move(diagnostics)},
        {"managedRuntimeClosure", {{"entryCount",
            result.snapshot.managedRuntimeClosure.entries.size()},
            {"hash", result.snapshot.managedRuntimeClosure.hash}}},
        {"manifestHash", result.manifestHash}, {"output", SagaEngine::Core::PathToUtf8(result.outputDirectory)},
        {"publicationRecovery", {
            {"cancellation", cancellation(
                result.publicationRecovery.cancellationOutcome)},
            {"preservedPreviousOutput",
                result.publicationRecovery.preservedPreviousOutput},
            {"recovered", result.publicationRecovery.recovered},
            {"retainedEvidence", result.publicationRecovery.retainedEvidence},
            {"state", recoveryState(result.publicationRecovery.state)},
            {"terminalFailure", result.publicationRecovery.terminalFailure}}},
        {"published", result.published}, {"schemaVersion", 2},
        {"snapshot", {{"id", result.snapshot.snapshotId},
            {"schemaVersion", result.snapshot.schemaVersion}}}}.dump() + "\n";
}

ReproducibilityComparison StandaloneBuildCoordinator::CompareReproducibility(
    const StandaloneBuildResult& first, const StandaloneBuildResult& second)
{
    ReproducibilityComparison comparison;
    if (!first.Succeeded() || !second.Succeeded() ||
        first.snapshot.snapshotId != second.snapshot.snapshotId) return comparison;
    std::map<std::filesystem::path, std::string> firstFiles, secondFiles;
    auto inventory = [](const std::filesystem::path& root,
                        std::map<std::filesystem::path, std::string>& output)
    {
        std::error_code error;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, error))
        {
            if (error || entry.is_symlink()) return false;
            if (!entry.is_regular_file()) continue;
            const auto relative = std::filesystem::relative(entry.path(), root, error);
            const auto hash = error ? std::string{} : HashDocumentFile(entry.path(), error);
            if (error) return false;
            output[relative] = hash;
        }
        return true;
    };
    if (!inventory(first.outputDirectory, firstFiles) ||
        !inventory(second.outputDirectory, secondFiles)) return comparison;
    std::set<std::filesystem::path> paths;
    for (const auto& [path, _] : firstFiles) paths.insert(path);
    for (const auto& [path, _] : secondFiles) paths.insert(path);
    const auto publicationLocal = [](const std::filesystem::path& path)
    {
        const auto text = SagaEngine::Core::GenericPathToUtf8(path);
        return path == StandaloneDataDirectory({}) / "StandalonePublication.saga.json" ||
            text.ends_with("/local-launch-envelope-v1.json") ||
            text.ends_with("/runtime-launch-v2.json");
    };
    for (const auto& path : paths)
    {
        const auto firstFound = firstFiles.find(path);
        const auto secondFound = secondFiles.find(path);
        const auto firstHash = firstFound == firstFiles.end() ? "missing" : firstFound->second;
        const auto secondHash = secondFound == secondFiles.end() ? "missing" : secondFound->second;
        if (firstHash != secondHash)
            comparison.differences.push_back(
                {path, firstHash, secondHash, publicationLocal(path)});
    }
    if (comparison.differences.empty())
        comparison.classification = ReproducibilityClassification::ByteReproducible;
    else if (std::all_of(comparison.differences.begin(), comparison.differences.end(),
        [](const auto& difference) { return difference.publicationMetadata; }))
        comparison.classification =
            ReproducibilityClassification::SemanticContentAddressed;
    else comparison.classification = ReproducibilityClassification::NonReproducible;
    return comparison;
}

} // namespace SagaEditor
