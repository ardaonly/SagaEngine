// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/GameExportPreflight.h"

#include "SagaEditor/Project/GenerationPaths.h"
#include "SagaEditor/Standalone/NativeAotCompiler.h"
#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <utility>

namespace SagaEditor
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Severity = GameExportSeverity;

bool Readable(const fs::path& path)
{
    std::error_code error;
    return fs::is_regular_file(fs::symlink_status(path, error)) && !error &&
        std::ifstream(path, std::ios::binary).peek() != std::char_traits<char>::eof();
}

bool Inside(const fs::path& root, const fs::path& file)
{
    std::error_code error;
    const auto base = fs::canonical(root, error);
    if (error) return false;
    const auto full = fs::canonical(file, error);
    if (error) return false;
    const auto relative = full.lexically_relative(base);
    return !relative.empty() && *relative.begin() != "..";
}

GameExportCheck Packages(const GameExportContext& context)
{
    const auto& root = context.projectRoot;
    const auto lock = root / "SagaPackage.lock";
    if (!Inside(root, lock) || !Readable(lock))
        return {Severity::Error, "Packages", "Restore the project's SagaPackage.lock before exporting.", lock};
    const auto packages = root / "Build/Packages";
    const auto current = packages / "manifests/current.json";
    auto problem = current;
    const auto invalid = [&]() -> GameExportCheck
    {
        return {Severity::Error, "Packages",
            "The selected packages are incomplete or changed. Refresh the project packages and check again.",
            problem};
    };
    try
    {
        if (!Inside(root, current) || !Readable(current)) return invalid();
        const auto record = Json::parse(std::ifstream(current, std::ios::binary));
        const auto id = record.at("generationId").get<std::string>();
        if (record.at("schemaVersion") != 1 || !SagaRuntime::Play::IsSha256("sha256:" + id) ||
            record.at("generationHash").get<std::string>() != "sha256:" + id ||
            !SagaRuntime::Play::IsSha256(record.at("graphHash").get<std::string>())) return invalid();
        std::error_code error;
        if (!Inside(root, context.projectManifest) ||
            HashDocumentFile(context.projectManifest, error) != record.at("projectHash").get<std::string>() || error) return invalid();
        const auto generation = packages / "generations" / GenerationDirectoryName(id);
        problem = generation / "generation.json";
        const auto selected = packages / record.at("generationManifestPath").get<std::string>();
        if (selected.lexically_normal() != problem.lexically_normal() ||
            !Inside(root, generation) || !Inside(packages, problem) || !Readable(problem) ||
            HashDocumentFile(problem, error) != record.at("generationManifestHash").get<std::string>() || error) return invalid();
        const auto manifest = Json::parse(std::ifstream(problem, std::ios::binary));
        for (const auto* key : {"generationId", "generationHash", "graphHash", "projectHash", "projectId"})
            if (record.at(key) != manifest.at(key)) return invalid();
        problem = generation / "SagaPackage.lock";
        const auto tracked = HashDocumentFile(lock, error);
        if (error || !Inside(generation, problem) || !Readable(problem) ||
            HashDocumentFile(problem, error) != tracked || error) return invalid();
        problem = generation / "api_surfaces_v1.json";
        if (!Inside(generation, problem) || !Readable(problem)) return invalid();
        problem = generation / "csharp_references_v1.json";
        if (!Inside(generation, problem) || !Readable(problem)) return invalid();
        const auto refs = Json::parse(std::ifstream(problem, std::ios::binary));
        const auto& list = refs.at("references");
        if (!list.is_array() || list.size() != 1) return invalid();
        problem = generation / list.front().at("resolvedAssemblyLogicalPath").get<std::string>();
        const auto bridgeHash = list.front().at("resolvedAssemblyHash").get<std::string>();
        if (!Inside(generation, problem) || !Readable(problem) ||
            HashDocumentFile(problem, error) != bridgeHash || error) return invalid();
        problem = context.toolchain.runtimeBridge;
        if (!Readable(problem))
            return {Severity::Error, "C# runtime bridge",
                "The engine's C# runtime bridge is missing. Repair the installation.", problem};
        if (HashDocumentFile(problem, error) != bridgeHash || error) return invalid();
        return {Severity::Passed, "Packages", "Package manifest and C# runtime bridge match their hashes.", current};
    }
    catch (const Json::exception&) { return invalid(); }
}

void CheckTools(GameExportReport& report, const GameExportContext& context,
                const GameExportOptions& options)
{
    const auto& runtime = context.runtimeExecutable;
    if (!Readable(runtime))
        report.checks.push_back({Severity::Error, "Game runtime",
            "The game runtime is missing or unreadable. Repair the engine installation.", runtime});
    else
        report.checks.push_back({Severity::Passed, "Game runtime", "Runtime executable found.", runtime});
    ManagedToolRuntime tools(context.toolchain.managedRuntime);
    fs::path root;
    bool ready = true;
    for (const auto id : {ManagedToolId::ProjectKit, ManagedToolId::Script, ManagedToolId::Packager})
    {
        const auto inspection = tools.Inspect(id);
        const auto& tool = inspection.descriptor;
        if (tool.trustedRoot.empty() || tool.resolutionMode == ManagedToolResolutionMode::Unresolved ||
            tool.resolutionMode == ManagedToolResolutionMode::DeveloperHost ||
            (!root.empty() && root != tool.trustedRoot))
        {
            report.checks.push_back({Severity::Error, "Build tools",
                "Export requires the engine's bundled tools and private .NET runtime. Repair the installation.",
                tool.trustedRoot});
            return;
        }
        root = tool.trustedRoot;
        if (!inspection.diagnostics.empty())
        {
            const auto& issue = inspection.diagnostics.front();
            report.checks.push_back({Severity::Error, ManagedToolName(id), issue.message, issue.path});
            ready = false;
        }
    }
    if (!ready) return;
    report.checks.push_back({Severity::Passed, "Build tools", "Project, scripting and packaging tools found.", root});
#ifdef _WIN32
    if (options.mode == GameExportMode::Release)
    {
        std::string reason;
        if (!FindNativeAotToolchain(root, reason))
            report.checks.push_back({Severity::Warning, "Native game code",
                reason + " Export can continue with managed game code and a private .NET runtime.", {}});
        else
            report.checks.push_back({Severity::Passed, "Native game code", "NativeAOT tools found.", {}});
    }
#else
    (void)options;
#endif
}

void CheckDestination(GameExportReport& report, const GameExportContext& context,
                      const GameExportSettings& settings)
{
    const auto& options = settings.options;
    StandaloneBuildRequest request;
    request.source.projectRoot = context.projectRoot;
    request.source.projectPath = context.projectManifest;
    request.toolchain.engineRoot = context.toolchain.engineRoot;
    const auto output = GameExportDirectory(settings.exportsRoot, options.gameName, options.mode,
                                            options.distribution);
    request.outputDirectory = output;
    std::vector<DocumentDiagnostic> diagnostics;
    if (!StandaloneBuildCoordinator::CheckOutputPath(request, diagnostics))
    {
        report.checks.push_back({Severity::Error, "Output folder", diagnostics.front().message,
                                 diagnostics.front().path});
        return;
    }
    switch (StandalonePublicationTransaction::InspectDestination(output, options.mode, options.distribution))
    {
    case StandaloneDestination::Available:
        report.checks.push_back({Severity::Passed, "Output folder", "New game folder.", output});
        break;
    case StandaloneDestination::Replaceable:
        report.checks.push_back({Severity::Warning, "Output folder",
            "Export will replace the previous game folder, including any local saves or server settings inside it.",
            output});
        break;
    case StandaloneDestination::ProfileConflict:
        report.checks.push_back({Severity::Error, "Output folder",
            "Another profile or distribution uses this folder. Choose a different name or folder.", output});
        break;
    case StandaloneDestination::Unverified:
        report.checks.push_back({Severity::Error, "Output folder",
            "This location cannot be verified as a previous export. Choose a new folder.", output});
        break;
    case StandaloneDestination::RecoveryPending:
        report.checks.push_back({Severity::Warning, "Output folder",
            "An interrupted export needs recovery. Export will check its journal before building.", output});
        break;
    }

    std::error_code error;
#ifdef _WIN32
    // Even the shortest launch envelope has to fit below the game directory.
    const auto envelope = output / "Data/Project/Build/Editor/Play/export-0/Transport/local-launch-envelope-v1.json";
    if (envelope.native().size() >= 260)
        report.checks.push_back({Severity::Warning, "Path length",
            "Windows may reject long file paths. Choose a shorter output folder or game name.", output});
#endif
    auto parent = output.parent_path();
    while (!parent.empty() && !fs::exists(parent, error) && !error && parent != parent.root_path())
        parent = parent.parent_path();
    const auto space = fs::space(parent, error);
    if (error || space.available == static_cast<std::uintmax_t>(-1))
        report.checks.push_back({Severity::Warning, "Free space", "Could not determine available disk space.", parent});
    else
    {
        const auto size = fs::file_size(context.runtimeExecutable, error);
        // A staged build holds the captured runtime and its published copy together.
        const bool tooSmall = !error && size > space.available / 2;
        report.checks.push_back({tooSmall ? Severity::Error : Severity::Passed, "Free space",
            tooSmall ? "There is not enough space to stage the runtime. Free space or choose another drive." :
                std::to_string(space.available / (1024 * 1024)) + " MiB available. Final game size depends on assets.",
            parent});
    }
    if (!options.ZipEnabled()) return;
    const auto zip = fs::path(output).concat(".zip");
    const auto status = fs::symlink_status(zip, error);
    if (status.type() == fs::file_type::not_found)
        report.checks.push_back({Severity::Passed, "ZIP", "New archive beside the export.", zip});
    else if (error || !fs::is_regular_file(status))
        report.checks.push_back({Severity::Error, "ZIP", "Choose a different output path or disable ZIP creation.", zip});
    else
        report.checks.push_back({Severity::Warning, "ZIP", "Export will ask before replacing this archive.", zip});
}
} // namespace

bool GameExportReport::CanExport() const noexcept
{
    return !checks.empty() && std::none_of(checks.begin(), checks.end(),
        [](const auto& check) { return check.severity == GameExportSeverity::Error; });
}

GameExportReport InspectGameExport(const GameExportContext& context, const GameExportSettings& settings)
{
    GameExportReport report;
    try
    {
        const auto error = CheckGameExportSettings(settings);
        if (!error.empty()) report.checks.push_back({Severity::Error, "Settings", error, {}});
        if (!Readable(context.projectManifest) || !Inside(context.projectRoot, context.projectManifest))
            report.checks.push_back({Severity::Error, "Project", "Reopen the project from its original folder.",
                                     context.projectManifest});
        const auto profile = context.projectRoot / "BuildProfiles.saga.json";
        GameExportSettings saved;
        if (const auto problem = ReadGameExportSettings(context.projectRoot, settings.options.gameName, saved);
            !problem.empty())
            report.checks.push_back({Severity::Error, "Build profiles", problem, profile});
        else if (saved.profileRevision != settings.profileRevision)
            report.checks.push_back({Severity::Error, "Build profiles",
                "Build profiles changed on disk. Reopen Export Game to load them.", profile});
        else if (error.empty())
            report.checks.push_back({Severity::Passed, "Settings", "Settings are valid for the current profile.", {}});
        report.checks.push_back(Packages(context));
        CheckTools(report, context, settings.options);
        if (error.empty()) CheckDestination(report, context, settings);
    }
    catch (const std::exception&)
    {
        report.checks.push_back({Severity::Error, "Export checks",
            "Could not inspect the project or output. Check the paths and permissions, then retry.", {}});
    }
    return report;
}
} // namespace SagaEditor
