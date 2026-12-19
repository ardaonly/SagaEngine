// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/ReplayComparison.h"
#include "SagaEngine/Replay/DesyncTimeline.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>
#include <limits>
#include <string>

namespace SagaEngine::Replay
{
namespace
{
using Status = ComparisonStatus;
using Field = DifferenceField;

class ReplayComparisonTests : public testing::Test
{
protected:
    void SetUp() override
    {
        ECS::EnsureStandardComponentsRegistered();
        a = server.CreateEntity();
        (void)client.CreateEntity(); // unrelated local actor changes the ECS numbering
        b = client.CreateEntity();
        server.AddComponent<ECS::TransformComponent>(a);
        client.AddComponent<ECS::TransformComponent>(b);
        server.AddComponent<ECS::EntityStateComponent>(a);
        client.AddComponent<ECS::EntityStateComponent>(b);
        left.players = {1, 2};
        right.players = {2, 1};
        right.localPlayer = 2;
        left.owners = {{91, {a.id, a.version}, 2}};
        right.owners = {{91, {b.id, b.version}, 2}};
        left.state = {{91, "Race", "score", 3}, {91, "Race", "started", true}};
        right.state = {left.state[1], left.state[0]};
    }

    void Capture(std::uint32_t x, std::uint32_t y)
    {
        ASSERT_EQ(first.Capture(x, server, left), WorldRecordResult::Ok);
        ASSERT_EQ(second.Capture(y, client, right), WorldRecordResult::Ok);
    }

    ECS::WorldState server, client;
    ECS::EntityHandle a, b;
    NetCheckpoint left, right;
    MultiplayerRecording first{"race"}, second{"race"};
};

TEST_F(ReplayComparisonTests, TimelineTracksBothClocksAndConfirmedRecovery)
{
    Capture(100, 20);
    right.state[1].value = 4;
    right.state[0].value = false;
    Capture(101, 21);
    ASSERT_EQ(first.Capture(102, server, left), WorldRecordResult::Ok);
    ASSERT_EQ(second.Capture(23, client, right), WorldRecordResult::Ok);
    right.state[1].value = 3;
    right.state[0].value = true;
    Capture(104, 24);

    const auto analysis = CompareRecordingsWithTimeline(first, second, {100, 20});
    const auto& report = analysis.comparison;
    ASSERT_EQ(report.status, Status::Ok);
    EXPECT_EQ(report.paired, 3u);
    EXPECT_EQ(report.skippedA, 1u);
    EXPECT_EQ(report.skippedB, 1u);
    EXPECT_EQ(report.differences, 2u);
    EXPECT_EQ(report.differingSnapshots, 1u);
    const auto episodes = analysis.timeline.Episodes();
    ASSERT_EQ(episodes.size(), 1u);
    EXPECT_EQ(episodes[0].firstTick, 101u);
    EXPECT_EQ(episodes[0].lastTick, 103u);
    EXPECT_EQ(episodes[0].divergentTicks, 1u);
    EXPECT_EQ(episodes[0].missingSamples, 2u);
    EXPECT_EQ(episodes[0].recoveredAt, 104u);
    EXPECT_FALSE(analysis.timeline.HasOpenEpisode());

    const auto reverse = CompareRecordingsWithTimeline(second, first, {20, 100});
    ASSERT_EQ(reverse.comparison.status, Status::Ok);
    const auto reversed = reverse.timeline.Episodes();
    ASSERT_EQ(reversed.size(), 1u);
    EXPECT_EQ(reversed[0].firstTick, 21u);
    EXPECT_EQ(reversed[0].lastTick, 23u);
    EXPECT_EQ(reversed[0].missingSamples, 2u);
    EXPECT_EQ(reversed[0].recoveredAt, 24u);
}

TEST_F(ReplayComparisonTests, TimelineIgnoresUnsharedRecordingEdges)
{
    ASSERT_EQ(second.Capture(2, client, right), WorldRecordResult::Ok);
    Capture(10, 100);
    Capture(11, 101);
    ASSERT_EQ(first.Capture(12, server, left), WorldRecordResult::Ok);

    const auto analysis = CompareRecordingsWithTimeline(first, second, {10, 100});
    ASSERT_EQ(analysis.comparison.status, Status::Ok);
    EXPECT_EQ(analysis.comparison.skippedA, 1u);
    EXPECT_EQ(analysis.comparison.skippedB, 1u);
    EXPECT_TRUE(analysis.timeline.Episodes().empty());
    const auto reverse = CompareRecordingsWithTimeline(second, first, {100, 10});
    ASSERT_EQ(reverse.comparison.status, Status::Ok);
    EXPECT_TRUE(reverse.timeline.Episodes().empty());
}

TEST_F(ReplayComparisonTests, TimelineSpacingNeverChangesPairing)
{
    right.state[1].value = 9;
    Capture(100, 20);
    right.state[1].value = 3;
    Capture(105, 25);
    const auto exact = CompareRecordingsWithTimeline(first, second, {100, 20});
    const auto sparse = CompareRecordingsWithTimeline(first, second, {100, 20}, 5);
    ASSERT_EQ(exact.comparison.paired, 2u);
    ASSERT_EQ(sparse.comparison.paired, 2u);
    ASSERT_EQ(exact.timeline.Episodes().size(), 1u);
    ASSERT_EQ(sparse.timeline.Episodes().size(), 1u);
    EXPECT_FALSE(exact.timeline.Episodes()[0].recoveredAt.has_value());
    EXPECT_EQ(sparse.timeline.Episodes()[0].recoveredAt, 105u);
    EXPECT_EQ(sparse.timeline.Episodes()[0].missingSamples, 0u);
}

TEST_F(ReplayComparisonTests, FailedComparisonDiscardsPartialTimeline)
{
    Capture(100, 20);
    Capture(102, 22);
    const auto analysis = CompareRecordingsWithTimeline(first, second, {100, 21});
    EXPECT_EQ(analysis.comparison.status, Status::NoCommonSnapshots);
    EXPECT_TRUE(analysis.timeline.Episodes().empty());
    EXPECT_FALSE(analysis.timeline.HasOpenEpisode());
}

TEST_F(ReplayComparisonTests, TimelineKeepsTrackingAfterDetailLimit)
{
    for (int n = 0; n < 32; ++n)
        left.state.push_back({91, "Race", "extra" + std::to_string(n), n});
    constexpr auto frames = static_cast<std::uint32_t>(ReplayComparison::kMaxDetails / 32 + 1);
    for (std::uint32_t tick = 1; tick <= frames; ++tick)
        Capture(tick, tick);
    left.state = {right.state[1], right.state[0]};
    Capture(frames + 1, frames + 1);

    const auto analysis = CompareRecordingsWithTimeline(first, second, {1, 1});
    ASSERT_EQ(analysis.comparison.status, Status::Ok);
    EXPECT_EQ(analysis.comparison.details.size(), ReplayComparison::kMaxDetails);
    EXPECT_GT(analysis.comparison.differences, ReplayComparison::kMaxDetails);
    const auto episodes = analysis.timeline.Episodes();
    ASSERT_EQ(episodes.size(), 1u);
    EXPECT_EQ(episodes[0].divergentTicks, frames);
    EXPECT_EQ(episodes[0].lastTick, frames);
    EXPECT_EQ(episodes[0].recoveredAt, frames + 1);
}

TEST_F(ReplayComparisonTests, OrderLocalIdsTrafficAndQuaternionSignDoNotCauseDrift)
{
    client.GetComponent<ECS::TransformComponent>(b)->transform.rotation.w = -1;
    const NetEvent event{100, NetEventKind::Sent, 2, 0, 4, 25, false};
    ASSERT_EQ(first.Capture(100, server, left, {&event, 1}), WorldRecordResult::Ok);
    ASSERT_EQ(second.Capture(20, client, right), WorldRecordResult::Ok);
    auto report = CompareRecordings(first, second, {100, 20});
    EXPECT_EQ(report.status, Status::Ok);
    EXPECT_EQ(report.paired, 1u);
    EXPECT_TRUE(report.details.empty());
}

TEST_F(ReplayComparisonTests, OnlyExactAlignedPairsCountEvenIfEarlierStateIsAvailable)
{
    Capture(100, 20);
    right.state[1].value = 999;
    ASSERT_EQ(second.Capture(23, client, right), WorldRecordResult::Ok);
    ASSERT_EQ(first.Capture(104, server, left), WorldRecordResult::Ok);
    right.state[1].value = 4;
    Capture(106, 26);
    const auto report = CompareRecordings(first, second, {100, 20});
    ASSERT_EQ(report.status, Status::Ok);
    EXPECT_EQ(report.paired, 2u);
    EXPECT_EQ(report.skippedA, 1u);
    EXPECT_EQ(report.skippedB, 1u);
    EXPECT_EQ(report.differingSnapshots, 1u);
    ASSERT_EQ(report.details.size(), 1u);
    const auto& diff = report.details.front();
    EXPECT_EQ(diff.tickA, 106u);
    EXPECT_EQ(diff.tickB, 26u);
    EXPECT_EQ(diff.entity, 91u);
    EXPECT_EQ(diff.field, Field::SharedValue);
    EXPECT_EQ(diff.behavior, "Race");
    EXPECT_EQ(diff.key, "score");
    EXPECT_EQ(diff.valueA, "int 3");
    EXPECT_EQ(diff.valueB, "int 4");
    EXPECT_EQ(CompareRecordings(first, second, {100, 21}).status, Status::NoCommonSnapshots);
}

TEST_F(ReplayComparisonTests, TypeAndPresenceRemainDistinct)
{
    right.state[1].value = 3.0;
    right.state.erase(right.state.begin());
    right.state.push_back({91, "Other", "score", std::string("3")});
    right.players.pop_back();
    right.owners.clear();
    Capture(1, 1);
    const auto report = CompareRecordings(first, second, {1, 1});
    ASSERT_EQ(report.details.size(), 5u);
    EXPECT_EQ(report.details[0].field, Field::Player);
    EXPECT_EQ(report.details[1].field, Field::Owner);
    EXPECT_EQ(report.details[2].valueA, "<missing>");
    EXPECT_EQ(report.details[3].valueB, "double 3");
    EXPECT_EQ(report.details[4].valueB, "<missing>");
}

TEST_F(ReplayComparisonTests, TracksMappedMotionAndFlagsWithinComponentTolerance)
{
    auto& transform = client.GetComponent<ECS::TransformComponent>(b)->transform;
    transform.position.x = 0.00001f;
    Capture(10, 10);
    transform.position.x = 2.f;
    transform.scale.y = 2.f;
    transform.rotation = {0, 1, 0, 0};
    client.GetComponent<ECS::EntityStateComponent>(b)->visible = false;
    right.owners[0].player = 1;
    Capture(12, 12);
    const auto report = CompareRecordings(first, second, {10, 10});
    ASSERT_EQ(report.details.size(), 5u);
    EXPECT_EQ(report.details.front().tickA, 12u);
    EXPECT_EQ(report.details[0].field, Field::Owner);
    EXPECT_EQ(report.details[1].field, Field::Position);
    EXPECT_EQ(report.details[2].field, Field::Rotation);
    EXPECT_EQ(report.details[3].field, Field::Scale);
    EXPECT_EQ(report.details[4].field, Field::Visible);
    EXPECT_EQ(CompareRecordings(first, second, {10, 10, 0}).differences, 6u);
}

TEST_F(ReplayComparisonTests, RejectsIncompatibleOrInvalidComparisons)
{
    EXPECT_EQ(CompareRecordings(first, second, {0, 0}).status, Status::Empty);
    Capture(10, 20);
    MultiplayerRecording other{"other"}, slow{"race", 30};
    ASSERT_EQ(other.Capture(20, client, right), WorldRecordResult::Ok);
    ASSERT_EQ(slow.Capture(20, client, right), WorldRecordResult::Ok);
    EXPECT_EQ(CompareRecordings(first, other, {10, 20}).status, Status::DifferentGame);
    EXPECT_EQ(CompareRecordings(first, slow, {10, 20}).status, Status::DifferentRate);
    EXPECT_EQ(CompareRecordings(first, first, {10, 10}).status, Status::SameRole);
    EXPECT_EQ(CompareRecordings(first, second, {10, 21}).status, Status::InvalidAlignment);
    EXPECT_EQ(CompareRecordings(first, second, {10, 20, -1}).status, Status::InvalidAlignment);
    EXPECT_EQ(CompareRecordings(first, second, {10, 20, std::numeric_limits<double>::quiet_NaN()}).status,
              Status::InvalidAlignment);
}

TEST_F(ReplayComparisonTests, DuplicateKeysInvalidateEvenEarlierResults)
{
    right.state[1].value = 5;
    Capture(0, 0);
    right.state.push_back(right.state.front());
    Capture(1, 1);
    const auto report = CompareRecordings(first, second, {0, 0});
    EXPECT_EQ(report.status, Status::AmbiguousKey);
    EXPECT_TRUE(report.details.empty());
}

TEST_F(ReplayComparisonTests, AlignmentCannotWrapAtEitherEndOfUnsignedClock)
{
    Capture(0, UINT32_MAX - 1);
    right.owners.clear();
    Capture(1, UINT32_MAX);
    ASSERT_EQ(first.Capture(2, server, left), WorldRecordResult::Ok);
    const auto forward = CompareRecordings(first, second, {0, UINT32_MAX - 1});
    const auto reverse = CompareRecordings(second, first, {UINT32_MAX - 1, 0});
    ASSERT_EQ(forward.details.size(), 1u);
    ASSERT_EQ(reverse.details.size(), 1u);
    EXPECT_EQ(forward.details[0].tickB, UINT32_MAX);
    EXPECT_EQ(reverse.details[0].tickA, UINT32_MAX);
    EXPECT_EQ(reverse.details[0].valueA, forward.details[0].valueB);
    EXPECT_EQ(forward.skippedA, 1u);
    EXPECT_EQ(reverse.skippedB, 1u);
}

TEST_F(ReplayComparisonTests, DetailedRowsAreBoundedWithoutLosingCounts)
{
    for (std::size_t i = 0; i < ReplayComparison::kMaxDetails + 1; ++i)
        left.state.push_back({91, "Race", std::to_string(i), true});
    Capture(10, 20);
    Capture(12, 22);
    const auto report = CompareRecordings(first, second, {10, 20});
    EXPECT_EQ(report.details.size(), ReplayComparison::kMaxDetails);
    EXPECT_EQ(report.differences, 2 * (ReplayComparison::kMaxDetails + 1));
    EXPECT_EQ(report.differingSnapshots, 2u);
}
} // namespace
} // namespace SagaEngine::Replay
