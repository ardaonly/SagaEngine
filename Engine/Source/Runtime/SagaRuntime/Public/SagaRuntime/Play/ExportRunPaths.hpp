// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace SagaRuntime::Play
{
/// The editor reserves one private directory before starting the real
/// launcher. A run ID is never interpreted as a caller-supplied path.
struct ExportRunPaths
{
    std::filesystem::path directory;
    std::filesystem::path ready;
    std::filesystem::path result;
    std::filesystem::path stop;
    std::filesystem::path log;

    [[nodiscard]] static bool ValidId(std::string_view id) noexcept
    {
        return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
    }

    [[nodiscard]] static std::optional<ExportRunPaths> ForId(std::string_view id)
    {
        if (!ValidId(id)) return std::nullopt;
        std::error_code error;
        const auto temp = std::filesystem::temp_directory_path(error);
        if (error || !temp.is_absolute()) return std::nullopt;
        const auto root = temp / ("Saga-export-" + std::string(id));
        return ExportRunPaths{root, root / "ready.json", root / "result.json",
                              root / "stop.json", root / "game.log"};
    }

    [[nodiscard]] bool CanStart() const
    {
        namespace fs = std::filesystem;
        std::error_code error;
        if (!fs::is_directory(fs::symlink_status(directory, error)) || error) return false;
        // A quick Stop may arrive while the process is still starting.
        fs::directory_iterator it(directory, error), end;
        for (; !error && it != end; it.increment(error))
            if (it->path() != stop || !fs::is_regular_file(it->symlink_status(error)) || error)
                return false;
        return !error;
    }
};
} // namespace SagaRuntime::Play
