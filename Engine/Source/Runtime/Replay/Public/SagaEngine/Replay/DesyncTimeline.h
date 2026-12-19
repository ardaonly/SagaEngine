// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Replay/ReplayComparison.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace SagaEngine::Replay
{

enum class ReplayTickOutcome : std::uint8_t
{
    Match,
    Diverged,
    MissingSample,
};

struct DesyncEpisode
{
    std::uint64_t firstTick{};
    std::uint64_t lastTick{};
    std::size_t divergentTicks{};
    std::size_t missingSamples{};
    // Only a confirmed match establishes recovery. A gap leaves this unknown.
    std::optional<std::uint64_t> recoveredAt{};
};

// Feed one final comparison per expected tick, separately for each client.
// maxTickStep is the largest expected spacing between adjacent observations.
// Unobserved ticks never count as failures. A known missing sample is explicit.
class DesyncTimeline
{
public:
    explicit DesyncTimeline(std::uint64_t maxTickStep = 1)
        : maxTickStep_(maxTickStep == 0 ? 1 : maxTickStep)
    {
    }

    // Only differing ticks are present in the retained details. Coalesce fields
    // on the same snapshot. Never infer recovery or locate skipped samples
    // from aggregate counts. Return no timeline for failed or truncated reports.
    [[nodiscard]] static std::optional<DesyncTimeline> FromComparison(const ReplayComparison& report);

    // Reject duplicate, out-of-order and invalid observations without mutation.
    [[nodiscard]] bool Record(std::uint64_t tick, ReplayTickOutcome outcome)
    {
        if (lastTick_ && tick <= *lastTick_) {
            return false;
        }
        if (outcome != ReplayTickOutcome::Match && outcome != ReplayTickOutcome::Diverged
            && outcome != ReplayTickOutcome::MissingSample) {
            return false;
        }

        const bool continues = HasOpenEpisode() && tick - *lastTick_ <= maxTickStep_;
        if (outcome == ReplayTickOutcome::Match) {
            if (continues) {
                episodes_.back().recoveredAt = tick;
            }
        } else {
            if (!continues) {
                episodes_.push_back(DesyncEpisode{tick, tick});
            }
            auto& episode = episodes_.back();
            episode.lastTick = tick;
            if (outcome == ReplayTickOutcome::Diverged) {
                ++episode.divergentTicks;
            } else {
                ++episode.missingSamples;
            }
        }
        lastTick_ = tick;
        return true;
    }

    // The view includes a possible ongoing episode. Reacquire it after mutation.
    [[nodiscard]] std::span<const DesyncEpisode> Episodes() const noexcept
    {
        return episodes_;
    }

    // Last observation was a failure, not necessarily the final recording tick.
    [[nodiscard]] bool HasOpenEpisode() const noexcept
    {
        return lastTick_ && !episodes_.empty() && episodes_.back().lastTick == *lastTick_;
    }

    void Reset() noexcept
    {
        episodes_.clear();
        lastTick_.reset();
    }

private:
    std::uint64_t maxTickStep_;
    std::optional<std::uint64_t> lastTick_;
    std::vector<DesyncEpisode> episodes_;
};

inline std::optional<DesyncTimeline> DesyncTimeline::FromComparison(const ReplayComparison& report)
{
    if (report.status != ComparisonStatus::Ok || report.details.size() != report.differences
        || report.differingSnapshots > report.paired) {
        return std::nullopt;
    }

    DesyncTimeline timeline;
    std::size_t ticks = 0;
    const ReplayDifference* previous = nullptr;
    for (const auto& detail : report.details) {
        if (previous) {
            if (detail.tickA < previous->tickA || detail.tickB < previous->tickB
                || detail.tickA - previous->tickA != detail.tickB - previous->tickB) {
                return std::nullopt;
            }
            if (detail.tickA == previous->tickA) {
                continue;
            }
        }
        if (!timeline.Record(detail.tickA, ReplayTickOutcome::Diverged)) {
            return std::nullopt;
        }
        previous = &detail;
        ++ticks;
    }
    if (ticks != report.differingSnapshots) {
        return std::nullopt;
    }
    return timeline;
}

// The timeline uses recording A's clock. Only unpaired observations inside
// the shared recording window count as missing. No tick is interpolated.
// On failure the timeline is empty. Check comparison.status before using it.
struct ReplayTimelineReport
{
    ReplayComparison comparison;
    DesyncTimeline timeline;
};

// Collect outcomes in the same pass as the comparison, even after kMaxDetails.
// maxTickStep affects episode grouping only, never snapshot pairing.
[[nodiscard]] ReplayTimelineReport CompareRecordingsWithTimeline(
    const MultiplayerRecording& a, const MultiplayerRecording& b,
    ReplayAlignment alignment, std::uint64_t maxTickStep = 1);

} // namespace SagaEngine::Replay
