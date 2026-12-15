// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/WorldRecording.h"
#include "SagaEngine/Replay/Detail/RecordingIO.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>
#include <chrono>
#include <fstream>
#include <string>

namespace SagaEngine::Replay
{
namespace
{
using Result = WorldRecordResult;
using ECS::EntityStateComponent;
using ECS::TransformComponent;

class WorldRecordingTests : public testing::Test
{
protected:
    void SetUp() override { ECS::EnsureStandardComponentsRegistered(); }

    ECS::WorldState world;
    WorldRecording recording{30};
};

TEST_F(WorldRecordingTests, RestoresIndependentWorldsWithHierarchyAndLocalState)
{
    const auto parent = world.CreateEntity();
    const auto child = world.CreateEntity();
    world.AddComponent<TransformComponent>(parent).transform.position.x = 7;
    world.AddComponent<TransformComponent>(child).transform.position.x = 3;
    world.AddComponent<EntityStateComponent>(child).visible = false;
    ASSERT_TRUE(world.SetParent(child, parent));
    const auto first = world.Serialize();
    ASSERT_EQ(recording.Capture(100, world), Result::Ok);
    ASSERT_TRUE(world.DestroyEntity(parent));
    world.GetComponent<EntityStateComponent>(child)->visible = true;
    ASSERT_EQ(recording.Capture(104, world), Result::Ok);
    const auto live = world.Serialize();

    auto old = recording.Restore(100);
    ASSERT_TRUE(old);
    EXPECT_EQ(old->Serialize(), first);
    EXPECT_FALSE(old->IsValid(child));
    const auto restored = old->Resolve(child.id);
    EXPECT_EQ(old->Parent(restored).id, parent.id);
    ASSERT_TRUE(old->WorldTransform(restored));
    EXPECT_FLOAT_EQ(old->WorldTransform(restored)->position.x, 10);
    ASSERT_NE(old->GetComponent<EntityStateComponent>(restored), nullptr);
    EXPECT_FALSE(old->GetComponent<EntityStateComponent>(restored)->visible);
    EXPECT_TRUE(old->DestroyEntity(restored));
    auto again = recording.Restore(100);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->Serialize(), first);
    auto latest = recording.Restore(104);
    ASSERT_TRUE(latest);
    EXPECT_EQ(latest->Serialize(), live);
    EXPECT_EQ(world.Serialize(), live);
    EXPECT_TRUE(world.IsValid(child));
}

TEST_F(WorldRecordingTests, RestoresRecycledIdsVersionsAndFreeListOrder)
{
    const auto a = world.CreateEntity();
    const auto b = world.CreateEntity();
    ASSERT_TRUE(world.DestroyEntity(b));
    ASSERT_TRUE(world.DestroyEntity(a));
    ASSERT_EQ(recording.Capture(0, world), Result::Ok);
    const auto current = world.CreateEntity();
    ASSERT_EQ(current.id, a.id);
    ASSERT_NE(current.version, a.version);
    ASSERT_EQ(recording.Capture(1, world), Result::Ok);
    WorldRecording loaded;
    ASSERT_EQ(loaded.Decode(recording.Encode()), Result::Ok);
    auto before = loaded.Restore(0);
    auto after = loaded.Restore(1);
    ASSERT_TRUE(before && after);
    const auto next = before->CreateEntity();
    EXPECT_EQ(next.id, current.id);
    EXPECT_EQ(next.version, current.version);
    EXPECT_EQ(after->Resolve(current.id).version, current.version);
    EXPECT_EQ(before->CreateEntity().id, b.id);
    EXPECT_EQ(after->CreateEntity().id, b.id);
}

TEST_F(WorldRecordingTests, ExactTicksDoNotSilentlyJumpAcrossGaps)
{
    EXPECT_FALSE(recording.Restore(0));
    EXPECT_FALSE(recording.TickAt(0));
    EXPECT_EQ(recording.Duration(), 0u);
    ASSERT_EQ(recording.Capture(12, world), Result::Ok);
    EXPECT_EQ(recording.Capture(12, world), Result::OutOfOrder);
    EXPECT_EQ(recording.Capture(11, world), Result::OutOfOrder);
    ASSERT_EQ(recording.Capture(15, world), Result::Ok);
    EXPECT_EQ(recording.FrameCount(), 2u);
    EXPECT_EQ(recording.Duration(), 4u);
    EXPECT_EQ(recording.TickAt(0), 12u);
    EXPECT_EQ(recording.TickAt(1), 15u);
    EXPECT_FALSE(recording.TickAt(2));
    for (const auto tick : {0u, 11u, 13u, 14u, 16u}) EXPECT_FALSE(recording.Restore(tick));
    recording.Clear();
    EXPECT_EQ(recording.Rate(), 30u);
    EXPECT_TRUE(recording.Encode().empty());
    ASSERT_EQ(recording.Capture(0, world), Result::Ok);
    ASSERT_EQ(recording.Capture(UINT32_MAX, world), Result::Ok);
    EXPECT_EQ(recording.Duration(), std::uint64_t{1} << 32);
    EXPECT_TRUE(recording.Restore(UINT32_MAX));
}

TEST_F(WorldRecordingTests, BoundsAndOrderingLeaveCaptureUsable)
{
    EXPECT_EQ(WorldRecording(0).Capture(0, world), Result::InvalidRate);
    EXPECT_EQ(WorldRecording(1001).Capture(0, world), Result::InvalidRate);
    for (std::uint32_t i = 0; i < WorldRecording::kMaxFrames; ++i)
        ASSERT_EQ(recording.Capture(i, world), Result::Ok);
    const auto before = recording.Encode();
    EXPECT_EQ(recording.Capture(5000, world), Result::LimitReached);
    EXPECT_EQ(recording.Encode(), before);
    EXPECT_TRUE(recording.Restore(0));
}

TEST_F(WorldRecordingTests, TruncationOrCorruptionCannotReplaceExistingFrames)
{
    ASSERT_EQ(recording.Capture(8, world), Result::Ok);
    const auto entity = world.CreateEntity();
    world.AddComponent<EntityStateComponent>(entity);
    ASSERT_EQ(recording.Capture(9, world), Result::Ok);
    const auto bytes = recording.Encode();
    WorldRecording loaded{90};
    ASSERT_EQ(loaded.Capture(75, world), Result::Ok);
    const auto previous = loaded.Encode();
    for (std::size_t i = 0; i < bytes.size(); ++i)
    {
        EXPECT_NE(loaded.Decode(std::span(bytes).first(i)), Result::Ok) << i;
        auto corrupt = bytes;
        corrupt[i] ^= 1;
        EXPECT_NE(loaded.Decode(corrupt), Result::Ok) << i;
        EXPECT_EQ(loaded.Encode(), previous);
    }
    EXPECT_EQ(loaded.Rate(), 90u);
    EXPECT_TRUE(loaded.Restore(75));
}

TEST_F(WorldRecordingTests, RejectsInvalidSecondWorldEvenWhenChecksumMatches)
{
    ASSERT_EQ(recording.Capture(7, world), Result::Ok);
    ASSERT_EQ(recording.Capture(9, world), Result::Ok);
    const auto good = recording.Encode();
    const auto second = 20 + 8 + world.Serialize().size();
    const auto check = [&](std::vector<std::uint8_t> bytes, Result result) {
        const auto end = bytes.size() - 4;
        Detail::Put32(bytes, end, Detail::Checksum(std::span(bytes).first(end)));
        EXPECT_EQ(recording.Decode(bytes), result);
        EXPECT_EQ(recording.Encode(), good);
    };
    auto bad = good;
    bad[second + 8] ^= 1;
    check(bad, Result::InvalidWorld);
    bad = good;
    Detail::Put32(bad, second, 7);
    check(bad, Result::OutOfOrder);
    bad = good;
    Detail::Put32(bad, second + 4, UINT32_MAX);
    check(bad, Result::InvalidFormat);
    bad = good;
    Detail::Put32(bad, 16, UINT32_MAX);
    check(bad, Result::LimitReached);
    bad = good;
    Detail::Put32(bad, 12, 0);
    check(bad, Result::InvalidRate);
    bad = good;
    bad.push_back(0);
    check(bad, Result::InvalidFormat);
}

TEST_F(WorldRecordingTests, FileRoundTripAndFailedWritesPreserveTheLastGoodRecording)
{
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto file = fs::temp_directory_path() / ("saga-world-" + std::to_string(stamp) + ".sagaworld");
    auto staging = file;
    staging += ".writing";
    EXPECT_EQ(recording.Save(file), Result::Empty);
    ASSERT_EQ(recording.Capture(35, world), Result::Ok);
    const auto first = recording.Encode();
    ASSERT_EQ(recording.Save(file), Result::Ok);
    ASSERT_EQ(recording.Capture(42, world), Result::Ok);
    ASSERT_TRUE(fs::create_directory(staging));
    EXPECT_EQ(recording.Save(file), Result::IoError);
    ASSERT_TRUE(fs::remove(staging));
    WorldRecording loaded;
    ASSERT_EQ(loaded.Load(file), Result::Ok);
    EXPECT_EQ(loaded.Encode(), first);
    EXPECT_EQ(loaded.Rate(), 30u);
    ASSERT_EQ(recording.Save(file), Result::Ok);
    ASSERT_EQ(loaded.Load(file), Result::Ok);
    EXPECT_EQ(loaded.Encode(), recording.Encode());
    fs::resize_file(file, WorldRecording::kMaxBytes + 1);
    EXPECT_EQ(loaded.Load(file), Result::LimitReached);
    EXPECT_EQ(loaded.Encode(), recording.Encode());
    std::ofstream(file, std::ios::binary) << "bad";
    EXPECT_EQ(loaded.Load(file), Result::InvalidFormat);
    ASSERT_TRUE(fs::remove(file));
    EXPECT_EQ(loaded.Load(file), Result::IoError);
    EXPECT_EQ(loaded.Encode(), recording.Encode());
}
} // namespace
} // namespace SagaEngine::Replay
