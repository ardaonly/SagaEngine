// SPDX-License-Identifier: MPL-2.0
/// @file ProductProcess.cpp
/// @brief Crash reports and English tool output for Saga's processes.

#include "SagaEngine/Core/Platform/ProductProcess.h"

#include "SagaEngine/Core/Log/CrashHandler.h"
#include "SagaEngine/Core/Log/Log.h"

#include <algorithm>
#include <ctime>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace SagaEngine::Core
{
namespace
{

constexpr const char* SeenMarkerName = ".seen";
constexpr std::size_t KeptLogRuns = 10;
constexpr const char* LogTailTitle = "--- Last lines of the log ---";

std::terminate_handler g_previousTerminate = nullptr;

unsigned long CurrentProcessId()
{
#ifdef _WIN32
    return static_cast<unsigned long>(::GetCurrentProcessId());
#else
    return static_cast<unsigned long>(::getpid());
#endif
}

std::string Utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path FromUtf8(const std::string& text)
{
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

/// Writes why an uncaught C++ exception is ending the process to the log
/// before the crash handler writes the report.
[[noreturn]] void LogUncaughtException()
{
    try
    {
        if (const std::exception_ptr current = std::current_exception())
            std::rethrow_exception(current);
        Log::Logf(Log::Level::Fatal, "saga", "Saga is closing: std::terminate was called.");
    }
    catch (const std::exception& error)
    {
        Log::Logf(Log::Level::Fatal, "saga", "Saga is closing because of an uncaught error: %s",
                  error.what());
    }
    catch (...)
    {
        Log::Logf(Log::Level::Fatal, "saga", "Saga is closing because of an uncaught error.");
    }
    if (g_previousTerminate != nullptr) g_previousTerminate();
    std::abort();
}

/// Removes the oldest logs of `stem` so at most `keep` remain.
void PruneLogs(const std::filesystem::path& directory, std::string_view stem, std::size_t keep)
{
    const std::string prefix = std::string(stem) + ".";
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> logs;
    std::error_code error;
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end;
         it.increment(error))
    {
        const std::string name = Utf8(it->path().filename());
        if (name.rfind(prefix, 0) != 0 || it->path().extension() != ".log") continue;
        // The part after the stem starts with a digit (the pid), so the logs
        // of "saga" and "saga-runtime" never mix.
        if (name.size() <= prefix.size() || name[prefix.size()] < '0' || name[prefix.size()] > '9')
            continue;
        std::error_code timeError;
        const auto writtenAt = it->last_write_time(timeError);
        if (!timeError) logs.emplace_back(writtenAt, it->path());
    }
    if (logs.size() <= keep) return;
    std::sort(logs.begin(), logs.end(),
              [](const auto& left, const auto& right) { return left.first > right.first; });
    for (std::size_t index = keep; index < logs.size(); ++index)
    {
        std::error_code removeError;
        std::filesystem::remove(logs[index].second, removeError);
    }
}

/// Starts this run's log file and returns it; empty when it could not be made.
std::filesystem::path StartLogFile(std::string_view stem)
{
    const std::filesystem::path directory = ProductLogDirectory();
    if (directory.empty()) return {};
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return {};
    // Leave room for this run's file among the ten kept.
    PruneLogs(directory, stem, KeptLogRuns - 1);

    const std::string name = std::string(stem) + "." + std::to_string(CurrentProcessId()) + "." +
                             std::to_string(static_cast<long long>(std::time(nullptr))) + ".log";
    const std::filesystem::path file = directory / FromUtf8(name);
    Log::OpenLogFile(file);
    if (!std::filesystem::exists(file, error)) return {};
    Log::Logf(Log::Level::Info, "saga", "%.*s started, process %lu.",
              static_cast<int>(stem.size()), stem.data(), CurrentProcessId());
    return file;
}

/// The last `maxLines` lines of `file`, read from its last 256 KiB.
std::string LastLines(const std::filesystem::path& file, std::size_t maxLines)
{
    std::ifstream input(file, std::ios::binary);
    if (!input) return {};
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    const std::streamoff window = 256 * 1024;
    const std::streamoff start = size > window ? size - window : 0;
    input.seekg(start);
    std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    // A cut in the middle of the first line would show half a line.
    if (start > 0)
    {
        const std::size_t firstBreak = text.find('\n');
        text.erase(0, firstBreak == std::string::npos ? text.size() : firstBreak + 1);
    }
    std::size_t lines = 0;
    std::size_t cut = text.size();
    while (cut > 0)
    {
        const std::size_t previous = text.rfind('\n', cut - 1);
        // A trailing newline does not start a line of its own.
        if (cut != text.size() || text.back() != '\n') ++lines;
        if (previous == std::string::npos) { cut = 0; break; }
        if (lines >= maxLines) { cut = previous + 1; break; }
        cut = previous;
    }
    return text.substr(cut);
}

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

std::filesystem::path ProductLogDirectory()
{
#ifdef _WIN32
    const std::filesystem::path localAppData = EnvironmentPath("LOCALAPPDATA");
    return localAppData.empty() ? std::filesystem::path() : localAppData / "Saga" / "Logs";
#else
    const std::filesystem::path state = EnvironmentPath("XDG_STATE_HOME");
    if (!state.empty()) return state / "saga" / "logs";
    const std::filesystem::path home = EnvironmentPath("HOME");
    return home.empty() ? std::filesystem::path() : home / ".local" / "state" / "saga" / "logs";
#endif
}

void PrepareProductProcess(std::string_view stem)
{
    // dotnet, MSBuild and Roslyn follow DOTNET_CLI_UI_LANGUAGE; the MSVC
    // tools NativeAOT runs (cl, link) follow VSLANG.
    SetProcessEnvironment("DOTNET_CLI_UI_LANGUAGE", "en-US");
    SetProcessEnvironment("VSLANG", "1033");

    const std::filesystem::path logFile = StartLogFile(stem);
    if (!logFile.empty())
    {
        const std::terminate_handler previous = std::set_terminate(&LogUncaughtException);
        if (previous != &LogUncaughtException) g_previousTerminate = previous;
    }

    const std::filesystem::path directory = CrashReportDirectory();
    if (directory.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return;

    Log::CrashHandlerConfig config;
    const std::u8string directoryText = directory.u8string();
    config.dumpDirectory.assign(directoryText.begin(), directoryText.end());
    config.fileStem.assign(stem.begin(), stem.end());
    if (!logFile.empty()) config.logFile = Utf8(logFile);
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

std::string AttachLogTailToCrashReport(const std::filesystem::path& report, std::size_t maxLines)
{
    std::string text;
    {
        std::ifstream input(report, std::ios::binary);
        if (!input) return {};
        text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    if (text.find(LogTailTitle) != std::string::npos) return text;

    std::string logPath;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);)
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("log=", 0) == 0) { logPath = line.substr(4); break; }
    }
    if (logPath.empty() || logPath == "none") return text;

    const std::string tail = LastLines(FromUtf8(logPath), maxLines);
    if (tail.empty()) return text;
    const char* newline = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::string addition;
    if (!text.empty() && text.back() != '\n') addition += newline;
    addition += newline;
    addition += LogTailTitle;
    addition += newline;
    addition += tail;
    {
        std::ofstream output(report, std::ios::binary | std::ios::app);
        if (!output) return text;
        output << addition;
        output.close();
        if (!output) return text;
    }
    return text + addition;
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
