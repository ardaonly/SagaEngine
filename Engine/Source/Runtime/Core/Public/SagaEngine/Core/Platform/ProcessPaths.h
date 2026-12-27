// SPDX-License-Identifier: MPL-2.0
/// @file ProcessPaths.h
/// @brief Locations that belong to the running process.

#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace SagaEngine::Core
{

/// Absolute path of the running executable, or an empty path when the
/// platform cannot report it. Product code anchors its installed layout
/// (bin/, runtime/dotnet, samples/) on this path.
[[nodiscard]] std::filesystem::path CurrentExecutablePath();

/// Path from UTF-8 text, such as a path written by a managed tool into a JSON
/// report. std::filesystem::path(std::string) reads the bytes in the Windows
/// ANSI code page instead, which turns a user folder with a Turkish letter
/// into a path that does not exist.
[[nodiscard]] std::filesystem::path PathFromUtf8(std::string_view text);

/// UTF-8 text of a path, whatever the Windows code page is.
[[nodiscard]] std::string PathToUtf8(const std::filesystem::path& path);

/// UTF-8 text of a path with forward slashes, for archives, ids and reports.
[[nodiscard]] std::string GenericPathToUtf8(const std::filesystem::path& path);

/// True when narrow text in this process is UTF-8, as Saga assumes. Always
/// true off Windows. On Windows it holds when the program carries
/// saga_windows.manifest and runs on Windows 10 1903 or later; when false,
/// a path with a letter outside the ANSI code page can break.
[[nodiscard]] bool ProcessTextIsUtf8() noexcept;

} // namespace SagaEngine::Core
