// SPDX-License-Identifier: MPL-2.0
/// @file ScriptPackageValidatorDetail.h
/// @brief The checks the ScriptPackageValidator*.cpp files share. Private to
///        them.

#pragma once

#include <SagaEngine/Scripting/ScriptPackageValidator.hpp>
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

namespace SagaEngine::Scripting::ScriptPackageValidatorDetail
{

constexpr std::uint32_t kSupportedSchemaVersion = 1;

struct CapabilityManifestEntry
{
    const nlohmann::json* json = nullptr;
};

/// Build a deterministic script host validation diagnostic.
[[nodiscard]] inline ScriptDiagnostic MakeDiagnostic(
    std::string code,
    std::string title,
    std::string message)
{
    ScriptDiagnostic diagnostic;
    diagnostic.diagnostic.severity =
        SagaShared::Diagnostics::DiagnosticSeverity::Error;
    diagnostic.diagnostic.category =
        SagaShared::Diagnostics::DiagnosticCategory::Script;
    diagnostic.diagnostic.source =
        SagaShared::Diagnostics::DiagnosticSource::Runtime;
    diagnostic.diagnostic.code.value = std::move(code);
    diagnostic.diagnostic.title = std::move(title);
    diagnostic.diagnostic.message = std::move(message);
    return diagnostic;
}

/// Return true when a JSON field exists and is a string.
[[nodiscard]] inline bool HasStringField(
    const nlohmann::json& object,
    std::string_view field)
{
    const auto iterator = object.find(field);
    return iterator != object.end() && iterator->is_string();
}

/// Read a required string field after the caller has validated it.
[[nodiscard]] inline std::string ReadStringField(
    const nlohmann::json& object,
    std::string_view field)
{
    return object.at(std::string(field)).get<std::string>();
}

/// Add artifact context metadata to a diagnostic.
inline void AddArtifactMetadata(
    ScriptDiagnostic& diagnostic,
    std::size_t artifactIndex,
    std::string_view field,
    const std::filesystem::path& path)
{
    diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
    diagnostic.metadata["field"] = std::string(field);
    diagnostic.metadata["path"] = path.generic_string();
}

/// Return true when the manifest schema version is supported.
[[nodiscard]] inline bool HasSupportedSchemaVersion(const nlohmann::json& root)
{
    const auto iterator = root.find("schemaVersion");
    if (iterator == root.end() ||
        (!iterator->is_number_integer() && !iterator->is_number_unsigned()))
    {
        return false;
    }

    if (iterator->is_number_unsigned())
    {
        return iterator->get<std::uint64_t>() == kSupportedSchemaVersion;
    }

    return iterator->get<std::int64_t>() ==
           static_cast<std::int64_t>(kSupportedSchemaVersion);
}

/// Validate artifact hash metadata against the referenced script assembly.
void ValidateArtifactHash(
    const nlohmann::json& artifact,
    const std::optional<std::filesystem::path>& assemblyPath,
    std::size_t artifactIndex,
    ScriptPackageValidationResult& result);

/// Validate requested and granted capability arrays.
void ValidateCapabilityMetadata(
    const nlohmann::json& artifact,
    std::size_t artifactIndex,
    ScriptPackageValidationResult& result);

void ValidateCapabilityGrantPolicy(
    const nlohmann::json& artifacts,
    ScriptPackageValidationResult& result);

inline void AddCapabilityManifestMetadata(
    ScriptDiagnostic& diagnostic,
    const std::filesystem::path& manifestPath,
    std::string_view field = {})
{
    diagnostic.metadata["manifestPath"] = manifestPath.generic_string();
    if (!field.empty())
    {
        diagnostic.metadata["field"] = std::string(field);
    }
}

[[nodiscard]] std::optional<nlohmann::json> LoadCapabilityManifest(
    const std::filesystem::path& manifestPath,
    ScriptPackageValidationResult& result);

[[nodiscard]] bool ValidateCapabilityManifestShape(
    const nlohmann::json& root,
    const std::filesystem::path& manifestPath,
    ScriptPackageValidationResult& result);

void ValidateCapabilityManifestConsistency(
    const nlohmann::json& artifacts,
    const std::filesystem::path& manifestPath,
    const std::unordered_map<std::string, CapabilityManifestEntry>& entries,
    ScriptPackageValidationResult& result);

} // namespace SagaEngine::Scripting::ScriptPackageValidatorDetail
