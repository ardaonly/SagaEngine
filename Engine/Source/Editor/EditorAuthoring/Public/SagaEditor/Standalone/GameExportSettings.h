// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Performance/BuildProfiles.h"

namespace SagaEditor
{
struct GameExportSettings
{
    GameExportOptions options;
    std::filesystem::path exportsRoot;
    std::string profileRevision;
};

/// These operations return an empty string on success. Opening the dialog
/// never creates a file or saves a dirty document.
[[nodiscard]] std::string ReadGameExportSettings(const std::filesystem::path& projectRoot,
    const std::string& projectName, GameExportSettings& settings);
[[nodiscard]] std::string SaveGameExportSettings(const std::filesystem::path& projectRoot,
    GameExportSettings& settings);
[[nodiscard]] std::string CheckGameExportSettings(const GameExportSettings& settings);
[[nodiscard]] GameIdentity ResolveGameIdentity(const GameExportOptions& options,
                                               const std::string& projectName);
[[nodiscard]] std::string GameLauncherStem(const GameExportOptions& options,
                                           const std::string& projectName = {});
[[nodiscard]] std::filesystem::path GameLauncherFile(const std::string& name);
[[nodiscard]] std::filesystem::path GameExportDirectory(
    const std::filesystem::path& exportsRoot, const std::string& gameName,
    GameExportMode mode = GameExportMode::Release,
    GameDistribution distribution = GameDistribution::GameOnly);
[[nodiscard]] std::filesystem::path DefaultGameExportsRoot();
} // namespace SagaEditor
