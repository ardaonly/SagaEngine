// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/SparseTimeline.h"

#include <gtest/gtest.h>

#include <limits>

namespace
{
using SagaEngine::Replay::AppendStatus;
struct Sample
{
    std::uint32_t tick;
};
using Track = SagaEngine::Replay::SparseTimeline<Sample, &Sample::tick>;

TEST(SparseTimelineTests, EmptyTrackHasNoSeekTarget)
{
    const Track empty{{}};
    EXPECT_EQ(empty.Duration(), 0u);
    EXPECT_FALSE(empty.LowerBound(0));
    EXPECT_FALSE(empty.AtOrBefore(0));
    EXPECT_EQ(empty.CheckAppend(32, 0), AppendStatus::LimitReached);
    EXPECT_EQ(empty.CheckAppend(32, 1), AppendStatus::Ok);
}

TEST(SparseTimelineTests, LimitCountsEmptyTicksAndRejectsReordering)
{
    const Sample samples[]{{42}, {47}};
    const Track track{samples};
    EXPECT_EQ(track.Duration(), 6u);
    EXPECT_EQ(track.OffsetAt(0), 0u);
    EXPECT_EQ(track.OffsetAt(1), 5u);
    EXPECT_EQ(track.CheckAppend(41, 10), AppendStatus::OutOfOrder);
    EXPECT_EQ(track.CheckAppend(47, 10), AppendStatus::OutOfOrder);
    EXPECT_EQ(track.CheckAppend(51, 10), AppendStatus::Ok);
    EXPECT_EQ(track.CheckAppend(52, 10), AppendStatus::LimitReached);
}

TEST(SparseTimelineTests, EverySeekMatchesLinearSearchNearTickOverflow)
{
    constexpr auto end = std::numeric_limits<std::uint32_t>::max();
    const Sample samples[]{{end - 200}, {end - 170}, {end - 1}, {end}};
    const Track track{samples};
    EXPECT_EQ(track.Duration(), 201u);
    for (std::uint32_t offset = 0; offset < 201; ++offset)
    {
        std::size_t expected = 0;
        while (samples[expected].tick < samples[0].tick + offset) ++expected;
        EXPECT_EQ(track.LowerBound(offset), expected) << offset;
        const auto floor = samples[expected].tick == samples[0].tick + offset ? expected : expected - 1;
        EXPECT_EQ(track.AtOrBefore(offset), floor) << offset;
    }
    EXPECT_FALSE(track.LowerBound(201));
    EXPECT_FALSE(track.AtOrBefore(201));
    EXPECT_FALSE(track.LowerBound(end));
    EXPECT_EQ(track.CheckAppend(0, 500), AppendStatus::OutOfOrder);
}

TEST(SparseTimelineTests, DurationIncludesBothEndpointsWithoutWrapping)
{
    constexpr auto end = std::numeric_limits<std::uint32_t>::max();
    const Sample samples[]{{0}, {end}};
    const Track track{samples};
    EXPECT_EQ(track.Duration(), std::uint64_t{1} << 32);
    EXPECT_EQ(track.LowerBound(end), 1u);
}
} // namespace
