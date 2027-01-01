// SPDX-License-Identifier: MPL-2.0
/// @file RuntimePlayContractsDetail.h
/// @brief The JSON reading helpers the RuntimePlayContracts*.cpp files share.
///        Private to them.

#pragma once

#include "SagaEngine/Core/Platform/ErrorText.h"
#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <tuple>

namespace SagaRuntime::Play::RuntimePlayContractsDetail
{
using Json = nlohmann::json;
inline RuntimeDiagnostic Error(std::string code, std::string message, std::string subject = {})
{ return {std::move(code), std::move(message), std::move(subject)}; }

inline std::string ReadFile(const std::filesystem::path& path, std::error_code& error)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) { error = std::make_error_code(std::errc::no_such_file_or_directory); return {}; }
    std::ostringstream bytes;
    bytes << input.rdbuf();
    if (!input.good() && !input.eof())
    { error = std::make_error_code(std::errc::io_error); return {}; }
    error.clear();
    return bytes.str();
}

inline std::string Canonical(const Json& value) { return value.dump(2) + "\n"; }

inline bool ExactFields(const Json& value, std::initializer_list<std::string_view> allowed)
{
    if (!value.is_object()) return false;
    const std::set<std::string_view> names(allowed);
    for (auto iterator = value.cbegin(); iterator != value.cend(); ++iterator)
        if (!names.contains(iterator.key())) return false;
    return true;
}

inline bool NonEmptyString(const Json& value, std::string_view name)
{
    const auto iterator = value.find(std::string(name));
    return iterator != value.end() && iterator->is_string() && !iterator->get_ref<const std::string&>().empty();
}

/// A number field, or `fallback` when it is missing or not a number.
inline double FiniteNumberOr(const Json& value, const char* name, double fallback)
{
    const auto iterator = value.find(name);
    return iterator != value.end() && iterator->is_number() ? iterator->get<double>() : fallback;
}

inline std::optional<RuntimeFoldlight> ReadFoldlight(const Json& value, bool twoDimensional)
{
    if (!value.is_object() || value.size() != 2 || !value.contains("type") || value["type"] != "Foldlight")
        return std::nullopt;
    if (twoDimensional)
    {
        const double depth = FiniteNumberOr(value, "depth", std::numeric_limits<double>::quiet_NaN());
        if (!(std::abs(depth) <= std::numeric_limits<float>::max())) return std::nullopt;
        return RuntimeFoldlight{static_cast<float>(depth), false};
    }
    if (!value.contains("upright") || !value["upright"].is_boolean()) return std::nullopt;
    return RuntimeFoldlight{0.0f, value["upright"].get<bool>()};
}

inline bool Contained(const std::filesystem::path& root, const std::filesystem::path& path)
{
    std::error_code error;
    const auto canonicalRoot = std::filesystem::weakly_canonical(root, error);
    if (error) return false;
    const auto canonicalPath = std::filesystem::weakly_canonical(path, error);
    if (error) return false;
    const auto relative = canonicalPath.lexically_relative(canonicalRoot);
    return !relative.empty() && !relative.is_absolute() &&
        *relative.begin() != std::filesystem::path("..");
}

template <typename T>
inline ArtifactLoadResult<T> ArtifactFailure(std::string code, std::string message,
                                      const std::filesystem::path& path)
{
    ArtifactLoadResult<T> result;
    result.diagnostics.push_back(Error(std::move(code), std::move(message), path.generic_string()));
    return result;
}

inline bool ValidateWrapper(const Json& root, std::string_view type,
                            std::vector<RuntimeDiagnostic>& diagnostics)
{
    if (!ExactFields(root, {"artifactId", "artifactType", "contentHash", "cooker",
                            "dependencies", "payload", "provenance", "schemaVersion", "sourceHash"}) ||
        (root.value("schemaVersion", -1) != 1 &&
         root.value("schemaVersion", -1) != 2) ||
        root.value("artifactType", std::string{}) != type ||
        !NonEmptyString(root, "artifactId") || !root.contains("payload") || !root["payload"].is_object() ||
        !IsSha256(root.value("contentHash", std::string{})) ||
        !IsSha256(root.value("sourceHash", std::string{})))
    {
        diagnostics.push_back(Error("Runtime.Artifact.SchemaInvalid",
            "Runtime artifact wrapper schema, type, identity, or hash token is invalid.", std::string(type)));
        return false;
    }
    if (Sha256Bytes(Canonical(root["payload"])) != root["contentHash"].get<std::string>())
    {
        diagnostics.push_back(Error("Runtime.Artifact.ContentHashMismatch",
            "Runtime artifact payload does not match contentHash.", root["artifactId"].get<std::string>()));
        return false;
    }
    return true;
}

} // namespace SagaRuntime::Play::RuntimePlayContractsDetail
