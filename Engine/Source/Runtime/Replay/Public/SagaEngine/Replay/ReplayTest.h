// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/ReplayComparison.h"

namespace SagaEngine::Replay
{
// Freeze the authoritative expectation at every exact pair, or at one tick on
// the A clock. The input order can be reversed. No client values are blessed.
// Like recordings, test cases require a trusted source and a compatible build.
[[nodiscard]] WorldRecordResult ExportReplayTest(const std::filesystem::path& file,
    const MultiplayerRecording& a, const MultiplayerRecording& b, ReplayAlignment alignment,
    std::optional<std::uint32_t> onlyTickA = {});

enum class ReplayTestStatus { Passed, Mismatch, MissingCheckpoint, InvalidTest, InvalidClient };

struct ReplayTestResult
{
    ReplayTestStatus status = ReplayTestStatus::InvalidTest;
    std::size_t required = 0;
    std::optional<std::uint32_t> missingClientTick;
    // A is always the server expectation. B is the candidate client.
    ReplayComparison comparison;
};

// Checks observations from a fresh client recording. Never starts a live game.
[[nodiscard]] ReplayTestResult CheckReplayTest(const std::filesystem::path& file,
                                             const MultiplayerRecording& client);
} // namespace SagaEngine::Replay
