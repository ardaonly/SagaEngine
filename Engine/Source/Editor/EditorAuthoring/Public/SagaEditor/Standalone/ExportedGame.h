// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Processes/ToolProcessRunner.h"
#include "SagaEditor/Standalone/GameExport.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>

namespace SagaEditor
{
/// Retain the publication identity, never the project's captured source or runtime bytes.
struct ExportedGame
{
    std::filesystem::path folder, launcher, zip;
    std::string title, consoleMode, session, nativeNotice, zipProblem;
    GameExportMode mode = GameExportMode::Release;
    GameDistribution distribution = GameDistribution::GameOnly;
    std::map<std::string, std::string> hashes;
    bool native = false, needsCppTools = false, packed = false, cancelled = false;
    std::uint64_t files = 0, bytes = 0, objects = 0, contentBytes = 0, packBytes = 0;
    std::chrono::milliseconds elapsed{};

    [[nodiscard]] static ExportedGame From(const StandaloneBuildResult& build, const GameZipResult& archive);
};

struct ExportRunOptions
{
    std::string address;
    std::string playerName = "Player";
    bool console = false;
    bool server = false; // Run the additional server launcher in a combined export.
    bool headless = false;
};

/// Single use. Only this state is shared between the UI and the worker.
struct ExportRunControl
{
    std::atomic_bool stop{false};
    std::atomic<std::int64_t> readyMs{-1};
};

struct ExportRunResult
{
    std::filesystem::path reports;
    std::string issue;
    std::chrono::milliseconds duration{};
    std::uint64_t frames = 0;
    int exitCode = -1;
    bool stopped = false;
    bool succeeded = false;
};

using LaunchExport = std::function<ToolProcessResult(const ToolProcessRequest&)>;
/// Blocking. Call on a worker, with the receipt from this editor's completed export.
[[nodiscard]] ExportRunResult RunExportedGame(const ExportedGame& game, const ExportRunOptions& options,
    ExportRunControl& control, LaunchExport launch = {});
} // namespace SagaEditor
