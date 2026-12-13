// SPDX-License-Identifier: MPL-2.0
/// @file ProductProcess.h
/// @brief Start-up settings every Saga product process shares.

#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

namespace SagaEngine::Core
{

/// Folder that holds crash reports for every Saga process of this user:
/// `%LOCALAPPDATA%\Saga\Crashes` on Windows, `$XDG_STATE_HOME/saga/crashes`
/// (or `~/.local/state/saga/crashes`) elsewhere. Empty when the platform
/// does not name a per-user folder.
[[nodiscard]] std::filesystem::path CrashReportDirectory();

/// Call first in `main` of Saga and SagaRuntime:
///   - writes a crash report (text summary, and a minidump on Windows) to
///     `CrashReportDirectory()` when the process dies, named after `stem`;
///   - asks the tools Saga starts (dotnet, MSBuild, the C# compiler, the
///     MSVC linker) to write English messages, whatever the Windows
///     display language is. Child processes inherit the setting.
/// Failures are not fatal: the product runs without crash reports.
void PrepareProductProcess(std::string_view stem);

/// Crash reports in `directory` written since the last `MarkCrashReportsSeen`,
/// newest first. Each entry is the report's `.txt` summary.
[[nodiscard]] std::vector<std::filesystem::path> UnseenCrashReports(
    const std::filesystem::path& directory);

/// Remembers that every report now in `directory` has been shown.
void MarkCrashReportsSeen(const std::filesystem::path& directory);

} // namespace SagaEngine::Core
