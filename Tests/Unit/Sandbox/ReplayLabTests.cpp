// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/ReplayLabSession.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>
#include <fstream>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Replay;
namespace ECS = SagaEngine::ECS;
namespace fs = std::filesystem;

class ReplayLabTests : public testing::Test
{
protected:
    void SetUp() override
    {
        ECS::EnsureStandardComponentsRegistered();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto path = fs::temp_directory_path() / ("saga-lab-" + std::to_string(stamp));
        ASSERT_TRUE(fs::create_directory(path));
        folder = path;
    }
    void TearDown() override
    {
        if (!folder.empty()) fs::remove_all(folder);
    }
    fs::path folder;
    ReplayLabSession lab;
};

TEST_F(ReplayLabTests, DemoStartsPausedAndRestartsAfterFinish)
{
    ASSERT_EQ(lab.OpenDemo(), WorldRecordResult::Ok);
    auto& player = lab.Player();
    EXPECT_EQ(player.Mode(), PlaybackMode::Paused);
    EXPECT_EQ(player.Tick(), 120u);
    ASSERT_EQ(lab.Actors().size(), 2u);
    EXPECT_EQ(lab.Actors()[0].owner, 1u);
    ASSERT_EQ(player.Play(), PlaybackResult::Ok);
    ASSERT_EQ(player.Advance(std::chrono::seconds(5)), PlaybackResult::Ok);
    EXPECT_EQ(player.Tick(), 420u);
    EXPECT_EQ(lab.Actors()[0].owner, 2u);
    EXPECT_EQ(std::get<std::int32_t>(lab.Frame()->state.front().value), 2);
    ASSERT_EQ(player.AdvanceTicks(600), PlaybackResult::Ok);
    EXPECT_EQ(player.Mode(), PlaybackMode::Finished);
    ASSERT_EQ(player.Play(), PlaybackResult::Ok);
    EXPECT_EQ(player.Tick(), 120u);
    EXPECT_EQ(lab.Actors()[0].owner, 1u);
}

TEST_F(ReplayLabTests, EventSeekPausesBetweenSnapshotsAndInterpolatesOnlyTheGhost)
{
    ASSERT_EQ(lab.OpenDemo(), WorldRecordResult::Ok);
    auto& player = lab.Player();
    ASSERT_EQ(player.Play(), PlaybackResult::Ok);
    ASSERT_TRUE(lab.SeekEvent(2));
    EXPECT_EQ(player.Tick(), 178u);
    EXPECT_EQ(player.CheckpointTick(), 174u);
    EXPECT_EQ(player.Mode(), PlaybackMode::Paused);
    const auto ghost = lab.Track().Sample(player);
    ASSERT_TRUE(ghost);
    EXPECT_GT(ghost->position.z, lab.Actors()[0].position.z);
    ASSERT_TRUE(lab.SeekNeighbor(false));
    EXPECT_EQ(player.Tick(), 174u);
    ASSERT_TRUE(lab.SeekNeighbor(true));
    EXPECT_EQ(player.Tick(), 180u);
    EXPECT_FALSE(lab.SeekEvent(lab.Events().size()));
    EXPECT_EQ(player.Tick(), 180u);
}

TEST_F(ReplayLabTests, MultiplayerRoundTripRetainsEventsAtSameTick)
{
    ASSERT_EQ(lab.OpenDemo(), WorldRecordResult::Ok);
    const auto path = folder / "match.saganet";
    ASSERT_EQ(lab.Network()->Save(path), WorldRecordResult::Ok);
    ASSERT_EQ(lab.Load(path), WorldRecordResult::Ok);
    ASSERT_GE(lab.Events().size(), 2u);
    EXPECT_EQ(lab.Events()[0].tick, lab.Events()[1].tick);
    EXPECT_NE(lab.Events()[0].peer, lab.Events()[1].peer);
    ASSERT_NE(lab.Frame(), nullptr);
    ASSERT_TRUE(lab.Follow(lab.Frame()->owners.front().key));
    EXPECT_TRUE(lab.Track().Sample(lab.Player()));
}

TEST_F(ReplayLabTests, FailedLoadAndInvalidSelectionKeepPreviousPreview)
{
    ASSERT_EQ(lab.OpenDemo(), WorldRecordResult::Ok);
    ASSERT_TRUE(lab.SeekEvent(2));
    const auto key = lab.Selection();
    const auto path = folder / "broken.saganet";
    std::ofstream(path, std::ios::binary) << "broken";
    EXPECT_NE(lab.Load(path), WorldRecordResult::Ok);
    EXPECT_NE(lab.Load(folder / "missing.sagaworld"), WorldRecordResult::Ok);
    EXPECT_FALSE(lab.Follow({}));
    EXPECT_EQ(lab.Selection().id, key.id);
    EXPECT_TRUE(lab.Track().Sample(lab.Player()));
    EXPECT_EQ(lab.Player().Tick(), 178u);
    EXPECT_NE(lab.Frame(), nullptr);
}

TEST_F(ReplayLabTests, WorldOnlyReplacementDropsNetworkSelectionAndCachedActors)
{
    ASSERT_EQ(lab.OpenDemo(), WorldRecordResult::Ok);
    ASSERT_EQ(lab.Actors().size(), 2u);
    ECS::WorldState world;
    const auto actor = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(actor);
    world.AddComponent<ECS::EntityStateComponent>(actor).visible = false;
    WorldRecording tape;
    ASSERT_EQ(tape.Capture(120, world), WorldRecordResult::Ok);
    const auto path = folder / "single.sagaworld";
    ASSERT_EQ(tape.Save(path), WorldRecordResult::Ok);
    ASSERT_EQ(lab.Load(path), WorldRecordResult::Ok);
    EXPECT_EQ(lab.Frame(), nullptr);
    EXPECT_TRUE(lab.Events().empty());
    EXPECT_TRUE(lab.Actors().empty());
    EXPECT_TRUE(lab.Trail().empty());
    EXPECT_EQ(lab.Selection().id, ECS::INVALID_ENTITY_ID);
    EXPECT_FALSE(lab.Track().Sample(lab.Player()));
    EXPECT_FALSE(lab.SeekNeighbor(true));
    EXPECT_FALSE(lab.SeekNeighbor(false));
}

TEST_F(ReplayLabTests, TrailBreaksAcrossHiddenSnapshots)
{
    ECS::WorldState world;
    const auto actor = world.CreateEntity();
    world.AddComponent<ECS::TransformComponent>(actor);
    auto& state = world.AddComponent<ECS::EntityStateComponent>(actor);
    WorldRecording tape;
    ASSERT_EQ(tape.Capture(10, world), WorldRecordResult::Ok);
    state.active = false;
    ASSERT_EQ(tape.Capture(11, world), WorldRecordResult::Ok);
    state.active = true;
    ASSERT_EQ(tape.Capture(12, world), WorldRecordResult::Ok);
    const auto path = folder / "gap.sagaworld";
    ASSERT_EQ(tape.Save(path), WorldRecordResult::Ok);
    ASSERT_EQ(lab.Load(path), WorldRecordResult::Ok);
    ASSERT_TRUE(lab.Follow({actor.id, actor.version}));
    ASSERT_EQ(lab.Trail().size(), 3u);
    EXPECT_TRUE(lab.Trail()[0].position);
    EXPECT_FALSE(lab.Trail()[1].position);
    EXPECT_TRUE(lab.Trail()[2].position);
    ASSERT_TRUE(lab.SeekNeighbor(true));
    EXPECT_TRUE(lab.Actors().empty());
}

TEST_F(ReplayLabTests, NeighborNavigationDoesNotWrapAtMaximumTick)
{
    ECS::WorldState world;
    WorldRecording tape;
    ASSERT_EQ(tape.Capture(UINT32_MAX - 2, world), WorldRecordResult::Ok);
    ASSERT_EQ(tape.Capture(UINT32_MAX, world), WorldRecordResult::Ok);
    const auto path = folder / "last.sagaworld";
    ASSERT_EQ(tape.Save(path), WorldRecordResult::Ok);
    ASSERT_EQ(lab.Load(path), WorldRecordResult::Ok);
    EXPECT_FALSE(lab.SeekNeighbor(false));
    EXPECT_TRUE(lab.SeekNeighbor(true));
    EXPECT_FALSE(lab.SeekNeighbor(true));
    EXPECT_EQ(lab.Player().Tick(), UINT32_MAX);
    EXPECT_TRUE(lab.SeekNeighbor(false));
    EXPECT_EQ(lab.Player().Tick(), UINT32_MAX - 2);
}
} // namespace
} // namespace SagaSandbox
