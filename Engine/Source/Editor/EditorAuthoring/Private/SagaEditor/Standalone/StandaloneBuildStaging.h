// SPDX-License-Identifier: MPL-2.0
/// @file StandaloneBuildStaging.h
/// @brief How a standalone build stages its files: copying the project,
///        compiling the game code ahead, publishing the runtime and listing
///        the distribution. Private to the StandaloneBuild*.cpp files.

#pragma once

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
#include "SagaEditor/Standalone/StandaloneBuildDetail.h"

namespace SagaEditor::StandaloneBuildDetail
{

inline bool TooLongForWindows(const std::filesystem::path& path)
{
#ifdef _WIN32
    std::error_code error;
    return std::filesystem::absolute(path, error).native().size() >= 260;
#else
    (void)path;
    return false;
#endif
}

/// Rewrites every path the envelope records inside the materialized project
/// (and the captured runtime) relative to the envelope's own folder, so the
/// published build still runs after it is moved or copied elsewhere.
inline void RelativizeEnvelopePaths(nlohmann::json& value,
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

inline void Report(const StandaloneBuildRequest& request, StandaloneBuildState state,
                   unsigned completed, unsigned total, std::string message)
{
    if (request.progress)
        request.progress({state, completed, total, std::move(message)});
}

enum class CopyScope { All, LooseSession, PackedSession };

inline bool CopyTree(const std::filesystem::path& source,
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
inline void CollectProjectPaths(const nlohmann::json& value,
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
inline bool CompileGameCodeAhead(const std::filesystem::path& productRoot,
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
inline bool PublishRuntimeClosure(const std::filesystem::path& materialized,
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

inline bool StageContent(const std::filesystem::path& project, StandaloneBuildExecution& execution,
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

inline bool MeasureDistribution(const std::filesystem::path& folder, StandaloneBuildResult& result)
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
inline bool StageDevelopment(const std::filesystem::path& materialized,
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

inline StandaloneBuildExecution DefaultExecute(const PlaySourceSnapshot& source,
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

inline std::string UnixLauncher(GameDistribution distribution, const std::string& envelope,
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

inline std::vector<DistributionFile> DistributionFiles(const StandaloneBuildRequest& request,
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

} // namespace SagaEditor::StandaloneBuildDetail
