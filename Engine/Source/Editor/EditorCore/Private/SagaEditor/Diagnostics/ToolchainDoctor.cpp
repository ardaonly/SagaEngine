// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Diagnostics/ToolchainDoctor.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string_view>

namespace SagaEditor
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Level = EditorDiagnosticSeverity;
using Mode = ManagedToolResolutionMode;

const char* Source(Mode mode)
{
    switch (mode)
    {
    case Mode::Installed: return "installed";
    case Mode::TestStage: return "test";
    case Mode::EnvironmentStage: return "environment";
    case Mode::BuildStage: return "build";
    case Mode::DeveloperHost: return "developer";
    case Mode::Unresolved: return "unresolved";
    }
    return "unresolved";
}

const char* Status(Level level)
{
    switch (level)
    {
    case Level::Info: return "pass";
    case Level::Warning: return "warning";
    case Level::Error: return "error";
    }
    return "error";
}

bool Readable(const fs::path& path)
{
    std::error_code ec;
    if (!path.is_absolute() || !fs::is_regular_file(path, ec)) return false;
    std::ifstream file(path, std::ios::binary);
    return file && file.peek() != std::char_traits<char>::eof();
}

// The runtime checks parent directories. Never follow a dependency link
// outside its published directory, including links to a different volume.
bool LocalFile(const fs::path& directory, const fs::path& file)
{
    std::error_code ec;
    const auto resolved = fs::canonical(file, ec);
    if (ec) return false;
    const auto root = fs::canonical(directory, ec);
    return !ec && resolved.parent_path() == root && Readable(resolved);
}

constexpr auto stageHelp =
    "Check the selected installation or rebuild SagaManagedToolRuntimeStage in a checkout.";

ToolchainCheck Dependencies(const ManagedToolDescriptor& tool)
{
    const auto* name = ManagedToolName(tool.id);
    const ToolchainCheck invalid{name, Level::Error, tool.deps,
        "Product.Toolchain.DependenciesInvalid",
        "The dependency target or tool entry is invalid.", stageHelp};
    if (!LocalFile(tool.toolRoot, tool.dll))
        return {name, Level::Error, tool.dll, "Product.Toolchain.ToolUnreadable",
            "The tool assembly is empty, unreadable or outside its directory.", stageHelp};

    // Saga publishes framework-dependent, flat runtime assets. Skip optional
    // satellites and platform alternatives. Never use metadata as a root.
    std::error_code ec;
    const auto size = fs::file_size(tool.deps, ec);
    if (ec || size == 0 || size > 4 * 1024 * 1024 || !LocalFile(tool.toolRoot, tool.deps))
        return invalid;
    std::ifstream input(tool.deps, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size))) return invalid;
    try
    {
        const auto deps = Json::parse(bytes);
        const auto target = deps.at("runtimeTarget").at("name").get<std::string>();
        const auto& entries = deps.at("targets").at(target);
        if (target.empty() || !entries.is_object()) return invalid;
        bool foundTool = false;
        for (const auto& [library, entry] : entries.items())
        {
            if (!entry.is_object()) return invalid;
            if (entry.contains("dependencies"))
            {
                const auto& dependencies = entry.at("dependencies");
                if (!dependencies.is_object()) return invalid;
                for (const auto& [package, version] : dependencies.items())
                    if (!version.is_string() ||
                        !entries.contains(package + "/" + version.get<std::string>()))
                        return invalid;
            }
            if (!entry.contains("runtime")) continue;
            const auto& assets = entry.at("runtime");
            if (!assets.is_object()) return invalid;
            for (const auto& [key, metadata] : assets.items())
            {
                if (!metadata.is_object() || key.empty() || key.front() == '/' ||
                    key.find_first_of(":\\") != std::string::npos ||
                    key.find('\0') != std::string::npos ||
                    ("/" + key + "/").find("/../") != std::string::npos)
                    return invalid;
                const auto leaf = key.substr(key.find_last_of('/') + 1);
                if (!leaf.ends_with(".dll")) continue;
                const auto file = tool.toolRoot / SagaEngine::Core::PathFromUtf8(leaf);
                if (library.starts_with(std::string(name) + "/") && file == tool.dll)
                    foundTool = true;
                if (!LocalFile(tool.toolRoot, file))
                {
                    // Keep local paths and untrusted strings out of support reports.
                    auto message = std::string("Missing or unreadable runtime DLL");
                    if (leaf.size() <= 128 && leaf.find_first_not_of(
                            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-")
                            == std::string::npos)
                        message += " (" + leaf + ")";
                    return {name, Level::Error, file, "Product.Toolchain.DependencyMissing",
                        message + ".", stageHelp};
                }
            }
        }
        if (!foundTool) return invalid;
    }
    catch (const Json::exception&)
    {
        return invalid;
    }
    return {name, Level::Info, tool.dll, "Product.Toolchain.PreflightPassed",
        "Preflight and declared runtime DLL checks passed.", {}};
}

ToolchainCheck RuntimeFiles(const ManagedToolDescriptor& tool)
{
    const auto shared = tool.runtimeRoot / "shared" / tool.framework / tool.runtimeVersion;
    const auto fxr = tool.runtimeRoot / "host/fxr" / tool.runtimeVersion;
#if defined(_WIN32)
    constexpr auto fxrName = "hostfxr.dll";
    constexpr auto clrName = "coreclr.dll";
#elif defined(__APPLE__)
    constexpr auto fxrName = "libhostfxr.dylib";
    constexpr auto clrName = "libcoreclr.dylib";
#else
    constexpr auto fxrName = "libhostfxr.so";
    constexpr auto clrName = "libcoreclr.so";
#endif
    for (const auto& file : {tool.host, fxr / fxrName, shared / clrName,
                             shared / "System.Private.CoreLib.dll"})
        if (!LocalFile(file.parent_path(), file))
            return {"runtime", Level::Error, file, "Product.Toolchain.RuntimeCorrupt",
                "A required host, hostfxr, CoreCLR or CoreLib file is missing or unreadable.",
                stageHelp};
    if (tool.resolutionMode != Mode::DeveloperHost)
    {
        for (const auto& dir : {tool.runtimeRoot / "sdk",
                                tool.runtimeRoot / "shared/Microsoft.AspNetCore.App"})
        {
            std::error_code ec;
            if (fs::is_directory(dir, ec))
                return {"runtime", Level::Error, dir, "Product.Toolchain.UnexpectedRuntimePayload",
                    "The private runtime contains an SDK or ASP.NET payload.", stageHelp};
        }
    }
    return {"runtime", Level::Info, tool.runtimeRoot, "Product.Toolchain.RuntimeFilesPresent",
        "The selected runtime's core files are readable.", {}};
}

void CheckTools(EnvironmentHealth& health, const EditorToolchainPaths& paths)
{
    const ManagedToolRuntime runtime(paths.managedRuntime);
    bool inspectedRuntime = false;
    for (auto id : {ManagedToolId::ProjectKit, ManagedToolId::Script, ManagedToolId::Packager})
    {
        try
        {
            const auto inspection = runtime.Inspect(id);
            const auto& tool = inspection.descriptor;
            health.resolution = tool.resolutionMode;
            health.rid = tool.rid;
            health.runtimeVersion = tool.runtimeVersion;
            if (id == ManagedToolId::ProjectKit)
            {
                for (const auto& note : tool.resolutionNotes)
                    health.checks.push_back({"source", Level::Warning, note.path,
                        note.code, note.message, stageHelp});
                if (tool.resolutionMode == Mode::DeveloperHost)
                    health.checks.push_back({"source", Level::Warning, tool.host,
                        "Product.Toolchain.DeveloperHost",
                        "An explicit developer host is active.",
                        "Use a staged runtime to check the product installation."});
            }
            if (!inspection.diagnostics.empty())
            {
                for (const auto& diagnostic : inspection.diagnostics)
                    health.checks.push_back({ManagedToolName(id), Level::Error,
                        diagnostic.path, diagnostic.code, diagnostic.message, stageHelp});
                continue;
            }
            if (!inspectedRuntime)
            {
                inspectedRuntime = true;
                health.checks.push_back(RuntimeFiles(tool));
                std::error_code ec;
                if (!paths.productRoot.empty() &&
                    !fs::equivalent(paths.productRoot, tool.trustedRoot, ec))
                    health.checks.push_back({"source", Level::Warning, tool.trustedRoot,
                        "Product.Toolchain.MixedRoots",
                        "Product resources and managed tools use different roots.",
                        "Check the installed host and Saga root overrides."});
            }
            health.checks.push_back(Dependencies(tool));
        }
        catch (const std::exception&)
        {
            health.checks.push_back({ManagedToolName(id), Level::Error, {},
                "Product.Toolchain.InspectionFailed",
                "The tool or its inventory could not be inspected.", stageHelp});
        }
    }
}

void CheckResources(EnvironmentHealth& health, const EditorToolchainPaths& paths)
{
    std::error_code ec;
    const auto distribution = paths.engineRoot / "Engine/Distribution/Packages";
    if (!paths.engineRoot.is_absolute() || !fs::is_directory(distribution, ec) ||
        fs::is_empty(distribution, ec) || ec)
        health.checks.push_back({"distribution", Level::Error, distribution,
            "Project.Toolchain.EngineDistributionMissing",
            "The engine package directory is missing, empty or unreadable.",
            "Check the engine root and installed Engine/Distribution/Packages."});
    else
        health.checks.push_back({"distribution", Level::Info, distribution,
            "Product.Toolchain.DistributionPresent", "The package directory is populated.", {}});

    if (!Readable(paths.runtimeBridge))
        health.checks.push_back({"bridge", Level::Error, paths.runtimeBridge,
            "Project.Toolchain.RuntimeBridgeMissing",
            "The selected RuntimeBridge is missing, empty or unreadable.",
            "Check SAGA_RUNTIME_BRIDGE or the SagaScriptRuntimeBridge build output."});
    else
        health.checks.push_back({"bridge", Level::Info, paths.runtimeBridge,
            "Product.Toolchain.BridgeReadable",
            "RuntimeBridge is readable. Assembly compatibility was not tested.", {}});

    const auto checkSeed = [&](const char* name, const fs::path& seed)
    {
        const auto manifest = seed / (std::string(name) + ".sagaproj");
        if (!Readable(manifest))
            health.checks.push_back({name, Level::Warning, manifest, "Project.Template.SeedMissing",
                "The project template manifest is missing or unreadable.",
                "Check the samples included with this installation."});
        else
            health.checks.push_back({name, Level::Info, manifest, "Product.Toolchain.SeedReadable",
                "The template manifest is readable.", {}});
    };
    checkSeed("StarterArena", paths.starterArenaSeed);
    checkSeed("EmptyProject", paths.emptyProjectSeed);
    checkSeed("Empty2DProject", paths.emptyProject2DSeed);
}
} // namespace

EnvironmentHealth InspectToolchain(const EditorToolchainPaths& paths)
{
    EnvironmentHealth health;
    CheckTools(health, paths);
    CheckResources(health, paths);
    return health;
}

EnvironmentHealth DiagnoseToolchain(const std::filesystem::path& productExecutable)
{
    try
    {
        return InspectToolchain(ResolveEditorToolchain(productExecutable));
    }
    catch (const std::exception&)
    {
        EnvironmentHealth health;
        health.checks.push_back({"environment", Level::Error, {},
            "Product.Toolchain.InspectionFailed", "Cannot inspect the editor environment.",
            "Check the executable location, root overrides and filesystem permissions."});
        return health;
    }
}

EditorDiagnosticSeverity EnvironmentHealth::Severity() const noexcept
{
    auto result = Level::Info;
    for (const auto& check : checks) result = std::max(result, check.severity);
    return result;
}

std::string EnvironmentHealth::ToJson() const
{
    Json rows = Json::array();
    for (const auto& check : checks)
        rows.push_back({{"component", check.component}, {"status", Status(check.severity)},
            {"code", check.code}, {"message", check.message}, {"suggestion", check.suggestion}});
    return Json{{"schemaVersion", 1}, {"scope", "static"}, {"status", Status(Severity())},
        {"resolution", Source(resolution)}, {"expectedRid", rid},
        {"expectedRuntime", runtimeVersion}, {"checks", std::move(rows)}}.dump();
}

std::string EnvironmentHealth::ToText() const
{
    std::ostringstream out;
    out << "Saga static checks: " << Status(Severity()) << " | " << Source(resolution)
        << " | expected " << rid << " " << runtimeVersion;
    for (const auto& check : checks)
    {
        out << '\n' << '[' << Status(check.severity) << "] " << check.component
            << " (" << check.code << ") " << check.message;
        if (!check.suggestion.empty()) out << " " << check.suggestion;
    }
    return out.str();
}
} // namespace SagaEditor
