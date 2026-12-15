// SPDX-License-Identifier: MPL-2.0
/// @file ProductProcess.h
/// @brief Start-up settings every Saga product process shares.

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Core
{

/// Folder that holds crash reports for every Saga process of this user:
/// `%LOCALAPPDATA%\Saga\Crashes` on Windows, `$XDG_STATE_HOME/saga/crashes`
/// (or `~/.local/state/saga/crashes`) elsewhere. Empty when the platform
/// does not name a per-user folder.
[[nodiscard]] std::filesystem::path CrashReportDirectory();

/// Folder that holds the log files of Saga's processes:
/// `%LOCALAPPDATA%\Saga\Logs` on Windows, `$XDG_STATE_HOME/saga/logs`
/// (or `~/.local/state/saga/logs`) elsewhere. Empty when the platform
/// does not name a per-user folder.
[[nodiscard]] std::filesystem::path ProductLogDirectory();

/// Call first in `main` of Saga and SagaRuntime:
///   - starts this run's log file, `<stem>.<pid>.<epochSecs>.log` in
///     `ProductLogDirectory()`, and keeps the newest ten runs of `stem`;
///     every `SAGA_LOG_*` line goes there too, and so does the reason
///     when an uncaught C++ exception ends the process;
///   - writes a crash report (text summary with the stack, and a minidump
///     on Windows) to `CrashReportDirectory()` when the process dies,
///     named after `stem` and naming the log file;
///   - asks the tools Saga starts (dotnet, MSBuild, the C# compiler, the
///     MSVC linker) to write English messages, whatever the Windows
///     display language is. Child processes inherit the setting.
/// Failures are not fatal: the product runs without crash reports.
void PrepareProductProcess(std::string_view stem);

/// Crash reports in `directory` written since the last `MarkCrashReportsSeen`,
/// newest first. Each entry is the report's `.txt` summary.
[[nodiscard]] std::vector<std::filesystem::path> UnseenCrashReports(
    const std::filesystem::path& directory);

/// Copies the last `maxLines` lines of the log the report names (its
/// `log=` line) to the end of the report, once, so the report alone says
/// what Saga was doing before it closed. Returns the report's text, with
/// the lines when they could be read; empty when the report cannot be read.
std::string AttachLogTailToCrashReport(const std::filesystem::path& report,
                                       std::size_t maxLines = 200);

/// Remembers that every report now in `directory` has been shown.
void MarkCrashReportsSeen(const std::filesystem::path& directory);

} // namespace SagaEngine::Core
