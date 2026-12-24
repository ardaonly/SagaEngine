// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeUserFiles.h
/// @brief Where SagaRuntime keeps a player's own files, such as remapped
///        controls and graphics settings, outside the game's install folder.

#pragma once

#include <cstdlib>
#include <filesystem>

namespace SagaRuntimeApp
{
/// `%LOCALAPPDATA%\SagaEngine` on Windows, `~/Library/Application Support/
/// SagaEngine` on macOS, `$XDG_CONFIG_HOME/SagaEngine` (or `~/.config/
/// SagaEngine`) elsewhere. Empty when the platform names no such folder.
[[nodiscard]] inline std::filesystem::path RuntimeUserFileRoot()
{
    std::filesystem::path root;
#ifdef _WIN32
    wchar_t* path = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&path, &length, L"LOCALAPPDATA") == 0 && path)
        root = path;
    std::free(path);
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"))
        root = std::filesystem::path(home) / "Library/Application Support";
#else
    if (const char* config = std::getenv("XDG_CONFIG_HOME"))
        root = config;
    if (!root.is_absolute())
        if (const char* home = std::getenv("HOME"))
            root = std::filesystem::path(home) / ".config";
#endif
    if (!root.is_absolute())
        return {};
    return root / "SagaEngine";
}
} // namespace SagaRuntimeApp
