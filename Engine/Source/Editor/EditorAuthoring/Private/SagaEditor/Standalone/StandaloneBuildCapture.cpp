// SPDX-License-Identifier: MPL-2.0
/// @file StandaloneBuildCapture.cpp
/// @brief Capturing what a standalone build will ship before it is built.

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

namespace
{

bool IsHash(std::string_view value)
{
    if (value.starts_with("sha256:")) value.remove_prefix(7);
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char character)
    { return (character >= '0' && character <= '9') ||
             (character >= 'a' && character <= 'f'); });
}

std::string Lowercase(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character)
    { return static_cast<char>(std::tolower(character)); });
    return text;
}

/// Lists the managed tool runtime's own files under its trusted root, sorted:
/// its top-level files and the runtime, tools and licenses folders. An
/// installed product's root also holds the editor, samples and content, which
/// belong to neither the tools nor a published game. False on a symlink, an
/// unreadable entry or a special file inside the closure.
bool InventoryManagedClosure(const std::filesystem::path& root,
                             std::vector<std::filesystem::path>& files)
{
    std::error_code error;
    std::filesystem::recursive_directory_iterator it(root, error), end;
    for (; !error && it != end; it.increment(error))
    {
        if (it->is_symlink()) return false;
        if (it.depth() == 0 && it->is_directory())
        {
            const auto top = Lowercase(it->path().filename().string());
            if (top != "runtime" && top != "tools" && top != "licenses")
                it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory()) continue;
        if (!it->is_regular_file()) return false;
        files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    return !error;
}

/// A library beside the runtime that the runtime needs on a player's machine.
/// Qt belongs to the editor that may share the folder, not to the game.
bool ShipsBesideRuntime(const std::filesystem::path& path)
{
#ifdef _WIN32
    const auto name = Lowercase(path.filename().string());
    return Lowercase(path.extension().string()) == ".dll" && !name.starts_with("qt");
#else
    (void)path;
    return false;
#endif
}

Json SnapshotJson(const BuildInputSnapshot& snapshot)
{
    Json files = Json::array();
    for (const auto& file : snapshot.files)
        files.push_back({{"hash", file.hash},
            {"path", file.snapshotPath.generic_string()}, {"size", file.size}});
    Json closureEntries = Json::array();
    const auto roleName = [](ManagedRuntimeClosureRole role)
    {
        switch (role)
        {
        case ManagedRuntimeClosureRole::Manifest: return "manifest";
        case ManagedRuntimeClosureRole::Host: return "host";
        case ManagedRuntimeClosureRole::HostFxr: return "hostfxr";
        case ManagedRuntimeClosureRole::HostPolicy: return "hostpolicy";
        case ManagedRuntimeClosureRole::Framework: return "framework";
        case ManagedRuntimeClosureRole::Tool: return "tool";
        case ManagedRuntimeClosureRole::AdjacentAsset: return "adjacent-asset";
        }
        return "adjacent-asset";
    };
    for (const auto& entry : snapshot.managedRuntimeClosure.entries)
        closureEntries.push_back({{"frameworkVersion", entry.frameworkVersion},
            {"hash", entry.hash}, {"path", entry.relativePath.generic_string()},
            {"resolutionMode", static_cast<int>(entry.resolutionMode)},
            {"rid", entry.runtimeIdentifier}, {"role", roleName(entry.role)},
            {"size", entry.size}});
    Json json = {{"configuration", snapshot.configuration}, {"files", std::move(files)},
        {"exportMode", GameExportModeName(snapshot.exportMode)},
        {"distribution", DistributionName(snapshot.distribution)},
        {"packContent", snapshot.packContent},
        {"server", {{"port", snapshot.server.port}, {"maxPlayers", snapshot.server.maxPlayers},
            {"playerRange", snapshot.server.playerRange}, {"openPort", snapshot.server.openPort}}},
        {"lockHash", snapshot.lockHash},
        {"managedRuntimeClosure", {{"entries", std::move(closureEntries)},
            {"hash", snapshot.managedRuntimeClosure.hash}}},
        {"packageGenerationHash", snapshot.packageGenerationHash},
        {"packageGenerationId", snapshot.packageGenerationId},
        {"packageGraphHash", snapshot.packageGraphHash},
        {"profileHash", snapshot.profileHash}, {"profileId", snapshot.profileId},
        {"projectHash", snapshot.projectHash}, {"projectId", snapshot.projectId},
        {"runtimeHash", snapshot.runtimeHash},
        {"runtimeIdentifier", snapshot.runtimeIdentifier}, {"schemaVersion", 2},
        {"target", snapshot.target}, {"toolHashes", snapshot.toolHashes}};
    if (snapshot.runtimeLibraries.empty()) return json;
    Json libraries = Json::array();
    for (const auto& library : snapshot.runtimeLibraries)
        libraries.push_back({{"hash", library.hash},
            {"path", library.snapshotPath.generic_string()}, {"size", library.size}});
    json["runtimeLibraries"] = std::move(libraries);
    return json;
}

bool AddFile(BuildInputSnapshot& snapshot, const std::filesystem::path& source,
             const std::filesystem::path& relative,
             std::set<std::filesystem::path>& seen,
             std::vector<DocumentDiagnostic>& diagnostics)
{
    const auto normalized = relative.lexically_normal();
    if (normalized.empty() || normalized.is_absolute() || *normalized.begin() == "..")
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.InputEscape",
            "A build input escaped the project snapshot.", source));
        return false;
    }
    if (!seen.insert(normalized).second)
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.InputDuplicate",
            "Two standalone inputs resolve to the same snapshot path.", source));
        return false;
    }
    std::error_code error;
    if (std::filesystem::is_symlink(source, error) ||
        !std::filesystem::is_regular_file(source, error))
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.InputAlias",
            "Standalone inputs must be regular non-aliased files.", source));
        return false;
    }
    auto bytes = ReadDocumentBytes(source, error);
    const auto hash = error ? std::string{} : HashDocumentBytes(bytes);
    if (error || hash.empty())
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.InputUnreadable",
            "A required standalone input could not be read.", source));
        return false;
    }
    snapshot.files.push_back({source, normalized, hash, bytes.size(),
        std::make_shared<const std::string>(std::move(bytes))});
    return true;
}

} // namespace

std::optional<BuildInputSnapshot> StandaloneBuildCoordinator::Capture(
    const StandaloneBuildRequest& request,
    std::vector<DocumentDiagnostic>& diagnostics)
{
    if (!request.server.Valid() || !*DistributionName(request.distribution))
    {
        diagnostics.push_back(Diagnostic("Build.Distribution.Invalid",
            "Choose a valid game distribution and server settings."));
        return std::nullopt;
    }
    if (request.profileId.empty() || !IsHash(request.profileHash) ||
        request.runtimeExecutable.empty() || request.runtimeIdentifier.empty())
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.InvalidRequest",
            "A verified profile, RID, and private SagaRuntime are required."));
        return std::nullopt;
    }
    auto freshness = VerifyPlaySourceSnapshot(request.source);
    if (!freshness.empty()) { diagnostics = std::move(freshness); return std::nullopt; }
    std::error_code rootError;
    if (std::filesystem::is_symlink(request.source.projectRoot, rootError) ||
        !std::filesystem::is_directory(request.source.projectRoot, rootError) ||
        !Contained(request.source.projectRoot, request.source.projectPath) ||
        !Contained(request.source.projectRoot, request.source.trackedLockPath) ||
        !Contained(request.source.projectRoot, request.buildProfilesPath) ||
        std::any_of(request.source.sources.begin(), request.source.sources.end(),
            [&](const auto& source)
            { return !Contained(request.source.projectRoot, source.path); }))
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.ProjectInputEscape",
            "Project snapshot inputs must be regular files inside one real project root.",
            request.source.projectRoot));
        return std::nullopt;
    }

    BuildInputSnapshot snapshot;
    snapshot.projectId = request.source.projectId;
    snapshot.projectHash = request.source.projectHash;
    snapshot.lockHash = request.source.trackedLockHash;
    snapshot.profileId = request.profileId;
    snapshot.profileHash = request.profileHash;
    snapshot.exportMode = request.exportMode;
    snapshot.distribution = request.distribution;
    snapshot.packContent = request.packContent;
    snapshot.server = request.server;
    snapshot.target = request.target;
    snapshot.runtimeIdentifier = request.runtimeIdentifier;
    snapshot.configuration = request.configuration;
    std::error_code error;
    if (std::filesystem::is_symlink(request.runtimeExecutable, error) ||
        !std::filesystem::is_regular_file(request.runtimeExecutable, error))
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.RuntimeMissing",
            "The selected private SagaRuntime must be a regular non-aliased file.",
            request.runtimeExecutable));
        return std::nullopt;
    }
    auto runtimeBytes = ReadDocumentBytes(request.runtimeExecutable, error);
    snapshot.runtimeHash = error ? std::string{} : HashDocumentBytes(runtimeBytes);
    if (error)
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.RuntimeMissing",
            "The selected private SagaRuntime is missing.", request.runtimeExecutable));
        return std::nullopt;
    }
    snapshot.runtimeBytes =
        std::make_shared<const std::string>(std::move(runtimeBytes));
    std::vector<std::filesystem::path> libraries;
    for (const auto& entry : std::filesystem::directory_iterator(
             request.runtimeExecutable.parent_path(), error))
        if (entry.is_regular_file() && !entry.is_symlink() && ShipsBesideRuntime(entry.path()))
            libraries.push_back(entry.path());
    std::sort(libraries.begin(), libraries.end());
    for (const auto& library : libraries)
    {
        auto bytes = error ? std::string{} : ReadDocumentBytes(library, error);
        if (error)
        {
            diagnostics.push_back(Diagnostic("Build.Snapshot.RuntimeLibraryUnreadable",
                "A library the runtime needs could not be read.", library));
            return std::nullopt;
        }
        snapshot.runtimeLibraries.push_back({library, library.filename(),
            HashDocumentBytes(bytes), bytes.size(),
            std::make_shared<const std::string>(std::move(bytes))});
    }
    error.clear();
    ManagedToolRuntime managed(request.toolchain.managedRuntime);
    std::filesystem::path closureRoot;
    ManagedToolDescriptor closureDescriptor;
    for (const auto id : {ManagedToolId::ProjectKit, ManagedToolId::Script,
                          ManagedToolId::Packager})
    {
        const auto descriptor = managed.Resolve(id);
        if (descriptor.resolutionMode == ManagedToolResolutionMode::Unresolved ||
            descriptor.resolutionMode == ManagedToolResolutionMode::DeveloperHost ||
            descriptor.trustedRoot.empty() ||
            (!closureRoot.empty() && closureRoot != descriptor.trustedRoot))
        {
            diagnostics.push_back(Diagnostic("Build.Snapshot.PrivateClosureRequired",
                "Standalone snapshots reject developer/global managed runtime fallback.",
                descriptor.trustedRoot));
            return std::nullopt;
        }
        closureRoot = descriptor.trustedRoot;
        closureDescriptor = descriptor;
        const auto hash = HashDocumentFile(descriptor.dll, error);
        if (error || hash.empty())
        {
            diagnostics.push_back(Diagnostic("Build.Snapshot.PrivateToolMissing",
                "A required private managed build tool is unavailable.", descriptor.dll));
            return std::nullopt;
        }
        snapshot.toolHashes[ManagedToolName(id)] = hash;
    }
    std::vector<std::filesystem::path> closureFiles;
    bool closureInvalid = false;
    if (std::filesystem::is_symlink(closureRoot, error) ||
        !std::filesystem::is_directory(closureRoot, error))
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.ClosureUnreadable",
            "The private managed runtime root must be a real directory.", closureRoot));
        return std::nullopt;
    }
    closureInvalid = !InventoryManagedClosure(closureRoot, closureFiles);
    if (closureInvalid || closureFiles.empty())
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.ClosureUnreadable",
            "The complete private managed runtime closure could not be inventoried.",
            closureRoot));
        return std::nullopt;
    }
    Json closureIdentity = Json::array();
    for (const auto& path : closureFiles)
    {
        const auto relative = std::filesystem::relative(path, closureRoot, error).lexically_normal();
        if (error || relative.empty() || relative.is_absolute() || *relative.begin() == "..")
        {
            diagnostics.push_back(Diagnostic("Build.Snapshot.ClosureEscape",
                "A managed runtime closure member escaped its trusted stage.", path));
            return std::nullopt;
        }
        auto bytes = ReadDocumentBytes(path, error);
        if (error)
        {
            diagnostics.push_back(Diagnostic("Build.Snapshot.ClosureUnreadable",
                "A managed runtime closure member could not be captured.", path));
            return std::nullopt;
        }
        ManagedRuntimeClosureRole role = ManagedRuntimeClosureRole::AdjacentAsset;
        const auto text = relative.generic_string();
        if (text == "managed-tool-runtime.json") role = ManagedRuntimeClosureRole::Manifest;
        else if (path == closureDescriptor.host) role = ManagedRuntimeClosureRole::Host;
        else if (text.starts_with("runtime/dotnet/host/fxr/"))
            role = ManagedRuntimeClosureRole::HostFxr;
        else if (path.filename().string().find("hostpolicy") != std::string::npos)
            role = ManagedRuntimeClosureRole::HostPolicy;
        else if (text.starts_with("runtime/dotnet/shared/"))
            role = ManagedRuntimeClosureRole::Framework;
        else if (text.starts_with("tools/")) role = ManagedRuntimeClosureRole::Tool;
        const auto hash = HashDocumentBytes(bytes);
        snapshot.managedRuntimeClosure.entries.push_back({path, relative, hash,
            bytes.size(), role, closureDescriptor.runtimeVersion, closureDescriptor.rid,
            closureDescriptor.resolutionMode,
            std::make_shared<const std::string>(std::move(bytes))});
        closureIdentity.push_back({{"hash", hash}, {"path", text},
            {"role", static_cast<int>(role)},
            {"size", snapshot.managedRuntimeClosure.entries.back().size}});
    }
    snapshot.managedRuntimeClosure.hash = ContentId(closureIdentity.dump() + "\n");

    const auto packageRoot = request.source.projectRoot / "Build/Packages";
    const auto currentPath = packageRoot / "manifests/current.json";
    nlohmann::json current;
    if (!ReadJson(currentPath, current) || current.value("schemaVersion", -1) != 1)
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.GenerationInvalid",
            "A verified current package generation is required.", currentPath));
        return std::nullopt;
    }
    snapshot.packageGenerationId = current.value("generationId", std::string{});
    snapshot.packageGenerationHash = current.value("generationHash", std::string{});
    snapshot.packageGraphHash = current.value("graphHash", std::string{});
    if (!IsHash(snapshot.packageGenerationId) ||
        !IsHash(snapshot.packageGenerationHash) ||
        !IsHash(snapshot.packageGraphHash))
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.GenerationInvalid",
            "Package generation and graph identities must be SHA-256 values."));
        return std::nullopt;
    }

    std::set<std::filesystem::path> seen;
    const auto projectRelative = std::filesystem::relative(
        request.source.projectPath, request.source.projectRoot, error);
    if (error || !AddFile(snapshot, request.source.projectPath, projectRelative, seen, diagnostics) ||
        !AddFile(snapshot, request.source.trackedLockPath, "SagaPackage.lock", seen, diagnostics) ||
        !AddFile(snapshot, request.buildProfilesPath, "BuildProfiles.saga.json", seen, diagnostics))
        return std::nullopt;
    for (const auto& source : request.source.sources)
        if (!AddFile(snapshot, source.path, source.projectRelativePath, seen, diagnostics))
            return std::nullopt;
    if (!AddFile(snapshot, currentPath, "Build/Packages/manifests/current.json",
                 seen, diagnostics)) return std::nullopt;
    const auto generationRoot = packageRoot / "generations" / GenerationDirectoryName(snapshot.packageGenerationId);
    if (!Contained(packageRoot, generationRoot))
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.GenerationEscape",
            "The selected package generation escaped the package root.", generationRoot));
        return std::nullopt;
    }
    std::vector<std::filesystem::path> generated;
    bool generationInvalid = false;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(generationRoot, error))
    {
        if (error || entry.is_symlink() ||
            (!entry.is_directory() && !entry.is_regular_file()))
        { generationInvalid = true; break; }
        if (entry.is_regular_file()) generated.push_back(entry.path());
    }
    if (error || generationInvalid)
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.GenerationUnreadable",
            SagaEngine::Core::ErrorText(error), generationRoot));
        return std::nullopt;
    }
    std::sort(generated.begin(), generated.end());
    for (const auto& path : generated)
        if (!AddFile(snapshot, path,
            std::filesystem::relative(path, request.source.projectRoot), seen, diagnostics))
            return std::nullopt;

    if (request.beforeIdentitySecondRead) request.beforeIdentitySecondRead();
    freshness = VerifyPlaySourceSnapshot(request.source);
    nlohmann::json second;
    if (!freshness.empty() || !ReadJson(currentPath, second) ||
        second.value("generationId", std::string{}) != snapshot.packageGenerationId ||
        second.value("generationHash", std::string{}) != snapshot.packageGenerationHash ||
        second.value("graphHash", std::string{}) != snapshot.packageGraphHash)
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.GenerationChanged",
            "Project or package identity changed while the snapshot was captured."));
        return std::nullopt;
    }
    std::vector<std::filesystem::path> secondClosureFiles;
    bool secondClosureInvalid = false;
    secondClosureInvalid = !InventoryManagedClosure(closureRoot, secondClosureFiles);
    if (secondClosureInvalid || secondClosureFiles != closureFiles)
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.ClosureChanged",
            "The managed runtime closure inventory changed during snapshot capture.",
            closureRoot));
        return std::nullopt;
    }
    std::vector<std::filesystem::path> secondGenerated;
    bool secondGenerationInvalid = false;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             generationRoot, error))
    {
        if (error || entry.is_symlink() ||
            (!entry.is_directory() && !entry.is_regular_file()))
        { secondGenerationInvalid = true; break; }
        if (entry.is_regular_file()) secondGenerated.push_back(entry.path());
    }
    std::sort(secondGenerated.begin(), secondGenerated.end());
    if (error || secondGenerationInvalid || secondGenerated != generated)
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.GenerationChanged",
            "The package generation inventory changed during snapshot capture.",
            generationRoot));
        return std::nullopt;
    }
    if (HashDocumentFile(request.runtimeExecutable, error) != snapshot.runtimeHash)
    {
        diagnostics.push_back(Diagnostic("Build.Snapshot.RuntimeChanged",
            "The private native runtime changed during snapshot capture."));
        return std::nullopt;
    }
    for (const auto& library : snapshot.runtimeLibraries)
        if (HashDocumentFile(library.sourcePath, error) != library.hash)
        {
            diagnostics.push_back(Diagnostic("Build.Snapshot.RuntimeChanged",
                "A runtime library changed during snapshot capture.", library.sourcePath));
            return std::nullopt;
        }
    for (const auto& file : snapshot.files)
        if (HashDocumentFile(file.sourcePath, error) != file.hash)
        {
            diagnostics.push_back(Diagnostic("Build.Snapshot.InputChanged",
                "A project input changed during snapshot capture.", file.sourcePath));
            return std::nullopt;
        }
    for (const auto& entry : snapshot.managedRuntimeClosure.entries)
        if (HashDocumentFile(entry.sourcePath, error) != entry.hash)
        {
            diagnostics.push_back(Diagnostic("Build.Snapshot.ClosureChanged",
                "The managed runtime closure changed during snapshot capture.",
                entry.sourcePath));
            return std::nullopt;
        }
    std::sort(snapshot.files.begin(), snapshot.files.end(), [](const auto& left, const auto& right)
    { return left.snapshotPath.generic_string() < right.snapshotPath.generic_string(); });
    snapshot.canonicalJson = SnapshotJson(snapshot).dump() + "\n";
    snapshot.snapshotId = ContentId(snapshot.canonicalJson);
    auto finalJson = SnapshotJson(snapshot);
    finalJson["snapshotId"] = snapshot.snapshotId;
    snapshot.canonicalJson = finalJson.dump() + "\n";
    return snapshot;
}

} // namespace SagaEditor
