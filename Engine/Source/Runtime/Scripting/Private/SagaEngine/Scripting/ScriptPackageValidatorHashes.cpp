// SPDX-License-Identifier: MPL-2.0
/// @file ScriptPackageValidatorHashes.cpp
/// @brief Checking a script package's artifact hashes.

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
constexpr std::string_view kSha256Prefix = "sha256:";
constexpr std::size_t kSha256HexLength = 64;

[[nodiscard]] bool IsLowerAsciiHexDigit(const char value)
{
    return (value >= '0' && value <= '9') ||
           (value >= 'a' && value <= 'f');
}

[[nodiscard]] bool IsAsciiHexDigit(const char value)
{
    return IsLowerAsciiHexDigit(value) || (value >= 'A' && value <= 'F');
}

[[nodiscard]] std::string ToLowerAscii(std::string value)
{
    for (char& character : value)
    {
        character = static_cast<char>(std::tolower(
            static_cast<unsigned char>(character)));
    }
    return value;
}

[[nodiscard]] std::optional<std::string> ParseSha256Hex(std::string_view hash)
{
    if (hash.size() != kSha256Prefix.size() + kSha256HexLength ||
        hash.substr(0, kSha256Prefix.size()) != kSha256Prefix)
    {
        return std::nullopt;
    }

    const auto hex = hash.substr(kSha256Prefix.size());
    for (const char character : hex)
    {
        if (!IsAsciiHexDigit(character))
        {
            return std::nullopt;
        }
    }

    return ToLowerAscii(std::string(hex));
}

[[nodiscard]] std::optional<std::string> ComputeSha256Hex(
    const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
    {
        return std::nullopt;
    }

    using EvpContext = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
    EvpContext context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context ||
        EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1)
    {
        return std::nullopt;
    }

    std::array<char, 8192> buffer{};
    while (input.good())
    {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto readCount = input.gcount();
        if (readCount > 0 &&
            EVP_DigestUpdate(
                context.get(),
                buffer.data(),
                static_cast<std::size_t>(readCount)) != 1)
        {
            return std::nullopt;
        }
    }

    if (input.bad())
    {
        return std::nullopt;
    }

    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digestLength = 0;
    if (EVP_DigestFinal_ex(context.get(), digest.data(), &digestLength) != 1 ||
        digestLength != 32)
    {
        return std::nullopt;
    }

    constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(kSha256HexLength);
    for (unsigned int index = 0; index < digestLength; ++index)
    {
        const auto byte = digest[index];
        hex.push_back(kHex[(byte >> 4) & 0x0F]);
        hex.push_back(kHex[byte & 0x0F]);
    }
    return hex;
}

} // namespace

} // namespace SagaEngine::Scripting

namespace SagaEngine::Scripting::ScriptPackageValidatorDetail
{

/// Validate artifact hash metadata against the referenced script assembly.
void ValidateArtifactHash(
    const nlohmann::json& artifact,
    const std::optional<std::filesystem::path>& assemblyPath,
    std::size_t artifactIndex,
    ScriptPackageValidationResult& result)
{
    if (!HasStringField(artifact, "hash"))
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::InvalidArtifactHash,
            "Invalid script artifact hash",
            "Script artifact entry must include a hash string.");
        diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
        diagnostic.metadata["field"] = "hash";
        result.diagnostics.push_back(std::move(diagnostic));
        return;
    }

    const auto hash = ReadStringField(artifact, "hash");
    const auto expectedHash = ParseSha256Hex(hash);
    if (!expectedHash.has_value())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::InvalidArtifactHash,
            "Invalid script artifact hash",
            "Script artifact hash must use sha256: followed by 64 hexadecimal characters.");
        diagnostic.metadata["artifactIndex"] = std::to_string(artifactIndex);
        diagnostic.metadata["field"] = "hash";
        diagnostic.metadata["hash"] = hash;
        result.diagnostics.push_back(std::move(diagnostic));
        return;
    }

    if (!assemblyPath.has_value())
    {
        return;
    }

    const auto actualHash = ComputeSha256Hex(*assemblyPath);
    if (!actualHash.has_value())
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ArtifactMissing,
            "Script artifact file unreadable",
            "Script artifact manifest references a file that could not be read.");
        AddArtifactMetadata(diagnostic, artifactIndex, "assemblyPath", *assemblyPath);
        result.diagnostics.push_back(std::move(diagnostic));
        return;
    }

    if (*actualHash != *expectedHash)
    {
        auto diagnostic = MakeDiagnostic(
            ScriptHostDiagnostics::ArtifactHashMismatch,
            "Script artifact hash mismatch",
            "Script artifact manifest hash does not match the referenced assembly file.");
        AddArtifactMetadata(diagnostic, artifactIndex, "hash", *assemblyPath);
        diagnostic.metadata["expectedHash"] =
            std::string(kSha256Prefix) + *expectedHash;
        diagnostic.metadata["actualHash"] =
            std::string(kSha256Prefix) + *actualHash;
        result.diagnostics.push_back(std::move(diagnostic));
    }
}

} // namespace SagaEngine::Scripting::ScriptPackageValidatorDetail
