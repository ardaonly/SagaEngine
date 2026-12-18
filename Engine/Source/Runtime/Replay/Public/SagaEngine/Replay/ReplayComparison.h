// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/MultiplayerRecording.h"

namespace SagaEngine::Replay
{
// The caller identifies the same instant on each local clock. No interpolation,
// inferred latency correction or reuse of an older checkpoint across a gap.
struct ReplayAlignment
{
    std::uint32_t tickA;
    std::uint32_t tickB;
    double transformTolerance = 0.0001; // absolute, per component
};

enum class ComparisonStatus
{
    Ok, Empty, DifferentGame, DifferentRate, SameRole, InvalidAlignment,
    NoCommonSnapshots, AmbiguousKey, InvalidWorld
};

enum class DifferenceField { Player, Owner, Transform, Position, Rotation, Scale, Active, Visible, SharedValue };

[[nodiscard]] const char* DifferenceFieldName(DifferenceField field) noexcept;

struct ReplayDifference
{
    std::uint32_t tickA, tickB;
    std::uint64_t entity; // stable scene handle, zero for roster entries
    DifferenceField field;
    std::string behavior, key;
    std::string valueA, valueB;
};

struct ReplayComparison
{
    static constexpr std::size_t kMaxDetails = 1024;
    ComparisonStatus status = ComparisonStatus::Empty;
    std::size_t paired = 0, skippedA = 0, skippedB = 0;
    std::size_t differingSnapshots = 0, differences = 0;
    // Earliest observed differences first. Counts cover all paired snapshots.
    std::vector<ReplayDifference> details;
};

// One server and one client, in either order. Compares player membership,
// ownership, mapped local transforms and flags, and typed shared state.
// Local ECS IDs, directional traffic and unowned transforms are not comparable.
[[nodiscard]] ReplayComparison CompareRecordings(const MultiplayerRecording& a,
                                                const MultiplayerRecording& b,
                                                ReplayAlignment alignment);
} // namespace SagaEngine::Replay
