// SPDX-License-Identifier: MPL-2.0
/// @file ProcessPaths.cpp
/// @brief Platform implementations of process location queries.

#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace SagaEngine::Core
{

std::filesystem::path CurrentExecutablePath()
{
#ifdef _WIN32
    // Grow the buffer until the full path fits; long paths can exceed MAX_PATH.
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD length = ::GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return {};
        if (length < buffer.size())
        {
            buffer.resize(length);
            return std::filesystem::path(buffer);
        }
        if (buffer.size() >= 32768) return {};
        buffer.resize(buffer.size() * 2);
    }
#else
    std::error_code error;
    auto executable = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::filesystem::path{} : executable;
#endif
}

} // namespace SagaEngine::Core
