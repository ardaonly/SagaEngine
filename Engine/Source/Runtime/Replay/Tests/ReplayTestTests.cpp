// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replay/ReplayTest.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/StandardComponents.h"

#include <gtest/gtest.h>
#include <chrono>
#include <fstream>
#include <limits>

namespace SagaEngine::Replay
{
namespace
{
namespace fs = std::filesystem;
using Result = WorldRecordResult;
using Status = ReplayTestStatus;

class ReplayRegressionTests : public testing::Test
{
protected:
    void SetUp() override
    {
        ECS::EnsureStandardComponentsRegistered();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        auto folder = fs::temp_directory_path() / ("saga-replay-test-" + std::to_string(stamp));
        ASSERT_TRUE(fs::create_directory(folder));
        file = folder / "case.sagatest";
        (void)world.CreateEntity();
        actor = world.CreateEntity();
        world.AddComponent<ECS::TransformComponent>(actor);
        world.AddComponent<ECS::EntityStateComponent>(actor);
        frame.players = {3};
        frame.owners = {{42, {actor.id, actor.version}, 3}};
        frame.state = {{42, "Game", "score", 7}};
    }
    void TearDown() override
    {
        if (file.empty()) return;
        fs::remove(file);
        fs::remove(file.parent_path());
    }
    void Record()
    {
        ASSERT_EQ(server.Capture(100, world, frame), Result::Ok);
        ASSERT_EQ(server.Capture(106, world, frame), Result::Ok);
        ASSERT_EQ(server.Capture(112, world, frame), Result::Ok);
        frame.localPlayer = 3;
        ASSERT_EQ(client.Capture(10, world, frame), Result::Ok);
        ASSERT_EQ(fixed.Capture(10, world, frame), Result::Ok);
        ASSERT_EQ(fixed.Capture(16, world, frame), Result::Ok);
        frame.state[0].value = 99;
        ASSERT_EQ(client.Capture(16, world, frame), Result::Ok);
    }
    fs::path file;
    ECS::WorldState world;
    ECS::EntityHandle actor;
    NetCheckpoint frame;
    MultiplayerRecording server{"arena"}, client{"arena"}, fixed{"arena"};
};

TEST_F(ReplayRegressionTests, FailingClientIsNeverUsedAsTheExpectation)
{
    Record();
    ASSERT_EQ(ExportReplayTest(file, client, server, {10, 100}), Result::Ok);
    const auto regression = CheckReplayTest(file, client);
    ASSERT_EQ(regression.status, Status::Mismatch);
    EXPECT_EQ(regression.required, 2u);
    ASSERT_EQ(regression.comparison.details.size(), 1u);
    const auto& diff = regression.comparison.details.front();
    EXPECT_EQ(diff.tickA, 106u);
    EXPECT_EQ(diff.tickB, 16u);
    EXPECT_EQ(diff.entity, 42u);
    EXPECT_EQ(diff.key, "score");
    EXPECT_EQ(diff.valueA, "int 7");
    EXPECT_EQ(diff.valueB, "int 99");
    EXPECT_EQ(CheckReplayTest(file, fixed).status, Status::Passed);
}

TEST_F(ReplayRegressionTests, CurrentPairIsExactAndUsesThePrimaryClock)
{
    Record();
    EXPECT_EQ(ExportReplayTest(file, server, client, {100, 10}, 105), Result::Empty);
    EXPECT_EQ(ExportReplayTest(file, server, client, {100, 10}, 112), Result::Empty);
    EXPECT_FALSE(fs::exists(file));
    ASSERT_EQ(ExportReplayTest(file, client, server, {10, 100}, 10), Result::Ok);
    const auto result = CheckReplayTest(file, client);
    EXPECT_EQ(result.required, 1u);
    EXPECT_EQ(result.status, Status::Passed);
    EXPECT_EQ(ExportReplayTest(file, client, server, {10, 100}), Result::IoError);
    EXPECT_EQ(CheckReplayTest(file, client).required, 1u);
}

TEST_F(ReplayRegressionTests, MissingInteriorCheckpointCannotBorrowThePreviousState)
{
    Record();
    ASSERT_EQ(ExportReplayTest(file, server, client, {100, 10}), Result::Ok);
    MultiplayerRecording partial{"arena"};
    frame.state[0].value = 7;
    ASSERT_EQ(partial.Capture(10, world, frame), Result::Ok);
    ASSERT_EQ(partial.Capture(17, world, frame), Result::Ok);
    const auto report = CheckReplayTest(file, partial);
    EXPECT_EQ(report.status, Status::MissingCheckpoint);
    EXPECT_EQ(report.missingClientTick, 16u);
}

TEST_F(ReplayRegressionTests, RejectsIncompatibleSourcesAndCandidates)
{
    Record();
    EXPECT_EQ(ExportReplayTest(file, server, server, {100, 100}), Result::InvalidFormat);
    EXPECT_EQ(ExportReplayTest(file, client, server, {10, 100, -1}), Result::InvalidFormat);
    ASSERT_EQ(ExportReplayTest(file, server, client, {100, 10}), Result::Ok);
    MultiplayerRecording game{"another"}, slow{"arena", 30};
    ASSERT_EQ(game.Capture(10, world, frame), Result::Ok);
    ASSERT_EQ(slow.Capture(10, world, frame), Result::Ok);
    EXPECT_EQ(CheckReplayTest(file, server).status, Status::InvalidClient);
    EXPECT_EQ(CheckReplayTest(file, game).status, Status::InvalidClient);
    EXPECT_EQ(CheckReplayTest(file, slow).status, Status::InvalidClient);
}

TEST_F(ReplayRegressionTests, PreservesOwnerMappingToleranceAndFlags)
{
    ASSERT_EQ(server.Capture(UINT32_MAX, world, frame), Result::Ok);
    frame.localPlayer = 3;
    world.GetComponent<ECS::TransformComponent>(actor)->transform.position.x = 0.25f;
    ASSERT_EQ(client.Capture(0, world, frame), Result::Ok);
    ASSERT_EQ(ExportReplayTest(file, server, client, {UINT32_MAX, 0, 0.25}), Result::Ok);
    EXPECT_EQ(CheckReplayTest(file, client).status, Status::Passed);
    world.GetComponent<ECS::TransformComponent>(actor)->transform.position.x = 1;
    world.GetComponent<ECS::EntityStateComponent>(actor)->visible = false;
    MultiplayerRecording changed{"arena"};
    ASSERT_EQ(changed.Capture(0, world, frame), Result::Ok);
    const auto result = CheckReplayTest(file, changed);
    ASSERT_EQ(result.status, Status::Mismatch);
    ASSERT_EQ(result.comparison.details.size(), 2u);
    EXPECT_EQ(result.comparison.details[0].field, DifferenceField::Position);
    EXPECT_EQ(result.comparison.details[1].field, DifferenceField::Visible);
}

TEST_F(ReplayRegressionTests, CorruptCaseOrModifiedToleranceIsNotAPass)
{
    Record();
    EXPECT_EQ(CheckReplayTest(file, fixed).status, Status::InvalidTest);
    ASSERT_EQ(ExportReplayTest(file, server, client, {100, 10, 0}), Result::Ok);
    {
        std::fstream stream(file, std::ios::binary | std::ios::in | std::ios::out);
        stream.seekp(16);
        stream.put(1);
    }
    EXPECT_EQ(CheckReplayTest(file, fixed).status, Status::InvalidTest);
    fs::resize_file(file, 4);
    EXPECT_EQ(CheckReplayTest(file, fixed).status, Status::InvalidTest);
}
} // namespace
} // namespace SagaEngine::Replay
