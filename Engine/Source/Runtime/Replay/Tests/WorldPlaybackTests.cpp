// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/WorldPlayback.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>
#include <chrono>
#include <limits>

namespace SagaEngine::Replay
{
namespace
{
using namespace std::chrono_literals;
using ECS::TransformComponent;
using Status = PlaybackResult;

class WorldPlaybackTests : public testing::Test
{
protected:
    void SetUp() override
    {
        ECS::EnsureStandardComponentsRegistered();
        const auto actor = live.CreateEntity();
        id = actor.id;
        auto& position = live.AddComponent<TransformComponent>(actor).transform.position;
        for (const auto tick : {100u, 105u, 113u})
        {
            position.x = static_cast<float>(tick);
            ASSERT_EQ(tape.Capture(tick, live), WorldRecordResult::Ok);
        }
    }

    float X() const { return player.World()->GetComponent<TransformComponent>(id)->transform.position.x; }

    ECS::WorldState live;
    ECS::EntityId id{};
    WorldRecording tape{10};
    WorldPlayback player;
};

TEST_F(WorldPlaybackTests, EmptyAndFailedOpenDoNotPublishPartialState)
{
    EXPECT_EQ(player.Mode(), PlaybackMode::Empty);
    EXPECT_FALSE(player.Tick());
    EXPECT_FALSE(player.CheckpointTick());
    EXPECT_EQ(player.World(), nullptr);
    EXPECT_EQ(player.Play(), Status::Empty);
    EXPECT_EQ(player.Seek(100), Status::Empty);
    EXPECT_EQ(player.Step(-1), Status::Empty);
    EXPECT_EQ(player.Stop(), Status::Empty);
    EXPECT_EQ(player.Advance(1s), Status::Empty);

    ASSERT_EQ(player.Open(tape), Status::Ok);
    EXPECT_EQ(player.Mode(), PlaybackMode::Paused);
    ASSERT_EQ(player.Play(), Status::Ok);
    ASSERT_EQ(player.AdvanceTicks(6), Status::Ok);
    const auto hash = player.World()->Hash();
    EXPECT_EQ(player.Open(WorldRecording{}), Status::Empty);
    EXPECT_EQ(player.Mode(), PlaybackMode::Playing);
    EXPECT_EQ(player.Tick(), 106u);
    EXPECT_EQ(player.World()->Hash(), hash);
}

TEST_F(WorldPlaybackTests, HoldsPreviousStateAndNeverChangesTheLiveWorld)
{
    const auto original = live.Serialize();
    WorldRecording decoded;
    ASSERT_EQ(decoded.Decode(tape.Encode()), WorldRecordResult::Ok);
    ASSERT_EQ(player.Open(std::move(decoded)), Status::Ok);
    tape.Clear();
    ASSERT_EQ(player.Seek(104), Status::Ok);
    EXPECT_EQ(player.Tick(), 104u);
    EXPECT_EQ(player.CheckpointTick(), 100u);
    EXPECT_EQ(X(), 100);
    EXPECT_FALSE(player.Recording().Restore(104));
    ASSERT_EQ(player.SeekCheckpoint(1), Status::Ok);
    EXPECT_EQ(player.Tick(), 105u);
    EXPECT_EQ(X(), 105);
    ASSERT_EQ(player.Step(7), Status::Ok);
    EXPECT_EQ(X(), 105);
    ASSERT_EQ(player.Step(-9), Status::Ok);
    EXPECT_EQ(X(), 100);
    EXPECT_EQ(live.Serialize(), original);
    EXPECT_FALSE(player.World()->IsValid(live.Resolve(id)));
}

TEST_F(WorldPlaybackTests, InvalidMovesPreservePositionAndClock)
{
    ASSERT_EQ(player.Open(tape), Status::Ok);
    ASSERT_EQ(player.Play(), Status::Ok);
    ASSERT_EQ(player.Advance(80ms), Status::Ok);
    EXPECT_EQ(player.Seek(99), Status::OutOfRange);
    EXPECT_EQ(player.Seek(114), Status::OutOfRange);
    EXPECT_EQ(player.SeekCheckpoint(3), Status::OutOfRange);
    EXPECT_EQ(player.Step(INT32_MIN), Status::OutOfRange);
    EXPECT_EQ(player.Advance(-1ns), Status::InvalidDelta);
    EXPECT_EQ(player.Tick(), 100u);
    EXPECT_EQ(player.Mode(), PlaybackMode::Playing);
    ASSERT_EQ(player.Advance(20ms), Status::Ok);
    EXPECT_EQ(player.Tick(), 101u);
}

TEST_F(WorldPlaybackTests, PauseKeepsFractionsSeekResetsThemAndStopRewinds)
{
    ASSERT_EQ(player.Open(tape), Status::Ok);
    ASSERT_EQ(player.Play(), Status::Ok);
    ASSERT_EQ(player.Advance(150ms), Status::Ok);
    EXPECT_EQ(player.Tick(), 101u);
    player.Pause();
    EXPECT_EQ(player.Advance(5s), Status::NotPlaying);
    EXPECT_EQ(player.Tick(), 101u);
    ASSERT_EQ(player.Play(), Status::Ok);
    ASSERT_EQ(player.Advance(50ms), Status::Ok);
    EXPECT_EQ(player.Tick(), 102u);
    ASSERT_EQ(player.Advance(99ms), Status::Ok);
    ASSERT_EQ(player.Seek(105), Status::Ok);
    ASSERT_EQ(player.Advance(1ms), Status::Ok);
    EXPECT_EQ(player.Tick(), 105u);
    ASSERT_EQ(player.Step(-1), Status::Ok);
    EXPECT_EQ(player.Mode(), PlaybackMode::Paused);
    ASSERT_EQ(player.Stop(), Status::Ok);
    EXPECT_EQ(player.Tick(), 100u);
    EXPECT_EQ(player.Mode(), PlaybackMode::Paused);
}

TEST_F(WorldPlaybackTests, FinishesWithoutWrappingAndCanRestart)
{
    ASSERT_EQ(player.Open(tape), Status::Ok);
    ASSERT_EQ(player.Play(), Status::Ok);
    ASSERT_EQ(player.AdvanceTicks(UINT64_MAX), Status::Ok);
    EXPECT_EQ(player.Mode(), PlaybackMode::Finished);
    EXPECT_EQ(player.Tick(), 113u);
    EXPECT_EQ(X(), 113);
    EXPECT_EQ(player.AdvanceTicks(1), Status::NotPlaying);
    ASSERT_EQ(player.Play(), Status::Ok);
    EXPECT_EQ(player.Tick(), 100u);
    ASSERT_EQ(player.Advance(std::chrono::nanoseconds::max()), Status::Ok);
    EXPECT_EQ(player.Tick(), 113u);
    ASSERT_EQ(player.Step(-1), Status::Ok);
    EXPECT_EQ(player.Mode(), PlaybackMode::Paused);
    EXPECT_EQ(player.Tick(), 112u);
}

TEST_F(WorldPlaybackTests, OneSnapshotHasNoElapsedInterval)
{
    WorldRecording single;
    ASSERT_EQ(single.Capture(0, live), WorldRecordResult::Ok);
    ASSERT_EQ(player.Open(single), Status::Ok);
    ASSERT_EQ(player.Play(), Status::Ok);
    EXPECT_EQ(player.Mode(), PlaybackMode::Finished);
    EXPECT_EQ(player.Tick(), 0u);
    EXPECT_EQ(player.Step(1), Status::OutOfRange);
    EXPECT_EQ(player.Stop(), Status::Ok);
    EXPECT_EQ(player.Mode(), PlaybackMode::Paused);
}

TEST_F(WorldPlaybackTests, ReconstructsOnlyTheGapFromTheMostRecentCheckpoint)
{
    std::vector<std::uint32_t> calls;
    ASSERT_EQ(player.Open(tape, [&](ECS::WorldState& draft, std::uint32_t tick) {
        calls.push_back(tick);
        draft.GetComponent<TransformComponent>(id)->transform.position.x += 1;
        return true;
    }), Status::Ok);
    ASSERT_EQ(player.Seek(108), Status::Ok);
    EXPECT_EQ(calls, (std::vector<std::uint32_t>{106, 107, 108}));
    EXPECT_EQ(X(), 108);
    calls.clear();
    ASSERT_EQ(player.Step(2), Status::Ok);
    EXPECT_EQ(calls, (std::vector<std::uint32_t>{109, 110}));
    EXPECT_EQ(X(), 110);
    calls.clear();
    ASSERT_EQ(player.Seek(106), Status::Ok);
    EXPECT_EQ(calls, (std::vector<std::uint32_t>{106}));
    EXPECT_EQ(X(), 106);
    calls.clear();
    ASSERT_EQ(player.Seek(105), Status::Ok);
    EXPECT_TRUE(calls.empty());
    EXPECT_EQ(X(), 105);
    EXPECT_EQ(player.Recording().Encode(), tape.Encode());
}

TEST_F(WorldPlaybackTests, FailedSimulationCannotPublishTheDraftOrConsumeTime)
{
    bool reject = true;
    ASSERT_EQ(player.Open(tape, [&](ECS::WorldState& draft, std::uint32_t tick) {
        draft.GetComponent<TransformComponent>(id)->transform.position.x += 1;
        return !(reject && tick == 107);
    }), Status::Ok);
    ASSERT_EQ(player.Play(), Status::Ok);
    ASSERT_EQ(player.Advance(50ms), Status::Ok);
    EXPECT_EQ(player.Advance(650ms), Status::SimulationFailed);
    EXPECT_EQ(player.Tick(), 100u);
    EXPECT_EQ(player.CheckpointTick(), 100u);
    EXPECT_EQ(X(), 100);
    EXPECT_EQ(player.Mode(), PlaybackMode::Playing);
    reject = false;
    ASSERT_EQ(player.Advance(650ms), Status::Ok);
    EXPECT_EQ(player.Tick(), 107u);
    EXPECT_EQ(X(), 107);
    reject = true;
    ASSERT_EQ(player.AdvanceTicks(1), Status::Ok);
    EXPECT_EQ(player.Step(-1), Status::SimulationFailed);
    EXPECT_EQ(player.Mode(), PlaybackMode::Playing);
    EXPECT_EQ(player.Tick(), 108u);
    EXPECT_EQ(X(), 108);
}

TEST_F(WorldPlaybackTests, WorkLimitIsCheckedBeforeAnySimulation)
{
    unsigned calls = 0;
    ASSERT_EQ(player.Open(tape, [&](ECS::WorldState&, std::uint32_t) { ++calls; return true; }, 2), Status::Ok);
    EXPECT_EQ(player.Seek(104), Status::StepLimitReached);
    EXPECT_EQ(calls, 0u);
    EXPECT_EQ(player.Tick(), 100u);
    ASSERT_EQ(player.Step(2), Status::Ok);
    ASSERT_EQ(player.Step(2), Status::Ok);
    EXPECT_EQ(calls, 4u);
    ASSERT_EQ(player.Seek(113), Status::Ok);
    EXPECT_EQ(calls, 4u);
}

TEST_F(WorldPlaybackTests, ClockDoesNotDriftOrOverflowAtTickBoundaries)
{
    WorldRecording longRun{60};
    ASSERT_EQ(longRun.Capture(0, live), WorldRecordResult::Ok);
    ASSERT_EQ(longRun.Capture(UINT32_MAX, live), WorldRecordResult::Ok);
    ASSERT_EQ(player.Open(longRun), Status::Ok);
    ASSERT_EQ(player.Play(), Status::Ok);
    for (unsigned i = 0; i < 1000; ++i) ASSERT_EQ(player.Advance(1ms), Status::Ok);
    EXPECT_EQ(player.Tick(), 60u);
    ASSERT_EQ(player.Seek(UINT32_MAX - 1), Status::Ok);
    EXPECT_EQ(player.CheckpointTick(), 0u);
    EXPECT_EQ(player.Step(2), Status::OutOfRange);
    ASSERT_EQ(player.AdvanceTicks(1), Status::Ok);
    EXPECT_EQ(player.Tick(), UINT32_MAX);
    EXPECT_EQ(player.Mode(), PlaybackMode::Finished);
}
} // namespace
} // namespace SagaEngine::Replay
