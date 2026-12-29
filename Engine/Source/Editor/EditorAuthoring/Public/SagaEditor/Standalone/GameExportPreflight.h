// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Standalone/GameExportSettings.h"

#include <filesystem>
#include <string>
#include <vector>

namespace SagaEditor
{
enum class GameExportSeverity { Passed, Warning, Error };

struct GameExportCheck
{
    GameExportSeverity severity;
    std::string label;
    std::string message;
    std::filesystem::path path;
};

struct GameExportReport
{
    std::vector<GameExportCheck> checks;
    [[nodiscard]] bool CanExport() const noexcept;
};

/// Only value objects cross the editor thread boundary. Neither a workspace
/// nor a window is needed to inspect the pending settings.
struct GameExportContext
{
    std::filesystem::path projectRoot;
    std::filesystem::path projectManifest;
    std::filesystem::path runtimeExecutable;
    ScriptAnalysisToolchain toolchain;
};

/// Read-only. Never saves profiles, prepares packages or recovers a transaction.
[[nodiscard]] GameExportReport InspectGameExport(const GameExportContext& context,
                                                const GameExportSettings& settings);
} // namespace SagaEditor
