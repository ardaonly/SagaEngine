// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/DesyncTimeline.h"

#include <gtest/gtest.h>

#include <limits>

namespace SagaEngine::Replay
{
namespace
{

using Outcome = ReplayTickOutcome;

TEST(DesyncTimelineTests, CleanRecordingHasNoEpisodes)
{
    DesyncTimeline timeline;
    EXPECT_TRUE(timeline.Episodes().empty());
    ASSERT_TRUE(timeline.Record(0, Outcome::Match));
    ASSERT_TRUE(timeline.Record(100, Outcome::Match));
    EXPECT_TRUE(timeline.Episodes().empty());
    EXPECT_FALSE(timeline.HasOpenEpisode());
}

TEST(DesyncTimelineTests, CountsDistinctCausesAndRecordsTheFirstRecovery)
{
    DesyncTimeline timeline;
    ASSERT_TRUE(timeline.Record(0, Outcome::Diverged));
    ASSERT_TRUE(timeline.Record(1, Outcome::MissingSample));
    ASSERT_TRUE(timeline.Record(2, Outcome::Diverged));
    EXPECT_TRUE(timeline.HasOpenEpisode());
    ASSERT_TRUE(timeline.Record(3, Outcome::Match));
    ASSERT_TRUE(timeline.Record(4, Outcome::Match));
    ASSERT_TRUE(timeline.Record(5, Outcome::Diverged));
    const auto episodes = timeline.Episodes();
    ASSERT_EQ(episodes.size(), 2u);
    EXPECT_EQ(episodes[0].firstTick, 0u);
    EXPECT_EQ(episodes[0].lastTick, 2u);
    EXPECT_EQ(episodes[0].divergentTicks, 2u);
    EXPECT_EQ(episodes[0].missingSamples, 1u);
    EXPECT_EQ(episodes[0].recoveredAt, 3u);
    EXPECT_EQ(episodes[1].firstTick, 5u);
    EXPECT_FALSE(episodes[1].recoveredAt.has_value());
}

TEST(DesyncTimelineTests, SparseGapsNeitherInferFailuresNorProveRecovery)
{
    DesyncTimeline timeline(5);
    ASSERT_TRUE(timeline.Record(10, Outcome::MissingSample));
    ASSERT_TRUE(timeline.Record(15, Outcome::Diverged));
    ASSERT_TRUE(timeline.Record(21, Outcome::Diverged));
    ASSERT_TRUE(timeline.Record(27, Outcome::Match));
    EXPECT_FALSE(timeline.HasOpenEpisode());
    const auto episodes = timeline.Episodes();
    ASSERT_EQ(episodes.size(), 2u);
    EXPECT_EQ(episodes[0].divergentTicks, 1u);
    EXPECT_EQ(episodes[0].missingSamples, 1u);
    EXPECT_EQ(episodes[1].firstTick, 21u);
    EXPECT_FALSE(episodes[0].recoveredAt.has_value());
    EXPECT_FALSE(episodes[1].recoveredAt.has_value());
}

TEST(DesyncTimelineTests, RejectsInvalidObservationsWithoutClosingTheEpisode)
{
    DesyncTimeline timeline;
    ASSERT_TRUE(timeline.Record(5, Outcome::Diverged));
    EXPECT_FALSE(timeline.Record(5, Outcome::Match));
    EXPECT_FALSE(timeline.Record(4, Outcome::Match));
    EXPECT_FALSE(timeline.Record(6, static_cast<Outcome>(255)));
    ASSERT_TRUE(timeline.Record(6, Outcome::MissingSample));
    ASSERT_EQ(timeline.Episodes().size(), 1u);
    EXPECT_EQ(timeline.Episodes()[0].lastTick, 6u);
    EXPECT_TRUE(timeline.HasOpenEpisode());
}

TEST(DesyncTimelineTests, ResetAllowsRewindAndLargeTicksDoNotWrap)
{
    DesyncTimeline timeline(0);
    constexpr auto last = (std::numeric_limits<std::uint64_t>::max)();
    ASSERT_TRUE(timeline.Record(last - 1, Outcome::Diverged));
    ASSERT_TRUE(timeline.Record(last, Outcome::Match));
    ASSERT_EQ(timeline.Episodes().size(), 1u);
    EXPECT_EQ(timeline.Episodes()[0].recoveredAt, last);
    EXPECT_FALSE(timeline.Record(0, Outcome::Match));
    timeline.Reset();
    EXPECT_TRUE(timeline.Episodes().empty());
    ASSERT_TRUE(timeline.Record(0, Outcome::MissingSample));
    EXPECT_TRUE(timeline.HasOpenEpisode());
}

TEST(DesyncTimelineTests, ComparisonGroupsFieldsByAlignedTickAndDoesNotInventRecovery)
{
    ReplayComparison report;
    report.status = ComparisonStatus::Ok;
    report.paired = 4;
    report.skippedA = 1;
    report.differingSnapshots = 3;
    report.differences = 4;
    for (const auto tick : {10u, 10u, 11u, 13u}) {
        ReplayDifference detail{};
        detail.tickA = tick;
        detail.tickB = tick + 9;
        detail.entity = report.details.size() + 1;
        report.details.push_back(detail);
    }
    const auto timeline = DesyncTimeline::FromComparison(report);
    ASSERT_TRUE(timeline.has_value());
    const auto episodes = timeline->Episodes();
    ASSERT_EQ(episodes.size(), 2u);
    EXPECT_EQ(episodes[0].firstTick, 10u);
    EXPECT_EQ(episodes[0].lastTick, 11u);
    EXPECT_EQ(episodes[0].divergentTicks, 2u);
    EXPECT_EQ(episodes[0].missingSamples, 0u);
    EXPECT_FALSE(episodes[0].recoveredAt.has_value());
    EXPECT_EQ(episodes[1].firstTick, 13u);
}

TEST(DesyncTimelineTests, ComparisonDistinguishesCleanFromFailedAndTruncated)
{
    ReplayComparison report;
    EXPECT_FALSE(DesyncTimeline::FromComparison(report).has_value());
    report.status = ComparisonStatus::Ok;
    report.paired = 1;
    const auto clean = DesyncTimeline::FromComparison(report);
    ASSERT_TRUE(clean.has_value());
    EXPECT_TRUE(clean->Episodes().empty());
    report.differingSnapshots = 1;
    report.differences = ReplayComparison::kMaxDetails + 1;
    report.details.resize(ReplayComparison::kMaxDetails);
    EXPECT_FALSE(DesyncTimeline::FromComparison(report).has_value());
}

TEST(DesyncTimelineTests, ComparisonRejectsConflictingClockOffsetsAndSnapshotCounts)
{
    ReplayComparison report;
    report.status = ComparisonStatus::Ok;
    report.paired = 2;
    report.differingSnapshots = 2;
    report.differences = 2;
    report.details.resize(2);
    report.details[1].tickA = 1;
    report.details[1].tickB = 3;
    EXPECT_FALSE(DesyncTimeline::FromComparison(report).has_value());
    report.details[1].tickB = 1;
    report.differingSnapshots = 1;
    EXPECT_FALSE(DesyncTimeline::FromComparison(report).has_value());
}

} // namespace
} // namespace SagaEngine::Replay
