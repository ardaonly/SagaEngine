// SPDX-License-Identifier: MPL-2.0
/// @file ScriptPackageValidator.cpp
/// @brief Implements packaged SagaScript artifact validation.

#include <SagaEngine/Scripting/ScriptPackageValidator.hpp>
#include "ScriptPackageValidatorDetail.h"

#include "SagaShared/Diagnostics/DiagnosticCategory.hpp"
#include "SagaShared/Diagnostics/DiagnosticSeverity.hpp"
#include "SagaShared/Diagnostics/DiagnosticSource.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
namespace SagaEngine::Scripting
{
using namespace ScriptPackageValidatorDetail;

namespace
{
constexpr std::string_view kCapabilityManifestFileName =
    "script_capabilities.json";

/// Return the absolute normalized package root for path policy checks.
[[nodiscard]] std::filesystem::path NormalizeRoot(
    const std::filesystem::path& packageRoot)
{
    return std::filesystem::absolute(packageRoot).lexically_normal();
}

/// Return whether a path is outside the normalized package root.
[[nodiscard]] bool PathEscapesRoot(
    const std::filesystem::path& packageRoot,
    const std::filesystem::path& candidate)
{
    const auto absoluteRoot = NormalizeRoot(packageRoot);
    const auto absolutePath = std::filesystem::absolute(candidate).lexically_normal();
    const auto relative = absolutePath.lexically_relative(absoluteRoot);
    if (relative.empty())
    {
        return false;
    }

    const auto first = *relative.begin();
    return first == ".." || first.empty();
}

/// Resolve a package-relative path and preserve absolute paths for validation.
[[nodiscard]] std::filesystem::path ResolvePackagePath(
    const std::filesystem::path& packageRoot,
    const std::filesystem::path& path)
{
    if (path.is_absolute())
    {
        return path.lexically_normal();
    }

    return (packageRoot / path).lexically_normal();
}

/// Return true when the artifact destination is allowed for the expected package.
[[nodiscard]] bool DestinationAllowed(
    std::string_view expectedDestination,
    std::string_view artifactDestination)
{
    return expectedDestination.empty() ||
           artifactDestination == expectedDestination ||
           artifactDestination == "shared";
}

/// Return true when the authority token conflicts with the expected destination.
[[nodiscard]] bool AuthorityConflictsWithDestination(
    std::string_view expectedDestination,
    std::string_view authority)
{
    return (expectedDestination == "server" && authority == "ClientOnly") ||
           (expectedDestination == "client" && authority == "ServerOnly");
}

/// Validate a path field that must stay package-relative and exist.
[[nodiscard]] std::optional<std::filesystem::path> ValidateExistingArtifactPath(
    const std::filesystem::path& packageRoot,
    const nlohmann::json& artifact,
    std::string_view field,
    std::size_t artifactIndex,
    ScriptPackageValidationResult& result)
{
    if (!HasStringField(artifact, field))
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ManifestInvalid,
            "Invalid script artifact manifest",
            "Script artifact entry is missing a required path field.");
        diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
        diagnostic.metadata["field"] = std::string(field);
        result.diagnostics.push_back(std::move(diagnostic));
        return std::nullopt;
    }

    const std::filesystem::path artifactPath(ReadStringField(artifact, field));
    if (artifactPath.empty() || artifactPath.is_absolute())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::InvalidArtifactPath,
            "Invalid script artifact path",
            "Script artifact paths must be package-relative.");
        AddArtifactMetadata(diagnostic, artifactIndex, field, artifactPath);
        result.diagnostics.push_back(std::move(diagnostic));
        return std::nullopt;
    }

    const auto resolvedPath = ResolvePackagePath(packageRoot, artifactPath);
    if (PathEscapesRoot(packageRoot, resolvedPath))
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::InvalidArtifactPath,
            "Invalid script artifact path",
            "Script artifact path must not escape the package root.");
        AddArtifactMetadata(diagnostic, artifactIndex, field, resolvedPath);
        result.diagnostics.push_back(std::move(diagnostic));
        return std::nullopt;
    }

    if (!std::filesystem::exists(resolvedPath))
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ArtifactMissing,
            "Script artifact file missing",
            "Script artifact manifest references a file that does not exist.");
        AddArtifactMetadata(diagnostic, artifactIndex, field, resolvedPath);
        result.diagnostics.push_back(std::move(diagnostic));
        return std::nullopt;
    }

    return resolvedPath;
}

/// Validate the root target framework without changing the manifest schema.
void ValidateTargetFramework(
    const nlohmann::json& root,
    const ScriptPackageValidationOptions& options,
    const std::filesystem::path& manifestPath,
    ScriptPackageValidationResult& result)
{
    if (options.expectedTargetFramework.empty())
    {
        return;
    }

    if (!HasStringField(root, "targetFramework") ||
        ReadStringField(root, "targetFramework") !=
            options.expectedTargetFramework)
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::UnsupportedTargetFramework,
            "Unsupported script target framework",
            "Script artifact manifest targetFramework does not match the runtime policy.");
        diagnostic.metadata["manifestPath"] = manifestPath.generic_string();
        diagnostic.metadata["expectedTargetFramework"] =
            options.expectedTargetFramework;
        if (HasStringField(root, "targetFramework"))
        {
            diagnostic.metadata["targetFramework"] =
                ReadStringField(root, "targetFramework");
        }
        result.diagnostics.push_back(std::move(diagnostic));
    }
}

[[nodiscard]] std::unordered_map<std::string, CapabilityManifestEntry>
BuildCapabilityEntryIndex(
    const nlohmann::json& root,
    const std::filesystem::path& manifestPath,
    ScriptPackageValidationResult& result)
{
    std::unordered_map<std::string, CapabilityManifestEntry> entries;
    const auto& scripts = root["scripts"];
    for (std::size_t index = 0; index < scripts.size(); ++index)
    {
        const auto& script = scripts[index];
        const auto scriptId = ReadStringField(script, "scriptId");
        if (entries.find(scriptId) != entries.end())
        {
            auto diagnostic = MakeDiagnostic(
                ScriptHostDiagnostics::CapabilityManifestMismatch,
                "Script capability manifest mismatch",
                "Script capability manifest contains duplicate entries for a script.");
            AddCapabilityManifestMetadata(diagnostic, manifestPath, "scriptId");
            diagnostic.metadata["scriptIndex"] = std::to_string(index);
            diagnostic.metadata["scriptId"] = scriptId;
            result.diagnostics.push_back(std::move(diagnostic));
            continue;
        }

        entries.emplace(scriptId, CapabilityManifestEntry{&script});
    }

    return entries;
}

/// Validate authority metadata against package policy.
void ValidateAuthorityMetadata(
    const nlohmann::json& artifact,
    const ScriptPackageValidationOptions& options,
    std::size_t artifactIndex,
    ScriptPackageValidationResult& result)
{
    if (!HasStringField(artifact, "authority") ||
        ReadStringField(artifact, "authority").empty())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::InvalidAuthority,
            "Invalid script authority",
            "Script artifact entry must include non-empty authority metadata.");
        diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
        diagnostic.metadata["field"] = "authority";
        result.diagnostics.push_back(std::move(diagnostic));
        return;
    }

    if (!options.enforceAuthorityDestination ||
        options.expectedPackageDestination.empty())
    {
        return;
    }

    const auto authority = ReadStringField(artifact, "authority");
    if (AuthorityConflictsWithDestination(
            options.expectedPackageDestination,
            authority))
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::InvalidAuthority,
            "Script authority does not match package destination",
            "Script artifact authority conflicts with the expected package destination.");
        diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
        diagnostic.metadata["expectedPackageDestination"] =
            options.expectedPackageDestination;
        diagnostic.metadata["authority"] = authority;
        result.diagnostics.push_back(std::move(diagnostic));
    }
}

/// Validate package destination metadata.
bool ValidatePackageDestination(
    const nlohmann::json& artifact,
    const ScriptPackageValidationOptions& options,
    std::size_t artifactIndex,
    ScriptPackageValidationResult& result)
{
    if (!HasStringField(artifact, "packageDestinationIntent") ||
        ReadStringField(artifact, "packageDestinationIntent").empty())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::PackageDestinationMismatch,
            "Script package destination missing",
            "Script artifact entry must include packageDestinationIntent.");
        diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
        diagnostic.metadata["field"] = "packageDestinationIntent";
        result.diagnostics.push_back(std::move(diagnostic));
        return false;
    }

    const auto destination =
        ReadStringField(artifact, "packageDestinationIntent");
    if (!DestinationAllowed(options.expectedPackageDestination, destination))
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::PackageDestinationMismatch,
            "Script package destination mismatch",
            "Script artifact package destination does not match the expected runtime domain.");
        diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
        diagnostic.metadata["expectedPackageDestination"] =
            options.expectedPackageDestination;
        diagnostic.metadata["packageDestinationIntent"] = destination;
        result.diagnostics.push_back(std::move(diagnostic));
        return false;
    }

    return true;
}

} // namespace

ScriptPackageValidationResult ScriptPackageValidator::ValidateLoadRequest(
    const ScriptPackageLoadRequest& request,
    const ScriptPackageValidationOptions& options)
{
    ScriptPackageValidationResult result;

    if (request.packageRoot.empty() ||
        !std::filesystem::exists(request.packageRoot) ||
        !std::filesystem::is_directory(request.packageRoot))
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ManifestInvalid,
            "Invalid script package root",
            "Script package root must be an existing directory.");
        diagnostic.metadata["packageRoot"] = request.packageRoot.generic_string();
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
    }

    const auto packageRoot = NormalizeRoot(request.packageRoot);
    const auto manifestPath =
        ResolvePackagePath(packageRoot, request.scriptArtifactManifest);
    if (request.scriptArtifactManifest.empty() ||
        PathEscapesRoot(packageRoot, manifestPath))
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::InvalidArtifactPath,
            "Invalid script artifact manifest path",
            "Script artifact manifest path must stay inside the package root.");
        diagnostic.metadata["manifestPath"] = manifestPath.generic_string();
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
    }

    std::ifstream input(manifestPath);
    if (!input.is_open())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ManifestMissing,
            "Script artifact manifest missing",
            "Script artifact manifest could not be opened.");
        diagnostic.metadata["manifestPath"] = manifestPath.generic_string();
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
    }

    nlohmann::json root;
    try
    {
        input >> root;
    }
    catch (const nlohmann::json::exception& exception)
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ManifestInvalid,
            "Invalid script artifact manifest",
            std::string("Script artifact manifest JSON parse failed: ") +
                exception.what());
        diagnostic.metadata["manifestPath"] = manifestPath.generic_string();
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
    }

    if (!root.is_object() ||
        !HasSupportedSchemaVersion(root) ||
        !root.contains("artifacts") ||
        !root["artifacts"].is_array())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ManifestInvalid,
            "Invalid script artifact manifest",
            "Script artifact manifest must be schemaVersion 1 with an artifacts array.");
        diagnostic.metadata["manifestPath"] = manifestPath.generic_string();
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
    }

    ValidateTargetFramework(root, options, manifestPath, result);

    const auto& artifacts = root["artifacts"];
    if (artifacts.empty())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ManifestInvalid,
            "Invalid script artifact manifest",
            "Script artifact manifest must contain at least one artifact.");
        diagnostic.metadata["manifestPath"] = manifestPath.generic_string();
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
    }

    const auto capabilityManifestPath =
        manifestPath.parent_path() / kCapabilityManifestFileName;
    const auto capabilityManifest =
        LoadCapabilityManifest(capabilityManifestPath, result);
    if (capabilityManifest.has_value() &&
        ValidateCapabilityManifestShape(
            *capabilityManifest,
            capabilityManifestPath,
            result))
    {
        const auto capabilityEntries = BuildCapabilityEntryIndex(
            *capabilityManifest,
            capabilityManifestPath,
            result);
        ValidateCapabilityManifestConsistency(
            artifacts,
            capabilityManifestPath,
            capabilityEntries,
            result);
    }

    for (std::size_t index = 0; index < artifacts.size(); ++index)
    {
        const auto& artifact = artifacts[index];
        if (!artifact.is_object())
        {
            auto diagnostic = MakeDiagnostic(
                ScriptHostDiagnostics::ManifestInvalid,
                "Invalid script artifact manifest",
                "Script artifact entries must be JSON objects.");
            diagnostic.metadata["artifactIndex"] = std::to_string(index);
                result.diagnostics.push_back(std::move(diagnostic));
                continue;
        }

        ValidateCapabilityMetadata(artifact, index, result);
        ValidateAuthorityMetadata(artifact, options, index, result);

        const auto assemblyPath = ValidateExistingArtifactPath(
            packageRoot,
            artifact,
            "assemblyPath",
            index,
            result);

        if (options.requireRuntimeConfig)
        {
            static_cast<void>(ValidateExistingArtifactPath(
                packageRoot,
                artifact,
                "runtimeConfigPath",
                index,
                result));
        }

        ValidateArtifactHash(artifact, assemblyPath, index, result);

        static_cast<void>(ValidatePackageDestination(
            artifact,
            options,
            index,
            result));
    }

    if (result.diagnostics.empty())
    {
        ValidateCapabilityGrantPolicy(artifacts, result);
    }

    result.artifactCount = artifacts.size();
    result.succeeded = result.diagnostics.empty();
    return result;
}

} // namespace SagaEngine::Scripting
