// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Diagnostics/EditorDiagnostic.h"
#include "SagaEditor/Play/RuntimeProcessController.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{
class EditorDocumentWorkspace;

/// Saga Check: everything Play does, without a window, for a moment. The
/// project is built as Play builds it, the game starts headless, plays a
/// second or two and is stopped. What would stop Play, and what the game
/// says it left out while playing, come back as one list.
/// The Problems panel source Saga Check reports under.
inline constexpr const char* kCheckDiagnosticSource = "check";

struct PlayCheckRequest
{
    std::filesystem::path runtimeExecutable;
    /// How long the game plays once it is running.
    std::chrono::milliseconds playFor{1500};
    /// Building the project and starting the game, together.
    std::chrono::seconds startupTimeout{180};
    std::string playSessionId = "saga-check";
};

struct PlayCheckReport
{
    /// The game started, played and stopped the normal way.
    bool played = false;
    std::uint64_t frames = 0;
    /// What stops Play first (errors), then what the game left out (warnings).
    std::vector<EditorDiagnostic> problems;

    [[nodiscard]] std::size_t Errors() const noexcept;
    [[nodiscard]] std::size_t Warnings() const noexcept;
    /// Plays, and nothing was left out.
    [[nodiscard]] bool Clean() const noexcept { return played && problems.empty(); }
    [[nodiscard]] std::string ToText(std::string_view projectName) const;
    [[nodiscard]] std::string ToJson() const;
};

/// The report for a Play session that has ended.
[[nodiscard]] PlayCheckReport DescribePlayCheck(const RuntimeProcessSnapshot& snapshot);

/// Builds and plays the open project headless for request.playFor, then
/// stops it. Blocks until the game has stopped.
[[nodiscard]] PlayCheckReport CheckGame(EditorDocumentWorkspace& workspace,
                                        const PlayCheckRequest& request);

} // namespace SagaEditor
