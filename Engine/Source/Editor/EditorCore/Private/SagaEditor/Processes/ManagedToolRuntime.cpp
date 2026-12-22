// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Processes/ManagedToolRuntime.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaEditor/Processes/ToolEnvironment.h"

#include "SagaEditor/Documents/Document.h"
#include "SagaManagedToolRuntimeConfig.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <fstream>
#include <tuple>
#include <string_view>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

std::filesystem::path CurrentExecutable()
{
    return SagaEngine::Core::CurrentExecutablePath();
}

std::filesystem::path HostPath(std::filesystem::path root)
{
#ifdef _WIN32
    return root / "dotnet.exe";
#else
    return root / "dotnet";
#endif
}

std::filesystem::path Canonical(const std::filesystem::path& path)
{
    std::error_code error;
    if (path.empty()) return {};
    const auto absolute = std::filesystem::absolute(path, error);
    if (error) return {};
    const auto value = std::filesystem::weakly_canonical(absolute, error);
    return error ? std::filesystem::path{} : value;
}

bool Contained(const std::filesystem::path& root, const std::filesystem::path& path)
{
    return ContainsCanonicalToolPath(Canonical(root), Canonical(path));
}

bool IsStage(const std::filesystem::path& root, ManagedToolResolutionMode mode,
             ManagedToolDescriptor& descriptor)
{
    std::error_code error;
    const auto manifest = root / "managed-tool-runtime.json";
    const auto host = HostPath(root / "runtime/dotnet");
    const bool hasManifest = std::filesystem::is_regular_file(manifest, error);
    const bool hasHost = std::filesystem::is_regular_file(host, error);
    if (hasManifest && hasHost) return true;
    if (hasManifest || hasHost)
    {
        const bool installed = mode == ManagedToolResolutionMode::Installed;
        descriptor.resolutionNotes.push_back({
            installed ? "Product.Toolchain.IncompleteInstallation" :
                        "Product.Toolchain.IncompleteBuildStage",
            hasHost ? "Skipped a runtime candidate with no readable manifest." :
                      "Skipped a runtime candidate with no private host.",
            hasHost ? manifest : host, {}});
    }
    return false;
}

std::filesystem::path FindInstalledRoot(std::filesystem::path anchor,
                                        ManagedToolDescriptor& descriptor)
{
    std::error_code error;
    anchor = std::filesystem::absolute(anchor, error);
    if (error) return {};
    auto cursor = std::filesystem::is_regular_file(anchor, error) ?
        anchor.parent_path() : anchor;
    while (!cursor.empty())
    {
        if (std::filesystem::is_directory(cursor / "bin", error) &&
            IsStage(cursor, ManagedToolResolutionMode::Installed, descriptor))
            return cursor;
        const auto parent = cursor.parent_path();
        if (parent == cursor) break;
        cursor = parent;
    }
    return {};
}

std::filesystem::path FindRepositoryRoot(std::filesystem::path anchor)
{
    std::error_code error;
    anchor = std::filesystem::absolute(anchor, error);
    if (error) return {};
    auto cursor = std::filesystem::is_regular_file(anchor, error) ?
        anchor.parent_path() : anchor;
    while (!cursor.empty())
    {
        if (std::filesystem::is_regular_file(
                cursor / "Config/managed-tool-runtime.json", error) &&
            std::filesystem::is_directory(cursor / "Tools/SagaScript", error))
            return cursor;
        const auto parent = cursor.parent_path();
        if (parent == cursor) break;
        cursor = parent;
    }
    return {};
}

struct ToolIdentity
{
    const char* id;
    const char* directory;
    const char* assembly;
};

ToolIdentity Identity(ManagedToolId id)
{
    switch (id)
    {
    case ManagedToolId::ProjectKit:
        return {"ProjectKit", SAGA_MANAGED_PROJECTKIT_DIRECTORY, SAGA_MANAGED_PROJECTKIT_ASSEMBLY};
    case ManagedToolId::Script:
        return {"Script", SAGA_MANAGED_SCRIPT_DIRECTORY, SAGA_MANAGED_SCRIPT_ASSEMBLY};
    case ManagedToolId::Packager:
        return {"Packager", SAGA_MANAGED_PACKAGER_DIRECTORY, SAGA_MANAGED_PACKAGER_ASSEMBLY};
    }
    return {};
}

ManagedToolDiagnostic Diagnostic(std::string code, std::string message,
                                 std::filesystem::path path)
{
    return {std::move(code), std::move(message), std::move(path), {}};
}

bool ExecutableFile(const std::filesystem::path& path)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) return false;
#ifndef _WIN32
    const auto permissions = std::filesystem::status(path, error).permissions();
    if (error || (permissions & (std::filesystem::perms::owner_exec |
                                 std::filesystem::perms::group_exec |
                                 std::filesystem::perms::others_exec)) ==
                    std::filesystem::perms::none)
        return false;
#endif
    return true;
}

std::tuple<int, int, int> VersionTuple(std::string_view version)
{
    int values[3]{};
    for (int i = 0; i < 3; ++i)
    {
        const auto end = version.find('.');
        const auto part = version.substr(0, end);
        if ((end == std::string_view::npos) != (i == 2) || part.empty() ||
            part.front() < '0' || part.front() > '9' ||
            (part.size() > 1 && part.front() == '0'))
            throw std::invalid_argument("expected major.minor.patch");
        const auto last = part.data() + part.size();
        const auto parsed = std::from_chars(part.data(), last, values[i]);
        if (parsed.ec != std::errc{} || parsed.ptr != last)
            throw std::invalid_argument("invalid version component");
        if (i != 2) version.remove_prefix(end + 1);
    }
    return {values[0], values[1], values[2]};
}

bool MatchesPlatform(const Json& manifest, const ManagedToolDescriptor& descriptor)
{
    const auto rid = manifest.value("rid", std::string{});
    if (rid == descriptor.rid) return true;
    // Only a repository manifest may describe the selected target in a map.
    // Never accept a different RID in a published or captured runtime.
    if (descriptor.resolutionMode != ManagedToolResolutionMode::DeveloperHost ||
        rid != SAGA_MANAGED_SOURCE_RID || !manifest.contains("platformAssets"))
        return false;
    const auto& assets = manifest.at("platformAssets");
    return assets.contains(descriptor.rid) &&
        assets.at(descriptor.rid).value("sha512", std::string{}) ==
            SAGA_MANAGED_RUNTIME_ARCHIVE_SHA512;
}

bool MatchesTool(const Json& tools, ManagedToolId id)
{
    if (!tools.is_array()) return false;
    const auto expected = Identity(id);
    bool found = false;
    for (const auto& tool : tools)
    {
        const bool sameId = tool.value("id", std::string{}) == expected.id;
        const bool directory = tool.value("directory", std::string{}) == expected.directory;
        const bool assembly = tool.value("assembly", std::string{}) == expected.assembly;
        if (!sameId && !directory && !assembly) continue;
        if (found || !sameId || !directory || !assembly) return false;
        found = true;
    }
    return found;
}

std::vector<ManagedToolDiagnostic> Preflight(const ManagedToolDescriptor& descriptor)
{
    std::vector<ManagedToolDiagnostic> diagnostics;
    if (descriptor.trustedRoot.empty() || descriptor.host.empty())
    {
        diagnostics.push_back(Diagnostic(
            "Product.Toolchain.RuntimeMissing",
            "Saga's private managed-tool runtime could not be resolved.",
            descriptor.trustedRoot));
        return diagnostics;
    }
    // Some Windows filesystems cannot weakly canonicalize a missing leaf.
    // Refine only the failure diagnostic, never permit a failed containment check.
    const auto missingLeaf = [&](const std::filesystem::path& path)
    {
        std::error_code error;
        return Contained(descriptor.trustedRoot, path.parent_path()) &&
            std::filesystem::symlink_status(path, error).type() ==
                std::filesystem::file_type::not_found;
    };
    const auto requiredPaths = {
        descriptor.manifest, descriptor.dll, descriptor.runtimeConfig, descriptor.deps};
    for (const auto& path : requiredPaths)
    {
        if (!Contained(descriptor.trustedRoot, path))
        {
            if (missingLeaf(path))
            {
                const bool assembly = path == descriptor.dll;
                return {Diagnostic(assembly ? "Product.Toolchain.ToolMissing" :
                    "Product.Toolchain.ToolMetadataMissing",
                    assembly ? "The managed tool assembly is missing." :
                    "A managed tool metadata file is missing.", path)};
            }
            diagnostics.push_back(Diagnostic(
                "Product.Toolchain.RuntimeCorrupt",
                "A managed-tool path escapes the trusted Saga runtime root.", path));
            return diagnostics;
        }
    }
    if (descriptor.resolutionMode != ManagedToolResolutionMode::DeveloperHost &&
        (!Contained(descriptor.trustedRoot, descriptor.host) ||
         !Contained(descriptor.trustedRoot, descriptor.runtimeRoot)))
    {
        if (missingLeaf(descriptor.host))
            return {Diagnostic("Product.Toolchain.RuntimeMissing",
                "Saga's private dotnet host is missing.", descriptor.host)};
        diagnostics.push_back(Diagnostic(
            "Product.Toolchain.RuntimeCorrupt",
            "Saga's managed runtime escapes the trusted product root.",
            descriptor.runtimeRoot));
        return diagnostics;
    }
    if (!ExecutableFile(descriptor.host))
    {
        diagnostics.push_back(Diagnostic(
            "Product.Toolchain.RuntimeMissing",
            "Saga's private dotnet host is missing or is not executable.",
            descriptor.host));
        return diagnostics;
    }
    const auto shared = descriptor.runtimeRoot / "shared" /
        descriptor.framework / descriptor.runtimeVersion;
    const auto fxr = descriptor.runtimeRoot / "host/fxr" / descriptor.runtimeVersion;
    std::error_code error;
    if (!std::filesystem::is_directory(shared, error) ||
        !std::filesystem::is_directory(fxr, error) ||
        !Contained(descriptor.runtimeRoot, shared) ||
        !Contained(descriptor.runtimeRoot, fxr))
    {
        diagnostics.push_back(Diagnostic(
            "Product.Toolchain.RuntimeCorrupt",
            "Saga's private runtime does not contain the exact pinned shared framework and hostfxr.",
            descriptor.runtimeRoot));
        return diagnostics;
    }
    if (!std::filesystem::is_regular_file(descriptor.dll, error))
    {
        diagnostics.push_back(Diagnostic(
            "Product.Toolchain.ToolMissing",
            "The managed tool assembly is missing.", descriptor.dll));
        return diagnostics;
    }
    for (const auto& file : {descriptor.manifest, descriptor.runtimeConfig, descriptor.deps})
    {
        if (!std::filesystem::is_regular_file(file, error))
            return {Diagnostic("Product.Toolchain.ToolMetadataMissing",
                "A managed tool metadata file is missing.", file)};
    }
    bool readingManifest = true;
    try
    {
        std::ifstream manifestInput(descriptor.manifest, std::ios::binary);
        const auto manifest = Json::parse(manifestInput);
        if (!manifest.contains("schemaVersion") || !manifest.at("schemaVersion").is_number_integer() ||
            manifest.at("schemaVersion") != 1 ||
            manifest.value("framework", std::string{}) != descriptor.framework ||
            manifest.value("targetFramework", std::string{}) !=
                SAGA_MANAGED_TARGET_FRAMEWORK ||
            manifest.value("minimumRuntimeVersion", std::string{}) !=
                descriptor.minimumVersion ||
            manifest.value("runtimeVersion", std::string{}) !=
                descriptor.runtimeVersion)
        {
            diagnostics.push_back(Diagnostic(
                "Product.Toolchain.RuntimeIncompatible",
                "The managed runtime manifest does not match Saga's pinned runtime.",
                descriptor.manifest));
            return diagnostics;
        }
        if (!MatchesPlatform(manifest, descriptor))
            return {Diagnostic("Product.Toolchain.RuntimeIncompatible",
                "The manifest does not select Saga's pinned runtime for this platform.",
                descriptor.manifest)};
        if (!MatchesTool(manifest.at("tools"), descriptor.id))
        {
            diagnostics.push_back(Diagnostic(
                "Product.Toolchain.ToolMetadataMissing",
                "Expected one matching tool id, directory and assembly in the manifest.",
                descriptor.manifest));
            return diagnostics;
        }

        readingManifest = false;
        std::ifstream input(descriptor.runtimeConfig, std::ios::binary);
        const auto config = Json::parse(input);
        const auto& runtime = config.at("runtimeOptions");
        const auto& framework = runtime.at("framework");
        const auto family = framework.value("name", std::string{});
        const auto version = framework.value("version", std::string{});
        const auto tfm = runtime.value("tfm", std::string{});
        if (family != descriptor.framework || tfm != SAGA_MANAGED_TARGET_FRAMEWORK ||
            version.empty())
        {
            diagnostics.push_back(Diagnostic(
                "Product.Toolchain.RuntimeIncompatible",
                "The tool targets a different framework family or target framework.",
                descriptor.runtimeConfig));
            return diagnostics;
        }
        const auto requested = VersionTuple(version);
        const auto minimum = VersionTuple(descriptor.minimumVersion);
        const auto pinned = VersionTuple(descriptor.runtimeVersion);
        if (std::get<0>(requested) != std::get<0>(pinned) ||
            requested < minimum || pinned < requested)
        {
            diagnostics.push_back(Diagnostic(
                "Product.Toolchain.RuntimeIncompatible",
                "The tool runtime requirement is incompatible with Saga's pinned runtime.",
                descriptor.runtimeConfig));
            return diagnostics;
        }
    }
    catch (const std::exception& error)
    {
        auto diagnostic = Diagnostic(
            "Product.Toolchain.ToolMetadataMissing",
            readingManifest ? "The managed runtime manifest is malformed." :
                "The managed tool runtimeconfig is malformed.",
            readingManifest ? descriptor.manifest : descriptor.runtimeConfig);
        diagnostic.metadata.emplace("detail",
            std::string(error.what()).substr(0, 256));
        diagnostics.push_back(std::move(diagnostic));
    }
    return diagnostics;
}

std::optional<ManagedToolDiagnostic> VerifyExpectedInventory(
    const ManagedToolDescriptor& descriptor,
    const std::map<std::filesystem::path, std::string>& expected)
{
    if (expected.empty()) return std::nullopt;
    std::map<std::filesystem::path, std::string> actual;
    std::error_code error;
    if (std::filesystem::is_symlink(descriptor.trustedRoot, error) ||
        !std::filesystem::is_directory(descriptor.trustedRoot, error))
        return Diagnostic("Product.Toolchain.InventoryMismatch",
            "The captured managed runtime root is unavailable or aliased.",
            descriptor.trustedRoot);
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             descriptor.trustedRoot, error))
    {
        if (error || entry.is_symlink() ||
            (!entry.is_directory() && !entry.is_regular_file()))
            return Diagnostic("Product.Toolchain.InventoryMismatch",
                "The captured managed runtime contains an unexpected entry.", entry.path());
        if (entry.is_directory()) continue;
        const auto relative = std::filesystem::relative(
            entry.path(), descriptor.trustedRoot, error).lexically_normal();
        const auto bytes = error ? std::string{} : ReadDocumentBytes(entry.path(), error);
        if (error || relative.empty() || relative.is_absolute() ||
            *relative.begin() == "..")
            return Diagnostic("Product.Toolchain.InventoryMismatch",
                "A captured managed runtime member could not be verified.", entry.path());
        actual.emplace(relative, HashDocumentBytes(bytes));
    }
    if (actual != expected)
        return Diagnostic("Product.Toolchain.InventoryMismatch",
            "The complete captured managed runtime inventory changed before launch.",
            descriptor.trustedRoot);
    return std::nullopt;
}

ToolProcessResult PreflightProcessFailure(
    const std::vector<ManagedToolDiagnostic>& diagnostics)
{
    ToolProcessResult process;
    if (!diagnostics.empty())
    {
        process.diagnosticCode = diagnostics.front().code;
        process.diagnosticMessage = diagnostics.front().message;
        process.standardError = diagnostics.front().message;
    }
    return process;
}
} // namespace

const char* ManagedToolName(ManagedToolId id) noexcept
{
    return Identity(id).assembly;
}

ManagedToolRuntime::ManagedToolRuntime(ManagedToolRuntimeOptions options)
    : options_(std::move(options))
{}

ManagedToolDescriptor ManagedToolRuntime::Resolve(ManagedToolId id) const
{
    ManagedToolDescriptor descriptor;
    descriptor.id = id;
    descriptor.framework = SAGA_MANAGED_FRAMEWORK;
    descriptor.minimumVersion = SAGA_MANAGED_MINIMUM_RUNTIME_VERSION;
    descriptor.runtimeVersion = SAGA_MANAGED_RUNTIME_VERSION;
    descriptor.rid = SAGA_MANAGED_RUNTIME_RID;

    const auto anchor = options_.productExecutable.empty() ?
        CurrentExecutable() : options_.productExecutable;
    std::filesystem::path stage;
    if (!options_.testStage.empty())
    {
        stage = options_.testStage;
        descriptor.resolutionMode = ManagedToolResolutionMode::TestStage;
    }
    else if (const auto installed = FindInstalledRoot(anchor, descriptor); !installed.empty())
    {
        stage = installed;
        descriptor.resolutionMode = ManagedToolResolutionMode::Installed;
    }
    else if (const auto configured = EnvironmentPath("SAGA_MANAGED_TOOL_STAGE");
             !configured.empty())
    {
        stage = configured;
        descriptor.resolutionMode = ManagedToolResolutionMode::EnvironmentStage;
    }
    else if (!anchor.empty())
    {
        const auto executable = Canonical(anchor);
        const auto candidate = executable.parent_path().parent_path() /
            SAGA_MANAGED_BUILD_STAGE_DIRECTORY;
        if (!executable.empty() &&
            IsStage(candidate, ManagedToolResolutionMode::BuildStage, descriptor))
        {
            stage = candidate;
            descriptor.resolutionMode = ManagedToolResolutionMode::BuildStage;
        }
    }

    const auto identity = Identity(id);
    if (!stage.empty())
    {
        descriptor.trustedRoot = Canonical(stage);
        descriptor.runtimeRoot = descriptor.trustedRoot / "runtime/dotnet";
        descriptor.host = HostPath(descriptor.runtimeRoot);
        descriptor.toolRoot = descriptor.trustedRoot / "tools" / identity.directory;
    }
    else
    {
        auto host = options_.developerDotnetHost;
        if (host.empty()) host = EnvironmentPath("SAGA_DEVELOPER_DOTNET_HOST");
        const auto repository = FindRepositoryRoot(anchor);
        if (!host.empty() && !repository.empty())
        {
            descriptor.resolutionMode = ManagedToolResolutionMode::DeveloperHost;
            descriptor.trustedRoot = Canonical(repository);
            descriptor.manifest =
                descriptor.trustedRoot / "Config/managed-tool-runtime.json";
            descriptor.host = Canonical(host);
            descriptor.runtimeRoot = descriptor.host.parent_path();
            descriptor.toolRoot = descriptor.trustedRoot / "Tools" /
                identity.directory / "bin/Release" / SAGA_MANAGED_TARGET_FRAMEWORK;
        }
    }
    if (!stage.empty())
        descriptor.manifest = descriptor.trustedRoot / "managed-tool-runtime.json";
    descriptor.dll = descriptor.toolRoot / (std::string(identity.assembly) + ".dll");
    descriptor.runtimeConfig = descriptor.toolRoot /
        (std::string(identity.assembly) + ".runtimeconfig.json");
    descriptor.deps = descriptor.toolRoot /
        (std::string(identity.assembly) + ".deps.json");
    return descriptor;
}

ManagedToolInspection ManagedToolRuntime::Inspect(ManagedToolId id) const
{
    ManagedToolInspection result;
    result.descriptor = Resolve(id);
    result.diagnostics = Preflight(result.descriptor);
    if (result.diagnostics.empty())
        if (const auto inventory = VerifyExpectedInventory(
                result.descriptor, options_.expectedInventory))
            result.diagnostics.push_back(*inventory);
    return result;
}

ManagedToolInvocation ManagedToolRuntime::PrepareInvocation(
    ManagedToolId id, std::vector<std::string> arguments,
    ToolProcessRequest processOptions) const
{
    ManagedToolInvocation invocation{Inspect(id), std::nullopt};
    if (!invocation.diagnostics.empty()) return invocation;
    processOptions.executable = invocation.descriptor.host;
    processOptions.arguments.insert(processOptions.arguments.end(),
        std::make_move_iterator(arguments.begin()),
        std::make_move_iterator(arguments.end()));
    processOptions.arguments.insert(processOptions.arguments.begin(),
        invocation.descriptor.dll.string());
    processOptions.environment["DOTNET_ROOT"] =
        invocation.descriptor.runtimeRoot.string();
    processOptions.environment["DOTNET_ROOT_X64"] =
        invocation.descriptor.runtimeRoot.string();
    processOptions.environment["DOTNET_HOST_PATH"] =
        invocation.descriptor.host.string();
    processOptions.environment["DOTNET_MULTILEVEL_LOOKUP"] = "0";
    // Managed tools emit canonical machine data and never use localized
    // collation. This keeps the portable Microsoft runtime independent of a
    // machine-global ICU installation (notably on NixOS).
    processOptions.environment["DOTNET_SYSTEM_GLOBALIZATION_INVARIANT"] = "1";
    invocation.process = std::move(processOptions);
    return invocation;
}

ManagedToolProcessResult ManagedToolRuntime::Run(
    ManagedToolId id, std::vector<std::string> arguments,
    ToolProcessRequest processOptions) const
{
    const auto invocation = PrepareInvocation(
        id, std::move(arguments), std::move(processOptions));
    ManagedToolProcessResult result;
    result.descriptor = invocation.descriptor;
    result.preflightDiagnostics = invocation.diagnostics;
    if (!invocation.Ready())
    {
        result.process = PreflightProcessFailure(result.preflightDiagnostics);
        return result;
    }
    result.process = ToolProcessRunner{}.Run(*invocation.process);
    if (result.process.classification == ToolProcessExitClassification::NotStarted)
    {
        result.process.diagnosticCode =
            "Product.Toolchain.ToolLaunchFailed";
    }
    else if (!result.process.Succeeded() &&
             result.process.classification != ToolProcessExitClassification::Cancelled &&
             result.process.classification != ToolProcessExitClassification::TimedOut)
    {
        result.process.diagnosticCode = "Product.Toolchain.ToolExited";
    }
    return result;
}

} // namespace SagaEditor
