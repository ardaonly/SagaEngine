// SPDX-License-Identifier: MPL-2.0
/// @file SagaAssetsDetail.h
/// @brief The file, name and copy helpers the SagaAssets*.cpp files share.
///        Private to them.

#pragma once

#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaEditor/Kit/ModelFormat.h"
#include "SagaEditor/Kit/ProjectSounds.h"
#include "SagaEditor/Documents/SourceDocuments.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <algorithm>
#include <bit>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <system_error>

namespace SagaEditor::SagaAssetsDetail
{
namespace fs = std::filesystem;

inline std::string Lower(std::string_view text)
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower;
}

inline std::optional<std::string> ReadBytes(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    std::ostringstream bytes;
    bytes << file.rdbuf();
    return bytes.str();
}

inline std::string Sha256Hex(std::string_view bytes)
{
    std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
    SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), digest.data());
    std::ostringstream hex;
    for (const auto byte : digest)
        hex << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(byte);
    return hex.str();
}

/// A catalog path stays inside the catalog folder: relative, no "..".
inline bool SafeRelative(const std::string& path)
{
    if (path.empty()) return false;
    const fs::path relative(path);
    if (relative.is_absolute() || relative.has_root_name()) return false;
    return std::none_of(relative.begin(), relative.end(),
        [](const fs::path& part) { return part == ".."; });
}

/// An asset id becomes a folder name, so it may only hold letters,
/// digits, '.', '-' and '_' and may not start or end with a dot.
inline bool SafeId(const std::string& id)
{
    if (id.empty() || id.front() == '.' || id.back() == '.')
        return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c)
    {
        return std::isalnum(c) || c == '.' || c == '-' || c == '_';
    });
}

} // namespace SagaEditor::SagaAssetsDetail
