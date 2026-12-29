// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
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
#ifdef _WIN32
// Embedded in SagaEditorLib from the engine builder's GUI executable.
std::string_view WindowsGameLauncher() noexcept;
#endif
namespace
{
using Json = nlohmann::ordered_json;

DocumentDiagnostic Diagnostic(std::string code, std::string message,
                              std::filesystem::path path = {})
{ return {std::move(code), std::move(message), std::move(path), 0, 0}; }

std::string ContentId(std::string_view bytes)
{
    auto hash = HashDocumentBytes(std::string(bytes));
    constexpr std::string_view prefix = "sha256:";
    if (hash.starts_with(prefix)) hash.erase(0, prefix.size());
    return hash;
}

bool IsHash(std::string_view value)
{
    if (value.starts_with("sha256:")) value.remove_prefix(7);
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char character)
    { return (character >= '0' && character <= '9') ||
             (character >= 'a' && character <= 'f'); });
}

bool ReadJson(const std::filesystem::path& path, nlohmann::json& value)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    try { value = nlohmann::json::parse(input); return value.is_object(); }
    catch (const nlohmann::json::exception&) { return false; }
}

bool Contained(const std::filesystem::path& root, const std::filesystem::path& path)
{
    std::error_code error;
    const auto canonicalRoot = std::filesystem::weakly_canonical(root, error);
    if (error) return false;
    const auto canonicalPath = std::filesystem::weakly_canonical(path, error);
    if (error) return false;
    const auto relative = canonicalPath.lexically_relative(canonicalRoot);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}

bool TooLongForWindows(const std::filesystem::path& path)
{
#ifdef _WIN32
    std::error_code error;
    return std::filesystem::absolute(path, error).native().size() >= 260;
#else
    (void)path;
    return false;
#endif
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

/// Rewrites every path the envelope records inside the materialized project
/// (and the captured runtime) relative to the envelope's own folder, so the
/// published build still runs after it is moved or copied elsewhere.
void RelativizeEnvelopePaths(nlohmann::json& value,
                             const std::filesystem::path& materialized,
                             const std::filesystem::path& envelopeDirectory,
                             const std::filesystem::path& capturedRuntime,
                             const std::string& runtimeRelative)
{
    if (value.is_object())
        for (auto& [key, child] : value.items())
        {
            (void)key;
            RelativizeEnvelopePaths(child, materialized, envelopeDirectory,
                capturedRuntime, runtimeRelative);
        }
    else if (value.is_array())
        for (auto& child : value)
            RelativizeEnvelopePaths(child, materialized, envelopeDirectory,
                capturedRuntime, runtimeRelative);
    else if (value.is_string())
    {
        const auto path = std::filesystem::path(value.get<std::string>()).lexically_normal();
        if (!path.is_absolute()) return;
        if (path == capturedRuntime.lexically_normal()) { value = runtimeRelative; return; }
        const auto inside = path.lexically_relative(materialized.lexically_normal());
        if (inside.empty() || *inside.begin() == "..") return;
        value = path.lexically_relative(envelopeDirectory.lexically_normal()).generic_string();
    }
}

void Report(const StandaloneBuildRequest& request, StandaloneBuildState state,
            unsigned completed, unsigned total, std::string message)
{
    if (request.progress)
        request.progress({state, completed, total, std::move(message)});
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

enum class CopyScope { All, LooseSession, PackedSession };

bool CopyTree(const std::filesystem::path& source,
              const std::filesystem::path& destination, std::error_code& error,
              CopyScope scope = CopyScope::All)
{
    std::filesystem::create_directories(destination, error);
    if (error) return false;
    std::filesystem::recursive_directory_iterator it(source, error), end;
    for (; !error && it != end; it.increment(error))
    {
        const auto& entry = *it;
        if (entry.is_symlink()) return false;
        const auto relative = entry.path().lexically_relative(source);
        if (relative.empty() || *relative.begin() == "..") return false;
        if (scope != CopyScope::All && relative == "Transport/content-result.json") continue;
        if (scope == CopyScope::PackedSession)
        {
            if (relative == "Content/objects")
            {
                it.disable_recursion_pending();
                continue;
            }
            if (relative == "Content/manifests/current.json") continue;
        }
        const auto target = destination / relative;
        if (entry.is_directory()) std::filesystem::create_directories(target, error);
        else if (entry.is_regular_file())
        {
            std::filesystem::create_directories(target.parent_path(), error);
            if (!error) std::filesystem::copy_file(entry.path(), target,
                std::filesystem::copy_options::overwrite_existing, error);
        }
        if (error) return false;
    }
    return !error;
}

/// Collects every absolute path the launch envelope names inside the project.
void CollectProjectPaths(const nlohmann::json& value,
                         const std::filesystem::path& materialized,
                         std::set<std::filesystem::path>& paths)
{
    if (value.is_object())
        for (const auto& [key, child] : value.items())
        {
            (void)key;
            CollectProjectPaths(child, materialized, paths);
        }
    else if (value.is_array())
        for (const auto& child : value) CollectProjectPaths(child, materialized, paths);
    else if (value.is_string())
    {
        const auto path = std::filesystem::path(value.get<std::string>()).lexically_normal();
        if (!path.is_absolute()) return;
        const auto inside = path.lexically_relative(materialized.lexically_normal());
        if (!inside.empty() && *inside.begin() != "..") paths.insert(inside);
    }
}

/// Compiles the game's scripts and the RuntimeBridge into one native library
/// inside the prepared session and points the envelope at it, so the
/// published game carries machine code instead of IL and needs no .NET. The
/// IL files it replaces are removed from the staging copy and never ship.
/// Without the toolchain the game ships as IL and the reason lands in notice;
/// false means compiling was attempted and failed.
bool CompileGameCodeAhead(const std::filesystem::path& productRoot,
                          const std::filesystem::path& workDirectory,
                          const StandaloneBuildExecution& execution,
                          const StandaloneBuildRequest& request,
                          bool& compiled, std::string& notice, bool& needsCppTools,
                          std::vector<DocumentDiagnostic>& diagnostics)
{
    compiled = false;
    if (execution.localEnvelopePath.empty()) return true;
    const auto toolchain = FindNativeAotToolchain(productRoot, notice, &needsCppTools);
    if (!toolchain) return true;
    nlohmann::json envelope;
    nlohmann::json launch;
    if (!ReadJson(execution.localEnvelopePath, envelope) ||
        !ReadJson(execution.canonicalManifestPath, launch))
    {
        diagnostics.push_back(Diagnostic("Build.Native.LaunchInvalid",
            "The prepared launch files could not be read.", execution.localEnvelopePath));
        return false;
    }
    try
    {
        auto& artifacts = envelope.at("artifacts");
        const auto& launchArtifacts = launch.at("artifacts");
        const auto& bridge = launch.at("runtimeBridge");
        const std::filesystem::path assembly =
            artifacts.at("scripts.assembly").get<std::string>();
        const std::filesystem::path runtimeConfig =
            artifacts.at("scripts.runtime-config").get<std::string>();
        const std::filesystem::path bridgeAssembly =
            artifacts.at(bridge.at("logicalReferenceId").get<std::string>()).get<std::string>();
        const auto native = execution.preparedRoot / "Native";
        const auto library = native / NativeGameCodeFileName();
        Report(request, StandaloneBuildState::Building, 0, 0, "Compile game code to machine code");
        const auto built = CompileNativeGameCode({*toolchain, assembly, bridgeAssembly,
            workDirectory, library, request.cancellationRequested});
        if (!built.succeeded)
        {
            diagnostics.push_back(Diagnostic(built.cancelled ? "Build.Native.Cancelled"
                : "Build.Native.CompileFailed", built.message, assembly));
            return false;
        }
        std::error_code error;
        const nlohmann::json manifest = {{"schemaVersion", 1},
            {"libraryHash", HashDocumentFile(library, error)},
            {"compiledFrom", {
                {"scriptAssembly", launchArtifacts.at("scriptAssembly").at("hash")},
                {"scriptRuntimeConfig", launchArtifacts.at("scriptRuntimeConfig").at("hash")},
                {"runtimeBridge", bridge.at("assemblyHash")}}}};
        const auto manifestPath = native / "native-scripts-v1.json";
        artifacts["scripts.native-library"] = library.string();
        artifacts["scripts.native-manifest"] = manifestPath.string();
        if (error ||
            !AtomicWriteDocument(manifestPath, manifest.dump(2) + "\n", "native", error) ||
            !AtomicWriteDocument(execution.localEnvelopePath, envelope.dump(2) + "\n",
                "native", error))
        {
            diagnostics.push_back(Diagnostic("Build.Native.WriteFailed",
                SagaEngine::Core::ErrorText(error), manifestPath));
            return false;
        }
        for (const auto& replaced : {assembly, runtimeConfig, bridgeAssembly})
            std::filesystem::remove(replaced, error);
    }
    catch (const nlohmann::json::exception& exception)
    {
        diagnostics.push_back(Diagnostic("Build.Native.LaunchInvalid", exception.what(),
            execution.canonicalManifestPath));
        return false;
    }
    compiled = true;
    return true;
}

/// Copies what the runtime reads from the materialized project: the prepared
/// play session and every project file its launch envelope names.
bool PublishRuntimeClosure(const std::filesystem::path& materialized,
                           const StandaloneBuildExecution& execution,
                           const std::filesystem::path& destination,
                           bool packed, std::error_code& error)
{
    const auto session = execution.preparedRoot.lexically_normal().lexically_relative(
        materialized.lexically_normal());
    if (session.empty() || *session.begin() == ".." ||
        !CopyTree(execution.preparedRoot, destination / session, error,
                  packed ? CopyScope::PackedSession : CopyScope::LooseSession))
        return false;
    if (execution.localEnvelopePath.empty()) return true;
    nlohmann::json envelope;
    if (!ReadJson(execution.localEnvelopePath, envelope)) return false;
    std::set<std::filesystem::path> named;
    CollectProjectPaths(envelope, materialized, named);
    for (const auto& relative : named)
    {
        // Session files were already handled by CopyTree, including the
        // objects deliberately left out of a packed export.
        const auto inside = relative.lexically_relative(session);
        if (!inside.empty() && *inside.begin() != "..") continue;
        const auto source = materialized / relative;
        if (!std::filesystem::is_regular_file(source, error)) continue;
        std::filesystem::create_directories((destination / relative).parent_path(), error);
        if (!error) std::filesystem::copy_file(source, destination / relative,
            std::filesystem::copy_options::overwrite_existing, error);
        if (error) return false;
    }
    error.clear();
    return true;
}

bool StageContent(const std::filesystem::path& project, StandaloneBuildExecution& execution,
                  nlohmann::json& envelope, StandaloneBuildResult& result, std::error_code& error,
                  const std::function<bool()>& cancelled)
{
    namespace fs = std::filesystem;
    using SagaRuntime::Play::ContentPack;
    const bool packed = result.snapshot.packContent;
    auto& artifacts = envelope.at("artifacts");
    if (!artifacts.contains("content.current")) return !packed;
    const auto root = execution.preparedRoot / "Content";
    const auto objects = root / "objects";
    const auto current = root / "manifests/current.json";
    nlohmann::json manifest;
    if (fs::path(artifacts.at("content.current").get<std::string>()).lexically_normal() !=
            current.lexically_normal() ||
        !ReadJson(current, manifest) || manifest.value("schemaVersion", 0) != 1 ||
        !manifest.contains("artifacts") || !manifest.at("artifacts").is_array()) return false;
    std::set<std::string> hashes;
    std::set<std::string> ids;
    for (const auto& item : manifest.at("artifacts"))
    {
        if (cancelled && cancelled()) return false;
        const auto hash = item.value("fileHash", "");
        const auto id = item.value("artifactId", "");
        if (id.empty() || !ids.insert(id).second || !SagaRuntime::Play::IsSha256(hash)) return false;
        const auto name = hash.substr(7) + ".json";
        const auto path = objects / name;
        if (item.value("path", "") != "objects/" + name || !artifacts.contains(id) ||
            fs::path(artifacts.at(id).get<std::string>()).lexically_normal() != path.lexically_normal() ||
            !Contained(objects, path)) return false;
        if (!hashes.insert(hash).second) continue;
        const auto size = fs::file_size(path, error);
        if (error) return false;
        result.contentBytes += size;
    }
    result.contentObjects = hashes.size();
    if (!packed) return true;
    const auto file = project / "Content.pak";
    for (const auto& [id, value] : artifacts.items())
    {
        const auto path = fs::path(value.get<std::string>()).lexically_normal();
        if (path.parent_path() == objects.lexically_normal() && !ids.contains(id)) return false;
    }
    const auto indexHash = ContentPack::Write(file, objects, hashes, cancelled);
    const auto check = ContentPack::Open(file, objects, indexHash);
    if (!check || check->Count() != hashes.size()) return false;
    for (const auto& hash : hashes)
    {
        if (cancelled && cancelled()) return false;
        if (check->Read(objects / (hash.substr(7) + ".json"), error).empty() || error)
            return false;
    }
    result.packBytes = fs::file_size(file, error);
    if (error) return false;
    artifacts.erase("content.current");
    envelope["contentIndexHash"] = indexHash;
    execution.hashes["contentIndex"] = indexHash;
    return true;
}

bool MeasureDistribution(const std::filesystem::path& folder, StandaloneBuildResult& result)
{
    std::error_code error;
    std::filesystem::recursive_directory_iterator it(folder, error), end;
    for (; !error && it != end; it.increment(error))
    {
        if (it->is_directory(error) && !error) continue;
        if (error || !it->is_regular_file(error) || error) return false;
        const auto bytes = it->file_size(error);
        if (error) return false;
        result.totalBytes += bytes;
        ++result.totalFiles;
    }
    return !error;
}

// Keep debugger files out of the runtime artifact list. Only the single
// verified PDB for this compilation belongs beside the published assembly.
bool StageDevelopment(const std::filesystem::path& materialized,
                      const std::filesystem::path& project,
                      const std::filesystem::path& envelopeRelative,
                      const BuildInputSnapshot& snapshot,
                      const StandaloneBuildExecution& execution,
                      nlohmann::json& envelope, std::error_code& error)
{
    const auto symbolHash = execution.hashes.find("scriptSymbols");
    const auto assemblyHash = execution.hashes.find("scriptAssembly");
    if (symbolHash == execution.hashes.end() || assemblyHash == execution.hashes.end() ||
        execution.scriptSymbols.extension() != ".pdb" ||
        !Contained(materialized, execution.scriptSymbols) ||
        !std::filesystem::is_regular_file(std::filesystem::symlink_status(execution.scriptSymbols, error)) ||
        !envelope.contains("artifacts") || !envelope["artifacts"].is_object()) return false;
    const auto source = SagaEngine::Core::PathFromUtf8(envelope["artifacts"].value("scripts.assembly", ""));
    const auto relative = source.lexically_normal().lexically_relative(materialized.lexically_normal());
    const auto assembly = project / relative;
    if (relative.empty() || relative.has_root_path() || *relative.begin() == ".." ||
        relative.extension() != ".dll" || !Contained(project, assembly) ||
        HashDocumentFile(assembly, error) != assemblyHash->second || error) return false;
    const auto bytes = ReadDocumentBytes(execution.scriptSymbols, error);
    auto pdb = assembly;
    pdb.replace_extension(".pdb");
    if (error || !bytes.starts_with("BSJB") || HashDocumentBytes(bytes) != symbolHash->second ||
        !AtomicWriteDocument(pdb, bytes, snapshot.snapshotId, error)) return false;

    // Keep the player stop path separate from the host. Tagged
    // multiplayer runs still get separate result and readiness files.
    const auto diagnostics = project / "Diagnostics";
    std::filesystem::create_directories(diagnostics, error);
    if (error) return false;
    const auto output = std::filesystem::path("Diagnostics").lexically_relative(envelopeRelative.parent_path());
    envelope["resultPath"] = (output / "runtime-result-v1.json").generic_string();
    envelope["startupReadyPath"] = (output / "startup-ready-v1.json").generic_string();
    envelope["logPath"] = (output / "game.log").generic_string();
    const Json report = {{"schemaVersion", 1}, {"exportMode", "Development"},
        {"snapshotId", snapshot.snapshotId}, {"profileId", snapshot.profileId},
        {"runtimeIdentifier", snapshot.runtimeIdentifier}, {"scriptAssemblyHash", assemblyHash->second},
        {"symbolsHash", symbolHash->second},
        {"symbols", SagaEngine::Core::GenericPathToUtf8(pdb.lexically_relative(diagnostics))}};
    return AtomicWriteDocument(diagnostics / "build.json", report.dump(2) + "\n", snapshot.snapshotId, error);
}

StandaloneBuildExecution DefaultExecute(const PlaySourceSnapshot& source,
    const std::filesystem::path&, const StandaloneBuildRequest& request)
{
    const auto prepared = PlayPreparationPipeline(request.toolchain).Prepare(source,
        {source.playSessionId, request.runtimeExecutable,
         request.cancellationRequested,
         [&](std::string_view value)
         { Report(request, StandaloneBuildState::Building, 0, 0, std::string(value)); }, {},
         request.runtimeExecutable.parent_path(), request.exportMode == GameExportMode::Development});
    return {prepared.passed, prepared.cancelled, prepared.buildRoot,
        prepared.canonicalManifestPath, prepared.localEnvelopePath,
        prepared.canonicalHashes, prepared.diagnostics, prepared.scriptSymbols};
}

struct DistributionFile
{
    std::filesystem::path path;
    std::string text;
    bool executable = false;
};

#ifndef _WIN32
constexpr const char* locateLauncher =
        "case \"$0\" in */*) here=\"${0%/*}\" ;; *) here=. ;; esac\n"
        "here=\"$(cd \"$here\" && pwd)\"\n";

std::string UnixLauncher(GameDistribution distribution, const std::string& envelope,
                         bool insideData = false)
{
    const std::string prefix = std::string("#!/bin/sh\n") + locateLauncher +
        (insideData ? "root=\"$here\"\n" : "root=\"$here/Data\"\n");
    if (distribution == GameDistribution::DedicatedServer)
        return prefix + "exec \"$root/Server/start-server.sh\" \"$@\"\n";
    const auto command = "exec \"$root/bin/SagaRuntime\" --play-envelope \"$root/" + envelope + "\"";
    if (distribution != GameDistribution::Client) return prefix + command + " \"$@\"\n";
    return prefix +
        "address=\"$1\"\n"
        "if [ -z \"$address\" ]; then\n"
        "    printf 'Join code or server address: '\n"
        "    read -r address\n"
        "fi\n"
        "[ -n \"$address\" ] || exit 1\n"
        "name=\"$(printf '%s' \"${2:-Player}\" | cut -c1-32)\"\n"
        "if [ \"$#\" -gt 0 ]; then shift; fi\n"
        "if [ \"$#\" -gt 0 ]; then shift; fi\n"
        "tag=\"player-$$\"\n"
        "for arg do [ \"$arg\" = --net-output-tag ] && tag=; done\n"
        "if [ -n \"$tag\" ]; then set -- --net-output-tag \"$tag\" \"$@\"; fi\n" +
        command + " --net-join \"$address\" --player-name \"$name\" \"$@\"\n";
}
#endif

std::vector<DistributionFile> DistributionFiles(const StandaloneBuildRequest& request,
                                                const std::string& envelopeFromRoot,
                                                const std::string& stopFromRoot,
                                                const std::filesystem::path& runtimeName)
{
    std::vector<DistributionFile> files;
    const auto distribution = request.distribution;
    const bool combined = distribution == GameDistribution::GameAndServer;
#ifdef _WIN32
    (void)envelopeFromRoot;
    (void)stopFromRoot;
    (void)runtimeName;
#else
    if (combined)
        files.push_back({"join", UnixLauncher(GameDistribution::Client,
            "Project/Build/Editor/Play/" + request.source.playSessionId +
            "/Transport/local-launch-envelope-v1.json", true), true});
#endif
    if (!IncludesServer(distribution)) return files;
    const auto& settings = request.server;
    files.push_back({"Server/server-settings.txt",
        "# Restart the server after changing these values.\n"
        "# UDP port (1-65535)\nport=" + std::to_string(settings.port) +
        "\n# Request automatic port forwarding from the router via UPnP (yes/no).\nopen-port=" +
        (settings.openPort ? "yes" : "no") +
        "\n# Player limit (1-64)\nmax-players=" + std::to_string(settings.maxPlayers) +
        "\n# Visibility in metres (0-100000). 0 sends every object.\nplayer-range=" +
        std::to_string(settings.playerRange) + "\n"});
    std::string guide;
#ifdef _WIN32
    guide = combined ? "Open Start Server.exe in this folder.\n"
                     : "Open the server executable beside Data.\n";
    guide += "Run Stop Server.exe in this folder to request a clean shutdown.\n";
#else
    guide = "Run ./start-server.sh in this folder. Use ./stop-server.sh to stop it.\n";
    const std::string locate = locateLauncher;
    files.push_back({"Server/start-server.sh",
        "#!/bin/sh\n"
        "# Hosts this game on this computer. Run this from the complete export.\n"
        "# The port, the player limit and the player range are in server-settings.txt.\n" +
        locate +
        "root=\"$(dirname \"$here\")\"\n"
        "port=27015\n"
        "players=8\n"
        "range=0\n"
        "openport=no\n"
        "if [ -f \"$here/server-settings.txt\" ]; then\n"
        "    while IFS='=' read -r key value || [ -n \"$key\" ]; do\n"
        "        value=$(printf '%s' \"$value\" | tr -d '\\r ')\n"
        "        case \"$key\" in\n"
        "            port) port=\"$value\" ;;\n"
        "            max-players) players=\"$value\" ;;\n"
        "            player-range) range=\"$value\" ;;\n"
        "            open-port) openport=\"$value\" ;;\n"
        "        esac\n"
        "    done < \"$here/server-settings.txt\"\n"
        "fi\n"
        "stop=\"$root/" + stopFromRoot + "\"\n"
        "preview=no\n"
        "for arg do case \"$arg\" in --export-run) preview=yes ;; esac; done\n"
        "if [ \"$preview\" = yes ]; then openport=no; else rm -f \"$stop\"; fi\n"
        "echo \"Server running on UDP port $port for up to $players players.\"\n"
        "open=\n"
        "[ \"$openport\" = yes ] && open=--net-open-port\n"
        "if [ \"$preview\" = no ]; then echo \"Press Ctrl+C, or run stop-server.sh, to stop it.\"; fi\n"
        "exec \"$root/bin/" + runtimeName.string() + "\" --play-envelope \"$root/" + envelopeFromRoot +
            "\" --headless --net-server \"$port\" --net-max-players \"$players\""
            " --net-interest \"$range\" --net-output-tag server $open \"$@\"\n", true});
    files.push_back({"Server/stop-server.sh",
        "#!/bin/sh\n"
        "# Asks the running server to finish its frame and stop.\n" + locate +
        "printf '%s\\n' '{\"operation\":\"Stop\",\"schemaVersion\":1}' > \"$(dirname \"$here\")/" +
            stopFromRoot + "\"\n"
        "echo \"Stop requested.\"\n", true});
#endif
    guide += "\nEdit server-settings.txt before starting. Keep the entire export together.\n"
        "Players use the client launcher or the Join tool in a game and server export.\n"
        "Share your address and UDP port, for example 192.168.1.20:27015 on a LAN.\n"
        "For internet play, configure forwarding or enable open-port on a compatible router.\n";
    files.push_back({"Server/README.txt", std::move(guide)});
    return files;
}
} // namespace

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
