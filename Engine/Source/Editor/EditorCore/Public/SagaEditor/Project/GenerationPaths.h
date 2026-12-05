// SPDX-License-Identifier: MPL-2.0
/// @file GenerationPaths.h
/// @brief On-disk directory names for published generations.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace SagaEditor
{

/// Hex digits of a generation or snapshot id used in a directory name.
inline constexpr std::size_t kGenerationDirectoryNameLength = 16;

/// A generation's identity is its full content hash, recorded and verified in
/// the manifests. Its directory uses only a prefix: full 64-digit names nested
/// several levels deep push generated paths past Windows' 260-character
/// MAX_PATH. 16 hex digits (64 bits) cannot collide among the few generations
/// one project keeps. sagapack applies the same rule (GenerationPaths.cs).
[[nodiscard]] inline std::string GenerationDirectoryName(std::string_view generationId)
{
    return std::string(generationId.substr(0, kGenerationDirectoryNameLength));
}

} // namespace SagaEditor
