// SPDX-License-Identifier: MPL-2.0
/// @file ProductProcess.cpp
/// @brief Crash reports and English tool output for Saga's processes.

#include "SagaEngine/Core/Platform/ProductProcess.h"

#include "SagaEngine/Core/Log/CrashHandler.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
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
namespace
{

constexpr const char* SeenMarkerName = ".seen";

void SetProcessEnvironment(const char* name, const char* value)
{
#ifdef _WIN32
    // _putenv_s updates the CRT copy and the Win32 block that
    // CreateProcess and QProcess hand to child processes.
    (void)::_putenv_s(name, value);
#else
    (void)::setenv(name, value, 1);
#endif
}

std::filesystem::path EnvironmentPath(const char* name)
{
#ifdef _WIN32
    const std::wstring wideName(name, name + std::char_traits<char>::length(name));
    const DWORD length = ::GetEnvironmentVariableW(wideName.c_str(), nullptr, 0);
    if (length == 0) return {};
    std::wstring value(length, L'\0');
    const DWORD written = ::GetEnvironmentVariableW(wideName.c_str(), value.data(), length);
    if (written == 0 || written >= length) return {};
    value.resize(written);
    return std::filesystem::path(value);
#else
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0' ? std::filesystem::path(value)
                                              : std::filesystem::path();
#endif
}

} // namespace

std::filesystem::path CrashReportDirectory()
{
#ifdef _WIN32
    const std::filesystem::path localAppData = EnvironmentPath("LOCALAPPDATA");
    return localAppData.empty() ? std::filesystem::path() : localAppData / "Saga" / "Crashes";
#else
    const std::filesystem::path state = EnvironmentPath("XDG_STATE_HOME");
    if (!state.empty()) return state / "saga" / "crashes";
    const std::filesystem::path home = EnvironmentPath("HOME");
    return home.empty() ? std::filesystem::path() : home / ".local" / "state" / "saga" / "crashes";
#endif
}

void PrepareProductProcess(std::string_view stem)
{
    // dotnet, MSBuild and Roslyn follow DOTNET_CLI_UI_LANGUAGE; the MSVC
    // tools NativeAOT runs (cl, link) follow VSLANG.
    SetProcessEnvironment("DOTNET_CLI_UI_LANGUAGE", "en-US");
    SetProcessEnvironment("VSLANG", "1033");

    const std::filesystem::path directory = CrashReportDirectory();
    if (directory.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return;

    Log::CrashHandlerConfig config;
    const std::u8string directoryText = directory.u8string();
    config.dumpDirectory.assign(directoryText.begin(), directoryText.end());
    config.fileStem.assign(stem.begin(), stem.end());
    (void)Log::InstallCrashHandler(config);
}

std::vector<std::filesystem::path> UnseenCrashReports(const std::filesystem::path& directory)
{
    std::vector<std::filesystem::path> reports;
    std::error_code error;
    if (directory.empty() || !std::filesystem::is_directory(directory, error)) return reports;

    const std::filesystem::path marker = directory / SeenMarkerName;
    const bool hasMarker = std::filesystem::exists(marker, error);
    const auto seenAt = hasMarker ? std::filesystem::last_write_time(marker, error)
                                  : std::filesystem::file_time_type::min();

    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> found;
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end;
         it.increment(error))
    {
        if (!it->is_regular_file(error) || it->path().extension() != ".txt") continue;
        const auto writtenAt = it->last_write_time(error);
        if (error) { error.clear(); continue; }
        if (writtenAt > seenAt) found.emplace_back(writtenAt, it->path());
    }
    std::sort(found.begin(), found.end(),
              [](const auto& left, const auto& right) { return left.first > right.first; });
    for (auto& entry : found) reports.push_back(std::move(entry.second));
    return reports;
}

void MarkCrashReportsSeen(const std::filesystem::path& directory)
{
    if (directory.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    const std::filesystem::path marker = directory / SeenMarkerName;
    { std::ofstream touch(marker, std::ios::trunc); }
    std::filesystem::last_write_time(marker, std::filesystem::file_time_type::clock::now(), error);
}

} // namespace SagaEngine::Core
