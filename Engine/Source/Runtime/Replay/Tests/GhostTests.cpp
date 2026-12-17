// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/Ghost.h"
#include "SagaEngine/Replay/WorldPlayback.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TintComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>
#include <chrono>
#include <cmath>
#include <limits>

namespace SagaEngine::Replay
{
namespace
{
using namespace std::chrono_literals;
using ECS::EntityStateComponent;
using ECS::TransformComponent;

class GhostTests : public testing::Test
{
protected:
    void SetUp() override
    {
        ECS::EnsureStandardComponentsRegistered();
        actor = live.CreateEntity();
        live.AddComponent<TransformComponent>(actor);
        source = {actor.id, actor.version};
    }

    void Capture(std::uint32_t tick, float x)
    {
        live.GetComponent<TransformComponent>(actor)->transform.position.x = x;
        ASSERT_EQ(tape.Capture(tick, live), WorldRecordResult::Ok);
    }

    ECS::WorldState live;
    ECS::EntityHandle actor;
    ECS::EntityKey source;
    WorldRecording tape{10};
    GhostTrack track;
};

TEST_F(GhostTests, LiveSamplesRejectInvalidAndDuplicateTimesAndUseTheSameInterpolation)
{
    Math::Transform pose;
    ASSERT_TRUE(track.AppendMilliseconds(0, pose));
    pose.position.x = 5;
    ASSERT_TRUE(track.AppendMilliseconds(50, pose));
    EXPECT_FALSE(track.AppendMilliseconds(50, pose));
    EXPECT_FALSE(track.AppendMilliseconds(49, pose));
    pose.rotation = {0, 0, 0, 0};
    EXPECT_FALSE(track.AppendMilliseconds(100, pose));
    EXPECT_EQ(track.Rate(), 1000u);
    ASSERT_TRUE(track.SampleElapsed(25ms));
    EXPECT_FLOAT_EQ(track.SampleElapsed(25ms)->position.x, 2.5f);
    EXPECT_EQ(track.Duration(), 51u);
}

TEST_F(GhostTests, LiveTrackLimitPreservesTheLastKey)
{
    Math::Transform pose;
    for (std::uint32_t i = 0; i < GhostTrack::kMaxMotionKeys; ++i)
        ASSERT_TRUE(track.AppendMilliseconds(i, pose));
    EXPECT_FALSE(track.AppendMilliseconds(20'000, pose));
    EXPECT_EQ(track.Duration(), GhostTrack::kMaxMotionKeys);
}

TEST_F(GhostTests, UsesRecordedWorldSpaceAndInterpolatesRotationScaleAndPosition)
{
    const auto parent = live.CreateEntity();
    live.AddComponent<TransformComponent>(parent).transform.position.x = 10;
    ASSERT_TRUE(live.SetParent(actor, parent));
    Capture(100, 0);
    auto& pose = live.GetComponent<TransformComponent>(actor)->transform;
    pose.rotation = Math::Quat::FromAxisAngle({0, 0, 1}, 1.57079633f);
    pose.scale = {3, 5, 1};
    live.GetComponent<TransformComponent>(parent)->transform.position.x = 14;
    Capture(104, 4);

    WorldRecording loaded;
    ASSERT_EQ(loaded.Decode(tape.Encode()), WorldRecordResult::Ok);
    ASSERT_EQ(track.Extract(loaded, source), GhostResult::Ok);
    loaded.Clear();
    EXPECT_EQ(track.Rate(), 10u);
    EXPECT_EQ(track.Duration(), 5u);
    const auto mid = track.Sample(102);
    ASSERT_TRUE(mid);
    EXPECT_FLOAT_EQ(mid->position.x, 14);
    EXPECT_NEAR(mid->scale.x, 2, 1e-5f);
    EXPECT_NEAR(mid->scale.y, 3, 1e-5f);
    const auto direction = mid->rotation.Rotate({1, 0, 0});
    EXPECT_NEAR(direction.x, 0.70710678f, 1e-5f);
    EXPECT_NEAR(direction.y, 0.70710678f, 1e-5f);
    EXPECT_EQ(track.SampleElapsed(200ms), mid);
    EXPECT_EQ(track.Sample(100.5), track.SampleElapsed(50ms));
    EXPECT_TRUE(track.SampleElapsed(499ms));
    EXPECT_FALSE(track.SampleElapsed(500ms));
    EXPECT_FALSE(track.SampleElapsed(-1ns));
    EXPECT_FALSE(track.SampleElapsed(std::chrono::nanoseconds::max()));
    EXPECT_FALSE(track.Sample(99.99));
    EXPECT_FALSE(track.Sample(std::numeric_limits<double>::quiet_NaN()));
    EXPECT_FALSE(track.Sample(std::numeric_limits<double>::infinity()));
}

TEST_F(GhostTests, FollowsPlaybackFractionPauseAndBackwardSeek)
{
    Capture(100, 0);
    Capture(110, 10);
    ASSERT_EQ(track.Extract(tape, source), GhostResult::Ok);
    WorldPlayback player;
    EXPECT_FALSE(track.Sample(player));
    ASSERT_EQ(player.Open(tape), PlaybackResult::Ok);
    ASSERT_EQ(player.Play(), PlaybackResult::Ok);
    ASSERT_EQ(player.Advance(150ms), PlaybackResult::Ok);
    player.Pause();
    ASSERT_TRUE(track.Sample(player));
    EXPECT_FLOAT_EQ(track.Sample(player)->position.x, 1.5f);
    EXPECT_EQ(track.Sample(player), track.SampleElapsed(150ms));
    ASSERT_EQ(player.Seek(100), PlaybackResult::Ok);
    EXPECT_EQ(track.Sample(player), track.Sample(100));
    ASSERT_EQ(player.SeekCheckpoint(1), PlaybackResult::Ok);
    EXPECT_EQ(track.Sample(player), track.Sample(110));
    WorldRecording other{60};
    ASSERT_EQ(other.Capture(100, live), WorldRecordResult::Ok);
    ASSERT_EQ(player.Open(other), PlaybackResult::Ok);
    EXPECT_FALSE(track.Sample(player));
}

TEST_F(GhostTests, NeverBlendsThroughHiddenInactiveOrMissingSamples)
{
    auto& state = live.AddComponent<EntityStateComponent>(actor);
    Capture(0, 1);
    state.visible = false;
    Capture(2, 40);
    state.visible = true;
    state.active = false;
    Capture(4, 60);
    state.active = true;
    Capture(6, 80);
    live.RemoveComponent<TransformComponent>(actor);
    ASSERT_EQ(tape.Capture(8, live), WorldRecordResult::Ok);
    ASSERT_EQ(track.Extract(tape, source), GhostResult::Ok);
    EXPECT_EQ(track.Sample(1.5), track.Sample(0));
    EXPECT_FALSE(track.Sample(2));
    EXPECT_FALSE(track.Sample(5.99));
    ASSERT_TRUE(track.Sample(6));
    EXPECT_FLOAT_EQ(track.Sample(6)->position.x, 80);
    EXPECT_FALSE(track.Sample(8));
}

TEST_F(GhostTests, RecycledSlotNeverInheritsTheOldRun)
{
    Capture(0, 1);
    ASSERT_TRUE(live.DestroyEntity(actor));
    actor = live.CreateEntity();
    ASSERT_EQ(actor.id, source.id);
    ASSERT_NE(actor.version, source.version);
    live.AddComponent<TransformComponent>(actor);
    Capture(5, 99);
    ASSERT_EQ(track.Extract(tape, source), GhostResult::Ok);
    EXPECT_TRUE(track.Sample(0));
    EXPECT_FALSE(track.Sample(5));
    ASSERT_EQ(track.Extract(tape, {actor.id, actor.version}), GhostResult::Ok);
    EXPECT_FALSE(track.Sample(4.99));
    ASSERT_TRUE(track.Sample(5));
    EXPECT_FLOAT_EQ(track.Sample(5)->position.x, 99);
}

TEST_F(GhostTests, TeleportThresholdHoldsPoseAndInvalidExtractionKeepsLastRun)
{
    Capture(15, 0);
    Capture(17, 2);
    Capture(20, 100);
    ASSERT_EQ(track.Extract(tape, source, 2), GhostResult::Ok);
    ASSERT_TRUE(track.Sample(16));
    EXPECT_FLOAT_EQ(track.Sample(16)->position.x, 1);
    EXPECT_EQ(track.Sample(19.9), track.Sample(17));
    EXPECT_EQ(track.Extract(tape, {}, 2), GhostResult::MissingSource);
    EXPECT_EQ(track.Extract(tape, source, -1), GhostResult::InvalidDistance);
    EXPECT_EQ(track.Extract(tape, source, std::numeric_limits<float>::quiet_NaN()), GhostResult::InvalidDistance);
    EXPECT_EQ(track.Extract(WorldRecording{}, source), GhostResult::Empty);
    Capture(21, std::numeric_limits<float>::infinity());
    EXPECT_EQ(track.Extract(tape, source), GhostResult::InvalidTransform);
    ASSERT_TRUE(track.Sample(20));
    EXPECT_FLOAT_EQ(track.Sample(20)->position.x, 100);
    EXPECT_FALSE(track.Sample(21));
}

TEST_F(GhostTests, RefusesShearInsteadOfChangingTheRecordedShape)
{
    const auto parent = live.CreateEntity();
    live.AddComponent<TransformComponent>(parent).transform.scale = {2, 1, 1};
    ASSERT_TRUE(live.SetParent(actor, parent));
    live.GetComponent<TransformComponent>(actor)->transform.rotation =
        Math::Quat::FromAxisAngle({0, 0, 1}, 0.78539816f);
    Capture(1, 4);
    EXPECT_EQ(track.Extract(tape, source), GhostResult::InvalidTransform);
    EXPECT_EQ(track.Duration(), 0u);
    EXPECT_FALSE(track.Sample(1));
}

TEST_F(GhostTests, RaceGhostWritesOnlyItsOwnVisualComponents)
{
    Capture(10, 0);
    Capture(20, 10);
    ASSERT_EQ(track.Extract(tape, source), GhostResult::Ok);
    const auto before = live.Serialize();
    ECS::WorldState presentation;
    const auto ghost = GhostActor::Spawn(presentation);
    const auto id = ghost.Handle();
    ASSERT_EQ(presentation.TotalComponents(), 3u);
    EXPECT_TRUE(presentation.HasComponent<ECS::TintComponent>(id));
    ASSERT_FALSE(presentation.GetComponent<EntityStateComponent>(id)->visible);
    EXPECT_FALSE(ghost.Present(live, track.Sample(15)));
    EXPECT_FALSE(ghost.Despawn(live));
    const auto start = presentation.Changes();
    ASSERT_TRUE(ghost.Present(presentation, track.SampleElapsed(550ms)));
    EXPECT_TRUE(presentation.ChangedSince(id, TransformComponent::kTypeId, start));
    EXPECT_TRUE(presentation.GetComponent<EntityStateComponent>(id)->visible);
    EXPECT_FLOAT_EQ(presentation.GetComponent<TransformComponent>(id)->transform.position.x, 5.5f);
    const auto revision = presentation.Changes().revision;
    ASSERT_TRUE(ghost.Present(presentation, track.SampleElapsed(550ms)));
    EXPECT_EQ(presentation.Changes().revision, revision);
    ASSERT_TRUE(ghost.Present(presentation, track.SampleElapsed(2s)));
    EXPECT_FALSE(presentation.GetComponent<EntityStateComponent>(id)->visible);
    EXPECT_FALSE(presentation.GetComponent<EntityStateComponent>(id)->active);
    EXPECT_TRUE(ghost.Despawn(presentation));
    EXPECT_FALSE(presentation.IsValid(id));
    EXPECT_EQ(before, live.Serialize());
}

TEST_F(GhostTests, RejectsInvalidParentMissingComponentsAndStaleDestination)
{
    ECS::WorldState view;
    const auto ghost = GhostActor::Spawn(view);
    const auto parent = view.CreateEntity();
    ASSERT_TRUE(view.SetParent(ghost.Handle(), parent));
    EXPECT_FALSE(ghost.Present(view, Math::Transform{}));
    ASSERT_TRUE(view.ClearParent(ghost.Handle()));
    Math::Transform invalid;
    invalid.rotation = {0, 0, 0, 0};
    EXPECT_FALSE(ghost.Present(view, invalid));
    EXPECT_FALSE(view.GetComponent<EntityStateComponent>(ghost.Handle())->visible);
    view.RemoveComponent<EntityStateComponent>(ghost.Handle());
    EXPECT_FALSE(ghost.Present(view, Math::Transform{}));
    ASSERT_TRUE(ghost.Despawn(view));
    const auto replacement = view.CreateEntity();
    ASSERT_EQ(replacement.id, ghost.Handle().id);
    EXPECT_FALSE(ghost.Present(view, Math::Transform{}));
    EXPECT_FALSE(ghost.Despawn(view));
    EXPECT_TRUE(view.IsValid(replacement));
}

TEST_F(GhostTests, HandlesLargeAbsoluteTicksAndSingleSampleRuns)
{
    Capture(UINT32_MAX, 7);
    ASSERT_EQ(track.Extract(tape, source), GhostResult::Ok);
    EXPECT_TRUE(track.Sample(UINT32_MAX));
    EXPECT_TRUE(track.SampleElapsed(99ms));
    EXPECT_FALSE(track.SampleElapsed(100ms));
    EXPECT_FALSE(track.Sample(static_cast<double>(UINT32_MAX) + 1));
}
} // namespace
} // namespace SagaEngine::Replay
