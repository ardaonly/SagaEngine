// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/MultiplayerRecording.h"
#include "SagaEngine/Replay/Detail/RecordingIO.h"
#include "SagaEngine/Replay/WorldPlayback.h"
#include "SagaEngine/Replay/Ghost.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>
#include <chrono>
#include <limits>

namespace SagaEngine::Replay
{
namespace
{
using Result = WorldRecordResult;

class MultiplayerRecordingTests : public testing::Test
{
protected:
    void SetUp() override
    {
        ECS::EnsureStandardComponentsRegistered();
        entity = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(entity);
        frame.players = {7, 9};
        frame.owners = {{3, {entity.id, entity.version}, 7}};
        frame.state = {{1, "A", "alive", true}, {1, "A", "score", -3},
                       {1, "A", "time", 1.25}, {1, "A", "team", std::string("blue")}};
    }

    ECS::WorldState world;
    ECS::EntityHandle entity;
    MultiplayerRecording tape{"arena-v1", 30};
    NetCheckpoint frame;
};

TEST_F(MultiplayerRecordingTests, RestoresTypedStateAndOrderedEventsAcrossSparseSnapshots)
{
    frame.localPlayer = 7;
    ASSERT_EQ(tape.Capture(100, world, frame), Result::Ok);
    const NetEvent events[]{{102, NetEventKind::Received, 0, 0, 3, 45, true},
                            {102, NetEventKind::Sent, 0, 0, 4, 5}, {105, NetEventKind::Left, 9}};
    frame.players.pop_back();
    ASSERT_EQ(tape.Capture(106, world, frame, events), Result::Ok);
    MultiplayerRecording copy;
    ASSERT_EQ(copy.Decode(tape.Encode()), Result::Ok);
    EXPECT_EQ(copy.Encode(), tape.Encode());
    EXPECT_EQ(copy.GameIdentity(), "arena-v1");
    EXPECT_EQ(copy.Worlds().Rate(), 30u);
    EXPECT_FALSE(copy.At(99));
    EXPECT_FALSE(copy.At(107));
    ASSERT_NE(copy.At(105), nullptr);
    EXPECT_EQ(copy.At(105)->players.size(), 2u);
    ASSERT_NE(copy.At(106), nullptr);
    EXPECT_EQ(copy.At(106)->players.size(), 1u);
    EXPECT_EQ(copy.At(106)->localPlayer, 7u);
    ASSERT_EQ(copy.At(106)->state.size(), 4u);
    for (std::size_t i = 0; i < frame.state.size(); ++i)
        EXPECT_EQ(copy.At(106)->state[i].value, frame.state[i].value);
    const auto pair = copy.Events(102, 102);
    ASSERT_EQ(pair.size(), 2u);
    EXPECT_TRUE(pair[0].reliable);
    EXPECT_EQ(pair[1].kind, NetEventKind::Sent);
    EXPECT_EQ(copy.Events(103, 106).size(), 1u);
    EXPECT_TRUE(copy.Events(106, 105).empty());
}

TEST_F(MultiplayerRecordingTests, SeeksWithoutChangingLiveStateAndFeedsGhosts)
{
    ASSERT_EQ(tape.Capture(0, world, frame), Result::Ok);
    world.GetComponent<ECS::TransformComponent>(entity)->transform.position.x = 6.f;
    ASSERT_EQ(tape.Capture(6, world, frame), Result::Ok);
    const auto live = world.Serialize();
    WorldPlayback playback;
    ASSERT_EQ(playback.Open(tape.Worlds()), PlaybackResult::Ok);
    GhostTrack ghost;
    ASSERT_EQ(ghost.Extract(tape.Worlds(), tape.At(0)->owners.front().key), GhostResult::Ok);
    ASSERT_EQ(playback.Seek(3), PlaybackResult::Ok);
    ASSERT_TRUE(ghost.Sample(playback));
    EXPECT_FLOAT_EQ(ghost.Sample(playback)->position.x, 3.f);
    EXPECT_EQ(playback.CheckpointTick(), 0u);
    EXPECT_EQ(world.Serialize(), live);
}

TEST_F(MultiplayerRecordingTests, RejectsInconsistentCapturesWithoutAdvancingTheWorld)
{
    ASSERT_EQ(tape.Capture(7, world, frame), Result::Ok);
    const auto first = tape.Encode();
    EXPECT_EQ(tape.Capture(7, world, frame), Result::OutOfOrder);
    const NetEvent late[]{{7, NetEventKind::Joined, 8}};
    EXPECT_EQ(tape.Capture(8, world, frame, late), Result::OutOfOrder);
    frame.localPlayer = 9;
    EXPECT_EQ(tape.Capture(8, world, frame), Result::InvalidFormat);
    frame.localPlayer = 0;
    ++frame.owners[0].key.version;
    EXPECT_EQ(tape.Capture(8, world, frame), Result::InvalidWorld);
    frame.state[0].value = std::numeric_limits<double>::infinity();
    EXPECT_EQ(tape.Capture(8, world, frame), Result::InvalidFormat);
    EXPECT_EQ(tape.Encode(), first);
}

TEST_F(MultiplayerRecordingTests, RejectsCorruptLengthsAndEventTagsEvenWithValidChecksum)
{
    const NetEvent joined[]{{0, NetEventKind::Joined, 7}};
    ASSERT_EQ(tape.Capture(0, world, frame, joined), Result::Ok);
    const auto bytes = tape.Encode();
    auto bad = bytes;
    bad.back() ^= 1;
    EXPECT_EQ(tape.Decode(bad), Result::ChecksumMismatch);
    for (auto offset : {std::size_t{12}, 16 + tape.Worlds().Encode().size(), bytes.size() - 32})
    {
        bad = bytes;
        Detail::Put32(bad, offset, UINT32_MAX);
        Detail::Put32(bad, bad.size() - 4, Detail::Checksum(std::span(bad).first(bad.size() - 4)));
        EXPECT_EQ(tape.Decode(bad), Result::InvalidFormat);
    }
    EXPECT_EQ(tape.Encode(), bytes);
}

TEST_F(MultiplayerRecordingTests, FileRoundTripAndMissingFilePreservePreviousCapture)
{
    const auto file = std::filesystem::temp_directory_path() /
        ("saga-net-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".saganet");
    EXPECT_EQ(tape.Save(file), Result::Empty);
    ASSERT_EQ(tape.Capture(0, world, frame), Result::Ok);
    ASSERT_EQ(tape.Save(file), Result::Ok);
    EXPECT_EQ(tape.Save(file), Result::IoError);
    MultiplayerRecording copy;
    EXPECT_EQ(copy.Load(file), Result::Ok);
    EXPECT_TRUE(std::filesystem::remove(file));
    EXPECT_EQ(copy.Load(file), Result::IoError);
    EXPECT_EQ(copy.Encode(), tape.Encode());
}
} // namespace
} // namespace SagaEngine::Replay
