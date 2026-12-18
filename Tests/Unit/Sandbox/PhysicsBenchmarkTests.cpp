// SPDX-License-Identifier: MPL-2.0
#include "Scenarios/PhysicsBenchmark.h"
#include <gtest/gtest.h>

namespace SagaSandbox::Bench
{
using namespace SagaEngine;

TEST(PhysicsBenchmark, PreservesPoseAndAdvancesOneFixedStep)
{
    Physics::RigidBodyDesc body;
    body.shape = Physics::CollisionShape::Capsule(0.25f, 0.5f);
    body.position = {2, 5, -3};
    body.rotation = Math::Quat::FromAxisAngle(Math::Vec3::Back(), 0.7f);
    body.velocity = {3, 0, 0};
    body.linearDamping = 0;
    Physics::RigidBodyWorld world;
    const auto id = world.AddBody(body);
    const auto initial = world.GetBody(id);
    ASSERT_TRUE(initial);
    EXPECT_EQ(initial->position, body.position);
    EXPECT_LT(initial->rotation.Rotate(Math::Vec3::Up()).DistanceTo(
                  body.rotation.Rotate(Math::Vec3::Up())), 1.e-5f);
    world.Step();
    const auto moved = world.GetBody(id);
    ASSERT_TRUE(moved);
    EXPECT_NEAR(moved->position.x, 2.05f, 1.e-5f);
    EXPECT_LT(moved->position.y, 5.f);
    EXPECT_FALSE(moved->asleep);
}

TEST(PhysicsBenchmark, ReplaysBothWorldsWithAndWithoutWorkers)
{
    constexpr int steps = Comparison::Warmup + Comparison::Samples;
    Comparison run;
    for (int workers : {0, 2})
    {
        run.Start({16, workers, workers != 0, false, workers ? 2 : 1});
        for (int i = 0; i < steps; ++i) run.Tick();
        ASSERT_TRUE(run.InJolt()) << run.Error();
        EXPECT_TRUE(run.Saga().complete);
        EXPECT_FALSE(run.Jolt().complete);
        EXPECT_EQ(run.Steps(), 0);
        for (int i = 0; i < steps; ++i) run.Tick();
        ASSERT_TRUE(run.Error().empty()) << run.Error();
        EXPECT_FALSE(run.Running());
        for (const auto& result : {run.Saga(), run.Jolt()})
        {
            EXPECT_TRUE(result.complete);
            EXPECT_EQ(result.active, 16);
            EXPECT_GT(result.lowestCentre, 0.f);
            EXPECT_LT(result.lowestCentre, 0.6f);
            EXPECT_LE(result.medianMs, result.p95Ms);
            EXPECT_LE(result.p95Ms, result.p99Ms);
            EXPECT_LE(result.p99Ms, result.peakMs);
        }
    }
}

TEST(PhysicsBenchmark, CancelsDuringJoltAndRecoversFromInvalidSettings)
{
    Comparison run;
    run.Start({10, 1});
    for (int i = 0; i <= Comparison::Warmup + Comparison::Samples; ++i) run.Tick();
    ASSERT_TRUE(run.InJolt()) << run.Error();
    run.Stop();
    EXPECT_FALSE(run.Running());
    run.Start({.collisionSteps = 17});
    EXPECT_FALSE(run.Error().empty());
    run.Start({10001});
    EXPECT_FALSE(run.Error().empty());
    EXPECT_FALSE(run.Running());
    run.Start({});
    EXPECT_TRUE(run.Error().empty());
    EXPECT_TRUE(run.Running());
    EXPECT_FALSE(run.Saga().complete);
}
} // namespace SagaSandbox::Bench
