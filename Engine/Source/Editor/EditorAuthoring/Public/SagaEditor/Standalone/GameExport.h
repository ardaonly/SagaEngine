// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{
class EditorDocumentWorkspace;

/// Everything one "Export Game" click needs, captured on the editor thread so
/// the build itself can run in the background.
struct GameExportPlan
{
    std::optional<StandaloneBuildRequest> request;
    std::vector<DocumentDiagnostic> diagnostics;
};

/// Where exported games go: "Saga Exports" in the user's home folder. It is
/// short on purpose, because a build stages whole projects under it and
/// Windows paths stop at 260 characters.
[[nodiscard]] std::filesystem::path DefaultGameExportsRoot();

/// Folder one game is exported to: named after the game, ready to zip and share.
[[nodiscard]] std::filesystem::path GameExportDirectory(
    const std::filesystem::path& exportsRoot, const std::string& gameName);

/// Builds the standalone request for the open project with its first
/// standalone build profile, or its first profile when it has none. A project
/// without build profiles gets the default
/// one written first, since a new creator never has to know about profiles.
/// An empty exportsRoot means DefaultGameExportsRoot().
[[nodiscard]] GameExportPlan PlanGameExport(
    const EditorDocumentWorkspace& workspace,
    const std::filesystem::path& runtimeExecutable,
    ScriptAnalysisToolchain toolchain,
    std::filesystem::path exportsRoot = {});

/// What zipping an exported game made.
struct GameZipResult
{
    std::filesystem::path zip; ///< Beside the game's folder, named after it.
    std::string problem;       ///< Empty when the zip was written.
    [[nodiscard]] bool Succeeded() const noexcept { return problem.empty(); }
};

/// Packs an exported game's folder into one zip beside it, so it can be sent
/// as a single file: unpacked, it is the same folder, with `howToPlay` added
/// as "How to play.txt". The files are stored as they are, without
/// compression, and keep whether they can be run. An older zip of the same
/// game is replaced only once the new one is complete.
[[nodiscard]] GameZipResult ZipExportedGame(const std::filesystem::path& gameFolder,
                                            const std::string& howToPlay);
} // namespace SagaEditor
