// SPDX-License-Identifier: MPL-2.0
/// @file ScriptPackageValidatorCapabilities.cpp
/// @brief Checking a script package's capabilities: its metadata, grants and
///        the capability manifest.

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

/// Return an array of strings when the field has the expected shape.
[[nodiscard]] std::optional<std::vector<std::string>> ReadStringArrayField(
    const nlohmann::json& object,
    std::string_view field)
{
    const auto iterator = object.find(field);
    if (iterator == object.end() || !iterator->is_array())
    {
        return std::nullopt;
    }

    std::vector<std::string> values;
    for (const auto& value : *iterator)
    {
        if (!value.is_string())
        {
            return std::nullopt;
        }

        values.push_back(value.get<std::string>());
    }

    std::sort(values.begin(), values.end());
    return values;
}

[[nodiscard]] std::vector<std::string> UniqueSortedStrings(
    std::vector<std::string> values)
{
    values.erase(std::unique(values.begin(), values.end()), values.end());
    return values;
}

} // namespace

} // namespace SagaEngine::Scripting

namespace SagaEngine::Scripting::ScriptPackageValidatorDetail
{

/// Validate requested and granted capability arrays.
void ValidateCapabilityMetadata(
    const nlohmann::json& artifact,
    std::size_t artifactIndex,
    ScriptPackageValidationResult& result)
{
    for (const auto field : {"requestedCapabilities", "grantedCapabilities"})
    {
        if (ReadStringArrayField(artifact, field).has_value())
        {
            continue;
        }

        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::InvalidCapabilityMetadata,
            "Invalid script capability metadata",
            "Script artifact capability metadata must be arrays of strings.");
        diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
        diagnostic.metadata["field"] = field;
        result.diagnostics.push_back(std::move(diagnostic));
    }
}

} // namespace SagaEngine::Scripting::ScriptPackageValidatorDetail

namespace SagaEngine::Scripting
{
using namespace ScriptPackageValidatorDetail;

namespace
{

void AddCapabilityGrantDiagnostic(
    ScriptPackageValidationResult& result,
    std::size_t artifactIndex,
    std::string_view scriptId,
    std::string capability,
    const char* code,
    std::string title,
    std::string message)
{
    auto diagnostic = MakeDiagnostic(
        code,
        std::move(title),
        std::move(message));
    diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
    diagnostic.metadata["scriptId"] = std::string(scriptId);
    diagnostic.metadata["capability"] = std::move(capability);
    diagnostic.metadata["field"] = "grantedCapabilities";
    result.diagnostics.push_back(std::move(diagnostic));
}

} // namespace

} // namespace SagaEngine::Scripting

namespace SagaEngine::Scripting::ScriptPackageValidatorDetail
{

void ValidateCapabilityGrantPolicy(
    const nlohmann::json& artifacts,
    ScriptPackageValidationResult& result)
{
    for (std::size_t artifactIndex = 0; artifactIndex < artifacts.size();
         ++artifactIndex)
    {
        const auto& artifact = artifacts[artifactIndex];
        if (!artifact.is_object())
        {
            continue;
        }

        const auto requested =
            ReadStringArrayField(artifact, "requestedCapabilities");
        const auto granted =
            ReadStringArrayField(artifact, "grantedCapabilities");
        if (!requested.has_value() || !granted.has_value())
        {
            continue;
        }

        const auto requestedSet = UniqueSortedStrings(*requested);
        const auto grantedSet = UniqueSortedStrings(*granted);
        const auto scriptId = HasStringField(artifact, "scriptId")
            ? ReadStringField(artifact, "scriptId")
            : std::string{};

        for (const auto& capability : requestedSet)
        {
            if (std::binary_search(
                    grantedSet.begin(),
                    grantedSet.end(),
                    capability))
            {
                continue;
            }

            AddCapabilityGrantDiagnostic(
                result,
                artifactIndex,
                scriptId,
                capability,
                ScriptHostDiagnostics::CapabilityGrantMissing,
                "Script capability grant missing",
                "Script artifact requests a capability that was not granted.");
        }

        for (const auto& capability : grantedSet)
        {
            if (std::binary_search(
                    requestedSet.begin(),
                    requestedSet.end(),
                    capability))
            {
                continue;
            }

            AddCapabilityGrantDiagnostic(
                result,
                artifactIndex,
                scriptId,
                capability,
                ScriptHostDiagnostics::CapabilityGrantUnexpected,
                "Unexpected script capability grant",
                "Script artifact grants a capability that was not requested.");
        }
    }
}

[[nodiscard]] std::optional<nlohmann::json> LoadCapabilityManifest(
    const std::filesystem::path& manifestPath,
    ScriptPackageValidationResult& result)
{
    std::ifstream input(manifestPath);
    if (!input.is_open())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::CapabilityManifestMissing,
            "Script capability manifest missing",
            "Script capability manifest could not be opened.");
        AddCapabilityManifestMetadata(diagnostic, manifestPath);
        result.diagnostics.push_back(std::move(diagnostic));
        return std::nullopt;
    }

    nlohmann::json root;
    try
    {
        input >> root;
    }
    catch (const nlohmann::json::exception& exception)
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::CapabilityManifestInvalid,
            "Invalid script capability manifest",
            std::string("Script capability manifest JSON parse failed: ") +
                exception.what());
        AddCapabilityManifestMetadata(diagnostic, manifestPath);
        result.diagnostics.push_back(std::move(diagnostic));
        return std::nullopt;
    }

    return root;
}

[[nodiscard]] bool ValidateCapabilityManifestShape(
    const nlohmann::json& root,
    const std::filesystem::path& manifestPath,
    ScriptPackageValidationResult& result)
{
    if (!root.is_object() ||
        !HasSupportedSchemaVersion(root) ||
        !root.contains("scripts") ||
        !root["scripts"].is_array() ||
        root["scripts"].empty())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::CapabilityManifestInvalid,
            "Invalid script capability manifest",
            "Script capability manifest must be schemaVersion 1 with a non-empty scripts array.");
        AddCapabilityManifestMetadata(diagnostic, manifestPath);
        result.diagnostics.push_back(std::move(diagnostic));
        return false;
    }

    bool valid = true;
    const auto& scripts = root["scripts"];
    for (std::size_t index = 0; index < scripts.size(); ++index)
    {
        const auto& script = scripts[index];
        if (!script.is_object())
        {
            auto diagnostic = MakeDiagnostic(
                ScriptHostDiagnostics::CapabilityManifestInvalid,
                "Invalid script capability manifest",
                "Script capability entries must be JSON objects.");
            AddCapabilityManifestMetadata(diagnostic, manifestPath, "scripts");
            diagnostic.metadata["scriptIndex"] = std::to_string(index);
            result.diagnostics.push_back(std::move(diagnostic));
            valid = false;
            continue;
        }

        for (const auto field :
             {"scriptId", "authority", "packageDestinationIntent"})
        {
            if (HasStringField(script, field) &&
                !ReadStringField(script, field).empty())
            {
                continue;
            }

            auto diagnostic = MakeDiagnostic(
                ScriptHostDiagnostics::CapabilityManifestInvalid,
                "Invalid script capability manifest",
                "Script capability entry is missing required metadata.");
            AddCapabilityManifestMetadata(diagnostic, manifestPath, field);
            diagnostic.metadata["scriptIndex"] = std::to_string(index);
            result.diagnostics.push_back(std::move(diagnostic));
            valid = false;
        }

        for (const auto field : {"requestedCapabilities", "grantedCapabilities"})
        {
            if (ReadStringArrayField(script, field).has_value())
            {
                continue;
            }

            auto diagnostic = MakeDiagnostic(
                ScriptHostDiagnostics::CapabilityManifestInvalid,
                "Invalid script capability manifest",
                "Script capability metadata must be arrays of strings.");
            AddCapabilityManifestMetadata(diagnostic, manifestPath, field);
            diagnostic.metadata["scriptIndex"] = std::to_string(index);
            result.diagnostics.push_back(std::move(diagnostic));
            valid = false;
        }
    }

    return valid;
}

} // namespace SagaEngine::Scripting::ScriptPackageValidatorDetail

namespace SagaEngine::Scripting
{
using namespace ScriptPackageValidatorDetail;

namespace
{

void AddCapabilityMismatchDiagnostic(
    ScriptPackageValidationResult& result,
    const std::filesystem::path& manifestPath,
    std::size_t artifactIndex,
    std::string_view scriptId,
    std::string_view field,
    std::string_view message)
{
    auto diagnostic = MakeDiagnostic(
        ScriptHostDiagnostics::CapabilityManifestMismatch,
        "Script capability manifest mismatch",
        std::string(message));
    AddCapabilityManifestMetadata(diagnostic, manifestPath, field);
    diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
    diagnostic.metadata["scriptId"] = std::string(scriptId);
    result.diagnostics.push_back(std::move(diagnostic));
}

} // namespace

} // namespace SagaEngine::Scripting

namespace SagaEngine::Scripting::ScriptPackageValidatorDetail
{

void ValidateCapabilityManifestConsistency(
    const nlohmann::json& artifacts,
    const std::filesystem::path& manifestPath,
    const std::unordered_map<std::string, CapabilityManifestEntry>& entries,
    ScriptPackageValidationResult& result)
{
    for (std::size_t artifactIndex = 0; artifactIndex < artifacts.size();
         ++artifactIndex)
    {
        const auto& artifact = artifacts[artifactIndex];
        if (!artifact.is_object() || !HasStringField(artifact, "scriptId") ||
            ReadStringField(artifact, "scriptId").empty())
        {
            continue;
        }

        const auto scriptId = ReadStringField(artifact, "scriptId");
        const auto entryIterator = entries.find(scriptId);
        if (entryIterator == entries.end())
        {
            AddCapabilityMismatchDiagnostic(
                result,
                manifestPath,
                artifactIndex,
                scriptId,
                "scriptId",
                "Script artifact has no matching capability manifest entry.");
            continue;
        }

        const auto& capability = *entryIterator->second.json;
        for (const auto field : {"authority", "packageDestinationIntent"})
        {
            if (!HasStringField(artifact, field) ||
                ReadStringField(artifact, field).empty())
            {
                continue;
            }

            if (ReadStringField(artifact, field) == ReadStringField(capability, field))
            {
                continue;
            }

            AddCapabilityMismatchDiagnostic(
                result,
                manifestPath,
                artifactIndex,
                scriptId,
                field,
                "Script artifact metadata does not match the capability manifest.");
        }

        for (const auto field : {"requestedCapabilities", "grantedCapabilities"})
        {
            const auto artifactValues = ReadStringArrayField(artifact, field);
            if (!artifactValues.has_value())
            {
                continue;
            }

            const auto capabilityValues = ReadStringArrayField(capability, field);
            if (capabilityValues.has_value() &&
                *artifactValues == *capabilityValues)
            {
                continue;
            }

            AddCapabilityMismatchDiagnostic(
                result,
                manifestPath,
                artifactIndex,
                scriptId,
                field,
                "Script artifact capabilities do not match the capability manifest.");
        }
    }
}

} // namespace SagaEngine::Scripting::ScriptPackageValidatorDetail
